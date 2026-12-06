#!/bin/bash
# One-time setup of the Linux kext toolchain used by build-linux.sh:
#   - a distrobox container ($KEXTBOX, default kextbuild) from Fedora with clang/LLVM
#   - Apple's libdispatch + BlocksRuntime (tpoechtrager/apple-libdispatch), needed by ld64
#   - cctools-port (tpoechtrager/cctools-port): ld64, nm, strip, otool for x86_64-apple-darwin
#   - empty libkmodc++.a / libcc_kext.a: Xcode ships these; on x86_64 a kext needs nothing
#     from either (the kernel runs C++ constructors, and build checks list any compiler
#     builtin the link imports)
# Everything goes to $KEXTTOOLS (default ~/.local/kexttools). TAPI is not built: kexts
# link against MacKernelSDK's static libraries only, never against .tbd stubs.
set -euo pipefail
KEXTBOX=${KEXTBOX:-kextbuild}
P=${KEXTTOOLS:-$HOME/.local/kexttools}
IMAGE=${IMAGE:-registry.fedoraproject.org/fedora:latest}
LIBDISPATCH_REV=75d416fbffb9ef05e94559d193917ffb007c6f0d
CCTOOLS_REV=ef969083aecf77dee1814d6961a06b88af23edef	# cctools 1035.1.102, ld64 957.1

box() { distrobox enter "$KEXTBOX" -- "$@"; }

distrobox list | awk -F'|' '{gsub(/ /,"",$2); print $2}' | grep -qx "$KEXTBOX" ||
  distrobox create --yes --name "$KEXTBOX" --image "$IMAGE"
box sudo dnf install -y -q clang llvm lld git make cmake autoconf automake libtool \
  libuuid-devel openssl-devel xz python3 perl which file

mkdir -p "$P/src" "$P/lib/kext"
fetch() {  # fetch <github repo> <dir> <rev>
  [ -d "$P/src/$2/.git" ] || git clone -q "https://github.com/$1" "$P/src/$2"
  git -C "$P/src/$2" fetch -q --depth 1 origin "$3" 2>/dev/null || true
  git -C "$P/src/$2" checkout -q "$3"
}
fetch tpoechtrager/apple-libdispatch apple-libdispatch "$LIBDISPATCH_REV"
fetch tpoechtrager/cctools-port cctools-port "$CCTOOLS_REV"

box bash -c "cd '$P/src/apple-libdispatch' && mkdir -p build && cd build &&
  CC=clang CXX=clang++ cmake -G 'Unix Makefiles' -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX='$P' .. &&
  make -j\$(nproc) && make install"

box bash -c "cd '$P/src/cctools-port/cctools' &&
  CC=clang CXX=clang++ CFLAGS='-I$P/include' CXXFLAGS='-I$P/include' \
  LDFLAGS='-L$P/lib64 -Wl,-rpath,$P/lib64' \
  ./configure --prefix='$P' --target=x86_64-apple-darwin \
    --with-libdispatch='$P' --with-libblocksruntime='$P' &&
  make -j\$(nproc) && make install"

printf '' > "$P/lib/kext/empty.c"
box /usr/bin/clang -target x86_64-apple-macos13.0 -c "$P/lib/kext/empty.c" -o "$P/lib/kext/empty.o"
for l in libkmodc++.a libcc_kext.a; do
  [ -f "$P/lib/kext/$l" ] || box "$P/bin/x86_64-apple-darwin-ar" rcs "$P/lib/kext/$l" "$P/lib/kext/empty.o"
done
box /usr/bin/clang -target x86_64-apple-macos13.0 -mkernel -O2 \
  -c "$(cd "$(dirname "$0")" && pwd)/kext_cxa_atexit.c" -o "$P/lib/kext/kext_cxa_atexit.o"
box "$P/bin/x86_64-apple-darwin-ld" -v 2>&1 | head -1
echo "toolchain ready in $P; build with tools/linuxbuild/build-linux.sh"
