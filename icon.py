#!/usr/bin/env python3
"""icon.py <exe> <out.iconset>: the game's own 32x32 icon, enlarged without blur, as PNGs for iconutil."""
import os, struct, sys, zlib, pefile
pe = pefile.PE(sys.argv[1]); res = {}
for e in pe.DIRECTORY_ENTRY_RESOURCE.entries:
    for n in e.directory.entries:
        d = n.directory.entries[0].data.struct; res[e.id, n.id] = pe.get_data(d.OffsetToData, d.Size)
b = res[3, struct.unpack_from('<H', res[14, 2], 18)[0]]
W = 32; pal = [b[40 + 4 * i:43 + 4 * i][::-1] for i in range(16)]; xor = 40 + 64; an = xor + W * W // 2; px = {}
for y in range(W):
    r = W - 1 - y
    for x in range(W):
        c = b[xor + r * 16 + x // 2] >> (0 if x & 1 else 4) & 15
        px[x, y] = bytes(4) if b[an + r * 4 + x // 8] >> (7 - x % 8) & 1 else pal[c] + b'\xff'
def png(path, n):
    k = max(1, n * 7 // 8 // W) if n > 32 else n / W; m = int((n - W * k) // 2)
    rows = b''.join(b'\0' + b''.join(px.get((int((x - m) // k), int((y - m) // k)), bytes(4)) for x in range(n)) for y in range(n))
    ch = lambda t, v: struct.pack('>I', len(v)) + t + v + struct.pack('>I', zlib.crc32(t + v))
    open(path, 'wb').write(b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>2I5B', n, n, 8, 6, 0, 0, 0)) + ch(b'IDAT', zlib.compress(rows)) + ch(b'IEND', b''))
os.makedirs(sys.argv[2], exist_ok=True)
for n in (16, 32, 128, 256, 512):
    png(f'{sys.argv[2]}/icon_{n}x{n}.png', n); png(f'{sys.argv[2]}/icon_{n}x{n}@2x.png', 2 * n)
