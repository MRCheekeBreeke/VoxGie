// g++ -O2 -std=c++20 -Iinclude tools/benchmark_streaming.cpp src/world.cpp -o build/bench_streaming
#include "voxgie/world.hpp"
#include "voxgie/chunk_order.hpp"
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
int main(int argc,char** argv) {
    using namespace voxgie;using Clock=std::chrono::steady_clock;
    auto start=Clock::now();auto first=chunk_order({0,2,0},63);auto built=Clock::now();
    auto second=chunk_order({1,2,0},63);auto moved=Clock::now();
    std::cout<<"radius63 positions="<<first.size()<<" first_ms="<<std::chrono::duration<double,std::milli>(built-start).count()<<" move_ms="<<std::chrono::duration<double,std::milli>(moved-built).count()<<'\n';
    auto version=(argc>1 && std::string(argv[1])=="expanded")?TerrainVersion::expanded:(argc>1 && std::string(argv[1])=="biomes")?TerrainVersion::biomes:TerrainVersion::canopy;
    World world;world.set_terrain_version(version);
    auto order=chunk_order({0,2,0},25);std::uint64_t hash=1469598103934665603ull;std::size_t count=0;
    start=Clock::now();
    for(auto c:order) {
        auto chunk=world.chunk(c);
        for(auto v:chunk) {hash^=v;hash*=1099511628211ull;}
        if(++count==60000)break;
    }
    std::cout<<"terrain="<<int(version)<<" chunks="<<count<<" ms="<<std::chrono::duration<double,std::milli>(Clock::now()-start).count()<<" fnv="<<hash<<'\n';
}
