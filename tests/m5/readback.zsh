#!/bin/zsh
# Needs llvm-mingw, a Wine runtime with mesa-kk, and optionally MESA_DLL=/path/to/libgallium_wgl.dll to test.
set -eu -o pipefail
cd ${0:A:h}/../..
: ${LLVM_MINGW:?} ${WINE_BIN:?path to a wine executable}
kk="${WINE_BIN:h:h}/mesa-kk"; tmp=$(mktemp -d /tmp/bs-readback.XXXXXX)
"$LLVM_MINGW/bin/x86_64-w64-mingw32-clang" -O2 -w tests/m5/readback.c -o "$tmp/readback.exe" -lopengl32 -lgdi32 -luser32
cp "$kk/opengl32.dll" "$tmp/"; cp "${MESA_DLL:-$kk/libgallium_wgl.dll}" "$tmp/libgallium_wgl.dll"
export WINEPREFIX="$tmp/prefix" WINEDEBUG=-all WINEDLLOVERRIDES="winemenubuilder.exe=d;mscoree=d;mshtml=d;opengl32=n,b"
export MESA_GL_VERSION_OVERRIDE=4.6 MESA_GLSL_VERSION_OVERRIDE=460 mesa_glthread=false
trap '"${WINE_BIN:h}/wineserver" -k 2>/dev/null || true; rm -rf "$tmp"' EXIT
"$WINE_BIN" wineboot -i >/dev/null 2>&1
cd "$tmp"
DYLD_LIBRARY_PATH="$kk/vulkan" "$WINE_BIN" readback.exe ${1:-20} ${2:-24} ${3:-3} 2>/dev/null | tr -d '\r'
