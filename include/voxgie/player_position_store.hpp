#pragma once
#include "voxgie/player.hpp"
#include "voxgie/world.hpp"
#include "voxgie/social.hpp"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <string>
#include <string_view>

namespace voxgie {
// Keys are supplied by an authenticated transport (or the in-process host),
// never by an unauthenticated nickname or an IP address.
class PlayerPositionStore {
    std::filesystem::path dir_;
    static bool valid(Point p) noexcept {
        return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
            p.x >= -double(coordinate_limit) && p.x < double(coordinate_limit) &&
            p.z >= -double(coordinate_limit) && p.z < double(coordinate_limit) &&
            p.y >= -double(vertical_coordinate_limit) && p.y < double(vertical_coordinate_limit);
    }
    std::filesystem::path path(std::string_view identity) const {
        return dir_ / (social_hex(identity) + ".pos");
    }
public:
    explicit PlayerPositionStore(const std::filesystem::path& world) : dir_(world / "players") {}
    bool load(std::string_view identity, Point& out) const {
        if (identity.empty() || identity.size() > 128) return false;
        std::ifstream in(path(identity), std::ios::binary);
        std::string header, extra;
        Point p{};
        if (!(in >> header >> p.x >> p.y >> p.z) || header != "VOXGIE_PLAYER_POS_V1" ||
            (in >> extra) || !valid(p)) return false;
        out = p;
        return true;
    }
    bool save(std::string_view identity, Point p) const {
        if (identity.empty() || identity.size() > 128 || !valid(p)) return false;
        std::error_code ec;
        std::filesystem::create_directories(dir_, ec);
        if (ec) return false;
        const auto target = path(identity);
        auto tmp = target; tmp += ".tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) return false;
            out << "VOXGIE_PLAYER_POS_V1 " << std::setprecision(17) << p.x << ' ' << p.y << ' ' << p.z << '\n';
            out.flush();
            if (!out) { out.close(); std::filesystem::remove(tmp, ec); return false; }
        }
        std::filesystem::rename(tmp, target, ec);
        if (ec) {
            // Windows cannot rename over an existing destination.
            ec.clear();
            std::filesystem::copy_file(tmp, target, std::filesystem::copy_options::overwrite_existing, ec);
            std::error_code ignored; std::filesystem::remove(tmp, ignored);
        }
        return !ec;
    }
};
}
