#include "voxgie/rigid_body.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <limits>
#include <unordered_set>

namespace voxgie {
namespace {
constexpr std::array<Vec3,6> directions={Vec3{0,-1,0},Vec3{1,0,0},Vec3{-1,0,0},Vec3{0,0,1},Vec3{0,0,-1},Vec3{0,1,0}};
bool less(Vec3 a,Vec3 b) {if(a.y!=b.y)return a.y<b.y;if(a.z!=b.z)return a.z<b.z;return a.x<b.x;}
bool fits(Vec3 origin,Vec3 p) {
    return valid_voxel_position(origin) &&
        p.x>=-coordinate_limit-origin.x && p.x<coordinate_limit-origin.x &&
        p.z>=-coordinate_limit-origin.z && p.z<coordinate_limit-origin.z &&
        p.y>=-vertical_coordinate_limit-origin.y && p.y<vertical_coordinate_limit-origin.y;
}
Vec3 add(Vec3 a,Vec3 b) {return {a.x+b.x,a.y+b.y,a.z+b.z};}
std::vector<VoxelBody::Cells> components(const VoxelBody::Cells& cells) {
    std::vector<Vec3> order;order.reserve(cells.size());for(const auto& [p,v]:cells){(void)v;order.push_back(p);}std::sort(order.begin(),order.end(),less);
    std::unordered_set<Vec3,Vec3Hash> seen;std::vector<VoxelBody::Cells> result;
    for(auto seed:order) {
        if(!seen.insert(seed).second)continue;
        result.emplace_back();std::deque<Vec3> pending{seed};
        while(!pending.empty()) {
            auto p=pending.front();pending.pop_front();result.back().emplace(p,cells.at(p));
            for(auto d:directions) {auto q=add(p,d);if(cells.contains(q) && seen.insert(q).second)pending.push_back(q);}
        }
    }
    return result;
}
}
StructureComponent find_structure(Vec3 seed,const StructureQuery& query,std::size_t max_cells) {
    if(!valid_voxel_position(seed))return {StructureStatus::unknown,{}};
    auto start=query(seed);
    if(start==StructureCell::anchor)return {StructureStatus::supported,{}};
    if(start==StructureCell::empty)return {StructureStatus::detached,{}};
    if(start==StructureCell::unknown)return {StructureStatus::unknown,{}};
    if(max_cells==0)return {StructureStatus::limit,{}};
    std::unordered_set<Vec3,Vec3Hash> seen{seed};std::deque<Vec3> pending{seed};bool unknown=false;
    while(!pending.empty()) {
        Vec3 p=pending.front();pending.pop_front();
        for(auto d:directions) {
            Vec3 q=add(p,d);
            if(!valid_voxel_position(q)){unknown=true;continue;}
            if(seen.contains(q))continue;
            auto value=query(q);
            if(value==StructureCell::anchor)return {StructureStatus::supported,{}};
            if(value==StructureCell::unknown){unknown=true;continue;}
            if(value!=StructureCell::rigid)continue;
            if(seen.size()>=max_cells)return {StructureStatus::limit,{}};
            seen.insert(q);
            if(d.y<0)pending.push_front(q);
            else pending.push_back(q);
        }
    }
    if(unknown)return {StructureStatus::unknown,{}};
    std::vector<Vec3> cells(seen.begin(),seen.end());std::sort(cells.begin(),cells.end(),less);
    return {StructureStatus::detached,std::move(cells)};
}
std::optional<VoxelBody> VoxelBody::create(Vec3 origin,const std::vector<BodyCell>& cells) {
    if(cells.empty() || cells.size()>max_voxels || !valid_voxel_position(origin))return std::nullopt;
    VoxelBody body;body.origin_=origin;body.cells_.reserve(cells.size());
    for(const auto& c:cells) if(!fits(origin,c.position) || !is_solid_material(c.material) || !body.cells_.emplace(c.position,c.material).second)return std::nullopt;
    if(components(body.cells_).size()!=1)return std::nullopt;
    return body;
}
std::optional<VoxelBody> VoxelBody::restore(Vec3 origin,const std::vector<BodyCell>& cells,double offset_y,double velocity_y) {
    if(!std::isfinite(offset_y) || offset_y<0 || offset_y>=1 || !std::isfinite(velocity_y) || velocity_y<-100 || velocity_y>0)return std::nullopt;
    auto body=create(origin,cells);if(!body)return std::nullopt;
    if(offset_y>0)for(const auto& cell:cells)if(!fits(origin,{cell.position.x,cell.position.y+1,cell.position.z}))return std::nullopt;
    body->offset_y_=offset_y;body->velocity_y_=velocity_y;return body;
}
std::optional<std::vector<VoxelBody>> VoxelBody::edited(const std::vector<BodyCell>& edits) const {
    if(edits.size()>max_voxels)return std::nullopt;
    auto copy=cells_;std::unordered_set<Vec3,Vec3Hash> changed;
    for(const auto& edit:edits) {
        if(!fits(origin_,edit.position) || (edit.material!=air && offset_y_>0 && !fits(origin_,{edit.position.x,edit.position.y+1,edit.position.z})) || (edit.material!=air && !is_solid_material(edit.material)) || !changed.insert(edit.position).second)return std::nullopt;
        if(edit.material==air)copy.erase(edit.position);else copy[edit.position]=edit.material;
    }
    if(copy.size()>max_voxels)return std::nullopt;
    auto parts=components(copy);std::vector<VoxelBody> result;result.reserve(parts.size());
    for(auto& part:parts) {VoxelBody body;body.origin_=origin_;body.offset_y_=offset_y_;body.velocity_y_=velocity_y_;body.cells_=std::move(part);result.push_back(std::move(body));}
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
    Cells rotated;rotated.reserve(cells_.size());
    for(const auto& [p,v]:cells_) {
        auto h=axis==0?p.x:p.z;
        auto next_h=sign>0?edge+(p.y-pivot_y):edge-(p.y-pivot_y+1);
        auto next_y=sign>0?pivot_y-(h-edge+1):pivot_y+(h-edge);
        Vec3 q=axis==0?Vec3{next_h,next_y,p.z}:Vec3{p.x,next_y,next_h};
        if(!fits(origin_,q) || !rotated.emplace(q,v).second)return false;
    }
    if(output) {
        RotationSweep sweep;sweep.axis=axis;sweep.sign=sign;
        sweep.pivot=axis==0?Vec3{edge,pivot_y,0}:Vec3{0,pivot_y,edge};
        sweep.cells=std::move(checked);*output=std::move(sweep);
    }
    cells_=std::move(rotated);return true;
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
