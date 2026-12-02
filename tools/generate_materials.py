#!/usr/bin/env python3
"""Generate compact, deterministic pixel art material tiles; one texel per 10 cm voxel."""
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
allpixels=[]
for m,(name,base) in enumerate(materials):
    rng=random.Random(1201+m)
    grid=[[rng.uniform(-1,1) for x in range(8)] for y in range(8)]
    pixels=[]
    for y in range(size):
        for x in range(size):
            # Periodic interpolated patches avoid bright single-pixel speckle.
            gx,gy=x//8,y//8; fx=(x%8)/8; fy=(y%8)/8
            fx=fx*fx*(3-2*fx); fy=fy*fy*(3-2*fy)
            a=grid[gy][gx]*(1-fx)+grid[gy][(gx+1)%8]*fx
            b=grid[(gy+1)%8][gx]*(1-fx)+grid[(gy+1)%8][(gx+1)%8]*fx
            variation=(a*(1-fy)+b*fy)*13
            if name=='bark': variation+=((x//2)%5-2)*4 + math.sin(y*.15+x*.7)*2
            if name=='wood': variation+=math.sin(math.sqrt((x-32)**2+(y-32)**2)*.8)*6
            if name=='gravel': variation+=((x//3+y//3)%3-1)*4
            if name=='leaves': variation+=math.sin((x+y)*.18)*3
            rgb=[max(0,min(255,round(c+variation*factor))) for c,factor in zip(base,(1,.95,.8))]
            pixels.append((*rgb,255))
    png(out/(name+'.png'),pixels);allpixels.extend(pixels)
with (root/'src'/'material_pixels.inc').open('w',newline='\n') as f:
    f.write('// Generated pixel-art atlas; see tools/generate_materials.py.\n')
    for n in range(0,len(allpixels),8):
        f.write(','.join('0x%02x%02x%02x%02xu'%(a,b,g,r) for r,g,b,a in allpixels[n:n+8])+',\n')
