#pragma once
#include "voxgie/world.hpp"
#include <cmath>
#include <string>
#include <string_view>
#include <vector>
namespace voxgie {
struct PlayerBlockBox {
    std::int64_t x0{}, x1{}, y0{}, y1{}, z0{}, z1{};
    constexpr bool contains(Vec3 p) const noexcept {
        return p.x >= x0 && p.x <= x1 && p.y >= y0 && p.y <= y1 && p.z >= z0 && p.z <= z1;
    }
};
inline PlayerBlockBox make_player_block_box(double fx, double fy, double fz) noexcept {
    constexpr double r = 3.0, h = 18.0, eps = 0.0001;
    return {
        static_cast<std::int64_t>(std::floor(fx - r + eps)),
        static_cast<std::int64_t>(std::floor(fx + r - eps)),
        static_cast<std::int64_t>(std::floor(fy + eps)),
        static_cast<std::int64_t>(std::floor(fy + h - eps)),
        static_cast<std::int64_t>(std::floor(fz - r + eps)),
        static_cast<std::int64_t>(std::floor(fz + r - eps)),
    };
}
// One request and one response per line. The transport enforces request-size limits.
class Storage;
std::string handle_request(World& world, std::string_view line, Storage* storage = nullptr, bool include_body_view = true,
                           const std::vector<PlayerBlockBox>* player_boxes = nullptr);
}
