/*
 * ItlQwx - itlwm HAL for the Qualcomm QCA6390, driving OpenBSD's qwx(4).
 *
 * The structure follows ItlQwz (controller/ItlQwz.cpp, the WCN7850 HAL):
 * the controller talks to this class through ItlHalService, this class owns
 * the qwx softc, and every call into qwx runs holding the command gate.
 *
 * qwx powers the chip down in qwx_stop() (qwx_core_deinit) and boots the
 * firmware again in qwx_init(), so Wi-Fi off, sleep and shutdown are all
 * "stop the interface"; wake restores the PCI config space and the controller
 * re-enables the interface, which re-inits the firmware.
 *
 * GPL-2.0-or-later (see LICENSE).
 */
#include "ItlQwx.hpp"

/* IOKit and net80211 come first: qwz_compat.h then defines malloc/free/... macros. */
#include "qwz_compat.h"
#include "qwxreg.h"
#include "qwxvar.h"
#undef malloc
#undef free
#undef wakeup

#define QWXLOG(fmt, ...)	qwz_log("qwx: " fmt "\n", ##__VA_ARGS__)

/* if_qwx_pci.c */
struct qwx_softc *qwx_pci_macos_alloc(void);
int	qwx_pci_macos_attach(struct qwx_softc *, struct pci_attach_args *);
void	qwx_pci_macos_detach(struct qwx_softc *);
void	qwx_pci_macos_free(struct qwx_softc *);
void	qwx_pci_macos_quiesced_detach(struct qwx_softc *);
void	qwx_pci_macos_quiesce(struct qwx_softc *);
int	qwx_macos_teardown_enabled(struct qwx_softc *);
/* qwx.c */
int	qwx_init(struct _ifnet *);
void	qwx_stop(struct _ifnet *);
void	qwx_macos_hard_stop(struct qwx_softc *, const char *);

#define super ItlHalService
OSDefineMetaClassAndStructors(ItlQwx, ItlHalService)

/*
 * The controller calls if_start from the network stack's output thread and
 * if_watchdog from its own timer, neither holding the gate. qwx expects the
 * kernel lock there, so both are wrapped to run gated.
 */
static IOCommandGate *qwx_hal_gate;
static void (*qwx_if_start)(struct _ifnet *);
static void (*qwx_if_watchdog)(struct _ifnet *);

static IOReturn
qwx_start_gated(OSObject *, void *ifp, void *, void *, void *)
{
	qwx_if_start((struct _ifnet *)ifp);
	return kIOReturnSuccess;
}

static void
qwx_if_start_wrapper(struct _ifnet *ifp)
{
	qwx_hal_gate->runAction(qwx_start_gated, ifp);
}

static IOReturn
qwx_watchdog_gated(OSObject *, void *ifp, void *, void *, void *)
{
	qwx_if_watchdog((struct _ifnet *)ifp);
	return kIOReturnSuccess;
}

static void
qwx_if_watchdog_wrapper(struct _ifnet *ifp)
{
	qwx_hal_gate->runAction(qwx_watchdog_gated, ifp);
}

static uint64_t
qwx_pm_ms(void)
{
	return getnsecuptime() / 1000000ULL;
}

bool
ItlQwx::initWithController(IOEthernetController *controller, IOWorkLoop *workloop, IOCommandGate *commandGate)
{
	if (!super::initWithController(controller, workloop, commandGate))
		return false;
	qwz_compat_init();
	qwz_compat_set_life(NULL);	/* qwx has no life word: DEAD-aware sleeps stay off */
	if (sc == NULL)
		sc = qwx_pci_macos_alloc();
	return sc != NULL;
}

bool
ItlQwx::qwx_match(IOPCIDevice *device)
{
	/* QCA6390 only for now: WCN6855 (0x1103) shares qwx but is untested here. */
	return device->configRead16(kIOPCIConfigVendorID) == PCI_VENDOR_QUALCOMM &&
	    device->configRead16(kIOPCIConfigDeviceID) == 0x1101;
}

/*
 * IOCommandGate::runAction() passes the gate's OWNER (the controller) as the
 * first argument, not the HAL: the HAL always travels in an explicit argument
 * (ItlQwz learned this the hard way).
 */
