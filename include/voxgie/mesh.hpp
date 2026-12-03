#pragma once
#include "voxgie/world.hpp"
#include <array>
#include <functional>
#include <vector>
namespace voxgie {
// Chunk-local coordinates in [0,16]. Corners have outward-facing winding.
struct MeshPoint { int x, y, z; };
struct MeshQuad {
    std::array<MeshPoint,4> corners;
    std::array<unsigned char,4> ambient; // 0 (occluded) to 3 (open), matching corners
    Voxel material;
    std::uint32_t light_key=15; // unchanged equality key for the whole quad
    int axis;       // 0=x, 1=y, 2=z
    int direction;  // -1 or +1
};
using NeighborQuery = std::function<Voxel(Vec3)>;
// outside() receives coordinates outside [0,16), including diagonal neighbours; unloaded
// neighbours should return air, and a newly loaded neighbour requires remeshing.
// face_level is an arbitrary equality key for sunlight/RGB at the outside cell;
// adjacent faces merge only when the entire key matches.
std::vector<MeshQuad> mesh_chunk(const Chunk& chunk, const NeighborQuery& outside, bool merge=true,
                                 const std::function<std::uint32_t(Vec3)>& face_level={});
}
