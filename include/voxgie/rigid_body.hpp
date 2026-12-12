#pragma once
#include "voxgie/world.hpp"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace voxgie {
// The caller decides which static cells are rigid, loose, anchored or unknown.
// Unknown must include any area whose state is not available; it never detaches.
enum class StructureCell { empty, rigid, anchor, unknown };
enum class StructureStatus { detached, supported, unknown, limit };
struct StructureComponent {
    StructureStatus status=StructureStatus::unknown;
    // Complete positions only for detached components. No partial extraction.
    std::vector<Vec3> cells;
};
using StructureQuery=std::function<StructureCell(Vec3)>;
// Optional predicate returning true when neighbouring terrain cells are bonded.
using StructureBondQuery=std::function<bool(Vec3,Vec3)>;
// Traversal is bounded by both max_cells and VoxelBody's maximum size; larger
// components return limit rather than an incomplete result.
StructureComponent find_structure(Vec3 seed,const StructureQuery& query,std::size_t max_cells,const StructureBondQuery& bonded={});

// Prototype separate voxel object, with body-local coordinates and translation.
// The scene supplies body/body collisions and network views.
struct BodyCell { Vec3 position; Voxel material; };
// Canonical face key in body-local coordinates. Unlike terrain bonds, local
// coordinates can lie outside the world's absolute coordinate bounds.
std::optional<VoxelBond> make_body_bond(Vec3 a,Vec3 b) noexcept;
Vec3 body_bond_other(VoxelBond bond) noexcept;
// Conservative grid cells touched by the entire 90-degree turn, in world
// coordinates. Axis is 0 for X/Y or 2 for Z/Y; sign is the horizontal fall
// direction. Pivot uses body-local coordinates on the selected plane. This is
// only a set of checked cells: callers must manage reservation and lifetime.
// No sweep is returned for a partially blocked turn.
struct RotationSweep {int axis=0,sign=0;Vec3 pivot{};std::vector<Vec3> cells;};
// Pivot for a turn in the horizontal/Y plane. The angle is signed: a positive
// X or Z fall direction rotates by -pi/2, and a negative one by +pi/2.
struct RotationPivot {
    int axis=0,sign=0;
    Vec3 pivot{};
    bool operator==(const RotationPivot&) const = default;
};
enum class RotationCheck {clear, blocked, limit, invalid};
class VoxelBody {
public:
    static constexpr std::size_t max_voxels=65536;
    // A separate bound keeps conservative angular collision work predictable.
    static constexpr std::size_t max_rotating_voxels=32768;
    static constexpr double fall_gravity=98.0,fall_terminal_speed=100.0; // voxels / s² and voxels / s
    using Cells=std::unordered_map<Vec3,Voxel,Vec3Hash>;
    using BondSet=std::unordered_set<VoxelBond,VoxelBondHash>;
    using Blocked=std::function<bool(Vec3)>;
    // Input must form one face-connected component, without duplicate or air cells.
    static std::optional<VoxelBody> create(Vec3 origin,const std::vector<BodyCell>& cells);
    // Rebuild a previously saved state; rejects invalid positions, offsets and velocities.
    static std::optional<VoxelBody> restore(Vec3 origin,const std::vector<BodyCell>& cells,double offset_y,double velocity_y);
    const Cells& cells() const noexcept {return cells_;}
    const BondSet& broken_bonds() const noexcept {return broken_bonds_;}
    // Validate local face keys and keep only a single connected body. Use an
    // edit/split first if the proposed fractures separate the geometry.
    std::optional<VoxelBody> with_broken_bonds(const std::vector<VoxelBond>& bonds) const;
    std::uint64_t geometry_stamp() const noexcept {return geometry_stamp_;}
    Vec3 origin() const noexcept {return origin_;}
    double offset_y() const noexcept {return offset_y_;}
    double velocity_y() const noexcept {return velocity_y_;}
    // All edits are applied to a copy. An invalid batch leaves the original
    // untouched. New disconnected components inherit the motion of the parent.
    // Air removes a voxel; other valid materials insert or replace one.
    std::optional<std::vector<VoxelBody>> edited(const std::vector<BodyCell>& edits) const;
    // Gravity and collision against a stable external grid snapshot. The body
    // must initially be disjoint from it. Unknown cells must be reported blocked.
    // Returns true when supported. If requested, impact_speed is the positive
    // vertical speed at contact (zero for a body already at rest), in voxels/s.
    // Axis-aligned only; invalid dt leaves motion unchanged and reports zero.
    bool fall(double dt,const Blocked& blocked,double* impact_speed=nullptr);
    // Select the same support edge used by topple without changing geometry.
    // A stable, airborne, oversized or massless body has no pivot.
    std::optional<RotationPivot> tipping_pivot(const Blocked& blocked,
        const std::function<std::uint64_t(Voxel)>& mass) const;
    // Check an arbitrary angular interval in [-pi/2, pi/2]. Angles describe
    // rotation in the selected horizontal/Y plane about a local pivot. Output
    // is replaced only on clear; no state or reservation is changed here.
    // The enclosing cell bounds may reject a physically clear interval.
    RotationCheck sweep_rotation(const RotationPivot& pivot,double from,double to,
        const Blocked& blocked,std::size_t max_checks,std::vector<Vec3>* cells=nullptr) const;
    // If the mass centre lies beyond the support footprint, conservatively
    // sweep a 90-degree lattice rotation about a support edge. This is a
    // discrete approximation, not continuous angular-velocity dynamics.
    // Returns false without modifying the body or sweep if stable, blocked or
    // over budget. On success, optional sweep receives the checked cells.
    // To plan without changing the original body, call this on a copy.
    bool topple(const Blocked& blocked,const std::function<std::uint64_t(Voxel)>& mass,
                std::size_t max_checks=1000000,RotationSweep* sweep=nullptr);
private:
    Vec3 origin_{};
    double offset_y_=0,velocity_y_=0;
    std::uint64_t geometry_stamp_=0;
    Cells cells_;
    BondSet broken_bonds_;
};
}
