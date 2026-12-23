#!/usr/bin/env python3
"""Fix two defects in the bundled Mesa zink driver (libgallium_wgl.dll).

1. Crash. A context keeps "last_batch_state", the batch it submitted last. zink recycles a batch as soon as it
   has completed and then clears that pointer. zink_fence_wait() and zink_flush() expect that; two places do not:
     zink_wait_on_batch()   flush, then read last_batch_state->batch_id
     flush_batch()          the same after starting a new batch, on the low-memory (stall) path
   If the GPU finishes before the driver gets there, the application crashes. An empty pointer means that every
   submitted batch has completed, so there is nothing to wait for: skip the wait.

2. Leak. Leaving a window that was never drawn to stores a reference in ctx->needs_present. A flush with work or
   a new framebuffer drops it; zink_context_destroy() releases ctx->swapchain but forgets this one. The window's
   swapchain, surface and images then stay for the life of the process. Bambu Scan does this once per second.
   Drop the reference where the other one is dropped.

Only the exact driver build shipped with the app is accepted. A driver rebuilt from source needs the two checks
and zink_resource_reference(&ctx->needs_present, NULL) in zink_context_destroy()."""
import argparse
import hashlib
import os
import struct
import sys
import tempfile
from pathlib import Path

ORIGINAL = '4898e0f3ba98c27266f8bedbdfe588cf325f1c28bee421fd15e8413c3eda4675'
IDLE_BATCH = 'dc56c468c4da6c14a40a5192fdd5fba75a901475379555edd7a96d1620d8cc4b'  # step 1 only, installed earlier
PATCHED = '1b10c498e6c1bc4a1069a269046c9fac74c40d546f3524a5a53c5589d9587efe'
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


DESTROY_BEGIN, DESTROY_END, DESTROY_UNWIND = 0xcd5800, 0xcd668e, 0x11dc408
RELEASE_AT = 0xcd5a50                              # mov rdx,[rbx+93b8h]   (ctx->swapchain)
CAVE, TEXT_VA, TEXT_SIZE, TEXT_RAW = 0xd35340, 0x1000, 0xd34340, 0xd34400
XDATA_VA, XDATA_SIZE = 0x11a0000, 0x4f738


class Image:
    def __init__(self, data):
        self.out = bytearray(data)
        self.pe = struct.unpack_from('<I', data, 0x3c)[0]
        self.headers = self.pe + 24 + struct.unpack_from('<H', data, self.pe + 20)[0]
        self.count = struct.unpack_from('<H', data, self.pe + 6)[0]

    def section(self, rva):
        for i in range(self.count):
            header = self.headers + 40 * i + 8
            size, va, raw, start = struct.unpack_from('<IIII', self.out, header)
            if va <= rva < va + raw:
                return header, size, va, raw, start
        raise ValueError(f'address {rva:#x} is not in the file')

    def offset(self, rva):
        _, _, va, _, start = self.section(rva)
        return start + rva - va

    def replace(self, rva, old, new):
        at = self.offset(rva)
        if len(old) != len(new) or self.out[at:at + len(old)] != old:
            raise ValueError(f'unexpected code at {rva:#x}')
        self.out[at:at + len(new)] = new

    def append(self, va, size, new):
        """Use the zero padding behind a section."""
        header, old_size, start, raw, _ = self.section(va)
        if (start, old_size) != (va, size) or size + len(new) > raw:
            raise ValueError(f'unexpected section at {va:#x}')
        self.replace(va + size, bytes(len(new)), new)
        struct.pack_into('<I', self.out, header, size + len(new))
        return va + size

    def exceptions(self):
        return self.pe + 24 + 112 + 8 * 3


def fix_idle_batch(image):
    for rva, old, new in PATCHES:
        image.replace(rva, bytes.fromhex(old), bytes.fromhex(new))
    # The first function grew into its padding; keep its unwind range exact.
    pdata, length = struct.unpack_from('<II', image.out, image.exceptions())
    base = image.offset(pdata)
    hits = [i for i in range(base, base + length, 12) if struct.unpack_from('<I', image.out, i)[0] == WAIT_BEGIN]
    if len(hits) != 1 or struct.unpack_from('<I', image.out, hits[0] + 4)[0] != WAIT_END:
        raise ValueError('unexpected unwind data')
    struct.pack_into('<I', image.out, hits[0] + 4, WAIT_NEW_END)


def fix_leak(image):
    jump = lambda at, to: b'\xe9' + struct.pack('<i', to - (at + 5))
    load = bytes.fromhex('488b93b8930000')         # mov rdx,[rbx+93b8h]
    # Same sequence as the compiler's own for ctx->swapchain, which is why rbp is free here.
    code = bytes.fromhex(
        '488b93b8940000'                           # mov rdx,[rbx+94b8h]        ctx->needs_present
        '4885d2' '742a'                            # test rdx,rdx; je out
        '48c783b894000000000000'                   # mov qword [rbx+94b8h],0
        'f0832a01' '7519'                          # L: lock sub dword [rdx],1; jne out
        '488b6a68' '488b4270' '4889c1'             # mov rbp,[rdx+68h] (next); mov rax,[rdx+70h] (screen); mov rcx,rax
        'ff90d8070000'                             # call [rax+7d8h]            resource_destroy
        '4889ea' '4885d2' '75e1'                   # mov rdx,rbp; test rdx,rdx; jne L
    ) + load                                       # out:
    code += jump(CAVE + len(code), RELEASE_AT + len(load))
    if image.append(TEXT_VA, TEXT_SIZE, code) != CAVE:
        raise ValueError('unexpected layout')
    image.replace(RELEASE_AT, load, jump(RELEASE_AT, CAVE) + b'\x66\x90')
    # The new block runs in zink_context_destroy()'s frame: chain its unwind data to that function.
    parent = struct.pack('<III', DESTROY_BEGIN, DESTROY_END, DESTROY_UNWIND)
    unwind = image.append(XDATA_VA, XDATA_SIZE, b'\x21\0\0\0' + parent)
    pdata, length = struct.unpack_from('<II', image.out, image.exceptions())
    table = image.offset(pdata)
    if parent not in (bytes(image.out[i:i + 12]) for i in range(table, table + length, 12)) or \
            struct.unpack_from('<I', image.out, table + length - 8)[0] > CAVE:
        raise ValueError('unexpected unwind data')
    image.append(pdata, length, struct.pack('<III', CAVE, CAVE + len(code), unwind))
    struct.pack_into('<I', image.out, image.exceptions() + 4, length + 12)


def patched(data):
    state = hashlib.sha256(data).hexdigest()
    if state not in (ORIGINAL, IDLE_BATCH):
        raise ValueError('unknown driver build')
    image = Image(data)
    if state == ORIGINAL:
        fix_idle_batch(image)
        if hashlib.sha256(image.out).hexdigest() != IDLE_BATCH:
            raise ValueError('unexpected result')
    fix_leak(image)
    if hashlib.sha256(image.out).hexdigest() != PATCHED:
        raise ValueError('unexpected result ' + hashlib.sha256(image.out).hexdigest())
    return bytes(image.out)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('dll', type=Path)
    parser.add_argument('--output', type=Path, help='default: replace the file')
    args = parser.parse_args()
    data = args.dll.read_bytes()
    if hashlib.sha256(data).hexdigest() == PATCHED:
        print('zink fixes already present')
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
    print('zink fixes applied', hashlib.sha256(out).hexdigest())
    return 0


if __name__ == '__main__':
    sys.exit(main())