IOReturn
ItlQwx::attachGated(OSObject *, void *arg0, void *arg1, void *, void *)
{
	ItlQwx *that = (ItlQwx *)arg1;
	struct pci_attach_args *pa = (struct pci_attach_args *)arg0;
	int err;

	if (!qwz_stage_ok(3, "inside the qwx attach, holding the gate"))
		return kIOReturnError;
	if (that->sc == NULL && (that->sc = qwx_pci_macos_alloc()) == NULL)
		return kIOReturnNoMemory;
	err = qwx_pci_macos_attach(that->sc, pa);
	if (err == QWZ_EPARKED) {
		/* The firmware and its DMA memory stay; the softc is never freed (detachGated). */
		QWXLOG("parked: the driver stays idle with the firmware running");
		return kIOReturnError;
	}
	if (err) {
		QWXLOG("attach failed: %d", err);
		qwx_pci_macos_detach(that->sc);
		/* keep get80211Controller() valid: a fresh, empty softc */
		that->sc = qwx_pci_macos_alloc();
		return kIOReturnError;
	}
	that->attached = true;
	return kIOReturnSuccess;
}

bool
ItlQwx::attach(IOPCIDevice *device)
{
	struct pci_attach_args pa;
	struct _ifnet *ifp;
	IOReturn ret;

	pciDev = device;
	QWXLOG("AirportQCA6390 %s attaching to %04x:%04x subsystem %04x:%04x", QWZMAC_VERSION,
	    device->configRead16(kIOPCIConfigVendorID), device->configRead16(kIOPCIConfigDeviceID),
	    device->configRead16(kIOPCIConfigSubSystemVendorID),
	    device->configRead16(kIOPCIConfigSubSystemID));
#ifdef QWX_DEBUG
	/* qwx_debug=<mask of QWX_D_* from qwxvar.h> sets the trace level. */
	PE_parse_boot_argn("qwx_debug", &qwx_debug, sizeof(qwx_debug));
	QWXLOG("debug build, qwx_debug=0x%x", qwx_debug);
#endif
	if (qwz_stage_parked()) {
		QWXLOG("parked by an earlier attempt; reboot before starting again");
		return false;
	}
	qwz_compat_init();
	qwz_stage_reset();	/* each attempt starts with a clean limit flag */
	qwx_hal_gate = getMainCommandGate();
	qwz_compat_set_gate(qwx_hal_gate);
	qwz_compat_set_controller(getController());
	if (!qwz_stage_ok(1, "driver setup: task queue thread (taskq_init)"))
		return false;
	static bool taskq_ready;
	if (!taskq_ready) {	/* a retried bring-up must not start systq twice */
		taskq_init();
		taskq_ready = true;
	}

	bzero(&pa, sizeof(pa));
	pa.pa_tag = device;
	pa.pa_id = device->configRead16(kIOPCIConfigVendorID) |
	    ((pcireg_t)device->configRead16(kIOPCIConfigDeviceID) << 16);
	pa.pa_workloop = getMainWorkLoop();
	pa.pa_owner = this;
	pa.pa_controller = getController();

	/*
	 * Attach runs on the IOService start thread holding the gate, so the
	 * firmware boot can tsleep() while the workloop delivers interrupts.
	 */
	if (!qwz_stage_ok(2, "take the command gate (runAction)"))
		return false;
	ret = qwx_hal_gate->runAction(attachGated, &pa, this);
	if (ret != kIOReturnSuccess)
		return false;

	ifp = &sc->sc_ic.ic_if;
	qwx_if_start = ifp->if_start;
	qwx_if_watchdog = ifp->if_watchdog;
	ifp->if_start = qwx_if_start_wrapper;
	ifp->if_watchdog = qwx_if_watchdog_wrapper;

	snprintf(fwVersion, sizeof(fwVersion), "%s", sc->qmi_target.fw_build_id);
	QWXLOG("attached: MAC %s, firmware %s", ether_sprintf(sc->sc_ic.ic_myaddr), fwVersion);
	saveConfig();
	return true;
}

