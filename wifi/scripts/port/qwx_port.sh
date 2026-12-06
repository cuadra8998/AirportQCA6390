#!/bin/bash
# Re-derive the mechanical part of the qwx(4) port from the unmodified import.
# Run from wifi/ on a tree where qwx/ holds the OpenBSD files (git checkout <import> -- qwx).
# Works on Linux (tools/linuxcheck/kcheck.py, system libclang) or macOS.
set -euo pipefail
cd "$(dirname "$0")/../.."
D=$(mktemp)
python3 -I scripts/port/qwx_prep.py
python3 -I scripts/port/mbuf_rewrite.py qwx/qwx.c qwx/if_qwx_pci.c
for i in 1 2 3; do
  python3 -I tools/linuxcheck/kcheck.py -Iqwx -Iqwz qwx/qwx.c > "$D" 2>/dev/null || true
  python3 -I scripts/port/cxx_casts.py "$D" qwx/qwx.c | head -1
done
python3 -I scripts/port/qwx_fixups.py qwx/qwx.c
rm -f "$D"
python3 -I tools/linuxcheck/kcheck.py -Iqwx -Iqwz qwx/qwx.c
