#!/bin/zsh
# Single-command, local-only regression. No scanner, Wine prefix or UI required.
set -eu
cd ${0:A:h}/..
source scripts/build-metal.zsh
cargo test --locked
python3 tests/m5/status.py
bash scripts/verify_clean_dist.sh --repo-only
unset BAMBUSCAN_DISABLE_STAMP BAMBUSCAN_DISABLE_KD_STACK BAMBUSCAN_DISABLE_KD_ORDER BAMBUSCAN_DISABLE_FUSION_MSL BAMBUSCAN_METAL_PROFILE
unset BAMBUSCAN_DISABLE_UNIQUE BAMBUSCAN_DISABLE_FUSION_POOL BAMBUSCAN_DISABLE_NATIVE_DRAW BAMBUSCAN_M5_DIAG BAMBU_TEST_LOCAL_ONLY
export LAB_BRIDGE="${LAB_BRIDGE:-$PWD/build/wine-dlls/x86_64-unix/cudart64_12.so}"
for test in fusion-math thermal scratch fence memset copy slabs;do zsh tests/m5/$test.zsh;done
if [[ ${1:-} == --no-cache ]];then
  echo 'PASS cache-independent checks only; fusion translation, thread stacks, draw, unique and radix NOT run.'
  exit 0
fi
cache="${BAMBU_TEST_CACHE:-$HOME/Library/Application Support/BambuScanM5Lab/Cache/Metal}"
[[ -d $cache ]] || { echo 'No matching shader cache. Set BAMBU_TEST_CACHE, or use --no-cache for a partial run.' >&2;exit 2; }
for test in fusion stack draw radix test;do zsh tests/m5/$test.zsh;done
echo 'PASS Metal regression (including cache-dependent kernels)'
