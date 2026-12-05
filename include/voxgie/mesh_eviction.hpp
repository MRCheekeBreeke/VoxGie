#pragma once
#include "voxgie/world.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>
namespace voxgie {
// A near chunk may displace only strictly more distant terrain, and only when
// the whole requested deficit can be recovered. Entities are never evicted.
struct MeshEvictionCandidate {Vec3 coord;double distance2;std::size_t bytes;};
inline bool mesh_eviction_better(const MeshEvictionCandidate& a,const MeshEvictionCandidate& b) noexcept {
    if(a.distance2!=b.distance2)return a.distance2>b.distance2;
    if(a.bytes!=b.bytes)return a.bytes>b.bytes;
    if(a.coord.x!=b.coord.x)return a.coord.x<b.coord.x;
    if(a.coord.y!=b.coord.y)return a.coord.y<b.coord.y;
    return a.coord.z<b.coord.z;
}
inline std::vector<Vec3> mesh_eviction_plan(const MeshEvictionCandidate* data,std::size_t count,double target_distance2,std::size_t deficit) {
    if(!deficit || !count)return {};
    // An incoming terrain chunk almost always displaces 1..4 distant meshes.
    // Track the top candidates in a single pass without copying or sorting all
    // ~35k active VBO entries; fall back to a linear-build max-heap otherwise.
    constexpr std::size_t fast_limit=16;
    std::array<MeshEvictionCandidate,fast_limit> top{};
    std::size_t top_count=0,eligible_count=0,possible_bytes=0;
    for(std::size_t i=0;i<count;++i) {
        const auto& c=data[i];
        if(!(c.distance2>target_distance2) || !c.bytes)continue;
        ++eligible_count;
        if(possible_bytes<deficit)
            possible_bytes=c.bytes>deficit-possible_bytes?deficit:possible_bytes+c.bytes;
        if(top_count<fast_limit) {
            std::size_t pos=top_count++;
            while(pos>0 && mesh_eviction_better(c,top[pos-1])) {top[pos]=top[pos-1];--pos;}
            top[pos]=c;
        } else if(mesh_eviction_better(c,top[fast_limit-1])) {
            std::size_t pos=fast_limit-1;
            while(pos>0 && mesh_eviction_better(c,top[pos-1])) {top[pos]=top[pos-1];--pos;}
            top[pos]=c;
        }
    }
    if(possible_bytes<deficit)return {};
    std::size_t top_bytes=0;
    for(std::size_t i=0;i<top_count;++i) {
        if(top[i].bytes>=deficit-top_bytes) {
            std::vector<Vec3> result;result.reserve(i+1);
            for(std::size_t j=0;j<=i;++j)result.push_back(top[j].coord);
            return result;
        }
        top_bytes+=top[i].bytes;
    }
    std::vector<MeshEvictionCandidate> eligible;
    eligible.reserve(eligible_count);
    for(std::size_t i=0;i<count;++i) {
        const auto& c=data[i];
        if(c.distance2>target_distance2 && c.bytes)eligible.push_back(c);
    }
    auto heap_less=[](const MeshEvictionCandidate& a,const MeshEvictionCandidate& b) noexcept {
        return mesh_eviction_better(b,a);
    };
    std::make_heap(eligible.begin(),eligible.end(),heap_less);
    std::vector<Vec3> result;
    for(auto end=eligible.end();end!=eligible.begin();) {
        std::pop_heap(eligible.begin(),end,heap_less);
        --end;
        result.push_back(end->coord);
        if(end->bytes>=deficit)return result;
        deficit-=end->bytes;
    }
    return {};
}
inline std::vector<Vec3> mesh_eviction_plan(const std::vector<MeshEvictionCandidate>& candidates,double target_distance2,std::size_t deficit) {
    return mesh_eviction_plan(candidates.data(),candidates.size(),target_distance2,deficit);
}
}
