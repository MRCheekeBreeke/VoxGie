#pragma once
#include "voxgie/ambient.hpp"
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
template<class Outside, class FaceLevel>
std::vector<MeshQuad> mesh_chunk_fast(const Chunk& chunk, Outside&& outside, bool merge, FaceLevel&& face_level) {
    std::vector<MeshQuad> result;
    std::array<Voxel,chunk_edge*chunk_edge> mask{};
    std::array<std::uint32_t,chunk_edge*chunk_edge> light;
    std::array<std::array<unsigned char,4>,chunk_edge*chunk_edge> shades;
    std::array<std::uint8_t,18*18> ext_solid{};

    for(int axis=0;axis<3;++axis) for(int dir : {-1,1}) {
        const int u=(axis+1)%3, v=(axis+2)%3;
        for(int slice=0;slice<chunk_edge;++slice) {
            const int n_slice=slice+dir;
            const bool n_inside=(n_slice>=0 && n_slice<chunk_edge);
            bool any_face=false;
            for(int b=0;b<chunk_edge;++b) for(int a=0;a<chunk_edge;++a) {
                int p[3]{}; p[axis]=slice; p[u]=a; p[v]=b;
                const Voxel material=chunk[index(p[0],p[1],p[2])];
                if(material==air) continue;
                int n[3]={p[0],p[1],p[2]}; n[axis]=n_slice;
                const Voxel adjacent=n_inside ? chunk[index(n[0],n[1],n[2])] : outside(Vec3{n[0],n[1],n[2]});
                if(adjacent==air || (material!=water && adjacent==water)) {
                    const int cell=a+chunk_edge*b;
                    mask[cell]=material;
                    light[cell]=face_level(Vec3{n[0],n[1],n[2]});
                    any_face=true;
                }
            }
            if(!any_face) continue;
            if(result.empty()) result.reserve(256);

            // Pre-evaluate exterior 18x18 occlusion plane once for the whole slice
            // instead of 8 redundant 3D lookups per exposed voxel face!
            for(int bv=-1;bv<=chunk_edge;++bv) {
                const bool bv_in=(bv>=0 && bv<chunk_edge);
                for(int au=-1;au<=chunk_edge;++au) {
                    int q[3]{}; q[axis]=n_slice; q[u]=au; q[v]=bv;
                    const Voxel vq=(n_inside && bv_in && au>=0 && au<chunk_edge)
                        ? chunk[index(q[0],q[1],q[2])]
                        : outside(Vec3{q[0],q[1],q[2]});
                    ext_solid[std::size_t((au+1)+18*(bv+1))]=static_cast<std::uint8_t>(vq!=air && vq!=water);
                }
            }
            for(int b=0;b<chunk_edge;++b) for(int a=0;a<chunk_edge;++a) {
                const int cell=a+chunk_edge*b;
                if(mask[cell]==air) continue;
                const int u_neg=ext_solid[std::size_t(a+18*(b+1))];
                const int u_pos=ext_solid[std::size_t((a+2)+18*(b+1))];
                const int v_neg=ext_solid[std::size_t((a+1)+18*b)];
                const int v_pos=ext_solid[std::size_t((a+1)+18*(b+2))];
                shades[cell]={
                    static_cast<unsigned char>((u_neg&&v_neg)?0:3-u_neg-v_neg-int(ext_solid[std::size_t(a+18*b)])),
                    static_cast<unsigned char>((u_pos&&v_neg)?0:3-u_pos-v_neg-int(ext_solid[std::size_t((a+2)+18*b)])),
                    static_cast<unsigned char>((u_pos&&v_pos)?0:3-u_pos-v_pos-int(ext_solid[std::size_t((a+2)+18*(b+2))])),
                    static_cast<unsigned char>((u_neg&&v_pos)?0:3-u_neg-v_pos-int(ext_solid[std::size_t(a+18*(b+2))]))
                };
            }

            for(int b=0;b<chunk_edge;++b) for(int a=0;a<chunk_edge;++a) {
                const int base=a+chunk_edge*b;
                auto material=mask[base]; if(material==air) continue;
                auto shade=shades[base];
                const auto base_light=light[base];
                bool flat=merge && shade[0]==shade[1] && shade[0]==shade[2] && shade[0]==shade[3];
                auto matches_cell=[&](int i) {return flat && mask[i]==material && shades[i]==shade && light[i]==base_light;};
                int width=1,height=1;
                while(a+width<chunk_edge && matches_cell(a+width+chunk_edge*b)) ++width;
                for(;b+height<chunk_edge;++height) {
                    bool matches=true;
                    for(int i=0;i<width;++i) if(!matches_cell(a+i+chunk_edge*(b+height))) { matches=false;break; }
                    if(!matches) break;
                }
                for(int j=0;j<height;++j) for(int i=0;i<width;++i) mask[a+i+chunk_edge*(b+j)]=air;
                auto point=[&](int du,int dv) {
                    int p[3]{}; p[axis]=slice+(dir>0?1:0); p[u]=a+du; p[v]=b+dv;
                    return MeshPoint{p[0],p[1],p[2]};
                };
                MeshQuad quad{}; quad.material=material; quad.light_key=base_light; quad.axis=axis; quad.direction=dir;
                if(dir>0) {quad.corners={point(0,0),point(width,0),point(width,height),point(0,height)};quad.ambient=shade;}
                else {quad.corners={point(0,0),point(0,height),point(width,height),point(width,0)};quad.ambient={shade[0],shade[3],shade[2],shade[1]};}
                result.push_back(quad);
            }
        }
    }
    return result;
}
// outside() receives coordinates outside [0,16), including diagonal neighbours; unloaded
// neighbours should return air, and a newly loaded neighbour requires remeshing.
// face_level is an arbitrary equality key for sunlight/RGB at the outside cell;
// adjacent faces merge only when the entire key matches.
std::vector<MeshQuad> mesh_chunk(const Chunk& chunk, const NeighborQuery& outside, bool merge=true,
                                 const std::function<std::uint32_t(Vec3)>& face_level={});
}
