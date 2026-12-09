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
    // Build per-axis 16-bit occupancy masks in one fast linear pass over the 4096-byte chunk
    // so empty air slices across all 6 face directions skip in O(1)!
    std::uint16_t occ_x = 0, occ_y = 0, occ_z = 0;
    const Voxel* __restrict cptr = chunk.data();
    for(int y = 0; y < chunk_edge; ++y) {
        std::uint16_t y_any = 0;
        const int base_y = y * 256;
        for(int z = 0; z < chunk_edge; ++z) {
            const Voxel* row = cptr + base_y + z * 16;
            std::uint16_t z_any = 0;
            for(int x = 0; x < chunk_edge; ++x) {
                if(row[x] != air) {
                    occ_x |= static_cast<std::uint16_t>(1u << x);
                    z_any = 1u;
                }
            }
            if(z_any) {
                occ_z |= static_cast<std::uint16_t>(1u << z);
                y_any = 1u;
            }
        }
        if(y_any) occ_y |= static_cast<std::uint16_t>(1u << y);
    }
    if(!occ_y) return result;
    const std::uint16_t occ_axes[3] = {occ_x, occ_y, occ_z};
    constexpr int axis_strides[3] = {1, 256, 16};

    std::array<Voxel,chunk_edge*chunk_edge> mask{};
    std::array<std::uint32_t,chunk_edge*chunk_edge> light;
    std::array<std::uint8_t,chunk_edge*chunk_edge> packed_ao;
    std::array<std::uint64_t,chunk_edge*chunk_edge> merge_keys;
    std::array<std::uint8_t,18*18> ext_solid{};

    for(int axis=0;axis<3;++axis) {
        const std::uint16_t occ_mask = occ_axes[axis];
        if(!occ_mask) continue;
        const int u=(axis+1)%3, v=(axis+2)%3;
        const int s_axis=axis_strides[axis], s_u=axis_strides[u], s_v=axis_strides[v];
        for(int dir : {-1,1}) {
            for(int slice=0;slice<chunk_edge;++slice) {
                if(((occ_mask >> slice) & 1u) == 0u) continue;
                const int n_slice=slice+dir;
                const bool n_inside=(n_slice>=0 && n_slice<chunk_edge);
                const int base_slice_off = slice * s_axis;
                const int adj_slice_off  = n_slice * s_axis;
                bool any_face=false;
                for(int b=0;b<chunk_edge;++b) {
                    const int row_off = base_slice_off + b * s_v;
                    const int adj_row_off = adj_slice_off + b * s_v;
                    for(int a=0;a<chunk_edge;++a) {
                        const Voxel material=cptr[row_off + a * s_u];
                        if(material==air) continue;
                        int n[3]; n[axis]=n_slice; n[u]=a; n[v]=b;
                        const Voxel adjacent=n_inside
                            ? cptr[adj_row_off + a * s_u]
                            : outside(Vec3{n[0],n[1],n[2]});
                        if(adjacent==air || (material!=water && adjacent==water)) {
                            const int cell=a+chunk_edge*b;
                            mask[cell]=material;
                            light[cell]=face_level(Vec3{n[0],n[1],n[2]});
                            any_face=true;
                        }
                    }
                }
                if(!any_face) continue;
                if(result.empty()) result.reserve(256);

                if(n_inside) {
                    // Interior 16x16 read directly via linear strides; only 68 halo cells call outside()!
                    for(int bv=0;bv<chunk_edge;++bv) {
                        const int q_row = adj_slice_off + bv * s_v;
                        std::uint8_t* dst = &ext_solid[std::size_t(1 + 18*(bv+1))];
                        for(int au=0;au<chunk_edge;++au) {
                            const Voxel vq = cptr[q_row + au * s_u];
                            dst[au] = static_cast<std::uint8_t>(vq!=air && vq!=water);
                        }
                    }
                    int q[3]; q[axis]=n_slice;
                    for(int au=-1;au<=chunk_edge;++au) {
                        q[u]=au; q[v]=-1;
                        Voxel v0=outside(Vec3{q[0],q[1],q[2]});
                        ext_solid[std::size_t((au+1))] = static_cast<std::uint8_t>(v0!=air && v0!=water);
                        q[v]=chunk_edge;
                        Voxel v1=outside(Vec3{q[0],q[1],q[2]});
                        ext_solid[std::size_t((au+1)+18*17)] = static_cast<std::uint8_t>(v1!=air && v1!=water);
                    }
                    for(int bv=0;bv<chunk_edge;++bv) {
                        q[v]=bv; q[u]=-1;
                        Voxel v0=outside(Vec3{q[0],q[1],q[2]});
                        ext_solid[std::size_t(18*(bv+1))] = static_cast<std::uint8_t>(v0!=air && v0!=water);
                        q[u]=chunk_edge;
                        Voxel v1=outside(Vec3{q[0],q[1],q[2]});
                        ext_solid[std::size_t(17+18*(bv+1))] = static_cast<std::uint8_t>(v1!=air && v1!=water);
                    }
                } else {
                    int q[3]; q[axis]=n_slice;
                    for(int bv=-1;bv<=chunk_edge;++bv) {
                        q[v]=bv;
                        for(int au=-1;au<=chunk_edge;++au) {
                            q[u]=au;
                            const Voxel vq=outside(Vec3{q[0],q[1],q[2]});
                            ext_solid[std::size_t((au+1)+18*(bv+1))]=static_cast<std::uint8_t>(vq!=air && vq!=water);
                        }
                    }
                }

                for(int b=0;b<chunk_edge;++b) for(int a=0;a<chunk_edge;++a) {
                    const int cell=a+chunk_edge*b;
                    const Voxel mat=mask[cell];
                    if(mat==air) continue;
                    const int u_neg=ext_solid[std::size_t(a+18*(b+1))];
                    const int u_pos=ext_solid[std::size_t((a+2)+18*(b+1))];
                    const int v_neg=ext_solid[std::size_t((a+1)+18*b)];
                    const int v_pos=ext_solid[std::size_t((a+1)+18*(b+2))];
                    const unsigned s0=static_cast<unsigned>((u_neg&&v_neg)?0:3-u_neg-v_neg-int(ext_solid[std::size_t(a+18*b)]));
                    const unsigned s1=static_cast<unsigned>((u_pos&&v_neg)?0:3-u_pos-v_neg-int(ext_solid[std::size_t((a+2)+18*b)]));
                    const unsigned s2=static_cast<unsigned>((u_pos&&v_pos)?0:3-u_pos-v_pos-int(ext_solid[std::size_t((a+2)+18*(b+2))]));
                    const unsigned s3=static_cast<unsigned>((u_neg&&v_pos)?0:3-u_neg-v_pos-int(ext_solid[std::size_t(a+18*(b+2))]));
                    const std::uint8_t pao=static_cast<std::uint8_t>(s0|(s1<<2)|(s2<<4)|(s3<<6));
                    packed_ao[cell]=pao;
                    merge_keys[cell]=(static_cast<std::uint64_t>(light[cell])<<16)|(static_cast<std::uint64_t>(pao)<<8)|static_cast<std::uint64_t>(mat);
                }

                const int plane_coord = slice + (dir>0?1:0);
                for(int b=0;b<chunk_edge;++b) for(int a=0;a<chunk_edge;++a) {
                    const int base=a+chunk_edge*b;
                    const Voxel material=mask[base];
                    if(material==air) continue;
                    const std::uint8_t pao=packed_ao[base];
                    const std::uint32_t base_light=light[base];
                    const unsigned char s0=static_cast<unsigned char>(pao&3u);
                    const unsigned char s1=static_cast<unsigned char>((pao>>2)&3u);
                    const unsigned char s2=static_cast<unsigned char>((pao>>4)&3u);
                    const unsigned char s3=static_cast<unsigned char>((pao>>6)&3u);
                    const bool flat=merge && (pao==static_cast<std::uint8_t>(s0*0x55u));
                    int width=1,height=1;
                    if(flat) {
                        const std::uint64_t target_key=merge_keys[base];
                        while(a+width<chunk_edge && mask[base+width]!=air && merge_keys[base+width]==target_key) ++width;
                        for(;b+height<chunk_edge;++height) {
                            const int row_base=a+chunk_edge*(b+height);
                            bool matches=true;
                            for(int i=0;i<width;++i) {
                                if(mask[row_base+i]==air || merge_keys[row_base+i]!=target_key) { matches=false; break; }
                            }
                            if(!matches) break;
                        }
                    }
                    for(int j=0;j<height;++j) {
                        const int row_base=a+chunk_edge*(b+j);
                        for(int i=0;i<width;++i) mask[row_base+i]=air;
                    }
                    auto point=[&](int du,int dv) noexcept {
                        int p[3]; p[axis]=plane_coord; p[u]=a+du; p[v]=b+dv;
                        return MeshPoint{p[0],p[1],p[2]};
                    };
                    MeshQuad quad{}; quad.material=material; quad.light_key=base_light; quad.axis=axis; quad.direction=dir;
                    if(dir>0) {
                        quad.corners={point(0,0),point(width,0),point(width,height),point(0,height)};
                        quad.ambient={s0,s1,s2,s3};
                    } else {
                        quad.corners={point(0,0),point(0,height),point(width,height),point(width,0)};
                        quad.ambient={s0,s3,s2,s1};
                    }
                    result.push_back(quad);
                }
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
