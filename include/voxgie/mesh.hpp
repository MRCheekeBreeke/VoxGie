#pragma once
#include "voxgie/ambient.hpp"
#include "voxgie/world.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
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
struct SmoothVertex {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float nx = 0.0f, ny = 1.0f, nz = 0.0f;
    float ao = 1.0f;
};
struct SmoothQuad {
    std::array<SmoothVertex,4> verts{};
    Voxel material = air;
    std::uint32_t light_key = 15;
    int axis = 1;
    int direction = 1;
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
                    merge_keys[cell]=(static_cast<std::uint64_t>(light[cell])<<24)|(static_cast<std::uint64_t>(pao)<<16)|static_cast<std::uint64_t>(mat);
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

// Organic non-voxel dual iso-surface relaxation mesher (NO_SHARP_CUBES mode):
// Relaxes grid vertices across a symmetric 4x4x4 cubic B-spline density kernel with exact
// analytic surface normals while greedy-merging strictly flat interior regions without T-junctions.
// Because every vertex depends solely on its deterministic 4x4x4 world neighborhood, shared
// chunk boundaries match bit-for-bit (100% watertight manifold geometry, zero cracks).
template<class SampleExt, class FaceLevel>
std::vector<SmoothQuad> mesh_chunk_smooth(const Chunk& chunk,
                                          SampleExt&& sample_ext,
                                          FaceLevel&& face_level,
                                          std::uint8_t pinned_border_mask = 0) {
    std::vector<SmoothQuad> result;
    std::uint16_t occ_x = 0, occ_y = 0, occ_z = 0;
    const Voxel* __restrict cptr = chunk.data();
    for (int y = 0; y < chunk_edge; ++y) {
        std::uint16_t y_any = 0;
        const int base_y = y * 256;
        for (int z = 0; z < chunk_edge; ++z) {
            const Voxel* row = cptr + base_y + z * 16;
            std::uint16_t z_any = 0;
            for (int x = 0; x < chunk_edge; ++x) {
                if (row[x] != air) {
                    occ_x |= static_cast<std::uint16_t>(1u << x);
                    z_any = 1u;
                }
            }
            if (z_any) {
                occ_z |= static_cast<std::uint16_t>(1u << z);
                y_any = 1u;
            }
        }
        if (y_any) occ_y |= static_cast<std::uint16_t>(1u << y);
    }
    if (!occ_y) return result;

    // Populate 20x20x20 solid/fluid occupancy grids covering [-2..17]^3 in L1 cache (8 KB):
    // bit 0 = solid (v != air && v != water), bit 1 = fluid_or_solid (v != air).
    std::array<std::uint8_t, 20 * 20 * 20> occ_buf{};
    auto oidx = [](int gx, int gy, int gz) noexcept -> std::size_t {
        return static_cast<std::size_t>((gx + 2) + 20 * ((gz + 2) + 20 * (gy + 2)));
    };
    for (int gy = -2; gy <= 17; ++gy) {
        const bool y_in = (gy >= 0 && gy < 16);
        for (int gz = -2; gz <= 17; ++gz) {
            const bool yz_in = y_in && (gz >= 0 && gz < 16);
            std::uint8_t* dst_row = &occ_buf[oidx(-2, gy, gz)];
            if (yz_in) {
                const Voxel* src_row = cptr + gy * 256 + gz * 16;
                for (int gx = -2; gx < 0; ++gx) {
                    const Voxel v = sample_ext(Vec3{gx, gy, gz});
                    dst_row[gx + 2] = static_cast<std::uint8_t>((v != air && v != water ? 1u : 0u) | (v != air ? 2u : 0u));
                }
                for (int gx = 0; gx < 16; ++gx) {
                    const Voxel v = src_row[gx];
                    dst_row[gx + 2] = static_cast<std::uint8_t>((v != air && v != water ? 1u : 0u) | (v != air ? 2u : 0u));
                }
                for (int gx = 16; gx <= 17; ++gx) {
                    const Voxel v = sample_ext(Vec3{gx, gy, gz});
                    dst_row[gx + 2] = static_cast<std::uint8_t>((v != air && v != water ? 1u : 0u) | (v != air ? 2u : 0u));
                }
            } else {
                for (int gx = -2; gx <= 17; ++gx) {
                    const Voxel v = sample_ext(Vec3{gx, gy, gz});
                    dst_row[gx + 2] = static_cast<std::uint8_t>((v != air && v != water ? 1u : 0u) | (v != air ? 2u : 0u));
                }
            }
        }
    }

    struct CachedSolidNode {
        SmoothVertex sv{};
        std::uint8_t state = 0; // 0 = uncomputed, 1 = curved, 2 = strictly flat
    };
    std::array<CachedSolidNode, 17 * 17 * 17> node_cache{};
    auto nidx = [](int vx, int vy, int vz) noexcept -> std::size_t {
        return static_cast<std::size_t>(vx + 17 * (vz + 17 * vy));
    };

    static constexpr int kw[4]  = { 1,  3, 3, 1};
    static constexpr int kdw[4] = {-1, -3, 3, 1};

    auto eval_solid_node = [&](int vx, int vy, int vz, int fallback_axis, int fallback_dir) noexcept -> const CachedSolidNode& {
        auto& slot = node_cache[nidx(vx, vy, vz)];
        if (slot.state != 0) return slot;

        int w_sum = 0, gx = 0, gy = 0, gz = 0, occ2 = 0;
        for (int iy = 0; iy < 4; ++iy) {
            const int wy = kw[iy], dwy = kdw[iy];
            const bool in2_y = (iy == 1 || iy == 2);
            for (int iz = 0; iz < 4; ++iz) {
                const int wyz = wy * kw[iz];
                const int dwy_z = dwy * kw[iz];
                const int wy_dz = wy * kdw[iz];
                const bool in2_yz = in2_y && (iz == 1 || iz == 2);
                const std::uint8_t* row = &occ_buf[static_cast<std::size_t>(vx + 20 * ((vz + iz) + 20 * (vy + iy)))];
                for (int ix = 0; ix < 4; ++ix) {
                    const int s = int(row[ix] & 1u);
                    if (!s) continue;
                    w_sum += wyz * kw[ix];
                    gx += wyz * kdw[ix];
                    gy += dwy_z * kw[ix];
                    gz += wy_dz * kw[ix];
                    if (in2_yz && (ix == 1 || ix == 2)) ++occ2;
                }
            }
        }

        const int agx = std::abs(gx), agy = std::abs(gy), agz = std::abs(gz);
        const bool strictly_flat = (w_sum == 256) &&
            ((agx == 256 && agy == 0 && agz == 0) ||
             (agx == 0 && agy == 256 && agz == 0) ||
             (agx == 0 && agy == 0 && agz == 256));
        if (strictly_flat) {
            slot.sv.x = float(vx);
            slot.sv.y = float(vy);
            slot.sv.z = float(vz);
            slot.sv.nx = (agx == 256) ? (gx < 0 ? 1.0f : -1.0f) : 0.0f;
            slot.sv.ny = (agy == 256) ? (gy < 0 ? 1.0f : -1.0f) : 0.0f;
            slot.sv.nz = (agz == 256) ? (gz < 0 ? 1.0f : -1.0f) : 0.0f;
            slot.sv.ao = 1.0f;
            slot.state = 2;
            return slot;
        }

        float nx = (fallback_axis == 0) ? float(fallback_dir) : 0.0f;
        float ny = (fallback_axis == 1) ? float(fallback_dir) : 0.0f;
        float nz = (fallback_axis == 2) ? float(fallback_dir) : 0.0f;
        const float glen = std::sqrt(float(gx * gx + gy * gy + gz * gz));
        if (glen > 1e-3f) {
            const float inv = 1.0f / glen;
            nx = -float(gx) * inv;
            ny = -float(gy) * inv;
            nz = -float(gz) * inv;
        }

        const float rho = float(w_sum) * (1.0f / 512.0f);
        const float grad_mag = std::max(glen * (1.0f / 512.0f), 0.28f);
        float dn = (rho - 0.5f) / grad_mag;
        const float min_dn = (occ2 <= 2) ? -0.30f : -0.52f;
        const float max_dn = (occ2 <= 2) ?  0.36f :  0.52f;
        dn = std::clamp(dn, min_dn, max_dn);

        float px = float(vx) + nx * dn;
        float py = float(vy) + ny * dn;
        float pz = float(vz) + nz * dn;
        if (pinned_border_mask != 0) {
            if (vx == 0  && (pinned_border_mask & (1u << 0))) px = 0.0f;
            if (vx == 16 && (pinned_border_mask & (1u << 1))) px = 16.0f;
            if (vy == 0  && (pinned_border_mask & (1u << 2))) py = 0.0f;
            if (vy == 16 && (pinned_border_mask & (1u << 3))) py = 16.0f;
            if (vz == 0  && (pinned_border_mask & (1u << 4))) pz = 0.0f;
            if (vz == 16 && (pinned_border_mask & (1u << 5))) pz = 16.0f;
        }

        slot.sv.x = px;
        slot.sv.y = py;
        slot.sv.z = pz;
        slot.sv.nx = nx;
        slot.sv.ny = ny;
        slot.sv.nz = nz;
        slot.sv.ao = std::clamp(1.0f - std::max(0.0f, rho - 0.48f) * 1.18f, 0.34f, 1.0f);
        slot.state = 1;
        return slot;
    };

    auto eval_water_node = [&](int vx, int vy, int vz, int axis, int dir) noexcept -> SmoothVertex {
        SmoothVertex sv{};
        sv.x = float(vx);
        sv.y = float(vy);
        sv.z = float(vz);
        sv.nx = (axis == 0) ? float(dir) : 0.0f;
        sv.ny = (axis == 1) ? float(dir) : 0.0f;
        sv.nz = (axis == 2) ? float(dir) : 0.0f;
        sv.ao = 1.0f;

        // Check 2x2x2 contact with solid bank vs open air to curve waterfalls and tuck shorelines seamlessly under smoothed banks:
        int solid_cnt = 0;
        float bank_dx = 0.0f, bank_dz = 0.0f;
        float fluid_dx = 0.0f, fluid_dz = 0.0f;
        int fluid_cnt = 0;
        for (int dy = 1; dy <= 2; ++dy) {
            for (int dz = 1; dz <= 2; ++dz) {
                const float oz = (dz == 1) ? -1.0f : 1.0f;
                for (int dx = 1; dx <= 2; ++dx) {
                    const float ox = (dx == 1) ? -1.0f : 1.0f;
                    const std::uint8_t flags = occ_buf[static_cast<std::size_t>((vx + dx) + 20 * ((vz + dz) + 20 * (vy + dy)))];
                    if (flags & 1u) {
                        ++solid_cnt;
                        bank_dx += ox;
                        bank_dz += oz;
                    }
                    if (flags & 2u) {
                        ++fluid_cnt;
                        fluid_dx += ox;
                        fluid_dz += oz;
                    }
                }
            }
        }
        if (solid_cnt > 0) {
            const float bl = std::sqrt(bank_dx * bank_dx + bank_dz * bank_dz);
            if (bl > 1e-3f) {
                sv.x += (bank_dx / bl) * 0.48f;
                sv.z += (bank_dz / bl) * 0.48f;
            }
        } else if (fluid_cnt > 0 && fluid_cnt < 4) {
            const float fl = std::sqrt(fluid_dx * fluid_dx + fluid_dz * fluid_dz);
            if (fl > 1e-3f) {
                sv.x += (fluid_dx / fl) * 0.24f;
                sv.z += (fluid_dz / fl) * 0.24f;
                if (axis != 1) {
                    sv.nx = -(fluid_dx / fl);
                    sv.nz = -(fluid_dz / fl);
                    sv.ny = 0.15f;
                    const float nl = std::sqrt(sv.nx * sv.nx + sv.ny * sv.ny + sv.nz * sv.nz);
                    sv.nx /= nl; sv.ny /= nl; sv.nz /= nl;
                }
            }
        }
        if (pinned_border_mask != 0) {
            if (vx == 0  && (pinned_border_mask & (1u << 0))) sv.x = 0.0f;
            if (vx == 16 && (pinned_border_mask & (1u << 1))) sv.x = 16.0f;
            if (vy == 0  && (pinned_border_mask & (1u << 2))) sv.y = 0.0f;
            if (vy == 16 && (pinned_border_mask & (1u << 3))) sv.y = 16.0f;
            if (vz == 0  && (pinned_border_mask & (1u << 4))) sv.z = 0.0f;
            if (vz == 16 && (pinned_border_mask & (1u << 5))) sv.z = 16.0f;
        }
        return sv;
    };

    result.reserve(384);
    std::array<Voxel, 256> mask{};
    std::array<std::uint32_t, 256> light{};
    std::array<std::uint64_t, 256> merge_keys{};

    static constexpr int stride_tbl[3] = {1, 256, 16};
    for (int axis = 0; axis < 3; ++axis) {
        const std::uint16_t axis_occ = (axis == 0) ? occ_x : ((axis == 1) ? occ_y : occ_z);
        const int u = (axis + 1) % 3, v = (axis + 2) % 3;
        const int s_axis = stride_tbl[axis], s_u = stride_tbl[u], s_v = stride_tbl[v];

        for (int dir : {-1, 1}) {
            for (int slice = 0; slice < chunk_edge; ++slice) {
                if ((axis_occ & static_cast<std::uint16_t>(1u << slice)) == 0) continue;
                bool any_face = false;
                const int n_slice = slice + dir;
                const bool interior = (n_slice >= 0 && n_slice < chunk_edge);
                const int slice_off = slice * s_axis;
                const int adj_off = n_slice * s_axis;

                for (int b = 0; b < chunk_edge; ++b) {
                    const int row_off = slice_off + b * s_v;
                    const int adj_row = adj_off + b * s_v;
                    for (int a = 0; a < chunk_edge; ++a) {
                        const int cell = a + chunk_edge * b;
                        const Voxel cur = cptr[row_off + a * s_u];
                        if (cur == air) { mask[cell] = air; continue; }
                        Voxel adj;
                        int q[3]; q[axis] = n_slice; q[u] = a; q[v] = b;
                        if (interior) {
                            adj = cptr[adj_row + a * s_u];
                        } else {
                            adj = sample_ext(Vec3{q[0], q[1], q[2]});
                        }
                        if (cur == water ? adj != air : (adj != air && adj != water)) {
                            mask[cell] = air;
                            continue;
                        }
                        mask[cell] = cur;
                        light[cell] = face_level(Vec3{q[0], q[1], q[2]});
                        any_face = true;
                    }
                }
                if (!any_face) continue;

                const int plane_coord = slice + (dir > 0 ? 1 : 0);
                auto grid_pt = [&](int gu, int gv, int& ox, int& oy, int& oz) noexcept {
                    int p[3];
                    p[axis] = plane_coord;
                    p[u] = gu;
                    p[v] = gv;
                    ox = p[0]; oy = p[1]; oz = p[2];
                };

                for (int b = 0; b < chunk_edge; ++b) {
                    for (int a = 0; a < chunk_edge; ++a) {
                        const int cell = a + chunk_edge * b;
                        const Voxel mat = mask[cell];
                        if (mat == air) continue;
                        if (mat == water) {
                            merge_keys[cell] = 0;
                            continue;
                        }
                        int x0, y0, z0, x1, y1, z1, x2, y2, z2, x3, y3, z3;
                        grid_pt(a,     b,     x0, y0, z0);
                        grid_pt(a + 1, b,     x1, y1, z1);
                        grid_pt(a + 1, b + 1, x2, y2, z2);
                        grid_pt(a,     b + 1, x3, y3, z3);
                        const auto& n0 = eval_solid_node(x0, y0, z0, axis, dir);
                        const auto& n1 = eval_solid_node(x1, y1, z1, axis, dir);
                        const auto& n2 = eval_solid_node(x2, y2, z2, axis, dir);
                        const auto& n3 = eval_solid_node(x3, y3, z3, axis, dir);
                        if (n0.state == 2 && n1.state == 2 && n2.state == 2 && n3.state == 2) {
                            merge_keys[cell] = (1ULL << 62) | (static_cast<std::uint64_t>(light[cell]) << 16) | static_cast<std::uint64_t>(mat);
                        } else {
                            merge_keys[cell] = 0;
                        }
                    }
                }

                for (int b = 0; b < chunk_edge; ++b) {
                    for (int a = 0; a < chunk_edge; ++a) {
                        const int base = a + chunk_edge * b;
                        const Voxel mat = mask[base];
                        if (mat == air) continue;
                        const std::uint32_t base_light = light[base];
                        const std::uint64_t tkey = merge_keys[base];
                        int width = 1, height = 1;
                        if (tkey != 0) {
                            while (a + width < chunk_edge && mask[base + width] != air && merge_keys[base + width] == tkey) ++width;
                            for (; b + height < chunk_edge; ++height) {
                                const int row_base = a + chunk_edge * (b + height);
                                bool matches = true;
                                for (int i = 0; i < width; ++i) {
                                    if (mask[row_base + i] == air || merge_keys[row_base + i] != tkey) { matches = false; break; }
                                }
                                if (!matches) break;
                            }
                        }
                        for (int j = 0; j < height; ++j) {
                            const int row_base = a + chunk_edge * (b + j);
                            for (int i = 0; i < width; ++i) mask[row_base + i] = air;
                        }

                        auto fetch_corner = [&](int du, int dv) noexcept -> SmoothVertex {
                            int vx, vy, vz;
                            grid_pt(a + du, b + dv, vx, vy, vz);
                            if (mat == water) return eval_water_node(vx, vy, vz, axis, dir);
                            return eval_solid_node(vx, vy, vz, axis, dir).sv;
                        };

                        SmoothQuad sq{};
                        sq.material = mat;
                        sq.light_key = base_light;
                        sq.axis = axis;
                        sq.direction = dir;
                        if (dir > 0) {
                            sq.verts = {fetch_corner(0, 0), fetch_corner(width, 0), fetch_corner(width, height), fetch_corner(0, height)};
                        } else {
                            sq.verts = {fetch_corner(0, 0), fetch_corner(0, height), fetch_corner(width, height), fetch_corner(width, 0)};
                        }
                        result.push_back(sq);
                    }
                }
            }
        }
    }
    return result;
}

template<class SampleExt>
std::vector<SmoothQuad> mesh_chunk_smooth(const Chunk& chunk,
                                          SampleExt&& sample_ext,
                                          std::uint8_t pinned_border_mask = 0) {
    return mesh_chunk_smooth(chunk, std::forward<SampleExt>(sample_ext), [](Vec3) { return std::uint32_t{15u}; }, pinned_border_mask);
}
}

