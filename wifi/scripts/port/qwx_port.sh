#!/bin/bash
# Re-derive the mechanical part of the qwx(4) port from the unmodified import.
# Run from wifi/ on a tree where qwx/ holds the OpenBSD files (git checkout <import> -- qwx).
# Works on Linux (tools/linuxcheck/kcheck.py, system libclang) or macOS.
set -euo pipefail
cd "$(dirname "$0")/../.."
D=$(mktemp)
git checkout e5691a3 -- qwx	# the unmodified OpenBSD import
python3 -I scripts/port/qwx_prep.py
python3 -I scripts/port/mbuf_rewrite.py qwx/qwx.c qwx/if_qwx_pci.c
for f in qwx/qwx.c qwx/if_qwx_pci.c; do
  for i in 1 2 3; do
    python3 -I tools/linuxcheck/kcheck.py -Iqwx -Iqwz "$f" > "$D" 2>/dev/null || true
    python3 -I scripts/port/cxx_casts.py "$D" "$f" | head -1
  done
  python3 -I scripts/port/qwx_fixups.py "$f"
done
rm -f "$D"
python3 -I tools/linuxcheck/kcheck.py -Iqwx -Iqwz qwx/qwx.c qwx/if_qwx_pci.c
