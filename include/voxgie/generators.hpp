#pragma once
#include "voxgie/world.hpp"
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>

namespace voxgie {

enum class WorldGeneratorPreset : std::uint8_t {
    realistic = 0, // TerrainVersion::biomes  ("biomes-7")
    classic   = 1, // TerrainVersion::canopy  ("canopy-6")
    flat      = 2, // TerrainVersion::flat    ("flat-8")
    islands   = 3, // TerrainVersion::islands ("islands-9")
};

inline constexpr std::array<WorldGeneratorPreset, 4> all_generator_presets = {
    WorldGeneratorPreset::realistic,
    WorldGeneratorPreset::classic,
    WorldGeneratorPreset::flat,
    WorldGeneratorPreset::islands
};

TerrainVersion preset_to_terrain_version(WorldGeneratorPreset preset) noexcept;
WorldGeneratorPreset terrain_version_to_preset(TerrainVersion version) noexcept;

// Persistent generator.txt base tag (e.g. "biomes-7", "canopy-6", "flat-8", "islands-9").
std::string_view terrain_version_tag(TerrainVersion version) noexcept;
std::optional<TerrainVersion> parse_terrain_version_tag(std::string_view tag) noexcept;

// Localization keys for UI display:
std::string_view generator_name_key(WorldGeneratorPreset preset) noexcept;
std::string_view generator_desc_key(WorldGeneratorPreset preset) noexcept;
std::string_view terrain_version_name_key(TerrainVersion version) noexcept;

// --- Flat generator (TerrainVersion::flat = 8) ---
inline constexpr int flat_ground_y = 0;
Voxel sample_flat_voxel(std::int64_t y) noexcept;
void generate_flat_chunk(Vec3 chunk_coord, Chunk& out) noexcept;

// --- Floating Sky-Islands generator (TerrainVersion::islands = 9) ---
inline constexpr int islands_min_world_y = -64;
inline constexpr int islands_max_world_y = 336;

struct IslandSpan {
    std::int16_t bot_y = 1;
    std::int16_t top_y = 0;      // active iff top_y >= bot_y
    std::uint8_t style = 0;      // 0=emerald meadow, 1=autumnal mesa, 2=frost peak, 3=basalt crag
    std::uint8_t slope = 0;      // local surface slope (*4)
    constexpr bool valid() const noexcept { return top_y >= bot_y; }
};

struct IslandColumn {
    IslandSpan lower{};  // lower / primary island body
    IslandSpan upper{};  // optional higher drifting island / boulder layer

    constexpr bool any() const noexcept { return lower.valid() || upper.valid(); }
    constexpr int highest_y() const noexcept {
        return upper.valid() ? int(upper.top_y) : (lower.valid() ? int(lower.top_y) : -32768);
    }
    constexpr int lowest_y() const noexcept {
        return lower.valid() ? int(lower.bot_y) : (upper.valid() ? int(upper.bot_y) : 32767);
    }
};

struct ChunkIslandColumns {
    std::array<IslandColumn, chunk_edge * chunk_edge> cols{};
    int min_bot_y = 32767;
    int max_top_y = -32768;
    bool any_valid = false;
};

IslandColumn sample_island_column(std::int64_t x, std::int64_t z) noexcept;
std::shared_ptr<const ChunkIslandColumns> cached_chunk_island_columns(std::int64_t cx, std::int64_t cz);
Voxel sample_island_voxel(const IslandColumn& col, std::int64_t x, std::int64_t y, std::int64_t z) noexcept;
std::array<float, 3> island_grass_tint(std::int64_t x, std::int64_t z) noexcept;

DistantTreeSummary describe_island_tree(std::int64_t grid_x, std::int64_t grid_z) noexcept;
std::shared_ptr<const OrganicTree> cached_island_tree(std::int64_t grid_x, std::int64_t grid_z);

void generate_islands_chunk(Vec3 chunk_coord, Chunk& out);
Voxel sample_islands_world_voxel(Vec3 p);

} // namespace voxgie
