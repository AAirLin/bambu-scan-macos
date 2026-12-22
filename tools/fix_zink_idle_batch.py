#!/usr/bin/env python3
"""Fix a null dereference in the bundled Mesa zink driver (libgallium_wgl.dll).

A context keeps "last_batch_state", the batch it submitted last. zink recycles a batch as soon as it has
completed and then clears that pointer. zink_fence_wait() and zink_flush() expect that; two places do not:

  zink_wait_on_batch()   flush, then read last_batch_state->batch_id
  flush_batch()          the same after starting a new batch, on the low-memory (stall) path

If the GPU finishes before the driver gets there, the application crashes. An empty pointer means that every
submitted batch has completed, so there is nothing to wait for: skip the wait. Nothing else changes.

Only the exact driver build shipped with the app is accepted. A driver rebuilt from source needs the same two
checks in zink_context.c."""
import argparse
import hashlib
import os
import struct
import sys
import tempfile
from pathlib import Path

ORIGINAL = '4898e0f3ba98c27266f8bedbdfe588cf325f1c28bee421fd15e8413c3eda4675'
PATCHED = 'dc56c468c4da6c14a40a5192fdd5fba75a901475379555edd7a96d1620d8cc4b'
# RVA, original bytes, replacement
PATCHES = [
    # mov rdx,[rax]; jmp wait          ->  test rax,rax; je return; mov rdx,[rax]; jmp wait
    (0xd2fde1, '488b10eb97' + '90' * 5, '4885c074e0488b10eb92'),
    # mov rdx,[rax]; mov r8,-1; mov rcx,rsi; call wait; mov rax,[rbx]; jmp out
    #   ->  test rax,rax; je L; mov rdx,[rax]; or r8,-1; mov rcx,rsi; call wait; L: mov rax,[rbx]; jmp out
    (0x6eb2e0, '488b10' '49c7c0ffffffff' '4889f1' 'e8ee746200' '488b03' 'e914fcffff' '660f1f440000',
     '4885c0' '740f' '488b10' '4983c8ff' '4889f1' 'e8ec746200' '488b03' 'e912fcffff' '0f1f4000'),
]
WAIT_BEGIN, WAIT_END, WAIT_NEW_END = 0xd2fd70, 0xd2fde6, 0xd2fdeb


def patched(data):
    if hashlib.sha256(data).hexdigest() != ORIGINAL:
        raise ValueError('unknown driver build')
    out = bytearray(data)
    pe = struct.unpack_from('<I', data, 0x3c)[0]
    sections = pe + 24 + struct.unpack_from('<H', data, pe + 20)[0]
    table = [struct.unpack_from('<IIII', data, sections + 40 * i + 8) for i in range(struct.unpack_from('<H', data, pe + 6)[0])]

    def offset(rva):
        for size, va, raw, start in table:
            if va <= rva < va + min(size, raw):
                return start + rva - va
        raise ValueError(f'address {rva:#x} is not in the file')

    for rva, old, new in PATCHES:
        old, new, at = bytes.fromhex(old), bytes.fromhex(new), offset(rva)
        if len(old) != len(new) or data[at:at + len(old)] != old:
            raise ValueError(f'unexpected code at {rva:#x}')
        out[at:at + len(new)] = new
    # The first function grew into its padding; keep its unwind range exact.
    pdata, length = struct.unpack_from('<II', data, pe + 24 + 112 + 8 * 3)
    base = offset(pdata)
    hits = [i for i in range(base, base + length, 12) if struct.unpack_from('<I', data, i)[0] == WAIT_BEGIN]
    if len(hits) != 1 or struct.unpack_from('<I', data, hits[0] + 4)[0] != WAIT_END:
        raise ValueError('unexpected unwind data')
    struct.pack_into('<I', out, hits[0] + 4, WAIT_NEW_END)
    if hashlib.sha256(out).hexdigest() != PATCHED:
        raise ValueError('unexpected result')
    return bytes(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('dll', type=Path)
    parser.add_argument('--output', type=Path, help='default: replace the file')
    args = parser.parse_args()
    data = args.dll.read_bytes()
    if hashlib.sha256(data).hexdigest() == PATCHED:
        print('zink idle-batch fix already present')
        return 0
    try:
        out = patched(data)
    except (ValueError, struct.error) as error:
        print(f'{args.dll.name}: {error}; left unchanged', file=sys.stderr)
        return 1
    target = args.output or args.dll
    with tempfile.NamedTemporaryFile(dir=target.parent, delete=False) as tmp:
        tmp.write(out)
    os.chmod(tmp.name, args.dll.stat().st_mode & 0o777)
    os.replace(tmp.name, target)
    print('zink idle-batch fix applied', hashlib.sha256(out).hexdigest())
    return 0


if __name__ == '__main__':
    sys.exit(main())
