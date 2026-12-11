#pragma once

#include "voxgie/player.hpp"

#include <filesystem>

namespace voxgie {

struct SurvivalVitals {
    double hp = 100.0;
    double stamina = 100.0;
    double oxygen = 100.0;
    double hunger = 100.0; // Placeholder [WIP] - frozen at 100 until future concept
    bool dead = false;
    bool sprint_exhausted = false;
    double seconds_since_damage = 999.0;
    double damage_flash = 0.0; // 0..1 screen hit-flash intensity
};

struct SurvivalState {
    SurvivalVitals stats{};

    void reset() noexcept {
        stats = SurvivalVitals{};
    }

    void respawn() noexcept {
        stats.hp = 100.0;
        stats.stamina = 100.0;
        stats.oxygen = 100.0;
        stats.hunger = 100.0;
        stats.dead = false;
        stats.sprint_exhausted = false;
        stats.seconds_since_damage = 999.0;
        stats.damage_flash = 0.0;
    }

    void apply_damage(double amount) noexcept;
};

// Advances player vulnerability & vitals for one frame and returns damage dealt this step.
double step_survival_vitals(SurvivalState& state,
                            double dt,
                            bool eye_underwater,
                            double horiz_speed_vox_per_sec,
                            bool sprinting,
                            bool swimming,
                            bool jumped_this_frame,
                            double landing_impact_vy_vox_per_sec,
                            double feet_y = 0.0) noexcept;

bool save_survival_state(const std::filesystem::path& path,
                         const SurvivalState& state,
                         Point player_pos,
                         double yaw,
                         double pitch,
                         bool has_saved_pose = true);

bool load_survival_state(const std::filesystem::path& path,
                         SurvivalState& out_state,
                         Point* out_pos = nullptr,
                         double* out_yaw = nullptr,
                         double* out_pitch = nullptr,
                         bool* out_has_pose = nullptr);

// Copy the old local survival pose only when no host profile exists.
// False means migration could not be written or checked.
bool migrate_local_survival_position(const std::filesystem::path& world);

} // namespace voxgie
