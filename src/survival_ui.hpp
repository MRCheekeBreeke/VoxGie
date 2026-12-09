#pragma once
// Survival Mode UI, 3D Isometric VoxelObject Renderer, First-Person Held Tool Renderer,
// Gram-based Inventory, Interactive 3D Knapping/Assembly Workbench, and Hollow Containers.

struct IsoHitSubcell {
    bool hit_voxel = false;
    bool hit_floor = false;
    int x = 0, y = 0, z = 0;       // hit subcell (or floor cell when hit_floor)
    int nx = 0, ny = 1, nz = 0;    // outward face normal in object coordinates
};

enum class SurvivalPanelMode : std::uint8_t {
    none = 0,
    inventory = 1,
    workbench = 2,
    container = 3
};

struct WorkbenchSession {
    WorkstationInspection ws{};
    VoxelObject working{};
    bool knap_mode = true;         // true = chip/knap away cells, false = assemble/place cells
    int rot_steps = 0;             // 0..3 90-degree turntable rotation
    Voxel brush_material = oak_bark;
    int mat_scroll = 0;
};

inline bool is_cyrillic_lang(std::string_view lang) noexcept {
    return lang == "ru" || lang == "zoomer";
}

inline SDL_Color sample_material_shaded_color(const MaterialAtlas& atlas, Voxel mat, float shade, int hash_seed = 0) {
    const Voxel mv = material_of(mat);
    if (mv == air) return {0, 0, 0, 0};
    if (mv == water) {
        return {
            static_cast<Uint8>(std::clamp(int(48.0f * shade), 0, 255)),
            static_cast<Uint8>(std::clamp(int(146.0f * shade), 0, 255)),
            static_cast<Uint8>(std::clamp(int(232.0f * shade), 0, 255)),
            230
        };
    }
    if (atlas.layer_count() > 0) {
        const std::size_t layer = atlas.layer_for_material(mv);
        if (const std::uint32_t* px = atlas.layer_pixels(layer)) {
            const unsigned h = static_cast<unsigned>(hash_seed * 2654435761u);
            const int sx = int((h >> 4) & 63u);
            const int sy = int((h >> 12) & 63u);
            const std::uint32_t rgba = px[static_cast<std::size_t>(sy) * 64u + static_cast<std::size_t>(sx)];
            return {
                static_cast<Uint8>(std::clamp(int(float(rgba & 0xFFu) * shade), 0, 255)),
                static_cast<Uint8>(std::clamp(int(float((rgba >> 8) & 0xFFu) * shade), 0, 255)),
                static_cast<Uint8>(std::clamp(int(float((rgba >> 16) & 0xFFu) * shade), 0, 255)),
                255
            };
        }
    }
    return {
        static_cast<Uint8>(std::clamp(int(160.0f * shade), 0, 255)),
        static_cast<Uint8>(std::clamp(int(168.0f * shade), 0, 255)),
        static_cast<Uint8>(std::clamp(int(164.0f * shade), 0, 255)),
        255
    };
}

inline void rotate_subcell_coords(int x, int z, int sx, int sz, int rot_steps, int& rx, int& rz, int& rsx, int& rsz) noexcept {
    const int r = ((rot_steps % 4) + 4) % 4;
    switch (r) {
        case 0: rx = x;          rz = z;          rsx = sx; rsz = sz; break;
        case 1: rx = sz - 1 - z; rz = x;          rsx = sz; rsz = sx; break;
        case 2: rx = sx - 1 - x; rz = sz - 1 - z; rsx = sx; rsz = sz; break;
        default:rx = z;          rz = sx - 1 - x; rsx = sz; rsz = sx; break;
    }
}

inline void unrotate_subcell_normal(int rnx, int rnz, int rot_steps, int& nx, int& nz) noexcept {
    const int r = ((rot_steps % 4) + 4) % 4;
    switch (r) {
        case 0: nx = rnx;  nz = rnz;  break;
        case 1: nx = rnz;  nz = -rnx; break;
        case 2: nx = -rnx; nz = -rnz; break;
        default:nx = -rnz; nz = rnx;  break;
    }
}

inline bool point_in_convex_quad(float px, float py, const SDL_FPoint q[4]) noexcept {
    bool pos = false, neg = false;
    for (int i = 0; i < 4; ++i) {
        const SDL_FPoint a = q[i];
        const SDL_FPoint b = q[(i + 1) & 3];
        const float cross = (b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x);
        if (cross > 1e-3f) pos = true;
        else if (cross < -1e-3f) neg = true;
        if (pos && neg) return false;
    }
    return true;
}

// Render any 3D VoxelObject in clean isometric projection (auto-centered & auto-scaled to fit box_half_px).
inline void draw_voxel_object_iso(SDL_Renderer* r, float cx, float cy, float box_half_px,
                                  const MaterialAtlas& atlas, const VoxelObject& obj,
                                  int rot_steps = 0, float tilt_rad = 0.0f) {
    if (obj.cells.empty() || box_half_px <= 1.0f) return;

    struct RotCell {
        int rx, y, rz;
        int ox, oz;
        Voxel mat;
        int depth;
    };
    std::vector<RotCell> rcells;
    rcells.reserve(obj.cells.size());

    int min_rx = 1000, max_rx = -1000;
    int min_y = 1000, max_y = -1000;
    int min_rz = 1000, max_rz = -1000;
    int rsx = obj.sx, rsz = obj.sz;

    for (const auto& c : obj.cells) {
        if (c.material == air) continue;
        int rx = 0, rz = 0;
        rotate_subcell_coords(c.x, c.z, std::max(1, obj.sx), std::max(1, obj.sz), rot_steps, rx, rz, rsx, rsz);
        min_rx = std::min(min_rx, rx); max_rx = std::max(max_rx, rx);
        min_y  = std::min(min_y, c.y); max_y  = std::max(max_y, c.y);
        min_rz = std::min(min_rz, rz); max_rz = std::max(max_rz, rz);
        rcells.push_back({rx, c.y, rz, c.x, c.z, c.material, rx + rz + c.y});
    }
    if (rcells.empty()) return;

    std::sort(rcells.begin(), rcells.end(), [](const RotCell& a, const RotCell& b) {
        if (a.depth != b.depth) return a.depth < b.depth;
        if (a.y != b.y) return a.y < b.y;
        if (a.rx != b.rx) return a.rx < b.rx;
        return a.rz < b.rz;
    });

    const float span_x = float(max_rx - min_rx + 1);
    const float span_y = float(max_y - min_y + 1);
    const float span_z = float(max_rz - min_rz + 1);
    const float iso_w = (span_x + span_z) * 0.866f;
    const float iso_h = (span_x + span_z) * 0.50f + span_y * 0.96f;
    const float max_dim = std::max({1.8f, iso_w, iso_h});
    const float unit = (box_half_px * 1.92f) / max_dim;

    const float dx = 0.866f * unit;
    const float dy = 0.50f * unit;
    const float dz = 0.96f * unit;

    const float mid_rx = 0.5f * float(min_rx + max_rx + 1);
    const float mid_y  = 0.5f * float(min_y + max_y + 1);
    const float mid_rz = 0.5f * float(min_rz + max_rz + 1);

    const float cs = std::cos(tilt_rad), sn = std::sin(tilt_rad);
    auto xform = [&](float lx, float ly) -> SDL_FPoint {
        return {cx + lx * cs - ly * sn, cy + lx * sn + ly * cs};
    };

    thread_local std::vector<SDL_Vertex> verts;
    thread_local std::vector<int> indices;
    verts.clear();
    indices.clear();

    auto emit_quad = [&](SDL_FPoint p0, SDL_FPoint p1, SDL_FPoint p2, SDL_FPoint p3, SDL_Color col) {
        const int base = static_cast<int>(verts.size());
        verts.push_back({p0, col, {0.f, 0.f}});
        verts.push_back({p1, col, {0.f, 0.f}});
        verts.push_back({p2, col, {0.f, 0.f}});
        verts.push_back({p3, col, {0.f, 0.f}});
        indices.push_back(base + 0); indices.push_back(base + 1); indices.push_back(base + 2);
        indices.push_back(base + 0); indices.push_back(base + 2); indices.push_back(base + 3);
    };

    for (const auto& c : rcells) {
        const float fx = float(c.rx) - mid_rx;
        const float fy = float(c.y) - mid_y;
        const float fz = float(c.rz) - mid_rz;
        const float bx = (fx - fz) * dx;
        const float by = (fx + fz) * dy - fy * dz;

        const int hseed = c.ox * 73 + c.y * 197 + c.oz * 389;
        const SDL_Color c_top   = sample_material_shaded_color(atlas, c.mat, 1.07f, hseed);
        const SDL_Color c_right = sample_material_shaded_color(atlas, c.mat, 0.82f, hseed + 11);
        const SDL_Color c_left  = sample_material_shaded_color(atlas, c.mat, 0.64f, hseed + 29);

        const SDL_FPoint t0 = xform(bx,      by - dz);
        const SDL_FPoint t1 = xform(bx + dx, by + dy - dz);
        const SDL_FPoint t2 = xform(bx,      by + 2.f * dy - dz);
        const SDL_FPoint t3 = xform(bx - dx, by + dy - dz);
        const SDL_FPoint b1 = xform(bx + dx, by + dy);
        const SDL_FPoint b2 = xform(bx,      by + 2.f * dy);
        const SDL_FPoint b3 = xform(bx - dx, by + dy);

        emit_quad(t0, t1, t2, t3, c_top);
        emit_quad(t3, t2, b2, b3, c_left);
        emit_quad(t2, t1, b1, b2, c_right);
    }

    if (!verts.empty()) {
        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
        SDL_RenderGeometry(r, nullptr, verts.data(), static_cast<int>(verts.size()),
                           indices.data(), static_cast<int>(indices.size()));
    }
}

