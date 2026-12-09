#include "voxgie/fragments.hpp"
#include <algorithm>
#include <unordered_map>
#include <unordered_set>
namespace voxgie {
namespace {
bool less(Vec3 a,Vec3 b) {if(a.y!=b.y)return a.y<b.y;if(a.z!=b.z)return a.z<b.z;return a.x<b.x;}
}
std::uint64_t default_voxel_mass_grams(Voxel material) noexcept {
    switch(material) {
    case grass: case dirt:return 1400;
    case dry_grass:return 1350;
    case loam:return 1500;
    case podzol:return 1200;
    case peat:return 900;
    case moss:return 550;
    case clay:return 1800;
    case silt:return 1650;
    case stone:return 2600;
    case limestone:return 2400;
    case sandstone:return 2250;
    case terracotta:return 2300;
    case tuff:return 1950;
    case obsidian:return 2550;
    case slate:return 2700;
    case granite:return 2750;
    case basalt:return 2900;
    case ice:return 920;
    case sand: case red_sand:return 1600;
    case gravel:return 1700;
    case snow:return 300;
    case oak_bark: case oak_wood: case birch_bark: case birch_wood: case maple_bark: case maple_wood:
    case cherry_bark: case cherry_wood: case jungle_bark: case jungle_wood:return 600;
    case acacia_bark: case acacia_wood:return 680;
    case willow_bark: case willow_wood: case redwood_bark: case redwood_wood:
    case spruce_bark: case spruce_wood: case pine_bark: case pine_wood:return 500;
    case dead_bark: case dead_wood:return 460;
    case oak_leaves: case spruce_leaves: case pine_leaves: case birch_leaves: case maple_leaves:
    case willow_leaves: case acacia_leaves: case redwood_leaves: case cherry_leaves:
    case jungle_leaves: case larch_leaves:
    case bush_leaves: case flowering_bush_leaves: case berry_bush_leaves:return 100;
    case red_lamp: case green_lamp: case blue_lamp:return 1200;
    default:return 0;
    }
}
FragmentDisposition classify_fragment(const VoxelBody& body,const FragmentPolicy& policy,const MaterialMass& mass) {
    std::uint64_t total=0;bool too_heavy=false;
    for(auto [p,v]:body.cells()) {
        (void)p;auto m=mass(v);if(!m)return FragmentDisposition::invalid;
        if(m>policy.max_grain_mass_grams-total)too_heavy=true;
        else total+=m;
    }
    return !too_heavy && body.cells().size()<=policy.max_grain_voxels ? FragmentDisposition::granular : FragmentDisposition::body;
}
FragmentPlan plan_fragments(const std::vector<VoxelBody>& fragments,const FragmentPolicy& policy,
                            const MaterialMass& mass,const std::function<GrainTarget(Vec3)>& target) {
    FragmentPlan result;result.status=FragmentPlanStatus::ready;
    std::size_t voxel_count=0,grain_count=0;
    std::unordered_set<Vec3,Vec3Hash> used;
    std::unordered_map<Vec3,std::vector<std::pair<std::size_t,Voxel>>,Vec3Hash> patches;
    auto failure=[](FragmentPlanStatus s){return FragmentPlan{s,{},{}};};
    for(std::size_t i=0;i<fragments.size();++i) {
        const auto& body=fragments[i];
        if(i && (!(body.origin()==fragments[0].origin()) || body.offset_y()!=fragments[0].offset_y() || body.velocity_y()!=fragments[0].velocity_y()))return failure(FragmentPlanStatus::invalid);
        if(voxel_count>policy.max_examined_voxels || body.cells().size()>policy.max_examined_voxels-voxel_count)return failure(FragmentPlanStatus::limit);
        voxel_count+=body.cells().size();
        auto kind=classify_fragment(body,policy,mass);
        if(kind==FragmentDisposition::invalid)return failure(FragmentPlanStatus::invalid);
        if(kind==FragmentDisposition::body) {
            if(result.body_indices.size()>=policy.max_new_bodies)return failure(FragmentPlanStatus::limit);
            result.body_indices.push_back(i);
        } else {
            if(body.offset_y()!=0 || body.velocity_y()!=0)return failure(FragmentPlanStatus::moving);
            if(grain_count>policy.max_grain_cells || body.cells().size()>policy.max_grain_cells-grain_count)return failure(FragmentPlanStatus::limit);
            grain_count+=body.cells().size();
        }
        for(auto [local,material]:body.cells()) {
            if(!used.insert(local).second)return failure(FragmentPlanStatus::invalid);
            if(kind!=FragmentDisposition::granular)continue;
            auto origin=body.origin();Vec3 p{origin.x+local.x,origin.y+local.y,origin.z+local.z};
            auto state=target(p);
            if(state==GrainTarget::unknown)return failure(FragmentPlanStatus::unknown);
            if(state!=GrainTarget::available)return failure(FragmentPlanStatus::occupied);
            auto a=address_of(p);patches[a.chunk].emplace_back(index(a.x,a.y,a.z),material);
        }
    }
    result.grains.reserve(patches.size());
    for(auto& [chunk,cells]:patches) {std::sort(cells.begin(),cells.end(),[](auto a,auto b){return a.first<b.first;});result.grains.push_back({chunk,std::move(cells)});}
    std::sort(result.grains.begin(),result.grains.end(),[](const auto& a,const auto& b){return less(a.chunk,b.chunk);});
    return result;
}
}

