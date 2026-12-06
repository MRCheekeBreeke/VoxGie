#include "voxgie/ui_glyphs.hpp"
#include <algorithm>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace voxgie {
namespace {

struct CjkGlyphEntry {
    std::uint32_t cp = 0;
    std::uint8_t width = 12;
    std::array<std::uint16_t, 12> rows{};
};

constexpr CjkGlyphEntry builtin_cjk_glyphs[] = {
#include "cjk_ui_fallback.inc"
};

std::mutex g_font_mutex;
std::vector<CjkGlyphEntry> g_external_cjk;

const CjkGlyphEntry* find_in_table(const CjkGlyphEntry* begin, const CjkGlyphEntry* end, std::uint32_t cp) noexcept {
    auto it = std::lower_bound(begin, end, cp, [](const CjkGlyphEntry& e, std::uint32_t key) {
        return e.cp < key;
    });
    return (it != end && it->cp == cp) ? it : nullptr;
}

GlyphSpan make_narrow_from_5x7(const char* bits, std::uint8_t top_accent_row = 0) noexcept {
    GlyphSpan out{};
    out.is_cjk = false;
    out.width = 5;
    out.advance = 6;
    if (top_accent_row != 0) {
        out.height = 9;
        out.y_offset = -2;
        out.rows[0] = static_cast<std::uint16_t>(top_accent_row & 0x1Fu);
        out.rows[1] = 0;
        for (int r = 0; r < 7; ++r) {
            std::uint16_t mask = 0;
            for (int c = 0; c < 5; ++c) {
                if (bits[r * 5 + c] == '1') mask |= static_cast<std::uint16_t>(1u << (4 - c));
            }
            out.rows[std::size_t(r + 2)] = mask;
        }
    } else {
        out.height = 7;
        out.y_offset = 0;
        for (int r = 0; r < 7; ++r) {
            std::uint16_t mask = 0;
            for (int c = 0; c < 5; ++c) {
                if (bits[r * 5 + c] == '1') mask |= static_cast<std::uint16_t>(1u << (4 - c));
            }
            out.rows[std::size_t(r)] = mask;
        }
    }
    return out;
}

const char* cyrillic_5x7(std::uint32_t cp) noexcept {
    switch (cp) {
        case 0x410: return "01110100011000111111100011000110001";
        case 0x411: return "11111100001000011110100011000111110";
        case 0x412: return "11110100011000111110100011000111110";
        case 0x413: return "11111100001000010000100001000010000";
        case 0x414: return "00111010010100101001111111000110001";
        case 0x415: return "11111100001000011110100001000011111";
        case 0x401: return "01010000001111110000111101000011111";
        case 0x416: return "10101101010111000100011101010110101";
        case 0x417: return "11110000010000101110000010000111110";
        case 0x418: return "10001100011001110101110011000110001";
        case 0x419: return "01010001001000110011101011100110001";
        case 0x41a: return "10001100101010011000101001001010001";
        case 0x41b: return "00111010010100101001010011000110001";
        case 0x41c: return "10001110111010110101100011000110001";
        case 0x41d: return "10001100011000111111100011000110001";
        case 0x41e: return "01110100011000110001100011000101110";
        case 0x41f: return "11111100011000110001100011000110001";
        case 0x420: return "11110100011000111110100001000010000";
        case 0x421: return "01111100001000010000100001000001111";
        case 0x422: return "11111001000010000100001000010000100";
        case 0x423: return "10001100010101000100001000100010000";
        case 0x424: return "00100011101010110101011100010000100";
        case 0x425: return "10001100010101000100010101000110001";
        case 0x426: return "10001100011000110001100011111100001";
        case 0x427: return "10001100011000101111000010000100001";
        case 0x428: return "10101101011010110101101011010111111";
        case 0x429: return "10101101011010110101111110000100001";
        case 0x42a: return "11000010000100001110010010100101110";
        case 0x42b: return "10001100011000111101100111001111101";
        case 0x42c: return "10000100001000011110100011000111110";
        case 0x42d: return "11110000010000101111000010000111110";
        case 0x42e: return "10010101011010111101101011010110010";
        case 0x42f: return "01111100011000101111001010100110001";
        default: return nullptr;
    }
}

} // namespace

