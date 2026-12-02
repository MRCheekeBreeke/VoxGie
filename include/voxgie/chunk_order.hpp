#pragma once
#include "voxgie/world.hpp"
#include <algorithm>
#include <vector>
namespace voxgie {
// Clamp to the finite test world's bounds, enumerate once in near-first order.
inline std::vector<Vec3> chunk_order(Vec3 centre, int radius) {
    const int half=world_chunks/2;
    // Bound allocation: the world size must not become the streaming radius.
    radius=std::clamp(radius,0,63);
    auto low=[&](std::int64_t c) { return std::max<std::int64_t>(-half,c-radius); };
    auto high=[&](std::int64_t c) { return std::min<std::int64_t>(half-1,c+radius); };
    std::vector<Vec3> out;
    auto y_low=std::max<std::int64_t>(-vertical_chunk_limit,centre.y-radius);
    auto y_high=std::min<std::int64_t>(vertical_chunk_limit-1,centre.y+radius);
    if(low(centre.x)>high(centre.x) || y_low>y_high || low(centre.z)>high(centre.z)) return out;
    out.reserve(static_cast<std::size_t>((high(centre.x)-low(centre.x)+1)*(y_high-y_low+1)*(high(centre.z)-low(centre.z)+1)));
    for(auto y=y_low;y<=y_high;++y)
        for(auto z=low(centre.z);z<=high(centre.z);++z)
            for(auto x=low(centre.x);x<=high(centre.x);++x) out.push_back({x,y,z});
    auto dist=[&](Vec3 p){ auto x=p.x-centre.x,y=p.y-centre.y,z=p.z-centre.z; return x*x+y*y+z*z; };
    std::sort(out.begin(),out.end(),[&](Vec3 a,Vec3 b) {
        auto da=dist(a),db=dist(b);
        if(da!=db) return da<db;
        if(a.y!=b.y) return a.y<b.y;
        if(a.z!=b.z) return a.z<b.z;
        return a.x<b.x;
    });
    return out;
}
}
