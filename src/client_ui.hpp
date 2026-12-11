// Multi-script UI text, styled voxel-sandbox panels, animated backdrop & HUD helpers
// (ASCII, Cyrillic, DE/ES Latin-1, 12x12 CJK).

const char* glyph(char c) {
    return ascii_glyph_5x7(c);
}

void text(SDL_Renderer* r, int x, int y, const std::string& s, int scale, SDL_Color color) {
    if (scale <= 0 || s.empty()) return;
    SDL_SetRenderDrawColor(r, color.r, color.g, color.b, color.a);
    const int start = x;
    thread_local std::vector<SDL_Rect> runs;
    runs.clear();
    if (runs.capacity() < s.size() * 8) runs.reserve(s.size() * 8);
    for (std::size_t i = 0; i < s.size();) {
        if (s[i] == '\n') {
            ++i;
            x = start;
            y += 9 * scale;
            continue;
        }
        const std::uint32_t cp = next_utf8_codepoint(s, i);
        const GlyphSpan g = lookup_ui_glyph(cp);
        const int w = int(g.width);
        const int h = int(g.height);
        const int y0 = y + int(g.y_offset) * scale;
        for (int row = 0; row < h; ++row) {
            const std::uint16_t mask = g.rows[std::size_t(row)];
            if (mask == 0) continue;
            for (int col = 0; col < w;) {
                const bool lit = (mask & static_cast<std::uint16_t>(1u << (w - 1 - col))) != 0;
                if (!lit) { ++col; continue; }
                const int first = col;
                while (col < w && (mask & static_cast<std::uint16_t>(1u << (w - 1 - col))) != 0) ++col;
                runs.push_back({x + first * scale, y0 + row * scale, (col - first) * scale, scale});
            }
        }
        x += int(g.advance) * scale;
    }
    if (!runs.empty()) SDL_RenderFillRects(r, runs.data(), static_cast<int>(runs.size()));
}

void text_shadowed(SDL_Renderer* r, int x, int y, const std::string& s, int scale, SDL_Color color, std::uint8_t shadow_alpha = 185) {
    if (scale <= 0 || s.empty()) return;
    const int off = (scale >= 3) ? 2 : 1;
    text(r, x + off, y + off, s, scale, {4, 10, 14, shadow_alpha});
    text(r, x, y, s, scale, color);
}

// Draw UTF-8 text clamped cleanly within max_w by stepping down scale if needed.
void text_fit(SDL_Renderer* r, int x, int y, int max_w, const std::string& s, int max_scale, SDL_Color color) {
    int sc = std::max(1, max_scale);
    while (sc > 1 && measure_ui_text_width(s, sc) > max_w) --sc;
    const int y_adj = y + (max_scale - sc) * 3;
    text_shadowed(r, x, y_adj, s, sc, color);
}

// Draw UTF-8 text horizontally centered inside [box_x, box_x + box_w], auto-fitting scale if needed.
void text_centered(SDL_Renderer* r, int box_x, int box_w, int y, const std::string& s, int max_scale, SDL_Color color) {
    int sc = std::max(1, max_scale);
    int tw = measure_ui_text_width(s, sc);
    const int pad = 12;
    while (sc > 1 && tw > box_w - pad) {
        --sc;
        tw = measure_ui_text_width(s, sc);
    }
    const int draw_x = box_x + std::max(6, (box_w - tw) / 2);
    const int y_adj = y + (max_scale - sc) * 3;
    text_shadowed(r, draw_x, y_adj, s, sc, color);
}

// Arbitrary-angle, floating-scale UTF-8 bitmap text rendered via SDL_RenderGeometry
// (used for the tilted, pulsing main-menu splash subtitle).
void text_rotated(SDL_Renderer* r, float cx, float cy, std::string_view s, float scale, float angle_rad, SDL_Color color) {
    if (scale <= 0.05f || s.empty()) return;
    int unscaled_w = 0;
    for (std::size_t i = 0; i < s.size();) {
        const std::uint32_t cp = next_utf8_codepoint(s, i);
        unscaled_w += int(lookup_ui_glyph(cp).advance);
    }
    if (unscaled_w > 0) --unscaled_w;
    const float total_w = float(unscaled_w) * scale;
    const float total_h = 7.0f * scale;
    const float cs = std::cos(angle_rad);
    const float sn = std::sin(angle_rad);

    thread_local std::vector<SDL_Vertex> verts;
    thread_local std::vector<int> indices;
    verts.clear();
    indices.clear();

    auto emit_quad = [&](float lx0, float ly0, float lx1, float ly1, SDL_Color col) {
        const int base = static_cast<int>(verts.size());
        auto rot_pt = [&](float lx, float ly) -> SDL_FPoint {
            return {cx + lx * cs - ly * sn, cy + lx * sn + ly * cs};
        };
        verts.push_back({rot_pt(lx0, ly0), col, {0.0f, 0.0f}});
        verts.push_back({rot_pt(lx1, ly0), col, {0.0f, 0.0f}});
        verts.push_back({rot_pt(lx1, ly1), col, {0.0f, 0.0f}});
        verts.push_back({rot_pt(lx0, ly1), col, {0.0f, 0.0f}});
        indices.push_back(base + 0);
        indices.push_back(base + 1);
        indices.push_back(base + 2);
        indices.push_back(base + 0);
        indices.push_back(base + 2);
        indices.push_back(base + 3);
    };

    auto append_pass = [&](float ox, float oy, SDL_Color col) {
        float cur_x = -total_w * 0.5f + ox;
        const float base_y = -total_h * 0.5f + oy;
        for (std::size_t i = 0; i < s.size();) {
            const std::uint32_t cp = next_utf8_codepoint(s, i);
            const GlyphSpan g = lookup_ui_glyph(cp);
            const int w = int(g.width);
            const int h = int(g.height);
            const float y0 = base_y + float(g.y_offset) * scale;
            for (int row = 0; row < h; ++row) {
                const std::uint16_t mask = g.rows[std::size_t(row)];
                if (mask == 0) continue;
                for (int col_i = 0; col_i < w;) {
                    const bool lit = (mask & static_cast<std::uint16_t>(1u << (w - 1 - col_i))) != 0;
                    if (!lit) { ++col_i; continue; }
                    const int first = col_i;
                    while (col_i < w && (mask & static_cast<std::uint16_t>(1u << (w - 1 - col_i))) != 0) ++col_i;
                    emit_quad(cur_x + float(first) * scale,
                              y0 + float(row) * scale,
                              cur_x + float(col_i) * scale,
                              y0 + float(row + 1) * scale,
                              col);
                }
            }
            cur_x += float(g.advance) * scale;
        }
    };

    append_pass(scale * 0.75f, scale * 0.85f, {8, 12, 16, static_cast<Uint8>(std::min(235, int(color.a)))});
    append_pass(0.0f, 0.0f, color);
    if (!verts.empty()) {
        SDL_RenderGeometry(r, nullptr, verts.data(), static_cast<int>(verts.size()),
                           indices.data(), static_cast<int>(indices.size()));
    }
}

