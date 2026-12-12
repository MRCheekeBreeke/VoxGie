#include "voxgie/rigid_body.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <deque>
#include <limits>
#include <unordered_set>

namespace voxgie {
std::optional<VoxelBond> make_body_bond(Vec3 a,Vec3 b) noexcept {
    // Guard additions for callers supplying arbitrary untrusted coordinates.
    if(a.y==b.y && a.z==b.z) {
        if(a.x!=std::numeric_limits<std::int64_t>::max() && a.x+1==b.x)return VoxelBond{a,0};
        if(b.x!=std::numeric_limits<std::int64_t>::max() && b.x+1==a.x)return VoxelBond{b,0};
    }
    if(a.x==b.x && a.z==b.z) {
        if(a.y!=std::numeric_limits<std::int64_t>::max() && a.y+1==b.y)return VoxelBond{a,1};
        if(b.y!=std::numeric_limits<std::int64_t>::max() && b.y+1==a.y)return VoxelBond{b,1};
    }
    if(a.x==b.x && a.y==b.y) {
        if(a.z!=std::numeric_limits<std::int64_t>::max() && a.z+1==b.z)return VoxelBond{a,2};
        if(b.z!=std::numeric_limits<std::int64_t>::max() && b.z+1==a.z)return VoxelBond{b,2};
    }
    return std::nullopt;
}
Vec3 body_bond_other(VoxelBond b) noexcept {
    Vec3 p=b.first;
    if(b.axis==0 && p.x!=std::numeric_limits<std::int64_t>::max())++p.x;
    else if(b.axis==1 && p.y!=std::numeric_limits<std::int64_t>::max())++p.y;
    else if(b.axis==2 && p.z!=std::numeric_limits<std::int64_t>::max())++p.z;
    return p;
}
namespace {
std::atomic<std::uint64_t> g_next_body_geom_stamp{1};
std::uint64_t alloc_geom_stamp() noexcept {
    return g_next_body_geom_stamp.fetch_add(1, std::memory_order_relaxed);
}
constexpr std::array<Vec3,6> directions={Vec3{0,-1,0},Vec3{1,0,0},Vec3{-1,0,0},Vec3{0,0,1},Vec3{0,0,-1},Vec3{0,1,0}};
bool less(Vec3 a,Vec3 b) {if(a.y!=b.y)return a.y<b.y;if(a.z!=b.z)return a.z<b.z;return a.x<b.x;}
bool fits(Vec3 origin,Vec3 p) {
    return valid_voxel_position(origin) &&
        p.x>=-coordinate_limit-origin.x && p.x<coordinate_limit-origin.x &&
        p.z>=-coordinate_limit-origin.z && p.z<coordinate_limit-origin.z &&
        p.y>=-vertical_coordinate_limit-origin.y && p.y<vertical_coordinate_limit-origin.y;
}
Vec3 add(Vec3 a,Vec3 b) {return {a.x+b.x,a.y+b.y,a.z+b.z};}

// Generation-stamped flat open-addressing hash table in TLS: zero per-call heap allocations!
struct FlatVec3StampTable {
    struct Slot {
        Vec3 key{};
        std::uint32_t stamp = 0u;
        std::uint32_t payload = 0u;
    };
    std::vector<Slot> slots;
    std::size_t mask = 0u;
    std::uint32_t cur_stamp = 1u;

    void prepare(std::size_t max_entries) {
        std::size_t need = 64u;
        const std::size_t target = std::max<std::size_t>(64u, max_entries * 2u + 16u);
        while (need < target) need <<= 1u;
        if (slots.size() < need) {
            slots.assign(need, Slot{});
            mask = need - 1u;
            cur_stamp = 1u;
        } else {
            mask = slots.size() - 1u;
            ++cur_stamp;
            if (cur_stamp == 0u) {
                for (auto& s : slots) s.stamp = 0u;
                cur_stamp = 1u;
            }
        }
    }

