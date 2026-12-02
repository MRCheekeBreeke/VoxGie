#pragma once
#include "voxgie/world.hpp"
#include <algorithm>
#include <vector>
namespace voxgie {
// Clamp to the finite test world's bounds, enumerate once in near-first order.
inline std::vector<Vec3> chunk_order(Vec3 centre, int radius) {
    const int half=world_chunks/2;
    radius=std::clamp(radius,0,world_chunks-1);
    auto low=[&](std::int64_t c) { return std::max<std::int64_t>(-half,c-radius); };
    auto high=[&](std::int64_t c) { return std::min<std::int64_t>(half-1,c+radius); };
    std::vector<Vec3> out;
    if(low(centre.x)>high(centre.x) || low(centre.y)>high(centre.y) || low(centre.z)>high(centre.z)) return out;
    out.reserve(static_cast<std::size_t>((high(centre.x)-low(centre.x)+1)*(high(centre.y)-low(centre.y)+1)*(high(centre.z)-low(centre.z)+1)));
    for(auto y=low(centre.y);y<=high(centre.y);++y)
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
