#!/bin/zsh
set -eu
cd ${0:A:h}/../..
mkdir -p build
bridge=${LAB_BRIDGE:-$PWD/build/wine-dlls/x86_64-unix/cudart64_12.so}
[[ -f $bridge ]] || { echo "Missing bridge: $bridge" >&2; exit 1; }
clang++ -std=c++17 -O2 -fobjc-arc -arch arm64 tests/m5/memset-server.mm target/release/libptx2msl.a -framework Metal -framework Foundation -framework IOKit -o build/memset-server
clang -O2 -arch x86_64 -Iwine-dlls/cudart64_12 -Iinclude tests/m5/memset-client.c -o build/memset-client
export BAMBUSCAN_ENGINE_SOCK="./build/memset-$$.sock"
ready="./build/memset-ready-$$"
for i in {1..4};do
 for name in old new; do
   if [[ $name = old ]];then so=${OLD_BRIDGE:-}; [[ -f $so ]] || continue
   else so="$bridge"; fi
   build/memset-server "$BAMBUSCAN_ENGINE_SOCK" "$ready" & pid=$!
   while [[ ! -S $BAMBUSCAN_ENGINE_SOCK ]]; do kill -0 $pid || exit 1; sleep .02; done
   build/memset-client "$so" "$ready" "$name"; wait $pid
 done
done
