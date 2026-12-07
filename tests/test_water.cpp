#include "voxgie/water.hpp"
#include <cstdlib>
#include <iostream>
#include <unordered_set>
#include <random>
#include <vector>
#define CHECK(x) do {if(!(x)){std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';std::exit(1);}} while(0)
using namespace voxgie;
int main() {
    auto empty=[](Vec3){return false;};
    WaterField water;CHECK(water.units()==0);CHECK(!water.tick(empty));
    CHECK(!water.set({0,0,0},9));CHECK(!water.set({coordinate_limit,0,0},8));
    CHECK(water.set({0,32,0},8));
    // A closed one-voxel shaft prevents lateral movement.
    auto shaft=[](Vec3 p){return p.x!=0 || p.z!=0 || p.y<0;};
    for(int i=0;i<32;++i) {CHECK(water.units()==8);water.tick(shaft);}
    CHECK(water.get({0,0,0})==8);CHECK(water.units()==8);
    for(int i=0;i<10;++i)CHECK(!water.tick(shaft));
    // Dam with finite capacity: removing a wall allows water to escape without
    // creating new liquid. Crossing a negative/positive chunk boundary matters.
    WaterField a,b;
    for(int z=-2;z<=2;++z) for(int x=-2;x<=2;++x) {CHECK(a.set({x,1,z},8));CHECK(b.set({x,1,z},8));}
    CHECK(a.units()==200);
    bool gate=false;
    auto basin=[&](Vec3 p){return p.y<=0 || p.x < -4 || p.x>20 || p.z < -4 || p.z>4 || (p.x==3 && (!gate || p.z!=0));};
    for(int i=0;i<150;++i) {a.tick(basin);b.tick(basin);CHECK(a.units()==200 && b.units()==200);CHECK(a.cells()==b.cells());}
    gate=true;bool crossed=false;
    for(int i=0;i<300;++i) {a.tick(basin);b.tick(basin);CHECK(a.units()==200 && b.units()==200);CHECK(a.cells()==b.cells());for(auto [p,v]:a.cells())if(p.x>3 && v)crossed=true;}
    CHECK(crossed);
    WaterField boundary;CHECK(boundary.set({15,20,0},8));
    auto barrier=[](Vec3 p){return p.y!=20 || p.z!=0 || p.x<15 || p.x>17;};
    for(int i=0;i<20;++i)boundary.tick(barrier);
    CHECK(boundary.get({16,20,0})>0);CHECK(boundary.units()==8);
    // An unavailable neighbour must not consume mass.
    WaterField isolated;CHECK(isolated.set({-16,vertical_coordinate_limit-1,0},8));
    for(int i=0;i<10;++i)CHECK(!isolated.tick([](Vec3){return true;}));
    CHECK(isolated.units()==8);
    CHECK(isolated.set({-16,vertical_coordinate_limit-1,0},0));CHECK(isolated.units()==0);
    for(int seed=0;seed<5;++seed) {
        std::mt19937 rng(seed);std::vector<std::pair<Vec3,unsigned>> initial;
        for(int i=0;i<80;++i) initial.push_back({{int(rng()%9)-4,int(rng()%6)+1,int(rng()%9)-4},static_cast<unsigned>(1+rng()%8)});
        WaterField left,right;
        for(auto [p,v]:initial) CHECK(left.set(p,v));
        // Unique final values in reverse order preserve the original initial field.
        auto final=left.cells();for(auto [p,v]:final)CHECK(right.set(p,v));
        const auto mass=left.units();
        auto solid=[](Vec3 p){return p.y<=0 || p.x<-5 || p.x>5 || p.z<-5 || p.z>5;};
        for(int i=0;i<100;++i) {
            left.tick(solid);right.tick(solid);CHECK(left.units()==mass && right.units()==mass && left.cells()==right.cells());
            for(auto [p,v]:left.cells())CHECK(v>0 && v<=8 && !solid(p));
        }
    }
    // Falling water column in mid-air does not spread horizontally until supported,
    // and even a 1/8 puddle on a ledge drains completely over a drop-off!
    {
        WaterField wf;
        CHECK(wf.set({0, 10, 0}, 8));
        auto floor_only = [](Vec3 p) { return p.y <= 0; };
        wf.tick(floor_only);
        // After 1 tick in mid-air, water moved straight down to (0,9,0) with zero side spray!
        CHECK(wf.units() == 8 && wf.get({0, 9, 0}) == 8 && wf.cells().size() == 1);

        WaterField ledge;
        CHECK(ledge.set({0, 5, 0}, 1)); // single 1/8 unit sitting on ledge x<=0, y=4; x=1 is open drop-off!
        auto ledge_solid = [](Vec3 p) {
            if (p.y <= 0) return true;
            if (p.y == 4 && p.x <= 0 && std::abs(p.z) <= 2) return true;
            if (p.y == 5 && (p.x < 0 || std::abs(p.z) >= 1)) return true; // channel open only toward +X drop-off
            return false;
        };
        for (int i = 0; i < 16; ++i) ledge.tick(ledge_solid);
        CHECK(ledge.units() == 1 && ledge.get({0, 5, 0}) == 0);
    }
    std::cout<<"Finite water volume, blocked boundaries and determinism verified\n";
}
