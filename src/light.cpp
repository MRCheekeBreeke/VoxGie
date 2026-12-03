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
    constexpr int max_edge=64;
    if(!opaque || !direct_level || width<=0 || height<=0 || depth<=0 ||
       width>max_edge || height>max_edge || depth>max_edge || !valid_voxel_position(origin))return std::nullopt;
    Vec3 last{origin.x+width-1,origin.y+height-1,origin.z+depth-1};
    if(!valid_voxel_position(last))return std::nullopt;
    SkyField field{origin,width,height,depth,std::vector<std::uint8_t>(std::size_t(width)*height*depth)};
    auto index_of=[&](int x,int y,int z){return std::size_t(x)+std::size_t(width)*(std::size_t(z)+std::size_t(depth)*std::size_t(y));};
    std::vector<std::uint8_t> blocked(field.levels.size());
    std::deque<std::size_t> queue;
    for(int y=0;y<height;++y)for(int z=0;z<depth;++z)for(int x=0;x<width;++x) {
        Vec3 p{origin.x+x,origin.y+y,origin.z+z};auto i=index_of(x,y,z);
        blocked[i]=opaque(p);
        if(!blocked[i]) {field.levels[i]=std::min<std::uint8_t>(15,direct_level(p));if(field.levels[i])queue.push_back(i);}
    }
    while(!queue.empty()) {
        auto i=queue.front();queue.pop_front();auto value=field.levels[i];if(value<=1)continue;
        auto x=int(i%width),z=int((i/width)%depth),y=int(i/(width*depth));
        constexpr std::array<std::array<int,3>,6> dirs={{{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}}};
        for(auto d:dirs) {
            int nx=x+d[0],ny=y+d[1],nz=z+d[2];
            if(nx<0 || nx>=width || ny<0 || ny>=height || nz<0 || nz>=depth)continue;
            auto j=index_of(nx,ny,nz);auto next=std::uint8_t(value-1);
            if(!blocked[j] && field.levels[j]<next) {field.levels[j]=next;queue.push_back(j);}
        }
    }
    return field;
}

std::optional<SkyField> propagate_sky(Vec3 origin,int width,int height,int depth,
    const std::function<bool(Vec3)>& opaque,const std::function<bool(Vec3)>& sky_exposed) {
    if(!sky_exposed)return std::nullopt;
    return propagate_sky_levels(origin,width,height,depth,opaque,[&](Vec3 p){return std::uint8_t(sky_exposed(p)?15:0);});
}

}