    static std::size_t hash_pos(Vec3 p) noexcept {
        std::uint64_t h =
            static_cast<std::uint64_t>(p.x) * 0x9E3779B97F4A7C15ull ^
            static_cast<std::uint64_t>(p.y) * 0xBF58476D1CE4E5B9ull ^
            static_cast<std::uint64_t>(p.z) * 0x94D049BB133111EBull;
        h ^= (h >> 30);
        h *= 0xBF58476D1CE4E5B9ull;
        return static_cast<std::size_t>(h ^ (h >> 27));
    }

    bool insert(Vec3 p, std::uint32_t payload = 0u) noexcept {
        std::size_t idx = hash_pos(p) & mask;
        for (;;) {
            auto& s = slots[idx];
            if (s.stamp != cur_stamp) {
                s.key = p;
                s.stamp = cur_stamp;
                s.payload = payload;
                return true;
            }
            if (s.key == p) return false;
            idx = (idx + 1u) & mask;
        }
    }

    Slot* find(Vec3 p) noexcept {
        std::size_t idx = hash_pos(p) & mask;
        for (;;) {
            auto& s = slots[idx];
            if (s.stamp != cur_stamp) return nullptr;
            if (s.key == p) return &s;
            idx = (idx + 1u) & mask;
        }
    }

