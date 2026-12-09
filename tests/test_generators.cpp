#include "voxgie/world.hpp"
#include "voxgie/generators.hpp"
#include "voxgie/world_catalog.hpp"
#include "voxgie/storage.hpp"
#include "voxgie/lod.hpp"
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << ": " << #cond << "\n"; \
        return 1; \
    } \
} while (0)

int main() {
    using namespace voxgie;

    // 1. Generator preset <-> TerrainVersion round-trips & locked Custom preset
    CHECK(is_generator_preset_locked(WorldGeneratorPreset::custom));
    CHECK(!is_generator_preset_locked(WorldGeneratorPreset::realistic));
    for (auto preset : all_generator_presets) {
        const auto tv = preset_to_terrain_version(preset);
        if (!is_generator_preset_locked(preset)) {
            CHECK(terrain_version_to_preset(tv) == preset);
        }
        const auto tag = terrain_version_tag(tv);
        CHECK(parse_terrain_version_tag(tag) == tv);
    }
    CHECK(parse_terrain_version_tag("realistic") == TerrainVersion::realistic);
    CHECK(parse_terrain_version_tag("realistic-10") == TerrainVersion::realistic);
    CHECK(parse_terrain_version_tag("flat") == TerrainVersion::flat);
    CHECK(parse_terrain_version_tag("flat-8") == TerrainVersion::flat);
    CHECK(parse_terrain_version_tag("islands") == TerrainVersion::islands);
    CHECK(parse_terrain_version_tag("islands-9") == TerrainVersion::islands);
    CHECK(parse_terrain_version_tag("biomes-7") == TerrainVersion::biomes);
    CHECK(parse_terrain_version_tag("canopy-6") == TerrainVersion::canopy);
    CHECK(!parse_terrain_version_tag("unknown_gen").has_value());

    // Seed generation & parsing
    {
        const auto s1 = generate_random_world_seed();
        const auto s2 = generate_random_world_seed();
        CHECK(s1 != 0 && s2 != 0 && s1 != s2);
        CHECK(parse_world_seed_input("") != 0);
        CHECK(parse_world_seed_input("   ") != 0);
        CHECK(parse_world_seed_input("424242") == 424242ULL);
        CHECK(parse_world_seed_input("Everest Peak") == parse_world_seed_input("Everest Peak"));
        CHECK(parse_world_seed_input("Everest Peak") != parse_world_seed_input("Karst Cavern"));
    }

    // 2. Flat generator verification (flat_ground_y = 0)
    {
        World flat_w;
        flat_w.set_terrain_version(TerrainVersion::flat);
        CHECK(flat_w.get({0, flat_ground_y, 0}) == grass);
        CHECK(flat_w.get({0, flat_ground_y - 1, 0}) == dirt);
        CHECK(flat_w.get({0, flat_ground_y - 12, 0}) == dirt);
        CHECK(flat_w.get({0, flat_ground_y - 13, 0}) == stone);
        CHECK(flat_w.get({0, flat_ground_y + 1, 0}) == air);
        CHECK(flat_w.get({500, -120, -500}) == stone);

        CHECK(flat_w.known_uniform_chunk({0, 5, 0}, false) == air);
        CHECK(flat_w.known_uniform_chunk({0, -2, 0}, false) == stone);

        for (int cy = -2; cy <= 2; ++cy) {
            const Vec3 c{2, cy, -3};
            const Chunk ch = flat_w.chunk(c);
            for (int y = 0; y < 16; ++y)
                for (int z = 0; z < 16; ++z)
                    for (int x = 0; x < 16; ++x)
                        CHECK(ch[index(x, y, z)] == flat_w.get({c.x * 16 + x, c.y * 16 + y, c.z * 16 + z}));
        }
        const auto sky = flat_w.sky_layers(0, 0);
        CHECK(sky.has_value());
        for (auto v : sky->all) CHECK(v == flat_ground_y);

        LodEditSnapshot snap;
        const auto quads = build_lod_mesh(TerrainVersion::flat, 1, {0, -1, 0}, 0, &snap);
        CHECK(!quads.empty());
    }

    // 3. Sky Islands generator verification: sanctuary island, void below, chunk==get parity, LOD
    {
        World isl_w;
        isl_w.set_terrain_version(TerrainVersion::islands);
        const auto origin_col = sample_island_column(0, 0);
        CHECK(origin_col.any());
        CHECK(origin_col.lower.valid());
        CHECK(isl_w.get({0, origin_col.lower.top_y, 0}) != air);
        // Below the island bottom must be open air/void, NOT infinite stone!
        CHECK(isl_w.get({0, origin_col.lower.bot_y - 4, 0}) == air);
        CHECK(isl_w.get({0, -200, 0}) == air);

        CHECK(isl_w.known_uniform_chunk({0, -10, 0}, false) == air);
        CHECK(isl_w.known_uniform_chunk({0, 25, 0}, false) == air);

        // Verify open-void (-16385) and solid island sky columns both exist
        bool saw_air_column = false;
        bool saw_solid_island = false;
        for (int cz = -8; cz <= 8; ++cz) {
            for (int cx = -8; cx <= 8; ++cx) {
                const auto sky = isl_w.sky_layers(cx, cz);
                CHECK(sky.has_value());
                for (auto s : sky->all) {
                    if (s == -vertical_coordinate_limit - 1) saw_air_column = true;
                    if (s > 0) saw_solid_island = true;
                }
            }
        }
        CHECK(saw_air_column);
        CHECK(saw_solid_island);

        // Exact chunk() == get() parity across floating islands, edges, void, and island trees
        for (int cz = -2; cz <= 2; ++cz) {
            for (int cx = -2; cx <= 2; ++cx) {
                for (int cy = 1; cy <= 8; ++cy) {
                    const Vec3 c{cx, cy, cz};
                    const Chunk ch = isl_w.chunk(c);
                    for (int y = 0; y < 16; ++y)
                        for (int z = 0; z < 16; ++z)
                            for (int x = 0; x < 16; ++x)
                                CHECK(ch[index(x, y, z)] == isl_w.get({c.x * 16 + x, c.y * 16 + y, c.z * 16 + z}));
                }
            }
        }

        // Verify distant LOD meshing across floating islands around origin
        LodEditSnapshot snap;
        bool any_lod1 = false, any_lod2 = false;
        for (int cy = 1; cy <= 6; ++cy) {
            if (!build_lod_mesh(TerrainVersion::islands, 1, {0, cy, 0}, 0, &snap).empty()) any_lod1 = true;
        }
        for (int cy = 0; cy <= 3; ++cy) {
            if (!build_lod_mesh(TerrainVersion::islands, 2, {0, cy, 0}, 0, &snap).empty()) any_lod2 = true;
        }
        CHECK(any_lod1);
        CHECK(any_lod2);
    }

    // 4. Unlimited WorldCatalog + Storage::load integration (30 worlds across all 6 languages & 4 generators)
    {
        const auto tmp_root = std::filesystem::temp_directory_path() / "voxgie_world_catalog_test";
        std::error_code ec;
        std::filesystem::remove_all(tmp_root, ec);

        const std::vector<std::string> names = {
            "Alpha Realistic",
            "Classic Nostalgia",
            "Superflat Lab",
            "Sky Archipelago",
            "\xd0\x9d\xd0\xbe\xd0\xb2\xd1\x8b\xd0\xb9 \xd0\xbc\xd0\xb8\xd1\x80",
            "\xd0\x92\xd0\xb0\xd0\xb9\xd0\xb1 \xd0\x9e\xd1\x81\xd1\x82\xd1\x80\xd0\xbe\xd0\xb2\xd0\xb0",
            "Gr\xc3\xbcne Inseln",
            "Islas M\xc3\xa1gicas",
            "\xe6\xb5\xae\xe7\xa9\xba\xe7\xbe\xa4\xe5\xb2\x9b\xe4\xb8\x96\xe7\x95\x8c",
        };
        // Locked Custom generator must fail world creation cleanly
        {
            std::string locked_err;
            CHECK(!create_new_world(tmp_root, "Blocked Custom", WorldGeneratorPreset::custom, locked_err).has_value());
            CHECK(!locked_err.empty());
        }

        std::vector<WorldEntry> created_entries;
        for (int i = 0; i < 30; ++i) {
            std::string err;
            const auto preset = all_generator_presets[std::size_t(i) % 4];
            const std::string title = names[std::size_t(i) % names.size()] + " #" + std::to_string(i + 1);
            const std::string seed_in = (i % 3 == 0) ? "" : std::to_string(100000 + i * 7919);
            auto entry = create_new_world(tmp_root, title, preset, err, seed_in);
            CHECK(entry.has_value() && err.empty());
            CHECK(entry->display_name == title);
            CHECK(entry->terrain_version == preset_to_terrain_version(preset));
            CHECK(entry->seed != 0);
            if (!seed_in.empty()) CHECK(entry->seed == std::stoull(seed_in));
            created_entries.push_back(*entry);
        }

        auto listed = list_saved_worlds(tmp_root);
        CHECK(listed.size() == 30);

        // Open one Realistic world and one Islands world via Storage::load and verify seed + TerrainVersion!
        {
            const auto& real_entry = created_entries[0]; // index 0 -> realistic
            World loaded_real;
            Storage st_real(real_entry.path);
            st_real.load(loaded_real);
            CHECK(loaded_real.terrain_version() == TerrainVersion::realistic);
            CHECK(loaded_real.seed() == real_entry.seed);

            const auto& isl_entry = created_entries[3]; // index 3 -> islands
            World loaded_w;
            Storage st(isl_entry.path);
            st.load(loaded_w);
            CHECK(loaded_w.terrain_version() == TerrainVersion::islands);
            CHECK(loaded_w.seed() == isl_entry.seed);
        }

        // Reject path traversal on delete
        {
            std::string err;
            CHECK(!delete_saved_world(tmp_root, "../escape", err));
            CHECK(!delete_saved_world(tmp_root, "a/b", err));
        }

        // Delete 5 worlds and verify 25 remain
        for (int i = 0; i < 5; ++i) {
            std::string err;
            CHECK(delete_saved_world(tmp_root, created_entries[std::size_t(i)].folder_id, err));
        }
        CHECK(list_saved_worlds(tmp_root).size() == 25);

        std::filesystem::remove_all(tmp_root, ec);
    }

    // 5. Realistic-10 generator: wide 3D biomes, open plains + multi-km peaks, realistic caves (NO ores), seed variance, LOD
    {
        // Different seeds must produce genuinely different landscapes!
        bool seed_diff = false;
        for (std::int64_t x = -4000; x <= 4000 && !seed_diff; x += 500) {
            if (terrain_ground_height(TerrainVersion::realistic, x, 2000, 111111ULL) !=
                terrain_ground_height(TerrainVersion::realistic, x, 2000, 999999ULL)) {
                seed_diff = true;
            }
        }
        CHECK(seed_diff);

        // Scan macro domain to confirm BOTH broad open flat plains AND multi-kilometer peaks exist!
        int max_peak_y = 0;
        std::int64_t peak_x = 0, peak_z = 0;
        int open_plain_cols = 0;
        for (std::int64_t z = -120000; z <= 120000; z += 1500) {
            for (std::int64_t x = -120000; x <= 120000; x += 1500) {
                const auto col = sample_earth_column(TerrainVersion::realistic, x, z, 777777ULL);
                if (col.ground_y > max_peak_y) {
                    max_peak_y = col.ground_y;
                    peak_x = x;
                    peak_z = z;
                }
                if (col.water_y <= col.ground_y && col.ground_y >= -20 && col.ground_y <= 320 && col.slope <= 2) {
                    ++open_plain_cols;
                }
            }
        }
        CHECK(open_plain_cols >= 250);  // Abundant open, gentle, buildable plains/valleys!
        CHECK(max_peak_y >= 45000);     // Everest-class massifs (> 4.5 km up to 8.85 km)!
        CHECK(max_peak_y <= realistic_max_summit_y);

        // Regression guard across 25 seeds: spawn at (0,0) must NEVER sit at the bottom of an
        // artificial crater/pit or be enclosed by towering above-cloud walls on every seed!
        for (std::uint64_t s = 1; s <= 25; ++s) {
            const std::uint64_t test_seed = s * 0x9E3779B97F4A7C15ULL;
            const auto c0 = sample_earth_column_fast(TerrainVersion::realistic, 0, 0, test_seed);
            CHECK(c0.ground_y >= 8);
            CHECK(c0.water_y <= c0.ground_y);

            double sum_r20 = 0.0;
            int open_r500_dirs = 0;
            for (int a = 0; a < 8; ++a) {
                const double ang = double(a) * (6.283185307179586 / 8.0);
                const double ca = std::cos(ang), sa = std::sin(ang);
                const int y_r20 = sample_earth_column_fast(
                    TerrainVersion::realistic, std::llround(ca * 200.0), std::llround(sa * 200.0), test_seed).ground_y;
                const int y_r110 = sample_earth_column_fast(
                    TerrainVersion::realistic, std::llround(ca * 1100.0), std::llround(sa * 1100.0), test_seed).ground_y;
                const int y_r500 = sample_earth_column_fast(
                    TerrainVersion::realistic, std::llround(ca * 5000.0), std::llround(sa * 5000.0), test_seed).ground_y;
                sum_r20 += double(y_r20);
                // No multi-kilometer cliff ring at r = 110 m (stay below cloud base 1140 voxels):
                CHECK(y_r110 < 1140);
                if (y_r500 < 1600) ++open_r500_dirs;
            }
            // No local sinkhole right at (0,0) relative to r = 20 m ring:
            CHECK((sum_r20 / 8.0) - double(c0.ground_y) < 120.0);
            // Wide open lowland/hill horizons in almost all directions at r = 500 m:
            CHECK(open_r500_dirs >= 6);
        }

        // Verify realistic_region_vertical_bounds conservatively envelopes actual surface heights across LOD spans:
        for (int span : {32, 64, 128, 256, 512}) {
            for (std::int64_t rz = -12000; rz <= 12000; rz += 6000) {
                for (std::int64_t rx = -12000; rx <= 12000; rx += 6000) {
                    int bmin = 0, bmax = 0;
                    realistic_region_vertical_bounds(rx, rz, span, 777777ULL, bmin, bmax);
                    const int step = span / 4;
                    for (int dz = 0; dz <= span; dz += step) {
                        for (int dx = 0; dx <= span; dx += step) {
                            const auto c = sample_earth_column(TerrainVersion::realistic, rx + dx, rz + dz, 777777ULL);
                            CHECK(c.ground_y >= bmin);
                            CHECK(std::max(c.ground_y, c.water_y) <= bmax);
                        }
                    }
                }
            }
        }

        // Verify 3D vertical biome zonation on lowland, high mountain summit, & underground caverns
        const Biome lowland_b = biome_at_3d(TerrainVersion::realistic, 777777ULL, {0, 30, 0});
        const Biome summit_b = biome_at_3d(TerrainVersion::realistic, 777777ULL, {peak_x, max_peak_y + 8, peak_z});
        const Biome cave_b = biome_at_3d(TerrainVersion::realistic, 777777ULL, {0, -250, 0});
        const Biome deep_b = biome_at_3d(TerrainVersion::realistic, 777777ULL, {peak_x, -2600, peak_z});
        CHECK(summit_b == Biome::glacier || summit_b == Biome::alpine);
        CHECK(cave_b >= Biome::limestone_caverns && cave_b <= Biome::basalt_depths);
        CHECK(deep_b == Biome::basalt_depths);
        CHECK(lowland_b != deep_b && lowland_b != cave_b);
        std::cout << "Realistic-10 stats: max_peak_y=" << max_peak_y << " (" << (max_peak_y / 10) << " m), open_plain_cols=" << open_plain_cols << "\n";

        // Verify realistic cave carving underground AND strictly valid natural materials (0..max_material = 63)
        World real_w;
        real_w.set_terrain_version(TerrainVersion::realistic);
        real_w.set_seed(777777ULL);
        int cave_air_voxels = 0;
        int cave_solid_voxels = 0;
        for (std::int64_t z = -1600; z <= 1600; z += 64) {
            for (std::int64_t x = -1600; x <= 1600; x += 64) {
                const auto col = sample_earth_column_fast(TerrainVersion::realistic, x, z, 777777ULL);
                for (int d = 60; d <= 900; d += 28) {
                    const Voxel v = real_w.get({x, std::int64_t(col.ground_y) - d, z});
                    CHECK(v <= max_material);
                    if (v == air) ++cave_air_voxels;
                    else ++cave_solid_voxels;
                }
            }
        }
        CHECK(cave_air_voxels > 25);
        CHECK(cave_solid_voxels > 500);

        // Verify chunk() == get() parity on both spawn lowland AND high mountain peak!
        const int surf_cy = static_cast<int>(sample_earth_column_fast(TerrainVersion::realistic, 0, 0, 777777ULL).ground_y / 16);
        for (int cy = surf_cy - 3; cy <= surf_cy + 2; ++cy) {
            const Vec3 c{0, cy, 0};
            const Chunk ch = real_w.chunk(c);
            for (int y = 0; y < 16; ++y)
                for (int z = 0; z < 16; ++z)
                    for (int x = 0; x < 16; ++x)
                        CHECK(ch[index(x, y, z)] == real_w.get({c.x * 16 + x, c.y * 16 + y, c.z * 16 + z}));
        }
        const std::int64_t pk_cx = peak_x / 16, pk_cz = peak_z / 16, pk_cy = max_peak_y / 16;
        {
            const Vec3 pc{pk_cx, pk_cy, pk_cz};
            const Chunk pch = real_w.chunk(pc);
            for (int y = 0; y < 16; ++y)
                for (int z = 0; z < 16; ++z)
                    for (int x = 0; x < 16; ++x)
                        CHECK(pch[index(x, y, z)] == real_w.get({pc.x * 16 + x, pc.y * 16 + y, pc.z * 16 + z}));
            const auto pk_sky = real_w.sky_layers(pk_cx, pk_cz);
            CHECK(pk_sky.has_value());
            std::int64_t max_sky_h = -100000;
            for (auto sh : pk_sky->solid) max_sky_h = std::max<std::int64_t>(max_sky_h, sh);
            CHECK(max_sky_h >= max_peak_y - 256);
        }

        // Verify LOD builds non-empty meshes around high realistic mountains!
        {
            LodEditSnapshot snap;
            const std::int64_t s = 1 << 4; // LOD 4 (256-voxel cells)
            const std::int64_t lx = static_cast<std::int64_t>(std::floor(double(peak_x) / double(16 * s)));
            const std::int64_t lz = static_cast<std::int64_t>(std::floor(double(peak_z) / double(16 * s)));
            const std::int64_t ly = static_cast<std::int64_t>(std::floor(double(max_peak_y) / double(16 * s)));
            bool any_peak_lod = false;
            for (std::int64_t dy = -1; dy <= 1; ++dy) {
                if (!build_lod_mesh(TerrainVersion::realistic, 4, {lx, ly + dy, lz}, 0, &snap, 777777ULL).empty()) {
                    any_peak_lod = true;
                }
            }
            CHECK(any_peak_lod);
        }

        // Verify known_uniform_chunk fast-paths & gen_cache_ coherency with World::set:
        {
            CHECK(real_w.known_uniform_chunk({0, surf_cy + 16, 0}, false) == air);
            CHECK(real_w.known_uniform_chunk({0, (realistic_stone_floor / 16) - 2, 0}, false) == stone);
            CHECK(!real_w.known_uniform_chunk({0, surf_cy, 0}, false).has_value());

            const Chunk warm = real_w.chunk({0, surf_cy + 1, 0});
            const Voxel prev = warm[index(3, 3, 3)];
            const Voxel next = (prev == stone) ? red_lamp : stone;
            CHECK(real_w.set({3, (surf_cy + 1) * 16 + 3, 3}, next));
            CHECK(real_w.chunk({0, surf_cy + 1, 0})[index(3, 3, 3)] == next);
            CHECK(real_w.known_uniform_chunk({0, surf_cy + 16, 0}, false).has_value());

            CHECK(real_w.set({0, (surf_cy + 16) * 16, 0}, stone));
            CHECK(!real_w.known_uniform_chunk({0, surf_cy + 16, 0}, false).has_value());

            World bio_w;
            bio_w.set_terrain_version(TerrainVersion::biomes);
            const int bio_cy = terrain_ground_height(TerrainVersion::biomes, 0, 0) / 16;
            CHECK(bio_w.known_uniform_chunk({0, bio_cy + 16, 0}, false) == air);
            CHECK(bio_w.known_uniform_chunk({0, bio_cy - 6, 0}, false) == stone);

            // Verify hydrostatic water table (zero stepped waterfalls/elevated water walls, zero dry holes below y=-4)
            // AND overflow-free chunk generation near extreme 64-bit coordinates!
            for (std::int64_t z = -4096; z <= 4096; z += 137) {
                for (std::int64_t x = -4096; x <= 4096; x += 137) {
                    const auto col = sample_earth_column_fast(TerrainVersion::realistic, x, z, 777777ULL);
                    if (col.ground_y < -4) {
                        CHECK(col.water_y == -4);
                    } else {
                        CHECK(col.water_y <= col.ground_y);
                    }
                }
            }
            const std::int64_t far_cx = (std::int64_t{1} << 35) + 17;
            const std::int64_t far_cz = -(std::int64_t{1} << 35) + 29;
            const auto far_col = sample_earth_column_fast(TerrainVersion::realistic, far_cx * 16 + 8, far_cz * 16 + 8, 777777ULL);
            const auto far_addr = address_of({far_cx * 16 + 8, far_col.ground_y, far_cz * 16 + 8});
            const Chunk far_surface = real_w.chunk(far_addr.chunk);
            CHECK(far_surface[index(far_addr.x, far_addr.y, far_addr.z)] != air);

            // Tall trees (> 96 voxels above ground) MUST NOT have their upper canopy chunks culled to air by known_uniform_chunk!
            bool verified_tall_canopy = false;
            for (int cell_z = -40; cell_z <= 40 && !verified_tall_canopy; ++cell_z) {
                for (int cell_x = -40; cell_x <= 40 && !verified_tall_canopy; ++cell_x) {
                    const auto ti = describe_world_tree(TerrainVersion::realistic, cell_x, cell_z, 777777ULL);
                    if (!ti.valid || ti.height < 105) continue;
                    const std::int64_t canopy_wx = ti.x + static_cast<std::int64_t>(std::llround(ti.lean_x));
                    const std::int64_t canopy_wz = ti.z + static_cast<std::int64_t>(std::llround(ti.lean_z));
                    const std::int64_t canopy_wy = ti.base_y + ti.height - 2;
                    const auto top_addr = address_of({canopy_wx, canopy_wy, canopy_wz});
                    const Chunk top_c = real_w.chunk(top_addr.chunk);
                    bool has_tree_vox = false;
                    for (Voxel v : top_c) {
                        if (v != air) { has_tree_vox = true; break; }
                    }
                    if (has_tree_vox) {
                        CHECK(!real_w.known_uniform_chunk(top_addr.chunk, false).has_value());
                        verified_tall_canopy = true;
                    }
                }
            }
            CHECK(verified_tall_canopy);

            // Verify new realistic biomes (16..27), diverse tree species, leafless deadwood snags, & branching bushes!
            int new_biome_hits = 0, new_species_trees = 0, dead_trees = 0, valid_bushes = 0;
            bool verified_bush_chunk = false;
            for (std::int64_t gz = -180; gz <= 180; gz += 3) {
                for (std::int64_t gx = -180; gx <= 180; gx += 3) {
                    const Biome b = biome_at(gx * 128, gz * 128, 777777ULL);
                    (void)b;
                    const Biome rb = biome_at_3d(TerrainVersion::realistic, 777777ULL,
                        {gx * 128, sample_earth_column_fast(TerrainVersion::realistic, gx * 128, gz * 128, 777777ULL).ground_y, gz * 128});
                    if (static_cast<std::uint8_t>(rb) >= static_cast<std::uint8_t>(Biome::savanna)) ++new_biome_hits;
                    const auto dt = describe_world_tree(TerrainVersion::realistic, gx, gz, 777777ULL);
                    if (dt.valid) {
                        if (dt.bark >= willow_bark && dt.bark <= dead_bark) ++new_species_trees;
                        if (dt.dead) {
                            CHECK(dt.leaves == air);
                            if (dead_trees == 0) {
                                const auto dead_ot = generate_biome_tree(gx, gz, 777777ULL, TerrainVersion::realistic);
                                for (const auto& [_, vec] : dead_ot.by_chunk)
                                    for (const auto& [__, mv] : vec)
                                        CHECK(!is_foliage(mv) && is_wood_or_bark_material(mv));
                            }
                            ++dead_trees;
                        }
                    }
                    const auto db = describe_world_bush(TerrainVersion::realistic, gx, gz, 777777ULL);
                    if (db.valid && !db.dead) {
                        ++valid_bushes;
                        if (!verified_bush_chunk) {
                            const auto bush_ot = generate_world_bush(gx, gz, 777777ULL, TerrainVersion::realistic);
                            bool has_stem = false, has_leaf = false;
                            for (const auto& [bc, vec] : bush_ot.by_chunk) {
                                for (const auto& [_, mv] : vec) {
                                    if (is_wood_or_bark_material(mv)) has_stem = true;
                                    if (is_foliage(mv)) has_leaf = true;
                                }
                                const Chunk bch = real_w.chunk(bc);
                                for (int y = 0; y < 16; ++y)
                                    for (int z = 0; z < 16; ++z)
                                        for (int x = 0; x < 16; ++x)
                                            CHECK(bch[index(x, y, z)] == real_w.get({bc.x * 16 + x, bc.y * 16 + y, bc.z * 16 + z}));
                            }
                            CHECK(has_stem && has_leaf);
                            verified_bush_chunk = true;
                        }
                    }
                }
            }
            CHECK(new_biome_hits > 50);
            CHECK(new_species_trees > 20);
            CHECK(dead_trees > 0);
            CHECK(valid_bushes > 20 && verified_bush_chunk);
        }

        // Verify 3D atmospheric biomes at +1 km / +3 km, deep obsidian abyss, and C1-smooth grass ecotone transitions!
        {
            const auto c0 = sample_earth_column(TerrainVersion::realistic, 0, 0, 777777ULL);
            const int sy = std::max(c0.ground_y, c0.water_y);
            const Biome ground_b = biome_at_3d(TerrainVersion::realistic, 777777ULL, {0, sy + 4, 0});
            const Biome tropo_b  = biome_at_3d(TerrainVersion::realistic, 777777ULL, {0, sy + 10000, 0}); // +1 km
            const Biome strato_b = biome_at_3d(TerrainVersion::realistic, 777777ULL, {0, sy + 30000, 0}); // +3 km
            const Biome abyss_b  = biome_at_3d(TerrainVersion::realistic, 777777ULL, {0, -3500, 0});
            CHECK(!is_atmospheric_biome(ground_b));
            CHECK(tropo_b == Biome::cloud_troposphere);
            CHECK(strato_b == Biome::stratosphere);
            CHECK(abyss_b == Biome::obsidian_abyss);

            // Verify smooth ecotone blending of realistic_grass_tint with zero sharp step discontinuities:
            auto prev_t = realistic_grass_tint(-4000, 0, 777777ULL);
            float max_step_delta = 0.0f;
            float total_drift = 0.0f;
            for (int x = -3999; x <= 4000; ++x) {
                const auto cur_t = realistic_grass_tint(x, 0, 777777ULL);
                for (int c = 0; c < 3; ++c) {
                    const float d = std::abs(cur_t[std::size_t(c)] - prev_t[std::size_t(c)]);
                    if (d > max_step_delta) max_step_delta = d;
                    total_drift += d;
                }
                prev_t = cur_t;
            }
            CHECK(max_step_delta < 0.015f); // Smooth per-voxel gradient, never a sharp biome seam!
            CHECK(total_drift > 0.25f);     // Distinct regional color variation across 800 m!
        }

        // Verify natural weathered deadwood conifer snags (mixed dead_bark + dead_wood, branching limbs)
        // and guarantee trees never spawn floating above open cave portals!
        {
            constexpr std::uint64_t snag_seed = 6349226134030914243ULL;
            bool verified_weathered_conifer_snag = false;
            int checked_trees = 0;
            for (std::int64_t gz = -24; gz <= 24; ++gz) {
                for (std::int64_t gx = -24; gx <= 24; ++gx) {
                    const auto td = describe_world_tree(TerrainVersion::realistic, gx, gz, snag_seed);
                    if (!td.valid) continue;
                    ++checked_trees;
                    // Ground directly under every spawned tree trunk must be solid terrain (never cave air!):
                    const auto tcol = cached_realistic_column(td.x, td.z, snag_seed);
                    CHECK(is_solid_material(sample_realistic_voxel(tcol, td.x, td.base_y - 1, td.z, false, snag_seed)));
                    if (td.dead && td.conical && !verified_weathered_conifer_snag) {
                        const auto built = cached_world_tree(TerrainVersion::realistic, gx, gz, snag_seed);
                        CHECK(built != nullptr && built->branch_levels >= 2);
                        bool has_bark = false, has_bleached_wood = false;
                        for (const auto& [ck, vec] : built->by_chunk) {
                            (void)ck;
                            for (const auto& [bi, mv] : vec) {
                                (void)bi;
                                if (mv == dead_bark) has_bark = true;
                                if (mv == dead_wood) has_bleached_wood = true;
                            }
                        }
                        CHECK(has_bark && has_bleached_wood);
                        verified_weathered_conifer_snag = true;
                    }
                }
            }
            CHECK(checked_trees > 25);
            CHECK(verified_weathered_conifer_snag);
        }
    }

    std::cout << "All world generators, seeds, locked Custom preset, 3D biomes, caves, and Everest peaks verified\n";
    return 0;
}
