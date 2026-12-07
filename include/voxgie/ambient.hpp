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
    const auto base_u=p[u],base_v=p[v];
    auto solid=[&](int du,int dv) {
        p[u]=base_u+du;p[v]=base_v+dv;
        const auto vq=query(Vec3{p[0],p[1],p[2]});
        return vq!=air && vq!=water;
    };
    const bool u_neg=solid(-1,0),u_pos=solid(1,0),v_neg=solid(0,-1),v_pos=solid(0,1);
    auto corner=[&](bool a,bool b,int du,int dv) {
        return static_cast<unsigned char>((a&&b)?0:3-int(a)-int(b)-int(solid(du,dv)));
    };
    return {corner(u_neg,v_neg,-1,-1),corner(u_pos,v_neg,1,-1),
            corner(u_pos,v_pos,1,1),corner(u_neg,v_pos,-1,1)};
}
inline float ambient_factor(unsigned char level) { return .55f+.15f*level; }
}