inline void draw_survival_slot_contents(SDL_Renderer* r, int sx, int sy, int sw, int sh,
                                        const MaterialAtlas& atlas, const SurvivalItem& item,
                                        const SurvivalState& surv, bool selected, bool cyrillic) {
    if (item.is_empty()) return;
    const float cx = float(sx + sw / 2);
    const float cy = float(sy + sh / 2 + 1);
    if (item.kind == SurvivalSlotKind::material_feed) {
        const std::uint64_t g = surv.raw_grams(item.material);
        const Uint8 alpha = (g > 0) ? 255 : 95;
        draw_voxel_iso_icon(r, cx, cy - 2.0f, selected ? 10.6f : 9.4f, atlas, item.material, alpha);
        const std::string g_lbl = format_mass_grams(g, cyrillic);
        text_fit(r, sx + 2, sy + sh - 9, sw - 4, g_lbl, 1,
                 (g >= survival_voxel_mass_grams(item.material))
                     ? SDL_Color{218, 250, 228, 245}
                     : SDL_Color{255, 196, 128, 235});
    } else if (item.kind == SurvivalSlotKind::voxel_object && !item.object.empty()) {
        draw_voxel_object_iso(r, cx, cy - 1.0f, selected ? 16.5f : 14.8f, atlas, item.object, 0);
        if (item.object.max_durability > 0.0 && item.object.durability < item.object.max_durability * 0.99) {
            const double df = std::clamp(item.object.durability / item.object.max_durability, 0.0, 1.0);
            const int bw = sw - 8;
            const int fill_w = std::max(1, static_cast<int>(std::lround(df * double(bw))));
            rect(r, sx + 4, sy + sh - 5, bw, 3, {8, 14, 18, 220});
            const SDL_Color dc = (df > 0.5) ? SDL_Color{106, 236, 152, 245}
                               : (df > 0.22 ? SDL_Color{246, 206, 86, 245} : SDL_Color{246, 92, 82, 245});
            rect(r, sx + 4, sy + sh - 5, fill_w, 3, dc);
        }
    }
}

inline std::string describe_survival_item_short(const Localization& i18n, const SurvivalItem& item,
                                                const SurvivalState& surv, bool cyrillic) {
    if (item.is_empty()) return "";
    if (item.kind == SurvivalSlotKind::material_feed) {
        return i18n.block_name(item.material) + " (" + format_mass_grams(surv.raw_grams(item.material), cyrillic) + ")";
    }
    const auto prof = analyze_voxel_object(item.object);
    const std::string base = (item.object.subdiv == 1) ? i18n.str("surv.obj.custom") : i18n.str("surv.obj.crafted");
    return base + " (" + format_mass_grams(prof.total_grams, cyrillic) + ")";
}

// Render first-person right hand / held VoxelObject or raw cobble in bottom-right of viewport!
inline void draw_first_person_survival_hand(SDL_Renderer* r, int ui_w, int ui_h,
                                            const MaterialAtlas& atlas,
                                            const SurvivalState& surv,
                                            int active_slot,
                                            double walk_phase,
                                            double swing_rem_sec,
                                            double swing_period_sec) {
    const double bob_x = std::sin(walk_phase * 0.9) * 5.5;
    const double bob_y = std::abs(std::cos(walk_phase * 0.9)) * 4.5;
    double sp = 0.0;
    if (swing_rem_sec > 0.0 && swing_period_sec > 0.02) {
        const double t = 1.0 - std::clamp(swing_rem_sec / swing_period_sec, 0.0, 1.0);
        sp = std::sin(t * 3.14159265);
    }
    const float hx = float(ui_w - 138) + float(bob_x) - float(sp * 42.0);
    const float hy = float(ui_h - 68) + float(bob_y) + float(sp * 22.0);
    const float tilt = -0.22f - float(sp * 0.82);

    const SurvivalItem& held = surv.hotbar[static_cast<std::size_t>(std::clamp(active_slot, 0, 8))];
    if (held.kind == SurvivalSlotKind::voxel_object && !held.object.empty()) {
        draw_voxel_object_iso(r, hx, hy - 22.0f, 64.0f, atlas, held.object, 0, tilt);
    } else if (held.kind == SurvivalSlotKind::material_feed && held.material != air && surv.raw_grams(held.material) > 0) {
        draw_voxel_iso_icon(r, hx, hy - 8.0f, 34.0f, atlas, held.material, 255);
    } else {
        VoxelObject hand{};
        hand.subdiv = 4; hand.sx = 6; hand.sy = 8; hand.sz = 6;
        for (int y = 0; y < 5; ++y) {
            hand.cells.push_back({2, y, 2, terracotta});
            hand.cells.push_back({3, y, 2, terracotta});
            hand.cells.push_back({2, y, 3, sandstone});
            hand.cells.push_back({3, y, 3, terracotta});
        }
        draw_voxel_object_iso(r, hx + 16.0f, hy + 8.0f, 40.0f, atlas, hand, 0, tilt * 0.7f - 0.35f);
    }
}

inline void draw_survival_hud(SDL_Renderer* r, int ui_w, int ui_h,
                              const Localization& i18n,
                              const SurvivalState& surv,
                              bool cyrillic,
                              double break_progress_01,
                              Voxel target_mat,
                              const std::string& world_prompt,
                              const std::string& toast_msg,
                              double toast_timer) {
    const int px = 10;
    const int py = ui_h - 92;
    const int pw = 236;
    const int ph = 84;
    ui_panel(r, px, py, pw, ph, {8, 18, 24, 212}, {5, 12, 16, 226}, {68, 132, 114, 175});

    auto draw_vital_bar = [&](int row, const std::string& lbl, double val, double max_v,
                              SDL_Color c_left, SDL_Color c_right, bool muted = false) {
        const int by = py + 7 + row * 15;
        text_fit(r, px + 7, by + 1, 86, lbl, 1, muted ? SDL_Color{154, 172, 168, 215} : SDL_Color{226, 244, 236, 245});
        const int bx = px + 96;
        const int bw = 96;
        const double f = (max_v > 0.0) ? std::clamp(val / max_v, 0.0, 1.0) : 0.0;
        const int fw = static_cast<int>(std::lround(f * double(bw)));
        rect(r, bx, by + 1, bw, 9, {6, 12, 16, 235});
        rect_outline(r, bx, by + 1, bw, 9, {48, 82, 80, 185});
        if (fw > 0) hgrad_rect(r, bx + 1, by + 2, std::max(1, fw - 2), 7, c_left, c_right);
        char num[16];
        std::snprintf(num, sizeof(num), "%d", static_cast<int>(std::lround(val)));
        text_shadowed(r, bx + bw + 5, by + 2, num, 1, muted ? SDL_Color{150, 168, 164, 210} : SDL_Color{232, 248, 240, 245});
    };

    draw_vital_bar(0, i18n.str("surv.hp"),  surv.stats.health,  surv.stats.max_health,  {168, 38, 46, 255},  {246, 86, 88, 255});
    draw_vital_bar(1, i18n.str("surv.stm"), surv.stats.stamina, surv.stats.max_stamina, {48, 148, 96, 255},  {136, 242, 172, 255});
    draw_vital_bar(2, i18n.str("surv.o2"),  surv.stats.oxygen,  surv.stats.max_oxygen,  {36, 118, 186, 255}, {108, 214, 255, 255});
    draw_vital_bar(3, i18n.str("surv.hng"), surv.stats.hunger,  surv.stats.max_hunger,  {92, 84, 58, 215},   {148, 132, 86, 215}, true);

    const std::uint64_t carried_g = surv.total_carried_grams();
    const std::string w_str = i18n.str("surv.weight") + ": " + format_mass_grams(carried_g, cyrillic) +
                              " / " + format_mass_grams(SurvivalState::max_carry_grams, cyrillic);
    const SDL_Color w_col = (carried_g > 80000) ? SDL_Color{255, 112, 96, 255}
                          : (carried_g > SurvivalState::comfort_carry_grams ? SDL_Color{252, 216, 108, 255}
                                                                            : SDL_Color{184, 228, 208, 240});
    text_fit(r, px + 7, py + 69, pw - 14, w_str, 1, w_col);

    const int cx = ui_w / 2, cy = ui_h / 2;
    if (target_mat != air && break_progress_01 > 0.005) {
        const int bw = 88;
        const int bx = cx - bw / 2;
        const int by = cy + 12;
        rect(r, bx - 1, by - 1, bw + 2, 7, {6, 12, 16, 220});
        rect_outline(r, bx - 1, by - 1, bw + 2, 7, {92, 172, 142, 200});
        const int fw = static_cast<int>(std::lround(std::clamp(break_progress_01, 0.0, 1.0) * double(bw)));
        if (fw > 0) hgrad_rect(r, bx, by, fw, 5, {218, 152, 54, 255}, {255, 232, 112, 255});

        const std::string t_info = i18n.block_name(material_of(target_mat)) + " (" +
                                   format_mass_grams(survival_voxel_mass_grams(target_mat), cyrillic) + ")";
        text_centered(r, cx - 140, 280, by + 10, t_info, 1, {226, 246, 236, 235});
    }

    if (!world_prompt.empty()) {
        const int pw_box = std::clamp(measure_ui_text_width(world_prompt, 1) + 20, 120, 440);
        const int py_box = cy + ((break_progress_01 > 0.005) ? 24 : 14);
        rect(r, cx - pw_box / 2, py_box, pw_box, 18, {10, 24, 30, 212});
        rect_outline(r, cx - pw_box / 2, py_box, pw_box, 18, {132, 236, 188, 215});
        text_centered(r, cx - pw_box / 2, pw_box, py_box + 5, world_prompt, 1, {196, 255, 222, 255});
    }

    if (toast_timer > 0.01 && !toast_msg.empty()) {
        const double af = std::clamp(toast_timer / 0.5, 0.0, 1.0);
        const Uint8 a_bg = static_cast<Uint8>(std::lround(215.0 * af));
        const Uint8 a_fg = static_cast<Uint8>(std::lround(255.0 * af));
        const int tw = std::clamp(measure_ui_text_width(toast_msg, 1) + 24, 140, 620);
        const int tx = (ui_w - tw) / 2;
        const int ty = ui_h - 102;
        rect(r, tx, ty, tw, 20, {14, 26, 32, a_bg});
        rect_outline(r, tx, ty, tw, 20, {246, 202, 108, a_bg});
        text_centered(r, tx, tw, ty + 6, toast_msg, 1, {255, 238, 172, a_fg});
    }
}