void erase_last_utf8(std::string& value) {
    pop_utf8_codepoint(value);
}

void rect(SDL_Renderer* r, int x, int y, int w, int h, SDL_Color c) {
    if (w <= 0 || h <= 0) return;
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
    SDL_Rect a{x, y, w, h};
    SDL_RenderFillRect(r, &a);
}

void rect_outline(SDL_Renderer* r, int x, int y, int w, int h, SDL_Color c) {
    if (w <= 0 || h <= 0) return;
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
    SDL_Rect a{x, y, w, h};
    SDL_RenderDrawRect(r, &a);
}

void vgrad_rect(SDL_Renderer* r, int x, int y, int w, int h, SDL_Color top_c, SDL_Color bot_c) {
    if (w <= 0 || h <= 0) return;
    const float fx0 = float(x), fy0 = float(y), fx1 = float(x + w), fy1 = float(y + h);
    SDL_Vertex v[4] = {
        {{fx0, fy0}, top_c, {0.f, 0.f}},
        {{fx1, fy0}, top_c, {0.f, 0.f}},
        {{fx1, fy1}, bot_c, {0.f, 0.f}},
        {{fx0, fy1}, bot_c, {0.f, 0.f}},
    };
    const int idx[6] = {0, 1, 2, 0, 2, 3};
    SDL_RenderGeometry(r, nullptr, v, 4, idx, 6);
}

void hgrad_rect(SDL_Renderer* r, int x, int y, int w, int h, SDL_Color left_c, SDL_Color right_c) {
    if (w <= 0 || h <= 0) return;
    const float fx0 = float(x), fy0 = float(y), fx1 = float(x + w), fy1 = float(y + h);
    SDL_Vertex v[4] = {
        {{fx0, fy0}, left_c,  {0.f, 0.f}},
        {{fx1, fy0}, right_c, {0.f, 0.f}},
        {{fx1, fy1}, right_c, {0.f, 0.f}},
        {{fx0, fy1}, left_c,  {0.f, 0.f}},
    };
    const int idx[6] = {0, 1, 2, 0, 2, 3};
    SDL_RenderGeometry(r, nullptr, v, 4, idx, 6);
}

// Styled chamfered voxel panel with soft drop-shadow, vertical glass gradient,
// outer dark border, inner specular rim, and subtle top accent stripe.
void ui_panel(SDL_Renderer* r, int x, int y, int w, int h,
              SDL_Color top_bg = {18, 36, 44, 236},
              SDL_Color bot_bg = {11, 22, 29, 244},
              SDL_Color rim_col = {96, 178, 146, 130}) {
    if (w <= 4 || h <= 4) return;
    rect(r, x + 4, y + 5, w, h, {2, 6, 10, 120});
    rect(r, x + 2, y + 3, w, h, {2, 6, 10, 75});
    vgrad_rect(r, x + 1, y + 1, w - 2, h - 2, top_bg, bot_bg);
    // Outer slate border
    rect(r, x + 2, y, w - 4, 1, {6, 14, 18, 245});
    rect(r, x + 2, y + h - 1, w - 4, 1, {6, 14, 18, 245});
    rect(r, x, y + 2, 1, h - 4, {6, 14, 18, 245});
    rect(r, x + w - 1, y + 2, 1, h - 4, {6, 14, 18, 245});
    // Inner glowing rim
    rect_outline(r, x + 1, y + 1, w - 2, h - 2, {52, 92, 88, 155});
    hgrad_rect(r, x + 2, y + 1, (w - 4) / 2, 2, {rim_col.r, rim_col.g, rim_col.b, 35}, rim_col);
    hgrad_rect(r, x + 2 + (w - 4) / 2, y + 1, (w - 4) - (w - 4) / 2, 2, rim_col, {rim_col.r, rim_col.g, rim_col.b, 35});
    // Pixel corner rivets
    rect(r, x + 3, y + 3, 2, 2, rim_col);
    rect(r, x + w - 5, y + 3, 2, 2, rim_col);
}

enum class UiBtnStyle {
    primary,    // Bright emerald/jade CTA
    secondary,  // Slate-pine standard button
    accent,     // Cool cyan-cerulean utility/language button
    danger,     // Crimson-amber destructive/quit button
    locked,     // Muted locked card
    input       // Recessed text input field
};

inline bool pt_in_rect(int px, int py, int x, int y, int w, int h) noexcept {
    return px >= x && px <= x + w && py >= y && py < y + h;
}

