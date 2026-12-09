#pragma once
#include "voxgie/assets.hpp"
#include "voxgie/player.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <vector>

namespace voxgie {

// Standard 64x64 RGBA8 human skin atlas (packed 0xAABBGGRR, compatible with custom PNG skins):
//   Head base:      ( 0,  0) .. (31, 15), Head outer/hair: (32,  0) .. (63, 15)
//   Right Leg base: ( 0, 16) .. (15, 31), Right Leg outer: ( 0, 32) .. (15, 47)
//   Torso base:     (16, 16) .. (39, 31), Torso outer:     (16, 32) .. (39, 47)
//   Right Arm base: (40, 16) .. (55, 31), Right Arm outer: (40, 32) .. (55, 47)
//   Left Leg base:  (16, 48) .. (31, 63), Left Leg outer:  ( 0, 48) .. (15, 63)
//   Left Arm base:  (32, 48) .. (47, 63), Left Arm outer:  (48, 48) .. (63, 63)
struct PlayerSkin {
    static constexpr int size = 64;
    std::array<std::uint32_t, size * size> pixels{};
    std::uint64_t revision = 1;

    static constexpr std::uint32_t pack_rgba(int r, int g, int b, int a = 255) noexcept {
        return static_cast<std::uint32_t>(std::clamp(r, 0, 255)) |
               (static_cast<std::uint32_t>(std::clamp(g, 0, 255)) << 8) |
               (static_cast<std::uint32_t>(std::clamp(b, 0, 255)) << 16) |
               (static_cast<std::uint32_t>(std::clamp(a, 0, 255)) << 24);
    }

    void put(int x, int y, std::uint32_t c) noexcept {
        if (x >= 0 && x < size && y >= 0 && y < size) {
            pixels[static_cast<std::size_t>(y * size + x)] = c;
        }
    }

    std::uint32_t at(int x, int y) const noexcept {
        const int cx = std::clamp(x, 0, size - 1);
        const int cy = std::clamp(y, 0, size - 1);
        return pixels[static_cast<std::size_t>(cy * size + cx)];
    }

    void fill_rect(int x0, int y0, int w, int h, std::uint32_t c) noexcept {
        for (int y = y0; y < y0 + h; ++y) {
            for (int x = x0; x < x0 + w; ++x) put(x, y, c);
        }
    }

    // Default procedural human skin:
    //   - Natural warm skin tone, subtle facial contours, blue-grey (серо-голубые) eyes,
    //   - Layered medium ash-brown / dark-blonde (русые) hair,
    //   - Vibrant crimson-red crew-neck short-sleeve T-shirt,
    //   - Charcoal-black denim jeans with dark leather belt & steel buckle,
    //   - Dark rugged boots.
    static PlayerSkin default_human() noexcept {
        PlayerSkin s;
        s.pixels.fill(0u);
        auto hash_noise = [](int x, int y, int salt) noexcept -> int {
            std::uint32_t h = static_cast<std::uint32_t>(x) * 374761393u +
                              static_cast<std::uint32_t>(y) * 668265263u +
                              static_cast<std::uint32_t>(salt) * 1442695041u;
            h = (h ^ (h >> 13)) * 1274126177u;
            return static_cast<int>((h >> 24) & 7u) - 3; // [-3..+4]
        };

        // 1. Head base (0..31, 0..15): top(8,0,8,8), bottom(16,0,8,8), right(0,8,8,8), front(8,8,8,8), left(16,8,8,8), back(24,8,8,8)
        for (int y = 0; y < 16; ++y) {
            for (int x = 0; x < 32; ++x) {
                const int n = hash_noise(x, y, 11);
                s.put(x, y, pack_rgba(222 + n, 174 + n, 144 + n));
            }
        }
        // Subtle under-chin & neck shadow on head bottom (16..23, 0..7)
        for (int y = 0; y < 8; ++y)
            for (int x = 16; x < 24; ++x)
                s.put(x, y, pack_rgba(194, 146, 118));

        // Layered light-brown / dark-blonde (русые) hair on crown, back, and temples + outer 3D hair layer (32..63, 0..15)
        auto hair_col = [&](int x, int y, int lift) noexcept {
            const int strand = ((x * 3 + y) % 5 == 0) ? 14 : (((x + y * 2) % 4 == 0) ? -10 : 0);
            const int n = hash_noise(x, y, 29) + strand + lift;
            return pack_rgba(148 + n, 118 + (n * 4) / 5, 80 + (n * 3) / 5);
        };
        // Crown top (8..15, 0..7)
        for (int y = 0; y < 8; ++y)
            for (int x = 8; x < 16; ++x)
                s.put(x, y, hair_col(x, y, 8));
        // Back of head (24..31, 8..14)
        for (int y = 8; y < 15; ++y)
            for (int x = 24; x < 32; ++x)
                s.put(x, y, hair_col(x, y, -4));
        // Left & right sides/temples (0..7 and 16..23, rows 8..12 + sideburns)
        for (int y = 8; y < 13; ++y) {
            for (int x = 0; x < 8; ++x) if (y < 10 || x < 5) s.put(x, y, hair_col(x, y, 0));
            for (int x = 16; x < 24; ++x) if (y < 10 || x >= 19) s.put(x, y, hair_col(x, y, 0));
        }
        // Forehead fringe on front face (8..15, 8..9)
        for (int x = 8; x < 16; ++x) {
            s.put(x, 8, hair_col(x, 8, 6));
            s.put(x, 9, hair_col(x, 9, 3));
        }
        // Subtle natural forehead skin opening at hair part (x = 12..13, y = 9)
        s.put(12, 9, pack_rgba(220, 172, 142));
        // Eyebrows (русые) at y = 10..11 on front face: place eyebrows at y = 11, eyes at y = 12!
        s.put(9, 11, pack_rgba(122, 94, 62));
        s.put(10, 11, pack_rgba(128, 100, 66));
        s.put(13, 11, pack_rgba(128, 100, 66));
        s.put(14, 11, pack_rgba(122, 94, 62));
        // Crisp expressive blue-grey eyes at y = 12 (balanced mid-head eye line!)
        s.put(9, 12, pack_rgba(244, 247, 250));
        s.put(10, 12, pack_rgba(56, 106, 150));
        s.put(13, 12, pack_rgba(56, 106, 150));
        s.put(14, 12, pack_rgba(244, 247, 250));
        // Subtle nose shading (11..12, 13) & natural calm mouth line (10..13, 14)
        s.put(11, 13, pack_rgba(204, 154, 126));
        s.put(12, 13, pack_rgba(204, 154, 126));
        s.put(10, 14, pack_rgba(204, 148, 124));
        s.put(11, 14, pack_rgba(192, 132, 112));
        s.put(12, 14, pack_rgba(192, 132, 112));
        s.put(13, 14, pack_rgba(204, 148, 124));

        // Outer 3D hair volume overlay (32..63, 0..15) — fill all hair faces cleanly (zero black pixels!)
        for (int y = 0; y < 16; ++y) {
            for (int x = 32; x < 64; ++x) {
                const int lift = (y < 8) ? 8 : ((x >= 56) ? -3 : 3);
                s.put(x, y, hair_col(x, y, lift));
            }
        }

        // 2. Torso (16..39, 16..31): vibrant crimson-red T-shirt + belt at bottom row
        for (int y = 16; y < 32; ++y) {
            for (int x = 16; x < 40; ++x) {
                const int n = hash_noise(x, y, 47);
                if (y == 31) {
                    // Dark leather belt + silver center buckle on front (x = 23..24)
                    if (x == 23 || x == 24) s.put(x, y, pack_rgba(188, 194, 202));
                    else s.put(x, y, pack_rgba(34 + n / 2, 28 + n / 2, 26 + n / 2));
                } else {
                    s.put(x, y, pack_rgba(234 + n * 2, 42 + n, 38 + n));
                }
            }
        }
        // Crew-neck collar opening & dark-red collar rib on front top (x = 22..25, y = 20..21)
        s.put(23, 20, pack_rgba(216, 168, 138));
        s.put(24, 20, pack_rgba(216, 168, 138));
        s.put(22, 20, pack_rgba(196, 28, 26));
        s.put(25, 20, pack_rgba(196, 28, 26));
        s.put(23, 21, pack_rgba(196, 28, 26));
        s.put(24, 21, pack_rgba(196, 28, 26));

        // 3. Arms: Right Arm (40..55, 16..31) & Left Arm (32..47, 48..63)
        //    Short red T-shirt sleeves on upper arm + bare warm forearms & hands!
        auto paint_arm = [&](int ox, int oy) {
            // Top shoulder cap (ox+4..ox+7, oy..oy+3) -> red sleeve
            for (int y = oy; y < oy + 4; ++y)
                for (int x = ox + 4; x < ox + 8; ++x)
                    s.put(x, y, pack_rgba(234, 42, 38));
            // Bottom hand palm/knuckles (ox+8..ox+11, oy..oy+3) -> warm skin
            for (int y = oy; y < oy + 4; ++y)
                for (int x = ox + 8; x < ox + 12; ++x)
                    s.put(x, y, pack_rgba(210, 160, 132));
            // 4 vertical faces (oy+4..oy+15, ox..ox+15)
            for (int y = oy + 4; y < oy + 16; ++y) {
                const int row = y - (oy + 4);
                for (int x = ox; x < ox + 16; ++x) {
                    const int n = hash_noise(x, y, 73);
                    if (row < 4) {
                        const bool cuff = (row == 3);
                        s.put(x, y, cuff ? pack_rgba(202, 30, 28) : pack_rgba(234 + n * 2, 42 + n, 38 + n));
                    } else if (row >= 10) {
                        s.put(x, y, pack_rgba(216 + n, 166 + n, 138 + n));
                    } else {
                        s.put(x, y, pack_rgba(222 + n, 174 + n, 144 + n));
                    }
                }
            }
        };
        paint_arm(40, 16);
        paint_arm(32, 48);

        // 4. Legs: Right Leg (0..15, 16..31) & Left Leg (16..31, 48..63)
        //    Charcoal-black denim jeans + dark rugged boots at ankle/sole!
        auto paint_leg = [&](int ox, int oy) {
            // Hip top (ox+4..ox+7, oy..oy+3) -> black denim
            for (int y = oy; y < oy + 4; ++y)
                for (int x = ox + 4; x < ox + 8; ++x)
                    s.put(x, y, pack_rgba(28, 31, 36));
            // Boot sole bottom (ox+8..ox+11, oy..oy+3) -> dark rubber
            for (int y = oy; y < oy + 4; ++y)
                for (int x = ox + 8; x < ox + 12; ++x)
                    s.put(x, y, pack_rgba(16, 16, 18));
            // 4 vertical faces (oy+4..oy+15, ox..ox+15)
            for (int y = oy + 4; y < oy + 16; ++y) {
                const int row = y - (oy + 4);
                for (int x = ox; x < ox + 16; ++x) {
                    const int n = hash_noise(x, y, 97);
                    if (row >= 10) {
                        // Rugged dark boot + sole
                        const int base = (row == 11) ? 16 : 24;
                        s.put(x, y, pack_rgba(base + n / 2, base + n / 2, base + 2 + n / 2));
                    } else {
                        // Black denim jeans with subtle vertical seam
                        const bool seam = ((x - ox) % 4 == 0);
                        const int base = seam ? 22 : 30;
                        s.put(x, y, pack_rgba(base + n, base + 3 + n, base + 8 + n));
                    }
                }
            }
        };
        paint_leg(0, 16);
        paint_leg(16, 48);
        return s;
    }

