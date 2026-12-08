#pragma once
#include "voxgie/world.hpp"
#include <functional>
namespace voxgie {
struct Point { double x{}, y{}, z{}; };
using SolidQuery = std::function<bool(Vec3)>;
using WaterQuery = std::function<bool(Vec3)>;
struct Player {
    // Feet position in voxel units; body is 0.6 m wide and 1.8 m tall.
    Point feet{8.0, 40.0, 8.0};
    double velocity_x = 0.0;
    double velocity_y = 0.0;
    double velocity_z = 0.0;
    double eye_offset_y = 16.2;
    double step_smooth_y = 0.0;
    bool flying = false;
    bool sneaking = false;
    bool sprinting = false;
    bool swimming = false;
};
struct PlayerMoveInput {
    double wish_dir_x = 0.0; // normalized world horizontal wish direction X
    double wish_dir_z = 0.0; // normalized world horizontal wish direction Z
    bool jump_pressed = false;   // edge-triggered jump press
    bool jump_held = false;      // held jump / ascend / swim up
    bool sneak_held = false;     // held sneak / crouch / descend / dive
    bool sprint_held = false;    // held sprint
};
bool player_collides(Point feet, const SolidQuery& solid);
// Edge-triggered jump; false in flight or without support under the feet.
bool player_jump(Player& player, const SolidQuery& solid);
void move_player(Player& player, double dx, double dz, double vertical, double dt, const SolidQuery& solid);
// Full dynamic movement with horizontal acceleration/inertia, free-fall terminal velocity,
// sprint, sneak with ledge-fall prevention & eye-height crouch, and buoyant water swimming.
void step_player_movement(Player& player, const PlayerMoveInput& input, double dt,
                          const SolidQuery& solid, const WaterQuery& water_at = {});
}