void ui_button(SDL_Renderer* r, int x, int y, int w, int h, const std::string& label, int max_scale,
               UiBtnStyle style, bool hovered = false, bool active = false) {
    SDL_Color top_c{42, 74, 68, 248}, bot_c{26, 48, 46, 252};
    SDL_Color border_c{76, 132, 114, 210}, hi_c{135, 215, 178, 90}, txt_c{236, 247, 240, 255};

    switch (style) {
    case UiBtnStyle::primary:
        top_c = hovered ? SDL_Color{96, 188, 136, 255} : SDL_Color{72, 154, 108, 252};
        bot_c = hovered ? SDL_Color{56, 128, 88, 255}  : SDL_Color{42, 102, 72, 255};
        border_c = hovered ? SDL_Color{205, 255, 224, 255} : SDL_Color{126, 220, 166, 235};
        hi_c = {215, 255, 230, 145};
        txt_c = {246, 255, 249, 255};
        break;
    case UiBtnStyle::secondary:
        top_c = active ? SDL_Color{68, 132, 102, 255} : (hovered ? SDL_Color{58, 98, 90, 252} : SDL_Color{38, 66, 63, 246});
        bot_c = active ? SDL_Color{42, 92, 70, 255}   : (hovered ? SDL_Color{36, 66, 62, 255} : SDL_Color{24, 43, 43, 250});
        border_c = (hovered || active) ? SDL_Color{164, 240, 198, 245} : SDL_Color{68, 112, 104, 200};
        hi_c = {150, 225, 192, static_cast<Uint8>((hovered || active) ? 120 : 55)};
        break;
    case UiBtnStyle::accent:
        top_c = active ? SDL_Color{68, 132, 164, 255} : (hovered ? SDL_Color{58, 106, 132, 252} : SDL_Color{38, 72, 92, 246});
        bot_c = active ? SDL_Color{40, 88, 114, 255}  : (hovered ? SDL_Color{34, 68, 88, 255}  : SDL_Color{22, 46, 62, 250});
        border_c = (hovered || active) ? SDL_Color{156, 228, 255, 245} : SDL_Color{76, 128, 158, 205};
        hi_c = {165, 230, 255, static_cast<Uint8>((hovered || active) ? 120 : 60)};
        txt_c = {224, 244, 255, 255};
        break;
    case UiBtnStyle::danger:
        top_c = active ? SDL_Color{194, 68, 62, 255} : (hovered ? SDL_Color{146, 62, 60, 252} : SDL_Color{88, 44, 48, 246});
        bot_c = active ? SDL_Color{136, 38, 36, 255} : (hovered ? SDL_Color{98, 36, 38, 255}  : SDL_Color{56, 26, 30, 250});
        border_c = (hovered || active) ? SDL_Color{255, 168, 156, 245} : SDL_Color{142, 74, 76, 205};
        hi_c = {255, 175, 165, 95};
        txt_c = {255, 238, 236, 255};
        break;
    case UiBtnStyle::locked:
        top_c = {28, 38, 44, 225};
        bot_c = {20, 28, 34, 235};
        border_c = {68, 84, 92, 175};
        hi_c = {90, 108, 116, 35};
        txt_c = {148, 168, 174, 255};
        break;
    case UiBtnStyle::input:
        top_c = active ? SDL_Color{18, 38, 38, 252} : (hovered ? SDL_Color{20, 36, 40, 248} : SDL_Color{14, 26, 31, 248});
        bot_c = active ? SDL_Color{28, 56, 52, 252} : SDL_Color{20, 36, 41, 248};
        border_c = active ? SDL_Color{142, 242, 192, 255} : (hovered ? SDL_Color{96, 168, 148, 230} : SDL_Color{58, 96, 94, 210});
        hi_c = {10, 18, 22, 160};
        break;
    }

    // Subtle button drop-shadow & bevelled body
    rect(r, x + 2, y + 3, w, h, {3, 8, 12, 115});
    rect(r, x, y, w, h, {8, 16, 20, 245});
    vgrad_rect(r, x + 1, y + 1, w - 2, h - 2, top_c, bot_c);
    rect(r, x + 2, y + 1, w - 4, 1, hi_c);
    rect_outline(r, x + 1, y + 1, w - 2, h - 2, border_c);

    // Subtle left accent bar when hovered or active
    if ((hovered || active) && style != UiBtnStyle::input && style != UiBtnStyle::locked) {
        rect(r, x + 3, y + 5, 3, h - 10, border_c);
    }

    if (!label.empty()) {
        const int ty = y + (h - 7 * max_scale) / 2;
        if (style == UiBtnStyle::input) {
            text_fit(r, x + 12, ty, w - 24, label, max_scale, txt_c);
        } else {
            text_centered(r, x, w, ty, label, max_scale, txt_c);
        }
    }
}

void ui_slider(SDL_Renderer* r, int x, int y, int w, int h, int track_x, int track_w,
               std::size_t step_idx, std::size_t step_count, bool hovered, bool dragging) {
    ui_button(r, x, y, w, h, "", 1, UiBtnStyle::secondary, hovered, dragging);
    const int cy = y + h / 2;
    const int frac_w = (step_count > 1) ? int(step_idx * std::size_t(track_w) / (step_count - 1)) : track_w;

    // Recessed dark groove + glowing emerald filled bar
    rect(r, track_x - 1, cy - 4, track_w + 2, 8, {10, 18, 22, 235});
    rect_outline(r, track_x - 1, cy - 4, track_w + 2, 8, {54, 90, 88, 190});
    if (frac_w > 0) {
        hgrad_rect(r, track_x, cy - 3, frac_w, 6, {62, 152, 114, 255}, {136, 236, 184, 255});
    }
    // Step tick pips
    if (step_count > 1 && step_count <= 16) {
        for (std::size_t i = 0; i < step_count; ++i) {
            const int tx = track_x + int(i * std::size_t(track_w) / (step_count - 1));
            const bool lit = (i <= step_idx);
            rect(r, tx, cy + 6, 1, 3, lit ? SDL_Color{140, 225, 182, 190} : SDL_Color{76, 108, 104, 150});
        }
    }
    // Bevelled slider thumb
    const int knob_x = track_x + frac_w;
    rect(r, knob_x - 6, cy - 11, 12, 22, {6, 14, 18, 240});
    vgrad_rect(r, knob_x - 5, cy - 10, 10, 20,
               (hovered || dragging) ? SDL_Color{198, 255, 222, 255} : SDL_Color{150, 232, 186, 255},
               (hovered || dragging) ? SDL_Color{104, 198, 148, 255} : SDL_Color{78, 158, 118, 255});
    rect_outline(r, knob_x - 5, cy - 10, 10, 20, {225, 255, 238, 240});
    rect(r, knob_x - 1, cy - 5, 2, 10, {32, 78, 58, 210});
}

