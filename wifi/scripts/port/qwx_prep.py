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
    (cut('#include "bpfilter.h"', '/* XXX linux porting goo */', COMPAT +
         '/* macOS: from OpenBSD pcidevs.h (qwz_compat.h has the vendor) */\n'
         '#define PCI_PRODUCT_QUALCOMM_QCA6390\t0x1101\n'
         '#define PCI_PRODUCT_QUALCOMM_QCNFA765\t0x1103\n'
         '#define PCI_PRODUCT_QUALCOMM_QCN9074\t0x1104\n\n'), None),
    ('\tic->ic_updatechan = qwx_updatechan;\n',
     '#ifndef __APPLE__\t/* macOS: itl80211 has no ic_updatechan */\n\tic->ic_updatechan = qwx_updatechan;\n#endif\n'),
    ('\tic->ic_bgscan_done = qwx_bgscan_done;\n',
     '#ifndef __APPLE__\t/* macOS: no ic_bgscan_done; Apple\'s stack drives roaming (and itl80211 switches BSS on node unref) */\n'
     '\tic->ic_bgscan_done = qwx_bgscan_done;\n#endif\n'),
    ('#include <dev/ic/qwxreg.h>\n#include <dev/ic/qwxvar.h>', '#include "qwxreg.h"\n#include "qwxvar.h"'),
    ('#ifdef QWX_DEBUG \n/* Headers needed for RDDM dump */',
     '#if defined(QWX_DEBUG) && !defined(__APPLE__)\n/* Headers needed for RDDM dump */'),
    ('const struct cfattach qwx_pci_ca = {',
     '#ifndef __APPLE__\t/* macOS: IOKit matches the device from Info.plist */\nconst struct cfattach qwx_pci_ca = {'),
    ('\t{ PCI_VENDOR_QUALCOMM, PCI_PRODUCT_QUALCOMM_QCNFA765 }\n};\n\nint\nqwx_pci_match(struct device *parent, void *match, void *aux)\n{\n'
     '\treturn pci_matchbyid(aux, qwx_pci_devices, nitems(qwx_pci_devices));\n}\n',
     '\t{ PCI_VENDOR_QUALCOMM, PCI_PRODUCT_QUALCOMM_QCNFA765 }\n};\n\nint\nqwx_pci_match(struct device *parent, void *match, void *aux)\n{\n'
     '\treturn pci_matchbyid(aux, qwx_pci_devices, nitems(qwx_pci_devices));\n}\n#endif\n'),
    ('IEEE80211_C_ADDBA_OFFLOAD | /* device sends ADDBA/DELBA frames */',
     'IEEE80211_C_TX_AMPDU_SETUP_IN_HW | /* macOS: itl80211\'s name for ADDBA_OFFLOAD */'),
    (rx(r'ieee80211_ifattach\(ifp\);\n\tieee80211_media_init\(ifp, ieee80211_media_change,\s*ieee80211_media_status\);',
        'ieee80211_ifattach(ifp, pa->pa_controller);\t/* macOS: itl80211 signatures */\n\tieee80211_media_init(ifp);'), None),
    ('\t\t\t\tvoid *o_data = xfer->m->m_data;', '\t\t\t\tvoid *o_data = mbuf_data(xfer->m);'),
    (rx(r'\t\t\t\txfer->m->m_data = o_data;\n\t\t\t\txfer->m->m_len = xfer->m->m_pkthdr.len =\n\t\t\t\t    QWX_PCI_XFER_MAX_DATA_SIZE;',
        '\t\t\t\tmbuf_setdata(xfer->m, o_data,\n\t\t\t\t    QWX_PCI_XFER_MAX_DATA_SIZE);'), None),
])

# OpenBSD struct timeout is CTimeout * in itl80211 (qwz_compat.h: qwz_timeout_t).
edit("qwx/qwxvar.h", [
    ('struct qwx_hp_update_timer {\n\tstruct timeout timer;', 'struct qwx_hp_update_timer {\n\tqwz_timeout_t timer;'),
    ('\t\tstruct timeout timeout;\n', '\t\tqwz_timeout_t timeout;\n'),
    ('\tstruct timeout\t\t\t mon_reap_timer;', '\tqwz_timeout_t\t\t\t mon_reap_timer;'),
])
print("qwx_prep: done")
