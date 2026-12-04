#pragma once
#include "voxgie/world.hpp"
#include <algorithm>
#include <cstddef>
#include <vector>
namespace voxgie {
// A near chunk may displace only strictly more distant terrain, and only when
// the whole requested deficit can be recovered. Entities are never evicted.
struct MeshEvictionCandidate {Vec3 coord;double distance2;std::size_t bytes;};
inline std::vector<Vec3> mesh_eviction_plan(std::vector<MeshEvictionCandidate> candidates,double target_distance2,std::size_t deficit) {
    if(!deficit)return {};
    candidates.erase(std::remove_if(candidates.begin(),candidates.end(),[&](const auto& c){return c.distance2<=target_distance2 || !c.bytes;}),candidates.end());
    std::sort(candidates.begin(),candidates.end(),[](const auto& a,const auto& b){
        if(a.distance2!=b.distance2)return a.distance2>b.distance2;
        if(a.bytes!=b.bytes)return a.bytes>b.bytes;
        if(a.coord.x!=b.coord.x)return a.coord.x<b.coord.x;
        if(a.coord.y!=b.coord.y)return a.coord.y<b.coord.y;
        return a.coord.z<b.coord.z;
    });
    std::vector<Vec3> result;
    for(const auto& c:candidates) {
        result.push_back(c.coord);
        if(c.bytes>=deficit)return result;
        deficit-=c.bytes;
    }
    return {}; // insufficient space: leave existing meshes untouched
}
}
