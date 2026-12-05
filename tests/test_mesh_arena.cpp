#include "voxgie/mesh_arena.hpp"
#include "voxgie/mesh_eviction.hpp"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <random>
#include <string>
#include <vector>
#define CHECK(x) do { if(!(x)) {std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';return 1;} } while(0)
namespace {
std::vector<voxgie::Vec3> reference_eviction_plan(std::vector<voxgie::MeshEvictionCandidate> candidates,double target_distance2,std::size_t deficit) {
    if(!deficit)return {};
    candidates.erase(std::remove_if(candidates.begin(),candidates.end(),[&](const auto& c){return !(c.distance2>target_distance2) || !c.bytes;}),candidates.end());
    std::sort(candidates.begin(),candidates.end(),[](const auto& a,const auto& b){
        if(a.distance2!=b.distance2)return a.distance2>b.distance2;
        if(a.bytes!=b.bytes)return a.bytes>b.bytes;
        if(a.coord.x!=b.coord.x)return a.coord.x<b.coord.x;
        if(a.coord.y!=b.coord.y)return a.coord.y<b.coord.y;
        return a.coord.z<b.coord.z;
    });
    std::vector<voxgie::Vec3> result;
    for(const auto& c:candidates) {
        result.push_back(c.coord);
        if(c.bytes>=deficit)return result;
        deficit-=c.bytes;
    }
    return {};
}
}
int main(int argc,char** argv) {
    using namespace voxgie;
    if(argc==2 && std::string(argv[1])=="--benchmark") {
        std::mt19937 rng(918273);
        std::vector<MeshEvictionCandidate> vbos;
        vbos.reserve(35000);
        for(int i=0;i<35000;++i) {
            int x=int(rng()%81)-40,y=int(rng()%9)-4,z=int(rng()%81)-40;
            double d2=double(x*x+y*y+z*z)*256.0;
            std::size_t bytes=2048+std::size_t(rng()%10240);
            vbos.push_back({{x,y,z},d2,bytes});
        }
        struct Request {double target_d2;std::size_t deficit;};
        std::vector<Request> requests;
        for(int i=0;i<240;++i) {
            double r=18.0+double(rng()%22);
            requests.push_back({r*r*256.0,4096+std::size_t(rng()%16384)});
        }
        auto mix=[](std::uint64_t h,Vec3 c) {
            h=h*1315423911u+static_cast<std::uint64_t>(c.x);
            h=h*1315423911u+static_cast<std::uint64_t>(c.y);
            return h*1315423911u+static_cast<std::uint64_t>(c.z);
        };
        auto bench_ref=[&] {
            std::uint64_t sum=0;
            auto t0=std::chrono::steady_clock::now();
            for(const auto& req:requests) {
                auto plan=reference_eviction_plan(vbos,req.target_d2,req.deficit);
                for(auto c:plan)sum=mix(sum,c);
            }
            double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count();
            return std::pair{ms,sum};
        };
        auto bench_opt=[&] {
            std::uint64_t sum=0;
            std::vector<MeshEvictionCandidate> scratch;
            scratch.reserve(vbos.size());
            auto t0=std::chrono::steady_clock::now();
            for(const auto& req:requests) {
                scratch.clear();
                for(const auto& c:vbos)if(c.distance2>req.target_d2 && c.bytes)scratch.push_back(c);
                auto plan=mesh_eviction_plan(scratch,req.target_d2,req.deficit);
                for(auto c:plan)sum=mix(sum,c);
            }
            double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count();
            return std::pair{ms,sum};
        };
        auto a1=bench_ref();auto b1=bench_opt();auto b2=bench_opt();auto a2=bench_ref();
        CHECK(a1.second==b1.second && b1.second==b2.second && a1.second==a2.second);
        std::cout<<"mesh_eviction 35k VBOs x 240 installs (30 frames @ 8/frame): ref "<<a1.first<<" / "<<a2.first<<" ms, opt "<<b1.first<<" / "<<b2.first<<" ms (not FPS)\n";
        return 0;
    }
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
    std::size_t fast_cases=0,heap_cases=0;
    for(int trial=0;trial<2000;++trial) {
        std::vector<MeshEvictionCandidate> options;std::size_t possible=0;
        double target=double(policy_rng()%200);
        std::size_t deficit=1+policy_rng()%(trial%2?600:4000);
        for(int i=0;i<60;++i) {
            double d=double(policy_rng()%200);std::size_t bytes=policy_rng()%100;
            Vec3 coord{int(policy_rng()%9)-4,int(policy_rng()%5)-2,i};
            options.push_back({coord,d,bytes});if(d>target)possible+=bytes;
        }
        auto chosen=mesh_eviction_plan(options,target,deficit);
        auto expected=reference_eviction_plan(options,target,deficit);
        CHECK(chosen==expected);
        CHECK(chosen.empty()==(possible<deficit));
        if(!chosen.empty()) {if(chosen.size()<=16)++fast_cases;else ++heap_cases;}
    }
    CHECK(fast_cases>0 && heap_cases>0);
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
