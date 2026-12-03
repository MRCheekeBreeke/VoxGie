#include "voxgie/light.hpp"
#include <cstdlib>
#include <iostream>
#define CHECK(x) do {if(!(x)){std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';std::exit(1);}} while(0)
using namespace voxgie;
int main() {
    auto open=[](Vec3){return false;};
    LightSource red{{-1,60,0},{15,0,0}},blue{{1,60,0},{0,0,15}};
    auto result=propagate_rgb({red,blue},open);
    CHECK((result.at({0,60,0})==RgbLight{14,0,14}));
    CHECK((result.at({1,60,0})==RgbLight{13,0,15}));
    CHECK(!result.contains({20,60,0}));
    CHECK(result==propagate_rgb({blue,red},open));
    auto wall=[](Vec3 p){return p.x==0;};
    auto blocked=propagate_rgb({red,blue},wall);
    CHECK(!blocked.contains({0,60,0}));CHECK((blocked.at({1,60,0})==RgbLight{0,0,15}));
    CHECK((blocked.at({-1,60,0})==RgbLight{15,0,0}));
    // Rebuilding after removal and edits leaves no ghost channels.
    auto removed=propagate_rgb({blue},open);CHECK((removed.at({0,60,0})==RgbLight{0,0,14}));
    CHECK(propagate_rgb({},open).empty());
    auto cross=propagate_rgb({{{-16,0,0},{0,15,0}}},open);
    CHECK((cross.at({-17,0,0})==RgbLight{0,14,0}));
    auto limited=[](Vec3 p){return p.x<0;};
    auto edge=propagate_rgb({{{0,0,0},{99,2,0}}},limited);
    CHECK((edge.at({0,0,0})==RgbLight{15,2,0}));CHECK(!edge.contains({-1,0,0}));
    // A roof blocks direct sun, an open shaft admits it at all depths, and
    // sideways cave lighting attenuates. Rebuilding after edits removes light.
    auto roof=[](Vec3 p){return p.y==8 && p.x!=0;};
    auto exposed=[&](Vec3 p){return p.y>8 || p.x==0;};
    auto sky=propagate_sky({-15,0,-15},31,12,31,roof,exposed);CHECK(sky);
    CHECK(sky->at({0,1,0})==15 && sky->at({1,1,0})==14 && sky->at({8,1,0})==7);
    CHECK(sky->at({15,1,0})==0 && sky->at({1,8,0})==0 && sky->at({1,9,0})==15);
    auto closed=propagate_sky({-15,0,-15},31,12,31,[](Vec3 p){return p.y==8;},[](Vec3 p){return p.y>8;});
    CHECK(closed && closed->at({0,1,0})==0 && closed->at({0,9,0})==15);
    CHECK(!propagate_sky({0,0,0},65,1,1,open,open));
    CHECK(!propagate_sky({coordinate_limit-1,0,0},2,1,1,open,open));
    CHECK(!propagate_sky({0,0,0},1,1,1,{},open));
    std::cout<<"RGB attenuation, occlusion, mixing and recomputation verified\n";
}
