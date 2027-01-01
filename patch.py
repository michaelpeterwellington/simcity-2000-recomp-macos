#!/usr/bin/env python3
"""patch.py <in.exe> <out.exe> <in.json> <out.json>: sc2kfix's small code patches, made before the EXE is translated.

The addresses and the fixes are from sc2kfix (MIT, (c) 2025-2026 OpenCity Foundation,
https://github.com/sc2kfix/sc2kfix, hooks/hook_sc2k1996_miscellaneous.cpp). Each patch checks
the bytes it replaces, and its instructions are listed afresh in the function catalog. Fixes that replace a whole function are in src/fixes.c.
"""
import json, struct, sys
import capstone
P = [
    # the toolbar loses the mouse: forget the button, don't redraw button -1
    (0x424CEA, 'eb1f', 'eb35'),
    # start at the Maxis Presents picture, not the movie, which needs the CD
    (0x4051C7, 'c7812403000010000000', 'c7812403000001000000'),
    # the City Map's "city centre" marker on the Land Value tab tested an orphaned variable
    (0x487B37, '66833dd0c44c0007', '66833d04a44c0007'),
    # cancelling the sign dialog left an orphaned label
    (0x44D893, '8b07c6043000', '90' * 6),
    # bonds ignored the credit rating: 25000 * bonds / (value + 1), not 2500
    (0x41B279, 'a1e8c44c00c1e0028d0c808d14898b0dd0a44c008d04922bd2418d0480f7f1',
     '6905e8c44c00a8610000' '8b0dd0a44c00' '41' '2bd2' 'f7f1' + '90' * 10),
]
d = bytearray(open(sys.argv[1], 'rb').read())
pe = struct.unpack_from('<I', d, 60)[0]; n = struct.unpack_from('<H', d, pe + 6)[0]; o = pe + 24 + struct.unpack_from('<H', d, pe + 20)[0]
for va, old, new in P:
    old, new = bytes.fromhex(old), bytes.fromhex(new); assert len(old) == len(new), hex(va)
    for i in range(n):
        vs, v, rs, r = struct.unpack_from('<4I', d, o + 40 * i + 8)
        if v <= va - 0x400000 < v + rs: at = va - 0x400000 - v + r
    if d[at:at + len(old)] != old: sys.exit(f'{va:#x}: not the 1996 Special Edition SIMCITY.EXE')
    d[at:at + len(new)] = new
open(sys.argv[2], 'wb').write(d); print(f'{len(P)} code patches')

md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32); cat = json.load(open(sys.argv[3])); done = set()
for f in cat['functions'].values() if isinstance(cat['functions'], dict) else cat['functions']:
    for b in f.get('blocks', []):
        for va, old, new in P:
            end = va + len(new) // 2
            if b['start'] <= va and end <= b['end']:
                keep = [i for i in b['instructions'] if not va <= i['address'] < end]
                fresh = [dict(address=i.address, mnemonic=i.mnemonic, op_str=i.op_str, bytes=i.bytes.hex()) for i in md.disasm(bytes.fromhex(new), va)]
                assert sum(len(i['bytes']) // 2 for i in fresh) == end - va
                b['instructions'] = sorted(keep + fresh, key=lambda i: i['address']); done.add(va)
assert len(done) == len(P), 'a patch is not inside one block'
json.dump(cat, open(sys.argv[4], 'w')); print(len(done), 'places listed afresh')
