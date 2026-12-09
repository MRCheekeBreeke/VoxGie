#pragma once
#include "voxgie/world.hpp"
#include "voxgie/player.hpp"
#include "voxgie/fragments.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace voxgie {

// Physical material classification for survival harvesting, knapping, and structural bonding.
enum class MaterialCategory : std::uint8_t {
    empty = 0,
    foliage,     // leaves, moss, bushes, dry grass
    bark_fiber,  // tree bark, peat (natural lashing / binding material)
    loose_soil,  // dirt, grass turf, sand, gravel, clay, silt, loam, podzol, snow
    soft_solid,  // dead wood, tuff, sandstone, terracotta, ice, lamps
    timber,      // living wood trunks/limbs (requires sharp cleaving edge)
    hard_rock    // stone, limestone, slate, granite, basalt, obsidian
};

struct VoxelHarvestProps {
    MaterialCategory category = MaterialCategory::empty;
    std::uint64_t mass_grams = 0;   // mass of one 10x10x10 cm world voxel (1 liter)
    double work_required = 10.0;    // cumulative effective strike work to detach 1 world voxel
    double min_cleave = 0.0;        // minimum cleaving rating required to cut (e.g. living timber)
    double min_pierce = 0.0;        // minimum piercing/crushing rating required to fracture (e.g. rock)
    double hardness = 1.0;          // 1..10 scale used for edge retention, anvil support, and knapping
    double hand_bruise_hp = 0.0;    // HP lost when punching with a bare hand
};

std::uint64_t survival_voxel_mass_grams(Voxel material) noexcept;
std::uint64_t survival_subcell_mass_grams(Voxel material, int subdiv) noexcept;
MaterialCategory survival_material_category(Voxel material) noexcept;
VoxelHarvestProps survival_harvest_props(Voxel material) noexcept;
// If `material` is living bark, returns the underlying debarked wood voxel (or `air` if not bark).
Voxel survival_debarked_wood(Voxel material) noexcept;
// True if `material` can act as natural cordage/mortar to bind stone to wood on a tool haft.
bool survival_is_binder_material(Voxel material) noexcept;

// Format mass cleanly in grams or kilograms (e.g. "650 g" / "2.60 kg").
std::string format_mass_grams(std::uint64_t grams, bool cyrillic = false);

// A single occupied cell inside a VoxelObject.
struct SubVoxelCell {
    int x = 0;
    int y = 0;
    int z = 0;
    Voxel material = air;

    bool operator==(const SubVoxelCell&) const = default;
};

// Freeform 3D voxel structure stored in inventory slots, wielded as a tool, worn as armor,
// or placed into the world as furniture / containers / workstations.
// - subdiv == 4: fine 2.5 cm grid (1 world voxel = 4x4x4 = 64 sub-cells), used for tools, blades, branches.
// - subdiv == 1: macro 10 cm grid (1:1 world voxel), used for picked-up branches, crates, tables, boulders.
struct VoxelObject {
    int subdiv = 4;
    int sx = 8;
    int sy = 16;
    int sz = 8;
    std::vector<SubVoxelCell> cells;
    double durability = 100.0;
    double max_durability = 100.0;

    Voxel get(int x, int y, int z) const noexcept;
    bool set(int x, int y, int z, Voxel mat);
    void clear() noexcept { cells.clear(); }
    bool empty() const noexcept { return cells.empty(); }
    void normalize();
};

// Emergent physical & geometric performance metrics derived purely from VoxelObject shape + materials.
// No hardcoded "pickaxe" or "axe" item IDs exist: every number comes from mass, lever arm, edge profile, and bonding!
struct ToolPhysicsProfile {
    bool valid = false;
    bool connected = true;               // single 6-connected voxel component
    bool has_stone_wood_joint = false;   // true when hard rock and wood both exist in the object
    bool joint_bonded = true;            // true when stone-wood interface is secured by bark/fiber lashing
    double joint_bond_strength = 1.0;    // 0..1 structural lashing factor

    bool has_handle = false;             // narrow lower grip section detected along primary axis
    double lever_length_cm = 0.0;        // distance from grip center to strike head center
    double com_height_cm = 0.0;          // center of mass height from bottom
    std::uint64_t total_grams = 0;       // exact sum of cell masses in grams
    double head_hardness = 1.0;          // weighted hardness of the striking surface

