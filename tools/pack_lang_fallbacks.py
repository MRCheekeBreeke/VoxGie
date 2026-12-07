#!/usr/bin/env python3
"""Generate src/lang_fallbacks.inc from assets/lang/*.lang as short {key, val} pairs
(avoids MSVC C2026 16 KB string literal limit and keeps standalone tests self-contained)."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ORDER = ["en", "ru", "de", "es", "zh", "zoomer"]


def cpp_escape(s: str) -> str:
    out = ['"']
    prev_hex = False
    for b in s.encode("utf-8"):
        if b == ord("\\"):
            out.append("\\\\")
            prev_hex = False
        elif b == ord('"'):
            out.append('\\"')
            prev_hex = False
        elif b == ord("\n"):
            out.append("\\n")
            prev_hex = False
        elif 32 <= b <= 126:
            ch = chr(b)
            if prev_hex and ch in "0123456789abcdefABCDEF":
                out.append('""')
            out.append(ch)
            prev_hex = False
        else:
            out.append(f"\\x{b:02x}")
            prev_hex = True
    out.append('"')
    return "".join(out)


def parse_lang(text: str):
    pairs = []
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        k, v = line.split("=", 1)
        pairs.append((k.strip(), v.strip()))
    return pairs


def main():
    lines = ["// Generated from assets/lang/*.lang by tools/pack_lang_fallbacks.py.\n"]
    for code in ORDER:
        p = ROOT / "assets" / "lang" / f"{code}.lang"
        pairs = parse_lang(p.read_text(encoding="utf-8"))
        lines.append(f"{{{cpp_escape(code)}, {{\n")
        for k, v in pairs:
            lines.append(f"  {{{cpp_escape(k)}, {cpp_escape(v)}}},\n")
        lines.append("}},\n")
    (ROOT / "src" / "lang_fallbacks.inc").write_text("".join(lines), encoding="utf-8", newline="\n")
    print(f"Packed {len(ORDER)} languages ({len(pairs)} keys each) into src/lang_fallbacks.inc")


if __name__ == "__main__":
    main()
