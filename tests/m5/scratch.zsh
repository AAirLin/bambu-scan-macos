#!/bin/zsh
set -eu
cd ${0:A:h}/../..
mkdir -p build
clang++ -std=c++17 -O2 -fobjc-arc -arch arm64 tests/m5/scratch.mm target/release/libptx2msl.a -framework Metal -framework Foundation -framework IOKit -o build/test-scratch
build/test-scratch
