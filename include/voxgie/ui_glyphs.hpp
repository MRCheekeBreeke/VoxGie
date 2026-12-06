#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <string_view>

namespace voxgie {

struct GlyphSpan {
    // Either 5x7/5x9 narrow glyph (is_cjk == false) or 12x12 wide CJK glyph (is_cjk == true).
    bool is_cjk = false;
    std::uint8_t width = 5;       // pixel columns (5 for narrow, <=12 for CJK)
    std::uint8_t height = 7;      // pixel rows (7 or 9 for narrow, 12 for CJK)
    std::int8_t y_offset = 0;     // row offset relative to baseline top (e.g. -2 for diacritics)
    std::uint8_t advance = 6;     // horizontal advance in unscaled font pixels
    std::array<std::uint16_t, 12> rows{}; // MSB-aligned bitmask: bit (width - 1 - col) is lit
};

// Original 5x7 ASCII glyph strings ("01110...", 35 chars) preserved bit-for-bit.
const char* ascii_glyph_5x7(char c) noexcept;

// Decode one UTF-8 codepoint starting at s[index], advancing index.
// Malformed sequences advance by 1 byte and return '?'.
std::uint32_t next_utf8_codepoint(std::string_view s, std::size_t& index) noexcept;

// Erase the last UTF-8 codepoint from a string in-place.
void pop_utf8_codepoint(std::string& value) noexcept;

// Count UTF-8 codepoints in a string.
std::size_t count_utf8_codepoints(std::string_view s) noexcept;

// Load external VGF1 12x12 CJK bitmap font (e.g. assets/fonts/cjk_12px.vfont).
// Thread-safe; replaces any previously loaded external font table while keeping
// the compiled-in UI fallback table active for any missing codepoint.
bool load_cjk_font_file(const std::filesystem::path& path);

// Look up the bitmap glyph for any Unicode codepoint.
GlyphSpan lookup_ui_glyph(std::uint32_t cp) noexcept;

// Returns true if we have a real dedicated glyph (not fallback '?') for cp.
bool has_ui_glyph(std::uint32_t cp) noexcept;

// Measure rendered pixel width of a single-line or multi-line UTF-8 string at scale.
int measure_ui_text_width(std::string_view s, int scale) noexcept;

} // namespace voxgie