// Render interactive 3D workbench canvas AND compute exact sub-voxel raycast hit under mouse `(mx, my)`!
inline IsoHitSubcell draw_workbench_3d_canvas(SDL_Renderer* r,
                                              int vx, int vy, int vw, int vh,
                                              int mx, int my,
                                              const MaterialAtlas& atlas,
                                              const WorkbenchSession& wb,
                                              bool draw_table_slab) {
    IsoHitSubcell hit{};
    rect(r, vx, vy, vw, vh, {7, 15, 20, 245});
    rect_outline(r, vx, vy, vw, vh, {64, 122, 108, 205});

    int rsx = wb.working.sx, rsz = wb.working.sz;
    {
        int dummy_x = 0, dummy_z = 0;
        rotate_subcell_coords(0, 0, std::max(1, wb.working.sx), std::max(1, wb.working.sz), wb.rot_steps, dummy_x, dummy_z, rsx, rsz);
    }
    const int rsy = std::max(1, wb.working.sy);

    const float iso_w = float(rsx + rsz) * 0.866f;
    const float iso_h = float(rsx + rsz) * 0.50f + float(rsy) * 0.96f;
    const float unit = std::min(float(vw - 32) / std::max(4.0f, iso_w),
                                float(vh - 38) / std::max(4.0f, iso_h));
    const float dx = 0.866f * unit;
    const float dy = 0.50f * unit;
    const float dz = 0.96f * unit;

    const float origin_x = float(vx + vw / 2) - float(rsx - rsz) * 0.5f * dx;
    const float origin_y = float(vy + vh - 22) - float(rsx + rsz) * dy;

    struct PickQuad {
        SDL_FPoint q[4];
        bool is_floor = false;
        int ox = 0, oy = 0, oz = 0;
        int nx = 0, ny = 1, nz = 0;
    };
    thread_local std::vector<PickQuad> pick_quads;
    pick_quads.clear();

    thread_local std::vector<SDL_Vertex> verts;
    thread_local std::vector<int> indices;
    verts.clear();
    indices.clear();

    auto push_quad = [&](const SDL_FPoint q[4], SDL_Color col) {
        const int base = static_cast<int>(verts.size());
        for (int i = 0; i < 4; ++i) verts.push_back({q[i], col, {0.f, 0.f}});
        indices.push_back(base + 0); indices.push_back(base + 1); indices.push_back(base + 2);
        indices.push_back(base + 0); indices.push_back(base + 2); indices.push_back(base + 3);
    };

    const Voxel table_mat = draw_table_slab ? (wb.ws.has_stone_anvil ? stone : oak_wood) : dirt;
    for (int rz = 0; rz < rsz; ++rz) {
        for (int rx = 0; rx < rsx; ++rx) {
            int ox = 0, oz = 0;
            for (int tz = 0; tz < wb.working.sz; ++tz) {
                for (int tx = 0; tx < wb.working.sx; ++tx) {
                    int crx = 0, crz = 0, dsx = 0, dsz = 0;
                    rotate_subcell_coords(tx, tz, wb.working.sx, wb.working.sz, wb.rot_steps, crx, crz, dsx, dsz);
                    if (crx == rx && crz == rz) { ox = tx; oz = tz; }
                }
            }
            const float bx = origin_x + float(rx - rz) * dx;
            const float by = origin_y + float(rx + rz) * dy;
            const SDL_FPoint q[4] = {
                {bx,      by},
                {bx + dx, by + dy},
                {bx,      by + 2.f * dy},
                {bx - dx, by + dy}
            };
            const float checker = ((ox + oz) & 1) ? 0.50f : 0.42f;
            SDL_Color tc = sample_material_shaded_color(atlas, table_mat, checker, ox * 17 + oz * 31);
            tc.a = 215;
            push_quad(q, tc);
            pick_quads.push_back({{q[0], q[1], q[2], q[3]}, true, ox, 0, oz, 0, 1, 0});
        }
    }

    struct Entry {
        int rx, y, rz;
        int ox, oz;
        Voxel mat;
        int depth;
    };
    std::vector<Entry> sorted;
    sorted.reserve(wb.working.cells.size());
    for (const auto& c : wb.working.cells) {
        if (c.material == air) continue;
        int rx = 0, rz = 0, dsx = 0, dsz = 0;
        rotate_subcell_coords(c.x, c.z, wb.working.sx, wb.working.sz, wb.rot_steps, rx, rz, dsx, dsz);
        sorted.push_back({rx, c.y, rz, c.x, c.z, c.material, rx + rz + c.y});
    }
    std::sort(sorted.begin(), sorted.end(), [](const Entry& a, const Entry& b) {
        if (a.depth != b.depth) return a.depth < b.depth;
        if (a.y != b.y) return a.y < b.y;
        if (a.rx != b.rx) return a.rx < b.rx;
        return a.rz < b.rz;
    });

    int n_right_x = 0, n_right_z = 0;
    int n_left_x = 0, n_left_z = 0;
    unrotate_subcell_normal(1, 0, wb.rot_steps, n_right_x, n_right_z);
    unrotate_subcell_normal(0, 1, wb.rot_steps, n_left_x, n_left_z);

    for (const auto& c : sorted) {
        const float bx = origin_x + float(c.rx - c.rz) * dx;
        const float by = origin_y + float(c.rx + c.rz) * dy - float(c.y) * dz;

        const SDL_FPoint t0{bx,      by - dz};
        const SDL_FPoint t1{bx + dx, by + dy - dz};
        const SDL_FPoint t2{bx,      by + 2.f * dy - dz};
        const SDL_FPoint t3{bx - dx, by + dy - dz};
        const SDL_FPoint b1{bx + dx, by + dy};
        const SDL_FPoint b2{bx,      by + 2.f * dy};
        const SDL_FPoint b3{bx - dx, by + dy};

        const int hseed = c.ox * 73 + c.y * 197 + c.oz * 389;
        const SDL_Color col_top   = sample_material_shaded_color(atlas, c.mat, 1.08f, hseed);
        const SDL_Color col_right = sample_material_shaded_color(atlas, c.mat, 0.82f, hseed + 11);
        const SDL_Color col_left  = sample_material_shaded_color(atlas, c.mat, 0.64f, hseed + 29);

        const SDL_FPoint q_left[4]  = {t3, t2, b2, b3};
        const SDL_FPoint q_right[4] = {t2, t1, b1, b2};
        const SDL_FPoint q_top[4]   = {t0, t1, t2, t3};

        push_quad(q_left,  col_left);
        pick_quads.push_back({{q_left[0], q_left[1], q_left[2], q_left[3]}, false, c.ox, c.y, c.oz, n_left_x, 0, n_left_z});

        push_quad(q_right, col_right);
        pick_quads.push_back({{q_right[0], q_right[1], q_right[2], q_right[3]}, false, c.ox, c.y, c.oz, n_right_x, 0, n_right_z});

        push_quad(q_top,   col_top);
        pick_quads.push_back({{q_top[0], q_top[1], q_top[2], q_top[3]}, false, c.ox, c.y, c.oz, 0, 1, 0});
    }

    if (!verts.empty()) {
        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
        SDL_RenderGeometry(r, nullptr, verts.data(), static_cast<int>(verts.size()),
                           indices.data(), static_cast<int>(indices.size()));
    }

    if (pt_in_rect(mx, my, vx, vy, vw, vh)) {
        for (std::size_t i = pick_quads.size(); i > 0; --i) {
            const auto& pq = pick_quads[i - 1];
            if (point_in_convex_quad(float(mx), float(my), pq.q)) {
                if (pq.is_floor) {
                    hit.hit_floor = true;
                    hit.x = pq.ox; hit.y = 0; hit.z = pq.oz;
                    hit.nx = 0; hit.ny = 1; hit.nz = 0;
                } else {
                    hit.hit_voxel = true;
                    hit.x = pq.ox; hit.y = pq.oy; hit.z = pq.oz;
                    hit.nx = pq.nx; hit.ny = pq.ny; hit.nz = pq.nz;
                }
                const SDL_Color hc = wb.knap_mode ? SDL_Color{255, 116, 82, 245} : SDL_Color{142, 255, 196, 245};
                SDL_SetRenderDrawColor(r, hc.r, hc.g, hc.b, hc.a);
                for (int e = 0; e < 4; ++e) {
                    const auto& a = pq.q[e];
                    const auto& b = pq.q[(e + 1) & 3];
                    SDL_RenderDrawLineF(r, a.x, a.y, b.x, b.y);
                }
                break;
            }
        }
    }
    return hit;
}

inline void draw_tool_stat_card(SDL_Renderer* r, int x, int y, int w, int h,
                                const Localization& i18n, const ToolPhysicsProfile& prof, bool cyrillic) {
    rect(r, x, y, w, h, {9, 20, 26, 238});
    rect_outline(r, x, y, w, h, {62, 118, 104, 195});
    if (!prof.valid) return;

    int cy = y + 7;
    text_fit(r, x + 8, cy, w - 16,
             i18n.str("surv.stat.mass") + " " + format_mass_grams(prof.total_grams, cyrillic),
             1, {236, 252, 242, 255});
    cy += 13;

    // Integrity / joint status badge
    if (!prof.connected) {
        text_fit(r, x + 8, cy, w - 16, i18n.str("surv.stat.disconn"), 1, {255, 106, 92, 255});
    } else if (prof.has_stone_wood_joint && !prof.joint_bonded) {
        text_fit(r, x + 8, cy, w - 16, i18n.str("surv.stat.bond_bad"), 1, {255, 196, 86, 255});
    } else {
        text_fit(r, x + 8, cy, w - 16, i18n.str("surv.stat.bond_ok"), 1, {142, 248, 186, 255});
    }
    cy += 13;

    char sw_buf[64];
    std::snprintf(sw_buf, sizeof(sw_buf), "%.2f Hz", prof.swing_rate_hz);
    text_fit(r, x + 8, cy, w - 16, i18n.str("surv.stat.swing") + " " + sw_buf, 1, {206, 236, 224, 245});
    cy += 13;

    const int rad_cm = (prof.dig_radius_voxels * 2 + 1) * 10;
    text_fit(r, x + 8, cy, w - 16,
             i18n.str("surv.stat.radius") + " " + std::to_string(rad_cm) + " cm",
             1, {206, 236, 224, 245});
    cy += 15;

    auto stat_bar = [&](const std::string& label, double val, double scale_max, SDL_Color c0, SDL_Color c1) {
        if (cy + 16 > y + h) return;
        char b[32];
        std::snprintf(b, sizeof(b), "%.0f", val);
        text_fit(r, x + 8, cy, w - 46, label, 1, {192, 224, 212, 240});
        text_shadowed(r, x + w - 34, cy, b, 1, {240, 252, 246, 250});
        cy += 9;
        const int bw = w - 16;
        rect(r, x + 8, cy, bw, 5, {5, 10, 14, 235});
        const int fw = static_cast<int>(std::lround(std::clamp(val / scale_max, 0.0, 1.0) * double(bw)));
        if (fw > 0) hgrad_rect(r, x + 8, cy, fw, 5, c0, c1);
        cy += 9;
    };

    stat_bar(i18n.str("surv.stat.timber"), prof.damage_timber, 90.0, {168, 118, 48, 255}, {252, 206, 98, 255});
    stat_bar(i18n.str("surv.stat.rock"),   prof.damage_rock,   70.0, {84, 142, 188, 255}, {152, 224, 255, 255});
    stat_bar(i18n.str("surv.stat.soil"),   prof.damage_soil,   80.0, {76, 158, 92, 255},  {148, 242, 168, 255});
    stat_bar(i18n.str("surv.stat.knap"),   prof.knap_power,    90.0, {146, 112, 182, 255},{216, 176, 255, 255});
}

