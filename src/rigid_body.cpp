#include "voxgie/rigid_body.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <unordered_set>

namespace voxgie {
namespace {
constexpr std::array<Vec3,6> directions={Vec3{1,0,0},Vec3{-1,0,0},Vec3{0,1,0},Vec3{0,-1,0},Vec3{0,0,1},Vec3{0,0,-1}};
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
            seen.insert(q);pending.push_back(q);
        }
    }
    if(unknown)return {StructureStatus::unknown,{}};
    std::vector<Vec3> cells(seen.begin(),seen.end());std::sort(cells.begin(),cells.end(),less);
    return {StructureStatus::detached,std::move(cells)};
}
std::optional<VoxelBody> VoxelBody::create(Vec3 origin,const std::vector<BodyCell>& cells) {
    if(cells.empty() || cells.size()>max_voxels || !valid_voxel_position(origin))return std::nullopt;
    VoxelBody body;body.origin_=origin;body.cells_.reserve(cells.size());
    for(const auto& c:cells) if(!fits(origin,c.position) || c.material==air || c.material>max_material || !body.cells_.emplace(c.position,c.material).second)return std::nullopt;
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
        if(!fits(origin_,edit.position) || (edit.material!=air && offset_y_>0 && !fits(origin_,{edit.position.x,edit.position.y+1,edit.position.z})) || edit.material>max_material || !changed.insert(edit.position).second)return std::nullopt;
        if(edit.material==air)copy.erase(edit.position);else copy[edit.position]=edit.material;
    }
    if(copy.size()>max_voxels)return std::nullopt;
    auto parts=components(copy);std::vector<VoxelBody> result;result.reserve(parts.size());
    for(auto& part:parts) {VoxelBody body;body.origin_=origin_;body.offset_y_=offset_y_;body.velocity_y_=velocity_y_;body.cells_=std::move(part);result.push_back(std::move(body));}
    return result;
}
bool VoxelBody::fall(double dt,const Blocked& blocked) {
    if(!std::isfinite(dt) || dt<=0)return false;
    // Fixed caller timestep; avoids unbounded work for a stalled frame.
    dt=std::min(dt,0.05);constexpr double gravity=98.0, terminal=100.0;
    const double initial=velocity_y_;velocity_y_=std::max(-terminal,velocity_y_-gravity*dt);
    double remaining=-(initial+velocity_y_)*0.5*dt;
    while(remaining>0) {
        if(offset_y_==0) {
            if(origin_.y<=-vertical_coordinate_limit) {velocity_y_=0;return true;}
            for(const auto& [p,v]:cells_) {
                (void)v;auto world=add(origin_,p);--world.y;
                if(!valid_voxel_position(world) || blocked(world)) {velocity_y_=0;return true;}
            }
            --origin_.y;offset_y_=1.0;
        }
        double step=std::min(offset_y_,remaining);offset_y_-=step;remaining-=step;
        if(offset_y_<1e-12)offset_y_=0;
    }
    return false;
}
}
