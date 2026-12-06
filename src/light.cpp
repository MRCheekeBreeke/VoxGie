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
    constexpr int max_edge=64;
    if(!opaque || !direct_level || width<=0 || height<=0 || depth<=0 ||
       width>max_edge || height>max_edge || depth>max_edge || !valid_voxel_position(origin))return std::nullopt;
    Vec3 last{origin.x+width-1,origin.y+height-1,origin.z+depth-1};
    if(!valid_voxel_position(last))return std::nullopt;
    const std::size_t total=std::size_t(width)*std::size_t(height)*std::size_t(depth);
    SkyField field{origin,width,height,depth,std::vector<std::uint8_t>(total)};
    const std::size_t stride_z=std::size_t(width);
    const std::size_t stride_y=std::size_t(width)*std::size_t(depth);
    std::vector<std::uint8_t> blocked(total);
    // Pack 6-bit (x, y, z) + flat index into a flat contiguous vector queue (zero deque chunk allocations, zero divisions!).
    struct QueueItem { std::uint32_t idx; std::uint8_t x, y, z; };
    std::vector<QueueItem> queue;
    queue.reserve(total);
    for(int y=0;y<height;++y) {
        const std::size_t base_y=std::size_t(y)*stride_y;
        for(int z=0;z<depth;++z) {
            const std::size_t base_yz=base_y+std::size_t(z)*stride_z;
            for(int x=0;x<width;++x) {
                const std::size_t i=base_yz+std::size_t(x);
                Vec3 p{origin.x+x,origin.y+y,origin.z+z};
                const bool blk=opaque(p);
                blocked[i]=blk;
                if(!blk) {
                    const auto lv=std::min<std::uint8_t>(15,direct_level(p));
                    field.levels[i]=lv;
                    if(lv>1)queue.push_back({static_cast<std::uint32_t>(i),static_cast<std::uint8_t>(x),static_cast<std::uint8_t>(y),static_cast<std::uint8_t>(z)});
                }
            }
        }
    }
    std::size_t head=0;
    while(head<queue.size()) {
        const auto item=queue[head++];
        const auto value=field.levels[item.idx];
        if(value<=1)continue;
        const auto next=static_cast<std::uint8_t>(value-1);
        auto push_nb=[&](std::size_t j,int nx,int ny,int nz) {
            if(!blocked[j] && field.levels[j]<next) {
                field.levels[j]=next;
                if(next>1)queue.push_back({static_cast<std::uint32_t>(j),static_cast<std::uint8_t>(nx),static_cast<std::uint8_t>(ny),static_cast<std::uint8_t>(nz)});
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
    const std::function<bool(Vec3)>& opaque,const std::function<bool(Vec3)>& sky_exposed) {
    if(!sky_exposed)return std::nullopt;
    return propagate_sky_levels(origin,width,height,depth,opaque,[&](Vec3 p){return std::uint8_t(sky_exposed(p)?15:0);});
}

}
