#!/usr/bin/env python3
"""Embed RGBA material PNGs into src/material_pixels.inc."""
import struct, zlib
from pathlib import Path
root = Path(__file__).resolve().parents[1]
names = [
    'grass', 'dirt', 'stone', 'sand', 'gravel',
    'bark', 'wood', 'leaves',
    'spruce_bark', 'spruce_wood', 'spruce_leaves',
    'pine_bark', 'pine_wood', 'pine_leaves',
    'birch_bark', 'birch_wood', 'birch_leaves',
    'maple_bark', 'maple_wood', 'maple_leaves',
    'snow', 'red_lamp', 'green_lamp', 'blue_lamp', 'water',
    'clay', 'silt', 'peat', 'moss', 'podzol',
    'limestone', 'sandstone', 'terracotta', 'slate', 'granite', 'basalt', 'ice',
    'willow_bark', 'willow_wood', 'willow_leaves',
    'acacia_bark', 'acacia_wood', 'acacia_leaves',
    'redwood_bark', 'redwood_wood', 'redwood_leaves',
    'cherry_bark', 'cherry_wood', 'cherry_leaves',
    'jungle_bark', 'jungle_wood', 'jungle_leaves',
    'larch_leaves',
    'dead_bark', 'dead_wood',
    'bush_leaves', 'flowering_bush_leaves', 'berry_bush_leaves',
    'dry_grass', 'red_sand', 'loam', 'tuff', 'obsidian'
]
def load_rgba64(path: Path):
    try:
        from PIL import Image
        im = Image.open(path).convert('RGBA')
        if im.size != (64, 64):
            raise SystemExit(f'{path} must be 64x64 pixels')
        return list(im.getdata())
    except ImportError:
        data = path.read_bytes()
        assert data[:8] == b'\x89PNG\r\n\x1a\n'
        pos = 8
        w = h = 0
        idat = bytearray()
        while pos < len(data):
            ln = struct.unpack('>I', data[pos:pos+4])[0]
            ctype = data[pos+4:pos+8]
            chunk = data[pos+8:pos+8+ln]
            pos += 12 + ln
            if ctype == b'IHDR':
                w, h, bd, ct, _, _, _ = struct.unpack('>IIBBBBB', chunk)
                assert (w, h, bd, ct) == (64, 64, 8, 6)
            elif ctype == b'IDAT':
                idat.extend(chunk)
        raw = zlib.decompress(bytes(idat))
        out = []
        stride = 1 + 64 * 4
        for y in range(64):
            row = raw[y * stride : (y + 1) * stride]
            assert row[0] == 0
            for x in range(64):
                o = 1 + x * 4
                out.append((row[o], row[o+1], row[o+2], row[o+3]))
        return out

all_layers = [load_rgba64(root/'assets'/'materials'/(name+'.png')) for name in names]
with (root/'src'/'material_pixels.inc').open('w', newline='\n') as f:
    f.write('// Generated pixel-art atlas; see tools/generate_materials.py.\n')
    for pixels in all_layers:
        for n in range(0, len(pixels), 8):
            f.write(','.join('0x%02x%02x%02x%02xu' % (a,b,g,r) for r,g,b,a in pixels[n:n+8]) + ',\n')
