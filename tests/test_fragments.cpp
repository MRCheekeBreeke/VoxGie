#include "voxgie/fragments.hpp"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <unordered_map>
#define CHECK(x) do {if(!(x)){std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';std::exit(1);}}while(0)
using namespace voxgie;
int main() {
    FragmentPolicy policy;MaterialMass mass=default_voxel_mass_grams;
    auto wood=VoxelBody::create({15,32,-16},{{{0,0,0},oak_wood},{{1,0,0},oak_wood},{{2,0,0},oak_wood},{{3,0,0},oak_wood}});CHECK(wood);
    auto heavy=VoxelBody::create({15,32,-16},{{{5,0,0},stone}});CHECK(heavy);
    std::vector<BodyCell> line;for(int x=7;x<16;++x)line.push_back({{x,0,0},oak_leaves});
    auto big=VoxelBody::create({15,32,-16},line);CHECK(big);
    CHECK(classify_fragment(*wood,policy,mass)==FragmentDisposition::granular);
    CHECK(classify_fragment(*heavy,policy,mass)==FragmentDisposition::body); // small but heavy
    CHECK(classify_fragment(*big,policy,mass)==FragmentDisposition::body); // light but large
    CHECK(classify_fragment(*wood,policy,[](Voxel){return 0;})==FragmentDisposition::invalid);
    CHECK(classify_fragment(*wood,policy,[](Voxel){return std::numeric_limits<std::uint64_t>::max();})==FragmentDisposition::body);
    for(int id=1;id<=max_material;++id)CHECK(default_voxel_mass_grams(static_cast<Voxel>(id))>0);
    CHECK(default_voxel_mass_grams(0)==0 && default_voxel_mass_grams(255)==0);

    std::vector<VoxelBody> parts{*wood,*heavy,*big};
    auto free=[](Vec3){return GrainTarget::available;};
    auto plan=plan_fragments(parts,policy,mass,free);
    CHECK(plan.status==FragmentPlanStatus::ready && plan.body_indices.size()==2 && plan.grains.size()==2);
    CHECK(plan.body_indices[0]==1 && plan.body_indices[1]==2);
    std::unordered_map<Vec3,Voxel,Vec3Hash> deposited;
    for(const auto& patch:plan.grains) {
        CHECK(std::is_sorted(patch.cells.begin(),patch.cells.end()));
        for(auto [i,v]:patch.cells) {
            Vec3 p{patch.chunk.x*16+std::int64_t(i%16),patch.chunk.y*16+std::int64_t(i/256),patch.chunk.z*16+std::int64_t((i/16)%16)};
            CHECK(deposited.emplace(p,v).second);
        }
    }
    CHECK(deposited.size()==4);
    for(int x=15;x<=18;++x)CHECK(deposited.at({x,32,-16})==oak_wood);
    CHECK(plan.grains[0].chunk.x==0 && plan.grains[1].chunk.x==1);
    auto fail=[&](FragmentPlanStatus status,const FragmentPlan& p){CHECK(p.status==status);CHECK(p.grains.empty() && p.body_indices.empty());};
    fail(FragmentPlanStatus::occupied,plan_fragments(parts,policy,mass,[](Vec3 p){return p.x==17?GrainTarget::occupied:GrainTarget::available;}));
    fail(FragmentPlanStatus::unknown,plan_fragments(parts,policy,mass,[](Vec3 p){return p.x==17?GrainTarget::unknown:GrainTarget::available;}));
    auto limited=policy;limited.max_new_bodies=1;fail(FragmentPlanStatus::limit,plan_fragments(parts,limited,mass,free));
    limited=policy;limited.max_grain_cells=3;fail(FragmentPlanStatus::limit,plan_fragments(parts,limited,mass,free));
    limited=policy;limited.max_examined_voxels=13;fail(FragmentPlanStatus::limit,plan_fragments(parts,limited,mass,free));
    fail(FragmentPlanStatus::invalid,plan_fragments({*wood,*wood},policy,mass,free));
    fail(FragmentPlanStatus::invalid,plan_fragments(parts,policy,[](Voxel){return 0;},free));
    auto wrong=VoxelBody::create({14,32,-16},{{{10,0,0},stone}});CHECK(wrong);
    fail(FragmentPlanStatus::invalid,plan_fragments({*wood,*wrong},policy,mass,free));

    // Actual cut: splitting preserves materials, cuts remove only explicitly
    // deleted voxels and classification happens before body IDs are assigned.
    std::vector<BodyCell> parent_cells;for(int x=0;x<16;++x)parent_cells.push_back({{x,0,0},x==5?Voxel(stone):x>=7?Voxel(oak_leaves):Voxel(oak_wood)});
    auto parent=VoxelBody::create({15,32,-16},parent_cells);CHECK(parent);
    auto split=parent->edited({{{4,0,0},air},{{6,0,0},air}});CHECK(split && split->size()==3);
    auto split_plan=plan_fragments(*split,policy,mass,free);CHECK(split_plan.status==FragmentPlanStatus::ready);
    CHECK(split_plan.body_indices.size()==2 && split_plan.grains.size()==2 && parent->cells().size()==16);
    std::size_t remaining=0;for(const auto& body:*split)remaining+=body.cells().size();CHECK(remaining==14);
    // Moving bits are not silently snapped or deprived of their velocity.
    parent->fall(.05,[](Vec3){return false;});auto moving=parent->edited({{{4,0,0},air},{{6,0,0},air}});CHECK(moving);
    fail(FragmentPlanStatus::moving,plan_fragments(*moving,policy,mass,free));
    std::vector<VoxelBody> heavy_only{(*moving)[1],(*moving)[2]};
    CHECK(plan_fragments(heavy_only,policy,mass,free).status==FragmentPlanStatus::ready);
    CHECK(plan_fragments({},policy,mass,free).status==FragmentPlanStatus::ready);
    // The same plan becomes chunk-addressed granular-layer changes. Original
    // material is retained; a failed or stale batch leaves every chunk intact.
    GranularGrid grid(2,4);std::vector<GrainChange> changes;
    for(const auto& patch:plan.grains)for(auto [i,v]:patch.cells)changes.push_back({patch.chunk,i,air,v});
    CHECK(grid.apply(changes,free) && grid.cell_count()==4 && grid.chunk_count()==2);
    for(int x=15;x<=18;++x)CHECK(grid.get({x,32,-16})==oak_wood);
    CHECK(!grid.apply(changes,free));CHECK(grid.cell_count()==4);
    auto addr=address_of({15,32,-16});auto idx=index(addr.x,addr.y,addr.z);
    CHECK(!grid.apply({{addr.chunk,idx,oak_wood,air},{addr.chunk,idx,air,stone}},free));CHECK(grid.cell_count()==4);
    CHECK(!grid.apply({{addr.chunk,idx,oak_wood,air},{{2,2,-1},0,air,stone}},[](Vec3){return GrainTarget::unknown;}));
    CHECK(grid.get({15,32,-16})==oak_wood && grid.cell_count()==4);
    CHECK(grid.apply({{addr.chunk,idx,oak_wood,air}},free));CHECK(grid.cell_count()==3 && grid.chunk_count()==1);
    CHECK(grid.get({15,32,-16})==air && grid.get({16,32,-16})==oak_wood);
    // A full grid can move a grain even if the add appears before removal.
    auto last=address_of({16,32,-16});auto last_index=index(last.x,last.y,last.z);
    auto destination=address_of({32,32,-16});auto dest_index=index(destination.x,destination.y,destination.z);
    GranularGrid single(1,1);CHECK(single.apply({{last.chunk,last_index,air,oak_wood}},free));
    CHECK(single.apply({{destination.chunk,dest_index,air,oak_wood},{last.chunk,last_index,oak_wood,air}},free));
    CHECK(single.get({16,32,-16})==air && single.get({32,32,-16})==oak_wood && single.chunk_count()==1);
    GranularGrid tiny(1,3);CHECK(!tiny.apply(changes,free));CHECK(tiny.cell_count()==0 && tiny.chunk_count()==0);
    CHECK(!tiny.apply({{{0,0,0},chunk_volume,air,stone}},free));
    std::cout<<"Small/light fragments, chunk grouping, budgets, obstruction and conservation verified\n";
}
