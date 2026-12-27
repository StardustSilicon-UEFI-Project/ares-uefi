#!/bin/bash
# Cross-builds the unsigned ARM64 driver with clang and Microsoft's NuGet WDK.
# Compile and link flags follow Windows/build.py of the MT6789 port (BSD-2-Clause-Patent).
# SPDX-License-Identifier: BSD-2-Clause-Patent
set -euo pipefail
S=$(cd "$(dirname "$0")" && pwd)
T=${WDK_ROOT:?Set WDK_ROOT to the unpacked WDK and SDK NuGet packages}
B=${LLVM_MINGW:?Set LLVM_MINGW to the llvm-mingw directory}/bin
W=$T/microsoft.windows.wdk.arm64/c; K=$T/microsoft.windows.sdk.cpp/c; V=10.0.26100.0
CRT=$(dirname "$(find $T/msvc-crt-headers -name excpt.h | head -1)")
O=$S/out; mkdir -p $O
INC=()
for d in $W/Include/$V/km $W/Include/$V/shared $K/Include/$V/shared $K/Include/$V/ucrt $K/Include/$V/um "$CRT" $W/Include/wdf/kmdf/1.33; do
  [ -d "$d" ] || { echo "missing $d"; exit 1; }
  INC+=("/imsvc$d")
done
$B/clang --driver-mode=cl --target=arm64-pc-windows-msvc /nologo /c /kernel /O2 /GS /Zl /W3 \
  /D_ARM64_ /DWIN64 /DWINVER=0x0A00 /D_WIN32_WINNT=0x0A00 /DNTDDI_VERSION=0x0A000010 \
  /DKMDF_VERSION_MAJOR=1 /DKMDF_VERSION_MINOR=33 \
  /clang:-Wno-invalid-token-paste /clang:-Wno-nonportable-include-path /clang:-Wno-ignored-attributes \
  /clang:-Werror=incompatible-pointer-types /clang:-Werror=implicit-function-declaration \
  "${INC[@]}" $S/Driver.c /Fo$O/Driver.obj
L=$W/Lib/$V/km/ARM64; F=$W/Lib/wdf/kmdf/ARM64/1.33
$B/lld-link /nologo /driver:wdm /release /machine:arm64 /subsystem:native,10.00 /entry:FxDriverEntry \
  /nodefaultlib /dynamicbase /nxcompat /tsaware:no /osversion:10.0 /Brepro /map:$O/AresTouchHid.map \
  /out:$O/AresTouchHid.sys $O/Driver.obj $F/wdfdriverentry.lib $F/wdfldr.lib $L/ntoskrnl.lib $L/hal.lib \
  $L/vhfkm.lib $L/libcntpr.lib $L/bufferoverflowfastfailk.lib
cp $S/AresTouchHid.inf $O/
$B/llvm-readobj --file-headers --coff-imports $O/AresTouchHid.sys | grep -E 'Machine:|Subsystem:|SectionAlignment|Name:|Symbol:|TERMINAL'
[ -z "${KMDF_BIND:-}" ] || python3 "$KMDF_BIND" $O/AresTouchHid.sys --map $O/AresTouchHid.map
stat -c '%s %n' $O/AresTouchHid.sys; sha256sum $O/AresTouchHid.sys
