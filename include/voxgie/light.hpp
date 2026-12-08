#pragma once
#include "voxgie/world.hpp"
#include <algorithm>
#include <cstdint>
#include <functional>
#include <optional>
#include <unordered_map>
#include <vector>
namespace voxgie {
// RGB block-light solver used by the client renderers.
// Channels use 0..15 and independently lose one unit per face step.
struct RgbLight { std::uint8_t r{},g{},b{}; bool operator==(const RgbLight&) const = default; };
struct LightSource { Vec3 position; RgbLight intensity; };
using LightCells=std::unordered_map<Vec3,RgbLight,Vec3Hash>;
// Rebuilds from scratch so source removal and newly opaque blocks cannot leave
// stale light. The callback treats unloaded cells as opaque. It should be a
// stable world snapshot for the whole computation. Sources are limited to a
// radius of 14 voxels by attenuation; callers must select a bounded region.
LightCells propagate_rgb(const std::vector<LightSource>& sources,const std::function<bool(Vec3)>& opaque);
// Bounded skylight field: directly sky-exposed air has level 15, indirect
// light loses one level per face step. Callers must supply trustworthy sky
// visibility for the complete column and a 14-cell halo around their target;
// this solver does not infer visibility from missing/unloaded chunks.
struct SkyField {
    Vec3 origin{};
    int width{},height{},depth{};
    std::vector<std::uint8_t> levels;
    std::uint8_t at(Vec3 position) const noexcept;
};

template<class OpaqueFn, class DirectFn>
std::optional<SkyField> propagate_sky_levels_fast(Vec3 origin,int width,int height,int depth,
                                                  OpaqueFn&& opaque,DirectFn&& direct_level) {
    constexpr int max_edge=64;
    if(width<=0 || height<=0 || depth<=0 ||
       width>max_edge || height>max_edge || depth>max_edge || !valid_voxel_position(origin))return std::nullopt;
    Vec3 last{origin.x+width-1,origin.y+height-1,origin.z+depth-1};
    if(!valid_voxel_position(last))return std::nullopt;
    const std::size_t total=std::size_t(width)*std::size_t(height)*std::size_t(depth);
    SkyField field{origin,width,height,depth,std::vector<std::uint8_t>(total,0)};
    const std::size_t stride_z=std::size_t(width);
    const std::size_t stride_y=std::size_t(width)*std::size_t(depth);

    struct QueueItem { std::uint32_t idx; std::uint8_t x, y, z; };
    struct Scratch {
        std::vector<std::uint8_t> blocked;
        std::vector<QueueItem> queue;
    };
    thread_local Scratch tls;
    if(tls.blocked.size()<total) tls.blocked.resize(total);
    auto* __restrict blk_ptr=tls.blocked.data();
    auto* __restrict lvl_ptr=field.levels.data();
    tls.queue.clear();
    if(tls.queue.capacity()<total) tls.queue.reserve(total);

    for(int y=0;y<height;++y) {
        const std::size_t base_y=std::size_t(y)*stride_y;
        const std::int64_t wy=origin.y+y;
        for(int z=0;z<depth;++z) {
            const std::size_t base_yz=base_y+std::size_t(z)*stride_z;
            const std::int64_t wz=origin.z+z;
            for(int x=0;x<width;++x) {
                const std::size_t i=base_yz+std::size_t(x);
                const Vec3 p{origin.x+x,wy,wz};
                const bool blk=opaque(p);
                blk_ptr[i]=blk;
                if(!blk) {
                    lvl_ptr[i]=std::min<std::uint8_t>(15,direct_level(p));
                }
            }
        }
    }
    // Only enqueue boundary sky cells that can actually raise at least one non-opaque neighbor:
    // eliminates ~50,000 redundant open-sky level-15 queue pushes & pops per surface chunk!
    for(int y=0;y<height;++y) {
        const std::size_t base_y=std::size_t(y)*stride_y;
        for(int z=0;z<depth;++z) {
            const std::size_t base_yz=base_y+std::size_t(z)*stride_z;
            for(int x=0;x<width;++x) {
                const std::size_t i=base_yz+std::size_t(x);
                const std::uint8_t lv=lvl_ptr[i];
                if(lv<=1)continue;
                const std::uint8_t next=static_cast<std::uint8_t>(lv-1);
                const bool can_spread =
                    (x+1<width  && !blk_ptr[i+1]        && lvl_ptr[i+1]<next) ||
                    (x>0        && !blk_ptr[i-1]        && lvl_ptr[i-1]<next) ||
                    (y+1<height && !blk_ptr[i+stride_y] && lvl_ptr[i+stride_y]<next) ||
                    (y>0        && !blk_ptr[i-stride_y] && lvl_ptr[i-stride_y]<next) ||
                    (z+1<depth  && !blk_ptr[i+stride_z] && lvl_ptr[i+stride_z]<next) ||
                    (z>0        && !blk_ptr[i-stride_z] && lvl_ptr[i-stride_z]<next);
                if(can_spread) {
                    tls.queue.push_back({static_cast<std::uint32_t>(i),static_cast<std::uint8_t>(x),static_cast<std::uint8_t>(y),static_cast<std::uint8_t>(z)});
                }
            }
        }
    }
    std::size_t head=0;
    while(head<tls.queue.size()) {
        const auto item=tls.queue[head++];
        const auto value=lvl_ptr[item.idx];
        if(value<=1)continue;
        const auto next=static_cast<std::uint8_t>(value-1);
        auto push_nb=[&](std::size_t j,int nx,int ny,int nz) {
            if(!blk_ptr[j] && lvl_ptr[j]<next) {
                lvl_ptr[j]=next;
                if(next>1)tls.queue.push_back({static_cast<std::uint32_t>(j),static_cast<std::uint8_t>(nx),static_cast<std::uint8_t>(ny),static_cast<std::uint8_t>(nz)});
            }
        };
        if(item.x+1<width) push_nb(item.idx+1,item.x+1,item.y,item.z);
        if(item.x>0)       push_nb(item.idx-1,item.x-1,item.y,item.z);
        if(item.y+1<height)push_nb(item.idx+stride_y,item.x,item.y+1,item.z);
        if(item.y>0)       push_nb(item.idx-stride_y,item.x,item.y-1,item.z);
        if(item.z+1<depth) push_nb(item.idx+stride_z,item.x,item.y,item.z+1);
        if(item.z>0)       push_nb(item.idx-stride_z,item.x,item.y,item.z-1);
    }
    return field;
}

std::optional<SkyField> propagate_sky(Vec3 origin,int width,int height,int depth,
    const std::function<bool(Vec3)>& opaque,const std::function<bool(Vec3)>& sky_exposed);
// Variant with a 0..15 direct-light seed, for stylized shaft attenuation.
std::optional<SkyField> propagate_sky_levels(Vec3 origin,int width,int height,int depth,
    const std::function<bool(Vec3)>& opaque,const std::function<std::uint8_t(Vec3)>& direct_level);
}