    double swing_rate_hz = 2.4;          // attacks / strikes per second
    double stamina_cost = 1.5;           // stamina spent per full swing
    double reach_meters = 2.9;           // effective interaction/strike reach

    // Geometric working-profile scores (0..100+):
    double cleave_power = 0.0;           // sharp linear wedge -> chops timber & bark
    double pierce_power = 0.0;           // concentrated tip/pick -> fractures hard rock
    double scoop_power = 0.0;            // broad thin blade -> digs loose soil rapidly
    double knap_power = 0.0;             // dense blunt hammerstone -> flakes stone on an anvil

    // Effective per-swing work dealt to each material category:
    double damage_foliage = 18.0;
    double damage_bark = 12.0;
    double damage_soil = 10.0;
    double damage_soft_solid = 6.0;
    double damage_timber = 0.0;
    double damage_rock = 0.0;

    int dig_radius_voxels = 0;           // 0 = single voxel (10 cm), 1 = ~30 cm scoop, 2 = ~50 cm wide scoop
    double max_durability = 60.0;
    double armor_reduction = 0.0;        // 0..0.25 damage reduction if worn as shell/plate armor
    int cavity_liters = 0;               // enclosed hollow air volume (for macro crates/chests)
};

ToolPhysicsProfile analyze_voxel_object(const VoxelObject& obj);
ToolPhysicsProfile bare_hand_profile() noexcept;
ToolPhysicsProfile raw_material_chunk_profile(Voxel mat, std::uint64_t available_grams) noexcept;

// Factory helpers for organic natural finds and raw blanks (all genuine VoxelObjects!).
VoxelObject make_natural_branch_object(Voxel wood_mat = oak_wood, Voxel bark_mat = oak_bark, int length_cells = 13);
VoxelObject make_hammerstone_object(Voxel rock_mat = stone);
VoxelObject make_raw_stone_nodule(Voxel rock_mat = stone, int sx = 8, int sy = 16, int sz = 8);

// Universal inventory slot entry: empty, bound raw material feed (draws from gram pool), or a 3D VoxelObject.
enum class SurvivalSlotKind : std::uint8_t {
    empty = 0,
    material_feed = 1,
    voxel_object = 2
};

struct SurvivalItem {
    SurvivalSlotKind kind = SurvivalSlotKind::empty;
    Voxel material = air;     // used when kind == material_feed
    VoxelObject object{};     // used when kind == voxel_object

    bool is_empty() const noexcept {
        return kind == SurvivalSlotKind::empty ||
               (kind == SurvivalSlotKind::material_feed && material == air) ||
               (kind == SurvivalSlotKind::voxel_object && object.empty());
    }
    void clear() noexcept {
        kind = SurvivalSlotKind::empty;
        material = air;
        object = VoxelObject{};
    }
};

// Player biological & physical state in Survival mode.
struct SurvivalStats {
    double health = 100.0;        // 0..100
    double max_health = 100.0;
    double oxygen = 100.0;        // 0..100 (drains while eyes are submerged)
    double max_oxygen = 100.0;
    double hunger = 100.0;        // 0..100 (displayed, currently inactive in ALPHA)
    double max_hunger = 100.0;
    double stamina = 100.0;       // 0..100 (drains on sprint, jump, swimming, heavy swings)
    double max_stamina = 100.0;
    double time_since_damage = 10.0;
    bool dead = false;
};

// Storage inside a player-built hollow voxel crate / chest in the world.
struct WorldContainerData {
    Vec3 anchor{};
    int capacity_liters = 8;
    std::map<Voxel, std::uint64_t> material_grams;
    std::vector<SurvivalItem> items;

    std::uint64_t stored_grams() const noexcept;
};

struct Vec3Less {
    bool operator()(const Vec3& a, const Vec3& b) const noexcept {
        if (a.y != b.y) return a.y < b.y;
        if (a.z != b.z) return a.z < b.z;
        return a.x < b.x;
    }
};

struct SurvivalState {
    static constexpr std::uint64_t comfort_carry_grams = 45000; // 45 kg full agility
    static constexpr std::uint64_t max_carry_grams = 100000;    // 100 kg absolute carry cap

    SurvivalStats stats{};
    std::map<Voxel, std::uint64_t> material_grams; // mined raw voxels stored by exact mass in grams
    std::array<SurvivalItem, 9> hotbar{};          // starts completely empty in Survival!
    std::array<SurvivalItem, 18> backpack{};       // general slots for branches, tools, blanks, furniture
    std::array<SurvivalItem, 4> armor{};           // 0=Head, 1=Chest, 2=Legs, 3=Feet
    std::map<Vec3, WorldContainerData, Vec3Less> containers;

