#pragma once

// Minimalist Survival [ALPHA] HUD & Death Overlay:
// Pure player vulnerability (Health, Stamina, Oxygen, Hunger [WIP]) + hit flash + Respawn screen.
// Included inside src/game.cpp after client_ui.hpp.

namespace {

inline void draw_survival_damage_flash(SDL_Renderer* r, int ui_w, int ui_h, double flash) {
    if (flash <= 0.01) return;
    const double f = std::clamp(flash, 0.0, 1.0);
    const Uint8 a_edge = static_cast<Uint8>(std::lround(135.0 * f));
    const Uint8 a_mid  = static_cast<Uint8>(std::lround(45.0 * f));
    const int band_y = std::max(28, ui_h / 6);
    const int band_x = std::max(36, ui_w / 7);
    vgrad_rect(r, 0, 0, ui_w, band_y, {196, 22, 22, a_edge}, {196, 22, 22, 0});
    vgrad_rect(r, 0, ui_h - band_y, ui_w, band_y, {196, 22, 22, 0}, {196, 22, 22, a_edge});
    rect(r, 0, band_y, band_x / 2, ui_h - 2 * band_y, {196, 22, 22, a_mid});
    rect(r, ui_w - band_x / 2, band_y, band_x / 2, ui_h - 2 * band_y, {196, 22, 22, a_mid});
}

inline void draw_survival_hud(SDL_Renderer* r,
                              int ui_w,
                              int ui_h,
                              const voxgie::Localization& i18n,
                              const voxgie::SurvivalState& surv) {
    draw_survival_damage_flash(r, ui_w, ui_h, surv.stats.damage_flash);

    const int panel_x = 12;
    const int panel_w = 228;
    const int panel_h = 74;
    const int panel_y = ui_h - panel_h - 10;
    rect(r, panel_x, panel_y, panel_w, panel_h, {8, 18, 24, 206});
    rect_outline(r, panel_x, panel_y, panel_w, panel_h, {68, 128, 112, 168});

    auto draw_bar = [&](int row, const std::string& label, double val_pct,
                        SDL_Color fill_top, SDL_Color fill_bot,
                        const std::string& right_txt, SDL_Color txt_col) {
        const int bx = panel_x + 8;
        const int by = panel_y + 7 + row * 16;
        const int bw = panel_w - 16;
        const int bh = 13;
        rect(r, bx, by, bw, bh, {14, 26, 32, 232});
        const double frac = std::clamp(val_pct / 100.0, 0.0, 1.0);
        const int fw = static_cast<int>(std::lround(double(bw - 2) * frac));
        if (fw > 0) {
            vgrad_rect(r, bx + 1, by + 1, fw, bh - 2, fill_top, fill_bot);
        }
        rect_outline(r, bx, by, bw, bh, {54, 92, 86, 175});
        text_shadowed(r, bx + 5, by + 3, label, 1, txt_col);
        const int rw = measure_ui_text_width(right_txt, 1);
        text_shadowed(r, bx + bw - rw - 5, by + 3, right_txt, 1, txt_col);
    };

    const int hp_i   = static_cast<int>(std::ceil(std::clamp(surv.stats.hp, 0.0, 100.0)));
    const int stam_i = static_cast<int>(std::lround(std::clamp(surv.stats.stamina, 0.0, 100.0)));
    const int oxy_i  = static_cast<int>(std::lround(std::clamp(surv.stats.oxygen, 0.0, 100.0)));

    draw_bar(0, i18n.str("surv.stat.hp"), surv.stats.hp,
             {228, 72, 72, 244}, {162, 34, 38, 248},
             std::to_string(hp_i) + "/100", {252, 236, 236, 255});

    draw_bar(1, i18n.str("surv.stat.stamina"), surv.stats.stamina,
             surv.stats.sprint_exhausted ? SDL_Color{194, 126, 54, 236} : SDL_Color{238, 192, 66, 242},
             surv.stats.sprint_exhausted ? SDL_Color{136, 78, 28, 240}  : SDL_Color{176, 132, 32, 246},
             std::to_string(stam_i) + "%", {252, 246, 224, 255});

    draw_bar(2, i18n.str("surv.stat.oxygen"), surv.stats.oxygen,
             {76, 188, 242, 242}, {38, 124, 182, 246},
             std::to_string(oxy_i) + "%", {232, 248, 255, 255});

    draw_bar(3, i18n.str("surv.stat.hunger"), 100.0,
             {92, 104, 108, 170}, {62, 72, 76, 180},
             i18n.str("surv.hunger.wip"), {194, 208, 204, 225});
}

inline void draw_survival_death_overlay(SDL_Renderer* r,
                                        int ui_w,
                                        int ui_h,
                                        int ui_ox,
                                        int ui_oy,
                                        int mx,
                                        int my,
                                        const voxgie::Localization& i18n) {
    vgrad_rect(r, 0, 0, ui_w, ui_h, {54, 8, 10, 198}, {22, 4, 6, 228});
    const int px = ui_ox + 260, py = ui_oy + 150, pw = 440, ph = 224;
    ui_panel(r, px, py, pw, ph, {38, 14, 18, 244}, {22, 8, 10, 248}, {218, 86, 86, 232});
    text_centered(r, px + 20, pw - 40, py + 26, i18n.str("surv.dead.title"), 3, {255, 118, 118, 255});
    text_centered(r, px + 24, pw - 48, py + 72, i18n.str("surv.dead.subtitle"), 1, {236, 206, 206, 240});

    ui_button(r, px + 60, py + 112, 320, 40, i18n.str("surv.dead.respawn"), 2,
              UiBtnStyle::primary, pt_in_rect(mx, my, px + 60, py + 112, 320, 40));
    ui_button(r, px + 60, py + 162, 320, 36, i18n.str("surv.dead.quit"), 1,
              UiBtnStyle::danger, pt_in_rect(mx, my, px + 60, py + 162, 320, 36));
}

template <typename RespawnFn, typename QuitFn>
inline bool handle_survival_death_event(const SDL_Event& e,
                                        int ui_ox,
                                        int ui_oy,
                                        const voxgie::SurvivalState& surv,
                                        RespawnFn&& on_respawn,
                                        QuitFn&& on_quit_to_menu) {
    if (!surv.stats.dead) return false;
    if (e.type == SDL_KEYDOWN && !e.key.repeat) {
        const auto key = e.key.keysym.sym;
        if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE) {
            on_respawn();
        }
        return true;
    }
    if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
        const int mx = e.button.x, my = e.button.y;
        const int px = ui_ox + 260, py = ui_oy + 150;
        if (pt_in_rect(mx, my, px + 60, py + 112, 320, 40)) {
            on_respawn();
        } else if (pt_in_rect(mx, my, px + 60, py + 162, 320, 36)) {
            on_quit_to_menu();
        }
        return true;
    }
    return true;
}

} // namespace
