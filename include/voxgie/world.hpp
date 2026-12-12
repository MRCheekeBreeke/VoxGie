#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <vector>
#include <unordered_map>
#include <unordered_set>

namespace voxgie {
// Positions are measured in voxels; conversions use mathematical floor, including negatives.
inline constexpr int chunk_edge = 16;
inline constexpr double voxel_meters = 0.10;
// Horizontal & vertical 64-bit world domain: 2^39 chunks per axis (±2^42 voxels = ±439,804.65 km),
// keeping 64-bit integer arithmetic and IEEE-754 53-bit double sub-voxel physics 100% exact.
inline constexpr std::int64_t world_chunks = std::int64_t{1} << 39;
inline constexpr std::size_t change_history_limit = 8192;
inline constexpr int max_brush_radius = 10;
inline constexpr std::int64_t coordinate_limit = world_chunks * chunk_edge / 2;
inline constexpr std::int64_t vertical_coordinate_limit = std::int64_t{1} << 42;
inline constexpr std::int64_t vertical_chunk_limit = vertical_coordinate_limit / chunk_edge;
// Invisible safety barrier 1024 voxels (64 chunks = 102.4 m) inside numerical coordinate limits
// so players, raycasts, brushes, and LOD skirts can never reach or overflow coordinate_limit.
inline constexpr std::int64_t player_barrier_margin = 1024;
inline constexpr std::int64_t player_coordinate_barrier = coordinate_limit - player_barrier_margin;
inline constexpr std::int64_t player_vertical_barrier = vertical_coordinate_limit - player_barrier_margin;
inline constexpr std::size_t chunk_volume = chunk_edge * chunk_edge * chunk_edge;
using Voxel = std::uint16_t;
inline constexpr Voxel max_voxel_id_limit = 0x0FFFu; // up to 4,095 solid/surface voxel IDs
enum : Voxel { air = 0, grass = 1, dirt = 2, stone = 3, sand = 4, gravel = 5, oak_bark = 6, oak_wood = 7, oak_leaves = 8,
    spruce_bark = 9, spruce_wood = 10, spruce_leaves = 11,
    pine_bark = 12, pine_wood = 13, pine_leaves = 14,
    birch_bark = 15, birch_wood = 16, birch_leaves = 17,
    maple_bark = 18, maple_wood = 19, maple_leaves = 20, snow = 21,
    red_lamp = 22, green_lamp = 23, blue_lamp = 24, water = 25,
    clay = 26, silt = 27, peat = 28, moss = 29, podzol = 30,
    limestone = 31, sandstone = 32, terracotta = 33, slate = 34, granite = 35, basalt = 36, ice = 37,
    willow_bark = 38, willow_wood = 39, willow_leaves = 40,
    acacia_bark = 41, acacia_wood = 42, acacia_leaves = 43,
    redwood_bark = 44, redwood_wood = 45, redwood_leaves = 46,
    cherry_bark = 47, cherry_wood = 48, cherry_leaves = 49,
    jungle_bark = 50, jungle_wood = 51, jungle_leaves = 52,
    larch_leaves = 53,
    dead_bark = 54, dead_wood = 55,
    bush_leaves = 56, flowering_bush_leaves = 57, berry_bush_leaves = 58,
    dry_grass = 59, red_sand = 60, loam = 61, tuff = 62, obsidian = 63 };
inline constexpr Voxel max_material = obsidian;
static_assert(max_material <= max_voxel_id_limit, "Built-in materials must stay within 12-bit voxel ID space");

namespace detail {
inline std::atomic<Voxel>& runtime_max_material_slot() noexcept {
    static std::atomic<Voxel> val{max_material};
    return val;
}
} // namespace detail

inline Voxel runtime_max_material() noexcept {
    return detail::runtime_max_material_slot().load(std::memory_order_relaxed);
}

inline void set_runtime_max_material(Voxel max_id) noexcept {
    const Voxel clamped = std::clamp<Voxel>(max_id, max_material, max_voxel_id_limit);
    detail::runtime_max_material_slot().store(clamped, std::memory_order_relaxed);
}

constexpr bool is_foliage(Voxel v) noexcept {
    return v==oak_leaves || v==spruce_leaves || v==pine_leaves || v==birch_leaves || v==maple_leaves ||
           v==willow_leaves || v==acacia_leaves || v==redwood_leaves || v==cherry_leaves || v==jungle_leaves ||
           v==larch_leaves || v==bush_leaves || v==flowering_bush_leaves || v==berry_bush_leaves;
}
constexpr bool is_bark_material(Voxel v) noexcept {
    return v==oak_bark || v==spruce_bark || v==pine_bark || v==birch_bark || v==maple_bark ||
           v==willow_bark || v==acacia_bark || v==redwood_bark || v==cherry_bark || v==jungle_bark ||
           v==dead_bark;
}
constexpr bool is_wood_material(Voxel v) noexcept {
    return v==oak_wood || v==spruce_wood || v==pine_wood || v==birch_wood || v==maple_wood ||
           v==willow_wood || v==acacia_wood || v==redwood_wood || v==cherry_wood || v==jungle_wood ||
           v==dead_wood;
}
constexpr bool is_wood_or_bark_material(Voxel v) noexcept {
    return is_bark_material(v) || is_wood_material(v);
}
constexpr bool is_sky_translucent(Voxel v) noexcept {
    return is_foliage(v) || v==water;
}
inline bool is_solid_material(Voxel v) noexcept {
    return v!=air && v<=runtime_max_material() && v!=water;
}
inline constexpr Voxel water_base = 0x1000u; // eight stored values encode 1..8 units
inline constexpr std::uint64_t max_water_units = 524288;
constexpr bool is_water(Voxel v) noexcept {return v>=water_base && v<water_base+8;}
constexpr unsigned water_amount(Voxel v) noexcept {return is_water(v)?unsigned(v-water_base)+1:0;}
constexpr Voxel make_water(unsigned amount) noexcept {return static_cast<Voxel>(water_base+amount-1);}
// High bit is an internal chunk-state flag, not a new material. The underlying
// ID is retained and is what clients receive over the protocol.
inline constexpr Voxel grain_flag = 0x8000u;
constexpr bool is_grain(Voxel v) noexcept {
    return v>grain_flag && v<=static_cast<Voxel>(grain_flag+max_voxel_id_limit) &&
           static_cast<Voxel>(v-grain_flag)!=water;
}
inline bool valid_stored_voxel(Voxel v) noexcept {
    if (is_water(v)) return true;
    if (is_grain(v)) return static_cast<Voxel>(v-grain_flag)<=runtime_max_material();
    return v<=runtime_max_material();
}
constexpr Voxel material_of(Voxel v) noexcept {
    return (v>grain_flag && v<=static_cast<Voxel>(grain_flag+max_voxel_id_limit))
               ? static_cast<Voxel>(v-grain_flag)
               : (is_water(v) ? Voxel(water) : v);
}
constexpr Voxel make_grain(Voxel v) noexcept {return static_cast<Voxel>(grain_flag+v);}

// Legacy 8-bit disk encoding helpers (VGC01 / VGJ01 / VGJ02 backward compatibility for IDs <= 63).
inline constexpr std::uint8_t legacy_u8_max_material = 63u;
inline constexpr std::uint8_t legacy_u8_water_base = 0x40u;
inline constexpr std::uint8_t legacy_u8_grain_flag = 0x80u;
constexpr bool encode_legacy_voxel_u8(Voxel v, std::uint8_t& out) noexcept {
    if (is_water(v)) {
        out = static_cast<std::uint8_t>(legacy_u8_water_base + water_amount(v) - 1u);
        return true;
    }
    if (v > grain_flag && v <= static_cast<Voxel>(grain_flag + legacy_u8_max_material)) {
        const Voxel m = static_cast<Voxel>(v - grain_flag);
        if (m == air || m == water) return false;
        out = static_cast<std::uint8_t>(legacy_u8_grain_flag + m);
        return true;
    }
    if (v <= legacy_u8_max_material) {
        out = static_cast<std::uint8_t>(v);
        return true;
    }
    return false;
}
constexpr Voxel decode_legacy_voxel_u8(std::uint8_t b) noexcept {
    if (b >= legacy_u8_water_base && b < legacy_u8_water_base + 8u) {
        return make_water(unsigned(b - legacy_u8_water_base) + 1u);
    }
    if (b > legacy_u8_grain_flag && b <= legacy_u8_grain_flag + legacy_u8_max_material) {
        const Voxel m = static_cast<Voxel>(b - legacy_u8_grain_flag);
        return (m != water) ? make_grain(m) : Voxel(0xFFFFu);
    }
    if (b <= legacy_u8_max_material) {
        return static_cast<Voxel>(b);
    }
    return Voxel(0xFFFFu);
}
struct Vec3 {
    std::int64_t x{}, y{}, z{};
    bool operator==(const Vec3&) const = default;
};
struct Vec3Hash { std::size_t operator()(const Vec3& p) const noexcept; };
// Canonical face bond: the lower endpoint and its positive X/Y/Z axis.
// Both endpoints must be inside the world. A face has exactly one key.
struct VoxelBond {
    Vec3 first{};
    std::uint8_t axis{};
    bool operator==(const VoxelBond&) const = default;
};
struct VoxelBondHash {
    std::size_t operator()(const VoxelBond& b) const noexcept {
        return Vec3Hash{}(b.first) ^ (std::size_t(b.axis+1)*std::size_t{0x9e3779b9});
    }
};
std::optional<VoxelBond> make_voxel_bond(Vec3 a,Vec3 b) noexcept;
bool valid_voxel_bond(VoxelBond bond) noexcept;
Vec3 voxel_bond_other(VoxelBond bond) noexcept;
struct Address { Vec3 chunk; int x, y, z; };
Address address_of(Vec3 p) noexcept;
bool valid_voxel_position(Vec3 p) noexcept;
bool valid_chunk_position(Vec3 p) noexcept;
using Chunk = std::array<Voxel, chunk_volume>;
std::size_t index(int x, int y, int z) noexcept;
Voxel generated_voxel(Vec3 p) noexcept;
enum class TerrainVersion {
    legacy = 1,
    natural = 2,
    leafy = 3,
    organic = 4,
    expanded = 5,
    canopy = 6,
    biomes = 7,
    flat = 8,
    islands = 9,
    realistic = 10
};
inline constexpr int max_terrain_version_id = static_cast<int>(TerrainVersion::realistic);
enum class Biome {
    temperate = 0,
    forest = 1,
    taiga = 2,
    tundra = 3,
    desert = 4,
    steppe = 5,
    wetland = 6,
    badlands = 7,
    karst = 8,
    alpine = 9,
    glacier = 10,
    birch_grove = 11,
    // 3D subterranean biomes (TerrainVersion::realistic = 10):
    limestone_caverns = 12,
    lush_caverns = 13,
    ice_caverns = 14,
    basalt_depths = 15,
    // Expanded planetary surface biomes (TerrainVersion::realistic = 10):
    savanna = 16,
    tropical_rainforest = 17,
    redwood_forest = 18,
    cherry_blossom_grove = 19,
    larch_taiga = 20,
    willow_fen = 21,
    volcanic_wastes = 22,
    red_desert = 23,
    shrubland = 24,
    autumn_woodland = 25,
    oasis = 26,
    dead_forest = 27,
    // Expanded 3D subterranean & atmospheric biomes:
    dripstone_caverns = 28,
    flooded_aquifers = 29,
    obsidian_abyss = 30,
    cloud_troposphere = 31,
    stratosphere = 32
};
inline constexpr int classic_surface_biome_count = 12;
inline constexpr int surface_biome_count = 24;
inline constexpr int biome_count = 33;
constexpr bool is_subterranean_biome(Biome b) noexcept {
    return (b >= Biome::limestone_caverns && b <= Biome::basalt_depths) ||
           (b >= Biome::dripstone_caverns && b <= Biome::obsidian_abyss);
}
constexpr bool is_atmospheric_biome(Biome b) noexcept {
    return b == Biome::cloud_troposphere || b == Biome::stratosphere;
}
struct EarthColumn {
    int ground_y = 0;         // solid ground top Y (inclusive; supports >88,480 Everest scale)
    int water_y = -1000;      // static water surface Y (inclusive) when > ground_y
    Biome biome = Biome::temperate;
    std::uint8_t slope = 0;   // local gradient magnitude (*4) for cliff/talus strata
    std::uint8_t flags = 0;   // 1=river, 2=lake/tarn, 4=ravine, 8=cliff, 16=hummock, 32=pit, 64=frozen_water
    std::int8_t lithology = 0;// rock province selector
};
EarthColumn sample_earth_column(TerrainVersion version, std::int64_t x, std::int64_t z, std::uint64_t seed = 0) noexcept;
EarthColumn sample_earth_column_fast(TerrainVersion version, std::int64_t x, std::int64_t z, std::uint64_t seed = 0) noexcept;
Voxel sample_earth_voxel(const EarthColumn& col, std::int64_t x, std::int64_t y, std::int64_t z,
                         bool surface_hint = false, std::uint64_t seed = 0,
                         TerrainVersion version = TerrainVersion::biomes) noexcept;
Biome biome_at(std::int64_t x, std::int64_t z, std::uint64_t seed = 0) noexcept;
Biome biome_at_3d(TerrainVersion version, std::uint64_t seed, Vec3 pos) noexcept;
std::array<float,3> biome_grass_tint(TerrainVersion version, std::int64_t x, std::int64_t z, std::uint64_t seed = 0) noexcept;
// Deterministic, unedited geometry of a tree in one 80-voxel world grid cell.
struct OrganicTree {
    std::unordered_map<Vec3,Voxel,Vec3Hash> blocks;
    std::unordered_map<Vec3,std::vector<std::pair<std::size_t,Voxel>>,Vec3Hash> by_chunk;
    std::unordered_map<Vec3,std::vector<std::int64_t>,Vec3Hash> by_column;
    Vec3 min_chunk{1,1,1}, max_chunk{-1,-1,-1};
    int trunks=0, hollows=0, branch_levels=0;
    int ground_y=0, collar_y=0, height=0, roots=0;

