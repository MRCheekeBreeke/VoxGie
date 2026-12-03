#pragma once
#include "voxgie/rigid_body.hpp"
#include <cstdint>
#include <functional>
#include <utility>
#include <unordered_map>
#include <vector>
namespace voxgie {
// Experimental planning rules. These are tuning defaults, not measured
// material properties. 1 voxel is 0.001 m³; mass is in grams.
struct FragmentPolicy {
    std::size_t max_grain_voxels=8;
    std::uint64_t max_grain_mass_grams=2400;
    std::size_t max_new_bodies=256;
    std::size_t max_grain_cells=65536;
    std::size_t max_examined_voxels=262144;
};
// A nonzero mass must be provided for each material. Returning zero rejects
// the entire plan rather than silently treating an unknown material as light.
using MaterialMass=std::function<std::uint64_t(Voxel)>;
std::uint64_t default_voxel_mass_grams(Voxel material) noexcept;
enum class FragmentDisposition { granular, body, invalid };
FragmentDisposition classify_fragment(const VoxelBody& body,const FragmentPolicy& policy,const MaterialMass& mass);

enum class GrainTarget { available, occupied, unknown };
enum class FragmentPlanStatus { ready, occupied, unknown, moving, limit, invalid };
// A separate per-chunk granular layer is required: each nonzero value retains
// the original material, rather than making wood or stone disappear/change ID.
struct GrainPatch { Vec3 chunk; std::vector<std::pair<std::size_t,Voxel>> cells; };
struct FragmentPlan {
    FragmentPlanStatus status=FragmentPlanStatus::invalid;
    std::vector<std::size_t> body_indices;
    std::vector<GrainPatch> grains;
};
// Prepare, but do not publish, the result of editing ONE parent body. All
// fragments must share its transform/motion and be disjoint. `target` answers
// whether the destination is free *after* the parent is removed, including any
// existing granular cells, other bodies and players. Unknown is not free.
// At present moving/fractional light fragments are deferred: converting them
// to stationary chunk cells would lose momentum or move them through terrain.
// On any failure no partial output is returned. The caller must atomically
// persist the parent edit, new bodies and every granular patch; this planner
// does not modify chunks, bodies or storage and is not wired into gameplay.
FragmentPlan plan_fragments(const std::vector<VoxelBody>& fragments,const FragmentPolicy& policy,
                            const MaterialMass& mass,const std::function<GrainTarget(Vec3)>& target);

struct GrainChange { Vec3 chunk; std::size_t index; Voxel expected; Voxel value; };
// Chunk-addressed prototype layer: the stored nonzero ID is the particle's
// original material, NOT a separate rigid body or a terrain-block replacement.
// It is not yet simulated, persisted, networked or used by the game.
class GranularGrid {
public:
    explicit GranularGrid(std::size_t max_chunks=1024,std::size_t max_cells=262144):max_chunks_(max_chunks),max_cells_(max_cells){}
    Voxel get(Vec3 position) const;
    std::size_t cell_count() const noexcept {return cells_;}
    std::size_t chunk_count() const noexcept {return chunks_.size();}
    // Atomic in-memory compare-and-swap batch, including a destination check.
    // A stale expectation, duplicate, occupied/unknown target or budget failure
    // leaves the old grid untouched. No automatic movement or persistence.
    bool apply(const std::vector<GrainChange>& changes,const std::function<GrainTarget(Vec3)>& target);
private:
    struct Layer { Chunk values{};std::size_t used=0; };
    std::unordered_map<Vec3,Layer,Vec3Hash> chunks_;
    std::size_t cells_=0,max_chunks_,max_cells_;
};
}
