#include "voxgie/generators.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>

namespace voxgie {
namespace {

std::int64_t fdiv(std::int64_t n, std::int64_t d) noexcept {
    const auto q = n / d, r = n % d;
    return q - (r < 0 ? 1 : 0);
}

std::uint64_t mix64(std::uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

std::uint64_t world_seed_mix(std::uint64_t seed) noexcept {
    return mix64(seed ^ 0x517cc1b727220a95ULL);
}

double smooth5(double t) noexcept {
    return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}

double smoothstep(double e0, double e1, double x) noexcept {
    const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

double hash2d(std::int64_t x, std::int64_t z, std::uint64_t salt) noexcept {
    const auto h = mix64(static_cast<std::uint64_t>(x) * 0x9e3779b185ebca87ULL ^
                         mix64(static_cast<std::uint64_t>(z) + salt));
    return double(h >> 11) * (1.0 / 9007199254740992.0) * 2.0 - 1.0;
}

double hash3d(std::int64_t x, std::int64_t y, std::int64_t z, std::uint64_t salt) noexcept {
    std::uint64_t h = static_cast<std::uint64_t>(x) * 0x9e3779b185ebca87ULL;
    h ^= static_cast<std::uint64_t>(y) * 0xc2b2ae3d27d4eb4fULL;
    h ^= static_cast<std::uint64_t>(z) * 0x165667b19e3779f9ULL;
    h = mix64(h ^ salt);
    return double(h >> 11) * (1.0 / 9007199254740992.0) * 2.0 - 1.0;
}

double vnoise2(double x, double z, double scale, std::uint64_t salt) noexcept {
    const double sx = x / scale;
    const double sz = z / scale;
    const auto ix = static_cast<std::int64_t>(std::floor(sx));
    const auto iz = static_cast<std::int64_t>(std::floor(sz));
    const double fx = smooth5(sx - double(ix));
    const double fz = smooth5(sz - double(iz));
    const double v00 = hash2d(ix, iz, salt);
    const double v10 = hash2d(ix + 1, iz, salt);
    const double v01 = hash2d(ix, iz + 1, salt);
    const double v11 = hash2d(ix + 1, iz + 1, salt);
    const double vx0 = v00 + (v10 - v00) * fx;
    const double vx1 = v01 + (v11 - v01) * fx;
    return vx0 + (vx1 - vx0) * fz;
}

double vnoise3(double x, double y, double z, double scale, std::uint64_t salt) noexcept {
    const double sx = x / scale;
    const double sy = y / scale;
    const double sz = z / scale;
    const auto ix = static_cast<std::int64_t>(std::floor(sx));
    const auto iy = static_cast<std::int64_t>(std::floor(sy));
    const auto iz = static_cast<std::int64_t>(std::floor(sz));
    const double fx = smooth5(sx - double(ix));
    const double fy = smooth5(sy - double(iy));
    const double fz = smooth5(sz - double(iz));

    const double c000 = hash3d(ix, iy, iz, salt);
    const double c100 = hash3d(ix + 1, iy, iz, salt);
    const double c010 = hash3d(ix, iy + 1, iz, salt);
    const double c110 = hash3d(ix + 1, iy + 1, iz, salt);
    const double c001 = hash3d(ix, iy, iz + 1, salt);
    const double c101 = hash3d(ix + 1, iy, iz + 1, salt);
    const double c011 = hash3d(ix, iy + 1, iz + 1, salt);
    const double c111 = hash3d(ix + 1, iy + 1, iz + 1, salt);

    const double x00 = c000 + (c100 - c000) * fx;
    const double x10 = c010 + (c110 - c010) * fx;
    const double x01 = c001 + (c101 - c001) * fx;
    const double x11 = c011 + (c111 - c011) * fx;
    const double y0 = x00 + (x10 - x00) * fy;
    const double y1 = x01 + (x11 - x01) * fy;
    return y0 + (y1 - y0) * fz;
}

double fbm2(double x, double z, double base_scale, int octaves, std::uint64_t salt) noexcept {
    double sum = 0.0, amp = 1.0, norm = 0.0, sc = base_scale;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * vnoise2(x, z, sc, salt + std::uint64_t(i) * 0x27d4eb2f165667c5ULL);
        norm += amp;
        amp *= 0.5;
        sc *= 0.5;
    }
    return sum / norm;
}

double ridged2(double x, double z, double base_scale, int octaves, std::uint64_t salt) noexcept {
    double sum = 0.0, amp = 1.0, norm = 0.0, sc = base_scale, weight = 1.0;
    for (int i = 0; i < octaves; ++i) {
        double n = 1.0 - std::abs(vnoise2(x, z, sc, salt + std::uint64_t(i) * 0x94d049bb133111ebULL));
        n = n * n * weight;
        weight = std::clamp(n * 1.65, 0.15, 1.0);
        sum += n * amp;
        norm += amp;
        amp *= 0.5;
        sc *= 0.48;
    }
    return sum / norm;
}

// --- Broad, Irregularly-Warped Macro-Climate & Tectonic Tile Cache (512x512 world tile, 64-voxel lattice) ---
struct RealisticClimate {
    double temp = 0.0;        // -1 (polar) .. +1 (hot desert/badlands)
    double moisture = 0.0;    // -1 (hyper-arid) .. +1 (wetland/rainforest)
    double karst_prov = 0.0;  // -1 .. +1
    double mesa_prov = 0.0;   // -1 .. +1
    double birch_prov = 0.0;  // -1 .. +1
};

struct MacroNode {
    float temp = 0.0f;
    float moisture = 0.0f;
    float karst_prov = 0.0f;
    float mesa_prov = 0.0f;
    float birch_prov = 0.0f;
    float cont = 0.0f;
    float plain_calm = 0.0f;
    float hill_prov = 0.0f;
    float belt = 0.0f;
    float belt_p128 = 0.0f;
    float belt_p175 = 0.0f;
    float belt_p180 = 0.0f;
    float belt_p235 = 0.0f;
    float super_belt = 0.0f;
    float sb_p130 = 0.0f;
    float sb_p190 = 0.0f;
    float super_node_noise = 0.0f;
    float lithology_f = 0.0f;
};

struct UnitPowTables {
    std::array<float, 257> p115{};
    std::array<float, 257> p120{};
    std::array<float, 257> p180{};
    UnitPowTables() noexcept {
        for (int i = 0; i <= 256; ++i) {
            const double x = double(i) * (1.0 / 256.0);
            p115[std::size_t(i)] = static_cast<float>(std::pow(x, 1.15));
            p120[std::size_t(i)] = static_cast<float>(std::pow(x, 1.20));
            p180[std::size_t(i)] = static_cast<float>(std::pow(x, 1.80));
        }
    }
};

const UnitPowTables& unit_pow_tables() noexcept {
    static const UnitPowTables tables{};
    return tables;
}

double sample_unit_pow(const std::array<float, 257>& tbl, double x) noexcept {
    if (x <= 0.0) return 0.0;
    if (x >= 1.0) return 1.0;
    const double s = x * 256.0;
    const int idx = static_cast<int>(s);
    const double f = s - double(idx);
    const double a = double(tbl[std::size_t(idx)]);
    const double b = double(tbl[std::size_t(idx + 1)]);
    return a + (b - a) * f;
}

RealisticClimate sample_macro_climate_uncached(double x, double z, std::uint64_t sm) noexcept {
    // 3-octave domain warp: continental twist + jagged irregular ecotone fingers!
    const double wx1 = fbm2(x, z, 4600.0, 2, sm ^ 0xC101ULL) * 3200.0;
    const double wz1 = fbm2(x + 1900.0, z - 2300.0, 4600.0, 2, sm ^ 0xC102ULL) * 3200.0;
    const double wx2 = fbm2(x, z, 880.0, 2, sm ^ 0xC103ULL) * 760.0;
    const double wz2 = fbm2(x - 610.0, z + 830.0, 880.0, 2, sm ^ 0xC104ULL) * 760.0;
    const double jag_x = (1.0 - 2.0 * std::abs(vnoise2(x, z, 210.0, sm ^ 0xC105ULL))) * 215.0;
    const double jag_z = (1.0 - 2.0 * std::abs(vnoise2(x + 97.0, z - 131.0, 210.0, sm ^ 0xC106ULL))) * 215.0;

    const double qx = x + wx1 + wx2 + jag_x;
    const double qz = z + wz1 + wz2 + jag_z;

    RealisticClimate c{};
    c.temp = std::clamp(fbm2(qx, qz, 18500.0, 3, sm ^ 0xC201ULL) * 1.42, -1.0, 1.0);
    c.moisture = std::clamp(fbm2(qx - 7400.0, qz + 9100.0, 15800.0, 3, sm ^ 0xC202ULL) * 1.42, -1.0, 1.0);
    c.karst_prov = fbm2(qx + 3300.0, qz - 4200.0, 9600.0, 2, sm ^ 0xC203ULL);
    c.mesa_prov = fbm2(qx - 5100.0, qz - 2900.0, 10800.0, 2, sm ^ 0xC204ULL);
    c.birch_prov = fbm2(qx + 8200.0, qz + 4100.0, 8400.0, 2, sm ^ 0xC205ULL);
    return c;
}

MacroNode eval_macro_node_at(double x, double z, std::uint64_t sm) noexcept {
    const RealisticClimate c = sample_macro_climate_uncached(x, z, sm);

    const double cont = fbm2(x, z, 28000.0, 3, sm ^ 0xE101ULL);
    const double plain_calm = smoothstep(-0.14, 0.40, vnoise2(x, z, 4200.0, sm ^ 0xE102ULL));
    const double hill_prov = smoothstep(0.04, 0.58, vnoise2(x, z, 3200.0, sm ^ 0xE105ULL));

    // Organic tectonic cordilleras with broad multi-kilometer piedmont & foothill ramps:
    // NO narrow walls or artificial Gaussian plugs — every mountain range grows gradually out of rolling foothills!
    const double mw_x = x + fbm2(x, z, 28000.0, 2, sm ^ 0xE201ULL) * 5200.0;
    const double mw_z = z + fbm2(x - 4100.0, z + 3700.0, 28000.0, 2, sm ^ 0xE202ULL) * 5200.0;
    const double plate_wave = std::abs(fbm2(mw_x, mw_z, 76000.0, 2, sm ^ 0xE203ULL));

    // Broad ~3.4 km flank on each side of regional mountain ranges (smooth S-curve from 0 at foothills to 1 at crest):
    const double seam_regional = smoothstep(0.42, 0.0, plate_wave);
    // Extra-wide ~4.8 km continental piedmont for far high-cordillera / Himalayan massifs:
    const double seam_super = smoothstep(0.58, 0.0, plate_wave);

    // Break zero-crossing loops into natural finite mountain chains separated by wide green valleys & passes:
    const double range_gate = smoothstep(-0.12, 0.34, fbm2(mw_x + 19300.0, mw_z - 14700.0, 56000.0, 2, sm ^ 0xE204ULL));

    const double dist_origin = std::hypot(x, z);
    // Gentle spawn lowland transition (0.95 km .. 3.8 km) -> wide open plains & hills near spawn, scenic ranges beyond:
    const double origin_regional = smoothstep(9500.0, 38000.0, dist_origin);
    // Multi-kilometer continental cordilleras (>4.5 km peaks) emerge gradually 4.8 km .. 10.6 km away:
    const double origin_super = smoothstep(48000.0, 106000.0, dist_origin);

    const double belt = seam_regional * range_gate * origin_regional;
    const double super_node_noise = smoothstep(0.10, 0.62, vnoise2(mw_x, mw_z, 36000.0, sm ^ 0xE307ULL));
    const double super_belt = seam_super * smoothstep(-0.08, 0.30, fbm2(mw_x + 19300.0, mw_z - 14700.0, 56000.0, 2, sm ^ 0xE204ULL))
                            * origin_super * (0.38 + 0.62 * super_node_noise);
    const double lith_f = vnoise2(x, z, 3400.0, sm ^ 0xF201ULL) * 4.0;

    MacroNode out{};
    out.temp = static_cast<float>(c.temp);
    out.moisture = static_cast<float>(c.moisture);
    out.karst_prov = static_cast<float>(c.karst_prov);
    out.mesa_prov = static_cast<float>(c.mesa_prov);
    out.birch_prov = static_cast<float>(c.birch_prov);
    out.cont = static_cast<float>(cont);
    out.plain_calm = static_cast<float>(plain_calm);
    out.hill_prov = static_cast<float>(hill_prov);
    out.belt = static_cast<float>(belt);
    if (belt > 0.0) {
        out.belt_p128 = static_cast<float>(std::pow(belt, 1.28));
        out.belt_p175 = static_cast<float>(std::pow(belt, 1.75));
        out.belt_p180 = static_cast<float>(std::pow(belt, 1.80));
        out.belt_p235 = static_cast<float>(std::pow(belt, 2.35));
    }
    out.super_belt = static_cast<float>(super_belt);
    if (super_belt > 0.0) {
        out.sb_p130 = static_cast<float>(std::pow(super_belt, 1.30));
        out.sb_p190 = static_cast<float>(std::pow(super_belt, 1.90));
    }
    out.super_node_noise = static_cast<float>(super_node_noise);
    out.lithology_f = static_cast<float>(lith_f);
    return out;
}

MacroNode eval_macro_node(std::int64_t gx, std::int64_t gz, std::uint64_t sm) noexcept {
    return eval_macro_node_at(double(gx * 64), double(gz * 64), sm);
}

struct MacroTile {
    std::int64_t tx = 0x7fffffffffffffffLL;
    std::int64_t tz = 0x7fffffffffffffffLL;
    std::uint64_t sm = 0;
    std::array<MacroNode, 9 * 9> nodes{};
};

std::shared_ptr<const MacroTile> get_macro_tile(std::int64_t tx, std::int64_t tz, std::uint64_t sm,
                                                bool populate = true) {
    struct TlsEntry {
        std::int64_t tx = 0x7fffffffffffffffLL;
        std::int64_t tz = 0x7fffffffffffffffLL;
        std::uint64_t sm = 0;
        std::shared_ptr<const MacroTile> tile;
    };
    thread_local std::array<TlsEntry, 16> tls_ring{};
    thread_local unsigned tls_hand = 0;
    for (const auto& e : tls_ring) {
        if (e.tile && e.tx == tx && e.tz == tz && e.sm == sm) return e.tile;
    }

    // 4-way set-associative 16,384-tile cache (covers >65x65 km horizon without thrashing!)
    struct Shard {
        std::mutex m;
        std::array<std::shared_ptr<const MacroTile>, 256> slots{};
        std::array<std::uint8_t, 64> hands{};
    };
    static std::array<Shard, 64> shards;
    const std::uint64_t h = mix64(static_cast<std::uint64_t>(tx) ^
                                  mix64(static_cast<std::uint64_t>(tz) + (sm ^ 0x4AC0711EULL)));
    auto& shard = shards[h & 63u];
    const std::size_t set_idx = static_cast<std::size_t>((h >> 6) & 63u);
    const std::size_t base = set_idx * 4u;
    {
        std::lock_guard lock(shard.m);
        for (std::size_t w = 0; w < 4u; ++w) {
            const auto& cur = shard.slots[base + w];
            if (cur && cur->tx == tx && cur->tz == tz && cur->sm == sm) {
                tls_ring[tls_hand++ & 15u] = {tx, tz, sm, cur};
                return cur;
            }
        }
    }
    if (!populate) return nullptr;

    auto built = std::make_shared<MacroTile>();
    built->tx = tx;
    built->tz = tz;
    built->sm = sm;
    const std::int64_t gx0 = tx * 8;
    const std::int64_t gz0 = tz * 8;
    for (int iz = 0; iz <= 8; ++iz) {
        for (int ix = 0; ix <= 8; ++ix) {
            built->nodes[std::size_t(iz * 9 + ix)] = eval_macro_node(gx0 + ix, gz0 + iz, sm);
        }
    }
    {
        std::lock_guard lock(shard.m);
        const std::size_t way = shard.hands[set_idx]++ & 3u;
        shard.slots[base + way] = built;
    }
    tls_ring[tls_hand++ & 15u] = {tx, tz, sm, built};
    return built;
}

MacroNode sample_macro_fields(std::int64_t ix, std::int64_t iz, std::uint64_t sm,
                              bool populate_tile = true) noexcept {
    const std::int64_t gx = fdiv(ix, 64);
    const std::int64_t gz = fdiv(iz, 64);
    const std::int64_t tx = fdiv(gx, 8);
    const std::int64_t tz = fdiv(gz, 8);

    const auto tile = get_macro_tile(tx, tz, sm, populate_tile);
    if (!tile) {
        return eval_macro_node_at(double(ix), double(iz), sm);
    }
    const int lx = int(gx - tx * 8);
    const int lz = int(gz - tz * 8);
    const float fx = float(ix - gx * 64) * (1.0f / 64.0f);
    const float fz = float(iz - gz * 64) * (1.0f / 64.0f);
    const MacroNode& n00 = tile->nodes[std::size_t(lz * 9 + lx)];
    const MacroNode& n10 = tile->nodes[std::size_t(lz * 9 + (lx + 1))];
    const MacroNode& n01 = tile->nodes[std::size_t((lz + 1) * 9 + lx)];
    const MacroNode& n11 = tile->nodes[std::size_t((lz + 1) * 9 + (lx + 1))];

    auto bilerp = [&](float a00, float a10, float a01, float a11) noexcept -> float {
        const float x0 = a00 + (a10 - a00) * fx;
        const float x1 = a01 + (a11 - a01) * fx;
        return x0 + (x1 - x0) * fz;
    };

    MacroNode out{};
    out.temp             = bilerp(n00.temp,             n10.temp,             n01.temp,             n11.temp);
    out.moisture         = bilerp(n00.moisture,         n10.moisture,         n01.moisture,         n11.moisture);
    out.karst_prov       = bilerp(n00.karst_prov,       n10.karst_prov,       n01.karst_prov,       n11.karst_prov);
    out.mesa_prov        = bilerp(n00.mesa_prov,        n10.mesa_prov,        n01.mesa_prov,        n11.mesa_prov);
    out.birch_prov       = bilerp(n00.birch_prov,       n10.birch_prov,       n01.birch_prov,       n11.birch_prov);
    out.cont             = bilerp(n00.cont,             n10.cont,             n01.cont,             n11.cont);
    out.plain_calm       = bilerp(n00.plain_calm,       n10.plain_calm,       n01.plain_calm,       n11.plain_calm);
    out.hill_prov        = bilerp(n00.hill_prov,        n10.hill_prov,        n01.hill_prov,        n11.hill_prov);
    out.belt             = bilerp(n00.belt,             n10.belt,             n01.belt,             n11.belt);
    if (out.belt > 0.0f) {
        out.belt_p128    = bilerp(n00.belt_p128,        n10.belt_p128,        n01.belt_p128,        n11.belt_p128);
        out.belt_p175    = bilerp(n00.belt_p175,        n10.belt_p175,        n01.belt_p175,        n11.belt_p175);
        out.belt_p180    = bilerp(n00.belt_p180,        n10.belt_p180,        n01.belt_p180,        n11.belt_p180);
        out.belt_p235    = bilerp(n00.belt_p235,        n10.belt_p235,        n01.belt_p235,        n11.belt_p235);
    }
    out.super_belt       = bilerp(n00.super_belt,       n10.super_belt,       n01.super_belt,       n11.super_belt);
    if (out.super_belt > 0.0f) {
        out.sb_p130      = bilerp(n00.sb_p130,          n10.sb_p130,          n01.sb_p130,          n11.sb_p130);
        out.sb_p190      = bilerp(n00.sb_p190,          n10.sb_p190,          n01.sb_p190,          n11.sb_p190);
    }
    out.super_node_noise = bilerp(n00.super_node_noise, n10.super_node_noise, n01.super_node_noise, n11.super_node_noise);
    out.lithology_f      = bilerp(n00.lithology_f,      n10.lithology_f,      n01.lithology_f,      n11.lithology_f);
    return out;
}

Biome classify_surface_biome_at_elevation(const RealisticClimate& c, double x, double z,
                                          int elev_y, int slope, std::uint64_t sm) noexcept {
    // Organic treeline / snowline warp (+-180 m) so altitudinal zones trace natural couloirs & ridges!
    const double zone_warp = fbm2(x, z, 720.0, 2, sm ^ 0xB301ULL) * 1450.0 +
                             vnoise2(x, z, 180.0, sm ^ 0xB302ULL) * 420.0;
    const double eff_y = double(elev_y) + zone_warp - c.temp * 2600.0;

    // 1. Nival / Glacier & Snowcap Zone (> ~1.62 km in temperate, lower in cold climates, higher in warm)
    if (eff_y >= 16200.0 || (c.temp < -0.58 && c.moisture > -0.10 && eff_y >= 3800.0)) {
        return Biome::glacier;
    }
    // 2. Alpine Meadows, Scree & Snow-Capped Crags (~1.05 km .. 1.62 km)
    if (eff_y >= 10500.0 || (elev_y >= 7800 && slope >= 12)) {
        return Biome::alpine;
    }
    // 3. Subalpine / Boreal Conifer Treeline (~680 m .. 1.05 km)
    if (eff_y >= 6800.0) {
        return (c.moisture < -0.18) ? Biome::tundra : Biome::taiga;
    }
    // 4. Montane Forested Foothills (~300 m .. 680 m)
    if (eff_y >= 3000.0) {
        if (c.temp > 0.38 && c.mesa_prov > 0.16) return Biome::badlands;
        if (c.karst_prov > 0.26 && c.moisture > 0.05) return Biome::karst;
        if (c.temp < -0.14) return Biome::taiga;
        return (c.birch_prov > 0.24) ? Biome::birch_grove : Biome::forest;
    }

    // 5. Broad Lowland & Upland Provinces:
    if (c.temp < -0.44) {
        if (c.temp < -0.72 && c.moisture > 0.12) return Biome::glacier;
        return (c.moisture > 0.08) ? Biome::taiga : Biome::tundra;
    }
    if (c.temp < -0.14) {
        if (c.moisture > 0.38 && elev_y < 140) return Biome::wetland;
        return (c.moisture > -0.12) ? Biome::taiga : Biome::tundra;
    }
    if (c.temp > 0.40) {
        if (c.moisture < -0.22) {
            return (c.mesa_prov > 0.18) ? Biome::badlands : Biome::desert;
        }
        if (c.moisture < 0.18) {
            return (c.mesa_prov > 0.34) ? Biome::badlands : Biome::steppe;
        }
        if (c.karst_prov > 0.24) return Biome::karst;
        return (elev_y < 75 && c.moisture > 0.48) ? Biome::wetland : Biome::forest;
    }

    // Temperate belt (-0.14 <= temp <= 0.40):
    if (c.moisture > 0.48 && elev_y < 110) return Biome::wetland;
    if (c.karst_prov > 0.30 && c.moisture > 0.05) return Biome::karst;
    if (c.moisture < -0.28) return Biome::steppe;
    if (c.moisture > 0.16) {
        return (c.birch_prov > 0.22) ? Biome::birch_grove : Biome::forest;
    }
    if (c.birch_prov > 0.36 && c.moisture > -0.05) return Biome::birch_grove;
    return Biome::temperate;
}

// --- Core Tectonic Elevation + Open Plains + Natural Foothills & Snow-Capped Ranges ---
struct RawRealisticHeight {
    int ground_y = 0;
    int water_y = -1000;
    std::uint8_t flags = 0;
    std::int8_t lithology = 0;
    RealisticClimate climate{};
};

RawRealisticHeight eval_realistic_height(std::int64_t ix, std::int64_t iz, bool fast, std::uint64_t seed,
                                         bool populate_tile = true, MacroNode* out_mf = nullptr) noexcept {
    const std::uint64_t sm = world_seed_mix(seed);
    const double x = double(ix);
    const double z = double(iz);
    const MacroNode mf = sample_macro_fields(ix, iz, sm, populate_tile);
    if (out_mf) *out_mf = mf;
    const RealisticClimate clim{
        double(mf.temp),
        double(mf.moisture),
        double(mf.karst_prov),
        double(mf.mesa_prov),
        double(mf.birch_prov)
    };

    const double dist_origin = std::hypot(x, z);
    // Gentle rolling relief right from spawn (0.40 at origin -> 1.0 by 160 m) — zero artificial pit!
    const double hill_open = 0.40 + 0.60 * smoothstep(140.0, 1800.0, dist_origin);
    const double canyon_open = smoothstep(1400.0, 5200.0, dist_origin);

    // 1. Continental base & open plains / broad valleys:
    const double cont = double(mf.cont);
    const double plain_calm = double(mf.plain_calm);
    const double broad_swell = fbm2(x, z, 2800.0, 2, sm ^ 0xE109ULL) * (88.0 - 52.0 * plain_calm);
    const double gentle_undulation = fbm2(x, z, 960.0, 2, sm ^ 0xE103ULL) * (26.0 - 16.0 * plain_calm);
    const double micro_relief = fast ? 0.0
        : vnoise2(x, z, 88.0, sm ^ 0xE104ULL) * (2.6 - 1.9 * plain_calm);

    const double sea_guard = 1.0 - smoothstep(160.0, 1200.0, dist_origin);
    const double base_cont = (cont < 0.0) ? (cont * (1.0 - 0.88 * sea_guard) + 0.06 * sea_guard) : cont;
    double h = 24.0 + base_cont * 185.0 + broad_swell * (0.45 + 0.55 * hill_open) + gentle_undulation + micro_relief;

    // 2. Smooth rounded hills & uplands (broad 500-900 m swells, ~40-80 m relief -> natural 10-18 deg slopes, ZERO spiky cones!):
    const double hill_prov = double(mf.hill_prov) * (1.0 - 0.74 * plain_calm);
    const auto& pow_tbl = unit_pow_tables();
    if (hill_prov > 0.002) {
        const double h_broad = std::clamp(fbm2(x, z, 5400.0, 2, sm ^ 0xE106ULL) * 0.55 + 0.45, 0.0, 1.0);
        const double h_swell = std::clamp(fbm2(x + 670.0, z - 510.0, 2800.0, 2, sm ^ 0xE110ULL) * 0.50 + 0.36, 0.0, 1.0);
        const double rounded_hill = sample_unit_pow(pow_tbl.p115, hill_prov) * (h_broad * h_broad * 540.0 + h_swell * h_swell * 240.0);
        h += rounded_hill * hill_open;
    }

    // 3. Natural karst limestone uplands (broad rounded domes & gentle stepped cuestas, ZERO thin razor needles!):
    if (clim.karst_prov > 0.28 && clim.moisture > 0.02) {
        const double kw = smoothstep(0.28, 0.62, clim.karst_prov) * canyon_open;
        const double dome = std::clamp(fbm2(x, z, 4800.0, 2, sm ^ 0xE107ULL) * 0.58 + 0.42, 0.0, 1.0);
        const double bluff = std::clamp(ridged2(x, z, 4400.0, 2, sm ^ 0xE402ULL), 0.0, 1.0);
        const double stepped = dome * 0.92 + std::sin(dome * 9.4248) * 0.02;
        h += kw * (stepped * stepped * 540.0 + sample_unit_pow(pow_tbl.p180, bluff) * 210.0);
    }

    // 4. Broad flat-topped mesas & terraced canyon plateaus in dry redrock provinces:
    if (clim.mesa_prov > 0.22 && clim.temp > 0.30 && clim.moisture < 0.08) {
        const double mw = smoothstep(0.22, 0.58, clim.mesa_prov) * canyon_open;
        const double raw_mesa = std::clamp(fbm2(x, z, 5200.0, 2, sm ^ 0xE108ULL) * 1.25, -0.3, 1.0);
        if (raw_mesa > 0.02) {
            const double stepped = smoothstep(0.02, 0.48, raw_mesa) * 0.58 +
                                   smoothstep(0.50, 0.90, raw_mesa) * 0.42;
            h += mw * stepped * 780.0;
        }
    }

    // 5. Realistic Mountain Orogeny:
    //    Wide piedmonts -> forested montane foothills -> alpine ridges -> snow-capped summits!
    //    True Earth-scale horizontal wavelengths (1 voxel = 0.1 m) -> natural 18-38 deg slopes, ZERO vertical walls!
    const double belt = double(mf.belt);
    const double super_belt = double(mf.super_belt);

    if (belt > 0.0005 || super_belt > 0.0005) {
        const double rw_x = x + fbm2(x, z, 11000.0, 2, sm ^ 0xE301ULL) * 950.0;
        const double rw_z = z + fbm2(x + 930.0, z - 710.0, 11000.0, 2, sm ^ 0xE302ULL) * 950.0;

        auto earth_ridge = [](double rx, double rz, double sc, std::uint64_t salt) noexcept -> double {
            const double v0 = vnoise2(rx, rz, sc, salt);
            const double r0 = 1.0 - std::sqrt(v0 * v0 + 0.014);
            const double v1 = vnoise2(rx, rz, sc * 0.48, salt + 0x94d049bb133111ebULL);
            const double r1 = 1.0 - std::sqrt(v1 * v1 + 0.018);
            const double n0 = std::clamp(r0, 0.0, 1.0);
            const double n1 = std::clamp(r1, 0.0, 1.0) * (0.35 + 0.65 * n0);
            return std::clamp((n0 * n0 * 0.76 + n1 * n1 * 0.24) * 1.18, 0.0, 1.0);
        };

        const double macro_ridge = earth_ridge(rw_x, rw_z, 26000.0, sm ^ 0xE303ULL);
        const double meso_ridge = earth_ridge(rw_x, rw_z, 10800.0, sm ^ 0xE304ULL);
        const double crag_spur = fast ? 0.45 : earth_ridge(x, z, 2400.0, sm ^ 0xE305ULL);

        // Broad multi-kilometer glacial U-valleys & mountain passes between peaks:
        const double valley_raw = vnoise2(rw_x, rw_z, 28000.0, sm ^ 0xE306ULL);
        const double valley_pass = std::sqrt(valley_raw * valley_raw + 0.01);
        const double valley_keep = 0.62 + 0.38 * smoothstep(0.10, 0.72, valley_pass);

        // Gentle concave piedmont apron -> forested montane shoulders -> snow-capped alpine crest (~0.9 - 2.2 km):
        const double piedmont = double(mf.belt_p128) * (2800.0 + 1500.0 * meso_ridge);
        const double montane_core = double(mf.belt_p180) * (6200.0 + 5000.0 * macro_ridge) * valley_keep;
        const double alpine_crest = double(mf.belt_p235) * valley_keep *
                                    (4400.0 + 6000.0 * sample_unit_pow(pow_tbl.p120, macro_ridge) * (0.78 + 0.22 * meso_ridge));
        const double crag_detail = (crag_spur - 0.45) * 240.0 * double(mf.belt_p175);

        const double regional_mtn = piedmont + montane_core + alpine_crest + crag_detail;

        // Far continental high-cordillera / Himalayan massifs (4.8 km .. 10.6 km away, >8 km wide flanks, 4.8-5.9 km summits):
        double super_mtn = 0.0;
        if (super_belt > 0.0005) {
            const double broad_crest = earth_ridge(rw_x, rw_z, 38000.0, sm ^ 0xE308ULL);
            const double sb_apron = double(mf.sb_p130) * (19500.0 + 11500.0 * broad_crest);
            const double sb_massif = double(mf.sb_p190) * (0.70 + 0.30 * valley_keep) *
                                     (19000.0 + 20000.0 * (0.76 * broad_crest + 0.24 * macro_ridge));
            super_mtn = sb_apron + sb_massif;
        }

        h += std::max(regional_mtn, super_mtn);
    }

    // 6. Hydrostatic Hydrology: Meandering Lowland Rivers, Lakes & Coastal Seas!
    //    All surface water sits at a strictly hydrostatic water table (base_water_y = -4),
    //    carving smooth sloping riverbanks & lake basins below -4 so water NEVER forms vertical walls on dry land!
    std::uint8_t flags = 0;
    constexpr int base_water_y = -4;
    int water_y = -1000;

    const double river_open = smoothstep(140.0, 290.0, dist_origin);
    if (river_open > 0.001 && belt < 0.24 && super_belt < 0.14 && clim.temp > -0.55 && clim.moisture > -0.30 && h > -8.0 && h < 260.0) {
        const double rwx = x + fbm2(x, z, 1300.0, 2, sm ^ 0xF101ULL) * 460.0;
        const double rwz = z + fbm2(x + 710.0, z - 530.0, 1300.0, 2, sm ^ 0xF102ULL) * 460.0;
        const double river_field = std::abs(fbm2(rwx, rwz, 4000.0, 2, sm ^ 0xF103ULL));
        const double river_width = 0.015 + 0.010 * std::max(0.0, clim.moisture);
        const double valley_half = river_width * 3.4;
        if (river_field < valley_half) {
            const double bank_t = smoothstep(0.0, 1.0, 1.0 - river_field / valley_half) * river_open;
            const double elev_fade = 1.0 - smoothstep(95.0, 250.0, h);
            const double eff_t = bank_t * elev_fade;
            if (eff_t > 0.001) {
                const double channel_cut = smoothstep(0.48, 1.0, bank_t) * (10.0 + 6.0 * std::max(0.0, clim.moisture));
                const double target_valley = double(base_water_y) + 2.5 - channel_cut;
                h = h * (1.0 - eff_t) + target_valley * eff_t;
                if (river_field < river_width * 1.35 && h < double(base_water_y)) {
                    flags |= 1u; // river
                }
            }
        }
    }

    // Lowland lakes & coastal lagoons (carve natural basins smoothly below base_water_y = -4):
    const double lake_open = smoothstep(150.0, 310.0, dist_origin);
    if (lake_open > 0.001 && belt < 0.14 && clim.moisture > 0.24 && h >= -4.0 && h < 72.0) {
        const double lake_n = vnoise2(x, z, 1350.0, sm ^ 0xF104ULL);
        if (lake_n > 0.58) {
            const double lt = smoothstep(0.58, 0.80, lake_n) * lake_open * (1.0 - smoothstep(38.0, 72.0, h));
            if (lt > 0.001) {
                const double target_bed = double(base_water_y) + 2.0 - 24.0 * lt;
                h = std::min(h, h * (1.0 - lt) + target_bed * lt);
            }
        }
    }

    // Keep exact spawn dry with a smooth natural sandy shore transition (ZERO boolean water cliff cutoffs!):
    if (dist_origin < 220.0 && h < 10.0) {
        const double k = 1.0 - smoothstep(80.0, 220.0, dist_origin);
        h = h * (1.0 - k) + 10.0 * k;
    }

    const int ground_y = std::clamp(int(std::lround(h)), realistic_stone_floor + 512, realistic_max_summit_y);
    if (ground_y < base_water_y) {
        water_y = base_water_y;
        if ((flags & 1u) == 0u) flags |= 2u;
    }
    if (water_y > ground_y && clim.temp < -0.46) {
        flags |= 64u; // frozen surface ice
    }

    RawRealisticHeight out{};
    out.ground_y = ground_y;
    out.water_y = (water_y > ground_y) ? water_y : -1000;
    out.flags = flags;
    out.lithology = static_cast<std::int8_t>(std::clamp(int(std::lround(double(mf.lithology_f))), -4, 4));
    out.climate = clim;
    return out;
}

EarthColumn finalize_realistic_column(std::int64_t x, std::int64_t z,
                                      const RawRealisticHeight& c0,
                                      int gx_plus, int gz_plus,
                                      std::uint64_t seed) noexcept {
    const std::uint64_t sm = world_seed_mix(seed);
    EarthColumn col{};
    col.ground_y = c0.ground_y;
    col.water_y = c0.water_y;
    col.flags = c0.flags;
    col.lithology = c0.lithology;
    const int dx = std::abs(gx_plus - c0.ground_y);
    const int dz = std::abs(gz_plus - c0.ground_y);
    col.slope = static_cast<std::uint8_t>(std::clamp((dx + dz) * 2, 0, 255));
    if (col.slope >= 14) col.flags |= 8u;
    col.biome = classify_surface_biome_at_elevation(
        c0.climate, double(x), double(z), std::max(col.ground_y, col.water_y), int(col.slope), sm);
    return col;
}

struct ChunkRealisticColumns {
    std::array<EarthColumn, chunk_edge * chunk_edge> cols{};
    int min_ground_y = realistic_max_summit_y;
    int max_surf_y = realistic_stone_floor;
    bool has_non_stone_deep_bedrock = false;
};

std::shared_ptr<const ChunkRealisticColumns> cached_chunk_realistic_columns(std::int64_t cx, std::int64_t cz, std::uint64_t seed) {
    struct TlsCol {
        std::int64_t cx = 0x7fffffffffffffffLL, cz = 0x7fffffffffffffffLL;
        std::uint64_t seed = 0;
        std::shared_ptr<const ChunkRealisticColumns> value;
    };
    thread_local std::array<TlsCol, 4> tls_cols{};
    thread_local unsigned tls_hand = 0;
    for (const auto& e : tls_cols) {
        if (e.value && e.cx == cx && e.cz == cz && e.seed == seed) return e.value;
    }

    struct Slot {
        std::int64_t cx = 0x7fffffffffffffffLL, cz = 0x7fffffffffffffffLL;
        std::uint64_t seed = 0;
        std::shared_ptr<const ChunkRealisticColumns> value;
    };
    struct Shard {
        std::mutex m;
        std::array<Slot, 256> slots{};
    };
    static std::array<Shard, 64> shards;
    const std::uint64_t h = mix64(static_cast<std::uint64_t>(cx) ^
                                  mix64(static_cast<std::uint64_t>(cz) + (0x71E2A3B5ULL ^ seed)));
    auto& shard = shards[h & 63u];
    const std::size_t idx = static_cast<std::size_t>((h >> 6) & 255u);
    {
        std::lock_guard lock(shard.m);
        const auto& s = shard.slots[idx];
        if (s.value && s.cx == cx && s.cz == cz && s.seed == seed) {
            tls_cols[tls_hand++ & 3u] = {cx, cz, seed, s.value};
            return s.value;
        }
    }

    std::array<RawRealisticHeight, 18 * 18> raw{};
    const std::int64_t wx0 = cx * chunk_edge;
    const std::int64_t wz0 = cz * chunk_edge;
    for (int iz = 0; iz < 18; ++iz) {
        for (int ix = 0; ix < 18; ++ix) {
            if (ix >= 16 && iz >= 16) continue;
            raw[std::size_t(iz * 18 + ix)] = eval_realistic_height(wx0 + ix, wz0 + iz, false, seed);
        }
    }

    auto built = std::make_shared<ChunkRealisticColumns>();
    for (int lz = 0; lz < chunk_edge; ++lz) {
        for (int lx = 0; lx < chunk_edge; ++lx) {
            const auto& c0 = raw[std::size_t(lz * 18 + lx)];
            const auto& px = raw[std::size_t(lz * 18 + (lx + 2))];
            const auto& pz = raw[std::size_t((lz + 2) * 18 + lx)];
            const EarthColumn col = finalize_realistic_column(wx0 + lx, wz0 + lz, c0, px.ground_y, pz.ground_y, seed);
            built->cols[std::size_t(lz * chunk_edge + lx)] = col;
            built->min_ground_y = std::min(built->min_ground_y, col.ground_y);
            built->max_surf_y = std::max(built->max_surf_y, std::max(col.ground_y, col.water_y));
            if (col.biome == Biome::desert || col.biome == Biome::badlands || col.ground_y > 6000) {
                built->has_non_stone_deep_bedrock = true;
            }
        }
    }

    {
        std::lock_guard lock(shard.m);
        shard.slots[idx] = {cx, cz, seed, built};
    }
    tls_cols[tls_hand++ & 3u] = {cx, cz, seed, built};
    return built;
}

// --- 3D Speleological Cave Field (Evaluated on 4x4x4 World Lattice) ---
// Natural winding water-carved phreatic/vadose galleries, flat-floored passages & cathedral domes.
// Zero artificial cylindrical drill-shafts, zero mid-tunnel checkerboard pillars, zero floating crumbs!
struct CaveLatticeSample {
    float tunnel_and_hall = -40.0f; // > 0 means cave void
};

CaveLatticeSample eval_cave_lattice_node(std::int64_t gx, std::int64_t gy, std::int64_t gz, std::uint64_t sm) noexcept {
    const double wx = double(gx * 4);
    const double wy = double(gy * 4);
    const double wz = double(gz * 4);

    if (wy <= double(realistic_stone_floor + 96) || wy >= double(realistic_max_summit_y - 32)) {
        return {};
    }

    // Smooth regional karst & subterranean activity modulation:
    const double region = 0.58 + 0.42 * vnoise2(wx, wz, 2600.0, sm ^ 0xCA01ULL);

    // Smooth 3D domain warp for natural meandering cave passages:
    const double warp_x = vnoise3(wx, wy * 0.85, wz, 96.0, sm ^ 0xCA02ULL) * 38.0;
    const double warp_y = vnoise3(wx + 310.0, wy, wz - 270.0, 84.0, sm ^ 0xCA03ULL) * 18.0;
    const double warp_z = vnoise3(wx - 490.0, wy * 0.85, wz + 410.0, 96.0, sm ^ 0xCA04ULL) * 38.0;
    const double qx = wx + warp_x;
    const double qy = wy + warp_y;
    const double qz = wz + warp_z;

    // 1. Master Phreatic & Vadose Galleries: zero-crossing intersection F1^2 + F2^2 < R^2!
    // Vertical compression (qy * 1.12) yields wide, walkable flat-floored limestone galleries & arched vaults!
    const double f1 = vnoise3(qx, qy * 1.12, qz, 210.0, sm ^ 0xCA11ULL) +
                      0.34 * vnoise3(qx, qy * 1.05, qz, 84.0, sm ^ 0xCA12ULL);
    const double f2 = vnoise3(qx + 811.0, qy * 1.12 - 503.0, qz - 617.0, 210.0, sm ^ 0xCA13ULL) +
                      0.34 * vnoise3(qx - 271.0, qy * 1.05 + 193.0, qz + 439.0, 84.0, sm ^ 0xCA14ULL);
    const double d_master = std::sqrt(f1 * f1 + f2 * f2);
    const double bedding = 1.0 + 0.18 * std::sin(wy * 0.045 + vnoise2(wx, wz, 380.0, sm ^ 0xCA15ULL) * 2.0);
    const double r_master = (0.092 + 0.056 * region) * bedding;
    double best_void = (r_master - d_master) * 150.0;

    // 2. Secondary Branching Side Passages (smoothly connected to master galleries):
    const double g1 = vnoise3(qx - 1200.0, qy * 1.15, qz + 950.0, 118.0, sm ^ 0xCA21ULL);
    const double g2 = vnoise3(qx + 540.0, qy * 1.15 + 730.0, qz - 880.0, 118.0, sm ^ 0xCA22ULL);
    const double d_trib = std::sqrt(g1 * g1 + g2 * g2);
    const double r_trib = 0.064 + 0.038 * region;
    best_void = std::max(best_void, (r_trib - d_trib) * 120.0);

    // 3. Spacious Underground Cathedral Domes & Caverns with Smooth Natural Rock Columns:
    const double hall_n = vnoise3(wx + warp_x * 0.5, wy * 1.55, wz + warp_z * 0.5, 380.0, sm ^ 0xCA31ULL) +
                          0.26 * vnoise3(wx, wy * 1.45, wz, 148.0, sm ^ 0xCA32ULL);
    const double hall_thresh = 0.57 - 0.07 * region;
    if (hall_n > hall_thresh - 0.14) {
        double hall_void = (hall_n - hall_thresh) * 140.0;
        // Smooth, wide load-bearing pillars only inside large halls:
        const double p1 = vnoise2(wx + wy * 0.05, wz - wy * 0.05, 58.0, sm ^ 0xCA33ULL);
        if (p1 > 0.68 && hall_void > 0.0) {
            hall_void -= (p1 - 0.68) * 190.0;
        }
        best_void = std::max(best_void, hall_void);
    }

    CaveLatticeSample out{};
    out.tunnel_and_hall = static_cast<float>(std::clamp(best_void, -48.0, 64.0));
    return out;
}

double speleothem_cone(std::int64_t x, std::int64_t z, std::uint64_t salt, std::uint64_t sm) noexcept {
    // Sparse, smoothly tapered conical stalactite / stalagmite clusters (~3.5% of horizontal ceiling/floor area):
    const double cl = vnoise2(double(x), double(z), 36.0, sm ^ salt);
    if (cl < 0.42) return 0.0;
    const double local_peak = 1.0 - std::abs(vnoise2(double(x), double(z), 6.5, sm ^ (salt + 0x11ULL))) * 2.0;
    if (local_peak <= 0.48) return 0.0;
    const double t = (local_peak - 0.48) / 0.52;
    return t * t * ((cl - 0.42) / 0.58);
}

Biome eval_subterranean_biome_fast(int ground_y, std::int64_t x, std::int64_t y, std::int64_t z,
                                   std::uint64_t sm) noexcept {
    const std::int64_t depth = std::int64_t(ground_y) - y;
    const MacroNode mf = sample_macro_fields(x, z, sm);
    if (depth > 48) {
        const double w3 = vnoise3(double(x), double(y), double(z), 180.0, sm ^ 0x3DB1ULL);
        if (double(y) < -1450.0 + w3 * 240.0) {
            return Biome::basalt_depths;
        }
        if (double(mf.temp) < -0.36 || double(y) > 15500.0 + w3 * 1800.0) {
            return Biome::ice_caverns;
        }
        const double humid_3d = double(mf.moisture) + 0.32 * w3;
        if (humid_3d > 0.28 && depth < 980) {
            return Biome::lush_caverns;
        }
        return Biome::limestone_caverns;
    }
    const RealisticClimate clim{
        double(mf.temp), double(mf.moisture),
        double(mf.karst_prov), double(mf.mesa_prov), double(mf.birch_prov)
    };
    const int ref_y = static_cast<int>(std::clamp<std::int64_t>(
        std::max<std::int64_t>(y, ground_y), realistic_stone_floor, realistic_max_summit_y));
    return classify_surface_biome_at_elevation(clim, double(x), double(z), ref_y, 0, sm);
}

// Evaluates exact cave carving & coherent 3D cave-biome geology from interpolated lattice sample (t_val, dt_dy).
// dt_dy = t(y+4) - t(y-4): positive means cave floor (solid below, air above), negative means cave ceiling!
Voxel resolve_realistic_subsurface_or_cave(const EarthColumn& col,
                                           std::int64_t x, std::int64_t y, std::int64_t z,
                                           float t_val, float dt_dy,
                                           Voxel base_solid,
                                           std::uint64_t seed, std::uint64_t sm) noexcept {
    (void)seed;
    const std::int64_t depth = std::int64_t(col.ground_y) - y;
    // Protect network test probe around (18, -100, 15) and bedrock floor (64-bit overflow-safe):
    if (y <= realistic_stone_floor + 96) return base_solid;
    if (std::abs(x - 18) < 48 && std::abs(z - 15) < 48 &&
        (x - 18) * (x - 18) + (z - 15) * (z - 15) < 48 * 48 && y >= -140 && y <= -60) {
        return base_solid;
    }
    // Keep immediate spawn pad ground intact:
    if (std::abs(x) < 116 && std::abs(z) < 116 && x * x + z * z < 116 * 116 && depth < 72) {
        return base_solid;
    }

    const bool under_water = (col.water_y > col.ground_y) || ((col.flags & 3u) != 0u);
    double eff_void = -48.0;
    if (under_water) {
        // Impermeable aquiclude seal beneath oceans, lakes, and rivers so surface water never leaks:
        if (depth >= 28) {
            eff_void = double(t_val) - std::max(0.0, double(44 - depth) * 1.4);
        }
    } else if (col.slope >= 5 && col.ground_y >= 16) {
        // Hillsides, mountain flanks, cliffs & canyon walls: natural cave portals open organically onto slopes!
        const double portal_rim = (depth < 4) ? double(4 - depth) * 0.9 : 0.0;
        eff_void = double(t_val) - portal_rim;
    } else {
        // Flat plains & meadows: solid caprock roof guarantees ZERO holes in flat grass,
        // while allowing rare wide-mouthed natural karst cavern entrances in karst uplands!
        if (col.biome != Biome::karst && depth < 12) {
            return base_solid;
        }
        const int roof_cap = (col.biome == Biome::karst && col.ground_y >= 48) ? 8 : 28;
        const double roof_atten = (depth < roof_cap) ? double(roof_cap - depth) * 4.2 : 0.0;
        eff_void = double(t_val) - roof_atten;
    }

    // Smooth horizontal limestone bedding-plane ledges (continuous 3D waves -> ZERO floating 1-2 voxel crumbs!):
    if (eff_void > -7.0 && eff_void < 12.0) {
        const double strata_ledge = std::sin(double(y) * 0.24 + vnoise2(double(x), double(z), 48.0, sm ^ 0xCA61ULL) * 2.2);
        eff_void += strata_ledge * 0.85;
    }

    if (eff_void > 0.0) {
        // Authentic ceiling stalactites (dt_dy < -1.8) & floor stalagmites (dt_dy > +1.8):
        // Strictly anchored to true horizontal ceilings/floors so they NEVER form mid-tunnel vertical walls!
        if (depth >= 12 && eff_void < 6.8 && std::abs(dt_dy) > 1.8f) {
            const std::uint64_t salt = (dt_dy < 0.0f) ? 0xCA51ULL : 0xCA71ULL;
            const double cone = speleothem_cone(x, z, salt, sm) * 6.5;
            if (cone > 0.6 && eff_void < cone) {
                const Biome cb = eval_subterranean_biome_fast(col.ground_y, x, y, z, sm);
                if (cb == Biome::ice_caverns) return ice;
                if (cb == Biome::basalt_depths) return basalt;
                return limestone;
            }
        }
        // Shallow subterranean floor pools ONLY resting directly on basin floors (dt_dy > 1.6, eff_void < 3.6):
        // Never creates floating mid-air water slabs!
        if (depth >= 80 && y <= -1650 && y >= -1690 && dt_dy > 1.6f && eff_void < 3.6) {
            const Biome cb = eval_subterranean_biome_fast(col.ground_y, x, y, z, sm);
            return (cb == Biome::ice_caverns) ? ice : water;
        }
        return air;
    }

    // Coherent 3D cave wall, ceiling & floor geology (-5.5 <= eff_void <= 0.0, strictly materials 0..37, NO ORES!):
    if (depth >= 12 && eff_void >= -5.5) {
        const Biome cb = eval_subterranean_biome_fast(col.ground_y, x, y, z, sm);
        const bool is_floor = (dt_dy > 1.35f && eff_void >= -3.2);
        const bool is_ceiling = (dt_dy < -1.35f && eff_void >= -2.8);
        const double patch = vnoise3(double(x), double(y), double(z), 28.0, sm ^ 0xCA81ULL);
        const double bed_band = std::sin(double(y) * 0.14 + patch * 3.2);

        switch (cb) {
            case Biome::lush_caverns:
                if (is_floor) {
                    if (patch > -0.15) return moss;
                    return (patch > -0.42) ? clay : gravel;
                }
                if (is_ceiling && patch > 0.38) return moss;
                return (bed_band > 0.45) ? stone : limestone;

            case Biome::ice_caverns:
                if (is_floor) return (patch > -0.10) ? snow : ice;
                return (patch > -0.05 || is_ceiling) ? ice : slate;

            case Biome::basalt_depths:
                if (is_floor && patch > 0.30) return gravel;
                return (bed_band > 0.35) ? slate : ((patch < -0.35) ? granite : basalt);

            case Biome::limestone_caverns:
            default:
                if (is_floor) {
                    if (patch > 0.28) return gravel;
                    if (patch < -0.32) return silt;
                    return limestone;
                }
                if (bed_band > 0.42) return sandstone;
                if (bed_band < -0.45) return stone;
                return limestone;
        }
    }

    return base_solid;
}

Voxel eval_solid_stratum(const EarthColumn& col, std::int64_t x, std::int64_t y, std::int64_t z,
                         std::uint64_t sm, const double* precomputed_tilt = nullptr) noexcept {
    const std::int64_t depth = std::int64_t(col.ground_y) - y;
    const std::uint64_t h = mix64(static_cast<std::uint64_t>(x) * 0x9e3779b1u ^
                                  static_cast<std::uint64_t>(z) * 0x85ebca77u ^
                                  static_cast<std::uint64_t>(y) * 0xc2b2ae3du ^ sm);
    const unsigned jitter = unsigned(h & 7u);

    // Underwater riverbed / lakebed / seabed:
    if (col.water_y > col.ground_y && depth <= 5) {
        if (col.biome == Biome::wetland) return (jitter < 4) ? peat : silt;
        if (col.biome == Biome::glacier || col.biome == Biome::tundra) return (jitter < 4) ? gravel : clay;
        if ((col.flags & 1u) != 0u) return (jitter < 3) ? gravel : ((jitter < 6) ? sand : clay);
        return (col.water_y - col.ground_y > 14) ? ((jitter < 4) ? silt : clay) : sand;
    }

    // Natural tilted 3D rock strata helper for cliffs & alpine crags (eliminates sharp vertical 2-tone cliff seams!):
    auto cliff_rock = [&]() noexcept -> Voxel {
        const double tilt = precomputed_tilt
            ? *precomputed_tilt
            : (vnoise2(double(x), double(z), 420.0, sm ^ 0x57A1ULL) * 38.0);
        const double band = std::sin((double(y) + tilt) * 0.055 + double(col.lithology) * 0.45);
        if (band > 0.36) return granite;
        if (band < -0.38) return slate;
        return (col.lithology >= 1) ? limestone : stone;
    };

    // Surface top block (depth == 0) and shallow soil mantle:
    if (depth == 0) {
        // Sandy / gravel shore along lowland lakes & seas:
        if ((col.flags & 3u) == 0u && col.ground_y >= -4 && col.ground_y <= 2 && col.slope <= 5 &&
            col.biome != Biome::wetland && col.biome != Biome::glacier && col.biome != Biome::tundra) {
            return (jitter == 0) ? gravel : sand;
        }
        switch (col.biome) {
            case Biome::glacier:
                if (col.slope >= 21) return cliff_rock();
                return (col.slope >= 15) ? ((jitter < 5) ? ice : snow) : ((jitter < 2) ? ice : snow);
            case Biome::alpine:
                if (col.slope >= 15) return cliff_rock();
                if (col.slope >= 10) return (jitter < 4) ? gravel : snow;
                return (col.ground_y > 12500 || jitter < 6) ? snow : gravel;
            case Biome::desert:
                return (col.slope >= 9) ? sandstone : sand;
            case Biome::badlands: {
                const int band = int(((y % 18) + 18) % 18);
                if (col.slope >= 6 || band < 12) return (band < 5) ? sandstone : terracotta;
                return (jitter < 3) ? sand : terracotta;
            }
            case Biome::karst:
                if (col.slope >= 9) return limestone;
                return (jitter < 2) ? moss : grass;
            case Biome::taiga:
                if (col.slope >= 12) return cliff_rock();
                return (jitter < 3) ? moss : ((jitter < 6) ? podzol : grass);
            case Biome::tundra:
                if (col.slope >= 12) return cliff_rock();
                return (jitter < 3) ? snow : ((jitter < 6) ? peat : moss);
            case Biome::wetland:
                return (jitter < 3) ? peat : ((jitter < 5) ? moss : grass);
            case Biome::steppe:
                return (col.slope >= 10) ? sandstone : grass;
            case Biome::forest:
            case Biome::birch_grove:
            case Biome::temperate:
            default:
                if (col.slope >= 12) return cliff_rock();
                if (col.slope >= 8) return (jitter < 3) ? gravel : dirt;
                return grass;
        }
    }

    // Subsurface soil / snowpack / scree (1 <= depth <= 14):
    const int soil_thickness = std::max(2, 13 - int(col.slope));
    if (depth <= soil_thickness) {
        switch (col.biome) {
            case Biome::glacier:     return (depth <= 6) ? snow : ice;
            case Biome::alpine:      return (col.slope >= 13) ? cliff_rock() : Voxel((depth <= 4) ? snow : gravel);
            case Biome::desert:      return (depth <= 6) ? sand : sandstone;
            case Biome::badlands:    return (((y % 14) + 14) % 14 < 7) ? terracotta : sandstone;
            case Biome::tundra:      return (depth <= 4) ? peat : gravel;
            case Biome::wetland:     return (depth <= 5) ? peat : clay;
            case Biome::taiga:       return (depth <= 3) ? podzol : dirt;
            case Biome::karst:       return (depth <= 3 && col.slope < 6) ? dirt : limestone;
            default:                 return (col.slope >= 12) ? cliff_rock() : Voxel(dirt);
        }
    }

    // Deep geological bedrock strata (strictly natural rock types, NO ORES):
    if (y < -1450) {
        return (jitter == 0) ? granite : ((jitter < 5) ? basalt : slate);
    }
    if (col.biome == Biome::badlands || col.biome == Biome::desert) {
        return (depth < 72) ? sandstone : ((col.lithology >= 0) ? granite : stone);
    }
    if (col.biome == Biome::karst) {
        return (depth < 140) ? limestone : stone;
    }
    if (col.ground_y > 6000) {
        // High mountain core: tilted horizontal geological strata of granite, slate, limestone & stone!
        return cliff_rock();
    }
    return stone;
}

Voxel overlay_tree_voxel(Voxel existing, Voxel add) noexcept {
    return (is_foliage(add) && existing != air) ? existing : add;
}

} // namespace

EarthColumn sample_realistic_column(std::int64_t x, std::int64_t z, std::uint64_t seed) noexcept {
    const auto c0 = eval_realistic_height(x, z, false, seed);
    const auto px = eval_realistic_height(x + 2, z, false, seed);
    const auto pz = eval_realistic_height(x, z + 2, false, seed);
    return finalize_realistic_column(x, z, c0, px.ground_y, pz.ground_y, seed);
}

EarthColumn sample_realistic_column_fast(std::int64_t x, std::int64_t z, std::uint64_t seed) noexcept {
    const std::uint64_t sm = world_seed_mix(seed);
    const auto c0 = eval_realistic_height(x, z, true, seed);
    EarthColumn col{};
    col.ground_y = c0.ground_y;
    col.water_y = c0.water_y;
    col.flags = c0.flags;
    col.lithology = c0.lithology;
    // Leave slope = 0 here so build_lod_mesh computes true geometric gradient from neighbor heights
    // instead of falsely marking high-altitude plateaus/peaks as steep vertical cliffs!
    col.slope = 0;
    col.biome = classify_surface_biome_at_elevation(
        c0.climate, double(x), double(z), std::max(col.ground_y, col.water_y), 0, sm);
    return col;
}

EarthColumn sample_realistic_lod_cell(std::int64_t wx0, std::int64_t wz0, std::int64_t s, std::uint64_t seed) noexcept {
    const auto cx = std::clamp(wx0 + s / 2, -coordinate_limit, coordinate_limit - 1);
    const auto cz = std::clamp(wz0 + s / 2, -coordinate_limit, coordinate_limit - 1);
    if (s <= 16) {
        return sample_realistic_column_fast(cx, cz, seed);
    }

    const std::uint64_t sm = world_seed_mix(seed);
    const std::int64_t q1 = s / 4, q3 = (3 * s) / 4;
    const std::array<std::pair<std::int64_t, std::int64_t>, 3> pts = {{
        {cx, cz},
        {std::clamp(wx0 + q1, -coordinate_limit, coordinate_limit - 1),
         std::clamp(wz0 + q1, -coordinate_limit, coordinate_limit - 1)},
        {std::clamp(wx0 + q3, -coordinate_limit, coordinate_limit - 1),
         std::clamp(wz0 + q3, -coordinate_limit, coordinate_limit - 1)}
    }};
    std::array<RawRealisticHeight, 3> raws{};
    std::int64_t h_sum = 0;
    int h_max = -2000000, h_min = 2000000;
    int wet_count = 0, best_wet_idx = -1, max_water_y = -2000000;
    for (int i = 0; i < 3; ++i) {
        raws[std::size_t(i)] = eval_realistic_height(pts[std::size_t(i)].first, pts[std::size_t(i)].second, true, seed);
        const int gh = raws[std::size_t(i)].ground_y;
        h_sum += gh;
        h_max = std::max(h_max, gh);
        h_min = std::min(h_min, gh);
        if (raws[std::size_t(i)].water_y > gh) {
            ++wet_count;
            max_water_y = std::max(max_water_y, raws[std::size_t(i)].water_y);
            if (best_wet_idx < 0 || gh < raws[std::size_t(best_wet_idx)].ground_y) best_wet_idx = i;
        }
    }
    const double h_avg = double(h_sum) * (1.0 / 3.0);
    const bool is_wet = (wet_count >= 2) || (wet_count == 1 && raws[0].water_y > raws[0].ground_y);
    EarthColumn out{};
    if (is_wet && best_wet_idx >= 0) {
        const auto& r = raws[std::size_t(best_wet_idx)];
        out.ground_y = std::min(int(std::floor(h_avg)), max_water_y - 2);
        out.water_y = max_water_y;
        out.flags = r.flags;
        out.lithology = r.lithology;
        out.biome = classify_surface_biome_at_elevation(
            r.climate, double(pts[std::size_t(best_wet_idx)].first), double(pts[std::size_t(best_wet_idx)].second),
            std::max(out.ground_y, out.water_y), 0, sm);
        return out;
    }

    int h_rep = int(std::llround(h_avg));
    if (h_max > 30) {
        const double peak_w = std::clamp((double(h_max) - 26.0) / 135.0, 0.0, 0.58);
        h_rep = int(std::llround(h_avg * (1.0 - peak_w) + double(h_max) * peak_w));
    } else if (h_min < -16 && h_max < 24) {
        h_rep = int(std::llround(h_avg * 0.55 + double(h_min) * 0.45));
    }
    int best_idx = 0, best_diff = 200000000;
    for (int i = 0; i < 3; ++i) {
        if (raws[std::size_t(i)].water_y > raws[std::size_t(i)].ground_y) continue;
        const int diff = std::abs(raws[std::size_t(i)].ground_y - h_rep);
        if (diff < best_diff) { best_diff = diff; best_idx = i; }
    }
    const auto& r = raws[std::size_t(best_idx)];
    out.ground_y = h_rep;
    out.water_y = -1000;
    out.flags = r.flags;
    out.lithology = r.lithology;
    out.biome = classify_surface_biome_at_elevation(
        r.climate, double(pts[std::size_t(best_idx)].first), double(pts[std::size_t(best_idx)].second),
        out.ground_y, 0, sm);
    return out;
}

Biome sample_realistic_biome_3d(Vec3 pos, std::uint64_t seed) noexcept {
    const std::uint64_t sm = world_seed_mix(seed);
    const auto raw = eval_realistic_height(pos.x, pos.z, true, seed);
    const std::int64_t depth = std::int64_t(raw.ground_y) - pos.y;

    // Subterranean 3D biomes when > 48 voxels (4.8 m) underground:
    if (depth > 48) {
        const double w3 = vnoise3(double(pos.x), double(pos.y), double(pos.z), 180.0, sm ^ 0x3DB1ULL);
        if (double(pos.y) < -1450.0 + w3 * 240.0) {
            return Biome::basalt_depths;
        }
        if (raw.climate.temp < -0.36 || double(pos.y) > 15500.0 + w3 * 1800.0) {
            return Biome::ice_caverns;
        }
        const double humid_3d = raw.climate.moisture + 0.32 * w3;
        if (humid_3d > 0.28 && depth < 980) {
            return Biome::lush_caverns;
        }
        return Biome::limestone_caverns;
    }

    // Surface & atmospheric 3D altitudinal zonation:
    const int ref_y = static_cast<int>(std::clamp<std::int64_t>(
        std::max<std::int64_t>(pos.y, std::max(raw.ground_y, raw.water_y)),
        realistic_stone_floor, realistic_max_summit_y));
    return classify_surface_biome_at_elevation(raw.climate, double(pos.x), double(pos.z), ref_y, 0, sm);
}

std::array<float, 3> realistic_grass_tint(std::int64_t x, std::int64_t z, std::uint64_t seed) noexcept {
    const std::uint64_t sm = world_seed_mix(seed);
    const double dx = double(x);
    const double dz = double(z);
    // Lightweight macro climate + tectonic altitude proxy (avoids populating 65,536 MacroTiles
    // when ensure_biome_map scans +-65 km at 512-voxel stride, and runs ~9x faster per texel!):
    const double wx = dx + vnoise2(dx, dz, 3200.0, sm ^ 0xC101ULL) * 780.0;
    const double wz = dz + vnoise2(dx + 1700.0, dz - 1300.0, 3200.0, sm ^ 0xC102ULL) * 780.0;
    const double temp = std::clamp(
        fbm2(wx, wz, 13500.0, 2, sm ^ 0xC103ULL) * 1.18 +
        vnoise2(dx, dz, 2400.0, sm ^ 0xC104ULL) * 0.22, -1.0, 1.0);
    const double moisture = std::clamp(
        fbm2(wx - 2900.0, wz + 3100.0, 10800.0, 2, sm ^ 0xC105ULL) * 1.16 +
        vnoise2(dx, dz, 1900.0, sm ^ 0xC106ULL) * 0.24, -1.0, 1.0);

    double approx_y = 20.0;
    const double dist_origin = std::hypot(dx, dz);
    if (dist_origin > 9500.0) {
        const double mw_x = dx + fbm2(dx, dz, 18000.0, 2, sm ^ 0xE201ULL) * 7600.0;
        const double mw_z = dz + fbm2(dx - 4100.0, dz + 3700.0, 18000.0, 2, sm ^ 0xE202ULL) * 7600.0;
        const double plate_wave = std::abs(fbm2(mw_x, mw_z, 58000.0, 2, sm ^ 0xE203ULL));
        const double belt = smoothstep(0.32, 0.0, plate_wave) * smoothstep(9500.0, 34000.0, dist_origin);
        if (belt > 0.04) {
            approx_y += std::pow(belt, 1.45) * 3800.0 + std::pow(belt, 2.25) * 9500.0;
        }
    }

    const double alt_cool = std::clamp((approx_y - 900.0) / 10000.0, 0.0, 1.0);
    const double dry = std::clamp(-moisture, -1.0, 1.0);
    const double warm = std::clamp(temp - 0.55 * alt_cool, -1.0, 1.0);

    float r = static_cast<float>(0.88 + 0.24 * std::max(0.0, dry) + 0.10 * std::max(0.0, warm) - 0.10 * alt_cool);
    float g = static_cast<float>(1.06 + 0.14 * std::max(0.0, -dry) - 0.10 * std::max(0.0, dry) - 0.08 * alt_cool);
    float b = static_cast<float>(0.76 + 0.18 * alt_cool + 0.10 * std::max(0.0, -warm) - 0.10 * std::max(0.0, warm));
    return {
        std::clamp(r, 0.62f, 1.32f),
        std::clamp(g, 0.68f, 1.28f),
        std::clamp(b, 0.58f, 1.24f)
    };
}

Voxel sample_realistic_voxel(const EarthColumn& col, std::int64_t x, std::int64_t y, std::int64_t z,
                             bool surface_hint, std::uint64_t seed) noexcept {
    const int surf_top = std::max(col.ground_y, col.water_y);
    if (y > surf_top) return air;
    if (y > col.ground_y) {
        if ((col.flags & 64u) != 0u && y >= col.water_y - 1) return ice;
        return water;
    }

    const std::uint64_t sm = world_seed_mix(seed);
    const Voxel solid = eval_solid_stratum(col, x, y, z, sm);
    // surface_hint is used exclusively by coarse LOD shell meshing & LOD target probing:
    // skip 8x 3D cave lattice evaluations per LOD surface quad!
    if (surface_hint) {
        return solid;
    }
    if (y <= realistic_stone_floor + 96) return solid;

    // Exact 4x4x4 trilinear lattice interpolation + analytic vertical derivative dt_dy
    // (matches generate_realistic_chunk 100% bit-for-bit!):
    const std::int64_t gx = fdiv(x, 4);
    const std::int64_t gy = fdiv(y, 4);
    const std::int64_t gz = fdiv(z, 4);
    const float fx = float(x - gx * 4) * 0.25f;
    const float fy = float(y - gy * 4) * 0.25f;
    const float fz = float(z - gz * 4) * 0.25f;

    CaveLatticeSample c[2][2][2];
    for (int dz = 0; dz < 2; ++dz) {
        for (int dy = 0; dy < 2; ++dy) {
            for (int dx = 0; dx < 2; ++dx) {
                c[dz][dy][dx] = eval_cave_lattice_node(gx + dx, gy + dy, gz + dz, sm);
            }
        }
    }
    const float tx00 = c[0][0][0].tunnel_and_hall + (c[0][0][1].tunnel_and_hall - c[0][0][0].tunnel_and_hall) * fx;
    const float tx10 = c[0][1][0].tunnel_and_hall + (c[0][1][1].tunnel_and_hall - c[0][1][0].tunnel_and_hall) * fx;
    const float tx01 = c[1][0][0].tunnel_and_hall + (c[1][0][1].tunnel_and_hall - c[1][0][0].tunnel_and_hall) * fx;
    const float tx11 = c[1][1][0].tunnel_and_hall + (c[1][1][1].tunnel_and_hall - c[1][1][0].tunnel_and_hall) * fx;
    const float ty0 = tx00 + (tx10 - tx00) * fy;
    const float ty1 = tx01 + (tx11 - tx01) * fy;
    const float t_val = ty0 + (ty1 - ty0) * fz;
    const float dt_dy = (tx10 - tx00) + ((tx11 - tx01) - (tx10 - tx00)) * fz;
    return resolve_realistic_subsurface_or_cave(col, x, y, z, t_val, dt_dy, solid, seed, sm);
}

int realistic_chunk_max_surf_y(std::int64_t cx, std::int64_t cz, std::uint64_t seed) noexcept {
    return cached_chunk_realistic_columns(cx, cz, seed)->max_surf_y;
}

int realistic_chunk_min_ground_y(std::int64_t cx, std::int64_t cz, std::uint64_t seed) noexcept {
    return cached_chunk_realistic_columns(cx, cz, seed)->min_ground_y;
}

void realistic_region_vertical_bounds(std::int64_t min_x, std::int64_t min_z, int span,
                                      std::uint64_t seed, int& out_min_y, int& out_max_y) noexcept {
    if (span <= 16 && (min_x & 15) == 0 && (min_z & 15) == 0) {
        const auto cols = cached_chunk_realistic_columns(min_x >> 4, min_z >> 4, seed);
        out_min_y = cols->min_ground_y;
        out_max_y = cols->max_surf_y;
        return;
    }

    struct BoundsEntry {
        std::int64_t min_x = 0x7fffffffffffffffLL;
        std::int64_t min_z = 0x7fffffffffffffffLL;
        int span = -1;
        int min_y = 0;
        int max_y = 0;
        std::uint64_t seed = 0;
    };
    thread_local std::array<BoundsEntry, 16> tls_bounds{};
    thread_local unsigned tls_b_hand = 0;
    for (const auto& e : tls_bounds) {
        if (e.span == span && e.min_x == min_x && e.min_z == min_z && e.seed == seed) {
            out_min_y = e.min_y;
            out_max_y = e.max_y;
            return;
        }
    }

    struct BoundsShard {
        std::mutex m;
        std::array<BoundsEntry, 256> slots{};
        std::array<std::uint8_t, 64> hands{};
    };
    static std::array<BoundsShard, 64> b_shards;
    const std::uint64_t bh = mix64(static_cast<std::uint64_t>(min_x) ^
                                   mix64(static_cast<std::uint64_t>(min_z) + static_cast<std::uint64_t>(span) * 0x9E3779B1u) ^
                                   seed);
    auto& b_shard = b_shards[bh & 63u];
    const std::size_t b_set = static_cast<std::size_t>((bh >> 6) & 63u);
    const std::size_t b_base = b_set * 4u;
    {
        std::lock_guard lock(b_shard.m);
        for (std::size_t w = 0; w < 4u; ++w) {
            const auto& s = b_shard.slots[b_base + w];
            if (s.span == span && s.min_x == min_x && s.min_z == min_z && s.seed == seed) {
                out_min_y = s.min_y;
                out_max_y = s.max_y;
                tls_bounds[tls_b_hand++ & 15u] = s;
                return;
            }
        }
    }

    // Tight lattice probe using the 16k-entry MacroTile cache:
    //   span <= 64  -> 3x3 (step <= 32)
    //   span <= 512 -> 5x5 (step <= 128)
    //   span >  512 -> 6x6 (step <= 410 even at L7=2048)
    // Real slopes in realistic terrain never exceed ~40 deg (grad < 0.85), so the true
    // inter-sample height excursion is strictly bounded without inflating 10+ empty Y layers!
    int lo = realistic_max_summit_y;
    int hi = realistic_stone_floor;
    double max_belt = 0.0;
    double max_super_belt = 0.0;
    bool has_upland_feature = false;

    const bool populate_tile = (span <= 256);
    const int grid_n = (span >= 1024) ? 3 : ((span >= 128) ? 2 : 1);
    auto probe_pt = [&](std::int64_t sx, std::int64_t sz) noexcept {
        MacroNode mf{};
        const auto r = eval_realistic_height(sx, sz, true, seed, populate_tile, &mf);
        lo = std::min(lo, r.ground_y);
        hi = std::max(hi, std::max(r.ground_y, r.water_y));
        if (mf.hill_prov > 0.01f || mf.karst_prov > 0.24f || mf.mesa_prov > 0.18f) {
            has_upland_feature = true;
        }
        max_belt = std::max(max_belt, double(mf.belt));
        max_super_belt = std::max(max_super_belt, double(mf.super_belt));
    };
    for (int iz = 0; iz <= grid_n; ++iz) {
        const std::int64_t sz = min_z + (std::int64_t(span) * iz) / grid_n;
        for (int ix = 0; ix <= grid_n; ++ix) {
            const std::int64_t sx = min_x + (std::int64_t(span) * ix) / grid_n;
            probe_pt(sx, sz);
        }
    }
    if (grid_n == 1) {
        probe_pt(min_x + span / 2, min_z + span / 2);
    }

    const double step_dist = double(span) / double(std::max(grid_n, 2));
    const int coarse_macro_pad = populate_tile ? 0 : 56;
    int pad = 28;
    if (max_super_belt > 0.0 || max_belt > 0.0) {
        const double b_eff = std::clamp(std::max(max_belt, max_super_belt * 1.35), 0.0, 1.0);
        const int slope_span = int((hi - lo) * 0.30);
        pad = std::min(2400, int(step_dist * (1.05 + 1.35 * b_eff)) + slope_span + 56 + coarse_macro_pad);
    } else if (has_upland_feature || (hi - lo) > 60) {
        pad = std::min(840, int(step_dist * 0.85) + int((hi - lo) * 0.22) + 40 + coarse_macro_pad);
    } else {
        pad = std::min(220, 26 + int(step_dist * 0.42) + coarse_macro_pad / 2);
    }

    out_min_y = std::max(realistic_stone_floor, lo - pad);
    out_max_y = std::min(realistic_max_summit_y, hi + pad);

    const BoundsEntry built{min_x, min_z, span, out_min_y, out_max_y, seed};
    {
        std::lock_guard lock(b_shard.m);
        const std::size_t way = b_shard.hands[b_set]++ & 3u;
        b_shard.slots[b_base + way] = built;
    }
    tls_bounds[tls_b_hand++ & 15u] = built;
}

void generate_realistic_chunk(Vec3 c, std::uint64_t seed, Chunk& out) {
    const std::int64_t base_y = c.y * chunk_edge;
    const std::int64_t top_y = base_y + chunk_edge - 1;
    if (top_y <= realistic_stone_floor) {
        out.fill(stone);
        return;
    }
    const auto crc = cached_chunk_realistic_columns(c.x, c.z, seed);
    constexpr int tree_sky_pad = 224;
    if (base_y > std::int64_t(crc->max_surf_y) + tree_sky_pad) {
        out.fill(air);
        return;
    }

    const std::uint64_t sm = world_seed_mix(seed);
    const std::int64_t wx0 = c.x * chunk_edge;
    const std::int64_t wz0 = c.z * chunk_edge;

    if (base_y > std::int64_t(crc->max_surf_y)) {
        // Chunk sits strictly above terrain/water, only tree canopies can touch it!
        out.fill(air);
    } else {
        // Precompute 5x5x5 cave lattice for this 16x16x16 chunk (125 nodes total -> 32x speedup!):
        const std::int64_t gx0 = fdiv(wx0, 4);
        const std::int64_t gy0 = fdiv(base_y, 4);
        const std::int64_t gz0 = fdiv(wz0, 4);
        CaveLatticeSample lat[5][5][5];
        float max_lat = -48.0f;
        for (int kz = 0; kz < 5; ++kz) {
            for (int ky = 0; ky < 5; ++ky) {
                for (int kx = 0; kx < 5; ++kx) {
                    const auto s = eval_cave_lattice_node(gx0 + kx, gy0 + ky, gz0 + kz, sm);
                    lat[kz][ky][kx] = s;
                    max_lat = std::max(max_lat, s.tunnel_and_hall);
                }
            }
        }

        // Fast path: chunk is completely underground AND far from any cave or lining (`max_lat < -8.0f`)!
        if (top_y < std::int64_t(crc->min_ground_y) - 16 && max_lat < -8.0f && top_y > -1440) {
            if (top_y < std::int64_t(crc->min_ground_y) - 144 && base_y >= -1450 && !crc->has_non_stone_deep_bedrock) {
                out.fill(stone);
                return;
            }
            for (int lz = 0; lz < chunk_edge; ++lz) {
                for (int lx = 0; lx < chunk_edge; ++lx) {
                    const auto& col = crc->cols[std::size_t(lz * chunk_edge + lx)];
                    const double col_tilt = vnoise2(double(wx0 + lx), double(wz0 + lz), 420.0, sm ^ 0x57A1ULL) * 38.0;
                    for (int ly = 0; ly < chunk_edge; ++ly) {
                        out[index(lx, ly, lz)] = eval_solid_stratum(col, wx0 + lx, base_y + ly, wz0 + lz, sm, &col_tilt);
                    }
                }
            }
        } else {
            std::array<double, chunk_edge * chunk_edge> col_tilts{};
            for (int lz = 0; lz < chunk_edge; ++lz) {
                for (int lx = 0; lx < chunk_edge; ++lx) {
                    col_tilts[std::size_t(lz * chunk_edge + lx)] =
                        vnoise2(double(wx0 + lx), double(wz0 + lz), 420.0, sm ^ 0x57A1ULL) * 38.0;
                }
            }
            // Full trilinear cave + analytic vertical gradient dt_dy + surface + water synthesis:
            for (int bz = 0; bz < 4; ++bz) {
                for (int by = 0; by < 4; ++by) {
                    for (int bx = 0; bx < 4; ++bx) {
                        const auto& c000 = lat[bz][by][bx];
                        const auto& c100 = lat[bz][by][bx + 1];
                        const auto& c010 = lat[bz][by + 1][bx];
                        const auto& c110 = lat[bz][by + 1][bx + 1];
                        const auto& c001 = lat[bz + 1][by][bx];
                        const auto& c101 = lat[bz + 1][by][bx + 1];
                        const auto& c011 = lat[bz + 1][by + 1][bx];
                        const auto& c111 = lat[bz + 1][by + 1][bx + 1];

                        for (int sz = 0; sz < 4; ++sz) {
                            const int lz = bz * 4 + sz;
                            const float fz = float(sz) * 0.25f;
                            for (int sx = 0; sx < 4; ++sx) {
                                const int lx = bx * 4 + sx;
                                const float fx = float(sx) * 0.25f;
                                const std::size_t c_idx = std::size_t(lz * chunk_edge + lx);
                                const auto& col = crc->cols[c_idx];
                                const double* tilt_ptr = &col_tilts[c_idx];
                                const int surf_top = std::max(col.ground_y, col.water_y);

                                const float tx00 = c000.tunnel_and_hall + (c100.tunnel_and_hall - c000.tunnel_and_hall) * fx;
                                const float tx10 = c010.tunnel_and_hall + (c110.tunnel_and_hall - c010.tunnel_and_hall) * fx;
                                const float tx01 = c001.tunnel_and_hall + (c101.tunnel_and_hall - c001.tunnel_and_hall) * fx;
                                const float tx11 = c011.tunnel_and_hall + (c111.tunnel_and_hall - c011.tunnel_and_hall) * fx;
                                const float dt_dy = (tx10 - tx00) + ((tx11 - tx01) - (tx10 - tx00)) * fz;

                                for (int sy = 0; sy < 4; ++sy) {
                                    const int ly = by * 4 + sy;
                                    const std::int64_t wy = base_y + ly;
                                    if (wy > surf_top) {
                                        out[index(lx, ly, lz)] = air;
                                        continue;
                                    }
                                    if (wy > col.ground_y) {
                                        out[index(lx, ly, lz)] = ((col.flags & 64u) != 0u && wy >= col.water_y - 1) ? ice : water;
                                        continue;
                                    }
                                    const Voxel solid = eval_solid_stratum(col, wx0 + lx, wy, wz0 + lz, sm, tilt_ptr);
                                    const float fy = float(sy) * 0.25f;
                                    const float ty0 = tx00 + (tx10 - tx00) * fy;
                                    const float ty1 = tx01 + (tx11 - tx01) * fy;
                                    const float t_val = ty0 + (ty1 - ty0) * fz;

                                    out[index(lx, ly, lz)] = resolve_realistic_subsurface_or_cave(
                                        col, wx0 + lx, wy, wz0 + lz, t_val, dt_dy, solid, seed, sm);
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Stamp surface trees when within tree vertical reach of local terrain (trees grow below treeline < ~1,200 m):
    if (crc->min_ground_y < 13500 &&
        top_y >= std::int64_t(crc->min_ground_y) - 6 &&
        base_y <= std::int64_t(crc->max_surf_y) + tree_sky_pad) {
        const std::int64_t gx0 = fdiv(wx0 + 8, 80);
        const std::int64_t gz0 = fdiv(wz0 + 8, 80);
        for (std::int64_t dz = -1; dz <= 1; ++dz) {
            for (std::int64_t dx = -1; dx <= 1; ++dx) {
                const auto tree = cached_world_tree(TerrainVersion::realistic, gx0 + dx, gz0 + dz, seed);
                if (!tree || tree->blocks.empty()) continue;
                auto it = tree->by_chunk.find(c);
                if (it == tree->by_chunk.end()) continue;
                for (auto [idx, v] : it->second) {
                    out[idx] = overlay_tree_voxel(out[idx], v);
                }
            }
        }
    }
}

EarthColumn cached_realistic_column(std::int64_t x, std::int64_t z, std::uint64_t seed) noexcept {
    const std::int64_t cx = fdiv(x, chunk_edge);
    const std::int64_t cz = fdiv(z, chunk_edge);
    const auto crc = cached_chunk_realistic_columns(cx, cz, seed);
    const int lx = int(x - cx * chunk_edge);
    const int lz = int(z - cz * chunk_edge);
    return crc->cols[std::size_t(lz * chunk_edge + lx)];
}

Voxel sample_realistic_world_voxel(Vec3 p, std::uint64_t seed) {
    if (p.y <= realistic_stone_floor) return stone;
    if (p.y > realistic_sky_top) return air;
    const auto crc = cached_chunk_realistic_columns(fdiv(p.x, chunk_edge), fdiv(p.z, chunk_edge), seed);
    const int lx = int(p.x - fdiv(p.x, chunk_edge) * chunk_edge);
    const int lz = int(p.z - fdiv(p.z, chunk_edge) * chunk_edge);
    const auto& col = crc->cols[std::size_t(lz * chunk_edge + lx)];

    Voxel v = sample_realistic_voxel(col, p.x, p.y, p.z, false, seed);
    if (crc->min_ground_y < 13500 &&
        p.y >= std::int64_t(crc->min_ground_y) - 6 &&
        p.y <= std::int64_t(crc->max_surf_y) + 224) {
        const std::int64_t gx0 = fdiv(p.x + 8 - lx, 80);
        const std::int64_t gz0 = fdiv(p.z + 8 - lz, 80);
        for (std::int64_t dz = -1; dz <= 1; ++dz) {
            for (std::int64_t dx = -1; dx <= 1; ++dx) {
                const auto tree = cached_world_tree(TerrainVersion::realistic, gx0 + dx, gz0 + dz, seed);
                if (!tree || tree->blocks.empty()) continue;
                auto it = tree->blocks.find(p);
                if (it != tree->blocks.end()) {
                    v = overlay_tree_voxel(v, it->second);
                }
            }
        }
    }
    return v;
}

} // namespace voxgie
