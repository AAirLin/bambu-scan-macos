#!/bin/zsh
set -eu
cd ${0:A:h}/../..
mkdir -p build
cache="${BAMBU_TEST_CACHE:-$HOME/Library/Application Support/BambuScanM5Lab/Cache/Metal}"
clang++ -std=c++17 -O2 -fobjc-arc -arch arm64 tests/m5/stack.mm target/release/libptx2msl.a -framework Metal -framework Foundation -framework IOKit -o build/test-stack
build/test-stack "$cache"/{6fd436acfe9f0892e1792d36277da67398af55c3452ce1c4514626b39825cc3f,36999d460587e261876d02c94c6e43ff86ff523169d869349efd038dbdf61a2a,c9d1af14f35b9edec4ad403acae70f66b1598b690bc3b20bdc27cc3ae0978f01}.msl
