# OpenCore settings for AirportQCA6390

The user's EFI (OC Simplify base, MacBookPro16,2) with these changes for
the QCA6390. [config.plist.redacted](config.plist.redacted) is the full
config as of 2026-12-06 with MLB, serial, system UUID and ROM blanked:
generate new ones before using it as a template.

- `Kernel > Add`: `AirportQCA6390.kext` enabled, `MinKernel` 25.0.0,
  executable `Contents/MacOS/AirportQCA6390`, loaded last.
  `QwxMac.kext` (itlwm-style Ethernet front end, fallback) present but
  disabled.
- `DeviceProperties > Add > PciRoot(0x0)/Pci(0x1C,0x0)/Pci(0x0,0x0)`:
  `pci-aspm-default` = 0 (ASPM off for the Wi-Fi slot).
- `NVRAM > Add > 7C436110-...-FE41995C9F82 > boot-args`:
  `-v debug=0x100 keepsyms=1 -allow3d -disablegfxfirmware -igfxdvmt
  -vi2c-force-polling qwz_console=1`. Only `qwz_console=1` is the
  driver's; `-v`, `debug=0x100` and `keepsyms=1` help read panics.
- `Misc > Debug`: `Target` 0x41 (file log on the EFI partition),
  `DisplayLevel` 0x80000042.
- `Misc > Security > SecureBootModel`: Disabled.
- No SSDT touches the Wi-Fi slot: none references its root port, and the
  card shows in `ioreg` as `pci17cb,1101` (SSDT-RMNE only adds the null
  Ethernet device for NullEthernet.kext).

Disable the driver from Linux without editing XML by hand:

```sh
python3 -c "
import plistlib; p='/run/media/chris/USB/EFI/OC/config.plist'; c=plistlib.load(open(p,'rb'))
for k in c['Kernel']['Add']:
    if k['BundlePath']=='AirportQCA6390.kext': k['Enabled']=False; print('disabled')
plistlib.dump(c,open(p,'wb'))"
```
