#include "voxgie/light.hpp"
#include <algorithm>
#include <array>
#include <deque>
namespace voxgie {
LightCells propagate_rgb(const std::vector<LightSource>& sources,const std::function<bool(Vec3)>& opaque) {
    LightCells result;std::deque<Vec3> pending;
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
    while(!pending.empty()) {
        auto p=pending.front();pending.pop_front();auto value=result.at(p);
        RgbLight next{decay(value.r),decay(value.g),decay(value.b)};
        if(!next.r && !next.g && !next.b)continue;
        for(auto d:directions) {
            Vec3 q{p.x+d.x,p.y+d.y,p.z+d.z};
            if(valid_voxel_position(q) && !opaque(q))blend(q,next);
        }
    }
    return result;
}
}
