#!/usr/bin/env python3
"""Generate deterministic, deliberately pixelated 64x64 voxel material maps.

A map texel is the complete color of one voxel face, not a texture within it.
Coordinates and clusters wrap at tile boundaries.
"""
import math, random, struct, zlib
from pathlib import Path
root = Path(__file__).resolve().parents[1]
out = root/'assets'/'materials'; out.mkdir(parents=True, exist_ok=True)
size=64
materials=[('grass',(91,133,69)),('dirt',(130,94,65)),('stone',(137,140,140)),('sand',(202,186,139)),('gravel',(119,116,109)),('bark',(91,68,47)),('wood',(174,139,91)),('leaves',(68,130,52))]
def png(path, pixels):
    def chunk(kind,data): return struct.pack('>I',len(data))+kind+data+struct.pack('>I',zlib.crc32(kind+data)&0xffffffff)
    scan=b''.join(b'\0'+bytes(c for p in pixels[y*size:(y+1)*size] for c in p) for y in range(size))
    path.write_bytes(b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',size,size,8,6,0,0,0))+chunk(b'IDAT',zlib.compress(scan,9))+chunk(b'IEND',b''))
for m,(name,base) in enumerate(materials):
    rng=random.Random(1201+m)
    # A small, discrete palette and coarse pixel clusters with sparse flecks.
    patches=[[rng.randrange(-2,3) for x in range(16)] for y in range(16)]
    speckle=[[rng.randrange(16) for x in range(size)] for y in range(size)]
    pixels=[]
    for y in range(size):
        for x in range(size):
            value=patches[y//4][x//4]
            if speckle[y][x]==0: value-=1
            if speckle[y][x]==1: value+=1
            if name=='bark':
                value+=(-1 if (x+(y//12)%2)%7 in (0,1) else 0)
            elif name=='wood':
                radius=math.hypot(x-32,y-32)
                value+=(-1 if int(radius)%7 in (0,1) else 0)
            elif name=='gravel':
                value+=(1 if (x%5==0 or y%5==0) else 0)
            value=max(-3,min(3,value))
            variation=value*9
            rgb=[max(0,min(255,c+round(variation*f))) for c,f in zip(base,(1,.95,.8))]
            pixels.append((*rgb,255))
    png(out/(name+'.png'),pixels)
