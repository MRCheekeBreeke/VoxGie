#include "voxgie/mesh.hpp"
namespace voxgie {
std::vector<MeshQuad> mesh_chunk(const Chunk& chunk, const NeighborQuery& outside, bool merge,
                                 const std::function<std::uint32_t(Vec3)>& face_level) {
    if(face_level) return mesh_chunk_fast(chunk, outside, merge, face_level);
    return mesh_chunk_fast(chunk, outside, merge, [](Vec3) { return std::uint32_t(15); });
}
}
