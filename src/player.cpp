#include "voxgie/player.hpp"
#include <algorithm>
#include <cmath>
namespace voxgie {
namespace {
constexpr double radius = 3.0, height = 18.0, epsilon = 0.0001;
constexpr double max_horiz_feet = double(player_coordinate_barrier) - radius - 0.01;
constexpr double min_horiz_feet = -double(player_coordinate_barrier) + radius + 0.01;
constexpr double max_vert_feet  = double(player_vertical_barrier) - height - 0.01;
constexpr double min_vert_feet  = -double(player_vertical_barrier) + 0.01;

void clamp_feet_to_barrier(Point& feet, double* vy = nullptr, double* vx = nullptr, double* vz = nullptr) noexcept {
    if (!std::isfinite(feet.x)) { feet.x = 0.0; if (vx) *vx = 0.0; }
    if (!std::isfinite(feet.y)) { feet.y = 0.0; if (vy) *vy = 0.0; }
    if (!std::isfinite(feet.z)) { feet.z = 0.0; if (vz) *vz = 0.0; }
    if (feet.x > max_horiz_feet) { feet.x = max_horiz_feet; if (vx && *vx > 0.0) *vx = 0.0; }
    if (feet.x < min_horiz_feet) { feet.x = min_horiz_feet; if (vx && *vx < 0.0) *vx = 0.0; }
    if (feet.z > max_horiz_feet) { feet.z = max_horiz_feet; if (vz && *vz > 0.0) *vz = 0.0; }
    if (feet.z < min_horiz_feet) { feet.z = min_horiz_feet; if (vz && *vz < 0.0) *vz = 0.0; }
    if (feet.y > max_vert_feet) { feet.y = max_vert_feet; if (vy && *vy > 0.0) *vy = 0.0; }
    if (feet.y < min_vert_feet) { feet.y = min_vert_feet; if (vy && *vy < 0.0) *vy = 0.0; }
}

double sample_player_submergence(Point feet, const WaterQuery& water_at) {
    if (!water_at) return 0.0;
    const std::int64_t cx = static_cast<std::int64_t>(std::floor(feet.x));
    const std::int64_t cz = static_cast<std::int64_t>(std::floor(feet.z));
    int submerged_samples = 0;
    constexpr int kSamples = 6;
    for (int i = 0; i < kSamples; ++i) {
        const double sy = feet.y + 1.0 + double(i) * 3.0; // heights +1, +4, +7, +10, +13, +16
        const Vec3 cell{cx, static_cast<std::int64_t>(std::floor(sy)), cz};
        if (valid_voxel_position(cell) && water_at(cell)) {
            ++submerged_samples;
        }
    }
    return double(submerged_samples) / double(kSamples);
}
}

bool player_collides(Point p, const SolidQuery& solid) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return true;
    const double eps = std::max(epsilon, std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}) * 1e-15);
    if (p.x - radius + eps < -double(player_coordinate_barrier) ||
        p.x + radius - eps >= double(player_coordinate_barrier) ||
        p.z - radius + eps < -double(player_coordinate_barrier) ||
        p.z + radius - eps >= double(player_coordinate_barrier) ||
        p.y + eps < -double(player_vertical_barrier) ||
        p.y + height - eps >= double(player_vertical_barrier)) {
        return true;
    }
    auto minx = static_cast<std::int64_t>(std::floor(p.x - radius + eps));
    auto maxx = static_cast<std::int64_t>(std::floor(p.x + radius - eps));
    auto miny = static_cast<std::int64_t>(std::floor(p.y + eps));
    auto maxy = static_cast<std::int64_t>(std::floor(p.y + height - eps));
    auto minz = static_cast<std::int64_t>(std::floor(p.z - radius + eps));
    auto maxz = static_cast<std::int64_t>(std::floor(p.z + radius - eps));
    for (auto y=miny; y<=maxy; ++y) for (auto z=minz; z<=maxz; ++z) for (auto x=minx; x<=maxx; ++x)
        if (solid({x,y,z})) return true;
    return false;
}

bool player_jump(Player& p, const SolidQuery& solid) {
    if (p.flying || p.velocity_y > 0) return false;
    Point below=p.feet; below.y-=0.02;
    if (!player_collides(below,solid)) return false;
    p.velocity_y=40.0; // 4 m/s; approximately 0.8 m maximum height under gravity
    return true;
}

