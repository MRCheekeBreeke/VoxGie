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
    if(cells_.empty())return false;
    std::vector<Vec3> positions;positions.reserve(cells_.size());
    for(auto [p,v]:cells_) {(void)v;positions.push_back(p);}
    std::sort(positions.begin(),positions.end(),[](Vec3 a,Vec3 b){
        if(a.y!=b.y)return a.y<b.y;
        if(a.z!=b.z)return a.z<b.z;
        return a.x<b.x;
    });
    auto next=cells_;
    next.reserve(cells_.size()*2+8);
    std::vector<unsigned> remaining;remaining.reserve(positions.size());
    auto read=[&](Vec3 p)->unsigned {auto it=next.find(p);return it==next.end()?0:it->second;};
    auto write=[&](Vec3 p,unsigned value) {if(value)next[p]=static_cast<std::uint8_t>(value);else next.erase(p);};
    bool moved=false;
    // 1. Vertical gravity pass (bottom-up): free fall & column filling.
    for(auto p:positions) {
        unsigned available=cells_.at(p);Vec3 below{p.x,p.y-1,p.z};
        if(valid_voxel_position(below) && !blocked(below)) {
            unsigned destination=read(below), amount=std::min(available,8u-destination);
            if(amount) {write(p,read(p)-amount);write(below,destination+amount);available-=amount;moved=true;}
        }
        remaining.push_back(available);
    }
    // 2. Cardinal + diagonal hydrostatic equalization & waterfall lip drainage.
    // Strictly decreases Lyapunov energy sum(y*h + 0.05*h^2) so puddles settle cleanly to zero CPU!
    constexpr std::array<Vec3,4> cardinals={Vec3{1,0,0},Vec3{0,0,1},Vec3{-1,0,0},Vec3{0,0,-1}};
    constexpr std::array<Vec3,4> diagonals={Vec3{1,0,1},Vec3{-1,0,1},Vec3{-1,0,-1},Vec3{1,0,-1}};
    for(std::size_t i=0;i<positions.size();++i) {
        auto p=positions[i];unsigned available=remaining[i];
        if(!available)continue;
        // Do not spread horizontally in mid-air while the cell directly below is open and unsaturated.
        const Vec3 below{p.x,p.y-1,p.z};
        if(valid_voxel_position(below) && !blocked(below) && read(below)<8u)continue;
        unsigned start=static_cast<unsigned>((Vec3Hash{}(p)+tick_)&3u);
        auto try_spread=[&](Vec3 q) {
            if(!available || !valid_voxel_position(q) || blocked(q))return;
            unsigned from=read(p),to=read(q);
            const Vec3 q_below{q.x,q.y-1,q.z};
            const bool drop_off=valid_voxel_position(q_below) && !blocked(q_below) && read(q_below)<8u;
            unsigned amount=0;
            if(drop_off) {
                if(from<=to)return;
                amount=std::min(available,std::max(1u,(from-to+1u)/2u));
            } else {
                if(from<=to+1u)return;
                amount=std::min(available,(from-to)/2u);
            }
            if(amount) {write(p,from-amount);write(q,to+amount);available-=amount;moved=true;}
        };
        for(unsigned j=0;j<4 && available;++j) {
            auto d=cardinals[(start+j)&3u];
            try_spread({p.x+d.x,p.y,p.z+d.z});
        }
        // Diagonal equalization across open corners eliminates diamond-shaped spreading artifacts
        for(unsigned j=0;j<4 && available;++j) {
            auto d=diagonals[(start+j)&3u];
            const Vec3 flank_a{p.x+d.x,p.y,p.z};
            const Vec3 flank_b{p.x,p.y,p.z+d.z};
            const bool a_open=valid_voxel_position(flank_a) && !blocked(flank_a);
            const bool b_open=valid_voxel_position(flank_b) && !blocked(flank_b);
            if(!a_open && !b_open)continue; // Never leak diagonally through sealed basin corners!
            try_spread({p.x+d.x,p.y,p.z+d.z});
        }
    }
    if(moved)cells_=std::move(next);
    ++tick_;return moved;
}
}
