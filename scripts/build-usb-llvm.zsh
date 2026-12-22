#!/bin/zsh
# Optional alternative to the GNU MinGW toolchain used by build_all.sh.
set -eu
: ${LLVM_MINGW:?Set LLVM_MINGW to an unpacked llvm-mingw toolchain}
root=${LLVM_MINGW:A}
cd ${0:A:h}/../wine-dlls/wineusb
mkdir -p build/x86_64-windows
sys=build/x86_64-windows/wineusb.sys
"$root/bin/x86_64-w64-mingw32-clang" -D_WIN32_WINNT=0x0A00 -I"$root/x86_64-w64-mingw32/include/ddk" -O2 -Wall -Wextra -Werror -std=gnu11 -fno-builtin -Wno-cast-function-type -shared -nostdlib -Wl,--subsystem,native -Wl,-e,DriverEntry wineusb.c -lntoskrnl -lntdll -lmsvcrt -o "$sys"
# llvm-mingw's shorter DOS header needs eight bytes of unused header space.
python3 - "$sys" <<'PY'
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
python3 ../cudart64_12/patch_wine_builtin.py "$sys"
"$root/bin/llvm-readobj" --coff-imports "$sys" |grep -E 'Name:|SRWLock'
