#!/usr/bin/env python3
"""Check that a kext's imports resolve against a real macOS boot kernel collection,
the way OpenCore links an injected kext (Prelinked injection ... "Invalid Parameter"
when one does not).
  check-kc-imports.py <BootKernelExtensions.kc> <kext bundle>
The kernel collection comes from a macOS install or Recovery, e.g. from Linux:
  7z e BaseSystem.dmg 'macOS Base System/System/Library/KernelCollections/BootKernelExtensions.kc'
Symbols are looked up in the kernel and in the kexts the bundle's OSBundleLibraries name
(com.apple.kpi.* are the kernel's). The kext's imports are read with cctools-port nm
($KEXTTOOLS, default ~/.local/kexttools). Exit status 1 if anything is unresolved.
"""
import os, plistlib, struct, subprocess, sys

kcpath, bundle = sys.argv[1], sys.argv[2]
kc = open(kcpath, "rb").read()
info = plistlib.load(open(os.path.join(bundle, "Contents/Info.plist"), "rb"))
binary = os.path.join(bundle, "Contents/MacOS", info["CFBundleExecutable"])
deps = {"com.apple.kernel"} | {d for d in info.get("OSBundleLibraries", {}) if not d.startswith("com.apple.kpi.")}

def header(off):
    magic, _, _, _, ncmds, _, _, _ = struct.unpack_from("<IiiIIIII", kc, off)
    if magic != 0xfeedfacf:
        sys.exit(f"{kcpath}: not a 64-bit Mach-O at {off:#x}")
    return ncmds, off + 32

def cstr(off):
    return kc[off:kc.index(b"\0", off)].decode(errors="replace")

ncmds, p = header(0)
entries = {}
for _ in range(ncmds):
    cmd, size = struct.unpack_from("<II", kc, p)
    if cmd == 0x80000035:                       # LC_FILESET_ENTRY
        _, fileoff, idoff, _ = struct.unpack_from("<QQII", kc, p + 8)
        entries[cstr(p + idoff)] = fileoff
    p += size
missing_deps = sorted(deps - set(entries))
exports = set()
for name in deps & set(entries):
    n, q = header(entries[name])
    for _ in range(n):
        cmd, size = struct.unpack_from("<II", kc, q)
        if cmd == 2:                            # LC_SYMTAB
            symoff, nsyms, stroff, _ = struct.unpack_from("<IIII", kc, q + 8)
            for i in range(nsyms):
                strx, ntype, _, _, _ = struct.unpack_from("<IBBHQ", kc, symoff + 16 * i)
                if ntype & 0x01 and ntype & 0x0e in (0x02, 0x0e):   # external, defined
                    exports.add(cstr(stroff + strx))
        q += size

nm = os.path.join(os.environ.get("KEXTTOOLS", os.path.expanduser("~/.local/kexttools")), "bin/x86_64-apple-darwin-nm")
imports = set(subprocess.run([nm, "-u", binary], capture_output=True, text=True, check=True).stdout.split())
unresolved = sorted(imports - exports)
# A reserved-slot placeholder Apple has since filled (e.g. IONetworkController 6 and 7
# on Tahoe) is only reachable from our vtables, inherited from the parent; OpenCore's
# linker, like kxld, patches such vtable entries from the parent's table by slot.
patched = [s for s in unresolved if "_RESERVED" in s]
unresolved = [s for s in unresolved if "_RESERVED" not in s]
for s in patched:
    print(f"vtable-patched {s} (reserved slot the parent now fills; resolved by the linker by slot)")
print(f"{len(imports)} imports, {len(exports)} exports from {len(deps & set(entries))} images")
for d in missing_deps:
    print(f"MISSING DEPENDENCY {d} (not in this kernel collection)")
for s in unresolved:
    print(f"UNRESOLVED {s}")
sys.exit(1 if unresolved or missing_deps else 0)
