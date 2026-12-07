# AirportQCA6390

Experimental native macOS Wi-Fi for the **Qualcomm QCA6390** (Killer AX500,
PCI `17cb:1101`), developed on a Dell XPS 13 9310 hackintosh running macOS
Tahoe 26.

It is a fork of [Marc051297/WCN7850-macOS](https://github.com/Marc051297/WCN7850-macOS),
a driver for a different Qualcomm chip (the WCN7850). This fork adds a new
product, `AirportQCA6390.kext`: OpenBSD's `qwx(4)` driver (a port of Linux
`ath11k`, which covers the QCA6390) brought onto that project's macOS layer.
Upstream's own README is kept as
[README-WCN7850-upstream.md](README-WCN7850-upstream.md), and
[CHANGELOG.md](CHANGELOG.md) is upstream's changelog: both describe the
WCN7850 kexts, not this one.

## Start here

| Document | What it is |
|---|---|
| [wifi/docs/qca6390-status.md](wifi/docs/qca6390-status.md) | **Current state, open problems, what was ruled out, next steps.** Read this first when resuming. |
| [wifi/docs/qca6390.md](wifi/docs/qca6390.md) | How the port works, building (Linux or macOS), installing, staged bring-up, logs, crash dumps |
| [wifi/docs/efi/README.md](wifi/docs/efi/README.md) | The OpenCore settings used, and a redacted copy of the config |
| [wifi/docs/logs/](wifi/docs/logs/) | Driver logs from every test boot so far (addresses removed) |

## Status (2026-12-06)

Tested on an installed macOS 26.7.1 (25G241) on a Dell XPS 13 9310, booted from
OpenCore on the internal drive, dual-booting Bazzite Linux from the same EFI
partition.

| | |
|---|---|
| Driver loads, firmware boots, networks listed | Works |
| WPA2-Personal join, DHCP, browsing | Works |
| Speed | About 40-56 Mbit/s down, after a transmit-ring fix roughly doubled it (Linux on the same laptop: about 110 down). Rate control is the next lead |
| Stability | The link stays up, and a firmware restart recovers on its own in about a second, with macOS rejoining by itself. The firmware crash under sustained traffic (`cmnos_thread.c` line 494) stopped reproducing after the transmit-ring fix, but has not been soaked long enough to call it fixed |
| 802.11 modes | 802.11a/b/g/n only (the qwx base advertises no ac/ax capabilities) |
| WPA3, AirDrop/AWDL, Bluetooth | Not supported |
| Sleep/wake | Untried: the chip teardown it needs works now, but `pmset -a sleep 0` is still the advice |

Not for daily use yet.

## What this fork changed

- `wifi/qwx/`: OpenBSD qwx imported unmodified, then ported (scripted
  mechanical port plus `#ifdef __APPLE__` fixes for QCA6390 with a single MSI
  vector, the Linux-style firmware lifecycle, crash capture and diagnostics).
- `wifi/controller/ItlQwx.*`: the hardware layer between the shared Wi-Fi
  code and qwx.
- `wifi/airport/`, `wifi/itl80211/`, `wifi/qwz/`: small fixes in the shared
  layer (a missing `return` in `ether_ifattach` that crashed every interface
  attach, mbuf insertion in the middle of a packet, the boot-time log file).
- `wifi/tools/linuxbuild/`, `wifi/tools/linuxcheck/`: build and check kexts
  on Linux, no Mac needed.
- `wifi/firmware-qca6390/`: fetches the QCA6390 firmware from linux-firmware
  (not stored in the repository).

The WCN7850 parts (`AirportWCN7850`, `bluetooth/`) are upstream's and were not
changed or tested here.

## Licences and credits

Licences as in upstream ([LICENSES.md](LICENSES.md); the Wi-Fi code is
GPL-2.0-or-later, see [wifi/LICENSE](wifi/LICENSE)). Credits: Marc051297 and
razvanccr (WCN7850-macOS, AirportWCN7850), OpenBSD `qwx(4)` and `qwz(4)`
(Stefan Sperling and the OpenBSD developers), Linux `ath11k`/`ath12k`,
itlwm/AirportItlwm (zxystd, laobamac), acidanthera (Lilu, MacKernelSDK).
The QCA6390 firmware is Qualcomm's, from linux-firmware. The port was written
with Claude (Anthropic).
