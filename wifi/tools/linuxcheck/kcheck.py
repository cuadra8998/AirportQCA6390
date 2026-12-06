#!/usr/bin/env python3
"""Type-check kext sources on Linux through the system libclang (no clang driver,
no Xcode). Prints clang-style diagnostics with source ranges, in the format
scripts/port/cxx_casts.py reads:
  file:line:col:{l1:c1-l2:c2}: error: message
Usage: kcheck.py [-D...] [-I...] source...   (run from wifi/; flags mirror build.sh)
Exit status 1 if any error.
"""
import ctypes, ctypes.util, glob, os, sys

lib = None
for p in [os.environ.get("LIBCLANG", "")] + sorted(glob.glob("/usr/lib64/libclang.so*")) + sorted(glob.glob("/usr/lib/*/libclang*.so*")):
    if p and os.path.exists(p):
        try: lib = ctypes.CDLL(p); break
        except OSError: pass
if not lib: sys.exit("libclang not found (set LIBCLANG=)")

class CXString(ctypes.Structure): _fields_ = [("data", ctypes.c_void_p), ("flags", ctypes.c_uint)]
class CXSourceLocation(ctypes.Structure): _fields_ = [("ptr", ctypes.c_void_p * 2), ("int_data", ctypes.c_uint)]
class CXSourceRange(ctypes.Structure): _fields_ = [("ptr", ctypes.c_void_p * 2), ("begin", ctypes.c_uint), ("end", ctypes.c_uint)]
V = ctypes.c_void_p; U = ctypes.c_uint
lib.clang_createIndex.restype = V
lib.clang_parseTranslationUnit2.argtypes = [V, ctypes.c_char_p, ctypes.POINTER(ctypes.c_char_p), ctypes.c_int, V, U, U, ctypes.POINTER(V)]
lib.clang_getNumDiagnostics.argtypes = [V]; lib.clang_getNumDiagnostics.restype = U
lib.clang_getDiagnostic.argtypes = [V, U]; lib.clang_getDiagnostic.restype = V
lib.clang_getDiagnosticSeverity.argtypes = [V]; lib.clang_getDiagnosticSeverity.restype = U
lib.clang_getDiagnosticSpelling.argtypes = [V]; lib.clang_getDiagnosticSpelling.restype = CXString
lib.clang_getDiagnosticLocation.argtypes = [V]; lib.clang_getDiagnosticLocation.restype = CXSourceLocation
lib.clang_getDiagnosticNumRanges.argtypes = [V]; lib.clang_getDiagnosticNumRanges.restype = U
lib.clang_getDiagnosticRange.argtypes = [V, U]; lib.clang_getDiagnosticRange.restype = CXSourceRange
lib.clang_getRangeStart.argtypes = [CXSourceRange]; lib.clang_getRangeStart.restype = CXSourceLocation
lib.clang_getRangeEnd.argtypes = [CXSourceRange]; lib.clang_getRangeEnd.restype = CXSourceLocation
lib.clang_getExpansionLocation.argtypes = [CXSourceLocation, ctypes.POINTER(V), ctypes.POINTER(U), ctypes.POINTER(U), ctypes.POINTER(U)]
lib.clang_getFileName.argtypes = [V]; lib.clang_getFileName.restype = CXString
lib.clang_getCString.argtypes = [CXString]; lib.clang_getCString.restype = ctypes.c_char_p
lib.clang_disposeString.argtypes = [CXString]

def s(x):
    r = lib.clang_getCString(x); lib.clang_disposeString(x); return (r or b"").decode()
_src = {}
def tok_end(f, ln, col):
    """libclang ranges end at the START of the last token; the clang driver
    (-fdiagnostics-print-source-range-info) prints one past its last char."""
    try:
        lines = _src.get(f) or _src.setdefault(f, open(f, errors="replace").read().split("\n"))
        s = lines[ln - 1]
    except (OSError, IndexError):
        return col
    i = col - 1
    if i >= len(s): return col
    c = s[i]
    if c.isalnum() or c == "_":
        while i < len(s) and (s[i].isalnum() or s[i] == "_"): i += 1
        return i + 1
    if c in "\"'":
        j = i + 1
        while j < len(s) and s[j] != c:
            j += 2 if s[j] == "\\" else 1
        return j + 2
    for op in ("->*", "<<=", ">>=", "->", "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||", "::"):
        if s.startswith(op, i): return i + len(op) + 1
    return col + 1

