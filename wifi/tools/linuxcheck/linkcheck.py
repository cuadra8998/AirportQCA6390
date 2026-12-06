#!/usr/bin/env python3
"""Approximate a kext link on Linux: parse every source of a product through
libclang (flags as kcheck.py), collect the external functions and variables
each one references and defines, and list what is referenced but defined
nowhere, apart from declarations that live in MacKernelSDK (the kernel and its
KPIs resolve those at load time).
Usage (from wifi/): linkcheck.py [-D.. -I..] source...
Exit status 1 if anything is unresolved.
"""
import ctypes, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import kcheck  # noqa: E402  (loads libclang and the base flags; runs nothing on import)

lib = kcheck.lib
V, U = ctypes.c_void_p, ctypes.c_uint
class CXCursor(ctypes.Structure):
    _fields_ = [("kind", ctypes.c_int), ("xdata", ctypes.c_int), ("data", ctypes.c_void_p * 3)]
VISIT = ctypes.CFUNCTYPE(ctypes.c_int, CXCursor, CXCursor, V)
lib.clang_getTranslationUnitCursor.argtypes = [V]; lib.clang_getTranslationUnitCursor.restype = CXCursor
lib.clang_visitChildren.argtypes = [CXCursor, VISIT, V]; lib.clang_visitChildren.restype = U
lib.clang_getCursorReferenced.argtypes = [CXCursor]; lib.clang_getCursorReferenced.restype = CXCursor
lib.clang_getCursorDefinition.argtypes = [CXCursor]; lib.clang_getCursorDefinition.restype = CXCursor
lib.clang_isCursorDefinition.argtypes = [CXCursor]; lib.clang_isCursorDefinition.restype = U
lib.clang_getCursorUSR.argtypes = [CXCursor]; lib.clang_getCursorUSR.restype = kcheck.CXString
lib.clang_getCursorSpelling.argtypes = [CXCursor]; lib.clang_getCursorSpelling.restype = kcheck.CXString
lib.clang_getCursorLinkage.argtypes = [CXCursor]; lib.clang_getCursorLinkage.restype = ctypes.c_int
lib.clang_getCursorLocation.argtypes = [CXCursor]; lib.clang_getCursorLocation.restype = kcheck.CXSourceLocation
lib.clang_Cursor_isNull.argtypes = [CXCursor]; lib.clang_Cursor_isNull.restype = ctypes.c_int
lib.clang_getCanonicalCursor.argtypes = [CXCursor]; lib.clang_getCanonicalCursor.restype = CXCursor
lib.clang_CXXMethod_isPureVirtual.argtypes = [CXCursor]; lib.clang_CXXMethod_isPureVirtual.restype = U
lib.clang_CXXMethod_isVirtual.argtypes = [CXCursor]; lib.clang_CXXMethod_isVirtual.restype = U
lib.clang_Cursor_isFunctionInlined.argtypes = [CXCursor]; lib.clang_Cursor_isFunctionInlined.restype = U
lib.clang_getCursorSemanticParent.argtypes = [CXCursor]; lib.clang_getCursorSemanticParent.restype = CXCursor

FUNC, VAR, CXXMETHOD, CTOR, DTOR = 8, 9, 21, 24, 25
REF_KINDS = {101, 102, 103}           # DeclRefExpr, MemberRefExpr, CallExpr
EXTERNAL = 4                          # CXLinkage_External
SDK = os.path.normpath(os.path.join(kcheck.wifi, "deps/MacKernelSDK"))
# Apple's private IO80211/Skywalk headers: the kernel collection resolves them like the SDK's.
PROVIDED_DIRS = ("deps/", "include/Airport/")
# Kernel KPIs that project files declare themselves (private or unexported in the SDK headers).
KPI_FILE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "kernel-kpis.txt")
KPIS = set(l.split("#")[0].strip() for l in open(KPI_FILE)) - {""} if os.path.exists(KPI_FILE) else set()

refs, defs = {}, set()

def floc(c):
    f, l, _ = kcheck.loc(lib.clang_getCursorLocation(c))
    return f, l

def interesting(d):
    if d.kind not in (FUNC, VAR, CXXMETHOD, CTOR, DTOR) or lib.clang_getCursorLinkage(d) != EXTERNAL:
        return False
    if d.kind == VAR and lib.clang_getCursorSemanticParent(d).kind in (2, 3, 4, 31):
        return False                  # static data member: in-class constants, never a link-time symbol here
    return True

@VISIT
def visit(c, parent, data):
    k = c.kind
    if k in (FUNC, VAR, CXXMETHOD, CTOR, DTOR):
        f, _ = floc(c)
        if f.startswith("deps/") or os.path.abspath(f).startswith(SDK):
            return 1                  # CXChildVisit_Continue: SDK internals
        if lib.clang_isCursorDefinition(c) and interesting(c):
            defs.add(kcheck.s(lib.clang_getCursorUSR(c)))
    if k in REF_KINDS:
        d = lib.clang_getCursorReferenced(c)
        if not lib.clang_Cursor_isNull(d) and interesting(d):
            usr = kcheck.s(lib.clang_getCursorUSR(d))
            if usr not in refs:
                f, l = floc(d)
                inline = d.kind != VAR and lib.clang_Cursor_isFunctionInlined(d)
                if d.kind == CXXMETHOD and lib.clang_CXXMethod_isVirtual(d):
                    inline = True     # reached through the vtable: a missing override shows as a pure-virtual compile error
                refs[usr] = (kcheck.s(lib.clang_getCursorSpelling(d)), f, l, inline)
            if not lib.clang_isCursorDefinition(d) and not lib.clang_Cursor_isNull(lib.clang_getCursorDefinition(d)):
                defs.add(usr)         # defined in this TU after all
    return 2                          # CXChildVisit_Recurse

extra = [a for a in sys.argv[1:] if a.startswith("-")]
srcs = [a for a in sys.argv[1:] if not a.startswith("-")]
idx = lib.clang_createIndex(0, 0)
bad = 0
for src in srcs:
    args = kcheck.base + extra
    argv = (ctypes.c_char_p * len(args))(*[a.encode() for a in args])
    tu = V()
    err = lib.clang_parseTranslationUnit2(idx, src.encode(), argv, len(args), None, 0, 0, ctypes.byref(tu))
    if err or not tu.value:
        print(f"{src}: parse failed ({err})"); bad += 1; continue
    nerr = sum(1 for i in range(lib.clang_getNumDiagnostics(tu.value))
               if lib.clang_getDiagnosticSeverity(lib.clang_getDiagnostic(tu.value, i)) >= 3)
    if nerr:
        print(f"{src}: {nerr} compile error(s); run kcheck.py"); bad += 1
    lib.clang_visitChildren(lib.clang_getTranslationUnitCursor(tu.value), visit, None)
    print(f"# {src}: {len(refs)} refs, {len(defs)} defs so far", file=sys.stderr)

missing = []
for usr, (name, f, l, inline) in refs.items():
    if usr in defs or inline:
        continue
    if name.startswith("__builtin") or name in KPIS or f.startswith(PROVIDED_DIRS) or os.path.abspath(f).startswith(SDK) or f == "?":
        continue                      # the kernel's
    missing.append((f, l, name))
for f, l, name in sorted(missing):
    print(f"UNDEFINED {name}  (declared {f}:{l})")
print(f"# {len(missing)} unresolved", file=sys.stderr)
sys.exit(1 if missing or bad else 0)
