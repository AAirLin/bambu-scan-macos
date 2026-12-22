#!/bin/zsh
set -eu
cd ${0:A:h}/../..
mkdir -p build
cache="${BAMBU_TEST_CACHE:-$HOME/Library/Application Support/BambuScanM5Lab/Cache/Metal}"
clang++ -std=c++17 -O2 -fobjc-arc -arch arm64 tests/m5/draw.mm target/release/libptx2msl.a -framework Metal -framework Foundation -framework IOKit -o build/test-draw
build/test-draw "$cache"/dda99fa2278d8de65c3da93548116877d22c51751d8812de2613ee3da395c6fd.msl
