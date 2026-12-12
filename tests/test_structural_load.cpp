#include "voxgie/structural_load.hpp"
#include "../src/foliage_support.hpp"
#include "voxgie/fragments.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>
#include <unordered_set>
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
    // Failure of a single bond in a cycle must be returned and reusable, even
    // though the alternate path keeps the body connected.
    auto loop=VoxelBody::create({0,200,0},{{{0,0,0},stone},{{1,0,0},red_lamp},{{0,1,0},stone},{{1,1,0},stone}});CHECK(loop);
    auto weak_side=[](Voxel v){return v==red_lamp?BondStrength{100000,1000}:BondStrength{10000000,10000000};};
    auto partial=plan_static_load(*loop,floor,default_voxel_mass_grams,weak_side);
    CHECK(partial.status==LoadStatus::connected_failure && partial.components.empty() && !partial.failed_bonds.empty());
    auto damaged_loop=loop->with_broken_bonds(partial.failed_bonds);CHECK(damaged_loop);
    auto after_damage=plan_static_load(*damaged_loop,floor,default_voxel_mass_grams,weak_side);
    CHECK(after_damage.status!=LoadStatus::invalid && after_damage.status!=LoadStatus::unsupported);
    for(const auto b:after_damage.failed_bonds)CHECK(!damaged_loop->broken_bonds().contains(b));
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
    // A failed face can leave a component connected through an alternate
    // route. Report that damage even though nothing has detached yet.
    auto one_anchor=[](Vec3 p){return p==Vec3{0,-1,0}?Voxel(stone):Voxel(air);};
    auto weak_lamp=[](Voxel v){return v==red_lamp?BondStrength{24,12}:BondStrength{100,100};};
    std::vector<BodyCell> damage_loop={{{0,0,0},stone},{{1,0,0},red_lamp},{{0,1,0},stone},{{1,1,0},stone}};
    auto damaged=plan_anchored_load({},damage_loop,one_anchor,constant_mass,weak_lamp);
    CHECK(damaged.valid && !damaged.fractured && !damaged.failed_bonds.empty());
    const auto weak_face=make_voxel_bond({0,0,0},{1,0,0});CHECK(weak_face);
    CHECK(std::find(damaged.failed_bonds.begin(),damaged.failed_bonds.end(),*weak_face)!=damaged.failed_bonds.end());
    std::unordered_set<VoxelBond,VoxelBondHash> broken(damaged.failed_bonds.begin(),damaged.failed_bonds.end());
    auto saved_damage=[&](const VoxelBond& b){return broken.contains(b);};
    auto repeated=plan_anchored_load({},damage_loop,one_anchor,constant_mass,weak_lamp,8192,saved_damage);
    CHECK(repeated.valid && !repeated.fractured && repeated.failed_bonds.empty());
    std::reverse(damage_loop.begin(),damage_loop.end());
    auto reversed_damage=plan_anchored_load({},damage_loop,one_anchor,constant_mass,weak_lamp);
    CHECK(reversed_damage.valid && reversed_damage.failed_bonds==damaged.failed_bonds);
    // Once the alternate path disappears, previously broken bonds cannot
    // magically heal merely because the load on the remaining face is small.
    std::vector<BodyCell> cut_loop={{{0,0,0},stone},{{1,0,0},red_lamp}};
    auto severed=plan_anchored_load({},cut_loop,one_anchor,constant_mass,weak_lamp,8192,saved_damage);
    CHECK(severed.valid && severed.fractured && severed.detached_components.size()==1);
    CHECK(severed.detached_components[0].size()==1 && (severed.detached_components[0][0].position==Vec3{1,0,0}));
    CHECK(severed.failed_bonds.empty());
    // External support failures are individual face keys as well.
    auto too_weak=[](Voxel){return BondStrength{5,5};};
    auto external=plan_anchored_load({},{{{0,0,0},stone}},one_anchor,constant_mass,too_weak);
    CHECK(external.valid && external.fractured && external.failed_bonds.size()==1);
    CHECK(external.failed_bonds[0]==*make_voxel_bond({0,0,0},{0,-1,0}));
    CHECK(make_voxel_bond({0,0,0},{0,1,0})==make_voxel_bond({0,1,0},{0,0,0}));
    CHECK(!make_voxel_bond({0,0,0},{1,1,0}));
    CHECK(!valid_voxel_bond({{coordinate_limit-1,0,0},0}));
    CHECK(!valid_voxel_bond({{0,0,0},3}));
    CHECK(!plan_anchored_load({},{{{0,0,0},stone},{{0,0,0},stone}},one_anchor,constant_mass,weak_lamp).valid);
    CHECK(!plan_anchored_load({},{{{std::numeric_limits<std::int64_t>::max(),0,0},stone}},one_anchor,constant_mass,weak_lamp).valid);
    auto huge_load=[](Vec3,Voxel){return std::numeric_limits<std::uint64_t>::max();};
    CHECK(!plan_anchored_load({},{{{0,0,0},stone}},one_anchor,huge_load,weak_lamp).valid);

    // Six successive redistributions are required here. A fixed four-pass
    // cutoff leaves two supports falsely intact and reports a partial plan.
    // Every node has its own deterministic mass and face capacities.
    {
        constexpr std::array<Vec3,18> positions={
            Vec3{0,0,0},Vec3{1,0,0},Vec3{2,0,0},Vec3{3,0,0},Vec3{4,0,0},
            Vec3{0,1,0},Vec3{1,1,0},Vec3{2,1,0},Vec3{3,1,0},Vec3{4,1,0},
            Vec3{4,2,0},Vec3{0,3,0},Vec3{1,3,0},Vec3{2,3,0},Vec3{3,3,0},Vec3{4,3,0},
            Vec3{3,4,0},Vec3{4,4,0}};
        struct Props {std::uint64_t mass,vertical,horizontal;};
        constexpr std::array<Props,18> props={
            Props{15,20,70},Props{15,100,70},Props{8,70,30},Props{15,50,20},Props{15,40,100},
            Props{3,100,20},Props{3,50,70},Props{8,12,20},Props{5,12,12},Props{10,30,100},
            Props{10,50,50},Props{8,100,100},Props{5,50,40},Props{15,12,20},Props{15,50,40},Props{8,20,30},
            Props{5,50,30},Props{3,100,40}};
        constexpr std::array<std::uint64_t,5> support_caps={20,20,20,200,60};
        std::vector<BodyCell> complex;
        for(std::size_t i=0;i<positions.size();++i)complex.push_back({positions[i],Voxel(i+1)});
        auto support=[](Vec3 p)->Voxel {return p.y==-1 && p.z==0 && p.x>=0 && p.x<5?Voxel(26+p.x):Voxel(air);};
        auto mass=[&](Vec3,Voxel v){return props[v-1].mass;};
        auto strength=[&](Voxel v)->BondStrength {
            if(v>=1 && v<=18)return {props[v-1].vertical,props[v-1].horizontal};
            if(v>=26 && v<=30)return {support_caps[v-26],support_caps[v-26]};
            return {};
        };
        auto incomplete=plan_anchored_load({},complex,support,mass,strength,8192,{},positions.size()*4);
        CHECK(!incomplete.valid && incomplete.failed_bonds.empty() && incomplete.detached_components.empty());
        auto complete=plan_anchored_load({},complex,support,mass,strength);
        CHECK(complete.valid && complete.fractured && complete.anchored_components.empty());
        CHECK(std::find(complete.failed_bonds.begin(),complete.failed_bonds.end(),*make_voxel_bond({0,0,0},{0,-1,0}))!=complete.failed_bonds.end());
        CHECK(std::find(complete.failed_bonds.begin(),complete.failed_bonds.end(),*make_voxel_bond({3,0,0},{3,-1,0}))!=complete.failed_bonds.end());
        std::unordered_set<VoxelBond,VoxelBondHash> all(complete.failed_bonds.begin(),complete.failed_bonds.end());
        auto old=[&](const VoxelBond& b){return all.contains(b);};
        auto repeat=plan_anchored_load({},complex,support,mass,strength,8192,old);
        CHECK(repeat.valid && repeat.fractured && repeat.failed_bonds.empty() && repeat.anchored_components.empty());
    }
    // Property check: a complete cascade must be idempotent. Persisting all
    // reported failures and solving the same scene again cannot discover an
    // extra failure, and the complete cell partition must be unchanged.
    {
        std::mt19937 rng(719827);
        const std::array<Voxel,4> materials={Voxel(stone),Voxel(red_lamp),Voxel(oak_wood),Voxel(clay)};
        auto strength=[](Voxel v)->BondStrength {
            if(v==red_lamp)return {16,9};
            if(v==oak_wood)return {32,18};
            if(v==clay)return {48,30};
            return {80,60};
        };
        auto mass=[](Vec3 p,Voxel)->std::uint64_t {return 3+std::uint64_t((p.x*3+p.y*5+50)%11);};
        auto supports=[](Vec3 p)->Voxel {return p.y==-1 && p.z==0 && p.x>=0 && p.x<5?Voxel(stone):Voxel(air);};
        for(int trial=0;trial<350;++trial) {
            std::vector<BodyCell> shape;
            for(int y=0;y<5;++y)for(int x=0;x<5;++x)
                if(y==0 || (rng()%5)!=0)shape.push_back({{x,y,0},materials[rng()%materials.size()]});
            auto first=plan_anchored_load({},shape,supports,mass,strength);
            CHECK(first.valid);
            std::unordered_set<VoxelBond,VoxelBondHash> failed;
            for(const auto& edge:first.failed_bonds)CHECK(valid_voxel_bond(edge) && failed.insert(edge).second);
            auto previous=[&](const VoxelBond& b){return failed.contains(b);};
            std::shuffle(shape.begin(),shape.end(),rng);
            auto second=plan_anchored_load({},shape,supports,mass,strength,8192,previous);
            CHECK(second.valid && second.failed_bonds.empty() && first.fractured==second.fractured);
            auto membership=[](const auto& groups) {
                std::vector<std::vector<Vec3>> result;
                for(const auto& group:groups){std::vector<Vec3> part;for(const auto& c:group)part.push_back(c.position);result.push_back(std::move(part));}
                return result;
            };
            CHECK(membership(first.anchored_components)==membership(second.anchored_components));
            CHECK(membership(first.detached_components)==membership(second.detached_components));
        }
    }
    // Solvers may be invoked from callbacks. The nested dense-index build must
    // not overwrite the outer solver's scratch table or alter its result.
    {
        bool called=false;
        auto recurse_anchor=[&](Vec3 p)->Voxel {
            if(!called) {
                called=true;
                auto inner=plan_static_load(*chain,floor,one,cap2);
                CHECK(inner.status==LoadStatus::stable);
            }
            return both(p);
        };
        auto result=plan_anchored_load({},tower,recurse_anchor,constant_mass,support_capacity);
        CHECK(called && result.valid && !result.fractured && result.failed_bonds.empty());
    }
    {
        bool called=false;
        auto recurse_blocked=[&](Vec3 p) {
            if(!called) {
                called=true;
                auto inner=plan_anchored_load({},damage_loop,one_anchor,constant_mass,weak_lamp);
                CHECK(inner.valid);
            }
            return two_supports(p);
        };
        CHECK(plan_static_load(*bridge,recurse_blocked,ten,fifteen).status==LoadStatus::stable);
        CHECK(called);
        try {
            (void)plan_static_load(*bridge,[](Vec3)->bool {throw std::runtime_error("callback");},ten,fifteen);
            CHECK(false);
        } catch(const std::runtime_error&) {}
        CHECK(plan_static_load(*bridge,two_supports,ten,fifteen).status==LoadStatus::stable);
    }

    // A single leaf-to-leaf chain cannot hold an entire distant canopy.
    // Each leaf uses its own shortest path to wood, with support from both ends.
    std::unordered_map<Vec3,Voxel,Vec3Hash> canopy;
    canopy[{0,200,0}]=oak_wood;
    for(int x=1;x<=31;++x) canopy[{x,200,0}]=oak_leaves;
    auto leaf_read=[&](Vec3 p) -> Voxel {auto it=canopy.find(p);return it==canopy.end()?Voxel(air):it->second;};
    auto present=[](Vec3){return false;};
    auto boundary=plan_foliage_support(Vec3{13,200,0},leaf_read,present);
    CHECK(boundary.complete && !boundary.supported.empty() && boundary.loose.empty()); // 12 leaf hops
    for (Vec3 p:boundary.supported) CHECK(p.x<=13); // caching never proves distant leaves
    auto one_tree=plan_foliage_support(Vec3{31,200,0},leaf_read,present);
    CHECK(one_tree.complete && one_tree.supported.size()==13 && one_tree.loose.size()==18);
    canopy[{32,200,0}]=oak_wood;
    auto two_trees=plan_foliage_support(Vec3{16,200,0},leaf_read,present);
    CHECK(two_trees.complete && two_trees.supported.size()==26 && two_trees.loose.size()==5);
    // A broken leaf splits the component without damaging the opposite tree.
    canopy.erase({15,200,0});
    auto trimmed=plan_foliage_support(Vec3{14,200,0},leaf_read,present);
    CHECK(trimmed.complete && trimmed.supported.size()==13 && trimmed.loose.size()==1);
    auto oversized=plan_foliage_support(Vec3{14,200,0},leaf_read,present,4);
    CHECK(!oversized.complete && oversized.loose.empty() && oversized.supported.size()==4);
    canopy.erase({0,200,0});
    canopy[{0,200,0}]=sand; // loose material is not an anchor
    auto no_support=plan_foliage_support(Vec3{1,200,0},leaf_read,present);
    CHECK(no_support.complete && no_support.supported.empty() && no_support.loose.size()==14);
    auto removed_seed=plan_foliage_support(Vec3{1,200,0},leaf_read,[](Vec3){return true;});
    CHECK(!removed_seed.complete && removed_seed.loose.empty());
    // Compare every reported leaf with an independent, full multi-source BFS.
    // Exercise the bitmap, its hash fallback, irregular holes, and world edges.
    std::mt19937 rng(0x6f6c6961u);
    constexpr std::array<Vec3,6> directions={{{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}}};
    for(int trial=0;trial<250;++trial) {
        const Vec3 origin{trial%3==0 ? coordinate_limit-4 : (trial%3==1 ? -coordinate_limit+3 : 17),
                          trial%4==0 ? vertical_coordinate_limit-4 : 400,
                          trial%5==0 ? -coordinate_limit+3 : -21};
        std::unordered_map<Vec3,Voxel,Vec3Hash> grid;
        std::vector<Vec3> leaves;
        for(int x=-4;x<=4;++x) for(int y=-4;y<=4;++y) for(int z=-4;z<=4;++z) {
            const Vec3 p{origin.x+x,origin.y+y,origin.z+z};
            if(!valid_voxel_position(p))continue;
            const auto r=rng()%100;
            if(r<68) {grid.emplace(p,oak_leaves);leaves.push_back(p);}
            else if(r<71)grid.emplace(p,oak_wood);
            else if(r<73)grid.emplace(p,make_grain(oak_wood));
        }
        if(leaves.empty())continue;
        const Vec3 seed=leaves[rng()%leaves.size()];
        const int hops=std::array<int,6>{0,1,2,4,12,13}[trial%6];
        auto read_grid=[&](Vec3 p)->Voxel {auto it=grid.find(p);return it==grid.end()?Voxel(air):it->second;};
        auto removed=[&](Vec3 p){return p!=seed && ((Vec3Hash{}(p)^static_cast<std::size_t>(trial))%37==0);};
        auto actual=plan_foliage_support(seed,read_grid,removed,8192,hops);
        CHECK(actual.complete);
        std::unordered_map<Vec3,int,Vec3Hash> distance;
        std::vector<Vec3> queue;
        for(Vec3 p:leaves) {
            if(removed(p))continue;
            for(Vec3 d:directions) {
                Vec3 q{p.x+d.x,p.y+d.y,p.z+d.z};
                if(valid_voxel_position(q) && !removed(q) && read_grid(q)==oak_wood) {
                    distance.emplace(p,0);queue.push_back(p);break;
                }
            }
        }
        for(std::size_t i=0;i<queue.size();++i) {
            Vec3 p=queue[i];const int next=distance.at(p)+1;
            for(Vec3 d:directions) {
                Vec3 q{p.x+d.x,p.y+d.y,p.z+d.z};
                if(valid_voxel_position(q) && !removed(q) && read_grid(q)==oak_leaves && distance.emplace(q,next).second)
                    queue.push_back(q);
            }
        }
        std::unordered_set<Vec3,Vec3Hash> reported;
        for(Vec3 p:actual.supported) {
            CHECK(reported.insert(p).second);
            auto it=distance.find(p);CHECK(it!=distance.end() && it->second<=hops);
        }
        for(Vec3 p:actual.loose) {
            CHECK(reported.insert(p).second);
            auto it=distance.find(p);CHECK(it==distance.end() || it->second>hops);
        }
        CHECK(reported.contains(seed));
        if(!actual.loose.empty()) {
            // Full fallback must classify the entire connected component.
            std::unordered_set<Vec3,Vec3Hash> component{seed};
            std::vector<Vec3> pending{seed};
            for(std::size_t i=0;i<pending.size();++i)for(Vec3 d:directions) {
                Vec3 q{pending[i].x+d.x,pending[i].y+d.y,pending[i].z+d.z};
                if(valid_voxel_position(q) && !removed(q) && read_grid(q)==oak_leaves && component.insert(q).second)pending.push_back(q);
            }
            CHECK(component==reported);
        }
    }
    std::cout<<"Deterministic bounded material load, failure and mass conservation verified\n";
}
