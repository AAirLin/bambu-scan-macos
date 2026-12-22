#!/bin/zsh
set -eu
cd ${0:A:h}/../..
mkdir -p build
clang++ -std=c++17 -O2 -fobjc-arc -arch arm64 tests/m5/fusion-math.mm -framework Metal -framework Foundation -o build/test-fusion-math
build/test-fusion-math
