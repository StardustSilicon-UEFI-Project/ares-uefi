#!/usr/bin/env bash
# Ubuntu 22.04, prepared BaseTools, GCC5 profile. No git checkout or device I/O.
set -eo pipefail
here=$(cd -- "$(dirname -- "$0")" && pwd -P)
src=${EDK2_SOURCE:-"$HOME/Stardust-UEFI/edk2"}
variant=${ARES_DISPLAY_TIMING:-0}
case "$variant" in
  0) profile=p03 ;;
  1) profile=display-timing ;;
  2) profile=display-relaxed ;;
  3) profile=display-retry ;;
  shell) profile=shell ;;
  shell-sim) profile=shell-sim ;;  # QEMU only, never flash.
  *) echo 'ARES_DISPLAY_TIMING must be 0 to 3, shell or shell-sim'; exit 2 ;;
esac
out=${ARES_WORKSPACE:-"$HOME/Stardust-UEFI/build-ares-$profile"}
stamp=".stardust-$profile.json"
pin=0f3867fa6ef0553e26c42f7d71ff6bdb98429742
[[ $(git -C "$src" rev-parse HEAD) == "$pin" ]] || { echo 'Need edk2-stable202411'; exit 1; }
[[ -x "$src/BaseTools/Source/C/bin/GenFw" ]] || { echo 'Build BaseTools first'; exit 1; }
if [[ ! -e "$out" ]]; then
  mkdir -- "$out"
  git -C "$src" archive "$pin" ArmVirtPkg | tar -xf - -C "$out"
  printf '{"base":"%s","generated":{}}\n' "$pin" > "$out/$stamp"
fi
[[ ! -L "$out" && -f "$out/$stamp" ]] || { echo 'Choose a new ARES_WORKSPACE'; exit 1; }
cd -- "$out"
python3 "$here/overlay.py" "$src" "$profile"
export WORKSPACE="$PWD" PACKAGES_PATH="$src" EDK_TOOLS_PATH="$src/BaseTools"
export PATH="$HOME/Stardust-UEFI/cross/usr/bin:$PATH" GCC5_AARCH64_PREFIX=aarch64-linux-gnu-
export PYTHON_COMMAND=python3 PYTHON_BIN=python3
export CONF_PATH="$WORKSPACE/Conf"
mkdir -p "$CONF_PATH"
source "$src/edksetup.sh"
build -a AARCH64 -t GCC5 -b DEBUG -p ArmVirtPkg/ArmVirtQemuKernel.dsc -n 4 -D FD_SIZE_IN_MB=3 > "firmware-$profile.log" 2>&1 || {
  echo "EDK build failed; see $PWD/firmware-$profile.log"; exit 1;
}
sha256sum Build/ArmVirtQemuKernel-AARCH64/DEBUG_GCC5/FV/QEMU_EFI.fd