IOReturn
ItlQwx::detachGated(OSObject *, void *arg0, void *, void *, void *)
{
	ItlQwx *that = (ItlQwx *)arg0;

	QWXLOG("detach: attached %d shutdown %d parked %d", that->attached, that->shutdown, qwz_stage_parked());
	if (qwz_stage_parked() || (that->sc != NULL && that->sc->macos_fw_up)) {
		/*
		 * Parked, or the firmware is kept up (Linux model): freeing anything
		 * it may DMA into is what this avoids. Stop listening and leak it;
		 * the next boot resets the chip (qwx_pci_power_up).
		 */
		if (that->sc != NULL && !qwz_stage_parked())
			qwx_pci_macos_quiesce(that->sc);
		that->leaked = true;
		that->sc = NULL;
		that->attached = false;
		return kIOReturnSuccess;
	}
	if (that->sc != NULL) {
		if (that->attached && (that->shutdown || that->wakeNeeded))
			qwx_pci_macos_quiesced_detach(that->sc);	/* chip is off already */
		else if (that->attached)
			qwx_pci_macos_detach(that->sc);
		else
			qwx_pci_macos_free(that->sc);	/* never attached */
		that->sc = NULL;
	}
	that->attached = false;
	that->busResetNext = false;
	return kIOReturnSuccess;
}

void
ItlQwx::detach(IOPCIDevice *device)
{
	if (qwx_hal_gate != NULL)
		qwx_hal_gate->runAction(detachGated, this);
	/* Parked or left running: the bounce pools hold the firmware's CE rx buffers; qwz_compat_fini would free them. */
	if (!qwz_stage_parked() && !leaked)
		qwz_compat_fini();
}

void
ItlQwx::free()
{
	super::free();
}

/* Stop the interface: qwx_stop() also powers the chip down (qwx_core_deinit). */
static void
qwx_hal_stop(struct qwx_softc *sc)
{
	struct _ifnet *ifp = &sc->sc_ic.ic_if;

	ifp->if_flags &= ~IFF_UP;
	if (ifp->if_flags & IFF_RUNNING)
		qwx_stop(ifp);
}

IOReturn
ItlQwx::shutdownGated(OSObject *, void *arg0, void *, void *, void *)
{
	ItlQwx *that = (ItlQwx *)arg0;
	int locked;

	if (!that->attached || that->shutdown)
		return kIOReturnSuccess;
	qwz_logc("qwx: shutdown: stopping the interface\n");
	locked = rw_enter_write(&that->sc->ioctl_rwl) == 0;
	if (!locked)
		qwz_logc("qwx: shutdown: the ioctl lock stayed busy: stopping without it\n");
	qwx_hal_stop(that->sc);
	if (that->sc->macos_fw_up)
		qwx_pci_macos_quiesce(that->sc);	/* firmware left up; the next boot resets the chip */
	if (locked)
		rw_exit(&that->sc->ioctl_rwl);
	that->shutdown = true;
	qwz_logc(that->sc->macos_fw_up ?
	    "qwx: shutdown: interface stopped, interrupts off, firmware left running (power off before booting another OS)\n" :
	    "qwx: chip powered down for system shutdown\n");
	return kIOReturnSuccess;
}

/* Called from the controller's systemWillShutdown(), before IOKit stops us. */
void
ItlQwx::shutdownHardware()
{
	if (qwx_hal_gate != NULL)
		qwx_hal_gate->runAction(shutdownGated, this);
}

