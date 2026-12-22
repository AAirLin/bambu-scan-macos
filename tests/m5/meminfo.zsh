#!/bin/zsh
# Optional: needs llvm-mingw and a Wine runtime. Uses a throwaway prefix.
set -eu -o pipefail
cd ${0:A:h}/../..
: ${LLVM_MINGW:?} ${WINE_BIN:?path to a wine executable}
cc="$LLVM_MINGW/bin/x86_64-w64-mingw32-clang"; tmp=$(mktemp -d /tmp/bs-meminfo.XXXXXX)
"$LLVM_MINGW/bin/llvm-dlltool" -m i386:x86-64 -d wine-dlls/cudart64_12/cudart64_12.def -D cudart64_12.dll -l "$tmp/libcudart.a"
"$cc" -O2 -c tests/m5/meminfo.c -o "$tmp/main.o"; "$cc" "$tmp/main.o" "$tmp/libcudart.a" -o "$tmp/meminfo.exe"
for n in dragon other Mesh; do "$cc" -O2 -DBUILD_DLL -shared tests/m5/meminfo.c "$tmp/libcudart.a" -o "$tmp/$n.dll"; done
"$LLVM_MINGW/bin/x86_64-w64-mingw32-clang++" -w -std=c++17 -O2 -static tests/cudart_harness/cudart_test.cpp "$tmp/libcudart.a" -o "$tmp/cudart_test.exe" -lopengl32 -lgdi32 -luser32
# Wine prefers the bridge in its own lib directory, so test a clone holding the new pair.
cp -cR "${WINE_BIN:h:h}" "$tmp/wine"; WINE_BIN="$tmp/wine/bin/${WINE_BIN:t}"
cp build/wine-dlls/x86_64-windows/cudart64_12.dll "$tmp/wine/lib/wine/x86_64-windows/"
cp build/wine-dlls/x86_64-unix/cudart64_12.so "$tmp/wine/lib/wine/x86_64-unix/"
export BAMBUSCAN_ENGINE_SOCK="$tmp/e.sock" BAMBUSCAN_METAL_CACHE="$tmp/cache" WINEPREFIX="$tmp/prefix" WINEDEBUG=-all
export WINEDLLOVERRIDES="winemenubuilder.exe=d;mscoree=d;mshtml=d;cudart64_12=b"
native/engine/bambuscan-engine --socket "$BAMBUSCAN_ENGINE_SOCK" --cache-dir "$tmp/cache" 2>"$tmp/engine.log" & pid=$!
trap '"${WINE_BIN:h}/wineserver" -k 2>/dev/null || true; kill $pid 2>/dev/null || true; rm -rf "$tmp"' EXIT
while [[ ! -S $BAMBUSCAN_ENGINE_SOCK ]]; do kill -0 $pid; sleep .05; done
"$WINE_BIN" wineboot -i >/dev/null 2>&1
cmp build/wine-dlls/x86_64-windows/cudart64_12.dll "$tmp/prefix/drive_c/windows/system32/cudart64_12.dll" || cp build/wine-dlls/x86_64-windows/cudart64_12.dll "$tmp/prefix/drive_c/windows/system32/"
cd "$tmp"
"$WINE_BIN" meminfo.exe 4096 | tr -d '\r'
BAMBUSCAN_KD_TABLE_MIB=2500 "$WINE_BIN" meminfo.exe 2500 | tr -d '\r'
BAMBUSCAN_KD_TABLE_MIB=0 BAMBUSCAN_DISABLE_MESH_MEMORY_FIX=1 "$WINE_BIN" meminfo.exe 0 | tr -d '\r'
"$WINE_BIN" cudart_test.exe | tr -d '\r' | tail -${HARNESS_LINES:-6}
# Optional local check against the installed SDK: BAMBU_TEST_EXTRA="program.exe argument"
if [[ -n ${BAMBU_TEST_EXTRA:-} ]]; then "$WINE_BIN" ${(z)BAMBU_TEST_EXTRA} "${BAMBU_TEST_EXTRA_ARG:-}" | tr -d '\r'; fi
