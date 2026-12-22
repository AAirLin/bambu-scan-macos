#!/bin/zsh
set -eu
cd ${0:A:h}/../..
mkdir -p build
cache="${BAMBU_TEST_CACHE:-$HOME/Library/Application Support/BambuScanM5Lab/Cache/Metal}"
clang++ -std=c++17 -O2 -fobjc-arc -arch arm64 tests/m5/fusion.mm target/release/libptx2msl.a -framework Metal -framework Foundation -framework IOKit -o build/test-fusion
build/test-fusion "$cache"/51bcb5daa84be2fdbe395cd32758c8729ae36fb003f01750a6fbc2d509aafffa.msl
