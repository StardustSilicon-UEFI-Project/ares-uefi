set -euo pipefail
cd "$(dirname "$0")"; mkdir -p out
B=${LLVM_MINGW:?Set LLVM_MINGW to the llvm-mingw directory}/bin
$B/aarch64-w64-mingw32-clang -O2 -Wall -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -municode -mwindows -static TouchTest.c -o out/TouchTest.exe -lgdi32 -luser32 -ladvapi32 -lcfgmgr32
sha256sum out/TouchTest.exe
