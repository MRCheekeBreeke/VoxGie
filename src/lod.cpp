#include "voxgie/lod.hpp"
#include "voxgie/settings.hpp"
#include <algorithm>
#include <cmath>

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
    return v == oak_bark || v == oak_wood ||
           v == spruce_bark || v == spruce_wood ||
           v == pine_bark || v == pine_wood ||
           v == birch_bark || v == birch_wood ||
           v == maple_bark || v == maple_wood;
}

} // namespace

LodLayout LodLayout::compute(Vec3 centre_chunk, int native_radius, int total_radius) noexcept {
    LodLayout out{};
    out.centre = centre_chunk;
    out.native_radius = std::clamp(native_radius, 3, max_effective_distance);
    out.total_radius = std::max(out.native_radius, std::min(total_radius, 2048));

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
    // B_0 stays strictly inside the streamed [centre - R0, centre + R0 + 1) cube
    // while snapping its faces to multiples of 2 so LOD 1 (2x2x2) tiles cleanly.
    out.boxes[0] = clip_world_box({
        align_up_i64(centre_chunk.x - out.native_radius, 2),
        align_up_i64(centre_chunk.y - out.native_radius, 2),
        align_up_i64(centre_chunk.z - out.native_radius, 2),
        align_down_i64(centre_chunk.x + out.native_radius + 1, 2),
        align_down_i64(centre_chunk.y + out.native_radius + 1, 2),
        align_down_i64(centre_chunk.z + out.native_radius + 1, 2)
    });

    constexpr std::array<int, max_lod_level + 1> min_ring_radii = {0, 32, 64, 128, 256, 512, 2048};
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

std::uint8_t LodLayout::border_mask(int level, Vec3 lod_coord) const noexcept {
    if (!enabled || level < 1 || level > max_level) return 0;
    const std::int64_t g = std::int64_t{1} << level;
    const auto& inner = boxes[level - 1];
    const auto& outer = boxes[level];
    auto crosses_ring = [&](Vec3 n) noexcept {
        const Vec3 probe{n.x * g, n.y * g, n.z * g};
        if (inner.contains_chunk(probe)) return true;
        if (level < max_level && !outer.contains_chunk(probe)) return true;
        return false;
    };
    std::uint8_t mask = 0;
    if (crosses_ring({lod_coord.x - 1, lod_coord.y, lod_coord.z})) mask |= 1u << 0;
    if (crosses_ring({lod_coord.x + 1, lod_coord.y, lod_coord.z})) mask |= 1u << 1;
    if (crosses_ring({lod_coord.x, lod_coord.y - 1, lod_coord.z})) mask |= 1u << 2;
    if (crosses_ring({lod_coord.x, lod_coord.y + 1, lod_coord.z})) mask |= 1u << 3;
    if (crosses_ring({lod_coord.x, lod_coord.y, lod_coord.z - 1})) mask |= 1u << 4;
    if (crosses_ring({lod_coord.x, lod_coord.y, lod_coord.z + 1})) mask |= 1u << 5;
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
            // Halo of +/- 1 native chunk in each axis can affect padded [-1..16] cells.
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

std::vector<LodTarget> build_lod_targets(const LodLayout& layout, TerrainVersion version,
                                         const LodEditSnapshot* edits) {
    std::vector<LodTarget> result;
    if (!layout.enabled || layout.max_level <= 0) return result;

    const std::int64_t surf_min_wy = (version == TerrainVersion::legacy) ? -48 : -80;
    const std::int64_t surf_max_wy = (version == TerrainVersion::legacy) ? 32 : 176;
    const double cx_world = double(layout.centre.x) * 16.0 + 8.0;
    const double cy_world = double(layout.centre.y) * 16.0 + 8.0;
    const double cz_world = double(layout.centre.z) * 16.0 + 8.0;

    struct RankedTarget {
        double dist2;
        LodTarget target;
    };
    std::vector<RankedTarget> level_items;

    for (int level = 1; level <= layout.max_level; ++level) {
        level_items.clear();
        const std::int64_t g = std::int64_t{1} << level;
        const std::int64_t s = g;
        const std::int64_t cell_world = 16 * s;
        const auto& outer = layout.boxes[level];
        const auto& inner = layout.boxes[level - 1];
        if (outer.empty()) continue;

        const std::int64_t lx0 = outer.x0 / g, lx1 = outer.x1 / g;
        const std::int64_t ly0 = outer.y0 / g, ly1 = outer.y1 / g;
        const std::int64_t lz0 = outer.z0 / g, lz1 = outer.z1 / g;

        const std::int64_t band_ly0 = std::max(ly0, floor_div_i64(surf_min_wy - s, cell_world));
        const std::int64_t band_ly1 = std::min(ly1 - 1, floor_div_i64(surf_max_wy + s, cell_world));

        // Outermost ring is radially clipped to a smooth horizon circle; inner rings
        // must keep their full aligned box so the coarser outer ring has no corner gaps.
        const double max_horiz_r = double(layout.total_radius * 16) + double(cell_world) * 1.5;
        const double max_horiz_r2 = max_horiz_r * max_horiz_r;

        for (std::int64_t ly = band_ly0; ly <= band_ly1; ++ly) {
            for (std::int64_t lz = lz0; lz < lz1; ++lz) {
                for (std::int64_t lx = lx0; lx < lx1; ++lx) {
                    const Vec3 probe{lx * g, ly * g, lz * g};
                    if (inner.contains_chunk(probe)) continue;
                    const double wx = (double(lx) + 0.5) * double(cell_world) - cx_world;
                    const double wy = (double(ly) + 0.5) * double(cell_world) - cy_world;
                    const double wz = (double(lz) + 0.5) * double(cell_world) - cz_world;
                    const double horiz_d2 = wx * wx + wz * wz;
                    if (level == layout.max_level && horiz_d2 > max_horiz_r2) continue;
                    const Vec3 coord{lx, ly, lz};
                    level_items.push_back({horiz_d2 + wy * wy * 0.25, LodTarget{LodCell{level, coord}, layout.border_mask(level, coord)}});
                }
            }
        }

        // Include any out-of-band cells containing edited chunks (e.g. sky towers or deep mines).
        if (edits && !edits->empty()) {
            for (const auto& e : edits->entries()) {
                const std::int64_t lx = floor_div_i64(e.coord.x, g);
                const std::int64_t ly = floor_div_i64(e.coord.y, g);
                const std::int64_t lz = floor_div_i64(e.coord.z, g);
                if (ly >= band_ly0 && ly <= band_ly1) continue;
                if (lx < lx0 || lx >= lx1 || ly < ly0 || ly >= ly1 || lz < lz0 || lz >= lz1) continue;
                if (inner.contains_chunk({lx * g, ly * g, lz * g})) continue;
                const Vec3 coord{lx, ly, lz};
                const bool exists = std::any_of(level_items.begin(), level_items.end(), [&](const RankedTarget& r) {
                    return r.target.cell.coord == coord;
                });
                if (!exists) {
                    const double wx = (double(lx) + 0.5) * double(cell_world) - cx_world;
                    const double wy = (double(ly) + 0.5) * double(cell_world) - cy_world;
                    const double wz = (double(lz) + 0.5) * double(cell_world) - cz_world;
                    if (level == layout.max_level && wx * wx + wz * wz > max_horiz_r2) continue;
                    level_items.push_back({wx * wx + wz * wz + wy * wy * 0.25, LodTarget{LodCell{level, coord}, layout.border_mask(level, coord)}});
                }
            }
        }

        std::sort(level_items.begin(), level_items.end(), [](const RankedTarget& a, const RankedTarget& b) {
            if (a.dist2 != b.dist2) return a.dist2 < b.dist2;
            if (a.target.cell.coord.y != b.target.cell.coord.y) return a.target.cell.coord.y < b.target.cell.coord.y;
            if (a.target.cell.coord.z != b.target.cell.coord.z) return a.target.cell.coord.z < b.target.cell.coord.z;
            return a.target.cell.coord.x < b.target.cell.coord.x;
        });
        for (const auto& item : level_items) result.push_back(item.target);
    }
    return result;
}

std::vector<MeshQuad> build_lod_mesh(TerrainVersion version, int level, Vec3 lod_coord,
                                     std::uint8_t border_mask, const LodEditSnapshot* edits) {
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
    if (edit_sig == 0) {
        if (version == TerrainVersion::legacy) {
            if (min_wy > 20 || max_wy < -36) return {};
        } else {
            if (min_wy > 168 || max_wy < -72) return {};
        }
    }

    std::array<Voxel, 18 * 18 * 18> padded{};
    std::array<int, 18 * 18> ground_surf_gy{};
    ground_surf_gy.fill(-1000);

    // 1. Sample deterministic terrain heightfield & biome materials with zero vertical bias.
    for (int gz = -1; gz <= 16; ++gz) {
        for (int gx = -1; gx <= 16; ++gx) {
            const std::int64_t wx0 = origin.x + std::int64_t(gx) * s;
            const std::int64_t wz0 = origin.z + std::int64_t(gz) * s;
            if (wx0 < -coordinate_limit || wx0 >= coordinate_limit ||
                wz0 < -coordinate_limit || wz0 >= coordinate_limit) {
                continue;
            }
            const std::int64_t cx = std::clamp(wx0 + s / 2, -coordinate_limit, coordinate_limit - 1);
            const std::int64_t cz = std::clamp(wz0 + s / 2, -coordinate_limit, coordinate_limit - 1);
            int h_world = 0;
            if (s < 16) {
                h_world = terrain_ground_height(version, cx, cz);
            } else {
                const std::int64_t q1 = s / 4, q3 = (3 * s) / 4;
                const auto sx0 = std::clamp(wx0 + q1, -coordinate_limit, coordinate_limit - 1);
                const auto sx1 = std::clamp(wx0 + q3, -coordinate_limit, coordinate_limit - 1);
                const auto sz0 = std::clamp(wz0 + q1, -coordinate_limit, coordinate_limit - 1);
                const auto sz1 = std::clamp(wz0 + q3, -coordinate_limit, coordinate_limit - 1);
                const int sum = terrain_ground_height(version, sx0, sz0) +
                                terrain_ground_height(version, sx1, sz0) +
                                terrain_ground_height(version, sx0, sz1) +
                                terrain_ground_height(version, sx1, sz1);
                h_world = (sum >= 0) ? (sum + 2) / 4 : (sum - 2) / 4;
            }
            const Biome biome = (version == TerrainVersion::biomes) ? biome_at(cx, cz) : Biome::temperate;
            const std::int64_t q_top_global = floor_div_i64(std::int64_t(h_world) + 1 + s / 2, s);
            const int gy_surf = static_cast<int>(q_top_global - lod_coord.y * 16 - 1);
            ground_surf_gy[cidx(gx, gz)] = gy_surf;

            const bool skirt_halo =
                (gx == -1 && (border_mask & (1u << 0))) ||
                (gx == 16 && (border_mask & (1u << 1))) ||
                (gz == -1 && (border_mask & (1u << 4))) ||
                (gz == 16 && (border_mask & (1u << 5)));
            const int fill_top = skirt_halo ? (gy_surf - 2) : gy_surf;
            const int gy_hi = std::min(16, fill_top);
            for (int gy = -1; gy <= gy_hi; ++gy) {
                const bool is_surface = (gy == gy_surf);
                const std::int64_t wy = origin.y + std::int64_t(gy) * s + (s - 1);
                padded[pidx(gx, gy, gz)] = terrain_ground_voxel(version, biome, h_world, wy, is_surface);
            }
        }
    }

    auto is_skirt_halo = [&](int gx, int gy, int gz) noexcept {
        return (gx == -1 && (border_mask & (1u << 0))) ||
               (gx == 16 && (border_mask & (1u << 1))) ||
               (gy == -1 && (border_mask & (1u << 2))) ||
               (gy == 16 && (border_mask & (1u << 3))) ||
               (gz == -1 && (border_mask & (1u << 4))) ||
               (gz == 16 && (border_mask & (1u << 5)));
    };

    // 2. Splat deterministic trees (exact OrganicTree downsampling for LOD 1..2,
    // zero-allocation species-accurate envelopes for LOD 3..6).
    if (version != TerrainVersion::legacy && max_wy >= -12 && min_wy <= 168) {
        const std::int64_t tx0 = floor_div_i64(origin.x - s - 48, 80);
        const std::int64_t tx1 = floor_div_i64(origin.x + 17 * s + 48, 80);
        const std::int64_t tz0 = floor_div_i64(origin.z - s - 48, 80);
        const std::int64_t tz1 = floor_div_i64(origin.z + 17 * s + 48, 80);

        if (level <= 2 && version >= TerrainVersion::organic) {
            for (std::int64_t tz = tz0; tz <= tz1; ++tz) {
                for (std::int64_t tx = tx0; tx <= tx1; ++tx) {
                    auto tree = cached_world_tree(version, tx, tz);
                    if (!tree || tree->blocks.empty()) continue;
                    for (const auto& [p, mat] : tree->blocks) {
                        const auto gx64 = floor_div_i64(p.x - origin.x, s);
                        const auto gy64 = floor_div_i64(p.y - origin.y, s);
                        const auto gz64 = floor_div_i64(p.z - origin.z, s);
                        if (gx64 < -1 || gx64 > 16 || gy64 < -1 || gy64 > 16 || gz64 < -1 || gz64 > 16) continue;
                        const int gx = int(gx64), gy = int(gy64), gz = int(gz64);
                        if (is_skirt_halo(gx, gy, gz)) continue;
                        Voxel& dst = padded[pidx(gx, gy, gz)];
                        if (gy <= ground_surf_gy[cidx(gx, gz)] && dst != air) continue;
                        if (dst == air) {
                            dst = mat;
                        } else if (level == 1) {
                            if (is_foliage(dst) && !is_foliage(mat)) dst = mat;
                        } else {
                            // At S = 4, preserve outer leaf canopy color in the crown
                            // while keeping bark visible along the lower trunk.
                            const int surf = ground_surf_gy[cidx(gx, gz)];
                            if (gy <= surf + 4) {
                                if (is_foliage(dst) && !is_foliage(mat)) dst = mat;
                            } else {
                                if (is_wood_or_bark(dst) && is_foliage(mat)) dst = mat;
                            }
                        }
                    }
                }
            }
        } else {
            for (std::int64_t tz = tz0; tz <= tz1; ++tz) {
                for (std::int64_t tx = tx0; tx <= tx1; ++tx) {
                    const auto t = describe_world_tree(version, tx, tz);
                    if (!t.valid) continue;
                    if (level == 6) {
                        const auto gx64 = floor_div_i64(t.x - origin.x, s);
                        const auto gz64 = floor_div_i64(t.z - origin.z, s);
                        const auto gy64 = floor_div_i64(t.base_y + t.height * 2 / 3 - origin.y, s);
                        if (gx64 >= -1 && gx64 <= 16 && gz64 >= -1 && gz64 <= 16 && gy64 >= -1 && gy64 <= 16) {
                            const int gx = int(gx64), gy = int(gy64), gz = int(gz64);
                            if (!is_skirt_halo(gx, gy, gz) && padded[pidx(gx, gy, gz)] == air) {
                                padded[pidx(gx, gy, gz)] = t.leaves;
                            }
                        }
                        continue;
                    }
                    // Trunk cells
                    {
                        const auto gx64 = floor_div_i64(t.x - origin.x, s);
                        const auto gz64 = floor_div_i64(t.z - origin.z, s);
                        if (gx64 >= -1 && gx64 <= 16 && gz64 >= -1 && gz64 <= 16) {
                            const int gx = int(gx64), gz = int(gz64);
                            const int gy_lo = int(std::max<std::int64_t>(-1, floor_div_i64(t.base_y - origin.y, s)));
                            const int gy_hi = int(std::min<std::int64_t>(16, floor_div_i64(t.base_y + t.height * 2 / 3 - origin.y, s)));
                            for (int gy = gy_lo; gy <= gy_hi; ++gy) {
                                if (!is_skirt_halo(gx, gy, gz) && padded[pidx(gx, gy, gz)] == air)
                                    padded[pidx(gx, gy, gz)] = t.bark;
                            }
                        }
                    }
                    // Crown volume
                    const double pad_r = t.crown_radius + 0.35 * double(s);
                    const int gx_lo = int(std::max<std::int64_t>(-1, floor_div_i64(std::int64_t(std::floor(double(t.x) - pad_r)) - origin.x, s)));
                    const int gx_hi = int(std::min<std::int64_t>(16, floor_div_i64(std::int64_t(std::ceil(double(t.x) + pad_r)) - origin.x, s)));
                    const int gz_lo = int(std::max<std::int64_t>(-1, floor_div_i64(std::int64_t(std::floor(double(t.z) - pad_r)) - origin.z, s)));
                    const int gz_hi = int(std::min<std::int64_t>(16, floor_div_i64(std::int64_t(std::ceil(double(t.z) + pad_r)) - origin.z, s)));
                    const std::int64_t crown_y0 = t.base_y + t.crown_start;
                    const std::int64_t crown_y1 = t.base_y + t.height + 3;
                    const int gy_lo = int(std::max<std::int64_t>(-1, floor_div_i64(crown_y0 - origin.y, s)));
                    const int gy_hi = int(std::min<std::int64_t>(16, floor_div_i64(crown_y1 - origin.y, s)));
                    const double crown_span = std::max(1.0, double(crown_y1 - crown_y0));
                    const double cy_mid = 0.5 * double(crown_y0 + crown_y1);
                    const double ry = 0.5 * crown_span + 0.35 * double(s);
                    for (int gy = gy_lo; gy <= gy_hi; ++gy) {
                        const double wy = double(origin.y + std::int64_t(gy) * s) + 0.5 * double(s);
                        for (int gz = gz_lo; gz <= gz_hi; ++gz) {
                            const double dz = double(origin.z + std::int64_t(gz) * s) + 0.5 * double(s) - double(t.z);
                            for (int gx = gx_lo; gx <= gx_hi; ++gx) {
                                if (is_skirt_halo(gx, gy, gz)) continue;
                                Voxel& dst = padded[pidx(gx, gy, gz)];
                                if (gy <= ground_surf_gy[cidx(gx, gz)] && dst != air) continue;
                                const double dx = double(origin.x + std::int64_t(gx) * s) + 0.5 * double(s) - double(t.x);
                                bool inside = false;
                                if (t.conical) {
                                    const double frac = std::clamp((double(crown_y1) - wy) / crown_span, 0.0, 1.0);
                                    const double rad = 2.0 + t.crown_radius * frac + 0.30 * double(s);
                                    inside = (dx * dx + dz * dz <= rad * rad);
                                } else {
                                    const double dy = (wy - cy_mid) / ry;
                                    const double nx = dx / pad_r, nz = dz / pad_r;
                                    inside = (nx * nx + dy * dy + nz * nz <= 1.0);
                                }
                                if (inside && (dst == air || is_wood_or_bark(dst))) dst = t.leaves;
                            }
                        }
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
    bool any_air_in_padded = false;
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
        if (v == air) { any_air_in_padded = true; break; }
    }
    if (!any_air_in_padded) return {};

    // Build column solid & foliage top indices for filtered daylight under tree crowns & overhangs.
    // Initialize from analytical tree/ground heights above this chunk when chunk sits below canopy!
    std::array<int, 18 * 18> solid_top{};
    std::array<int, 18 * 18> foliage_top{};
    solid_top.fill(-1000);
    foliage_top.fill(-1000);
    for (int gz = -1; gz <= 16; ++gz) {
        for (int gx = -1; gx <= 16; ++gx) {
            int s_top = ground_surf_gy[cidx(gx, gz)];
            int f_top = -1000;
            for (int gy = 16; gy >= -1; --gy) {
                const Voxel v = padded[pidx(gx, gy, gz)];
                if (v == air) continue;
                if (is_foliage(v)) {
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
    // Also mark columns shaded by tree crowns situated in the LOD chunk directly above this one.
    if (version != TerrainVersion::legacy && origin.y + 16 * s <= 168 && max_wy >= -12) {
        const std::int64_t tx0 = floor_div_i64(origin.x - s - 48, 80);
        const std::int64_t tx1 = floor_div_i64(origin.x + 17 * s + 48, 80);
        const std::int64_t tz0 = floor_div_i64(origin.z - s - 48, 80);
        const std::int64_t tz1 = floor_div_i64(origin.z + 17 * s + 48, 80);
        for (std::int64_t tz = tz0; tz <= tz1; ++tz) {
            for (std::int64_t tx = tx0; tx <= tx1; ++tx) {
                const auto t = describe_world_tree(version, tx, tz);
                if (!t.valid) continue;
                const int crown_top_gy = int(floor_div_i64(t.base_y + t.height - origin.y, s));
                if (crown_top_gy <= 16) continue; // already inside padded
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
            // Overhang / cave entrance: check if adjacent column is open to sky.
            for (auto [dx, dz] : std::array<std::pair<int, int>, 4>{{{-1, 0}, {1, 0}, {0, -1}, {0, 1}}}) {
                const int nx = std::clamp(gx + dx, -1, 16);
                const int nz = std::clamp(gz + dz, -1, 16);
                if (gy > solid_top[cidx(nx, nz)]) return 10u;
            }
            return 6u;
        }
        if (gy <= f_top) {
            // Filtered daylight under foliage (9/15 matches native SkyColumn filtered level).
            for (auto [dx, dz] : std::array<std::pair<int, int>, 4>{{{-1, 0}, {1, 0}, {0, -1}, {0, 1}}}) {
                const int nx = std::clamp(gx + dx, -1, 16);
                const int nz = std::clamp(gz + dz, -1, 16);
                if (gy > foliage_top[cidx(nx, nz)] && gy > solid_top[cidx(nx, nz)]) return 11u;
            }
            return 9u;
        }
        return 15u;
    };

    auto quads = mesh_chunk_fast(cells, outside, true, face_level);
    const int scale = int(s);
    for (auto& q : quads) {
        for (auto& pt : q.corners) {
            pt.x *= scale;
            pt.y *= scale;
            pt.z *= scale;
        }
    }
    return quads;
}

} // namespace voxgie
