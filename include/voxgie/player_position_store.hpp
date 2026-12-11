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
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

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
    // Do not overwrite an existing, even malformed, profile during migration.
    bool exists(std::string_view identity, std::error_code& ec) const {
        return std::filesystem::exists(path(identity), ec);
    }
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
#ifdef _WIN32
        if (!MoveFileExW(tmp.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
            std::filesystem::remove(tmp,ec);return false;
        }
#else
        std::filesystem::rename(tmp,target,ec);
        if(ec) {std::error_code ignored;std::filesystem::remove(tmp,ignored);return false;}
#endif
        return true;
    }
};
}
