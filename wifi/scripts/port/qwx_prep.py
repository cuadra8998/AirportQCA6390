#!/usr/bin/env python3
"""The hand edits that turn upstream OpenBSD qwx(4) into sources the macOS port
builds on, before the mechanical passes (mbuf_rewrite.py, cxx_casts.py).
Run once on the unmodified import, from wifi/:  scripts/port/qwx_prep.py
Each edit must apply exactly once; a miss stops the script.
"""
import re, sys

def edit(path, pairs):
    t = open(path).read()
    for old, new in pairs:
        if callable(old):
            t, k = old(t)
        else:
            k = t.count(old)
            t = t.replace(old, new)
        if k != 1:
            sys.exit(f"{path}: edit matched {k} times: {str(old)[:80]!r}")
    open(path, "w").write(t)

def cut(start, end, new):
    def f(t):
        a = t.find(start); b = t.find(end)
        if a < 0 or b < a: return t, 0
        return t[:a] + new + t[b:], 1
    return f

def rx(pat, rep):
    return lambda t: re.subn(pat, rep, t)

COMPAT = '#include "qwz_compat.h"\t/* macOS: replaces the OpenBSD kernel headers (shared with qwz) */\n'

edit("qwx/qwx.c", [
    (cut('#include "bpfilter.h"', '/* XXX linux porting goo */',
         COMPAT + '#ifdef __APPLE__\n#include <pexpert/pexpert.h>\n#endif\n\n'), None),
    ('#define container_of(ptr, type, member) ({\t\t\t\\\n'
     '\tconst __typeof( ((type *)0)->member ) *__mptr = (ptr);\t\\\n'
     '\t(type *)( (char *)__mptr - offsetof(type,member) );})',
     '#define container_of(ptr, type, member) \\\n'
     '\t((type *)((char *)(ptr) - offsetof(type, member)))\t/* macOS: C++-safe */'),
    ('#include <dev/ic/qwxreg.h>\n#include <dev/ic/qwxvar.h>\n',
     '#include "qwxreg.h"\n#include "qwxvar.h"\n\n#ifdef __APPLE__\n'
     '/* itl80211 defines this in ieee80211_node.c without a header prototype. */\n'
     'void ieee80211_node_switch_bss(struct ieee80211com *, struct ieee80211_node *);\n#endif\n'),
    ('\t\t.data_type\t= QMI_EOTI,\n\t\t.array_type\t= QMI_COMMON_TLV_TYPE,\n',
     '\t\t.data_type\t= QMI_EOTI,\t/* macOS: .array_type = QMI_COMMON_TLV_TYPE dropped (C++ enum; 0 is NO_ARRAY) */\n'),
    ('RBT_FOREACH(ni, ieee80211_tree, &ic->ic_tree)', 'RB_FOREACH(ni, ieee80211_tree, &ic->ic_tree)'),
    (rx(r'ieee80211_media_init\(ifp, ieee80211_media_change,\s*ieee80211_media_status\);',
        'ieee80211_media_init(ifp);\t/* macOS: itl80211 fills in the callbacks */'), None),
    ('struct cfdriver qwx_cd = {\n\tNULL, "qwx", DV_IFNET\n};',
     '#ifndef __APPLE__\nstruct cfdriver qwx_cd = {\n\tNULL, "qwx", DV_IFNET\n};\n#endif'),
])

edit("qwx/if_qwx_pci.c", [
    (cut('#include "bpfilter.h"', '/* XXX linux porting goo */', COMPAT + '\n'), None),
    ('#include <dev/ic/qwxreg.h>\n#include <dev/ic/qwxvar.h>', '#include "qwxreg.h"\n#include "qwxvar.h"'),
    ('#ifdef QWX_DEBUG \n/* Headers needed for RDDM dump */',
     '#if defined(QWX_DEBUG) && !defined(__APPLE__)\n/* Headers needed for RDDM dump */'),
])

# OpenBSD struct timeout is CTimeout * in itl80211 (qwz_compat.h: qwz_timeout_t).
edit("qwx/qwxvar.h", [
    ('struct qwx_hp_update_timer {\n\tstruct timeout timer;', 'struct qwx_hp_update_timer {\n\tqwz_timeout_t timer;'),
    ('\t\tstruct timeout timeout;\n', '\t\tqwz_timeout_t timeout;\n'),
    ('\tstruct timeout\t\t\t mon_reap_timer;', '\tqwz_timeout_t\t\t\t mon_reap_timer;'),
])
print("qwx_prep: done")
