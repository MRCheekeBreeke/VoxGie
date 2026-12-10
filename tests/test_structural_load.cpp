#include "voxgie/structural_load.hpp"
#include "voxgie/fragments.hpp"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <cmath>
#include <unordered_map>
#define CHECK(x) do {if(!(x)){std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';std::exit(1);}}while(0)
using namespace voxgie;
int main() {
    CHECK(impact_load_multiplier(0)==1000 && impact_load_multiplier(14)==2000);
    CHECK(impact_load_multiplier(100)==52020);
    CHECK(impact_load_multiplier(-1)==0 && impact_load_multiplier(101)==0);
    CHECK(impact_load_multiplier(std::numeric_limits<double>::quiet_NaN())==0);
    std::vector<BodyCell> cells={{{0,0,0},red_lamp}};
    for(int y=0;y<30;++y)cells.push_back({{1,y,0},stone});
    auto body=VoxelBody::create({0,200,0},cells);CHECK(body);
    auto floor=[](Vec3 p){return p==Vec3{0,199,0};};
    auto plan=plan_static_load(*body,floor,default_voxel_mass_grams,default_bond_strength);
    CHECK(plan.status==LoadStatus::split && plan.components.size()==2);
    std::unordered_map<Vec3,Voxel,Vec3Hash> recovered;
    for(const auto& part:plan.components) {
        CHECK(VoxelBody::create(body->origin(),part));
        for(auto c:part)CHECK(recovered.emplace(c.position,c.material).second);
    }
    CHECK(recovered==body->cells());
    auto reverse=cells;std::reverse(reverse.begin(),reverse.end());auto other=VoxelBody::create({0,200,0},reverse);CHECK(other);
    auto same=plan_static_load(*other,floor,default_voxel_mass_grams,default_bond_strength);
    CHECK(same.status==LoadStatus::split && same.components.size()==plan.components.size());
    for(std::size_t i=0;i<same.components.size();++i) {
        CHECK(same.components[i].size()==plan.components[i].size());
        for(std::size_t j=0;j<same.components[i].size();++j)
            CHECK(same.components[i][j].position==plan.components[i][j].position && same.components[i][j].material==plan.components[i][j].material);
    }
    CHECK(plan_static_load(*body,[](Vec3){return false;},default_voxel_mass_grams,default_bond_strength).status==LoadStatus::unsupported);
    CHECK(plan_static_load(*body,floor,default_voxel_mass_grams,default_bond_strength,30).status==LoadStatus::limit);
    CHECK(plan_static_load(*body,floor,[](Voxel){return std::uint64_t(0);},default_bond_strength).status==LoadStatus::invalid);
    CHECK(plan_static_load(*body,floor,[](Voxel){return std::numeric_limits<std::uint64_t>::max();},default_bond_strength).status==LoadStatus::invalid);
    auto strong=plan_static_load(*body,floor,default_voxel_mass_grams,[](Voxel){return BondStrength{100000000,100000000};});
    CHECK(strong.status==LoadStatus::stable && strong.components.empty());
    auto light=cells;light.resize(10);auto small=VoxelBody::create({0,200,0},light);CHECK(small);
    CHECK(plan_static_load(*small,floor,default_voxel_mass_grams,default_bond_strength).status==LoadStatus::stable);
    // Two equally short support paths divide the load, avoiding a false break.
    auto bridge=VoxelBody::create({0,200,0},{{{0,0,0},stone},{{1,0,0},stone},{{0,1,0},stone},{{1,1,0},stone}});CHECK(bridge);
    auto two_supports=[](Vec3 p){return p.y==199 && p.z==0 && (p.x==0 || p.x==1);};
    auto ten=[](Voxel){return std::uint64_t(10);};
    auto fifteen=[](Voxel){return BondStrength{15,15};};
    CHECK(plan_static_load(*bridge,two_supports,ten,fifteen).status==LoadStatus::stable);
    CHECK(plan_static_load(*bridge,floor,ten,fifteen).status==LoadStatus::stable); // 10 per path
    auto chain=VoxelBody::create({0,200,0},{{{0,0,0},stone},{{0,1,0},stone},{{0,2,0},stone}});CHECK(chain);
    auto one=[](Voxel){return std::uint64_t(1);};
    auto cap2=[](Voxel){return BondStrength{2,2};};auto cap1=[](Voxel){return BondStrength{1,1};};
    CHECK(plan_static_load(*chain,floor,one,cap2).status==LoadStatus::stable); // equality is safe
    CHECK(plan_static_load(*chain,floor,one,cap1).status==LoadStatus::split);
    // Failure of a single bond in a cycle is detected but cannot be saved as
    // a disconnected body; report that limitation without fabricating a cut.
    auto loop=VoxelBody::create({0,200,0},{{{0,0,0},stone},{{1,0,0},red_lamp},{{0,1,0},stone},{{1,1,0},stone}});CHECK(loop);
    auto weak_side=[](Voxel v){return v==red_lamp?BondStrength{100000,1000}:BondStrength{10000000,10000000};};
    auto partial=plan_static_load(*loop,floor,default_voxel_mass_grams,weak_side);
    CHECK(partial.status==LoadStatus::connected_failure && partial.components.empty());
    std::vector<BodyCell> anchored_cells={{{0,0,0},oak_wood},{{0,1,0},oak_wood}};
    auto constant_mass=[](Vec3,Voxel){return std::uint64_t(10);};
    auto capacity=[](Voxel){return BondStrength{15,15};};
    // One actual support overloaded by a tower fails independently of input order.
    auto bottom=[](Vec3 p){return p==Vec3{0,-1,0}?Voxel(stone):Voxel(air);};
    auto overloaded=plan_anchored_load({},anchored_cells,bottom,constant_mass,capacity);
    CHECK(overloaded.fractured && !overloaded.detached_components.empty());
    std::reverse(anchored_cells.begin(),anchored_cells.end());
    auto overloaded_reversed=plan_anchored_load({},anchored_cells,bottom,constant_mass,capacity);
    CHECK(overloaded_reversed.fractured && overloaded_reversed.detached_components.size()==overloaded.detached_components.size());
    // A one-voxel support must not carry the same load as two supports.
    std::vector<BodyCell> tower;
    for(int y=0;y<7;++y) for(int x=0;x<2;++x) tower.push_back({{x,y,0},stone});
    auto support_capacity=[](Voxel){return BondStrength{100,100};};
    auto both=[](Vec3 p){return p.y==-1 && p.z==0 && (p.x==0 || p.x==1) ? Voxel(stone) : Voxel(air);};
    auto one_support=[](Vec3 p){return p==Vec3{0,-1,0} ? Voxel(stone) : Voxel(air);};
    CHECK(!plan_anchored_load({},tower,both,constant_mass,support_capacity).fractured);
    CHECK(plan_anchored_load({},tower,one_support,constant_mass,support_capacity).fractured);
    std::cout<<"Deterministic bounded material load, failure and mass conservation verified\n";
}
