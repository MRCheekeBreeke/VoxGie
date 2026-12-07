#include "voxgie/scene.hpp"
#include "voxgie/water.hpp"
#include "voxgie/structural_load.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
namespace voxgie {
namespace {
constexpr std::array<Vec3,6> dirs={Vec3{1,0,0},Vec3{-1,0,0},Vec3{0,1,0},Vec3{0,-1,0},Vec3{0,0,1},Vec3{0,0,-1}};
constexpr std::size_t body_limit=64;
constexpr bool is_wood_or_bark(Voxel v) noexcept {
    return v==oak_bark || v==oak_wood || v==spruce_bark || v==spruce_wood ||
           v==pine_bark || v==pine_wood || v==birch_bark || v==birch_wood ||
           v==maple_bark || v==maple_wood;
}
constexpr bool is_loose_granular(Voxel v) noexcept {
    return v==sand || v==gravel;
}
constexpr bool is_soft_loose(Voxel v) noexcept {
    return v==sand || v==gravel || v==snow || v==silt;
}
// Sand/gravel and already active grains use the separate granular solver;
// water is a fluid, not a bonded rigid voxel.
bool structural_material(Voxel v) {return is_solid_material(v) && !is_loose_granular(v);}

// Aggressive live debris conversion in 6-DOF mode: small chips, thin sticks,
// and leafy/loose clusters crumble into cellular-automata grains so only real,
// substantial structural chunks (trunks, logs, boulders, wall sections) spawn rigid bodies.
bool should_convert_to_grains_6d(const VoxelBody& body) {
    const std::size_t n = body.cells().size();
    if (n <= 32) return true;

    std::size_t soft_or_foliage = 0;
    std::int64_t min_x = std::numeric_limits<std::int64_t>::max(), max_x = std::numeric_limits<std::int64_t>::min();
    std::int64_t min_y = min_x, max_y = max_x;
    std::int64_t min_z = min_x, max_z = max_x;

    for (const auto& [p, raw] : body.cells()) {
        const Voxel v = material_of(raw);
        if (is_foliage(v) || is_soft_loose(v) || v == moss || v == peat) ++soft_or_foliage;
        min_x = std::min(min_x, p.x); max_x = std::max(max_x, p.x);
        min_y = std::min(min_y, p.y); max_y = std::max(max_y, p.y);
        min_z = std::min(min_z, p.z); max_z = std::max(max_z, p.z);
    }
    if (soft_or_foliage == n && n <= 384) return true;
    if (soft_or_foliage * 4 >= n * 3 && n <= 192) return true;

    const std::int64_t dx = max_x - min_x + 1;
    const std::int64_t dy = max_y - min_y + 1;
    const std::int64_t dz = max_z - min_z + 1;
    const std::int64_t min_dim = std::min({dx, dy, dz});
    if (n <= 64 && min_dim <= 2) return true;
    return false;
}

RigidState6D make_initial_rigid6d(const VoxelBody& body, const Vec3* chop_centre = nullptr) {
    const MassProps6D mp = MassProps6D::compute(body.cells());
    const Vec3 orig = body.origin();
    RigidState6D st{};
    st.local_com = mp.local_com;
    st.com_pos = Vec3d{double(orig.x), double(orig.y) + body.offset_y(), double(orig.z)} + mp.local_com;
    st.orient = {1.0, 0.0, 0.0, 0.0};
    st.lin_vel = {0.0, body.velocity_y(), 0.0};
    st.ang_vel = {};

    const double height = mp.local_max.y - mp.local_min.y;
    const double width_x = mp.local_max.x - mp.local_min.x;
    const double width_z = mp.local_max.z - mp.local_min.z;
    if (chop_centre && height >= 4.0) {
        // Natural felling tip: lean away from the chop notch (and toward any crown eccentricity)
        // so tall vertical trunks immediately tip and accelerate under gravity instead of balancing on a point.
        Vec3d tip_dir{
            st.com_pos.x - (double(chop_centre->x) + 0.5),
            0.0,
            st.com_pos.z - (double(chop_centre->z) + 0.5)
        };
        const double mid_x = 0.5 * (mp.local_min.x + mp.local_max.x);
        const double mid_z = 0.5 * (mp.local_min.z + mp.local_max.z);
        tip_dir.x += (mp.local_com.x - mid_x) * 1.5;
        tip_dir.z += (mp.local_com.z - mid_z) * 1.5;
        if (tip_dir.norm_sq() < 1e-4) {
            // Deterministic subtle wind direction from world position so symmetric trees never balance forever
            const double h = double(((orig.x * 73856093LL) ^ (orig.z * 19349663LL)) & 1023LL) * (6.283185307179586 / 1024.0);
            tip_dir = {std::cos(h), 0.0, std::sin(h)};
        }
        tip_dir = tip_dir.normalized({1.0, 0.0, 0.0});
        // Rotate top (+Y) toward tip_dir: omega = Up x tip_dir
        const Vec3d omega_axis = Vec3d{0.0, 1.0, 0.0}.cross(tip_dir).normalized({0.0, 0.0, 1.0});
        const double slenderness = std::clamp(height / std::max(1.0, std::min(width_x, width_z)), 0.8, 6.0);
        const double omega_mag = std::clamp(0.22 + 0.07 * slenderness, 0.25, 0.68);
        st.ang_vel = omega_axis * omega_mag;
        st.lin_vel.x += tip_dir.x * 0.55;
        st.lin_vel.z += tip_dir.z * 0.55;
    }
    return st;
}
bool should_detach_terrain_as_grains(const VoxelBody& body) {
    constexpr FragmentPolicy terrain_policy{8, 6000, 256, 65536, 262144};
    if(classify_fragment(body,terrain_policy,default_voxel_mass_grams)==FragmentDisposition::granular)return true;
    bool all_loose=true, all_foliage=true;
    for(const auto& [p,v]:body.cells()) {
        (void)p;
        if(!is_soft_loose(v))all_loose=false;
        if(!is_foliage(v))all_foliage=false;
        if(!all_loose && !all_foliage)break;
    }
    if(all_loose && body.cells().size()<=256)return true;
    if(all_foliage && body.cells().size()<=64)return true;
    return false;
}

template<typename ReadFn>
std::uint64_t voxel_impact_fracture_cost(const World& world,Vec3 q,Voxel raw_v,ReadFn&& read_raw) {
    if(raw_v==air || raw_v==water || is_water(raw_v))return 0;
    const Voxel mv=material_of(raw_v);
    if(!is_solid_material(mv) || world.is_ground_anchor(q,raw_v))return 0;
    if(is_foliage(mv) || mv==snow || mv==moss)return 150;
    if(mv==red_lamp || mv==green_lamp || mv==blue_lamp)return 600;
    if(mv==ice || mv==peat)return 2200;
    if(is_wood_or_bark(mv)) {
        unsigned wood_adj=0;
        for(auto d:dirs) {
            const Vec3 nb{q.x+d.x,q.y+d.y,q.z+d.z};
            if(valid_voxel_position(nb) && is_wood_or_bark(material_of(read_raw(nb))))++wood_adj;
        }
        if(wood_adj<=2)return 2000;  // outer twig / thin branch
        if(wood_adj<=4)return 6500;  // limb / slender stem
        return 20000;                // thick trunk core
    }
    return 0; // solid rock/soil ground resists impact crush
}

std::uint64_t body_voxel_self_fracture_cost(const VoxelBody& body,Vec3 lp,Voxel lv,bool severe_vertical_impact) {
    if(is_foliage(lv) || lv==snow || lv==moss)return 120;
    if(lv==red_lamp || lv==green_lamp || lv==blue_lamp)return 450;
    if(lv==ice || lv==peat)return 1400;
    if(is_wood_or_bark(lv)) {
        unsigned wood_adj=0;
        for(auto d:dirs) {
            auto it=body.cells().find({lp.x+d.x,lp.y+d.y,lp.z+d.z});
            if(it!=body.cells().end() && is_wood_or_bark(it->second))++wood_adj;
        }
        if(wood_adj<=2)return 1600;
        if(severe_vertical_impact && wood_adj<=4)return 5200;
    } else if(severe_vertical_impact) {
        unsigned solid_adj=0;
        for(auto d:dirs) {
            if(body.cells().contains({lp.x+d.x,lp.y+d.y,lp.z+d.z}))++solid_adj;
        }
        if(solid_adj<=2)return 4800;
    }
    return 0;
}

double compute_angular_acceleration(const VoxelBody& body,const RotationPivot& piv,double angle) {
    const double edge=static_cast<double>(piv.axis==0?piv.pivot.x:piv.pivot.z);
    const double py=static_cast<double>(piv.pivot.y);
    const double c=std::cos(angle), s=std::sin(angle);
    double tau=0.0, inertia=0.0;
    for(const auto& [lp,lv]:body.cells()) {
        const double m=static_cast<double>(default_voxel_mass_grams(lv));
        const double u0=(static_cast<double>(piv.axis==0?lp.x:lp.z)+0.5)-edge;
        const double v0=(static_cast<double>(lp.y)+0.5)-py;
        const double u_rot=u0*c-v0*s;
        tau+=m*static_cast<double>(piv.sign)*u_rot;
        inertia+=m*(u0*u0+v0*v0+(1.0/6.0));
    }
    if(inertia<=1e-6)return 2.5;
    // Physical rigid-body angular acceleration alpha = (M g x_cm_rot) / I_pivot
    const double raw=(tau*VoxelBody::fall_gravity)/inertia;
    return std::clamp(raw,0.55,42.0);
}

std::optional<VoxelBody> try_commit_quarter_turn(const VoxelBody& body,const RotationPivot& piv,const VoxelBody::Blocked& blocked) {
    const auto axis=piv.axis, sign=piv.sign;
    const auto edge=(axis==0)?piv.pivot.x:piv.pivot.z;
    const auto pivot_y=piv.pivot.y;
    const Vec3 orig=body.origin();
    std::vector<BodyCell> rotated;
    rotated.reserve(body.cells().size());
    for(const auto& [p,v]:body.cells()) {
        const auto h=(axis==0)?p.x:p.z;
        const auto next_h=(sign>0)?(edge+(p.y-pivot_y)):(edge-(p.y-pivot_y+1));
        const auto next_y=(sign>0)?(pivot_y-(h-edge+1)):(pivot_y+(h-edge));
        const Vec3 q=(axis==0)?Vec3{next_h,next_y,p.z}:Vec3{p.x,next_y,next_h};
        const Vec3 w{orig.x+q.x,orig.y+q.y,orig.z+q.z};
        if(!valid_voxel_position(w) || blocked(w))return std::nullopt;
        rotated.push_back({q,v});
    }
    return VoxelBody::create(orig,rotated);
}
Vec3 world_pos(const VoxelBody& b,Vec3 p,bool display) {
    auto o=b.origin();return {o.x+p.x,o.y+p.y+(display && b.offset_y()>=0.5?1:0),o.z+p.z};
}
std::vector<Vec3> occupied_cells(const StoredBody& b) {
    std::vector<Vec3> result;
    if(b.rigid6d) {
        return compute_occupied_cells_6d(b.body.cells(),*b.rigid6d);
    } else if(b.rotation) {
        auto angle=b.rotation->angle();
        if(b.body.sweep_rotation(b.rotation->pivot(),angle,angle,[](Vec3){return false;},250000,&result)!=RotationCheck::clear)
            throw std::runtime_error("Invalid rotated body occupancy");
    } else {
        result.reserve(b.body.cells().size()*(b.body.offset_y()>0?2:1));
        for(auto [p,v]:b.body.cells()) {(void)v;auto q=world_pos(b.body,p,false);result.push_back(q);if(b.body.offset_y()>0){++q.y;result.push_back(q);}}
    }
    return result;
}
bool in_brush(Vec3 p,Vec3 c,int r) {
    auto x=p.x-c.x,y=p.y-c.y,z=p.z-c.z;
    return x>=-r && x<=r && y>=-r && y<=r && z>=-r && z<=r && x*x+y*y+z*z<=r*r;
}
}
Scene::Scene(World& world,Storage& storage,bool physics_enabled):world_(world),storage_(storage),physics_enabled_(physics_enabled),bodies_(storage.load_bodies()) {
    if(bodies_.size()>body_limit)throw std::runtime_error("Too many active bodies for this prototype");
    for(const auto& record:bodies_) {
        if(record.id==std::numeric_limits<std::uint64_t>::max())throw std::runtime_error("Body ID exhausted");
        next_id_=std::max(next_id_,record.id+1);
        if(record.rigid6d)rigid6d_mode_=true;
    }
    refresh_entities();refresh_view();
}
bool Scene::has_rotation() const noexcept {
    return std::any_of(bodies_.begin(),bodies_.end(),[](const StoredBody& b){return bool(b.rotation) || bool(b.rigid6d);});
}
bool Scene::has_rotation_over(std::size_t limit) const noexcept {
    return std::any_of(bodies_.begin(),bodies_.end(),[&](const StoredBody& b){return (b.rotation || b.rigid6d) && b.body.cells().size()>limit;});
}
bool Scene::has_rigid6d() const noexcept {
    return std::any_of(bodies_.begin(),bodies_.end(),[](const StoredBody& b){return bool(b.rigid6d);});
}
void Scene::set_rigid6d_mode(bool enabled) {
    if(rigid6d_mode_==enabled)return;
    rigid6d_mode_=enabled;
    if(enabled && physics_enabled_)upgrade_bodies_to_rigid6d();
}
void Scene::upgrade_bodies_to_rigid6d() {
    bool upgraded=false;
    for(auto& b:bodies_) {
        if(b.rigid6d)continue;
        const MassProps6D mp=MassProps6D::compute(b.body.cells());
        RigidState6D st{};
        st.local_com=mp.local_com;
        const Vec3 orig=b.body.origin();
        if(b.rotation) {
            const auto piv=b.rotation->pivot();
            const double ang=b.rotation->angle();
            const Vec3d piv_local{double(piv.pivot.x),double(piv.pivot.y),double(piv.pivot.z)};
            st.orient=(piv.axis==0)
                ? Quatd::from_axis_angle({0.0,0.0,1.0},ang)
                : Quatd::from_axis_angle({1.0,0.0,0.0},-ang);
            const Vec3d rel=st.orient.rotate(mp.local_com-piv_local);
            st.com_pos=Vec3d{double(orig.x)+piv_local.x+rel.x,double(orig.y)+piv_local.y+rel.y,double(orig.z)+piv_local.z+rel.z};
            b.rotation.reset();
        } else {
            st.com_pos=Vec3d{double(orig.x),double(orig.y)+b.body.offset_y(),double(orig.z)}+mp.local_com;
            st.lin_vel={0.0,b.body.velocity_y(),0.0};
        }
        // Reset legacy offset/velocity on VoxelBody now that 6-DOF state owns kinematics
        std::vector<BodyCell> raw_cells;raw_cells.reserve(b.body.cells().size());
        for(const auto& [lp,lv]:b.body.cells())raw_cells.push_back({lp,lv});
        if(auto clean=VoxelBody::create(orig,raw_cells))b.body=std::move(*clean);
        b.rigid6d=st;
        occupancy_cache_.erase(b.id);
        upgraded=true;
    }
    if(upgraded) {
        dirty_=true;
        refresh_view();
    }
}
const BodyCollider6D& Scene::body_collider_6d(const StoredBody& b) {
    const auto* geometry=entity_geometry(b.id);
    if(!geometry)throw std::runtime_error("Missing body geometry");
    auto it=collider_cache_.find(b.id);
    if(it!=collider_cache_.end() && it->second.revision==geometry->revision)return it->second.collider;
    ColliderCacheEntry entry{geometry->revision,BodyCollider6D::build(b.body.cells())};
    return collider_cache_.insert_or_assign(b.id,std::move(entry)).first->second.collider;
}
const std::vector<Vec3>& Scene::body_occupancy(const StoredBody& b) {
    const auto* geometry=entity_geometry(b.id);if(!geometry)throw std::runtime_error("Missing body geometry");
    if(b.rigid6d) {
        const auto& st=*b.rigid6d;
        auto it=occupancy_cache_.find(b.id);
        if(it!=occupancy_cache_.end()) {
            const auto& c=it->second;
            if(c.is_6d && c.revision==geometry->revision && c.com_6d==st.com_pos && c.orient_6d==st.orient)return c.cells;
        }
        OccupancyCache c{};
        c.revision=geometry->revision;c.is_6d=true;c.com_6d=st.com_pos;c.orient_6d=st.orient;
        c.cells=occupied_cells(b);
        return occupancy_cache_.insert_or_assign(b.id,std::move(c)).first->second.cells;
    }
    int axis=-1,sign=0;Vec3 pivot{};double angle=0;
    if(b.rotation) {auto p=b.rotation->pivot();axis=p.axis;sign=p.sign;pivot=p.pivot;angle=b.rotation->angle();}
    auto it=occupancy_cache_.find(b.id);
    if(it!=occupancy_cache_.end()) {
        const auto& c=it->second;
        if(!c.is_6d && c.revision==geometry->revision && c.origin==b.body.origin() && c.offset==b.body.offset_y() && c.axis==axis && c.sign==sign && c.pivot==pivot && c.angle==angle)return c.cells;
    }
    OccupancyCache c{};
    c.revision=geometry->revision;c.origin=b.body.origin();c.pivot=pivot;c.offset=b.body.offset_y();c.angle=angle;c.axis=axis;c.sign=sign;
    c.cells=occupied_cells(b);
    return occupancy_cache_.insert_or_assign(b.id,std::move(c)).first->second.cells;
}
const Scene::EntityGeometry* Scene::entity_geometry(std::uint64_t id) const {
    auto it=entity_geometry_.find(id);return it==entity_geometry_.end()?nullptr:&it->second;
}
void Scene::refresh_entities() {
    std::unordered_map<std::uint64_t,EntityGeometry> next;
    std::unordered_set<std::uint64_t> unchanged;
    for(const auto& b:bodies_) {
        std::vector<BodyCell> cells;cells.reserve(b.body.cells().size());
        for(auto [p,v]:b.body.cells())cells.push_back({p,v});
        std::sort(cells.begin(),cells.end(),[](const BodyCell& a,const BodyCell& b) {
            if(a.position.y!=b.position.y)return a.position.y<b.position.y;
            if(a.position.z!=b.position.z)return a.position.z<b.position.z;
            return a.position.x<b.position.x;
        });
        auto old=entity_geometry_.find(b.id);
        bool equal=old!=entity_geometry_.end() && old->second.cells.size()==cells.size() &&
            std::equal(cells.begin(),cells.end(),old->second.cells.begin(),[](const BodyCell& a,const BodyCell& b){return a.position==b.position && a.material==b.material;});
        if(equal){unchanged.insert(b.id);next.emplace(b.id,std::move(old->second));}
        else {
            if(next_geometry_revision_==std::numeric_limits<std::uint64_t>::max())throw std::runtime_error("Entity geometry revision exhausted");
            next.emplace(b.id,EntityGeometry{next_geometry_revision_++,std::move(cells)});
        }
    }
    for(auto it=pending_impacts_.begin();it!=pending_impacts_.end();)
        if(!unchanged.contains(it->first))it=pending_impacts_.erase(it);else ++it;
    for(auto it=impact_energy_spent_.begin();it!=impact_energy_spent_.end();)
        if(!unchanged.contains(it->first))it=impact_energy_spent_.erase(it);else ++it;
    entity_geometry_=std::move(next);
    // Geometry edits can change loads and old IDs must not accumulate.
    next_load_check_.clear();
    for(auto it=occupancy_cache_.begin();it!=occupancy_cache_.end();)if(!entity_geometry_.contains(it->first))it=occupancy_cache_.erase(it);else ++it;
    for(auto it=collider_cache_.begin();it!=collider_cache_.end();)if(!entity_geometry_.contains(it->first))it=collider_cache_.erase(it);else ++it;
}
void Scene::refresh_view() {
    std::unordered_map<Vec3,Voxel,Vec3Hash> overlay;
    std::unordered_map<Vec3,std::vector<std::uint64_t>,Vec3Hash> occupied;
    std::unordered_set<Vec3,Vec3Hash> occupancy;
    std::unordered_map<std::uint64_t,const StoredBody*> by_id;
    for(const auto& b:bodies_)by_id.emplace(b.id,&b);
    std::unordered_map<std::uint64_t,std::unordered_set<std::uint64_t>> compatible_pairs;
    auto compatible=[&](const StoredBody& a,const StoredBody& b) {
        if(a.rigid6d || b.rigid6d)return true;
        if(compatible_pairs[a.id].contains(b.id))return true;
        if(!a.rotation || !b.rotation || !(a.body.origin()==b.body.origin()) || a.rotation->angle()!=b.rotation->angle())return false;
        auto x=a.rotation->pivot(),y=b.rotation->pivot();
        if(x.axis!=y.axis || x.sign!=y.sign || !(x.pivot==y.pivot))return false;
        // These are fragments of the same lattice transform. Disjoint local
        // voxels cannot geometrically overlap, even if their AABBs do.
        const auto* smaller=&a.body.cells();const auto* larger=&b.body.cells();
        if(smaller->size()>larger->size())std::swap(smaller,larger);
        for(const auto& [p,v]:*smaller){(void)v;if(larger->contains(p))return false;}
        compatible_pairs[a.id].insert(b.id);return true;
    };
    auto record_occupied=[&](Vec3 q,const StoredBody& b) {
        auto& ids=occupied[q];
        for(auto id:ids)if(id!=b.id && !compatible(*by_id.at(id),b))throw std::runtime_error("Bodies overlap");
        if(std::find(ids.begin(),ids.end(),b.id)==ids.end())ids.push_back(b.id);
    };
    std::unordered_map<Vec3,Chunk,Vec3Hash> chunks;
    auto solid=[&](Vec3 p) {
        auto a=address_of(p);auto it=chunks.find(a.chunk);
        if(it==chunks.end())it=chunks.emplace(a.chunk,world_.chunk(a.chunk)).first;
        auto v=it->second[index(a.x,a.y,a.z)];
        return v!=air && v!=water;
    };
    for(const auto& b:bodies_) {
        if(b.rigid6d) {
            const auto& st=*b.rigid6d;
            const Mat3d rot=st.orient.to_mat3();
            for(auto q:body_occupancy(b)) {
                if(valid_voxel_position(q) && !solid(q))occupancy.insert(q);
            }
            for(const auto& [p,v]:b.body.cells()) {
                const Vec3d cw=st.com_pos+rot.mul(Vec3d{double(p.x)+0.5,double(p.y)+0.5,double(p.z)+0.5}-st.local_com);
                const Vec3 q{static_cast<std::int64_t>(std::floor(cw.x)),static_cast<std::int64_t>(std::floor(cw.y)),static_cast<std::int64_t>(std::floor(cw.z))};
                if(valid_voxel_position(q) && !solid(q)) {
                    occupancy.insert(q);
                    overlay.try_emplace(q,v);
                }
            }
            continue;
        }
        if(b.rotation) {
            auto pivot=b.rotation->pivot();double angle=b.rotation->angle();
            for(auto q:body_occupancy(b)) {
                if(solid(q))throw std::runtime_error("Rotated body overlaps terrain");
                record_occupied(q,b);
            }
            double c=std::cos(angle),s=std::sin(angle);auto origin=b.body.origin();
            for(auto [p,v]:b.body.cells()) {
                double h=double((pivot.axis==0?p.x:p.z)-(pivot.axis==0?pivot.pivot.x:pivot.pivot.z))+.5;
                double y=double(p.y-pivot.pivot.y)+.5;
                auto hcell=static_cast<std::int64_t>(std::floor(h*c-y*s));
                auto ycell=static_cast<std::int64_t>(std::floor(h*s+y*c));
                Vec3 q=pivot.axis==0?Vec3{origin.x+pivot.pivot.x+hcell,origin.y+pivot.pivot.y+ycell,origin.z+p.z}
                                       :Vec3{origin.x+p.x,origin.y+pivot.pivot.y+ycell,origin.z+pivot.pivot.z+hcell};
                // The legacy overlay is only an approximation; rotated worlds
                // cannot be accessed by legacy clients. Duplicate centres are
                // harmless because the authoritative geometry remains separate.
                if(valid_voxel_position(q) && !solid(q))overlay.emplace(q,v);
            }
            continue;
        }
        for(auto [p,v]:b.body.cells()) {
            auto q=world_pos(b.body,p,false);
            for(int i=0;i<(b.body.offset_y()>0?2:1);++i) {
                auto cell=q;cell.y+=i;
                if(!valid_voxel_position(cell) || solid(cell))throw std::runtime_error("Body overlaps terrain or leaves world");
                record_occupied(cell,b);
            }
            auto visible=world_pos(b.body,p,true);
            if(!valid_voxel_position(visible) || !overlay.emplace(visible,v).second)throw std::runtime_error("Body view overlaps or leaves world");
        }
    }
    occupancy.reserve(occupancy.size()+occupied.size());
    for(auto [p,id]:occupied){(void)id;occupancy.insert(p);}
    world_.set_body_overlay(overlay,occupancy);
}
std::string Scene::break_blocks(Vec3 centre,int radius,bool include_bodies) {
    if(!valid_voxel_position(centre))return "ERR range\n";
    if(radius<0 || radius>5)return "ERR radius\n";
    if(include_bodies && has_rotation())return "ERR moving\n";
    std::unordered_map<Vec3,Chunk,Vec3Hash> changed,read_cache;
    auto read=[&](Vec3 p)->Voxel {
        auto a=address_of(p);auto it=changed.find(a.chunk);if(it!=changed.end())return it->second[index(a.x,a.y,a.z)];
        auto old=read_cache.find(a.chunk);if(old==read_cache.end())old=read_cache.emplace(a.chunk,world_.chunk(a.chunk)).first;
        return old->second[index(a.x,a.y,a.z)];
    };
    auto write=[&](Vec3 p,Voxel v) {
        auto a=address_of(p);auto it=changed.find(a.chunk);
        if(it==changed.end())it=changed.emplace(a.chunk,world_.chunk(a.chunk)).first;
        it->second[index(a.x,a.y,a.z)]=v;
    };
    int removed=0;std::vector<Vec3> removed_positions;
    for(int y=-radius;y<=radius;++y)for(int z=-radius;z<=radius;++z)for(int x=-radius;x<=radius;++x) {
        if(x*x+y*y+z*z>radius*radius)continue;
        Vec3 p{centre.x+x,centre.y+y,centre.z+z};
        if(valid_voxel_position(p)){auto cur=read(p);if(cur!=air && cur!=water){write(p,air);removed_positions.push_back(p);++removed;}}
    }
    std::vector<StoredBody> next;next.reserve(bodies_.size());bool changed_bodies=false;std::uint64_t next_id=next_id_;
    std::vector<std::pair<Vec3,Voxel>> grain_cells;
    for(const auto& b:bodies_) {
        if(!include_bodies){next.push_back(b);continue;}
        std::vector<BodyCell> edits;
        for(auto [p,v]:b.body.cells()) {(void)v;if(in_brush(world_pos(b.body,p,true),centre,radius))edits.push_back({p,air});}
        if(edits.empty()){next.push_back(b);continue;}
        auto parts=b.body.edited(edits);if(!parts)return "ERR body\n";
        removed+=static_cast<int>(edits.size());changed_bodies=true;
        bool kept_parent_id=false;
        for(auto& part:*parts) {
            auto kind=classify_fragment(part,FragmentPolicy{},default_voxel_mass_grams);
            if(kind==FragmentDisposition::invalid)return "ERR body\n";
            if(physics_enabled_ && kind==FragmentDisposition::granular) {
                // This grid-based approximation snaps to the visible cell and
                // starts a fresh granular gravity step; it does not preserve
                // the old body's sub-voxel momentum.
                for(auto [p,v]:part.cells())grain_cells.emplace_back(world_pos(part,p,true),make_grain(v));
            } else {
                if(next.size()>=body_limit || (kept_parent_id && next_id==std::numeric_limits<std::uint64_t>::max()))return "ERR capacity\n";
                next.push_back({kept_parent_id?next_id++:b.id,std::move(part)});kept_parent_id=true;
            }
        }
    }
    // Validate all placements against surviving bodies and terrain before
    // publishing either the chunk edits or the replacement body snapshot.
    std::unordered_set<Vec3,Vec3Hash> body_cells;
    for(const auto& b:next)for(auto q:occupied_cells(b))body_cells.insert(q);
    for(auto [p,v]:grain_cells) {
        if(!valid_voxel_position(p) || (read(p)!=air && read(p)!=water) || body_cells.contains(p))return "ERR occupied\n";
        write(p,v);
    }
    if(next.size()>body_limit)return "ERR capacity\n";
    std::unordered_set<Vec3,Vec3Hash> extracted,examined_supported;
    if(physics_enabled_)for(auto hole:removed_positions)for(auto d:dirs) {
        // A removed block cannot have been a compressive support for a
        // component strictly below it. Hanging/tensile structures need a
        // future bond-strength solver; do not wake the supporting floor.
        if(d.y<0)continue;
        Vec3 seed{hole.x+d.x,hole.y+d.y,hole.z+d.z};
        if(!valid_voxel_position(seed) || extracted.contains(seed) || examined_supported.contains(seed) || !structural_material(read(seed)))continue;
        std::unordered_set<Vec3,Vec3Hash> examined;
        auto component=find_structure(seed,[&](Vec3 p) {
            auto v=read(p);
            if(v==sand || v==gravel || is_grain(v))return StructureCell::anchor;
            if(!structural_material(v))return StructureCell::empty;
            if(world_.is_ground_anchor(p,v))return StructureCell::anchor;
            examined.insert(p);return StructureCell::rigid;
        },VoxelBody::max_voxels);
        if(component.status!=StructureStatus::detached || component.cells.empty()) {
            examined_supported.insert(examined.begin(),examined.end());continue;
        }
        Vec3 origin=component.cells.front();std::vector<BodyCell> voxels;voxels.reserve(component.cells.size());
        for(auto p:component.cells)voxels.push_back({{p.x-origin.x,p.y-origin.y,p.z-origin.z},material_of(read(p))});
        auto body=VoxelBody::create(origin,voxels);if(!body)return "ERR body\n";
        auto disposition=classify_fragment(*body,FragmentPolicy{},default_voxel_mass_grams);
        if(disposition==FragmentDisposition::invalid)return "ERR body\n";
        const bool detach_as_grains = physics_enabled_ &&
            (rigid6d_mode_ ? should_convert_to_grains_6d(*body)
                           : (disposition==FragmentDisposition::granular || should_detach_terrain_as_grains(*body)));
        if(detach_as_grains) {
            for(auto p:component.cells){write(p,make_grain(material_of(read(p))));extracted.insert(p);}
            continue;
        }
        if(next.size()>=body_limit || next_id==std::numeric_limits<std::uint64_t>::max())return "ERR capacity\n";
        for(auto p:component.cells){write(p,air);extracted.insert(p);}
        if(physics_enabled_ && rigid6d_mode_) {
            RigidState6D st=make_initial_rigid6d(*body,&centre);
            next.push_back({next_id++,std::move(*body),std::nullopt,st});
        } else {
            next.push_back({next_id++,std::move(*body)});
        }
        changed_bodies=true;
    }
    // Disturbed loose granular blocks become active chunk grains, and breached
    // static lake/river water banks wake into the hydrostatic slumping frontier.
    std::vector<Vec3> wake_static_water;
    if(physics_enabled_) {
        for(auto hole:removed_positions) {
            for(auto d:dirs) {
                Vec3 p{hole.x+d.x,hole.y+d.y,hole.z+d.z};
                if(!valid_voxel_position(p) || body_cells.contains(p))continue;
                auto v=read(p);
                if(v==sand || v==gravel || (d.y>0 && (v==snow || v==silt))) {
                    write(p,make_grain(v));
                } else if(v==water) {
                    wake_static_water.push_back(p);
                }
            }
            for(int dz=-1;dz<=1;++dz)for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx) {
                if(dx==0 && dy==0 && dz==0)continue;
                Vec3 q{hole.x+dx,hole.y+dy,hole.z+dz};
                if(valid_voxel_position(q) && read(q)==water)wake_static_water.push_back(q);
            }
            wake_static_water.push_back(hole);
        }
    }
    std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(changed.size());for(auto& entry:changed)updates.push_back(entry);
    std::string error;
    const bool snapshot=changed_bodies || (!bodies_.empty() && !updates.empty());
    if(snapshot ? !storage_.set_scene(world_,updates,next,error) : !storage_.set_chunks(world_,updates,error))return "ERR "+(error.empty()?std::string("storage"):error)+"\n";
    if(snapshot)dirty_=false;
    for(auto wp:wake_static_water)static_water_frontier_.insert(wp);
    if(changed_bodies){bodies_=std::move(next);next_id_=next_id;refresh_entities();refresh_view();}
    if(!updates.empty() || changed_bodies)next_topple_.clear();
    return "OK "+std::to_string(removed)+"\n";
}
std::string Scene::break_entity(std::uint64_t id,std::uint64_t revision,Vec3 local,int radius) {
    if(radius<0 || radius>5)return "ERR radius\n";
    const auto* geometry=entity_geometry(id);if(!geometry)return "ERR entity\n";
    if(geometry->revision!=revision)return "ERR stale\n";
    auto it=std::find_if(bodies_.begin(),bodies_.end(),[&](const StoredBody& b){return b.id==id;});
    if(it==bodies_.end())return "ERR entity\n";
    auto origin=it->body.origin();
    if(local.x < -coordinate_limit-origin.x || local.x >= coordinate_limit-origin.x ||
       local.z < -coordinate_limit-origin.z || local.z >= coordinate_limit-origin.z ||
       local.y < -vertical_coordinate_limit-origin.y || local.y >= vertical_coordinate_limit-origin.y)return "ERR range\n";
    std::vector<BodyCell> edits;
    for(auto [p,v]:it->body.cells()) {(void)v;if(in_brush(p,local,radius))edits.push_back({p,air});}
    if(edits.empty())return "OK 0\n";
    auto parts=it->body.edited(edits);if(!parts)return "ERR body\n";
    if(it->rigid6d) {
        const RigidState6D parent_st=*it->rigid6d;
        const Mat3d parent_rot=parent_st.orient.to_mat3();
        std::vector<StoredBody> next;next.reserve(bodies_.size()+parts->size());
        for(const auto& b:bodies_)if(b.id!=id)next.push_back(b);
        auto next_id=next_id_;bool kept_parent_id=false;
        std::vector<std::pair<Vec3,Voxel>> debris;
        // Scatter a few chipped grains at the cut site
        for(const auto& ed:edits) {
            if(debris.size()>=18)break;
            auto old_it=it->body.cells().find(ed.position);
            if(old_it==it->body.cells().end())continue;
            const Voxel mv=material_of(old_it->second);
            if(is_foliage(mv) || is_soft_loose(mv)) {
                const Vec3d cw=parent_st.com_pos+parent_rot.mul(Vec3d{double(ed.position.x)+0.5,double(ed.position.y)+0.5,double(ed.position.z)+0.5}-parent_st.local_com);
                debris.emplace_back(Vec3{static_cast<std::int64_t>(std::floor(cw.x)),static_cast<std::int64_t>(std::floor(cw.y)),static_cast<std::int64_t>(std::floor(cw.z))},make_grain(mv));
            }
        }
        for(auto& part:*parts) {
            if(physics_enabled_ && should_convert_to_grains_6d(part)) {
                for(const auto& [lp,lv]:part.cells()) {
                    if(debris.size()>=512)break;
                    const Vec3d cw=parent_st.com_pos+parent_rot.mul(Vec3d{double(lp.x)+0.5,double(lp.y)+0.5,double(lp.z)+0.5}-parent_st.local_com);
                    debris.emplace_back(Vec3{static_cast<std::int64_t>(std::floor(cw.x)),static_cast<std::int64_t>(std::floor(cw.y)),static_cast<std::int64_t>(std::floor(cw.z))},make_grain(material_of(lv)));
                }
                continue;
            }
            if(next.size()>=body_limit || (kept_parent_id && next_id==std::numeric_limits<std::uint64_t>::max()))return "ERR capacity\n";
            const MassProps6D mp=MassProps6D::compute(part.cells());
            RigidState6D child_st{};
            child_st.local_com=mp.local_com;
            const Vec3d arm_world=parent_rot.mul(mp.local_com-parent_st.local_com);
            child_st.com_pos=parent_st.com_pos+arm_world;
            child_st.orient=parent_st.orient;
            child_st.lin_vel=parent_st.lin_vel+parent_st.ang_vel.cross(arm_world);
            child_st.ang_vel=parent_st.ang_vel;
            child_st.sleeping=false;
            child_st.sleep_time=0.0;
            next.push_back({kept_parent_id?next_id++:id,std::move(part),std::nullopt,child_st});
            kept_parent_id=true;
        }
        std::unordered_set<Vec3,Vec3Hash> new_occ;
        for(const auto& nb:next)for(auto q:occupied_cells(nb))new_occ.insert(q);
        std::unordered_map<Vec3,Chunk,Vec3Hash> changed;
        static constexpr std::array<Vec3,7> kProbeOffsets={Vec3{0,0,0},Vec3{0,1,0},Vec3{1,0,0},Vec3{-1,0,0},Vec3{0,0,1},Vec3{0,0,-1},Vec3{0,2,0}};
        for(const auto& [base_p,gv]:debris) {
            for(const auto& off:kProbeOffsets) {
                const Vec3 cand{base_p.x+off.x,base_p.y+off.y,base_p.z+off.z};
                if(!valid_voxel_position(cand) || new_occ.contains(cand))continue;
                auto a=address_of(cand);
                auto cit=changed.find(a.chunk);
                if(cit==changed.end())cit=changed.emplace(a.chunk,world_.chunk(a.chunk)).first;
                auto& dst=cit->second[index(a.x,a.y,a.z)];
                if(dst==air) { dst=gv; break; }
            }
        }
        std::size_t new_cks=0;
        for(const auto& [ck,_]:changed)if(!world_.has_chunk(ck))++new_cks;
        if(new_cks>world_.remaining_chunks())changed.clear();
        std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(changed.size());
        for(auto& entry:changed)updates.push_back(entry);
        std::string error;if(!storage_.set_scene(world_,updates,next,error))return "ERR "+(error.empty()?std::string("storage"):error)+"\n";
        bodies_=std::move(next);next_id_=next_id;dirty_=false;refresh_entities();refresh_view();next_topple_.clear();
        return "OK "+std::to_string(edits.size())+"\n";
    }
    if(it->rotation) {
        // Keep all fragments as independent oriented bodies. They stop at the
        // current angle rather than snapping or losing voxels to chunk grains.
        std::vector<StoredBody> next;next.reserve(bodies_.size()+parts->size());
        for(const auto& b:bodies_)if(b.id!=id)next.push_back(b);
        auto next_id=next_id_;bool first=true;
        for(auto& part:*parts) {
            if(next.size()>=body_limit || (!first && next_id==std::numeric_limits<std::uint64_t>::max()))return "ERR capacity\n";
            auto motion=RotationMotion::restore(part,it->rotation->pivot(),it->rotation->angle(),true,[](Vec3){return false;},250000);
            if(!motion)return "ERR body\n";
            next.push_back({first?id:next_id++,std::move(part),std::move(motion)});first=false;
        }
        std::string error;if(!storage_.set_scene(world_,{},next,error))return "ERR "+(error.empty()?std::string("storage"):error)+"\n";
        bodies_=std::move(next);next_id_=next_id;dirty_=false;refresh_entities();refresh_view();next_topple_.clear();
        return "OK "+std::to_string(edits.size())+"\n";
    }
    std::vector<StoredBody> next;next.reserve(bodies_.size()+parts->size());
    for(const auto& b:bodies_)if(b.id!=id)next.push_back(b);
    std::uint64_t next_id=next_id_;bool kept_parent_id=false;
    std::vector<std::pair<Vec3,Voxel>> grains;
    for(auto& part:*parts) {
        auto disposition=classify_fragment(part,FragmentPolicy{},default_voxel_mass_grams);
        if(disposition==FragmentDisposition::invalid)return "ERR body\n";
        if(physics_enabled_ && disposition==FragmentDisposition::granular) {
            for(auto [p,v]:part.cells())grains.emplace_back(world_pos(part,p,true),make_grain(v));
        } else {
            if(next.size()>=body_limit || (kept_parent_id && next_id==std::numeric_limits<std::uint64_t>::max()))return "ERR capacity\n";
            next.push_back({kept_parent_id?next_id++:id,std::move(part)});kept_parent_id=true;
        }
    }
    std::unordered_set<Vec3,Vec3Hash> occupied;
    for(const auto& b:next)for(auto q:occupied_cells(b))occupied.insert(q);
    std::unordered_map<Vec3,Chunk,Vec3Hash> changed;
    for(auto [p,v]:grains) {
        if(!valid_voxel_position(p) || occupied.contains(p))return "ERR occupied\n";
        auto a=address_of(p);auto chunk=changed.find(a.chunk);
        if(chunk==changed.end())chunk=changed.emplace(a.chunk,world_.chunk(a.chunk)).first;
        auto& dest=chunk->second[index(a.x,a.y,a.z)];if(dest!=air && dest!=water)return "ERR occupied\n";dest=v;
    }
    std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(changed.size());for(auto& entry:changed)updates.push_back(entry);
    std::string error;if(!storage_.set_scene(world_,updates,next,error))return "ERR "+(error.empty()?std::string("storage"):error)+"\n";
    bodies_=std::move(next);next_id_=next_id;dirty_=false;refresh_entities();refresh_view();next_topple_.clear();
    return "OK "+std::to_string(edits.size())+"\n";
}
bool Scene::tick(double dt,const std::function<bool(Vec3)>& external_blocked,bool angular_enabled,std::size_t max_angular_voxels) {
    if(!physics_enabled_)return false;
    if(bodies_.empty() && world_.grains().empty() && world_.waters().empty() && static_water_frontier_.empty())return false;
    if((rigid6d_mode_ || has_rigid6d()) && !bodies_.empty())upgrade_bodies_to_rigid6d();
    if(!body_dynamics_.empty()) {
        for(auto it=body_dynamics_.begin();it!=body_dynamics_.end();) {
            const auto id=it->first;
            if(std::none_of(bodies_.begin(),bodies_.end(),[id](const StoredBody& sb){return sb.id==id;}))it=body_dynamics_.erase(it);
            else ++it;
        }
    }
    bool moved=false,geometry_changed=false;
    std::unordered_map<Vec3,Chunk,Vec3Hash> collision_chunks;
    auto terrain=[&](Vec3 p) {
        auto a=address_of(p);auto it=collision_chunks.find(a.chunk);
        if(it==collision_chunks.end())it=collision_chunks.emplace(a.chunk,world_.chunk(a.chunk)).first;
        auto v=it->second[index(a.x,a.y,a.z)];
        return v!=air && v!=water;
    };
    auto read_raw_terrain=[&](Vec3 p)->Voxel {
        if(!valid_voxel_position(p))return stone;
        auto a=address_of(p);auto it=collision_chunks.find(a.chunk);
        if(it==collision_chunks.end())it=collision_chunks.emplace(a.chunk,world_.chunk(a.chunk)).first;
        return it->second[index(a.x,a.y,a.z)];
    };

    if((rigid6d_mode_ || has_rigid6d()) && !bodies_.empty()) {
        std::vector<RigidBodySlot6D> slots;
        slots.reserve(bodies_.size());
        for(auto& b:bodies_) {
            const auto& col=body_collider_6d(b);
            slots.push_back({b.id,&b.body.cells(),&col,&(*b.rigid6d)});
        }
        std::vector<RigidStepImpact6D> impacts;
        if(step_rigid6d_simulation(slots,player_actors_,read_raw_terrain,dt,&impacts)) {
            moved=true;
            for(const auto& b:bodies_)occupancy_cache_.erase(b.id);
        }
        // High-energy 6-DOF terrain slam: shed outer leaves & thin twigs at the impact zone into CA grains!
        for(const auto& imp:impacts) {
            if(!imp.hit_terrain || imp.normal_speed<38.0)continue;
            auto bit=std::find_if(bodies_.begin(),bodies_.end(),[&](const StoredBody& sb){return sb.id==imp.body_id;});
            if(bit==bodies_.end() || !bit->rigid6d || bit->body.cells().size()<40)continue;
            const auto& col=body_collider_6d(*bit);
            const std::uint64_t avail_e=static_cast<std::uint64_t>(col.mass.mass_kg*1000.0*(imp.normal_speed/34.0)*(imp.normal_speed/34.0)*0.30);
            const std::uint64_t spent=impact_energy_spent_[imp.body_id];
            if(avail_e<=spent+180)continue;
            const std::uint64_t budget=std::min<std::uint64_t>(avail_e-spent,18000);

            const RigidState6D parent_st=*bit->rigid6d;
            const Mat3d parent_rot=parent_st.orient.to_mat3();
            struct cand6d { Vec3 lp; Voxel lv; std::uint64_t cost; double dist2; };
            std::vector<cand6d> cands;
            for(const auto& pr:col.proxies) {
                const Vec3d wp=parent_st.com_pos+parent_rot.mul(pr.local_offset);
                const double d2=(wp-imp.contact_world).norm_sq();
                if(d2>36.0)continue;
                const auto cost=body_voxel_self_fracture_cost(bit->body,pr.cell,pr.material,imp.normal_speed>=58.0);
                if(cost>0)cands.push_back({pr.cell,pr.material,cost,d2});
            }
            if(cands.empty())continue;
            std::sort(cands.begin(),cands.end(),[](const cand6d& a,const cand6d& b){
                if(a.cost!=b.cost)return a.cost<b.cost;
                return a.dist2<b.dist2;
            });
            std::vector<BodyCell> edits;
            std::vector<std::pair<Vec3,Voxel>> debris;
            std::uint64_t used_e=0;
            const std::size_t max_br=std::min<std::size_t>(48,bit->body.cells().size()-1);
            for(const auto& c:cands) {
                if(edits.size()>=max_br || used_e+c.cost>budget)continue;
                edits.push_back({c.lp,air});
                used_e+=c.cost;
                const Vec3d cw=parent_st.com_pos+parent_rot.mul(Vec3d{double(c.lp.x)+0.5,double(c.lp.y)+0.5,double(c.lp.z)+0.5}-parent_st.local_com);
                debris.emplace_back(Vec3{static_cast<std::int64_t>(std::floor(cw.x)),static_cast<std::int64_t>(std::floor(cw.y)),static_cast<std::int64_t>(std::floor(cw.z))},make_grain(material_of(c.lv)));
            }
            if(edits.empty())continue;
            auto parts=bit->body.edited(edits);
            if(!parts)continue;
            impact_energy_spent_[imp.body_id]=spent+used_e;
            std::vector<StoredBody> next_bodies;
            next_bodies.reserve(bodies_.size()+parts->size());
            for(const auto& ob:bodies_)if(ob.id!=imp.body_id)next_bodies.push_back(ob);
            auto next_id=next_id_;bool kept_parent=false;
            bool capacity_ok=true;
            for(auto& part:*parts) {
                if(should_convert_to_grains_6d(part)) {
                    for(const auto& [lp,lv]:part.cells()) {
                        if(debris.size()>=384)break;
                        const Vec3d cw=parent_st.com_pos+parent_rot.mul(Vec3d{double(lp.x)+0.5,double(lp.y)+0.5,double(lp.z)+0.5}-parent_st.local_com);
                        debris.emplace_back(Vec3{static_cast<std::int64_t>(std::floor(cw.x)),static_cast<std::int64_t>(std::floor(cw.y)),static_cast<std::int64_t>(std::floor(cw.z))},make_grain(material_of(lv)));
                    }
                    continue;
                }
                if(next_bodies.size()>=body_limit || (kept_parent && next_id==std::numeric_limits<std::uint64_t>::max())) {capacity_ok=false;break;}
                const MassProps6D mp=MassProps6D::compute(part.cells());
                RigidState6D cst{};
                cst.local_com=mp.local_com;
                const Vec3d arm_w=parent_rot.mul(mp.local_com-parent_st.local_com);
                cst.com_pos=parent_st.com_pos+arm_w;
                cst.orient=parent_st.orient;
                cst.lin_vel=parent_st.lin_vel+parent_st.ang_vel.cross(arm_w);
                cst.ang_vel=parent_st.ang_vel;
                next_bodies.push_back({kept_parent?next_id++:imp.body_id,std::move(part),std::nullopt,cst});
                kept_parent=true;
            }
            if(!capacity_ok)continue;
            std::unordered_set<Vec3,Vec3Hash> new_occ;
            for(const auto& nb:next_bodies)for(auto q:occupied_cells(nb))new_occ.insert(q);
            std::unordered_map<Vec3,Chunk,Vec3Hash> d_changed;
            static constexpr std::array<Vec3,6> kProbes={Vec3{0,0,0},Vec3{0,1,0},Vec3{1,0,0},Vec3{-1,0,0},Vec3{0,0,1},Vec3{0,0,-1}};
            for(const auto& [bp,gv]:debris) {
                for(const auto& off:kProbes) {
                    const Vec3 cand{bp.x+off.x,bp.y+off.y,bp.z+off.z};
                    if(!valid_voxel_position(cand) || new_occ.contains(cand) || external_blocked(cand))continue;
                    auto a=address_of(cand);
                    auto cit=d_changed.find(a.chunk);
                    if(cit==d_changed.end())cit=d_changed.emplace(a.chunk,world_.chunk(a.chunk)).first;
                    auto& dst=cit->second[index(a.x,a.y,a.z)];
                    if(dst==air) { dst=gv; break; }
                }
            }
            std::size_t new_cks=0;
            for(const auto& [ck,_]:d_changed)if(!world_.has_chunk(ck))++new_cks;
            if(new_cks<=world_.remaining_chunks()) {
                std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(d_changed.size());
                for(auto& e:d_changed)updates.push_back(e);
                std::string error;
                if(storage_.set_scene(world_,updates,next_bodies,error)) {
                    bodies_=std::move(next_bodies);
                    next_id_=next_id;
                    occupancy_cache_.clear();
                    refresh_entities();
                    dirty_=false;
                    moved=true;
                    break;
                } else if(storage_.poisoned()) {
                    throw std::runtime_error("6-DOF impact fracture transaction failed: "+error);
                }
            }
        }
        if(moved){dirty_=true;refresh_view();}
    } else {
    std::unordered_map<Vec3,std::vector<std::uint64_t>,Vec3Hash> occupied;
    auto record=[&](Vec3 q,std::uint64_t id) {auto& ids=occupied[q];if(std::find(ids.begin(),ids.end(),id)==ids.end())ids.push_back(id);};
    auto add_body=[&](const StoredBody& b) {for(auto q:body_occupancy(b))record(q,b.id);};
    for(const auto& b:bodies_)add_body(b);
    auto apply_impact_fracture=[&](const std::vector<Vec3>& broken_cells,
                                   const std::unordered_set<Vec3,Vec3Hash>& grain_forbidden,
                                   const std::unordered_set<Vec3,Vec3Hash>& body_forbidden,
                                   int swing_axis, int swing_sign) -> bool {
        if(broken_cells.empty())return false;
        std::unordered_map<Vec3,Chunk,Vec3Hash> imp_changed,imp_cache;
        auto read_imp=[&](Vec3 p)->Voxel {
            auto a=address_of(p);auto it=imp_changed.find(a.chunk);if(it!=imp_changed.end())return it->second[index(a.x,a.y,a.z)];
            auto old=imp_cache.find(a.chunk);if(old==imp_cache.end())old=imp_cache.emplace(a.chunk,world_.chunk(a.chunk)).first;
            return old->second[index(a.x,a.y,a.z)];
        };
        auto write_imp=[&](Vec3 p,Voxel v) {
            auto a=address_of(p);auto it=imp_changed.find(a.chunk);
            if(it==imp_changed.end())it=imp_changed.emplace(a.chunk,world_.chunk(a.chunk)).first;
            it->second[index(a.x,a.y,a.z)]=v;
        };
        std::vector<Vec3> all_holes;
        all_holes.reserve(broken_cells.size()+8);
        for(Vec3 q:broken_cells) {
            if(!valid_voxel_position(q))continue;
            const Voxel rv=read_imp(q);
            if(rv==air || rv==water || is_water(rv))continue;
            const Voxel mv=material_of(rv);
            write_imp(q,air);
            all_holes.push_back(q);
            // Scatter a portion of shattered foliage/bark/snow into nearby free cells as CA debris.
            if(is_foliage(mv) || mv==snow || is_wood_or_bark(mv) || mv==ice) {
                for(auto d:dirs) {
                    if(d.y>0)continue;
                    const Vec3 sp{q.x+d.x,q.y+d.y,q.z+d.z};
                    if(!valid_voxel_position(sp) || grain_forbidden.contains(sp) || external_blocked(sp))continue;
                    if(read_imp(sp)==air) { write_imp(sp,make_grain(mv)); break; }
                }
            }
        }
        if(all_holes.empty())return false;

        // If a swinging tree sheared across another tree's trunk, also notch 1-2 wood cells on the
        // downstream (+swing_sign) side of the cut so the felled tree leans in the impact direction.
        if(swing_axis==0 || swing_axis==2) {
            const Vec3 push_d = (swing_axis==0) ? Vec3{swing_sign,0,0} : Vec3{0,0,swing_sign};
            std::size_t notched=0;
            for(std::size_t hi=0;hi<all_holes.size() && notched<4;++hi) {
                const Vec3 q=all_holes[hi];
                for(int dy=-1;dy<=0 && notched<4;++dy) {
                    const Vec3 nq{q.x+push_d.x,q.y+dy,q.z+push_d.z};
                    if(!valid_voxel_position(nq) || body_forbidden.contains(nq))continue;
                    const Voxel nrv=read_imp(nq);
                    if(is_wood_or_bark(material_of(nrv)) && !world_.is_ground_anchor(nq,nrv)) {
                        write_imp(nq,air);
                        all_holes.push_back(nq);
                        ++notched;
                    }
                }
            }
        }

        std::vector<StoredBody> next_bodies=bodies_;
        std::uint64_t next_id=next_id_;
        std::unordered_set<Vec3,Vec3Hash> extracted,examined_sup;
        for(Vec3 hole:all_holes)for(auto d:dirs) {
            if(d.y<0)continue;
            const Vec3 seed{hole.x+d.x,hole.y+d.y,hole.z+d.z};
            if(!valid_voxel_position(seed) || extracted.contains(seed) || examined_sup.contains(seed) || !structural_material(read_imp(seed)))continue;
            std::unordered_set<Vec3,Vec3Hash> examined;
            auto component=find_structure(seed,[&](Vec3 p) {
                auto v=read_imp(p);
                if(v==sand || v==gravel || is_grain(v))return StructureCell::anchor;
                if(!structural_material(v))return StructureCell::empty;
                if(world_.is_ground_anchor(p,v))return StructureCell::anchor;
                examined.insert(p);return StructureCell::rigid;
            },VoxelBody::max_voxels);
            if(component.status!=StructureStatus::detached || component.cells.empty()) {
                examined_sup.insert(examined.begin(),examined.end());continue;
            }
            Vec3 origin=component.cells.front();std::vector<BodyCell> voxels;voxels.reserve(component.cells.size());
            bool overlaps_body=false;
            for(auto p:component.cells) {
                if(body_forbidden.contains(p))overlaps_body=true;
                voxels.push_back({{p.x-origin.x,p.y-origin.y,p.z-origin.z},material_of(read_imp(p))});
            }
            auto part_body=VoxelBody::create(origin,voxels);
            if(!part_body)continue;
            if(overlaps_body || should_detach_terrain_as_grains(*part_body)) {
                for(auto p:component.cells) {
                    const Voxel mv=material_of(read_imp(p));
                    write_imp(p,grain_forbidden.contains(p)?Voxel(air):make_grain(mv));
                    extracted.insert(p);
                }
                continue;
            }
            if(next_bodies.size()>=body_limit || next_id==std::numeric_limits<std::uint64_t>::max())continue;
            for(auto p:component.cells){write_imp(p,air);extracted.insert(p);}
            next_bodies.push_back({next_id++,std::move(*part_body)});
        }
        for(Vec3 hole:all_holes) {
            const Vec3 above{hole.x,hole.y+1,hole.z};
            if(valid_voxel_position(above) && !body_forbidden.contains(above)) {
                const Voxel av=read_imp(above);
                if(is_soft_loose(av))write_imp(above,make_grain(av));
            }
            for(auto d:dirs) {
                const Vec3 nb{hole.x+d.x,hole.y+d.y,hole.z+d.z};
                if(valid_voxel_position(nb) && read_imp(nb)==water)static_water_frontier_.insert(nb);
            }
            static_water_frontier_.insert(hole);
        }
        std::size_t new_chunks=0;
        for(const auto& [ck,_]:imp_changed)if(!world_.has_chunk(ck))++new_chunks;
        if(new_chunks>world_.remaining_chunks())return false;
        std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(imp_changed.size());
        for(auto& e:imp_changed)updates.push_back(e);
        std::string error;
        if(!storage_.set_scene(world_,updates,next_bodies,error)) {
            if(storage_.poisoned())throw std::runtime_error("Impact fracture transaction failed: "+error);
            return false;
        }
        bodies_=std::move(next_bodies);
        next_id_=next_id;
        collision_chunks.clear();
        occupied.clear();
        refresh_entities();
        for(const auto& sb:bodies_)add_body(sb);
        dirty_=false;
        refresh_view();
        next_topple_.clear();
        return true;
    };

    auto rotated_cell_world=[](Vec3 origin,const RotationPivot& piv,double angle,Vec3 lp)->Vec3 {
        const double edge=static_cast<double>(piv.axis==0?piv.pivot.x:piv.pivot.z);
        const double py=static_cast<double>(piv.pivot.y);
        const double c=std::cos(angle), s=std::sin(angle);
        const double u0=(static_cast<double>(piv.axis==0?lp.x:lp.z)+0.5)-edge;
        const double v0=(static_cast<double>(lp.y)+0.5)-py;
        const double ur=edge+(u0*c-v0*s);
        const double vr=py+(u0*s+v0*c);
        const auto uh=static_cast<std::int64_t>(std::floor(ur));
        const auto vy=static_cast<std::int64_t>(std::floor(vr));
        return (piv.axis==0)
            ? Vec3{origin.x+uh,origin.y+vy,origin.z+lp.z}
            : Vec3{origin.x+lp.x,origin.y+vy,origin.z+uh};
    };

    auto shatter_impacting_body=[&](std::uint64_t body_id,std::uint64_t energy_budget,bool severe_vertical,const std::function<bool(Vec3)>& contact_local)->bool {
        if(energy_budget<120)return false;
        auto it=std::find_if(bodies_.begin(),bodies_.end(),[&](const StoredBody& sb){return sb.id==body_id;});
        if(it==bodies_.end() || it->body.cells().size()<4)return false;
        struct SelfCand { Vec3 lp; Voxel lv; std::uint64_t cost; };
        std::vector<SelfCand> cands;
        for(const auto& [lp,lv]:it->body.cells()) {
            if(!contact_local(lp))continue;
            const auto cost=body_voxel_self_fracture_cost(it->body,lp,lv,severe_vertical);
            if(cost>0)cands.push_back({lp,lv,cost});
        }
        if(cands.empty())return false;
        std::sort(cands.begin(),cands.end(),[](const SelfCand& a,const SelfCand& b){
            if(a.cost!=b.cost)return a.cost<b.cost;
            if(a.lp.y!=b.lp.y)return a.lp.y<b.lp.y;
            if(a.lp.z!=b.lp.z)return a.lp.z<b.lp.z;
            return a.lp.x<b.lp.x;
        });
        std::vector<BodyCell> edits;
        std::vector<std::pair<Vec3,Voxel>> debris;
        std::uint64_t used=0;
        const std::size_t max_break=std::min<std::size_t>(64,it->body.cells().size()-1);
        for(const auto& sc:cands) {
            if(edits.size()>=max_break || used+sc.cost>energy_budget)continue;
            edits.push_back({sc.lp,air});
            used+=sc.cost;
            if(debris.size()<32) {
                const Vec3 wp=it->rotation
                    ? rotated_cell_world(it->body.origin(),it->rotation->pivot(),it->rotation->angle(),sc.lp)
                    : Vec3{it->body.origin().x+sc.lp.x,it->body.origin().y+sc.lp.y,it->body.origin().z+sc.lp.z};
                debris.emplace_back(wp,make_grain(sc.lv));
            }
        }
        if(edits.empty())return false;
        auto parts=it->body.edited(edits);
        if(!parts)return false;
        std::vector<StoredBody> next_bodies;
        next_bodies.reserve(bodies_.size()+parts->size());
        for(const auto& ob:bodies_)if(ob.id!=body_id)next_bodies.push_back(ob);
        auto next_id=next_id_;
        bool kept_parent=false;
        const bool had_rot=it->rotation.has_value();
        const RotationPivot saved_piv=had_rot?it->rotation->pivot():RotationPivot{};
        const double saved_ang=had_rot?it->rotation->angle():0.0;
        const Vec3 parent_orig=it->body.origin();
        for(auto& part:*parts) {
            bool as_grains=false;
            if(had_rot) {
                bool only_foliage=true;
                for(const auto& [pp,pv]:part.cells()){(void)pp;if(!is_foliage(pv)){only_foliage=false;break;}}
                if(part.cells().size()<=4 || (only_foliage && part.cells().size()<=24))as_grains=true;
            } else {
                as_grains=(classify_fragment(part,FragmentPolicy{},default_voxel_mass_grams)==FragmentDisposition::granular);
            }
            if(as_grains) {
                const Vec3 p_orig=part.origin();
                for(const auto& [pp,pv]:part.cells()) {
                    if(debris.size()>=96)break;
                    const Vec3 rel_parent{p_orig.x-parent_orig.x+pp.x,p_orig.y-parent_orig.y+pp.y,p_orig.z-parent_orig.z+pp.z};
                    const Vec3 wp=had_rot
                        ? rotated_cell_world(parent_orig,saved_piv,saved_ang,rel_parent)
                        : Vec3{p_orig.x+pp.x,p_orig.y+pp.y,p_orig.z+pp.z};
                    debris.emplace_back(wp,make_grain(pv));
                }
                continue;
            }
            if(next_bodies.size()>=body_limit || (kept_parent && next_id==std::numeric_limits<std::uint64_t>::max()))return false;
            const std::uint64_t nid=kept_parent?next_id++:body_id;
            kept_parent=true;
            if(had_rot) {
                // Recompute pivot relative to rebased fragment origin so rotation geometry stays continuous!
                RotationPivot part_piv=saved_piv;
                part_piv.pivot.x+=parent_orig.x-part.origin().x;
                part_piv.pivot.y+=parent_orig.y-part.origin().y;
                part_piv.pivot.z+=parent_orig.z-part.origin().z;
                auto mot=RotationMotion::restore(part,part_piv,saved_ang,true,[](Vec3){return false;},250000);
                if(!mot)return false;
                next_bodies.push_back({nid,std::move(part),std::move(mot)});
            } else {
                next_bodies.push_back({nid,std::move(part)});
            }
        }
        std::unordered_set<Vec3,Vec3Hash> new_occ;
        for(const auto& nb:next_bodies) {
            if(nb.rotation) {
                std::vector<Vec3> rocc;
                if(nb.body.sweep_rotation(nb.rotation->pivot(),nb.rotation->angle(),nb.rotation->angle(),[](Vec3){return false;},250000,&rocc)==RotationCheck::clear)
                    for(auto q:rocc)new_occ.insert(q);
            } else {
                for(const auto& [pp,_]:nb.body.cells())new_occ.insert({nb.body.origin().x+pp.x,nb.body.origin().y+pp.y,nb.body.origin().z+pp.z});
            }
        }
        std::unordered_map<Vec3,Chunk,Vec3Hash> d_changed;
        for(const auto& [wp,gv]:debris) {
            if(!valid_voxel_position(wp) || new_occ.contains(wp) || external_blocked(wp))continue;
            auto a=address_of(wp);
            auto cit=d_changed.find(a.chunk);
            if(cit==d_changed.end())cit=d_changed.emplace(a.chunk,world_.chunk(a.chunk)).first;
            auto& dst=cit->second[index(a.x,a.y,a.z)];
            if(dst==air)dst=gv;
        }
        std::size_t new_cks=0;
        for(const auto& [ck,_]:d_changed)if(!world_.has_chunk(ck))++new_cks;
        if(new_cks>world_.remaining_chunks())return false;
        std::vector<std::pair<Vec3,Chunk>> updates;
        updates.reserve(d_changed.size());
        for(auto& e:d_changed)updates.push_back(e);
        std::string error;
        if(!storage_.set_scene(world_,updates,next_bodies,error)) {
            if(storage_.poisoned())throw std::runtime_error("Self fracture transaction failed: "+error);
            return false;
        }
        bodies_=std::move(next_bodies);
        next_id_=next_id;
        collision_chunks.clear();
        occupied.clear();
        occupancy_cache_.clear();
        refresh_entities();
        for(const auto& sb:bodies_)add_body(sb);
        dirty_=false;
        refresh_view();
        next_topple_.clear();
        return true;
    };

    const double step_dt=std::clamp(std::isfinite(dt)?dt:0.0,0.0,0.05);
    std::vector<bool> supported;supported.reserve(bodies_.size());
    std::vector<double> landing_speeds(bodies_.size(),0.0);
    for(std::size_t bi=0;bi<bodies_.size();++bi) {
        auto& b=bodies_[bi];
        auto blocked=[&](Vec3 p){auto it=occupied.find(p);return terrain(p) || external_blocked(p) || (it!=occupied.end() && std::any_of(it->second.begin(),it->second.end(),[&](auto id){return id!=b.id;}));};
        if(b.rotation) {
            // Check whether ANY occupied voxel of the tilted body has vertical support below it.
            // If completely unsupported in mid-air (e.g. chopped upper half of a leaning trunk),
            // accelerate downward in integer origin.y steps (keeping offset_y == 0 for v10/v11 replicas!).
            const auto& cur_occ=body_occupancy(b);
            bool has_vertical_support=false;
            for(Vec3 q:cur_occ) {
                const Vec3 below{q.x,q.y-1,q.z};
                if(!valid_voxel_position(below) || blocked(below)) {has_vertical_support=true;break;}
            }
            auto& dyn=body_dynamics_[b.id];
            if(!has_vertical_support && step_dt>0.0) {
                const double v0=dyn.tilted_vy;
                dyn.tilted_vy=std::max(-VoxelBody::fall_terminal_speed,v0-VoxelBody::fall_gravity*step_dt);
                dyn.tilted_fall_accum+=-(v0+dyn.tilted_vy)*0.5*step_dt;
                int dropped_steps=0;
                bool hit_ground=false;
                while(dyn.tilted_fall_accum>=1.0 && dropped_steps<8) {
                    const auto& occ_now=body_occupancy(b);
                    bool can_drop=true;
                    for(Vec3 q:occ_now) {
                        const Vec3 below{q.x,q.y-1,q.z};
                        if(!valid_voxel_position(below) || blocked(below)) {can_drop=false;break;}
                    }
                    if(!can_drop) {hit_ground=true;break;}
                    std::vector<BodyCell> shifted;shifted.reserve(b.body.cells().size());
                    for(const auto& [lp,lv]:b.body.cells())shifted.push_back({lp,lv});
                    const Vec3 new_orig{b.body.origin().x,b.body.origin().y-1,b.body.origin().z};
                    auto moved_body=VoxelBody::create(new_orig,shifted);
                    if(!moved_body) {hit_ground=true;break;}
                    auto moved_rot=RotationMotion::restore(*moved_body,b.rotation->pivot(),b.rotation->angle(),false,[](Vec3){return false;},250000);
                    if(!moved_rot) {hit_ground=true;break;}
                    b.body=std::move(*moved_body);
                    b.rotation=std::move(*moved_rot);
                    occupancy_cache_.erase(b.id);
                    add_body(b);
                    dyn.tilted_fall_accum-=1.0;
                    ++dropped_steps;
                    moved=true;
                }
                if(hit_ground) {
                    landing_speeds[bi]=std::abs(dyn.tilted_vy);
                    dyn.tilted_vy=0.0;
                    dyn.tilted_fall_accum=0.0;
                    has_vertical_support=true;
                    if(b.rotation->stopped()) {
                        if(auto unstopped=RotationMotion::restore(b.body,b.rotation->pivot(),b.rotation->angle(),false,[](Vec3){return false;},250000)) {
                            b.rotation=std::move(unstopped);
                            moved=true;
                        }
                    }
                }
            } else if(has_vertical_support) {
                if(dyn.tilted_vy<-1e-6)landing_speeds[bi]=std::abs(dyn.tilted_vy);
                dyn.tilted_vy=0.0;
                dyn.tilted_fall_accum=0.0;
            }
            supported.push_back(false);
            continue;
        }
        auto old_origin=b.body.origin();auto old_offset=b.body.offset_y(),old_speed=b.body.velocity_y();
        double impact_speed=0;
        supported.push_back(b.body.fall(dt,blocked,&impact_speed));
        landing_speeds[bi]=impact_speed;
        if(!supported.back() || !(old_origin==b.body.origin()) || old_offset!=b.body.offset_y())pending_impacts_.erase(b.id);
        if(supported.back() && b.body.cells().size()>1 && impact_speed>0) {
            const auto factor=impact_load_multiplier(impact_speed);
            if(factor>1000) {auto& pending=pending_impacts_[b.id];pending=std::max(pending,factor);next_load_check_.erase(b.id);}
        }
        if(!(old_origin==b.body.origin()) || old_offset!=b.body.offset_y() || old_speed!=b.body.velocity_y()) {
            moved=true;
            // Conservative broad phase retains old and new positions until next tick.
            add_body(b);
        }
    }
    // Vertical crush of fragile world voxels (leaves, snow, ice, thin branches) OR self-shatter
    // of the falling body itself when it slams onto solid ground from substantial height!
    for(std::size_t bi=0;bi<bodies_.size();++bi) {
        if(landing_speeds[bi]<32.0 || bodies_[bi].body.cells().size()<8)continue;
        if(!bodies_[bi].rotation && !supported[bi])continue;
        const std::uint64_t active_id=bodies_[bi].id;
        const double imp_v=landing_speeds[bi];
        std::uint64_t body_mass=0;
        for(const auto& [lp,lv]:bodies_[bi].body.cells())body_mass+=default_voxel_mass_grams(lv);
        if(body_mass<6000)continue;
        const std::uint64_t avail_e=static_cast<std::uint64_t>(double(body_mass)*(imp_v/32.0)*(imp_v/32.0)*0.40);
        if(!bodies_[bi].rotation) {
            const Vec3 orig=bodies_[bi].body.origin();
            std::unordered_set<Vec3,Vec3Hash> under_seen;
            std::vector<Vec3> crush_targets;
            std::uint64_t sum_cost=0;
            bool blocked_by_solid=false;
            for(const auto& [lp,_]:bodies_[bi].body.cells()) {
                if(bodies_[bi].body.cells().contains({lp.x,lp.y-1,lp.z}))continue;
                const Vec3 below{orig.x+lp.x,orig.y+lp.y-1,orig.z+lp.z};
                if(!under_seen.insert(below).second)continue;
                auto oit=occupied.find(below);
                if(!valid_voxel_position(below) || external_blocked(below) ||
                   (oit!=occupied.end() && std::any_of(oit->second.begin(),oit->second.end(),[&](auto id){return id!=active_id;}))) {
                    blocked_by_solid=true;break;
                }
                if(!terrain(below))continue;
                const auto cost=voxel_impact_fracture_cost(world_,below,read_raw_terrain(below),read_raw_terrain);
                if(cost==0) {blocked_by_solid=true;break;}
                sum_cost+=cost;
                crush_targets.push_back(below);
            }
            if(!blocked_by_solid && !crush_targets.empty() && sum_cost<=avail_e) {
                std::unordered_set<Vec3,Vec3Hash> body_occ_only,grain_forbid;
                for(const auto& [q,_]:occupied){body_occ_only.insert(q);grain_forbid.insert(q);}
                for(Vec3 q:crush_targets)grain_forbid.insert(q);
                if(apply_impact_fracture(crush_targets,grain_forbid,body_occ_only,-1,0)) {
                    auto bit=std::find_if(bodies_.begin(),bodies_.end(),[&](const StoredBody& sb){return sb.id==active_id;});
                    if(bit!=bodies_.end()) {
                        std::vector<BodyCell> keep_cells;keep_cells.reserve(bit->body.cells().size());
                        for(auto [lp,lv]:bit->body.cells())keep_cells.push_back({lp,lv});
                        if(auto cont=VoxelBody::restore(bit->body.origin(),keep_cells,bit->body.offset_y(),-imp_v*0.55)) {
                            bit->body=std::move(*cont);
                        }
                        pending_impacts_.erase(active_id);
                    }
                    dirty_=true;
                    return true;
                }
            }
        }
        // High-speed hard ground slam (>= 55 voxels/s, ~15.5m free fall): shatter outer contact voxels of large structures/trees!
        if(angular_enabled && imp_v>=55.0 && bodies_[bi].body.cells().size()>=48) {
            std::int64_t min_ly=std::numeric_limits<std::int64_t>::max();
            for(const auto& [lp,_]:bodies_[bi].body.cells())min_ly=std::min(min_ly,lp.y);
            const auto& b_ref=bodies_[bi];
            if(shatter_impacting_body(active_id,avail_e/2,true,[&](Vec3 lp){
                if(b_ref.rotation) {
                    const Vec3 wp=rotated_cell_world(b_ref.body.origin(),b_ref.rotation->pivot(),b_ref.rotation->angle(),lp);
                    return terrain({wp.x,wp.y-1,wp.z}) || terrain(wp);
                }
                return lp.y<=min_ly+2 || !b_ref.body.cells().contains({lp.x,lp.y-1,lp.z});
            })) {
                return true;
            }
        }
        break;
    }
    // One bounded load plan per tick, round-robin across static and impact
    // work. Queued impacts do not rotate before their structural response. A
    // successful split is durable before publishing the new scene.
    for(std::size_t i=0;i<bodies_.size();++i) {
        const auto n=(load_cursor_+i)%bodies_.size();auto& b=bodies_[n];
        auto impact=pending_impacts_.find(b.id);const bool has_impact=impact!=pending_impacts_.end();
        if(!supported[n] || b.rotation || b.body.cells().size()<2 ||
           (next_load_check_.contains(b.id) && grain_tick_<next_load_check_[b.id]))continue;
        load_cursor_=(n+1)%bodies_.size();next_load_check_[b.id]=grain_tick_+20;
        auto blocked=[&](Vec3 p){auto it=occupied.find(p);return terrain(p) || external_blocked(p) ||
            (it!=occupied.end() && std::any_of(it->second.begin(),it->second.end(),[&](auto id){return id!=b.id;}));};
        const auto factor=has_impact?impact->second:1000u;
        auto effective_mass=[factor](Voxel v){return default_voxel_mass_grams(v)*factor/1000;};
        auto plan=plan_static_load(b.body,blocked,effective_mass,default_bond_strength);
        if(plan.status==LoadStatus::split && plan.components.size()<=body_limit-(bodies_.size()-1) &&
           plan.components.size()-1<=std::numeric_limits<std::uint64_t>::max()-next_id_) {
            std::vector<StoredBody> next;next.reserve(bodies_.size()-1+plan.components.size());
            for(const auto& other:bodies_)if(other.id!=b.id)next.push_back(other);
            auto new_id=next_id_;bool first=true;
            for(const auto& part:plan.components) {
                auto body=VoxelBody::restore(b.body.origin(),part,b.body.offset_y(),b.body.velocity_y());
                if(!body)throw std::runtime_error("Invalid load fragment");
                next.push_back({first?b.id:new_id++,std::move(*body)});first=false;
            }
            std::string error;if(!storage_.set_scene(world_,{},next,error))throw std::runtime_error("Load fracture transaction failed: "+error);
            bodies_=std::move(next);next_id_=new_id;dirty_=false;refresh_entities();refresh_view();
            next_topple_.clear();next_load_check_.clear();return true;
        }
        // If capacity is exhausted, keep the impact and retry later. Invalid,
        // over-budget or still-connected plans cannot currently be applied.
        if(plan.status!=LoadStatus::split)pending_impacts_.erase(b.id);
        break;
    }
    // Advance active rotations with CoM torque-driven angular acceleration, automatically unstop
    // tilted bodies whose obstacle disappeared, commit completed 90-deg turns, and start up to 1 new tip.
    bool started_new_tip=false;
    std::size_t active_rot_steps=0;
    for(std::size_t i=0;i<bodies_.size();++i) {
        const auto n=(rotation_cursor_+i)%bodies_.size();auto& b=bodies_[n];
        if(pending_impacts_.contains(b.id))continue;
        if(angular_enabled && b.body.cells().size()>max_angular_voxels)continue;
        auto blocked=[&](Vec3 p){auto it=occupied.find(p);return terrain(p) || external_blocked(p) || (it!=occupied.end() && std::any_of(it->second.begin(),it->second.end(),[&](auto id){return id!=b.id;}));};
        if(b.rotation) {
            if(!angular_enabled)continue;
            constexpr double half_pi=1.57079632679489661923;
            if(std::abs(b.rotation->angle())>=half_pi-1e-7) {
                if(auto baked=try_commit_quarter_turn(b.body,b.rotation->pivot(),blocked)) {
                    b.body=std::move(*baked);
                    b.rotation.reset();
                    body_dynamics_[b.id].omega=0.0;
                    occupancy_cache_.erase(b.id);
                    add_body(b);
                    moved=true;
                    geometry_changed=true;
                }
                continue;
            }
            if(b.rotation->stopped()) {
                // Probe slightly further along the rotation arc; if the blocking voxel was broken/cleared,
                // automatically unstop and resume falling!
                const auto piv=b.rotation->pivot();
                const double cur_a=b.rotation->angle();
                const double dir_sign=(piv.sign>0)?-1.0:1.0;
                const double probe_a=std::clamp(cur_a+dir_sign*0.008,-half_pi,half_pi);
                if(probe_a!=cur_a && b.body.sweep_rotation(piv,cur_a,probe_a,blocked,64000)==RotationCheck::clear) {
                    if(auto resumed=RotationMotion::restore(b.body,piv,cur_a,false,blocked,250000)) {
                        b.rotation=std::move(resumed);
                    } else {
                        continue;
                    }
                } else {
                    continue;
                }
            }
            if(active_rot_steps>=8)continue;
            ++active_rot_steps;
        } else {
            if(started_new_tip)continue;
            if(!supported[n] || (next_topple_.contains(b.id) && grain_tick_<next_topple_[b.id]))continue;
            rotation_cursor_=(n+1)%bodies_.size();next_topple_[b.id]=grain_tick_+20;
            started_new_tip=true;
        }
        if(angular_enabled) {
            if(!b.rotation) {
                auto pivot=b.body.tipping_pivot(blocked,default_voxel_mass_grams);
                if(pivot) {
                    b.rotation=RotationMotion::begin(b.body,*pivot,blocked,250000);
                    if(b.rotation)body_dynamics_[b.id].omega=0.28;
                }
            }
            if(b.rotation) {
                auto& dyn=body_dynamics_[b.id];
                const double alpha=compute_angular_acceleration(b.body,b.rotation->pivot(),b.rotation->angle());
                if(dyn.omega<=0.0)dyn.omega=0.35;
                dyn.omega=std::clamp(dyn.omega+alpha*step_dt,0.28,11.5);
                auto old=b.rotation->angle();auto old_stopped=b.rotation->stopped();
                auto result=b.rotation->advance(std::min(dt,.05),dyn.omega,blocked,250000);
                if(result==RotationMotion::Step::invalid)throw std::runtime_error("Invalid rotation step");
                if(b.rotation && (old!=b.rotation->angle() || old_stopped!=b.rotation->stopped())){moved=true;add_body(b);}
                if(result==RotationMotion::Step::complete) {
                    if(auto baked=try_commit_quarter_turn(b.body,b.rotation->pivot(),blocked)) {
                        b.body=std::move(*baked);
                        b.rotation.reset();
                        dyn.omega=0.0;
                        occupancy_cache_.erase(b.id);
                        add_body(b);
                        moved=true;
                        geometry_changed=true;
                    }
                } else if(result==RotationMotion::Step::limit && b.rotation->angle()==0) {
                    b.rotation.reset();
                    dyn.omega=0.0;
                } else if(b.rotation && result==RotationMotion::Step::stopped &&
                          std::abs(b.rotation->angle())<1.52 && b.body.cells().size()>=14) {
                    const double impact_omega=dyn.omega;
                    dyn.omega=0.0;
                    // Check whether the swinging body hit destructible world voxels (foliage, branches,
                    // snow, ice, or another tree's trunk) vs getting wedged in a stronger obstacle.
                    const std::uint64_t active_id=b.id;
                    const auto piv=b.rotation->pivot();
                    const double cur_a=b.rotation->angle();
                    const double dir_sign=(piv.sign>0)?-1.0:1.0;
                    const double next_a=std::clamp(cur_a+dir_sign*0.09,-1.5707963267948966,1.5707963267948966);
                    std::uint64_t body_mass=0;
                    for(const auto& [lp,lv]:b.body.cells())body_mass+=default_voxel_mass_grams(lv);
                    const std::uint64_t max_budget=static_cast<std::uint64_t>(double(body_mass)*(0.25+1.45*std::abs(std::sin(cur_a))));
                    const std::uint64_t spent=impact_energy_spent_[active_id];
                    const std::uint64_t avail=(max_budget>spent)?(max_budget-spent):0;

                    std::vector<Vec3> probe_cells;
                    if(avail>0 && next_a!=cur_a &&
                       b.body.sweep_rotation(piv,cur_a,next_a,[](Vec3){return false;},250000,&probe_cells)==RotationCheck::clear) {
                        const auto& cur_occ=body_occupancy(b);
                        std::unordered_set<Vec3,Vec3Hash> self_occ(cur_occ.begin(),cur_occ.end());
                        struct HitCand { Vec3 pos; std::uint64_t cost; };
                        std::vector<HitCand> destructible;
                        std::uint64_t total_cost=0;
                        bool hit_indestructible=false, hit_body_or_player=false;
                        for(Vec3 q:probe_cells) {
                            if(self_occ.contains(q))continue;
                            if(!valid_voxel_position(q) || external_blocked(q)) {hit_body_or_player=true;continue;}
                            auto oit=occupied.find(q);
                            if(oit!=occupied.end()) {
                                for(auto oid:oit->second)if(oid!=active_id) {
                                    hit_body_or_player=true;
                                    pending_impacts_[oid]=std::max(pending_impacts_[oid],3000u);
                                    next_load_check_.erase(oid);
                                    next_topple_.erase(oid);
                                }
                            }
                            if(!terrain(q))continue;
                            const auto cost=voxel_impact_fracture_cost(world_,q,read_raw_terrain(q),read_raw_terrain);
                            if(cost==0)hit_indestructible=true;
                            else {destructible.push_back({q,cost});total_cost+=cost;}
                        }
                        std::unordered_set<Vec3,Vec3Hash> body_occ_only;
                        std::unordered_set<Vec3,Vec3Hash> grain_forbid(probe_cells.begin(),probe_cells.end());
                        for(const auto& [q,_]:occupied){body_occ_only.insert(q);grain_forbid.insert(q);}

                        if(!hit_indestructible && !hit_body_or_player && !destructible.empty() && total_cost<=avail) {
                            std::vector<Vec3> targets;targets.reserve(destructible.size());
                            for(const auto& hc:destructible)targets.push_back(hc.pos);
                            if(apply_impact_fracture(targets,grain_forbid,body_occ_only,piv.axis,piv.sign)) {
                                impact_energy_spent_[active_id]=spent+total_cost;
                                auto bit=std::find_if(bodies_.begin(),bodies_.end(),[&](const StoredBody& sb){return sb.id==active_id;});
                                if(bit!=bodies_.end() && bit->rotation) {
                                    auto blk_after=[&](Vec3 p){
                                        auto it=occupied.find(p);
                                        return terrain(p) || external_blocked(p) ||
                                               (it!=occupied.end() && std::any_of(it->second.begin(),it->second.end(),[&](auto id){return id!=active_id;}));
                                    };
                                    if(auto resumed=RotationMotion::restore(bit->body,piv,cur_a,false,blk_after,250000)) {
                                        bit->rotation=std::move(resumed);
                                        body_dynamics_[active_id].omega=std::max(0.35,impact_omega*0.65);
                                        if(bit->rotation->angle()==0) {
                                            auto step2=bit->rotation->advance(std::min(dt,.05),body_dynamics_[active_id].omega,blk_after,250000);
                                            if(step2==RotationMotion::Step::invalid)throw std::runtime_error("Invalid rotation step");
                                            if(bit->rotation->angle()==0)bit->rotation.reset();
                                        }
                                    }
                                }
                                dirty_=true;
                                refresh_view();
                                return true;
                            }
                        } else if(!destructible.empty() && avail>=150) {
                            // Insufficient force or sturdy trunk: snap off outer leaves/twigs within remaining
                            // energy budget, then leave the falling body lodged/wedged in the obstacle!
                            std::sort(destructible.begin(),destructible.end(),[](const HitCand& a,const HitCand& b){return a.cost<b.cost;});
                            std::vector<Vec3> partial_targets;
                            std::uint64_t used_e=0;
                            for(const auto& hc:destructible) {
                                if(hc.cost<=2500 && used_e+hc.cost<=avail) {
                                    partial_targets.push_back(hc.pos);
                                    used_e+=hc.cost;
                                }
                            }
                            impact_energy_spent_[active_id]=max_budget;
                            if(!partial_targets.empty() && apply_impact_fracture(partial_targets,grain_forbid,body_occ_only,-1,0)) {
                                auto bit=std::find_if(bodies_.begin(),bodies_.end(),[&](const StoredBody& sb){return sb.id==active_id;});
                                if(bit!=bodies_.end() && bit->rotation && bit->rotation->angle()==0)bit->rotation.reset();
                                dirty_=true;
                                return true;
                            }
                        } else if(hit_indestructible && b.body.cells().size()>=48 && impact_omega>=1.1 && avail>=240) {
                            // Large tree/structure slamming into solid ground or rock: fracture its own outer
                            // ground-striking leaves and cantilevered branches into debris and separate limbs!
                            impact_energy_spent_[active_id]=max_budget;
                            const Vec3 b_orig=b.body.origin();
                            if(shatter_impacting_body(active_id,avail/2,false,[&](Vec3 lp){
                                const Vec3 wp=rotated_cell_world(b_orig,piv,next_a,lp);
                                return !valid_voxel_position(wp) || terrain(wp) || terrain({wp.x,wp.y-1,wp.z});
                            })) {
                                return true;
                            }
                        }
                    }
                    if(b.rotation && b.rotation->stopped() && b.rotation->angle()==0)b.rotation.reset();
                } else if(b.rotation && result==RotationMotion::Step::stopped) {
                    dyn.omega=0.0;
                    if(b.rotation->angle()==0)b.rotation.reset();
                }
            }
        } else if(!b.rotation && b.body.topple(blocked,default_voxel_mass_grams,250000)) {
            moved=true;geometry_changed=true;occupancy_cache_.erase(b.id);add_body(b);
            break;
        }
    }
    if(geometry_changed)refresh_entities();
    if(moved){dirty_=true;refresh_view();}
    }
    // Bound work per tick; rotate the sorted traversal so settled cells cannot
    // starve other grains. Changes are planned on a private chunk snapshot.
    std::vector<Vec3> grains(world_.grains().begin(),world_.grains().end());
    std::sort(grains.begin(),grains.end(),[](Vec3 a,Vec3 b){if(a.y!=b.y)return a.y<b.y;if(a.z!=b.z)return a.z<b.z;return a.x<b.x;});
    std::unordered_map<Vec3,Chunk,Vec3Hash> changed,cache;
    auto read=[&](Vec3 p) {
        auto a=address_of(p);auto it=changed.find(a.chunk);if(it!=changed.end())return it->second[index(a.x,a.y,a.z)];
        auto old=cache.find(a.chunk);if(old==cache.end())old=cache.emplace(a.chunk,world_.chunk(a.chunk)).first;
        return old->second[index(a.x,a.y,a.z)];
    };
    auto write=[&](Vec3 p,Voxel v) {
        auto a=address_of(p);auto it=changed.find(a.chunk);if(it==changed.end())it=changed.emplace(a.chunk,world_.chunk(a.chunk)).first;
        it->second[index(a.x,a.y,a.z)]=v;
    };
    auto free=[&](Vec3 p){auto rv=valid_voxel_position(p)?read(p):Voxel(stone);return valid_voxel_position(p) && (rv==air || rv==water) && !world_.has_body_voxel(p) && !external_blocked(p);};
    constexpr std::array<Vec3,4> lateral={Vec3{1,0,0},Vec3{0,0,1},Vec3{-1,0,0},Vec3{0,0,-1}};
    constexpr std::array<Vec3,4> diagonal={Vec3{1,0,1},Vec3{-1,0,1},Vec3{-1,0,-1},Vec3{1,0,-1}};
    const auto count=std::min<std::size_t>(grains.size(),rigid6d_mode_?std::size_t(2048):std::size_t(512));
    if(!grains.empty())grain_cursor_%=grains.size();
    for(std::size_t i=0;i<count;++i) {
        auto p=grains[(grain_cursor_+i)%grains.size()];auto value=read(p);if(!is_grain(value))continue;
        Vec3 dest{p.x,p.y-1,p.z};
        if(!free(dest)) {
            // Two same-material side neighbours provide simple cohesion.
            unsigned bonds=0;
            for(auto d:lateral) {Vec3 q{p.x+d.x,p.y,p.z+d.z};if(valid_voxel_position(q) && read(q)==value)++bonds;}
            if(bonds>=2)continue;
            bool found=false;auto start=static_cast<unsigned>((Vec3Hash{}(p)+grain_tick_)&3u);
            for(unsigned j=0;j<4;++j) {auto d=lateral[(start+j)&3u];Vec3 side{p.x+d.x,p.y,p.z+d.z};Vec3 below{side.x,side.y-1,side.z};
                if(free(side) && free(below)){dest=below;found=true;break;}}
            if(!found) {
                for(unsigned j=0;j<4;++j) {
                    auto d=diagonal[(start+j)&3u];
                    Vec3 diag_side{p.x+d.x,p.y,p.z+d.z}, diag_below{p.x+d.x,p.y-1,p.z+d.z};
                    Vec3 flank_a{p.x+d.x,p.y,p.z}, flank_b{p.x,p.y,p.z+d.z};
                    if(free(diag_side) && free(diag_below) && (free(flank_a) || free(flank_b))) {
                        dest=diag_below;found=true;break;
                    }
                }
            }
            if(!found)continue;
        }
        write(p,air);write(dest,value);
        for(auto d:dirs) {
            const Vec3 nb{p.x+d.x,p.y+d.y,p.z+d.z};
            if(valid_voxel_position(nb) && read(nb)==water)static_water_frontier_.insert(nb);
        }
        static_water_frontier_.insert(p);
        Vec3 above{p.x,p.y+1,p.z};
        if(valid_voxel_position(above)) {auto v=read(above);if(is_soft_loose(v))write(above,make_grain(v));}
    }
    if(!grains.empty())grain_cursor_=(grain_cursor_+count)%grains.size();
    ++grain_tick_;
    if(!changed.empty()) {
        std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(changed.size());for(auto& e:changed)updates.push_back(e);
        std::string error;
        if(storage_.fast_io()) {
            if(!storage_.set_chunks(world_,updates,error))throw std::runtime_error("Granular chunk write failed: "+error);
            if(!bodies_.empty())dirty_=true;
        } else {
            // The full body snapshot and granular moves share the durable journal.
            if(!storage_.set_scene(world_,updates,bodies_,error))throw std::runtime_error("Granular transaction failed: "+error);
            dirty_=false;
        }
        moved=true;
    }
    // Hydrostatic slumping & surface healing of static natural water (`water` == 25)
    // so digging in lakes/rivers/seas never leaves vertical water walls, dry trenches, or 1/8 puddle blocks.
    if(!static_water_frontier_.empty() && grain_tick_%2==0) {
        std::vector<Vec3> wfront(static_water_frontier_.begin(),static_water_frontier_.end());
        std::sort(wfront.begin(),wfront.end(),[](Vec3 a,Vec3 b){
            if(a.y!=b.y)return a.y<b.y;
            if(a.z!=b.z)return a.z<b.z;
            return a.x<b.x;
        });
        std::unordered_set<Vec3,Vec3Hash> next_frontier;
        std::unordered_map<Vec3,Chunk,Vec3Hash> sw_changed,sw_cache;
        auto sw_read=[&](Vec3 p)->Voxel {
            auto a=address_of(p);
            auto it=sw_changed.find(a.chunk);if(it!=sw_changed.end())return it->second[index(a.x,a.y,a.z)];
            auto old=sw_cache.find(a.chunk);if(old==sw_cache.end())old=sw_cache.emplace(a.chunk,world_.chunk(a.chunk)).first;
            return old->second[index(a.x,a.y,a.z)];
        };
        auto sw_write=[&](Vec3 p,Voxel v) {
            auto a=address_of(p);
            auto it=sw_changed.find(a.chunk);if(it==sw_changed.end())it=sw_changed.emplace(a.chunk,world_.chunk(a.chunk)).first;
            it->second[index(a.x,a.y,a.z)]=v;
        };
        auto sw_free_air=[&](Vec3 p)->bool {
            return valid_voxel_position(p) && sw_read(p)==air && !world_.has_body_voxel(p) && !external_blocked(p);
        };
        auto wake_around=[&](Vec3 c) {
            next_frontier.insert(c);
            for(int dz=-1;dz<=1;++dz)for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx) {
                if(dx==0 && dy==0 && dz==0)continue;
                const Vec3 q{c.x+dx,c.y+dy,c.z+dz};
                if(!valid_voxel_position(q))continue;
                const Voxel qv=sw_read(q);
                if(qv==water || qv==air)next_frontier.insert(q);
            }
        };
        std::size_t sw_moves=0;
        for(std::size_t idx=0;idx<wfront.size();++idx) {
            const Vec3 p=wfront[idx];
            if(sw_moves>=384) {
                next_frontier.insert(p);
                continue;
            }
            if(!valid_voxel_position(p))continue;
            const Voxel pv=sw_read(p);
            if(pv==air && !world_.has_body_voxel(p) && !external_blocked(p)) {
                // Heal 1-voxel surface scars resting directly atop deep lake water (`below == water`)
                // when surrounded on >=2 horizontal sides by `water` at the same level!
                const Vec3 below{p.x,p.y-1,p.z};
                const Vec3 above{p.x,p.y+1,p.z};
                if(valid_voxel_position(below) && sw_read(below)==water &&
                   (!valid_voxel_position(above) || sw_read(above)==air)) {
                    unsigned adj_w=0;
                    for(auto d:lateral) {
                        const Vec3 nb{p.x+d.x,p.y,p.z+d.z};
                        if(valid_voxel_position(nb) && sw_read(nb)==water)++adj_w;
                    }
                    if(adj_w>=2) {
                        sw_write(p,water);
                        wake_around(p);
                        ++sw_moves;
                    }
                }
                continue;
            }
            if(pv!=water)continue;
            const Vec3 below{p.x,p.y-1,p.z};
            if(sw_free_air(below)) {
                sw_write(p,air);sw_write(below,water);
                wake_around(p);wake_around(below);
                ++sw_moves;continue;
            }
            const unsigned start=static_cast<unsigned>((Vec3Hash{}(p)+grain_tick_)&3u);
            bool moved_cell=false;
            for(unsigned j=0;j<4;++j) {
                const auto d=lateral[(start+j)&3u];
                const Vec3 side{p.x+d.x,p.y,p.z+d.z};
                const Vec3 diag{side.x,side.y-1,side.z};
                if(sw_free_air(side) && sw_free_air(diag)) {
                    sw_write(p,air);sw_write(diag,water);
                    wake_around(p);wake_around(diag);
                    ++sw_moves;moved_cell=true;break;
                }
            }
            if(moved_cell)continue;
            const Vec3 above{p.x,p.y+1,p.z};
            const bool has_head=valid_voxel_position(above) && sw_read(above)==water;
            if(has_head) {
                for(unsigned j=0;j<4;++j) {
                    const auto d=lateral[(start+j)&3u];
                    const Vec3 side{p.x+d.x,p.y,p.z+d.z};
                    if(sw_free_air(side)) {
                        sw_write(p,air);sw_write(side,water);
                        wake_around(p);wake_around(side);
                        ++sw_moves;break;
                    }
                }
            }
        }
        if(!sw_changed.empty()) {
            std::size_t new_chunks=0;
            for(const auto& [c,_]:sw_changed)if(!world_.has_chunk(c))++new_chunks;
            if(new_chunks<=world_.remaining_chunks()) {
                std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(sw_changed.size());
                for(auto& e:sw_changed)updates.push_back(e);
                std::string error;
                if(storage_.fast_io()) {
                    if(!storage_.set_chunks(world_,updates,error))throw std::runtime_error("Static water chunk write failed: "+error);
                    if(!bodies_.empty())dirty_=true;
                } else {
                    if(!storage_.set_scene(world_,updates,bodies_,error))throw std::runtime_error("Static water transaction failed: "+error);
                    dirty_=false;
                }
                moved=true;
            }
            static_water_frontier_=std::move(next_frontier);
        } else {
            static_water_frontier_.clear();
        }
    }
    // Finite-volume water. Every eighth is represented in chunk data; no infinite source blocks exist.
    if(!world_.waters().empty() && grain_tick_%2==0) {
        WaterField water_field(grain_tick_/2);
        std::unordered_map<Vec3,Chunk,Vec3Hash> water_cache;
        auto read_water=[&](Vec3 p) {
            auto a=address_of(p);auto it=water_cache.find(a.chunk);
            if(it==water_cache.end())it=water_cache.emplace(a.chunk,world_.chunk(a.chunk)).first;
            return it->second[index(a.x,a.y,a.z)];
        };
        for(auto p:world_.waters())water_field.set(p,water_amount(read_water(p)));
        auto units=water_field.units();
        bool water_moved=water_field.tick([&](Vec3 p) {
            auto v=read_water(p);
            return (v!=air && !is_water(v)) || world_.has_body_voxel(p);
        });
        if(water_moved) {
            if(water_field.units()!=units)throw std::runtime_error("Water conservation failure");
            std::unordered_map<Vec3,Chunk,Vec3Hash> updates_by_chunk;
            auto write_water=[&](Vec3 p,Voxel v) {
                auto a=address_of(p);auto it=updates_by_chunk.find(a.chunk);
                if(it==updates_by_chunk.end())it=updates_by_chunk.emplace(a.chunk,world_.chunk(a.chunk)).first;
                it->second[index(a.x,a.y,a.z)]=v;
            };
            for(auto p:world_.waters()) if(water_field.get(p)!=water_amount(read_water(p)))write_water(p,air);
            for(auto [p,amount]:water_field.cells()) if(water_amount(read_water(p))!=amount)write_water(p,make_water(amount));
            // Drain adjacent static pond/river cells (material ID `water` == 25) 1-for-1 into finite 8/8 cells
            // as the breach frontier drops, so natural pools empty out instead of acting as infinite sources.
            std::uint64_t woken_units=0;
            std::size_t woken_cells=0;
            std::unordered_set<Vec3,Vec3Hash> woken_seen;
            for(const auto& [p,amount]:water_field.cells()) {
                if(amount>=7 || woken_cells>=16)continue;
                for(auto d:dirs) {
                    if(d.y<0 || woken_cells>=16)continue;
                    const Vec3 nb{p.x+d.x,p.y+d.y,p.z+d.z};
                    if(!valid_voxel_position(nb) || world_.has_body_voxel(nb) || !woken_seen.insert(nb).second)continue;
                    if(read_water(nb)==water && world_.water_units()+woken_units+8<=max_water_units) {
                        write_water(nb,make_water(8));
                        woken_units+=8;
                        ++woken_cells;
                    }
                }
            }
            std::size_t new_chunks=0;for(const auto& [c,chunk]:updates_by_chunk){(void)chunk;if(!world_.has_chunk(c))++new_chunks;}
            // Do not partially publish a flow that exceeds the world budget.
            if(new_chunks<=world_.remaining_chunks()) {
                std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(updates_by_chunk.size());for(auto& e:updates_by_chunk)updates.push_back(e);
                std::string error;
                if(storage_.fast_io()) {
                    if(!storage_.set_chunks(world_,updates,error))throw std::runtime_error("Water chunk write failed: "+error);
                    if(!bodies_.empty())dirty_=true;
                } else {
                    if(!storage_.set_scene(world_,updates,bodies_,error))throw std::runtime_error("Water transaction failed: "+error);
                    dirty_=false;
                }
                moved=true;
            }
        }
    }
    return moved;
}
bool Scene::step_player_footprint(double old_x,double old_y,double old_z,double new_x,double new_y,double new_z,bool& right_foot) {
    if(!physics_enabled_)return false;
    const double dx=new_x-old_x, dz=new_z-old_z, dy=new_y-old_y;
    const double horiz=std::hypot(dx,dz);
    if(horiz<4.0 || horiz>32.0 || std::abs(dy)>2.8)return false;

    const double ux=dx/horiz, uz=dz/horiz;
    const double rx=-uz, rz=ux;
    const double side=right_foot?1.25:-1.25;
    right_foot=!right_foot;

    // Stamp a 2x2 (20 cm x 20 cm, 10 cm deep) boot print right behind the player's current
    // [x-3..x+3, z-3..z+3] collision footprint so walking leaves a visible trail in snow.
    const double bx=new_x-ux*4.5+rx*side;
    const double bz=new_z-uz*4.5+rz*side;
    const std::int64_t x0=static_cast<std::int64_t>(std::floor(bx))-1;
    const std::int64_t z0=static_cast<std::int64_t>(std::floor(bz))-1;
    const std::int64_t base_y=static_cast<std::int64_t>(std::floor(old_y+0.15))-1;

    const std::int64_t pminx=static_cast<std::int64_t>(std::floor(new_x-3.0));
    const std::int64_t pmaxx=static_cast<std::int64_t>(std::floor(new_x+3.0));
    const std::int64_t pminz=static_cast<std::int64_t>(std::floor(new_z-3.0));
    const std::int64_t pmaxz=static_cast<std::int64_t>(std::floor(new_z+3.0));

    std::unordered_map<Vec3,Chunk,Vec3Hash> changed,cache;
    auto read_cell=[&](Vec3 p)->Voxel {
        auto a=address_of(p);auto it=changed.find(a.chunk);if(it!=changed.end())return it->second[index(a.x,a.y,a.z)];
        auto old=cache.find(a.chunk);if(old==cache.end())old=cache.emplace(a.chunk,world_.chunk(a.chunk)).first;
        return old->second[index(a.x,a.y,a.z)];
    };
    auto write_cell=[&](Vec3 p,Voxel v) {
        auto a=address_of(p);auto it=changed.find(a.chunk);
        if(it==changed.end())it=changed.emplace(a.chunk,world_.chunk(a.chunk)).first;
        it->second[index(a.x,a.y,a.z)]=v;
    };

    bool stamped=false;
    for(int oz=0;oz<2;++oz) {
        for(int ox=0;ox<2;++ox) {
            const std::int64_t fx=x0+ox, fz=z0+oz;
            if(fx>=pminx && fx<=pmaxx && fz>=pminz && fz<=pmaxz)continue;
            for(std::int64_t dy_probe=1;dy_probe>=-1;--dy_probe) {
                const Vec3 cell{fx,base_y+dy_probe,fz};
                const Vec3 above{fx,cell.y+1,fz};
                const Vec3 below{fx,cell.y-1,fz};
                if(!valid_voxel_position(cell) || !valid_voxel_position(above) || !valid_voxel_position(below))continue;
                if(world_.has_body_voxel(cell))continue;
                const Voxel cur=read_cell(cell);
                if(material_of(cur)!=snow)continue;
                if(read_cell(above)!=air)continue;
                const Voxel sup=read_cell(below);
                if(sup==air || sup==water || is_water(sup))continue;
                write_cell(cell,air);
                stamped=true;
                break;
            }
        }
    }
    if(!stamped)return false;
    std::size_t new_chunks=0;
    for(const auto& [ck,_]:changed)if(!world_.has_chunk(ck))++new_chunks;
    if(new_chunks>world_.remaining_chunks())return false;
    std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(changed.size());
    for(auto& e:changed)updates.push_back(e);
    std::string error;
    if(!bodies_.empty()) {
        if(!storage_.set_scene(world_,updates,bodies_,error))return false;
        dirty_=false;
    } else {
        if(!storage_.set_chunks(world_,updates,error))return false;
    }
    return true;
}
bool Scene::checkpoint(std::string& error) {
    if(!dirty_)return true;
    if(!storage_.set_scene(world_,{},bodies_,error))return false;
    dirty_=false;return true;
}
}