// Check if the player has any hard hammerstone or hard rock cobble in hotbar/backpack/raw pool to chip stone!
inline bool player_has_knapping_striker(const SurvivalState& surv) noexcept {
    for (const auto& s : surv.hotbar) {
        if (s.kind == SurvivalSlotKind::voxel_object && !s.object.empty()) {
            if (analyze_voxel_object(s.object).knap_power >= 20.0) return true;
        } else if (s.kind == SurvivalSlotKind::material_feed && s.material != air) {
            if (raw_material_chunk_profile(s.material, surv.raw_grams(s.material)).knap_power >= 20.0) return true;
        }
    }
    for (const auto& s : surv.backpack) {
        if (s.kind == SurvivalSlotKind::voxel_object && !s.object.empty()) {
            if (analyze_voxel_object(s.object).knap_power >= 20.0) return true;
        }
    }
    // Also allow using any loose stone cobble >= 400g directly from the raw pouch while standing at an anvil!
    for (const auto& [mat, g] : surv.material_grams) {
        if (g >= 400 && survival_harvest_props(mat).hardness >= 4.5) return true;
    }
    return false;
}

inline Voxel best_available_rock_for_nodule(const SurvivalState& surv, std::uint64_t min_grams) noexcept {
    constexpr std::array<Voxel, 8> order = {slate, obsidian, basalt, granite, stone, limestone, sandstone, tuff};
    for (Voxel m : order) {
        if (surv.raw_grams(m) >= min_grams) return m;
    }
    return air;
}

inline Voxel best_available_shaft_fiber(const SurvivalState& surv, std::uint64_t min_grams) noexcept {
    for (const auto& [mat, g] : surv.material_grams) {
        if (g < min_grams) continue;
        const auto hp = survival_harvest_props(mat);
        if (hp.category == MaterialCategory::timber || hp.category == MaterialCategory::bark_fiber || mat == dead_wood || mat == dead_bark) {
            return mat;
        }
    }
    return air;
}

inline std::vector<std::pair<Voxel, std::uint64_t>> sorted_raw_materials(const SurvivalState& surv) {
    std::vector<std::pair<Voxel, std::uint64_t>> list;
    list.reserve(surv.material_grams.size());
    for (const auto& [mat, g] : surv.material_grams) {
        if (mat != air && g > 0) list.emplace_back(mat, g);
    }
    std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) {
        if (a.second != b.second) return a.second > b.second;
        return a.first < b.first;
    });
    return list;
}

inline std::uint64_t cell_mass_grams_for_subdiv(Voxel mat, int subdiv) noexcept {
    return std::max<std::uint64_t>(1ull, survival_subcell_mass_grams(mat, subdiv));
}

inline std::uint64_t voxel_object_total_grams(const VoxelObject& obj) noexcept {
    std::uint64_t sum = 0;
    for (const auto& c : obj.cells) {
        if (c.material != air) sum += cell_mass_grams_for_subdiv(c.material, obj.subdiv);
    }
    return sum;
}

inline SurvivalItem make_material_feed_item(Voxel mat) noexcept {
    SurvivalItem it{};
    it.kind = SurvivalSlotKind::material_feed;
    it.material = mat;
    return it;
}

inline SurvivalItem make_voxel_object_item(VoxelObject obj) {
    SurvivalItem it{};
    it.kind = SurvivalSlotKind::voxel_object;
    it.object = std::move(obj);
    return it;
}

inline void disassemble_workbench_object_to_grams(SurvivalState& surv, VoxelObject& obj) {
    for (const auto& c : obj.cells) {
        if (c.material == air) continue;
        surv.add_raw_grams(c.material, cell_mass_grams_for_subdiv(c.material, obj.subdiv));
    }
    obj.clear();
}

inline bool is_wooden_branch_candidate(const VoxelObject& obj, Voxel& out_wood) noexcept {
    if (obj.empty()) return false;
    int wood_cells = 0;
    for (const auto& c : obj.cells) {
        const auto hp = survival_harvest_props(c.material);
        if (hp.hardness >= 4.0) return false; // already has stone head
        if (hp.category == MaterialCategory::timber || hp.category == MaterialCategory::bark_fiber || c.material == dead_wood) {
            if (wood_cells == 0) out_wood = c.material;
            ++wood_cells;
        }
    }
    return wood_cells >= 3 && obj.cells.size() <= 48;
}

inline bool take_branch_from_inventory(SurvivalState& surv, Voxel& out_wood) {
    for (auto& s : surv.hotbar) {
        if (s.kind == SurvivalSlotKind::voxel_object && is_wooden_branch_candidate(s.object, out_wood)) {
            s.clear();
            return true;
        }
    }
    for (auto& s : surv.backpack) {
        if (s.kind == SurvivalSlotKind::voxel_object && is_wooden_branch_candidate(s.object, out_wood)) {
            s.clear();
            return true;
        }
    }
    return false;
}

