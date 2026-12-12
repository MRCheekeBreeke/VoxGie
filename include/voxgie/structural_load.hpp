#pragma once
#include "voxgie/rigid_body.hpp"
#include <cstdint>
#include <functional>
#include <vector>

namespace voxgie {
// Provisional static load model. Capacities are in grams of supported mass,
// NOT measured material strengths. Both materials limit a shared face bond.
// Horizontal and vertical faces have separately tunable capacities.
struct BondStrength { std::uint64_t vertical_grams=0, horizontal_grams=0; };
using MaterialStrength=std::function<BondStrength(Voxel)>;
BondStrength default_bond_strength(Voxel material) noexcept;
// Physically scaled 6-DOF bond capacities (per 10x10 cm voxel face, in grams)
// calibrated for tree undercutting, limb snapping, soil overhangs, and stone cantilevers.
BondStrength realistic_bond_strength(Voxel material) noexcept;

// Approximate inelastic impact load with a one-voxel stopping distance.
// Returns load multiplier in thousandths, or zero for invalid speed. This is
// a bounded heuristic, not a stress wave/contact solver.
std::uint32_t impact_load_multiplier(double speed_voxels_per_second) noexcept;

enum class LoadStatus { stable, split, connected_failure, unsupported, limit, invalid };
struct LoadPlan {
    LoadStatus status=LoadStatus::invalid;
    // Nonempty only on split. Each component is sorted and face-connected
    // without the failed bonds, and together they contain every input cell.
    std::vector<std::vector<BodyCell>> components;
    // Newly failed body-local faces, including failures that do not split it.
    std::vector<VoxelBond> failed_bonds;
};
// Estimate static gravity load along all shortest face-connected paths to
// support cells. Integer distribution and ordered coordinates make results
// deterministic. No changes are applied; unsupported, oversized or invalid
// inputs never return a partial split. Previously failed body-local faces are
// excluded; connected_failure returns newly damaged faces for persistence.
// The body must be stationary, aligned and have no rotation.
LoadPlan plan_static_load(const VoxelBody& body,const VoxelBody::Blocked& blocked,
    const std::function<std::uint64_t(Voxel)>& mass,const MaterialStrength& strength,
    std::size_t max_voxels=VoxelBody::max_rotating_voxels);

using BrokenBondQuery=std::function<bool(const VoxelBond&)>;
struct AnchoredLoadResult {
    // False on invalid input, arithmetic overflow or the size limit: no partial
    // output may be applied to the world in this case.
    bool valid=false;
    bool fractured=false;
    std::vector<std::vector<BodyCell>> detached_components;
    std::vector<std::vector<BodyCell>> anchored_components;
    std::vector<Vec3> fracture_cells;
    // Newly failed faces in world coordinates, including failures that do not
    // yet disconnect any component. Existing failures are not repeated.
    std::vector<VoxelBond> failed_bonds;
};
// Progressive multi-directional bond-overload solver for terrain cantilevers,
// undercut trunks, arches, and stressed 6-DOF bodies. Supports bottom, lateral,
// and ceiling anchors with cantilever bending-moment amplification. Failure
// cascades run until stable, not for a fixed number of passes. The work budget
// counts cells per pass; exhaustion returns invalid with no partial result.
// fracture_cells marks newly failed cells. Existing broken faces are excluded
// before load routing and anchor checks.
AnchoredLoadResult plan_anchored_load(
    Vec3 origin,
    const std::vector<BodyCell>& input_cells,
    const std::function<Voxel(Vec3)>& external_anchor_material,
    const std::function<std::uint64_t(Vec3, Voxel)>& cell_load_grams,
    const MaterialStrength& strength,
    std::size_t max_voxels=8192,const BrokenBondQuery& already_broken={},
    std::size_t max_cascade_cell_work=4194304);
}
