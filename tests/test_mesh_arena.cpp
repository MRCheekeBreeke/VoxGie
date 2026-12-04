#include "voxgie/mesh_arena.hpp"
#include "voxgie/mesh_eviction.hpp"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <random>
#include <vector>
#define CHECK(x) do { if(!(x)) {std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';return 1;} } while(0)
int main() {
    using namespace voxgie;
    std::vector<MeshEvictionCandidate> candidates{{{1,0,0},100,50},{{2,0,0},400,30},{{3,0,0},900,40},{{4,0,0},25,90}};
    auto plan=mesh_eviction_plan(candidates,100,60);
    CHECK(plan.size()==2 && plan[0]==(Vec3{3,0,0}) && plan[1]==(Vec3{2,0,0}));
    CHECK(mesh_eviction_plan(candidates,100,71).empty()); // do not displace equal or nearer chunks
    CHECK(mesh_eviction_plan(candidates,100,0).empty());
    {
        std::vector<MeshEvictionCandidate> ties{{{-2,0,1},256,40},{{2,0,-1},256,40},{{-2,0,-1},256,64},{{2,0,1},256,40}};
        auto first=mesh_eviction_plan(ties,100,80);
        std::reverse(ties.begin(),ties.end());
        CHECK(first==mesh_eviction_plan(ties,100,80));
        CHECK(first.size()==2 && first[0]==(Vec3{-2,0,-1}) && first[1]==(Vec3{-2,0,1}));
    }
    std::mt19937 policy_rng(65432);
    for(int trial=0;trial<2000;++trial) {
        std::vector<MeshEvictionCandidate> options;std::size_t possible=0;
        double target=double(policy_rng()%1000);std::size_t deficit=1+policy_rng()%3000;
        for(int i=0;i<50;++i) {double d=double(policy_rng()%1000);std::size_t bytes=policy_rng()%100;
            options.push_back({{i,0,0},d,bytes});if(d>target)possible+=bytes;}
        auto chosen=mesh_eviction_plan(options,target,deficit);
        CHECK(chosen.empty()==(possible<deficit));std::size_t freed=0;double previous=1001;
        for(auto c:chosen) {CHECK(c.x>=0 && c.x<50);const auto& item=options[std::size_t(c.x)];
            CHECK(item.distance2>target && item.bytes && item.distance2<=previous);previous=item.distance2;freed+=item.bytes;}
        if(!chosen.empty())CHECK(freed>=deficit);
    }
    MeshArena arena(128);CHECK(arena.allocate(40)==0);CHECK(arena.allocate(40)==40);CHECK(arena.allocate(48)==80);
    CHECK(!arena.allocate(1));CHECK(arena.release(40,40));CHECK(!arena.release(40,40));
    CHECK(arena.allocate(20)==40);CHECK(arena.allocate(20)==60);CHECK(arena.release(60,20));
    CHECK(arena.release(80,48));CHECK(arena.extent()==60);CHECK(arena.release(40,20));CHECK(arena.extent()==40);
    CHECK(arena.release(0,40));CHECK(arena.extent()==0);
    std::mt19937 rng(1542);std::vector<std::pair<std::size_t,std::size_t>> live;std::vector<int> occupied(128);
    for(int n=0;n<100000;++n) {
        if(live.empty() || rng()%2) {
            auto len=std::size_t(1+rng()%20);auto pos=arena.allocate(len);
            if(pos) {
                CHECK(*pos+len<=128);for(auto j=*pos;j<*pos+len;++j) {CHECK(!occupied[j]);occupied[j]=1;}
                live.emplace_back(*pos,len);
            }
        } else {
            auto i=rng()%live.size();auto [pos,len]=live[i];CHECK(arena.release(pos,len));
            for(auto j=pos;j<pos+len;++j) {CHECK(occupied[j]);occupied[j]=0;}
            live.erase(live.begin()+i);
        }
        auto last=std::find(occupied.rbegin(),occupied.rend(),1);
        CHECK(arena.extent()==(last==occupied.rend()?0:occupied.size()-std::size_t(last-occupied.rbegin())));
    }
    arena.clear();CHECK(arena.extent()==0);CHECK(arena.allocate(128)==0);
    std::cout<<"Stable mesh ranges, reuse, coalescing and bounds verified\n";
}