IOReturn
ItlQwx::enableGated(OSObject *, void *arg0, void *, void *, void *)
{
	ItlQwx *that = (ItlQwx *)arg0;
	struct _ifnet *ifp = &that->sc->sc_ic.ic_if;
	int err = 0;

	if (that->fwLost) {
		/*
		 * The chip slept with the firmware kept up, so it lost power
		 * with no teardown, and qwx_init() would take the macos_fw_up
		 * shortcut instead of booting it. Only reachable without
		 * qwx_teardown=1; with it, sleepGated powers the chip down and
		 * this flag is never set.
		 */
		QWXLOG("enable: the firmware lost power in sleep and was not torn down (qwx_teardown=1 powers the chip down instead); restart the Mac for Wi-Fi");
		return kIOReturnError;
	}
	/* What qwx_ioctl(SIOCSIFFLAGS) does when the interface goes up. */
	if (rw_enter_write(&that->sc->ioctl_rwl) != 0) {
		QWXLOG("enable: the ioctl lock stayed busy");
		return kIOReturnBusy;
	}
	ifp->if_flags |= IFF_UP;
	if (!(ifp->if_flags & IFF_RUNNING)) {
		err = qwx_init(ifp);
		if (err && !qwz_stage_parked() && !that->sc->macos_fw_up) {
			/* As qwx_attach on macOS: never leave a half-started firmware running. */
			that->sc->ops.irq_disable(that->sc);
			that->sc->ops.power_down(that->sc);
		}
	}
	rw_exit(&that->sc->ioctl_rwl);
	if (err)
		QWXLOG("init failed: %d", err);
	else
		snprintf(that->fwVersion, sizeof(that->fwVersion), "%s", that->sc->qmi_target.fw_build_id);
	return err ? kIOReturnError : kIOReturnSuccess;
}

IOReturn
ItlQwx::enable(IONetworkInterface *netif)
{
	return (attached && !shutdown) ? qwx_hal_gate->runAction(enableGated, this) : kIOReturnNotReady;
}

IOReturn
ItlQwx::disableGated(OSObject *, void *arg0, void *, void *, void *)
{
	ItlQwx *that = (ItlQwx *)arg0;

	if (rw_enter_write(&that->sc->ioctl_rwl) != 0) {
		QWXLOG("disable: the ioctl lock stayed busy");
		return kIOReturnBusy;
	}
	qwx_hal_stop(that->sc);
	rw_exit(&that->sc->ioctl_rwl);
	return kIOReturnSuccess;
}

IOReturn
ItlQwx::disable(IONetworkInterface *netif)
{
	if (shutdown)
		return kIOReturnSuccess;	/* the chip is already off */
	return attached ? qwx_hal_gate->runAction(disableGated, this) : kIOReturnNotReady;
}

/*
 * Sleep ordering (as ItlQwz): a leave-network request from airportd runs a
 * RUN -> SCAN change in the state task, a series of WMI round trips with the
 * gate released. Let in-flight state work finish before qwx_stop() sets
 * CRASH_FLUSH, so the association is torn down in order.
 */
static int
qwx_state_work(struct qwx_softc *sc)
{
	return sc->task_refs.r_refs > 1 || task_pending(&sc->init_task) ||
	    sc->ioctl_rwl.rwl_owner != NULL;
}

IOReturn
ItlQwx::sleepQuiesceGated(OSObject *, void *arg0, void *arg1, void *, void *)
{
	ItlQwx *that = (ItlQwx *)arg0;
	uint32_t maxMs = (uint32_t)(uintptr_t)arg1;
	IOWorkLoop *wl = qwx_hal_gate->getWorkLoop();
	uint64_t t0 = qwx_pm_ms();

	if (wl != NULL && wl->onThread())
		return kIOReturnSuccess;	/* the workloop thread must not wait for itself */
	/* The gate is released while asleep: the tasks need it to finish. */
	while (qwx_pm_ms() - t0 < maxMs && qwx_state_work(that->sc))
		tsleep_delay_nsec(that, 0, "qwxquiesce", MSEC_TO_NSEC(10));
	qwz_log("qwx: pm: sleep: waited %llu ms for in-flight state work%s\n",
	    qwx_pm_ms() - t0, qwx_state_work(that->sc) ? " and gave up" : "");
	return kIOReturnSuccess;
}

void
ItlQwx::sleepQuiesce(uint32_t maxMs)
{
	if (!attached || shutdown || sc == NULL || qwx_hal_gate == NULL)
		return;
	qwx_hal_gate->runAction(sleepQuiesceGated, this, (void *)(uintptr_t)maxMs);
	qwz_log_publish();
}

bool
ItlQwx::firmwareUp()
{
	return attached && !shutdown && sc != NULL &&
	    (sc->sc_ic.ic_if.if_flags & IFF_RUNNING) != 0;
}