void move_player(Player& p, double dx, double dz, double vertical, double dt, const SolidQuery& solid) {
    if (!std::isfinite(dx)) dx = 0.0;
    if (!std::isfinite(dz)) dz = 0.0;
    if (!std::isfinite(vertical)) vertical = 0.0;
    if (!std::isfinite(dt)) dt = 0.0;
    if (!std::isfinite(p.step_smooth_y)) p.step_smooth_y = 0.0;
    clamp_feet_to_barrier(p.feet, &p.velocity_y);
    dt = std::clamp(dt, 0.0, 0.05);
    p.step_smooth_y *= std::exp(-22.0 * dt);
    if (std::abs(p.step_smooth_y) < 1e-4) p.step_smooth_y = 0.0;
    const double y_before_move = p.feet.y;
    bool did_auto_step = false;
    auto horizontal = [&](double x, double z) {
        // Small steps prevent tunnelling and permit walking up one 10 cm voxel.
        int steps = std::max(1, static_cast<int>(std::ceil(std::max(std::abs(x),std::abs(z)) / 0.4)));
        for (int i=0; i<steps; ++i) {
            Point next=p.feet; next.x+=x/steps; next.z+=z/steps;
            if (!player_collides(next, solid)) { p.feet=next; continue; }
            Point below=p.feet; below.y-=0.08;
            if (!p.flying && player_collides(below,solid)) {
                // Ceiling and intermediate positions are checked, not just the endpoint.
                Point up=p.feet; bool clear=true;
                for (int j=0; j<4; ++j) { up.y+=0.26; if (player_collides(up,solid)) { clear=false; break; } }
                up.x=next.x; up.z=next.z;
                if (clear && !player_collides(up,solid)) { p.feet=up; did_auto_step=true; continue; }
            }
        }
    };
    horizontal(dx,0); horizontal(0,dz);
    if (p.flying) p.velocity_y = vertical * 55.0;
    else p.velocity_y = std::max(p.velocity_y - 98.0*dt, -100.0);
    double dy=p.velocity_y*dt;
    int steps=std::max(1,static_cast<int>(std::ceil(std::abs(dy)/0.4)));
    for (int i=0; i<steps; ++i) {
        Point next=p.feet; next.y+=dy/steps;
        if (player_collides(next,solid)) {
            // Resolve to the contact surface, rather than leaving up to 0.4 voxels of air.
            double low=0, high=1;
            for (int j=0;j<16;++j) {
                double mid=(low+high)*0.5; Point probe=p.feet; probe.y+=dy/steps*mid;
                if (player_collides(probe,solid)) high=mid; else low=mid;
            }
            p.feet.y+=dy/steps*low; p.velocity_y=0; break;
        }
        p.feet=next;
    }
    clamp_feet_to_barrier(p.feet, &p.velocity_y);
    if (did_auto_step && !p.flying && p.feet.y > y_before_move + 0.01) {
        p.step_smooth_y = std::clamp(p.step_smooth_y - (p.feet.y - y_before_move), -3.2, 0.8);
    }
}

