#pragma once
#include "voxgie/world.hpp"
namespace voxgie {
// Once all existing mesh entries are known to belong to non-empty chunks in
// this snapshot, absent or empty positions cannot have a mesh to remove.
// Without that proof, still look up the entry so stale geometry is removed.
template<class Meshes>
auto find_candidate_mesh(Meshes& meshes,Vec3 position,bool chunk_nonempty,bool all_mesh_chunks_retained) {
    if(!chunk_nonempty && all_mesh_chunks_retained)return meshes.end();
    return meshes.find(position);
}
}
