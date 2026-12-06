#!/bin/bash
# Build kexts on Linux with clang + cctools-port ld64, no Mac needed.
#   tools/linuxbuild/build-linux.sh [build.sh arguments]   (env as for build.sh, e.g. PRODUCT=AirportQCA6390)
# Runs build.sh inside the distrobox $KEXTBOX (default kextbuild) unless already in a container.
# Toolchain: $KEXTTOOLS (default ~/.local/kexttools), made by tools/linuxbuild/setup-toolchain.sh.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
wifi=$(cd "$here/../.." && pwd)
export KEXTTOOLS=${KEXTTOOLS:-$HOME/.local/kexttools}
if [ ! -e /run/.containerenv ] && [ -z "${CONTAINER_ID:-}" ]; then
  exec distrobox enter "${KEXTBOX:-kextbuild}" -- env PRODUCT="${PRODUCT:-}" DEBUG="${DEBUG:-0}" KEXTTOOLS="$KEXTTOOLS" "$0" "$@"
fi
[ -x "$KEXTTOOLS/bin/x86_64-apple-darwin-ld" ] || { echo "STOP: no ld64 in $KEXTTOOLS (run tools/linuxbuild/setup-toolchain.sh)"; exit 1; }
export PATH="$here/bin:$PATH"
[ -n "${PRODUCT:-}" ] || unset PRODUCT
cd "$wifi"
exec ./build.sh "$@"
