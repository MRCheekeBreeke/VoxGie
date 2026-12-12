#pragma once
#include "voxgie/world.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <utility>

namespace voxgie {
// Check the disturbed leaf locally first. Only when it lacks a nearby support
// do we examine its whole connected canopy and propagate distances from all
// solid supports. A partial scan is never used to remove leaves.
struct FoliageSupportPlan {
    bool complete = false;
    std::vector<Vec3> supported;
    std::vector<Vec3> loose;
};

template<class Read, class Removed>
FoliageSupportPlan plan_foliage_support(Vec3 seed, Read&& read, Removed&& removed,
                                       std::size_t max_cells = 8192, int max_hops = 12) {
    FoliageSupportPlan result;
    if (!valid_voxel_position(seed) || removed(seed) || max_cells == 0 || max_hops < 0) return result;
    auto is_leaf=[](Voxel raw) { return !is_grain(raw) && is_foliage(material_of(raw)); };
    if (!is_leaf(read(seed))) return result;
    constexpr std::array<Vec3,6> adjacent = {{{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}}};
    auto is_support=[](Voxel v) {
        return !is_grain(v) && is_solid_material(v) && !is_foliage(material_of(v)) &&
               v!=sand && v!=red_sand && v!=gravel;
    };
    // In the common case, a leaf is close to a branch. Stop at the first
    // support and cache only leaves with a proven short path to it.
    struct Step { Vec3 p; int distance; std::size_t parent; };
    std::vector<Step> local{{seed,0,0}};
    // A default-radius search is spatially bounded, so a compact bitmap is
    // cheaper than allocating a hash node for every visited leaf. Neighbours
    // can be one cell beyond the search radius when checking for supports.
    constexpr int bitmap_radius=13, side=2*bitmap_radius+1;
    constexpr std::size_t bit_count=side*side*side;
    std::array<std::uint64_t,(bit_count+63)/64> visited_bits{};
    std::unordered_set<Vec3,Vec3Hash> local_indices;
    const bool use_bitmap=max_hops<=12;
    auto bit_index=[&](Vec3 p) -> std::size_t {
        const auto x=static_cast<std::size_t>(p.x-seed.x+bitmap_radius);
        const auto y=static_cast<std::size_t>(p.y-seed.y+bitmap_radius);
        const auto z=static_cast<std::size_t>(p.z-seed.z+bitmap_radius);
        return (x*side+y)*side+z;
    };
    auto was_visited=[&](Vec3 p) {
        if(!use_bitmap)return local_indices.contains(p);
        const auto i=bit_index(p);
        return (visited_bits[i/64] & (std::uint64_t(1)<<(i%64)))!=0;
    };
    auto mark_visited=[&](Vec3 p) {
        if(!use_bitmap){local_indices.emplace(p);return;}
        const auto i=bit_index(p);
        visited_bits[i/64]|=std::uint64_t(1)<<(i%64);
    };
    mark_visited(seed);
    for (std::size_t at=0; at<local.size(); ++at) {
        const auto step=local[at];
        for (auto d:adjacent) {
            Vec3 q{step.p.x+d.x,step.p.y+d.y,step.p.z+d.z};
            if (!valid_voxel_position(q) || removed(q) || was_visited(q)) continue;
            Voxel v=read(q);
            if (is_support(v)) {
                // The search tree proves a path to this branch without a
                // second spatial/hash traversal. Cache only paths <= max_hops.
                std::vector<int> distance(local.size(),-1);
                std::size_t node=at;int hops=0;
                for(;;) {
                    distance[node]=hops++;
                    if(node==0)break;
                    node=local[node].parent;
                }
                for(std::size_t i=0;i<local.size();++i) {
                    if(distance[i]<0) distance[i]=distance[local[i].parent]+1;
                    if(distance[i]<=max_hops)result.supported.push_back(local[i].p);
                }
                result.complete=true;
                return result;
            }
            if (is_leaf(v) && step.distance<max_hops) {
                if (local.size() >= max_cells) {
                    // An incomplete local search cannot justify destruction.
                    for (const auto& item:local) result.supported.push_back(item.p);
                    return result;
                }
                mark_visited(q);
                local.push_back({q,step.distance+1,at});
            }
        }
    }
    std::vector<Vec3> cells{seed};
    std::unordered_map<Vec3,std::size_t,Vec3Hash> indices;
    indices.reserve(std::min(max_cells, std::size_t(1024)));
    indices.emplace(seed,0);
    std::vector<std::size_t> roots;
    for (std::size_t at=0; at<cells.size(); ++at) {
        const auto p=cells[at];
        bool anchored=false;
        for (auto d:adjacent) {
            Vec3 q{p.x+d.x,p.y+d.y,p.z+d.z};
            if (!valid_voxel_position(q) || removed(q)) continue;
            if (indices.contains(q)) continue;
            Voxel v=read(q);
            if (is_leaf(v)) {
                if (cells.size() >= max_cells) {
                    result.supported=std::move(cells); // scan limit: cache only, never detach
                    return result;
                }
                indices.emplace(q,cells.size());
                cells.push_back(q);
            } else if (is_support(v)) {
                anchored=true;
            }
        }
        if (anchored) roots.push_back(at);
    }
    // Breadth-first traversal gives the shortest leaf path to any support,
    // rather than declaring all visited leaves supported by the first one.
    std::vector<int> distance(cells.size(),-1);
    for (auto i:roots) distance[i]=0;
    for (std::size_t at=0; at<roots.size(); ++at) {
        const auto i=roots[at];
        if (distance[i] >= max_hops) continue;
        const auto p=cells[i];
        for (auto d:adjacent) {
            auto it=indices.find({p.x+d.x,p.y+d.y,p.z+d.z});
            if (it!=indices.end() && distance[it->second]<0) {
                distance[it->second]=distance[i]+1;
                roots.push_back(it->second);
            }
        }
    }
    result.supported.reserve(cells.size());
    for (std::size_t i=0; i<cells.size(); ++i)
        (distance[i]>=0 ? result.supported : result.loose).push_back(cells[i]);
    result.complete=true;
    return result;
}
}
