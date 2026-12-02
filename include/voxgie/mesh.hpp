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
    Voxel material;
    int axis;       // 0=x, 1=y, 2=z
    int direction;  // -1 or +1
};
using NeighborQuery = std::function<Voxel(Vec3)>;
// outside() receives chunk-local coordinates just outside [0,16); unloaded
// neighbours should return air, and a newly loaded neighbour requires remeshing.
std::vector<MeshQuad> mesh_chunk(const Chunk& chunk, const NeighborQuery& outside);
}