    // Load a custom 64x64 (or 64x32 legacy, or scaled NxM) RGBA PNG skin file.
    bool load_png(const std::filesystem::path& path) noexcept {
        RgbaImage img;
        if (!load_png_rgba(path, img) || img.width < 8 || img.height < 8 ||
            img.pixels.size() < static_cast<std::size_t>(img.width) * img.height * 4u) {
            return false;
        }
        pixels.fill(0u);
        auto sample_img = [&](std::uint32_t sx, std::uint32_t sy) noexcept -> std::uint32_t {
            const std::size_t off = (static_cast<std::size_t>(sy) * img.width + sx) * 4u;
            return pack_rgba(img.pixels[off + 0], img.pixels[off + 1], img.pixels[off + 2], img.pixels[off + 3]);
        };
        if (img.width == 64 && img.height == 32) {
            for (int y = 0; y < 32; ++y)
                for (int x = 0; x < 64; ++x)
                    put(x, y, sample_img(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y)));
            // Mirror Right Leg (0..15, 16..31) -> Left Leg (16..31, 48..63) & Right Arm (40..55, 16..31) -> Left Arm (32..47, 48..63)
            for (int dy = 0; dy < 16; ++dy) {
                for (int dx = 0; dx < 16; ++dx) {
                    put(16 + dx, 48 + dy, at(dx, 16 + dy));
                    put(32 + dx, 48 + dy, at(40 + dx, 16 + dy));
                }
            }
        } else {
            for (int y = 0; y < size; ++y) {
                const std::uint32_t sy = std::min(img.height - 1u, static_cast<std::uint32_t>((y * img.height) / size));
                for (int x = 0; x < size; ++x) {
                    const std::uint32_t sx = std::min(img.width - 1u, static_cast<std::uint32_t>((x * img.width) / size));
                    put(x, y, sample_img(sx, sy));
                }
            }
        }
        ++revision;
        return true;
    }
};

enum AvatarAnimFlags : std::uint32_t {
    avatar_flag_grounded  = 1u << 0,
    avatar_flag_sprinting = 1u << 1,
    avatar_flag_swing     = 1u << 2,
    avatar_flag_crouching = 1u << 3,
    avatar_flag_oriented  = 1u << 4,
    avatar_flag_swimming  = 1u << 5,
};

struct AvatarPose {
    std::uint64_t id = 0;
    Point position{};
    double body_yaw = 0.0;
    double head_yaw_rel = 0.0;
    double head_pitch = 0.0;
    double right_arm_pitch = 0.0;
    double right_arm_roll = 0.0;
    double left_arm_pitch = 0.0;
    double left_arm_roll = 0.0;
    double right_leg_pitch = 0.0;
    double left_leg_pitch = 0.0;
    double crouch_amount = 0.0;
    double swim_amount = 0.0;
    double swim_body_pitch = 0.0;
    bool swimming = false;
    bool oriented = false;

    static AvatarPose from_point(Point p, std::uint64_t pid = 0) noexcept {
        AvatarPose pose{};
        pose.id = pid;
        pose.position = p;
        pose.oriented = false;
        return pose;
    }

    bool operator==(const AvatarPose& o) const noexcept {
        return id == o.id &&
               position.x == o.position.x && position.y == o.position.y && position.z == o.position.z &&
               body_yaw == o.body_yaw && head_yaw_rel == o.head_yaw_rel && head_pitch == o.head_pitch &&
               right_arm_pitch == o.right_arm_pitch && right_arm_roll == o.right_arm_roll &&
               left_arm_pitch == o.left_arm_pitch && left_arm_roll == o.left_arm_roll &&
               right_leg_pitch == o.right_leg_pitch && left_leg_pitch == o.left_leg_pitch &&
               crouch_amount == o.crouch_amount && swim_amount == o.swim_amount &&
               swim_body_pitch == o.swim_body_pitch && swimming == o.swimming &&
               oriented == o.oriented;
    }
};

inline double wrap_angle_rad(double a) noexcept {
    constexpr double pi = 3.14159265358979323846;
    constexpr double two_pi = 6.28318530717958647692;
    a = std::fmod(a + pi, two_pi);
    if (a < 0.0) a += two_pi;
    return a - pi;
}

// Unified biomechanical gait cadence (radians of walk_phase per second):
//   - sneak (~14.5 vox/s): ~3.44 rad/s -> 0.91 s per step (~66 steps/min)
//   - walk  (~38.0 vox/s): ~5.70 rad/s -> 0.55 s per step (~109 steps/min)
//   - sprint(~64.0 vox/s): ~8.19 rad/s -> 0.38 s per step (~157 steps/min)
inline double avatar_walk_cadence(double horiz_speed, bool swimming = false) noexcept {
    if (swimming) {
        return std::clamp(3.6 + horiz_speed * 0.11, 3.8, 7.6);
    }
    return std::clamp(2.05 + horiz_speed * 0.096, 2.6, 8.6);
}

// Detects exact foot-strike instants on a [0, 2*pi) walk_phase cycle:
//   returns +1 when right boot lands (walk_phase crosses pi/2: cos goes + -> -),
//   returns -1 when left boot lands  (walk_phase crosses 3*pi/2: cos goes - -> +),
//   returns  0 otherwise (never false-triggers on 2*pi -> 0 wrap or idle phase relaxation).
inline int detect_avatar_footstrike(double prev_cos, double cur_cos, double cur_sin) noexcept {
    if (prev_cos >= 0.0 && cur_cos < 0.0 && cur_sin > 0.35) return +1;
    if (prev_cos <= 0.0 && cur_cos > 0.0 && cur_sin < -0.35) return -1;
    return 0;
}

