#pragma once
#include "voxgie/world.hpp"
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace voxgie {

enum class WorldGeneratorPreset : std::uint8_t {
    realistic = 0, // TerrainVersion::realistic ("realistic-10"; legacy saves: "biomes-7")
    classic   = 1, // TerrainVersion::canopy    ("canopy-6")
    flat      = 2, // TerrainVersion::flat      ("flat-8")
    islands   = 3, // TerrainVersion::islands   ("islands-9")
    custom    = 4, // Locked custom generator placeholder (UI-visible, not selectable yet)
};

inline constexpr std::array<WorldGeneratorPreset, 5> all_generator_presets = {
    WorldGeneratorPreset::realistic,
    WorldGeneratorPreset::classic,
    WorldGeneratorPreset::flat,
    WorldGeneratorPreset::islands,
    WorldGeneratorPreset::custom
};

constexpr bool is_generator_preset_locked(WorldGeneratorPreset preset) noexcept {
    return preset == WorldGeneratorPreset::custom;
}

TerrainVersion preset_to_terrain_version(WorldGeneratorPreset preset) noexcept;
WorldGeneratorPreset terrain_version_to_preset(TerrainVersion version) noexcept;

// Persistent generator.txt base tag (e.g. "realistic-10", "biomes-7", "canopy-6", "flat-8", "islands-9").
std::string_view terrain_version_tag(TerrainVersion version) noexcept;
std::optional<TerrainVersion> parse_terrain_version_tag(std::string_view tag) noexcept;

// Localization keys for UI display:
std::string_view generator_name_key(WorldGeneratorPreset preset) noexcept;
std::string_view generator_desc_key(WorldGeneratorPreset preset) noexcept;
std::string_view terrain_version_name_key(TerrainVersion version) noexcept;

// --- World seed generation & parsing ---
// Empty/whitespace input produces a fresh random non-zero 64-bit seed;
// decimal integer input uses that numeric seed; arbitrary text hashes deterministically.
std::uint64_t generate_random_world_seed() noexcept;
std::uint64_t parse_world_seed_input(std::string_view text) noexcept;
std::string format_world_seed(std::uint64_t seed);

// --- Realistic 3D-Biome, Everest-Scale & Karst-Cave generator (TerrainVersion::realistic = 10) ---
inline constexpr int realistic_stone_floor = -9600;
inline constexpr int realistic_max_summit_y = 88480; // 8,848.0 m (Mount Everest scale at 0.10 m/voxel)
inline constexpr int realistic_sky_top = 89600;

EarthColumn sample_realistic_column(std::int64_t x, std::int64_t z, std::uint64_t seed = 0) noexcept;
EarthColumn cached_realistic_column(std::int64_t x, std::int64_t z, std::uint64_t seed = 0) noexcept;
bool probe_cached_realistic_column(std::int64_t x, std::int64_t z, std::uint64_t seed, EarthColumn& out) noexcept;
void sample_realistic_heights_only(std::int64_t x, std::int64_t z, std::uint64_t seed, int& out_ground_y, int& out_water_y) noexcept;
void sample_realistic_lod_heights(std::int64_t wx0, std::int64_t wz0, std::int64_t s, std::uint64_t seed,
                                  int& out_ground_y, int& out_water_y) noexcept;
const std::array<EarthColumn, chunk_edge * chunk_edge>& cached_realistic_chunk_cols(
    std::int64_t cx, std::int64_t cz, std::uint64_t seed = 0) noexcept;
EarthColumn sample_realistic_column_fast(std::int64_t x, std::int64_t z, std::uint64_t seed = 0) noexcept;
EarthColumn sample_realistic_lod_cell(std::int64_t wx0, std::int64_t wz0, std::int64_t s, std::uint64_t seed = 0) noexcept;
Biome sample_realistic_biome_3d(Vec3 pos, std::uint64_t seed = 0) noexcept;
std::array<float, 3> realistic_grass_tint(std::int64_t x, std::int64_t z, std::uint64_t seed = 0) noexcept;
Voxel sample_realistic_voxel(const EarthColumn& col, std::int64_t x, std::int64_t y, std::int64_t z,
                             bool surface_hint = false, std::uint64_t seed = 0) noexcept;
int realistic_chunk_max_surf_y(std::int64_t cx, std::int64_t cz, std::uint64_t seed = 0) noexcept;
int realistic_chunk_min_ground_y(std::int64_t cx, std::int64_t cz, std::uint64_t seed = 0) noexcept;
void realistic_region_vertical_bounds(std::int64_t min_x, std::int64_t min_z, int span,
                                      std::uint64_t seed, int& out_min_y, int& out_max_y) noexcept;
void resolve_realistic_chunk_sky_occluders(std::int64_t cx, std::int64_t cz, std::uint64_t seed,
                                           std::array<std::int64_t, chunk_edge * chunk_edge>& io_all,
                                           std::array<std::int64_t, chunk_edge * chunk_edge>& io_solid) noexcept;
bool realistic_box_may_have_cave(std::int64_t wx0, std::int64_t wy0, std::int64_t wz0,
                                 std::int64_t span_xz, std::int64_t span_y,
                                 std::uint64_t seed = 0) noexcept;
struct RealisticLodCaveGrid {
    float lat[5][5][5]{};
    float max_void = -48.0f;
    std::int64_t base_wx = 0, base_wy = 0, base_wz = 0;
    double inv_step = 1.0;
    std::uint64_t seed = 0;
    std::uint64_t sm = 0;
};
void init_realistic_lod_cave_grid(RealisticLodCaveGrid& grid,
                                  Vec3 origin, std::int64_t s,
                                  std::uint64_t seed = 0) noexcept;
Voxel eval_realistic_lod_cave_voxel(const RealisticLodCaveGrid& grid,
                                    const EarthColumn& col,
                                    std::int64_t wx, std::int64_t wy, std::int64_t wz,
                                    Voxel base_solid,
                                    double atten_bias = 0.0) noexcept;
void generate_realistic_chunk(Vec3 chunk_coord, std::uint64_t seed, Chunk& out);
Voxel sample_realistic_world_voxel(Vec3 p, std::uint64_t seed = 0);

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

IslandColumn sample_island_column(std::int64_t x, std::int64_t z, std::uint64_t seed = 0) noexcept;
std::shared_ptr<const ChunkIslandColumns> cached_chunk_island_columns(std::int64_t cx, std::int64_t cz, std::uint64_t seed = 0);
Voxel sample_island_voxel(const IslandColumn& col, std::int64_t x, std::int64_t y, std::int64_t z, std::uint64_t seed = 0) noexcept;
std::array<float, 3> island_grass_tint(std::int64_t x, std::int64_t z, std::uint64_t seed = 0) noexcept;

DistantTreeSummary describe_island_tree(std::int64_t grid_x, std::int64_t grid_z, std::uint64_t seed = 0) noexcept;
std::shared_ptr<const OrganicTree> cached_island_tree(std::int64_t grid_x, std::int64_t grid_z, std::uint64_t seed = 0);

void generate_islands_chunk(Vec3 chunk_coord, Chunk& out, std::uint64_t seed = 0);
Voxel sample_islands_world_voxel(Vec3 p, std::uint64_t seed = 0);

} // namespace voxgie
