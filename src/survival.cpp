#include "voxgie/survival.hpp"
#include "voxgie/player_position_store.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>

namespace voxgie {

void SurvivalState::apply_damage(double amount) noexcept {
    if (stats.dead || amount <= 0.0 || !std::isfinite(amount)) return;
    stats.hp = std::max(0.0, stats.hp - amount);
    stats.seconds_since_damage = 0.0;
    stats.damage_flash = std::clamp(std::max(stats.damage_flash, 0.35 + amount * 0.02), 0.0, 1.0);
    if (stats.hp <= 0.0) {
        stats.hp = 0.0;
        stats.dead = true;
    }
}

double step_survival_vitals(SurvivalState& state,
                            double dt,
                            bool eye_underwater,
                            double horiz_speed_vox_per_sec,
                            bool sprinting,
                            bool swimming,
                            bool jumped_this_frame,
                            double landing_impact_vy_vox_per_sec,
                            double feet_y) noexcept {
    auto& st = state.stats;
    if (!std::isfinite(dt) || dt <= 0.0) return 0.0;
    dt = std::min(dt, 0.25);

    if (st.damage_flash > 0.0) {
        st.damage_flash = std::max(0.0, st.damage_flash - dt * 2.4);
    }
    st.hunger = 100.0;
    if (st.dead) {
        st.hp = 0.0;
        return 0.0;
    }

    st.seconds_since_damage = std::min(9999.0, st.seconds_since_damage + dt);
    double total_damage = 0.0;

    // 1. Stamina drain & recovery
    const bool moving = (horiz_speed_vox_per_sec > 2.5);
    if (jumped_this_frame && !swimming) {
        st.stamina = std::max(0.0, st.stamina - 6.5);
    }
    if (sprinting && moving && !st.sprint_exhausted) {
        st.stamina = std::max(0.0, st.stamina - (swimming ? 10.5 : 11.5) * dt);
    } else if (swimming && moving) {
        st.stamina = std::max(0.0, st.stamina - 4.8 * dt);
    } else {
        const double regen_rate = moving ? 9.5 : 18.5;
        st.stamina = std::min(100.0, st.stamina + regen_rate * dt);
    }
    if (st.stamina <= 0.5) {
        st.sprint_exhausted = true;
    } else if (st.stamina >= 16.0) {
        st.sprint_exhausted = false;
    }

    // 2. Oxygen & drowning damage
    if (eye_underwater) {
        const double o2_drain = (sprinting && moving) ? 8.5 : 6.5;
        st.oxygen = std::max(0.0, st.oxygen - o2_drain * dt);
        if (st.oxygen <= 0.0) {
            const double drown_dmg = 12.0 * dt;
            state.apply_damage(drown_dmg);
            total_damage += drown_dmg;
        }
    } else {
        st.oxygen = std::min(100.0, st.oxygen + 32.0 * dt);
    }

    // 3. Landing fall impact damage (> ~3.2 m freefall = > 79.0 vox/s downward velocity on dry ground)
    if (!st.dead && landing_impact_vy_vox_per_sec > 79.0 && !swimming && !eye_underwater) {
        const double excess = landing_impact_vy_vox_per_sec - 79.0;
        const double fall_dmg = 0.55 * excess + 0.0085 * excess * excess;
        if (fall_dmg >= 0.5) {
            state.apply_damage(fall_dmg);
            total_damage += fall_dmg;
        }
    }

    // 4. Void / abyss hazard
    if (!st.dead && feet_y < -480.0) {
        const double void_dmg = 45.0 * dt;
        state.apply_damage(void_dmg);
        total_damage += void_dmg;
    }

    // 5. Gentle natural HP regeneration when resting safely in air
    if (!st.dead && !eye_underwater && st.oxygen > 50.0 && st.seconds_since_damage >= 6.0 && st.hp < 100.0) {
        st.hp = std::min(100.0, st.hp + 1.5 * dt);
    }

    return total_damage;
}

bool save_survival_state(const std::filesystem::path& path,
                         const SurvivalState& state,
                         Point player_pos,
                         double yaw,
                         double pitch,
                         bool has_saved_pose) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    auto tmp = path; tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << std::fixed << std::setprecision(4);
        out << "VOXGIE_SURVIVAL_V2\n";
        out << "STATS "
            << state.stats.hp << ' '
            << state.stats.stamina << ' '
            << state.stats.oxygen << ' '
            << 100.0 << ' '
            << (state.stats.dead ? 1 : 0) << '\n';
        if (has_saved_pose && std::isfinite(player_pos.x) && std::isfinite(player_pos.y) && std::isfinite(player_pos.z)) {
            out << "POSE " << player_pos.x << ' ' << player_pos.y << ' ' << player_pos.z
                << ' ' << (std::isfinite(yaw) ? yaw : 0.0)
                << ' ' << (std::isfinite(pitch) ? pitch : 0.0) << '\n';
        }
        out.flush();
        if (!out) return false;
    }