inline AvatarPose evaluate_avatar_kinematics(std::uint64_t id, Point pos, double yaw, double pitch,
                                             double horiz_speed, double vy, bool grounded,
                                             double walk_phase, double swing_progress,
                                             double& io_body_yaw, double dt, bool oriented = true,
                                             bool crouching = false, bool swimming = false,
                                             double swim_blend_override = -1.0) noexcept {
    AvatarPose pose{};
    pose.id = id;
    pose.position = pos;
    pose.oriented = oriented;
    const double swim_amt = (swim_blend_override >= 0.0)
        ? std::clamp(swim_blend_override, 0.0, 1.0)
        : (swimming ? 1.0 : 0.0);
    pose.crouch_amount = (crouching ? 1.0 : 0.0) * (1.0 - swim_amt);
    pose.swim_amount = swim_amt;
    pose.swimming = swimming || (swim_amt > 0.05);
    if (!oriented) return pose;

    // Smooth torso follow: aligns quickly while moving/swimming, allows +/-42 deg head look when standing still
    double diff = wrap_angle_rad(yaw - io_body_yaw);
    constexpr double max_head_twist = 0.75; // ~43 deg
    if (horiz_speed > 1.5 || swim_amt > 0.25) {
        const double align_speed = (swim_amt > 0.25) ? 9.5 : 12.0;
        const double rate = std::clamp(dt * align_speed, 0.0, 1.0);
        io_body_yaw = wrap_angle_rad(io_body_yaw + diff * rate);
        diff = wrap_angle_rad(yaw - io_body_yaw);
    }
    if (diff > max_head_twist) {
        io_body_yaw = wrap_angle_rad(yaw - max_head_twist);
        diff = max_head_twist;
    } else if (diff < -max_head_twist) {
        io_body_yaw = wrap_angle_rad(yaw + max_head_twist);
        diff = -max_head_twist;
    }
    if (std::abs(diff) > 0.58 && horiz_speed <= 1.5) {
        const double catchup = std::clamp(dt * 5.0, 0.0, 1.0);
        io_body_yaw = wrap_angle_rad(io_body_yaw + diff * catchup);
        diff = wrap_angle_rad(yaw - io_body_yaw);
    }

    pose.body_yaw = io_body_yaw;
    pose.head_yaw_rel = std::clamp(diff, -0.85, 0.85);
    pose.head_pitch = std::clamp(pitch, -1.25, 1.25);

    const double speed_norm = std::clamp(horiz_speed / 44.0, 0.0, 1.35);
    const double s = std::sin(walk_phase);
    const double c = std::cos(walk_phase);

    double dry_r_leg = 0.0, dry_l_leg = 0.0;
    double dry_r_arm_p = 0.0, dry_l_arm_p = 0.0;
    double dry_r_arm_r = 0.0, dry_l_arm_r = 0.0;
    if (grounded) {
        const double crouch_scale = crouching ? 0.68 : 1.0;
        const double leg_amp = 0.72 * std::min(speed_norm, 1.15) * crouch_scale;
        const double arm_amp = 0.62 * std::min(speed_norm, 1.15) * crouch_scale;
        dry_r_leg   =  s * leg_amp + (crouching ? -0.18 : 0.0);
        dry_l_leg   = -s * leg_amp + (crouching ? -0.18 : 0.0);
        dry_r_arm_p = -s * arm_amp + (crouching ?  0.34 : 0.0);
        dry_l_arm_p =  s * arm_amp + (crouching ?  0.34 : 0.0);
        dry_r_arm_r =  0.04 + (crouching ? 0.06 : 0.0);
        dry_l_arm_r = -0.04 - (crouching ? 0.06 : 0.0);
    } else {
        const double air_k = std::clamp(std::abs(vy) / 60.0, 0.25, 1.0);
        dry_r_leg   =  0.26 * air_k + 0.14 * s * std::min(speed_norm, 1.0);
        dry_l_leg   = -0.22 * air_k - 0.14 * s * std::min(speed_norm, 1.0);
        dry_r_arm_p =  0.28 * air_k;
        dry_l_arm_p =  0.28 * air_k;
        dry_r_arm_r =  0.16 * air_k;
        dry_l_arm_r = -0.16 * air_k;
    }

    if (swim_amt > 1e-4) {
        // Full articulated swimmer kinematics:
        //   - Water treading at rest (~32 deg lean, gentle sculling arms & scissor kick)
        //   - Smooth breaststroke glide & wide sweep at normal swim speed (~73 deg horizontal streamline)
        //   - Energetic alternating freestyle crawl + flutter kick when sprint-swimming!
        const double streamline = std::clamp(horiz_speed / 22.0 + std::abs(vy) / 65.0, 0.0, 1.0);
        const double dive_tilt = std::clamp(pose.head_pitch * 0.52 + vy / 95.0, -0.44, 0.44);
        const double undulate = -0.055 * c * streamline;
        const double wet_body_pitch = (-0.56 + (-0.72 + dive_tilt) * streamline + undulate);
        pose.swim_body_pitch = wet_body_pitch * swim_amt;

        const double freestyle = std::clamp((horiz_speed - 31.0) / 14.0, 0.0, 1.0);
        const double reach = 0.5 + 0.5 * s;
        const double sweep_out = std::max(0.0, -c);

        // Breaststroke symmetric reach-forward -> wide lateral catch -> pull-back
        const double bs_pitch = 0.88 + 1.72 * reach;
        const double bs_roll  = 0.12 + 0.60 * sweep_out;

        // Freestyle alternating overhead crawl
        const double fs_r_pitch = 1.62 + 1.12 * s;
        const double fs_l_pitch = 1.62 - 1.12 * s;
        const double fs_r_roll  =  0.22 + 0.36 * std::max(0.0, -c);
        const double fs_l_roll  = -0.22 - 0.36 * std::max(0.0,  c);

        const double stroke_r_p = bs_pitch * (1.0 - freestyle) + fs_r_pitch * freestyle;
        const double stroke_l_p = bs_pitch * (1.0 - freestyle) + fs_l_pitch * freestyle;
        const double stroke_r_r =  bs_roll * (1.0 - freestyle) + fs_r_roll  * freestyle;
        const double stroke_l_r = -bs_roll * (1.0 - freestyle) + fs_l_roll  * freestyle;

        // Upright-angled water-treading scull when stationary in water
        const double tread_r_p = 1.24 + 0.34 * s;
        const double tread_l_p = 1.24 - 0.34 * s;
        const double tread_r_r =  0.38 + 0.22 * c;
        const double tread_l_r = -0.38 - 0.22 * c;

        const double wet_r_arm_p = tread_r_p + (stroke_r_p - tread_r_p) * streamline;
        const double wet_l_arm_p = tread_l_p + (stroke_l_p - tread_l_p) * streamline;
        const double wet_r_arm_r = tread_r_r + (stroke_r_r - tread_r_r) * streamline;
        const double wet_l_arm_r = tread_l_r + (stroke_l_r - tread_l_r) * streamline;

        const double kick_phase = walk_phase * (1.0 + freestyle);
        const double kick_s = std::sin(kick_phase);
        const double kick_amp = 0.28 + 0.34 * streamline;
        const double wet_r_leg =  kick_s * kick_amp - 0.08;
        const double wet_l_leg = -kick_s * kick_amp - 0.08;

        pose.right_leg_pitch = dry_r_leg   * (1.0 - swim_amt) + wet_r_leg   * swim_amt;
        pose.left_leg_pitch  = dry_l_leg   * (1.0 - swim_amt) + wet_l_leg   * swim_amt;
        pose.right_arm_pitch = dry_r_arm_p * (1.0 - swim_amt) + wet_r_arm_p * swim_amt;
        pose.left_arm_pitch  = dry_l_arm_p * (1.0 - swim_amt) + wet_l_arm_p * swim_amt;
        pose.right_arm_roll  = dry_r_arm_r * (1.0 - swim_amt) + wet_r_arm_r * swim_amt;
        pose.left_arm_roll   = dry_l_arm_r * (1.0 - swim_amt) + wet_l_arm_r * swim_amt;
    } else {
        pose.right_leg_pitch = dry_r_leg;
        pose.left_leg_pitch  = dry_l_leg;
        pose.right_arm_pitch = dry_r_arm_p;
        pose.left_arm_pitch  = dry_l_arm_p;
        pose.right_arm_roll  = dry_r_arm_r;
        pose.left_arm_roll   = dry_l_arm_r;
    }

    // Break / place / attack right-arm swing arc
    if (swing_progress > 0.0 && swing_progress < 1.0) {
        constexpr double pi = 3.14159265358979323846;
        const double arc = std::sin(std::pow(swing_progress, 0.72) * pi);
        const double swing_target = (1.35 + 0.30 * pose.head_pitch) + 0.85 * swim_amt;
        pose.right_arm_pitch = pose.right_arm_pitch * (1.0 - arc) + swing_target * arc;
        pose.right_arm_roll -= 0.28 * arc;
    }
    return pose;
}

struct PlayerModelQuad {
    float p[4][3]{};
    float nx = 0.0f, ny = 0.0f, nz = 0.0f;
    float r = 1.0f, g = 1.0f, b = 1.0f;
    std::uint8_t anim_group = 0;
};

