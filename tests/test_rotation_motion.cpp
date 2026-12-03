#include "voxgie/rotation_motion.hpp"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <unordered_set>
#define CHECK(x) do{if(!(x)){std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';std::exit(1);}}while(0)
using namespace voxgie;
int main() {
    std::vector<BodyCell> beam;for(int x=0;x<6;++x)beam.push_back({{x,0,0},oak_wood});
    auto body=VoxelBody::create({0,200,0},beam);CHECK(body);
    auto support=[](Vec3 p){return p==Vec3{0,199,0};};
    auto obstacle=[](Vec3 p){return p==Vec3{0,199,0} || p==Vec3{3,197,0};};
    auto mass=[](Voxel){return std::uint64_t{1};};
    auto pivot=body->tipping_pivot(support,mass);CHECK(pivot);
    auto motion=RotationMotion::begin(*body,*pivot,obstacle,100000);CHECK(motion);
    CHECK(motion->advance(.05,1,obstacle,100000)==RotationMotion::Step::moved);
    CHECK(std::abs(motion->angle()+.05)<1e-12 && body->cells()==motion->body().cells());
    auto old=motion->angle();
    CHECK(motion->advance(.05,1,obstacle,1)==RotationMotion::Step::limit && motion->angle()==old);
    CHECK(motion->advance(std::numeric_limits<double>::quiet_NaN(),1,obstacle,100000)==RotationMotion::Step::invalid && motion->angle()==old);
    bool stopped=false;for(int i=0;i<40;++i) {
        auto result=motion->advance(.05,1,obstacle,100000);
        if(result==RotationMotion::Step::stopped){stopped=true;break;}
        CHECK(result==RotationMotion::Step::moved);
    }
    CHECK(stopped && motion->stopped() && motion->angle()<-.05 && motion->angle()>-1.57);
    std::vector<Vec3> cells;CHECK(motion->body().sweep_rotation(*pivot,motion->angle(),motion->angle(),obstacle,100000,&cells)==RotationCheck::clear);
    for(auto p:cells)CHECK(!obstacle(p));
    old=motion->angle();CHECK(motion->advance(.05,1,obstacle,100000)==RotationMotion::Step::stopped && motion->angle()==old);
    auto free_motion=RotationMotion::begin(*body,*pivot,support,100000);CHECK(free_motion);
    auto step=RotationMotion::Step::moved;for(int i=0;i<40 && step==RotationMotion::Step::moved;++i)step=free_motion->advance(.05,1,support,100000);
    CHECK(step==RotationMotion::Step::complete && std::abs(free_motion->angle()+1.5707963267948966)<1e-14);
    CHECK(free_motion->advance(.05,1,support,100000)==RotationMotion::Step::complete);
    CHECK(!RotationMotion::begin(*body,{1,1,{}},support,1000));
    std::cout<<"Bounded angular motion, contact and failures verified\n";
}