IOReturn
ItlQwx::sleepGated(OSObject *, void *arg0, void *, void *, void *)
{
	ItlQwx *that = (ItlQwx *)arg0;
	int locked = rw_enter_write(&that->sc->ioctl_rwl) == 0;

	if (!locked)
		qwz_log("qwx: pm: sleep: the ioctl lock stayed busy: stopping without it\n");
	qwx_hal_stop(that->sc);		/* firmware stop, MHI stop, SoC reset (soft stop when kept up) */
	if (that->sc->macos_fw_up) {
		if (qwx_macos_teardown_enabled(that->sc)) {
			/*
			 * The firmware loses power in S3 either way: take it
			 * down properly, so the wake boots it again rather
			 * than finding a macos_fw_up claim it cannot honour.
			 */
			qwx_macos_hard_stop(that->sc, "pm: sleep");
			if (that->sc->macos_fw_up) {
				/* The teardown refused: fall back to today's behaviour. */
				qwx_pci_macos_quiesce(that->sc);
				that->fwLost = true;
			}
		} else {
			/* No teardown: Wi-Fi needs a restart of the Mac after wake. */
			qwx_pci_macos_quiesce(that->sc);
			that->fwLost = true;
		}
	}
	if (locked)
		rw_exit(&that->sc->ioctl_rwl);
	return kIOReturnSuccess;
}

void
ItlQwx::sleepHardware()
{
	uint64_t t0 = qwx_pm_ms();

	if (!attached || shutdown || sc == NULL || wakeNeeded) {
		qwz_log("qwx: pm: sleep: nothing to do (attached %d shutdown %d wakeNeeded %d)\n",
		    attached, shutdown, wakeNeeded);
		qwz_log_publish();
		return;
	}
	if (qwx_hal_gate->getWorkLoop() != NULL && qwx_hal_gate->getWorkLoop()->onThread()) {
		qwz_log("qwx: pm: sleep: asked on the workloop thread, which cannot wait for the teardown: leaving the chip as it is\n");
		qwz_log_publish();
		return;
	}
	qwx_hal_gate->runAction(sleepGated, this);
	saveConfig();
	wakeNeeded = true;
	qwz_log("qwx: pm: sleep: chip down in %llu ms; saved id %08x cmd %04x; full re-init on wake\n",
	    qwx_pm_ms() - t0, saved.id, saved.cmd);
	qwz_log_publish();
}

bool
ItlQwx::wakeNeedsRecovery()
{
	return attached && !shutdown && wakeNeeded;
}

void
ItlQwx::wakeComplete(bool ok)
{
	if (ok)
		wakeNeeded = false;
	busResetNext = false;
}

void
ItlQwx::requestBusReset()
{
	busResetNext = true;
}

/*
 * PCI config save/restore and link recovery across sleep, taken from ItlQwz
 * (modelled on the Linux PCI core: pcie_retrain_link and
 * pci_bridge_secondary_bus_reset). The firmware is gone after S3 either way.
 */
#define QWX_PM_PCIE_LNKCAP	0x0c
#define QWX_PM_PCIE_LNKCAP_DLLLARC	(1u << 20)
#define QWX_PM_PCIE_LNKCTL	0x10
#define QWX_PM_PCIE_LNKCTL_RL	(1u << 5)
#define QWX_PM_PCIE_LNKSTA	0x12
#define QWX_PM_PCIE_LNKSTA_LT	(1u << 11)
#define QWX_PM_PCIE_LNKSTA_DLLLA	(1u << 13)
#define QWX_PM_BRIDGE_CTL	0x3e
#define QWX_PM_BRIDGE_CTL_SBR	(1u << 6)

IOPCIDevice *
ItlQwx::parentBridge(IOService **bus)
{
	IOService *b, *p;

	*bus = NULL;
	if (pciDev == NULL || (b = pciDev->getProvider()) == NULL ||
	    (p = b->getProvider()) == NULL)
		return NULL;
	*bus = b;
	return OSDynamicCast(IOPCIDevice, p);
}

/* True when the bridge's secondary bus holds this device and nothing else. */
bool
ItlQwx::soleDeviceBehind(IOService *bus)
{
	OSIterator *it;
	OSObject *o;
	int n = 0;
	bool only = true;

	if (bus == NULL || (it = bus->getChildIterator(gIOServicePlane)) == NULL)
		return false;
	while ((o = it->getNextObject()) != NULL) {
		n++;
		if (o != pciDev)
			only = false;
	}
	it->release();
	return only && n == 1;
}

