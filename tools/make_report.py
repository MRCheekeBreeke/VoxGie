#!/usr/bin/env python3
"""Build an SVG report from metrics produced by voxgie_viewer; no Python packages needed."""
import json
import sys
from pathlib import Path

if len(sys.argv) != 3:
    raise SystemExit('Usage: python3 tools/make_report.py metrics.json report.svg')
m = json.loads(Path(sys.argv[1]).read_text())
pixels = m['width'] * m['height']
coverage = 100 * m['hits'] / pixels
samples_per_ray = m['samples'] / pixels
ms = m['render_ms']
svg = f'''<svg xmlns="http://www.w3.org/2000/svg" width="1200" height="760" viewBox="0 0 1200 760">
<rect width="1200" height="760" fill="#101c24"/>
<text x="54" y="62" fill="#82d4b8" font-family="DejaVu Sans" font-size="15" font-weight="bold" letter-spacing="3">VOXGIE / ENGINE LAB</text>
<text x="54" y="112" fill="#f1f6f3" font-family="DejaVu Sans" font-size="35" font-weight="bold">Voxel scale &amp; render report</text>
<text x="54" y="143" fill="#a6bcb8" font-family="DejaVu Sans" font-size="16">Prototype snapshot  /  CPU software raycaster  /  generated terrain</text>
<rect x="54" y="178" width="1092" height="142" rx="12" fill="#1c3036"/>
<text x="78" y="214" fill="#92b5ae" font-family="DejaVu Sans" font-size="13">VOXEL EDGE</text><text x="78" y="265" fill="#ffffff" font-family="DejaVu Sans" font-size="36" font-weight="bold">0.10 m</text>
<text x="350" y="214" fill="#92b5ae" font-family="DejaVu Sans" font-size="13">CHUNK DIMENSIONS</text><text x="350" y="265" fill="#ffffff" font-family="DejaVu Sans" font-size="36" font-weight="bold">16 x 16 x 16</text>
<text x="765" y="214" fill="#92b5ae" font-family="DejaVu Sans" font-size="13">CHUNK EDGE</text><text x="765" y="265" fill="#ffffff" font-family="DejaVu Sans" font-size="36" font-weight="bold">1.6 m</text>
<text x="54" y="375" fill="#f1f6f3" font-family="DejaVu Sans" font-size="22" font-weight="bold">The cost of finer detail</text>
<text x="54" y="402" fill="#a6bcb8" font-family="DejaVu Sans" font-size="14">Voxels per cubic metre  /  theoretical, no compression</text>
<text x="54" y="452" fill="#dbe9e3" font-family="DejaVu Sans" font-size="16">10 cm</text><rect x="144" y="434" width="510" height="22" rx="4" fill="#77d6aa"/><text x="665" y="452" fill="#ffffff" font-family="DejaVu Sans" font-size="16">1,000</text>
<text x="54" y="493" fill="#dbe9e3" font-family="DejaVu Sans" font-size="16">25 cm</text><rect x="144" y="475" width="32.64" height="22" rx="4" fill="#71a99e"/><text x="187" y="493" fill="#ffffff" font-family="DejaVu Sans" font-size="16">64</text>
<text x="54" y="534" fill="#dbe9e3" font-family="DejaVu Sans" font-size="16">50 cm</text><rect x="144" y="516" width="4.08" height="22" rx="2" fill="#71a99e"/><text x="160" y="534" fill="#ffffff" font-family="DejaVu Sans" font-size="16">8</text>
<rect x="780" y="344" width="366" height="230" rx="12" fill="#1c3036"/>
<text x="804" y="382" fill="#92b5ae" font-family="DejaVu Sans" font-size="13">ONE OFFLINE FRAME</text>
<text x="804" y="421" fill="#ffffff" font-family="DejaVu Sans" font-size="19">{m['width']} x {m['height']} pixels</text>
<text x="804" y="453" fill="#ffffff" font-family="DejaVu Sans" font-size="19">{m['samples']:,} voxel samples</text>
<text x="804" y="485" fill="#ffffff" font-family="DejaVu Sans" font-size="19">{samples_per_ray:.1f} samples / ray</text>
<text x="804" y="517" fill="#ffffff" font-family="DejaVu Sans" font-size="19">{coverage:.1f}% rays hit terrain</text>
<text x="804" y="549" fill="#ffffff" font-family="DejaVu Sans" font-size="19">{ms:,.0f} ms in this run</text>
<line x1="54" y1="624" x2="1146" y2="624" stroke="#385259"/>
<text x="54" y="657" fill="#c7d9d3" font-family="DejaVu Sans" font-size="15">Raw chunk: 4,096 bytes (1 byte / voxel); 4,096 edited chunks: 16 MiB.</text>
<text x="54" y="684" fill="#a6bcb8" font-family="DejaVu Sans" font-size="14">Excludes map / allocator overhead. Timings depend on hardware; not a real-time FPS benchmark.</text>
<text x="54" y="711" fill="#a6bcb8" font-family="DejaVu Sans" font-size="14">The offline viewer renders the generator, not server edits. No GPU renderer or meshing yet.</text>
</svg>'''
Path(sys.argv[2]).write_text(svg)