// Anatomical 2.5 cm micro-voxel human figure (24 x 72 x 24 micro-voxels = 0.60 m x 1.80 m x 0.60 m):
//   - Pre-baked 3D occupancy/color grid for O(1) DDA software ray-intersection,
//   - Greedy-merged surface quads with built-in directional + anatomical crevice AO for OpenGL & Vulkan.
struct PlayerVoxelModel {
    static constexpr int nx = 24;
    static constexpr int ny = 72;
    static constexpr int nz = 24;
    static constexpr std::size_t volume = static_cast<std::size_t>(nx * ny * nz);
    static constexpr double micro_step = 0.25; // 0.25 voxels = 2.5 cm

    enum class Part : std::uint8_t {
        None = 0,
        Head,
        HairOuter,
        Neck,
        Torso,
        RightArm,
        LeftArm,
        RightLeg,
        LeftLeg
    };

    std::uint64_t skin_revision = 0;
    std::vector<Part> parts;
    // Per-cell base RGBA (0xFFBBGGRR, 0 = empty) for fast ray-cast hit testing, plus per-face sampled colors
    std::vector<std::uint32_t> cells;
    std::vector<std::array<std::uint32_t, 6>> face_colors;
    std::vector<PlayerModelQuad> quads;

    static constexpr std::size_t cell_index(int ix, int iy, int iz) noexcept {
        return static_cast<std::size_t>((iy * nz + iz) * nx + ix);
    }

    static std::uint32_t blend_over(std::uint32_t base, std::uint32_t over) noexcept {
        const std::uint32_t oa = (over >> 24) & 0xFFu;
        if (oa == 0u) return base;
        if (oa >= 250u) return over | 0xFF000000u;
        const std::uint32_t inv = 255u - oa;
        const std::uint32_t r = (((over & 0xFFu) * oa + (base & 0xFFu) * inv) / 255u);
        const std::uint32_t g = ((((over >> 8) & 0xFFu) * oa + ((base >> 8) & 0xFFu) * inv) / 255u);
        const std::uint32_t b = ((((over >> 16) & 0xFFu) * oa + ((base >> 16) & 0xFFu) * inv) / 255u);
        return r | (g << 8) | (b << 16) | 0xFF000000u;
    }

    // Sample standard 64x64 box UV for a given anatomical part and face dir:
    //   dir: 0=-X, 1=+X, 2=-Y, 3=+Y, 4=-Z (front), 5=+Z (back)
    static std::uint32_t sample_part_skin(const PlayerSkin& skin, Part part, int dir,
                                          double fx, double fy, double fz) noexcept {
        fx = std::clamp(fx, 0.0, 0.999);
        fy = std::clamp(fy, 0.0, 0.999);
        fz = std::clamp(fz, 0.0, 0.999);

        auto sample_uv_box = [&](int bx, int by, int bw, int bh, int bd,
                                 int ox, int oy, bool use_outer) noexcept -> std::uint32_t {
            const int ix_w = std::clamp(static_cast<int>(fx * bw), 0, bw - 1);
            const int ix_w_inv = std::clamp(static_cast<int>((1.0 - fx) * bw), 0, bw - 1);
            const int iy_h_inv = std::clamp(static_cast<int>((1.0 - fy) * bh), 0, bh - 1);
            const int iz_d = std::clamp(static_cast<int>(fz * bd), 0, bd - 1);
            const int iz_d_inv = std::clamp(static_cast<int>((1.0 - fz) * bd), 0, bd - 1);
            int u = 0, v = 0;
            if (dir == 3) { // +Y top
                u = bd + ix_w;
                v = iz_d;
            } else if (dir == 2) { // -Y bottom
                u = bd + bw + ix_w;
                v = iz_d;
            } else if (dir == 4) { // -Z front
                u = bd + ix_w;
                v = bd + iy_h_inv;
            } else if (dir == 5) { // +Z back
                u = bd + bw + bd + ix_w_inv;
                v = bd + iy_h_inv;
            } else if (dir == 0) { // -X right side of character
                u = iz_d;
                v = bd + iy_h_inv;
            } else { // +X left side of character
                u = bd + bw + iz_d_inv;
                v = bd + iy_h_inv;
            }
            std::uint32_t base = skin.at(bx + u, by + v) | 0xFF000000u;
            if (use_outer) {
                const std::uint32_t ov = skin.at(ox + u, oy + v);
                base = blend_over(base, ov);
            }
            return base;
        };

        switch (part) {
            case Part::Head:
                return sample_uv_box(0, 0, 8, 8, 8, 32, 0, false);
            case Part::HairOuter: {
                // Blend outer hair layer over head base so custom transparent PNG hair overlays never turn black!
                return sample_uv_box(0, 0, 8, 8, 8, 32, 0, true);
            }
            case Part::Neck:
                return skin.at(20, 4) | 0xFF000000u;
            case Part::Torso:
                return sample_uv_box(16, 16, 8, 12, 4, 16, 32, true);
            case Part::RightArm:
                if (dir == 3 && fy < 0.72) return sample_uv_box(40, 16, 4, 12, 4, 40, 32, true) == 0u ? 0u : (skin.at(46, 26) | 0xFF000000u);
                return sample_uv_box(40, 16, 4, 12, 4, 40, 32, true);
            case Part::LeftArm:
                if (dir == 3 && fy < 0.72) return skin.at(38, 58) | 0xFF000000u;
                return sample_uv_box(32, 48, 4, 12, 4, 48, 48, true);
            case Part::RightLeg:
                return sample_uv_box(0, 16, 4, 12, 4, 0, 32, true);
            case Part::LeftLeg:
                return sample_uv_box(16, 48, 4, 12, 4, 0, 48, true);
            default:
                return 0u;
        }
    }