inline void draw_survival_modal_panel(SDL_Renderer* r,
                                      int ui_w, int ui_h, int ui_ox, int ui_oy,
                                      int mx, int my,
                                      const Localization& i18n,
                                      const MaterialAtlas& atlas,
                                      const SurvivalState& surv,
                                      SurvivalPanelMode mode,
                                      int& raw_scroll,
                                      WorkbenchSession& wb,
                                      IsoHitSubcell& out_wb_hit,
                                      Vec3 open_container_anchor,
                                      int open_container_liters,
                                      int active_hotbar_slot,
                                      bool cyrillic) {
    out_wb_hit = IsoHitSubcell{};
    if (surv.stats.dead) {
        vgrad_rect(r, 0, 0, ui_w, ui_h, {44, 6, 10, 188}, {18, 4, 6, 224});
        const int px = ui_ox + 260, py = ui_oy + 168, pw = 440, ph = 180;
        ui_panel(r, px, py, pw, ph, {32, 12, 16, 244}, {18, 6, 8, 248}, {228, 86, 86, 215});
        text_centered(r, px + 20, pw - 40, py + 34, i18n.str("surv.dead_title"), 3, {255, 168, 162, 255});
        ui_button(r, px + 90, py + 108, 260, 42, i18n.str("surv.respawn_btn"), 2, UiBtnStyle::primary,
                  pt_in_rect(mx, my, px + 90, py + 108, 260, 42));
        return;
    }

    if (mode == SurvivalPanelMode::none) return;
    vgrad_rect(r, 0, 0, ui_w, ui_h - 58, {4, 10, 15, 158}, {6, 16, 20, 186});

    if (mode == SurvivalPanelMode::inventory) {
        const int px = ui_ox + 64, py = ui_oy + 20, pw = 832, ph = 432;
        ui_panel(r, px, py, pw, ph);
        text_centered(r, px + 20, pw - 40, py + 12, i18n.str("surv.inv_title"), 2, {234, 250, 240, 255});

        // Column 1: Armor (4 slots) + Hand-craft buttons (no workbench required!)
        text_fit(r, px + 14, py + 36, 188, i18n.str("surv.armor"), 1, {168, 228, 198, 245});
        const std::array<std::string, 4> armor_lbls = {
            i18n.str("surv.armor.head"),
            i18n.str("surv.armor.chest"),
            i18n.str("surv.armor.legs"),
            i18n.str("surv.armor.feet")
        };
        const SurvivalItem* inspected_item = nullptr;
        for (int i = 0; i < 4; ++i) {
            const int ax = px + 14, ay = py + 50 + i * 42, aw = 188, ah = 38;
            const bool hov = pt_in_rect(mx, my, ax, ay, aw, ah);
            vgrad_rect(r, ax, ay, aw, ah, hov ? SDL_Color{48, 96, 82, 244} : SDL_Color{18, 34, 40, 232},
                       {10, 22, 28, 238});
            rect_outline(r, ax, ay, aw, ah, hov ? SDL_Color{248, 232, 124, 255} : SDL_Color{58, 98, 92, 185});
            rect(r, ax + 3, ay + 3, 32, 32, {8, 16, 20, 210});
            const auto& ar_it = surv.armor[static_cast<std::size_t>(i)];
            if (!ar_it.is_empty()) {
                draw_survival_slot_contents(r, ax + 3, ay + 3, 32, 32, atlas, ar_it, surv, hov, cyrillic);
                if (hov) inspected_item = &ar_it;
            }
            text_fit(r, ax + 42, ay + 7, aw - 48, armor_lbls[static_cast<std::size_t>(i)], 1, {222, 242, 232, 245});
            const std::uint64_t ag = (ar_it.kind == SurvivalSlotKind::voxel_object) ? voxel_object_total_grams(ar_it.object) : 0ull;
            const std::string sub = ar_it.is_empty() ? "-" : format_mass_grams(ag, cyrillic);
            text_fit(r, ax + 42, ay + 21, aw - 48, sub, 1, {154, 196, 180, 225});
        }
        char prot_buf[64];
        std::snprintf(prot_buf, sizeof(prot_buf), "%d%%", static_cast<int>(std::lround(surv.total_armor_reduction() * 100.0)));
        text_fit(r, px + 14, py + 220, 188, std::string("DEF: ") + prot_buf, 1, {146, 236, 186, 240});

        text_fit(r, px + 14, py + 238, 188, i18n.str("surv.hand_craft"), 1, {248, 216, 128, 245});
        const bool can_sift = surv.raw_grams(gravel) >= 800;
        const bool can_hammer = (best_available_rock_for_nodule(surv, 750) != air);
        const bool can_shaft = (best_available_shaft_fiber(surv, 360) != air);
        ui_button(r, px + 14, py + 254, 188, 36, i18n.str("surv.hand.sift"), 1,
                  can_sift ? UiBtnStyle::secondary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, px + 14, py + 254, 188, 36));
        ui_button(r, px + 14, py + 296, 188, 36, i18n.str("surv.hand.cobble"), 1,
                  can_hammer ? UiBtnStyle::secondary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, px + 14, py + 296, 188, 36));
        ui_button(r, px + 14, py + 338, 188, 36, i18n.str("surv.hand.shaft"), 1,
                  can_shaft ? UiBtnStyle::secondary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, px + 14, py + 338, 188, 36));

        // Column 2: Raw Voxel Matter in Grams!
        text_fit(r, px + 214, py + 36, 286, i18n.str("surv.raw_materials"), 1, {168, 228, 198, 245});
        const auto raws = sorted_raw_materials(surv);
        const int max_raw_scroll = std::max(0, static_cast<int>(raws.size()) - 8);
        raw_scroll = std::clamp(raw_scroll, 0, max_raw_scroll);
        rect(r, px + 214, py + 50, 264, 332, {9, 18, 24, 232});
        rect_outline(r, px + 214, py + 50, 264, 332, {56, 98, 90, 185});
        if (raws.empty()) {
            text_centered(r, px + 220, 252, py + 196, i18n.str("surv.raw_empty"), 1, {146, 178, 168, 215});
        } else {
            for (int row = 0; row < 8; ++row) {
                const int idx = raw_scroll + row;
                if (idx >= static_cast<int>(raws.size())) break;
                const auto [mat, grams] = raws[static_cast<std::size_t>(idx)];
                const int rx = px + 218, ry = py + 54 + row * 40, rw = 256, rh = 36;
                const bool hov = pt_in_rect(mx, my, rx, ry, rw, rh);
                vgrad_rect(r, rx, ry, rw, rh,
                           hov ? SDL_Color{52, 108, 88, 246} : SDL_Color{18, 34, 42, 236},
                           {12, 24, 30, 240});
                rect_outline(r, rx, ry, rw, rh, hov ? SDL_Color{252, 234, 122, 255} : SDL_Color{52, 88, 84, 175});
                draw_voxel_iso_icon(r, float(rx + 18), float(ry + 19), 9.4f, atlas, mat);
                text_fit(r, rx + 36, ry + 5, rw - 42, i18n.block_name(mat), 1, {236, 250, 242, 255});
                const std::uint64_t unit_g = std::max<std::uint64_t>(1, survival_voxel_mass_grams(mat));
                const std::uint64_t whole_vox = grams / unit_g;
                const std::string g_line = format_mass_grams(grams, cyrillic) + "  [" + std::to_string(whole_vox) + " vox]";
                text_fit(r, rx + 36, ry + 20, rw - 42, g_line, 1, {168, 232, 198, 240});
            }
        }
        ui_button(r, px + 482, py + 50, 20, 36, "^", 1,
                  raw_scroll > 0 ? UiBtnStyle::secondary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, px + 482, py + 50, 20, 36));
        ui_button(r, px + 482, py + 346, 20, 36, "V", 1,
                  raw_scroll < max_raw_scroll ? UiBtnStyle::secondary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, px + 482, py + 346, 20, 36));

        // Column 3: 18-slot Backpack (6x3) + Live Physics Card
        text_fit(r, px + 514, py + 36, 304, i18n.str("surv.backpack"), 1, {168, 228, 198, 245});
        for (int s = 0; s < 18; ++s) {
            const int col = s % 6, row = s / 6;
            const int bx = px + 514 + col * 50, by = py + 50 + row * 50;
            const bool hov = pt_in_rect(mx, my, bx, by, 46, 46);
            vgrad_rect(r, bx, by, 46, 46,
                       hov ? SDL_Color{54, 110, 90, 246} : SDL_Color{18, 36, 42, 236},
                       {11, 22, 28, 242});
            rect_outline(r, bx, by, 46, 46, hov ? SDL_Color{255, 236, 124, 255} : SDL_Color{56, 94, 88, 185});
            const auto& bp_it = surv.backpack[static_cast<std::size_t>(s)];
            draw_survival_slot_contents(r, bx, by, 46, 46, atlas, bp_it, surv, hov, cyrillic);
            if (hov && !bp_it.is_empty()) inspected_item = &bp_it;
        }
        if (!inspected_item) {
            const auto& act = surv.hotbar[static_cast<std::size_t>(std::clamp(active_hotbar_slot, 0, 8))];
            if (!act.is_empty()) inspected_item = &act;
        }
        if (inspected_item) {
            ToolPhysicsProfile prof{};
            if (inspected_item->kind == SurvivalSlotKind::voxel_object) {
                prof = analyze_voxel_object(inspected_item->object);
            } else if (inspected_item->kind == SurvivalSlotKind::material_feed) {
                prof = raw_material_chunk_profile(inspected_item->material, surv.raw_grams(inspected_item->material));
            }
            draw_tool_stat_card(r, px + 514, py + 206, 296, 176, i18n, prof, cyrillic);
        } else {
            rect(r, px + 514, py + 206, 296, 176, {9, 18, 24, 215});
            rect_outline(r, px + 514, py + 206, 296, 176, {52, 88, 84, 165});
        }
        text_centered(r, px + 16, pw - 32, py + ph - 20, i18n.str("surv.raw_assign_hint"), 1, {178, 214, 198, 235});
        return;
    }

    if (mode == SurvivalPanelMode::workbench) {
        const int px = ui_ox + 44, py = ui_oy + 18, pw = 872, ph = 436;
        ui_panel(r, px, py, pw, ph);
        const std::string title = wb.ws.allows_macro_structures ? i18n.str("surv.wb.title_carpentry")
                                                                : i18n.str("surv.wb.title_stone");
        text_centered(r, px + 20, pw - 40, py + 11, title, 2, {236, 252, 242, 255});

        // Left controls (px + 12, w = 218)
        const int lx = px + 12;
        ui_button(r, lx, py + 42, 218, 30,
                  wb.knap_mode ? i18n.str("surv.wb.mode_knap") : i18n.str("surv.wb.mode_assemble"),
                  1, UiBtnStyle::primary, pt_in_rect(mx, my, lx, py + 42, 218, 30));

        const std::string scale_lbl = (wb.working.subdiv == 1) ? i18n.str("surv.wb.scale_macro")
                                                               : i18n.str("surv.wb.scale_fine");
        ui_button(r, lx, py + 76, 218, 28, scale_lbl, 1,
                  (wb.ws.allows_macro_structures && wb.working.empty()) ? UiBtnStyle::secondary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, lx, py + 76, 218, 28));

        const bool can_place_stone = wb.working.empty() && (best_available_rock_for_nodule(surv, 1400) != air);
        ui_button(r, lx, py + 108, 218, 30, i18n.str("surv.wb.place_stone"), 1,
                  can_place_stone ? UiBtnStyle::secondary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, lx, py + 108, 218, 30));

        Voxel dummy_wood = air;
        bool has_branch = false;
        for (const auto& s : surv.hotbar) if (s.kind == SurvivalSlotKind::voxel_object && is_wooden_branch_candidate(s.object, dummy_wood)) has_branch = true;
        for (const auto& s : surv.backpack) if (s.kind == SurvivalSlotKind::voxel_object && is_wooden_branch_candidate(s.object, dummy_wood)) has_branch = true;
        ui_button(r, lx, py + 142, 218, 30, i18n.str("surv.wb.insert_branch"), 1,
                  (has_branch && wb.working.subdiv == 4) ? UiBtnStyle::secondary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, lx, py + 142, 218, 30));

        ui_button(r, lx, py + 176, 218, 28, i18n.str("surv.wb.clear"), 1,
                  !wb.working.empty() ? UiBtnStyle::danger : UiBtnStyle::locked,
                  pt_in_rect(mx, my, lx, py + 176, 218, 28));

        // Material brush palette for assembly & bark lashing!
        text_fit(r, lx, py + 212, 218, i18n.str("surv.wb.palette"), 1, {172, 232, 202, 245});
        const auto raws = sorted_raw_materials(surv);
        const int max_mscroll = std::max(0, static_cast<int>(raws.size()) - 5);
        wb.mat_scroll = std::clamp(wb.mat_scroll, 0, max_mscroll);
        rect(r, lx, py + 226, 196, 178, {9, 18, 24, 235});
        rect_outline(r, lx, py + 226, 196, 178, {54, 94, 88, 185});
        for (int row = 0; row < 5; ++row) {
            const int idx = wb.mat_scroll + row;
            if (idx >= static_cast<int>(raws.size())) break;
            const auto [mat, grams] = raws[static_cast<std::size_t>(idx)];
            const int rx = lx + 3, ry = py + 230 + row * 34, rw = 190, rh = 32;
            const bool sel = (wb.brush_material == mat);
            const bool hov = pt_in_rect(mx, my, rx, ry, rw, rh);
            vgrad_rect(r, rx, ry, rw, rh,
                       sel ? SDL_Color{58, 118, 94, 248} : (hov ? SDL_Color{38, 76, 66, 240} : SDL_Color{16, 32, 38, 232}),
                       {10, 22, 28, 238});
            rect_outline(r, rx, ry, rw, rh,
                         sel ? SDL_Color{156, 248, 198, 255} : (hov ? SDL_Color{252, 234, 122, 255} : SDL_Color{48, 82, 78, 165}));
            draw_voxel_iso_icon(r, float(rx + 15), float(ry + 16), 8.2f, atlas, mat);
            text_fit(r, rx + 30, ry + 4, rw - 34, i18n.block_name(mat), 1, {236, 250, 242, 255});
            const std::uint64_t cg = cell_mass_grams_for_subdiv(mat, wb.working.subdiv);
            const std::string sub = format_mass_grams(grams, cyrillic) + " (-" + format_mass_grams(cg, cyrillic) + ")";
            text_fit(r, rx + 30, ry + 18, rw - 34, sub, 1, {164, 226, 194, 235});
        }
        ui_button(r, lx + 198, py + 226, 20, 34, "^", 1,
                  wb.mat_scroll > 0 ? UiBtnStyle::secondary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, lx + 198, py + 226, 20, 34));
        ui_button(r, lx + 198, py + 370, 20, 34, "V", 1,
                  wb.mat_scroll < max_mscroll ? UiBtnStyle::secondary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, lx + 198, py + 370, 20, 34));

        // Center 3D Workbench Canvas!
        out_wb_hit = draw_workbench_3d_canvas(r, px + 240, py + 42, 356, 336, mx, my, atlas, wb, true);
        ui_button(r, px + 240, py + 382, 174, 28, "< Q : " + i18n.str("surv.wb.rotate"), 1, UiBtnStyle::secondary,
                  pt_in_rect(mx, my, px + 240, py + 382, 174, 28));
        ui_button(r, px + 422, py + 382, 174, 28, i18n.str("surv.wb.rotate") + " : R >", 1, UiBtnStyle::secondary,
                  pt_in_rect(mx, my, px + 422, py + 382, 174, 28));

        // Right column: Live Physics Evaluation + Take Crafted Item!
        const ToolPhysicsProfile prof = analyze_voxel_object(wb.working);
        draw_tool_stat_card(r, px + 606, py + 42, 254, 240, i18n, prof, cyrillic);

        const bool can_take = !wb.working.empty() && prof.connected;
        ui_button(r, px + 606, py + 368, 254, 42, i18n.str("surv.wb.take"), 2,
                  can_take ? UiBtnStyle::primary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, px + 606, py + 368, 254, 42));

        text_centered(r, px + 16, pw - 32, py + ph - 18, i18n.str("surv.wb.hint"), 1, {178, 216, 200, 240});
        return;
    }

    if (mode == SurvivalPanelMode::container) {
        const int px = ui_ox + 96, py = ui_oy + 30, pw = 768, ph = 412;
        ui_panel(r, px, py, pw, ph);
        text_centered(r, px + 20, pw - 40, py + 12, i18n.str("surv.cnt.title"), 2, {236, 252, 242, 255});

        const auto cit = surv.containers.find(open_container_anchor);
        const WorldContainerData* rec = (cit != surv.containers.end()) ? &cit->second : nullptr;
        const std::uint64_t used_grams = rec ? rec->stored_grams() : 0ull;
        const std::uint64_t cap_grams = static_cast<std::uint64_t>(std::max(1, open_container_liters)) * 2800ull;
        const std::string cap_str = i18n.str("surv.cnt.volume") + " " + std::to_string(open_container_liters) + " L  (" +
                                    format_mass_grams(used_grams, cyrillic) + " / " + format_mass_grams(cap_grams, cyrillic) + ")";
        text_centered(r, px + 20, pw - 40, py + 36, cap_str, 1, {176, 236, 204, 245});

        // Left half: Player raw materials + active held item -> Store into container
        text_fit(r, px + 18, py + 58, 350, i18n.str("surv.raw_materials") + " -> [LMB: +1 kg]", 1, {168, 228, 198, 245});
        const auto p_raws = sorted_raw_materials(surv);
        rect(r, px + 18, py + 74, 352, 272, {9, 18, 24, 232});
        rect_outline(r, px + 18, py + 74, 352, 272, {56, 96, 88, 185});
        for (int row = 0; row < 7 && row < static_cast<int>(p_raws.size()); ++row) {
            const auto [mat, grams] = p_raws[static_cast<std::size_t>(row)];
            const int rx = px + 22, ry = py + 78 + row * 38, rw = 344, rh = 34;
            const bool hov = pt_in_rect(mx, my, rx, ry, rw, rh);
            vgrad_rect(r, rx, ry, rw, rh, hov ? SDL_Color{52, 108, 88, 244} : SDL_Color{18, 34, 40, 236}, {12, 24, 30, 240});
            rect_outline(r, rx, ry, rw, rh, hov ? SDL_Color{252, 234, 122, 255} : SDL_Color{48, 84, 80, 175});
            draw_voxel_iso_icon(r, float(rx + 18), float(ry + 17), 8.8f, atlas, mat);
            text_fit(r, rx + 36, ry + 11, rw - 42, i18n.block_name(mat) + "  " + format_mass_grams(grams, cyrillic), 1, {236, 250, 242, 255});
        }
        const auto& act_it = surv.hotbar[static_cast<std::size_t>(std::clamp(active_hotbar_slot, 0, 8))];
        const bool can_store_obj = (act_it.kind == SurvivalSlotKind::voxel_object && !act_it.object.empty() &&
                                    used_grams + voxel_object_total_grams(act_it.object) <= cap_grams);
        ui_button(r, px + 18, py + 354, 352, 36, "-> [" + std::to_string(active_hotbar_slot + 1) + "] " + i18n.str("surv.obj.crafted"), 1,
                  can_store_obj ? UiBtnStyle::secondary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, px + 18, py + 354, 352, 36));

        // Right half: Stored items inside hollow container -> Click to retrieve!
        text_fit(r, px + 398, py + 58, 350, i18n.str("surv.cnt.title") + " -> [LMB]", 1, {248, 218, 132, 245});
        rect(r, px + 398, py + 74, 352, 316, {9, 18, 24, 232});
        rect_outline(r, px + 398, py + 74, 352, 316, {56, 96, 88, 185});
        int crow = 0;
        if (rec) {
            for (std::size_t oi = 0; oi < rec->items.size() && crow < 8; ++oi, ++crow) {
                const auto& it = rec->items[oi];
                const int rx = px + 402, ry = py + 78 + crow * 38, rw = 344, rh = 34;
                const bool hov = pt_in_rect(mx, my, rx, ry, rw, rh);
                vgrad_rect(r, rx, ry, rw, rh, hov ? SDL_Color{56, 112, 92, 244} : SDL_Color{22, 42, 48, 238}, {14, 26, 32, 240});
                rect_outline(r, rx, ry, rw, rh, hov ? SDL_Color{252, 234, 122, 255} : SDL_Color{68, 124, 108, 190});
                draw_voxel_object_iso(r, float(rx + 18), float(ry + 18), 13.0f, atlas, it.object);
                text_fit(r, rx + 38, ry + 11, rw - 44,
                         i18n.str("surv.obj.crafted") + " (" + format_mass_grams(voxel_object_total_grams(it.object), cyrillic) + ")",
                         1, {236, 250, 242, 255});
            }
            for (const auto& [mat, grams] : rec->material_grams) {
                if (grams == 0 || crow >= 8) continue;
                const int rx = px + 402, ry = py + 78 + crow * 38, rw = 344, rh = 34;
                const bool hov = pt_in_rect(mx, my, rx, ry, rw, rh);
                vgrad_rect(r, rx, ry, rw, rh, hov ? SDL_Color{52, 108, 88, 244} : SDL_Color{18, 34, 40, 236}, {12, 24, 30, 240});
                rect_outline(r, rx, ry, rw, rh, hov ? SDL_Color{252, 234, 122, 255} : SDL_Color{48, 84, 80, 175});
                draw_voxel_iso_icon(r, float(rx + 18), float(ry + 17), 8.8f, atlas, mat);
                text_fit(r, rx + 38, ry + 11, rw - 44,
                         i18n.block_name(mat) + "  " + format_mass_grams(grams, cyrillic),
                         1, {236, 250, 242, 255});
                ++crow;
            }
        }
    }
}

