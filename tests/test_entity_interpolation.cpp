#include "voxgie/entity_interpolation.hpp"
#include <cmath>
#include <cstdlib>
#include <iostream>
#define CHECK(x) do{if(!(x)){std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';std::exit(1);}}while(0)
using namespace voxgie;
int main(){
    auto body=EntityReplica::create(1,1,{0,100,0},0,{{{0,0,0},oak_wood}});CHECK(body);
    EntityInterpolation filter;using S=EntityInterpolation::Snapshot;
    auto ptr=[](const EntityReplica& e){return std::make_shared<const EntityReplica>(e);};
    auto y=[](const S& s){return s[0]->origin().y+s[0]->offset_y();};
    CHECK(y(filter.sample({ptr(*body)},0))==100);
    auto moved=*body;CHECK(moved.set_pose({0,98,0},0));
    CHECK(y(filter.sample({ptr(moved)},1))==100);
    CHECK(std::abs(y(filter.sample({ptr(moved)},1.05))-99)<1e-8);
    CHECK(std::abs(y(filter.sample({ptr(moved)},1.1))-98)<1e-8);
    CHECK(body->origin().y==100 && moved.origin().y==98); // authoritative inputs untouched
    CHECK(moved.set_pose({0,97,0},.25));
    CHECK(std::abs(y(filter.sample({ptr(moved)},1.1))-98)<1e-8);
    CHECK(std::abs(y(filter.sample({ptr(moved)},1.15))-97.625)<1e-8);
    auto fresh=EntityReplica::create(1,2,{0,70,0},0,{{{0,0,0},oak_wood}});CHECK(fresh);
    CHECK(y(filter.sample({ptr(*fresh)},1.16))==70); // never interpolate across geometry changes
    CHECK(filter.sample({},1.2).empty());
    CHECK(y(filter.sample({ptr(moved)},1.3))==97.25); // removed id starts anew
    CHECK(moved.set_pose({0,10,0},0));CHECK(y(filter.sample({ptr(moved)},1.31))==10); // teleport
    auto arriving=EntityReplica::create(5,1,{0,90,0},0,{{{0,0,0},oak_wood}});CHECK(arriving && arriving->set_initial_pose({0,100,0},.5));
    EntityInterpolation delayed;CHECK(y(delayed.sample({ptr(*arriving)},2))==100.5);
    CHECK(std::abs(y(delayed.sample({ptr(*arriving)},2.125))-95.25)<1e-8);
    CHECK(y(delayed.sample({ptr(*arriving)},2.25))==90);
    EntityInterpolation angular;auto turn=*body;RotationPivot pivot{0,1,{1,0,0}};
    CHECK(turn.set_rotation(pivot,0));CHECK(angular.sample({ptr(turn)},3)[0]->rotation_angle()==0);
    CHECK(turn.set_rotation(pivot,-.4));CHECK(angular.sample({ptr(turn)},3.1)[0]->rotation_angle()==0);
    auto half=angular.sample({ptr(turn)},3.15);CHECK(std::abs(half[0]->rotation_angle()+.2)<1e-8);
    CHECK(std::abs(angular.sample({ptr(turn)},3.2)[0]->rotation_angle()+.4)<1e-8);
    CHECK(turn.rotation_angle()==-.4 && half[0]->rotation_angle()!=turn.rotation_angle());
    CHECK(angular.sample({},3.3).empty());CHECK(angular.sample({ptr(turn)},3.4)[0]->rotation_angle()==-.4);
    std::cout<<"Render-only entity interpolation, updates, teleports and deletion verified\n";
}
