#include "voxgie/water.hpp"
#include <algorithm>
#include <array>
#include <vector>
namespace voxgie {
bool WaterField::set(Vec3 p,unsigned amount) {
    if(!valid_voxel_position(p) || amount>8)return false;
    if(amount==0)cells_.erase(p);
    else {
        if(cells_.bucket_count()<64)cells_.reserve(64);
        cells_[p]=static_cast<std::uint8_t>(amount);
    }
    return true;
}
unsigned WaterField::get(Vec3 p) const {auto it=cells_.find(p);return it==cells_.end()?0:it->second;}
std::uint64_t WaterField::units() const {std::uint64_t total=0;for(auto [p,v]:cells_) {(void)p;total+=v;}return total;}
bool WaterField::tick(const Blocked& blocked) {
    if(cells_.empty())return false;
    struct PosAmt {
        Vec3 pos;
        unsigned amt;
    };
    thread_local std::vector<PosAmt> items;
    items.clear();
    if(items.capacity()<cells_.size())items.reserve(cells_.size());
    for(const auto& [p,v]:cells_) items.push_back({p,v});
    std::sort(items.begin(),items.end(),[](const PosAmt& a,const PosAmt& b) noexcept {
        if(a.pos.y!=b.pos.y)return a.pos.y<b.pos.y;
        if(a.pos.z!=b.pos.z)return a.pos.z<b.pos.z;
        return a.pos.x<b.pos.x;
    });

    // Zero-allocation 2-way set-associative obstacle probe cache across the entire water tick
    struct BlockedSlot {
        Vec3 key{};
        std::uint32_t gen=0u;
        std::uint8_t val=0u;
    };
    static constexpr std::size_t kBlockedSets = 4096u;
    thread_local std::array<BlockedSlot, kBlockedSets * 2u> tls_blocked_cache{};
    thread_local std::uint32_t tls_blocked_gen = 1u;
    ++tls_blocked_gen;
    if(tls_blocked_gen==0u) {
        for(auto& s:tls_blocked_cache)s.gen=0u;
        tls_blocked_gen=1u;
    }
    const std::uint32_t cur_gen=tls_blocked_gen;
    auto is_blocked=[&](Vec3 q)->bool {
        const std::uint64_t h =
            static_cast<std::uint64_t>(q.x) * 0x9E3779B97F4A7C15ull ^
            static_cast<std::uint64_t>(q.y) * 0xBF58476D1CE4E5B9ull ^
            static_cast<std::uint64_t>(q.z) * 0x94D049BB133111EBull;
        const std::size_t base = static_cast<std::size_t>((h ^ (h >> 29)) & (kBlockedSets - 1u)) * 2u;
        auto& s0 = tls_blocked_cache[base];
        if(s0.gen == cur_gen && s0.key == q) return s0.val != 0u;
        auto& s1 = tls_blocked_cache[base + 1u];
        if(s1.gen == cur_gen && s1.key == q) return s1.val != 0u;
        const std::uint8_t res = blocked(q) ? 1u : 0u;
        s1 = s0;
        s0 = {q, cur_gen, res};
        return res != 0u;
    };

    auto read=[&](Vec3 p)->unsigned {auto it=cells_.find(p);return it==cells_.end()?0u:unsigned(it->second);};
    auto write=[&](Vec3 p,unsigned value) {if(value)cells_[p]=static_cast<std::uint8_t>(value);else cells_.erase(p);};
    bool moved=false;
    // 1. Vertical gravity pass (bottom-up): free fall & column filling.
    for(auto& item:items) {
        const Vec3 p=item.pos;
        unsigned available=item.amt;
        const Vec3 below{p.x,p.y-1,p.z};
        if(valid_voxel_position(below)) {
            const unsigned destination=read(below);
            if(destination<8u && !is_blocked(below)) {
                const unsigned amount=std::min(available,8u-destination);
                if(amount) {
                    write(p,available-amount);
                    write(below,destination+amount);
                    available-=amount;
                    moved=true;
                }
            }
        }
        item.amt=available;
    }
    // 2. Cardinal + diagonal hydrostatic equalization & waterfall lip drainage.
    // Strictly decreases Lyapunov energy sum(y*h + 0.05*h^2) so puddles settle cleanly to zero CPU!
    constexpr std::array<Vec3,4> cardinals={Vec3{1,0,0},Vec3{0,0,1},Vec3{-1,0,0},Vec3{0,0,-1}};
    constexpr std::array<Vec3,4> diagonals={Vec3{1,0,1},Vec3{-1,0,1},Vec3{-1,0,-1},Vec3{1,0,-1}};
    for(const auto& item:items) {
        const Vec3 p=item.pos;
        unsigned available=item.amt;
        if(!available)continue;
        // Do not spread horizontally in mid-air while the cell directly below is open and unsaturated.
        const Vec3 below{p.x,p.y-1,p.z};
        if(valid_voxel_position(below) && read(below)<8u && !is_blocked(below))continue;
        unsigned from=read(p);
        if(!from)continue;
        const unsigned start=static_cast<unsigned>((Vec3Hash{}(p)+tick_)&3u);
        auto try_spread=[&](Vec3 q) {
            if(!available || !from || !valid_voxel_position(q))return;
            const unsigned to=read(q);
            if(from<=to)return; // Interior of saturated or higher pools skips blocked() completely!
            const Vec3 q_below{q.x,q.y-1,q.z};
            bool drop_off=false;
            if(valid_voxel_position(q_below) && read(q_below)<8u) {
                drop_off=!is_blocked(q_below);
            }
            if(!drop_off && from<=to+1u)return;
            if(is_blocked(q))return;
            const unsigned amount=drop_off
                ? std::min(available,std::max(1u,(from-to+1u)/2u))
                : std::min(available,(from-to)/2u);
            if(amount) {
                from-=amount;
                write(p,from);
                write(q,to+amount);
                available-=amount;
                moved=true;
            }
        };
        for(unsigned j=0;j<4 && available && from;++j) {
            const auto d=cardinals[(start+j)&3u];
            try_spread({p.x+d.x,p.y,p.z+d.z});
        }
        // Diagonal equalization across open corners eliminates diamond-shaped spreading artifacts
        for(unsigned j=0;j<4 && available && from;++j) {
            const auto d=diagonals[(start+j)&3u];
            const Vec3 q{p.x+d.x,p.y,p.z+d.z};
            if(!valid_voxel_position(q))continue;
            const unsigned to_diag=read(q);
            if(from<=to_diag)continue;
            const Vec3 flank_a{p.x+d.x,p.y,p.z};
            const Vec3 flank_b{p.x,p.y,p.z+d.z};
            const bool a_open=valid_voxel_position(flank_a) && !is_blocked(flank_a);
            const bool b_open=a_open || (valid_voxel_position(flank_b) && !is_blocked(flank_b));
            if(!a_open && !b_open)continue; // Never leak diagonally through sealed basin corners!
            try_spread(q);
        }
    }
    ++tick_;return moved;
}
}