void step_player_movement(Player& p, const PlayerMoveInput& input, double dt,
                          const SolidQuery& solid, const WaterQuery& water_at) {
    if (!std::isfinite(dt) || dt <= 0.0) return;
    if (!std::isfinite(p.velocity_x)) p.velocity_x = 0.0;
    if (!std::isfinite(p.velocity_y)) p.velocity_y = 0.0;
    if (!std::isfinite(p.velocity_z)) p.velocity_z = 0.0;
    if (!std::isfinite(p.step_smooth_y)) p.step_smooth_y = 0.0;
    clamp_feet_to_barrier(p.feet, &p.velocity_y, &p.velocity_x, &p.velocity_z);
    dt = std::clamp(dt, 0.0, 0.05);

    double wx = std::isfinite(input.wish_dir_x) ? input.wish_dir_x : 0.0;
    double wz = std::isfinite(input.wish_dir_z) ? input.wish_dir_z : 0.0;
    const double wlen = std::hypot(wx, wz);
    if (wlen > 1.0001) { wx /= wlen; wz /= wlen; }
    const bool has_wish = (wlen > 0.01);

    const double submergence = p.flying ? 0.0 : sample_player_submergence(p.feet, water_at);
    const bool in_water = (!p.flying && submergence >= 0.16);
    Point probe_ground = p.feet;
    probe_ground.y -= 0.04;
    const bool on_ground = (!p.flying && p.velocity_y <= 0.05 && player_collides(probe_ground, solid));

    p.swimming = in_water && (!on_ground || submergence >= 0.45);
    p.sneaking = (!p.flying && !p.swimming && input.sneak_held);
    p.sprinting = has_wish && input.sprint_held && !p.sneaking;

    // Smooth camera eye-height transition (16.2 standing -> 13.6 sneaking -> 12.8 streamlined swimming)
    const double target_eye = p.sneaking ? 13.6 : (p.swimming ? 12.8 : 16.2);
    const double eye_blend = 1.0 - std::exp(-16.0 * dt);
    p.eye_offset_y += (target_eye - p.eye_offset_y) * eye_blend;

    // Slew-limited exponential step-up damper: glides camera up voxel slopes like a true smooth ramp!
    if (p.flying || p.velocity_y > 8.0 || (!on_ground && !in_water && p.velocity_y < -14.0)) {
        p.step_smooth_y *= std::exp(-45.0 * dt);
    } else if (std::abs(p.step_smooth_y) > 1e-4) {
        const double hspd = std::hypot(p.velocity_x, p.velocity_z);
        const double exp_step = std::abs(p.step_smooth_y) * (1.0 - std::exp(-13.0 * dt));
        const double max_slew = (9.5 + 0.24 * hspd) * dt;
        const double catchup = std::min(exp_step, max_slew);
        if (p.step_smooth_y < 0.0) p.step_smooth_y = std::min(0.0, p.step_smooth_y + catchup);
        else                       p.step_smooth_y = std::max(0.0, p.step_smooth_y - catchup);
    }
    if (std::abs(p.step_smooth_y) < 1e-4) p.step_smooth_y = 0.0;

    // 1. Horizontal acceleration & natural friction / inertia
    double max_speed = 38.0;
    double accel = 320.0;
    double drag = 13.5;

    if (p.flying) {
        max_speed = p.sprinting ? 150.0 : 72.0;
        accel = 420.0;
        drag = 8.5;
    } else if (in_water) {
        max_speed = p.sprinting ? 46.0 : 27.0;
        accel = 165.0;
        drag = 6.2;
    } else if (p.sneaking) {
        max_speed = 14.5;
        accel = 260.0;
        drag = 16.0;
    } else if (p.sprinting) {
        max_speed = 64.0;
        accel = on_ground ? 360.0 : 95.0;
        drag = on_ground ? 12.0 : 1.6;
    } else if (!on_ground) {
        accel = 85.0;
        drag = 1.6;
    }

    const double target_vx = wx * max_speed;
    const double target_vz = wz * max_speed;
    if (has_wish) {
        const double dvx = target_vx - p.velocity_x;
        const double dvz = target_vz - p.velocity_z;
        const double dv_len = std::hypot(dvx, dvz);
        const double max_dv = accel * dt;
        if (dv_len <= max_dv || dv_len < 1e-6) {
            p.velocity_x = target_vx;
            p.velocity_z = target_vz;
        } else {
            p.velocity_x += (dvx / dv_len) * max_dv;
            p.velocity_z += (dvz / dv_len) * max_dv;
        }
    } else {
        const double decay = std::exp(-drag * dt);
        p.velocity_x *= decay;
        p.velocity_z *= decay;
        if (std::hypot(p.velocity_x, p.velocity_z) < 0.15) {
            p.velocity_x = 0.0;
            p.velocity_z = 0.0;
        }
    }

    // 2. Vertical velocity: free-fall acceleration, jump, buoyant swimming, or flight
    if (p.flying) {
        const double vert_in = double(input.jump_held) - double(input.sneak_held);
        const double target_vy = vert_in * (p.sprinting ? 115.0 : 58.0);
        const double dvy = target_vy - p.velocity_y;
        const double max_dvy = 420.0 * dt;
        if (std::abs(dvy) <= max_dvy) p.velocity_y = target_vy;
        else p.velocity_y += std::copysign(max_dvy, dvy);
    } else if (in_water) {
        // Hydrodynamic drag + buoyant treading + swim ascend/dive + shoreline hop
        p.velocity_y *= std::exp(-5.4 * dt);
        if (input.jump_held || input.jump_pressed) {
            // Near surface + touching wall or shallow floor -> crisp hop onto shore!
            if (submergence <= 0.52 && (on_ground || p.velocity_y > 8.0)) {
                p.velocity_y = std::max(p.velocity_y + 165.0 * dt, 34.0);
                p.velocity_y = std::min(p.velocity_y, 41.0);
            } else {
                p.velocity_y = std::min(p.velocity_y + 145.0 * dt, p.sprinting ? 38.0 : 30.0);
            }
        } else if (input.sneak_held) {
            p.velocity_y = std::max(p.velocity_y - 135.0 * dt, -34.0);
        } else {
            // Gentle sink when submerged, gentle float equilibrium at chest/neck water line
            const double buoy_target = (submergence > 0.72) ? 6.5 : -7.5;
            p.velocity_y += (buoy_target - p.velocity_y) * std::min(1.0, 4.0 * dt);
        }
    } else {
        if ((input.jump_pressed || (input.jump_held && on_ground)) && on_ground && p.velocity_y <= 0.05) {
            p.velocity_y = 41.5;
            if (p.sprinting) {
                p.velocity_x += wx * 7.5;
                p.velocity_z += wz * 7.5;
            }
        }
        // Realistic gravitational acceleration (9.8 m/s^2 = 98 vox/s^2) up to 26 m/s terminal velocity
        constexpr double gravity = 98.0;
        constexpr double terminal_vy = -260.0;
        p.velocity_y = std::max(p.velocity_y - gravity * dt, terminal_vy);
        // Subtle aerodynamic drag at very high fall speed
        if (p.velocity_y < -120.0) {
            p.velocity_y *= std::exp(-0.22 * dt);
        }
    }

    // 3. Sweep horizontal movement with 1-voxel step-up AND Minecraft-style Sneak Ledge Protection!
    const bool guard_ledge = (p.sneaking && on_ground);
    const double y_before_sweep = p.feet.y;
    bool did_auto_step = false;
    auto sweep_axis = [&](double delta, bool is_x) {
        if (std::abs(delta) < 1e-9) return;
        const int steps = std::max(1, static_cast<int>(std::ceil(std::abs(delta) / 0.35)));
        const double step_d = delta / steps;
        for (int i = 0; i < steps; ++i) {
            Point next = p.feet;
            if (is_x) next.x += step_d;
            else      next.z += step_d;

            if (guard_ledge) {
                // Prevent stepping off an edge when sneaking: require solid support within 0.65 voxels below feet!
                Point ledge_probe = next;
                ledge_probe.y -= 0.65;
                if (!player_collides(ledge_probe, solid)) {
                    if (is_x) p.velocity_x = 0.0;
                    else      p.velocity_z = 0.0;
                    break;
                }
            }

            if (!player_collides(next, solid)) {
                p.feet = next;
                continue;
            }

            // Try 1-voxel (10 cm) step-up when grounded or swimming out onto a bank
            Point below = p.feet;
            below.y -= 0.08;
            if (!p.flying && (player_collides(below, solid) || in_water)) {
                Point up = p.feet;
                bool clear = true;
                for (int j = 0; j < 4; ++j) {
                    up.y += 0.26;
                    if (player_collides(up, solid)) { clear = false; break; }
                }
                up.x = next.x;
                up.z = next.z;
                if (clear && !player_collides(up, solid)) {
                    // Settle cleanly onto the stepped surface so repeated steps never accumulate air gap!
                    double low_y = p.feet.y, high_y = up.y;
                    for (int k = 0; k < 12; ++k) {
                        const double mid_y = 0.5 * (low_y + high_y);
                        Point probe{up.x, mid_y, up.z};
                        if (player_collides(probe, solid)) low_y = mid_y;
                        else high_y = mid_y;
                    }
                    up.y = high_y;
                    p.feet = up;
                    did_auto_step = true;
                    continue;
                }
            }

            // Blocked against wall: zero velocity along blocked axis
            if (is_x) p.velocity_x = 0.0;
            else      p.velocity_z = 0.0;
            break;
        }
    };

    sweep_axis(p.velocity_x * dt, true);
    sweep_axis(p.velocity_z * dt, false);

    // 4. Sweep vertical movement with exact binary-search surface contact
    const double dy = p.velocity_y * dt;
    if (std::abs(dy) > 1e-9) {
        const int vsteps = std::max(1, static_cast<int>(std::ceil(std::abs(dy) / 0.4)));
        const double step_dy = dy / vsteps;
        for (int i = 0; i < vsteps; ++i) {
            Point next = p.feet;
            next.y += step_dy;
            if (player_collides(next, solid)) {
                double low = 0.0, high = 1.0;
                for (int j = 0; j < 16; ++j) {
                    const double mid = (low + high) * 0.5;
                    Point probe = p.feet;
                    probe.y += step_dy * mid;
                    if (player_collides(probe, solid)) high = mid;
                    else low = mid;
                }
                p.feet.y += step_dy * low;
                // Landing while flying + sneaking softly exits flight mode!
                if (p.flying && step_dy < 0.0 && input.sneak_held) {
                    p.flying = false;
                }
                p.velocity_y = 0.0;
                break;
            }
            p.feet = next;
        }
    }
    clamp_feet_to_barrier(p.feet, &p.velocity_y, &p.velocity_x, &p.velocity_z);
    if (did_auto_step && !p.flying && p.feet.y > y_before_sweep + 0.01) {
        p.step_smooth_y = std::clamp(p.step_smooth_y - (p.feet.y - y_before_sweep), -3.5, 0.8);
    }
}
}
