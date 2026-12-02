#include "voxgie/world.hpp"
#include <chrono>
#include <iostream>
int main() {
    using namespace voxgie; World w;w.set_terrain_version(TerrainVersion::leafy);
    std::uint64_t checksum=0;auto start=std::chrono::steady_clock::now();
    for(int rep=0;rep<2;++rep) for(int x=-28;x<28;x+=2) for(int z=-28;z<28;z+=2) for(int y=0;y<8;++y) {
        auto c=w.chunk({x,y,z});for(auto b:c) checksum=(checksum*131)^b;
    }
    std::cout<<"terrain ms "<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()<<" checksum "<<checksum<<'\n';
}
