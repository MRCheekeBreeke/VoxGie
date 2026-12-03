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
};
// Estimate static gravity load along all shortest face-connected paths to
// support cells. Integer distribution and ordered coordinates make results
// deterministic. No changes are applied; unsupported, oversized or invalid
// inputs never return a partial split. Failed bonds which have an alternate
// route cannot yet persist as damage; connected_failure reports this case.
// The body must be stationary, aligned and have no rotation.
LoadPlan plan_static_load(const VoxelBody& body,const VoxelBody::Blocked& blocked,
    const std::function<std::uint64_t(Voxel)>& mass,const MaterialStrength& strength,
    std::size_t max_voxels=VoxelBody::max_rotating_voxels);
}