void
ItlQwx::saveConfig()
{
	UInt8 off = 0;
	uint32_t id;

	if (pciDev == NULL)
		return;
	id = pciDev->configRead32(0);
	if (id == 0xffffffffu) {	/* keep an earlier good snapshot */
		qwz_log("qwx: pm: save config: id reads ffffffff: keeping the earlier snapshot (valid %d)\n", saved.valid);
		return;
	}
	bzero(&saved, sizeof(saved));
	saved.id = id;
	/* INTx stays disabled: after a bus reset the command register is at its default (INTx on). */
	saved.cmd = pciDev->configRead16(kIOPCIConfigCommand) | kIOPCICommandInterruptDisable;
	saved.cls = pciDev->configRead32(0x0c);
	saved.bar[0] = pciDev->configRead32(kIOPCIConfigBaseAddress0);
	saved.bar[1] = pciDev->configRead32(kIOPCIConfigBaseAddress0 + 4);
	if (pciDev->findPCICapability(kIOPCIMSICapability, &off)) {
		saved.msiOff = off;
		saved.msiCtl = pciDev->configRead16(off + 2);
		saved.msiLo = pciDev->configRead32(off + 4);
		if (saved.msiCtl & 0x80) {
			saved.msiHi = pciDev->configRead32(off + 8);
			saved.msiData = pciDev->configRead16(off + 12);
		} else
			saved.msiData = pciDev->configRead16(off + 8);
	}
	off = 0;
	if (pciDev->findPCICapability(kIOPCIPCIExpressCapability, &off)) {
		saved.expOff = off;
		saved.devCtl = pciDev->configRead16(off + 8);
	}
	off = 0;
	if (pciDev->findPCICapability(kIOPCIPowerManagementCapability, &off))
		saved.pmOff = off;
	saved.msiCtl &= ~0x0001;	/* MSI stays off until qwx_pci_power_up enables it */
	saved.valid = true;
}

