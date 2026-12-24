#!/bin/bash
# Builds the G'MIC helper for Windows: gmichost/build-windows.sh <output folder>
#
# G'MIC needs GCC, the rest of the program is built with Microsoft's compiler, so the helper is built by itself, in the
# UCRT64 shell of MSYS2 (which GitHub's Windows machines have). Everything is linked in: one .exe, no DLLs.
# Packages: mingw-w64-ucrt-x86_64-{gcc,fftw,zlib,libpng,libjpeg-turbo}
set -e
here="$(cd "$(dirname "$0")/.." && pwd)"
out="$1"
[ -n "$out" ] || { echo "usage: build-windows.sh <output folder>"; exit 2; }
mkdir -p "$out"
cxx="${CXX:-g++}"
windres="${WINDRES:-windres}"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

defines=(-Dgmic_core -Dgmic_is_parallel -Dcimg_use_openmp -Dcimg_use_abort -Dcimg_no_system_calls
         -Dcimg_write_guard=pep_may_write -Dcimg_display=0 '-Dcimg_date=""' '-Dcimg_time=""' -Dcimg_use_zlib
         -D_WIN32_WINNT=0x0A00 -DNOMINMAX)
libs=(-lz)
if [ -z "$PEP_GMIC_SMALL" ]; then # (a quick test build without these)
    defines+=(-Dcimg_use_png -Dcimg_use_jpeg -Dcimg_use_fftw3)
    libs=(-lpng -ljpeg -lfftw3_threads -lfftw3 -lz)
fi
flags=(-std=c++17 "${OPT:--O3}" -w -fopenmp -Wa,-mbig-obj -I"$here/gmichost" -I"$here/third_party/gmic" "${defines[@]}")

(cd "$here/gmichost" && "$windres" pepgmic.rc "$work/res.o")
"$cxx" "${flags[@]}" -c "$here/third_party/gmic/gmic.cpp" -o "$work/gmic.o" &
"$cxx" "${flags[@]}" -c "$here/gmichost/main.cpp" -o "$work/main.o"
wait $!
# A program without a window of its own (no console flashes up), with the stack G'MIC wants.
"$cxx" -static -fopenmp -mwindows -Wl,--stack,16777216 -s -o "$out/pepgmic.exe" "$work/main.o" "$work/gmic.o" "$work/res.o" \
    "${libs[@]}" -lgdi32 -lws2_32 -lshell32 -lpsapi
cp "$here/third_party/gmic/gmic_stdlib.gmic" "$here"/third_party/gmic/data/*.gmz "$out/"
ls -l "$out"
