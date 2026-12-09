#!/usr/bin/env python3
"""Extract 12x12 CJK pixel font (assets/fonts/cjk_12px.vfont + src/cjk_ui_fallback.inc)
from Ark Pixel Font (SIL OFL 1.1 / MIT, licenses/ark-pixel-font-*.txt) plus crisp
12x12 pixel bitmaps for any remaining UI ideographs."""
import struct
import sys
import tarfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# Hand-crafted 12x12 pixel-art glyphs matching 12px 1-px stroke grid for UI chars
# not yet present in upstream 12px cmap: 拖 (U+62D6), 滚 (U+6EDA), 苔 (U+82D4), 袤 (U+88A4), 雾 (U+96FE)
EXTRA_GLYPHS_12 = {
    0x66DC: [  # 曜 (日 + 翟: 羽 + 隹)
        ".###.######.",
        ".#.#.#.#..#.",
        ".#.#.###.###",
        ".###..##..##",
        ".#.#...#.#..",
        ".#.#..######",
        ".#.#..#..#..",
        ".###..#####.",
        "......#..#..",
        "......#####.",
        "......#..#..",
        "......######",
    ],
    0x6D46: [  # 浆 (丬 + 夕 + 水)
        "..#...##....",
        ".##..#..#...",
        "..#.#..#....",
        "...###.#....",
        ".##..#......",
        ".....#......",
        ".####.#.###.",
        "...#..#.#...",
        "..#...##....",
        ".#..#.#.#...",
        "...#..#..##.",
        ".....##.....",
    ],
    0x70ED: [  # 热 (扌 + 丸 + 灬)
        "..#....#....",
        "..#...####..",
        "####..#..#..",
        "..#..##..#..",
        "..##.#.#.#..",
        ".##..#..##..",
        "..#.#....##.",
        ".##......#.#",
        "............",
        ".#..#..#..#.",
        "#...#..#...#",
        "............",
    ],
    0x62D6: [  # 拖 (扌 + 𠂉 + 也)
        "..#...#.....",
        "..#..#####..",
        "####.#..#...",
        "..#....#..#.",
        "..#.#######.",
        "..##..#.#.#.",
        ".##...#.#.#.",
        "..#...#.#.#.",
        "..#...#.###.",
        "..#...#.....",
        ".##...#####.",
        "............",
    ],
    0x6EDA: [  # 滚 (氵 + 衮: 亠 + 公 + 衣-bottom)
        "...#..#.....",
        ".#..######..",
        "..#..#..#...",
        "....#....#..",
        ".#...####...",
        "..#...##....",
        "..#.######..",
        ".#.#..##..#.",
        ".#....#.##..",
        "#....#.#..#.",
        "....##..###.",
        "............",
    ],
    0x82D4: [  # 苔 (艹 + 台: 厶 + 口)
        "...#....#...",
        ".##########.",
        "...#....#...",
        ".....#......",
        "....#.......",
        "...#...#....",
        "..#######...",
        "........#...",
        "..#######...",
        "..#.....#...",
        "..#######...",
        "............",
    ],
    0x88A4: [  # 袤 (亠 + 矛 + 衣-bottom)
        ".....#......",
        ".##########.",
        "..######....",
        ".....#.#....",
        ".#########..",
        "...#.#..#...",
        "..#..#......",
        "...#.#..#...",
        "..##..##....",
        ".#.#..#.#...",
        "...##....##.",
        "............",
    ],
    0x96FE: [  # 雾 (雨 + 务: 夂 + 力)
        "..########..",
        ".....#......",
        ".##########.",
        ".#.#.#.#..#.",
        "...#.#.#....",
        "...######...",
        "..#..##.#...",
        "....##..#...",
        "..###.###...",
        "....#...#...",
        "..###..##...",
        "............",
    ],
    0x6447: [  # 摇 (扌 + 爪 + 缶)
        "..#...#####.",
        "..#..#.#.#..",
        "####...#..#.",
        "..#..######.",
        "..##...#....",
        ".##..#######",
        "..#....#....",
        "..#..#.#..#.",
        "..#..######.",
        ".##..#....#.",
        "............",
        "............",
    ],
    0x7A97: [  # 窗 (穴 + 囱)
        ".....#......",
        ".##########.",
        ".#..#..#..#.",
        "..#..#...#..",
        "..########..",
        "..#..#.#.#..",
        "..#.#..#.#..",
        "..#..#.#.#..",
        "..#.####.#..",
        "..#......#..",
        "..########..",
        "............",
    ],
}


def rows_from_ascii(grid):
    assert len(grid) == 12
    out = []
    for row in grid:
        assert len(row) == 12
        mask = 0
        for x, ch in enumerate(row):
            if ch == "#":
                mask |= (1 << (11 - x))
        out.append(mask)
    return 12, out


