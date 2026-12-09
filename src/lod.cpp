#include "voxgie/lod.hpp"
#include "voxgie/generators.hpp"
#include "voxgie/settings.hpp"
#include <algorithm>
#include <cmath>
#include <type_traits>

namespace voxgie {
namespace {

std::int64_t floor_div_i64(std::int64_t n, std::int64_t d) noexcept {
    const auto q = n / d, r = n % d;
    return q - (r < 0 ? 1 : 0);
}

std::int64_t align_down_i64(std::int64_t n, std::int64_t step) noexcept {
    return floor_div_i64(n, step) * step;
}

std::int64_t align_up_i64(std::int64_t n, std::int64_t step) noexcept {
    return floor_div_i64(n + step - 1, step) * step;
}

std::uint64_t mix64(std::uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

LodBox clip_world_box(LodBox b) noexcept {
    constexpr std::int64_t half = world_chunks / 2;
    b.x0 = std::clamp(b.x0, -half, half);
    b.x1 = std::clamp(b.x1, -half, half);
    b.z0 = std::clamp(b.z0, -half, half);
    b.z1 = std::clamp(b.z1, -half, half);
    b.y0 = std::clamp(b.y0, -vertical_chunk_limit, vertical_chunk_limit);
    b.y1 = std::clamp(b.y1, -vertical_chunk_limit, vertical_chunk_limit);
    return b;
}

constexpr int pidx(int gx, int gy, int gz) noexcept {
    return (gx + 1) + 18 * ((gz + 1) + 18 * (gy + 1));
}

constexpr int cidx(int gx, int gz) noexcept {
    return (gx + 1) + 18 * (gz + 1);
}

bool is_wood_or_bark(Voxel v) noexcept {
    return is_wood_or_bark_material(v);
}

struct LodColumnSample {
    std::int64_t top_world = 0;
    std::int64_t water_top_world = -32768;
    int raw_h = 0;
    int water_y = -32768;
    EarthColumn earth{};
};

LodColumnSample sample_lod_column_full(TerrainVersion version, int level,
                                       std::int64_t wx0, std::int64_t wz0,
                                       std::uint64_t world_seed = 0) noexcept {
    LodColumnSample out{};
    if (version == TerrainVersion::flat) {
        out.raw_h = flat_ground_y;
        out.earth.ground_y = flat_ground_y;
        out.top_world = (level <= 0) ? 1 : 0;
        return out;
    }
    if (version != TerrainVersion::biomes && version != TerrainVersion::realistic) {
        if (level <= 0) {
            const auto cx = std::clamp(wx0, -coordinate_limit, coordinate_limit - 1);
            const auto cz = std::clamp(wz0, -coordinate_limit, coordinate_limit - 1);
            out.raw_h = terrain_ground_height(version, cx, cz, world_seed);
            out.top_world = std::int64_t(out.raw_h) + 1;
            out.earth.ground_y = out.raw_h;
            return out;
        }
        const std::int64_t s = std::int64_t{1} << level;
        int h_world = 0;
        if (s < 16) {
            const auto cx = std::clamp(wx0 + s / 2, -coordinate_limit, coordinate_limit - 1);
            const auto cz = std::clamp(wz0 + s / 2, -coordinate_limit, coordinate_limit - 1);
            h_world = terrain_ground_height(version, cx, cz, world_seed);
        } else {
            const std::int64_t q1 = s / 4, q3 = (3 * s) / 4;
            const auto sx0 = std::clamp(wx0 + q1, -coordinate_limit, coordinate_limit - 1);
            const auto sx1 = std::clamp(wx0 + q3, -coordinate_limit, coordinate_limit - 1);
            const auto sz0 = std::clamp(wz0 + q1, -coordinate_limit, coordinate_limit - 1);
            const auto sz1 = std::clamp(wz0 + q3, -coordinate_limit, coordinate_limit - 1);
            const int sum = terrain_ground_height(version, sx0, sz0, world_seed) +
                            terrain_ground_height(version, sx1, sz0, world_seed) +
                            terrain_ground_height(version, sx0, sz1, world_seed) +
                            terrain_ground_height(version, sx1, sz1, world_seed);
            h_world = (sum >= 0) ? (sum + 2) / 4 : (sum - 2) / 4;
        }
        out.raw_h = h_world;
        out.earth.ground_y = h_world;
        out.top_world = floor_div_i64(std::int64_t(h_world) + 1 + s / 2, s) * s;
        return out;
    }

    if (level <= 0) {
        const auto cx = std::clamp(wx0, -coordinate_limit, coordinate_limit - 1);
        const auto cz = std::clamp(wz0, -coordinate_limit, coordinate_limit - 1);
        out.earth = sample_earth_column_fast(version, cx, cz, world_seed);
        out.raw_h = out.earth.ground_y;
        out.top_world = std::int64_t(out.raw_h) + 1;
        if (out.earth.water_y > out.raw_h) {
            out.water_y = out.earth.water_y;
            out.water_top_world = std::int64_t(out.water_y) + 1;
        }
        return out;
    }

    const std::int64_t s = std::int64_t{1} << level;
    if (version == TerrainVersion::realistic) {
        out.earth = sample_realistic_lod_cell(wx0, wz0, s, world_seed);
        out.raw_h = out.earth.ground_y;
        out.top_world = floor_div_i64(std::int64_t(out.raw_h) + 1 + s / 2, s) * s;
        if (out.earth.water_y > out.raw_h) {
            out.water_y = out.earth.water_y;
            out.water_top_world = std::int64_t(out.water_y) + 1;
            const std::int64_t water_cell_floor = floor_div_i64(std::int64_t(out.water_y), s) * s;
            out.top_world = std::min(out.top_world, water_cell_floor);
        }
        return out;
    }

    if (s < 8) {
        const auto cx = std::clamp(wx0 + s / 2, -coordinate_limit, coordinate_limit - 1);
        const auto cz = std::clamp(wz0 + s / 2, -coordinate_limit, coordinate_limit - 1);
        out.earth = sample_earth_column_fast(version, cx, cz, world_seed);
        out.raw_h = out.earth.ground_y;
        out.top_world = floor_div_i64(std::int64_t(out.raw_h) + 1 + s / 2, s) * s;
        if (out.earth.water_y > out.raw_h) {
            out.water_y = out.earth.water_y;
            out.water_top_world = std::int64_t(out.water_y) + 1;
            const std::int64_t water_cell_floor = floor_div_i64(std::int64_t(out.water_y), s) * s;
            out.top_world = std::min(out.top_world, water_cell_floor);
        }
        return out;
    }

    const std::int64_t q1 = s / 4, q2 = s / 2, q3 = (3 * s) / 4;
    const auto cx = std::clamp(wx0 + q2, -coordinate_limit, coordinate_limit - 1);
    const auto cz = std::clamp(wz0 + q2, -coordinate_limit, coordinate_limit - 1);
    const auto sx0 = std::clamp(wx0 + q1, -coordinate_limit, coordinate_limit - 1);
    const auto sx1 = std::clamp(wx0 + q3, -coordinate_limit, coordinate_limit - 1);
    const auto sz0 = std::clamp(wz0 + q1, -coordinate_limit, coordinate_limit - 1);
    const auto sz1 = std::clamp(wz0 + q3, -coordinate_limit, coordinate_limit - 1);
    const std::array<EarthColumn, 5> cols = {
        sample_earth_column_fast(version, cx, cz, world_seed),
        sample_earth_column_fast(version, sx0, sz0, world_seed),
        sample_earth_column_fast(version, sx1, sz0, world_seed),
        sample_earth_column_fast(version, sx0, sz1, world_seed),
        sample_earth_column_fast(version, sx1, sz1, world_seed)
    };
    std::int64_t h_sum = 0;
    int h_max = -2000000, h_min = 2000000;
    int wet_count = 0, frozen_wet_count = 0, best_wet_idx = -1, max_water_y = -2000000;
    for (int i = 0; i < 5; ++i) {
        const int gh = cols[i].ground_y;
        h_sum += gh;
        h_max = std::max(h_max, gh);
        h_min = std::min(h_min, gh);
        if (cols[i].water_y > gh) {
            ++wet_count;
            if ((cols[i].flags & 64u) != 0u) ++frozen_wet_count;
            max_water_y = std::max(max_water_y, cols[i].water_y);
            if (best_wet_idx < 0 || gh < cols[best_wet_idx].ground_y) best_wet_idx = i;
        }
    }
    const double h_avg = double(h_sum) * 0.2;
    const bool is_wet = (wet_count >= 3) || (wet_count >= 2 && cols[0].water_y > cols[0].ground_y);
    if (is_wet && best_wet_idx >= 0) {
        out.earth = cols[best_wet_idx];
        if (frozen_wet_count * 2 >= wet_count) out.earth.flags |= 64u;
        else out.earth.flags = static_cast<std::uint8_t>(out.earth.flags & ~64u);
        out.water_y = max_water_y;
        out.raw_h = std::min(int(std::floor(h_avg)), out.water_y - 2);
        out.water_top_world = std::int64_t(out.water_y) + 1;
        const std::int64_t water_cell_floor = floor_div_i64(std::int64_t(out.water_y), s) * s;
        out.top_world = std::min(
            floor_div_i64(std::int64_t(out.raw_h) + 1 + s / 2, s) * s,
            water_cell_floor);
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
    for (int i = 0; i < 5; ++i) {
        if (cols[i].water_y > cols[i].ground_y) continue;
        const int diff = std::abs(cols[i].ground_y - h_rep);
        if (diff < best_diff) { best_diff = diff; best_idx = i; }
    }
    out.earth = cols[best_idx];
    out.raw_h = h_rep;
    out.top_world = floor_div_i64(std::int64_t(h_rep) + 1 + s / 2, s) * s;
    return out;
}

struct CachedLodColumnGrid {
    std::array<LodColumnSample, 18 * 18> col_grid{};
    std::array<bool, 18 * 18> col_valid{};
    bool all_valid = true;
    std::int64_t min_top_world = 0x7fffffffffffffffLL;
    std::int64_t max_surf_world = -0x7fffffffffffffffLL;
    int max_tree_top_wy = -1000;
    std::vector<std::tuple<std::int64_t, std::int64_t, DistantTreeSummary>> nearby_trees;
};

std::shared_ptr<const CachedLodColumnGrid> lookup_cached_lod_column_grid(
    TerrainVersion version, int level, std::int64_t lx, std::int64_t lz,
    std::uint64_t world_seed, bool populate_on_miss);

// Deterministic top world Y (exclusive, i.e. air begins at top_world) for a column
// at LOD level >= 0 (level 0 = native 1x1 voxel, level >= 1 = 2^level x 2^level cell).
std::int64_t sample_lod_column_top(TerrainVersion version, int level,
                                   std::int64_t wx0, std::int64_t wz0,
                                   std::uint64_t world_seed = 0,
                                   int* raw_h_out = nullptr) noexcept {
    if (level >= 1 && version != TerrainVersion::islands &&
        wx0 >= -coordinate_limit && wx0 < coordinate_limit &&
        wz0 >= -coordinate_limit && wz0 < coordinate_limit) {
        const std::int64_t s = std::int64_t{1} << level;
        if ((wx0 & (s - 1)) == 0 && (wz0 & (s - 1)) == 0) {
            const std::int64_t cell_x = wx0 >> level;
            const std::int64_t cell_z = wz0 >> level;
            const std::int64_t lx = floor_div_i64(cell_x, 16);
            const std::int64_t lz = floor_div_i64(cell_z, 16);
            if (const auto grid = lookup_cached_lod_column_grid(version, level, lx, lz, world_seed, false)) {
                const int gx = int(cell_x - lx * 16);
                const int gz = int(cell_z - lz * 16);
                if (grid->col_valid[cidx(gx, gz)]) {
                    const auto& cs = grid->col_grid[cidx(gx, gz)];
                    if (raw_h_out) *raw_h_out = cs.raw_h;
                    return cs.top_world;
                }
            }
        }
    }
    if (version == TerrainVersion::realistic && !raw_h_out) {
        if (level <= 0) {
            const auto cx = std::clamp(wx0, -coordinate_limit, coordinate_limit - 1);
            const auto cz = std::clamp(wz0, -coordinate_limit, coordinate_limit - 1);
            int gy = 0, wy = 0;
            EarthColumn ec{};
            if (probe_cached_realistic_column(cx, cz, world_seed, ec)) {
                return std::int64_t(ec.ground_y) + 1;
            }
            sample_realistic_lod_heights(cx, cz, 1, world_seed, gy, wy);
            return std::int64_t(gy) + 1;
        }
        const std::int64_t s = std::int64_t{1} << level;
        int gy = 0, wy = 0;
        sample_realistic_lod_heights(wx0, wz0, s, world_seed, gy, wy);
        std::int64_t top_w = floor_div_i64(std::int64_t(gy) + 1 + s / 2, s) * s;
        if (wy > gy) {
            const std::int64_t water_top = floor_div_i64(std::int64_t(wy) + 1 + (s - 1) / 2, s) * s;
            top_w = std::min(top_w, water_top - s);
        }
        return top_w;
    }
    const auto s = sample_lod_column_full(version, level, wx0, wz0, world_seed);
    if (raw_h_out) *raw_h_out = s.raw_h;
    return s.top_world;
}

std::shared_ptr<const CachedLodColumnGrid> lookup_cached_lod_column_grid(
    TerrainVersion version, int level, std::int64_t lx, std::int64_t lz,
    std::uint64_t world_seed, bool populate_on_miss) {
    struct Entry {
        std::int64_t lx = 0x7fffffffffffffffLL;
        std::int64_t lz = 0x7fffffffffffffffLL;
        int key_ver_lvl = -1;
        std::uint64_t seed = 0;
        std::shared_ptr<const CachedLodColumnGrid> val;
    };
    const int key_vl = (static_cast<int>(version) << 8) | level;

    thread_local std::array<Entry, 16> tls_entries{};
    thread_local unsigned tls_hand = 0;
    for (const auto& e : tls_entries) {
        if (e.val && e.key_ver_lvl == key_vl && e.lx == lx && e.lz == lz && e.seed == world_seed) {
            return e.val;
        }
    }

    struct Shard {
        std::mutex m;
        std::array<Entry, 256> slots{};
        std::array<std::uint8_t, 64> hands{};
    };
    static std::array<Shard, 64> shards;
    const std::uint64_t h = mix64(static_cast<std::uint64_t>(lx) ^
                                  mix64(static_cast<std::uint64_t>(lz) + static_cast<std::uint64_t>(key_vl) * 0x9E3779B1u) ^
                                  world_seed);
    auto& shard = shards[h & 63u];
    const std::size_t set_idx = static_cast<std::size_t>((h >> 6) & 63u);
    const std::size_t base = set_idx * 4u;
    {
        std::lock_guard lock(shard.m);
        for (std::size_t w = 0; w < 4u; ++w) {
            const auto& s = shard.slots[base + w];
            if (s.val && s.key_ver_lvl == key_vl && s.lx == lx && s.lz == lz && s.seed == world_seed) {
                tls_entries[tls_hand++ & 15u] = s;
                return s.val;
            }
        }
    }
    if (!populate_on_miss) return nullptr;

    const std::int64_t s = std::int64_t{1} << level;
    const std::int64_t origin_x = lx * 16 * s;
    const std::int64_t origin_z = lz * 16 * s;
    const bool earth_like = (version == TerrainVersion::biomes || version == TerrainVersion::realistic);

    auto built = std::make_shared<CachedLodColumnGrid>();
    for (int gz = -1; gz <= 16; ++gz) {
        for (int gx = -1; gx <= 16; ++gx) {
            const std::int64_t wx0 = origin_x + std::int64_t(gx) * s;
            const std::int64_t wz0 = origin_z + std::int64_t(gz) * s;
            if (wx0 < -coordinate_limit || wx0 >= coordinate_limit ||
                wz0 < -coordinate_limit || wz0 >= coordinate_limit) {
                built->all_valid = false;
                continue;
            }
            const auto samp = sample_lod_column_full(version, level, wx0, wz0, world_seed);
            built->col_grid[cidx(gx, gz)] = samp;
            built->col_valid[cidx(gx, gz)] = true;
            built->min_top_world = std::min(built->min_top_world, samp.top_world);
            built->max_surf_world = std::max(built->max_surf_world,
                                             std::max(samp.top_world, samp.water_top_world));
        }
    }

    if (earth_like) {
        for (int gz = -1; gz <= 16; ++gz) {
            const int gz0 = std::max(-1, gz - 1), gz1 = std::min(16, gz + 1);
            for (int gx = -1; gx <= 16; ++gx) {
                if (!built->col_valid[cidx(gx, gz)]) continue;
                const int gx0 = std::max(-1, gx - 1), gx1 = std::min(16, gx + 1);
                if (!built->col_valid[cidx(gx0, gz)] || !built->col_valid[cidx(gx1, gz)] ||
                    !built->col_valid[cidx(gx, gz0)] || !built->col_valid[cidx(gx, gz1)]) continue;
                const double dx_span = double(std::max(1, gx1 - gx0) * s);
                const double dz_span = double(std::max(1, gz1 - gz0) * s);
                const double dhx = double(built->col_grid[cidx(gx1, gz)].raw_h - built->col_grid[cidx(gx0, gz)].raw_h) / dx_span;
                const double dhz = double(built->col_grid[cidx(gx, gz1)].raw_h - built->col_grid[cidx(gx, gz0)].raw_h) / dz_span;
                const double grad = std::hypot(dhx, dhz);
                auto& ec = built->col_grid[cidx(gx, gz)].earth;
                ec.slope = std::max(ec.slope, static_cast<std::uint8_t>(std::clamp(std::lround(grad * 4.0), 0L, 255L)));
                if (grad >= 1.25) ec.flags |= 8u;
            }
        }
    }

    // Pre-collect nearby tree summaries once per (level, lx, lz) column so all Y slices
    // and border-mask updates share them with zero redundant tree lookups!
    if (version != TerrainVersion::legacy && version != TerrainVersion::flat &&
        version != TerrainVersion::islands && level <= 5 &&
        (version != TerrainVersion::realistic || built->min_top_world < 14000)) {
        const std::int64_t tree_reach = earth_like ? 68 : 48;
        const std::int64_t tx0 = floor_div_i64(origin_x - s - tree_reach, 80);
        const std::int64_t tx1 = floor_div_i64(origin_x + 17 * s + tree_reach, 80);
        const std::int64_t tz0 = floor_div_i64(origin_z - s - tree_reach, 80);
        const std::int64_t tz1 = floor_div_i64(origin_z + 17 * s + tree_reach, 80);
        built->nearby_trees.reserve(std::size_t((tx1 - tx0 + 1) * (tz1 - tz0 + 1)));
        for (std::int64_t tz = tz0; tz <= tz1; ++tz) {
            for (std::int64_t tx = tx0; tx <= tx1; ++tx) {
                const auto t = describe_world_tree(version, tx, tz, world_seed);
                if (!t.valid) continue;
                const double r = t.crown_radius + std::max(std::abs(t.lean_x), std::abs(t.lean_z)) + double(s) + 14.0;
                if (double(t.x) + r < double(origin_x - s) || double(t.x) - r > double(origin_x + 17 * s) ||
                    double(t.z) + r < double(origin_z - s) || double(t.z) - r > double(origin_z + 17 * s)) {
                    continue;
                }
                built->max_tree_top_wy = std::max(built->max_tree_top_wy, int(t.base_y) + t.height + 26);
                built->nearby_trees.emplace_back(tx, tz, t);
            }
        }
    }

    const Entry entry{lx, lz, key_vl, world_seed, built};
    {
        std::lock_guard lock(shard.m);
        const std::size_t way = shard.hands[set_idx]++ & 3u;
        shard.slots[base + way] = entry;
    }
    tls_entries[tls_hand++ & 15u] = entry;
    return built;
}

std::shared_ptr<const CachedLodColumnGrid> get_cached_lod_column_grid(
    TerrainVersion version, int level, std::int64_t lx, std::int64_t lz, std::uint64_t world_seed) {
    return lookup_cached_lod_column_grid(version, level, lx, lz, world_seed, true);
}

} // namespace

LodLayout LodLayout::compute(Vec3 centre_chunk, int native_radius, int total_radius) noexcept {
    LodLayout out{};
    out.centre = centre_chunk;
    out.native_radius = std::clamp(native_radius, 3, max_effective_distance);
    out.total_radius = std::max(out.native_radius, std::min(total_radius, 4096));

    if (out.total_radius <= out.native_radius) {
        out.enabled = false;
        out.max_level = 0;
        out.boxes[0] = clip_world_box({
            centre_chunk.x - out.native_radius,
            centre_chunk.y - out.native_radius,
            centre_chunk.z - out.native_radius,
            centre_chunk.x + out.native_radius + 1,
            centre_chunk.y + out.native_radius + 1,
            centre_chunk.z + out.native_radius + 1
        });
        return out;
    }

    out.enabled = true;
    // Inset B_0 by 2 chunks when native_radius >= 6 so streamed native chunks have a
    // permanent 2-chunk VBO preload buffer outside B_0 before any LOD 1 -> native swap!
    const int b0_inset = (out.native_radius >= 6) ? 2 : (out.native_radius == 5 ? 1 : 0);
    const int eff_b0 = out.native_radius - b0_inset;
    out.boxes[0] = clip_world_box({
        align_up_i64(centre_chunk.x - eff_b0, 2),
        align_up_i64(centre_chunk.y - eff_b0, 2),
        align_up_i64(centre_chunk.z - eff_b0, 2),
        align_down_i64(centre_chunk.x + eff_b0 + 1, 2),
        align_down_i64(centre_chunk.y + eff_b0 + 1, 2),
        align_down_i64(centre_chunk.z + eff_b0 + 1, 2)
    });

    constexpr std::array<int, max_lod_level + 1> min_ring_radii = {0, 32, 64, 128, 256, 512, 2048, 4096};
    std::array<int, max_lod_level + 1> ring_radii{};
    ring_radii[0] = out.native_radius;
    int active_levels = 0;
    for (int level = 1; level <= max_lod_level; ++level) {
        const int target = (level == max_lod_level)
            ? out.total_radius
            : std::min(out.total_radius, std::max(ring_radii[level - 1] * 2, min_ring_radii[level]));
        ring_radii[level] = target;
        active_levels = level;
        if (target >= out.total_radius) break;
    }
    out.max_level = active_levels;

    // True 3D octree clipmap along all three cubic axes (X, Y, Z):
    // Every LOD level 1..max_level expands as a symmetric 3D cube around centre_chunk.{x,y,z}
    // so vertical distance (+Y sky flight or -Y deep terrain/canyons) coarsens LOD identically to X/Z!
    for (int level = 1; level <= out.max_level; ++level) {
        const std::int64_t align_step = std::int64_t{1} << (level < out.max_level ? (level + 1) : level);
        const auto& prev = out.boxes[level - 1];
        const int r = ring_radii[level];
        out.boxes[level] = clip_world_box({
            align_down_i64(std::min(prev.x0, centre_chunk.x - r), align_step),
            align_down_i64(std::min(prev.y0, centre_chunk.y - r), align_step),
            align_down_i64(std::min(prev.z0, centre_chunk.z - r), align_step),
            align_up_i64(std::max(prev.x1, centre_chunk.x + r + 1), align_step),
            align_up_i64(std::max(prev.y1, centre_chunk.y + r + 1), align_step),
            align_up_i64(std::max(prev.z1, centre_chunk.z + r + 1), align_step)
        });
    }
    return out;
}

int LodLayout::level_for_chunk(Vec3 native_chunk) const noexcept {
    if (boxes[0].contains_chunk(native_chunk)) return 0;
    for (int level = 1; level <= max_level; ++level) {
        if (boxes[level].contains_chunk(native_chunk)) return level;
    }
    return -1;
}

std::uint16_t LodLayout::border_mask(int level, Vec3 lod_coord) const noexcept {
    if (!enabled || level < 1 || level > max_level) return 0;
    const std::int64_t g = std::int64_t{1} << level;
    const auto& inner = boxes[level - 1];
    const auto& outer = boxes[level];
    constexpr std::array<Vec3, 6> dirs = {
        Vec3{-1, 0, 0}, Vec3{1, 0, 0},
        Vec3{0, -1, 0}, Vec3{0, 1, 0},
        Vec3{0, 0, -1}, Vec3{0, 0, 1}
    };
    std::uint16_t mask = 0;
    for (int i = 0; i < 6; ++i) {
        const Vec3 n{lod_coord.x + dirs[i].x, lod_coord.y + dirs[i].y, lod_coord.z + dirs[i].z};
        const Vec3 probe{n.x * g, n.y * g, n.z * g};
        if (inner.contains_chunk(probe)) mask |= static_cast<std::uint16_t>(1u << i);
        if (level < max_level && !outer.contains_chunk(probe)) mask |= static_cast<std::uint16_t>(1u << (i + 6));
    }
    return mask;
}

std::uint16_t LodLayout::b0_fallback_border_mask(Vec3 lod1_coord) const noexcept {
    if (!enabled) return 0;
    // Horizontal inner-skirt bits (-X,+X,-Z,+Z = 0x33) seal each 2x2x2 fallback cell cleanly
    // against already-loaded adjacent native chunks during progressive streaming.
    std::uint16_t mask = static_cast<std::uint16_t>(lod_b0_fallback_mask_flag | 0x0033u);
    if (1 < max_level) {
        const auto& outer1 = boxes[1];
        constexpr std::array<Vec3, 6> dirs = {
            Vec3{-1, 0, 0}, Vec3{1, 0, 0},
            Vec3{0, -1, 0}, Vec3{0, 1, 0},
            Vec3{0, 0, -1}, Vec3{0, 0, 1}
        };
        for (int i = 0; i < 6; ++i) {
            const Vec3 probe{(lod1_coord.x + dirs[i].x) * 2,
                             (lod1_coord.y + dirs[i].y) * 2,
                             (lod1_coord.z + dirs[i].z) * 2};
            if (!outer1.contains_chunk(probe)) {
                mask |= static_cast<std::uint16_t>(1u << (i + 6));
            }
        }
    }
    return mask;
}

LodEditSnapshot::LodEditSnapshot(std::vector<Entry> entries) : entries_(std::move(entries)) {
    if (entries_.empty()) return;
    std::sort(entries_.begin(), entries_.end(), [](const Entry& a, const Entry& b) {
        if (a.coord.y != b.coord.y) return a.coord.y < b.coord.y;
        if (a.coord.z != b.coord.z) return a.coord.z < b.coord.z;
        return a.coord.x < b.coord.x;
    });
    for (const auto& e : entries_) {
        const std::uint64_t item_hash = mix64(
            mix64(static_cast<std::uint64_t>(e.coord.x)) ^
            mix64(static_cast<std::uint64_t>(e.coord.y) + 1) ^
            mix64(static_cast<std::uint64_t>(e.coord.z) + 2) ^
            mix64(e.revision + 3) ^
            mix64((e.chunk ? e.chunk->identity : 0) + 5));
        for (int level = 1; level <= max_lod_level; ++level) {
            const std::int64_t g = std::int64_t{1} << level;
            const std::int64_t lx0 = floor_div_i64(e.coord.x - 1, g), lx1 = floor_div_i64(e.coord.x + 1, g);
            const std::int64_t ly0 = floor_div_i64(e.coord.y - 1, g), ly1 = floor_div_i64(e.coord.y + 1, g);
            const std::int64_t lz0 = floor_div_i64(e.coord.z - 1, g), lz1 = floor_div_i64(e.coord.z + 1, g);
            for (std::int64_t ly = ly0; ly <= ly1; ++ly)
                for (std::int64_t lz = lz0; lz <= lz1; ++lz)
                    for (std::int64_t lx = lx0; lx <= lx1; ++lx) {
                        auto& slot = region_hashes_[LodCell{level, {lx, ly, lz}}];
                        slot = mix64(slot ^ item_hash);
                    }
        }
    }
}

std::uint64_t LodEditSnapshot::region_signature(const LodCell& cell) const noexcept {
    if (region_hashes_.empty()) return 0;
    auto it = region_hashes_.find(cell);
    return it == region_hashes_.end() ? 0 : (it->second ? it->second : 1ULL);
}

void lod_column_vertical_bounds(TerrainVersion version, int level,
                                std::int64_t lx, std::int64_t lz,
                                std::int64_t& out_ly0, std::int64_t& out_ly1,
                                std::uint64_t world_seed) noexcept {
    const std::int64_t s = std::int64_t{1} << level;
    const std::int64_t cell_world = 16 * s;
    std::int64_t surf_min_wy = -42;
    std::int64_t surf_max_wy = 134;
    if (version == TerrainVersion::legacy) {
        surf_min_wy = -38;
        surf_max_wy = 24;
    } else if (version == TerrainVersion::flat) {
        surf_min_wy = -24;
        surf_max_wy = 4;
    } else if (version == TerrainVersion::islands) {
        surf_min_wy = islands_min_world_y;
        surf_max_wy = islands_max_world_y + 32;
    } else if (version == TerrainVersion::realistic) {
        int r_min = 0, r_max = 0;
        realistic_region_vertical_bounds(lx * cell_world, lz * cell_world,
                                         static_cast<int>(std::min<std::int64_t>(cell_world, 65536)),
                                         world_seed, r_min, r_max);
        surf_min_wy = std::int64_t(r_min) - 16;
        const std::int64_t canopy_pad = (level >= 6) ? (2 * s) : (r_min < 13800 ? 224 : 16);
        surf_max_wy = std::int64_t(r_max) + canopy_pad;
    } else if (version == TerrainVersion::biomes) {
        struct BiomesBoundsEntry {
            std::int64_t lx = 0x7fffffffffffffffLL;
            std::int64_t lz = 0x7fffffffffffffffLL;
            int level = -1;
            std::int16_t min_y = 0;
            std::int16_t max_y = 0;
            std::uint64_t seed = 0;
        };
        thread_local std::array<BiomesBoundsEntry, 16> tls_bb{};
        thread_local unsigned tls_bb_hand = 0;
        bool found_bb = false;
        int b_min = 0, b_max = 0;
        for (const auto& e : tls_bb) {
            if (e.level == level && e.lx == lx && e.lz == lz && e.seed == world_seed) {
                b_min = e.min_y;
                b_max = e.max_y;
                found_bb = true;
                break;
            }
        }
        if (!found_bb) {
            struct BiomesBoundsShard {
                std::mutex m;
                std::array<BiomesBoundsEntry, 256> slots{};
                std::array<std::uint8_t, 64> hands{};
            };
            static std::array<BiomesBoundsShard, 64> bb_shards;
            const std::uint64_t bh = mix64(static_cast<std::uint64_t>(lx) ^
                                           mix64(static_cast<std::uint64_t>(lz) + static_cast<std::uint64_t>(level) * 0x9E3779B1u) ^
                                           world_seed);
            auto& b_shard = bb_shards[bh & 63u];
            const std::size_t b_set = static_cast<std::size_t>((bh >> 6) & 63u);
            const std::size_t b_base = b_set * 4u;
            {
                std::lock_guard lock(b_shard.m);
                for (std::size_t w = 0; w < 4u; ++w) {
                    const auto& cur = b_shard.slots[b_base + w];
                    if (cur.level == level && cur.lx == lx && cur.lz == lz && cur.seed == world_seed) {
                        b_min = cur.min_y;
                        b_max = cur.max_y;
                        found_bb = true;
                        tls_bb[tls_bb_hand++ & 15u] = cur;
                        break;
                    }
                }
            }
            if (!found_bb) {
                struct BiomesPtMemo {
                    std::int64_t sx = 0x7fffffffffffffffLL, sz = 0x7fffffffffffffffLL;
                    std::uint64_t seed = 0;
                    std::int16_t gy = 0, wy = 0;
                    std::uint8_t valid = 0;
                };
                thread_local std::array<BiomesPtMemo, 4096> tls_bpt{};
                const std::int64_t wx0 = lx * cell_world;
                const std::int64_t wz0 = lz * cell_world;
                const int gn = (cell_world >= 128) ? 2 : 1;
                int lo = 30000, hi = -30000;
                for (int iz = 0; iz <= gn; ++iz) {
                    const auto sz = std::clamp(wz0 + (cell_world * iz) / gn, -coordinate_limit, coordinate_limit - 1);
                    for (int ix = 0; ix <= gn; ++ix) {
                        const auto sx = std::clamp(wx0 + (cell_world * ix) / gn, -coordinate_limit, coordinate_limit - 1);
                        const std::uint64_t ph = mix64(static_cast<std::uint64_t>(sx) ^ mix64(static_cast<std::uint64_t>(sz) + 0x517CC1B7ULL) ^ world_seed);
                        auto& pm = tls_bpt[ph & 4095u];
                        int gy = 0, wy = 0;
                        if (pm.valid && pm.sx == sx && pm.sz == sz && pm.seed == world_seed) {
                            gy = pm.gy;
                            wy = pm.wy;
                        } else {
                            const auto c = sample_earth_column_fast(version, sx, sz, world_seed);
                            gy = int(c.ground_y);
                            wy = int(c.water_y);
                            pm = {sx, sz, world_seed, static_cast<std::int16_t>(gy), static_cast<std::int16_t>(wy), 1u};
                        }
                        lo = std::min(lo, gy);
                        hi = std::max({hi, gy, wy});
                    }
                }
                const int pad = int(std::min<std::int64_t>(112, 24 + cell_world / 4));
                b_min = std::clamp(lo - pad, -140, 500);
                b_max = std::clamp(hi + pad, -140, 500);
                const BiomesBoundsEntry built{lx, lz, level, static_cast<std::int16_t>(b_min), static_cast<std::int16_t>(b_max), world_seed};
                {
                    std::lock_guard lock(b_shard.m);
                    const std::size_t way = b_shard.hands[b_set]++ & 3u;
                    b_shard.slots[b_base + way] = built;
                }
                tls_bb[tls_bb_hand++ & 15u] = built;
            }
        }
        surf_min_wy = std::int64_t(b_min) - 12;
        const std::int64_t canopy_pad = (level >= 6) ? (2 * s) : (b_min < 250 ? 104 : 16);
        surf_max_wy = std::int64_t(b_max) + canopy_pad;
    }
    out_ly0 = floor_div_i64(surf_min_wy - 2 * s, cell_world);
    out_ly1 = floor_div_i64(surf_max_wy + s, cell_world);
}

std::vector<LodTarget> build_lod_level_targets(const LodLayout& layout, int level,
                                               TerrainVersion version,
                                               const LodEditSnapshot* edits,
                                               std::uint64_t world_seed) {
    std::vector<LodTarget> result;
    if (!layout.enabled || level < 1 || level > layout.max_level) return result;
    const auto& outer = layout.boxes[level];
    const auto& inner = layout.boxes[level - 1];
    if (outer.empty()) return result;

    const double cx_world = double(layout.centre.x) * 16.0 + 8.0;
    const double cy_world = double(layout.centre.y) * 16.0 + 8.0;
    const double cz_world = double(layout.centre.z) * 16.0 + 8.0;

    const std::int64_t g = std::int64_t{1} << level;
    const std::int64_t cell_world = 16 * g;
    const std::int64_t lx0 = outer.x0 / g, lx1 = outer.x1 / g;
    const std::int64_t ly0 = outer.y0 / g, ly1 = outer.y1 / g;
    const std::int64_t lz0 = outer.z0 / g, lz1 = outer.z1 / g;

    const double max_sphere_r = double(layout.total_radius * 16) + double(cell_world) * 1.75;
    const double max_sphere_r2 = max_sphere_r * max_sphere_r;

    bool player_underground = false;
    if (version == TerrainVersion::realistic) {
        const auto px = std::clamp(static_cast<std::int64_t>(std::llround(cx_world)), -coordinate_limit, coordinate_limit - 1);
        const auto pz = std::clamp(static_cast<std::int64_t>(std::llround(cz_world)), -coordinate_limit, coordinate_limit - 1);
        const EarthColumn pcol = sample_earth_column_fast(version, px, pz, world_seed);
        player_underground = (cy_world < double(pcol.ground_y) - 10.0);
    }

    for (std::int64_t lz = lz0; lz < lz1; ++lz) {
        const std::int64_t wz0 = lz * cell_world;
        if (wz0 >= coordinate_limit || wz0 + cell_world <= -coordinate_limit) continue;
        const double wz_c = (double(lz) + 0.5) * double(cell_world) - cz_world;
        const bool z_in = (lz * g >= inner.z0 && lz * g < inner.z1);
        for (std::int64_t lx = lx0; lx < lx1; ++lx) {
            const std::int64_t wx0 = lx * cell_world;
            if (wx0 >= coordinate_limit || wx0 + cell_world <= -coordinate_limit) continue;
            const double wx_c = (double(lx) + 0.5) * double(cell_world) - cx_world;
            const double horiz_d2 = wx_c * wx_c + wz_c * wz_c;
            if (level == layout.max_level && horiz_d2 > max_sphere_r2) continue;

            std::int64_t col_ly0 = 0, col_ly1 = -1;
            lod_column_vertical_bounds(version, level, lx, lz, col_ly0, col_ly1, world_seed);
            const bool x_in = (lx * g >= inner.x0 && lx * g < inner.x1);
            const bool check_inner = z_in && x_in;
            const bool touches_b0_xz = (level == 1) &&
                ((x_in && z_in) ||
                 (x_in && (lz * g == inner.z0 - g || lz * g == inner.z1)) ||
                 (z_in && (lx * g == inner.x0 - g || lx * g == inner.x1)));

            std::int64_t eff_col_ly0 = col_ly0;
            const int deep_cave_max_lv = std::min(2, layout.max_level);
            const bool allow_deep_caverns =
                (version == TerrainVersion::realistic && player_underground && level <= deep_cave_max_lv &&
                 cy_world <= double((col_ly1 + 1) * cell_world) + 128.0);
            const bool allow_karst_portals =
                (version == TerrainVersion::realistic && level <= 3);

            if (touches_b0_xz && (version == TerrainVersion::realistic || version == TerrainVersion::biomes)) {
                const std::int64_t cave_floor_wy = (version == TerrainVersion::realistic) ? realistic_stone_floor : -144;
                const std::int64_t cap_ly0 = std::max(floor_div_i64(cave_floor_wy, cell_world), (inner.y0 / g) - 1);
                if (cap_ly0 <= col_ly1) {
                    eff_col_ly0 = std::min(eff_col_ly0, cap_ly0);
                }
            }
            if (allow_deep_caverns) {
                const std::int64_t deep_ly0 = std::max(
                    floor_div_i64(realistic_stone_floor, cell_world),
                    floor_div_i64(std::int64_t(std::floor(cy_world)) - 576, cell_world));
                if (deep_ly0 <= col_ly1) {
                    eff_col_ly0 = std::min(eff_col_ly0, deep_ly0);
                }
            } else if (allow_karst_portals) {
                const std::int64_t karst_ly0 = std::max(
                    floor_div_i64(realistic_stone_floor, cell_world),
                    col_ly0 - std::max<std::int64_t>(1, (144 + cell_world - 1) / cell_world));
                if (karst_ly0 <= col_ly1) {
                    eff_col_ly0 = std::min(eff_col_ly0, karst_ly0);
                }
            }
            const std::int64_t band_ly0 = std::max(ly0, eff_col_ly0);
            const std::int64_t band_ly1 = std::min(ly1 - 1, col_ly1);
            if (band_ly0 > band_ly1) continue;

            const std::int64_t karst_min_ly = allow_karst_portals
                ? std::max(floor_div_i64(realistic_stone_floor, cell_world),
                           col_ly0 - std::max<std::int64_t>(1, (144 + cell_world - 1) / cell_world))
                : col_ly0;
            const std::int64_t deep_min_ly = allow_deep_caverns
                ? std::max(band_ly0, floor_div_i64(std::int64_t(std::floor(cy_world)) - 576, cell_world))
                : col_ly0;
            const std::int64_t deep_max_ly = allow_deep_caverns
                ? std::min(band_ly1, floor_div_i64(std::int64_t(std::ceil(cy_world)) + 576, cell_world))
                : (col_ly0 - 1);

            for (std::int64_t ly = band_ly0; ly <= band_ly1; ++ly) {
                if (check_inner && (ly * g >= inner.y0 && ly * g < inner.y1)) continue;
                const Vec3 coord{lx, ly, lz};
                const std::uint16_t bmask = layout.border_mask(level, coord);
                const bool is_sub = (ly < col_ly0);
                if (is_sub) {
                    const bool need_b0_cap = touches_b0_xz && ((bmask & 0x003Fu) != 0u);
                    bool keep_sub = need_b0_cap;
                    if (!keep_sub && version == TerrainVersion::realistic) {
                        const bool in_karst_band = allow_karst_portals && (ly >= karst_min_ly);
                        const bool in_deep_band  = allow_deep_caverns && (ly >= deep_min_ly && ly <= deep_max_ly);
                        if (in_karst_band || in_deep_band) {
                            const std::int64_t s_lv = g;
                            keep_sub = realistic_box_may_have_cave(
                                wx0 - s_lv, ly * cell_world - s_lv, wz0 - s_lv,
                                cell_world + 2 * s_lv, cell_world + 2 * s_lv, world_seed);
                        }
                    }
                    if (!keep_sub) continue;
                }
                const double wy_c = (double(ly) + 0.5) * double(cell_world) - cy_world;
                const double d2_3d = horiz_d2 + wy_c * wy_c;
                if (level == layout.max_level && d2_3d > max_sphere_r2) continue;
                result.push_back(LodTarget{
                    LodCell{level, coord},
                    bmask,
                    static_cast<float>(std::sqrt(d2_3d)),
                    is_sub
                });
            }
        }
    }

    // Include any out-of-band cells containing edited chunks (e.g. sky towers or deep mines).
    if (edits && !edits->empty()) {
        for (const auto& e : edits->entries()) {
            const std::int64_t lx = floor_div_i64(e.coord.x, g);
            const std::int64_t ly = floor_div_i64(e.coord.y, g);
            const std::int64_t lz = floor_div_i64(e.coord.z, g);
            if (lx < lx0 || lx >= lx1 || ly < ly0 || ly >= ly1 || lz < lz0 || lz >= lz1) continue;
            if (inner.contains_chunk({lx * g, ly * g, lz * g})) continue;
            const Vec3 coord{lx, ly, lz};
            const bool exists = std::any_of(result.begin(), result.end(), [&](const LodTarget& t) {
                return t.cell.coord == coord;
            });
            if (!exists) {
                const double wx = (double(lx) + 0.5) * double(cell_world) - cx_world;
                const double wy = (double(ly) + 0.5) * double(cell_world) - cy_world;
                const double wz = (double(lz) + 0.5) * double(cell_world) - cz_world;
                const double d2 = wx * wx + wy * wy + wz * wz;
                if (level == layout.max_level && d2 > max_sphere_r2) continue;
                result.push_back(LodTarget{LodCell{level, coord}, layout.border_mask(level, coord), static_cast<float>(std::sqrt(d2))});
            }
        }
    }

    // True 3D radial priority ordering along (X, Y, Z) from centre_chunk!
    std::sort(result.begin(), result.end(), [](const LodTarget& a, const LodTarget& b) {
        if (a.approx_horiz_dist != b.approx_horiz_dist) return a.approx_horiz_dist < b.approx_horiz_dist;
        if (a.cell.coord.y != b.cell.coord.y) return a.cell.coord.y < b.cell.coord.y;
        if (a.cell.coord.z != b.cell.coord.z) return a.cell.coord.z < b.cell.coord.z;
        return a.cell.coord.x < b.cell.coord.x;
    });
    return result;
}

std::vector<LodTarget> build_lod_targets(const LodLayout& layout, TerrainVersion version,
                                         const LodEditSnapshot* edits, std::uint64_t world_seed) {
    std::vector<LodTarget> result;
    if (!layout.enabled || layout.max_level <= 0) return result;
    result.reserve(8192);
    for (int level = 1; level <= layout.max_level; ++level) {
        auto lvl = build_lod_level_targets(layout, level, version, edits, world_seed);
        result.insert(result.end(), lvl.begin(), lvl.end());
    }
    return result;
}

std::vector<LodTarget> build_lod_b0_fallback_targets(const LodLayout& layout, TerrainVersion version,
                                                     const LodEditSnapshot* edits,
                                                     std::uint64_t world_seed) {
    std::vector<LodTarget> result;
    if (!layout.enabled) return result;
    const auto& b0 = layout.boxes[0];
    if (b0.empty()) return result;

    constexpr int level = 1;
    constexpr std::int64_t g = 2;
    constexpr std::int64_t cell_world = 32;
    const double cx_world = double(layout.centre.x) * 16.0 + 8.0;
    const double cy_world = double(layout.centre.y) * 16.0 + 8.0;
    const double cz_world = double(layout.centre.z) * 16.0 + 8.0;

    const std::int64_t lx0 = b0.x0 / g, lx1 = b0.x1 / g;
    const std::int64_t ly0 = b0.y0 / g, ly1 = b0.y1 / g;
    const std::int64_t lz0 = b0.z0 / g, lz1 = b0.z1 / g;
    result.reserve(static_cast<std::size_t>((lx1 - lx0) * (lz1 - lz0) * 2));

    for (std::int64_t lz = lz0; lz < lz1; ++lz) {
        const std::int64_t wz0 = lz * cell_world;
        if (wz0 >= coordinate_limit || wz0 + cell_world <= -coordinate_limit) continue;
        const double wz_c = (double(lz) + 0.5) * double(cell_world) - cz_world;
        for (std::int64_t lx = lx0; lx < lx1; ++lx) {
            const std::int64_t wx0 = lx * cell_world;
            if (wx0 >= coordinate_limit || wx0 + cell_world <= -coordinate_limit) continue;
            const double wx_c = (double(lx) + 0.5) * double(cell_world) - cx_world;
            const double horiz_d2 = wx_c * wx_c + wz_c * wz_c;

            std::int64_t col_ly0 = 0, col_ly1 = -1;
            lod_column_vertical_bounds(version, level, lx, lz, col_ly0, col_ly1, world_seed);
            const std::int64_t band_ly0 = std::max(ly0, col_ly0);
            const std::int64_t band_ly1 = std::min(ly1 - 1, col_ly1);
            for (std::int64_t ly = band_ly0; ly <= band_ly1; ++ly) {
                const double wy_c = (double(ly) + 0.5) * double(cell_world) - cy_world;
                const Vec3 coord{lx, ly, lz};
                result.push_back(LodTarget{
                    LodCell{level, coord},
                    layout.b0_fallback_border_mask(coord),
                    static_cast<float>(std::sqrt(horiz_d2 + wy_c * wy_c))
                });
            }
        }
    }
    (void)edits;
    std::sort(result.begin(), result.end(), [](const LodTarget& a, const LodTarget& b) {
        if (a.approx_horiz_dist != b.approx_horiz_dist) return a.approx_horiz_dist < b.approx_horiz_dist;
        if (a.cell.coord.y != b.cell.coord.y) return a.cell.coord.y < b.cell.coord.y;
        if (a.cell.coord.z != b.cell.coord.z) return a.cell.coord.z < b.cell.coord.z;
        return a.cell.coord.x < b.cell.coord.x;
    });
    return result;
}

namespace {
template<bool Smooth>
std::conditional_t<Smooth, std::vector<SmoothQuad>, std::vector<MeshQuad>>
build_lod_mesh_impl(TerrainVersion version, int level, Vec3 lod_coord,
                    std::uint16_t border_mask, const LodEditSnapshot* edits,
                    std::uint64_t world_seed) {
    using OutVec = std::conditional_t<Smooth, std::vector<SmoothQuad>, std::vector<MeshQuad>>;
    if (level < 1 || level > max_lod_level) return {};
    const std::int64_t s = std::int64_t{1} << level;
    const Vec3 origin{lod_coord.x * 16 * s, lod_coord.y * 16 * s, lod_coord.z * 16 * s};
    if (origin.x >= coordinate_limit || origin.x + 16 * s <= -coordinate_limit ||
        origin.z >= coordinate_limit || origin.z + 16 * s <= -coordinate_limit ||
        origin.y >= vertical_coordinate_limit || origin.y + 16 * s <= -vertical_coordinate_limit) {
        return {};
    }

    const std::uint64_t edit_sig = edits ? edits->region_signature(LodCell{level, lod_coord}) : 0;
    const std::int64_t min_wy = origin.y - s;
    const std::int64_t max_wy = origin.y + 17 * s;
    const std::int64_t top_sky =
        (version == TerrainVersion::realistic) ? (realistic_sky_top + 32) :
        (version == TerrainVersion::biomes)    ? 472 :
        (version == TerrainVersion::islands)   ? (islands_max_world_y + 44) :
        (version == TerrainVersion::flat)      ? 8 : 140;
    const std::int64_t deep_stone =
        (version == TerrainVersion::realistic) ? (realistic_stone_floor - 32) :
        (version == TerrainVersion::biomes)    ? -152 :
        (version == TerrainVersion::islands)   ? (islands_min_world_y - 8) :
        (version == TerrainVersion::flat)      ? -32 : -64;
    if (edit_sig == 0) {
        if (version == TerrainVersion::legacy) {
            if (min_wy > 20 || max_wy < -48) return {};
        } else {
            if (min_wy > top_sky || max_wy < deep_stone) return {};
        }
    }

    const bool earth_like = (version == TerrainVersion::biomes || version == TerrainVersion::realistic);
    const bool need_subterranean_b0_cap =
        (level == 1 && earth_like && edit_sig == 0 &&
         (border_mask & lod_b0_fallback_mask_flag) == 0u &&
         (border_mask & 0x003Fu) != 0u &&
         origin.y + 16 * s > deep_stone + 16);
    const bool has_inner_sub_seam =
        (level <= 4 && earth_like &&
         (border_mask & lod_b0_fallback_mask_flag) == 0u &&
         (border_mask & 0x003Fu) != 0u &&
         origin.y + 16 * s > deep_stone + 16);

    RealisticLodCaveGrid cave_grid{};
    bool cave_grid_ready = false;
    bool cell_may_have_cave = false;
    auto ensure_cave_grid = [&]() noexcept -> bool {
        if (version != TerrainVersion::realistic || level > 4) return false;
        if (!cave_grid_ready) {
            init_realistic_lod_cave_grid(cave_grid, origin, s, world_seed);
            cave_grid_ready = true;
            // Maximum positive strata_ledge boost below topsoil is +0.85, so max_void <= -1.25f
            // mathematically guarantees zero cave air voxels anywhere in the 18^3 cell!
            cell_may_have_cave = (cave_grid.max_void > -1.25f);
        }
        return cell_may_have_cave;
    };

    auto build_subterranean_b0_cap = [&]() -> OutVec {
        OutVec cap;
        const auto cx = std::clamp(origin.x + 8 * s, -coordinate_limit, coordinate_limit - 1);
        const auto cz = std::clamp(origin.z + 8 * s, -coordinate_limit, coordinate_limit - 1);
        const EarthColumn col_c = sample_earth_column_fast(version, cx, cz, world_seed);
        const std::int64_t wy_mid = std::min<std::int64_t>(origin.y + 8 * s, std::int64_t(col_c.ground_y) - 28);
        Voxel rock = sample_earth_voxel(col_c, cx, wy_mid, cz, /*surface_hint=*/(version == TerrainVersion::realistic), world_seed, version);
        if (!is_solid_material(rock) || is_foliage(rock) || rock == grass || rock == dirt || rock == sand || rock == snow) {
            rock = stone;
        }
        const int edge = int(16 * s);
        for (int face = 0; face < 6; ++face) {
            if ((border_mask & (1u << face)) == 0u) continue;
            const int axis = face / 2;
            const int dir  = (face & 1) ? +1 : -1;
            const int u = (axis + 1) % 3;
            const int v = (axis + 2) % 3;
            auto pt = [&](int du, int dv) noexcept {
                int p[3]{};
                p[axis] = (dir > 0) ? edge : 0;
                p[u] = du;
                p[v] = dv;
                return MeshPoint{p[0], p[1], p[2]};
            };
            MeshQuad q{};
            q.material = rock;
            q.light_key = 0u;
            q.axis = axis;
            q.direction = dir;
            q.ambient = {1, 1, 1, 1};
            if (dir > 0) q.corners = {pt(0, 0), pt(edge, 0), pt(edge, edge), pt(0, edge)};
            else         q.corners = {pt(0, 0), pt(0, edge), pt(edge, edge), pt(edge, 0)};
            if constexpr (Smooth) {
                SmoothQuad sq{};
                sq.material = q.material;
                sq.light_key = q.light_key;
                const float nx = (axis == 0) ? float(dir) : 0.0f;
                const float ny = (axis == 1) ? float(dir) : 0.0f;
                const float nz = (axis == 2) ? float(dir) : 0.0f;
                for (int ci = 0; ci < 4; ++ci) {
                    sq.verts[ci] = SmoothVertex{
                        float(q.corners[ci].x), float(q.corners[ci].y), float(q.corners[ci].z),
                        nx, ny, nz, ambient_factor(1)
                    };
                }
                sq.axis = axis;
                sq.direction = dir;
                cap.push_back(sq);
            } else {
                cap.push_back(q);
            }
        }
        return cap;
    };

    // Fast terrain envelope probe to skip pure-sky cells above lowlands/peaks
    // and pure-bedrock cells deep beneath mountains BEFORE allocating 18x18 grids.
    if (edit_sig == 0 && earth_like) {
        const std::int64_t cw = 16 * s;
        int probe_min_h = 2000000, probe_max_h = -2000000;
        std::int64_t biomes_peak_pad = 32;
        if (version == TerrainVersion::realistic) {
            realistic_region_vertical_bounds(origin.x, origin.z,
                                             static_cast<int>(std::min<std::int64_t>(cw, 65536)),
                                             world_seed, probe_min_h, probe_max_h);
        } else {
            for (int pz = 0; pz <= 2; ++pz) {
                const auto sz = std::clamp(origin.z + (cw * pz) / 2, -coordinate_limit, coordinate_limit - 1);
                for (int px = 0; px <= 2; ++px) {
                    const auto sx = std::clamp(origin.x + (cw * px) / 2, -coordinate_limit, coordinate_limit - 1);
                    const auto c = sample_earth_column_fast(version, sx, sz, world_seed);
                    probe_min_h = std::min(probe_min_h, int(c.ground_y));
                    probe_max_h = std::max({probe_max_h, int(c.ground_y), int(c.water_y)});
                }
            }
            biomes_peak_pad = std::min<std::int64_t>(112, 36 + cw / 3);
        }
        const int treeline_h = (version == TerrainVersion::realistic) ? 19000 : 255;
        const std::int64_t canopy_Allowance = (level >= 6) ? 44 : ((probe_min_h > treeline_h) ? 0 : 192);
        if (min_wy > std::int64_t(probe_max_h) + biomes_peak_pad + canopy_Allowance + s) return {};
        if (max_wy < std::int64_t(probe_min_h) - biomes_peak_pad - 4 * s) {
            if (!ensure_cave_grid()) {
                if (need_subterranean_b0_cap) return build_subterranean_b0_cap();
                return {};
            }
        }
    }

    // Pre-collect nearby tree summaries for islands (non-islands columns cache this inside CachedLodColumnGrid!).
    std::vector<std::tuple<std::int64_t, std::int64_t, DistantTreeSummary>> islands_trees;
    const std::vector<std::tuple<std::int64_t, std::int64_t, DistantTreeSummary>>* nearby_trees_ptr = &islands_trees;
    int max_tree_top_wy = -1000;
    const bool allow_lod_trees = (version != TerrainVersion::legacy && version != TerrainVersion::flat &&
                                  level <= 5 && max_wy >= -48 && origin.y - s <= top_sky &&
                                  (version != TerrainVersion::realistic || min_wy < 20000));
    if (allow_lod_trees && version == TerrainVersion::islands) {
        const std::int64_t tree_reach = 48;
        const std::int64_t tx0 = floor_div_i64(origin.x - s - tree_reach, 80);
        const std::int64_t tx1 = floor_div_i64(origin.x + 17 * s + tree_reach, 80);
        const std::int64_t tz0 = floor_div_i64(origin.z - s - tree_reach, 80);
        const std::int64_t tz1 = floor_div_i64(origin.z + 17 * s + tree_reach, 80);
        islands_trees.reserve(std::size_t((tx1 - tx0 + 1) * (tz1 - tz0 + 1)));
        for (std::int64_t tz = tz0; tz <= tz1; ++tz) {
            for (std::int64_t tx = tx0; tx <= tx1; ++tx) {
                const auto t = describe_world_tree(version, tx, tz, world_seed);
                if (!t.valid) continue;
                const double r = t.crown_radius + std::max(std::abs(t.lean_x), std::abs(t.lean_z)) + double(s) + 14.0;
                if (double(t.x) + r < double(origin.x - s) || double(t.x) - r > double(origin.x + 17 * s) ||
                    double(t.z) + r < double(origin.z - s) || double(t.z) - r > double(origin.z + 17 * s)) {
                    continue;
                }
                max_tree_top_wy = std::max(max_tree_top_wy, int(t.base_y) + t.height + 26);
                islands_trees.emplace_back(tx, tz, t);
            }
        }
    }

    std::shared_ptr<const CachedLodColumnGrid> cached_grid;
    if (version != TerrainVersion::islands) {
        cached_grid = get_cached_lod_column_grid(version, level, lod_coord.x, lod_coord.z, world_seed);
        if (allow_lod_trees) {
            nearby_trees_ptr = &cached_grid->nearby_trees;
            max_tree_top_wy = cached_grid->max_tree_top_wy;
        }
        if (edit_sig == 0) {
            if (cached_grid->all_valid && max_wy <= cached_grid->min_top_world - 3 * s) {
                if (!ensure_cave_grid()) {
                    if (need_subterranean_b0_cap) return build_subterranean_b0_cap();
                    return {};
                }
            }
            if (const std::uint8_t ab = static_cast<std::uint8_t>((border_mask | (border_mask >> 6)) & 0x3Fu);
                ab == 0 && cached_grid->all_valid && max_wy <= cached_grid->min_top_world) {
                if (!ensure_cave_grid()) {
                    return {};
                }
            }
            const std::int64_t canopy_margin = (level >= 6) ? (2 * s) : s;
            if (min_wy > std::max<std::int64_t>(cached_grid->max_surf_world + canopy_margin,
                                                std::int64_t(max_tree_top_wy) + s)) {
                return {};
            }
        }
    }
    const auto& nearby_trees = *nearby_trees_ptr;

    // Fast worker-side early exit for non-biomes pure-sky or deep-bedrock cells.
    if (edit_sig == 0 && !earth_like && version != TerrainVersion::islands && level <= 3) {
        if (min_wy > 36 && max_tree_top_wy < min_wy) return {};
        if (max_wy < -4) {
            const std::int64_t cw = 16 * s;
            const int margin = int(std::min<std::int64_t>(36, 12 + cw / 2));
            const auto sx0 = std::clamp(origin.x, -coordinate_limit, coordinate_limit - 1);
            const auto sx1 = std::clamp(origin.x + cw - 1, -coordinate_limit, coordinate_limit - 1);
            const auto sxc = std::clamp(origin.x + cw / 2, -coordinate_limit, coordinate_limit - 1);
            const auto sz0 = std::clamp(origin.z, -coordinate_limit, coordinate_limit - 1);
            const auto sz1 = std::clamp(origin.z + cw - 1, -coordinate_limit, coordinate_limit - 1);
            const auto szc = std::clamp(origin.z + cw / 2, -coordinate_limit, coordinate_limit - 1);
            const int min_h = std::min({
                terrain_ground_height(version, sx0, sz0, world_seed),
                terrain_ground_height(version, sx1, sz0, world_seed),
                terrain_ground_height(version, sx0, sz1, world_seed),
                terrain_ground_height(version, sx1, sz1, world_seed),
                terrain_ground_height(version, sxc, szc, world_seed)
            });
            if (max_wy < std::int64_t(min_h - margin) - 4 * s) return {};
        }
    }

    const std::uint8_t inner_mask = static_cast<std::uint8_t>(border_mask & 0x3Fu);
    const std::uint8_t outer_mask = static_cast<std::uint8_t>((border_mask >> 6) & 0x3Fu);
    const std::uint8_t any_border = static_cast<std::uint8_t>((inner_mask | outer_mask) & 0x3Fu);
    const std::int64_t s_in = std::max<std::int64_t>(1, s / 2);

    std::array<Voxel, 18 * 18 * 18> padded{};
    std::array<int, 18 * 18> ground_surf_gy{};
    std::array<int, 18 * 18> actual_ground_top_gy{};
    std::array<int, 18 * 18> water_surf_gy1{};
    std::array<std::int64_t, 18 * 18> water_surf_wy{};
    ground_surf_gy.fill(-1000);
    actual_ground_top_gy.fill(-1000);
    water_surf_gy1.fill(-10000);
    water_surf_wy.fill(0);

    if (version == TerrainVersion::islands) {
        const int gy_lo = (any_border & (1u << 2)) ? 0 : -1;
        const int gy_cap = (any_border & (1u << 3)) ? 15 : 16;
        for (int gz = -1; gz <= 16; ++gz) {
            for (int gx = -1; gx <= 16; ++gx) {
                const std::int64_t wx0 = origin.x + std::int64_t(gx) * s;
                const std::int64_t wz0 = origin.z + std::int64_t(gz) * s;
                if (wx0 < -coordinate_limit || wx0 >= coordinate_limit ||
                    wz0 < -coordinate_limit || wz0 >= coordinate_limit) {
                    continue;
                }
                const bool skirt_halo =
                    (gx == -1 && (any_border & (1u << 0))) ||
                    (gx == 16 && (any_border & (1u << 1))) ||
                    (gz == -1 && (any_border & (1u << 4))) ||
                    (gz == 16 && (any_border & (1u << 5)));
                if (skirt_halo) continue;
                const auto cx = std::clamp(wx0 + s / 2, -coordinate_limit, coordinate_limit - 1);
                const auto cz = std::clamp(wz0 + s / 2, -coordinate_limit, coordinate_limit - 1);
                const IslandColumn ic = sample_island_column(cx, cz, world_seed);
                if (!ic.any()) continue;

                auto fill_span = [&](const IslandSpan& sp) {
                    if (!sp.valid()) return;
                    const int s_lo = static_cast<int>(floor_div_i64(std::int64_t(sp.bot_y) - origin.y, s));
                    const int s_hi = static_cast<int>(floor_div_i64(std::int64_t(sp.top_y) - origin.y, s));
                    ground_surf_gy[cidx(gx, gz)] = std::max(ground_surf_gy[cidx(gx, gz)], s_hi);
                    actual_ground_top_gy[cidx(gx, gz)] = std::max(actual_ground_top_gy[cidx(gx, gz)], s_hi);
                    const int lo = std::max(gy_lo, s_lo);
                    const int hi = std::min(gy_cap, s_hi);
                    IslandColumn single{};
                    single.lower = sp;
                    for (int gy = lo; gy <= hi; ++gy) {
                        const std::int64_t wy = (gy == s_hi)
                            ? std::int64_t(sp.top_y)
                            : ((gy == s_lo) ? std::int64_t(sp.bot_y)
                                            : std::clamp<std::int64_t>(origin.y + std::int64_t(gy) * s + s / 2,
                                                                       sp.bot_y, sp.top_y));
                        padded[pidx(gx, gy, gz)] = sample_island_voxel(single, cx, wy, cz, world_seed);
                    }
                    if (level >= 6 && (sp.top_y - sp.bot_y) >= 10 && sp.style != 3 && sp.slope < 6) {
                        const auto hc = mix64(static_cast<std::uint64_t>(wx0 >> 8) ^ mix64(static_cast<std::uint64_t>(wz0 >> 8) + 0x9931u));
                        if ((hc % 100u) < 38u && s_hi + 1 >= gy_lo && s_hi + 1 <= gy_cap && padded[pidx(gx, s_hi + 1, gz)] == air) {
                            padded[pidx(gx, s_hi + 1, gz)] = (sp.style == 2) ? spruce_leaves :
                                                             (sp.style == 1) ? maple_leaves : oak_leaves;
                        }
                    }
                };
                fill_span(ic.lower);
                fill_span(ic.upper);
            }
        }
    } else {
    const auto& col_grid = cached_grid->col_grid;
    const auto& col_valid = cached_grid->col_valid;

    // 1. Sample deterministic terrain heightfield & stitch 3D boundary heights watertightly across +-X, +-Y, +-Z.
    for (int gz = -1; gz <= 16; ++gz) {
        for (int gx = -1; gx <= 16; ++gx) {
            if (!col_valid[cidx(gx, gz)]) continue;
            const std::int64_t wx0 = origin.x + std::int64_t(gx) * s;
            const std::int64_t wz0 = origin.z + std::int64_t(gz) * s;
            const LodColumnSample& col_sample = col_grid[cidx(gx, gz)];
            const int h_world = col_sample.raw_h;
            std::int64_t top_world = col_sample.top_world;
            std::int64_t min_neighbor_world = top_world;

            int gy_lo = -1;
            int gy_cap = 16;

            // On cells abutting a finer inner 3D shell, raise top_world >= max(finer neighbors)
            // and seal +-Y horizontal step transitions only along exposed slope seams!
            if (gx >= 0 && gx <= 15 && gz >= 0 && gz <= 15) {
                if (gx == 0 && (inner_mask & (1u << 0))) {
                    const auto a = sample_lod_column_top(version, level - 1, origin.x - s_in, wz0, world_seed);
                    const auto b = sample_lod_column_top(version, level - 1, origin.x - s_in, wz0 + s_in, world_seed);
                    top_world = std::max(top_world, align_up_i64(std::max(a, b), s));
                    min_neighbor_world = std::min({min_neighbor_world, a, b});
                }
                if (gx == 15 && (inner_mask & (1u << 1))) {
                    const auto a = sample_lod_column_top(version, level - 1, origin.x + 16 * s, wz0, world_seed);
                    const auto b = sample_lod_column_top(version, level - 1, origin.x + 16 * s, wz0 + s_in, world_seed);
                    top_world = std::max(top_world, align_up_i64(std::max(a, b), s));
                    min_neighbor_world = std::min({min_neighbor_world, a, b});
                }
                if (gz == 0 && (inner_mask & (1u << 4))) {
                    const auto a = sample_lod_column_top(version, level - 1, wx0, origin.z - s_in, world_seed);
                    const auto b = sample_lod_column_top(version, level - 1, wx0 + s_in, origin.z - s_in, world_seed);
                    top_world = std::max(top_world, align_up_i64(std::max(a, b), s));
                    min_neighbor_world = std::min({min_neighbor_world, a, b});
                }
                if (gz == 15 && (inner_mask & (1u << 5))) {
                    const auto a = sample_lod_column_top(version, level - 1, wx0, origin.z + 16 * s, world_seed);
                    const auto b = sample_lod_column_top(version, level - 1, wx0 + s_in, origin.z + 16 * s, world_seed);
                    top_world = std::max(top_world, align_up_i64(std::max(a, b), s));
                    min_neighbor_world = std::min({min_neighbor_world, a, b});
                }

                // True 3D -Y / +Y octree seam stitching:
                // Never clip gy=16 (`gy_cap = 15`) when terrain continues above `top_plane_wy` into the cell above,
                // eliminating horizontal shelf seams slicing through mountains and hills!
                if (inner_mask & (1u << 2)) {
                    const auto f00 = sample_lod_column_top(version, level - 1, wx0,        wz0,        world_seed);
                    const auto f10 = sample_lod_column_top(version, level - 1, wx0 + s_in, wz0,        world_seed);
                    const auto f01 = sample_lod_column_top(version, level - 1, wx0,        wz0 + s_in, world_seed);
                    const auto f11 = sample_lod_column_top(version, level - 1, wx0 + s_in, wz0 + s_in, world_seed);
                    const auto max_f = std::max({f00, f10, f01, f11});
                    const auto min_f = std::min({f00, f10, f01, f11});
                    if (max_f > origin.y) {
                        top_world = std::max(top_world, origin.y + s);
                    }
                    if (min_f < origin.y && top_world <= origin.y + s) {
                        gy_lo = 0;
                    }
                }

                const std::int64_t top_plane_wy = origin.y + 16 * s;
                if (inner_mask & (1u << 3)) {
                    const auto f00 = sample_lod_column_top(version, level - 1, wx0,        wz0,        world_seed);
                    const auto f10 = sample_lod_column_top(version, level - 1, wx0 + s_in, wz0,        world_seed);
                    const auto f01 = sample_lod_column_top(version, level - 1, wx0,        wz0 + s_in, world_seed);
                    const auto f11 = sample_lod_column_top(version, level - 1, wx0 + s_in, wz0 + s_in, world_seed);
                    const auto max_f = std::max({f00, f10, f01, f11});
                    const auto min_f = std::min({f00, f10, f01, f11});
                    if (max_f > top_plane_wy) {
                        top_world = std::max(top_world, top_plane_wy + s);
                    } else if (min_f <= top_plane_wy && top_world <= top_plane_wy) {
                        gy_cap = 15;
                    }
                } else if (outer_mask & (1u << 3)) {
                    if (top_world <= top_plane_wy) {
                        gy_cap = 15;
                    }
                }
            }

            // For halo columns on a ring border, also sample the inner neighbor minimum so
            // the skirt extends strictly below the adjacent ring's surface on steep slopes.
            if (gx == -1 && (any_border & (1u << 0))) {
                const auto a = sample_lod_column_top(version, level - 1, origin.x - s_in, wz0, world_seed);
                const auto b = sample_lod_column_top(version, level - 1, origin.x - s_in, wz0 + s_in, world_seed);
                min_neighbor_world = std::min({min_neighbor_world, a, b});
            } else if (gx == 16 && (any_border & (1u << 1))) {
                const auto a = sample_lod_column_top(version, level - 1, origin.x + 16 * s, wz0, world_seed);
                const auto b = sample_lod_column_top(version, level - 1, origin.x + 16 * s, wz0 + s_in, world_seed);
                min_neighbor_world = std::min({min_neighbor_world, a, b});
            }
            if (gz == -1 && (any_border & (1u << 4))) {
                const auto a = sample_lod_column_top(version, level - 1, wx0, origin.z - s_in, world_seed);
                const auto b = sample_lod_column_top(version, level - 1, wx0 + s_in, origin.z - s_in, world_seed);
                min_neighbor_world = std::min({min_neighbor_world, a, b});
            } else if (gz == 16 && (any_border & (1u << 5))) {
                const auto a = sample_lod_column_top(version, level - 1, wx0, origin.z + 16 * s, world_seed);
                const auto b = sample_lod_column_top(version, level - 1, wx0 + s_in, origin.z + 16 * s, world_seed);
                min_neighbor_world = std::min({min_neighbor_world, a, b});
            }

            const auto cx = std::clamp(wx0 + s / 2, -coordinate_limit, coordinate_limit - 1);
            const auto cz = std::clamp(wz0 + s / 2, -coordinate_limit, coordinate_limit - 1);

            const int gy_surf = static_cast<int>(floor_div_i64(top_world, s) - lod_coord.y * 16 - 1);
            ground_surf_gy[cidx(gx, gz)] = gy_surf;

            const bool skirt_halo =
                (gx == -1 && (any_border & (1u << 0))) ||
                (gx == 16 && (any_border & (1u << 1))) ||
                (gz == -1 && (any_border & (1u << 4))) ||
                (gz == 16 && (any_border & (1u << 5)));
            const bool sub_b0_halo = need_subterranean_b0_cap &&
                ((gx == -1 && (inner_mask & (1u << 0))) ||
                 (gx == 16 && (inner_mask & (1u << 1))) ||
                 (gz == -1 && (inner_mask & (1u << 4))) ||
                 (gz == 16 && (inner_mask & (1u << 5))));
            const bool inner_cave_halo_xz = (level >= 2 && has_inner_sub_seam) &&
                ((gx == -1 && (inner_mask & (1u << 0))) ||
                 (gx == 16 && (inner_mask & (1u << 1))) ||
                 (gz == -1 && (inner_mask & (1u << 4))) ||
                 (gz == 16 && (inner_mask & (1u << 5))));
            if (need_subterranean_b0_cap && gy_surf >= 18) {
                if (inner_mask & (1u << 2)) gy_lo = std::max(gy_lo, 0);
                if (inner_mask & (1u << 3)) gy_cap = std::min(gy_cap, 15);
            }
            const int min_nb_gy = static_cast<int>(floor_div_i64(min_neighbor_world, s) - lod_coord.y * 16 - 1);
            const bool submerged_halo = skirt_halo && (col_sample.water_y > h_world) &&
                                        (min_neighbor_world <= std::int64_t(col_sample.water_y) + 1);
            const int surface_skirt_top = submerged_halo ? gy_surf : std::min(gy_surf - 2, min_nb_gy - 2);
            const bool deep_b0_halo = sub_b0_halo && (gy_surf >= 18);
            const int fill_top = deep_b0_halo ? -2 : (skirt_halo ? surface_skirt_top : gy_surf);
            actual_ground_top_gy[cidx(gx, gz)] = skirt_halo ? surface_skirt_top : gy_surf;

            const int gy_hi = std::min(gy_cap, fill_top);
            if (earth_like) {
                EarthColumn col_lod = col_sample.earth;
                col_lod.ground_y = h_world;
                col_lod.water_y = (col_sample.water_y > h_world) ? col_sample.water_y : -32768;

                const bool interior_col = (!skirt_halo && gx >= 0 && gx <= 15 && gz >= 0 && gz <= 15);
                const bool halo_cave_col = (inner_cave_halo_xz && gy_surf >= 4);
                const bool use_3d_cave_grid =
                    (version == TerrainVersion::realistic && level <= 4 &&
                     (interior_col || halo_cave_col) && ensure_cave_grid());
                const bool seal_outer_cave = ((border_mask & lod_cave_outer_seal_flag) != 0u) ||
                                             (level >= 2 && outer_mask != 0u && gy_surf >= 18);
                int outer_edge_dist_xz = 16;
                if (seal_outer_cave) {
                    if (outer_mask & (1u << 0)) outer_edge_dist_xz = std::min(outer_edge_dist_xz, std::max(0, gx));
                    if (outer_mask & (1u << 1)) outer_edge_dist_xz = std::min(outer_edge_dist_xz, std::max(0, 15 - gx));
                    if (outer_mask & (1u << 4)) outer_edge_dist_xz = std::min(outer_edge_dist_xz, std::max(0, gz));
                    if (outer_mask & (1u << 5)) outer_edge_dist_xz = std::min(outer_edge_dist_xz, std::max(0, 15 - gz));
                }

                const bool gentle_turf_cover = (col_lod.slope < 5 && col_sample.water_y <= h_world);
                const int turf_skirt_floor = std::min(gy_surf - 2, surface_skirt_top);

                EarthColumn col_dry = col_lod;
                col_dry.water_y = -32768;

                for (int gy = gy_lo; gy <= gy_hi; ++gy) {
                    const bool use_surface_mat = (gy == gy_surf) || (gentle_turf_cover && gy >= turf_skirt_floor);
                    const std::int64_t wy_true = origin.y + std::int64_t(gy) * s + s / 2;
                    const std::int64_t wy_clamped = std::min<std::int64_t>(wy_true, std::int64_t(h_world));
                    const std::int64_t wy_mat = use_surface_mat ? std::int64_t(h_world) : wy_clamped;

                    Voxel vox = sample_earth_voxel(col_dry, cx, wy_mat, cz, /*surface_hint=*/true, world_seed, version);
                    if (use_3d_cave_grid && vox != air) {
                        // Slightly dilate inner-border cave halo (-4.0) so coarser cave walls always overlap finer shells cleanly!
                        const bool is_y_inner_halo = (level >= 2 && has_inner_sub_seam && gy_surf >= 18) &&
                            ((gy == -1 && (inner_mask & (1u << 2))) || (gy == 16 && (inner_mask & (1u << 3))));
                        double atten_bias = (halo_cave_col || is_y_inner_halo) ? -4.2 : 0.0;
                        if (!halo_cave_col && seal_outer_cave && (std::int64_t(h_world) - wy_clamped) > 176) {
                            int edge_d = outer_edge_dist_xz;
                            if (outer_mask & (1u << 2)) edge_d = std::min(edge_d, std::max(0, gy));
                            if (outer_mask & (1u << 3)) edge_d = std::min(edge_d, std::max(0, 15 - gy));
                            if (edge_d < 4) {
                                atten_bias = double(4 - edge_d) * 18.5; // closes smoothly to solid rock at d=0
                            }
                        }
                        vox = eval_realistic_lod_cave_voxel(cave_grid, col_lod, cx, wy_clamped, cz, vox, atten_bias);
                        if (vox != air && gy < gy_surf && s >= 4 && (std::int64_t(h_world) - wy_clamped) <= 48 &&
                            (col_lod.slope >= 4 || col_lod.biome == Biome::karst)) {
                            const Voxel v_sub = eval_realistic_lod_cave_voxel(
                                cave_grid, col_lod, cx, wy_clamped - s / 2, cz, vox, atten_bias);
                            if (v_sub == air) vox = air;
                        }
                    }
                    if (sub_b0_halo && gy < surface_skirt_top - 2 && ensure_cave_grid()) {
                        vox = air;
                    }
                    padded[pidx(gx, gy, gz)] = vox;
                }
                // Fill rivers, lakes, oceans, and frozen lake ice on LOD 1..7!
                if (col_sample.water_y > h_world) {
                    const int gy_water = static_cast<int>(floor_div_i64(std::int64_t(col_sample.water_y) - origin.y, s));
                    water_surf_gy1[cidx(gx, gz)] = gy_water + 1;
                    water_surf_wy[cidx(gx, gz)] = std::int64_t(col_sample.water_y) + 1;
                    const bool frozen_surface = ((col_sample.earth.flags & 64u) != 0u);
                    const int w_lo = std::max(gy_lo, fill_top + 1);
                    const int w_hi = std::min(gy_cap, gy_water);
                    for (int gy = w_lo; gy <= w_hi; ++gy) {
                        padded[pidx(gx, gy, gz)] = (frozen_surface && gy == gy_water) ? ice : water;
                    }
                }
                // Coherent grove-patch far-horizon forest canopy on LOD 6..7 (1 km .. 6.55 km):
                // contiguous 256-voxel (~25 m) woodland patches merge cleanly under greedy meshing
                // (3.5x fewer quads & VRAM than isolated checkerboard single-cell cubes!).
                const int max_canopy_h = (version == TerrainVersion::realistic) ? 13500 : 235;
                const int max_canopy_slope = (version == TerrainVersion::realistic) ? 8 : 5;
                if (level >= 6 && !skirt_halo && col_sample.water_y <= h_world &&
                    h_world >= -44 && h_world <= max_canopy_h && int(col_sample.earth.slope) < max_canopy_slope &&
                    std::hypot(double(cx), double(cz)) > 125.0) {
                    const Biome bm = col_sample.earth.biome;
                    int density_pct = 0;
                    Voxel leaf_mat = oak_leaves;
                    const std::uint64_t hgrove = mix64(static_cast<std::uint64_t>(wx0 >> 8) ^
                                                       mix64(static_cast<std::uint64_t>(wz0 >> 8) + (0x517cc1b7u ^ world_seed)));
                    const int sp_pick = int((hgrove >> 16) % 10u);
                    switch (bm) {
                    case Biome::taiga:
                        density_pct = 68;
                        leaf_mat = (sp_pick == 0) ? birch_leaves : (sp_pick < 6 ? spruce_leaves : pine_leaves);
                        break;
                    case Biome::forest:
                        density_pct = 70;
                        leaf_mat = (sp_pick < 4) ? oak_leaves : (sp_pick < 7 ? maple_leaves : (sp_pick < 9 ? birch_leaves : spruce_leaves));
                        break;
                    case Biome::birch_grove:
                        density_pct = 64;
                        leaf_mat = (sp_pick < 7) ? birch_leaves : (sp_pick < 9 ? maple_leaves : oak_leaves);
                        break;
                    case Biome::temperate:
                        density_pct = 42;
                        leaf_mat = (sp_pick < 4) ? oak_leaves : (sp_pick < 7 ? birch_leaves : maple_leaves);
                        break;
                    case Biome::wetland:
                        density_pct = 40;
                        leaf_mat = (sp_pick < 5) ? birch_leaves : (sp_pick < 8 ? oak_leaves : spruce_leaves);
                        break;
                    case Biome::karst:
                        density_pct = 38;
                        leaf_mat = (sp_pick < 4) ? oak_leaves : (sp_pick < 7 ? maple_leaves : pine_leaves);
                        break;
                    case Biome::steppe:
                        density_pct = 12;
                        leaf_mat = (sp_pick < 4) ? birch_leaves : pine_leaves;
                        break;
                    case Biome::tundra:
                        density_pct = 14;
                        leaf_mat = spruce_leaves;
                        break;
                    case Biome::alpine:
                        density_pct = (h_world <= (version == TerrainVersion::realistic ? 13200 : 215)) ? 18 : 0;
                        leaf_mat = (sp_pick < 4) ? pine_leaves : spruce_leaves;
                        break;
                    case Biome::tropical_rainforest:
                        density_pct = 82;
                        leaf_mat = (sp_pick < 7) ? jungle_leaves : oak_leaves;
                        break;
                    case Biome::redwood_forest:
                        density_pct = 74;
                        leaf_mat = (sp_pick < 7) ? redwood_leaves : spruce_leaves;
                        break;
                    case Biome::larch_taiga:
                        density_pct = 68;
                        leaf_mat = (sp_pick < 6) ? larch_leaves : (sp_pick < 8 ? spruce_leaves : pine_leaves);
                        break;
                    case Biome::autumn_woodland:
                        density_pct = 70;
                        leaf_mat = (sp_pick < 6) ? maple_leaves : (sp_pick < 8 ? birch_leaves : larch_leaves);
                        break;
                    case Biome::cherry_blossom_grove:
                        density_pct = 62;
                        leaf_mat = (sp_pick < 7) ? cherry_leaves : birch_leaves;
                        break;
                    case Biome::willow_fen:
                        density_pct = 54;
                        leaf_mat = (sp_pick < 7) ? willow_leaves : birch_leaves;
                        break;
                    case Biome::savanna:
                        density_pct = 24;
                        leaf_mat = acacia_leaves;
                        break;
                    case Biome::shrubland:
                        density_pct = 26;
                        leaf_mat = (sp_pick < 5) ? bush_leaves : (sp_pick < 8 ? acacia_leaves : pine_leaves);
                        break;
                    case Biome::oasis:
                        density_pct = 38;
                        leaf_mat = (sp_pick < 7) ? jungle_leaves : acacia_leaves;
                        break;
                    default:
                        density_pct = 0;
                        break;
                    }
                    if (density_pct > 0 && int(hgrove % 100u) < density_pct) {
                        const int gy_canopy = gy_surf + 1;
                        if (gy_canopy >= gy_lo && gy_canopy <= gy_cap && padded[pidx(gx, gy_canopy, gz)] == air) {
                            padded[pidx(gx, gy_canopy, gz)] = leaf_mat;
                        }
                    }
                }
            } else {
                const Biome biome = Biome::temperate;
                for (int gy = gy_lo; gy <= gy_hi; ++gy) {
                    const bool is_surface = (gy == gy_surf);
                    const std::int64_t wy = origin.y + std::int64_t(gy) * s + (s - 1);
                    padded[pidx(gx, gy, gz)] = terrain_ground_voxel(version, biome, h_world, wy, is_surface);
                }
            }
        }
    }
    } // end else (version != TerrainVersion::islands)

    auto is_skirt_halo = [&](int gx, int gy, int gz) noexcept {
        return (gx == -1 && (any_border & (1u << 0))) ||
               (gx == 16 && (any_border & (1u << 1))) ||
               (gy == -1 && (any_border & (1u << 2))) ||
               (gy == 16 && (any_border & (1u << 3))) ||
               (gz == -1 && (any_border & (1u << 4))) ||
               (gz == 16 && (any_border & (1u << 5)));
    };

    // 2. Splat deterministic trees:
    //    - LOD 1 (s = 2): direct O(tree_chunks) OrganicTree splat (zero 8000-way hash probe!)
    //    - LOD 2..5 (s = 4..32): fast zero-allocation multi-lobed DistantTreeSummary envelopes
    if (!nearby_trees.empty() && min_wy <= top_sky) {
        if (level == 1 && version >= TerrainVersion::organic) {
            const std::int64_t nc_x0 = floor_div_i64(origin.x - s, 16);
            const std::int64_t nc_x1 = floor_div_i64(origin.x + 17 * s - 1, 16);
            const std::int64_t nc_y0 = floor_div_i64(origin.y - s, 16);
            const std::int64_t nc_y1 = floor_div_i64(origin.y + 17 * s - 1, 16);
            const std::int64_t nc_z0 = floor_div_i64(origin.z - s, 16);
            const std::int64_t nc_z1 = floor_div_i64(origin.z + 17 * s - 1, 16);

            for (const auto& [tx, tz, summary] : nearby_trees) {
                if (summary.base_y + summary.height + 28 < min_wy || summary.base_y - 8 > max_wy) continue;
                auto tree = cached_world_tree(version, tx, tz, world_seed);
                if (!tree || tree->by_chunk.empty()) continue;
                for (const auto& [tc, blocks] : tree->by_chunk) {
                    if (tc.x < nc_x0 || tc.x > nc_x1 ||
                        tc.y < nc_y0 || tc.y > nc_y1 ||
                        tc.z < nc_z0 || tc.z > nc_z1) {
                        continue;
                    }
                    const std::int64_t base_wx = tc.x * 16 - origin.x;
                    const std::int64_t base_wy = tc.y * 16 - origin.y;
                    const std::int64_t base_wz = tc.z * 16 - origin.z;
                    for (const auto& [bidx, mat] : blocks) {
                        const int lx = int(bidx & 15u);
                        const int lz = int((bidx >> 4) & 15u);
                        const int ly = int((bidx >> 8) & 15u);
                        const auto gx64 = floor_div_i64(base_wx + lx, s);
                        const auto gy64 = floor_div_i64(base_wy + ly, s);
                        const auto gz64 = floor_div_i64(base_wz + lz, s);
                        if (gx64 < -1 || gx64 > 16 || gy64 < -1 || gy64 > 16 || gz64 < -1 || gz64 > 16) continue;
                        const int gx = int(gx64), gy = int(gy64), gz = int(gz64);
                        if (is_skirt_halo(gx, gy, gz)) continue;
                        Voxel& dst = padded[pidx(gx, gy, gz)];
                        if (gy <= ground_surf_gy[cidx(gx, gz)] && dst != air) continue;
                        if (dst == air) {
                            dst = mat;
                        } else if (is_foliage(dst) && !is_foliage(mat)) {
                            dst = mat;
                        }
                    }
                }
            }
        } else {
            for (const auto& [tx, tz, t] : nearby_trees) {
                (void)tx; (void)tz;
                if (t.base_y + t.height + 16 < min_wy || t.base_y - 2 > max_wy) continue;
                if (level >= 6) {
                    if (t.dead || t.leaves == air || t.height < s / 2) continue;
                    const std::int64_t cx_top = t.x + std::int64_t(std::llround(t.lean_x * 0.65));
                    const std::int64_t cz_top = t.z + std::int64_t(std::llround(t.lean_z * 0.65));
                    const auto gx64 = floor_div_i64(cx_top - origin.x, s);
                    const auto gz64 = floor_div_i64(cz_top - origin.z, s);
                    if (gx64 >= -1 && gx64 <= 16 && gz64 >= -1 && gz64 <= 16) {
                        const int gx = int(gx64), gz = int(gz64);
                        const int gy0 = int(std::max<std::int64_t>(-1, floor_div_i64(t.base_y + t.height / 2 - origin.y, s)));
                        const int gy1 = int(std::min<std::int64_t>(16, floor_div_i64(t.base_y + t.height - origin.y, s)));
                        for (int gy = gy0; gy <= gy1; ++gy) {
                            if (!is_skirt_halo(gx, gy, gz) && padded[pidx(gx, gy, gz)] == air) {
                                padded[pidx(gx, gy, gz)] = t.leaves;
                            }
                        }
                    }
                    continue;
                }
                if (t.height < (s * 3) / 4) continue;
                if (t.dead && level >= 4) continue; // leafless single-stem snags below 16m cell width fade out cleanly beyond 1 km
                // Trunk cells (following trunk lean; broken weathered snag limbs on LOD 2..3)
                {
                    const std::int64_t trunk_top = t.dead ? (t.base_y + (t.height * 9) / 10) : (t.base_y + t.height * 2 / 3);
                    const int gy_lo = int(std::max<std::int64_t>(-1, floor_div_i64(t.base_y - origin.y, s)));
                    const int gy_hi = int(std::min<std::int64_t>(16, floor_div_i64(trunk_top - origin.y, s)));
                    for (int gy = gy_lo; gy <= gy_hi; ++gy) {
                        const double wy = double(origin.y + std::int64_t(gy) * s) + 0.5 * double(s);
                        const double tf = std::clamp((wy - double(t.base_y)) / std::max(1.0, double(t.height)), 0.0, 1.0);
                        const auto gx64 = floor_div_i64(std::int64_t(std::llround(double(t.x) + t.lean_x * tf)) - origin.x, s);
                        const auto gz64 = floor_div_i64(std::int64_t(std::llround(double(t.z) + t.lean_z * tf)) - origin.z, s);
                        if (gx64 >= -1 && gx64 <= 16 && gz64 >= -1 && gz64 <= 16) {
                            const int gx = int(gx64), gz = int(gz64);
                            if (!is_skirt_halo(gx, gy, gz) && padded[pidx(gx, gy, gz)] == air)
                                padded[pidx(gx, gy, gz)] = t.bark;
                        }
                    }
                    if (t.dead && (level == 2 || level == 3) && t.crown_radius >= double(s) * 0.85) {
                        const std::uint64_t dseed = mix64(static_cast<std::uint64_t>(t.x) ^ mix64(static_cast<std::uint64_t>(t.z) + 0xDEADULL));
                        const int limb_reach = (t.crown_radius >= double(s) * 1.85) ? 2 : 1;
                        for (int bi = 0; bi < 3; ++bi) {
                            const double hf = 0.42 + 0.21 * double(bi);
                            const double wy_b = double(t.base_y) + double(t.height) * hf;
                            const auto gy_b64 = floor_div_i64(std::int64_t(std::llround(wy_b)) - origin.y, s);
                            if (gy_b64 < -1 || gy_b64 > 16) continue;
                            const double ang = double((dseed >> (bi * 11)) & 1023u) * (6.283185307179586 / 1024.0) + bi * 2.25;
                            const double ca = std::cos(ang), sa = std::sin(ang);
                            const int reach = (bi == 2) ? 1 : limb_reach;
                            for (int st = 1; st <= reach; ++st) {
                                const auto bx64 = floor_div_i64(
                                    std::int64_t(std::llround(double(t.x) + t.lean_x * hf + ca * double(st * s))) - origin.x, s);
                                const auto bz64 = floor_div_i64(
                                    std::int64_t(std::llround(double(t.z) + t.lean_z * hf + sa * double(st * s))) - origin.z, s);
                                if (bx64 >= -1 && bx64 <= 16 && bz64 >= -1 && bz64 <= 16) {
                                    const int gx = int(bx64), gy = int(gy_b64), gz = int(bz64);
                                    if (!is_skirt_halo(gx, gy, gz) && padded[pidx(gx, gy, gz)] == air)
                                        padded[pidx(gx, gy, gz)] = t.bark;
                                }
                            }
                        }
                    }
                }
                if (t.dead || t.leaves == air) continue;
                // Multi-lobed broadleaf / whorled conifer crown volume for natural silhouettes
                const std::uint64_t tree_seed = mix64(static_cast<std::uint64_t>(t.x) ^ mix64(static_cast<std::uint64_t>(t.z) + 911));
                const double phase_a = double(tree_seed & 1023u) * (6.283185307179586 / 1024.0);
                const double phase_b = double((tree_seed >> 10) & 1023u) * (6.283185307179586 / 1024.0);
                const double pad_r = t.crown_radius + 0.35 * double(s);
                const double bound_r = pad_r * 1.15 + std::max(std::abs(t.lean_x), std::abs(t.lean_z));
                const int gx_lo = int(std::max<std::int64_t>(-1, floor_div_i64(std::int64_t(std::floor(double(t.x) - bound_r)) - origin.x, s)));
                const int gx_hi = int(std::min<std::int64_t>(16, floor_div_i64(std::int64_t(std::ceil(double(t.x) + bound_r)) - origin.x, s)));
                const int gz_lo = int(std::max<std::int64_t>(-1, floor_div_i64(std::int64_t(std::floor(double(t.z) - bound_r)) - origin.z, s)));
                const int gz_hi = int(std::min<std::int64_t>(16, floor_div_i64(std::int64_t(std::ceil(double(t.z) + bound_r)) - origin.z, s)));
                const std::int64_t crown_y0 = t.base_y + t.crown_start;
                const std::int64_t crown_y1 = t.base_y + t.height + 3;
                const int gy_lo = int(std::max<std::int64_t>(-1, floor_div_i64(crown_y0 - origin.y, s)));
                const int gy_hi = int(std::min<std::int64_t>(16, floor_div_i64(crown_y1 - origin.y, s)));
                const double crown_span = std::max(1.0, double(crown_y1 - crown_y0));
                const double cy_mid = 0.5 * double(crown_y0 + crown_y1);
                const double ry = 0.5 * crown_span + 0.35 * double(s);
                for (int gy = gy_lo; gy <= gy_hi; ++gy) {
                    const double wy = double(origin.y + std::int64_t(gy) * s) + 0.5 * double(s);
                    const double lean_f = std::clamp((wy - double(t.base_y)) / std::max(1.0, double(t.height)), 0.0, 1.0);
                    const double cx_tree = double(t.x) + t.lean_x * lean_f;
                    const double cz_tree = double(t.z) + t.lean_z * lean_f;
                    for (int gz = gz_lo; gz <= gz_hi; ++gz) {
                        const double dz = double(origin.z + std::int64_t(gz) * s) + 0.5 * double(s) - cz_tree;
                        for (int gx = gx_lo; gx <= gx_hi; ++gx) {
                            if (is_skirt_halo(gx, gy, gz)) continue;
                            Voxel& dst = padded[pidx(gx, gy, gz)];
                            if (gy <= ground_surf_gy[cidx(gx, gz)] && dst != air) continue;
                            const double dx = double(origin.x + std::int64_t(gx) * s) + 0.5 * double(s) - cx_tree;
                            bool inside = false;
                            if (t.conical) {
                                const double frac = std::clamp((double(crown_y1) - wy) / crown_span, 0.0, 1.0);
                                const double whorl = (level <= 4) ? (0.92 + 0.14 * std::sin(wy * 0.45 + phase_a)) : 1.0;
                                const double rad = (1.8 + t.crown_radius * frac * whorl) + 0.30 * double(s);
                                inside = (dx * dx + dz * dz <= rad * rad);
                            } else {
                                const double dy = (wy - cy_mid) / ry;
                                const double horiz_len = std::sqrt(dx * dx + dz * dz);
                                double lobe = 1.0;
                                if (level <= 4 && horiz_len > 0.5) {
                                    const double ca = dx / horiz_len, sa = dz / horiz_len;
                                    // Chebyshev 3-lobe + 2-lobe harmonic without atan2!
                                    const double c3 = ca * (4.0 * ca * ca - 3.0);
                                    const double s3 = sa * (3.0 - 4.0 * sa * sa);
                                    const double c2 = ca * ca - sa * sa;
                                    lobe = 0.90 + 0.14 * (c3 * std::cos(phase_a) + s3 * std::sin(phase_a))
                                                + 0.08 * c2 * std::cos(wy * 0.18 + phase_b);
                                }
                                const double eff_r = pad_r * lobe;
                                const double nx = dx / eff_r, nz = dz / eff_r;
                                inside = (nx * nx + dy * dy + nz * nz <= 1.0);
                            }
                            if (inside && (dst == air || is_wood_or_bark(dst))) dst = t.leaves;
                        }
                    }
                }
            }
        }
    }

    // 2b. Splat deterministic branching bushes on LOD 1 (s = 2) in realistic worlds so near shrubland transitions seamlessly.
    if (level == 1 && version == TerrainVersion::realistic && min_wy <= top_sky) {
        const std::int64_t nc_x0 = floor_div_i64(origin.x - s, 16);
        const std::int64_t nc_x1 = floor_div_i64(origin.x + 17 * s - 1, 16);
        const std::int64_t nc_y0 = floor_div_i64(origin.y - s, 16);
        const std::int64_t nc_y1 = floor_div_i64(origin.y + 17 * s - 1, 16);
        const std::int64_t nc_z0 = floor_div_i64(origin.z - s, 16);
        const std::int64_t nc_z1 = floor_div_i64(origin.z + 17 * s - 1, 16);
        const std::int64_t bx0 = floor_div_i64(origin.x - 16, bush_grid_step);
        const std::int64_t bx1 = floor_div_i64(origin.x + 17 * s + 16, bush_grid_step);
        const std::int64_t bz0 = floor_div_i64(origin.z - 16, bush_grid_step);
        const std::int64_t bz1 = floor_div_i64(origin.z + 17 * s + 16, bush_grid_step);
        for (std::int64_t bz = bz0; bz <= bz1; ++bz) {
            for (std::int64_t bx = bx0; bx <= bx1; ++bx) {
                const auto bsum = describe_world_bush(version, bx, bz, world_seed);
                if (!bsum.valid || bsum.base_y + bsum.height + 6 < min_wy || bsum.base_y - 4 > max_wy) continue;
                auto bush = cached_world_bush(version, bx, bz, world_seed);
                if (!bush || bush->by_chunk.empty()) continue;
                for (const auto& [bc, blocks] : bush->by_chunk) {
                    if (bc.x < nc_x0 || bc.x > nc_x1 ||
                        bc.y < nc_y0 || bc.y > nc_y1 ||
                        bc.z < nc_z0 || bc.z > nc_z1) continue;
                    const std::int64_t base_wx = bc.x * 16 - origin.x;
                    const std::int64_t base_wy = bc.y * 16 - origin.y;
                    const std::int64_t base_wz = bc.z * 16 - origin.z;
                    for (const auto& [bidx, mat] : blocks) {
                        const int lx = int(bidx & 15u);
                        const int lz = int((bidx >> 4) & 15u);
                        const int ly = int((bidx >> 8) & 15u);
                        const auto gx64 = floor_div_i64(base_wx + lx, s);
                        const auto gy64 = floor_div_i64(base_wy + ly, s);
                        const auto gz64 = floor_div_i64(base_wz + lz, s);
                        if (gx64 < -1 || gx64 > 16 || gy64 < -1 || gy64 > 16 || gz64 < -1 || gz64 > 16) continue;
                        const int gx = int(gx64), gy = int(gy64), gz = int(gz64);
                        if (is_skirt_halo(gx, gy, gz)) continue;
                        Voxel& dst = padded[pidx(gx, gy, gz)];
                        if (gy <= ground_surf_gy[cidx(gx, gz)] && dst != air) continue;
                        if (dst == air) dst = mat;
                    }
                }
            }
        }
    }

    // 3. Overlay any player/server modified chunks (revision > 0).
    if (edit_sig != 0 && edits) {
        const std::int64_t min_cx = floor_div_i64(origin.x - s, 16);
        const std::int64_t max_cx = floor_div_i64(origin.x + 17 * s - 1, 16);
        const std::int64_t min_cy = floor_div_i64(origin.y - s, 16);
        const std::int64_t max_cy = floor_div_i64(origin.y + 17 * s - 1, 16);
        const std::int64_t min_cz = floor_div_i64(origin.z - s, 16);
        const std::int64_t max_cz = floor_div_i64(origin.z + 17 * s - 1, 16);
        for (const auto& entry : edits->entries()) {
            if (!entry.chunk) continue;
            const Vec3 ec = entry.coord;
            if (ec.x < min_cx || ec.x > max_cx ||
                ec.y < min_cy || ec.y > max_cy ||
                ec.z < min_cz || ec.z > max_cz) continue;
            if (s <= 16) {
                const int cells_per_chunk = int(16 / s);
                const int sub = int(s);
                const int threshold = std::max(1, (sub * sub) / 2);
                for (int lz = 0; lz < cells_per_chunk; ++lz) {
                    const std::int64_t wz = ec.z * 16 + std::int64_t(lz) * s;
                    const auto gz64 = floor_div_i64(wz - origin.z, s);
                    if (gz64 < -1 || gz64 > 16) continue;
                    for (int ly = 0; ly < cells_per_chunk; ++ly) {
                        const std::int64_t wy = ec.y * 16 + std::int64_t(ly) * s;
                        const auto gy64 = floor_div_i64(wy - origin.y, s);
                        if (gy64 < -1 || gy64 > 16) continue;
                        for (int lx = 0; lx < cells_per_chunk; ++lx) {
                            const std::int64_t wx = ec.x * 16 + std::int64_t(lx) * s;
                            const auto gx64 = floor_div_i64(wx - origin.x, s);
                            if (gx64 < -1 || gx64 > 16) continue;
                            const int gx = int(gx64), gy = int(gy64), gz = int(gz64);
                            if (is_skirt_halo(gx, gy, gz)) continue;
                            if (entry.chunk->empty) {
                                padded[pidx(gx, gy, gz)] = air;
                                continue;
                            }
                            int solid_count = 0;
                            Voxel chosen = air;
                            for (int dy = sub - 1; dy >= 0; --dy) {
                                for (int dz = 0; dz < sub; ++dz) {
                                    for (int dx = 0; dx < sub; ++dx) {
                                        const Voxel v = entry.chunk->blocks[index(lx * sub + dx, ly * sub + dy, lz * sub + dz)];
                                        if (v != air) {
                                            ++solid_count;
                                            if (chosen == air || (v >= red_lamp && v <= blue_lamp)) chosen = v;
                                        }
                                    }
                                }
                            }
                            padded[pidx(gx, gy, gz)] = (solid_count >= threshold) ? chosen : Voxel(air);
                        }
                    }
                }
            } else if (!entry.chunk->empty) {
                const auto gx64 = floor_div_i64(ec.x * 16 - origin.x, s);
                const auto gy64 = floor_div_i64(ec.y * 16 - origin.y, s);
                const auto gz64 = floor_div_i64(ec.z * 16 - origin.z, s);
                if (gx64 >= -1 && gx64 <= 16 && gy64 >= -1 && gy64 <= 16 && gz64 >= -1 && gz64 <= 16) {
                    const int gx = int(gx64), gy = int(gy64), gz = int(gz64);
                    if (!is_skirt_halo(gx, gy, gz)) {
                        for (int i = int(chunk_volume) - 1; i >= 0; --i) {
                            if (entry.chunk->blocks[std::size_t(i)] != air) {
                                padded[pidx(gx, gy, gz)] = entry.chunk->blocks[std::size_t(i)];
                                break;
                            }
                        }
                    }
                }
            }
        }
    }

    // 4. Quick check whether [0..15]^3 has any non-air cells and compute column tops for skylight.
    Chunk cells{};
    bool any_non_air = false;
    bool any_transparent_in_padded = false;
    for (int y = 0; y < 16; ++y) {
        for (int z = 0; z < 16; ++z) {
            for (int x = 0; x < 16; ++x) {
                const Voxel v = padded[pidx(x, y, z)];
                cells[index(x, y, z)] = v;
                if (v != air) any_non_air = true;
            }
        }
    }
    if (!any_non_air) return {};
    for (Voxel v : padded) {
        if (v == air || v == water) { any_transparent_in_padded = true; break; }
    }
    if (!any_transparent_in_padded) return {};

    // Use actual_ground_top_gy (which reflects dug skirt halos!) so skirt faces receive
    // full surface daylight (15) or filtered canopy light (9) instead of underground cave darkness!
    std::array<int, 18 * 18> solid_top{};
    std::array<int, 18 * 18> foliage_top{};
    solid_top.fill(-1000);
    foliage_top.fill(-1000);
    for (int gz = -1; gz <= 16; ++gz) {
        for (int gx = -1; gx <= 16; ++gx) {
            int s_top = actual_ground_top_gy[cidx(gx, gz)];
            int f_top = -1000;
            for (int gy = 16; gy >= -1; --gy) {
                const Voxel v = padded[pidx(gx, gy, gz)];
                if (v == air) continue;
                if (is_foliage(v) || v == water) {
                    if (f_top == -1000) f_top = gy;
                } else {
                    s_top = std::max(s_top, gy);
                    break;
                }
            }
            solid_top[cidx(gx, gz)] = s_top;
            foliage_top[cidx(gx, gz)] = f_top;
        }
    }

    // Mark columns shaded by tree crowns situated in the LOD chunk directly above this one.
    if (!nearby_trees.empty() && origin.y + 16 * s <= top_sky) {
        for (const auto& [tx, tz, t] : nearby_trees) {
            (void)tx; (void)tz;
            if (t.dead || t.leaves == air) continue;
            const int crown_top_gy = int(floor_div_i64(t.base_y + t.height - origin.y, s));
            if (crown_top_gy <= 16) continue;
            const double r = t.crown_radius * 0.85;
            const int gx_lo = int(std::max<std::int64_t>(-1, floor_div_i64(std::int64_t(std::floor(double(t.x) - r)) - origin.x, s)));
            const int gx_hi = int(std::min<std::int64_t>(16, floor_div_i64(std::int64_t(std::ceil(double(t.x) + r)) - origin.x, s)));
            const int gz_lo = int(std::max<std::int64_t>(-1, floor_div_i64(std::int64_t(std::floor(double(t.z) - r)) - origin.z, s)));
            const int gz_hi = int(std::min<std::int64_t>(16, floor_div_i64(std::int64_t(std::ceil(double(t.z) + r)) - origin.z, s)));
            for (int gz = gz_lo; gz <= gz_hi; ++gz) {
                const double dz = double(origin.z + std::int64_t(gz) * s) + 0.5 * double(s) - double(t.z);
                for (int gx = gx_lo; gx <= gx_hi; ++gx) {
                    const double dx = double(origin.x + std::int64_t(gx) * s) + 0.5 * double(s) - double(t.x);
                    if (dx * dx + dz * dz <= r * r)
                        foliage_top[cidx(gx, gz)] = std::max(foliage_top[cidx(gx, gz)], crown_top_gy);
                }
            }
        }
    }

    auto outside = [&](Vec3 p) noexcept -> Voxel {
        const int gx = std::clamp(int(p.x), -1, 16);
        const int gy = std::clamp(int(p.y), -1, 16);
        const int gz = std::clamp(int(p.z), -1, 16);
        return padded[pidx(gx, gy, gz)];
    };

    auto face_level = [&](Vec3 p) noexcept -> std::uint32_t {
        const int gx = std::clamp(int(p.x), -1, 16);
        const int gy = int(p.y);
        const int gz = std::clamp(int(p.z), -1, 16);
        const int s_top = solid_top[cidx(gx, gz)];
        const int f_top = foliage_top[cidx(gx, gz)];
        if (gy <= s_top) {
            // Check whether a solid rock roof sits overhead (deep cavern or carved LOD cliff cave portal!)
            bool rock_roof_overhead = false;
            const int surf_gy = ground_surf_gy[cidx(gx, gz)];
            if (surf_gy > 16) {
                rock_roof_overhead = true;
            } else if (gx >= 0 && gx <= 15 && gz >= 0 && gz <= 15 && gy < surf_gy) {
                const int hi_chk = std::min(16, surf_gy);
                for (int ry = std::max(0, gy + 1); ry <= hi_chk; ++ry) {
                    const Voxel rv = padded[pidx(gx, ry, gz)];
                    if (is_solid_material(rv) && !is_foliage(rv)) {
                        rock_roof_overhead = true;
                        break;
                    }
                }
            }
            for (auto [dx, dz] : std::array<std::pair<int, int>, 4>{{{-1, 0}, {1, 0}, {0, -1}, {0, 1}}}) {
                const int nx = std::clamp(gx + dx, -1, 16);
                const int nz = std::clamp(gz + dz, -1, 16);
                if (gy > solid_top[cidx(nx, nz)] && ground_surf_gy[cidx(nx, nz)] <= 16) {
                    return rock_roof_overhead ? 5u : 10u;
                }
            }
            return rock_roof_overhead ? 2u : 6u;
        }
        if (gy <= f_top) {
            for (auto [dx, dz] : std::array<std::pair<int, int>, 4>{{{-1, 0}, {1, 0}, {0, -1}, {0, 1}}}) {
                const int nx = std::clamp(gx + dx, -1, 16);
                const int nz = std::clamp(gz + dz, -1, 16);
                if (gy > foliage_top[cidx(nx, nz)] && gy > solid_top[cidx(nx, nz)]) return 11u;
            }
            return 9u;
        }
        return 15u;
    };

    if constexpr (!Smooth) {
        auto quads = mesh_chunk_fast(cells, outside, true, face_level);
        const int scale = int(s);
        for (auto& q : quads) {
            int exact_water_top_y = -999999;
            if (earth_like && (q.material == water || q.material == ice)) {
                int probe_gx = std::clamp(q.corners[0].x, 0, 15);
                int probe_gz = std::clamp(q.corners[0].z, 0, 15);
                if (q.axis == 0 && q.direction > 0) probe_gx = std::clamp(q.corners[0].x - 1, 0, 15);
                if (q.axis == 2 && q.direction > 0) probe_gz = std::clamp(q.corners[0].z - 1, 0, 15);
                const int w_gy1 = water_surf_gy1[cidx(probe_gx, probe_gz)];
                if (w_gy1 > -9999) {
                    int max_qy = -9999;
                    for (const auto& pt : q.corners) max_qy = std::max(max_qy, pt.y);
                    if (max_qy == w_gy1) {
                        exact_water_top_y = static_cast<int>(water_surf_wy[cidx(probe_gx, probe_gz)] - origin.y);
                    }
                }
            }

            const bool on_border_plane =
                (!is_foliage(q.material) && !is_wood_or_bark(q.material) && q.material != water && exact_water_top_y == -999999) &&
                ((q.axis == 0 && q.direction == -1 && q.corners[0].x == 0  && (any_border & (1u << 0))) ||
                 (q.axis == 0 && q.direction == +1 && q.corners[0].x == 16 && (any_border & (1u << 1))) ||
                 (q.axis == 1 && q.direction == -1 && q.corners[0].y == 0  && (any_border & (1u << 2))) ||
                 (q.axis == 1 && q.direction == +1 && q.corners[0].y == 16 && (any_border & (1u << 3))) ||
                 (q.axis == 2 && q.direction == -1 && q.corners[0].z == 0  && (any_border & (1u << 4))) ||
                 (q.axis == 2 && q.direction == +1 && q.corners[0].z == 16 && (any_border & (1u << 5))));
            if (on_border_plane) {
                bool is_deep_subterranean_cap = false;
                if (earth_like) {
                    int max_qy = 0;
                    int min_cx = 16, max_cx = 0, min_cz = 16, max_cz = 0;
                    for (const auto& pt : q.corners) {
                        max_qy = std::max(max_qy, pt.y);
                        min_cx = std::min(min_cx, std::clamp(pt.x, 0, 15));
                        max_cx = std::max(max_cx, std::clamp(pt.x - 1, 0, 15));
                        min_cz = std::min(min_cz, std::clamp(pt.z, 0, 15));
                        max_cz = std::max(max_cz, std::clamp(pt.z - 1, 0, 15));
                    }
                    const int surf_a = ground_surf_gy[cidx(min_cx, min_cz)];
                    const int surf_b = ground_surf_gy[cidx(max_cx, max_cz)];
                    if (max_qy <= std::min(surf_a, surf_b) - 2) {
                        is_deep_subterranean_cap = true;
                    }
                }
                if (is_deep_subterranean_cap) {
                    q.ambient = {1, 1, 1, 1};
                    q.light_key = (q.light_key & ~15u);
                } else {
                    q.ambient = {3, 3, 3, 3};
                    if ((q.light_key & 15u) < 11u) {
                        q.light_key = (q.light_key & ~15u) | 12u;
                    }
                    q.light_key |= lod_seam_skirt_flag;
                }
            }
            int min_scaled_y = 0x7fffffff;
            for (auto& pt : q.corners) {
                pt.x *= scale;
                pt.y *= scale;
                pt.z *= scale;
                min_scaled_y = std::min(min_scaled_y, pt.y);
            }
            if (exact_water_top_y != -999999) {
                if (q.axis == 1 && q.direction == +1) {
                    for (auto& pt : q.corners) pt.y = exact_water_top_y;
                } else if (q.axis != 1) {
                    const int safe_top = std::max(min_scaled_y + 1, exact_water_top_y);
                    for (auto& pt : q.corners) {
                        if (pt.y > safe_top) pt.y = safe_top;
                    }
                }
            }
        }
        return quads;
    } else {
        auto squads = mesh_chunk_smooth(cells, outside, face_level, any_border);
        const float scale_f = float(s);
        for (auto& sq : squads) {
            float exact_water_top_y = -1.0e9f;
            if (earth_like && (sq.material == water || sq.material == ice)) {
                int probe_gx = std::clamp(int(std::floor(sq.verts[0].x + 0.01f)), 0, 15);
                int probe_gz = std::clamp(int(std::floor(sq.verts[0].z + 0.01f)), 0, 15);
                if (sq.axis == 0 && sq.direction > 0) probe_gx = std::clamp(int(std::floor(sq.verts[0].x - 0.99f)), 0, 15);
                if (sq.axis == 2 && sq.direction > 0) probe_gz = std::clamp(int(std::floor(sq.verts[0].z - 0.99f)), 0, 15);
                const int w_gy1 = water_surf_gy1[cidx(probe_gx, probe_gz)];
                if (w_gy1 > -9999) {
                    float max_qy = -9999.0f;
                    for (const auto& vt : sq.verts) max_qy = std::max(max_qy, vt.y);
                    if (std::abs(max_qy - float(w_gy1)) <= 0.65f) {
                        exact_water_top_y = float(water_surf_wy[cidx(probe_gx, probe_gz)] - origin.y);
                    }
                }
            }

            const bool on_border_plane =
                (!is_foliage(sq.material) && !is_wood_or_bark(sq.material) && sq.material != water && exact_water_top_y < -9.0e8f) &&
                ((sq.axis == 0 && sq.direction == -1 && std::abs(sq.verts[0].x) < 1e-3f       && (any_border & (1u << 0))) ||
                 (sq.axis == 0 && sq.direction == +1 && std::abs(sq.verts[0].x - 16.0f) < 1e-3f && (any_border & (1u << 1))) ||
                 (sq.axis == 1 && sq.direction == -1 && std::abs(sq.verts[0].y) < 1e-3f       && (any_border & (1u << 2))) ||
                 (sq.axis == 1 && sq.direction == +1 && std::abs(sq.verts[0].y - 16.0f) < 1e-3f && (any_border & (1u << 3))) ||
                 (sq.axis == 2 && sq.direction == -1 && std::abs(sq.verts[0].z) < 1e-3f       && (any_border & (1u << 4))) ||
                 (sq.axis == 2 && sq.direction == +1 && std::abs(sq.verts[0].z - 16.0f) < 1e-3f && (any_border & (1u << 5))));
            if (on_border_plane) {
                bool is_deep_subterranean_cap = false;
                if (earth_like) {
                    int max_qy = 0;
                    int min_cx = 16, max_cx = 0, min_cz = 16, max_cz = 0;
                    for (const auto& vt : sq.verts) {
                        max_qy = std::max(max_qy, int(std::round(vt.y)));
                        min_cx = std::min(min_cx, std::clamp(int(std::floor(vt.x)), 0, 15));
                        max_cx = std::max(max_cx, std::clamp(int(std::floor(vt.x - 0.5f)), 0, 15));
                        min_cz = std::min(min_cz, std::clamp(int(std::floor(vt.z)), 0, 15));
                        max_cz = std::max(max_cz, std::clamp(int(std::floor(vt.z - 0.5f)), 0, 15));
                    }
                    const int surf_a = ground_surf_gy[cidx(min_cx, min_cz)];
                    const int surf_b = ground_surf_gy[cidx(max_cx, max_cz)];
                    if (max_qy <= std::min(surf_a, surf_b) - 2) {
                        is_deep_subterranean_cap = true;
                    }
                }
                if (is_deep_subterranean_cap) {
                    for (auto& vt : sq.verts) vt.ao = 0.55f;
                    sq.light_key = (sq.light_key & ~15u);
                } else {
                    for (auto& vt : sq.verts) vt.ao = 1.0f;
                    if ((sq.light_key & 15u) < 11u) {
                        sq.light_key = (sq.light_key & ~15u) | 12u;
                    }
                    sq.light_key |= lod_seam_skirt_flag;
                }
            }

            float min_scaled_y = 1.0e30f;
            for (auto& vt : sq.verts) {
                vt.x *= scale_f;
                vt.y *= scale_f;
                vt.z *= scale_f;
                min_scaled_y = std::min(min_scaled_y, vt.y);
            }
            if (exact_water_top_y > -9.0e8f) {
                if (sq.axis == 1 && sq.direction == +1) {
                    for (auto& vt : sq.verts) vt.y = exact_water_top_y;
                } else if (sq.axis != 1) {
                    const float safe_top = std::max(min_scaled_y + 1.0f, exact_water_top_y);
                    for (auto& vt : sq.verts) {
                        if (vt.y > safe_top) vt.y = safe_top;
                    }
                }
            }
        }
        return squads;
    }
}
} // namespace

std::vector<MeshQuad> build_lod_mesh(TerrainVersion version, int level, Vec3 lod_coord,
                                     std::uint16_t border_mask, const LodEditSnapshot* edits,
                                     std::uint64_t world_seed) {
    return build_lod_mesh_impl<false>(version, level, lod_coord, border_mask, edits, world_seed);
}

std::vector<SmoothQuad> build_lod_mesh_smooth(TerrainVersion version, int level, Vec3 lod_coord,
                                              std::uint16_t border_mask, const LodEditSnapshot* edits,
                                              std::uint64_t world_seed) {
    return build_lod_mesh_impl<true>(version, level, lod_coord, border_mask, edits, world_seed);
}

} // namespace voxgie
