#!/bin/zsh
# Needs llvm-mingw, a Wine runtime with mesa-kk, and optionally MESA_DLL=/path/to/libgallium_wgl.dll to test.
# usage: context.zsh [rounds] [modes...]
set -eu -o pipefail
setopt no_monitor
cd ${0:A:h}/../..
: ${LLVM_MINGW:?} ${WINE_BIN:?path to a wine executable}
n=${1:-60}; (( $# )) && shift
kk="${WINE_BIN:h:h}/mesa-kk"; tmp=$(mktemp -d /tmp/bs-context.XXXXXX)
"$LLVM_MINGW/bin/x86_64-w64-mingw32-clang" -O2 -w tests/m5/context.c -o "$tmp/bs-context.exe" -lopengl32 -lgdi32 -luser32
cp "$kk/opengl32.dll" "$tmp/"; cp "${MESA_DLL:-$kk/libgallium_wgl.dll}" "$tmp/libgallium_wgl.dll"
export WINEPREFIX="$tmp/prefix" WINEDEBUG=-all WINEDLLOVERRIDES="winemenubuilder.exe=d;mscoree=d;mshtml=d;opengl32=n,b"
export MESA_GL_VERSION_OVERRIDE=4.6 MESA_GLSL_VERSION_OVERRIDE=460 mesa_glthread=false
trap '"${WINE_BIN:h}/wineserver" -k 2>/dev/null || true; rm -rf "$tmp"' EXIT
"$WINE_BIN" wineboot -i >/dev/null 2>&1
cd "$tmp"; failed=0
for mode in ${@:-0 1 2 3 4 5 7 9 15 16 21 37 39 64 65 67};do for m in ${=mode};do
  : >out; DYLD_LIBRARY_PATH="$kk/vulkan" "$WINE_BIN" bs-context.exe $m $n >out 2>/dev/null & job=$!
  for i in {1..3000};do grep -q READY out && break; kill -0 $job 2>/dev/null || break; sleep .1;done; sleep 2
  pid=$(pgrep -f "bs-context.exe $m $n" | head -1 || true)
  live=$(heap $pid 2>/dev/null | awk '/WineMetalView/{v=$1} /AGXG[0-9A-Z]*FamilyTexture /{t=$1} END{print v+0,t+0}')
  size=$(footprint $pid 2>/dev/null | awk -F'Footprint: ' '/Footprint/{split($2,a," \\(");print a[1];exit}')
  echo "mode $m: ${live% *} views, ${live#* } textures after $n contexts, $size"
  grep -q READY out && (( ${live% *} > 0 && ${live% *} <= 4 )) || failed=1
  pkill -f "bs-context.exe $m $n" || true; wait $job 2>/dev/null || true
done;done
(( failed )) && { echo 'FAIL context: surfaces were left behind or the program stopped'; exit 1; }
echo 'PASS context: every closed window released its surface'
