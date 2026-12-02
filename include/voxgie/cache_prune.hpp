#pragma once
#include "voxgie/world.hpp"
#include <algorithm>
#include <cstdlib>
#include <unordered_map>
namespace voxgie {
// Remove cached chunks beyond radius+1. Ordinary movement visits only outgoing
// slabs if cheaper than scanning all entries; large teleports/radius changes
// use a full scan. removed(c) updates the associated render cache.
template<class Value, class Removed>
void prune_cached_chunks(std::unordered_map<Vec3,Value,Vec3Hash>& chunks, Vec3 old_centre,int old_radius,Vec3 centre,int radius,Removed&& removed) {
    auto outside=[&](Vec3 c) {return std::abs(c.x-centre.x)>radius+1 || std::abs(c.y-centre.y)>radius+1 || std::abs(c.z-centre.z)>radius+1;};
    const auto dx=std::abs(centre.x-old_centre.x),dy=std::abs(centre.y-old_centre.y),dz=std::abs(centre.z-old_centre.z);
    const auto diameter=std::int64_t(2*(radius+1)+1);
    if(old_radius==radius && dx+dy+dz>0 && dx+dy+dz<=diameter && std::uint64_t(dx+dy+dz)*diameter*diameter<chunks.size()) {
        const int r=radius+1;
        auto evict=[&](Vec3 c) {
            if(!outside(c))return;
            auto it=chunks.find(c);if(it!=chunks.end()) {removed(c);chunks.erase(it);}
        };
        auto minx=std::max<std::int64_t>(-world_chunks/2,old_centre.x-r),maxx=std::min<std::int64_t>(world_chunks/2-1,old_centre.x+r);
        auto miny=std::max(-vertical_chunk_limit,old_centre.y-r),maxy=std::min(vertical_chunk_limit-1,old_centre.y+r);
        auto minz=std::max<std::int64_t>(-world_chunks/2,old_centre.z-r),maxz=std::min<std::int64_t>(world_chunks/2-1,old_centre.z+r);
        if(dx) for(auto x=minx;x<=maxx;++x) if(std::abs(x-centre.x)>r) for(auto y=miny;y<=maxy;++y) for(auto z=minz;z<=maxz;++z) evict({x,y,z});
        if(dy) for(auto y=miny;y<=maxy;++y) if(std::abs(y-centre.y)>r) for(auto x=minx;x<=maxx;++x) for(auto z=minz;z<=maxz;++z) evict({x,y,z});
        if(dz) for(auto z=minz;z<=maxz;++z) if(std::abs(z-centre.z)>r) for(auto y=miny;y<=maxy;++y) for(auto x=minx;x<=maxx;++x) evict({x,y,z});
    } else {
        for(auto it=chunks.begin();it!=chunks.end();) {
            auto c=it->first;
            if(outside(c)) {removed(c);it=chunks.erase(it);} else ++it;
        }
    }
}
}