def read_png_12x12(data):
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    pos = 8
    idat = bytearray()
    w = h = bd = ct = 0
    trns = b""
    while pos < len(data):
        ln, ctype = struct.unpack(">I4s", data[pos : pos + 8])
        chunk = data[pos + 8 : pos + 8 + ln]
        pos += 12 + ln
        if ctype == b"IHDR":
            w, h, bd, ct, _, _, _ = struct.unpack(">IIBBBBB", chunk)
        elif ctype == b"tRNS":
            trns = chunk
        elif ctype == b"IDAT":
            idat.extend(chunk)
    raw = zlib.decompress(bytes(idat))
    if h != 12 or w > 12:
        return None
    bpp = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ct] if bd == 8 else 1
    stride = len(raw) // h
    prev = bytearray(stride - 1)
    rows_bits = []
    for r in range(h):
        ftype = raw[r * stride]
        cur = bytearray(raw[r * stride + 1 : (r + 1) * stride])
        if ftype == 1:
            for i in range(bpp, len(cur)):
                cur[i] = (cur[i] + cur[i - bpp]) & 0xFF
        elif ftype == 2:
            for i in range(len(cur)):
                cur[i] = (cur[i] + prev[i]) & 0xFF
        elif ftype == 3:
            for i in range(len(cur)):
                a = cur[i - bpp] if i >= bpp else 0
                cur[i] = (cur[i] + ((a + prev[i]) >> 1)) & 0xFF
        elif ftype == 4:
            for i in range(len(cur)):
                a = cur[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                cur[i] = (cur[i] + pr) & 0xFF
        prev = cur
        mask12 = 0
        for x in range(w):
            lit = False
            if ct == 6 and bd == 8:
                lit = cur[x * 4 + 3] > 127
            elif ct == 4 and bd == 8:
                lit = cur[x * 2 + 1] > 127
            elif ct == 0 and bd == 1:
                lit = ((cur[x // 8] >> (7 - (x % 8))) & 1) == 0
            elif ct == 3 and bd == 8:
                idx = cur[x]
                lit = (trns[idx] > 127) if idx < len(trns) else (idx > 0)
            elif ct == 0 and bd == 8:
                lit = cur[x] < 128
            if lit:
                mask12 |= (1 << (11 - x))
        rows_bits.append(mask12)
    return w, rows_bits


def main():
    archive = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("/tmp/ark-pixel-font.tar.gz")
    if not archive.exists():
        raise SystemExit(f"Archive not found: {archive}")

    (ROOT / "assets" / "fonts").mkdir(parents=True, exist_ok=True)
    glyph_map = {cp: rows_from_ascii(grid) for cp, grid in EXTRA_GLYPHS_12.items()}

    with tarfile.open(archive, mode="r:gz") as tf:
        candidates = {}
        for m in tf.getnames():
            if not (m.startswith("ark-pixel-font-2026.11.10/assets/glyphs/12/cmap/") and m.endswith(".png")):
                continue
            stem = m.rsplit("/", 1)[-1][:-4]
            parts = stem.split(" ", 1)
            try:
                cp = int(parts[0], 16)
            except ValueError:
                continue
            tags = parts[1] if len(parts) > 1 else ""
            prio = 3.0 if "zh_hans" in tags else (2.0 if tags == "" else 1.0)
            if "/monospaced/" in m:
                prio += 0.5
            if cp not in candidates or prio > candidates[cp][0]:
                candidates[cp] = (prio, m)

        ui_cps = set()
        for lang_file in sorted((ROOT / "assets" / "lang").glob("*.lang")):
            for ch in lang_file.read_text(encoding="utf-8"):
                if ord(ch) >= 0x3000:
                    ui_cps.add(ord(ch))

        gb_cps = set(ui_cps)
        for ch in "　、。·ˉˇ¨〃々—～‖…‘’“”〔〕〈〉《》「」『』〖〗【】±×÷∶∧∨∑∏∪∩∈∷√⊥∥∠⌒⊙∫∮≡≌≈∽∝≠≮≯≤≥∞∵∴♂♀°′″℃＄¤￠￡‰§№☆★○●◎◇◆□■△▲※→←↑↓〓！＂＃＄％＆＇（）＊＋，－．／：；＜＝＞？＠［＼］＾＿｀｛｜｝～":
            if ord(ch) >= 0x2000:
                gb_cps.add(ord(ch))
        for b1 in range(0xB0, 0xD8):
            for b2 in range(0xA1, 0xFE + 1):
                try:
                    ch = bytes([b1, b2]).decode("gb2312")
                    gb_cps.add(ord(ch))
                except UnicodeDecodeError:
                    pass

        for cp in sorted(gb_cps):
            if cp in candidates:
                res = read_png_12x12(tf.extractfile(candidates[cp][1]).read())
                if res is not None:
                    glyph_map[cp] = res

    missing_ui = [chr(cp) for cp in sorted(ui_cps) if cp not in glyph_map]
    if missing_ui:
        raise SystemExit(f"Missing UI CJK glyphs: {missing_ui}")

    sorted_cps = sorted(glyph_map.keys())
    buf = bytearray(b"VGF1")
    buf.extend(struct.pack("<I", len(sorted_cps)))
    for cp in sorted_cps:
        w, rows = glyph_map[cp]
        buf.extend(struct.pack("<IBB12H", cp, w, 0, *rows))
    out_vfont = ROOT / "assets" / "fonts" / "cjk_12px.vfont"
    out_vfont.write_bytes(bytes(buf))

    extra_test = {ord(c) for c in "你好世界测试玩家浮空岛超平坦"}
    fallback_cps = sorted((ui_cps | extra_test) & set(glyph_map.keys()))
    with (ROOT / "src" / "cjk_ui_fallback.inc").open("w", newline="\n", encoding="utf-8") as f:
        f.write("// Generated 12x12 CJK UI fallback glyphs (SIL OFL 1.1 / MIT).\n")
        for cp in fallback_cps:
            w, rows = glyph_map[cp]
            row_str = ",".join(f"0x{r:03x}u" for r in rows)
            f.write(f"{{0x{cp:04x}u, {w}u, {{{row_str}}}}},\n")

    print(f"OK: {out_vfont} ({len(buf)} bytes, {len(sorted_cps)} glyphs); fallback={len(fallback_cps)} glyphs")


if __name__ == "__main__":
    main()