const char* ascii_glyph_5x7(char c) noexcept {
    switch (c) {
#define G(ch, s) case ch: return s;
        G('A',"01110100011000111111100011000110001") G('B',"11110100011000111110100011000111110") G('C',"01111100001000010000100001000001111")
        G('D',"11110100011000110001100011000111110") G('E',"11111100001000011110100001000011111") G('F',"11111100001000011110100001000010000")
        G('G',"01111100001000010111100011000101111") G('H',"10001100011000111111100011000110001") G('I',"11111001000010000100001000010011111")
        G('J',"00111000100001000010100101001001100") G('K',"10001100101010011000101001001010001") G('L',"10000100001000010000100001000011111")
        G('M',"10001110111010110101100011000110001") G('N',"10001110011010110011100011000110001") G('O',"01110100011000110001100011000101110")
        G('P',"11110100011000111110100001000010000") G('Q',"01110100011000110001101011001001101") G('R',"11110100011000111110101001001010001")
        G('S',"01111100001000001110000010000111110") G('T',"11111001000010000100001000010000100") G('U',"10001100011000110001100011000101110")
        G('V',"10001100011000110001100010101000100") G('W',"10001100011000110101101011101110001") G('X',"10001100010101000100010101000110001")
        G('Y',"10001100010101000100001000010000100") G('Z',"11111000010001000100010001000011111")
        G('0',"01110100011001110101110011000101110") G('1',"00100011000010000100001000010001110") G('2',"01110100010000100010001000100011111")
        G('3',"11110000010000101110000010000111110") G('4',"00010001100101010010111110001000010") G('5',"11111100001000011110000010000111110")
        G('6',"01110100001000011110100011000101110") G('7',"11111000010001000100010000100001000") G('8',"01110100011000101110100011000101110") G('9',"01110100011000101111000010000101110")
        G(' ',"00000000000000000000000000000000000") G('_',"00000000000000000000000000000011111") G('?',"01110100010000100010001000000000100")
        G('!',"00100001000010000100001000000000100") G(',',"00000000000000000000001100010001000") G('+',"00000001000010011111001000010000000")
        G('=',"00000000001111100000111110000000000") G('(',"00010001000100001000010000010000010") G(')',"01000001000001000010000100010001000")
        G('-',"00000000000000011111000000000000000") G('.',"00000000000000000000000000011000110") G(':',"00000001100011000000001100011000000") G('/',"00001000100001000100010001000010000")
#undef G
        case 0x22: return "01010010100000000000000000000000000";
        case 0x27: return "00100001000000000000000000000000000";
        case 0x23: return "01010111110101001010111110101000000";
        case 0x24: return "00100011111010001110001011111000100";
        case 0x25: return "11001110100010001000101100011000000";
        case 0x26: return "01100100101010001000101011001001101";
        case 0x2a: return "00000101010111011111011101010100000";
        case 0x3b: return "00000001100011000000001100010001000";
        case 0x3c: return "00010001000100010000010000010000010";
        case 0x3e: return "01000001000001000001000100010001000";
        case 0x40: return "01110100011011110101101111000001111";
        case 0x5b: return "01110010000100001000010000100001110";
        case 0x5d: return "01110000100001000010000100001001110";
        case 0x5c: return "10000010000100000100000100001000001";
        case 0x5e: return "00100010101000100000000000000000000";
        case 0x60: return "01000001000000000000000000000000000";
        case 0x7b: return "00010001000010001000001000010000010";
        case 0x7c: return "00100001000010000100001000010000100";
        case 0x7d: return "01000001000010000010001000010001000";
        case 0x7e: return "00000000000100110110000000000000000";
        default: return "01110100010000100010001000000000100";
    }
}

