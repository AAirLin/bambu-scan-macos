set -eu
cd ${0:A:h}/../..
clang++ -std=c++17 -O2 -fobjc-arc -arch arm64 tests/m5/unique.mm target/release/libptx2msl.a -framework Metal -framework Foundation -framework IOKit -o build/test-unique
cache="${BAMBU_TEST_CACHE:-$HOME/Library/Application Support/BambuScanM5Lab/Cache/Metal}"
build/test-unique "$cache"/{bc821b,51bcb5,09fa37,90d670,93d329,2715d4}*.msl
