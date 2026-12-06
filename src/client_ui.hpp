// Multi-script UI text & widget rendering helpers (ASCII, Cyrillic, DE/ES Latin-1, 12x12 CJK).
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

// Draw UTF-8 text clamped cleanly within max_w by stepping down scale if needed.
void text_fit(SDL_Renderer* r, int x, int y, int max_w, const std::string& s, int max_scale, SDL_Color color) {
    int sc = std::max(1, max_scale);
    while (sc > 1 && measure_ui_text_width(s, sc) > max_w) --sc;
    const int y_adj = y + (max_scale - sc) * 3;
    text(r, x, y_adj, s, sc, color);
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
    text(r, draw_x, y_adj, s, sc, color);
}

void erase_last_utf8(std::string& value) {
    pop_utf8_codepoint(value);
}

void rect(SDL_Renderer* r, int x, int y, int w, int h, SDL_Color c) {
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
    SDL_Rect a{x, y, w, h};
    SDL_RenderFillRect(r, &a);
}

void rect_outline(SDL_Renderer* r, int x, int y, int w, int h, SDL_Color c) {
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
    SDL_Rect a{x, y, w, h};
    SDL_RenderDrawRect(r, &a);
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
    if (raw == "NICKNAME REJECTED - USING DEFAULT") return i18n.str("status.nick_rejected");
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
