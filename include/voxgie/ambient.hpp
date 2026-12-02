#pragma once
#include "voxgie/world.hpp"
#include <array>
namespace voxgie {
// Corner order in increasing face-local axes: (0,0), (1,0), (1,1), (0,1).
// Only the exterior half-space occludes the face. Missing chunks are treated as air.
template<class Query>
std::array<unsigned char,4> ambient_corners(Vec3 cell,int axis,int direction,Query&& query) {
    const int u=(axis+1)%3,v=(axis+2)%3;
    std::int64_t p[]={cell.x,cell.y,cell.z}; p[axis]+=direction;
    auto solid=[&](int du,int dv) { auto a=p[u],b=p[v];p[u]+=du;p[v]+=dv;bool hit=query(Vec3{p[0],p[1],p[2]})!=air;p[u]=a;p[v]=b;return hit; };
    std::array<unsigned char,4> result{};
    constexpr int us[]={-1,1,1,-1},vs[]={-1,-1,1,1};
    for(int i=0;i<4;++i) {
        bool a=solid(us[i],0),b=solid(0,vs[i]),corner=solid(us[i],vs[i]);
        result[i]=static_cast<unsigned char>((a&&b)?0:3-int(a)-int(b)-int(corner));
    }
    return result;
}
inline float ambient_factor(unsigned char level) { return .55f+.15f*level; }
}
