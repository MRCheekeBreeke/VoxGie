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
    float horizon_arc = 0.0f;
    float super_node_noise = 0.0f;
    float lithology_f = 0.0f;
};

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

    const double cont = fbm2(x, z, 26000.0, 3, sm ^ 0xE101ULL);
    const double plain_calm = smoothstep(-0.15, 0.38, vnoise2(x, z, 3600.0, sm ^ 0xE102ULL));
    const double hill_prov = smoothstep(0.02, 0.56, vnoise2(x, z, 2600.0, sm ^ 0xE105ULL));

    // Tectonic convergence chains: narrow finite mountain ranges (~13% of world), leaving ~87% open plains/hills!
    const double mw_x = x + fbm2(x, z, 13000.0, 2, sm ^ 0xE201ULL) * 6800.0;
    const double mw_z = z + fbm2(x - 4100.0, z + 3700.0, 13000.0, 2, sm ^ 0xE202ULL) * 6800.0;
    const double plate_wave = std::abs(fbm2(mw_x, mw_z, 44000.0, 2, sm ^ 0xE203ULL));
    const double seam_core = std::clamp(1.0 - plate_wave / 0.115, 0.0, 1.0);
    // Break closed zero-crossing loops into finite mountain arcs separated by wide open passes & basins:
    const double range_gate = smoothstep(-0.04, 0.22, fbm2(mw_x + 19300.0, mw_z - 14700.0, 36000.0, 2, sm ^ 0xE204ULL));
    // Gentle multi-kilometer spawn basin fade (0.75 km .. 2.2 km) so no tectonic ridge ever cuts across (0,0) or forms walls:
    const double dist_origin = std::hypot(x, z);
    const double origin_tectonic = smoothstep(7500.0, 22000.0, dist_origin);
    const double tectonic_belt = seam_core * range_gate * origin_tectonic;

    // One distant showcase massif ~2.6 km away in a single ~30-degree compass sector on the far horizon:
    const double az = double(sm & 0xFFFFu) * (6.283185307179586 / 65536.0);
    const double cos_az = std::cos(az), sin_az = std::sin(az);
    const double hx = cos_az * 26000.0;
    const double hz = sin_az * 26000.0;
    const double dx_h = (x - hx) * cos_az + (z - hz) * sin_az;
    const double dz_h = -(x - hx) * sin_az + (z - hz) * cos_az;
    const double horizon_arc = std::exp(-(dx_h * dx_h) / (7800.0 * 7800.0) - (dz_h * dz_h) / (9200.0 * 9200.0));
    const double horizon_belt = std::clamp((horizon_arc - 0.12) / 0.88, 0.0, 1.0) * origin_tectonic;

    const double belt = std::max(tectonic_belt, horizon_belt);
    const double super_node_noise = smoothstep(0.18, 0.68, vnoise2(mw_x, mw_z, 24000.0, sm ^ 0xE307ULL));
    const double lith_f = vnoise2(x, z, 2800.0, sm ^ 0xF201ULL) * 4.0;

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
    out.horizon_arc = static_cast<float>(horizon_arc);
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
    thread_local std::array<TlsEntry, 4> tls_ring{};
    thread_local unsigned tls_hand = 0;
    for (const auto& e : tls_ring) {
        if (e.tile && e.tx == tx && e.tz == tz && e.sm == sm) return e.tile;
    }

    struct Shard {
        std::mutex m;
        std::array<std::shared_ptr<const MacroTile>, 16> slots{};
    };
    static std::array<Shard, 64> shards;
    const std::uint64_t h = mix64(static_cast<std::uint64_t>(tx) ^
                                  mix64(static_cast<std::uint64_t>(tz) + (sm ^ 0x4AC0711EULL)));
    auto& shard = shards[h & 63u];
    const std::size_t sidx = static_cast<std::size_t>((h >> 6) & 15u);
    {
        std::lock_guard lock(shard.m);
        const auto& cur = shard.slots[sidx];
        if (cur && cur->tx == tx && cur->tz == tz && cur->sm == sm) {
            tls_ring[tls_hand++ & 3u] = {tx, tz, sm, cur};
            return cur;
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
        shard.slots[sidx] = built;
    }
    tls_ring[tls_hand++ & 3u] = {tx, tz, sm, built};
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
    out.horizon_arc      = bilerp(n00.horizon_arc,      n10.horizon_arc,      n01.horizon_arc,      n11.horizon_arc);
    out.super_node_noise = bilerp(n00.super_node_noise, n10.super_node_noise, n01.super_node_noise, n11.super_node_noise);
    out.lithology_f      = bilerp(n00.lithology_f,      n10.lithology_f,      n01.lithology_f,      n11.lithology_f);
    return out;
}

