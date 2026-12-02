#pragma once
#include "voxgie/world.hpp"
#include <functional>
namespace voxgie {
struct Point { double x{}, y{}, z{}; };
using SolidQuery = std::function<bool(Vec3)>;
struct Player {
    // Feet position in voxel units; body is 0.6 m wide and 1.8 m tall.
    Point feet{8.0, 40.0, 8.0};
    double velocity_y = 0;
    bool flying = false;
};
bool player_collides(Point feet, const SolidQuery& solid);
// Edge-triggered jump; false in flight or without support under the feet.
bool player_jump(Player& player, const SolidQuery& solid);
void move_player(Player& player, double dx, double dz, double vertical, double dt, const SolidQuery& solid);
}
