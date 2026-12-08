#include "voxgie/lod.hpp"
#include "voxgie/frustum.hpp"
#include "voxgie/settings.hpp"
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <set>
#include <tuple>

#define CHECK(x) do { if(!(x)) { std::cerr << "FAIL line " << __LINE__ << ": " << #x << '\n'; return 1; } } while(0)

namespace {
std::int64_t fdiv_i64(std::int64_t n, std::int64_t d) noexcept {
    const auto q = n / d, r = n % d;
    return q - (r < 0 ? 1 : 0);
}
}

int main(int argc, char** argv) {
    using namespace voxgie;

    if (argc == 2 && std::strcmp(argv[1], "--benchmark") == 0) {
        using Clock = std::chrono::steady_clock;
        const auto layout = LodLayout::compute({12, 3, -7}, 16, 2048);
        auto t0 = Clock::now();
        std::size_t target_sum = 0;
        for (int i = 0; i < 100; ++i) {
            auto targets = build_lod_targets(layout, TerrainVersion::biomes);
            target_sum += targets.size();
        }
        const double targets_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count() / 100.0;
        std::cout << "LOD targets (R=2048, 3.28km): " << (target_sum / 100) << " cells in " << targets_ms << " ms\n";

        for (int level = 1; level <= max_lod_level; ++level) {
            const std::int64_t s = std::int64_t{1} << level;
            int built = 0;
            std::size_t quads = 0;
            auto b0 = Clock::now();
            for (int z = -4; z < 4; ++z) {
                for (int x = -4; x < 4; ++x) {
                    const int h = terrain_ground_height(TerrainVersion::biomes, x * 16 * s + 8 * s, z * 16 * s + 8 * s);
                    const std::int64_t ly = fdiv_i64(h, 16 * s);
                    auto q = build_lod_mesh(TerrainVersion::biomes, level, {x, ly, z}, (x == -4) ? 1u : 0u);
                    quads += q.size();
                    ++built;
                }
            }
            const double elapsed_ms = std::chrono::duration<double, std::milli>(Clock::now() - b0).count();
            std::cout << "LOD " << level << " (S=" << s << "): " << (elapsed_ms * 1000.0 / built)
                      << " us/cell, avg quads=" << (double(quads) / built) << '\n';
        }
        return 0;
    }

    // 1. Octree-aligned clipmap layout invariants across varied centres and radii.
    {
        const auto disabled = LodLayout::compute({0, 0, 0}, 16, 16);
        CHECK(!disabled.enabled && disabled.max_level == 0);
        CHECK(disabled.level_for_chunk({0, 0, 0}) == 0);

        for (Vec3 centre : {Vec3{0, 0, 0}, Vec3{1, -1, 3}, Vec3{-17, 5, 42}, Vec3{world_chunks / 2 - 5, 0, -world_chunks / 2 + 3}}) {
            for (auto [nr, tr] : {std::pair{4, 12}, std::pair{8, 64}, std::pair{16, 512}, std::pair{48, 1024}, std::pair{63, 2048}}) {
                const auto layout = LodLayout::compute(centre, nr, tr);
                CHECK(layout.enabled && layout.max_level >= 1 && layout.max_level <= max_lod_level);
                // B_0 must sit strictly inside streamed native [centre - nr, centre + nr + 1) and align to 2.
                CHECK((layout.boxes[0].x0 & 1) == 0 && (layout.boxes[0].x1 & 1) == 0);
                CHECK((layout.boxes[0].y0 & 1) == 0 && (layout.boxes[0].y1 & 1) == 0);
                CHECK((layout.boxes[0].z0 & 1) == 0 && (layout.boxes[0].z1 & 1) == 0);
                CHECK(layout.boxes[0].x0 >= std::max<std::int64_t>(-world_chunks / 2, centre.x - nr));
                CHECK(layout.boxes[0].x1 <= std::min<std::int64_t>(world_chunks / 2, centre.x + nr + 1));

                for (int level = 1; level <= layout.max_level; ++level) {
                    const std::int64_t step = std::int64_t{1} << (level < layout.max_level ? (level + 1) : level);
                    CHECK(layout.boxes[level].contains_box(layout.boxes[level - 1]));
                    CHECK(layout.boxes[level].x0 % step == 0 && layout.boxes[level].x1 % step == 0);
                    CHECK(layout.boxes[level].y0 % step == 0 && layout.boxes[level].y1 % step == 0);
                    CHECK(layout.boxes[level].z0 % step == 0 && layout.boxes[level].z1 % step == 0);
                    CHECK((layout.boxes[level - 1].x0 % (std::int64_t{1} << level)) == 0);
                    CHECK((layout.boxes[level - 1].x1 % (std::int64_t{1} << level)) == 0);
                }
            }
        }

        // Exact disjoint partition check on a complete small clipmap (nr = 4, tr = 20):
        // every native chunk inside B_{max_level} belongs to B_0 XOR exactly one LOD cell.
        const auto small = LodLayout::compute({3, -2, 5}, 4, 20);
        CHECK(small.enabled && small.max_level >= 1);
        const auto& top = small.boxes[small.max_level];
        for (std::int64_t y = top.y0; y < top.y1; ++y) {
            for (std::int64_t z = top.z0; z < top.z1; ++z) {
                for (std::int64_t x = top.x0; x < top.x1; ++x) {
                    const Vec3 nc{x, y, z};
                    int owners = small.boxes[0].contains_chunk(nc) ? 1 : 0;
                    for (int level = 1; level <= small.max_level; ++level) {
                        const std::int64_t g = std::int64_t{1} << level;
                        const LodCell cell{level, {fdiv_i64(x, g), fdiv_i64(y, g), fdiv_i64(z, g)}};
                        if (small.contains_lod_cell(cell)) ++owners;
                    }
                    CHECK(owners == 1);
                }
            }
        }
    }

    // 2. Frustum scaled culling agrees with oversized LOD chunks.
    {
        ChunkFrustum frustum(32768.0, 960.0 / 540.0);
        CHECK(frustum.visible_scaled(0.0, 0.0, 16000.0, 64.0));
        // Centre slightly behind camera (z = -400), but LOD 6 half-diagonal (~887) reaches in front of camera!
        CHECK(!frustum.visible(0.0, 0.0, -400.0));
        CHECK(frustum.visible_scaled(0.0, 0.0, -400.0, 64.0));
        CHECK(!frustum.visible_scaled(0.0, 0.0, -1200.0, 64.0));
        CHECK(!frustum.visible_scaled(0.0, 0.0, 35000.0, 64.0));
    }

    // 3. Zero-allocation describe_world_tree matches actual procedural tree generation across versions & biomes.
    {
        CHECK(!describe_world_tree(TerrainVersion::legacy, 0, 0).valid);
        int found_conical = 0, found_broadleaf = 0, checked_organic = 0;
        for (int gz = -6; gz <= 6; ++gz) {
            for (int gx = -6; gx <= 6; ++gx) {
                const auto summary = describe_world_tree(TerrainVersion::biomes, gx, gz);
                const auto actual = cached_world_tree(TerrainVersion::biomes, gx, gz);
                CHECK(summary.valid == (actual && !actual->blocks.empty()));
                if (!summary.valid) continue;
                ++checked_organic;
                CHECK(biome_at(summary.x, summary.z) != Biome::desert);
                if (summary.conical) ++found_conical; else ++found_broadleaf;
                bool saw_bark = false, saw_leaves = false;
                for (const auto& [p, mat] : actual->blocks) {
                    if (mat == summary.bark) saw_bark = true;
                    if (mat == summary.leaves) saw_leaves = true;
                }
                CHECK(saw_bark && saw_leaves);
            }
        }
        CHECK(checked_organic > 20 && found_conical + found_broadleaf == checked_organic);

        // Also check pre-organic TerrainVersion::natural matches chunk generation.
        World natural_world;
        natural_world.set_terrain_version(TerrainVersion::natural);
        int natural_trees = 0;
        for (int gz = -3; gz <= 3; ++gz) {
            for (int gx = -3; gx <= 3; ++gx) {
                const auto s = describe_world_tree(TerrainVersion::natural, gx, gz);
                if (s.valid) {
                    ++natural_trees;
                    const Voxel center_v = natural_world.get({s.x, s.base_y + 2, s.z});
                    CHECK(center_v == oak_wood || center_v == oak_bark);
                }
            }
        }
        CHECK(natural_trees > 0);
    }

    // 4. Multi-level mesh generation: zero height bias, biome materials, skirts, canopy shade & edits.
    {
        for (int level = 1; level <= max_lod_level; ++level) {
            const std::int64_t s = std::int64_t{1} << level;
            const int h = terrain_ground_height(TerrainVersion::biomes, 8 * s, 8 * s);
            const std::int64_t ly0 = fdiv_i64(h - 32, 16 * s);
            const std::int64_t ly1 = fdiv_i64(h + 96, 16 * s);
            std::size_t total_quads = 0;
            int max_top_y = -100000;
            for (std::int64_t ly = ly0; ly <= ly1; ++ly) {
                auto quads = build_lod_mesh(TerrainVersion::biomes, level, {0, ly, 0}, 0);
                total_quads += quads.size();
                for (const auto& q : quads) {
                    const bool ground_mat = (q.material >= grass && q.material <= gravel) || q.material == snow;
                    if (q.axis == 1 && q.direction > 0 && ground_mat) {
                        for (const auto& pt : q.corners) {
                            max_top_y = std::max(max_top_y, int(ly * 16 * s) + pt.y);
                        }
                    }
                }
            }
            CHECK(total_quads > 0);
            CHECK(max_top_y > -1000);
            // Surface top must stay bounded near regional terrain height without unbounded drift.
            CHECK(std::abs(max_top_y - (h + 1)) <= int(s * 8 + 32));
        }

        // Border skirt must add side faces sealing ring transitions without altering top grass faces,
        // and EVERY ring-seam skirt quad must receive outdoor daylight/canopy light (>= 9, never cave-dark 6).
        const int h0 = terrain_ground_height(TerrainVersion::biomes, 16, 16);
        const std::int64_t ly_surf = fdiv_i64(h0, 32);
        const auto interior_mesh = build_lod_mesh(TerrainVersion::biomes, 1, {0, ly_surf, 0}, 0);
        const auto border_mesh = build_lod_mesh(TerrainVersion::biomes, 1, {0, ly_surf, 0}, 0x0CF3u);
        CHECK(border_mesh.size() > interior_mesh.size());

        std::size_t seam_skirt_quads = 0;
        for (int level = 1; level <= 5; ++level) {
            const std::int64_t s = std::int64_t{1} << level;
            for (int cz = -2; cz <= 2; ++cz) {
                for (int cx = -2; cx <= 2; ++cx) {
                    const int hc = terrain_ground_height(TerrainVersion::biomes, (cx * 16 + 8) * s, (cz * 16 + 8) * s);
                    const std::int64_t ly = fdiv_i64(hc, 16 * s);
                    const auto quads = build_lod_mesh(TerrainVersion::biomes, level, {cx, ly, cz}, 0x0FFFu);
                    for (const auto& q : quads) {
                        if ((q.light_key & lod_seam_skirt_flag) != 0) {
                            ++seam_skirt_quads;
                            const unsigned sky_lvl = q.light_key & 15u;
                            CHECK(sky_lvl >= 9u);
                            CHECK(q.ambient == (std::array<unsigned char, 4>{3, 3, 3, 3}));
                        }
                    }
                }
            }
        }
        CHECK(seam_skirt_quads > 50);

        // High-altitude flight (centre.y = +30 chunks = +480 voxels): true 3D cubic LOD shells
        // bound B_0 to the streamed native cube [22, 38) on Y so ground directly beneath the flying
        // player ({4, 0, -6}) is seamlessly covered by 3D LOD 2 instead of an unstreamed vertical hole!
        const auto flight_layout = LodLayout::compute({4, 30, -6}, 8, 512);
        CHECK(flight_layout.enabled && flight_layout.max_level >= 3);
        CHECK(flight_layout.boxes[0].y0 >= 22 && flight_layout.boxes[0].y1 <= 39);
        CHECK(!flight_layout.boxes[0].contains_chunk({4, 0, -6}));
        const int ground_under_player_lvl = flight_layout.level_for_chunk({4, 0, -6});
        CHECK(ground_under_player_lvl >= 1 && ground_under_player_lvl <= 3);
        CHECK(flight_layout.boxes[3].y0 <= -8 && flight_layout.boxes[3].y1 >= 16);

        const auto flight_targets = build_lod_targets(flight_layout, TerrainVersion::biomes);
        bool saw_inner_mask = false, saw_outer_mask = false, saw_y_seam = false, saw_ground_under_player = false;
        const std::int64_t g_under = std::int64_t{1} << ground_under_player_lvl;
        const LodCell expected_under{
            ground_under_player_lvl,
            {fdiv_i64(4, g_under), fdiv_i64(0, g_under), fdiv_i64(-6, g_under)}
        };
        for (const auto& t : flight_targets) {
            if ((t.border_mask & 0x003Fu) != 0) saw_inner_mask = true;
            if ((t.border_mask & 0x0FC0u) != 0) saw_outer_mask = true;
            if ((t.border_mask & ((1u << 2) | (1u << 3) | (1u << 8) | (1u << 9))) != 0) saw_y_seam = true;
            if (t.cell == expected_under) saw_ground_under_player = true;
        }
        CHECK(saw_inner_mask && saw_outer_mask && saw_y_seam && saw_ground_under_player);

        // Watertight inner-seam height test: along x = 32 (LOD 1 cell {1, ly, cz} with -X inner border bit 0),
        // the quantized LOD 1 boundary top must never dip below either adjacent LOD 0 column at x = 31.
        for (int cz = -3; cz <= 3; ++cz) {
            const int h_mid = terrain_ground_height(TerrainVersion::biomes, 32, cz * 32 + 16);
            const std::int64_t ly0 = fdiv_i64(h_mid - 16, 32);
            const std::int64_t ly1 = fdiv_i64(h_mid + 16, 32);
            std::array<int, 16> lod1_max_top{};
            lod1_max_top.fill(-100000);
            for (std::int64_t ly = ly0; ly <= ly1; ++ly) {
                const auto quads = build_lod_mesh(TerrainVersion::biomes, 1, {1, ly, cz}, 0x0001u);
                for (const auto& q : quads) {
                    const bool ground_mat = (is_solid_material(q.material) && !is_foliage(q.material)) || q.material == water;
                    if (q.axis == 1 && q.direction > 0 && ground_mat) {
                        int x_min = 1000, z_min = 1000, z_max = -1000, y_val = 0;
                        for (const auto& pt : q.corners) {
                            x_min = std::min(x_min, pt.x);
                            z_min = std::min(z_min, pt.z);
                            z_max = std::max(z_max, pt.z);
                            y_val = int(ly * 32) + pt.y;
                        }
                        if (x_min == 0) {
                            for (int gz = std::max(0, z_min / 2); gz < std::min(16, z_max / 2); ++gz) {
                                lod1_max_top[std::size_t(gz)] = std::max(lod1_max_top[std::size_t(gz)], y_val);
                            }
                        }
                    }
                }
            }
            for (int gz = 0; gz < 16; ++gz) {
                const std::int64_t wz0 = std::int64_t(cz) * 32 + gz * 2;
                const int finer_a = terrain_ground_height(TerrainVersion::biomes, 31, wz0) + 1;
                const int finer_b = terrain_ground_height(TerrainVersion::biomes, 31, wz0 + 1) + 1;
                CHECK(lod1_max_top[std::size_t(gz)] >= std::max(finer_a, finer_b));
            }
        }

        // Player edit overlay: placing a 4x4x4 red_lamp beacon in sky chunk (2, 4, 2) makes it appear in LOD 1..3.
        auto beacon = std::make_shared<CachedChunk>();
        beacon->empty = false;
        for (int y = 0; y < 8; ++y)
            for (int z = 0; z < 8; ++z)
                for (int x = 0; x < 8; ++x)
                    beacon->blocks[index(x, y, z)] = red_lamp;
        beacon->index_lamps();
        LodEditSnapshot edits(std::vector<LodEditSnapshot::Entry>{{{2, 6, 2}, beacon, 1}});
        CHECK(edits.region_signature({1, {1, 3, 1}}) != 0);
        CHECK(build_lod_mesh(TerrainVersion::biomes, 1, {1, 3, 1}, 0, nullptr).empty());
        const auto edited_lod1 = build_lod_mesh(TerrainVersion::biomes, 1, {1, 3, 1}, 0, &edits);
        CHECK(!edited_lod1.empty());
        bool saw_red_lamp = false;
        for (const auto& q : edited_lod1) if (q.material == red_lamp) saw_red_lamp = true;
        CHECK(saw_red_lamp);

        const auto edited_lod3 = build_lod_mesh(TerrainVersion::biomes, 3, {0, 0, 0}, 0, &edits);
        bool saw_lod3_lamp = false;
        for (const auto& q : edited_lod3) if (q.material == red_lamp) saw_lod3_lamp = true;
        CHECK(saw_lod3_lamp);
    }

    // 5. Multi-threaded LodMeshWorker submission, stale discard and completion.
    {
        LodMeshWorker<MeshQuad> worker([](const std::vector<MeshQuad>& faces) { return faces; }, 3);
        const auto layout = LodLayout::compute({0, 0, 0}, 8, 64);
        const auto targets = build_lod_targets(layout, TerrainVersion::biomes);
        CHECK(!targets.empty());
        std::size_t submitted = 0;
        for (std::size_t i = 0; i < std::min<std::size_t>(24, targets.size()); ++i) {
            const auto& t = targets[i];
            if (worker.submit(t.cell, {TerrainVersion::biomes, t.border_mask, 0}, nullptr)) ++submitted;
        }
        CHECK(submitted == std::min<std::size_t>(24, targets.size()));
        // Duplicate submit of an in-flight/queued cell is rejected cleanly.
        CHECK(!worker.submit(targets[0].cell, {TerrainVersion::biomes, targets[0].border_mask, 0}, nullptr));

        std::size_t popped = 0;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (popped < submitted && std::chrono::steady_clock::now() < deadline) {
            LodMeshWorker<MeshQuad>::Result r;
            if (worker.pop(r)) {
                CHECK(!r.error);
                ++popped;
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        CHECK(popped == submitted);

        // Discarding against an empty disabled layout drops queued work safely.
        for (std::size_t i = 0; i < std::min<std::size_t>(16, targets.size()); ++i) {
            worker.submit(targets[i].cell, {TerrainVersion::biomes, targets[i].border_mask, 0}, nullptr);
        }
        worker.discard_stale(LodLayout::compute({0, 0, 0}, 8, 8), TerrainVersion::biomes, nullptr);
    }

    // 6. Experimental LOD_DISTANT_X2 (total_radius up to 4096 chunks, level 7, S=128)
    // and sky-high giant tree representation above y=160.
    {
        const auto std_max = LodLayout::compute({10, 0, -6}, 16, 2048);
        CHECK(std_max.enabled && std_max.max_level == 6 && std_max.total_radius == 2048);

        const auto x2_layout = LodLayout::compute({10, 0, -6}, 16, 4096);
        CHECK(x2_layout.enabled && x2_layout.max_level == 7 && x2_layout.total_radius == 4096);
        for (int lvl = 0; lvl < x2_layout.max_level; ++lvl) {
            const auto& inner = x2_layout.boxes[lvl];
            const auto& outer = x2_layout.boxes[lvl + 1];
            const std::int64_t g = std::int64_t{1} << (lvl + 1);
            CHECK((inner.x0 & (g - 1)) == 0 && (inner.x1 & (g - 1)) == 0);
            CHECK((inner.y0 & (g - 1)) == 0 && (inner.y1 & (g - 1)) == 0);
            CHECK((inner.z0 & (g - 1)) == 0 && (inner.z1 & (g - 1)) == 0);
            CHECK(outer.x0 <= inner.x0 && outer.x1 >= inner.x1);
            CHECK(outer.z0 <= inner.z0 && outer.z1 >= inner.z1);
        }
        const auto l7_faces = build_lod_mesh(TerrainVersion::biomes, 7, {1, 0, 1}, 0x3Fu, nullptr);
        CHECK(!l7_faces.empty());

        // Find a giant tree reaching above y=160 and verify LOD 2 mesh includes its upper crown.
        bool verified_giant_lod = false;
        for (int gz = -60; gz <= 60 && !verified_giant_lod; ++gz) {
            for (int gx = -60; gx <= 60 && !verified_giant_lod; ++gx) {
                const auto t = describe_world_tree(TerrainVersion::biomes, gx, gz);
                if (!t.valid || t.base_y + t.height < 168) continue;
                const std::int64_t lx = (t.x >= 0) ? (t.x / 64) : ((t.x - 63) / 64);
                const std::int64_t lz = (t.z >= 0) ? (t.z / 64) : ((t.z - 63) / 64);
                const auto sky_lod2 = build_lod_mesh(TerrainVersion::biomes, 2, {lx, 2, lz}, 0, nullptr);
                if (!sky_lod2.empty()) verified_giant_lod = true;
            }
        }
        CHECK(verified_giant_lod);

        // Verify planetary LOD 1..7 represents high mountains (y >= 256), static water surfaces,
        // new geological rock/soil strata (clay..ice), and O(1) far-horizon forest canopy on L6..L7.
        bool saw_high_peak_lod = false;
        bool saw_water_lod = false;
        bool saw_new_strata_lod = false;
        bool saw_far_canopy_l7 = false;

        for (int lz = -6; lz <= 6; ++lz) {
            for (int lx = -6; lx <= 6; ++lx) {
                const auto l6 = build_lod_mesh(TerrainVersion::biomes, 6, {lx, 0, lz}, 0, nullptr);
                for (const auto& q : l6) {
                    if (q.material == water) saw_water_lod = true;
                    if (q.material >= clay && q.material <= ice) saw_new_strata_lod = true;
                }
                if (!saw_high_peak_lod) {
                    const auto l4_upper = build_lod_mesh(TerrainVersion::biomes, 4, {lx * 2, 1, lz * 2}, 0, nullptr);
                    if (!l4_upper.empty()) saw_high_peak_lod = true;
                }
            }
        }
        for (int lz = -4; lz <= 4 && !saw_far_canopy_l7; ++lz) {
            for (int lx = -4; lx <= 4 && !saw_far_canopy_l7; ++lx) {
                const auto l7 = build_lod_mesh(TerrainVersion::biomes, 7, {lx, 0, lz}, 0, nullptr);
                for (const auto& q : l7) {
                    if (is_foliage(q.material)) { saw_far_canopy_l7 = true; break; }
                }
            }
        }
        CHECK(saw_high_peak_lod);
        CHECK(saw_water_lod);
        CHECK(saw_new_strata_lod);
        CHECK(saw_far_canopy_l7);

        // Verify early-out on deep stone & high sky cells (even across 3D +-Y border seams!) and cached determinism:
        CHECK(build_lod_mesh(TerrainVersion::biomes, 2, {0, -40, 0}, 0x0FFFu, nullptr).empty());
        CHECK(build_lod_mesh(TerrainVersion::biomes, 2, {0, 40, 0}, 0x0FFFu, nullptr).empty());
        CHECK(build_lod_mesh(TerrainVersion::realistic, 2, {0, -80, 0}, 0x0FFFu, nullptr, 12345ULL).empty());
        CHECK(build_lod_mesh(TerrainVersion::realistic, 2, {0, 1600, 0}, 0x0FFFu, nullptr, 12345ULL).empty());
        const auto m_first = build_lod_mesh(TerrainVersion::realistic, 2, {1, 0, -1}, 0x0CF3u, nullptr, 12345ULL);
        const auto m_second = build_lod_mesh(TerrainVersion::realistic, 2, {1, 0, -1}, 0x0CF3u, nullptr, 12345ULL);
        CHECK(m_first.size() == m_second.size());

        // Far-coordinate 3D LOD regression test (karst mountain range at CHUNK (-1119, 125, 1896)):
        // ground directly below high-flying player must be covered by 3D LOD, and target generation stays fast & compact.
        constexpr std::uint64_t karst_seed = 11937198738449793974ULL;
        const auto far_layout = LodLayout::compute({-1119, 125, 1896}, 12, 2048);
        CHECK(far_layout.enabled && far_layout.max_level == 6);
        const int h_karst = terrain_ground_height(TerrainVersion::realistic, -1119 * 16 + 8, 1896 * 16 + 8, karst_seed);
        const std::int64_t cy_karst = fdiv_i64(h_karst, 16);
        CHECK(!far_layout.boxes[0].contains_chunk({-1119, cy_karst, 1896}));
        CHECK(far_layout.level_for_chunk({-1119, cy_karst, 1896}) >= 1);
        const auto far_targets = build_lod_targets(far_layout, TerrainVersion::realistic, nullptr, karst_seed);
        CHECK(!far_targets.empty() && far_targets.size() < 40000);
        // Sorted by full 3D distance non-decreasing within every LOD shell:
        for (std::size_t i = 1; i < far_targets.size(); ++i) {
            if (far_targets[i].cell.level == far_targets[i - 1].cell.level) {
                CHECK(far_targets[i].approx_horiz_dist + 1e-3f >= far_targets[i - 1].approx_horiz_dist);
            } else {
                CHECK(far_targets[i].cell.level > far_targets[i - 1].cell.level);
            }
        }
    }

    std::cout << "3D LOD octree layout (including X2 L7), tree summaries, meshes, skirts, edits and worker verified\n";
    return 0;
}
