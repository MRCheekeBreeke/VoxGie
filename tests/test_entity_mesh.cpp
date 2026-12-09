#include "voxgie/entity_mesh.hpp"
#include "voxgie/ambient.hpp"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <map>
#include <random>
#include <tuple>
#define CHECK(x) do {if(!(x)){std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';std::exit(1);}}while(0)
using namespace voxgie;
int main() {
    std::vector<BodyCell> cells;
    // A connected, irregular shape spanning several terrain-chunk boundaries,
    // deliberately offset far from the entity origin and across negative space.
    for(int x=-30;x<40;++x) {
        cells.push_back({{x,10000000000LL,-16},Voxel(x%2?oak_wood:oak_bark)});
        if(x%3==0)cells.push_back({{x,10000000001LL,-16},oak_leaves});
    }
    auto object=EntityReplica::create(5,9,{100,-10000000000LL,0},.4,cells);CHECK(object);
    auto mesh=mesh_entity(*object);
    using Key=std::tuple<std::int64_t,std::int64_t,std::int64_t,int,int>;
    std::map<Key,Voxel> expected,actual;
    for(const auto& [p,v]:object->cells())for(int a=0;a<3;++a)for(int d:{-1,1}) {
        Vec3 n=p;if(a==0)n.x+=d;else if(a==1)n.y+=d;else n.z+=d;
        if(!object->cells().contains(n))expected[{p.x,p.y,p.z,a,d}]=v;
    }
    for(const auto& q:mesh.quads) {
        CHECK(q.axis>=0 && q.axis<3 && (q.direction==-1 || q.direction==1));
        int u=(q.axis+1)%3,v=(q.axis+2)%3;
        auto component=[](MeshPoint p,int a){return a==0?p.x:a==1?p.y:p.z;};
        int cross=(component(q.corners[1],u)-component(q.corners[0],u))*(component(q.corners[2],v)-component(q.corners[0],v))-(component(q.corners[1],v)-component(q.corners[0],v))*(component(q.corners[2],u)-component(q.corners[0],u));
        CHECK(cross==q.direction);
        int lo[3]={1000000,1000000,1000000};
        for(auto p:q.corners)for(int a=0;a<3;++a)lo[a]=std::min(lo[a],component(p,a));
        lo[q.axis]-=q.direction>0;
        Vec3 cell{mesh.anchor.x+lo[0],mesh.anchor.y+lo[1],mesh.anchor.z+lo[2]};
        CHECK(actual.emplace(Key{cell.x,cell.y,cell.z,q.axis,q.direction},q.material).second);
        auto query=[&](Vec3 p)->Voxel {auto it=object->cells().find(p);return it==object->cells().end()?Voxel(air):it->second;};
        auto ao=ambient_corners(cell,q.axis,q.direction,query);
        if(q.direction<0)ao={ao[0],ao[3],ao[2],ao[1]};
        CHECK(q.ambient==ao);
    }
    CHECK(actual==expected);
    auto moved=*object;CHECK(moved.set_pose({200,-10000000001LL,1},.2));
    CHECK(mesh_entity(moved).quads.size()==mesh.quads.size());

    // Smooth non-voxel entity mesh (NO_SHARP_CUBES) keeps exact physical cells untouched while generating unit-normal organic quads
    const auto smesh = mesh_entity_smooth(*object);
    CHECK(smesh.anchor == mesh.anchor);
    CHECK(smesh.quads.size() == mesh.quads.size());
    for (const auto& q : smesh.quads) {
        for (const auto& v : q.verts) {
            const float nl = std::sqrt(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz);
            CHECK(std::abs(nl - 1.0f) < 2e-3f);
            CHECK(v.ao >= 0.25f && v.ao <= 1.001f);
        }
    }
    CHECK(object->cells().size() == cells.size());
    std::cout<<"Independent entity local mesh, smooth entity mesh, face culling, winding and ambient occlusion verified\n";
}
