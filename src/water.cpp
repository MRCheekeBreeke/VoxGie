#include "voxgie/water.hpp"
#include <algorithm>
#include <array>
#include <vector>
namespace voxgie {
bool WaterField::set(Vec3 p,unsigned amount) {
    if(!valid_voxel_position(p) || amount>8)return false;
    if(amount==0)cells_.erase(p);else cells_[p]=static_cast<std::uint8_t>(amount);
    return true;
}
unsigned WaterField::get(Vec3 p) const {auto it=cells_.find(p);return it==cells_.end()?0:it->second;}
std::uint64_t WaterField::units() const {std::uint64_t total=0;for(auto [p,v]:cells_) {(void)p;total+=v;}return total;}
bool WaterField::tick(const Blocked& blocked) {
    std::vector<Vec3> positions;positions.reserve(cells_.size());
    for(auto [p,v]:cells_) {(void)v;positions.push_back(p);}
    std::sort(positions.begin(),positions.end(),[](Vec3 a,Vec3 b){
        if(a.y!=b.y)return a.y<b.y;
        if(a.z!=b.z)return a.z<b.z;
        return a.x<b.x;
    });
    auto next=cells_;
    std::vector<unsigned> remaining;remaining.reserve(positions.size());
    auto read=[&](Vec3 p)->unsigned {auto it=next.find(p);return it==next.end()?0:it->second;};
    auto write=[&](Vec3 p,unsigned value) {if(value)next[p]=static_cast<std::uint8_t>(value);else next.erase(p);};
    bool moved=false;
    // Gravity is processed from low to high. The amount which can leave a
    // cell this tick is limited by its initial contents, not new inflows.
    for(auto p:positions) {
        unsigned available=cells_.at(p);Vec3 below{p.x,p.y-1,p.z};
        if(valid_voxel_position(below) && !blocked(below)) {
            unsigned destination=read(below), amount=std::min(available,8u-destination);
            if(amount) {write(p,read(p)-amount);write(below,destination+amount);available-=amount;moved=true;}
        }
        remaining.push_back(available);
    }
    constexpr std::array<Vec3,4> directions={Vec3{1,0,0},Vec3{0,0,1},Vec3{-1,0,0},Vec3{0,0,-1}};
    for(std::size_t i=0;i<positions.size();++i) {
        auto p=positions[i];unsigned available=remaining[i];
        if(!available)continue;
        // Do not spread horizontally in mid-air while the cell directly below is open and unsaturated.
        const Vec3 below{p.x,p.y-1,p.z};
        if(valid_voxel_position(below) && !blocked(below) && read(below)<8u)continue;
        // Rotate the order over time and space to avoid one fixed preferred direction.
        unsigned start=static_cast<unsigned>((Vec3Hash{}(p)+tick_)&3u);
        for(unsigned j=0;j<4 && available;++j) {
            auto d=directions[(start+j)&3u];Vec3 q{p.x+d.x,p.y,p.z+d.z};
            if(!valid_voxel_position(q) || blocked(q))continue;
            unsigned from=read(p),to=read(q);
            const Vec3 q_below{q.x,q.y-1,q.z};
            const bool drop_off=valid_voxel_position(q_below) && !blocked(q_below) && read(q_below)<8u;
            unsigned amount=0;
            if(drop_off) {
                if(from<=to)continue;
                amount=std::min(available,std::max(1u,(from-to+1u)/2u));
            } else {
                if(from<=to+1)continue;
                amount=std::min(available,(from-to)/2u);
            }
            if(amount) {write(p,from-amount);write(q,to+amount);available-=amount;moved=true;}
        }
    }
    cells_=std::move(next);++tick_;return moved;
}
}
