set -eu
cd ${0:A:h}/../..
mkdir -p build
bridge=${LAB_BRIDGE:-$PWD/build/wine-dlls/x86_64-unix/cudart64_12.so}
[[ -f $bridge ]] || { echo "Missing bridge: $bridge" >&2; exit 1; }
clang++ -std=c++17 -O2 -fobjc-arc -arch arm64 tests/m5/fence-server.mm target/release/libptx2msl.a -framework Metal -framework Foundation -framework IOKit -o build/fence-server
clang -O2 -arch x86_64 -Iwine-dlls/cudart64_12 -Iinclude tests/m5/fence-client.c -o build/fence-client
export BAMBUSCAN_ENGINE_SOCK="./build/fence-$$.sock"
ready="./build/ready-$$"
for i in {1..5};do
 for name in Baseline Lab;do
   if [[ $name == Baseline ]];then so=${BASELINE_BRIDGE:-}; [[ -f $so ]] || continue
   else so=$bridge; fi
   build/fence-server "$BAMBUSCAN_ENGINE_SOCK" "$ready" & pid=$!
   while [[ ! -S $BAMBUSCAN_ENGINE_SOCK ]]; do kill -0 $pid || exit 1; sleep 0.01; done
   build/fence-client "$so" "$ready" "$name"
   wait $pid
 done
done
# Exercise rapid completions with the actual x86_64 bridge, not a mock client.
count=${BAMBU_FENCE_N:-20000}
build/fence-server "$BAMBUSCAN_ENGINE_SOCK" "$ready" "$count" & pid=$!
while [[ ! -S $BAMBUSCAN_ENGINE_SOCK ]];do kill -0 $pid || exit 1;sleep .01;done
build/fence-client "$bridge" "$ready" Lab "$count"
wait $pid