IOReturn
ItlQwx::wakeHardware()
{
	IOService *bus = NULL;
	IOPCIDevice *br;
	uint64_t t0 = qwx_pm_ms();
	uint32_t id, lcap = 0;
	uint16_t lsta = 0;
	UInt8 exp = 0, pm = 0;
	bool haveExp = false, dlla = false;
	bool forceSbr = busResetNext;
	const char *step = "none (config already valid)";
	int i;

	busResetNext = false;
	if (!attached || shutdown || pciDev == NULL)
		return kIOReturnNotReady;
	if (!saved.valid)
		qwz_log("qwx: pm: wake: no saved PCI state (sleep never ran?)\n");

	br = parentBridge(&bus);
	if (br != NULL && br->findPCICapability(kIOPCIPCIExpressCapability, &exp)) {
		haveExp = true;
		lcap = br->configRead32(exp + QWX_PM_PCIE_LNKCAP);
		dlla = (lcap & QWX_PM_PCIE_LNKCAP_DLLLARC) != 0;
	}
	id = pciDev->configRead32(0);
	pciDev->findPCICapability(kIOPCIPowerManagementCapability, &pm);
	qwz_log("qwx: pm: wake: dev id %08x cmd %04x bar0 %08x pmcsr %04x\n", id,
	    pciDev->configRead16(kIOPCIConfigCommand),
	    pciDev->configRead32(kIOPCIConfigBaseAddress0),
	    pm ? pciDev->configRead16(pm + 4) : 0xffff);
	qwz_log_publish();

	if (id == 0xffffffffu) {
		/* a. wait: the link may still be training */
		for (i = 0; i < 100 && id == 0xffffffffu; i++) {
			IOSleep(10);
			id = pciDev->configRead32(0);
		}
		if (id != 0xffffffffu)
			step = "wait";
	}
	if (id == 0xffffffffu && br != NULL && haveExp) {
		/* b. Retrain Link on the parent port (pcie_retrain_link) */
		uint16_t lc = br->configRead16(exp + QWX_PM_PCIE_LNKCTL);

		qwz_log("qwx: pm: wake: still down: retraining the parent link\n");
		br->configWrite16(exp + QWX_PM_PCIE_LNKCTL, lc | QWX_PM_PCIE_LNKCTL_RL);
		for (i = 0; i < 50; i++) {	/* up to 500 ms */
			IOSleep(10);
			lsta = br->configRead16(exp + QWX_PM_PCIE_LNKSTA);
			if (dlla) {
				if (lsta & QWX_PM_PCIE_LNKSTA_DLLLA)
					break;
			} else if (!(lsta & QWX_PM_PCIE_LNKSTA_LT) &&
			    pciDev->configRead32(0) != 0xffffffffu)
				break;
		}
		IOSleep(100);	/* link-up settle, as pci_bridge_wait_for_secondary_bus */
		id = pciDev->configRead32(0);
		if (id != 0xffffffffu)
			step = "retrain";
	}
	if ((id == 0xffffffffu || forceSbr) && br != NULL) {
		/* c. Secondary Bus Reset, only when this is the one device behind the port */
		if (!soleDeviceBehind(bus)) {
			qwz_log("qwx: pm: wake: SBR skipped: other devices behind the parent bridge\n");
		} else {
			uint16_t bc = br->configRead16(QWX_PM_BRIDGE_CTL);

			qwz_log("qwx: pm: wake: secondary bus reset on the parent bridge\n");
			qwz_log_publish();
			br->configWrite16(QWX_PM_BRIDGE_CTL, bc | QWX_PM_BRIDGE_CTL_SBR);
			IOSleep(2);		/* PCI_RESET_ASSERT 2 ms (>= 1 ms) */
			br->configWrite16(QWX_PM_BRIDGE_CTL, bc & ~QWX_PM_BRIDGE_CTL_SBR);
			IOSleep(100);	/* PCIE_RESET_READY: 100 ms before the first access */
			for (i = 0; i < 100; i++) {	/* up to 1 s */
				id = pciDev->configRead32(0);
				if (id != 0xffffffffu)
					break;
				IOSleep(10);
			}
			if (id != 0xffffffffu)
				step = "secondary bus reset";
		}
	}

	if (id == 0xffffffffu) {
		qwz_log("qwx: pm: wake: FAILED: device config still reads ffffffff after %llu ms\n", qwx_pm_ms() - t0);
		qwz_log_publish();
		return kIOReturnNotResponding;
	}
	if (saved.valid && id != saved.id) {
		qwz_log("qwx: pm: wake: FAILED: device id %08x is not the saved %08x\n", id, saved.id);
		qwz_log_publish();
		return kIOReturnNotResponding;
	}

	/* d. config is valid: D0 first, then restore what a power loss wipes */
	if (pm) {
		uint16_t pmcsr = pciDev->configRead16(pm + 4);

		if (pmcsr & 3) {
			pciDev->configWrite16(pm + 4, pmcsr & ~0x8003);
			IOSleep(10);
		}
	}
	if (saved.valid) {
		UInt8 off = saved.msiOff;

		if (pciDev->configRead32(kIOPCIConfigBaseAddress0) != saved.bar[0] ||
		    pciDev->configRead32(kIOPCIConfigBaseAddress0 + 4) != saved.bar[1]) {
			qwz_log("qwx: pm: wake: BAR0 lost: restoring %08x:%08x\n", saved.bar[1], saved.bar[0]);
			pciDev->configWrite16(kIOPCIConfigCommand, 0);	/* decode off while BARs move */
			pciDev->configWrite32(kIOPCIConfigBaseAddress0, saved.bar[0]);
			pciDev->configWrite32(kIOPCIConfigBaseAddress0 + 4, saved.bar[1]);
		}
		if (pciDev->configRead32(0x0c) != saved.cls)
			pciDev->configWrite32(0x0c, saved.cls);
		if (off) {
			pciDev->configWrite32(off + 4, saved.msiLo);
			if (saved.msiCtl & 0x80) {
				pciDev->configWrite32(off + 8, saved.msiHi);
				pciDev->configWrite16(off + 12, saved.msiData);
			} else
				pciDev->configWrite16(off + 8, saved.msiData);
			pciDev->configWrite16(off + 2, saved.msiCtl);	/* MSI stays off: power_up enables it */
		}
		if (saved.expOff && pciDev->configRead16(saved.expOff + 8) != saved.devCtl)
			pciDev->configWrite16(saved.expOff + 8, saved.devCtl);
		pciDev->configWrite16(kIOPCIConfigCommand,
		    saved.cmd | kIOPCICommandMemorySpace | kIOPCICommandBusMaster);
	} else {
		pciDev->configWrite16(kIOPCIConfigCommand,
		    pciDev->configRead16(kIOPCIConfigCommand) | kIOPCICommandMemorySpace |
		    kIOPCICommandBusMaster | kIOPCICommandInterruptDisable);
	}
	qwz_log("qwx: pm: wake: PCI ready (recovery step: %s) in %llu ms: id %08x cmd %04x\n",
	    step, qwx_pm_ms() - t0, pciDev->configRead32(0), pciDev->configRead16(kIOPCIConfigCommand));
	qwz_log_publish();
	return kIOReturnSuccess;
}

