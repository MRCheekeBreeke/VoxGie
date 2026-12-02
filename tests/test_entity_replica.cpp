#include "voxgie/entity_replica.hpp"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <random>
#define CHECK(x) do {if(!(x)){std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';std::exit(1);}}while(0)
using namespace voxgie;
int main() {
    std::vector<BodyCell> cells;
    for(int x=0;x<11;++x)cells.push_back({{x,0,0},oak_wood});
    for(int y=1;y<4;++y)cells.push_back({{5,y,0},oak_leaves});
    auto object=EntityReplica::create(19,7,{15,100,0},.4,cells);CHECK(object);
    CHECK(!EntityReplica::create(0,7,{15,100,0},.4,cells));
    CHECK(!EntityReplica::create(1,0,{15,100,0},.4,cells));
    CHECK(!EntityReplica::create(1,1,{0,0,0},0,{{{0,0,0},water}}));
    CHECK(!EntityReplica::create(1,1,{0,0,0},0,{{{0,0,0},oak_wood},{{2,0,0},oak_wood}}));
    CHECK(object->intersects_cell({15,100,0}) && object->intersects_cell({15,101,0}));
    CHECK(!object->intersects_cell({15,102,0}));
    auto hit=object->trace({15.5,100.8,-5},{0,0,1},50);
    CHECK(hit && hit->id==19 && hit->geometry_revision==7 && hit->material==oak_wood);
    CHECK(hit->local_cell==Vec3(0,0,0) && hit->normal==Vec3(0,0,-1));
    CHECK(std::abs(hit->distance-5)<1e-9);
    CHECK(!object->trace({15.5,100.8,-5},{0,0,1},4.9));
    CHECK(!object->trace({15.5,100.8,-5},{0,0,0},50));
    CHECK(!object->set_pose({coordinate_limit,0,0},0));
    CHECK(!object->set_pose({15,100,0},1));
    CHECK(object->origin()==Vec3(15,100,0) && object->offset_y()==.4);
    CHECK(object->set_pose({16,99,0},.75) && object->id()==19 && object->revision()==7);
    CHECK(object->intersects_cell({16,99,0}) && object->intersects_cell({16,100,0}));
    CHECK(object->set_pose({15,100,0},.4));
    // Compare accelerated local-grid ray traversal with independent per-voxel
    // slab intersection for many rays, including inside-box starts.
    std::mt19937 rng(2781);std::uniform_real_distribution<double> rx(10,32),ry(97,106),rz(-6,6),rd(-1,1);
    for(int i=0;i<10000;++i) {
        EntityPoint p{rx(rng),ry(rng),rz(rng)},d{rd(rng),rd(rng),rd(rng)};
        auto length=std::sqrt(d.x*d.x+d.y*d.y+d.z*d.z);if(length<1e-6)continue;
        d={d.x/length,d.y/length,d.z/length};double best=50;bool found=false;
        for(const auto& c:cells) {
            double lo=0,hi=50;
            auto slab=[&](double a,double b,double mn,double mx){
                if(b==0)return a>=mn && a<mx;
                double u=(mn-a)/b,v=(mx-a)/b;if(u>v)std::swap(u,v);lo=std::max(lo,u);hi=std::min(hi,v);return lo<=hi;
            };
            if(slab(p.x,d.x,15+c.position.x,16+c.position.x) &&
               slab(p.y,d.y,100.4+c.position.y,101.4+c.position.y) &&
               slab(p.z,d.z,c.position.z,c.position.z+1)) {if(lo<best){best=lo;found=true;}}
        }
        auto actual=object->trace(p,d,50);
        if(bool(actual)!=found || (actual && std::abs(actual->distance-best)>1e-7)) {
            std::cerr<<"ray mismatch "<<i<<" expected "<<found<<" "<<best<<" actual "<<bool(actual)<<" "<<(actual?actual->distance:-1)<<'\n';return 1;
        }
    }
    std::cout<<"Independent entity pose, occupancy and local-grid ray picking verified\n";
}
