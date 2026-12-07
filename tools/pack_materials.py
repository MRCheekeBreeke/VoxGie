#!/usr/bin/env python3
"""Embed edited RGBA material PNGs. Optional dependency: Pillow (not needed to build)."""
from pathlib import Path
from PIL import Image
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
    'limestone', 'sandstone', 'terracotta', 'slate', 'granite', 'basalt', 'ice'
]
images = [Image.open(root/'assets'/'materials'/(name+'.png')).convert('RGBA') for name in names]
if not all(image.size == (64, 64) for image in images):
    raise SystemExit('All material images must be exactly 64x64 pixels')
with (root/'src'/'material_pixels.inc').open('w', newline='\n') as f:
    f.write('// Generated pixel-art atlas; see tools/generate_materials.py.\n')
    for image in images:
        pixels=list(image.getdata())
        for n in range(0,len(pixels),8):
            f.write(','.join('0x%02x%02x%02x%02xu' % (a,b,g,r) for r,g,b,a in pixels[n:n+8])+',\n')