inline void ui_slider_cell_track(int x, int w, int& track_x, int& track_w) noexcept {
    track_x = x + 12;
    track_w = std::max(16, w - 24);
}

inline void ui_slider_cell_frac(SDL_Renderer* r, int x, int y, int w, int h,
                                const std::string& label, int max_scale, double frac_01,
                                bool hovered, bool dragging, bool locked = false,
                                std::size_t step_ticks = 0) {
    const double f = std::clamp(frac_01, 0.0, 1.0);
    ui_button(r, x, y, w, h, "", 1, locked ? UiBtnStyle::locked : UiBtnStyle::secondary,
              !locked && hovered, !locked && dragging);

    int track_x = 0, track_w = 0;
    ui_slider_cell_track(x, w, track_x, track_w);
    const int track_y = y + h - 9;
    const int frac_w = static_cast<int>(std::lround(f * double(track_w)));

    rect(r, track_x - 1, track_y - 1, track_w + 2, 6, locked ? SDL_Color{16, 22, 26, 210} : SDL_Color{10, 18, 22, 235});
    rect_outline(r, track_x - 1, track_y - 1, track_w + 2, 6,
                 locked ? SDL_Color{56, 70, 74, 165} : SDL_Color{54, 90, 88, 190});
    if (frac_w > 0) {
        if (locked) {
            hgrad_rect(r, track_x, track_y, frac_w, 4, {54, 68, 72, 210}, {78, 96, 100, 210});
        } else {
            hgrad_rect(r, track_x, track_y, frac_w, 4, {62, 152, 114, 255}, {136, 236, 184, 255});
        }
    }
    if (!locked && step_ticks > 1 && step_ticks <= 16) {
        for (std::size_t i = 0; i < step_ticks; ++i) {
            const int tx = track_x + int(i * std::size_t(track_w) / (step_ticks - 1));
            const bool lit = (double(i) / double(step_ticks - 1) <= f + 1e-4);
            rect(r, tx, track_y + 5, 1, 2, lit ? SDL_Color{140, 225, 182, 180} : SDL_Color{76, 108, 104, 140});
        }
    }

    const int knob_x = track_x + frac_w;
    if (locked) {
        rect(r, knob_x - 4, track_y - 3, 8, 10, {12, 18, 22, 220});
        vgrad_rect(r, knob_x - 3, track_y - 2, 6, 8, {96, 114, 118, 230}, {62, 76, 80, 230});
        rect_outline(r, knob_x - 3, track_y - 2, 6, 8, {132, 150, 154, 190});
    } else {
        rect(r, knob_x - 5, track_y - 4, 10, 12, {6, 14, 18, 240});
        vgrad_rect(r, knob_x - 4, track_y - 3, 8, 10,
                   (hovered || dragging) ? SDL_Color{198, 255, 222, 255} : SDL_Color{150, 232, 186, 255},
                   (hovered || dragging) ? SDL_Color{104, 198, 148, 255} : SDL_Color{78, 158, 118, 255});
        rect_outline(r, knob_x - 4, track_y - 3, 8, 10, {225, 255, 238, 240});
    }

    if (!label.empty()) {
        int fit_s = std::max(1, max_scale);
        const int max_text_h = std::max(7, (track_y - 3) - (y + 3));
        while (fit_s > 1 && (measure_ui_text_width(label, fit_s) > w - 12 || fit_s * 7 > max_text_h)) --fit_s;
        const int ty = y + std::max(2, ((track_y - 2) - y - fit_s * 7) / 2);
        const SDL_Color txt_c = locked ? SDL_Color{148, 168, 174, 255}
                              : ((hovered || dragging) ? SDL_Color{245, 255, 250, 255} : SDL_Color{230, 242, 238, 255});
        text_centered(r, x + 1, w, ty + 1, label, fit_s, {6, 12, 14, 215});
        text_centered(r, x, w, ty, label, fit_s, txt_c);
    }
}

inline void ui_slider_cell(SDL_Renderer* r, int x, int y, int w, int h,
                           const std::string& label, int max_scale,
                           std::size_t step_idx, std::size_t step_count,
                           bool hovered, bool dragging, bool locked = false) {
    const double frac = (step_count > 1) ? double(step_idx) / double(step_count - 1) : 1.0;
    ui_slider_cell_frac(r, x, y, w, h, label, max_scale, frac, hovered, dragging, locked, step_count);
}