#ifdef _WIN32
    if (!MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(tmp,ec);return false;
    }
#else
    std::filesystem::rename(tmp,path,ec);
    if(ec) {std::error_code ignored;std::filesystem::remove(tmp,ignored);return false;}
#endif
    return true;
}

bool load_survival_state(const std::filesystem::path& path,
                         SurvivalState& out_state,
                         Point* out_pos,
                         double* out_yaw,
                         double* out_pitch,
                         bool* out_has_pose) {
    out_state.reset();
    if (out_has_pose) *out_has_pose = false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;

    std::string header;
    if (!std::getline(in, header)) return false;
    while (!header.empty() && (header.back() == '\r' || header.back() == '\n' || header.back() == ' ')) header.pop_back();
    if (header != "VOXGIE_SURVIVAL_V2" && header != "VOXGIE_SURVIVAL_V1") return false;

    std::string line;
    while (std::getline(in, line)) {
        std::istringstream ls(line);
        std::string tag;
        if (!(ls >> tag)) continue;
        if (tag == "STATS" || tag == "VITALS") {
            double hp = 100.0, stam = 100.0, oxy = 100.0, hung = 100.0;
            int dead_i = 0;
            const bool parsed = header == "VOXGIE_SURVIVAL_V1"
                ? bool(ls >> hp >> oxy >> hung >> stam >> dead_i)
                : bool(ls >> hp >> stam >> oxy >> hung >> dead_i);
            if (parsed && std::isfinite(hp) && std::isfinite(stam) && std::isfinite(oxy)) {
                out_state.stats.hp = std::clamp(hp, 0.0, 100.0);
                out_state.stats.stamina = std::clamp(stam, 0.0, 100.0);
                out_state.stats.oxygen = std::clamp(oxy, 0.0, 100.0);
                out_state.stats.hunger = 100.0;
                out_state.stats.dead = (dead_i != 0) || (out_state.stats.hp <= 0.0);
            }
        } else if (tag == "POSE") {
            double px = 0.0, py = 0.0, pz = 0.0, pyaw = 0.0, ppitch = 0.0;
            if ((ls >> px >> py >> pz >> pyaw >> ppitch) &&
                std::isfinite(px) && std::isfinite(py) && std::isfinite(pz)) {
                if (out_pos) *out_pos = Point{px, py, pz};
                if (out_yaw) *out_yaw = std::isfinite(pyaw) ? pyaw : 0.0;
                if (out_pitch) *out_pitch = std::isfinite(ppitch) ? ppitch : 0.0;
                if (out_has_pose) *out_has_pose = true;
            }
        }
    }
    return true;
}

bool migrate_local_survival_position(const std::filesystem::path& world) {
    PlayerPositionStore store(world);
    std::error_code ec;
    const bool exists = store.exists("local-host", ec);
    if (ec) return false;
    if (exists) return true;
    SurvivalState state;
    Point pos{};
    bool has_pose = false;
    if (!load_survival_state(world / "survival.cfg", state, &pos, nullptr, nullptr, &has_pose) || !has_pose)
        return true;
    return store.save("local-host", pos);
}

} // namespace voxgie