template <class ToastFn, class PlayUiFn, class RespawnFn>
inline bool handle_survival_modal_event(const SDL_Event& e,
                                        SDL_Renderer* renderer,
                                        int ui_w, int ui_h, int ui_ox, int ui_oy,
                                        const Localization& i18n,
                                        SurvivalState& surv,
                                        SurvivalPanelMode& mode,
                                        int& raw_scroll,
                                        WorkbenchSession& wb,
                                        const IsoHitSubcell& last_wb_hit,
                                        Vec3 open_container_anchor,
                                        int open_container_liters,
                                        int& hotbar_slot,
                                        double& hotbar_label_timer,
                                        ToastFn&& toast,
                                        PlayUiFn&& play_ui,
                                        RespawnFn&& on_respawn) {
    if (surv.stats.dead) {
        if (e.type == SDL_KEYDOWN && !e.key.repeat &&
            (e.key.keysym.sym == SDLK_RETURN || e.key.keysym.sym == SDLK_SPACE)) {
            on_respawn();
            return true;
        }
        if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
            const int px = ui_ox + 260, py = ui_oy + 168;
            if (pt_in_rect(e.button.x, e.button.y, px + 90, py + 108, 260, 42)) {
                on_respawn();
            }
            return true;
        }
        return true;
    }

    if (mode == SurvivalPanelMode::none) return false;

    int mx = 0, my = 0;
    if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) {
        mx = e.button.x; my = e.button.y;
    } else {
        int wx = 0, wy = 0;
        SDL_GetMouseState(&wx, &wy);
        float lx = 0.f, ly = 0.f;
        SDL_RenderWindowToLogical(renderer, wx, wy, &lx, &ly);
        mx = int(lx); my = int(ly);
    }

    // Bottom hotbar click works across all survival panels!
    constexpr int slot_w = 40, slot_step = 42, bar_w = 9 * slot_step + 6;
    const int bar_x = (ui_w - bar_w) / 2;
    const int bar_y = ui_h - 54;
    if (e.type == SDL_MOUSEBUTTONDOWN && pt_in_rect(mx, my, bar_x, bar_y, bar_w, 46)) {
        for (int si = 0; si < 9; ++si) {
            const int sx = bar_x + 4 + si * slot_step;
            if (pt_in_rect(mx, my, sx, bar_y + 3, slot_w, 40)) {
                if (e.button.button == SDL_BUTTON_LEFT) {
                    hotbar_slot = si;
                    hotbar_label_timer = 2.0;
                    play_ui(WorldSoundEffect::ui_hotbar_select, 0.55f, 1.0f);
                } else if (e.button.button == SDL_BUTTON_RIGHT) {
                    auto& hs = surv.hotbar[static_cast<std::size_t>(si)];
                    if (hs.kind == SurvivalSlotKind::material_feed) {
                        hs.clear();
                        play_ui(WorldSoundEffect::ui_click, 0.50f, 0.92f);
                    } else if (hs.kind == SurvivalSlotKind::voxel_object) {
                        for (auto& bp : surv.backpack) {
                            if (bp.is_empty()) { std::swap(bp, hs); break; }
                        }
                        play_ui(WorldSoundEffect::ui_click, 0.50f, 0.92f);
                    }
                }
                return true;
            }
        }
    }

    if (e.type == SDL_KEYDOWN && !e.key.repeat) {
        const auto key = e.key.keysym.sym;
        if (key == SDLK_ESCAPE || key == SDLK_e || (mode != SurvivalPanelMode::inventory && key == SDLK_f)) {
            mode = SurvivalPanelMode::none;
            play_ui(WorldSoundEffect::ui_catalog_close, 0.65f, 1.0f);
            SDL_SetRelativeMouseMode(SDL_TRUE);
            return true;
        }
        if (mode == SurvivalPanelMode::workbench && (key == SDLK_q || key == SDLK_r)) {
            wb.rot_steps = (wb.rot_steps + (key == SDLK_q ? 3 : 1)) & 3;
            play_ui(WorldSoundEffect::ui_click, 0.50f, 1.08f);
            return true;
        }
        if (key >= SDLK_1 && key <= SDLK_9) {
            const int target = int(key - SDLK_1);
            if (mode == SurvivalPanelMode::inventory) {
                const int px = ui_ox + 64, py = ui_oy + 20;
                const auto raws = sorted_raw_materials(surv);
                for (int row = 0; row < 8; ++row) {
                    const int idx = raw_scroll + row;
                    if (idx >= static_cast<int>(raws.size())) break;
                    if (pt_in_rect(mx, my, px + 218, py + 54 + row * 40, 256, 36)) {
                        surv.hotbar[static_cast<std::size_t>(target)] = make_material_feed_item(raws[static_cast<std::size_t>(idx)].first);
                        hotbar_slot = target;
                        play_ui(WorldSoundEffect::ui_pick_block, 0.68f, 1.0f);
                        return true;
                    }
                }
                for (int s = 0; s < 18; ++s) {
                    const int bx = px + 514 + (s % 6) * 50, by = py + 50 + (s / 6) * 50;
                    if (pt_in_rect(mx, my, bx, by, 46, 46)) {
                        std::swap(surv.backpack[static_cast<std::size_t>(s)], surv.hotbar[static_cast<std::size_t>(target)]);
                        hotbar_slot = target;
                        play_ui(WorldSoundEffect::ui_pick_block, 0.68f, 1.0f);
                        return true;
                    }
                }
            }
            hotbar_slot = target;
            play_ui(WorldSoundEffect::ui_hotbar_select, 0.52f, 1.0f);
            return true;
        }
    }

    if (e.type == SDL_MOUSEWHEEL) {
        const int dy = (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) ? -e.wheel.y : e.wheel.y;
        if (mode == SurvivalPanelMode::inventory) raw_scroll = std::max(0, raw_scroll - dy);
        else if (mode == SurvivalPanelMode::workbench) wb.mat_scroll = std::max(0, wb.mat_scroll - dy);
        return true;
    }

    if (mode == SurvivalPanelMode::inventory && e.type == SDL_MOUSEBUTTONDOWN) {
        const int px = ui_ox + 64, py = ui_oy + 20;
        // Armor slots: swap with active hotbar if voxel_object or empty!
        for (int i = 0; i < 4; ++i) {
            if (pt_in_rect(mx, my, px + 14, py + 50 + i * 42, 188, 38)) {
                auto& ar = surv.armor[static_cast<std::size_t>(i)];
                auto& hs = surv.hotbar[static_cast<std::size_t>(hotbar_slot)];
                if (hs.is_empty() || hs.kind == SurvivalSlotKind::voxel_object) {
                    std::swap(ar, hs);
                    play_ui(WorldSoundEffect::ui_pick_block, 0.65f, 0.96f);
                }
                return true;
            }
        }
        // Hand-craft 1: Sift gravel -> stone + sand (conservation of mass: 800g -> 500g stone + 300g sand)
        if (pt_in_rect(mx, my, px + 14, py + 254, 188, 36) && e.button.button == SDL_BUTTON_LEFT) {
            if (surv.consume_raw_grams(gravel, 800)) {
                surv.add_raw_grams(stone, 500);
                surv.add_raw_grams(sand, 300);
                toast(i18n.str("surv.hint.found_stone"));
                play_ui(WorldSoundEffect::ui_pick_block, 0.72f, 1.08f);
            }
            return true;
        }
        // Hand-craft 2: Shape a palm-sized Hammerstone directly from >= 750g of hard rock
        if (pt_in_rect(mx, my, px + 14, py + 296, 188, 36) && e.button.button == SDL_BUTTON_LEFT) {
            const Voxel rock = best_available_rock_for_nodule(surv, 750);
            if (rock != air) {
                VoxelObject h = make_hammerstone_object(rock);
                const std::uint64_t cost = std::min<std::uint64_t>(surv.raw_grams(rock), std::max<std::uint64_t>(500, voxel_object_total_grams(h)));
                if (surv.give_item(make_voxel_object_item(std::move(h)))) {
                    surv.consume_raw_grams(rock, cost);
                    play_ui(WorldSoundEffect::ui_pick_block, 0.75f, 0.92f);
                } else {
                    toast(i18n.str("surv.hint.inv_full"));
                }
            }
            return true;
        }
        // Hand-craft 3: Bind straight wooden shaft from >= 360g of wood/bark/deadwood
        if (pt_in_rect(mx, my, px + 14, py + 338, 188, 36) && e.button.button == SDL_BUTTON_LEFT) {
            const Voxel wf = best_available_shaft_fiber(surv, 360);
            if (wf != air) {
                Voxel wood_mat = wf;
                if (wf == oak_bark) wood_mat = oak_wood;
                else if (wf == dead_bark) wood_mat = dead_wood;
                VoxelObject br = make_natural_branch_object(wood_mat);
                if (surv.give_item(make_voxel_object_item(std::move(br)))) {
                    surv.consume_raw_grams(wf, 360);
                    play_ui(WorldSoundEffect::ui_pick_block, 0.72f, 1.04f);
                } else {
                    toast(i18n.str("surv.hint.inv_full"));
                }
            }
            return true;
        }
        // Raw material scroll buttons & rows
        if (pt_in_rect(mx, my, px + 482, py + 50, 20, 36)) { raw_scroll = std::max(0, raw_scroll - 1); return true; }
        if (pt_in_rect(mx, my, px + 482, py + 346, 20, 36)) { ++raw_scroll; return true; }
        const auto raws = sorted_raw_materials(surv);
        for (int row = 0; row < 8; ++row) {
            const int idx = raw_scroll + row;
            if (idx >= static_cast<int>(raws.size())) break;
            if (pt_in_rect(mx, my, px + 218, py + 54 + row * 40, 256, 36)) {
                surv.hotbar[static_cast<std::size_t>(hotbar_slot)] = make_material_feed_item(raws[static_cast<std::size_t>(idx)].first);
                play_ui(WorldSoundEffect::ui_pick_block, 0.68f, 1.02f);
                return true;
            }
        }
        // Backpack slots: click swaps with active hotbar!
        for (int s = 0; s < 18; ++s) {
            const int bx = px + 514 + (s % 6) * 50, by = py + 50 + (s / 6) * 50;
            if (pt_in_rect(mx, my, bx, by, 46, 46)) {
                std::swap(surv.backpack[static_cast<std::size_t>(s)], surv.hotbar[static_cast<std::size_t>(hotbar_slot)]);
                play_ui(WorldSoundEffect::ui_pick_block, 0.68f, 1.0f);
                return true;
            }
        }
        return true;
    }

    if (mode == SurvivalPanelMode::workbench && e.type == SDL_MOUSEBUTTONDOWN) {
        const int px = ui_ox + 44, py = ui_oy + 18, lx = px + 12;
        if (pt_in_rect(mx, my, lx, py + 42, 218, 30) && e.button.button == SDL_BUTTON_LEFT) {
            wb.knap_mode = !wb.knap_mode;
            play_ui(WorldSoundEffect::ui_click, 0.58f, wb.knap_mode ? 0.94f : 1.08f);
            return true;
        }
        if (pt_in_rect(mx, my, lx, py + 76, 218, 28) && e.button.button == SDL_BUTTON_LEFT) {
            if (wb.ws.allows_macro_structures && wb.working.empty()) {
                if (wb.working.subdiv == 4) {
                    wb.working.subdiv = 1;
                    wb.working.sx = 8; wb.working.sy = 8; wb.working.sz = 8;
                    wb.knap_mode = false;
                } else {
                    wb.working.subdiv = 4;
                    wb.working.sx = wb.ws.craft_sx; wb.working.sy = wb.ws.craft_sy; wb.working.sz = wb.ws.craft_sz;
                }
                play_ui(WorldSoundEffect::ui_click, 0.58f, 1.05f);
            }
            return true;
        }
        // Place stone blank (~1.4 kg of best rock -> knapping nodule!)
        if (pt_in_rect(mx, my, lx, py + 108, 218, 30) && e.button.button == SDL_BUTTON_LEFT) {
            if (wb.working.empty()) {
                const Voxel rock = best_available_rock_for_nodule(surv, 1400);
                if (rock != air) {
                    wb.working = make_raw_stone_nodule(rock, wb.ws.craft_sx, wb.ws.craft_sy, wb.ws.craft_sz);
                    const std::uint64_t cost = wb.working.cells.size() * cell_mass_grams_for_subdiv(rock, 4);
                    surv.consume_raw_grams(rock, std::min<std::uint64_t>(surv.raw_grams(rock), cost));
                    wb.knap_mode = true;
                    play_ui(WorldSoundEffect::ui_pick_block, 0.78f, 0.88f);
                }
            }
            return true;
        }
        // Insert wooden branch shaft under existing stone head (or onto empty workbench)!
        if (pt_in_rect(mx, my, lx, py + 142, 218, 30) && e.button.button == SDL_BUTTON_LEFT) {
            Voxel wood_mat = oak_wood;
            if (wb.working.subdiv == 4 && take_branch_from_inventory(surv, wood_mat)) {
                wb.working.sx = std::max<int>(wb.working.sx, 10);
                wb.working.sy = std::max<int>(wb.working.sy, 16);
                wb.working.sz = std::max<int>(wb.working.sz, 10);
                const int cx = wb.working.sx / 2 - 1;
                const int cz = wb.working.sz / 2 - 1;
                // Lift existing stone head to top of handle (y += 9) so shaft fits cleanly underneath!
                if (!wb.working.empty()) {
                    int min_y = 100;
                    for (const auto& c : wb.working.cells) min_y = std::min<int>(min_y, c.y);
                    if (min_y < 7) {
                        const int lift = 9 - min_y;
                        for (auto& c : wb.working.cells) {
                            c.y = std::min<int>(wb.working.sy - 1, c.y + lift);
                        }
                    }
                }
                // Build straight vertical 2x2 wooden shaft from y = 0..11!
                for (int y = 0; y < 12 && y < wb.working.sy; ++y) {
                    for (int dx = 0; dx <= 1; ++dx) {
                        for (int dz = 0; dz <= 1; ++dz) {
                            if (wb.working.get(cx + dx, y, cz + dz) == air) {
                                wb.working.set(cx + dx, y, cz + dz, wood_mat);
                            }
                        }
                    }
                }
                // Auto-select bark in brush palette if player has bark ready for lashing!
                for (const auto& [m, g] : surv.material_grams) {
                    if (g > 0 && survival_is_binder_material(m)) {
                        wb.brush_material = m;
                        break;
                    }
                }
                wb.knap_mode = false;
                play_ui(WorldSoundEffect::ui_pick_block, 0.78f, 1.06f);
            }
            return true;
        }
        // Disassemble back to raw grams
        if (pt_in_rect(mx, my, lx, py + 176, 218, 28) && e.button.button == SDL_BUTTON_LEFT) {
            if (!wb.working.empty()) {
                disassemble_workbench_object_to_grams(surv, wb.working);
                play_ui(WorldSoundEffect::ui_click, 0.65f, 0.90f);
            }
            return true;
        }
        // Brush palette scroll & click
        if (pt_in_rect(mx, my, lx + 198, py + 226, 20, 34)) { wb.mat_scroll = std::max(0, wb.mat_scroll - 1); return true; }
        if (pt_in_rect(mx, my, lx + 198, py + 370, 20, 34)) { ++wb.mat_scroll; return true; }
        const auto raws = sorted_raw_materials(surv);
        for (int row = 0; row < 5; ++row) {
            const int idx = wb.mat_scroll + row;
            if (idx >= static_cast<int>(raws.size())) break;
            if (pt_in_rect(mx, my, lx + 3, py + 230 + row * 34, 190, 32)) {
                wb.brush_material = raws[static_cast<std::size_t>(idx)].first;
                wb.knap_mode = false;
                play_ui(WorldSoundEffect::ui_hotbar_select, 0.58f, 1.05f);
                return true;
            }
        }
        // Turntable rotate buttons
        if (pt_in_rect(mx, my, px + 240, py + 382, 174, 28)) { wb.rot_steps = (wb.rot_steps + 3) & 3; play_ui(WorldSoundEffect::ui_click, 0.5f, 1.05f); return true; }
        if (pt_in_rect(mx, my, px + 422, py + 382, 174, 28)) { wb.rot_steps = (wb.rot_steps + 1) & 3; play_ui(WorldSoundEffect::ui_click, 0.5f, 1.05f); return true; }

        // Take finished item!
        if (pt_in_rect(mx, my, px + 606, py + 368, 254, 42) && e.button.button == SDL_BUTTON_LEFT) {
            if (!wb.working.empty()) {
                const auto prof = analyze_voxel_object(wb.working);
                if (!prof.connected) {
                    toast(i18n.str("surv.wb.err_disconnected"));
                } else {
                    VoxelObject finished = wb.working;
                    finished.normalize();
                    finished.max_durability = prof.max_durability;
                    finished.durability = prof.max_durability;
                    if (surv.give_item(make_voxel_object_item(std::move(finished)))) {
                        wb.working.clear();
                        wb.working.sx = wb.ws.craft_sx;
                        wb.working.sy = wb.ws.craft_sy;
                        wb.working.sz = wb.ws.craft_sz;
                        play_ui(WorldSoundEffect::ui_pick_block, 0.85f, 1.15f);
                    } else {
                        toast(i18n.str("surv.hint.inv_full"));
                    }
                }
            }
            return true;
        }

        // 3D Canvas voxel knapping / assembly!
        if (pt_in_rect(mx, my, px + 240, py + 42, 356, 336)) {
            if (e.button.button == SDL_BUTTON_RIGHT) {
                if (last_wb_hit.hit_voxel) {
                    const Voxel old_m = wb.working.get(last_wb_hit.x, last_wb_hit.y, last_wb_hit.z);
                    if (old_m != air && wb.working.set(last_wb_hit.x, last_wb_hit.y, last_wb_hit.z, air)) {
                        surv.add_raw_grams(old_m, cell_mass_grams_for_subdiv(old_m, wb.working.subdiv));
                        play_ui(WorldSoundEffect::ui_brush_step, 0.62f, 0.96f);
                    }
                }
                return true;
            }
            if (e.button.button == SDL_BUTTON_LEFT) {
                if (wb.knap_mode) {
                    if (last_wb_hit.hit_voxel) {
                        const Voxel target_m = wb.working.get(last_wb_hit.x, last_wb_hit.y, last_wb_hit.z);
                        const auto hp = survival_harvest_props(target_m);
                        if (hp.hardness >= 4.0) {
                            if (!wb.ws.has_stone_anvil) { toast(i18n.str("surv.wb.err_need_anvil")); return true; }
                            if (!player_has_knapping_striker(surv)) { toast(i18n.str("surv.wb.err_need_hammer")); return true; }
                        }
                        if (wb.working.set(last_wb_hit.x, last_wb_hit.y, last_wb_hit.z, air)) {
                            const std::uint64_t flake = cell_mass_grams_for_subdiv(target_m, wb.working.subdiv) / 2ull;
                            const Voxel flake_mat = (hp.hardness >= 4.0) ? static_cast<Voxel>(gravel) : target_m;
                            if (flake > 0) surv.add_raw_grams(flake_mat, flake);
                            play_ui(WorldSoundEffect::ui_pick_block, 0.72f, 1.24f);
                        }
                    }
                } else {
                    int tx = -1, ty = -1, tz = -1;
                    if (last_wb_hit.hit_voxel) {
                        tx = last_wb_hit.x + last_wb_hit.nx;
                        ty = last_wb_hit.y + last_wb_hit.ny;
                        tz = last_wb_hit.z + last_wb_hit.nz;
                    } else if (last_wb_hit.hit_floor) {
                        tx = last_wb_hit.x; ty = 0; tz = last_wb_hit.z;
                    }
                    if (tx >= 0 && tx < wb.working.sx && ty >= 0 && ty < wb.working.sy && tz >= 0 && tz < wb.working.sz) {
                        if (wb.working.get(tx, ty, tz) == air) {
                            if (surv.raw_grams(wb.brush_material) == 0 && !raws.empty()) {
                                wb.brush_material = raws.front().first;
                            }
                            const std::uint64_t cg = cell_mass_grams_for_subdiv(wb.brush_material, wb.working.subdiv);
                            if (surv.consume_raw_grams(wb.brush_material, cg)) {
                                wb.working.set(tx, ty, tz, wb.brush_material);
                                play_ui(WorldSoundEffect::ui_pick_block, 0.65f, 1.02f);
                            } else {
                                toast(i18n.str("surv.wb.err_no_grams"));
                            }
                        }
                    }
                }
                return true;
            }
        }
        return true;
    }

    if (mode == SurvivalPanelMode::container && e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
        const int px = ui_ox + 96, py = ui_oy + 30;
        WorldContainerData& rec = surv.containers[open_container_anchor];
        rec.anchor = open_container_anchor;
        rec.capacity_liters = open_container_liters;
        const std::uint64_t used_grams = rec.stored_grams();
        const std::uint64_t cap_grams = static_cast<std::uint64_t>(std::max(1, open_container_liters)) * 2800ull;

        const auto p_raws = sorted_raw_materials(surv);
        for (int row = 0; row < 7 && row < static_cast<int>(p_raws.size()); ++row) {
            if (pt_in_rect(mx, my, px + 22, py + 78 + row * 38, 344, 34)) {
                const auto [mat, avail] = p_raws[static_cast<std::size_t>(row)];
                if (used_grams < cap_grams) {
                    const std::uint64_t xfer = std::min<std::uint64_t>({avail, 1000ull, cap_grams - used_grams});
                    if (xfer > 0 && surv.consume_raw_grams(mat, xfer)) {
                        rec.material_grams[mat] += xfer;
                        play_ui(WorldSoundEffect::ui_pick_block, 0.65f, 0.96f);
                    }
                }
                return true;
            }
        }
        if (pt_in_rect(mx, my, px + 18, py + 354, 352, 36)) {
            auto& act_it = surv.hotbar[static_cast<std::size_t>(std::clamp(hotbar_slot, 0, 8))];
            if (act_it.kind == SurvivalSlotKind::voxel_object && !act_it.object.empty() &&
                used_grams + voxel_object_total_grams(act_it.object) <= cap_grams) {
                rec.items.push_back(std::move(act_it));
                act_it.clear();
                play_ui(WorldSoundEffect::ui_pick_block, 0.68f, 0.94f);
            }
            return true;
        }
        // Retrieve from container
        int crow = 0;
        for (std::size_t oi = 0; oi < rec.items.size() && crow < 8; ++oi, ++crow) {
            if (pt_in_rect(mx, my, px + 402, py + 78 + crow * 38, 344, 34)) {
                if (surv.give_item(rec.items[oi])) {
                    rec.items.erase(rec.items.begin() + static_cast<std::ptrdiff_t>(oi));
                    play_ui(WorldSoundEffect::ui_pick_block, 0.68f, 1.08f);
                } else {
                    toast(i18n.str("surv.hint.inv_full"));
                }
                return true;
            }
        }
        for (auto it = rec.material_grams.begin(); it != rec.material_grams.end() && crow < 8; ++it) {
            if (it->second == 0) continue;
            if (pt_in_rect(mx, my, px + 402, py + 78 + crow * 38, 344, 34)) {
                const std::uint64_t take = std::min<std::uint64_t>(it->second, 1000ull);
                if (surv.total_carried_grams() + take <= SurvivalState::max_carry_grams) {
                    it->second -= take;
                    surv.add_raw_grams(it->first, take);
                    if (it->second == 0) rec.material_grams.erase(it);
                    play_ui(WorldSoundEffect::ui_pick_block, 0.65f, 1.06f);
                } else {
                    toast(i18n.str("surv.hint.overweight"));
                }
                return true;
            }
            ++crow;
        }
        return true;
    }

    return true;
}