// Render an isometric 3D voxel block icon directly from MaterialAtlas pixels
// using precomputed unit-cube geometry, static index buffer, and cached per-material face colors!
void draw_voxel_iso_icon(SDL_Renderer* r, float cx, float cy, float radius,
                         const MaterialAtlas& atlas, Voxel mat, std::uint8_t alpha = 255) {
    const Voxel mv = material_of(mat);
    const Voxel max_m = std::max(runtime_max_material(), atlas.max_registered_id());
    if (mv == air || mv > max_m) return;

    struct UnitQuad {
        SDL_FPoint p[4];
    };
    struct IsoGeomTable {
        std::array<std::array<UnitQuad, 16>, 3> sub{};
        std::array<UnitQuad, 3> full{};
        std::array<int, 48 * 6> indices{};
    };
    static const IsoGeomTable kGeom = []() {
        IsoGeomTable g{};
        constexpr float dx = 0.866f, dy = 0.50f, dz = 0.96f;
        auto pt_top = [](float u, float v) -> SDL_FPoint {
            return {(u - v) * dx, -dz + (u + v) * dy};
        };
        auto pt_left = [](float u, float v) -> SDL_FPoint {
            return {-dx + u * dx, -dz + dy + u * dy + v * dz};
        };
        auto pt_right = [](float u, float v) -> SDL_FPoint {
            return {u * dx, -dz + 2.0f * dy - u * dy + v * dz};
        };
        g.full[0] = {{pt_top(0.f, 0.f),   pt_top(1.f, 0.f),   pt_top(1.f, 1.f),   pt_top(0.f, 1.f)}};
        g.full[1] = {{pt_left(0.f, 0.f),  pt_left(1.f, 0.f),  pt_left(1.f, 1.f),  pt_left(0.f, 1.f)}};
        g.full[2] = {{pt_right(0.f, 0.f), pt_right(1.f, 0.f), pt_right(1.f, 1.f), pt_right(0.f, 1.f)}};
        constexpr int N = 4;
        constexpr float invN = 1.0f / float(N);
        for (int j = 0; j < N; ++j) {
            for (int i = 0; i < N; ++i) {
                const float u0 = float(i) * invN, u1 = float(i + 1) * invN;
                const float v0 = float(j) * invN, v1 = float(j + 1) * invN;
                const std::size_t k = static_cast<std::size_t>(j * N + i);
                g.sub[0][k] = {{pt_top(u0, v0),   pt_top(u1, v0),   pt_top(u1, v1),   pt_top(u0, v1)}};
                g.sub[1][k] = {{pt_left(u0, v0),  pt_left(u1, v0),  pt_left(u1, v1),  pt_left(u0, v1)}};
                g.sub[2][k] = {{pt_right(u0, v0), pt_right(u1, v0), pt_right(u1, v1), pt_right(u0, v1)}};
            }
        }
        for (int q = 0; q < 48; ++q) {
            const int b = q * 4;
            const std::size_t o = static_cast<std::size_t>(q * 6);
            g.indices[o + 0] = b;     g.indices[o + 1] = b + 1; g.indices[o + 2] = b + 2;
            g.indices[o + 3] = b;     g.indices[o + 4] = b + 2; g.indices[o + 5] = b + 3;
        }
        return g;
    }();

    struct CachedFaceColors {
        std::array<std::array<SDL_Color, 16>, 3> cols{};
        std::array<bool, 3> uniform{{false, false, false}};
    };
    struct CachedAtlasIcons {
        const std::uint32_t* data_ptr = nullptr;
        std::size_t data_size = 0;
        std::uint64_t checksum = 0;
        Voxel cached_max_m = 0;
        std::vector<CachedFaceColors> mats;
    };
    thread_local CachedAtlasIcons icon_cache{};

    const auto& packed = atlas.packed_pixels();
    std::uint64_t cur_sum = static_cast<std::uint64_t>(atlas.external_layers_loaded()) * 0x9e3779b97f4a7c15ULL
                          ^ static_cast<std::uint64_t>(atlas.pack_overrides_loaded())
                          ^ (static_cast<std::uint64_t>(max_m) << 20);
    if (!packed.empty()) {
        const std::size_t n_layers = atlas.layer_count();
        for (std::size_t l = 0; l < n_layers; ++l) {
            if (const std::uint32_t* lp = atlas.layer_pixels(l)) {
                cur_sum = (cur_sum * 1099511628211ULL) ^ lp[7 * 64 + 7] ^ (std::uint64_t(lp[39 * 64 + 23]) << 32);
            }
        }
    }
    if (icon_cache.data_ptr != packed.data() || icon_cache.data_size != packed.size() ||
        icon_cache.checksum != cur_sum || icon_cache.cached_max_m != max_m) {
        icon_cache.data_ptr = packed.data();
        icon_cache.data_size = packed.size();
        icon_cache.checksum = cur_sum;
        icon_cache.cached_max_m = max_m;
        icon_cache.mats.assign(static_cast<std::size_t>(max_m) + 1u, CachedFaceColors{});
        for (int m = 1; m <= int(max_m); ++m) {
            const Voxel vmat = static_cast<Voxel>(m);
            const bool em = (vmat == red_lamp || vmat == green_lamp || vmat == blue_lamp);
            const float shades[3] = {em ? 1.12f : 1.06f, em ? 0.95f : 0.80f, em ? 0.82f : 0.62f};
            auto& dst = icon_cache.mats[static_cast<std::size_t>(m)];
            for (int f = 0; f < 3; ++f) {
                const float sh = shades[f];
                for (int j = 0; j < 4; ++j) {
                    for (int i = 0; i < 4; ++i) {
                        SDL_Color c{180, 180, 180, 255};
                        if (vmat == water) {
                            const int wave = ((i + j) & 1) ? 12 : 0;
                            c = {
                                static_cast<Uint8>(std::clamp(int((42 + wave) * sh), 0, 255)),
                                static_cast<Uint8>(std::clamp(int((138 + wave) * sh), 0, 255)),
                                static_cast<Uint8>(std::clamp(int((226 + wave / 2) * sh), 0, 255)),
                                232
                            };
                        } else if (atlas.layer_count() > 0) {
                            const std::size_t layer = atlas.layer_for_material(vmat);
                            if (const std::uint32_t* px = atlas.layer_pixels(layer)) {
                                const int sx = i * 16 + 7;
                                const int sy = j * 16 + 7;
                                const std::uint32_t rgba = px[static_cast<std::size_t>(sy) * 64u + static_cast<std::size_t>(sx)];
                                c = {
                                    static_cast<Uint8>(std::clamp(int((rgba & 0xFFu) * sh), 0, 255)),
                                    static_cast<Uint8>(std::clamp(int(((rgba >> 8) & 0xFFu) * sh), 0, 255)),
                                    static_cast<Uint8>(std::clamp(int(((rgba >> 16) & 0xFFu) * sh), 0, 255)),
                                    255
                                };
                            }
                        }
                        dst.cols[static_cast<std::size_t>(f)][static_cast<std::size_t>(j * 4 + i)] = c;
                    }
                }
                const SDL_Color c0 = dst.cols[static_cast<std::size_t>(f)][0];
                bool same = true;
                for (std::size_t k = 1; k < 16; ++k) {
                    const SDL_Color ck = dst.cols[static_cast<std::size_t>(f)][k];
                    if (ck.r != c0.r || ck.g != c0.g || ck.b != c0.b || ck.a != c0.a) { same = false; break; }
                }
                dst.uniform[static_cast<std::size_t>(f)] = same;
            }
        }
    }

    const bool emissive = (mv == red_lamp || mv == green_lamp || mv == blue_lamp);
    if (emissive) {
        SDL_Color glow = (mv == red_lamp) ? SDL_Color{255, 90, 75, 55}
                       : (mv == green_lamp) ? SDL_Color{85, 255, 140, 55}
                                            : SDL_Color{85, 165, 255, 60};
        const int gr = int(radius * 1.15f);
        rect(r, int(cx) - gr, int(cy) - gr, gr * 2, gr * 2, glow);
    }

    const auto& entry = icon_cache.mats[static_cast<std::size_t>(mv)];
    const Uint8 eff_alpha = (mv == water || is_water(mat)) ? static_cast<Uint8>(std::min<int>(alpha, 232)) : alpha;
    SDL_Vertex verts[48 * 4];
    int vcount = 0;
    auto emit_unit_quad = [&](const UnitQuad& uq, SDL_Color col) noexcept {
        col.a = eff_alpha;
        for (int vi = 0; vi < 4; ++vi) {
            verts[vcount++] = {{cx + uq.p[vi].x * radius, cy + uq.p[vi].y * radius}, col, {0.f, 0.f}};
        }
    };
    for (std::size_t f = 0; f < 3; ++f) {
        if (entry.uniform[f]) {
            emit_unit_quad(kGeom.full[f], entry.cols[f][0]);
        } else {
            for (std::size_t k = 0; k < 16; ++k) {
                emit_unit_quad(kGeom.sub[f][k], entry.cols[f][k]);
            }
        }
    }
    SDL_RenderGeometry(r, nullptr, verts, vcount, kGeom.indices.data(), (vcount >> 2) * 6);
}