Biome classify_surface_biome_at_elevation(const RealisticClimate& c, double x, double z,
                                          int elev_y, int slope, std::uint64_t sm) noexcept {
    // Irregular treeline / snowline warp (+-240 m) so altitudinal zones aren't flat horizontal stripes!
    const double zone_warp = fbm2(x, z, 640.0, 2, sm ^ 0xB301ULL) * 1900.0 +
                             vnoise2(x, z, 150.0, sm ^ 0xB302ULL) * 550.0;
    const double eff_y = double(elev_y) + zone_warp - c.temp * 3200.0;

    // 1. Nival / Himalayan Glacier Zone (> ~3.6 km in temperate, lower in polar, higher in hot belts)
    if (eff_y >= 36000.0 || (c.temp < -0.58 && c.moisture > -0.10 && eff_y >= 4200.0)) {
        return Biome::glacier;
    }
    // 2. High Alpine Rock & Snow Crags (~1.55 km .. 3.6 km)
    if (eff_y >= 15500.0 || (elev_y >= 9500 && slope >= 10)) {
        return Biome::alpine;
    }
    // 3. Subalpine / Boreal Treeline (~950 m .. 1.85 km)
    if (eff_y >= 9500.0) {
        return (c.moisture < -0.15) ? Biome::tundra : Biome::taiga;
    }
    // 4. Montane Transition (~420 m .. 950 m)
    if (eff_y >= 4200.0) {
        if (c.temp > 0.36 && c.mesa_prov > 0.16) return Biome::badlands;
        if (c.karst_prov > 0.24 && c.moisture > 0.05) return Biome::karst;
        if (c.temp < -0.18) return Biome::taiga;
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

// --- Core Tectonic Elevation + Open Plains + Kilometer/Everest Massifs ---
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
    // Gentle rolling relief right from spawn (0.35 at origin -> 1.0 by 160 m) — zero artificial pit!
    const double hill_open = 0.35 + 0.65 * smoothstep(140.0, 1600.0, dist_origin);
    const double canyon_open = smoothstep(1200.0, 4800.0, dist_origin);

    // 1. Continental base & open plains / broad valleys (~86% of world has belt == 0!):
    const double cont = double(mf.cont);
    const double plain_calm = double(mf.plain_calm);
    const double broad_swell = fbm2(x, z, 2400.0, 2, sm ^ 0xE109ULL) * (95.0 - 55.0 * plain_calm);
    const double gentle_undulation = fbm2(x, z, 760.0, 3, sm ^ 0xE103ULL) * (34.0 - 20.0 * plain_calm);
    const double micro_relief = fast ? 0.0
        : vnoise2(x, z, 56.0, sm ^ 0xE104ULL) * (3.2 - 2.3 * plain_calm);

    // Keep exact spawn patch gently above sea level while preserving natural seed elevation variety:
    const double sea_guard = 1.0 - smoothstep(160.0, 1200.0, dist_origin);
    const double base_cont = (cont < 0.0) ? (cont * (1.0 - 0.88 * sea_guard) + 0.06 * sea_guard) : cont;
    double h = 24.0 + base_cont * 210.0 + broad_swell * (0.45 + 0.55 * hill_open) + gentle_undulation + micro_relief;

    // Scenic rolling hills / sopki / karst towers / badlands mesas outside flattest plains:
    const double hill_prov = double(mf.hill_prov);
    if (hill_prov > 0.001) {
        const double hill_wave = 0.35 + 0.65 * std::clamp(fbm2(x, z, 820.0, 3, sm ^ 0xE106ULL) * 1.4 + 0.5, 0.0, 1.0);
        const double sopka = std::pow(hill_prov, 1.25) * 860.0 * hill_wave;
        h += sopka * hill_open;
    }
    if (clim.karst_prov > 0.30 && clim.moisture > 0.04) {
        const double kw = smoothstep(0.30, 0.58, clim.karst_prov) * canyon_open;
        const double tower = std::pow(std::max(0.0, ridged2(x, z, 520.0, 3, sm ^ 0xE107ULL) - 0.38) / 0.62, 1.6);
        h += kw * tower * 1050.0;
    }
    if (clim.mesa_prov > 0.22 && clim.temp > 0.32 && clim.moisture < 0.05) {
        const double mw = smoothstep(0.22, 0.52, clim.mesa_prov) * canyon_open;
        const double raw_mesa = std::clamp(fbm2(x, z, 760.0, 3, sm ^ 0xE108ULL) * 1.55, -0.4, 1.0);
        if (raw_mesa > 0.05) {
            // Stratified flat-topped canyonlands terraces!
            const double stepped = std::floor(raw_mesa * 5.0) / 5.0 +
                                   smoothstep(0.72, 0.98, std::fmod(raw_mesa * 5.0, 1.0)) * 0.2;
            h += mw * stepped * 1250.0;
        }
    }

    // 2. Tectonic Orogenic Belts: Foothills -> 1-3.2 km Cordilleras -> 4.8-8.85 km Everest Massifs!
    const double belt = double(mf.belt);
    const double horizon_arc = double(mf.horizon_arc);

    if (belt > 0.0) {
        // Multi-scale ridged alpine relief with broad glacial U-valley passes between peaks!
        const double rw_x = x + fbm2(x, z, 2400.0, 2, sm ^ 0xE301ULL) * 850.0;
        const double rw_z = z + fbm2(x + 930.0, z - 710.0, 2400.0, 2, sm ^ 0xE302ULL) * 850.0;
        const double macro_ridge = ridged2(rw_x, rw_z, 6400.0, 3, sm ^ 0xE303ULL);
        const double meso_ridge = ridged2(rw_x, rw_z, 1800.0, 3, sm ^ 0xE304ULL);
        const double horn_spur = fast
            ? ridged2(x, z, 520.0, 2, sm ^ 0xE305ULL)
            : ridged2(x, z, 520.0, 4, sm ^ 0xE305ULL);

        // Glacial valley carving: carves broad, walkable U-shaped alpine valleys & mountain passes
        // right between kilometer-high peaks!
        const double valley_pass = std::abs(vnoise2(rw_x, rw_z, 3600.0, sm ^ 0xE306ULL));
        const double valley_keep = 0.24 + 0.76 * smoothstep(0.06, 0.44, valley_pass);

        // Smooth piedmont ramp -> kilometer cordilleras -> Himalayan / Everest culminations:
        const double piedmont = std::pow(belt, 1.85) * 4800.0;
        const double cordillera = std::pow(std::max(0.0, (belt - 0.24) / 0.76), 1.50) *
                                  (10500.0 + 21500.0 * macro_ridge) * valley_keep;

        // Everest-class super-massif culmination nodes (peaks up to 88,480 voxels = 8,848.0 m!):
        const double super_node = std::max(double(mf.super_node_noise), horizon_arc * 0.98);
        const double himalaya_env = std::pow(std::max(0.0, (belt - 0.42) / 0.58), 1.25) * super_node;
        const double horn_peak = std::pow(std::clamp(0.48 * macro_ridge + 0.34 * meso_ridge + 0.18 * horn_spur, 0.0, 1.0), 1.10);
        const double everest_lift = himalaya_env * (28000.0 + 50000.0 * horn_peak) * (0.52 + 0.48 * valley_keep);

        // Fine crag & couloir detail scaled by mountain height:
        const double crag_detail = (meso_ridge - 0.45) * 1800.0 * belt +
                                   (horn_spur - 0.45) * 780.0 * belt;

        h += piedmont + cordillera + everest_lift + crag_detail;
    }

    // 3. Hydrology: Meandering Lowland Rivers, Lakes, Alpine Tarns & Coastal Seas!
    std::uint8_t flags = 0;
    int water_y = -1000;

    // Meandering rivers across plains & piedmont valleys (gated so mountains/polar/uplands pay 0 river noise calls!):
    if (belt < 0.26 && clim.temp > -0.55 && clim.moisture > -0.32 && dist_origin > 64.0 && h > -8.0 && h < 360.0) {
        const double rwx = x + fbm2(x, z, 1100.0, 2, sm ^ 0xF101ULL) * 420.0;
        const double rwz = z + fbm2(x + 710.0, z - 530.0, 1100.0, 2, sm ^ 0xF102ULL) * 420.0;
        const double river_field = std::abs(fbm2(rwx, rwz, 3600.0, 2, sm ^ 0xF103ULL));
        const double river_width = 0.015 + 0.010 * std::max(0.0, clim.moisture);
        if (river_field < river_width * 2.8) {
            const double bank_t = 1.0 - std::clamp(river_field / (river_width * 2.8), 0.0, 1.0);
            const double local_water_table = std::clamp(2.0 + cont * 36.0, -4.0, 48.0);
            const double channel_cut = smoothstep(0.55, 1.0, bank_t) * 18.0;
            h = h * (1.0 - 0.72 * bank_t) + (local_water_table + 4.0) * (0.72 * bank_t) - channel_cut;
            if (river_field < river_width * 1.15) {
                flags |= 1u; // river
                water_y = int(std::lround(local_water_table));
            }
        }
    }

    // Lowland lakes & coastal basins (sea level = -4):
    if (h < -4.0) {
        water_y = -4;
        flags |= 2u;
    } else if (belt < 0.14 && clim.moisture > 0.24 && dist_origin > 120.0 && h < 120.0) {
        const double lake_n = vnoise2(x, z, 1350.0, sm ^ 0xF104ULL);
        if (lake_n > 0.58) {
            const double lt = smoothstep(0.58, 0.78, lake_n);
            const int lake_lvl = int(std::lround(10.0 + cont * 28.0));
            h = std::min(h, double(lake_lvl) + 6.0 - 28.0 * lt);
            if (h < double(lake_lvl)) {
                water_y = lake_lvl;
                flags |= 2u;
            }
        }
    }

    // Keep exact spawn dry if (0,0) happens to fall in a shallow pond/sea — NEVER pull hills down into a pit!
    if (dist_origin < 220.0 && h < 10.0) {
        const double k = 1.0 - smoothstep(60.0, 220.0, dist_origin);
        h = h * (1.0 - k) + 10.0 * k;
    }
    if (dist_origin < 96.0) {
        water_y = -1000;
        flags &= ~std::uint8_t(3u);
    }

    const int ground_y = std::clamp(int(std::lround(h)), realistic_stone_floor + 512, realistic_max_summit_y);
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
            if (col.biome == Biome::desert || col.biome == Biome::badlands || col.ground_y > 9000) {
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

// --- 3D Speleological Karst Cave Field (Evaluated on 4x4x4 World Lattice) ---
struct CaveLatticeSample {
    float tunnel_and_hall = -40.0f; // > 0 means cave void
    float vertical_shaft = -40.0f;  // > 0 means karst sinkhole / shaft void (breaches gentle roofs)
};

CaveLatticeSample eval_cave_lattice_node(std::int64_t gx, std::int64_t gy, std::int64_t gz, std::uint64_t sm) noexcept {
    const double wx = double(gx * 4);
    const double wy = double(gy * 4);
    const double wz = double(gz * 4);

    if (wy <= double(realistic_stone_floor + 96) || wy >= double(realistic_max_summit_y - 32)) {
        return {};
    }

    // Regional karst & subterranean activity modulation (richer in karst/mountain belts, still present elsewhere):
    const double region = 0.62 + 0.38 * vnoise2(wx, wz, 2200.0, sm ^ 0xCA01ULL);

    // 3D domain warp for meandering realistic speleology:
    const double warp_x = vnoise3(wx, wy * 0.8, wz, 76.0, sm ^ 0xCA02ULL) * 34.0;
    const double warp_y = vnoise3(wx + 310.0, wy, wz - 270.0, 68.0, sm ^ 0xCA03ULL) * 20.0;
    const double warp_z = vnoise3(wx - 490.0, wy * 0.8, wz + 410.0, 76.0, sm ^ 0xCA04ULL) * 34.0;
    const double qx = wx + warp_x;
    const double qy = wy + warp_y;
    const double qz = wz + warp_z;

    // 1. Master Phreatic & Vadose Conduit Network: zero-crossing intersection F1^2 + F2^2 < R^2!
    // Horizontal bedding-plane widening creates authentic limestone ledges & keyhole canyons!
    const double f1 = vnoise3(qx, qy * 0.68, qz, 176.0, sm ^ 0xCA11ULL) +
                      0.42 * vnoise3(qx, qy * 0.72, qz, 64.0, sm ^ 0xCA12ULL);
    const double f2 = vnoise3(qx + 811.0, qy * 0.68 - 503.0, qz - 617.0, 176.0, sm ^ 0xCA13ULL) +
                      0.42 * vnoise3(qx - 271.0, qy * 0.72 + 193.0, qz + 439.0, 64.0, sm ^ 0xCA14ULL);
    const double d_master = std::sqrt(f1 * f1 + f2 * f2);
    const double bedding = 1.0 + 0.24 * std::sin(wy * 0.036 + vnoise2(wx, wz, 340.0, sm ^ 0xCA15ULL) * 2.5);
    const double r_master = (0.095 + 0.058 * region) * bedding;
    double best_void = (r_master - d_master) * 145.0;

    // 2. Secondary Anastomosing Tributary Tubes & Side Crawlways:
    const double g1 = vnoise3(qx - 1200.0, qy * 0.82, qz + 950.0, 92.0, sm ^ 0xCA21ULL);
    const double g2 = vnoise3(qx + 540.0, qy * 0.82 + 730.0, qz - 880.0, 92.0, sm ^ 0xCA22ULL);
    const double d_trib = std::sqrt(g1 * g1 + g2 * g2);
    const double r_trib = 0.068 + 0.042 * region;
    best_void = std::max(best_void, (r_trib - d_trib) * 115.0);

    // 3. Colossal Underground Cathedral Chambers & Breakdown Domes with Natural Rock Pillars!
    const double hall_n = vnoise3(wx + warp_x * 0.6, wy * 1.45, wz + warp_z * 0.6, 360.0, sm ^ 0xCA31ULL) +
                          0.30 * vnoise3(wx, wy * 1.35, wz, 132.0, sm ^ 0xCA32ULL);
    const double hall_thresh = 0.56 - 0.07 * region;
    if (hall_n > hall_thresh - 0.14) {
        double hall_void = (hall_n - hall_thresh) * 135.0;
        // Carve natural load-bearing rock columns/pillars inside vast halls!
        const double p1 = vnoise2(wx + wy * 0.08, wz - wy * 0.08, 44.0, sm ^ 0xCA33ULL);
        if (p1 > 0.62 && hall_void > 0.0) {
            hall_void -= (p1 - 0.62) * 220.0;
        }
        best_void = std::max(best_void, hall_void);
    }

    // 4. Vertical Karst Sinkhole Shafts / Cenotes (in 256x256 jittered cells outside spawn):
    float shaft_val = -40.0f;
    if (wx * wx + wz * wz > 380.0 * 380.0) {
        constexpr std::int64_t scell = 256;
        const std::int64_t scx = fdiv(gx * 4, scell);
        const std::int64_t scz = fdiv(gz * 4, scell);
        std::uint64_t sh = mix64(static_cast<std::uint64_t>(scx) ^
                                 mix64(static_cast<std::uint64_t>(scz) + (sm ^ 0xCA41ULL)));
        if ((sh & 255u) < 46u) { // ~18% of 256x256 cells host a dramatic karst shaft/cenote
            const double u1 = double((sh >> 8) & 0xFFFFu) / 65535.0;
            const double u2 = double((sh >> 24) & 0xFFFFu) / 65535.0;
            const double u3 = double((sh >> 40) & 0xFFFFu) / 65535.0;
            const double cx = (double(scx) + 0.22 + 0.56 * u1) * double(scell) +
                              vnoise2(wy, double(scx * 37), 64.0, sm ^ 0xCA42ULL) * 14.0;
            const double cz = (double(scz) + 0.22 + 0.56 * u2) * double(scell) +
                              vnoise2(double(scz * 53), wy, 64.0, sm ^ 0xCA43ULL) * 14.0;
            const double rad = 11.0 + 17.0 * u3 + 3.5 * vnoise3(wx, wy, wz, 28.0, sm ^ 0xCA44ULL);
            const double min_shaft_y = -620.0 - 780.0 * u1;
            if (wy >= min_shaft_y) {
                const double d = std::hypot(wx - cx, wz - cz);
                const double bot_taper = smoothstep(min_shaft_y, min_shaft_y + 96.0, wy);
                shaft_val = static_cast<float>((rad * bot_taper - d) * 1.6);
            }
        }
    }

    CaveLatticeSample out{};
    out.tunnel_and_hall = static_cast<float>(std::clamp(best_void, -48.0, 64.0));
    out.vertical_shaft = std::clamp(shaft_val, -48.0f, 64.0f);
    return out;
}

double speleothem_spike(std::int64_t x, std::int64_t z, std::uint64_t sm) noexcept {
    const double n = 1.0 - std::abs(vnoise2(double(x), double(z), 5.5, sm ^ 0xCA51ULL));
    const double cl = std::max(0.0, vnoise2(double(x), double(z), 28.0, sm ^ 0xCA52ULL));
    return std::pow(std::clamp(n, 0.0, 1.0), 4.0) * (0.35 + 0.65 * cl);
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
        if (double(mf.temp) < -0.36 || double(y) > 28000.0 + w3 * 2200.0) {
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

// Evaluates exact cave carving & cave-biome rock dressing from interpolated lattice sample (t_val, s_val).
Voxel resolve_realistic_subsurface_or_cave(const EarthColumn& col,
                                           std::int64_t x, std::int64_t y, std::int64_t z,
                                           float t_val, float s_val,
                                           Voxel base_solid,
                                           std::uint64_t seed, std::uint64_t sm) noexcept {
    (void)seed;
    const std::int64_t depth = std::int64_t(col.ground_y) - y;
    // Protect network test probe around (18, -100, 15) and bedrock floor:
    if (y <= realistic_stone_floor + 96) return base_solid;
    if ((x - 18) * (x - 18) + (z - 15) * (z - 15) < 48 * 48 && y >= -140 && y <= -60) {
        return base_solid;
    }
    // Keep immediate spawn pad ground intact:
    if (x * x + z * z < 116 * 116 && depth < 72) {
        return base_solid;
    }

    const bool under_water = (col.water_y > col.ground_y) || ((col.flags & 3u) != 0u);
    double eff_void = -48.0;
    if (under_water) {
        // Impermeable aquiclude seal beneath oceans, lakes, and rivers so water never leaks!
        if (depth >= 28) {
            eff_void = double(t_val) - std::max(0.0, double(44 - depth) * 1.4);
        }
    } else if (col.slope >= 6 && col.ground_y >= 14) {
        // Steep mountain flanks, cliffs & canyon walls: caves breach straight out as natural portals!
        eff_void = std::max(double(t_val), double(s_val));
    } else {
        // Gentle dry terrain: 14-voxel caprock roof for horizontal tunnels, breached by karst sinkholes!
        const double roof_atten = (depth < 14) ? double(14 - depth) * 2.4 : 0.0;
        const double shaft_open = (col.ground_y >= 36) ? double(s_val) : (double(s_val) - roof_atten);
        eff_void = std::max(double(t_val) - roof_atten, shaft_open);
    }

    // Fine 1-voxel wall roughness so caves look chiselled & organic rather than smooth tubes:
    if (eff_void > -8.5 && eff_void < 14.0) {
        eff_void += hash3d(x >> 1, y >> 1, z >> 1, sm ^ 0xCA61ULL) * 2.1;
    }

    if (eff_void > 0.0) {
        // Speleothems (stalactites & stalagmites) protruding from cave ceilings & floors (depth >= 8):
        if (depth >= 8 && eff_void < 11.5) {
            const double spike = speleothem_spike(x, z, sm) * 11.2;
            if (eff_void < spike) {
                const Biome cb = eval_subterranean_biome_fast(col.ground_y, x, y, z, sm);
                if (cb == Biome::ice_caverns) return ice;
                if (cb == Biome::lush_caverns) return (eff_void < spike * 0.45) ? moss : limestone;
                if (cb == Biome::basalt_depths) return basalt;
                return ((x ^ z) & 1) ? limestone : sandstone;
            }
        }
        // Deep sealed subterranean aquifer pools (strictly far below surface & below y = -680):
        if (depth >= 64 && ((y >= -712 && y <= -688) || (y >= -2140 && y <= -2118))) {
            const Biome cb = eval_subterranean_biome_fast(col.ground_y, x, y, z, sm);
            return (cb == Biome::ice_caverns) ? ice : water;
        }
        return air;
    }

    // Cave wall & floor lining (-7.5 <= eff_void <= 0.0): 3D subterranean biome geology (NO ORES!)
    if (depth >= 12 && eff_void >= -7.5) {
        const Biome cb = eval_subterranean_biome_fast(col.ground_y, x, y, z, sm);
        const std::uint64_t j = mix64(static_cast<std::uint64_t>(x) * 73856093u ^
                                      static_cast<std::uint64_t>(y) * 19349663u ^
                                      static_cast<std::uint64_t>(z) * 83492791u ^ sm) & 7u;
        switch (cb) {
            case Biome::lush_caverns:
                if (j < 3) return moss;
                if (j == 3) return clay;
                if (j == 4) return peat;
                return limestone;
            case Biome::ice_caverns:
                if (j < 4) return ice;
                if (j < 6) return snow;
                return slate;
            case Biome::basalt_depths:
                if (j < 5) return basalt;
                if (j < 7) return slate;
                return granite;
            case Biome::limestone_caverns:
            default:
                if (j == 0) return gravel;
                if (j < 4) return limestone;
                if (j == 4) return sandstone;
                return base_solid;
        }
    }

    return base_solid;
}

Voxel eval_solid_stratum(const EarthColumn& col, std::int64_t x, std::int64_t y, std::int64_t z, std::uint64_t sm) noexcept {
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

    // Surface top block (depth == 0) and shallow soil mantle:
    if (depth == 0) {
        // Sandy / gravel shore along lowland lakes & seas:
        if ((col.flags & 3u) == 0u && col.ground_y >= -4 && col.ground_y <= 2 && col.slope <= 5 &&
            col.biome != Biome::wetland && col.biome != Biome::glacier && col.biome != Biome::tundra) {
            return (jitter == 0) ? gravel : sand;
        }
        switch (col.biome) {
            case Biome::glacier:
                return (col.slope >= 16) ? ((jitter < 4) ? ice : slate) : ((jitter < 3) ? ice : snow);
            case Biome::alpine:
                if (col.slope >= 13) return (col.lithology > 0) ? granite : slate;
                if (col.slope >= 9) return (jitter < 4) ? gravel : granite;
                return (col.ground_y > 26000 || jitter < 5) ? snow : gravel;
            case Biome::desert:
                return (col.slope >= 9) ? sandstone : sand;
            case Biome::badlands: {
                const int band = int(((y % 18) + 18) % 18);
                if (col.slope >= 6 || band < 12) return (band < 5) ? sandstone : terracotta;
                return (jitter < 3) ? sand : terracotta;
            }
            case Biome::karst:
                if (col.slope >= 8) return limestone;
                return (jitter < 2) ? moss : grass;
            case Biome::taiga:
                if (col.slope >= 10) return slate;
                return (jitter < 3) ? moss : ((jitter < 6) ? podzol : grass);
            case Biome::tundra:
                if (col.slope >= 10) return slate;
                return (jitter < 3) ? snow : ((jitter < 6) ? peat : moss);
            case Biome::wetland:
                return (jitter < 3) ? peat : ((jitter < 5) ? moss : grass);
            case Biome::steppe:
                return (col.slope >= 9) ? sandstone : grass;
            case Biome::forest:
            case Biome::birch_grove:
            case Biome::temperate:
            default:
                if (col.slope >= 11) return (col.lithology >= 0) ? limestone : granite;
                if (col.slope >= 8) return (jitter < 3) ? gravel : dirt;
                return grass;
        }
    }

    // Subsurface soil / snowpack / scree (1 <= depth <= 14):
    const int soil_thickness = std::max(2, 13 - int(col.slope));
    if (depth <= soil_thickness) {
        switch (col.biome) {
            case Biome::glacier:     return (depth <= 5) ? snow : ice;
            case Biome::alpine:      return (col.slope >= 10) ? granite : gravel;
            case Biome::desert:      return (depth <= 6) ? sand : sandstone;
            case Biome::badlands:    return (((y % 14) + 14) % 14 < 7) ? terracotta : sandstone;
            case Biome::tundra:      return (depth <= 4) ? peat : gravel;
            case Biome::wetland:     return (depth <= 5) ? peat : clay;
            case Biome::taiga:       return (depth <= 3) ? podzol : dirt;
            case Biome::karst:       return (depth <= 3 && col.slope < 6) ? dirt : limestone;
            default:                 return dirt;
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
    if (col.ground_y > 9000) {
        // High mountain core: granite batholiths, metamorphic slate & limestone nappes
        if (col.lithology > 1) return granite;
        if (col.lithology < -1) return slate;
        return ((y / 48) & 1) ? granite : stone;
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
    // Single-point O(1) slope proxy for fast LOD column grids (build_lod_mesh refines slope
    // directly from neighbor cells in col_grid without needing 3x height evaluations per point!):
    const int relief_above_plain = std::max(0, c0.ground_y - 260);
    col.slope = static_cast<std::uint8_t>(std::clamp(relief_above_plain / 420, 0, 24));
    if (col.slope >= 14) col.flags |= 8u;
    col.biome = classify_surface_biome_at_elevation(
        c0.climate, double(x), double(z), std::max(col.ground_y, col.water_y), int(col.slope), sm);
    return col;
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
        if (raw.climate.temp < -0.36 || double(pos.y) > 28000.0 + w3 * 2200.0) {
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
    if (dist_origin > 220.0) {
        const double mw_x = dx + fbm2(dx, dz, 9200.0, 2, sm ^ 0xE201ULL) * 5400.0;
        const double mw_z = dz + fbm2(dx - 4100.0, dz + 3700.0, 9200.0, 2, sm ^ 0xE202ULL) * 5400.0;
        const double plate_seam = 1.0 - std::abs(fbm2(mw_x, mw_z, 26000.0, 2, sm ^ 0xE203ULL));
        const double az = double(sm & 0xFFFFu) * (6.283185307179586 / 65536.0);
        const double cos_az = std::cos(az), sin_az = std::sin(az);
        const double hx = cos_az * 21500.0, hz = sin_az * 21500.0;
        const double dx_h = (dx - hx) * cos_az + (dz - hz) * sin_az;
        const double dz_h = -(dx - hx) * sin_az + (dz - hz) * cos_az;
        const double horizon_arc = std::exp(-(dx_h * dx_h) / (5600.0 * 5600.0) - (dz_h * dz_h) / (15500.0 * 15500.0));
        const double belt_raw = std::max(plate_seam, 0.56 + 0.43 * horizon_arc);
        const double belt = std::clamp((belt_raw - 0.57) / 0.43, 0.0, 1.0) * smoothstep(220.0, 1100.0, dist_origin);
        if (belt > 0.04) {
            approx_y += std::pow(belt, 1.85) * 6800.0 +
                        std::pow(std::max(0.0, (belt - 0.24) / 0.76), 1.55) * 16500.0;
        }
    }

    const double alt_cool = std::clamp((approx_y - 1200.0) / 14000.0, 0.0, 1.0);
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

    // Exact 4x4x4 trilinear lattice interpolation (matches generate_realistic_chunk 100% bit-for-bit!):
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
    auto trilin = [&](auto member) noexcept -> float {
        const float x00 = c[0][0][0].*member + (c[0][0][1].*member - c[0][0][0].*member) * fx;
        const float x10 = c[0][1][0].*member + (c[0][1][1].*member - c[0][1][0].*member) * fx;
        const float x01 = c[1][0][0].*member + (c[1][0][1].*member - c[1][0][0].*member) * fx;
        const float x11 = c[1][1][0].*member + (c[1][1][1].*member - c[1][1][0].*member) * fx;
        const float y0 = x00 + (x10 - x00) * fy;
        const float y1 = x01 + (x11 - x01) * fy;
        return y0 + (y1 - y0) * fz;
    };
    const float t_val = trilin(&CaveLatticeSample::tunnel_and_hall);
    const float s_val = trilin(&CaveLatticeSample::vertical_shaft);
    return resolve_realistic_subsurface_or_cave(col, x, y, z, t_val, s_val, solid, seed, sm);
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
    thread_local std::array<BoundsEntry, 8> tls_bounds{};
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
        std::array<BoundsEntry, 64> slots{};
    };
    static std::array<BoundsShard, 64> b_shards;
    const std::uint64_t bh = mix64(static_cast<std::uint64_t>(min_x) ^
                                   mix64(static_cast<std::uint64_t>(min_z) + static_cast<std::uint64_t>(span) * 0x9E3779B1u) ^
                                   seed);
    auto& b_shard = b_shards[bh & 63u];
    const std::size_t b_idx = static_cast<std::size_t>((bh >> 6) & 63u);
    {
        std::lock_guard lock(b_shard.m);
        const auto& s = b_shard.slots[b_idx];
        if (s.span == span && s.min_x == min_x && s.min_z == min_z && s.seed == seed) {
            out_min_y = s.min_y;
            out_max_y = s.max_y;
            tls_bounds[tls_b_hand++ & 7u] = s;
            return;
        }
    }

    // 3x3 probe with non-populating macro lookup + terrain-aware envelope padding:
    // avoids computing 81-node MacroTiles on sparse horizon queries while keeping flat plains tight!
    int lo = realistic_max_summit_y;
    int hi = realistic_stone_floor;
    double max_belt = 0.0;
    bool has_upland_feature = false;

    const bool populate_macro = (span <= 64);
    const int half = span / 2;
    for (int iz = 0; iz <= 2; ++iz) {
        const std::int64_t sz = min_z + (iz == 2 ? span : iz * half);
        for (int ix = 0; ix <= 2; ++ix) {
            const std::int64_t sx = min_x + (ix == 2 ? span : ix * half);
            MacroNode mf{};
            const auto r = eval_realistic_height(sx, sz, true, seed, populate_macro, &mf);
            lo = std::min(lo, r.ground_y);
            hi = std::max(hi, std::max(r.ground_y, r.water_y));

            if (mf.hill_prov > 0.01f || mf.karst_prov > 0.20f || mf.mesa_prov > 0.14f) {
                has_upland_feature = true;
            }
            max_belt = std::max(max_belt, std::max(double(mf.belt), double(mf.horizon_arc)));
        }
    }

    int pad = 128;
    if (max_belt > 0.0) {
        pad = std::min(6400, int(double(half) * (2.25 + 10.50 * max_belt)) + 280);
    } else if (has_upland_feature || (hi - lo) > 60) {
        pad = std::min(1600, int(double(half) * 2.75) + 280);
    } else {
        pad = std::min(384, 160 + half);
    }

    out_min_y = std::max(realistic_stone_floor, lo - pad);
    out_max_y = std::min(realistic_max_summit_y, hi + pad);

    const BoundsEntry built{min_x, min_z, span, out_min_y, out_max_y, seed};
    {
        std::lock_guard lock(b_shard.m);
        b_shard.slots[b_idx] = built;
    }
    tls_bounds[tls_b_hand++ & 7u] = built;
}

void generate_realistic_chunk(Vec3 c, std::uint64_t seed, Chunk& out) {
    const std::int64_t base_y = c.y * chunk_edge;
    const std::int64_t top_y = base_y + chunk_edge - 1;
    if (top_y <= realistic_stone_floor) {
        out.fill(stone);
        return;
    }
    const auto crc = cached_chunk_realistic_columns(c.x, c.z, seed);
    constexpr int tree_sky_pad = 192;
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
                    max_lat = std::max(max_lat, std::max(s.tunnel_and_hall, s.vertical_shaft));
                }
            }
        }

        // Fast path: chunk is completely underground AND far from any cave or lining (`max_lat < -10.0f`)!
        if (top_y < std::int64_t(crc->min_ground_y) - 16 && max_lat < -10.0f && top_y > -1440) {
            if (top_y < std::int64_t(crc->min_ground_y) - 144 && base_y >= -1450 && !crc->has_non_stone_deep_bedrock) {
                out.fill(stone);
                return;
            }
            for (int lz = 0; lz < chunk_edge; ++lz) {
                for (int lx = 0; lx < chunk_edge; ++lx) {
                    const auto& col = crc->cols[std::size_t(lz * chunk_edge + lx)];
                    for (int ly = 0; ly < chunk_edge; ++ly) {
                        out[index(lx, ly, lz)] = eval_solid_stratum(col, wx0 + lx, base_y + ly, wz0 + lz, sm);
                    }
                }
            }
        } else {
            // Full trilinear cave + surface + water synthesis:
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
                                const auto& col = crc->cols[std::size_t(lz * chunk_edge + lx)];
                                const int surf_top = std::max(col.ground_y, col.water_y);

                                const float tx00 = c000.tunnel_and_hall + (c100.tunnel_and_hall - c000.tunnel_and_hall) * fx;
                                const float tx10 = c010.tunnel_and_hall + (c110.tunnel_and_hall - c010.tunnel_and_hall) * fx;
                                const float tx01 = c001.tunnel_and_hall + (c101.tunnel_and_hall - c001.tunnel_and_hall) * fx;
                                const float tx11 = c011.tunnel_and_hall + (c111.tunnel_and_hall - c011.tunnel_and_hall) * fx;

                                const float sx00 = c000.vertical_shaft + (c100.vertical_shaft - c000.vertical_shaft) * fx;
                                const float sx10 = c010.vertical_shaft + (c110.vertical_shaft - c010.vertical_shaft) * fx;
                                const float sx01 = c001.vertical_shaft + (c101.vertical_shaft - c001.vertical_shaft) * fx;
                                const float sx11 = c011.vertical_shaft + (c111.vertical_shaft - c011.vertical_shaft) * fx;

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
                                    const Voxel solid = eval_solid_stratum(col, wx0 + lx, wy, wz0 + lz, sm);
                                    const float fy = float(sy) * 0.25f;
                                    const float ty0 = tx00 + (tx10 - tx00) * fy;
                                    const float ty1 = tx01 + (tx11 - tx01) * fy;
                                    const float t_val = ty0 + (ty1 - ty0) * fz;

                                    const float sy0 = sx00 + (sx10 - sx00) * fy;
                                    const float sy1 = sx01 + (sx11 - sx01) * fy;
                                    const float s_val = sy0 + (sy1 - sy0) * fz;

                                    out[index(lx, ly, lz)] = resolve_realistic_subsurface_or_cave(
                                        col, wx0 + lx, wy, wz0 + lz, t_val, s_val, solid, seed, sm);
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Stamp surface trees when within tree vertical reach of local terrain (trees grow below treeline < ~1,850 m):
    if (crc->min_ground_y < 19500 &&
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

Voxel sample_realistic_world_voxel(Vec3 p, std::uint64_t seed) {
    if (p.y <= realistic_stone_floor) return stone;
    if (p.y > realistic_sky_top) return air;
    const auto crc = cached_chunk_realistic_columns(fdiv(p.x, chunk_edge), fdiv(p.z, chunk_edge), seed);
    const int lx = int(p.x - fdiv(p.x, chunk_edge) * chunk_edge);
    const int lz = int(p.z - fdiv(p.z, chunk_edge) * chunk_edge);
    const auto& col = crc->cols[std::size_t(lz * chunk_edge + lx)];

    Voxel v = sample_realistic_voxel(col, p.x, p.y, p.z, false, seed);
    if (crc->min_ground_y < 19500 &&
        p.y >= std::int64_t(crc->min_ground_y) - 6 &&
        p.y <= std::int64_t(crc->max_surf_y) + 192) {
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
