#pragma once
#include "voxgie/entity_replica.hpp"
#include "voxgie/mesh.hpp"
namespace voxgie {
// Geometry is relative to a local-space anchor, never to a terrain chunk.
// Draw with entity.origin + anchor + entity.offset_y. The immutable mesh can
// be reused for every pose having the same entity id and geometry revision.
struct EntityMesh {
    Vec3 anchor{};
    std::vector<MeshQuad> quads;
};
struct SmoothEntityMesh {
    Vec3 anchor{};
    std::vector<SmoothQuad> quads;
};
EntityMesh mesh_entity(const EntityReplica& entity);
// Greedy-merged coplanar faces with identical material & per-corner AO for GPU VBOs.
EntityMesh mesh_entity_merged(const EntityReplica& entity);
// Organic non-voxel dual iso-surface smoothed entity mesh (NO_SHARP_CUBES mode).
SmoothEntityMesh mesh_entity_smooth(const EntityReplica& entity);
}
