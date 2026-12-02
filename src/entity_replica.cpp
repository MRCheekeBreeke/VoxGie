#include "voxgie/entity_replica.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace voxgie {
std::optional<EntityReplica> EntityReplica::create(std::uint64_t id,std::uint64_t revision,
    Vec3 origin,double offset_y,const std::vector<BodyCell>& cells) {
    if(!id || !revision)return std::nullopt;
    auto validated=VoxelBody::restore(origin,cells,offset_y,0);
    if(!validated)return std::nullopt;
    EntityReplica result;result.id_=id;result.revision_=revision;result.origin_=origin;result.offset_y_=offset_y;
    result.cells_=std::make_shared<const VoxelBody::Cells>(validated->cells());result.min_=result.max_=cells.front().position;
    for(const auto& c:cells) {
        result.min_.x=std::min(result.min_.x,c.position.x);result.max_.x=std::max(result.max_.x,c.position.x);
        result.min_.y=std::min(result.min_.y,c.position.y);result.max_.y=std::max(result.max_.y,c.position.y);
        result.min_.z=std::min(result.min_.z,c.position.z);result.max_.z=std::max(result.max_.z,c.position.z);
    }
    return result;
}
bool EntityReplica::set_pose(Vec3 origin,double offset_y) {
    if(!valid_voxel_position(origin) || !std::isfinite(offset_y) || offset_y<0 || offset_y>=1)return false;
    // A rotated pose needs its broad phase rebuilt whenever it is translated.
    if(rotation_ && (!(origin==origin_) || offset_y!=offset_y_))return false;
    auto fits=[&](Vec3 p){return p.x>=-coordinate_limit-origin.x && p.x<coordinate_limit-origin.x &&
        p.z>=-coordinate_limit-origin.z && p.z<coordinate_limit-origin.z &&
        p.y>=-vertical_coordinate_limit-origin.y && p.y<vertical_coordinate_limit-origin.y;};
    if(!fits(min_) || !fits(max_))return false;
    if(offset_y>0 && max_.y+1>=vertical_coordinate_limit-origin.y)return false;
    origin_=origin;offset_y_=offset_y;return true;
}
bool EntityReplica::set_initial_pose(Vec3 origin,double offset_y) {
    auto check=*this;if(!check.set_pose(origin,offset_y))return false;
    initial_pose_=std::pair{origin,offset_y};return true;
}
bool EntityReplica::set_rotation(std::optional<RotationPivot> pivot,double angle) {
    constexpr double half_pi=1.57079632679489661923;
    if(!std::isfinite(angle) || std::abs(angle)>half_pi)return false;
    if(!pivot) {
        if(angle!=0)return false;
        rotation_.reset();angle_=0;rotated_occupancy_.reset();return true;
    }
    if(offset_y_!=0 || (pivot->sign!=1 && pivot->sign!=-1) || angle*pivot->sign>0 ||
       (pivot->axis==0 && pivot->pivot.z!=0) || (pivot->axis==2 && pivot->pivot.x!=0))return false;
    std::vector<BodyCell> cells;cells.reserve(cells_->size());
    for(const auto& [p,v]:*cells_)cells.push_back({p,v});
    auto body=VoxelBody::create(origin_,cells);if(!body)return false;
    std::vector<Vec3> occupied;
    if(body->sweep_rotation(*pivot,angle,angle,[](Vec3){return false;},250000,&occupied)!=RotationCheck::clear)return false;
    auto next=std::make_shared<const std::unordered_set<Vec3,Vec3Hash>>(occupied.begin(),occupied.end());
    rotation_=pivot;angle_=angle;rotated_occupancy_=std::move(next);return true;
}
EntityPoint EntityReplica::world_direction(EntityPoint p) const noexcept {
    if(!rotation_)return p;
    double c=std::cos(angle_),s=std::sin(angle_);
    if(rotation_->axis==0)return {p.x*c-p.y*s,p.x*s+p.y*c,p.z};
    return {p.x,p.z*s+p.y*c,p.z*c-p.y*s};
}
EntityPoint EntityReplica::local_direction(EntityPoint p) const noexcept {
    if(!rotation_)return p;
    double c=std::cos(angle_),s=std::sin(angle_);
    if(rotation_->axis==0)return {p.x*c+p.y*s,-p.x*s+p.y*c,p.z};
    return {p.x,-p.z*s+p.y*c,p.z*c+p.y*s};
}
EntityPoint EntityReplica::world_point(EntityPoint p) const noexcept {
    if(rotation_) {
        EntityPoint pivot{double(rotation_->pivot.x),double(rotation_->pivot.y),double(rotation_->pivot.z)};
        p={p.x-pivot.x,p.y-pivot.y,p.z-pivot.z};p=world_direction(p);
        p={p.x+pivot.x,p.y+pivot.y,p.z+pivot.z};
    }
    return {p.x+double(origin_.x),p.y+double(origin_.y)+offset_y_,p.z+double(origin_.z)};
}
EntityPoint EntityReplica::local_point(EntityPoint p) const noexcept {
    p={p.x-double(origin_.x),p.y-double(origin_.y)-offset_y_,p.z-double(origin_.z)};
    if(rotation_) {
        EntityPoint pivot{double(rotation_->pivot.x),double(rotation_->pivot.y),double(rotation_->pivot.z)};
        p={p.x-pivot.x,p.y-pivot.y,p.z-pivot.z};p=local_direction(p);
        p={p.x+pivot.x,p.y+pivot.y,p.z+pivot.z};
    }
    return p;
}
bool EntityReplica::intersects_cell(Vec3 p) const noexcept {
    if(!valid_voxel_position(p))return false;
    if(rotation_)return rotated_occupancy_->contains(p);
    Vec3 local{p.x-origin_.x,p.y-origin_.y,p.z-origin_.z};
    if(cells_->contains(local))return true;
    if(offset_y_>0){--local.y;return cells_->contains(local);}
    return false;
}
std::optional<EntityRayHit> EntityReplica::trace(EntityPoint ray,EntityPoint dir,double max_distance) const {
    if(!std::isfinite(ray.x)||!std::isfinite(ray.y)||!std::isfinite(ray.z)||
       !std::isfinite(dir.x)||!std::isfinite(dir.y)||!std::isfinite(dir.z)||
       !std::isfinite(max_distance)||max_distance<0 || (dir.x==0 && dir.y==0 && dir.z==0))return std::nullopt;
    EntityPoint p=local_point(ray);dir=local_direction(dir);
    double enter=0,exit=max_distance;Vec3 normal{};
    auto slab=[&](double o,double d,double low,double high,Vec3 low_normal,Vec3 high_normal) {
        if(d==0)return o>=low && o<high;
        double a=(low-o)/d,b=(high-o)/d;Vec3 side=low_normal;
        if(a>b){std::swap(a,b);side=high_normal;}
        if(a>enter){enter=a;normal=side;}exit=std::min(exit,b);return enter<=exit;
    };
    if(!slab(p.x,dir.x,double(min_.x),double(max_.x)+1,{-1,0,0},{1,0,0}) ||
       !slab(p.y,dir.y,double(min_.y),double(max_.y)+1,{0,-1,0},{0,1,0}) ||
       !slab(p.z,dir.z,double(min_.z),double(max_.z)+1,{0,0,-1},{0,0,1}) || exit<0)return std::nullopt;
    auto at=[&](double o,double d){return o+d*enter;};
    auto cell_at=[](double v,double d) {
        auto f=std::floor(v);auto n=static_cast<std::int64_t>(f);
        if(d<0 && v==f)--n;
        return n;
    };
    Vec3 cell{cell_at(at(p.x,dir.x),dir.x),cell_at(at(p.y,dir.y),dir.y),cell_at(at(p.z,dir.z),dir.z)};
    auto next=[](double o,double d,std::int64_t c) {return d==0?std::numeric_limits<double>::infinity():((d>0?double(c+1):double(c))-o)/d;};
    auto delta=[](double d){return d==0?std::numeric_limits<double>::infinity():std::abs(1/d);};
    double tx=next(p.x,dir.x,cell.x),ty=next(p.y,dir.y,cell.y),tz=next(p.z,dir.z,cell.z);
    double dx=delta(dir.x),dy=delta(dir.y),dz=delta(dir.z),distance=enter;
    int sx=dir.x>0?1:-1,sy=dir.y>0?1:-1,sz=dir.z>0?1:-1;
    for(std::size_t steps=0;steps<3*VoxelBody::max_voxels+3 && distance<=exit && distance<=max_distance;++steps) {
        auto it=cells_->find(cell);
        if(it!=cells_->end())return EntityRayHit{id_,revision_,cell,normal,it->second,distance};
        if(tx<ty && tx<tz) {distance=tx;tx+=dx;cell.x+=sx;normal={-sx,0,0};}
        else if(ty<tz) {distance=ty;ty+=dy;cell.y+=sy;normal={0,-sy,0};}
        else {distance=tz;tz+=dz;cell.z+=sz;normal={0,0,-sz};}
    }
    return std::nullopt;
}
}