    std::uint64_t raw_grams(Voxel mat) const noexcept;
    std::uint64_t add_raw_grams(Voxel mat, std::uint64_t grams);
    bool consume_raw_grams(Voxel mat, std::uint64_t grams) noexcept;
    std::uint64_t total_carried_grams() const noexcept;
    double encumbrance_speed_scale() const noexcept;
    double encumbrance_stamina_mult() const noexcept;
    double total_armor_reduction() const noexcept;

    // Insert a VoxelObject or item into the first free hotbar or backpack slot; returns false if full/too heavy.
    bool give_item(const SurvivalItem& item);
    // Bind a raw material from the gram pool onto a hotbar slot (or find existing slot).
    int bind_material_to_hotbar(Voxel mat, int preferred_slot);
    // Prune material_feed slots whose gram balance is 0 only when explicitly requested, or keep feed indicator.
};

// Step survival vitals (oxygen underwater, drowning, fall impact, stamina drain/regen, passive health regen).
void step_survival_vitals(SurvivalState& state,
                          double dt,
                          bool head_underwater,
                          bool sprinting,
                          bool moving_horizontally,
                          bool sneaking,
                          bool swimming,
                          bool jumped_this_frame,
                          double landing_impact_vy_vox_per_sec);

// Result of striking a world or entity voxel with the currently held SurvivalItem.
struct StrikeOutcome {
    bool can_damage = false;
    bool stripped_bark = false;       // bark was peeled into wood without destroying trunk core
    bool broke_voxel = false;         // target voxel reached 100% break work
    bool tool_wore_out = false;       // held tool broke from 0 durability
    double progress_added = 0.0;      // fraction (0..1+) added toward breaking target voxel
    double bruise_damage = 0.0;       // self-inflicted hand bruise if punching hard rock bare-handed
    int break_radius = 0;             // 0 = single cell, >0 = scoop radius for matching loose materials
    std::string hint_key;             // localization key explaining why a strike failed (if !can_damage)
};

StrikeOutcome evaluate_voxel_strike(SurvivalState& state,
                                    int active_hotbar_slot,
                                    Voxel target_material,
                                    bool target_has_wood_core_neighbor);

// Geometric inspection of player-built structures in the world (no special block IDs!).
using WorldVoxelSampler = std::function<Voxel(Vec3)>;

struct WorkstationInspection {
    bool valid = false;
    Vec3 top_origin{};     // minimum corner of detected flat worktop rectangle at y = top_origin.y
    int span_x = 0;        // flat rectangle width in world voxels (>= 3 for valid worktop)
    int span_z = 0;        // flat rectangle depth in world voxels (>= 3 for valid worktop)
    bool has_stone_anvil = false;  // hard rock surface capable of stone-on-stone knapping
    bool has_wood_bench = false;   // timber/bark flat surface suitable for broad assembly
    double surface_hardness = 0.0;
    int craft_sx = 8;      // unlocked VoxelObject grid dimensions on this surface
    int craft_sy = 16;
    int craft_sz = 8;
    bool allows_macro_structures = false; // wide worktops (>= 5x5) can also assemble 1:1 furniture/crates
    std::string reason_key;
};

WorkstationInspection inspect_world_workstation(const WorldVoxelSampler& sample, Vec3 hit_cell);

struct ContainerInspection {
    bool valid = false;
    Vec3 cavity_anchor{};  // canonical minimum cell of enclosed air pocket
    int cavity_liters = 0; // number of enclosed air voxels (1 voxel = 1 liter)
    bool has_lid = false;  // fully enclosed on top vs open-top bin/basket
};

ContainerInspection inspect_world_container(const WorldVoxelSampler& sample, Vec3 hit_cell);

// Persistence inside world directory (`world_dir / "survival.cfg"`).
bool save_survival_state(const std::filesystem::path& world_dir,
                         const SurvivalState& state,
                         Point player_feet,
                         double yaw,
                         double pitch,
                         bool has_saved_pose = true);

bool load_survival_state(const std::filesystem::path& world_dir,
                         SurvivalState& state,
                         Point* out_player_feet = nullptr,
                         double* out_yaw = nullptr,
                         double* out_pitch = nullptr,
                         bool* out_has_pose = nullptr);

} // namespace voxgie