void
ItlQwx::awdlLane(struct qwz_awdl_lane *li)
{
	memset(li, 0, sizeof(*li));
	li->state = QWZ_AWDL_LANE_DOWN;
}

struct ieee80211com *
ItlQwx::get80211Controller()
{
	return sc ? &sc->sc_ic : NULL;
}

ItlDriverInfo *
ItlQwx::getDriverInfo()
{
	return this;
}

ItlDriverController *
ItlQwx::getDriverController()
{
	return this;
}

const char *
ItlQwx::getFirmwareVersion()
{
	return fwVersion;
}

int16_t
ItlQwx::getBSSNoise()
{
	struct ieee80211com *ic = sc ? &sc->sc_ic : NULL;

	if (!ic || ic->ic_state != IEEE80211_S_RUN || !ic->ic_bss ||
	    !ic->ic_bss->ni_chan || ic->ic_bss->ni_chan == IEEE80211_CHAN_ANYC)
		return 0;
	return getChannelNoise(ic->ic_bss->ni_chan->ic_freq);
}

/*
 * qwx does not collect per-channel noise yet (ath11k reads it from the
 * chan_info / pdev stats events); report the typical -95 dBm floor so
 * macOS computes a sane SNR rather than RSSI - 0.
 */
int16_t
ItlQwx::getChannelNoise(uint32_t frequency)
{
	(void)frequency;
	return -95;
}

bool
ItlQwx::is5GBandSupport()
{
	return true;
}

int
ItlQwx::getTxNSS()
{
	struct ieee80211com *ic = sc ? &sc->sc_ic : NULL;
	int nss = (sc && sc->num_tx_chains > 0) ? sc->num_tx_chains : 2;

	/* Spatial streams usable towards the BSS: our chains, capped by the AP. */
	if (ic != NULL && ic->ic_bss != NULL && ic->ic_bss->ni_rx_nss > 0 &&
	    ic->ic_bss->ni_rx_nss < nss)
		nss = ic->ic_bss->ni_rx_nss;
	return nss;
}

const char *
ItlQwx::getFirmwareName()
{
	return "qwx-qca6390-hw2.0";
}

UInt32
ItlQwx::supportedFeatures()
{
	return kIONetworkFeatureMultiPages;
}

const char *
ItlQwx::getFirmwareCountryCode()
{
	/* qwx keeps no regulatory country yet: the HAL's unknown sentinel lets macOS use geolocation. */
	return "ZZ";
}

uint32_t
ItlQwx::getTxQueueSize()
{
	return 256;
}

void
ItlQwx::clearScanningFlags()
{
}

IOReturn
ItlQwx::setMulticastList(IOEthernetAddress *addr, int count)
{
	return kIOReturnSuccess;
}

#ifdef AIRPORT_WCL
IOReturn
ItlQwx::setScanHomeAwayTime(uint32_t ms)
{
	if (sc == NULL)
		return kIOReturnNotReady;
	sc->sc_ic.ic_wcl_scan_away_time_ms = ms;
	return kIOReturnSuccess;
}
#endif
