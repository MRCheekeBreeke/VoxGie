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
materials=[
    ('grass',(91,133,69)),('dirt',(130,94,65)),('stone',(137,140,140)),('sand',(202,186,139)),('gravel',(119,116,109)),
    ('bark',(91,68,47)),('wood',(174,139,91)),('leaves',(68,130,52)),
    ('spruce_bark',(83,64,50)),('spruce_wood',(170,140,100)),('spruce_leaves',(44,96,65)),
    ('pine_bark',(115,75,48)),('pine_wood',(196,157,106)),('pine_leaves',(76,118,59)),
    ('birch_bark',(210,207,189)),('birch_wood',(220,203,166)),('birch_leaves',(118,151,67)),
    ('maple_bark',(98,80,68)),('maple_wood',(191,158,120)),('maple_leaves',(160,112,47)),
    ('snow',(224,233,237)),('red_lamp',(218,74,67)),('green_lamp',(76,206,93)),('blue_lamp',(75,125,222)),('water',(48,123,181)),
    ('clay',(152,132,121)),('silt',(104,98,88)),('peat',(70,56,43)),('moss',(74,126,56)),('podzol',(118,82,50)),
    ('limestone',(205,199,180)),('sandstone',(198,166,114)),('terracotta',(182,102,72)),('slate',(88,96,104)),
    ('granite',(158,138,132)),('basalt',(66,68,74)),('ice',(164,210,238)),
    ('willow_bark',(94,90,70)),('willow_wood',(186,174,126)),('willow_leaves',(108,146,74)),
    ('acacia_bark',(108,100,92)),('acacia_wood',(188,108,68)),('acacia_leaves',(118,138,54)),
    ('redwood_bark',(126,64,46)),('redwood_wood',(172,94,68)),('redwood_leaves',(48,106,62)),
    ('cherry_bark',(84,54,58)),('cherry_wood',(208,158,150)),('cherry_leaves',(234,158,184)),
    ('jungle_bark',(88,78,52)),('jungle_wood',(178,132,92)),('jungle_leaves',(46,142,54)),
    ('larch_leaves',(206,162,54)),
    ('dead_bark',(116,110,102)),('dead_wood',(156,144,126)),
    ('bush_leaves',(64,122,48)),('flowering_bush_leaves',(74,132,58)),('berry_bush_leaves',(58,114,50)),
    ('dry_grass',(166,148,78)),('red_sand',(198,112,64)),('loam',(88,66,48)),
    ('tuff',(124,122,112)),('obsidian',(36,30,46))
]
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
            if name.endswith('bark'):
                value+=(-1 if (x+(y//12)%2)%7 in (0,1) else 0)
                if name=='birch_bark' and y%11 in (1,2) and x%13<5: value=-3
                elif name=='cherry_bark' and y%9==1 and x%11<4: value+=2
                elif name=='dead_bark' and (x*3+y)%13 in (0,1): value-=2
            elif name.endswith('wood'):
                radius=math.hypot(x-32,y-32)
                value+=(-1 if int(radius)%7 in (0,1) else 0)
            elif name=='gravel' or name=='tuff':
                value+=(1 if (x%5==0 or y%5==0) else 0)
            value=max(-3,min(3,value))
            variation=value*9
            rgb=[max(0,min(255,c+round(variation*f))) for c,f in zip(base,(1,.95,.8))]
            # Subtle botanical & mineral accents on special new materials:
            if name=='flowering_bush_leaves' and speckle[y][x] in (2,3) and (x+y*3)%5==0:
                rgb=[238,228,196] if (x^y)&1 else [234,176,204]
            elif name=='berry_bush_leaves' and speckle[y][x] in (2,3) and (x*5+y)%7==0:
                rgb=[198,46,58] if (x+y)&1 else [148,34,68]
            elif name=='cherry_leaves' and speckle[y][x]==2:
                rgb=[250,214,228]
            elif name=='obsidian' and (x*7+y*3)%29==0:
                rgb=[74,58,98]
            pixels.append((*rgb,255))
    png(out/(name+'.png'),pixels)
