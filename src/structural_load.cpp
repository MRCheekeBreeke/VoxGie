#include "voxgie/structural_load.hpp"
#include <algorithm>
#include <array>
#include <deque>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace voxgie {
namespace {
constexpr std::array<Vec3,6> dirs={Vec3{1,0,0},Vec3{-1,0,0},Vec3{0,1,0},Vec3{0,-1,0},Vec3{0,0,1},Vec3{0,0,-1}};
bool less(Vec3 a,Vec3 b) {if(a.y!=b.y)return a.y<b.y;if(a.z!=b.z)return a.z<b.z;return a.x<b.x;}
}
BondStrength default_bond_strength(Voxel v) noexcept {
    // Weight-equivalent prototype thresholds. Not a measurement or calibrated
    // physical model; shear is deliberately weaker than vertical bonds.
    switch(v) {
    case grass: case dirt: case podzol: return {3000000,1500000};
    case clay: case silt: return {3500000,1750000};
    case peat: case moss: return {1800000,900000};
    case stone: case slate: case granite: case basalt: return {50000000,25000000};
    case limestone: case sandstone: case terracotta: return {35000000,17500000};
    case ice: return {8000000,4000000};
    case sand: case gravel: return {1000000,500000};
    case snow: return {300000,150000};
    case oak_bark: case oak_wood: case birch_bark: case birch_wood: case maple_bark: case maple_wood:
    case spruce_bark: case spruce_wood: case pine_bark: case pine_wood: return {10000000,5000000};
    case oak_leaves: case spruce_leaves: case pine_leaves: case birch_leaves: case maple_leaves: return {1000000,500000};
    case red_lamp: case green_lamp: case blue_lamp: return {100000,50000};
    default:return {};
    }
}
std::uint32_t impact_load_multiplier(double speed) noexcept {
    if(!std::isfinite(speed) || speed<0 || speed>VoxelBody::fall_terminal_speed)return 0;
    // One voxel of stopping distance: kinetic energy / (mass * g * distance),
    // added to ordinary gravity. Materials and exact stopping distance remain
    // approximate, and the multiplier is bounded by terminal speed.
    return 1000+static_cast<std::uint32_t>(std::floor(speed*speed*1000/(2*VoxelBody::fall_gravity)));
}
LoadPlan plan_static_load(const VoxelBody& body,const VoxelBody::Blocked& blocked,
    const std::function<std::uint64_t(Voxel)>& mass,const MaterialStrength& strength,std::size_t max_voxels) {
    const auto n=body.cells().size();
    if(!blocked || !mass || !strength || body.offset_y()!=0 || body.velocity_y()!=0 || n==0)return {};
    if(n>max_voxels)return {LoadStatus::limit,{}};
    std::vector<BodyCell> cells;cells.reserve(n);
    for(auto [p,v]:body.cells())cells.push_back({p,v});
    std::sort(cells.begin(),cells.end(),[](const BodyCell& a,const BodyCell& b){return less(a.position,b.position);});
    std::unordered_map<Vec3,std::size_t,Vec3Hash> index;index.reserve(n);
    std::vector<std::uint64_t> loads(n);std::vector<BondStrength> strengths(n);
    for(std::size_t i=0;i<n;++i) {
        index.emplace(cells[i].position,i);loads[i]=mass(cells[i].material);strengths[i]=strength(cells[i].material);
        if(!loads[i] || !strengths[i].vertical_grams || !strengths[i].horizontal_grams)return {};
    }
    // Build adjacency once so work is linear in cells and face bonds.
    constexpr auto none=std::numeric_limits<std::size_t>::max();
    std::vector<std::array<std::size_t,6>> neighbors(n);std::vector<int> distance(n,-1);
    std::vector<std::size_t> order;order.reserve(n);auto origin=body.origin();
    for(std::size_t i=0;i<n;++i) {
        neighbors[i].fill(none);auto p=cells[i].position;
        for(std::size_t d=0;d<dirs.size();++d) {
            auto v=dirs[d];auto it=index.find({p.x+v.x,p.y+v.y,p.z+v.z});
            if(it!=index.end())neighbors[i][d]=it->second;
        }
        if(neighbors[i][3]==none) {
            Vec3 below{origin.x+p.x,origin.y+p.y-1,origin.z+p.z};
            if(!valid_voxel_position(below) || blocked(below)){distance[i]=0;order.push_back(i);}
        }
    }
    if(order.empty())return {LoadStatus::unsupported,{}};
    for(std::size_t at=0;at<order.size();++at) {
        auto i=order[at];for(auto j:neighbors[i])if(j!=none && distance[j]<0) {
            distance[j]=distance[i]+1;order.push_back(j);
        }
    }
    if(order.size()!=n)return {}; // body geometry should always be connected
    std::vector<unsigned char> broken(n,0);bool has_failure=false;
    for(std::size_t at=order.size();at>0;--at) {
        auto i=order[at-1];if(distance[i]==0)continue;
        std::array<std::size_t,6> parents{};std::size_t count=0;
        for(std::size_t d=0;d<6;++d)if(neighbors[i][d]!=none && distance[neighbors[i][d]]==distance[i]-1)parents[count++]=d;
        if(!count)return {};
        // Conservation is exact, including integer rounding remainders.
        auto share=loads[i]/count,remainder=loads[i]%count;
        for(std::size_t k=0;k<count;++k) {
            auto d=parents[k],j=neighbors[i][d];auto load=share+(k<remainder?1:0);
            const auto cap=d==2 || d==3 ? std::min(strengths[i].vertical_grams,strengths[j].vertical_grams)
                                       : std::min(strengths[i].horizontal_grams,strengths[j].horizontal_grams);
            if(load>cap) {broken[i]|=static_cast<unsigned char>(1u<<d);broken[j]|=static_cast<unsigned char>(1u<<(d^1));has_failure=true;}
            if(load>std::numeric_limits<std::uint64_t>::max()-loads[j])return {};
            loads[j]+=load;
        }
    }
    if(!has_failure)return {LoadStatus::stable,{}};
    // A disconnected result is encoded as separate bodies, so no new on-disk
    // bond format is needed. Still-connected damage is not yet persisted.
    std::vector<unsigned char> visited(n,0);std::vector<std::vector<BodyCell>> parts;
    for(std::size_t seed=0;seed<n;++seed)if(!visited[seed]) {
        parts.emplace_back();std::vector<std::size_t> queue{seed};visited[seed]=1;
        for(std::size_t at=0;at<queue.size();++at) {
            auto i=queue[at];parts.back().push_back(cells[i]);
            for(std::size_t d=0;d<6;++d) {
                auto j=neighbors[i][d];if(j==none || visited[j] || (broken[i]&(1u<<d)))continue;
                visited[j]=1;queue.push_back(j);
            }
        }
        std::sort(parts.back().begin(),parts.back().end(),[](const BodyCell& a,const BodyCell& b){return less(a.position,b.position);});
    }
    if(parts.size()<2)return {LoadStatus::connected_failure,{}};
    return {LoadStatus::split,std::move(parts)};
}
}
