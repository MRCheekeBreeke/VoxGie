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
}
