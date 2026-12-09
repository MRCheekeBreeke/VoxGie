#include "voxgie/mesh.hpp"
#include "voxgie/ambient.hpp"
#include "voxgie/frustum.hpp"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <random>
#define CHECK(x) do { if (!(x)) { std::cerr << "FAIL " << __LINE__ << " " << #x << '\n'; std::exit(1); } } while (0)
using namespace voxgie;
int component(MeshPoint p,int axis) { return axis==0?p.x:axis==1?p.y:p.z; }
int main() {
    // If any point in the chunk's bounding sphere is within the view, its
    // chunk must never be culled, including points crossing the near plane.
    {
        ChunkFrustum f(128,960.0/540);std::mt19937 gen(12345);std::uniform_real_distribution<double> unit(-1,1),depth(0,128);
        for(int i=0;i<100000;++i) {
            double z=depth(gen),x=unit(gen)*z*(960.0/540)*.65,y=unit(gen)*z*.65;
            double dx=unit(gen)*8,dy=unit(gen)*8,dz=unit(gen)*8;
            CHECK(f.visible(x+dx,y+dy,z+dz));
        }
        CHECK(!f.visible(0,0,-15));CHECK(!f.visible(0,0,143));CHECK(!f.visible(100,0,10));
        CHECK(f.visible(0,0,0));
        std::size_t old_count=0,new_count=0;
        for(int z=-16;z<=160;z+=8)for(int y=-120;y<=120;y+=8)for(int x=-200;x<=200;x+=8) {
            bool old=z>=-14 && z<=142 && std::abs(x)<=std::max(0,z)*(960.0/540)*.65+28 && std::abs(y)<=std::max(0,z)*.65+28;
            bool now=f.visible(x,y,z);CHECK(!now || old);old_count+=old;new_count+=now;
        }
        CHECK(new_count<old_count);std::cout<<"Frustum candidates "<<old_count<<" -> "<<new_count<<" on synthetic grid\n";
    }
    auto air_outside=[](Vec3) {return Voxel(air);};
    Chunk c{}; CHECK(mesh_chunk(c,air_outside).empty());
    c.fill(stone); auto solid=mesh_chunk(c,air_outside); CHECK(solid.size()==6);
    // Greedy merging must preserve per-face lighting boundaries.
    auto split_light=mesh_chunk(c,air_outside,true,[](Vec3 p){return std::uint8_t(p.x<8?15:4);});
    int top_quads=0;for(const auto& q:split_light)if(q.axis==1 && q.direction==1) {
        ++top_quads;int left=16,right=0;for(auto v:q.corners){left=std::min(left,v.x);right=std::max(right,v.x);}
        CHECK(right<=8 || left>=8);
    }
    CHECK(top_quads==2);
    // RGB and sunlight participate together in greedy merging. This formerly
    // produced 1536 individual quads whenever any lamp was nearby.
    auto light_key=[](Vec3 p)->std::uint32_t {return 15u | (p.x<8?std::uint32_t(4)<<4:std::uint32_t(4)<<8);};
    auto unmerged=mesh_chunk(c,air_outside,false,light_key),merged=mesh_chunk(c,air_outside,true,light_key);
    CHECK(unmerged.size()==1536);CHECK(merged.size()==10);
    for(const auto& q:merged) {
        auto p=q.corners[0];int coord[3]={p.x,p.y,p.z};if(q.direction<0)--coord[q.axis];
        auto expected=light_key({coord[0],coord[1],coord[2]});int u=(q.axis+1)%3,v=(q.axis+2)%3;
        int min_u=16,max_u=0,min_v=16,max_v=0;
        for(auto corner:q.corners) {min_u=std::min(min_u,component(corner,u));max_u=std::max(max_u,component(corner,u));min_v=std::min(min_v,component(corner,v));max_v=std::max(max_v,component(corner,v));}
        for(int y=min_v;y<max_v;++y)for(int x=min_u;x<max_u;++x) {coord[u]=x;coord[v]=y;CHECK(light_key({coord[0],coord[1],coord[2]})==expected);}
    }

    auto neighbor=[](Vec3 p) { return p.x==16 ? Voxel(stone) : Voxel(air); };
    auto adjacent=mesh_chunk(c,neighbor); int area=0;
    for(auto q:adjacent) {
        CHECK(!(q.axis==0 && q.direction==1));
        int u=(q.axis+1)%3,v=(q.axis+2)%3;
        area+=std::abs((component(q.corners[1],u)-component(q.corners[0],u))*(component(q.corners[2],v)-component(q.corners[0],v))-(component(q.corners[1],v)-component(q.corners[0],v))*(component(q.corners[2],u)-component(q.corners[0],u)));
    }
    CHECK(area==5*16*16);
    auto blocked=[](Vec3 p) {return (p==Vec3{-1,1,0} || p==Vec3{0,1,-1}) ? Voxel(stone) : Voxel(air);};
    auto ao=ambient_corners(Vec3{0,0,0},1,1,blocked);
    CHECK(ao[0]==0 && ao[1]==2 && ao[2]==3 && ao[3]==2);
    // Diagonal outside queries are needed when a face touches a chunk corner.
    c.fill(air);c[index(15,15,15)]=stone;
    auto diagonal=[](Vec3 p){return p==Vec3{16,16,16}?Voxel(stone):Voxel(air);};
    auto corner_faces=mesh_chunk(c,diagonal);bool saw=false;
    for(auto q:corner_faces) if(q.axis==1 && q.direction==1) {
        saw=true;CHECK(std::count(q.ambient.begin(),q.ambient.end(),2)==1);
    }
    CHECK(saw);
    c.fill(air); c[index(0,0,0)]=grass;c[index(1,0,0)]=dirt;
    CHECK(mesh_chunk(c,air_outside).size()==10);
    std::mt19937 random(1451);
    for(int pass=0;pass<30;++pass) {
        for(auto& block:c) block=random()%4;
        auto quads=mesh_chunk(c,air_outside);
        int actual[4][3][2]{}; int expected[4][3][2]{};
        std::array<std::array<Voxel,chunk_volume>,6> coverage{};
        for(auto q:quads) {
            CHECK(q.material>=grass && q.material<=stone && q.axis>=0 && q.axis<3 && (q.direction==1 || q.direction==-1));
            int u=(q.axis+1)%3,v=(q.axis+2)%3;
            int du=component(q.corners[1],u)-component(q.corners[0],u);
            int dv=component(q.corners[1],v)-component(q.corners[0],v);
            int eu=component(q.corners[2],u)-component(q.corners[0],u);
            int ev=component(q.corners[2],v)-component(q.corners[0],v);
            int cross=du*ev-dv*eu;
            CHECK(cross*q.direction>0);
            for(auto p:q.corners) CHECK(p.x>=0 && p.x<=16 && p.y>=0 && p.y<=16 && p.z>=0 && p.z<=16);
            actual[q.material][q.axis][q.direction>0]+=std::abs(cross);
            int min_u=16,max_u=0,min_v=16,max_v=0;
            for(auto p:q.corners) { min_u=std::min(min_u,component(p,u)); max_u=std::max(max_u,component(p,u)); min_v=std::min(min_v,component(p,v)); max_v=std::max(max_v,component(p,v)); }
            int slice=component(q.corners[0],q.axis)-(q.direction>0);
            CHECK(slice>=0 && slice<16);
            for(int b=min_v;b<max_v;++b) for(int a=min_u;a<max_u;++a) {
                int p[3]{}; p[q.axis]=slice;p[u]=a;p[v]=b;
                auto& face=coverage[q.axis*2+(q.direction>0)][index(p[0],p[1],p[2])];
                CHECK(face==air); face=q.material;
            }
        }
        for(int y=0;y<16;++y) for(int z=0;z<16;++z) for(int x=0;x<16;++x) {
            auto material=c[index(x,y,z)]; if(!material) continue;
            for(int axis=0;axis<3;++axis) for(int dir : {-1,1}) {
                int p[3]={x,y,z}; p[axis]+=dir;
                bool exposed=p[axis]<0 || p[axis]>=16 || c[index(p[0],p[1],p[2])]==air;
                if(exposed) ++expected[material][axis][dir>0];
                CHECK(coverage[axis*2+(dir>0)][index(x,y,z)]==(exposed?material:Voxel(air)));
            }
        }
        for(int material=1;material<=3;++material) for(int axis=0;axis<3;++axis) for(int sign=0;sign<2;++sign)
            CHECK(actual[material][axis][sign]==expected[material][axis][sign]);
    }
    std::cout<<"Greedy chunk meshes match exposed voxel faces and winding\n";

    // Smooth non-voxel surface Dual-Net meshing (NO_SHARP_CUBES) verification:
    // 1. Flat infinite floor stays at exact integer Y = 8.0f with upward normal (0, 1, 0) and greedy merges cleanly.
    {
        Chunk flat{};
        for (int y = 0; y < 8; ++y)
            for (int z = 0; z < 16; ++z)
                for (int x = 0; x < 16; ++x)
                    flat[index(x, y, z)] = grass;
        auto inf_floor = [](Vec3 p) -> Voxel { return p.y < 8 ? Voxel(grass) : Voxel(air); };
        auto sq = mesh_chunk_smooth(flat, inf_floor);
        CHECK(!sq.empty() && sq.size() < 32); // Greedy merging collapses uniform flat top faces!
        for (const auto& q : sq) {
            CHECK(q.axis == 1 && q.direction == 1);
            for (const auto& v : q.verts) {
                CHECK(std::abs(v.y - 8.0f) < 1e-5f);
                CHECK(std::abs(v.nx) < 1e-4f && std::abs(v.ny - 1.0f) < 1e-4f && std::abs(v.nz) < 1e-4f);
                CHECK(v.ao >= 0.99f && v.ao <= 1.001f);
            }
        }
    }

    // 2. Seamless chunk boundary invariance + organic diagonal slope smoothing + thin 1x1 pillar preservation + flat water:
    {
        auto world_voxel = [](std::int64_t wx, std::int64_t wy, std::int64_t wz) -> Voxel {
            // Sloped hill spanning across X = 16 chunk seam
            const double dx = double(wx) - 16.0;
            const double dz = double(wz) - 8.0;
            const double hill_h = 10.5 - 0.12 * (dx * dx + dz * dz);
            if (double(wy) < hill_h && wy >= 0) return grass;
            if (wy == 0) return stone;
            // Water pool around hill base
            if (wy <= 3 && wy >= 1) return water;
            return air;
        };
        Chunk left_c{}, right_c{};
        for (int y = 0; y < 16; ++y)
            for (int z = 0; z < 16; ++z)
                for (int x = 0; x < 16; ++x) {
                    left_c[index(x, y, z)] = world_voxel(x, y, z);
                    right_c[index(x, y, z)] = world_voxel(x + 16, y, z);
                }
        auto left_out = [&](Vec3 p) { return world_voxel(p.x, p.y, p.z); };
        auto right_out = [&](Vec3 p) { return world_voxel(p.x + 16, p.y, p.z); };
        const auto m_left = mesh_chunk_smooth(left_c, left_out);
        const auto m_right = mesh_chunk_smooth(right_c, right_out);
        CHECK(!m_left.empty() && !m_right.empty());

        bool found_diagonal_normal = false;
        bool found_flat_water = false;
        for (const auto& q : m_left) {
            for (const auto& v : q.verts) {
                const float nlen = std::sqrt(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz);
                CHECK(std::abs(nlen - 1.0f) < 2e-3f);
                CHECK(v.ao >= 0.25f && v.ao <= 1.001f);
                if (q.material == grass && std::abs(v.nx) > 0.15f && std::abs(v.ny) > 0.15f) {
                    found_diagonal_normal = true;
                }
            }
            if (q.material == water && q.axis == 1 && q.direction == 1) {
                found_flat_water = true;
                for (const auto& v : q.verts) {
                    CHECK(std::abs(v.y - 4.0f) < 1e-5f);
                    CHECK(std::abs(v.ny - 1.0f) < 1e-4f);
                }
            }
        }
        CHECK(found_diagonal_normal && found_flat_water);

        // Verify every shared grass vertex along the X=16 seam matches between left_c and right_c with 0.0f crack!
        int matched_seam_verts = 0;
        for (const auto& ql : m_left) {
            if (ql.material != grass) continue;
            for (const auto& vl : ql.verts) {
                if (std::abs(vl.x - 16.0f) > 0.45f) continue;
                // Check if right_c has an identical world-space vertex & normal when shifted by +16 in X
                for (const auto& qr : m_right) {
                    if (qr.material != grass) continue;
                    for (const auto& vr : qr.verts) {
                        const float wx_r = vr.x + 16.0f;
                        const float d2 = (vl.x - wx_r) * (vl.x - wx_r) + (vl.y - vr.y) * (vl.y - vr.y) + (vl.z - vr.z) * (vl.z - vr.z);
                        if (d2 < 1e-8f) {
                            CHECK(std::abs(vl.nx - vr.nx) < 1e-4f);
                            CHECK(std::abs(vl.ny - vr.ny) < 1e-4f);
                            CHECK(std::abs(vl.nz - vr.nz) < 1e-4f);
                            ++matched_seam_verts;
                        }
                    }
                }
            }
        }
        CHECK(matched_seam_verts >= 16);

        // Thin 1x1 tree trunk must retain solid cross-sectional thickness (never collapse to zero width)
        Chunk trunk{};
        for (int y = 1; y <= 12; ++y) trunk[index(7, y, 7)] = oak_bark;
        const auto m_trunk = mesh_chunk_smooth(trunk, air_outside);
        CHECK(!m_trunk.empty());
        float min_tx = 16.0f, max_tx = 0.0f, min_tz = 16.0f, max_tz = 0.0f;
        for (const auto& q : m_trunk) {
            for (const auto& v : q.verts) {
                if (v.y > 4.0f && v.y < 9.0f) {
                    min_tx = std::min(min_tx, v.x); max_tx = std::max(max_tx, v.x);
                    min_tz = std::min(min_tz, v.z); max_tz = std::max(max_tz, v.z);
                }
            }
        }
        CHECK((max_tx - min_tx) > 0.45f && (max_tz - min_tz) > 0.45f);
    }
    std::cout<<"Smooth non-voxel Dual-Net chunk meshing, seam continuity, flat floor/water, and thin trunks verified\n";
}