// Animated voxel-horizon diorama backdrop for the Main Menu & Loading Screens
void draw_menu_backdrop(SDL_Renderer* r, double t) {
    int lw = 960, lh = 540;
    SDL_RenderGetLogicalSize(r, &lw, &lh);
    if (lw <= 0 || lh <= 0) { lw = 960; lh = 540; }
    const int b1 = lh * 210 / 540;
    const int b2 = lh * 175 / 540;
    const int b3 = lh - b1 - b2;
    // 3-band twilight alpine sky gradient
    vgrad_rect(r, 0, 0, lw, b1, {8, 17, 30, 255}, {17, 44, 58, 255});
    vgrad_rect(r, 0, b1, lw, b2, {17, 44, 58, 255}, {36, 82, 78, 255});
    vgrad_rect(r, 0, b1 + b2, lw, b3, {36, 82, 78, 255}, {14, 30, 32, 255});

    // Subtle twinkling pixel stars in upper sky
    for (int i = 0; i < 36; ++i) {
        const int sx = (i * 173 + 29) % std::max(1, lw - 12) + 6;
        const int sy = (i * 67 + 13) % std::max(1, b1 - 20) + 8;
        const double pulse = 0.55 + 0.45 * std::sin(t * (1.4 + (i % 5) * 0.35) + i * 1.7);
        const Uint8 a = static_cast<Uint8>(45 + 115 * pulse);
        const int sz = (i % 7 == 0) ? 2 : 1;
        rect(r, sx, sy, sz, sz, {210, 240, 255, a});
    }

    // Warm voxel horizon sun/moon glow behind distant peaks
    const int sun_x = lw * 742 / 960, sun_y = lh * 248 / 540;
    rect(r, sun_x - 54, sun_y - 54, 108, 108, {120, 215, 175, 18});
    rect(r, sun_x - 36, sun_y - 36, 72, 72, {165, 238, 195, 32});
    rect(r, sun_x - 20, sun_y - 20, 40, 40, {225, 250, 210, 72});
    rect(r, sun_x - 12, sun_y - 12, 24, 24, {252, 248, 212, 165});

    // Drifting layered pixel clouds
    for (int ci = 0; ci < 7; ++ci) {
        const double speed = 6.0 + (ci % 3) * 3.5;
        const int cw = 84 + (ci * 29) % 68;
        const int cx = int(std::fmod(ci * 165.0 + t * speed, double(lw + cw))) - cw;
        const int cy = 62 + (ci * 31) % 125;
        rect(r, cx + 12, cy - 6, cw - 24, 6, {155, 210, 208, 28});
        rect(r, cx, cy, cw, 8, {175, 228, 222, 36});
        rect(r, cx + 8, cy + 8, cw - 16, 4, {95, 148, 152, 26});
    }

    // Stepped voxel mountain ridges (3 parallax bands, 8px voxel columns!)
    const int scroll1 = int(t * 2.2);
    const int scroll2 = int(t * 4.5);
    const int scroll3 = int(t * 8.0);
    for (int x = 0; x < lw; x += 8) {
        const double u1 = (x + scroll1) * 0.0085;
        const int h1 = int(78.0 + 36.0 * std::sin(u1) + 20.0 * std::cos(u1 * 2.3 + 1.1));
        const int y1 = (lh - h1 - 92) & ~3;
        rect(r, x, y1, 8, lh - y1, {21, 52, 56, 220});
        if (h1 > 106) rect(r, x, y1, 8, 6, {185, 224, 222, 95}); // snow-capped distant peaks!
    }
    for (int x = 0; x < lw; x += 8) {
        const double u2 = (x + scroll2) * 0.0125 + 2.4;
        const int h2 = int(66.0 + 28.0 * std::sin(u2) + 16.0 * std::sin(u2 * 2.9));
        const int y2 = (lh - h2 - 44) & ~3;
        rect(r, x, y2, 8, lh - y2, {15, 38, 41, 242});
        rect(r, x, y2, 8, 4, {42, 92, 78, 140});
    }
    for (int x = 0; x < lw; x += 8) {
        const double u3 = (x + scroll3) * 0.018 + 0.7;
        const int base_h = int(42.0 + 16.0 * std::sin(u3) + 10.0 * std::cos(u3 * 2.1));
        const int tree_spire = (((x + scroll3) / 8) % 5 == 0) ? 16 : ((((x + scroll3) / 8) % 5 == 1) ? 8 : 0);
        const int y3 = (lh - base_h - tree_spire) & ~3;
        rect(r, x, y3, 8, lh - y3, {9, 22, 26, 255});
    }

    // Subtle top & bottom framing vignette
    vgrad_rect(r, 0, 0, lw, 44, {4, 10, 16, 130}, {4, 10, 16, 0});
    vgrad_rect(r, 0, lh - 48, lw, 48, {4, 10, 14, 0}, {4, 10, 14, 185});
}

