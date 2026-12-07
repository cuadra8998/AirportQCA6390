# QCA6390 port: where we left off (2026-12-06)

Hand-over notes for picking the work up again. Read this first, then
[qca6390.md](qca6390.md) (build, install, stage table, crash handling).

This revision is the first one written **on the installed macOS system**, from
live diagnostics rather than from Recovery. Three bugs were found and fixed
here; several earlier hypotheses in this file turned out to be wrong and are
corrected below, with what disproved them.

## Machine

- Dell XPS 13 9310, i7-1185G7, Iris Xe. Wi-Fi: Qualcomm QCA6390 (Killer
  AX500), PCI `17cb:1101`, subsystem `1a56:a501`, soldered, at
  `PciRoot(0x0)/Pci(0x1C,0x0)/Pci(0x0,0x0)`.
- OpenCore EFI (built with OC Simplify), SMBIOS MacBookPro16,2,
  SecureBootModel Disabled (needed for WhateverXe's kexts). The EFI is on a
  **internal** EFI partition since 2026-12-06, alongside Bazzite Linux's own
  bootloader: OpenCore sits in `EFI/OC` with its own NVRAM entry
  (`efibootmgr -c -l '\EFI\OC\OpenCore.efi'`), nothing of Linux's was
  replaced, and `ScanPolicy = 0` with `HideAuxiliary = false` puts both systems
  in the one picker. Both boot. Before that it lived on a USB stick to keep the
  internal EFI untouched; that stick is still a complete, working fallback and
  is worth keeping.
- macOS **26.7.1 (25G241)** installed, dual-booting Bazzite. `check-kc-imports.py`
  now runs against 25G241's own `BootKernelExtensions.kc` and passes.
- Builds run **natively on this Mac** with the Xcode command-line tools
  (`PRODUCT=AirportQCA6390 ./build.sh`); the Linux cross-toolchain is no
  longer needed. See [Building](#building) for one gotcha.
- EFI settings that matter for Wi-Fi: [efi/README.md](efi/README.md); full
  config with serials removed: [efi/config.plist.redacted](efi/config.plist.redacted).

## What works

- AirportQCA6390.kext loads from OpenCore, firmware boots (QMI, MHI, WMI,
  HTT), networks show in the Wi-Fi menu, WPA2-Personal joins (4-way
  handshake), DHCP, web pages load.
- The link now **stays up**. Before the fixes below it died within a minute
  of login and never came back without a reboot.
- Sustained traffic works: 742 MB downloaded over 150 s with no firmware
  crash, no recovery episode, no transmit errors.
- Firmware crash capture: on RDDM the driver saves the 3.8 MB dump as the
  I/O Registry property `QwxRDDM`, logs the assert text, and **holds**
  (no automatic chip reset; `qwx_recover=1` restores the old automatic
  restart).

## Fixed on this branch (`fix/vdev-scan-race`)

All three were found from the `QwzMacLog` ring and the `debug.qwz.*` sysctls on
the installed system, and all three were verified by rebooting with the new
kext and re-measuring.

### 1. vdev re-create racing the first scan — `e89c592`

**This was the real cause of "Wi-Fi dies after a little bit".**

macOS applies a Private Wi-Fi Address (MAC randomization) about 15 s after the
driver registers, and delivers it as an interface **down/up**. The down path,
`qwx_macos_soft_stop()`, cleared `sc->scan.state` by hand with no `wakeup()`.
Two things went wrong at once:

- the firmware was left scanning on vdev 0 while the interface-up path deleted
  and re-created that vdev, and
- `qwx_mac_scan_start()` stayed asleep on `&sc->scan.state` forever.

The visible sequence in the log: `tx credits timeout` 13.2 s later (nested
5 s + 5 s + 3 s waits), then `vdev re-create failed: 35` (EAGAIN), misread by
the HAL as `firmware alive 0`, then five recovery attempts — none of which can
succeed, because `ItlQwx::enableGated` refuses on `fwLost` ("QCA6390 teardown
not ported") — ending in `GIVEN UP`.

The fix adds `qwx_macos_scan_settle()`, called before the vdev delete on an
address change and at the top of `qwx_macos_soft_stop`: it waits out a
`STARTING` scan, aborts a `RUNNING` one, and only forces the state idle as a
last resort — with a `wakeup()` in every path.

### 2. NULL dereference in the monitor status ring — `09249a1`

**This corrects an earlier claim in this file.** The monitor status ring was
listed as "ruled out (never configured)". It is configured enough to panic:
`qwx_dp_rxdma_buf_ring_free()` sets `rx_data = NULL`, `bufs_max = 0` and marks
every slot free, and while `qwx_dp_rxbufs_replenish()` guards against that,
`qwx_dp_rx_alloc_mon_status_buf()` did not. `qwx_next_free_rxbuf_idx()`
returned 0 and the code read `rx_data->m` off address 0 — matching the kernel
panic exactly (`CR2: 0x0`, `RAX: 0x0`, faulting RIP in that function +0xff).

This panic was **downstream** of the crash/recovery teardown that bug 1 caused,
not a cause of the dying link. With bug 1 fixed, the path is not entered.

The fix guards the allocator on `rx_data == NULL`, `bufs_max == 0`,
`macos_fw_crashed` and `ATH11K_FLAG_CRASH_FLUSH`, turns a release-mode-only
`KASSERT` on the DMA map into a real error path, and returns early from
`qwx_dp_rx_reap_mon_status_ring()` on a freed ring.

### 3. The tx ring was treated as a FIFO — `ce31584`

**This was the cause of "Wi-Fi is slow".**

Transmit completions arrive by `msdu_id` out of the WBM ring, so slots free
**out of order**. `qwx_tx()` only probed `tx_ring->data[tx_ring->cur]`; that one
slot was routinely still in flight while the other 511 entries of the ring were
empty. Worse, no ring-full path set `sc->qfullmsk`, so there was no
back-pressure: `qwx_start()` dropped the frame, dequeued the next one and
dropped that too.

The fix scans forward for any free slot, sets `qfullmsk` on all three ring-full
paths, and makes `qwx_start()` call `ifq_set_oactive()` and stop dequeuing
instead of draining the send queue into the floor.

Measured on the same AP, before (`0c9c8f4`) and after (`ce31584`):

| Metric | Before | After |
|---|---|---|
| `tx full` events | 1284 | **0** (over 291,160 frames sent) |
| `tx not-acked` | 4.35% (42581/978106) | **1.70%** (4940/291160) |
| `if_oerrors` per 5 s window | bursts of 238–499 | **0** (0 of 9 windows) |
| 100 MB download | 27.6 Mbit/s | **55.8 Mbit/s** |
| 150 s sustained download | 10.8 Mbit/s (203 MB) | **39.6 Mbit/s** (742 MB) |
| RTT to the AP, p50 / p90 / max | 62 / 1322 / 4909 ms | 19 / 208 / 1428 ms |
| `debug.qwz.state` | `GIVEN_UP episodes=5 fails=5` | `UP episodes=0 fails=0` |

Only `full` and `oerrors` are fixed directly by this patch. `not-acked` is an
air-side TQM status; it roughly halved as a second-order effect of no longer
flooding the ring.

## Open problems (in priority order)

### 1. Chip teardown: done, on by default since 2026-12-06 (was the top problem)

**Fixed.** Kept here because the reasoning matters for the rest of the file.
The teardown is on by default; `qwx_teardown=0` restores the old behaviour.

What the boot proved, with `qwx_teardown=1`:

- The teardown runs end to end and **does not freeze**: every step logged, chip
  down in 193 ms the first time and 197 ms the second. The `qwz_stage=15`
  freeze that made this port adopt the Linux model did not reproduce.
- The recovery engine recovers for the first time: `engine: recovered in 984 ms
  (attempt 1)`, `debug.qwz.state` `UP episodes=1 fails=0`. The same boot would
  previously have burned five attempts in 0 ms each and ended in `GIVEN UP`.
- Wi-Fi off/on works: a full cold re-init through every stage (9 chip reset,
  10 MHI, 11 DP REO, 12 WMI init, 13 HTT, 14 pdev create, 17 interface start)
  in 802 ms, from a `networksetup -setairportpower` toggle.

So item 1 is no longer the blocker. Log: `logs/` (saved as
`qwzmaclog-teardown-boot.txt`).

What the gap is. This port follows ath11k's Linux model: the firmware boots
once at attach and is kept up, and interface down only stops the interface
(`qwx_macos_soft_stop`). Nothing can then get rid of a firmware that has lost
power or has to be restarted, because `qwx_init()` sees `macos_fw_up` and takes
a shortcut past the firmware boot. So the HAL refuses instead, and the shared
recovery engine cannot win: its restart runs
`chipDown` -> `ItlQwx::sleepGated`, which sets `fwLost`, and then
`enableGated` refuses on exactly that flag. The five `recovery failed (restart
failed)` attempts in the log are that loop, not a hardware problem.

The pieces for a real teardown were already in the tree: `qwx_core_deinit()`
does the QMI firmware stop, CE stop, WMI detach, pdev destroy, MHI stop and SoC
reset, and the crash path already calls it. What was missing was any path that
reaches it while the firmware is up, which is what `qwx_macos_hard_stop()` now
adds.

Why it is opt-in. Powering a live firmware down **froze this machine** once,
at attach with `qwz_stage=15`, which is why the Linux model was adopted in the
first place. No log of that freeze was ever captured, because
`qwx_macos_crash_step()` only logs while a crash is being handled, so the
teardown ran silently on every other path. That is now fixed: the step lines
are emitted for any teardown (tagged `teardown step`), `qwx_core_stop` is
broken out into its five steps, and the previously unlabelled
`sc->ops.power_down` inside `qwx_core_deinit` has a line of its own. A freeze
should now name the step that started it.

The teardown is reached by three paths, all through `chipDown` ->
`sleepHardware`: Wi-Fi off/on, a firmware restart (the recovery engine), and
system sleep. The first two are proven; **system sleep has never been tried**,
and `pmset -a sleep 0` is still the advice. If anything there hangs, the
`teardown step:` lines in the log ring name the step that started last, and
they are published as they are written, so they survive a freeze
(`ioreg -l -w0 -r -k QwzMacLog`).

Not yet done: the `was_running` branch of `qwx_macos_hard_stop()` is unreachable
today (every caller stops the interface first), and `qwx_init_task`'s crash
branch calls `qwx_core_deinit()` without clearing `pdevs_active`, which
`qwx_stop()` does -- a latent bug in the existing crash path, fixed only inside
the new function.

### 2. A successful recovery was never announced to airportd (fixed, untested)

Why the teardown boot showed an empty Wi-Fi menu. **Not caused by the
teardown** -- a pre-existing race that only became reachable once a recovery
could succeed at all.

The diagnosis, from the timestamps. airportd does not scan on its own: it waits
for a `DriverAvailable` message, then starts its scan loop. A healthy boot
(`logs/qwx-log-10-assoc-discarded.txt`):

```
20.335 wcl: event DRIVER_READY (mac_reconfig 0)   <- real; DriverAvailable posted
25.235 wcl: event DRIVER_READY (mac_reconfig 1)   <- the private-address change, swallowed
29.160 WCL scan req #1                            <- airportd starts scanning
```

The teardown boot, after the engine recovered the chip:

```
30.920 pm: wake: SUCCESS                          <- bring-up succeeded
       (no DRIVER_READY with mac_reconfig 0 anywhere)
30.950 wcl: event DRIVER_STOPPED (mac_reconfig 1)
31.009 wcl: event DRIVER_READY   (mac_reconfig 1) <- swallowed
       ... no scan request at all until 409 s
```

`consumeMacReconfiguration()` deliberately swallows the DRIVER_STOPPED /
DRIVER_READY pair of a private-address application, because that is an internal
MAC operation and not an adapter reset. But `ic_wcl_mac_reconfig` is a single
bool with no owner: macOS re-applies the private address the moment the
interface is back, so it was set **before** the recovery own READY was
delivered, and the recovery READY was consumed as the address change own.
airportd was never told the adapter had come back, so it never scanned again.

That also explains why a manual Wi-Fi off/on fixed it: that produces a real
`DRIVER_READY (mac_reconfig 0)`, and the first scan request followed 28 s later
-- the same cadence as the 8.8 s on the archived healthy boot, so the delay from
notification to first scan is airportd own, not a fault.

The fix adds `ic_wcl_chip_restart`, which the engine sets around its bring-up to
claim the READY that bring-up will produce. When a READY arrives with both flags
set, WCL retires the pending reconfiguration and **still** posts
DriverAvailable. `tests/test_interface_recovery.py` covers the flag being
cleared again. Not yet proven on hardware: the boot that carried it did not fire
the race (`episodes=0`, no teardown lines at all), which is why the forced
restart below exists.

**Nothing could start the engine on demand on this chip.** `ItlQwx` overrides
neither `declareDead()` nor `faultPending()` -- both keep the no-op defaults in
`include/HAL/ItlHalService.hpp` -- and `qwz_sysctl_set_inject()` is called only
from `ItlQwz.cpp`, so `debug.qwz.inject` answers `ENXIO` on an AirportQCA6390
load. `debug.qwz.recover=2` reaches `m0Sysctl`, but its branches all require a
pending fault, a chip that is down, or `interfaceNeedsRecovery()` (IFF_UP
without IFF_RUNNING), so on a healthy chip it does nothing. The only thing that
had ever started the engine here was a genuine interface-init failure, i.e. the
vdev race itself -- which fires on some boots and not others.

So `debug.qwz.recover=3` was added: it sets `engForce` and requests
`kEngInterface`, and `engineRun()` accepts the request on a healthy interface
when that flag is set (cleared on the same run, so one restart per request).
Test scaffolding, chip-independent, and the normal paths are untouched:

```sh
sudo sysctl debug.qwz.recover=3      # one forced firmware restart
sysctl debug.qwz.state               # episodes should go up, state UP
```

Expect the chip back in about a second and the rejoin 10 to 30 s later: the
rejoin is airportd-paced, since every `DRIVER_STOPPED` wipes `ic_psk` and the
PMKSA, so the driver cannot rejoin by itself. An empty menu and no rejoin after
a minute means the notification fix is still wrong, and the log distinguishes
the cases: `DRIVER_READY of a chip restart kept` (the fix firing) against
`treated as internal (address application): airportd is not notified` (the
swallow).

### What the forced restart proved (2026-12-06, log `logs/qwzmaclog-forced-restart.txt`)

**The teardown and the recovery work, from a live association, and macOS
reconnects on its own.** From `RUN`:

```
303.505  sysctl debug.qwz.recover=3 received
303.506  pm: ==== firmware dead: interface down, chip power-down ====
303.535  teardown step: interface already stopped: deinit only
         ... every step: QMI firmware stop, flush rx rings, CE stop, WMI
             detach, REO cleanup, pdev destroy, force wake, MSI off,
             MHI reset, chip reset
303.742  teardown step: chip is down                 (237 ms, no freeze)
304.543  wcl: event DRIVER_READY (mac_reconfig 0)
304.544  engine: recovered in 1039 ms (attempt 1)
314.696  WCL join start #2 ... key len 32            (airportd, keychain key)
317.806  join: state ASSOC -> RUN
```

`debug.qwz.state`: `UP episodes=1 given_up=0 fails=0`, and the interface was
back with its address and default route. 14 s end to end.

**The notification fix was NOT exercised, so it stays unproven.** The
recovery own `DRIVER_READY` arrived at 304.543 with `mac_reconfig 0`, and the
address application only began 32 ms later, at 304.575. Nothing was swallowed,
`DriverAvailable` was posted on the ordinary path, and the
`ic_wcl_chip_restart` branch never ran (no `chip restart kept` line in the
log). The race needs the address application to land in the few tens of
milliseconds *before* the READY, which is not controllable from outside.

**A refinement the new log line gave for free: a swallowed READY is not always
fatal.** At 43.4 s on the same boot both the `DRIVER_STOPPED` and the
`DRIVER_READY` of an address application were swallowed, and `WCL join start
#1` fired immediately afterwards on the same thread -- `resumeWCLJoin()`
replaying a *deferred* join. So the empty-menu failure needs **both** a
swallowed READY **and** no deferred join to replay. That is why the earlier
boot died there and this one did not, and it narrows where the fix matters.

Proving it deliberately would need a test-only knob that holds the recovery
READY long enough for the address application to land first.

A loose end seen in the same reports and not explained: `rx buffers: 2020 of
4096 slots unposted` after a re-init, where a first boot shows `0 of 4096`.
Scan beacons arrive over WMI management rx, not this ring, so it is not the
cause of the empty menu, but half the rx ring not being re-posted after
`qwx_dp_free()` and re-allocation is worth a look -- including whether the NULL
guard from `09249a1` (`rx_data == NULL || bufs_max == 0`) latches off a ring the
re-init means to bring back.

### 3. The vdev/scan race is not eliminated

`e89c592` made it rarer, not impossible. On the teardown boot it fired again at
22.8 s: `interface down: settling a starting scan first` ran and the scan did
reach IDLE within 31 ms, but the vdev re-create that followed still ended in
`tx credits timeout` -> `failed to set vdev 0 tx encap mode: 35` ->
`vdev re-create failed: 35`. So the settle is not the whole fix; the firmware
stops granting WMI tx credits for another reason. The earlier `UP episodes=0`
reading meant the race had not fired on that boot, not that it could not.

With the teardown enabled this is survivable (the engine recovers in under a
second); without it, it is still the "Wi-Fi dies" path.

### 4. Firmware crash under sustained traffic: did not reproduce in a 30-minute soak

- The assert was always the same: `Asserted in:0x104b8a8:0x16d5ef0, line#494`,
  file `cmnos_thread.c` (the firmware's scheduler), in every crash with a dump
  (logs 15-19); no public report found.
- **Soak, 2026-12-06 (`logs/soak-2026-12-06.log`): 30 minutes, 15.42 GB
  received at a 68.1 Mbit/s mean, two parallel streams. Nothing moved.** Zero
  `ierrs`, zero `oerrs`, zero TCP retransmits, `debug.qwz.state` never left
  `UP dead=0 episodes=0 fails=0`, no `QwxRDDM` property, and the link stayed
  `active` throughout. Per-minute throughput ran 45-87 Mbit/s with a soft patch
  around minute 14-18 that recovered on its own and produced no errors.
- That is 20x the previous longest clean run (742 MB) and far past the few
  minutes that used to be enough to crash it. It is strong evidence the tx-ring
  fix removed the trigger, but still not a proof: the assert was always in the
  firmware's own scheduler, and a trigger that needs a particular AP, rate or
  traffic shape could simply be absent here. Treat the crash as probably fixed
  and keep the RDDM capture in place.
- Before the assert the AP used to drop from HT MCS3 2-stream 40 MHz to
  MCS0-1 1-stream 20 MHz with loaded latency rising: the chip stopped
  receiving well before the firmware gave up.
- **Ruled out, with what disproved it:** STA power save (the driver disables
  it; net80211 never sets the PM bit); rx block-ack (`qwx_noba=1` refused every
  ADDBA and it still crashed); host rx buffer refill (`0 of 4096 slots
  unposted`, and on the fixed build `refill shortfalls: mbuf 0 cluster 0
  dma-map 0 ring 0` over 3.48 M frames with 0 drops, which also disposes of the
  mbuf/2 KB-cluster exhaustion theory); CE/WMI ring leaks (the 20 s ring report
  stays flat); interrupt storms (16–74 handler runs/s against the
  `QWX_IA_STORM` threshold of 20,000).
- **No longer ruled out:** the monitor status ring. See fix 2 above — it was
  panicking, not idle.
- Not yet looked at: HTT/PPDU stats the firmware may expect the host to drain,
  REO queue/timeout configuration against Linux, and a command-by-command
  comparison of WMI/HTT setup against Linux ath11k for QCA6390.

### 5. Download 68 Mbit/s sustained (Linux on the same machine: ~110)

Roughly 2x better than before fix 3 and now about 1.6x short of Linux.

- Best measurement to date, from the soak: **68.1 Mbit/s mean over 30 minutes**
  on 5 GHz channel 149 at 40 MHz, two parallel streams, 15.42 GB with no errors.
- **New lead: the limit looks per-flow, not per-radio.** Two streams sustained
  68 Mbit/s where a single stream sustained 39.6 Mbit/s over 150 s earlier the
  same day. The bands differ between those two runs (the earlier one was not on
  channel 149), so this is suggestive rather than conclusive. The clean test is
  cheap and has not been run: same association, one stream against four, a few
  minutes each. If four flows beat one by that margin, the ceiling is in
  per-flow behaviour — aggregation, the per-peer rate table, or how qwx feeds
  one TID — and not in the radio.

- **The old hypothesis in this file was wrong.** It blamed a small TCP receive
  window advertised by macOS. The `tcp out` lines show macOS autotuning the
  window up to 4095 KB (`net.inet.tcp.doautorcvbuf=1`,
  `autorcvbufmax` well above the BDP here), so the window is not the limit.
- `netstat -s -p tcp` shows 0 retransmits, 0 out-of-order, 0 duplicates. The
  driver drops nothing on rx.
- What is left: **rate control.** Under load the link sits at HT MCS3-4 where
  Linux reaches the top of the HT range, and p90 RTT is still 208 ms, so there
  is queueing somewhere. Read `nss-field` under load, not idle — idle it reads
  1 stream, loaded it is 2 (`nss-field 0 97 19617 0`).
- `IOLinkSpeed` and `Opkts` used to lie (a hardcoded `54000000`, and a
  transmit count that nothing incremented). Both are fixed: the link speed now
  comes from `getRATE()` and is refreshed from the 1 s watchdog whenever it
  moves, and `qwx_start()` counts frames it hands to the hardware.

### 6. Multi-MSI is blocked by IOKit, not unimplemented

**This corrects an earlier reading of this file and of
[qca6390.md](qca6390.md).** `pci_intr_enable_msivec()` in
`qwz/qwz_compat.cpp` returns `EOPNOTSUPP`, which reads like work not yet done.
It cannot be done as things stand:

- macOS exposes exactly **one** messaged interrupt index for this device
  (`IOInterruptSpecifiers = (<1300000007000000>,<0a00000000000100>)`, controllers
  `io-apic-0` and `IOPCIMessagedInterruptController`), so there is no second
  vector to hand out.
- MacKernelSDK exposes no block-MSI allocation API, so a kext cannot ask for
  the 32 vectors `qwx_msi_config` wants for QCA6390_HW20 (MHI 3, CE 10, WAKE 1,
  DP 18).

So `sc->num_msivec` falls back to 1 and qwx runs its one-MSI path (the same one
OpenBSD machines without multi-MSI use). This is also **not** the throughput
limit: handler runs peak at 74/s. Do not spend time here expecting speed.

### 7. Later

- 802.11ac/ax (the link is 11n: the OpenBSD qwx base only does HT).
- Sleep/wake (unsupported: keep `pmset -a sleep 0`). Blocked on item 1.
- WPA3 / SAE (off: not verified for qwx).
- Linux warm reboot after macOS sometimes finds the chip still running
  (a cold boot fixes it).
- Check the driver against the installed macOS build's IO80211 ABI
  (`tools/abi/kc_vtables.py`, `tools/linuxbuild/check-kc-imports.py`)
  before trusting it on a new build.

## Building

Natively on the Mac with the Xcode command-line tools:

```sh
cd wifi
PRODUCT=AirportQCA6390 ./build.sh    # -> build/AirportQCA6390.kext
```

Two things that cost time:

- **`rm -rf build` before a rebuild you intend to compare.** `touch`ing a
  source and rebuilding does not recompile the object that embeds
  `GIT_COMMIT`, so the version string stays stale and the binary can come out
  byte-identical.
- The hex in the build output (and in `IO80211DriverVersion`) is a **SHA-256
  prefix of the binary** (`build.sh:91`), not a commit id.
- `check-kc-imports.py` exits **72** if `$KEXTTOOLS/bin/x86_64-apple-darwin-nm`
  is a symlink to `/usr/bin/nm`: Apple's `nm` dispatches on `argv[0]`. Use a
  wrapper that `exec`s `/usr/bin/xcrun llvm-nm "$@"`. The script should grow an
  `xcrun llvm-nm` fallback on macOS.

Install: replace `EFI/OC/Kexts/AirportQCA6390.kext` in the EFI partition and
reboot. Firmware: `firmware-qca6390/fetch-firmware.sh` (linux-firmware,
checked against SHA256SUMS).

## Saving the driver log

```sh
sysctl debug.qwz.publish=1; ioreg -l -w0 -r -k QwzMacLog > qwx-log.txt
ioreg -l -w0 -r -k QwxRDDM > qwx-rddm.txt   # only after a firmware crash
sysctl debug.qwz.state                      # UP / GIVEN_UP, episodes, fails
```

The ring is the `"QwzMacLog"` property (one string, `\n` separated). The
logs in [logs/](logs/) are those rings extracted, with MAC addresses replaced
by `<mac>` and raw frame hex dumps removed:

| Log | What it shows |
| --- | --- |
| 2-5 | bring-up stages (WMI ready, stage 12-14) |
| 6 | first scan results |
| 7-13 | join debugging: aborts, assoc not acked / discarded, rx ENOMEM |
| 14 | first working connection, first crash (no dump) |
| 15 | first crash dump (`cmnos_thread.c:494`) |
| 16 | 20 s ring report, crash after fast.com |
| 17 | `qwx_noba=1`: block-ack refused, still crashed |
| 18 | rx refill fix: still crashed, 0 slots unposted |
| 19 | rx PHY rates: HT MCS3 2ss 40 MHz, collapse before the crash |

Crash dumps (`qwx-rddm*.txt`) are not in the repository: firmware memory can
hold key material.

## Boot-args used by the driver

| Boot-arg | Effect |
| --- | --- |
| `qwz_console=1` | driver lines on the verbose console |
| `qwz_stage=N` | stop bring-up after stage N |
| `qwx_poll=1` | poll mode instead of MSI |
| `qwx_recover=1` | restart crashed firmware automatically (default: hold) |
| `debug.qwz.recover=3` | (sysctl, not a boot-arg) force one firmware restart on a healthy chip, to exercise the recovery path |
| `qwx_teardown=0` | keep the firmware up when it must go away (Wi-Fi off, sleep, a firmware restart) instead of powering the chip down: the pre-2026-12-06 behaviour, where Wi-Fi needs a restart of the Mac afterwards. The teardown is on by default |
| `qwx_noba=1` | refuse receive block-ack |
| `-qwxoff` | do not attach AirportQCA6390 |

## Where things are

- Repository branch `fix/vdev-scan-race` on this fork; remotes `mine` (this
  GitHub repo) and `origin` (upstream Marc051297/WCN7850-macOS). Development
  now happens on the Mac itself.
- Linux kext toolchain (no longer needed, kept working): distrobox
  `kextbuild`, tools in `~/.local/kexttools` (recreate with
  `tools/linuxbuild/setup-toolchain.sh`).
- Kernel collections for the ABI checks: `wifi/deps/kc/` (git-ignored).
- The internal EFI partition: `EFI/OC` (OpenCore, the real config with
  serials) next to Bazzite's bootloader. Its config has since diverged from the
  USB one (it also carries `revpatch=cpuname,sbvmm`, `alcid=99` and `-tgldmic`),
  so a change on one does not follow to the other.
- The USB stick: the previous OpenCore EFI, kept as a fallback, plus the raw
  logs `qwx-log-*.txt`, `qwx-rddm*.txt` and `opencore-internal-efi-plan.md` on
  its data partition.
