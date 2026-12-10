# SPDX-License-Identifier: Apache-2.0
"""Deterministic, original synthetic images; no external assets or Python packages."""
import random
import struct
import zlib


def png(path, w, h, seed=None, depth=8, pattern='noise'):
    rng = random.Random(401 if seed is None else seed)
    maximum = (1 << depth) - 1
    rows = []
    for y in range(h):
        values = []
        for x in range(w):
            if pattern == 'formula':
                rgb = ((x*59+y*13)%256, (x*17+y*71)%256, (x*37+y*29)%256)
                alpha = (x*63+y*41)%256
            elif pattern == 'gradient':
                rgb = (x*255//max(w-1, 1), y*255//max(h-1, 1), (x+y)*255//max(w+h-2, 1))
                alpha = (0, 127, 128, 255)[x%4]
            elif pattern == 'dedup':
                rgb = ((x%4)*59, (y%4)*71, ((x+y)%4)*37)
                alpha = (0, 127, 128, 255)[x%4]
            else:
                rgb = tuple(rng.randrange(256) for _ in range(3))
                alpha = (0, 127, 128, 255)[(y*w+x)%4]
            samples = (*rgb, alpha)
            values.extend(v if depth == 8 else v*257 + ((x+y)%2 if v < 255 else 0) for v in samples)
        rows.append(b'\0' + (bytes(values) if depth == 8 else struct.pack('>'+'H'*len(values), *values)))
    def chunk(tag, data):
        return struct.pack('>I', len(data))+tag+data+struct.pack('>I', zlib.crc32(tag+data)&0xffffffff)
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w,h,depth,6,0,0,0)) + chunk(b'IDAT', zlib.compress(b''.join(rows), 9)) + chunk(b'IEND', b''))


def create(directory):
    for w, h in [(1,1),(1,5),(2,3),(3,3),(3,5),(5,3),(4,4),(7,9),(8,8),(9,5),(16,1),(1,16)]:
        png(directory/f'rgba-{w}x{h}.png', w,h,401+w+h)
    png(directory/'sample.png',5,3,pattern='formula')
    png(directory/'rgba16.png',5,3,depth=16)
    for pattern in ('noise','gradient','dedup'):
        png(directory/f'{pattern}.png',32,32,pattern=pattern)
    for name,w,h,value in [('a',4,4,0),('b',4,4,1),('small',1,1,0)]:
        (directory/f'{name}.ppm').write_bytes(f'P6\n{w} {h}\n255\n'.encode()+bytes([value])*(w*h*3))
    for w,h in [(5,3),(9,5)]:
        for bits in (8,16):
            values = [(i*173+17)%((1<<bits)-1) for i in range(w*h*3)]
            data = bytes(values) if bits == 8 else struct.pack('>'+'H'*len(values),*values)
            (directory/f'rgb{bits}-{w}x{h}.ppm').write_bytes(f'P6\n{w} {h}\n{(1<<bits)-1}\n'.encode()+data)
