#!/bin/zsh
# Build the Windows half of the CUDA bridge with llvm-mingw instead of GNU MinGW.
set -eu
: ${LLVM_MINGW:?Set LLVM_MINGW to an unpacked llvm-mingw toolchain}
root=${LLVM_MINGW:A}
cd ${0:A:h}/../wine-dlls/cudart64_12
out=../../build/wine-dlls/x86_64-windows
mkdir -p "$out"
dll="$out/cudart64_12.dll"
"$root/bin/x86_64-w64-mingw32-clang" -O2 -Wall -Wextra -Werror -Wno-unused-but-set-global -shared -DWIN32_LEAN_AND_MEAN cudart64_12.c cudart64_12.def -o "$dll" -lkernel32 -Wl,-s
# The builtin marker needs 0x80 bytes of DOS header; llvm's linker leaves 0x78.
python3 - "$dll" <<'PY'
from pathlib import Path
import sys,struct
f=Path(sys.argv[1]);data=bytearray(f.read_bytes())
u=lambda i:struct.unpack_from('<I',data,i)[0]
h=lambda i:struct.unpack_from('<H',data,i)[0]
p=u(60)
if p<128:
    if p!=120 or data[p:p+4]!=b'PE\0\0': raise ValueError('unknown PE layout')
    end=p+24+h(p+20)+40*h(p+6)
    if end+8>u(p+24+60) or any(data[end:end+8]):raise ValueError('no slack in PE header')
    data[128:end+8]=data[p:end];struct.pack_into('<I',data,60,128);f.write_bytes(data)
PY
python3 patch_wine_builtin.py "$dll"
