#!/usr/bin/env python3
"""Read C++ vtables of named classes out of a macOS boot kernel collection and
compare them with tools/abi/native-vtables.json (Tahoe 26.7.1, 25G241), slot
by slot, by the method each slot points to.
  kc_vtables.py <BootKernelExtensions.kc> [Class ...] [--dump out.json]
Exit status 1 when a slot differs. The KC pointers are chained fixups of the
kernel-cache kind: low 30 bits = offset from the collection's base address.
"""
import json, os, struct, sys

args = [a for a in sys.argv[1:] if not a.startswith("--")]
dump = sys.argv[sys.argv.index("--dump") + 1] if "--dump" in sys.argv else None
if dump in args: args.remove(dump)
kcpath, classes = args[0], args[1:] or ["IO80211SkywalkInterface", "IO80211VirtualInterface", "IO80211AWDLProtocol"]
kc = open(kcpath, "rb").read()
ref = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "native-vtables.json")))

def header(off):
    magic, _, _, _, ncmds, _, _, _ = struct.unpack_from("<IiiIIIII", kc, off)
    assert magic == 0xfeedfacf
    return ncmds, off + 32
def cstr(o): return kc[o:kc.index(b"\0", o)].decode(errors="replace")

ncmds, p = header(0)
entries, segs = [], []
for _ in range(ncmds):
    cmd, size = struct.unpack_from("<II", kc, p)
    if cmd == 0x80000035:
        _, fileoff, idoff, _ = struct.unpack_from("<QQII", kc, p + 8)
        entries.append((cstr(p + idoff), fileoff))
    elif cmd == 0x19:
        segname = kc[p + 8:p + 24].split(b"\0")[0].decode()
        vmaddr, vmsize, fileoff, filesize = struct.unpack_from("<QQQQ", kc, p + 24)
        segs.append((segname, vmaddr, vmsize, fileoff, filesize))
    p += size
base = min(s[1] for s in segs if s[2])

def v2f(addr):
    for _, va, vs, fo, fs in segs:
        if va <= addr < va + fs:
            return fo + (addr - va)
    return None

addr2syms, name2addr = {}, {}
for name, off in entries:
    n, q = header(off)
    for _ in range(n):
        cmd, size = struct.unpack_from("<II", kc, q)
        if cmd == 2:
            symoff, nsyms, stroff, _ = struct.unpack_from("<IIII", kc, q + 8)
            for i in range(nsyms):
                strx, ntype, nsect, _, val = struct.unpack_from("<IBBHQ", kc, symoff + 16 * i)
                if ntype & 0x0e != 0x0e or not val: continue
                s = cstr(stroff + strx)
                addr2syms.setdefault(val, []).append(s)
                name2addr.setdefault(s, val)
        q += size

def vtable(cls):
    sym = f"__ZTV{len(cls)}{cls}"
    a = name2addr.get(sym)
    if a is None: return None
    fo = v2f(a) + 16                       # skip offset-to-top and RTTI
    out = []
    for slot in range(0, 8 * 2000, 8):
        packed = struct.unpack_from("<Q", kc, fo + slot)[0]
        if packed == 0:
            out.append((slot, 0, [])); break
        tgt = base + (packed & 0x3fffffff)
        out.append((slot, tgt, sorted(addr2syms.get(tgt, []))))
    return out

bad = 0
result = {}
for cls in classes:
    mine = vtable(cls)
    if mine is None:
        print(f"{cls}: vtable symbol not in this collection"); bad = 1; continue
    result[cls] = [{"slot": s, "target": hex(t), "symbols": y} for s, t, y in mine]
    theirs = {e["slot"]: e["symbols"] for e in ref.get(cls, {}).get("entries", [])}
    diffs = []
    for s, t, y in mine:
        if s in theirs and set(y) != set(theirs[s]) and (y or theirs[s]):
            diffs.append((s, theirs[s], y))
    extra = len(mine) - len(theirs)
    print(f"{cls}: {len(mine)} slots here, {len(theirs)} in 25G241; {len(diffs)} differing slot(s)" + (f"; size differs by {extra}" if extra else ""))
    for s, a, b in diffs[:12]:
        print(f"   slot {s//8:4d}: 25G241 {a[:1]}  here {b[:1]}")
    bad |= bool(diffs or extra)
if dump: json.dump(result, open(dump, "w"), indent=1)
sys.exit(bad)
