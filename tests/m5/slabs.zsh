#!/bin/zsh
# The shipped engine under the descriptor limits of an app started from Finder (soft 256), and with a hard
# limit of 256 as well: the second one only passes if allocations hold no descriptor at all.
set -eu
setopt no_monitor
cd ${0:A:h}/../..
bridge=${LAB_BRIDGE:-$PWD/build/wine-dlls/x86_64-unix/cudart64_12.so}; engine=${LAB_ENGINE:-$PWD/native/engine/bambuscan-engine}
mkdir -p build
clang -O2 -arch x86_64 -Iwine-dlls/cudart64_12 -Iinclude tests/m5/slabs.c -o build/test-slabs
export BAMBUSCAN_ENGINE_SOCK="./build/slabs-$$.sock"
for hard in unlimited 256;do
  (ulimit -Sn 256; [[ $hard = 256 ]] && ulimit -Hn 256; exec "$engine" --socket "$BAMBUSCAN_ENGINE_SOCK" --cache-dir build/slabs-cache 2>build/slabs.log) & pid=$!
  for i in {1..200};do [[ -S $BAMBUSCAN_ENGINE_SOCK ]] && break; sleep .05;done
  build/test-slabs "$bridge" ${1:-1000} || { kill $pid; tail -2 build/slabs.log; exit 1; }
  kill $pid; wait $pid 2>/dev/null || true
done
echo 'PASS slabs: soft and hard limit of 256 descriptors'