    static PlayerVoxelModel from_skin(const PlayerSkin& skin) {
        PlayerVoxelModel m;
        m.skin_revision = skin.revision;
        m.parts.assign(volume, Part::None);
        m.cells.assign(volume, 0u);
        m.face_colors.assign(volume, std::array<std::uint32_t, 6>{});

        // Sculpt proportional 1.80 m human anatomy in 24 x 72 x 24 micro-voxels (1 unit = 2.5 cm):
        // Center X = 12.0 (ix 0..23 -> [-12..+11]), Center Z = 12.0 (iz 0..23 -> [-12..+11], -Z is front!).
        for (int iy = 0; iy < ny; ++iy) {
            for (int iz = 0; iz < nz; ++iz) {
                for (int ix = 0; ix < nx; ++ix) {
                    const double cx = (ix + 0.5) - 12.0; // [-11.5 .. +11.5]
                    const double cz = (iz + 0.5) - 12.0; // [-11.5 .. +11.5], negative = front
                    const double ax = std::abs(cx);
                    Part p = Part::None;

                    // 1. Boots & Legs (iy = 0 .. 31, height 0.00 .. 0.80 m)
                    if (iy <= 31) {
                        const double leg_cx = (cx < 0.0) ? -3.6 : 3.6;
                        const double lx = cx - leg_cx;
                        if (iy <= 5) {
                            // Sculpted boots: heel at cz <= +3.6, rounded toe box extending forward to cz >= -5.6
                            const double z_front = (iy <= 2) ? -5.6 : ((iy <= 4) ? -5.0 : -4.0);
                            const double half_w = (iy <= 1) ? 2.65 : 2.45;
                            if (std::abs(lx) <= half_w && cz >= z_front && cz <= 3.6) {
                                // Round front toe corners
                                if (!(cz < z_front + 1.1 && std::abs(lx) > half_w - 0.8)) {
                                    p = (cx < 0.0) ? Part::RightLeg : Part::LeftLeg;
                                }
                            }
                        } else if (iy <= 28) {
                            // Ankle taper (iy 6..9) -> athletic gastrocnemius calf (iy 11..16) -> knee -> quad thigh (iy 20..28)
                            double rx = 2.25, rz_f = 2.4, rz_b = 2.4;
                            if (iy <= 9) { rx = 2.05; rz_f = 2.15; rz_b = 2.20; }
                            else if (iy <= 16) { rx = 2.35; rz_f = 2.35; rz_b = 2.85; }
                            else if (iy <= 19) { rx = 2.25; rz_f = 2.45; rz_b = 2.35; }
                            else { rx = 2.65; rz_f = 2.85; rz_b = 2.85; }
                            const double rz = (cz < 0.0) ? rz_f : rz_b;
                            const double e = (lx * lx) / (rx * rx) + (cz * cz) / (rz * rz);
                            if (e <= 1.0) {
                                p = (cx < 0.0) ? Part::RightLeg : Part::LeftLeg;
                            }
                        } else {
                            // Pelvis / hips bridge (iy = 29 .. 31)
                            const double rx = 6.35, rz = 3.15;
                            if ((cx * cx) / (rx * rx) + (cz * cz) / (rz * rz) <= 1.08 && ax <= 6.2 && std::abs(cz) <= 3.1) {
                                p = (cx < 0.0) ? Part::RightLeg : Part::LeftLeg;
                            }
                        }
                    }

                    // 2. Torso — Waist, Belt, Pectoral Chest & Broad Deltoid Shoulders (iy = 32 .. 54, 0.80 .. 1.375 m)
                    if (p == Part::None && iy >= 32 && iy <= 54) {
                        const double t = (iy - 32.0) / 22.0; // 0 at belt -> 1 at shoulders
                        // Athletic V-taper from waist (half-width 6.1 = 30.5 cm) to chest/lats (7.4 = 37 cm) & collar/traps
                        double half_w = 6.15 + 1.35 * std::sin(t * 2.35);
                        if (iy >= 52) half_w = 7.6 - (iy - 52) * 1.15; // sloped trapezius shoulders
                        double z_front = -3.35 - ((iy >= 42 && iy <= 50) ? 0.65 : 0.0); // subtle pectoral contour
                        double z_back = 3.15 + ((iy >= 43 && iy <= 51) ? 0.35 : 0.0);   // upper back / scapulae
                        if (ax <= half_w && cz >= z_front && cz <= z_back) {
                            // Rounded ribcage/waist corners (chamfer extreme 4 corners)
                            const double corner = (ax / half_w) * (ax / half_w) +
                                                  (cz / ((cz < 0.0) ? -z_front : z_back)) * (cz / ((cz < 0.0) ? -z_front : z_back));
                            if (corner <= 1.28) {
                                p = Part::Torso;
                            }
                        }
                    }

                    // 3. Arms — Deltoid Short Sleeves, Tapered Forearms & Hands (iy = 27 .. 52)
                    if (p == Part::None && iy >= 27 && iy <= 52 && ax >= 6.8) {
                        // Slight natural anatomical hang & gentle elbow bend forward
                        const double arm_t = (iy - 27.0) / 25.0; // 0 = hand -> 1 = deltoid
                        const double arm_cx = (cx < 0.0) ? (-9.15 + (1.0 - arm_t) * 0.35) : (9.15 - (1.0 - arm_t) * 0.35);
                        const double arm_cz = (iy < 38) ? (-0.65 * (38 - iy) / 11.0) : 0.0;
                        const double dx = cx - arm_cx;
                        const double dz = cz - arm_cz;
                        double rx = 2.05, rz = 2.10;
                        if (iy >= 46) { rx = 2.35; rz = 2.45; }       // short T-shirt sleeve + deltoid cap
                        else if (iy >= 39) { rx = 1.95; rz = 2.00; }  // bicep / elbow
                        else if (iy >= 32) { rx = 1.72; rz = 1.80; }  // tapered forearm / wrist
                        else { rx = 1.65; rz = 2.05; }                // hand & fingers
                        if (iy == 52 && std::abs(dx) > 1.7) {
                            // Rounded shoulder cap
                        } else if ((dx * dx) / (rx * rx) + (dz * dz) / (rz * rz) <= 1.05) {
                            p = (cx < 0.0) ? Part::RightArm : Part::LeftArm;
                        }
                    }

                    // 4. Cylindrical Anatomical Neck (iy = 54 .. 58)
                    if (p == Part::None && iy >= 54 && iy <= 58) {
                        const double dz = cz + 0.20;
                        if ((cx * cx) / (2.75 * 2.75) + (dz * dz) / (2.65 * 2.65) <= 1.0) {
                            p = Part::Neck;
                        }
                    }

                    // 5. Sculpted Human Head, Jawline, Nose Bridge, Ears & Layered Hair (iy = 58 .. 70)
                    if (iy >= 58 && iy <= 70) {
                        // True 1:7.5 anatomical head proportions (32.5 cm head + hair height):
                        double rx = 4.75, rz_f = 4.85, rz_b = 4.95;
                        if (iy <= 59) {
                            const double jf = (iy - 58) / 1.5;
                            rx = 3.85 + 0.85 * jf;
                            rz_f = 4.35 + 0.45 * jf;
                            rz_b = 4.00 + 0.80 * jf;
                        } else if (iy >= 68) {
                            const double cf = (70 - iy) / 2.0; // 1..0
                            rx = 3.85 + 0.85 * cf;
                            rz_f = 4.00 + 0.80 * cf;
                            rz_b = 4.10 + 0.80 * cf;
                        }
                        const double rz = (cz < 0.0) ? rz_f : rz_b;
                        const double ell = (cx * cx) / (rx * rx) + (cz * cz) / (rz * rz);
                        if (ell <= 1.15 && ax <= rx + 0.15 && cz >= -rz_f - 0.15 && cz <= rz_b + 0.15) {
                            p = Part::Head;
                        }
                        // Subtle sculpted 3D nose bridge on front face (iy = 61..62)
                        if (p == Part::None && iy >= 61 && iy <= 62 && ax <= 0.80 && cz >= -5.30 && cz <= -4.5) {
                            p = Part::Head;
                        }
                        // Sculpted 3D ears on sides (iy = 61..64)
                        if (p == Part::None && iy >= 61 && iy <= 64 && ax >= 4.5 && ax <= 5.35 && cz >= -0.7 && cz <= 1.2) {
                            p = Part::Head;
                        }
                        // Volumetric 3D layered ash-blonde/brown hair cap (crown, back, temples & parted fringe)
                        if (p == Part::None && iy >= 60 && iy <= 70) {
                            const bool top_cap = (iy >= 67 && (cx * cx) / (5.25 * 5.25) + (cz * cz) / (5.45 * 5.45) <= 1.10);
                            const bool back_hair = (iy >= 60 && iy <= 67 && cz >= 3.0 && cz <= 5.65 && ax <= 5.15 &&
                                                    (cx * cx) / (5.25 * 5.25) + (cz * cz) / (5.65 * 5.65) <= 1.10);
                            const bool side_hair = (iy >= 65 && iy <= 68 && ax >= 4.4 && ax <= 5.40 && cz >= -1.8 && cz <= 4.4);
                            const bool front_fringe = (iy >= 66 && iy <= 68 && cz >= -5.35 && cz <= -3.8 && ax <= 4.5 &&
                                                       !(iy == 66 && cx >= 0.3 && cx <= 2.1));
                            if (top_cap || back_hair || side_hair || front_fringe) {
                                p = Part::HairOuter;
                            }
                        }
                    }

                    if (p != Part::None) {
                        m.parts[cell_index(ix, iy, iz)] = p;
                    }
                }
            }
        }

        // Compute normalized part-local [0..1) coordinates & sample all 6 directional face colors from PlayerSkin:
        for (int iy = 0; iy < ny; ++iy) {
            for (int iz = 0; iz < nz; ++iz) {
                for (int ix = 0; ix < nx; ++ix) {
                    const std::size_t idx = cell_index(ix, iy, iz);
                    const Part p = m.parts[idx];
                    if (p == Part::None) continue;
                    const double cx = (ix + 0.5) - 12.0;
                    const double cz = (iz + 0.5) - 12.0;
                    double fx = 0.5, fy = 0.5, fz = 0.5;
                    switch (p) {
                        case Part::Head:
                        case Part::HairOuter:
                            fx = (cx + 4.9) / 9.8;
                            fy = (iy - 58.0) / 12.0;
                            fz = (cz + 5.1) / 10.2;
                            break;
                        case Part::Neck:
                            fx = (cx + 3.0) / 6.0;
                            fy = (iy - 54.0) / 5.0;
                            fz = (cz + 3.0) / 6.0;
                            break;
                        case Part::Torso:
                            fx = (cx + 7.6) / 15.2;
                            fy = (iy - 32.0) / 23.0;
                            fz = (cz + 4.0) / 7.5;
                            break;
                        case Part::RightArm:
                            fx = (cx + 11.5) / 4.8;
                            fy = (iy - 27.0) / 26.0;
                            fz = (cz + 2.6) / 5.2;
                            break;
                        case Part::LeftArm:
                            fx = (cx - 6.7) / 4.8;
                            fy = (iy - 27.0) / 26.0;
                            fz = (cz + 2.6) / 5.2;
                            break;
                        case Part::RightLeg:
                            fx = (cx + 6.3) / 6.3;
                            fy = iy / 32.0;
                            fz = (cz + 5.6) / 9.2;
                            break;
                        case Part::LeftLeg:
                            fx = cx / 6.3;
                            fy = iy / 32.0;
                            fz = (cz + 5.6) / 9.2;
                            break;
                        default:
                            break;
                    }
                    for (int d = 0; d < 6; ++d) {
                        m.face_colors[idx][static_cast<std::size_t>(d)] = sample_part_skin(skin, p, d, fx, fy, fz);
                    }
                    m.cells[idx] = m.face_colors[idx][4];
                }
            }
        }

        // Greedy-merge exposed micro-voxel faces with directional lighting + subtle micro-crevice AO!
        auto solid_at = [&](int x, int y, int z) noexcept -> bool {
            if (x < 0 || x >= nx || y < 0 || y >= ny || z < 0 || z >= nz) return false;
            return m.parts[cell_index(x, y, z)] != Part::None;
        };

        auto quantize_lit = [&](std::uint32_t rgba, int dir, int ix, int iy, int iz) noexcept -> std::uint32_t {
            // Directional shading kept crisp & vibrant so red T-shirt stays R > 170 on every visible side!
            static constexpr double dir_shade[6] = {0.80, 0.80, 0.68, 1.00, 0.92, 0.88};
            static constexpr int dnx[6] = {-1, 1, 0, 0, 0, 0};
            static constexpr int dny[6] = {0, 0, -1, 1, 0, 0};
            static constexpr int dnz[6] = {0, 0, 0, 0, -1, 1};
            const int ox = ix + dnx[dir], oy = iy + dny[dir], oz = iz + dnz[dir];
            int occ = 0;
            if (dir <= 1) {
                occ = int(solid_at(ox, oy + 1, oz)) + int(solid_at(ox, oy - 1, oz)) +
                      int(solid_at(ox, oy, oz + 1)) + int(solid_at(ox, oy, oz - 1));
            } else if (dir <= 3) {
                occ = int(solid_at(ox + 1, oy, oz)) + int(solid_at(ox - 1, oy, oz)) +
                      int(solid_at(ox, oy, oz + 1)) + int(solid_at(ox, oy, oz - 1));
            } else {
                occ = int(solid_at(ox + 1, oy, oz)) + int(solid_at(ox - 1, oy, oz)) +
                      int(solid_at(ox, oy + 1, oz)) + int(solid_at(ox, oy - 1, oz));
            }
            const double ao = 1.0 - 0.035 * static_cast<double>(occ);
            const double k = dir_shade[dir] * ao;
            // Quantize to 6-bit steps so greedy meshing merges broad uniform cloth/skin regions cleanly
            const int r = (std::clamp(static_cast<int>(std::lround((rgba & 0xFFu) * k)), 0, 255) & ~3);
            const int g = (std::clamp(static_cast<int>(std::lround(((rgba >> 8) & 0xFFu) * k)), 0, 255) & ~3);
            const int b = (std::clamp(static_cast<int>(std::lround(((rgba >> 16) & 0xFFu) * k)), 0, 255) & ~3);
            return static_cast<std::uint32_t>(r) |
                   (static_cast<std::uint32_t>(g) << 8) |
                   (static_cast<std::uint32_t>(b) << 16) |
                   0xFF000000u;
        };

        m.quads.reserve(896);
        auto anim_group_of = [](Part pt) noexcept -> std::uint8_t {
            switch (pt) {
                case Part::Head:
                case Part::HairOuter: return 1u;
                case Part::RightArm:  return 2u;
                case Part::LeftArm:   return 3u;
                case Part::RightLeg:  return 4u;
                case Part::LeftLeg:   return 5u;
                default:              return 0u;
            }
        };
        auto group_at = [&](int x, int y, int z) noexcept -> int {
            if (x < 0 || x >= nx || y < 0 || y >= ny || z < 0 || z >= nz) return -1;
            const Part pt = m.parts[cell_index(x, y, z)];
            return (pt == Part::None) ? -1 : static_cast<int>(anim_group_of(pt));
        };

        // Iterate all 6 face directions and run 2D greedy rectangle merging per slice & articulated limb group
        for (int dir = 0; dir < 6; ++dir) {
            const int axis = dir / 2;
            const int sign = (dir & 1) ? 1 : -1;
            const int dim_s = (axis == 0) ? nx : ((axis == 1) ? ny : nz);
            const int dim_u = (axis == 0) ? nz : nx;
            const int dim_v = (axis == 1) ? nz : ny;
            std::vector<std::uint64_t> mask(static_cast<std::size_t>(dim_u * dim_v), 0u);

            for (int s = 0; s < dim_s; ++s) {
                std::fill(mask.begin(), mask.end(), 0u);
                for (int v = 0; v < dim_v; ++v) {
                    for (int u = 0; u < dim_u; ++u) {
                        const int ix = (axis == 0) ? s : u;
                        const int iy = (axis == 0) ? v : ((axis == 1) ? s : v);
                        const int iz = (axis == 0) ? u : ((axis == 1) ? v : s);
                        const int grp = group_at(ix, iy, iz);
                        if (grp < 0) continue;
                        const int nix = ix + ((axis == 0) ? sign : 0);
                        const int niy = iy + ((axis == 1) ? sign : 0);
                        const int niz = iz + ((axis == 2) ? sign : 0);
                        // Cull internal faces within the SAME articulated group, but keep closed caps across joints!
                        if (group_at(nix, niy, niz) == grp) continue;
                        const std::size_t cidx = cell_index(ix, iy, iz);
                        const std::uint32_t col =
                            quantize_lit(m.face_colors[cidx][static_cast<std::size_t>(dir)], dir, ix, iy, iz);
                        mask[static_cast<std::size_t>(v * dim_u + u)] =
                            static_cast<std::uint64_t>(col) | (static_cast<std::uint64_t>(grp + 1) << 32);
                    }
                }

                for (int v = 0; v < dim_v; ++v) {
                    for (int u = 0; u < dim_u;) {
                        const std::uint64_t key = mask[static_cast<std::size_t>(v * dim_u + u)];
                        if (key == 0u) { ++u; continue; }
                        int w = 1;
                        while (u + w < dim_u && mask[static_cast<std::size_t>(v * dim_u + u + w)] == key) ++w;
                        int h = 1;
                        while (v + h < dim_v) {
                            bool ok = true;
                            for (int k = 0; k < w; ++k) {
                                if (mask[static_cast<std::size_t>((v + h) * dim_u + u + k)] != key) { ok = false; break; }
                            }
                            if (!ok) break;
                            ++h;
                        }
                        for (int dv = 0; dv < h; ++dv)
                            for (int du = 0; du < w; ++du)
                                mask[static_cast<std::size_t>((v + dv) * dim_u + u + du)] = 0u;

                        const std::uint32_t c = static_cast<std::uint32_t>(key & 0xFFFFFFFFu);
                        PlayerModelQuad q{};
                        q.anim_group = static_cast<std::uint8_t>((key >> 32) - 1u);
                        q.r = static_cast<float>(c & 0xFFu) / 255.0f;
                        q.g = static_cast<float>((c >> 8) & 0xFFu) / 255.0f;
                        q.b = static_cast<float>((c >> 16) & 0xFFu) / 255.0f;
                        const float sp = static_cast<float>((s + (sign > 0 ? 1 : 0)) * micro_step);

                        if (axis == 0) {
                            const float x = -3.0f + sp;
                            const float z0 = -3.0f + static_cast<float>(u * micro_step);
                            const float z1 = -3.0f + static_cast<float>((u + w) * micro_step);
                            const float y0 = static_cast<float>(v * micro_step);
                            const float y1 = static_cast<float>((v + h) * micro_step);
                            q.nx = static_cast<float>(sign);
                            if (sign > 0) {
                                q.p[0][0]=x; q.p[0][1]=y0; q.p[0][2]=z0;
                                q.p[1][0]=x; q.p[1][1]=y1; q.p[1][2]=z0;
                                q.p[2][0]=x; q.p[2][1]=y1; q.p[2][2]=z1;
                                q.p[3][0]=x; q.p[3][1]=y0; q.p[3][2]=z1;
                            } else {
                                q.p[0][0]=x; q.p[0][1]=y0; q.p[0][2]=z1;
                                q.p[1][0]=x; q.p[1][1]=y1; q.p[1][2]=z1;
                                q.p[2][0]=x; q.p[2][1]=y1; q.p[2][2]=z0;
                                q.p[3][0]=x; q.p[3][1]=y0; q.p[3][2]=z0;
                            }
                        } else if (axis == 1) {
                            const float y = sp;
                            const float x0 = -3.0f + static_cast<float>(u * micro_step);
                            const float x1 = -3.0f + static_cast<float>((u + w) * micro_step);
                            const float z0 = -3.0f + static_cast<float>(v * micro_step);
                            const float z1 = -3.0f + static_cast<float>((v + h) * micro_step);
                            q.ny = static_cast<float>(sign);
                            if (sign > 0) {
                                q.p[0][0]=x0; q.p[0][1]=y; q.p[0][2]=z1;
                                q.p[1][0]=x1; q.p[1][1]=y; q.p[1][2]=z1;
                                q.p[2][0]=x1; q.p[2][1]=y; q.p[2][2]=z0;
                                q.p[3][0]=x0; q.p[3][1]=y; q.p[3][2]=z0;
                            } else {
                                q.p[0][0]=x0; q.p[0][1]=y; q.p[0][2]=z0;
                                q.p[1][0]=x1; q.p[1][1]=y; q.p[1][2]=z0;
                                q.p[2][0]=x1; q.p[2][1]=y; q.p[2][2]=z1;
                                q.p[3][0]=x0; q.p[3][1]=y; q.p[3][2]=z1;
                            }
                        } else {
                            const float z = -3.0f + sp;
                            const float x0 = -3.0f + static_cast<float>(u * micro_step);
                            const float x1 = -3.0f + static_cast<float>((u + w) * micro_step);
                            const float y0 = static_cast<float>(v * micro_step);
                            const float y1 = static_cast<float>((v + h) * micro_step);
                            q.nz = static_cast<float>(sign);
                            if (sign > 0) {
                                q.p[0][0]=x0; q.p[0][1]=y0; q.p[0][2]=z;
                                q.p[1][0]=x1; q.p[1][1]=y0; q.p[1][2]=z;
                                q.p[2][0]=x1; q.p[2][1]=y1; q.p[2][2]=z;
                                q.p[3][0]=x0; q.p[3][1]=y1; q.p[3][2]=z;
                            } else {
                                q.p[0][0]=x1; q.p[0][1]=y0; q.p[0][2]=z;
                                q.p[1][0]=x0; q.p[1][1]=y0; q.p[1][2]=z;
                                q.p[2][0]=x0; q.p[2][1]=y1; q.p[2][2]=z;
                                q.p[3][0]=x1; q.p[3][1]=y1; q.p[3][2]=z;
                            }
                        }
                        m.quads.push_back(q);
                        u += w;
                    }
                }
            }
        }
        return m;
    }

