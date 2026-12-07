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
BondStrength realistic_bond_strength(Voxel raw) noexcept {
    switch(material_of(raw)) {
    case snow: return {3600, 700};
    case oak_leaves: case spruce_leaves: case pine_leaves: case birch_leaves: case maple_leaves:
        return {22000, 11000};
    case peat: case moss: return {7500, 1800};
    case sand: case gravel: case silt: return {18000, 1500};
    case grass: case dirt: case podzol: return {28000, 3200};
    case clay: return {38000, 5600};
    case red_lamp: case green_lamp: case blue_lamp: return {36000, 9600};
    case ice: return {65000, 14000};
    case birch_bark: case birch_wood: case spruce_bark: case spruce_wood: case pine_bark: case pine_wood:
        return {160000, 65000};
    case oak_bark: case oak_wood: case maple_bark: case maple_wood:
        return {185000, 74000};
    case limestone: case sandstone: case terracotta:
        return {1400000, 320000};
    case stone: case slate: case granite: case basalt:
        return {2400000, 520000};
    default: return {};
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

AnchoredLoadResult plan_anchored_load(
    Vec3 origin,
    const std::vector<BodyCell>& input_cells,
    const std::function<Voxel(Vec3)>& external_anchor_material,
    const std::function<std::uint64_t(Vec3, Voxel)>& cell_load_grams,
    const MaterialStrength& strength,
    std::size_t max_voxels)
{
    AnchoredLoadResult res{};
    const std::size_t n=input_cells.size();
    if(n==0 || n>max_voxels || !external_anchor_material || !cell_load_grams || !strength)return res;

    std::vector<BodyCell> cells=input_cells;
    std::sort(cells.begin(),cells.end(),[](const BodyCell& a,const BodyCell& b){return less(a.position,b.position);});

    std::unordered_map<Vec3,std::size_t,Vec3Hash> idx_map;
    idx_map.reserve(n*2+8);
    std::vector<std::uint64_t> base_mass(n,0);
    std::vector<BondStrength> strengths(n);
    for(std::size_t i=0;i<n;++i) {
        cells[i].material=material_of(cells[i].material);
        idx_map.emplace(cells[i].position,i);
        base_mass[i]=cell_load_grams(cells[i].position,cells[i].material);
        strengths[i]=strength(cells[i].material);
        if(!base_mass[i] || !strengths[i].vertical_grams || !strengths[i].horizontal_grams)return res;
    }

    constexpr auto none=std::numeric_limits<std::size_t>::max();
    std::vector<std::array<std::size_t,6>> neighbors(n);
    std::vector<std::uint64_t> ext_cap(n,0);
    for(std::size_t i=0;i<n;++i) {
        neighbors[i].fill(none);
        const Vec3 p=cells[i].position;
        for(std::size_t d=0;d<6;++d) {
            const Vec3 nb{p.x+dirs[d].x,p.y+dirs[d].y,p.z+dirs[d].z};
            auto it=idx_map.find(nb);
            if(it!=idx_map.end()) {
                neighbors[i][d]=it->second;
            } else {
                const Vec3 wp{origin.x+nb.x,origin.y+nb.y,origin.z+nb.z};
                const Voxel ext=material_of(external_anchor_material(wp));
                if(ext!=air && ext!=water) {
                    const BondStrength es=strength(ext);
                    std::uint64_t face_cap=0;
                    if(d==3) face_cap=std::min(strengths[i].vertical_grams,es.vertical_grams);
                    else if(d==2) face_cap=std::min(strengths[i].vertical_grams,es.vertical_grams)/2u;
                    else face_cap=std::min(strengths[i].horizontal_grams,es.horizontal_grams);
                    ext_cap[i]+=face_cap;
                }
            }
        }
    }

    std::vector<unsigned char> broken(n,0);
    std::vector<unsigned char> anchor_broken(n,0);
    std::vector<unsigned char> fracture_flag(n,0);
    std::vector<int> distance(n,-1);
    std::vector<Vec3> root_pos(n);
    std::vector<std::size_t> order;
    order.reserve(n);
    std::vector<std::uint64_t> loads(n,0);

    for(int cascade=0;cascade<4;++cascade) {
        std::fill(distance.begin(),distance.end(),-1);
        order.clear();
        for(std::size_t i=0;i<n;++i) {
            if(ext_cap[i]>0 && !anchor_broken[i]) {
                distance[i]=0;
                root_pos[i]=cells[i].position;
                order.push_back(i);
            }
        }
        if(order.empty())break;

        for(std::size_t at=0;at<order.size();++at) {
            const std::size_t i=order[at];
            for(std::size_t d=0;d<6;++d) {
                if(broken[i]&(1u<<d))continue;
                const std::size_t j=neighbors[i][d];
                if(j!=none && distance[j]<0) {
                    distance[j]=distance[i]+1;
                    root_pos[j]=root_pos[i];
                    order.push_back(j);
                }
            }
        }

        // Compute effective gravity + cantilever lever-arm moment load
        for(std::size_t i=0;i<n;++i) {
            if(distance[i]<0){loads[i]=0;continue;}
            const std::uint64_t span=static_cast<std::uint64_t>(
                std::abs(cells[i].position.x-root_pos[i].x)+std::abs(cells[i].position.z-root_pos[i].z));
            // Bending moment leverage: horizontal cantilevers amplify shear/root stress by (4 + span) / 4
            loads[i]=base_mass[i]*(4u+std::min<std::uint64_t>(span,60u))/4u;
        }

        bool new_break=false;
        for(std::size_t at=order.size();at>0;--at) {
            const std::size_t i=order[at-1];
            if(distance[i]==0) {
                if(loads[i]>ext_cap[i]) {
                    anchor_broken[i]=1;
                    fracture_flag[i]=1;
                    new_break=true;
                }
                continue;
            }
            std::array<std::size_t,6> parents{};
            std::size_t count=0;
            for(std::size_t d=0;d<6;++d) {
                if(broken[i]&(1u<<d))continue;
                const std::size_t j=neighbors[i][d];
                if(j!=none && distance[j]==distance[i]-1)parents[count++]=d;
            }
            if(!count)continue;
            const std::uint64_t share=loads[i]/count;
            const std::uint64_t rem=loads[i]%count;
            for(std::size_t k=0;k<count;++k) {
                const std::size_t d=parents[k];
                const std::size_t j=neighbors[i][d];
                const std::uint64_t load=share+(k<rem?1u:0u);
                std::uint64_t cap=0;
                if(d==3) cap=std::min(strengths[i].vertical_grams,strengths[j].vertical_grams); // resting on parent below
                else if(d==2) cap=std::min(strengths[i].vertical_grams,strengths[j].vertical_grams)/2u; // hanging from parent above
                else cap=std::min(strengths[i].horizontal_grams,strengths[j].horizontal_grams); // lateral shear/bending
                if(load>cap) {
                    broken[i]|=static_cast<unsigned char>(1u<<d);
                    broken[j]|=static_cast<unsigned char>(1u<<(d^1));
                    fracture_flag[i]=1;
                    fracture_flag[j]=1;
                    new_break=true;
                }
                loads[j]+=load;
            }
        }
        if(!new_break)break;
    }

    // Partition into connected components across surviving bonds
    std::vector<unsigned char> visited(n,0);
    for(std::size_t seed=0;seed<n;++seed) {
        if(visited[seed])continue;
        std::vector<std::size_t> q{seed};
        visited[seed]=1;
        bool comp_anchored=false;
        std::vector<BodyCell> comp;
        for(std::size_t at=0;at<q.size();++at) {
            const std::size_t i=q[at];
            comp.push_back(cells[i]);
            if(ext_cap[i]>0 && !anchor_broken[i])comp_anchored=true;
            for(std::size_t d=0;d<6;++d) {
                if(broken[i]&(1u<<d))continue;
                const std::size_t j=neighbors[i][d];
                if(j!=none && !visited[j]) {
                    visited[j]=1;
                    q.push_back(j);
                }
            }
        }
        std::sort(comp.begin(),comp.end(),[](const BodyCell& a,const BodyCell& b){return less(a.position,b.position);});
        if(comp_anchored)res.anchored_components.push_back(std::move(comp));
        else res.detached_components.push_back(std::move(comp));
    }

    for(std::size_t i=0;i<n;++i) {
        if(fracture_flag[i])res.fracture_cells.push_back(cells[i].position);
    }
    res.fractured=!res.detached_components.empty();
    return res;
}
}