// 3D extruded "VOXGIE" title banner + tilted, pulsing golden splash text!
void draw_voxgie_hero(SDL_Renderer* r, int y, double t, std::string_view splash_text, bool show_splash) {
    int lw = 960, lh = 540;
    SDL_RenderGetLogicalSize(r, &lw, &lh);
    if (lw <= 0) lw = 960;
    const std::string title = "VOXGIE";
    const int sc = 7;
    const int tw = measure_ui_text_width(title, sc);
    const int tx = (lw - tw) / 2;

    // Soft emerald glow behind title
    hgrad_rect(r, lw / 2 - 210, y + 18, 210, 26, {45, 160, 120, 0}, {75, 210, 155, 42});
    hgrad_rect(r, lw / 2, y + 18, 210, 26, {75, 210, 155, 42}, {45, 160, 120, 0});

    // 3D voxel block extrusion layers
    text(r, tx + 5, y + 6, title, sc, {5, 13, 18, 230});
    text(r, tx + 3, y + 4, title, sc, {22, 68, 56, 255});
    text(r, tx + 2, y + 2, title, sc, {52, 136, 102, 255});
    const Uint8 shimmer = static_cast<Uint8>(214 + 28 * (0.5 + 0.5 * std::sin(t * 2.4)));
    text(r, tx, y, title, sc, {168, 246, shimmer, 255});

    // Version badge pill on the upper-left shoulder of the logo
    rect(r, tx - 58, y + 4, 50, 15, {18, 42, 48, 225});
    rect_outline(r, tx - 58, y + 4, 50, 15, {88, 172, 148, 195});
    text_centered(r, tx - 58, 50, y + 8, "0.0.8", 1, {178, 238, 210, 255});

    // Classic voxel-sandbox tilted pulsing splash near the right side of the logo!
    if (show_splash && !splash_text.empty()) {
        const int raw_len = measure_ui_text_width(splash_text, 1);
        float base_scale = 2.20f;
        if (raw_len > 195) base_scale = 1.72f;
        else if (raw_len > 160) base_scale = 1.88f;
        else if (raw_len > 125) base_scale = 2.04f;
        const float pulse = 1.0f + 0.062f * static_cast<float>(std::sin(t * 5.2));
        const float splash_cx = std::min(float(lw - 175), float(tx + tw + 26));
        const float splash_cy = float(y + 48);
        text_rotated(r, splash_cx, splash_cy, splash_text, base_scale * pulse, -0.215f, {255, 230, 88, 255});
    }
}