    // Exact 3D Amanatides-Woo micro-voxel DDA raycast against the [feet.x-3..+3] x [feet.y..+18] x [feet.z-3..+3] avatar.
    bool trace_ray(double ox, double oy, double oz,
                   double dx, double dy, double dz,
                   Point feet, double limit,
                   double& out_distance,
                   double& out_nx, double& out_ny, double& out_nz,
                   std::uint32_t& out_rgba) const noexcept {
        double near_t = 0.0, far_t = limit;
        int entry_dir = 4;
        auto slab = [&](double p, double d, double lo, double hi, int low_dir, int high_dir) noexcept -> bool {
            if (std::abs(d) < 1e-12) return p >= lo && p <= hi;
            double a = (lo - p) / d, b = (hi - p) / d;
            int side = low_dir;
            if (a > b) { std::swap(a, b); side = high_dir; }
            if (a > near_t) { near_t = a; entry_dir = side; }
            far_t = std::min(far_t, b);
            return near_t <= far_t;
        };
        if (!slab(ox, dx, feet.x - 3.0, feet.x + 3.0, 0, 1) ||
            !slab(oy, dy, feet.y, feet.y + 18.0, 2, 3) ||
            !slab(oz, dz, feet.z - 3.0, feet.z + 3.0, 4, 5)) {
            return false;
        }
        if (near_t > limit) return false;

        constexpr double inv_step = 1.0 / micro_step; // 4.0
        const double start_t = std::max(0.0, near_t) + 1e-7;
        const double gx = (ox + dx * start_t - (feet.x - 3.0)) * inv_step;
        const double gy = (oy + dy * start_t - feet.y) * inv_step;
        const double gz = (oz + dz * start_t - (feet.z - 3.0)) * inv_step;

        int ix = std::clamp(static_cast<int>(std::floor(gx)), 0, nx - 1);
        int iy = std::clamp(static_cast<int>(std::floor(gy)), 0, ny - 1);
        int iz = std::clamp(static_cast<int>(std::floor(gz)), 0, nz - 1);

        const int step_x = (dx > 0.0) ? 1 : ((dx < 0.0) ? -1 : 0);
        const int step_y = (dy > 0.0) ? 1 : ((dy < 0.0) ? -1 : 0);
        const int step_z = (dz > 0.0) ? 1 : ((dz < 0.0) ? -1 : 0);

        const double t_delta_x = (step_x != 0) ? std::abs(micro_step / dx) : 1e30;
        const double t_delta_y = (step_y != 0) ? std::abs(micro_step / dy) : 1e30;
        const double t_delta_z = (step_z != 0) ? std::abs(micro_step / dz) : 1e30;

        double t_max_x = (step_x > 0) ? (((feet.x - 3.0) + (ix + 1) * micro_step - ox) / dx)
                       : (step_x < 0) ? (((feet.x - 3.0) + ix * micro_step - ox) / dx) : 1e30;
        double t_max_y = (step_y > 0) ? ((feet.y + (iy + 1) * micro_step - oy) / dy)
                       : (step_y < 0) ? ((feet.y + iy * micro_step - oy) / dy) : 1e30;
        double t_max_z = (step_z > 0) ? (((feet.z - 3.0) + (iz + 1) * micro_step - oz) / dz)
                       : (step_z < 0) ? (((feet.z - 3.0) + iz * micro_step - oz) / dz) : 1e30;

        double cur_t = near_t;
        int cur_dir = entry_dir;
        for (int iter = 0; iter < 128 && cur_t <= limit && cur_t <= far_t + 1e-6; ++iter) {
            if (ix < 0 || ix >= nx || iy < 0 || iy >= ny || iz < 0 || iz >= nz) break;
            const std::size_t idx = cell_index(ix, iy, iz);
            if (parts[idx] != Part::None) {
                out_distance = std::max(0.0, cur_t);
                static constexpr double dir_normals[6][3] = {
                    {-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}
                };
                out_nx = dir_normals[cur_dir][0];
                out_ny = dir_normals[cur_dir][1];
                out_nz = dir_normals[cur_dir][2];
                out_rgba = face_colors[idx][static_cast<std::size_t>(cur_dir)];
                return true;
            }
            if (t_max_x < t_max_y && t_max_x < t_max_z) {
                cur_t = t_max_x;
                t_max_x += t_delta_x;
                ix += step_x;
                cur_dir = (step_x > 0) ? 0 : 1;
            } else if (t_max_y < t_max_z) {
                cur_t = t_max_y;
                t_max_y += t_delta_y;
                iy += step_y;
                cur_dir = (step_y > 0) ? 2 : 3;
            } else {
                cur_t = t_max_z;
                t_max_z += t_delta_z;
                iz += step_z;
                cur_dir = (step_z > 0) ? 4 : 5;
            }
        }
        return false;
    }

