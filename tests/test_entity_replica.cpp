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
    // Transform rays into local coordinates, retaining the original edit cell
    // and normal even for intermediate angles and either axis/direction.
    auto reference=*object;CHECK(reference.set_pose({15,100,0},0));
    for(int axis:{0,2})for(int sign:{-1,1})for(double factor:{.1,.37,.8,1.0}) {
        auto rotated=reference;RotationPivot pivot{axis,sign,axis==0?Vec3{1,0,0}:Vec3{0,0,1}};
        double angle=-sign*1.5707963267948966*factor;
        CHECK(rotated.set_rotation(pivot,angle));
        for(int i=0;i<1000;++i) {
            EntityPoint origin{rx(rng),ry(rng),rz(rng)},direction{rd(rng),rd(rng),rd(rng)};
            // Input to world_point is relative to the body origin.
            EntityPoint local{origin.x-15,origin.y-100,origin.z};
            auto world=rotated.world_point(local);auto back=rotated.local_point(world);
            CHECK(std::abs(back.x-local.x)<1e-10 && std::abs(back.y-local.y)<1e-10 && std::abs(back.z-local.z)<1e-10);
            auto world_direction=rotated.world_direction(direction);
            auto expected=reference.trace(origin,direction,50),actual=rotated.trace(world,world_direction,50);
            CHECK(bool(expected)==bool(actual));
            if(expected && actual) {
                CHECK(expected->local_cell==actual->local_cell && expected->normal==actual->normal);
                CHECK(std::abs(expected->distance-actual->distance)<1e-8);
            }
        }
        // Sample voxel interiors at the current pose. Their containing world
        // cells must be included in conservative player/placement occupancy.
        for(const auto& cell:cells)for(double x:{.05,.5,.95})for(double y:{.05,.5,.95})for(double z:{.05,.5,.95}) {
            auto q=rotated.world_point({cell.position.x+x,cell.position.y+y,cell.position.z+z});
            CHECK(rotated.intersects_cell({std::int64_t(std::floor(q.x)),std::int64_t(std::floor(q.y)),std::int64_t(std::floor(q.z))}));
        }
        CHECK(!rotated.set_rotation(pivot,std::numeric_limits<double>::quiet_NaN()));
        CHECK(rotated.rotation_angle()==angle);
        CHECK(!rotated.set_pose({16,100,0},0));
        CHECK(rotated.set_rotation(std::nullopt));
        CHECK(rotated.set_pose({16,100,0},0));
    }
    // Large v11 bodies must be usable for collision and local-space edits,
    // not merely accepted by the server's angular simulation.
    std::vector<BodyCell> large_cells;for(int y=0;y<5000;++y)large_cells.push_back({{0,y,0},oak_wood});
    auto large=EntityReplica::create(20,1,{100,300,100},0,large_cells);CHECK(large);
    CHECK(large->set_rotation(RotationPivot{0,1,{1,0,0}},-.01));
    auto q=large->world_point({.5,3500.5,.5});
    CHECK(large->intersects_cell({std::int64_t(std::floor(q.x)),std::int64_t(std::floor(q.y)),std::int64_t(std::floor(q.z))}));
    auto large_hit=large->trace({q.x,q.y,q.z-5},{0,0,1},10);
    CHECK(large_hit && large_hit->local_cell==Vec3(0,3500,0));
    CHECK(!object->set_rotation(RotationPivot{0,1,{0,0,0}},-.5)); // fractional Y pose
    std::cout<<"Independent entity pose, occupancy and local-grid ray picking verified\n";
}