    bool contains(Vec3 p) const noexcept {
        std::size_t idx = hash_pos(p) & mask;
        for (;;) {
            const auto& s = slots[idx];
            if (s.stamp != cur_stamp) return false;
            if (s.key == p) return true;
            idx = (idx + 1u) & mask;
        }
    }
};

std::vector<VoxelBody::Cells> components(const VoxelBody::Cells& cells,const VoxelBody::BondSet* broken=nullptr) {
    if(cells.empty()) return {};
    std::vector<Vec3> order;
    order.reserve(cells.size());
    for(const auto& [p,v]:cells){(void)v;order.push_back(p);}
    std::sort(order.begin(),order.end(),less);

    thread_local FlatVec3StampTable tbl;
    thread_local std::vector<Vec3> q;
    tbl.prepare(cells.size());
    for(const auto& [p,v]:cells) tbl.insert(p, static_cast<std::uint32_t>(v));

    std::vector<VoxelBody::Cells> result;
    for(auto seed:order) {
        auto* seed_slot = tbl.find(seed);
        if(!seed_slot || (seed_slot->payload & 0x10000u)!=0u) continue;
        seed_slot->payload |= 0x10000u;
        result.emplace_back();
        q.clear();
        q.push_back(seed);
        for(std::size_t qi=0; qi<q.size(); ++qi) {
            const Vec3 p = q[qi];
            const auto* ps = tbl.find(p);
            result.back().emplace(p, static_cast<Voxel>(ps->payload & 0xFFFFu));
            for(auto d:directions) {
                const Vec3 nb = add(p,d);
                if(broken && !broken->empty() && broken->contains(*make_body_bond(p,nb)))continue;
                if(auto* ns = tbl.find(nb); ns && (ns->payload & 0x10000u)==0u) {
                    ns->payload |= 0x10000u;
                    q.push_back(nb);
                }
            }
        }
    }
    return result;
}
}
StructureComponent find_structure(Vec3 seed,const StructureQuery& query,std::size_t max_cells,const StructureBondQuery& bonded) {
    if(!valid_voxel_position(seed))return {StructureStatus::unknown,{}};
    auto start=query(seed);
    if(start==StructureCell::anchor)return {StructureStatus::supported,{}};
    if(start==StructureCell::empty)return {StructureStatus::detached,{}};
    if(start==StructureCell::unknown)return {StructureStatus::unknown,{}};
    if(max_cells==0)return {StructureStatus::limit,{}};

    // Reuse scratch on the common non-recursive path. User-provided query
    // and bond callbacks may recurse; nested searches need independent state.
    thread_local FlatVec3StampTable shared_seen;
    thread_local std::vector<Vec3> shared_ring,shared_collected;
    thread_local bool scratch_in_use=false;
    const bool owner=!scratch_in_use;
    struct ScratchGuard {bool& in_use;bool owner;~ScratchGuard(){if(owner)in_use=false;}} guard{scratch_in_use,owner};
    if(owner)scratch_in_use=true;
    FlatVec3StampTable local_seen;
    std::vector<Vec3> local_ring,local_collected;
    auto& seen=owner?shared_seen:local_seen;
    auto& ring=owner?shared_ring:local_ring;
    auto& collected=owner?shared_collected:local_collected;
    const std::size_t cap_bound = std::min<std::size_t>(max_cells, VoxelBody::max_voxels);
    seen.prepare(cap_bound + 8u);
    seen.insert(seed);

    std::size_t ring_cap = 64u;
    while(ring_cap < cap_bound + 16u) ring_cap <<= 1u;
    if(ring.size() < ring_cap) ring.resize(ring_cap);
    const std::size_t ring_mask = ring.size() - 1u;
    std::size_t head = 0u, tail = 0u;
    ring[tail] = seed;
    tail = (tail + 1u) & ring_mask;

    collected.clear();
    if(collected.capacity() < std::min<std::size_t>(cap_bound, 512u)) collected.reserve(std::min<std::size_t>(cap_bound, 512u));
    collected.push_back(seed);

    bool unknown=false;
    while(head != tail) {
        const Vec3 p = ring[head];
        head = (head + 1u) & ring_mask;
        for(auto d:directions) {
            Vec3 q=add(p,d);
            if(!valid_voxel_position(q)){unknown=true;continue;}
            if(bonded && !bonded(p,q))continue;
            if(seen.contains(q))continue;
            auto value=query(q);
            if(value==StructureCell::anchor)return {StructureStatus::supported,{}};
            if(value==StructureCell::unknown){unknown=true;continue;}
            if(value!=StructureCell::rigid)continue;
            if(collected.size()>=cap_bound)return {StructureStatus::limit,{}};
            seen.insert(q);
            collected.push_back(q);
            if(d.y<0) {
                head = (head - 1u) & ring_mask;
                ring[head] = q;
            } else {
                ring[tail] = q;
                tail = (tail + 1u) & ring_mask;
            }
        }
    }
    if(unknown)return {StructureStatus::unknown,{}};
    std::vector<Vec3> cells(collected.begin(),collected.end());
    std::sort(cells.begin(),cells.end(),less);
    return {StructureStatus::detached,std::move(cells)};
}
std::optional<VoxelBody> VoxelBody::create(Vec3 origin,const std::vector<BodyCell>& cells) {
    if(cells.empty() || cells.size()>max_voxels || !valid_voxel_position(origin))return std::nullopt;
    thread_local FlatVec3StampTable tbl;
    thread_local std::vector<Vec3> q;
    tbl.prepare(cells.size());
    for(const auto& c:cells) {
        if(!fits(origin,c.position) || !is_solid_material(c.material) || !tbl.insert(c.position,0u)) {
            return std::nullopt;
        }
    }
    if(cells.size()>1) {
        q.clear();
        if(q.capacity()<cells.size()) q.reserve(cells.size());
        auto* s0 = tbl.find(cells[0].position);
        s0->payload = 1u;
        q.push_back(cells[0].position);
        for(std::size_t qi=0; qi<q.size(); ++qi) {
            const Vec3 cur = q[qi];
            for(auto d:directions) {
                if(auto* ns = tbl.find(add(cur,d)); ns && ns->payload==0u) {
                    ns->payload = 1u;
                    q.push_back(ns->key);
                }
            }
        }
        if(q.size()!=cells.size()) return std::nullopt;
    }
    VoxelBody body;
    body.origin_=origin;
    body.geometry_stamp_=alloc_geom_stamp();
    body.cells_.reserve(cells.size());
    for(const auto& c:cells) body.cells_.emplace(c.position,c.material);
    return body;
}
std::optional<VoxelBody> VoxelBody::restore(Vec3 origin,const std::vector<BodyCell>& cells,double offset_y,double velocity_y) {
    if(!std::isfinite(offset_y) || offset_y<0 || offset_y>=1 || !std::isfinite(velocity_y) || velocity_y<-100 || velocity_y>0)return std::nullopt;
    auto body=create(origin,cells);if(!body)return std::nullopt;
    if(offset_y>0)for(const auto& cell:cells)if(!fits(origin,{cell.position.x,cell.position.y+1,cell.position.z}))return std::nullopt;
    body->offset_y_=offset_y;body->velocity_y_=velocity_y;return body;
}
std::optional<VoxelBody> VoxelBody::with_broken_bonds(const std::vector<VoxelBond>& bonds) const {
    if(bonds.size()>cells_.size()*3)return std::nullopt;
    VoxelBody result=*this;
    for(const auto bond:bonds) {
        if(bond.axis>2)return std::nullopt;
        const Vec3 other=body_bond_other(bond);
        const auto canonical=make_body_bond(bond.first,other);
        if(!canonical || *canonical!=bond || !cells_.contains(bond.first) || !cells_.contains(other))return std::nullopt;
        if(!result.broken_bonds_.insert(bond).second)return std::nullopt;
    }
    if(!result.broken_bonds_.empty() && components(result.cells_,&result.broken_bonds_).size()!=1)return std::nullopt;
    return result;
}
std::optional<std::vector<VoxelBody>> VoxelBody::edited(const std::vector<BodyCell>& edits) const {
    if(edits.size()>max_voxels)return std::nullopt;
    auto copy=cells_;
    thread_local FlatVec3StampTable changed_tbl;
    changed_tbl.prepare(edits.size()+8u);
    for(const auto& edit:edits) {
        if(!fits(origin_,edit.position) || (edit.material!=air && offset_y_>0 && !fits(origin_,{edit.position.x,edit.position.y+1,edit.position.z})) || (edit.material!=air && !is_solid_material(edit.material)) || !changed_tbl.insert(edit.position))return std::nullopt;
        if(edit.material==air)copy.erase(edit.position);else copy[edit.position]=edit.material;
    }
    if(copy.size()>max_voxels)return std::nullopt;
    if(copy.empty()) return std::vector<VoxelBody>{};
    if(!broken_bonds_.empty()) {
        BondSet remaining;
        for(const auto bond:broken_bonds_) {
            const Vec3 other=body_bond_other(bond);
            // An actual replacement invalidates damage touching that cell.
            auto changed=[&](Vec3 p) {
                auto before=cells_.find(p);auto after=copy.find(p);
                return before==cells_.end() || after==copy.end() || before->second!=after->second;
            };
            if(!changed(bond.first) && !changed(other))remaining.insert(bond);
        }
        auto parts=components(copy,&remaining);
        std::vector<VoxelBody> result;result.reserve(parts.size());
        std::unordered_map<Vec3,std::size_t,Vec3Hash> membership;membership.reserve(copy.size());
        for(std::size_t i=0;i<parts.size();++i) {
            VoxelBody body;body.origin_=origin_;body.offset_y_=offset_y_;body.velocity_y_=velocity_y_;
            body.geometry_stamp_=alloc_geom_stamp();body.cells_=std::move(parts[i]);
            for(const auto& [p,v]:body.cells_){(void)v;membership.emplace(p,i);}
            result.push_back(std::move(body));
        }
        for(auto bond:remaining) {
            auto a=membership.find(bond.first),b=membership.find(body_bond_other(bond));
            if(a!=membership.end() && b!=membership.end() && a->second==b->second)result[a->second].broken_bonds_.insert(bond);
        }
        return result;
    }
    // Fast path when remaining body stays a single connected component (e.g. shedding outer leaves!)
    {
        thread_local FlatVec3StampTable conn_tbl;
        thread_local std::vector<Vec3> q;
        conn_tbl.prepare(copy.size());
        for(const auto& [p,v]:copy){(void)v;conn_tbl.insert(p,0u);}
        q.clear();
        if(q.capacity()<copy.size()) q.reserve(copy.size());
        const Vec3 first_p = copy.begin()->first;
        conn_tbl.find(first_p)->payload = 1u;
        q.push_back(first_p);
        for(std::size_t qi=0; qi<q.size(); ++qi) {
            const Vec3 cur = q[qi];
            for(auto d:directions) {
                if(auto* ns = conn_tbl.find(add(cur,d)); ns && ns->payload==0u) {
                    ns->payload = 1u;
                    q.push_back(ns->key);
                }
            }
        }
        if(q.size()==copy.size()) {
            std::vector<VoxelBody> result;
            result.reserve(1);
            VoxelBody body;
            body.origin_=origin_;
            body.offset_y_=offset_y_;
            body.velocity_y_=velocity_y_;
            body.geometry_stamp_=alloc_geom_stamp();
            body.cells_=std::move(copy);
            result.push_back(std::move(body));
            return result;
        }
    }
    auto parts=components(copy);std::vector<VoxelBody> result;result.reserve(parts.size());
    for(auto& part:parts) {VoxelBody body;body.origin_=origin_;body.offset_y_=offset_y_;body.velocity_y_=velocity_y_;body.geometry_stamp_=alloc_geom_stamp();body.cells_=std::move(part);result.push_back(std::move(body));}
    return result;
}
std::optional<RotationPivot> VoxelBody::tipping_pivot(const Blocked& blocked,const std::function<std::uint64_t(Voxel)>& mass) const {
    if(offset_y_!=0 || velocity_y_!=0 || cells_.empty() || cells_.size()>max_rotating_voxels)return std::nullopt;
    long double sum_x=0,sum_z=0,total=0;
    std::vector<Vec3> supports;supports.reserve(cells_.size());
    for(const auto& [p,v]:cells_) {
        auto weight=mass(v);if(!weight)return std::nullopt;
        total+=weight;sum_x+=static_cast<long double>(weight)*(static_cast<long double>(p.x)+.5L);
        sum_z+=static_cast<long double>(weight)*(static_cast<long double>(p.z)+.5L);
        Vec3 local_below{p.x,p.y-1,p.z};if(cells_.contains(local_below))continue;
        auto below=add(origin_,local_below);
        if(!valid_voxel_position(below) || blocked(below))supports.push_back(p);
    }
    if(supports.empty())return std::nullopt;
    std::int64_t min_x=supports[0].x,max_x=min_x,min_z=supports[0].z,max_z=min_z;
    for(auto p:supports){min_x=std::min(min_x,p.x);max_x=std::max(max_x,p.x);min_z=std::min(min_z,p.z);max_z=std::max(max_z,p.z);}
    auto cx=sum_x/total,cz=sum_z/total;
    long double best=0;int axis=0,sign=0;
    auto candidate=[&](long double excess,int next_axis,int next_sign){if(excess>best+1e-9L){best=excess;axis=next_axis;sign=next_sign;}};
    candidate(cx-(static_cast<long double>(max_x)+1),0,1);candidate(static_cast<long double>(min_x)-cx,0,-1);
    candidate(cz-(static_cast<long double>(max_z)+1),2,1);candidate(static_cast<long double>(min_z)-cz,2,-1);
    if(!sign)return std::nullopt;
    const std::int64_t edge=axis==0?(sign>0?max_x+1:min_x):(sign>0?max_z+1:min_z);
    std::int64_t pivot_y=std::numeric_limits<std::int64_t>::min();
    for(auto p:supports) {
        auto h=axis==0?p.x:p.z;
        if(h==(sign>0?edge-1:edge))pivot_y=std::max(pivot_y,p.y);
    }
    if(pivot_y==std::numeric_limits<std::int64_t>::min())return std::nullopt;
    return RotationPivot{axis,sign,axis==0?Vec3{edge,pivot_y,0}:Vec3{0,pivot_y,edge}};
}
RotationCheck VoxelBody::sweep_rotation(const RotationPivot& pivot,double from,double to,
    const Blocked& blocked,std::size_t max_checks,std::vector<Vec3>* output) const {
    constexpr double pi=3.14159265358979323846;
    if((pivot.axis!=0 && pivot.axis!=2) || (pivot.sign!=1 && pivot.sign!=-1) ||
       !std::isfinite(from) || !std::isfinite(to) || from < -pi/2 || from > pi/2 ||
       to < -pi/2 || to > pi/2 || offset_y_!=0 || cells_.empty() || cells_.size()>max_rotating_voxels || !max_checks)
        return RotationCheck::invalid;
    const int axis=pivot.axis;const auto edge=axis==0?pivot.pivot.x:pivot.pivot.z;const auto pivot_y=pivot.pivot.y;
    // Connected geometry is bounded, but arbitrary input pivots are not.
    // Limit relative coordinates before subtraction and floating conversion.
    auto first=cells_.begin()->first;auto first_h=axis==0?first.x:first.z;
    constexpr std::int64_t max_distance=static_cast<std::int64_t>(VoxelBody::max_voxels)+1;
    if(edge<first_h-max_distance || edge>first_h+max_distance ||
       pivot_y<first.y-max_distance || pivot_y>first.y+max_distance)return RotationCheck::invalid;
    // Sweep a rotating unit square in horizontal/Y planes. Exact extrema of
    // each of its four corners over each angular interval bound the sweep;
    // checking the enclosing grid cells is conservative (may reject a clear
    // rotation) but cannot pass through a solid voxel between sampled angles.
    const int steps=std::max(1,static_cast<int>(std::ceil(std::abs(to-from)/(pi/48))));
    std::size_t checks=0;std::unordered_set<Vec3,Vec3Hash> reserved;
    for(int step=0;step<steps;++step) {
        double t0=from+(to-from)*double(step)/steps,t1=from+(to-from)*double(step+1)/steps;
        double lo=std::min(t0,t1),hi=std::max(t0,t1);
        auto sine=[&](double t)->long double {return t==0?0:t==pi/2?1:t==-pi/2?-1:std::sin(static_cast<long double>(t));};
        auto cosine=[&](double t)->long double {return t==0?1:t==pi/2 || t==-pi/2?0:std::cos(static_cast<long double>(t));};
        const auto c0=cosine(lo),s0=sine(lo),c1=cosine(hi),s1=sine(hi);
        for(const auto& [p,v]:cells_) {
            (void)v;auto h=axis==0?p.x:p.z;
            long double xmin=std::numeric_limits<long double>::infinity(),xmax=-xmin,ymin=xmin,ymax=-xmin;
            auto add_point=[&](long double a,long double b,long double c,long double sn) {
                long double x=a*c-b*sn,y=a*sn+b*c;
                xmin=std::min(xmin,x);xmax=std::max(xmax,x);ymin=std::min(ymin,y);ymax=std::max(ymax,y);
            };
            for(int dh=0;dh<=1;++dh)for(int dy=0;dy<=1;++dy) {
                double a=double(h-edge+dh),b=double(p.y-pivot_y+dy);
                // Endpoints are shared by every voxel; static occupancy is
                // especially common on clients and needs no critical points.
                add_point(a,b,c0,s0);
                if(lo!=hi) {
                    add_point(a,b,c1,s1);
                    for(double base:{std::atan2(-b,a),std::atan2(a,b)})for(int k=-2;k<=2;++k) {
                        double t=base+k*pi;if(t>lo && t<hi)add_point(a,b,cosine(t),sine(t));
                    }
                }
            }
            auto h0=static_cast<std::int64_t>(std::floor(xmin)),h1=static_cast<std::int64_t>(std::ceil(xmax))-1;
            auto y0=static_cast<std::int64_t>(std::floor(ymin)),y1=static_cast<std::int64_t>(std::ceil(ymax))-1;
            for(auto hh=h0;hh<=h1;++hh)for(auto yy=y0;yy<=y1;++yy) {
                if(++checks>max_checks)return RotationCheck::limit;
                Vec3 q=axis==0?Vec3{origin_.x+edge+hh,origin_.y+pivot_y+yy,origin_.z+p.z}
                              :Vec3{origin_.x+p.x,origin_.y+pivot_y+yy,origin_.z+edge+hh};
                if(!valid_voxel_position(q) || blocked(q))return RotationCheck::blocked;
                if(output)reserved.insert(q);
            }
        }
    }
    if(output) {
        std::vector<Vec3> result(reserved.begin(),reserved.end());
        std::sort(result.begin(),result.end(),less);*output=std::move(result);
    }
    return RotationCheck::clear;
}
bool VoxelBody::topple(const Blocked& blocked,const std::function<std::uint64_t(Voxel)>& mass,std::size_t max_checks,RotationSweep* output) {
    auto pivot=tipping_pivot(blocked,mass);if(!pivot)return false;
    constexpr double pi=3.14159265358979323846;
    std::vector<Vec3> checked;
    if(sweep_rotation(*pivot,0,-pivot->sign*pi/2,blocked,max_checks,output?&checked:nullptr)!=RotationCheck::clear)return false;
    auto axis=pivot->axis,sign=pivot->sign;
    auto edge=axis==0?pivot->pivot.x:pivot->pivot.z;auto pivot_y=pivot->pivot.y;
    auto rotate=[&](Vec3 p) {
        auto h=axis==0?p.x:p.z;
        auto next_h=sign>0?edge+(p.y-pivot_y):edge-(p.y-pivot_y+1);
        auto next_y=sign>0?pivot_y-(h-edge+1):pivot_y+(h-edge);
        return axis==0?Vec3{next_h,next_y,p.z}:Vec3{p.x,next_y,next_h};
    };
    Cells rotated;rotated.reserve(cells_.size());
    for(const auto& [p,v]:cells_) {
        const Vec3 q=rotate(p);
        if(!fits(origin_,q) || !rotated.emplace(q,v).second)return false;
    }
    BondSet rotated_bonds;
    for(const auto bond:broken_bonds_) {
        auto rotated_face=make_body_bond(rotate(bond.first),rotate(body_bond_other(bond)));
        if(!rotated_face || !rotated_bonds.insert(*rotated_face).second)return false;
    }
    if(output) {
        RotationSweep sweep;sweep.axis=axis;sweep.sign=sign;
        sweep.pivot=axis==0?Vec3{edge,pivot_y,0}:Vec3{0,pivot_y,edge};
        sweep.cells=std::move(checked);*output=std::move(sweep);
    }
    cells_=std::move(rotated);broken_bonds_=std::move(rotated_bonds);geometry_stamp_=alloc_geom_stamp();return true;
}
bool VoxelBody::fall(double dt,const Blocked& blocked,double* impact_speed) {
    if(impact_speed)*impact_speed=0;
    if(!std::isfinite(dt) || dt<=0)return false;
    // Fixed caller timestep; avoids unbounded work for a stalled frame.
    dt=std::min(dt,0.05);
    const double initial=velocity_y_;velocity_y_=std::max(-fall_terminal_speed,velocity_y_-fall_gravity*dt);
    double remaining=-(initial+velocity_y_)*0.5*dt;const double proposed=remaining;
    auto contact=[&] {
        // Evaluate at actual distance travelled, not at the end of the step.
        // In particular a stationary supported body has zero impact speed.
        if(impact_speed) {
            const double travel=std::max(0.0,proposed-remaining);
            *impact_speed=std::min(fall_terminal_speed,std::sqrt(initial*initial+2*fall_gravity*travel));
        }
        velocity_y_=0;return true;
    };
    while(remaining>0) {
        if(offset_y_==0) {
            if(origin_.y<=-vertical_coordinate_limit)return contact();
            for(const auto& [p,v]:cells_) {
                (void)v;auto world=add(origin_,p);--world.y;
                if(!valid_voxel_position(world) || blocked(world))return contact();
            }
            --origin_.y;offset_y_=1.0;
        }
        double step=std::min(offset_y_,remaining);offset_y_-=step;remaining-=step;
        if(offset_y_<1e-12)offset_y_=0;
    }
    return false;
}
}
