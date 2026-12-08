#include "voxgie/entity_replica.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
namespace voxgie {

void EntityReplica::build_dense_grid() {
    dense_grid_.reset();
    if (!cells_ || cells_->empty()) return;
    const std::int64_t sx = max_.x - min_.x + 1;
    const std::int64_t sy = max_.y - min_.y + 1;
    const std::int64_t sz = max_.z - min_.z + 1;
    if (sx > 0 && sy > 0 && sz > 0 && sx <= 512 && sy <= 512 && sz <= 512 &&
        static_cast<std::uint64_t>(sx) * static_cast<std::uint64_t>(sy) * static_cast<std::uint64_t>(sz) <= 524288ull) {
        auto grid = std::make_shared<DenseLocalGrid>();
        grid->min = min_;
        grid->sx = static_cast<int>(sx);
        grid->sy = static_cast<int>(sy);
        grid->sz = static_cast<int>(sz);
        grid->voxels.assign(static_cast<std::size_t>(sx * sy * sz), air);
        for (const auto& [p, v] : *cells_) {
            const std::size_t idx = (static_cast<std::size_t>(p.y - min_.y) * static_cast<std::size_t>(sz) +
                                     static_cast<std::size_t>(p.z - min_.z)) * static_cast<std::size_t>(sx) +
                                    static_cast<std::size_t>(p.x - min_.x);
            grid->voxels[idx] = v;
        }
        dense_grid_ = std::move(grid);
    }
}

Voxel EntityReplica::voxel_at(Vec3 local) const noexcept {
    if (dense_grid_) {
        const std::int64_t lx = local.x - dense_grid_->min.x;
        const std::int64_t ly = local.y - dense_grid_->min.y;
        const std::int64_t lz = local.z - dense_grid_->min.z;
        if (lx < 0 || lx >= dense_grid_->sx || ly < 0 || ly >= dense_grid_->sy || lz < 0 || lz >= dense_grid_->sz) return air;
        const std::size_t idx = (static_cast<std::size_t>(ly) * static_cast<std::size_t>(dense_grid_->sz) +
                                 static_cast<std::size_t>(lz)) * static_cast<std::size_t>(dense_grid_->sx) +
                                static_cast<std::size_t>(lx);
        return dense_grid_->voxels[idx];
    }
    if (!cells_) return Voxel(air);
    auto it = cells_->find(local);
    return it != cells_->end() ? it->second : Voxel(air);
}

void EntityReplica::update_world_bounds() noexcept {
    if (pose6d_) {
        rot6d_ = pose6d_->orient.to_mat3();
        half_local6d_ = {
            0.5 * (std::abs(rot6d_(0, 0)) + std::abs(rot6d_(1, 0)) + std::abs(rot6d_(2, 0))),
            0.5 * (std::abs(rot6d_(0, 1)) + std::abs(rot6d_(1, 1)) + std::abs(rot6d_(2, 1))),
            0.5 * (std::abs(rot6d_(0, 2)) + std::abs(rot6d_(1, 2)) + std::abs(rot6d_(2, 2)))
        };
        half_world6d_ = {
            0.5 * (std::abs(rot6d_(0, 0)) + std::abs(rot6d_(0, 1)) + std::abs(rot6d_(0, 2))),
            0.5 * (std::abs(rot6d_(1, 0)) + std::abs(rot6d_(1, 1)) + std::abs(rot6d_(1, 2))),
            0.5 * (std::abs(rot6d_(2, 0)) + std::abs(rot6d_(2, 1)) + std::abs(rot6d_(2, 2)))
        };
        double wmin_x = std::numeric_limits<double>::infinity();
        double wmin_y = std::numeric_limits<double>::infinity();
        double wmin_z = std::numeric_limits<double>::infinity();
        double wmax_x = -std::numeric_limits<double>::infinity();
        double wmax_y = -std::numeric_limits<double>::infinity();
        double wmax_z = -std::numeric_limits<double>::infinity();
        for (int cx = 0; cx < 2; ++cx) {
            for (int cy = 0; cy < 2; ++cy) {
                for (int cz = 0; cz < 2; ++cz) {
                    const Vec3d lc{
                        double(cx ? (max_.x + 1) : min_.x),
                        double(cy ? (max_.y + 1) : min_.y),
                        double(cz ? (max_.z + 1) : min_.z)
                    };
                    const Vec3d wc = pose6d_->com_pos + rot6d_.mul(lc - pose6d_->local_com);
                    wmin_x = std::min(wmin_x, wc.x); wmax_x = std::max(wmax_x, wc.x);
                    wmin_y = std::min(wmin_y, wc.y); wmax_y = std::max(wmax_y, wc.y);
                    wmin_z = std::min(wmin_z, wc.z); wmax_z = std::max(wmax_z, wc.z);
                }
            }
        }
        world_min_ = {
            static_cast<std::int64_t>(std::floor(wmin_x)) - 1,
            static_cast<std::int64_t>(std::floor(wmin_y)) - 1,
            static_cast<std::int64_t>(std::floor(wmin_z)) - 1
        };
        world_max_ = {
            static_cast<std::int64_t>(std::floor(wmax_x)) + 1,
            static_cast<std::int64_t>(std::floor(wmax_y)) + 1,
            static_cast<std::int64_t>(std::floor(wmax_z)) + 1
        };
        return;
    }
    if (rotation_ && rotated_occupancy_ && !rotated_occupancy_->empty()) {
        auto it = rotated_occupancy_->begin();
        world_min_ = world_max_ = *it;
        for (++it; it != rotated_occupancy_->end(); ++it) {
            world_min_.x = std::min(world_min_.x, it->x); world_max_.x = std::max(world_max_.x, it->x);
            world_min_.y = std::min(world_min_.y, it->y); world_max_.y = std::max(world_max_.y, it->y);
            world_min_.z = std::min(world_min_.z, it->z); world_max_.z = std::max(world_max_.z, it->z);
        }
        return;
    }
    world_min_ = {origin_.x + min_.x, origin_.y + min_.y, origin_.z + min_.z};
    world_max_ = {origin_.x + max_.x, origin_.y + max_.y + (offset_y_ > 0.0 ? 1 : 0), origin_.z + max_.z};
}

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
    result.build_dense_grid();
    result.update_world_bounds();
    return result;
}
std::optional<EntityReplica> EntityReplica::create_6d(std::uint64_t id,std::uint64_t revision,
    const EntityPose6D& pose,const std::vector<BodyCell>& cells) {
    if(!id || !revision || cells.empty() || cells.size()>VoxelBody::max_voxels)return std::nullopt;
    auto validated=VoxelBody::create(Vec3{0,0,0},cells);
    if(!validated)return std::nullopt;
    EntityReplica result;
    result.id_=id;
    result.revision_=revision;
    result.cells_=std::make_shared<const VoxelBody::Cells>(validated->cells());
    result.min_=result.max_=cells.front().position;
    for(const auto& c:cells) {
        result.min_.x=std::min(result.min_.x,c.position.x);result.max_.x=std::max(result.max_.x,c.position.x);
        result.min_.y=std::min(result.min_.y,c.position.y);result.max_.y=std::max(result.max_.y,c.position.y);
        result.min_.z=std::min(result.min_.z,c.position.z);result.max_.z=std::max(result.max_.z,c.position.z);
    }
    result.build_dense_grid();
    if(!result.set_pose6d(pose))return std::nullopt;
    return result;
}
bool EntityReplica::set_pose6d(const EntityPose6D& pose) noexcept {
    if(!pose.com_pos.finite() || !pose.local_com.finite() || !pose.orient.finite() ||
       !pose.lin_vel.finite() || !pose.ang_vel.finite())return false;
    if(std::abs(pose.com_pos.x)>double(coordinate_limit)+512.0 ||
       std::abs(pose.com_pos.z)>double(coordinate_limit)+512.0 ||
       std::abs(pose.com_pos.y)>double(vertical_coordinate_limit)+512.0)return false;
    EntityPose6D clean=pose;
    clean.orient=clean.orient.normalized();
    rotation_.reset();
    angle_=0;
    rotated_occupancy_.reset();
    pose6d_=clean;
    origin_=Vec3{
        static_cast<std::int64_t>(std::floor(clean.com_pos.x-clean.local_com.x)),
        static_cast<std::int64_t>(std::floor(clean.com_pos.y-clean.local_com.y)),
        static_cast<std::int64_t>(std::floor(clean.com_pos.z-clean.local_com.z))
    };
    offset_y_=0.0;
    update_world_bounds();
    return true;
}
bool EntityReplica::set_pose(Vec3 origin,double offset_y) {
    if(!valid_voxel_position(origin) || !std::isfinite(offset_y) || offset_y<0 || offset_y>=1)return false;
    if(rotation_ && (!(origin==origin_) || offset_y!=offset_y_))return false;
    auto fits=[&](Vec3 p){return p.x>=-coordinate_limit-origin.x && p.x<coordinate_limit-origin.x &&
        p.z>=-coordinate_limit-origin.z && p.z<coordinate_limit-origin.z &&
        p.y>=-vertical_coordinate_limit-origin.y && p.y<vertical_coordinate_limit-origin.y;};
    if(!fits(min_) || !fits(max_))return false;
    if(offset_y>0 && max_.y+1>=vertical_coordinate_limit-origin.y)return false;
    pose6d_.reset();
    origin_=origin;offset_y_=offset_y;
    update_world_bounds();
    return true;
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
        rotation_.reset();angle_=0;rotated_occupancy_.reset();
        update_world_bounds();
        return true;
    }
    if(offset_y_!=0 || (pivot->sign!=1 && pivot->sign!=-1) || angle*pivot->sign>0 ||
       (pivot->axis==0 && pivot->pivot.z!=0) || (pivot->axis==2 && pivot->pivot.x!=0))return false;
    std::vector<BodyCell> cells;cells.reserve(cells_->size());
    for(const auto& [p,v]:*cells_)cells.push_back({p,v});
    auto body=VoxelBody::create(origin_,cells);if(!body)return false;
    std::vector<Vec3> occupied;
    if(body->sweep_rotation(*pivot,angle,angle,[](Vec3){return false;},250000,&occupied)!=RotationCheck::clear)return false;
    auto next=std::make_shared<const std::unordered_set<Vec3,Vec3Hash>>(occupied.begin(),occupied.end());
    pose6d_.reset();
    rotation_=pivot;angle_=angle;rotated_occupancy_=std::move(next);
    update_world_bounds();
    return true;
}
EntityPoint EntityReplica::world_direction(EntityPoint p) const noexcept {
    if(pose6d_) {
        const Vec3d w=rot6d_.mul({p.x,p.y,p.z});
        return {w.x,w.y,w.z};
    }
    if(!rotation_)return p;
    double c=std::cos(angle_),s=std::sin(angle_);
    if(rotation_->axis==0)return {p.x*c-p.y*s,p.x*s+p.y*c,p.z};
    return {p.x,p.z*s+p.y*c,p.z*c-p.y*s};
}
EntityPoint EntityReplica::local_direction(EntityPoint p) const noexcept {
    if(pose6d_) {
        const Vec3d l=rot6d_.mul_transpose({p.x,p.y,p.z});
        return {l.x,l.y,l.z};
    }
    if(!rotation_)return p;
    double c=std::cos(angle_),s=std::sin(angle_);
    if(rotation_->axis==0)return {p.x*c+p.y*s,-p.x*s+p.y*c,p.z};
    return {p.x,-p.z*s+p.y*c,p.z*c+p.y*s};
}
EntityPoint EntityReplica::world_point(EntityPoint p) const noexcept {
    if(pose6d_) {
        const Vec3d w=pose6d_->com_pos+rot6d_.mul(Vec3d{p.x,p.y,p.z}-pose6d_->local_com);
        return {w.x,w.y,w.z};
    }
    if(rotation_) {
        EntityPoint pivot{double(rotation_->pivot.x),double(rotation_->pivot.y),double(rotation_->pivot.z)};
        p={p.x-pivot.x,p.y-pivot.y,p.z-pivot.z};p=world_direction(p);
        p={p.x+pivot.x,p.y+pivot.y,p.z+pivot.z};
    }
    return {p.x+double(origin_.x),p.y+double(origin_.y)+offset_y_,p.z+double(origin_.z)};
}
EntityPoint EntityReplica::local_point(EntityPoint p) const noexcept {
    if(pose6d_) {
        const Vec3d l=pose6d_->local_com+rot6d_.mul_transpose(Vec3d{p.x,p.y,p.z}-pose6d_->com_pos);
        return {l.x,l.y,l.z};
    }
    p={p.x-double(origin_.x),p.y-double(origin_.y)-offset_y_,p.z-double(origin_.z)};
    if(rotation_) {
        EntityPoint pivot{double(rotation_->pivot.x),double(rotation_->pivot.y),double(rotation_->pivot.z)};
        p={p.x-pivot.x,p.y-pivot.y,p.z-pivot.z};p=local_direction(p);
        p={p.x+pivot.x,p.y+pivot.y,p.z+pivot.z};
    }
    return p;
}
bool EntityReplica::intersects_cell(Vec3 p) const noexcept {
    if (p.x < world_min_.x || p.x > world_max_.x ||
        p.y < world_min_.y || p.y > world_max_.y ||
        p.z < world_min_.z || p.z > world_max_.z) return false;
    if(!valid_voxel_position(p))return false;
    if(pose6d_) {
        const Vec3d wc{double(p.x)+0.5,double(p.y)+0.5,double(p.z)+0.5};
        const Vec3d lp=pose6d_->local_com+rot6d_.mul_transpose(wc-pose6d_->com_pos);
        if(lp.x<double(min_.x)-0.9 || lp.x>double(max_.x)+1.9 ||
           lp.y<double(min_.y)-0.9 || lp.y>double(max_.y)+1.9 ||
           lp.z<double(min_.z)-0.9 || lp.z>double(max_.z)+1.9)return false;
        const std::int64_t x0=static_cast<std::int64_t>(std::floor(lp.x-half_local6d_.x+1e-6));
        const std::int64_t x1=static_cast<std::int64_t>(std::floor(lp.x+half_local6d_.x-1e-6));
        const std::int64_t y0=static_cast<std::int64_t>(std::floor(lp.y-half_local6d_.y+1e-6));
        const std::int64_t y1=static_cast<std::int64_t>(std::floor(lp.y+half_local6d_.y-1e-6));
        const std::int64_t z0=static_cast<std::int64_t>(std::floor(lp.z-half_local6d_.z+1e-6));
        const std::int64_t z1=static_cast<std::int64_t>(std::floor(lp.z+half_local6d_.z-1e-6));
        const double rx=0.5+half_world6d_.x-1e-6;
        const double ry=0.5+half_world6d_.y-1e-6;
        const double rz=0.5+half_world6d_.z-1e-6;
        for(std::int64_t lz=z0;lz<=z1;++lz)
            for(std::int64_t ly=y0;ly<=y1;++ly)
                for(std::int64_t lx=x0;lx<=x1;++lx) {
                    if(voxel_at(Vec3{lx,ly,lz})==air)continue;
                    const Vec3d cw=pose6d_->com_pos+rot6d_.mul(Vec3d{double(lx)+0.5,double(ly)+0.5,double(lz)+0.5}-pose6d_->local_com);
                    if(std::abs(cw.x-wc.x)<rx &&
                       std::abs(cw.y-wc.y)<ry &&
                       std::abs(cw.z-wc.z)<rz)return true;
                }
        return false;
    }
    if(rotation_)return rotated_occupancy_->contains(p);
    Vec3 local{p.x-origin_.x,p.y-origin_.y,p.z-origin_.z};
    if(voxel_at(local)!=air)return true;
    if(offset_y_>0){--local.y;return voxel_at(local)!=air;}
    return false;
}
std::optional<EntityRayHit> EntityReplica::trace(EntityPoint ray,EntityPoint dir,double max_distance) const {
    if(!std::isfinite(ray.x)||!std::isfinite(ray.y)||!std::isfinite(ray.z)||
       !std::isfinite(dir.x)||!std::isfinite(dir.y)||!std::isfinite(dir.z)||
       !std::isfinite(max_distance)||max_distance<0 || (dir.x==0 && dir.y==0 && dir.z==0))return std::nullopt;
    // Fast world-space AABB slab reject before rotating the ray into local space
    {
        double w_enter = 0.0, w_exit = max_distance;
        auto w_slab = [&](double o, double d, double low, double high) noexcept {
            if (d == 0.0) return o >= low && o <= high;
            double a = (low - o) / d, b = (high - o) / d;
            if (a > b) std::swap(a, b);
            w_enter = std::max(w_enter, a);
            w_exit = std::min(w_exit, b);
            return w_enter <= w_exit;
        };
        if (!w_slab(ray.x, dir.x, double(world_min_.x), double(world_max_.x + 1)) ||
            !w_slab(ray.y, dir.y, double(world_min_.y), double(world_max_.y + 1)) ||
            !w_slab(ray.z, dir.z, double(world_min_.z), double(world_max_.z + 1)) ||
            w_exit < 0.0) {
            return std::nullopt;
        }
    }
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
        const Voxel mat=voxel_at(cell);
        if(mat!=air)return EntityRayHit{id_,revision_,cell,normal,mat,distance};
        if(tx<ty && tx<tz) {distance=tx;tx+=dx;cell.x+=sx;normal={-sx,0,0};}
        else if(ty<tz) {distance=ty;ty+=dy;cell.y+=sy;normal={0,-sy,0};}
        else {distance=tz;tz+=dz;cell.z+=sz;normal={0,0,-sz};}
    }
    return std::nullopt;
}
}
