#!/bin/zsh
set -eu
cd ${0:A:h}/../..
unset BAMBUSCAN_DISABLE_RADIX
cache="${BAMBU_TEST_CACHE:-$HOME/Library/Application Support/BambuScanM5Lab/Cache/Metal}"
python3 - "$cache" <<'PY'
import json,sys,pathlib,re
src=pathlib.Path('native/metal-runtime/bs_radix.inc').read_text()
names=re.findall(r'"(_ZN3cub[^"\n]*DeviceRadixSort[^"\n]+)"',src)
assert len(names)==3
layouts=[(32,[8,8,4,4,4,1]),(16,[8]),(80,[8]*8+[4,4,4,1])]
meta=json.loads(next(pathlib.Path(sys.argv[1]).glob('8d13f1d663*ptxmeta-v1')).read_bytes()[32:]); kernels={k['name']:k for k in meta['kernels']}
for name,(size,sizes) in zip(names,layouts):
 k=kernels[name];assert k['param_total_bytes']==size
 assert [(p['offset'],p['size_bytes']) for p in k['params']]==[(sum(sizes[:i]),sz) for i,sz in enumerate(sizes)]
print('PASS local CUB ABI: histogram=32 scan=16 pass=80')
PY
clang++ -std=c++17 -O2 -fobjc-arc -arch arm64 tests/m5/radix.mm target/release/libptx2msl.a -framework Metal -framework Foundation -framework IOKit -o build/test-radix
build/test-radix
