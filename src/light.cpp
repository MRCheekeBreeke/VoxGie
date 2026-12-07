#include "voxgie/light.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>
namespace voxgie {
LightCells propagate_rgb(const std::vector<LightSource>& sources,const std::function<bool(Vec3)>& opaque) {
    LightCells result;
    if(sources.empty())return result;
    std::vector<Vec3> pending;
    pending.reserve(sources.size()*64);
    std::size_t head=0;
    auto blend=[&](Vec3 p,RgbLight next) {
        auto it=result.find(p);RgbLight old=it==result.end()?RgbLight{}:it->second;
        RgbLight combined{std::max(old.r,next.r),std::max(old.g,next.g),std::max(old.b,next.b)};
        if(combined==old)return;
        result[p]=combined;pending.push_back(p);
    };
    for(auto source:sources) {
        if(!valid_voxel_position(source.position))continue;
        source.intensity.r=std::min<std::uint8_t>(source.intensity.r,15);
        source.intensity.g=std::min<std::uint8_t>(source.intensity.g,15);
        source.intensity.b=std::min<std::uint8_t>(source.intensity.b,15);
        blend(source.position,source.intensity);
    }
    constexpr std::array<Vec3,6> directions={Vec3{1,0,0},Vec3{-1,0,0},Vec3{0,1,0},Vec3{0,-1,0},Vec3{0,0,1},Vec3{0,0,-1}};
    auto decay=[](std::uint8_t v){return static_cast<std::uint8_t>(v? v-1:0);};
    while(head<pending.size()) {
        auto p=pending[head++];auto value=result.at(p);
        RgbLight next{decay(value.r),decay(value.g),decay(value.b)};
        if(!next.r && !next.g && !next.b)continue;
        for(auto d:directions) {
            Vec3 q{p.x+d.x,p.y+d.y,p.z+d.z};
            if(valid_voxel_position(q) && !opaque(q))blend(q,next);
        }
    }
    return result;
}
std::uint8_t SkyField::at(Vec3 p) const noexcept {
    if(width<=0 || height<=0 || depth<=0 || p.x<origin.x || p.y<origin.y || p.z<origin.z)return 0;
    // Unsigned subtraction avoids overflow for arbitrary queried coordinates.
    auto x=std::uint64_t(p.x)-std::uint64_t(origin.x),y=std::uint64_t(p.y)-std::uint64_t(origin.y),z=std::uint64_t(p.z)-std::uint64_t(origin.z);
    if(x>=std::uint64_t(width) || y>=std::uint64_t(height) || z>=std::uint64_t(depth))return 0;
    auto i=x+std::uint64_t(width)*(z+std::uint64_t(depth)*y);
    return i<levels.size()?levels[std::size_t(i)]:0;
}
std::optional<SkyField> propagate_sky_levels(Vec3 origin,int width,int height,int depth,
    const std::function<bool(Vec3)>& opaque,const std::function<std::uint8_t(Vec3)>& direct_level) {
    if(!opaque || !direct_level)return std::nullopt;
    return propagate_sky_levels_fast(origin,width,height,depth,opaque,direct_level);
}

std::optional<SkyField> propagate_sky(Vec3 origin,int width,int height,int depth,
    const std::function<bool(Vec3)>& opaque,const std::function<bool(Vec3)>& sky_exposed) {
    if(!sky_exposed)return std::nullopt;
    return propagate_sky_levels(origin,width,height,depth,opaque,[&](Vec3 p){return std::uint8_t(sky_exposed(p)?15:0);});
}

}
