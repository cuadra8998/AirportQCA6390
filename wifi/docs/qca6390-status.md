# QCA6390 port: where we left off (2026-12-06)

Hand-over notes for picking the work up again, written right before the
first macOS install on the XPS 13 9310. Read this first, then
[qca6390.md](qca6390.md) (build, install, stage table, crash handling).

## Machine

- Dell XPS 13 9310, i7-1185G7, Iris Xe. Wi-Fi: Qualcomm QCA6390 (Killer
  AX500), PCI `17cb:1101`, subsystem `1a56:a501`, soldered, at
  `PciRoot(0x0)/Pci(0x1C,0x0)/Pci(0x0,0x0)`.
- OpenCore EFI (built with OC Simplify), SMBIOS MacBookPro16,2,
  SecureBootModel Disabled (needed for WhateverXe's kexts).
- Tested so far only in macOS Recovery 26.6.2 (25G83), booted from the USB
  stick. Development host: Linux (Fedora atomic), kexts cross-built there.
- Next: macOS **26.7.1 (25G241)** installed from an offline installer, with
  AirportQCA6390 enabled. 25G241's IO80211 vtables match 25G83 slot for slot
  (checked with `tools/abi/kc_vtables.py`); the import check
  (`check-kc-imports.py`) has only been run against 25G83.
- EFI settings that matter for Wi-Fi: [efi/README.md](efi/README.md); full
  config with serials removed: [efi/config.plist.redacted](efi/config.plist.redacted).

## What works

- AirportQCA6390.kext loads from OpenCore, firmware boots (QMI, MHI, WMI,
  HTT), networks show in the Wi-Fi menu, WPA2-Personal joins (4-way
  handshake), DHCP, web pages load (Safari, fast.com).
- Firmware crash capture: on RDDM the driver saves the 3.8 MB dump as the
  I/O Registry property `QwxRDDM`, logs the assert text, and **holds**
  (no automatic chip reset; `qwx_recover=1` restores the old automatic
  restart).

## Open problems (in priority order)

### 1. Firmware crash under sustained traffic

- Always the same assert: `Asserted in:0x104b8a8:0x16d5ef0, line#494`, file
  `cmnos_thread.c` (the firmware's scheduler), in every crash since dumps were captured (logs 15-19); no public
  report found.
- Trigger: sustained traffic (repeated fast.com runs). Idle never crashed.
- About 20 s before the assert the AP drops from HT MCS3 2-stream 40 MHz to
  MCS0-1 1-stream 20 MHz, and loaded latency rises (144 ms): the chip
  stops receiving well before the firmware gives up (the user notices a
  slowdown).
- **Ruled out:** STA power save (driver disables it; net80211 never sets
  the PM bit), monitor status ring (never configured), rx block-ack
  (`qwx_noba=1` refused every ADDBA and it still crashed), host rx buffer
  refill (log shows `0 of 4096 slots unposted`, no allocation failures;
  the host ring near empty under load is the firmware pulling buffers into
  its two 2048-entry rx_mac_buf rings), CE/WMI ring leaks (ring report
  every 20 s stays flat), interrupt storms.
- Not yet looked at: tx side under upload (one crash came 4 s after ~2000
  tx frames/s, fast.com upload), HTT/PPDU stats the firmware may expect the
  host to drain, REO queue/timeout configuration vs Linux, comparing every
  WMI/HTT setup command against Linux ath11k for QCA6390.
- Wi-Fi off/on after a crash **freezes the machine** (teardown path). The
  `crash step:` lines say which step, but no log of that has been saved yet.

### 2. Download ~5 Mbit/s (Linux on the same machine: ~110)

- fast.com: download 5 Mbit/s, upload **21** Mbit/s, latency unloaded
  16 ms / loaded 20 ms. `netstat -s -p tcp`: 0 retransmits, 0
  out-of-order, 0 duplicates. Ping to the router 2-5 ms.
- PHY rate is fine (HT MCS3, 2 streams, 40 MHz, ~120 Mbit/s), driver
  drops nothing, about one received frame per frame sent.
- So: download-only, no loss, no queueing delay. Current hypothesis: a small
  TCP **receive window** advertised by macOS. Commit 88ef28c logs it
  (`tcp out in 5 s: ... window ...`), together with the net80211 drop
  counters (`net80211 in 5 s:`, commit 0ebc8bb). **Not run yet**: the
  next test is one fast.com run and saving the log.

### 3. Later

- 802.11ac/ax (link is 11n now: the OpenBSD qwx base only does HT).
- Sleep/wake (unsupported: keep `pmset -a sleep 0`).
- Linux warm reboot after macOS sometimes finds the chip still running
  (cold boot fixes it).
- Check the driver against the installed macOS build's IO80211 ABI
  (`tools/abi/kc_vtables.py`, `tools/linuxbuild/check-kc-imports.py`)
  before trusting it on a new build.

## Next steps after macOS is installed

1. Confirm the build (About This Mac → click the version; expect 25G241).
   Copy `/System/Library/KernelCollections/BootKernelExtensions.kc` and run
   `tools/linuxbuild/check-kc-imports.py <kc> <kext>` against it.
2. `sudo pmset -a sleep 0`, and turn off automatic macOS updates.
3. Download test: `networkQuality -v` in Terminal (no Safari needed), then
   save the log (below) and read the `tcp out` and `net80211` lines
   (commits 88ef28c, 0ebc8bb: never run yet).
4. Crash: run `networkQuality` repeatedly until it crashes; save the log
   **before** touching Wi-Fi. Wi-Fi off/on after a crash froze the machine
   in Recovery; to find the step, try it once with Console or
   `log stream --predicate 'sender == "AirportQCA6390"'` running (driver
   lines reach the unified log only with `qwz_console=1`), and after the
   reboot `log show --start "<time of the test>" --predicate 'sender ==
   "AirportQCA6390"'`. Lines written just before a hard freeze may be lost.

On an installed system the kexts can also be built natively with the Xcode
command-line tools (`PRODUCT=AirportQCA6390 ./build.sh`); the Linux
toolchain is not needed there. A new kext still goes in through OpenCore
(replace it in the EFI and reboot).

## Changes since the last hardware test

- 5361036: the shared layer opened `/private/var/log/qwzmac.log` at boot and
  never closed it, which on an installed system would make every driver
  line a synchronous write + `F_FULLFSYNC` (the WCN7850 project disabled
  that sink after it froze a machine). Now closed right after registration.
  Built and on the USB stick, not yet booted.
- 88ef28c / 0ebc8bb: `tcp out` and `net80211` diagnostic lines (booted once,
  but that log was not saved).

## Saving the driver log

```sh
sysctl debug.qwz.publish=1; ioreg -l -w0 -r -k QwzMacLog > qwx-log.txt
ioreg -l -w0 -r -k QwxRDDM > qwx-rddm.txt   # only after a firmware crash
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
| `qwx_noba=1` | refuse receive block-ack |
| `-qwxoff` | do not attach AirportQCA6390 |

## Where things are

- Repository on the Linux host: `/var/home/chris/AirportQCA6390`, branch
  `qca6390`; remotes `mine` (this GitHub repo) and `origin` (upstream
  Marc051297/WCN7850-macOS).
- Linux kext toolchain: distrobox `kextbuild`, tools in `~/.local/kexttools`
  (recreate with `tools/linuxbuild/setup-toolchain.sh`).
- Recovery kernel collection for the checks: `wifi/deps/kc/` (git-ignored;
  extract again from BaseSystem.dmg as described in qca6390.md).
- The USB stick: `EFI/` (OpenCore, the real config with serials) and the raw
  logs `qwx-log-*.txt`, `qwx-rddm*.txt` at its root.

## Building

On Linux: `tools/linuxbuild/setup-toolchain.sh` once, then
`PRODUCT=AirportQCA6390 tools/linuxbuild/build-linux.sh <outdir>`.
On macOS with Xcode: `PRODUCT=AirportQCA6390 ./build.sh` (see qca6390.md).
Firmware: `firmware-qca6390/fetch-firmware.sh` (linux-firmware, checked
against SHA256SUMS). Install: replace `EFI/OC/Kexts/AirportQCA6390.kext`
and reboot.
