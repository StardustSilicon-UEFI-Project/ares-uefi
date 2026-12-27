#!/usr/bin/env bash
# Build only the freestanding AArch64 stub, in an explicit host output directory.
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")" && pwd -P)
out=${1:?Specify a new build output directory}
cross=${CROSS_COMPILE:-aarch64-linux-gnu-}
export PATH="$HOME/Stardust-UEFI/cross/usr/bin:$PATH"
opts=()
case ${ARES_PROBE_CHAIN:-0} in
  0) ;;
  1) opts+=(-DARES_PROBE_CHAIN) ;;
  *) echo 'ARES_PROBE_CHAIN must be 0 or 1' >&2; exit 2 ;;
esac
mkdir -- "$out"
cd -- "$out"
"${cross}gcc" "${opts[@]}" -c "$here/entry.S" -o entry.o
"${cross}gcc" "${opts[@]}" -c "$here/probe.c" -o probe.o -Os -std=c11 -Wall -Wextra -Werror \
  -mstrict-align -mgeneral-regs-only -ffreestanding -fpie -fno-unwind-tables \
  -fno-asynchronous-unwind-tables -fno-stack-protector -fno-jump-tables
"${cross}ld" --fatal-warnings --no-undefined -T "$here/probe.ld" entry.o probe.o -o probe.elf
"${cross}objcopy" -j .probe -O binary probe.elf probe.bin
"${cross}nm" -n probe.elf
"${cross}readelf" -r probe.elf
wc -c probe.bin