def loc(l):
    f, ln, col, off = V(), U(), U(), U()
    lib.clang_getExpansionLocation(l, ctypes.byref(f), ctypes.byref(ln), ctypes.byref(col), ctypes.byref(off))
    return (os.path.relpath(s(lib.clang_getFileName(f))) if f.value else "?"), ln.value, col.value

here = os.path.dirname(os.path.abspath(__file__))
wifi = os.path.normpath(os.path.join(here, "..", ".."))
mk = os.path.join(wifi, "deps/MacKernelSDK/Headers")
base = ["-target", "x86_64-apple-macos13.0", "-fapple-kext", "-mkernel", "-nostdinc",
        "-isystem", mk, "-isystem", "itl80211/openbsd", "-isystem", "itl80211", "-isystem", "include",
        "-iquote", "itl80211/linux", "-I", "controller", "-I", "firmware", "-I", "sae",
        "-include", "controller/PrivateSPI.pch",
        "-DKERNEL", "-DKERNEL_PRIVATE", "-DDRIVER_PRIVATE", "-DAPPLE", "-DNeXT", "-D__PRIVATE_SPI__", "-DIEEE80211_STA_ONLY",
        '-DITLWM_VERSION="check"', '-DGIT_COMMIT="none"', '-DQWZMAC_VERSION="check"',
        "-x", "c++", "-std=gnu++14", "-fno-rtti", "-fno-exceptions", "-fno-builtin", "-fno-common",
        "-Wno-everything", "-ferror-limit=0", "-fsyntax-only"]
def main():
    # KCHECK_WERROR=return-type,... : turn these warnings into errors (needs -Wno-everything gone;
    # only errors are printed, so the other warnings stay silent).
    werr = [w for w in os.environ.get("KCHECK_WERROR", "").split(",") if w]
    if werr:
        base[:] = [a for a in base if a != "-Wno-everything"] + ["-Wsystem-headers"] + [f"-Werror={w}" for w in werr]
    extra = [a for a in sys.argv[1:] if a.startswith("-")]
    srcs = [a for a in sys.argv[1:] if not a.startswith("-")]
    idx = lib.clang_createIndex(0, 0)
    bad = 0
    for src in srcs:
        args = base + extra
        argv = (ctypes.c_char_p * len(args))(*[a.encode() for a in args])
        tuv = V()
        err = lib.clang_parseTranslationUnit2(idx, src.encode(), argv, len(args), None, 0, 0, ctypes.byref(tuv)); tu = tuv.value
        if not tu: print(f"{src}: parse failed (CXError {err})"); bad += 1; continue
        for i in range(lib.clang_getNumDiagnostics(tu)):
            d = lib.clang_getDiagnostic(tu, i)
            sev = lib.clang_getDiagnosticSeverity(d)
            if sev < 3: continue
            f, l, c = loc(lib.clang_getDiagnosticLocation(d))
            rng = ""
            if lib.clang_getDiagnosticNumRanges(d):
                r = lib.clang_getDiagnosticRange(d, 0)
                _, l1, c1 = loc(lib.clang_getRangeStart(r)); _, l2, c2 = loc(lib.clang_getRangeEnd(r))
                rng = f"{{{l1}:{c1}-{l2}:{c2}}}"
            print(f"{f}:{l}:{c}:{rng}: {'fatal error' if sev == 4 else 'error'}: {s(lib.clang_getDiagnosticSpelling(d))}")
            bad += 1
    print(f"# {bad} error(s)", file=sys.stderr)
    sys.exit(1 if bad else 0)

if __name__ == "__main__":
    main()