    bool contains_chunk_box(Vec3 c) const noexcept {
        return c.x >= min_chunk.x && c.x <= max_chunk.x &&
               c.y >= min_chunk.y && c.y <= max_chunk.y &&
               c.z >= min_chunk.z && c.z <= max_chunk.z;
    }
    bool contains_column_xz(std::int64_t cx, std::int64_t cz) const noexcept {
        return cx >= min_chunk.x && cx <= max_chunk.x &&
               cz >= min_chunk.z && cz <= max_chunk.z;
    }
    void finalize_index() {
        by_column.clear();
        if (by_chunk.empty()) {
            min_chunk = {1, 1, 1};
            max_chunk = {-1, -1, -1};
            return;
        }
        bool first = true;
        by_column.reserve(16);
        for (const auto& [tc, vec] : by_chunk) {
            if (vec.empty()) continue;
            if (first) {
                min_chunk = max_chunk = tc;
                first = false;
            } else {
                if (tc.x < min_chunk.x) min_chunk.x = tc.x;
                if (tc.y < min_chunk.y) min_chunk.y = tc.y;
                if (tc.z < min_chunk.z) min_chunk.z = tc.z;
                if (tc.x > max_chunk.x) max_chunk.x = tc.x;
                if (tc.y > max_chunk.y) max_chunk.y = tc.y;
                if (tc.z > max_chunk.z) max_chunk.z = tc.z;
            }
            by_column[{tc.x, 0, tc.z}].push_back(tc.y);
        }
    }
};
OrganicTree generate_organic_tree(std::int64_t grid_x, std::int64_t grid_z, bool expanded = false, bool fuller = false, std::uint64_t seed = 0);
OrganicTree generate_biome_tree(std::int64_t grid_x, std::int64_t grid_z, std::uint64_t seed = 0, TerrainVersion version = TerrainVersion::biomes);
int terrain_ground_height(TerrainVersion version, std::int64_t x, std::int64_t z, std::uint64_t seed = 0) noexcept;
Voxel terrain_ground_voxel(TerrainVersion version, Biome biome, int ground_y, std::int64_t y, bool surface_cell) noexcept;
std::shared_ptr<const OrganicTree> cached_world_tree(TerrainVersion version, std::int64_t grid_x, std::int64_t grid_z, std::uint64_t seed = 0);
struct DistantTreeSummary {
    bool valid = false, conical = false, dead = false;
    std::uint8_t crown_shape = 0; // 0=dome, 1=conical, 2=flat_umbrella, 3=weeping, 4=palm_tuft, 5=columnar
    std::int64_t x = 0, base_y = 0, z = 0;
    int height = 0, crown_start = 0;
    double crown_radius = 0, trunk_radius = 1.5;
    double lean_x = 0.0, lean_z = 0.0;
    Voxel bark = oak_bark, leaves = oak_leaves;
};
DistantTreeSummary describe_world_tree(TerrainVersion version, std::int64_t grid_x, std::int64_t grid_z, std::uint64_t seed = 0) noexcept;

inline constexpr int bush_grid_step = 40;
struct DistantBushSummary {
    bool valid = false, dead = false;
    std::int64_t x = 0, base_y = 0, z = 0;
    int height = 0, radius = 0;
    Voxel bark = oak_bark, leaves = bush_leaves;
};
DistantBushSummary describe_world_bush(TerrainVersion version, std::int64_t grid_x, std::int64_t grid_z, std::uint64_t seed = 0) noexcept;
OrganicTree generate_world_bush(std::int64_t grid_x, std::int64_t grid_z, std::uint64_t seed = 0, TerrainVersion version = TerrainVersion::realistic);
std::shared_ptr<const OrganicTree> cached_world_bush(TerrainVersion version, std::int64_t grid_x, std::int64_t grid_z, std::uint64_t seed = 0);
struct SkyOccluders {
    std::array<std::int64_t,256> all{},solid{};
};
struct BodySpatial6D {
    Vec3 aabb_min{}, aabb_max{};
    double com_x{}, com_y{}, com_z{};
    double lcom_x{}, lcom_y{}, lcom_z{};
    std::array<double,9> r_inv{};
    const Voxel* dense_grid = nullptr;
    Vec3 grid_min{}, grid_dims{};
    const std::unordered_map<Vec3,Voxel,Vec3Hash>* fallback_cells = nullptr;
};
class World {
public:
    explicit World(std::size_t max_modified_chunks = 65536) : max_modified_chunks_(max_modified_chunks) {}
    // get/chunk require valid_voxel_position/valid_chunk_position respectively.
    Voxel get(Vec3 p) const;
    // Conservative fixed support for intact deep generated terrain. This is
    // a temporary boundary condition, not a stress/strength model.
    bool is_ground_anchor(Vec3 p,Voxel current) const noexcept;
    // Fast boundary check for an unedited chunk in 6-DOF mode: any intact natural
    // terrain voxel up to the column ground height is supported by the planet below.
    bool is_intact_ground_anchor(Vec3 p,Voxel current) const noexcept;
    const Chunk& chunk_ref(Vec3 c) const;
    // Client view overlays separate simulated bodies without writing them into
    // terrain. Storage and simulation always use get()/chunk(), not this view.
    Voxel view_get(Vec3 p) const;
    Chunk view_chunk(Vec3 c) const;
    // Highest opaque cell in each X/Z column (x + 16*z), including existing
    // body overlays. Invalid horizontal chunk coordinates return no result.
    // Unedited generator bounds and all edited heights are considered.
    std::optional<std::array<std::int64_t,256>> sky_occluders(std::int64_t chunk_x,std::int64_t chunk_z) const;
    // Also distinguishes foliage from fully opaque blocks for filtered daylight.
    std::optional<SkyOccluders> sky_layers(std::int64_t chunk_x,std::int64_t chunk_z) const;
    std::optional<SkyOccluders> cached_sky_layers(std::int64_t chunk_x,std::int64_t chunk_z) const noexcept;
    bool has_sky_column_overrides(std::int64_t chunk_x,std::int64_t chunk_z) const noexcept;
    // Thread-safe procedural sky computation when !has_sky_column_overrides(chunk_x, chunk_z).
    SkyOccluders compute_procedural_sky_layers(std::int64_t chunk_x,std::int64_t chunk_z) const;
    void store_sky_layers(std::int64_t chunk_x,std::int64_t chunk_z,const SkyOccluders& sky) const;
    void set_body_overlay(const std::unordered_map<Vec3,Voxel,Vec3Hash>& cells,const std::unordered_set<Vec3,Vec3Hash>& occupancy);
    void set_body_overlay(std::unordered_map<Vec3,Voxel,Vec3Hash>&& cells,std::unordered_set<Vec3,Vec3Hash>&& occupancy);
    void set_body_spatial_6d(std::vector<BodySpatial6D>&& volumes);
    void clear_body_spatial_6d() noexcept;
    bool has_body_voxel(Vec3 p) const;
    const std::unordered_set<Vec3,Vec3Hash>& grains() const noexcept {return grains_;}
    bool has_spawned_grains() const noexcept {return !spawned_grains_.empty();}
    void drain_spawned_grains(std::unordered_set<Vec3,Vec3Hash>& dst);
    void clear_spawned_grains() noexcept {spawned_grains_.clear();}
    const std::unordered_set<Vec3,Vec3Hash>& waters() const noexcept {return waters_;}
    std::uint64_t water_units() const noexcept {return water_units_;}
    // Set before loading any chunks; saved worlds pin their generator version & seed.
    void set_terrain_version(TerrainVersion v) { terrain_=v; sky_cache_.clear(); gen_cache_.clear(); }
    TerrainVersion terrain_version() const noexcept { return terrain_; }
    void set_seed(std::uint64_t s) noexcept { seed_=s; sky_cache_.clear(); gen_cache_.clear(); }
    std::uint64_t seed() const noexcept { return seed_; }
    // False means invalid coordinates/material or the edited-chunk budget was reached.
    bool set(Vec3 p, Voxel value);
    Chunk chunk(Vec3 c) const;
    // Thread-safe pure procedural chunk synthesis (bypasses mutable gen_cache_).
    // Caller must verify !has_chunk(c) on the World-owning thread first.
    Chunk generate_procedural_chunk(Vec3 c) const;
    // Conservative proof for unedited generator extremes; nullopt means unknown,
    // not necessarily non-uniform. Respect visible body overlays when requested.
    std::optional<Voxel> known_uniform_chunk(Vec3 c, bool include_body_view) const noexcept;
    std::size_t modified_chunks() const noexcept { return chunks_.size(); }
    std::size_t remaining_chunks() const noexcept { return max_modified_chunks_ - chunks_.size(); }
    std::uint64_t revision(Vec3 c) const noexcept;
    std::uint64_t sequence() const noexcept { return sequence_; }
    // Terrain-only revisions do not change when an independent entity moves.
    std::uint64_t terrain_revision(Vec3 c) const noexcept;
    std::uint64_t terrain_sequence() const noexcept {return terrain_sequence_;}
    bool terrain_changes_since(std::uint64_t since,std::vector<Vec3>& out) const;
    // Returns false when since is ahead of the server or too old for the bounded journal.
    bool changes_since(std::uint64_t since, std::vector<Vec3>& out) const;
    bool has_chunk(Vec3 c) const { return chunks_.find(c) != chunks_.end(); }
    bool can_modify(Vec3 c) const { return has_chunk(c) || chunks_.size() < max_modified_chunks_; }
    bool load_chunk(Vec3 c, const Chunk& data);
private:
    Chunk generate_chunk(Vec3 c) const;
    std::unordered_map<Vec3, Chunk, Vec3Hash> chunks_;
    // One height per allocated chunk, indexed by horizontal column for SKY.
    std::unordered_map<Vec3,std::vector<std::int64_t>,Vec3Hash> modified_columns_;
    std::unordered_map<Vec3,std::vector<std::int64_t>,Vec3Hash> overlay_columns_;
    mutable std::unordered_map<Vec3,SkyOccluders,Vec3Hash> sky_cache_;
    struct GenCacheSlot {
        Vec3 coord{0x7fffffffffffffffLL, 0x7fffffffffffffffLL, 0x7fffffffffffffffLL};
        bool valid = false;
        Chunk blocks{};
    };
    mutable std::vector<GenCacheSlot> gen_cache_;
    std::unordered_set<Vec3,Vec3Hash> grains_,waters_;
    std::vector<Vec3> spawned_grains_;
    std::uint64_t water_units_=0;
    std::unordered_map<Vec3,Voxel,Vec3Hash> overlay_;
    std::unordered_set<Vec3,Vec3Hash> body_occupancy_;
    std::vector<BodySpatial6D> spatial_6d_;
    Vec3 spatial_6d_min_{}, spatial_6d_max_{};
    std::unordered_map<Vec3,std::vector<std::pair<std::size_t,Voxel>>,Vec3Hash> overlay_chunks_;
    std::unordered_map<Vec3, std::uint64_t, Vec3Hash> revisions_,terrain_revisions_;
    struct Change { std::uint64_t sequence; Vec3 chunk; };
    void record_change(Vec3 c, bool invalidate_sky = true);
    void record_terrain_change(Vec3 c);
    std::deque<Change> changes_,terrain_changes_;
    std::uint64_t sequence_ = 0,terrain_sequence_ = 0;
    std::size_t max_modified_chunks_;
    TerrainVersion terrain_ = TerrainVersion::legacy;
    std::uint64_t seed_ = 0;
};
}
