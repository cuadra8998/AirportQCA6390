#!/bin/bash
# fetch-firmware.sh -> firmware-qca6390/FwBinary.cpp
# The QCA6390 hw2.0 firmware (ath11k) from linux-firmware, checked against
# SHA256SUMS and compiled into the table loadfirmware() serves from
# (qwz_fw_table, see firmware/qwz_fw.h). Names are what qwx(4) asks for:
# qwx-<hw_params.fw.dir>-<file>.
#
#   firmware-qca6390/fetch-firmware.sh                 download from linux-firmware $TAG
#   FW_SRC=/lib/firmware/ath11k/QCA6390/hw2.0 \
#   firmware-qca6390/fetch-firmware.sh                 copy from a Linux install (.bin or .bin.xz)
#
# The firmware is Qualcomm's (LICENSE.QualcommAtheros_ath11k): redistributable in
# binary form, so it is fetched at build time and never committed.
set -euo pipefail
cd "$(dirname "$0")"
TAG=20261124	# Fedora atheros-firmware-20261124: WLAN.HST.1.0.1-05266-QCAHSTSWPLZ_V2_TO_X86-1
BASE=https://gitlab.com/kernel-firmware/linux-firmware/-/raw/$TAG
DL=dl
mkdir -p "$DL"

get() {  # get <file in ath11k/QCA6390/hw2.0> <local name>
  [ -s "$DL/$2" ] && return
  if [ -n "${FW_SRC:-}" ]; then
    if [ -f "$FW_SRC/$1.xz" ]; then xz -dc "$FW_SRC/$1.xz" > "$DL/$2"; else cp "$FW_SRC/$1" "$DL/$2"; fi
  else
    curl -fsSL -o "$DL/$2" "$BASE/ath11k/QCA6390/hw2.0/$1"
  fi
}
get amss.bin    qwx-qca6390-hw2.0-amss
get m3.bin      qwx-qca6390-hw2.0-m3
get board-2.bin qwx-qca6390-hw2.0-board-2

SUM="shasum -a 256"; command -v shasum >/dev/null || SUM=sha256sum
(cd "$DL" && $SUM -c ../SHA256SUMS)
python3 -I ../scripts/fw_gen.py FwBinary.cpp "$DL"/qwx-*
