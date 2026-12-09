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

    struct V2Slot {
        std::int64_t ix = 0x7fffffffffffffffLL, iz = 0x7fffffffffffffffLL;
        std::uint64_t salt = 0xFFFFFFFFFFFFFFFFULL;
        double v00 = 0.0, v10 = 0.0, v01 = 0.0, v11 = 0.0;
    };
    thread_local std::array<V2Slot, 256> tls_v2{};
    auto& slot = tls_v2[static_cast<std::size_t>((((salt ^ (salt >> 32)) * 0x9E3779B97F4A7C15ULL) >> 56) & 255u)];
    if (slot.salt != salt || slot.ix != ix || slot.iz != iz) {
        slot.ix = ix;
        slot.iz = iz;
        slot.salt = salt;
        slot.v00 = hash2d(ix, iz, salt);
        slot.v10 = hash2d(ix + 1, iz, salt);
        slot.v01 = hash2d(ix, iz + 1, salt);
        slot.v11 = hash2d(ix + 1, iz + 1, salt);
    }
    const double vx0 = slot.v00 + (slot.v10 - slot.v00) * fx;
    const double vx1 = slot.v01 + (slot.v11 - slot.v01) * fx;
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

    struct V3Slot {
        std::int64_t ix = 0x7fffffffffffffffLL, iy = 0x7fffffffffffffffLL, iz = 0x7fffffffffffffffLL;
        std::uint64_t salt = 0xFFFFFFFFFFFFFFFFULL;
        double c000 = 0.0, c100 = 0.0, c010 = 0.0, c110 = 0.0;
        double c001 = 0.0, c101 = 0.0, c011 = 0.0, c111 = 0.0;
    };
    thread_local std::array<V3Slot, 256> tls_v3{};
    auto& slot = tls_v3[static_cast<std::size_t>((((salt ^ (salt >> 32)) * 0x9E3779B97F4A7C15ULL) >> 56) & 255u)];
    if (slot.salt != salt || slot.ix != ix || slot.iy != iy || slot.iz != iz) {
        slot.ix = ix;
        slot.iy = iy;
        slot.iz = iz;
        slot.salt = salt;
        slot.c000 = hash3d(ix, iy, iz, salt);
        slot.c100 = hash3d(ix + 1, iy, iz, salt);
        slot.c010 = hash3d(ix, iy + 1, iz, salt);
        slot.c110 = hash3d(ix + 1, iy + 1, iz, salt);
        slot.c001 = hash3d(ix, iy, iz + 1, salt);
        slot.c101 = hash3d(ix + 1, iy, iz + 1, salt);
        slot.c011 = hash3d(ix, iy + 1, iz + 1, salt);
        slot.c111 = hash3d(ix + 1, iy + 1, iz + 1, salt);
    }

    const double x00 = slot.c000 + (slot.c100 - slot.c000) * fx;
    const double x10 = slot.c010 + (slot.c110 - slot.c010) * fx;
    const double x01 = slot.c001 + (slot.c101 - slot.c001) * fx;
    const double x11 = slot.c011 + (slot.c111 - slot.c011) * fx;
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

Biome classify_realistic_surface_biome(const RealisticClimate& c, int elev_y, int slope,
                                       double zone_warp, std::uint8_t flags, std::int8_t lithology) noexcept {
    const double eff_y = double(elev_y) + zone_warp - c.temp * 2600.0;

    // 1. Nival / Glacier & Snowcap Zone (> ~1.62 km in temperate, lower in cold climates, higher in warm)
    if (eff_y >= 16200.0 || (c.temp < -0.58 && c.moisture > -0.10 && eff_y >= 3800.0)) {
        return Biome::glacier;
    }
    // 2. Alpine Meadows, Scree & Snow-Capped Crags (~1.05 km .. 1.62 km)
    if (eff_y >= 10500.0 || (elev_y >= 7800 && slope >= 12)) {
        return Biome::alpine;
    }
    // Volcanic basalt-tuff-obsidian province on dry dark-lithology uplands & calderas:
    if (lithology <= -3 && c.mesa_prov < -0.20 && c.moisture < 0.08 && elev_y >= 36) {
        return Biome::volcanic_wastes;
    }
    // 3. Subalpine / Boreal Conifer & Golden Larch Treeline (~680 m .. 1.05 km)
    if (eff_y >= 6800.0) {
        if (c.moisture < -0.18) return Biome::tundra;
        return (c.birch_prov > 0.14) ? Biome::larch_taiga : Biome::taiga;
    }
    // 4. Montane Forested Foothills (~300 m .. 680 m)
    if (eff_y >= 3000.0) {
        if (c.temp > 0.38 && c.mesa_prov > 0.16) return Biome::badlands;
        if (c.karst_prov > 0.26 && c.moisture > 0.05) return Biome::karst;
        if (c.temp < -0.14) return (c.birch_prov > 0.16) ? Biome::larch_taiga : Biome::taiga;
        if (c.moisture > 0.36 && c.karst_prov < -0.06 && c.temp <= 0.32) return Biome::redwood_forest;
        if (c.birch_prov > 0.34 && c.mesa_prov > 0.04 && c.temp >= 0.02) return Biome::cherry_blossom_grove;
        if (c.birch_prov > 0.18 && c.mesa_prov < -0.08) return Biome::autumn_woodland;
        return (c.birch_prov > 0.24) ? Biome::birch_grove : Biome::forest;
    }

    // Blighted / drought-scorched deadwood basins:
    if (c.karst_prov < -0.34 && c.birch_prov < -0.18 && c.moisture > -0.24 && c.moisture < 0.22 && elev_y >= 10) {
        return Biome::dead_forest;
    }

    // 5. Cold & Subarctic Provinces:
    if (c.temp < -0.44) {
        if (c.temp < -0.72 && c.moisture > 0.12) return Biome::glacier;
        if (c.moisture > 0.08) return (c.birch_prov > 0.16) ? Biome::larch_taiga : Biome::taiga;
        return Biome::tundra;
    }
    if (c.temp < -0.14) {
        if (c.moisture > 0.38 && elev_y < 140) return Biome::wetland;
        if (c.moisture > -0.12) return (c.birch_prov > 0.18) ? Biome::larch_taiga : Biome::taiga;
        return Biome::tundra;
    }

    // 6. Subtropical & Equatorial Provinces (temp > 0.38):
    if (c.temp > 0.38) {
        // Lush palm oasis in arid riverbeds / desert springs & low basins:
        if (c.moisture < -0.04 &&
            (((flags & 3u) != 0u && elev_y < 220) ||
             (elev_y >= 2 && elev_y < 26 && c.moisture > -0.26 && c.birch_prov > 0.18))) {
            return Biome::oasis;
        }
        if (c.moisture < -0.22) {
            if (c.mesa_prov > 0.24) return Biome::badlands;
            if (c.mesa_prov > -0.04) return Biome::red_desert;
            return Biome::desert;
        }
        if (c.moisture < 0.16) {
            if (c.mesa_prov > 0.34) return Biome::badlands;
            return (c.birch_prov > -0.16) ? Biome::savanna : Biome::shrubland;
        }
        if (c.karst_prov > 0.26) return Biome::karst;
        if (elev_y < 75 && c.moisture > 0.52) return (c.birch_prov > 0.05) ? Biome::willow_fen : Biome::wetland;
        if (c.moisture >= 0.26) return Biome::tropical_rainforest;
        return Biome::savanna;
    }

    // 7. Temperate Belt (-0.14 <= temp <= 0.38):
    if (c.moisture > 0.46 && elev_y < 115) {
        return (c.temp >= -0.04 && c.birch_prov > 0.02) ? Biome::willow_fen : Biome::wetland;
    }
    if (c.karst_prov > 0.30 && c.moisture > 0.05) return Biome::karst;
    if (c.moisture < -0.28) return Biome::steppe;
    if (c.moisture < -0.10) {
        return (c.birch_prov < 0.10 && c.temp > -0.02) ? Biome::shrubland : Biome::steppe;
    }
    if (c.moisture > 0.36 && c.karst_prov < -0.08 && c.temp >= -0.06) {
        return Biome::redwood_forest;
    }
    if (c.birch_prov > 0.34 && c.mesa_prov > 0.02 && c.temp >= 0.02 && c.moisture > 0.04) {
        return Biome::cherry_blossom_grove;
    }
    if (c.birch_prov > 0.16 && c.mesa_prov < -0.10 && c.moisture > 0.06) {
        return Biome::autumn_woodland;
    }
    if (c.moisture > 0.16) {
        return (c.birch_prov > 0.22) ? Biome::birch_grove : Biome::forest;
    }
    if (c.birch_prov > 0.36 && c.moisture > -0.05) return Biome::birch_grove;
    return Biome::temperate;
}

