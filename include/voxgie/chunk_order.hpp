#pragma once
#include "voxgie/world.hpp"
#include <algorithm>
#include <memory>
#include <mutex>
#include <vector>
namespace voxgie {
namespace detail {
struct ChunkOffset { std::int8_t x,y,z; };
// Offset order is translation invariant. Counting-sort squared distances once
// per radius instead of sorting two million absolute positions at every step.
inline std::shared_ptr<const std::vector<ChunkOffset>> ordered_offsets(int radius, bool surface_priority=false) {
    static std::mutex mutex;
    static int cached_radius[2]={-1,-1};
    static std::shared_ptr<const std::vector<ChunkOffset>> cached[2];
    const int slot=surface_priority?1:0;
    std::lock_guard lock(mutex);
    if(cached_radius[slot]==radius && cached[slot]) return cached[slot];
    auto offsets=std::make_shared<std::vector<ChunkOffset>>();
    const int diameter=2*radius+1;
    const auto metric=[surface_priority](int x,int y,int z) noexcept -> std::size_t {
        const int d2_3d=x*x+y*y+z*z;
        if(!surface_priority || d2_3d<=36) return std::size_t(d2_3d);
        const int ay=std::abs(y);
        const int wy=(ay<=3)?(y*y):((y<-3)?(8*y*y-63):(4*y*y-27));
        return std::size_t(x*x+z*z+wy);
    };
    const std::size_t max_distance=std::max(metric(radius,radius,radius),metric(radius,-radius,radius));
    offsets->resize(std::size_t(diameter)*diameter*diameter);
    std::vector<std::size_t> buckets(max_distance+1,0);
    for(int y=-radius;y<=radius;++y) for(int z=-radius;z<=radius;++z) for(int x=-radius;x<=radius;++x)
        ++buckets[metric(x,y,z)];
    std::size_t sum=0;
    for(auto& n:buckets) {auto count=n;n=sum;sum+=count;}
    for(int y=-radius;y<=radius;++y) for(int z=-radius;z<=radius;++z) for(int x=-radius;x<=radius;++x)
        (*offsets)[buckets[metric(x,y,z)]++]={std::int8_t(x),std::int8_t(y),std::int8_t(z)};
    cached_radius[slot]=radius;cached[slot]=offsets;return offsets;
}
}
// Near-first order for a bounded streaming cube, clipped at world limits.
inline std::vector<Vec3> chunk_order(Vec3 centre, int radius, bool surface_priority=false) {
    constexpr std::int64_t half=world_chunks/2;
    radius=std::clamp(radius,0,63);
    auto low=[&](std::int64_t c) {return std::max(-half,c-radius);};
    auto high=[&](std::int64_t c) {return std::min(half-1,c+radius);};
    auto y_low=std::max(-vertical_chunk_limit,centre.y-radius);
    auto y_high=std::min(vertical_chunk_limit-1,centre.y+radius);
    auto x_low=low(centre.x),x_high=high(centre.x),z_low=low(centre.z),z_high=high(centre.z);
    if(x_low>x_high || y_low>y_high || z_low>z_high) return {};
    std::vector<Vec3> out;
    out.reserve(std::size_t(x_high-x_low+1)*std::size_t(y_high-y_low+1)*std::size_t(z_high-z_low+1));
    auto offsets=detail::ordered_offsets(radius,surface_priority);
    bool clipped=x_low!=centre.x-radius || x_high!=centre.x+radius || y_low!=centre.y-radius || y_high!=centre.y+radius || z_low!=centre.z-radius || z_high!=centre.z+radius;
    for(auto p:*offsets) {
        Vec3 c{centre.x+p.x,centre.y+p.y,centre.z+p.z};
        if(!clipped || (c.x>=x_low && c.x<=x_high && c.y>=y_low && c.y<=y_high && c.z>=z_low && c.z<=z_high)) out.push_back(c);
    }
    return out;
}
// Translation-only view of the same stable offset ordering. Interior moves
// retain a 3-byte offset vector instead of allocating/copying 24-byte Vec3s.
// World-edge clipping uses the exact materialized reference ordering.
class ChunkOrderView {
    Vec3 centre_{};
    std::shared_ptr<const std::vector<detail::ChunkOffset>> offsets_;
    std::vector<Vec3> explicit_;
public:
    ChunkOrderView()=default;
    explicit ChunkOrderView(std::vector<Vec3> positions):explicit_(std::move(positions)) {}
    ChunkOrderView(Vec3 centre,int radius,bool surface_priority=false):centre_(centre) {
        radius=std::clamp(radius,0,63);
        constexpr std::int64_t half=world_chunks/2;
        if(centre.x>=-half+radius && centre.x<half-radius &&
           centre.z>=-half+radius && centre.z<half-radius &&
           centre.y>=-vertical_chunk_limit+radius && centre.y<vertical_chunk_limit-radius)
            offsets_=detail::ordered_offsets(radius,surface_priority);
        else explicit_=chunk_order(centre,radius,surface_priority);
    }
    std::size_t size() const {return offsets_?offsets_->size():explicit_.size();}
    bool empty() const {return size()==0;}
    Vec3 operator[](std::size_t i) const {
        if(!offsets_)return explicit_[i];
        auto p=(*offsets_)[i];return {centre_.x+p.x,centre_.y+p.y,centre_.z+p.z};
    }
};
}
