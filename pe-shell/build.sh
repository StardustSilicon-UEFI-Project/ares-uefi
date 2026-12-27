set -euo pipefail
export PATH=${LLVM_MINGW:?Set LLVM_MINGW to the llvm-mingw directory}/bin:$PATH
cd "$(dirname "$0")"; mkdir -p out
aarch64-w64-mingw32-windres app.rc -O coff -o /tmp/pe-app.o
aarch64-w64-mingw32-clang++ -std=c++17 -O2 -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter -Wno-cast-function-type \
  -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -municode -mwindows -static StardustShell.cpp /tmp/pe-app.o \
  -o out/StardustShell.exe -lcomctl32 -lshell32 -lole32 -lgdi32 -luser32
llvm-strip out/StardustShell.exe
file out/StardustShell.exe; sha256sum out/StardustShell.exe
llvm-readobj --coff-imports out/StardustShell.exe | grep Name: | sort -u
