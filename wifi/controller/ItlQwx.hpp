/*
 * ItlQwx - itlwm HAL for the Qualcomm QCA6390 (ath11k), driving OpenBSD's qwx(4).
 *
 * Modelled on ItlQwz (the WCN7850 HAL) without its recovery engine, monitor
 * capture and AWDL lane: those reach into ath12k-specific parts of qwz. The
 * AWDL entry points AirportItlwm calls exist here and answer "not supported",
 * so the airport layer builds unchanged (AirportItlwmV2.hpp names this class
 * ItlQwz when AIRPORT_HAL_QWX is defined).
 *
 * Every call into qwx runs holding the workloop's command gate, which stands
 * in for OpenBSD's kernel lock (see qwz_compat.h).
 *
 * GPL-2.0-or-later (see LICENSE).
 */
#ifndef ItlQwx_hpp
#define ItlQwx_hpp

#include <HAL/ItlHalService.hpp>
#include <HAL/ItlDriverInfo.hpp>
#include <HAL/ItlDriverController.hpp>
#include "qwz_awdl.h"	/* the AWDL lane types AirportItlwm's interface uses */

struct qwx_softc;

class ItlQwx : public ItlHalService, ItlDriverInfo, ItlDriverController {
	OSDeclareDefaultStructors(ItlQwx)

public:
	static bool qwx_match(IOPCIDevice *device);
	/* IOPCIEDeviceWrapper calls the HAL's matcher by this name. */
	static bool qwz_match(IOPCIDevice *device) { return qwx_match(device); }

	/* ItlHalService */
	bool attach(IOPCIDevice *device) override;
	void detach(IOPCIDevice *device) override;
	IOReturn enable(IONetworkInterface *netif) override;
	IOReturn disable(IONetworkInterface *netif) override;
	struct ieee80211com *get80211Controller() override;
	ItlDriverInfo *getDriverInfo() override;
	ItlDriverController *getDriverController() override;
	void free() override;
	bool initWithController(IOEthernetController *controller, IOWorkLoop *workloop, IOCommandGate *commandGate) override;
	void shutdownHardware() override;
	void sleepQuiesce(uint32_t maxMs) override;
	bool firmwareUp() override;
	void sleepHardware() override;
	bool wakeNeedsRecovery() override;
	IOReturn wakeHardware() override;
	void wakeComplete(bool ok) override;
	void requestBusReset() override;
#ifdef AIRPORT_WCL
	IOReturn setScanHomeAwayTime(uint32_t ms) override;
#endif

	/* ItlDriverInfo */
	const char *getFirmwareVersion() override;
	int16_t getBSSNoise() override;
	int16_t getChannelNoise(uint32_t frequency) override;
	bool is5GBandSupport() override;
	int getTxNSS() override;
	const char *getFirmwareName() override;
	UInt32 supportedFeatures() override;
	const char *getFirmwareCountryCode() override;
	uint32_t getTxQueueSize() override;

	/* ItlDriverController */
	void clearScanningFlags() override;
	IOReturn setMulticastList(IOEthernetAddress *addr, int count) override;

	/* AirportItlwm's AWDL calls (AirDrop): not supported on this chip yet. */
	void setAwdlRx(void (*fn)(void *, const uint8_t *, size_t, int, uint32_t, uint32_t, uint32_t), void *arg) { (void)fn; (void)arg; }
	int awdlTx(const uint8_t *frame, size_t len) { (void)frame; (void)len; return ENOTSUP; }
	void setAwdlDataRx(void (*fn)(void *, const uint8_t *, size_t, int), void *arg) { (void)fn; (void)arg; }
	int awdlPeerAdd(const uint8_t *mac) { (void)mac; return ENOTSUP; }
	void setAwdlAddress(const uint8_t *mac) { (void)mac; }
	uint32_t awdlPeerGeneration() { return 0; }
	int awdlDataTx(const uint8_t *frame, size_t len) { (void)frame; (void)len; return ENOTSUP; }
	int awdlDataTxEx(const uint8_t *frame, size_t len, uint32_t cookie) { (void)frame; (void)len; (void)cookie; return ENOTSUP; }
	void setAwdlTxDone(qwz_awdl_txdone_fn fn, void *arg) { (void)fn; (void)arg; }
	void awdlLane(struct qwz_awdl_lane *li);

private:
	static IOReturn attachGated(OSObject *owner, void *arg0, void *arg1, void *, void *);
	static IOReturn detachGated(OSObject *owner, void *arg0, void *, void *, void *);
	static IOReturn enableGated(OSObject *owner, void *arg0, void *, void *, void *);
	static IOReturn disableGated(OSObject *owner, void *arg0, void *, void *, void *);
	static IOReturn shutdownGated(OSObject *owner, void *arg0, void *, void *, void *);
	static IOReturn sleepQuiesceGated(OSObject *owner, void *arg0, void *arg1, void *, void *);
	static IOReturn sleepGated(OSObject *owner, void *arg0, void *, void *, void *);

	/*
	 * The softc exists from initWithController() on, so get80211Controller()
	 * is always valid (the native Wi-Fi layer sets ic_event_handler before
	 * attach); attached says whether the hardware is behind it.
	 */
	struct qwx_softc *sc;
	bool attached;
	bool shutdown;		/* shutdownHardware() ran: the chip is already off */
	bool wakeNeeded;	/* the chip was powered down for sleep: full re-init on wake */
	bool busResetNext;	/* requestBusReset(): the next wakeHardware() also does an SBR */
	bool fwLost;		/* slept with the firmware kept up (Linux model): it lost power; a restart is needed */
	bool leaked;		/* detached with the firmware running: its memory was left allocated */
	char fwVersion[64];

	/* System sleep/wake: PCI config saved at sleep, restored on wake (as ItlQwz). */
	IOPCIDevice *pciDev;
	struct {
		bool valid;
		uint32_t id;
		uint16_t cmd;
		uint32_t cls;		/* config 0x0c */
		uint32_t bar[2];	/* BAR0 (64-bit memory BAR) */
		uint8_t msiOff, expOff, pmOff;
		uint16_t msiCtl, msiData, devCtl;
		uint32_t msiLo, msiHi;
	} saved;
	IOPCIDevice *parentBridge(IOService **bus);
	bool soleDeviceBehind(IOService *bus);
	void saveConfig();
};

#endif /* ItlQwx_hpp */