std::uint32_t next_utf8_codepoint(std::string_view s, std::size_t& i) noexcept {
    if (i >= s.size()) return 0;
    const unsigned char b0 = static_cast<unsigned char>(s[i++]);
    if (b0 < 0x80u) return b0;
    if ((b0 & 0xE0u) == 0xC0u) {
        if (i >= s.size()) return '?';
        const unsigned char b1 = static_cast<unsigned char>(s[i]);
        if ((b1 & 0xC0u) != 0x80u) return '?';
        const std::uint32_t cp = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
        if (cp < 0x80u) return '?';
        ++i;
        return cp;
    }
    if ((b0 & 0xF0u) == 0xE0u) {
        if (i + 1 >= s.size()) return '?';
        const unsigned char b1 = static_cast<unsigned char>(s[i]);
        const unsigned char b2 = static_cast<unsigned char>(s[i + 1]);
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return '?';
        const std::uint32_t cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
        if (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu)) return '?';
        i += 2;
        return cp;
    }
    if ((b0 & 0xF8u) == 0xF0u) {
        if (i + 2 >= s.size()) return '?';
        const unsigned char b1 = static_cast<unsigned char>(s[i]);
        const unsigned char b2 = static_cast<unsigned char>(s[i + 1]);
        const unsigned char b3 = static_cast<unsigned char>(s[i + 2]);
        if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) return '?';
        const std::uint32_t cp = ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) | ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
        if (cp < 0x10000u || cp > 0x10FFFFu) return '?';
        i += 3;
        return cp;
    }
    return '?';
}

void pop_utf8_codepoint(std::string& value) noexcept {
    if (value.empty()) return;
    std::size_t i = value.size() - 1;
    while (i > 0 && (static_cast<unsigned char>(value[i]) & 0xC0u) == 0x80u) --i;
    value.erase(i);
}

std::size_t count_utf8_codepoints(std::string_view s) noexcept {
    std::size_t count = 0;
    for (std::size_t i = 0; i < s.size();) {
        (void)next_utf8_codepoint(s, i);
        ++count;
    }
    return count;
}

bool load_cjk_font_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    char magic[4]{};
    in.read(magic, 4);
    if (!in || std::string_view(magic, 4) != "VGF1") return false;
    std::uint8_t cnt_bytes[4]{};
    in.read(reinterpret_cast<char*>(cnt_bytes), 4);
    if (!in) return false;
    const std::uint32_t count = std::uint32_t(cnt_bytes[0]) |
                                (std::uint32_t(cnt_bytes[1]) << 8) |
                                (std::uint32_t(cnt_bytes[2]) << 16) |
                                (std::uint32_t(cnt_bytes[3]) << 24);
    if (count == 0 || count > 65536u) return false;
    std::vector<CjkGlyphEntry> entries;
    entries.reserve(count);
    std::uint32_t prev_cp = 0;
    for (std::uint32_t idx = 0; idx < count; ++idx) {
        std::uint8_t rec[30]{};
        in.read(reinterpret_cast<char*>(rec), sizeof(rec));
        if (!in) return false;
        CjkGlyphEntry e{};
        e.cp = std::uint32_t(rec[0]) | (std::uint32_t(rec[1]) << 8) |
               (std::uint32_t(rec[2]) << 16) | (std::uint32_t(rec[3]) << 24);
        e.width = std::clamp<std::uint8_t>(rec[4], 1u, 12u);
        if (idx > 0 && e.cp <= prev_cp) return false;
        prev_cp = e.cp;
        for (int r = 0; r < 12; ++r) {
            e.rows[std::size_t(r)] = static_cast<std::uint16_t>(
                std::uint16_t(rec[6 + r * 2]) | (std::uint16_t(rec[7 + r * 2]) << 8));
        }
        entries.push_back(e);
    }
    std::lock_guard lock(g_font_mutex);
    g_external_cjk = std::move(entries);
    return true;
}