namespace voxgie {
Voxel GranularGrid::get(Vec3 p) const {
    if(!valid_voxel_position(p))return air;
    auto a=address_of(p);auto it=chunks_.find(a.chunk);
    return it==chunks_.end()?Voxel(air):it->second.values[index(a.x,a.y,a.z)];
}
bool GranularGrid::apply(const std::vector<GrainChange>& changes,const std::function<GrainTarget(Vec3)>& target) {
    // Changes are bounded separately so a remove/add batch may move every cell.
    if(changes.size()>max_cells_ && changes.size()-max_cells_>max_cells_)return false;
    std::unordered_set<Vec3,Vec3Hash> touched;std::size_t additions=0,removals=0;
    for(const auto& change:changes) {
        const Voxel max_mat = runtime_max_material();
        if(!valid_chunk_position(change.chunk) || change.index>=chunk_volume || change.value>max_mat || change.expected>max_mat)return false;
        Vec3 p{change.chunk.x*16+std::int64_t(change.index%16),change.chunk.y*16+std::int64_t(change.index/256),change.chunk.z*16+std::int64_t((change.index/16)%16)};
        if(!valid_voxel_position(p) || !touched.insert(p).second)return false;
        auto it=chunks_.find(change.chunk);Voxel old=it==chunks_.end()?Voxel(air):it->second.values[change.index];
        if(old!=change.expected)return false;
        if(old==air && change.value!=air) {
            if(target(p)!=GrainTarget::available)return false;
            ++additions;
        } else if(old!=air && change.value==air) ++removals;
    }
    const auto remaining=cells_-removals;
    if(additions>max_cells_-remaining)return false;
    auto next=chunks_;
    // Remove first so capacity is based on final state, not batch ordering.
    for(const auto& c:changes) if(c.expected!=air && c.value==air) {
        auto it=next.find(c.chunk);it->second.values[c.index]=air;
        if(--it->second.used==0)next.erase(it);
    }
    for(const auto& c:changes) if(c.value!=air) {
        auto it=next.find(c.chunk);
        if(it==next.end()) {
            if(next.size()>=max_chunks_)return false;
            it=next.emplace(c.chunk,Layer{}).first;
        }
        if(c.expected==air)++it->second.used;
        it->second.values[c.index]=c.value;
    }
    chunks_.swap(next);cells_=remaining+additions;return true;
}
}
