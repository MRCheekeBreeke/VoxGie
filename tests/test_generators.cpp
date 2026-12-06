#include "voxgie/world.hpp"
#include "voxgie/generators.hpp"
#include "voxgie/world_catalog.hpp"
#include "voxgie/storage.hpp"
#include "voxgie/lod.hpp"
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

    // 1. Generator preset <-> TerrainVersion round-trips
    for (auto preset : all_generator_presets) {
        const auto tv = preset_to_terrain_version(preset);
        CHECK(terrain_version_to_preset(tv) == preset);
        const auto tag = terrain_version_tag(tv);
        CHECK(parse_terrain_version_tag(tag) == tv);
    }
    CHECK(parse_terrain_version_tag("flat") == TerrainVersion::flat);
    CHECK(parse_terrain_version_tag("flat-8") == TerrainVersion::flat);
    CHECK(parse_terrain_version_tag("islands") == TerrainVersion::islands);
    CHECK(parse_terrain_version_tag("islands-9") == TerrainVersion::islands);
    CHECK(parse_terrain_version_tag("biomes-7") == TerrainVersion::biomes);
    CHECK(parse_terrain_version_tag("canopy-6") == TerrainVersion::canopy);
    CHECK(!parse_terrain_version_tag("unknown_gen").has_value());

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
        std::vector<WorldEntry> created_entries;
        for (int i = 0; i < 30; ++i) {
            std::string err;
            const auto preset = all_generator_presets[std::size_t(i) % all_generator_presets.size()];
            const std::string title = names[std::size_t(i) % names.size()] + " #" + std::to_string(i + 1);
            auto entry = create_new_world(tmp_root, title, preset, err);
            CHECK(entry.has_value() && err.empty());
            CHECK(entry->display_name == title);
            CHECK(entry->terrain_version == preset_to_terrain_version(preset));
            created_entries.push_back(*entry);
        }

        auto listed = list_saved_worlds(tmp_root);
        CHECK(listed.size() == 30);

        // Open one Islands world via Storage::load and verify TerrainVersion::islands is preserved!
        {
            const auto& isl_entry = created_entries[3]; // index 3 -> islands
            World loaded_w;
            Storage st(isl_entry.path);
            st.load(loaded_w);
            CHECK(loaded_w.terrain_version() == TerrainVersion::islands);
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

    std::cout << "All 4 world generators, floating islands invariants, and unlimited world catalog verified\n";
    return 0;
}