// Smooth radial gameplay vignette rendered in a single hardware triangle batch (zero texture lifecycle overhead)
void draw_gameplay_vignette(SDL_Renderer* r) {
    int lw = 960, lh = 540;
    SDL_RenderGetLogicalSize(r, &lw, &lh);
    if (lw <= 0 || lh <= 0) { lw = 960; lh = 540; }

    static constexpr int kCols = 10;
    static constexpr int kRows = 8;
    static constexpr int kVerts = (kCols + 1) * (kRows + 1);
    static constexpr int kIndices = kCols * kRows * 6;
    struct GridLut {
        std::array<float, kVerts> u{};
        std::array<float, kVerts> v{};
        std::array<Uint8, kVerts> alpha{};
        std::array<int, kIndices> indices{};
        GridLut() noexcept {
            for (int ry = 0; ry <= kRows; ++ry) {
                const float fv = float(ry) / float(kRows);
                const float ny = fv * 2.0f - 1.0f;
                for (int cx = 0; cx <= kCols; ++cx) {
                    const float fu = float(cx) / float(kCols);
                    const float nx = fu * 2.0f - 1.0f;
                    const int vi = ry * (kCols + 1) + cx;
                    u[vi] = fu;
                    v[vi] = fv;
                    const float rad = std::sqrt(nx * nx * 0.88f + ny * ny * 1.05f);
                    const float t = std::clamp((rad - 0.58f) / (1.39f - 0.58f), 0.0f, 1.0f);
                    const float s = t * t * (3.0f - 2.0f * t);
                    alpha[vi] = static_cast<Uint8>(std::lround(s * 124.0f));
                }
            }
            int ii = 0;
            for (int ry = 0; ry < kRows; ++ry) {
                for (int cx = 0; cx < kCols; ++cx) {
                    const int v00 = ry * (kCols + 1) + cx;
                    const int v10 = v00 + 1;
                    const int v01 = v00 + (kCols + 1);
                    const int v11 = v01 + 1;
                    indices[ii++] = v00; indices[ii++] = v10; indices[ii++] = v11;
                    indices[ii++] = v00; indices[ii++] = v11; indices[ii++] = v01;
                }
            }
        }
    };
    static const GridLut kLut{};

    SDL_Vertex verts[kVerts];
    const float fw = float(lw), fh = float(lh);
    for (int i = 0; i < kVerts; ++i) {
        verts[i] = {{kLut.u[i] * fw, kLut.v[i] * fh}, {4, 9, 14, kLut.alpha[i]}, {0.f, 0.f}};
    }
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(r, nullptr, verts, kVerts, kLut.indices.data(), kIndices);
}

// Compact, unobtrusive 9x9 crosshair with subtle 1px dark contrast shadow
void draw_hud_crosshair(SDL_Renderer* r, bool has_target, bool is_entity_target) {
    int lw = 960, lh = 540;
    SDL_RenderGetLogicalSize(r, &lw, &lh);
    if (lw <= 0 || lh <= 0) { lw = 960; lh = 540; }
    const int cx = lw / 2, cy = lh / 2;
    const SDL_Color arm_col = is_entity_target ? SDL_Color{255, 224, 118, 220}
                            : has_target       ? SDL_Color{240, 255, 245, 215}
                                               : SDL_Color{225, 238, 232, 180};
    const SDL_Color out_col{6, 12, 16, 145};
    rect(r, cx - 5, cy - 1, 4, 3, out_col);
    rect(r, cx + 2, cy - 1, 4, 3, out_col);
    rect(r, cx - 1, cy - 5, 3, 4, out_col);
    rect(r, cx - 1, cy + 2, 3, 4, out_col);

    rect(r, cx - 4, cy, 3, 1, arm_col);
    rect(r, cx + 2, cy, 3, 1, arm_col);
    rect(r, cx, cy - 4, 1, 3, arm_col);
    rect(r, cx, cy + 2, 1, 3, arm_col);
    rect(r, cx, cy, 1, 1, {255, 255, 255, 190});
}

bool valid_world_title_input(std::string_view s) noexcept {
    if (s.size() > 64) return false;
    if (count_utf8_codepoints(s) > 26) return false;
    for (std::size_t i = 0; i < s.size();) {
        const std::uint32_t cp = next_utf8_codepoint(s, i);
        if (cp < 32u || cp == 127u) return false;
        if (!has_ui_glyph(cp) && cp != ' ') return false;
    }
    return true;
}

std::string translate_status_label(const Localization& i18n, std::string_view raw) {
    if (raw == "CONNECTING") return i18n.str("hud.connecting");
    if (raw == "CONNECTED") return i18n.str("hud.connected");
    if (raw == "SYNCING ENTITIES") return i18n.str("hud.syncing_entities");
    if (raw == "SERVER UNAVAILABLE") return i18n.str("status.server_unavailable");
    if (raw == "INVALID IPV4 ADDRESS") return i18n.str("status.invalid_ipv4");
    if (raw == "SOCKET ERROR") return i18n.str("status.socket_error");
    if (raw == "PROTOCOL ERROR") return i18n.str("status.protocol_error");
    if (raw == "WORLD INFO ERROR") return i18n.str("status.world_info_error");
    if (raw == "JOIN FAILED") return i18n.str("status.join_failed");
    if (raw == "CONNECTION LOST") return i18n.str("status.connection_lost");
    if (raw == "SECURE SETUP FAILED") return i18n.str("status.secure_setup_failed");
    if (raw == "SECURE HANDSHAKE FAILED") return i18n.str("status.secure_handshake_failed");
    if (raw == "EDIT QUEUE FULL") return i18n.str("status.edit_queue_full");
    if (raw == "NICKNAME REQUIRED") return i18n.str("status.nick_required");
    if (raw == "NICKNAME REJECTED") return i18n.str("status.nick_rejected");
    return std::string(raw);
}

bool save_screenshot(SDL_Renderer* renderer, const char* path) {
    int width = 0, height = 0;
    if (SDL_GetRendererOutputSize(renderer, &width, &height) != 0 ||
        width <= 0 || height <= 0 || width > 16384 || height > 16384) {
        return false;
    }
    std::vector<std::uint32_t> data(static_cast<std::size_t>(width) * height);
    // Read the whole drawable, not only the letterboxed logical viewport.
    int logical_w = 0, logical_h = 0;
    SDL_RenderGetLogicalSize(renderer, &logical_w, &logical_h);
    SDL_RenderSetLogicalSize(renderer, 0, 0);
    const int rc = SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, data.data(), width * 4);
    SDL_RenderSetLogicalSize(renderer, logical_w, logical_h);
    if (rc != 0) return false;
    std::ofstream out(path, std::ios::binary);
    out << "P6\n" << width << " " << height << "\n255\n";
    for (auto p : data) {
        char c[3] = {char(p >> 16), char(p >> 8), char(p)};
        out.write(c, 3);
    }
    return bool(out);
}
