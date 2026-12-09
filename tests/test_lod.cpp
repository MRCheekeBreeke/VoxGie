#include "voxgie/lod.hpp"
#include "voxgie/ambient.hpp"
#include "voxgie/chunk_order.hpp"
#include "voxgie/entity_mesh.hpp"
#include "voxgie/entity_replica.hpp"
#include "voxgie/frustum.hpp"
#include "voxgie/generators.hpp"
#include "voxgie/light.hpp"
#include "voxgie/mesh.hpp"
#include "voxgie/protocol.hpp"
#include "voxgie/settings.hpp"
using namespace voxgie;
#include "client_world_cache.hpp"
namespace {
struct Vector { double x = 0, y = 0, z = 0; };
using EntitySnapshot = std::vector<std::shared_ptr<const EntityReplica>>;
}
#include "client_workers.hpp"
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

    if (argc == 2 && std::strcmp(argv[1], "--perf-suite") == 0) {
        using Clock = std::chrono::steady_clock;
        constexpr std::uint64_t bench_seed = 0x9E3779B97F4A7C15ULL;

        // 1. Realistic chunk generation (surface + caves + mountains) + exact voxel hash
        {
            std::uint64_t vhash = 1469598103934665603ULL;
            Chunk ch{};
            auto t0 = Clock::now();
            int n_chunks = 0;
            for (int cz = -4; cz < 4; ++cz) {
                for (int cx = -4; cx < 4; ++cx) {
                    const int gy = realistic_chunk_max_surf_y(cx * 9, cz * 9, bench_seed);
                    const int cy_surf = int(fdiv_i64(gy, 16));
                    for (int dy : {-4, -2, -1, 0, 1}) {
                        generate_realistic_chunk({cx * 9, cy_surf + dy, cz * 9}, bench_seed, ch);
                        for (std::size_t i = 0; i < chunk_volume; i += 7) {
                            vhash = (vhash ^ std::uint64_t(ch[i])) * 1099511628211ULL;
                        }
                        ++n_chunks;
                    }
                }
            }
            const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
            std::cout << "[TPS] generate_realistic_chunk (" << n_chunks << " chunks): "
                      << ms << " ms (" << (ms * 1000.0 / n_chunks) << " us/chunk, hash=" << vhash << ")\n";
        }

        // 2. Server World sky_layers + CHUNK_PACK/SKY2 serialization
        {
            World w(1024);
            w.set_terrain_version(TerrainVersion::realistic);
            w.set_seed(bench_seed + 1);
            auto t0 = Clock::now();
            std::uint64_t shash = 1469598103934665603ULL;
            int n_sky = 0;
            for (int cz = -8; cz < 8; ++cz) {
                for (int cx = -8; cx < 8; ++cx) {
                    const auto sk = w.compute_procedural_sky_layers(cx * 5, cz * 5);
                    shash = (shash ^ std::uint64_t(sk.all[0] + sk.solid[137])) * 1099511628211ULL;
                    ++n_sky;
                }
            }
            const double sky_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
            std::cout << "[TPS] compute_procedural_sky_layers (" << n_sky << " cols): "
                      << sky_ms << " ms (" << (sky_ms * 1000.0 / n_sky) << " us/col, hash=" << shash << ")\n";

            auto t1 = Clock::now();
            std::size_t bytes = 0;
            int n_pack = 0;
            for (int cz = -4; cz < 4; ++cz) {
                for (int cx = -4; cx < 4; ++cx) {
                    const int gy = realistic_chunk_max_surf_y(cx, cz, bench_seed + 1);
                    const int cy = int(fdiv_i64(gy, 16));
                    const std::string cmd = "CHUNK_PACK " + std::to_string(cx) + " " + std::to_string(cy) + " " + std::to_string(cz) + " -1";
                    bytes += handle_request(w, cmd, nullptr, false).size();
                    bytes += handle_request(w, "SKY2 " + std::to_string(cx) + " " + std::to_string(cz), nullptr, false).size();
                    ++n_pack;
                }
            }
            const double pack_ms = std::chrono::duration<double, std::milli>(Clock::now() - t1).count();
            std::cout << "[TPS] handle_request CHUNK_PACK+SKY2 (" << n_pack << " pairs): "
                      << pack_ms << " ms (" << (pack_ms * 1000.0 / n_pack) << " us/pair, bytes=" << bytes << ")\n";
        }

        // 3. Cold + Warm LOD target building & seam-heavy LOD 1..6 meshing (Realistic & Biomes)
        {
            const auto layout = LodLayout::compute({12, 3, -7}, 16, 2048);
            auto tb0 = Clock::now();
            const auto tgt_b = build_lod_targets(layout, TerrainVersion::biomes, nullptr, bench_seed + 2);
            const double tb_cold_ms = std::chrono::duration<double, std::milli>(Clock::now() - tb0).count();
            auto tr0 = Clock::now();
            const auto tgt_r = build_lod_targets(layout, TerrainVersion::realistic, nullptr, bench_seed + 2);
            const double tr_cold_ms = std::chrono::duration<double, std::milli>(Clock::now() - tr0).count();
            std::cout << "[LOD] cold build_lod_targets(R=2048): biomes=" << tb_cold_ms
                      << " ms (" << tgt_b.size() << "), realistic=" << tr_cold_ms
                      << " ms (" << tgt_r.size() << ")\n";

            auto ml0 = Clock::now();
            std::size_t total_q = 0;
            int total_cells = 0;
            for (int lvl = 1; lvl <= 6; ++lvl) {
                const std::int64_t s = std::int64_t{1} << lvl;
                for (int z = -3; z < 3; ++z) {
                    for (int x = -3; x < 3; ++x) {
                        const auto col = sample_earth_column_fast(TerrainVersion::realistic, x * 16 * s + 8 * s, z * 16 * s + 8 * s, bench_seed + 3);
                        const std::int64_t ly = fdiv_i64(col.ground_y, 16 * s);
                        const std::uint16_t bmask = ((x == -3) ? 1u : 0u) | ((z == -3) ? (1u << 4) : 0u) | (1u << 2);
                        total_q += build_lod_mesh(TerrainVersion::realistic, lvl, {x, ly, z}, bmask, nullptr, bench_seed + 3).size();
                        ++total_cells;
                    }
                }
            }
            const double ml_ms = std::chrono::duration<double, std::milli>(Clock::now() - ml0).count();
            std::cout << "[LOD] build_lod_mesh realistic L1..L6 seam-heavy (" << total_cells << " cells): "
                      << ml_ms << " ms (" << (ml_ms * 1000.0 / total_cells) << " us/cell, quads=" << total_q << ")\n";
        }

        // 4. Client native chunk meshing + sky BFS + block light + AO
        {
            World w(1024);
            w.set_terrain_version(TerrainVersion::realistic);
            w.set_seed(bench_seed + 4);
            // Place a few lamps to exercise block-light propagation too:
            w.set({4, 34, 4}, red_lamp);
            w.set({-12, 20, 8}, blue_lamp);
            Cache cache;
            for (int cz = -4; cz <= 4; ++cz) {
                for (int cx = -4; cx <= 4; ++cx) {
                    auto sk = std::make_shared<SkyColumn>();
                    const auto sl = w.sky_layers(cx, cz);
                    sk->heights = sl->all;
                    sk->solid = sl->solid;
                    sk->filtered = true;
                    cache.set_sky({cx, 0, cz}, sk);
                    for (int cy = -3; cy <= 4; ++cy) {
                        auto cc = std::make_shared<CachedChunk>();
                        cc->blocks = w.view_chunk({cx, cy, cz});
                        cc->empty = std::all_of(cc->blocks.begin(), cc->blocks.end(), [](Voxel v) { return v == air; });
                        cc->index_lamps();
                        cache.set({cx, cy, cz}, cc);
                    }
                }
            }
            // Benchmark cold-memo full world-view meshing of all 294 chunks:
            auto tm0 = Clock::now();
            Cache mesh_cache = cache;
            std::uint64_t mhash = 1469598103934665603ULL;
            std::size_t n_quads = 0;
            int meshed = 0;
            for (int cy = -2; cy <= 3; ++cy) {
                for (int cz = -3; cz <= 3; ++cz) {
                    for (int cx = -3; cx <= 3; ++cx) {
                        const auto quads = build_terrain_mesh(mesh_cache, {cx, cy, cz});
                        n_quads += quads.size();
                        for (const auto& q : quads) {
                            mhash = (mhash ^ std::uint64_t(q.material) ^ (std::uint64_t(q.light_key) << 8) ^
                                     (std::uint64_t(q.ambient[0] + q.ambient[2] * 4) << 24)) * 1099511628211ULL;
                        }
                        ++meshed;
                    }
                }
            }
            const double tm_ms = std::chrono::duration<double, std::milli>(Clock::now() - tm0).count();
            std::cout << "[FPS] build_terrain_mesh+SkyBFS+Light+AO (" << meshed << " chunks): "
                      << tm_ms << " ms (" << (tm_ms * 1000.0 / meshed) << " us/chunk, quads=" << n_quads
                      << ", hash=" << mhash << ")\n";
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
        CHECK(build_lod_mesh(TerrainVersion::realistic, 2, {0, -160, 0}, 0x0FFFu, nullptr, 12345ULL).empty());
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

        // 1. Regression for Photo 1 (subterranean hollow-mountain B0 boundary inside alpine cave):
        // Seed 4603899938602067733, XYZ = (-10993.90, 8947.00, 25464.38), D = 12, LOD 4096.
        {
            constexpr std::uint64_t cave_seed = 4603899938602067733ULL;
            const Vec3 eye_chunk{fdiv_i64(-10994, 16), fdiv_i64(8947, 16), fdiv_i64(25464, 16)};
            const auto cave_layout = LodLayout::compute(eye_chunk, 12, 256);
            const auto l1_targets = build_lod_level_targets(cave_layout, 1, TerrainVersion::realistic, nullptr, cave_seed);
            const std::int64_t cave_ly = fdiv_i64(eye_chunk.y, 2);
            std::size_t sub_cap_cells = 0;
            std::size_t sub_cap_quads = 0;
            for (const auto& t : l1_targets) {
                if (t.cell.coord.y == cave_ly && (t.border_mask & 0x003Fu) != 0u) {
                    ++sub_cap_cells;
                    const auto qlist = build_lod_mesh(TerrainVersion::realistic, 1, t.cell.coord, t.border_mask, nullptr, cave_seed);
                    CHECK(!qlist.empty());
                    for (const auto& q : qlist) {
                        // Subterranean boundary cap faces must be dark cave stone (no daylight seam skirt!)
                        CHECK((q.light_key & lod_seam_skirt_flag) == 0u);
                        CHECK((q.light_key & 15u) <= 2u);
                    }
                    sub_cap_quads += qlist.size();
                }
            }
            CHECK(sub_cap_cells >= 24);
            CHECK(sub_cap_quads >= sub_cap_cells);
        }

        // 2. Regression for Photo 2 & Photo 6 (steep alpine LOD vertical bounds + B0 LOD 1 fallback targets):
        // Seed 4603899938602067733, XYZ = (-11583.34, 12089.83, 27803.13), D = 12, LOD 4096.
        {
            constexpr std::uint64_t mtn_seed = 4603899938602067733ULL;
            const Vec3 mtn_chunk{fdiv_i64(-11583, 16), fdiv_i64(12090, 16), fdiv_i64(27803, 16)};
            const auto mtn_layout = LodLayout::compute(mtn_chunk, 12, 256);
            const auto b0_fb = build_lod_b0_fallback_targets(mtn_layout, TerrainVersion::realistic, nullptr, mtn_seed);
            CHECK(!b0_fb.empty());
            for (std::size_t i = 0; i < b0_fb.size(); ++i) {
                CHECK(mtn_layout.contains_b0_fallback_cell(b0_fb[i].cell));
                CHECK(!mtn_layout.contains_lod_cell(b0_fb[i].cell));
                CHECK((b0_fb[i].border_mask & lod_b0_fallback_mask_flag) != 0u);
                if (i > 0) CHECK(b0_fb[i].approx_horiz_dist + 1e-3f >= b0_fb[i - 1].approx_horiz_dist);
            }
            // Verify realistic_region_vertical_bounds encloses sampled terrain heights across steep alpine cells:
            for (int dz = -2; dz <= 2; ++dz) {
                for (int dx = -2; dx <= 2; ++dx) {
                    const std::int64_t rx0 = -11583 + dx * 1024;
                    const std::int64_t rz0 = 27803 + dz * 1024;
                    int bmin = 0, bmax = 0;
                    realistic_region_vertical_bounds(rx0, rz0, 1024, mtn_seed, bmin, bmax);
                    for (int sz = 0; sz <= 4; ++sz) {
                        for (int sx = 0; sx <= 4; ++sx) {
                            const int h = terrain_ground_height(TerrainVersion::realistic,
                                                                rx0 + sx * 256, rz0 + sz * 256, mtn_seed);
                            CHECK(h >= bmin && h <= bmax);
                        }
                    }
                }
            }
        }

        // 3. Regression for CachedChunk::face_connectivity & ChunkVisibilityCuller (Photo 1 & Photo 6):
        {
            CachedChunk empty_ch{};
            empty_ch.empty = true;
            empty_ch.index_lamps();
            CHECK(empty_ch.effective_face_connectivity() == 0x7FFFu);

            CachedChunk unif_stone{};
            unif_stone.empty = false;
            unif_stone.uniform = int(stone);
            unif_stone.blocks.fill(stone);
            CHECK(unif_stone.effective_face_connectivity() == 0u);

            CachedChunk unif_water{};
            unif_water.empty = false;
            unif_water.uniform = int(water);
            unif_water.blocks.fill(water);
            CHECK(unif_water.effective_face_connectivity() == 0x7FFFu);

            // L-shaped tunnel connecting -X (face 0) to +Z (face 5), plus isolated pocket touching +Y (face 3):
            CachedChunk tunnel_ch{};
            tunnel_ch.empty = false;
            tunnel_ch.blocks.fill(stone);
            for (int x = 0; x <= 8; ++x) tunnel_ch.blocks[index(x, 8, 8)] = air;
            for (int z = 8; z <= 15; ++z) tunnel_ch.blocks[index(8, 8, z)] = air;
            tunnel_ch.blocks[index(3, 15, 3)] = air; // dead-end pocket on +Y face
            tunnel_ch.index_lamps();
            CHECK(tunnel_ch.effective_face_connectivity() == chunk_face_pair_bit(0, 5));

            // Mountain occlusion grid: camera at (0, 2, 0) in open air; solid rock slab at y = 0..-1;
            // sealed cavern at (4, -3, 4) must be culled, while open sky chunk (4, 3, 4) & L-tunnel entrance remain visible!
            std::unordered_map<Vec3, const CachedChunk*, Vec3Hash> mock_world;
            for (int y = -5; y <= 0; ++y)
                for (int z = -8; z <= 8; ++z)
                    for (int x = -8; x <= 8; ++x)
                        mock_world[{x, y, z}] = &unif_stone;
            // Carve sealed underground cavern at (4, -3, 4) and (5, -3, 4):
            mock_world[{4, -3, 4}] = &empty_ch;
            mock_world[{5, -3, 4}] = &empty_ch;
            // Carve open vertical shaft at (-3, 0, 0) -> (-3, -1, 0) -> (-3, -2, 0):
            mock_world[{-3, 0, 0}] = &empty_ch;
            mock_world[{-3, -1, 0}] = &empty_ch;
            mock_world[{-3, -2, 0}] = &empty_ch;

            ChunkVisibilityCuller culler;
            culler.update({0, 2, 0}, 8.0, 40.0, 8.0, 8, 1ULL, [&](Vec3 c) noexcept -> const CachedChunk* {
                auto it = mock_world.find(c);
                return (it != mock_world.end()) ? it->second : &empty_ch;
            });
            CHECK(culler.is_visible({4, 3, 4}));     // open sky chunk
            CHECK(culler.is_visible({-3, 0, 0}));    // open shaft mouth
            CHECK(culler.is_visible({-3, -2, 0}));   // visible down open shaft
            CHECK(!culler.is_visible({4, -3, 4}));   // sealed subterranean cave is 100% culled!
            CHECK(!culler.is_visible({5, -3, 4}));   // adjacent sealed cave room also culled!
        }

        // 4. Regression for isotropic near-camera 3D chunk streaming sphere (Photo 6):
        {
            const auto& ord = *detail::ordered_offsets(16, true);
            std::size_t worst_near_idx = 0;
            std::size_t far_horiz_idx = ord.size();
            for (std::size_t i = 0; i < ord.size(); ++i) {
                const auto& v = ord[i];
                if (v.x * v.x + v.y * v.y + v.z * v.z <= 36) worst_near_idx = std::max(worst_near_idx, i);
                if (v.x == 14 && v.y == 0 && v.z == 0) far_horiz_idx = std::min(far_horiz_idx, i);
            }
            CHECK(worst_near_idx < far_horiz_idx);
        }

        // 5. Regression for Photo 4 & Photo 5 (cliff cave portals carved & shaded in LOD 1..3):
        // Seed 13632829997576124252, cliff & cave mouth around (-2382.73, 104.00, 4821.94).
        {
            constexpr std::uint64_t cliff_seed = 13632829997576124252ULL;
            const std::int64_t lx_c = fdiv_i64(-2383, 32);
            const std::int64_t ly_c = fdiv_i64(104, 32);
            const std::int64_t lz_c = fdiv_i64(4822, 32);
            bool saw_shaded_lod_cave_portal = false;
            for (int dz = -2; dz <= 2 && !saw_shaded_lod_cave_portal; ++dz) {
                for (int dx = -2; dx <= 2 && !saw_shaded_lod_cave_portal; ++dx) {
                    for (int dy = -1; dy <= 1 && !saw_shaded_lod_cave_portal; ++dy) {
                        const auto mq = build_lod_mesh(TerrainVersion::realistic, 1,
                                                       {lx_c + dx, ly_c + dy, lz_c + dz}, 0u, nullptr, cliff_seed);
                        for (const auto& q : mq) {
                            if ((q.light_key & lod_seam_skirt_flag) == 0u && (q.light_key & 15u) <= 5u) {
                                saw_shaded_lod_cave_portal = true;
                                break;
                            }
                        }
                    }
                }
            }
            CHECK(saw_shaded_lod_cave_portal);
        }

        // 6. Regression for vast interior 3D LOD caverns (LOD 1 & LOD 2 open halls, floor/ceiling relief, no blind wall):
        {
            constexpr std::uint64_t cave_seed = 4603899938602067733ULL;
            const Vec3 player_chunk{fdiv_i64(-10994, 16), fdiv_i64(8947, 16), fdiv_i64(25464, 16)};
            const auto layout_cave = LodLayout::compute(player_chunk, 12, 128);
            const auto l2_targets = build_lod_level_targets(layout_cave, 2, TerrainVersion::realistic, nullptr, cave_seed);
            int l2_sub_cave_cells = 0;
            int l2_floor_quads = 0;
            int l2_ceiling_quads = 0;
            for (const auto& t : l2_targets) {
                std::int64_t c_ly0 = 0, c_ly1 = 0;
                lod_column_vertical_bounds(TerrainVersion::realistic, 2, t.cell.coord.x, t.cell.coord.z, c_ly0, c_ly1, cave_seed);
                if (t.cell.coord.y >= c_ly0 - 1) continue;
                const auto qlist = build_lod_mesh(TerrainVersion::realistic, 2, t.cell.coord, t.border_mask, nullptr, cave_seed);
                if (qlist.empty()) continue;
                ++l2_sub_cave_cells;
                for (const auto& q : qlist) {
                    CHECK((q.light_key & lod_seam_skirt_flag) == 0u);
                    CHECK((q.light_key & 15u) <= 2u);
                    if (q.axis == 1 && q.direction > 0) ++l2_floor_quads;
                    if (q.axis == 1 && q.direction < 0) ++l2_ceiling_quads;
                }
            }
            CHECK(l2_sub_cave_cells > 0);
            CHECK(l2_floor_quads > 0 && l2_ceiling_quads > 0);
        }

        // 7. Regression for exact water & frozen lake ice elevation parity across LOD 1..5 + LOD biome ecotone dithering:
        {
            constexpr std::uint64_t ecotone_seed = 17997323521811480393ULL;
            std::unordered_set<Voxel> lod2_surf_mats;
            const std::int64_t lx0 = fdiv_i64(275, 64), lz0 = fdiv_i64(-256, 64);
            for (int dz = -2; dz <= 2; ++dz) {
                for (int dx = -2; dx <= 2; ++dx) {
                    std::int64_t ly0 = 0, ly1 = 0;
                    lod_column_vertical_bounds(TerrainVersion::realistic, 2, lx0 + dx, lz0 + dz, ly0, ly1, ecotone_seed);
                    for (std::int64_t ly = ly0; ly <= ly1; ++ly) {
                        const auto mq = build_lod_mesh(TerrainVersion::realistic, 2, {lx0 + dx, ly, lz0 + dz}, 0u, nullptr, ecotone_seed);
                        for (const auto& q : mq) {
                            if (q.axis == 1 && q.direction > 0 &&
                                (q.material == grass || q.material == snow || q.material == gravel ||
                                 q.material == podzol || q.material == peat || q.material == moss ||
                                 q.material == stone || q.material == dirt || q.material == loam || q.material == sand)) {
                                lod2_surf_mats.insert(q.material);
                            }
                        }
                    }
                }
            }
            CHECK(lod2_surf_mats.size() >= 2u);

            // Scan for an ocean/lake column and a frozen water column to verify exact Y = water_y + 1 parity across LOD rings:
            constexpr std::uint64_t water_seed = 15542106996461110056ULL;
            bool checked_liquid_parity = false;
            bool checked_frozen_ice_lod = false;
            for (int step = -40; step <= 40 && (!checked_liquid_parity || !checked_frozen_ice_lod); ++step) {
                const std::int64_t wx = std::int64_t(step) * 512 + 256;
                for (int zstep = -40; zstep <= 40 && (!checked_liquid_parity || !checked_frozen_ice_lod); ++zstep) {
                    const std::int64_t wz = std::int64_t(zstep) * 512 + 256;
                    const auto col = sample_realistic_column(wx, wz, water_seed);
                    if (col.water_y <= col.ground_y + 4) continue;
                    const bool is_frozen = ((col.flags & 64u) != 0u);
                    if (is_frozen && checked_frozen_ice_lod) continue;
                    if (!is_frozen && checked_liquid_parity) continue;

                    // Verify neighboring samples agree on flat lake/sea level:
                    const auto col_b = sample_realistic_column(wx + 24, wz + 24, water_seed);
                    if (col_b.water_y != col.water_y || col_b.water_y <= col_b.ground_y + 4) continue;
                    if (((col_b.flags & 64u) != 0u) != is_frozen) continue;

                    for (int lv = 1; lv <= 4; ++lv) {
                        const std::int64_t s = std::int64_t{1} << lv;
                        const std::int64_t cw = 16 * s;
                        const Vec3 lc{fdiv_i64(wx, cw), fdiv_i64(col.water_y, cw), fdiv_i64(wz, cw)};
                        const auto mq = build_lod_mesh(TerrainVersion::realistic, lv, lc, 0u, nullptr, water_seed);
                        bool found_surf = false;
                        for (const auto& q : mq) {
                            if (q.axis == 1 && q.direction > 0 && (q.material == water || q.material == ice)) {
                                const std::int64_t world_qy = lc.y * cw + q.corners[0].y;
                                if (world_qy == std::int64_t(col.water_y) + 1) {
                                    found_surf = true;
                                    if (is_frozen) CHECK(q.material == ice);
                                    else CHECK(q.material == water);
                                }
                            }
                        }
                        CHECK(found_surf);
                    }
                    if (is_frozen) checked_frozen_ice_lod = true;
                    else checked_liquid_parity = true;
                }
            }
            CHECK(checked_liquid_parity);
            CHECK(checked_frozen_ice_lod);
        }

        // 8. Regression for exact border_mask parity, surface-priority ordering, and smooth LOD meshing:
        {
            constexpr std::uint64_t surf_seed = 777123456789ULL;
            // Player high above any mountain peak (chunk Y = 25 => world Y ~ 408):
            const auto surf_layout = LodLayout::compute(Vec3{0, 25, 0}, 8, 64);
            for (int lv = 1; lv <= surf_layout.max_level; ++lv) {
                const auto tgts = build_lod_level_targets(surf_layout, lv, TerrainVersion::realistic, nullptr, surf_seed);
                for (const auto& t : tgts) {
                    // Crucial invariant: target border_mask MUST equal layout.border_mask so GLScene never rejects completed LOD meshes!
                    CHECK(t.border_mask == surf_layout.border_mask(lv, t.cell.coord));
                    std::int64_t c_ly0 = 0, c_ly1 = 0;
                    lod_column_vertical_bounds(TerrainVersion::realistic, lv, t.cell.coord.x, t.cell.coord.z, c_ly0, c_ly1, surf_seed);
                    if (t.cell.coord.y >= c_ly0) {
                        CHECK(!t.subterranean);
                    }
                }
            }

            // Smooth LOD mesh + LodMeshWorker smooth_geometry signature isolation:
            const Vec3 test_lc{1, 1, 1};
            const auto bmask = surf_layout.border_mask(2, test_lc);
            const auto smooth_lod = build_lod_mesh_smooth(TerrainVersion::realistic, 2, test_lc, bmask, nullptr, surf_seed);
            CHECK(!smooth_lod.empty());
            for (const auto& q : smooth_lod) {
                for (const auto& v : q.verts) {
                    const float nl = std::sqrt(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz);
                    CHECK(std::abs(nl - 1.0f) < 2e-3f);
                    CHECK(v.ao >= 0.25f && v.ao <= 1.001f);
                }
            }

            LodMeshWorker<int> worker(
                [](const std::vector<MeshQuad>& qs) { return std::vector<int>(qs.size() * 6, 1); },
                2,
                [](const std::vector<SmoothQuad>& qs) { return std::vector<int>(qs.size() * 6, 2); }
            );
            const LodCell wcell{2, test_lc};
            const LodMeshWorker<int>::Signature sig_cubic{TerrainVersion::realistic, bmask, 0u, surf_seed, false};
            const LodMeshWorker<int>::Signature sig_smooth{TerrainVersion::realistic, bmask, 0u, surf_seed, true};
            CHECK(sig_cubic != sig_smooth);
            CHECK(worker.submit(wcell, sig_smooth, nullptr));
            LodMeshWorker<int>::Result wres{};
            bool got_res = false;
            for (int spin = 0; spin < 200 && !(got_res = worker.pop(wres)); ++spin) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            CHECK(got_res);
            CHECK(wres.signature == sig_smooth);
            CHECK(wres.vertices.size() == smooth_lod.size() * 6 && !wres.vertices.empty() && wres.vertices[0] == 2);
        }
    }

    std::cout << "3D LOD octree layout (including X2 L7), tree summaries, smooth LOD meshes, skirts, edits and worker verified\n";
    return 0;
}