    // Transform an articulated quad into camera-rebased world space (pos - origin) with det=+1 rotations.
    static PlayerModelQuad transform_quad(const PlayerModelQuad& src, const AvatarPose& pose,
                                          double origin_x, double origin_y, double origin_z) noexcept {
        const float ox = static_cast<float>(pose.position.x - origin_x);
        const float oy = static_cast<float>(pose.position.y - origin_y);
        const float oz = static_cast<float>(pose.position.z - origin_z);
        if (!pose.oriented) {
            PlayerModelQuad out = src;
            for (int i = 0; i < 4; ++i) {
                out.p[i][0] += ox;
                out.p[i][1] += oy;
                out.p[i][2] += oz;
            }
            return out;
        }

        // Joint pivot & local rotation angles in avatar torso space (front = -Z, right arm = -X, up = +Y)
        const double swim   = (pose.swim_amount > 0.0) ? std::clamp(pose.swim_amount, 0.0, 1.0) : (pose.swimming ? 1.0 : 0.0);
        const double crouch = std::clamp(pose.crouch_amount, 0.0, 1.0) * (1.0 - swim);
        const double body_swim_p = (std::abs(pose.swim_body_pitch) > 1e-5) ? pose.swim_body_pitch : (-0.96 * swim);
        double px = 0.0, py = 0.0, pz = 0.0;
        double shift_y = 0.0, shift_z = 0.0;
        double pitch_a = 0.0, roll_z = 0.0, yaw_y = 0.0;
        switch (src.anim_group) {
            case 1u: // Head + HairOuter
                px = 0.0; py = 14.5; pz = 0.0;
                shift_y = -2.2 * crouch;
                shift_z = -1.6 * crouch;
                // Lift neck upward against horizontal swim body pitch so the swimmer gazes forward along the water!
                pitch_a = pose.head_pitch - body_swim_p * 0.78;
                yaw_y = pose.head_yaw_rel;
                break;
            case 2u: // RightArm
                px = -2.25; py = 12.6; pz = 0.0;
                shift_y = -1.8 * crouch;
                shift_z = -1.1 * crouch;
                pitch_a = pose.right_arm_pitch;
                roll_z = pose.right_arm_roll;
                break;
            case 3u: // LeftArm
                px = 2.25; py = 12.6; pz = 0.0;
                shift_y = -1.8 * crouch;
                shift_z = -1.1 * crouch;
                pitch_a = pose.left_arm_pitch;
                roll_z = pose.left_arm_roll;
                break;
            case 4u: // RightLeg
                px = -0.80; py = 7.8; pz = 0.0;
                shift_y = -0.4 * crouch;
                shift_z =  1.1 * crouch;
                pitch_a = pose.right_leg_pitch;
                break;
            case 5u: // LeftLeg
                px = 0.80; py = 7.8; pz = 0.0;
                shift_y = -0.4 * crouch;
                shift_z =  1.1 * crouch;
                pitch_a = pose.left_leg_pitch;
                break;
            default: // Torso + Neck
                px = 0.0; py = 11.0; pz = 0.0;
                shift_y = -1.5 * crouch;
                shift_z = -0.4 * crouch;
                pitch_a = -0.44 * crouch;
                break;
        }

        const double cp = std::cos(pitch_a), sp = std::sin(pitch_a);
        const double cr = std::cos(roll_z),  sr = std::sin(roll_z);
        const double cy_h = std::cos(yaw_y), sy_h = std::sin(yaw_y);
        const double cb_sw = std::cos(body_swim_p), sb_sw = std::sin(body_swim_p);
        const double cb = std::cos(pose.body_yaw), sb = std::sin(pose.body_yaw);
        constexpr double chest_py = 10.8;
        const double swim_drop_y = -2.2 * swim;

        auto rot_local = [&](double vx, double vy, double vz) noexcept -> std::array<double, 3> {
            // 1. Limb pitch around X (front -Z tilts +Y when pitch_a > 0)
            double y1 = vy * cp - vz * sp;
            double z1 = vy * sp + vz * cp;
            double x1 = vx;
            // 2. Limb roll around Z (outward arm abduction)
            double x2 = x1 * cr - y1 * sr;
            double y2 = x1 * sr + y1 * cr;
            double z2 = z1;
            // 3. Head relative yaw around Y
            double x3 =  x2 * cy_h + z2 * sy_h;
            double z3 = -x2 * sy_h + z2 * cy_h;
            return {x3, y2, z3};
        };

        auto rot_vec = [&](double vx, double vy, double vz) noexcept -> std::array<double, 3> {
            const auto l = rot_local(vx, vy, vz);
            // 4. Whole-body swimmer pitch around chest X axis (keeps shoulders, neck & hips seamlessly joined!)
            const double ys = l[1] * cb_sw - l[2] * sb_sw;
            const double zs = l[1] * sb_sw + l[2] * cb_sw;
            // 5. Body yaw to world (det = +1: local -Z -> +look(body_yaw), local -X -> +right(body_yaw))
            const double wx = -l[0] * cb - zs * sb;
            const double wz =  l[0] * sb - zs * cb;
            return {wx, ys, wz};
        };

        auto rot_point = [&](double lx, double ly, double lz) noexcept -> std::array<float, 3> {
            const auto d = rot_local(lx - px, ly - py, lz - pz);
            const double tx = px + d[0];
            const double ty = py + shift_y + d[1];
            const double tz = pz + shift_z + d[2];
            // Hierarchical whole-body pitch around chest buoyancy centre (0, chest_py, 0):
            const double dy_c = ty - chest_py;
            const double ry = chest_py + swim_drop_y + (dy_c * cb_sw - tz * sb_sw);
            const double rz = dy_c * sb_sw + tz * cb_sw;
            const double pwx = -tx * cb - rz * sb;
            const double pwz =  tx * sb - rz * cb;
            return {
                static_cast<float>(ox + pwx),
                static_cast<float>(oy + ry),
                static_cast<float>(oz + pwz)
            };
        };

        PlayerModelQuad out = src;
        for (int i = 0; i < 4; ++i) {
            const auto wp = rot_point(src.p[i][0], src.p[i][1], src.p[i][2]);
            out.p[i][0] = wp[0];
            out.p[i][1] = wp[1];
            out.p[i][2] = wp[2];
        }
        const auto wn = rot_vec(src.nx, src.ny, src.nz);
        out.nx = static_cast<float>(wn[0]);
        out.ny = static_cast<float>(wn[1]);
        out.nz = static_cast<float>(wn[2]);
        return out;
    }