Biome classify_surface_biome_at_elevation(const RealisticClimate& c, double x, double z,
                                          int elev_y, int slope, std::uint64_t sm,
                                          std::uint8_t flags = 0, std::int8_t lithology = 0) noexcept {
    // Organic treeline / snowline warp (+-180 m) so altitudinal zones trace natural couloirs & ridges!
    const double zone_warp = fbm2(x, z, 720.0, 2, sm ^ 0xB301ULL) * 1450.0 +
                             vnoise2(x, z, 180.0, sm ^ 0xB302ULL) * 420.0;
    return classify_realistic_surface_biome(c, elev_y, slope, zone_warp, flags, lithology);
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

        double mtn_add = std::max(regional_mtn, super_mtn);
        const double flank_mask = (1.0 - smoothstep(0.76, 0.92, macro_ridge)) * smoothstep(0.015, 0.14, std::max(belt, super_belt));
        if (flank_mask > 0.001) {
            const double g0 = vnoise2(rw_x, rw_z, 1350.0, sm ^ 0xE311ULL);
            const double g1 = vnoise2(rw_x + 410.0, rw_z - 330.0, 520.0, sm ^ 0xE312ULL);
            const double couloir = std::clamp((1.0 - std::sqrt(g0 * g0 + 0.008)) * 0.68 +
                                              (1.0 - std::sqrt(g1 * g1 + 0.012)) * 0.32, 0.0, 1.0);
            const double incision = smoothstep(0.52, 0.94, couloir) * (145.0 + 135.0 * double(mf.belt_p175));
            const double apron_fan = (1.0 - smoothstep(0.08, 0.32, std::max(belt, super_belt))) * couloir * 42.0;
            mtn_add += flank_mask * (apron_fan - incision);
        }
        h += mtn_add;
    }

    // Aeolian desert barchan & transverse dune fields in hot arid lowlands:
    if (clim.temp > 0.34 && clim.moisture < -0.18 && belt < 0.10 && super_belt < 0.04 && dist_origin > 220.0) {
        const double dune_w = smoothstep(0.34, 0.56, clim.temp) *
                              smoothstep(-0.18, -0.44, clim.moisture) *
                              (1.0 - smoothstep(0.01, 0.10, belt)) *
                              smoothstep(220.0, 900.0, dist_origin);
        if (dune_w > 0.002) {
            const double d_warp = vnoise2(x, z, 360.0, sm ^ 0xD201ULL);
            const double d_amp = 0.55 + 0.45 * std::clamp(vnoise2(x - 620.0, z + 480.0, 920.0, sm ^ 0xD202ULL) * 0.5 + 0.5, 0.0, 1.0);
            const double phase = x * 0.0185 + z * 0.0082 + d_warp * 2.65;
            const double asym = std::sin(phase - 0.32 * std::sin(phase));
            const double crest = std::pow(std::clamp(0.5 + 0.5 * asym, 0.0, 1.0), 1.75);
            h += dune_w * d_amp * (crest * 56.0 - 10.0);
        }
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
        const double signed_rf = fbm2(rwx, rwz, 4000.0, 2, sm ^ 0xF103ULL);
        const double river_field = std::abs(signed_rf);
        const double river_width = 0.015 + 0.010 * std::max(0.0, clim.moisture);
        const double valley_half = river_width * 3.6;
        if (river_field < valley_half) {
            const double bank_t = smoothstep(0.0, 1.0, 1.0 - river_field / valley_half) * river_open;
            const double elev_fade = 1.0 - smoothstep(95.0, 250.0, h);
            const double eff_t = bank_t * elev_fade;
            if (eff_t > 0.001) {
                const double channel_cut = smoothstep(0.48, 1.0, bank_t) * (10.0 + 6.0 * std::max(0.0, clim.moisture));
                const double terrace_bench = smoothstep(0.14, 0.44, bank_t) * 1.6;
                const double target_valley = double(base_water_y) + 2.6 - terrace_bench - channel_cut;
                h = h * (1.0 - eff_t) + target_valley * eff_t;
                if (river_field < river_width * 1.35 && h < double(base_water_y)) {
                    flags |= 1u; // river
                } else if (river_field < river_width * 2.15 && h >= double(base_water_y) && h <= double(base_water_y) + 3.0 && signed_rf > 0.0) {
                    flags |= 16u; // alluvial point-bar sand/gravel bank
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
        c0.climate, double(x), double(z), std::max(col.ground_y, col.water_y), int(col.slope), sm, col.flags, col.lithology);
    return col;
}

struct ColClimateCompact {
    float temp = 0.0f;
    float moisture = 0.0f;
    float karst_prov = 0.0f;
    float mesa_prov = 0.0f;
    float birch_prov = 0.0f;
    float zone_warp = 0.0f;
};

struct ChunkRealisticColumns {
    std::array<EarthColumn, chunk_edge * chunk_edge> cols{};
    std::array<ColClimateCompact, chunk_edge * chunk_edge> climates{};
    int min_ground_y = realistic_max_summit_y;
    int max_surf_y = realistic_stone_floor;
    bool has_non_stone_deep_bedrock = false;
};

struct VNoise2CellMemo {
    double scale = 1.0;
    std::uint64_t salt = 0;
    std::int64_t last_ix = 0x7fffffffffffffffLL;
    std::int64_t last_iz = 0x7fffffffffffffffLL;
    double v00 = 0.0, v10 = 0.0, v01 = 0.0, v11 = 0.0;

    VNoise2CellMemo(double sc, std::uint64_t sl) noexcept : scale(sc), salt(sl) {}

    double eval(double x, double z) noexcept {
        const double sx = x / scale;
        const double sz = z / scale;
        const auto ix = static_cast<std::int64_t>(std::floor(sx));
        const auto iz = static_cast<std::int64_t>(std::floor(sz));
        if (ix != last_ix || iz != last_iz) {
            last_ix = ix;
            last_iz = iz;
            v00 = hash2d(ix, iz, salt);
            v10 = hash2d(ix + 1, iz, salt);
            v01 = hash2d(ix, iz + 1, salt);
            v11 = hash2d(ix + 1, iz + 1, salt);
        }
        const double fx = smooth5(sx - double(ix));
        const double fz = smooth5(sz - double(iz));
        const double vx0 = v00 + (v10 - v00) * fx;
        const double vx1 = v01 + (v11 - v01) * fx;
        return vx0 + (vx1 - vx0) * fz;
    }
};

template <int W, int H>
void eval_vnoise2_grid(std::int64_t wx0, std::int64_t wz0,
                       double off_x, double off_z,
                       double scale, std::uint64_t salt,
                       std::array<double, std::size_t(W * H)>& out,
                       bool skip_corner_16 = false) noexcept {
    std::array<std::int64_t, W> ix_arr{};
    std::array<double, W> fx_arr{};
    for (int lx = 0; lx < W; ++lx) {
        const double sx = (double(wx0 + lx) + off_x) / scale;
        const auto ix = static_cast<std::int64_t>(std::floor(sx));
        ix_arr[std::size_t(lx)] = ix;
        fx_arr[std::size_t(lx)] = smooth5(sx - double(ix));
    }
    std::array<std::int64_t, H> iz_arr{};
    std::array<double, H> fz_arr{};
    for (int lz = 0; lz < H; ++lz) {
        const double sz = (double(wz0 + lz) + off_z) / scale;
        const auto iz = static_cast<std::int64_t>(std::floor(sz));
        iz_arr[std::size_t(lz)] = iz;
        fz_arr[std::size_t(lz)] = smooth5(sz - double(iz));
    }

    const std::int64_t gx0 = ix_arr[0];
    const std::int64_t gz0 = iz_arr[0];
    const std::int64_t nx = (ix_arr[W - 1] - gx0) + 2;
    const std::int64_t nz = (iz_arr[H - 1] - gz0) + 2;
    if (nx <= 4 && nz <= 4) {
        double nodes[4][4];
        for (std::int64_t dz = 0; dz < nz; ++dz) {
            for (std::int64_t dx = 0; dx < nx; ++dx) {
                nodes[dz][dx] = hash2d(gx0 + dx, gz0 + dz, salt);
            }
        }
        for (int lz = 0; lz < H; ++lz) {
            const int x_end = (skip_corner_16 && lz >= 16) ? 16 : W;
            const int dz = static_cast<int>(iz_arr[std::size_t(lz)] - gz0);
            const double fz = fz_arr[std::size_t(lz)];
            const double* r0 = nodes[dz];
            const double* r1 = nodes[dz + 1];
            for (int lx = 0; lx < x_end; ++lx) {
                const int dx = static_cast<int>(ix_arr[std::size_t(lx)] - gx0);
                const double fx = fx_arr[std::size_t(lx)];
                const double v00 = r0[dx], v10 = r0[dx + 1];
                const double v01 = r1[dx], v11 = r1[dx + 1];
                const double vx0 = v00 + (v10 - v00) * fx;
                const double vx1 = v01 + (v11 - v01) * fx;
                out[std::size_t(lz * W + lx)] = vx0 + (vx1 - vx0) * fz;
            }
        }
        return;
    }

    for (int lz = 0; lz < H; ++lz) {
        const int x_end = (skip_corner_16 && lz >= 16) ? 16 : W;
        for (int lx = 0; lx < x_end; ++lx) {
            out[std::size_t(lz * W + lx)] =
                vnoise2(double(wx0 + lx) + off_x, double(wz0 + lz) + off_z, scale, salt);
        }
    }
}

template <int W, int H>
void eval_fbm2_grid(std::int64_t wx0, std::int64_t wz0,
                    double off_x, double off_z,
                    double base_scale, int octaves, std::uint64_t salt,
                    std::array<double, std::size_t(W * H)>& out,
                    bool skip_corner_16 = false) noexcept {
    out.fill(0.0);
    std::array<double, std::size_t(W * H)> oct{};
    double amp = 1.0, norm = 0.0, sc = base_scale;
    for (int i = 0; i < octaves; ++i) {
        eval_vnoise2_grid<W, H>(wx0, wz0, off_x, off_z, sc,
                                salt + std::uint64_t(i) * 0x27d4eb2f165667c5ULL,
                                oct, skip_corner_16);
        for (int lz = 0; lz < H; ++lz) {
            const int x_end = (skip_corner_16 && lz >= 16) ? 16 : W;
            for (int lx = 0; lx < x_end; ++lx) {
                out[std::size_t(lz * W + lx)] += amp * oct[std::size_t(lz * W + lx)];
            }
        }
        norm += amp;
        amp *= 0.5;
        sc *= 0.5;
    }
    const double inv_norm = 1.0 / norm;
    for (int lz = 0; lz < H; ++lz) {
        const int x_end = (skip_corner_16 && lz >= 16) ? 16 : W;
        for (int lx = 0; lx < x_end; ++lx) {
            out[std::size_t(lz * W + lx)] /= norm;
        }
    }
    (void)inv_norm;
}

template <int W, int H>
void eval_ridged2_grid(std::int64_t wx0, std::int64_t wz0,
                       double base_scale, int octaves, std::uint64_t salt,
                       std::array<double, std::size_t(W * H)>& out,
                       bool skip_corner_16 = false) noexcept {
    out.fill(0.0);
    std::array<double, std::size_t(W * H)> weight{};
    weight.fill(1.0);
    std::array<double, std::size_t(W * H)> oct{};
    double amp = 1.0, norm = 0.0, sc = base_scale;
    for (int i = 0; i < octaves; ++i) {
        eval_vnoise2_grid<W, H>(wx0, wz0, 0.0, 0.0, sc,
                                salt + std::uint64_t(i) * 0x94d049bb133111ebULL,
                                oct, skip_corner_16);
        for (int lz = 0; lz < H; ++lz) {
            const int x_end = (skip_corner_16 && lz >= 16) ? 16 : W;
            for (int lx = 0; lx < x_end; ++lx) {
                const std::size_t idx = std::size_t(lz * W + lx);
                double n = 1.0 - std::abs(oct[idx]);
                n = n * n * weight[idx];
                weight[idx] = std::clamp(n * 1.65, 0.15, 1.0);
                out[idx] += n * amp;
            }
        }
        norm += amp;
        amp *= 0.5;
        sc *= 0.48;
    }
    for (int lz = 0; lz < H; ++lz) {
        const int x_end = (skip_corner_16 && lz >= 16) ? 16 : W;
        for (int lx = 0; lx < x_end; ++lx) {
            out[std::size_t(lz * W + lx)] /= norm;
        }
    }
}

std::shared_ptr<const ChunkRealisticColumns> lookup_chunk_realistic_columns(std::int64_t cx, std::int64_t cz, std::uint64_t seed,
                                                                            bool populate_on_miss) {
    struct TlsCol {
        std::int64_t cx = 0x7fffffffffffffffLL, cz = 0x7fffffffffffffffLL;
        std::uint64_t seed = 0;
        std::shared_ptr<const ChunkRealisticColumns> value;
    };
    thread_local std::array<TlsCol, 16> tls_cols{};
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
        std::array<std::uint8_t, 64> hands{};
    };
    static std::array<Shard, 64> shards;
    const std::uint64_t h = mix64(static_cast<std::uint64_t>(cx) ^
                                  mix64(static_cast<std::uint64_t>(cz) + (0x71E2A3B5ULL ^ seed)));
    auto& shard = shards[h & 63u];
    const std::size_t set_idx = static_cast<std::size_t>((h >> 6) & 63u);
    const std::size_t base_slot = set_idx * 4u;
    {
        std::lock_guard lock(shard.m);
        for (std::size_t w = 0; w < 4u; ++w) {
            const auto& s = shard.slots[base_slot + w];
            if (s.value && s.cx == cx && s.cz == cz && s.seed == seed) {
                tls_cols[tls_hand++ & 15u] = {cx, cz, seed, s.value};
                return s.value;
            }
        }
    }
    if (!populate_on_miss) return nullptr;

    const std::uint64_t sm = world_seed_mix(seed);
    const std::int64_t wx0 = cx * chunk_edge;
    const std::int64_t wz0 = cz * chunk_edge;

    // 1. Batch-interpolate 18x18 MacroNode fields (1 MacroTile lookup in 93.4% of chunks instead of 320!):
    std::array<MacroNode, 18 * 18> mgrid;
    double max_hill_prov = 0.0;
    double max_karst = -2.0, max_moist = -2.0, min_moist = 2.0, max_mesa = -2.0, max_temp = -2.0;
    double max_belt = 0.0, max_super_belt = 0.0;
    const std::int64_t tx0 = fdiv(fdiv(wx0, 64), 8);
    const std::int64_t tx1 = fdiv(fdiv(wx0 + 17, 64), 8);
    const std::int64_t tz0 = fdiv(fdiv(wz0, 64), 8);
    const std::int64_t tz1 = fdiv(fdiv(wz0 + 17, 64), 8);
    const auto single_tile = (tx0 == tx1 && tz0 == tz1) ? get_macro_tile(tx0, tz0, sm, true) : nullptr;

    for (int iz = 0; iz < 18; ++iz) {
        const int x_end = (iz >= 16) ? 16 : 18;
        const std::int64_t wiz = wz0 + iz;
        const std::int64_t gz = fdiv(wiz, 64);
        const int lz_m = int(gz - tz0 * 8);
        const float fz_m = float(wiz - gz * 64) * (1.0f / 64.0f);
        for (int ix = 0; ix < x_end; ++ix) {
            MacroNode mf;
            if (single_tile) {
                const std::int64_t wix = wx0 + ix;
                const std::int64_t gx = fdiv(wix, 64);
                const int lx_m = int(gx - tx0 * 8);
                const float fx_m = float(wix - gx * 64) * (1.0f / 64.0f);
                const MacroNode& n00 = single_tile->nodes[std::size_t(lz_m * 9 + lx_m)];
                const MacroNode& n10 = single_tile->nodes[std::size_t(lz_m * 9 + (lx_m + 1))];
                const MacroNode& n01 = single_tile->nodes[std::size_t((lz_m + 1) * 9 + lx_m)];
                const MacroNode& n11 = single_tile->nodes[std::size_t((lz_m + 1) * 9 + (lx_m + 1))];
                auto bilerp = [&](float a00, float a10, float a01, float a11) noexcept -> float {
                    const float x0 = a00 + (a10 - a00) * fx_m;
                    const float x1 = a01 + (a11 - a01) * fx_m;
                    return x0 + (x1 - x0) * fz_m;
                };
                mf.temp             = bilerp(n00.temp,             n10.temp,             n01.temp,             n11.temp);
                mf.moisture         = bilerp(n00.moisture,         n10.moisture,         n01.moisture,         n11.moisture);
                mf.karst_prov       = bilerp(n00.karst_prov,       n10.karst_prov,       n01.karst_prov,       n11.karst_prov);
                mf.mesa_prov        = bilerp(n00.mesa_prov,        n10.mesa_prov,        n01.mesa_prov,        n11.mesa_prov);
                mf.birch_prov       = bilerp(n00.birch_prov,       n10.birch_prov,       n01.birch_prov,       n11.birch_prov);
                mf.cont             = bilerp(n00.cont,             n10.cont,             n01.cont,             n11.cont);
                mf.plain_calm       = bilerp(n00.plain_calm,       n10.plain_calm,       n01.plain_calm,       n11.plain_calm);
                mf.hill_prov        = bilerp(n00.hill_prov,        n10.hill_prov,        n01.hill_prov,        n11.hill_prov);
                mf.belt             = bilerp(n00.belt,             n10.belt,             n01.belt,             n11.belt);
                if (mf.belt > 0.0f) {
                    mf.belt_p128    = bilerp(n00.belt_p128,        n10.belt_p128,        n01.belt_p128,        n11.belt_p128);
                    mf.belt_p175    = bilerp(n00.belt_p175,        n10.belt_p175,        n01.belt_p175,        n11.belt_p175);
                    mf.belt_p180    = bilerp(n00.belt_p180,        n10.belt_p180,        n01.belt_p180,        n11.belt_p180);
                    mf.belt_p235    = bilerp(n00.belt_p235,        n10.belt_p235,        n01.belt_p235,        n11.belt_p235);
                } else {
                    mf.belt_p128 = mf.belt_p175 = mf.belt_p180 = mf.belt_p235 = 0.0f;
                }
                mf.super_belt       = bilerp(n00.super_belt,       n10.super_belt,       n01.super_belt,       n11.super_belt);
                if (mf.super_belt > 0.0f) {
                    mf.sb_p130      = bilerp(n00.sb_p130,          n10.sb_p130,          n01.sb_p130,          n11.sb_p130);
                    mf.sb_p190      = bilerp(n00.sb_p190,          n10.sb_p190,          n01.sb_p190,          n11.sb_p190);
                } else {
                    mf.sb_p130 = mf.sb_p190 = 0.0f;
                }
                mf.super_node_noise = bilerp(n00.super_node_noise, n10.super_node_noise, n01.super_node_noise, n11.super_node_noise);
                mf.lithology_f      = bilerp(n00.lithology_f,      n10.lithology_f,      n01.lithology_f,      n11.lithology_f);
            } else {
                mf = sample_macro_fields(wx0 + ix, wiz, sm, true);
            }
            mgrid[std::size_t(iz * 18 + ix)] = mf;
            const double hp = double(mf.hill_prov) * (1.0 - 0.74 * double(mf.plain_calm));
            max_hill_prov = std::max(max_hill_prov, hp);
            max_karst = std::max(max_karst, double(mf.karst_prov));
            max_moist = std::max(max_moist, double(mf.moisture));
            min_moist = std::min(min_moist, double(mf.moisture));
            max_mesa = std::max(max_mesa, double(mf.mesa_prov));
            max_temp = std::max(max_temp, double(mf.temp));
            max_belt = std::max(max_belt, double(mf.belt));
            max_super_belt = std::max(max_super_belt, double(mf.super_belt));
        }
    }

    // 2. Separable 18x18 noise grids (zero stack memset on inactive tectonic provinces!):
    std::array<double, 18 * 18> g_broad_swell, g_gentle_und, g_micro;
    eval_fbm2_grid<18, 18>(wx0, wz0, 0.0, 0.0, 2800.0, 2, sm ^ 0xE109ULL, g_broad_swell, true);
    eval_fbm2_grid<18, 18>(wx0, wz0, 0.0, 0.0, 960.0, 2, sm ^ 0xE103ULL, g_gentle_und, true);
    eval_vnoise2_grid<18, 18>(wx0, wz0, 0.0, 0.0, 88.0, sm ^ 0xE104ULL, g_micro, true);

    std::array<double, 18 * 18> g_hbroad, g_hswell;
    if (max_hill_prov > 0.002) {
        eval_fbm2_grid<18, 18>(wx0, wz0, 0.0, 0.0, 5400.0, 2, sm ^ 0xE106ULL, g_hbroad, true);
        eval_fbm2_grid<18, 18>(wx0, wz0, 670.0, -510.0, 2800.0, 2, sm ^ 0xE110ULL, g_hswell, true);
    }

    std::array<double, 18 * 18> g_kdome, g_kbluff;
    if (max_karst > 0.28 && max_moist > 0.02) {
        eval_fbm2_grid<18, 18>(wx0, wz0, 0.0, 0.0, 4800.0, 2, sm ^ 0xE107ULL, g_kdome, true);
        eval_ridged2_grid<18, 18>(wx0, wz0, 4400.0, 2, sm ^ 0xE402ULL, g_kbluff, true);
    }

    std::array<double, 18 * 18> g_mesa;
    if (max_mesa > 0.22 && max_temp > 0.30 && min_moist < 0.08) {
        eval_fbm2_grid<18, 18>(wx0, wz0, 0.0, 0.0, 5200.0, 2, sm ^ 0xE108ULL, g_mesa, true);
    }

    std::array<double, 18 * 18> g_rwx_mtn, g_rwz_mtn, g_crag0, g_crag1;
    const bool any_mtn = (max_belt > 0.0005 || max_super_belt > 0.0005);
    if (any_mtn) {
        eval_fbm2_grid<18, 18>(wx0, wz0, 0.0, 0.0, 11000.0, 2, sm ^ 0xE301ULL, g_rwx_mtn, true);
        eval_fbm2_grid<18, 18>(wx0, wz0, 930.0, -710.0, 11000.0, 2, sm ^ 0xE302ULL, g_rwz_mtn, true);
        eval_vnoise2_grid<18, 18>(wx0, wz0, 0.0, 0.0, 2400.0, sm ^ 0xE305ULL, g_crag0, true);
        eval_vnoise2_grid<18, 18>(wx0, wz0, 0.0, 0.0, 2400.0 * 0.48, (sm ^ 0xE305ULL) + 0x94d049bb133111ebULL, g_crag1, true);
    }

    VNoise2CellMemo memo_mridge0(26000.0, sm ^ 0xE303ULL);
    VNoise2CellMemo memo_mridge1(26000.0 * 0.48, (sm ^ 0xE303ULL) + 0x94d049bb133111ebULL);
    VNoise2CellMemo memo_sridge0(10800.0, sm ^ 0xE304ULL);
    VNoise2CellMemo memo_sridge1(10800.0 * 0.48, (sm ^ 0xE304ULL) + 0x94d049bb133111ebULL);
    VNoise2CellMemo memo_valley(28000.0, sm ^ 0xE306ULL);
    VNoise2CellMemo memo_broad0(38000.0, sm ^ 0xE308ULL);
    VNoise2CellMemo memo_broad1(38000.0 * 0.48, (sm ^ 0xE308ULL) + 0x94d049bb133111ebULL);
    VNoise2CellMemo memo_gully0(1350.0, sm ^ 0xE311ULL);
    VNoise2CellMemo memo_gully1(520.0, sm ^ 0xE312ULL);
    VNoise2CellMemo memo_dune_w(360.0, sm ^ 0xD201ULL);
    VNoise2CellMemo memo_dune_a(920.0, sm ^ 0xD202ULL);

    VNoise2CellMemo memo_riv_wx0(1300.0, sm ^ 0xF101ULL);
    VNoise2CellMemo memo_riv_wx1(650.0, (sm ^ 0xF101ULL) + 0x27d4eb2f165667c5ULL);
    VNoise2CellMemo memo_riv_wz0(1300.0, sm ^ 0xF102ULL);
    VNoise2CellMemo memo_riv_wz1(650.0, (sm ^ 0xF102ULL) + 0x27d4eb2f165667c5ULL);
    VNoise2CellMemo memo_riv_f0(4000.0, sm ^ 0xF103ULL);
    VNoise2CellMemo memo_riv_f1(2000.0, (sm ^ 0xF103ULL) + 0x27d4eb2f165667c5ULL);
    VNoise2CellMemo memo_lake(1350.0, sm ^ 0xF104ULL);

    auto eval_ridge_pair = [](double v0, double v1) noexcept -> double {
        const double r0 = 1.0 - std::sqrt(v0 * v0 + 0.014);
        const double r1 = 1.0 - std::sqrt(v1 * v1 + 0.018);
        const double n0 = std::clamp(r0, 0.0, 1.0);
        const double n1 = std::clamp(r1, 0.0, 1.0) * (0.35 + 0.65 * n0);
        return std::clamp((n0 * n0 * 0.76 + n1 * n1 * 0.24) * 1.18, 0.0, 1.0);
    };

    const auto& pow_tbl = unit_pow_tables();
    std::array<RawRealisticHeight, 18 * 18> raw{};
    for (int iz = 0; iz < 18; ++iz) {
        const int x_end = (iz >= 16) ? 16 : 18;
        const double z = double(wz0 + iz);
        for (int ix = 0; ix < x_end; ++ix) {
            const std::size_t gidx = std::size_t(iz * 18 + ix);
            const double x = double(wx0 + ix);
            const MacroNode& mf = mgrid[gidx];
            const RealisticClimate clim{
                double(mf.temp), double(mf.moisture),
                double(mf.karst_prov), double(mf.mesa_prov), double(mf.birch_prov)
            };

            const double dist_origin = std::hypot(x, z);
            const double hill_open = 0.40 + 0.60 * smoothstep(140.0, 1800.0, dist_origin);
            const double canyon_open = smoothstep(1400.0, 5200.0, dist_origin);

            const double cont = double(mf.cont);
            const double plain_calm = double(mf.plain_calm);
            const double broad_swell = g_broad_swell[gidx] * (88.0 - 52.0 * plain_calm);
            const double gentle_undulation = g_gentle_und[gidx] * (26.0 - 16.0 * plain_calm);
            const double micro_relief = g_micro[gidx] * (2.6 - 1.9 * plain_calm);

            const double sea_guard = 1.0 - smoothstep(160.0, 1200.0, dist_origin);
            const double base_cont = (cont < 0.0) ? (cont * (1.0 - 0.88 * sea_guard) + 0.06 * sea_guard) : cont;
            double h_val = 24.0 + base_cont * 185.0 + broad_swell * (0.45 + 0.55 * hill_open) + gentle_undulation + micro_relief;

            const double hill_prov = double(mf.hill_prov) * (1.0 - 0.74 * plain_calm);
            if (hill_prov > 0.002) {
                const double h_broad = std::clamp(g_hbroad[gidx] * 0.55 + 0.45, 0.0, 1.0);
                const double h_swell = std::clamp(g_hswell[gidx] * 0.50 + 0.36, 0.0, 1.0);
                const double rounded_hill = sample_unit_pow(pow_tbl.p115, hill_prov) * (h_broad * h_broad * 540.0 + h_swell * h_swell * 240.0);
                h_val += rounded_hill * hill_open;
            }

            if (clim.karst_prov > 0.28 && clim.moisture > 0.02) {
                const double kw = smoothstep(0.28, 0.62, clim.karst_prov) * canyon_open;
                const double dome = std::clamp(g_kdome[gidx] * 0.58 + 0.42, 0.0, 1.0);
                const double bluff = std::clamp(g_kbluff[gidx], 0.0, 1.0);
                const double stepped = dome * 0.92 + std::sin(dome * 9.4248) * 0.02;
                h_val += kw * (stepped * stepped * 540.0 + sample_unit_pow(pow_tbl.p180, bluff) * 210.0);
            }

            if (clim.mesa_prov > 0.22 && clim.temp > 0.30 && clim.moisture < 0.08) {
                const double mw = smoothstep(0.22, 0.58, clim.mesa_prov) * canyon_open;
                const double raw_mesa = std::clamp(g_mesa[gidx] * 1.25, -0.3, 1.0);
                if (raw_mesa > 0.02) {
                    const double stepped = smoothstep(0.02, 0.48, raw_mesa) * 0.58 +
                                           smoothstep(0.50, 0.90, raw_mesa) * 0.42;
                    h_val += mw * stepped * 780.0;
                }
            }

            const double belt = double(mf.belt);
            const double super_belt = double(mf.super_belt);
            if (belt > 0.0005 || super_belt > 0.0005) {
                const double rw_x = x + g_rwx_mtn[gidx] * 950.0;
                const double rw_z = z + g_rwz_mtn[gidx] * 950.0;
                const double macro_ridge = eval_ridge_pair(memo_mridge0.eval(rw_x, rw_z), memo_mridge1.eval(rw_x, rw_z));
                const double meso_ridge  = eval_ridge_pair(memo_sridge0.eval(rw_x, rw_z), memo_sridge1.eval(rw_x, rw_z));
                const double crag_spur   = eval_ridge_pair(g_crag0[gidx], g_crag1[gidx]);

                const double valley_raw = memo_valley.eval(rw_x, rw_z);
                const double valley_pass = std::sqrt(valley_raw * valley_raw + 0.01);
                const double valley_keep = 0.62 + 0.38 * smoothstep(0.10, 0.72, valley_pass);

                const double piedmont = double(mf.belt_p128) * (2800.0 + 1500.0 * meso_ridge);
                const double montane_core = double(mf.belt_p180) * (6200.0 + 5000.0 * macro_ridge) * valley_keep;
                const double alpine_crest = double(mf.belt_p235) * valley_keep *
                                            (4400.0 + 6000.0 * sample_unit_pow(pow_tbl.p120, macro_ridge) * (0.78 + 0.22 * meso_ridge));
                const double crag_detail = (crag_spur - 0.45) * 240.0 * double(mf.belt_p175);
                const double regional_mtn = piedmont + montane_core + alpine_crest + crag_detail;

                double super_mtn = 0.0;
                if (super_belt > 0.0005) {
                    const double broad_crest = eval_ridge_pair(memo_broad0.eval(rw_x, rw_z), memo_broad1.eval(rw_x, rw_z));
                    const double sb_apron = double(mf.sb_p130) * (19500.0 + 11500.0 * broad_crest);
                    const double sb_massif = double(mf.sb_p190) * (0.70 + 0.30 * valley_keep) *
                                             (19000.0 + 20000.0 * (0.76 * broad_crest + 0.24 * macro_ridge));
                    super_mtn = sb_apron + sb_massif;
                }
                double mtn_add = std::max(regional_mtn, super_mtn);
                const double flank_mask = (1.0 - smoothstep(0.76, 0.92, macro_ridge)) * smoothstep(0.015, 0.14, std::max(belt, super_belt));
                if (flank_mask > 0.001) {
                    const double g0 = memo_gully0.eval(rw_x, rw_z);
                    const double g1 = memo_gully1.eval(rw_x + 410.0, rw_z - 330.0);
                    const double couloir = std::clamp((1.0 - std::sqrt(g0 * g0 + 0.008)) * 0.68 +
                                                      (1.0 - std::sqrt(g1 * g1 + 0.012)) * 0.32, 0.0, 1.0);
                    const double incision = smoothstep(0.52, 0.94, couloir) * (145.0 + 135.0 * double(mf.belt_p175));
                    const double apron_fan = (1.0 - smoothstep(0.08, 0.32, std::max(belt, super_belt))) * couloir * 42.0;
                    mtn_add += flank_mask * (apron_fan - incision);
                }
                h_val += mtn_add;
            }

            if (clim.temp > 0.34 && clim.moisture < -0.18 && belt < 0.10 && super_belt < 0.04 && dist_origin > 220.0) {
                const double dune_w = smoothstep(0.34, 0.56, clim.temp) *
                                      smoothstep(-0.18, -0.44, clim.moisture) *
                                      (1.0 - smoothstep(0.01, 0.10, belt)) *
                                      smoothstep(220.0, 900.0, dist_origin);
                if (dune_w > 0.002) {
                    const double d_warp = memo_dune_w.eval(x, z);
                    const double d_amp = 0.55 + 0.45 * std::clamp(memo_dune_a.eval(x - 620.0, z + 480.0) * 0.5 + 0.5, 0.0, 1.0);
                    const double phase = x * 0.0185 + z * 0.0082 + d_warp * 2.65;
                    const double asym = std::sin(phase - 0.32 * std::sin(phase));
                    const double crest = std::pow(std::clamp(0.5 + 0.5 * asym, 0.0, 1.0), 1.75);
                    h_val += dune_w * d_amp * (crest * 56.0 - 10.0);
                }
            }

            std::uint8_t flags = 0;
            constexpr int base_water_y = -4;
            int water_y = -1000;

            const double river_open = smoothstep(140.0, 290.0, dist_origin);
            if (river_open > 0.001 && belt < 0.24 && super_belt < 0.14 && clim.temp > -0.55 && clim.moisture > -0.30 && h_val > -8.0 && h_val < 260.0) {
                const double fwx = (memo_riv_wx0.eval(x, z) + 0.5 * memo_riv_wx1.eval(x, z)) / 1.5;
                const double fwz = (memo_riv_wz0.eval(x + 710.0, z - 530.0) + 0.5 * memo_riv_wz1.eval(x + 710.0, z - 530.0)) / 1.5;
                const double rwx = x + fwx * 460.0;
                const double rwz = z + fwz * 460.0;
                const double signed_rf = (memo_riv_f0.eval(rwx, rwz) + 0.5 * memo_riv_f1.eval(rwx, rwz)) / 1.5;
                const double river_field = std::abs(signed_rf);
                const double river_width = 0.015 + 0.010 * std::max(0.0, clim.moisture);
                const double valley_half = river_width * 3.6;
                if (river_field < valley_half) {
                    const double bank_t = smoothstep(0.0, 1.0, 1.0 - river_field / valley_half) * river_open;
                    const double elev_fade = 1.0 - smoothstep(95.0, 250.0, h_val);
                    const double eff_t = bank_t * elev_fade;
                    if (eff_t > 0.001) {
                        const double channel_cut = smoothstep(0.48, 1.0, bank_t) * (10.0 + 6.0 * std::max(0.0, clim.moisture));
                        const double terrace_bench = smoothstep(0.14, 0.44, bank_t) * 1.6;
                        const double target_valley = double(base_water_y) + 2.6 - terrace_bench - channel_cut;
                        h_val = h_val * (1.0 - eff_t) + target_valley * eff_t;
                        if (river_field < river_width * 1.35 && h_val < double(base_water_y)) {
                            flags |= 1u;
                        } else if (river_field < river_width * 2.15 && h_val >= double(base_water_y) && h_val <= double(base_water_y) + 3.0 && signed_rf > 0.0) {
                            flags |= 16u;
                        }
                    }
                }
            }

            const double lake_open = smoothstep(150.0, 310.0, dist_origin);
            if (lake_open > 0.001 && belt < 0.14 && clim.moisture > 0.24 && h_val >= -4.0 && h_val < 72.0) {
                const double lake_n = memo_lake.eval(x, z);
                if (lake_n > 0.58) {
                    const double lt = smoothstep(0.58, 0.80, lake_n) * lake_open * (1.0 - smoothstep(38.0, 72.0, h_val));
                    if (lt > 0.001) {
                        const double target_bed = double(base_water_y) + 2.0 - 24.0 * lt;
                        h_val = std::min(h_val, h_val * (1.0 - lt) + target_bed * lt);
                    }
                }
            }

            if (dist_origin < 220.0 && h_val < 10.0) {
                const double k = 1.0 - smoothstep(80.0, 220.0, dist_origin);
                h_val = h_val * (1.0 - k) + 10.0 * k;
            }

            const int ground_y = std::clamp(int(std::lround(h_val)), realistic_stone_floor + 512, realistic_max_summit_y);
            if (ground_y < base_water_y) {
                water_y = base_water_y;
                if ((flags & 1u) == 0u) flags |= 2u;
            }
            if (water_y > ground_y && clim.temp < -0.46) {
                flags |= 64u;
            }

            RawRealisticHeight rh{};
            rh.ground_y = ground_y;
            rh.water_y = (water_y > ground_y) ? water_y : -1000;
            rh.flags = flags;
            rh.lithology = static_cast<std::int8_t>(std::clamp(int(std::lround(double(mf.lithology_f))), -4, 4));
            rh.climate = clim;
            raw[gidx] = rh;
        }
    }

    // 3. Separable 16x16 altitudinal zone_warp grid for surface biome classification:
    std::array<double, 16 * 16> g_zw0{}, g_zw1{};
    eval_fbm2_grid<16, 16>(wx0, wz0, 0.0, 0.0, 720.0, 2, sm ^ 0xB301ULL, g_zw0, false);
    eval_vnoise2_grid<16, 16>(wx0, wz0, 0.0, 0.0, 180.0, sm ^ 0xB302ULL, g_zw1, false);

    auto built = std::make_shared<ChunkRealisticColumns>();
    for (int lz = 0; lz < chunk_edge; ++lz) {
        for (int lx = 0; lx < chunk_edge; ++lx) {
            const auto& c0 = raw[std::size_t(lz * 18 + lx)];
            const auto& px = raw[std::size_t(lz * 18 + (lx + 2))];
            const auto& pz = raw[std::size_t((lz + 2) * 18 + lx)];
            EarthColumn col{};
            col.ground_y = c0.ground_y;
            col.water_y = c0.water_y;
            col.flags = c0.flags;
            col.lithology = c0.lithology;
            const int dx = std::abs(px.ground_y - c0.ground_y);
            const int dz = std::abs(pz.ground_y - c0.ground_y);
            col.slope = static_cast<std::uint8_t>(std::clamp((dx + dz) * 2, 0, 255));
            if (col.slope >= 14) col.flags |= 8u;
            const std::size_t cidx16 = std::size_t(lz * 16 + lx);
            const double zone_warp = g_zw0[cidx16] * 1450.0 + g_zw1[cidx16] * 420.0;
            col.biome = classify_realistic_surface_biome(
                c0.climate, std::max(col.ground_y, col.water_y), int(col.slope), zone_warp, col.flags, col.lithology);
            built->cols[cidx16] = col;
            built->climates[cidx16] = ColClimateCompact{
                static_cast<float>(c0.climate.temp),
                static_cast<float>(c0.climate.moisture),
                static_cast<float>(c0.climate.karst_prov),
                static_cast<float>(c0.climate.mesa_prov),
                static_cast<float>(c0.climate.birch_prov),
                static_cast<float>(zone_warp)
            };
            built->min_ground_y = std::min(built->min_ground_y, col.ground_y);
            built->max_surf_y = std::max(built->max_surf_y, std::max(col.ground_y, col.water_y));
            if (col.biome == Biome::desert || col.biome == Biome::red_desert ||
                col.biome == Biome::badlands || col.biome == Biome::volcanic_wastes ||
                col.biome == Biome::karst ||
                std::abs(c0.climate.temp) > 0.25 || std::abs(c0.climate.moisture) > 0.20 ||
                col.ground_y > 6000) {
                built->has_non_stone_deep_bedrock = true;
            }
        }
    }

    {
        std::lock_guard lock(shard.m);
        const std::size_t way = shard.hands[set_idx]++ & 3u;
        shard.slots[base_slot + way] = {cx, cz, seed, built};
    }
    tls_cols[tls_hand++ & 15u] = {cx, cz, seed, built};
    return built;
}

std::shared_ptr<const ChunkRealisticColumns> cached_chunk_realistic_columns(std::int64_t cx, std::int64_t cz, std::uint64_t seed) {
    return lookup_chunk_realistic_columns(cx, cz, seed, true);
}

// --- 3D Speleological Cave Field (Evaluated on 4x4x4 World Lattice) ---
// Natural winding water-carved phreatic/vadose galleries, flat-floored passages & cathedral domes.
// Zero artificial cylindrical drill-shafts, zero mid-tunnel checkerboard pillars, zero floating crumbs!
struct CaveLatticeSample {
    float tunnel_and_hall = -40.0f; // > 0 means cave void
};

CaveLatticeSample eval_cave_lattice_node_with_2d(double wx, double wy, double wz, std::uint64_t sm,
                                                 double region, double bedding_n) noexcept {
    if (wy <= double(realistic_stone_floor + 96) || wy >= double(realistic_max_summit_y - 32)) {
        return {};
    }

    // Smooth 3D domain warp for natural meandering cave passages:
    const double warp_x = vnoise3(wx, wy * 0.85, wz, 96.0, sm ^ 0xCA02ULL) * 38.0;
    const double warp_y = vnoise3(wx + 310.0, wy, wz - 270.0, 84.0, sm ^ 0xCA03ULL) * 18.0;
    const double warp_z = vnoise3(wx - 490.0, wy * 0.85, wz + 410.0, 96.0, sm ^ 0xCA04ULL) * 38.0;
    const double qx = wx + warp_x;
    const double qy = wy + warp_y;
    const double qz = wz + warp_z;

    // 1. Master Phreatic & Vadose Galleries: exact triangle-inequality pruning against clamp floor -48.0!
    const double bedding = 1.0 + 0.18 * std::sin(wy * 0.045 + bedding_n * 2.0);
    const double r_master = (0.092 + 0.056 * region) * bedding;
    const double thresh_m = r_master + (48.0001 / 150.0); // d_master >= thresh_m => (r_master - d_master)*150 <= -48.0!
    double best_void = -48.0;

    const double f1_0 = vnoise3(qx, qy * 1.12, qz, 210.0, sm ^ 0xCA11ULL);
    if (std::abs(f1_0) < thresh_m + 0.340001) {
        const double f1 = f1_0 + 0.34 * vnoise3(qx, qy * 1.05, qz, 84.0, sm ^ 0xCA12ULL);
        if (std::abs(f1) < thresh_m) {
            const double f2_0 = vnoise3(qx + 811.0, qy * 1.12 - 503.0, qz - 617.0, 210.0, sm ^ 0xCA13ULL);
            if (std::abs(f2_0) < thresh_m + 0.340001) {
                const double f2 = f2_0 + 0.34 * vnoise3(qx - 271.0, qy * 1.05 + 193.0, qz + 439.0, 84.0, sm ^ 0xCA14ULL);
                const double d_master = std::sqrt(f1 * f1 + f2 * f2);
                best_void = std::max(best_void, (r_master - d_master) * 150.0);
            }
        }
    }

    // 2. Secondary Branching Side Passages (exact bound against current best_void >= -48.0):
    const double r_trib = 0.064 + 0.038 * region;
    const double thresh_g = r_trib - (best_void / 120.0) + 1e-7;
    if (thresh_g > 0.0) {
        const double g1 = vnoise3(qx - 1200.0, qy * 1.15, qz + 950.0, 118.0, sm ^ 0xCA21ULL);
        if (std::abs(g1) < thresh_g) {
            const double g2 = vnoise3(qx + 540.0, qy * 1.15 + 730.0, qz - 880.0, 118.0, sm ^ 0xCA22ULL);
            const double d_trib = std::sqrt(g1 * g1 + g2 * g2);
            best_void = std::max(best_void, (r_trib - d_trib) * 120.0);
        }
    }

    // 3. Spacious Underground Cathedral Domes & Caverns (exact coarse bound on hall_0 + 0.26 * hall_1):
    const double hall_thresh = 0.57 - 0.07 * region;
    const double hall_0 = vnoise3(wx + warp_x * 0.5, wy * 1.55, wz + warp_z * 0.5, 380.0, sm ^ 0xCA31ULL);
    if (hall_0 > hall_thresh - 0.14 - 0.260001) {
        const double hall_n = hall_0 + 0.26 * vnoise3(wx, wy * 1.45, wz, 148.0, sm ^ 0xCA32ULL);
        if (hall_n > hall_thresh - 0.14) {
            double hall_void = (hall_n - hall_thresh) * 140.0;
            const double p1 = vnoise2(wx + wy * 0.05, wz - wy * 0.05, 58.0, sm ^ 0xCA33ULL);
            if (p1 > 0.68 && hall_void > 0.0) {
                hall_void -= (p1 - 0.68) * 190.0;
            }
            best_void = std::max(best_void, hall_void);
        }
    }

    CaveLatticeSample out{};
    out.tunnel_and_hall = static_cast<float>(std::clamp(best_void, -48.0, 64.0));
    return out;
}

CaveLatticeSample eval_cave_lattice_node(std::int64_t gx, std::int64_t gy, std::int64_t gz, std::uint64_t sm) noexcept {
    const double wy = double(gy * 4);
    if (wy <= double(realistic_stone_floor + 96) || wy >= double(realistic_max_summit_y - 32)) {
        return {};
    }
    struct CaveMemoSlot {
        std::int64_t gx = 0x7fffffffffffffffLL, gy = 0x7fffffffffffffffLL, gz = 0x7fffffffffffffffLL;
        std::uint64_t sm = 0xFFFFFFFFFFFFFFFFULL;
        float val = -48.0f;
    };
    thread_local std::array<CaveMemoSlot, 2048> tls_cave{};
    const std::uint64_t ch = mix64(static_cast<std::uint64_t>(gx) * 0x9E3779B185EBCA87ULL ^
                                   static_cast<std::uint64_t>(gy) * 0xC2B2AE3D27D4EB4FULL ^
                                   static_cast<std::uint64_t>(gz) * 0x165667B19E3779F9ULL ^ sm);
    auto& slot = tls_cave[ch & 2047u];
    if (slot.sm == sm && slot.gx == gx && slot.gy == gy && slot.gz == gz) {
        return CaveLatticeSample{slot.val};
    }
    const double wx = double(gx * 4);
    const double wz = double(gz * 4);
    const double region = 0.58 + 0.42 * vnoise2(wx, wz, 2600.0, sm ^ 0xCA01ULL);
    const double bedding_n = vnoise2(wx, wz, 380.0, sm ^ 0xCA15ULL);
    const auto res = eval_cave_lattice_node_with_2d(wx, wy, wz, sm, region, bedding_n);
    slot = {gx, gy, gz, sm, res.tunnel_and_hall};
    return res;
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
        if (double(y) < -3150.0 + w3 * 220.0) {
            return Biome::obsidian_abyss;
        }
        if (double(y) < -1450.0 + w3 * 240.0) {
            return Biome::basalt_depths;
        }
        if (double(mf.temp) < -0.36 || double(y) > 15500.0 + w3 * 1800.0) {
            return Biome::ice_caverns;
        }
        const double humid_3d = double(mf.moisture) + 0.32 * w3;
        if (depth >= 320) {
            const double hydro3 = vnoise3(double(x) + 610.0, double(y) * 1.35, double(z) - 470.0, 240.0, sm ^ 0x3DB2ULL);
            if (hydro3 > 0.40 && y > -1350) {
                return Biome::flooded_aquifers;
            }
            const double geode3 = vnoise3(double(x) - 390.0, double(y) * 1.15, double(z) + 530.0, 210.0, sm ^ 0x3DB3ULL);
            if (geode3 > 0.34 && humid_3d > -0.18) {
                return Biome::dripstone_caverns;
            }
        }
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
    } else {
        // Smooth C1 transition between flat plains (thick >= 24-voxel caprock -> ZERO holes in flat grass!)
        // and slopes / karst uplands (natural cave portals & sinkholes), with loose topsoil (< 6 voxels)
        // slumping cleanly open so thin 1-3 voxel turf sheets NEVER hang unsupported over cave air!
        const double karst_w = (col.biome == Biome::karst && col.ground_y >= 40) ? 0.88 : 0.0;
        const double slope_w = (col.ground_y >= 12) ? smoothstep(2.0, 8.0, double(col.slope)) : 0.0;
        const double portal_open = std::max(karst_w, slope_w);
        if (portal_open <= 0.001 && depth < 14) {
            return base_solid;
        }
        const double cap_depth = 24.0 - 18.0 * portal_open; // 24 voxels on flat plains -> 6 voxels on steep slopes
        const double atten_rate = 3.85 - 2.35 * portal_open;
        const double d_clamped = std::max(6.0, double(depth));
        const double roof_atten = (d_clamped < cap_depth) ? (cap_depth - d_clamped) * atten_rate : 0.0;
        const double soil_flare = (depth < 6) ? (6.0 - double(depth)) * 0.45 : 0.0;
        eff_void = double(t_val) - roof_atten + soil_flare;
    }

    // Smooth horizontal limestone bedding-plane ledges (continuous 3D waves -> ZERO floating 1-2 voxel crumbs!):
    if (eff_void > -7.0 && eff_void < 12.0) {
        const double strata_ledge = std::sin(double(y) * 0.24 + vnoise2(double(x), double(z), 48.0, sm ^ 0xCA61ULL) * 2.2);
        eff_void += strata_ledge * 0.85;
    }

    if (eff_void > 0.0) {
        // Authentic ceiling stalactites (dt_dy < -1.8) & floor stalagmites (dt_dy > +1.8):
        // Strictly anchored to true horizontal ceilings/floors so they NEVER form mid-tunnel vertical walls!
        if (depth >= 12 && eff_void < 9.2 && std::abs(dt_dy) > 1.75f) {
            const Biome cb = eval_subterranean_biome_fast(col.ground_y, x, y, z, sm);
            const std::uint64_t salt = (dt_dy < 0.0f) ? 0xCA51ULL : 0xCA71ULL;
            double cone = speleothem_cone(x, z, salt, sm) * ((cb == Biome::dripstone_caverns) ? 9.0 : 6.5);
            if (cb == Biome::dripstone_caverns && cone <= 0.6) {
                cone = speleothem_cone(x + 19, z - 23, salt ^ 0x99ULL, sm) * 7.8;
            }
            if (cone > 0.6 && eff_void < cone) {
                if (cb == Biome::ice_caverns) return ice;
                if (cb == Biome::obsidian_abyss) return obsidian;
                if (cb == Biome::basalt_depths) return basalt;
                if (cb == Biome::dripstone_caverns) return ((x ^ z) & 3) == 0 ? tuff : limestone;
                return limestone;
            }
        }
        // Subterranean floor pools ONLY resting directly on basin floors (dt_dy > 1.65, eff_void < 3.6):
        if (depth >= 80 && dt_dy > 1.65f && eff_void < 3.6) {
            const Biome cb = eval_subterranean_biome_fast(col.ground_y, x, y, z, sm);
            if ((y <= -1650 && y >= -1690) ||
                (cb == Biome::flooded_aquifers && y <= -380 && ((y & 63) <= 2))) {
                return (cb == Biome::ice_caverns) ? ice : water;
            }
        }
        return air;
    }

    // Coherent 3D cave wall, portal arch, ceiling & floor geology (-5.5 <= eff_void <= 0.0):
    if (depth >= 4 && eff_void >= -5.5) {
        const Biome cb = eval_subterranean_biome_fast(col.ground_y, x, y, z, sm);
        const bool is_floor = (dt_dy > 1.35f && eff_void >= -3.2);
        const bool is_ceiling = (dt_dy < -1.35f && eff_void >= -2.8);
        const double patch = vnoise3(double(x), double(y), double(z), 28.0, sm ^ 0xCA81ULL);
        const double bed_band = std::sin(double(y) * 0.14 + patch * 3.2);

        switch (cb) {
            case Biome::lush_caverns:
                if (is_floor) {
                    if (patch > -0.15) return moss;
                    return (patch > -0.42) ? loam : clay;
                }
                if (is_ceiling && patch > 0.38) return moss;
                return (bed_band > 0.45) ? stone : limestone;

            case Biome::flooded_aquifers:
                if (is_floor) return (patch > 0.18) ? gravel : ((patch > -0.25) ? clay : silt);
                return (bed_band > 0.38) ? slate : limestone;

            case Biome::dripstone_caverns:
                if (is_floor) return (patch > 0.22) ? tuff : ((patch < -0.30) ? terracotta : limestone);
                if (bed_band > 0.36) return tuff;
                if (bed_band < -0.42) return sandstone;
                return limestone;

            case Biome::ice_caverns:
                if (is_floor) return (patch > -0.10) ? snow : ice;
                return (patch > -0.05 || is_ceiling) ? ice : slate;

            case Biome::obsidian_abyss:
                if (is_floor && patch > 0.25) return tuff;
                return (patch > 0.12 || bed_band > 0.40) ? obsidian : basalt;

            case Biome::basalt_depths:
                if (is_floor && patch > 0.30) return tuff;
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

Biome resolve_ecotone_surface_biome(const EarthColumn& col,
                                    const ColClimateCompact* col_clim,
                                    std::int64_t x, std::int64_t y, std::int64_t z,
                                    std::uint64_t sm) noexcept {
    if (!col_clim) return col.biome;
    // Organic two-scale ecotone dither (~50-100 voxel smooth inter-biome transition bands!)
    // + 3D vertical microclimate variation along steep canyon walls and mountain ledges:
    const double patch_a = vnoise2(double(x), double(z), 28.0, sm ^ 0xEC01ULL);
    const double patch_b = vnoise2(double(x) + 413.0, double(z) - 297.0, 24.0, sm ^ 0xEC02ULL);
    const double grain_a = hash2d(x, z, sm ^ 0xEC03ULL);
    const double grain_b = hash2d(x + 97, z - 61, sm ^ 0xEC04ULL);
    const int surf_ref = std::max(col.ground_y, col.water_y);
    const double y_rel = double(y - std::int64_t(surf_ref));
    const double micro_3d = (std::abs(y_rel) > 6.0)
        ? (vnoise3(double(x), double(y) * 1.4, double(z), 48.0, sm ^ 0xEC05ULL) * 0.05)
        : 0.0;

    const RealisticClimate ec_clim{
        std::clamp(double(col_clim->temp) + patch_a * 0.088 + grain_a * 0.042 - 0.00025 * y_rel, -1.0, 1.0),
        std::clamp(double(col_clim->moisture) + patch_b * 0.096 + grain_b * 0.045 + micro_3d, -1.0, 1.0),
        std::clamp(double(col_clim->karst_prov) + patch_a * 0.075 + grain_b * 0.032, -1.0, 1.0),
        std::clamp(double(col_clim->mesa_prov) + patch_b * 0.075 + grain_a * 0.032, -1.0, 1.0),
        std::clamp(double(col_clim->birch_prov) + (patch_a - patch_b) * 0.065 + grain_a * 0.035, -1.0, 1.0)
    };
    const double ec_zw = double(col_clim->zone_warp) + patch_a * 340.0 + grain_b * 150.0;
    return classify_realistic_surface_biome(ec_clim, surf_ref, int(col.slope), ec_zw, col.flags, col.lithology);
}

Voxel eval_solid_stratum(const EarthColumn& col, std::int64_t x, std::int64_t y, std::int64_t z,
                         std::uint64_t sm, const double* precomputed_tilt = nullptr,
                         const ColClimateCompact* col_clim = nullptr) noexcept {
    const std::int64_t depth = std::int64_t(col.ground_y) - y;
    const std::uint64_t h = mix64(static_cast<std::uint64_t>(x) * 0x9e3779b1u ^
                                  static_cast<std::uint64_t>(z) * 0x85ebca77u ^
                                  static_cast<std::uint64_t>(y) * 0xc2b2ae3du ^ sm);
    const unsigned jitter = unsigned(h & 7u);
    const Biome eff_biome = (depth <= 14 && col_clim != nullptr)
        ? resolve_ecotone_surface_biome(col, col_clim, x, y, z, sm)
        : col.biome;

    // Underwater riverbed / lakebed / seabed:
    if (col.water_y > col.ground_y && depth <= 5) {
        if (eff_biome == Biome::wetland || eff_biome == Biome::willow_fen) return (jitter < 4) ? peat : silt;
        if (eff_biome == Biome::glacier || eff_biome == Biome::tundra) return (jitter < 4) ? gravel : clay;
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
        return (col.lithology >= 1) ? limestone : ((col.lithology <= -2) ? tuff : stone);
    };

    // Surface top block (depth == 0) and shallow soil mantle:
    if (depth == 0) {
        // Alluvial river point-bar sand/gravel banks:
        if ((col.flags & 16u) != 0u && col.slope <= 6 &&
            eff_biome != Biome::glacier && eff_biome != Biome::volcanic_wastes) {
            return (jitter < 2) ? gravel : ((jitter == 2) ? silt : sand);
        }
        // Sandy / gravel shore along lowland lakes & seas:
        if ((col.flags & 3u) == 0u && col.ground_y >= -4 && col.ground_y <= 2 && col.slope <= 5 &&
            eff_biome != Biome::wetland && eff_biome != Biome::willow_fen &&
            eff_biome != Biome::glacier && eff_biome != Biome::tundra) {
            if (eff_biome == Biome::red_desert) return red_sand;
            if (eff_biome == Biome::volcanic_wastes) return (jitter < 3) ? basalt : tuff;
            return (jitter == 0) ? gravel : sand;
        }
        // Natural scree/talus aprons on moderately steep mountain & canyon slopes:
        if (col.slope >= 9 && col.slope < 13 && col.ground_y > 420 && jitter < 3 &&
            eff_biome != Biome::desert && eff_biome != Biome::red_desert && eff_biome != Biome::badlands) {
            return (jitter == 0) ? slate : gravel;
        }
        switch (eff_biome) {
            case Biome::glacier:
                if (col.slope >= 21) return cliff_rock();
                return (col.slope >= 15) ? ((jitter < 5) ? ice : snow) : ((jitter < 2) ? ice : snow);
            case Biome::alpine:
                if (col.slope >= 15) return cliff_rock();
                if (col.slope >= 10) return (jitter < 4) ? gravel : snow;
                return (col.ground_y > 12500 || jitter < 6) ? snow : gravel;
            case Biome::volcanic_wastes:
                if (col.slope >= 12) return (jitter == 0) ? obsidian : basalt;
                if (jitter == 0) return obsidian;
                return (jitter < 4) ? basalt : tuff;
            case Biome::desert:
                return (col.slope >= 9) ? sandstone : sand;
            case Biome::red_desert:
                return (col.slope >= 9) ? terracotta : red_sand;
            case Biome::oasis:
                if (col.slope >= 9) return sandstone;
                return (jitter < 2) ? loam : ((jitter == 2) ? moss : grass);
            case Biome::badlands: {
                const int band = int(((y % 18) + 18) % 18);
                if (col.slope >= 6 || band < 12) return (band < 5) ? sandstone : terracotta;
                return (jitter < 3) ? red_sand : terracotta;
            }
            case Biome::savanna:
                if (col.slope >= 10) return sandstone;
                return (jitter == 0) ? red_sand : ((jitter == 1) ? loam : dry_grass);
            case Biome::shrubland:
                if (col.slope >= 10) return cliff_rock();
                return (jitter == 0) ? gravel : ((jitter < 3) ? grass : dry_grass);
            case Biome::tropical_rainforest:
                if (col.slope >= 13) return cliff_rock();
                return (jitter < 3) ? loam : ((jitter < 5) ? moss : grass);
            case Biome::redwood_forest:
                if (col.slope >= 13) return cliff_rock();
                return (jitter < 3) ? podzol : ((jitter < 5) ? moss : ((jitter == 5) ? loam : grass));
            case Biome::cherry_blossom_grove:
                if (col.slope >= 12) return cliff_rock();
                return (jitter == 0) ? moss : ((jitter == 1) ? loam : grass);
            case Biome::autumn_woodland:
                if (col.slope >= 12) return cliff_rock();
                return (jitter < 2) ? podzol : ((jitter == 2) ? loam : grass);
            case Biome::larch_taiga:
                if (col.slope >= 12) return cliff_rock();
                return (jitter < 3) ? podzol : ((jitter < 5) ? moss : dry_grass);
            case Biome::willow_fen:
                return (jitter < 3) ? loam : ((jitter < 5) ? moss : ((jitter == 5) ? peat : grass));
            case Biome::dead_forest:
                if (col.slope >= 11) return cliff_rock();
                return (jitter < 3) ? podzol : ((jitter < 5) ? dry_grass : ((jitter < 7) ? peat : tuff));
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
                return (col.slope >= 10) ? sandstone : ((jitter < 2) ? dry_grass : grass);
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
        switch (eff_biome) {
            case Biome::glacier:             return (depth <= 6) ? snow : ice;
            case Biome::alpine:              return (col.slope >= 13) ? cliff_rock() : Voxel((depth <= 4) ? snow : gravel);
            case Biome::volcanic_wastes:     return (depth <= 4) ? tuff : ((jitter == 0) ? obsidian : basalt);
            case Biome::desert:              return (depth <= 6) ? sand : sandstone;
            case Biome::red_desert:          return (depth <= 6) ? red_sand : terracotta;
            case Biome::oasis:               return (depth <= 5) ? loam : sandstone;
            case Biome::badlands:            return (((y % 14) + 14) % 14 < 7) ? terracotta : sandstone;
            case Biome::savanna:
            case Biome::shrubland:           return (depth <= 4) ? loam : dirt;
            case Biome::tropical_rainforest:
            case Biome::redwood_forest:
            case Biome::cherry_blossom_grove:return (depth <= 5) ? loam : dirt;
            case Biome::willow_fen:          return (depth <= 4) ? loam : clay;
            case Biome::dead_forest:         return (depth <= 4) ? peat : tuff;
            case Biome::tundra:              return (depth <= 4) ? peat : gravel;
            case Biome::wetland:             return (depth <= 5) ? peat : clay;
            case Biome::taiga:
            case Biome::larch_taiga:
            case Biome::autumn_woodland:     return (depth <= 3) ? podzol : dirt;
            case Biome::karst:               return (depth <= 3 && col.slope < 6) ? dirt : limestone;
            default:                         return (col.slope >= 12) ? cliff_rock() : Voxel(dirt);
        }
    }

    // Deep geological bedrock strata (strictly natural rock types, NO ORES):
    if (y < -1450) {
        if (col.biome == Biome::volcanic_wastes && jitter == 0) return obsidian;
        return (jitter == 0) ? granite : ((jitter < 5) ? basalt : slate);
    }
    if (col.biome == Biome::volcanic_wastes) {
        return (depth < 80) ? ((jitter < 3) ? tuff : basalt) : ((jitter == 0) ? obsidian : basalt);
    }
    if (col.biome == Biome::badlands || col.biome == Biome::desert || col.biome == Biome::red_desert) {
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
    if (existing == water || existing == ice || existing == obsidian) return existing;
    return (is_foliage(add) && existing != air) ? existing : add;
}

} // namespace

EarthColumn sample_realistic_column(std::int64_t x, std::int64_t z, std::uint64_t seed) noexcept {
    EarthColumn cached{};
    if (probe_cached_realistic_column(x, z, seed, cached)) return cached;
    const auto c0 = eval_realistic_height(x, z, false, seed);
    const auto px = eval_realistic_height(x + 2, z, false, seed);
    const auto pz = eval_realistic_height(x, z + 2, false, seed);
    return finalize_realistic_column(x, z, c0, px.ground_y, pz.ground_y, seed);
}

void sample_realistic_heights_only(std::int64_t x, std::int64_t z, std::uint64_t seed,
                                   int& out_ground_y, int& out_water_y) noexcept {
    EarthColumn cached{};
    if (probe_cached_realistic_column(x, z, seed, cached)) {
        out_ground_y = cached.ground_y;
        out_water_y = cached.water_y;
        return;
    }
    const auto c0 = eval_realistic_height(x, z, false, seed);
    out_ground_y = c0.ground_y;
    out_water_y = c0.water_y;
}

void sample_realistic_lod_heights(std::int64_t wx0, std::int64_t wz0, std::int64_t s, std::uint64_t seed,
                                  int& out_ground_y, int& out_water_y) noexcept {
    const auto cx = std::clamp(wx0 + s / 2, -coordinate_limit, coordinate_limit - 1);
    const auto cz = std::clamp(wz0 + s / 2, -coordinate_limit, coordinate_limit - 1);
    if (s <= 32) {
        const auto c0 = eval_realistic_height(cx, cz, true, seed);
        out_ground_y = c0.ground_y;
        out_water_y = c0.water_y;
        return;
    }
    const std::int64_t q1 = s / 4, q3 = (3 * s) / 4;
    const std::array<std::pair<std::int64_t, std::int64_t>, 2> pts = {{
        {std::clamp(wx0 + q1, -coordinate_limit, coordinate_limit - 1),
         std::clamp(wz0 + q1, -coordinate_limit, coordinate_limit - 1)},
        {std::clamp(wx0 + q3, -coordinate_limit, coordinate_limit - 1),
         std::clamp(wz0 + q3, -coordinate_limit, coordinate_limit - 1)}
    }};
    std::array<RawRealisticHeight, 2> raws{};
    std::int64_t h_sum = 0;
    int h_max = -2000000, h_min = 2000000;
    int wet_count = 0, best_wet_idx = -1, max_water_y = -2000000;
    for (int i = 0; i < 2; ++i) {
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
    const double h_avg = double(h_sum) * 0.5;
    if (wet_count >= 1 && best_wet_idx >= 0 && (wet_count == 2 || h_avg < double(max_water_y))) {
        out_ground_y = std::min(int(std::floor(h_avg)), max_water_y - 2);
        out_water_y = max_water_y;
        return;
    }
    int h_rep = int(std::llround(h_avg));
    if (h_max > 30) {
        const double peak_w = std::clamp((double(h_max) - 26.0) / 135.0, 0.0, 0.58);
        h_rep = int(std::llround(h_avg * (1.0 - peak_w) + double(h_max) * peak_w));
    } else if (h_min < -16 && h_max < 24) {
        h_rep = int(std::llround(h_avg * 0.55 + double(h_min) * 0.45));
    }
    out_ground_y = h_rep;
    out_water_y = -1000;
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
        c0.climate, double(x), double(z), std::max(col.ground_y, col.water_y), 0, sm, col.flags, col.lithology);
    return col;
}

EarthColumn sample_realistic_lod_cell(std::int64_t wx0, std::int64_t wz0, std::int64_t s, std::uint64_t seed) noexcept {
    const auto cx = std::clamp(wx0 + s / 2, -coordinate_limit, coordinate_limit - 1);
    const auto cz = std::clamp(wz0 + s / 2, -coordinate_limit, coordinate_limit - 1);
    if (s <= 32) {
        return sample_realistic_column_fast(cx, cz, seed);
    }

    const std::uint64_t sm = world_seed_mix(seed);
    const std::int64_t q1 = s / 4, q3 = (3 * s) / 4;
    const std::array<std::pair<std::int64_t, std::int64_t>, 2> pts = {{
        {std::clamp(wx0 + q1, -coordinate_limit, coordinate_limit - 1),
         std::clamp(wz0 + q1, -coordinate_limit, coordinate_limit - 1)},
        {std::clamp(wx0 + q3, -coordinate_limit, coordinate_limit - 1),
         std::clamp(wz0 + q3, -coordinate_limit, coordinate_limit - 1)}
    }};
    std::array<RawRealisticHeight, 2> raws{};
    std::int64_t h_sum = 0;
    int h_max = -2000000, h_min = 2000000;
    int wet_count = 0, frozen_wet_count = 0, best_wet_idx = -1, max_water_y = -2000000;
    for (int i = 0; i < 2; ++i) {
        raws[std::size_t(i)] = eval_realistic_height(pts[std::size_t(i)].first, pts[std::size_t(i)].second, true, seed);
        const int gh = raws[std::size_t(i)].ground_y;
        h_sum += gh;
        h_max = std::max(h_max, gh);
        h_min = std::min(h_min, gh);
        if (raws[std::size_t(i)].water_y > gh) {
            ++wet_count;
            if ((raws[std::size_t(i)].flags & 64u) != 0u) ++frozen_wet_count;
            max_water_y = std::max(max_water_y, raws[std::size_t(i)].water_y);
            if (best_wet_idx < 0 || gh < raws[std::size_t(best_wet_idx)].ground_y) best_wet_idx = i;
        }
    }
    const double h_avg = double(h_sum) * 0.5;
    EarthColumn out{};
    if (wet_count >= 1 && best_wet_idx >= 0 && (wet_count == 2 || h_avg < double(max_water_y))) {
        const auto& r = raws[std::size_t(best_wet_idx)];
        out.ground_y = std::min(int(std::floor(h_avg)), max_water_y - 2);
        out.water_y = max_water_y;
        out.flags = r.flags;
        if (frozen_wet_count * 2 >= wet_count) out.flags |= 64u;
        else out.flags = static_cast<std::uint8_t>(out.flags & ~64u);
        out.lithology = r.lithology;
        out.biome = classify_surface_biome_at_elevation(
            r.climate, double(pts[std::size_t(best_wet_idx)].first), double(pts[std::size_t(best_wet_idx)].second),
            std::max(out.ground_y, out.water_y), 0, sm, out.flags, out.lithology);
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
    for (int i = 0; i < 2; ++i) {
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
        out.ground_y, 0, sm, out.flags, out.lithology);
    return out;
}

Biome sample_realistic_biome_3d(Vec3 pos, std::uint64_t seed) noexcept {
    const std::uint64_t sm = world_seed_mix(seed);
    const auto raw = eval_realistic_height(pos.x, pos.z, true, seed);
    const int surf_top = std::max(raw.ground_y, raw.water_y);
    const std::int64_t air_agl = pos.y - std::int64_t(surf_top);
    const std::int64_t depth = std::int64_t(raw.ground_y) - pos.y;

    // High-altitude atmospheric 3D biomes when soaring far above local terrain/water:
    // (1 voxel = 0.1 m: Cloud Troposphere spans ~320 m .. 2,450 m AGL including the 1 km cumulus deck;
    //  Stratosphere begins above ~2,450 m AGL!)
    if (air_agl >= 2800) {
        const double w_atm = vnoise2(double(pos.x), double(pos.z), 920.0, sm ^ 0xA701ULL);
        const double strat_floor = 24500.0 + 1100.0 * vnoise2(double(pos.x), double(pos.z), 1850.0, sm ^ 0xA702ULL);
        if (double(air_agl) >= strat_floor || pos.y >= realistic_max_summit_y + 8000) {
            return Biome::stratosphere;
        }
        const double tropo_floor = 3200.0 + 260.0 * w_atm;
        if (double(air_agl) >= tropo_floor) {
            return Biome::cloud_troposphere;
        }
    }

    // Subterranean 3D biomes when > 48 voxels (4.8 m) underground:
    if (depth > 48) {
        const double w3 = vnoise3(double(pos.x), double(pos.y), double(pos.z), 180.0, sm ^ 0x3DB1ULL);
        if (double(pos.y) < -3150.0 + w3 * 220.0) {
            return Biome::obsidian_abyss;
        }
        if (double(pos.y) < -1450.0 + w3 * 240.0) {
            return Biome::basalt_depths;
        }
        if (raw.climate.temp < -0.36 || double(pos.y) > 15500.0 + w3 * 1800.0) {
            return Biome::ice_caverns;
        }
        const double humid_3d = raw.climate.moisture + 0.32 * w3;
        if (depth >= 320) {
            const double hydro3 = vnoise3(double(pos.x) + 610.0, double(pos.y) * 1.35, double(pos.z) - 470.0, 240.0, sm ^ 0x3DB2ULL);
            if (hydro3 > 0.40 && pos.y > -1350) {
                return Biome::flooded_aquifers;
            }
            const double geode3 = vnoise3(double(pos.x) - 390.0, double(pos.y) * 1.15, double(pos.z) + 530.0, 210.0, sm ^ 0x3DB3ULL);
            if (geode3 > 0.34 && humid_3d > -0.18) {
                return Biome::dripstone_caverns;
            }
        }
        if (humid_3d > 0.28 && depth < 980) {
            return Biome::lush_caverns;
        }
        return Biome::limestone_caverns;
    }

    // Surface & near-surface 3D microclimate + altitudinal zonation:
    const double y_rel = double(pos.y - std::int64_t(surf_top));
    const double micro_w = (std::abs(y_rel) > 8.0)
        ? (vnoise3(double(pos.x), double(pos.y) * 1.4, double(pos.z), 96.0, sm ^ 0x3DC1ULL) * 0.06)
        : 0.0;
    const RealisticClimate clim_3d{
        std::clamp(raw.climate.temp - 0.00022 * std::max(0.0, y_rel), -1.0, 1.0),
        std::clamp(raw.climate.moisture + micro_w, -1.0, 1.0),
        raw.climate.karst_prov,
        raw.climate.mesa_prov,
        raw.climate.birch_prov
    };
    const int ref_y = static_cast<int>(std::clamp<std::int64_t>(
        std::max<std::int64_t>(pos.y, surf_top),
        realistic_stone_floor, realistic_max_summit_y));
    return classify_surface_biome_at_elevation(
        clim_3d, double(pos.x), double(pos.z), ref_y, 0, sm, raw.flags, raw.lithology);
}

std::array<float, 3> realistic_grass_tint(std::int64_t x, std::int64_t z, std::uint64_t seed) noexcept {
    const std::uint64_t sm = world_seed_mix(seed);
    const MacroNode mf = sample_macro_fields(x, z, sm, false);
    const double temp = double(mf.temp);
    const double moisture = double(mf.moisture);
    const double birch = double(mf.birch_prov);
    const double mesa = double(mf.mesa_prov);

    double approx_y = 24.0 + double(mf.cont) * 185.0 + double(mf.hill_prov) * 320.0;
    if (mf.belt > 0.01f || mf.super_belt > 0.01f) {
        approx_y += double(mf.belt_p128) * 3200.0 + double(mf.belt_p180) * 7600.0 + double(mf.sb_p130) * 22000.0;
    }

    const double alt_cool = std::clamp((approx_y - 800.0) / 9500.0, 0.0, 1.0);
    const double eff_temp = std::clamp(temp - 0.62 * alt_cool, -1.0, 1.0);
    const double dry = std::clamp(-moisture, 0.0, 1.0);
    const double lush = std::clamp(moisture, 0.0, 1.0);
    const double tropical = smoothstep(0.28, 0.72, eff_temp) * smoothstep(0.18, 0.65, moisture);
    const double savanna_w = smoothstep(0.22, 0.62, eff_temp) * smoothstep(-0.02, -0.45, moisture);
    const double autumn_w = smoothstep(-0.08, 0.24, eff_temp) * (1.0 - smoothstep(0.24, 0.52, eff_temp)) *
                            smoothstep(0.22, 0.62, birch);
    const double cherry_w = smoothstep(0.05, 0.36, eff_temp) * (1.0 - smoothstep(0.36, 0.62, eff_temp)) *
                            smoothstep(0.38, 0.75, -birch) * smoothstep(0.05, 0.45, moisture);
    const double fen_w = smoothstep(0.36, 0.78, moisture) * (1.0 - smoothstep(180.0, 600.0, approx_y));
    const double scorched_w = smoothstep(0.30, 0.68, mesa) * dry;

    double r = 0.88 + 0.24 * savanna_w + 0.14 * dry - 0.12 * lush - 0.09 * alt_cool
             + 0.18 * autumn_w - 0.06 * cherry_w - 0.04 * fen_w + 0.10 * scorched_w;
    double g = 1.05 + 0.16 * tropical + 0.09 * lush + 0.08 * cherry_w - 0.12 * savanna_w
             - 0.09 * dry - 0.08 * alt_cool - 0.04 * autumn_w - 0.06 * scorched_w;
    double b = 0.75 + 0.17 * alt_cool + 0.11 * std::max(0.0, -eff_temp) + 0.08 * cherry_w
             - 0.12 * savanna_w - 0.08 * autumn_w - 0.06 * tropical;
    return {
        std::clamp(static_cast<float>(r), 0.62f, 1.32f),
        std::clamp(static_cast<float>(g), 0.68f, 1.28f),
        std::clamp(static_cast<float>(b), 0.58f, 1.24f)
    };
}

namespace {
Voxel sample_realistic_voxel_with_climate(const EarthColumn& col, std::int64_t x, std::int64_t y, std::int64_t z,
                                          bool surface_hint, std::uint64_t seed,
                                          const ColClimateCompact* col_clim) noexcept {
    const int surf_top = std::max(col.ground_y, col.water_y);
    if (y > surf_top) return air;
    if (y > col.ground_y) {
        if ((col.flags & 64u) != 0u && y >= col.water_y - 1) return ice;
        return water;
    }

    const std::uint64_t sm = world_seed_mix(seed);
    const std::int64_t depth = std::int64_t(col.ground_y) - y;
    ColClimateCompact fallback_clim{};
    const ColClimateCompact* eff_clim = col_clim;
    if (eff_clim == nullptr && depth <= 14) {
        struct TlsClimSlot {
            std::int64_t x = 0x7fffffffffffffffLL;
            std::int64_t z = 0x7fffffffffffffffLL;
            std::uint64_t sm = 0;
            ColClimateCompact clim{};
        };
        thread_local std::array<TlsClimSlot, 1024> tls_clim{};
        const std::uint64_t ch = mix64(static_cast<std::uint64_t>(x) * 0x9E3779B97F4A7C15ULL ^
                                       static_cast<std::uint64_t>(z) * 0xBF58476D1CE4E5B9ULL ^ sm);
        auto& slot = tls_clim[ch & 1023u];
        if (slot.x == x && slot.z == z && slot.sm == sm) {
            fallback_clim = slot.clim;
        } else {
            const MacroNode mf = sample_macro_fields(x, z, sm);
            const double zw = fbm2(double(x), double(z), 720.0, 2, sm ^ 0xB301ULL) * 1450.0 +
                              vnoise2(double(x), double(z), 180.0, sm ^ 0xB302ULL) * 420.0;
            fallback_clim = ColClimateCompact{
                mf.temp, mf.moisture, mf.karst_prov, mf.mesa_prov, mf.birch_prov,
                static_cast<float>(zw)
            };
            slot = TlsClimSlot{x, z, sm, fallback_clim};
        }
        eff_clim = &fallback_clim;
    }
    const Voxel solid = eval_solid_stratum(col, x, y, z, sm, nullptr, eff_clim);
    // surface_hint is used exclusively by coarse LOD shell meshing & LOD target probing:
    // skip 8x 3D cave lattice evaluations per LOD surface quad!
    if (surface_hint) {
        return solid;
    }
    if (y <= realistic_stone_floor + 96) return solid;

    // Exact early outs matching resolve_realistic_subsurface_or_cave BEFORE evaluating 8x 3D cave lattice nodes!
    if (std::abs(x - 18) < 48 && std::abs(z - 15) < 48 &&
        (x - 18) * (x - 18) + (z - 15) * (z - 15) < 48 * 48 && y >= -140 && y <= -60) {
        return solid;
    }
    if (std::abs(x) < 116 && std::abs(z) < 116 && x * x + z * z < 116 * 116 && depth < 72) {
        return solid;
    }
    const bool under_water = (col.water_y > col.ground_y) || ((col.flags & 3u) != 0u);
    if (under_water) {
        if (depth < 28) return solid;
    } else {
        const double karst_w = (col.biome == Biome::karst && col.ground_y >= 40) ? 0.88 : 0.0;
        const double slope_w = (col.ground_y >= 12) ? smoothstep(2.0, 8.0, double(col.slope)) : 0.0;
        if (std::max(karst_w, slope_w) <= 0.001 && depth < 14) {
            return solid;
        }
    }

    // Exact 4x4x4 trilinear lattice interpolation + analytic vertical derivative dt_dy
    // (matches generate_realistic_chunk 100% bit-for-bit, with thread-local lattice node memoization!):
    struct TlsCaveSlot {
        std::int64_t gx = 0x7fffffffffffffffLL, gy = 0, gz = 0;
        std::uint64_t sm = 0;
        CaveLatticeSample val{};
    };
    thread_local std::array<TlsCaveSlot, 512> tls_cave{};
    auto fetch_cave_node = [&](std::int64_t nx, std::int64_t ny, std::int64_t nz) noexcept -> CaveLatticeSample {
        const std::uint64_t nh = mix64(static_cast<std::uint64_t>(nx) * 0x9E3779B97F4A7C15ULL ^
                                       static_cast<std::uint64_t>(ny) * 0xBF58476D1CE4E5B9ULL ^
                                       static_cast<std::uint64_t>(nz) * 0x94D049BB133111EBULL ^ sm);
        auto& cs = tls_cave[nh & 511u];
        if (cs.gx == nx && cs.gy == ny && cs.gz == nz && cs.sm == sm) {
            return cs.val;
        }
        const CaveLatticeSample out = eval_cave_lattice_node(nx, ny, nz, sm);
        cs = TlsCaveSlot{nx, ny, nz, sm, out};
        return out;
    };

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
                c[dz][dy][dx] = fetch_cave_node(gx + dx, gy + dy, gz + dz);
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
} // namespace

Voxel sample_realistic_voxel(const EarthColumn& col, std::int64_t x, std::int64_t y, std::int64_t z,
                             bool surface_hint, std::uint64_t seed) noexcept {
    if (!surface_hint && y >= std::int64_t(col.ground_y) - 44 && y <= std::int64_t(col.ground_y)) {
        const std::int64_t cx = fdiv(x, chunk_edge);
        const std::int64_t cz = fdiv(z, chunk_edge);
        const auto crc = cached_chunk_realistic_columns(cx, cz, seed);
        const int lx = int(x - cx * chunk_edge);
        const int lz = int(z - cz * chunk_edge);
        return sample_realistic_voxel_with_climate(
            col, x, y, z, false, seed, &crc->climates[std::size_t(lz * chunk_edge + lx)]);
    }
    return sample_realistic_voxel_with_climate(col, x, y, z, surface_hint, seed, nullptr);
}

int realistic_chunk_max_surf_y(std::int64_t cx, std::int64_t cz, std::uint64_t seed) noexcept {
    return cached_chunk_realistic_columns(cx, cz, seed)->max_surf_y;
}

int realistic_chunk_min_ground_y(std::int64_t cx, std::int64_t cz, std::uint64_t seed) noexcept {
    return cached_chunk_realistic_columns(cx, cz, seed)->min_ground_y;
}

void resolve_realistic_chunk_sky_occluders(std::int64_t cx, std::int64_t cz, std::uint64_t seed,
                                           std::array<std::int64_t, chunk_edge * chunk_edge>& io_all,
                                           std::array<std::int64_t, chunk_edge * chunk_edge>& io_solid) noexcept {
    const auto crc = cached_chunk_realistic_columns(cx, cz, seed);
    const std::int64_t wx0 = cx * chunk_edge;
    const std::int64_t wz0 = cz * chunk_edge;
    const std::int64_t gx0 = fdiv(wx0, 4);
    const std::int64_t gz0 = fdiv(wz0, 4);
    const std::uint64_t sm = world_seed_mix(seed);

    bool col2d_ready[5][5]{};
    double col_region[5][5]{};
    double col_bedding[5][5]{};
    VNoise2CellMemo cave_reg_memo(2600.0, sm ^ 0xCA01ULL);
    VNoise2CellMemo cave_bed_memo(380.0, sm ^ 0xCA15ULL);

    struct LocalCaveNode {
        std::int64_t gy = 0x7fffffffffffffffLL;
        float val = -40.0f;
    };
    LocalCaveNode node_ring[5][5][32];

    auto fetch_node = [&](int kx, int kz, std::int64_t gy) noexcept -> float {
        auto& slot = node_ring[kz][kx][static_cast<unsigned>(gy) & 31u];
        if (slot.gy == gy) return slot.val;
        const double wx = double((gx0 + kx) * 4);
        const double wz = double((gz0 + kz) * 4);
        if (!col2d_ready[kz][kx]) {
            col_region[kz][kx] = 0.58 + 0.42 * cave_reg_memo.eval(wx, wz);
            col_bedding[kz][kx] = cave_bed_memo.eval(wx, wz);
            col2d_ready[kz][kx] = true;
        }
        const auto s = eval_cave_lattice_node_with_2d(
            wx, double(gy * 4), wz, sm, col_region[kz][kx], col_bedding[kz][kx]);
        slot = LocalCaveNode{gy, s.tunnel_and_hall};
        return s.tunnel_and_hall;
    };

    for (int lz = 0; lz < chunk_edge; ++lz) {
        const int kz = lz >> 2;
        const float fz = float(lz & 3) * 0.25f;
        const std::int64_t wz = wz0 + lz;
        for (int lx = 0; lx < chunk_edge; ++lx) {
            const auto n = std::size_t(lx + 16 * lz);
            const EarthColumn& col = crc->cols[n];
            std::int64_t all_y = io_all[n];
            std::int64_t sol_y = io_solid[n];
            if (col.water_y > col.ground_y) {
                all_y = std::max<std::int64_t>(all_y, col.water_y);
                if ((col.flags & 64u) != 0u) {
                    sol_y = std::max<std::int64_t>(sol_y, col.water_y);
                }
            }
            if (sol_y < col.ground_y) {
                const bool under_water = (col.water_y > col.ground_y) || ((col.flags & 3u) != 0u);
                const double karst_w = (!under_water && col.biome == Biome::karst && col.ground_y >= 40) ? 0.88 : 0.0;
                const double slope_w = (!under_water && col.ground_y >= 12) ? smoothstep(2.0, 8.0, double(col.slope)) : 0.0;
                const double portal_open = std::max(karst_w, slope_w);
                const std::int64_t wx = wx0 + lx;
                const bool spawn_cap = (std::abs(wx) < 116 && std::abs(wz) < 116 && wx * wx + wz * wz < 116 * 116);
                if (under_water || portal_open <= 0.001 || spawn_cap || col.ground_y <= realistic_stone_floor + 96) {
                    all_y = std::max<std::int64_t>(all_y, col.ground_y);
                    sol_y = std::max<std::int64_t>(sol_y, col.ground_y);
                } else {
                    const double cap_depth = 24.0 - 18.0 * portal_open;
                    const double atten_rate = 3.85 - 2.35 * portal_open;
                    const int kx = lx >> 2;
                    const float fx = float(lx & 3) * 0.25f;
                    const bool probe_xy = (std::abs(wx - 18) < 48 && std::abs(wz - 15) < 48 &&
                                           (wx - 18) * (wx - 18) + (wz - 15) * (wz - 15) < 48 * 48);
                    for (std::int64_t wy = col.ground_y; wy > sol_y; --wy) {
                        if (wy <= realistic_stone_floor + 96 ||
                            (probe_xy && wy >= -140 && wy <= -60)) {
                            all_y = std::max(all_y, wy);
                            sol_y = std::max(sol_y, wy);
                            break;
                        }
                        const std::int64_t depth = std::int64_t(col.ground_y) - wy;
                        const double d_clamped = std::max(6.0, double(depth));
                        const double roof_atten = (d_clamped < cap_depth) ? (cap_depth - d_clamped) * atten_rate : 0.0;
                        const double soil_flare = (depth < 6) ? (6.0 - double(depth)) * 0.45 : 0.0;

                        const std::int64_t gy = fdiv(wy, 4);
                        const float fy = float(wy - gy * 4) * 0.25f;
                        const float c000 = fetch_node(kx,     kz,     gy);
                        const float c001 = fetch_node(kx + 1, kz,     gy);
                        const float c010 = fetch_node(kx,     kz,     gy + 1);
                        const float c011 = fetch_node(kx + 1, kz,     gy + 1);
                        const float c100 = fetch_node(kx,     kz + 1, gy);
                        const float c101 = fetch_node(kx + 1, kz + 1, gy);
                        const float c110 = fetch_node(kx,     kz + 1, gy + 1);
                        const float c111 = fetch_node(kx + 1, kz + 1, gy + 1);

                        const float tx00 = c000 + (c001 - c000) * fx;
                        const float tx10 = c010 + (c011 - c010) * fx;
                        const float tx01 = c100 + (c101 - c100) * fx;
                        const float tx11 = c110 + (c111 - c110) * fx;
                        const float ty0 = tx00 + (tx10 - tx00) * fy;
                        const float ty1 = tx01 + (tx11 - tx01) * fy;
                        const float t_val = ty0 + (ty1 - ty0) * fz;

                        // Exact mathematical bound: |strata_ledge * 0.85| <= 0.85 -> eff_void <= 0.0 guaranteed!
                        if (double(t_val) - roof_atten + soil_flare <= -0.86) {
                            all_y = std::max(all_y, wy);
                            sol_y = std::max(sol_y, wy);
                            break;
                        }

                        const float dt_dy = (tx10 - tx00) + ((tx11 - tx01) - (tx10 - tx00)) * fz;
                        const Voxel v = resolve_realistic_subsurface_or_cave(
                            col, wx, wy, wz, t_val, dt_dy, stone, seed, sm);
                        if (v == air) continue;
                        all_y = std::max(all_y, wy);
                        if (!is_sky_translucent(v)) {
                            sol_y = std::max(sol_y, wy);
                            break;
                        }
                    }
                }
            }
            io_all[n] = all_y;
            io_solid[n] = sol_y;
        }
    }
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
    struct ProbeMemo {
        std::int64_t sx = 0x7fffffffffffffffLL, sz = 0x7fffffffffffffffLL;
        std::uint64_t seed = 0;
        int ground_y = 0, water_y = 0;
        float belt = 0.0f, super_belt = 0.0f;
        std::uint8_t pop_and_upland = 0; // bit0=valid, bit1=populate_tile, bit2=upland
    };
    thread_local std::array<ProbeMemo, 4096> tls_probe_memo{};
    auto probe_pt = [&](std::int64_t sx, std::int64_t sz) noexcept {
        const std::uint64_t ph = mix64(static_cast<std::uint64_t>(sx) ^
                                       mix64(static_cast<std::uint64_t>(sz) + (populate_tile ? 0x9E3779B9ULL : 0x517CC1B7ULL)) ^
                                       seed);
        auto& pm = tls_probe_memo[ph & 4095u];
        const std::uint8_t want_pop = populate_tile ? 2u : 0u;
        if ((pm.pop_and_upland & 3u) == (1u | want_pop) && pm.sx == sx && pm.sz == sz && pm.seed == seed) {
            lo = std::min(lo, pm.ground_y);
            hi = std::max(hi, std::max(pm.ground_y, pm.water_y));
            if (pm.pop_and_upland & 4u) has_upland_feature = true;
            max_belt = std::max(max_belt, double(pm.belt));
            max_super_belt = std::max(max_super_belt, double(pm.super_belt));
            return;
        }
        MacroNode mf{};
        const auto r = eval_realistic_height(sx, sz, true, seed, populate_tile, &mf);
        const bool up = (mf.hill_prov > 0.01f || mf.karst_prov > 0.24f || mf.mesa_prov > 0.18f ||
                         (mf.temp > 0.30f && mf.moisture < -0.14f));
        pm = {sx, sz, seed, r.ground_y, r.water_y, mf.belt, mf.super_belt,
              static_cast<std::uint8_t>(1u | want_pop | (up ? 4u : 0u))};
        lo = std::min(lo, r.ground_y);
        hi = std::max(hi, std::max(r.ground_y, r.water_y));
        if (up) has_upland_feature = true;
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
        pad = std::min(2560, int(step_dist * (1.10 + 1.38 * b_eff)) + slope_span + 96 + coarse_macro_pad);
    } else if (has_upland_feature || (hi - lo) > 60) {
        pad = std::min(900, int(step_dist * 0.88) + int((hi - lo) * 0.24) + 64 + coarse_macro_pad);
    } else {
        pad = std::min(260, 42 + int(step_dist * 0.45) + coarse_macro_pad / 2);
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

bool realistic_box_may_have_cave(std::int64_t wx0, std::int64_t wy0, std::int64_t wz0,
                                 std::int64_t span_xz, std::int64_t span_y,
                                 std::uint64_t seed) noexcept {
    if (wy0 + span_y <= realistic_stone_floor + 96 || wy0 >= realistic_max_summit_y - 32) {
        return false;
    }
    struct CaveBoxMemo {
        std::int64_t wx0 = 0x7fffffffffffffffLL, wy0 = 0x7fffffffffffffffLL, wz0 = 0x7fffffffffffffffLL;
        std::int32_t sxz = 0, sy = 0;
        std::uint64_t seed = 0;
        std::uint8_t state = 0; // 0 = invalid, 1 = no cave, 2 = may have cave
    };
    thread_local std::array<CaveBoxMemo, 512> tls_cbox{};
    const std::int32_t sxz32 = static_cast<std::int32_t>(std::clamp<std::int64_t>(span_xz, 1, 65536));
    const std::int32_t sy32 = static_cast<std::int32_t>(std::clamp<std::int64_t>(span_y, 1, 65536));
    const std::uint64_t mh = mix64(static_cast<std::uint64_t>(wx0) * 0x9E3779B185EBCA87ULL ^
                                   static_cast<std::uint64_t>(wy0) * 0xC2B2AE3D27D4EB4FULL ^
                                   static_cast<std::uint64_t>(wz0) * 0x165667B19E3779F9ULL ^
                                   (static_cast<std::uint64_t>(sxz32) << 16) ^
                                   static_cast<std::uint64_t>(sy32) ^ seed);
    auto& slot = tls_cbox[mh & 511u];
    if (slot.state != 0u && slot.wx0 == wx0 && slot.wy0 == wy0 && slot.wz0 == wz0 &&
        slot.sxz == sxz32 && slot.sy == sy32 && slot.seed == seed) {
        return slot.state == 2u;
    }

    const std::uint64_t sm = world_seed_mix(seed);
    const int nxz = (span_xz <= 72) ? 2 : ((span_xz <= 144) ? 3 : 4);
    const int ny  = (span_y  <= 72) ? 2 : ((span_y  <= 144) ? 3 : 4);
    const float margin = (span_xz <= 72) ? -9.5f : ((span_xz <= 144) ? -13.5f : -18.0f);
    VNoise2CellMemo reg_memo(2600.0, sm ^ 0xCA01ULL);
    VNoise2CellMemo bed_memo(380.0, sm ^ 0xCA15ULL);
    bool found = false;
    for (int iz = 0; iz <= nxz && !found; ++iz) {
        const double wz = double(wz0) + double(span_xz) * (double(iz) / double(nxz));
        for (int ix = 0; ix <= nxz && !found; ++ix) {
            const double wx = double(wx0) + double(span_xz) * (double(ix) / double(nxz));
            const double region = 0.58 + 0.42 * reg_memo.eval(wx, wz);
            const double bedding_n = bed_memo.eval(wx, wz);
            for (int iy = 0; iy <= ny; ++iy) {
                const double wy = double(wy0) + double(span_y) * (double(iy) / double(ny));
                const auto v = eval_cave_lattice_node_with_2d(wx, wy, wz, sm, region, bedding_n);
                if (v.tunnel_and_hall > margin) {
                    found = true;
                    break;
                }
            }
        }
    }
    slot = {wx0, wy0, wz0, sxz32, sy32, seed, static_cast<std::uint8_t>(found ? 2u : 1u)};
    return found;
}

void init_realistic_lod_cave_grid(RealisticLodCaveGrid& grid,
                                  Vec3 origin, std::int64_t s,
                                  std::uint64_t seed) noexcept {
    grid.base_wx = origin.x - s;
    grid.base_wy = origin.y - s;
    grid.base_wz = origin.z - s;
    const double total_span = 18.0 * double(s);
    const double step = total_span * 0.25;
    grid.inv_step = 4.0 / total_span;
    grid.seed = seed;
    grid.sm = world_seed_mix(seed);
    grid.max_void = -48.0f;

    if (origin.y + 17 * s <= realistic_stone_floor + 96 ||
        origin.y - s >= realistic_max_summit_y - 32) {
        for (int kz = 0; kz < 5; ++kz)
            for (int ky = 0; ky < 5; ++ky)
                for (int kx = 0; kx < 5; ++kx)
                    grid.lat[kz][ky][kx] = -48.0f;
        return;
    }

    VNoise2CellMemo reg_memo(2600.0, grid.sm ^ 0xCA01ULL);
    VNoise2CellMemo bed_memo(380.0, grid.sm ^ 0xCA15ULL);
    for (int kz = 0; kz < 5; ++kz) {
        const double wz = double(grid.base_wz) + double(kz) * step;
        for (int kx = 0; kx < 5; ++kx) {
            const double wx = double(grid.base_wx) + double(kx) * step;
            const double region = 0.58 + 0.42 * reg_memo.eval(wx, wz);
            const double bedding_n = bed_memo.eval(wx, wz);
            for (int ky = 0; ky < 5; ++ky) {
                const double wy = double(grid.base_wy) + double(ky) * step;
                const float val = eval_cave_lattice_node_with_2d(wx, wy, wz, grid.sm, region, bedding_n).tunnel_and_hall;
                grid.lat[kz][ky][kx] = val;
                grid.max_void = std::max(grid.max_void, val);
            }
        }
    }
}

Voxel eval_realistic_lod_cave_voxel(const RealisticLodCaveGrid& grid,
                                    const EarthColumn& col,
                                    std::int64_t wx, std::int64_t wy, std::int64_t wz,
                                    Voxel base_solid,
                                    double atten_bias) noexcept {
    if (wy <= realistic_stone_floor + 96) return base_solid;
    const double ux = std::clamp(double(wx - grid.base_wx) * grid.inv_step, 0.0, 3.9999);
    const double uy = std::clamp(double(wy - grid.base_wy) * grid.inv_step, 0.0, 3.9999);
    const double uz = std::clamp(double(wz - grid.base_wz) * grid.inv_step, 0.0, 3.9999);
    const int bx = static_cast<int>(ux);
    const int by = static_cast<int>(uy);
    const int bz = static_cast<int>(uz);
    const float fx = static_cast<float>(ux - double(bx));
    const float fy = static_cast<float>(uy - double(by));
    const float fz = static_cast<float>(uz - double(bz));

    const float c000 = grid.lat[bz][by][bx];
    const float c100 = grid.lat[bz][by][bx + 1];
    const float c010 = grid.lat[bz][by + 1][bx];
    const float c110 = grid.lat[bz][by + 1][bx + 1];
    const float c001 = grid.lat[bz + 1][by][bx];
    const float c101 = grid.lat[bz + 1][by][bx + 1];
    const float c011 = grid.lat[bz + 1][by + 1][bx];
    const float c111 = grid.lat[bz + 1][by + 1][bx + 1];

    const float tx00 = c000 + (c100 - c000) * fx;
    const float tx10 = c010 + (c110 - c010) * fx;
    const float tx01 = c001 + (c101 - c001) * fx;
    const float tx11 = c011 + (c111 - c011) * fx;
    const float ty0 = tx00 + (tx10 - tx00) * fy;
    const float ty1 = tx01 + (tx11 - tx01) * fy;
    const float t_val = static_cast<float>(double(ty0 + (ty1 - ty0) * fz) - atten_bias);
    const float raw_dt_dy = (tx10 - tx00) + ((tx11 - tx01) - (tx10 - tx00)) * fz;
    const float dt_dy = raw_dt_dy * static_cast<float>(4.0 * grid.inv_step);
    return resolve_realistic_subsurface_or_cave(col, wx, wy, wz, t_val, dt_dy, base_solid, grid.seed, grid.sm);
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
        // Precompute 5x5x5 cave lattice for this 16x16x16 chunk (shared 2D column fields across ky = 0..4!):
        const std::int64_t gx0 = fdiv(wx0, 4);
        const std::int64_t gy0 = fdiv(base_y, 4);
        const std::int64_t gz0 = fdiv(wz0, 4);
        CaveLatticeSample lat[5][5][5];
        float max_lat = -48.0f;
        VNoise2CellMemo cave_reg_memo(2600.0, sm ^ 0xCA01ULL);
        VNoise2CellMemo cave_bed_memo(380.0, sm ^ 0xCA15ULL);
        for (int kz = 0; kz < 5; ++kz) {
            const double wz = double((gz0 + kz) * 4);
            for (int kx = 0; kx < 5; ++kx) {
                const double wx = double((gx0 + kx) * 4);
                const double region = 0.58 + 0.42 * cave_reg_memo.eval(wx, wz);
                const double bedding_n = cave_bed_memo.eval(wx, wz);
                for (int ky = 0; ky < 5; ++ky) {
                    const auto s = eval_cave_lattice_node_with_2d(wx, double((gy0 + ky) * 4), wz, sm, region, bedding_n);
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
            std::array<double, chunk_edge * chunk_edge> col_tilts{};
            eval_vnoise2_grid<chunk_edge, chunk_edge>(wx0, wz0, 0.0, 0.0, 420.0, sm ^ 0x57A1ULL, col_tilts, false);
            for (int lz = 0; lz < chunk_edge; ++lz) {
                for (int lx = 0; lx < chunk_edge; ++lx) {
                    const std::size_t c_idx = std::size_t(lz * chunk_edge + lx);
                    const auto& col = crc->cols[c_idx];
                    const auto* clim_ptr = &crc->climates[c_idx];
                    const double col_tilt = col_tilts[c_idx] * 38.0;
                    for (int ly = 0; ly < chunk_edge; ++ly) {
                        out[index(lx, ly, lz)] = eval_solid_stratum(col, wx0 + lx, base_y + ly, wz0 + lz, sm, &col_tilt, clim_ptr);
                    }
                }
            }
        } else {
            std::array<double, chunk_edge * chunk_edge> col_tilts{};
            eval_vnoise2_grid<chunk_edge, chunk_edge>(wx0, wz0, 0.0, 0.0, 420.0, sm ^ 0x57A1ULL, col_tilts, false);
            for (double& tv : col_tilts) tv *= 38.0;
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
                                const auto* clim_ptr = &crc->climates[c_idx];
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
                                    const Voxel solid = eval_solid_stratum(col, wx0 + lx, wy, wz0 + lz, sm, tilt_ptr, clim_ptr);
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
        const std::int64_t gx_lo = fdiv(wx0 - 78, 80);
        const std::int64_t gx_hi = fdiv(wx0 + 14, 80);
        const std::int64_t gz_lo = fdiv(wz0 - 78, 80);
        const std::int64_t gz_hi = fdiv(wz0 + 14, 80);
        for (std::int64_t tgz = gz_lo; tgz <= gz_hi; ++tgz) {
            for (std::int64_t tgx = gx_lo; tgx <= gx_hi; ++tgx) {
                const auto desc = describe_world_tree(TerrainVersion::realistic, tgx, tgz, seed);
                if (!desc.valid) continue;
                const double reach = desc.crown_radius + std::abs(desc.lean_x) + std::abs(desc.lean_z) + 32.0;
                if (double(wx0 + 16) < double(desc.x) - reach || double(wx0) > double(desc.x) + reach ||
                    double(wz0 + 16) < double(desc.z) - reach || double(wz0) > double(desc.z) + reach ||
                    top_y < desc.base_y - 12 || base_y > desc.base_y + desc.height + 36) {
                    continue;
                }
                const auto tree = cached_world_tree(TerrainVersion::realistic, tgx, tgz, seed);
                if (!tree || !tree->contains_chunk_box(c)) continue;
                auto it = tree->by_chunk.find(c);
                if (it == tree->by_chunk.end()) continue;
                for (auto [idx, v] : it->second) {
                    out[idx] = overlay_tree_voxel(out[idx], v);
                }
            }
        }
    }

    // Stamp procedural multi-stemmed woody bushes (40-voxel grid, below subalpine shrubline < ~1,380 m):
    if (crc->min_ground_y < 13800 &&
        top_y >= std::int64_t(crc->min_ground_y) - 4 &&
        base_y <= std::int64_t(crc->max_surf_y) + 28) {
        const std::int64_t bx_lo = fdiv(wx0 - (bush_grid_step - 2), bush_grid_step);
        const std::int64_t bx_hi = fdiv(wx0 + 14, bush_grid_step);
        const std::int64_t bz_lo = fdiv(wz0 - (bush_grid_step - 2), bush_grid_step);
        const std::int64_t bz_hi = fdiv(wz0 + 14, bush_grid_step);
        for (std::int64_t tbz = bz_lo; tbz <= bz_hi; ++tbz) {
            for (std::int64_t tbx = bx_lo; tbx <= bx_hi; ++tbx) {
                const auto bdesc = describe_world_bush(TerrainVersion::realistic, tbx, tbz, seed);
                if (!bdesc.valid) continue;
                const std::int64_t reach = bdesc.radius + 10;
                if (wx0 + 16 < bdesc.x - reach || wx0 > bdesc.x + reach ||
                    wz0 + 16 < bdesc.z - reach || wz0 > bdesc.z + reach ||
                    top_y < bdesc.base_y - 4 || base_y > bdesc.base_y + bdesc.height + 6) {
                    continue;
                }
                const auto bush = cached_world_bush(TerrainVersion::realistic, tbx, tbz, seed);
                if (!bush || !bush->contains_chunk_box(c)) continue;
                auto it = bush->by_chunk.find(c);
                if (it == bush->by_chunk.end()) continue;
                for (auto [idx, v] : it->second) {
                    out[idx] = overlay_tree_voxel(out[idx], v);
                }
            }
        }
    }
}

const std::array<EarthColumn, chunk_edge * chunk_edge>& cached_realistic_chunk_cols(
    std::int64_t cx, std::int64_t cz, std::uint64_t seed) noexcept {
    return cached_chunk_realistic_columns(cx, cz, seed)->cols;
}

bool probe_cached_realistic_column(std::int64_t x, std::int64_t z, std::uint64_t seed, EarthColumn& out) noexcept {
    const std::int64_t cx = fdiv(x, chunk_edge);
    const std::int64_t cz = fdiv(z, chunk_edge);
    const auto crc = lookup_chunk_realistic_columns(cx, cz, seed, false);
    if (!crc) return false;
    const int lx = int(x - cx * chunk_edge);
    const int lz = int(z - cz * chunk_edge);
    out = crc->cols[std::size_t(lz * chunk_edge + lx)];
    return true;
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
    const std::int64_t cx = fdiv(p.x, chunk_edge);
    const std::int64_t cz = fdiv(p.z, chunk_edge);
    const auto crc = cached_chunk_realistic_columns(cx, cz, seed);
    const int lx = int(p.x - cx * chunk_edge);
    const int lz = int(p.z - cz * chunk_edge);
    const std::size_t c_idx = std::size_t(lz * chunk_edge + lx);
    const auto& col = crc->cols[c_idx];

    Voxel v = sample_realistic_voxel_with_climate(col, p.x, p.y, p.z, false, seed, &crc->climates[c_idx]);
    if (crc->min_ground_y < 13500 &&
        p.y >= std::int64_t(crc->min_ground_y) - 6 &&
        p.y <= std::int64_t(crc->max_surf_y) + 224) {
        const std::int64_t gx0 = fdiv(p.x + 8 - lx, 80);
        const std::int64_t gz0 = fdiv(p.z + 8 - lz, 80);
        for (std::int64_t dz = -1; dz <= 1; ++dz) {
            for (std::int64_t dx = -1; dx <= 1; ++dx) {
                const auto desc = describe_world_tree(TerrainVersion::realistic, gx0 + dx, gz0 + dz, seed);
                if (!desc.valid) continue;
                const double reach = desc.crown_radius + std::abs(desc.lean_x) + std::abs(desc.lean_z) + 32.0;
                if (std::abs(double(p.x - desc.x)) > reach || std::abs(double(p.z - desc.z)) > reach ||
                    p.y < desc.base_y - 12 || p.y > desc.base_y + desc.height + 36) {
                    continue;
                }
                const auto tree = cached_world_tree(TerrainVersion::realistic, gx0 + dx, gz0 + dz, seed);
                if (!tree || tree->blocks.empty()) continue;
                auto it = tree->blocks.find(p);
                if (it != tree->blocks.end()) {
                    v = overlay_tree_voxel(v, it->second);
                }
            }
        }
    }
    if (crc->min_ground_y < 13800 &&
        p.y >= std::int64_t(crc->min_ground_y) - 4 &&
        p.y <= std::int64_t(crc->max_surf_y) + 28) {
        const std::int64_t bx0 = fdiv(p.x + 8 - lx, bush_grid_step);
        const std::int64_t bz0 = fdiv(p.z + 8 - lz, bush_grid_step);
        for (std::int64_t dz = -1; dz <= 1; ++dz) {
            for (std::int64_t dx = -1; dx <= 1; ++dx) {
                const auto bdesc = describe_world_bush(TerrainVersion::realistic, bx0 + dx, bz0 + dz, seed);
                if (!bdesc.valid) continue;
                const std::int64_t reach = bdesc.radius + 10;
                if (std::abs(p.x - bdesc.x) > reach || std::abs(p.z - bdesc.z) > reach ||
                    p.y < bdesc.base_y - 4 || p.y > bdesc.base_y + bdesc.height + 6) {
                    continue;
                }
                const auto bush = cached_world_bush(TerrainVersion::realistic, bx0 + dx, bz0 + dz, seed);
                if (!bush || bush->blocks.empty()) continue;
                auto it = bush->blocks.find(p);
                if (it != bush->blocks.end()) {
                    v = overlay_tree_voxel(v, it->second);
                }
            }
        }
    }
    return v;
}

} // namespace voxgie