GlyphSpan lookup_ui_glyph(std::uint32_t cp) noexcept {
    // Lowercase -> uppercase folding for ASCII, Cyrillic, and Latin-1
    if (cp >= 'a' && cp <= 'z') cp -= 32u;
    if (cp >= 0x430u && cp <= 0x44Fu) cp -= 0x20u;
    if (cp == 0x451u) cp = 0x401u;
    if (cp >= 0xE0u && cp <= 0xFEu && cp != 0xF7u) cp -= 0x20u; // à..þ -> À..Þ (leaves ß = 0xDF intact!)
    if (cp == 0x1E9Eu) cp = 0xDFu; // ẞ -> ß

    if (cp < 128u) {
        return make_narrow_from_5x7(ascii_glyph_5x7(static_cast<char>(cp)));
    }

    // Cyrillic (Russian + Zoomer)
    if (const char* cyr = cyrillic_5x7(cp)) {
        return make_narrow_from_5x7(cyr);
    }

    // German & Spanish Latin-1 Supplement diacritics & punctuation
    // Top accent 5-bit masks: umlaut = 0b01010 (0x0A), acute = 0b00110 (0x06), grave = 0b01100 (0x0C), tilde = 0b01101 (0x0D)
    switch (cp) {
        case 0x00A1: // ¡ (inverted !)
            return make_narrow_from_5x7("00100000000010000100001000010000100");
        case 0x00BF: // ¿ (inverted ?)
            return make_narrow_from_5x7("00100000000010001000100001000101110");
        case 0x00DF: // ß (German Eszett)
            return make_narrow_from_5x7("01110100011011010001100011011010000");
        case 0x00C4: return make_narrow_from_5x7(ascii_glyph_5x7('A'), 0x0Au); // Ä
        case 0x00D6: return make_narrow_from_5x7(ascii_glyph_5x7('O'), 0x0Au); // Ö
        case 0x00DC: return make_narrow_from_5x7(ascii_glyph_5x7('U'), 0x0Au); // Ü
        case 0x00CB: return make_narrow_from_5x7(ascii_glyph_5x7('E'), 0x0Au); // Ë
        case 0x00CF: return make_narrow_from_5x7(ascii_glyph_5x7('I'), 0x0Au); // Ï
        case 0x00C1: return make_narrow_from_5x7(ascii_glyph_5x7('A'), 0x06u); // Á
        case 0x00C9: return make_narrow_from_5x7(ascii_glyph_5x7('E'), 0x06u); // É
        case 0x00CD: return make_narrow_from_5x7(ascii_glyph_5x7('I'), 0x06u); // Í
        case 0x00D3: return make_narrow_from_5x7(ascii_glyph_5x7('O'), 0x06u); // Ó
        case 0x00DA: return make_narrow_from_5x7(ascii_glyph_5x7('U'), 0x06u); // Ú
        case 0x00DD: return make_narrow_from_5x7(ascii_glyph_5x7('Y'), 0x06u); // Ý
        case 0x00C0: return make_narrow_from_5x7(ascii_glyph_5x7('A'), 0x0Cu); // À
        case 0x00C8: return make_narrow_from_5x7(ascii_glyph_5x7('E'), 0x0Cu); // È
        case 0x00CC: return make_narrow_from_5x7(ascii_glyph_5x7('I'), 0x0Cu); // Ì
        case 0x00D2: return make_narrow_from_5x7(ascii_glyph_5x7('O'), 0x0Cu); // Ò
        case 0x00D9: return make_narrow_from_5x7(ascii_glyph_5x7('U'), 0x0Cu); // Ù
        case 0x00D1: return make_narrow_from_5x7(ascii_glyph_5x7('N'), 0x0Du); // Ñ
        case 0x00C3: return make_narrow_from_5x7(ascii_glyph_5x7('A'), 0x0Du); // Ã
        case 0x00D5: return make_narrow_from_5x7(ascii_glyph_5x7('O'), 0x0Du); // Õ
        case 0x00C7: return make_narrow_from_5x7("01111100001000010000100000111100100"); // Ç
        default: break;
    }

    // 12x12 CJK Unified Ideographs & Fullwidth / CJK Punctuation
    {
        std::lock_guard lock(g_font_mutex);
        if (!g_external_cjk.empty()) {
            if (const auto* hit = find_in_table(g_external_cjk.data(),
                                                g_external_cjk.data() + g_external_cjk.size(), cp)) {
                GlyphSpan out{};
                out.is_cjk = true;
                out.width = 12;
                out.height = 12;
                out.y_offset = -2;
                out.advance = static_cast<std::uint8_t>(hit->width + 1u);
                out.rows = hit->rows;
                return out;
            }
        }
    }
    if (const auto* hit = find_in_table(std::begin(builtin_cjk_glyphs), std::end(builtin_cjk_glyphs), cp)) {
        GlyphSpan out{};
        out.is_cjk = true;
        out.width = 12;
        out.height = 12;
        out.y_offset = -2;
        out.advance = static_cast<std::uint8_t>(hit->width + 1u);
        out.rows = hit->rows;
        return out;
    }

    return make_narrow_from_5x7(ascii_glyph_5x7('?'));
}