    bool trace_posed_ray(double ox, double oy, double oz,
                         double dx, double dy, double dz,
                         const AvatarPose& pose, double limit,
                         double& out_distance,
                         double& out_nx, double& out_ny, double& out_nz,
                         std::uint32_t& out_rgba) const noexcept {
        if (!pose.oriented) {
            return trace_ray(ox, oy, oz, dx, dy, dz, pose.position, limit,
                             out_distance, out_nx, out_ny, out_nz, out_rgba);
        }
        // Broad-phase sphere/cylinder reject around avatar (widened when horizontal swimming!)
        const double rcx = pose.position.x - ox;
        const double rcy = (pose.position.y + 9.0) - oy;
        const double rcz = pose.position.z - oz;
        const double t_closest = std::clamp(rcx * dx + rcy * dy + rcz * dz, 0.0, limit);
        const double ex = ox + dx * t_closest - pose.position.x;
        const double ey = oy + dy * t_closest - (pose.position.y + 9.0);
        const double ez = oz + dz * t_closest - pose.position.z;
        const double max_r2 = (pose.swimming || pose.swim_amount > 0.05) ? 196.0 : 64.0;
        if (ex * ex + ez * ez > max_r2 || ey * ey > 144.0) return false;

        bool hit = false;
        double best_t = limit;
        for (const auto& src_q : quads) {
            const PlayerModelQuad q = transform_quad(src_q, pose, 0.0, 0.0, 0.0);
            const double denom = q.nx * dx + q.ny * dy + q.nz * dz;
            if (denom >= -1e-8) continue;
            const double t = ((q.p[0][0] - ox) * q.nx + (q.p[0][1] - oy) * q.ny + (q.p[0][2] - oz) * q.nz) / denom;
            if (t < 0.0 || t >= best_t) continue;
            const double hx = ox + dx * t;
            const double hy = oy + dy * t;
            const double hz = oz + dz * t;
            // Point-in-convex-quad test using 4 edge cross products against face normal
            bool inside = true;
            for (int i = 0; i < 4; ++i) {
                const int j = (i + 1) & 3;
                const double ex_i = q.p[j][0] - q.p[i][0];
                const double ey_i = q.p[j][1] - q.p[i][1];
                const double ez_i = q.p[j][2] - q.p[i][2];
                const double vx_i = hx - q.p[i][0];
                const double vy_i = hy - q.p[i][1];
                const double vz_i = hz - q.p[i][2];
                const double cx_i = ey_i * vz_i - ez_i * vy_i;
                const double cy_i = ez_i * vx_i - ex_i * vz_i;
                const double cz_i = ex_i * vy_i - ey_i * vx_i;
                if (cx_i * q.nx + cy_i * q.ny + cz_i * q.nz < -1e-5) { inside = false; break; }
            }
            if (!inside) continue;
            best_t = t;
            hit = true;
            out_distance = t;
            out_nx = q.nx; out_ny = q.ny; out_nz = q.nz;
            const std::uint32_t r = static_cast<std::uint32_t>(std::clamp(static_cast<int>(std::lround(q.r * 255.0f)), 0, 255));
            const std::uint32_t g = static_cast<std::uint32_t>(std::clamp(static_cast<int>(std::lround(q.g * 255.0f)), 0, 255));
            const std::uint32_t b = static_cast<std::uint32_t>(std::clamp(static_cast<int>(std::lround(q.b * 255.0f)), 0, 255));
            out_rgba = r | (g << 8) | (b << 16) | 0xFF000000u;
        }
        return hit;
    }
};

inline std::mutex& player_skin_mutex() noexcept {
    static std::mutex m;
    return m;
}

inline std::shared_ptr<const PlayerVoxelModel>& player_voxel_model_slot() noexcept {
    static std::shared_ptr<const PlayerVoxelModel> slot =
        std::make_shared<const PlayerVoxelModel>(PlayerVoxelModel::from_skin(PlayerSkin::default_human()));
    return slot;
}

inline std::shared_ptr<const PlayerVoxelModel> active_player_voxel_model() noexcept {
    std::lock_guard lock(player_skin_mutex());
    return player_voxel_model_slot();
}

inline void set_active_player_skin(const PlayerSkin& skin) {
    auto built = std::make_shared<const PlayerVoxelModel>(PlayerVoxelModel::from_skin(skin));
    std::lock_guard lock(player_skin_mutex());
    player_voxel_model_slot() = std::move(built);
}

} // namespace voxgie