bool has_ui_glyph(std::uint32_t cp) noexcept {
    if (cp == '?') return true;
    if (cp >= 'a' && cp <= 'z') cp -= 32u;
    if (cp >= 0x430u && cp <= 0x44Fu) cp -= 0x20u;
    if (cp == 0x451u) cp = 0x401u;
    if (cp >= 0xE0u && cp <= 0xFEu && cp != 0xF7u) cp -= 0x20u;
    if (cp == 0x1E9Eu) cp = 0xDFu;

    if (cp >= 0x20u && cp <= 0x7Eu) {
        if ((cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9')) return true;
        const char* q = ascii_glyph_5x7('?');
        return ascii_glyph_5x7(static_cast<char>(cp)) != q;
    }
    if (cyrillic_5x7(cp) != nullptr) return true;
    switch (cp) {
        case 0x00A1: case 0x00BF: case 0x00DF:
        case 0x00C4: case 0x00D6: case 0x00DC: case 0x00CB: case 0x00CF:
        case 0x00C1: case 0x00C9: case 0x00CD: case 0x00D3: case 0x00DA: case 0x00DD:
        case 0x00C0: case 0x00C8: case 0x00CC: case 0x00D2: case 0x00D9:
        case 0x00D1: case 0x00C3: case 0x00D5: case 0x00C7:
            return true;
        default: break;
    }
    {
        std::lock_guard lock(g_font_mutex);
        if (!g_external_cjk.empty() &&
            find_in_table(g_external_cjk.data(), g_external_cjk.data() + g_external_cjk.size(), cp) != nullptr) {
            return true;
        }
    }
    return find_in_table(std::begin(builtin_cjk_glyphs), std::end(builtin_cjk_glyphs), cp) != nullptr;
}

int measure_ui_text_width(std::string_view s, int scale) noexcept {
    int max_w = 0, cur_w = 0;
    for (std::size_t i = 0; i < s.size();) {
        if (s[i] == '\n') {
            ++i;
            max_w = std::max(max_w, cur_w);
            cur_w = 0;
            continue;
        }
        const std::uint32_t cp = next_utf8_codepoint(s, i);
        const GlyphSpan g = lookup_ui_glyph(cp);
        cur_w += int(g.advance) * scale;
    }
    return std::max(max_w, cur_w);
}

} // namespace voxgie
