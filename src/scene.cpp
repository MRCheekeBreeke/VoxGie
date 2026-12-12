#include "voxgie/scene.hpp"
#include "voxgie/water.hpp"
#include "voxgie/structural_load.hpp"
#include "foliage_support.hpp"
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
constexpr std::size_t body_limit=max_stored_bodies;
constexpr bool is_wood_or_bark(Voxel v) noexcept {
    return is_wood_or_bark_material(v);
}
constexpr bool is_loose_granular(Voxel v) noexcept {
    return v==sand || v==red_sand || v==gravel;
}
constexpr bool is_soft_loose(Voxel v) noexcept {
    return v==sand || v==red_sand || v==gravel || v==snow || v==silt;
}
constexpr bool is_cohesive_soil(Voxel v) noexcept {
    return v==dirt || v==loam || v==grass || v==dry_grass || v==podzol || v==peat || v==moss || v==clay;
}
constexpr Voxel soil_grain_material(Voxel v) noexcept {
    const Voxel m=material_of(v);
    return (m==grass || m==dry_grass || m==moss) ? Voxel(dirt) : m;
}
// Minimum horizontal solid neighbors required to hold an undermined soil overhang (`below == air`)
constexpr unsigned soil_overhang_min_neighbors(Voxel v) noexcept {
    const Voxel m=material_of(v);
    if(m==peat || m==moss)return 5; // always slumps when undermined
    if(m==clay)return 2;            // stiff clay holds narrow rims unless exposed on >=3 sides
    return 3;                       // dirt / grass / podzol slump on corners, edges, and ledges
}
// Minimum vertical pit wall drop (in voxels) that causes rim slumping into an excavated pit
constexpr int soil_pit_repose_drop(Voxel v) noexcept {
    const Voxel m=material_of(v);
    if(m==peat || m==moss)return 1;
    if(m==clay)return 3;
    return 2; // dirt / grass / podzol slump into pits >= 2 voxels deep
}
// Sand/gravel and already active grains use the separate granular solver;
// water is a fluid, not a bonded rigid voxel.
bool structural_material(Voxel v) {return is_solid_material(v) && !is_loose_granular(v);}

// Track faces created during one edit, indexed by endpoint so replacing a
// voxel cannot accidentally transfer newly-created damage onto a new block.
class PendingBondDamage {
public:
    void add(const std::vector<VoxelBond>& bonds) {
        for(const auto& bond:bonds)if(entries_.insert(bond).second) {
            by_voxel_[bond.first].push_back(bond);
            by_voxel_[voxel_bond_other(bond)].push_back(bond);
        }
    }
    void forget(Vec3 p) {
        auto it=by_voxel_.find(p);
        if(it==by_voxel_.end())return;
        for(const auto& b:it->second)entries_.erase(b);
        by_voxel_.erase(it);
    }
    bool contains(const VoxelBond& b)const {return entries_.contains(b);}
    bool empty()const {return entries_.empty();}
    std::vector<VoxelBond> list()const {return {entries_.begin(),entries_.end()};}
private:
    BrokenBonds::Set entries_;
    std::unordered_map<Vec3,std::vector<VoxelBond>,Vec3Hash> by_voxel_;
};
// A transaction sees its own new damage. Older damage ceases to apply when
// either endpoint has already been replaced in this transaction's terrain view.
template<class Read>
auto terrain_damage_query(const Storage& storage,const World& world,const Read& read,const PendingBondDamage& pending) {
    return [&storage,&world,&read,&pending](const VoxelBond& bond) {
        if(pending.contains(bond))return true;
        if(!storage.bond_broken(bond))return false;
        const Vec3 other=voxel_bond_other(bond);
        return read(bond.first)==world.get(bond.first) && read(other)==world.get(other);
    };
}
// Capture local face damage before the detached terrain cells are removed.
template<class Query>
std::optional<VoxelBody> inherit_terrain_damage(const VoxelBody& body,const Query& damaged) {
    std::vector<VoxelBond> bonds;
    const Vec3 o=body.origin();
    constexpr std::array<Vec3,3> positive={Vec3{1,0,0},Vec3{0,1,0},Vec3{0,0,1}};
    for(const auto& [p,v]:body.cells()) {
        (void)v;
        const Vec3 wp{o.x+p.x,o.y+p.y,o.z+p.z};
        for(const Vec3 d:positive) {
            const Vec3 q{p.x+d.x,p.y+d.y,p.z+d.z};
            if(!body.cells().contains(q))continue;
            const Vec3 wq{o.x+q.x,o.y+q.y,o.z+q.z};
            const auto face=make_voxel_bond(wp,wq);
            if(face && damaged(*face))bonds.push_back(*make_body_bond(p,q));
        }
    }
    return body.with_broken_bonds(bonds);
}
template<class Query> auto intact_faces(const Query& damaged) {
    return [&damaged](Vec3 a,Vec3 b) {
        const auto bond=make_voxel_bond(a,b);
        return bond && !damaged(*bond);
    };
}

struct GrainMaterialPhysics {
    float accel;           // gravitational acceleration in air (vox/s^2; 98 = 9.8 m/s^2)
    float terminal_air;    // terminal fall velocity in air (vox/s)
    float terminal_water;  // terminal sink velocity in water (vox/s)
    float initial_speed;   // initial velocity upon detachment (vox/s)
    unsigned repose_bonds; // lateral same-material neighbors needed to hold steep face
    int slide_steps;       // max lateral/diagonal tumble steps per tick on landing
    bool air_flutter;      // aerodynamic lateral flutter in free fall (leaves/snow)
};

constexpr GrainMaterialPhysics grain_material_physics(Voxel raw) noexcept {
    const Voxel m = material_of(raw);
    if (is_foliage(m)) {
        if (m == spruce_leaves || m == pine_leaves || m == redwood_leaves || m == larch_leaves) {
            return {68.0f, 92.0f, 14.0f, 20.0f, 3u, 1, true};
        }
        return {58.0f, 78.0f, 11.0f, 18.0f, 3u, 1, true};
    }
    if (m == snow || m == moss) {
        return {74.0f, 112.0f, 16.0f, 22.0f, 3u, 2, true};
    }
    if (is_wood_or_bark(m)) {
        return {88.0f, 175.0f, 22.0f, 26.0f, 3u, 1, false};
    }
    if (m == sand || m == red_sand || m == silt) {
        return {94.0f, 195.0f, 46.0f, 28.0f, 3u, 2, false};
    }
    if (m == gravel) {
        return {98.0f, 245.0f, 62.0f, 30.0f, 3u, 2, false};
    }
    if (is_cohesive_soil(m)) {
        return {95.0f, 210.0f, 50.0f, 28.0f, 2u, 1, false};
    }
    // Dense rock / stone / granite / basalt / slate / limestone / sandstone / terracotta / ice / lamps
    return {98.0f, 290.0f, 74.0f, 32.0f, 2u, 1, false};
}

// Convert small chips and leafy/loose clusters to granular debris, while
// retaining substantial structural fragments, including slender timber logs.
bool should_convert_to_grains_6d(const VoxelBody& body) {
    const std::size_t n = body.cells().size();
    if (n <= 64) {
        std::size_t timber=0;
        Vec3 lo{std::numeric_limits<std::int64_t>::max(),std::numeric_limits<std::int64_t>::max(),std::numeric_limits<std::int64_t>::max()};
        Vec3 hi{std::numeric_limits<std::int64_t>::min(),std::numeric_limits<std::int64_t>::min(),std::numeric_limits<std::int64_t>::min()};
        for(const auto& [p,v]:body.cells()) if(is_wood_or_bark(material_of(v))) {
            ++timber;
            lo.x=std::min(lo.x,p.x);lo.y=std::min(lo.y,p.y);lo.z=std::min(lo.z,p.z);
            hi.x=std::max(hi.x,p.x);hi.y=std::max(hi.y,p.y);hi.z=std::max(hi.z,p.z);
        }
        // A long, coherent piece of trunk is not a cloud of sawdust merely
        // because it is thin. Tiny splinters and leafy clumps remain grains.
        if(timber>=8 && std::max({hi.x-lo.x,hi.y-lo.y,hi.z-lo.z})>=5)return false;
        if(n<=32)return true;
    }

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
    const std::size_t solid_core = n - soft_or_foliage;
    if (soft_or_foliage == n && n <= 384) return true;
    if (solid_core < 16 && soft_or_foliage * 4 >= n * 3 && n <= 192) return true;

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
    auto rotate=[&](Vec3 p) {
        const auto h=(axis==0)?p.x:p.z;
        const auto next_h=(sign>0)?(edge+(p.y-pivot_y)):(edge-(p.y-pivot_y+1));
        const auto next_y=(sign>0)?(pivot_y-(h-edge+1)):(pivot_y+(h-edge));
        return (axis==0)?Vec3{next_h,next_y,p.z}:Vec3{p.x,next_y,next_h};
    };
    for(const auto& [p,v]:body.cells()) {
        const Vec3 q=rotate(p);
        const Vec3 w{orig.x+q.x,orig.y+q.y,orig.z+q.z};
        if(!valid_voxel_position(w) || blocked(w))return std::nullopt;
        rotated.push_back({q,v});
    }
    auto result=VoxelBody::create(orig,rotated);
    if(!result)return std::nullopt;
    std::vector<VoxelBond> bonds;
    for(const auto bond:body.broken_bonds()) {
        const auto transformed=make_body_bond(rotate(bond.first),rotate(body_bond_other(bond)));
        if(!transformed)return std::nullopt;
        bonds.push_back(*transformed);
    }
    return result->with_broken_bonds(bonds);
}
Vec3 world_pos(const VoxelBody& b,Vec3 p,bool display) {
    auto o=b.origin();return {o.x+p.x,o.y+p.y+(display && b.offset_y()>=0.5?1:0),o.z+p.z};
}
std::vector<Vec3> occupied_cells(const StoredBody& b,const BodyCollider6D* col6d=nullptr) {
    std::vector<Vec3> result;
    if(b.rigid6d) {
        return compute_occupied_cells_6d(b.body.cells(),*b.rigid6d,col6d);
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
    for(auto gp:world_.grains())active_grains_.insert(gp);
    world_.clear_spawned_grains();
    last_grain_count_=world_.grains().size();
    grains_seeded_=true;
    last_water_count_=world_.waters().size();
    refresh_entities();refresh_view();
}
Scene::~Scene() {
    if(storage_.fast_io() && !storage_.poisoned() && (dirty_ || storage_.has_deferred())) {
        try { std::string ignore; checkpoint(ignore); } catch(...) {}
    }
    world_.clear_body_spatial_6d();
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
bool Scene::has_activity() const noexcept {
    if(!physics_enabled_)return false;
    if(!soil_slump_frontier_.empty() || !structural_check_frontier_.empty() || !static_water_frontier_.empty())return true;
    if(!active_grains_.empty() || world_.has_spawned_grains())return true;
    if(!world_.waters().empty() && (!finite_water_settled_ || world_.waters().size()!=last_water_count_))return true;
    if(bodies_.empty())return false;
    if(!rigid6d_mode_ && !has_rigid6d())return true;
    for(const auto& b:bodies_) {
        if(!b.rigid6d || !b.rigid6d->sleeping)return true;
        if(!player_actors_.empty()) {
            const Vec3d com=b.rigid6d->com_pos;
            double brad=16.0;
            if(auto cit=collider_cache_.find(b.id);cit!=collider_cache_.end()) {
                brad=cit->second.collider.mass.bounding_radius;
            }
            for(const auto& pl:player_actors_) {
                if(pl.velocity.norm_sq()<=1e-4)continue;
                const Vec3d pc{pl.feet.x,pl.feet.y+pl.height*0.5,pl.feet.z};
                const double half_diag=std::hypot(pl.half_width*1.42,pl.height*0.5)+1.5;
                const double reach=brad+half_diag;
                if((com-pc).norm_sq()<=reach*reach) {
                    return true;
                }
            }
        }
    }
    return false;
}
void Scene::set_player_actors(std::vector<PlayerActor6D> actors) {
    player_actors_=std::move(actors);
}
void Scene::wake_region(Vec3 centre,int radius) {
    if(!physics_enabled_)return;
    finite_water_settled_=false;
    const int r=std::clamp(radius,1,6);
    for(int dz=-r;dz<=r;++dz) {
        for(int dy=-r;dy<=r;++dy) {
            for(int dx=-r;dx<=r;++dx) {
                const Vec3 p{centre.x+dx,centre.y+dy,centre.z+dz};
                if(!valid_voxel_position(p))continue;
                const Voxel v=world_.get(p);
                if(is_grain(v))active_grains_.insert(p);
                else if(v==water || v==air)static_water_frontier_.insert(p);
                if(rigid6d_mode_ && is_cohesive_soil(material_of(v)) && !is_grain(v)) {
                    soil_slump_frontier_.insert(p);
                }
            }
        }
    }
    for(auto& b:bodies_) {
        if(!b.rigid6d || !b.rigid6d->sleeping)continue;
        const Vec3d d{b.rigid6d->com_pos.x-double(centre.x),b.rigid6d->com_pos.y-double(centre.y),b.rigid6d->com_pos.z-double(centre.z)};
        const double reach=body_collider_6d(b).mass.bounding_radius+double(r)+3.0;
        if(d.norm_sq()<=reach*reach) {
            b.rigid6d->sleeping=false;
            b.rigid6d->sleep_time=0.0;
            ++entity_list_epoch_;
        }
    }
}
void Scene::notify_voxel_placed(Vec3 pos) {
    if(!physics_enabled_ || !valid_voxel_position(pos))return;
    wake_region(pos,2);
    if(rigid6d_mode_) {
        const Voxel rv=world_.get(pos);
        if(is_soft_loose(rv)) {
            structural_check_frontier_.insert(pos);
            return;
        }
        // Check structural load when extending an existing structure (cantilever/bridge/overhang).
        // Isolated single test beacons placed into empty sky (e.g. RGB lighting tests) stay put
        // until interacted with or undermined.
        for(auto d:dirs) {
            const Vec3 nb{pos.x+d.x,pos.y+d.y,pos.z+d.z};
            if(!valid_voxel_position(nb))continue;
            const Voxel nv=world_.get(nb);
            if(nv!=air && nv!=water && !is_water(nv)) {
                structural_check_frontier_.insert(pos);
                break;
            }
        }
    }
}
void Scene::notify_region_placed(Vec3 centre,int radius) {
    if(radius<=0) { notify_voxel_placed(centre); return; }
    if(!physics_enabled_ || !valid_voxel_position(centre))return;
    finite_water_settled_=false;
    const int r=std::clamp(radius,1,max_brush_radius);
    const int r_in=std::max(0,r-1);
    const int r_in2=r_in*r_in;
    const int r_out=r+1;
    const int r_out2=r_out*r_out;

    Vec3 mru_c{std::numeric_limits<std::int64_t>::max(),0,0};
    const Chunk* mru_ptr=nullptr;
    auto fast_get=[&](Vec3 p)->Voxel {
        const auto a=address_of(p);
        if(!(a.chunk==mru_c) || !mru_ptr) { mru_c=a.chunk; mru_ptr=&world_.chunk_ref(a.chunk); }
        return (*mru_ptr)[index(a.x,a.y,a.z)];
    };

    bool any_external_solid=false;
    std::size_t loose_added=0;
    Vec3 sample_placed=centre;
    bool have_sample_placed=false;

    for(int dy=-r_out;dy<=r_out;++dy) {
        for(int dz=-r_out;dz<=r_out;++dz) {
            for(int dx=-r_out;dx<=r_out;++dx) {
                const int d2=dx*dx+dy*dy+dz*dz;
                if(d2>r_out2)continue;
                const Vec3 p{centre.x+dx,centre.y+dy,centre.z+dz};
                if(!valid_voxel_position(p))continue;
                if(d2<r_in2 && dy>0)continue; // interior upper core cannot border exterior water/soil
                const Voxel v=fast_get(p);
                if(d2<=r*r) {
                    if(v!=air && v!=water && !is_water(v)) {
                        if(!have_sample_placed) { sample_placed=p; have_sample_placed=true; }
                        if(rigid6d_mode_ && is_soft_loose(v) && (dy<=1 || d2>=r_in2) && loose_added<1024) {
                            structural_check_frontier_.insert(p);
                            ++loose_added;
                        }
                    }
                    if(is_water(v) || v==water) static_water_frontier_.insert(p);
                } else {
                    if(is_grain(v)) active_grains_.insert(p);
                    else if(v==water || v==air || is_water(v)) static_water_frontier_.insert(p);
                    else any_external_solid=true;
                    if(rigid6d_mode_ && is_cohesive_soil(material_of(v)) && !is_grain(v)) {
                        soil_slump_frontier_.insert(p);
                    }
                }
            }
        }
    }
    (void)any_external_solid;
    if(rigid6d_mode_ && have_sample_placed && loose_added==0) {
        structural_check_frontier_.insert(sample_placed);
    }
    for(auto& b:bodies_) {
        if(!b.rigid6d || !b.rigid6d->sleeping)continue;
        const Vec3d d{b.rigid6d->com_pos.x-double(centre.x),b.rigid6d->com_pos.y-double(centre.y),b.rigid6d->com_pos.z-double(centre.z)};
        const double reach=body_collider_6d(b).mass.bounding_radius+double(r)+3.0;
        if(d.norm_sq()<=reach*reach) {
            b.rigid6d->sleeping=false;
            b.rigid6d->sleep_time=0.0;
            ++entity_list_epoch_;
        }
    }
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
        if(auto clean=VoxelBody::create(orig,raw_cells)) {
            std::vector<VoxelBond> bonds(b.body.broken_bonds().begin(),b.body.broken_bonds().end());
            clean=clean->with_broken_bonds(bonds);
            if(!clean)throw std::runtime_error("Invalid body damage during 6-DOF upgrade");
            b.body=std::move(*clean);
        }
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
            if(c.is_6d && c.revision==geometry->revision) {
                if(st.sleeping) {
                    if(c.com_6d==st.com_pos && c.orient_6d==st.orient)return c.cells;
                } else {
                    const double dpos2=(c.com_6d-st.com_pos).norm_sq();
                    const double qdot=std::abs(c.orient_6d.w*st.orient.w+c.orient_6d.x*st.orient.x+c.orient_6d.y*st.orient.y+c.orient_6d.z*st.orient.z);
                    if(dpos2<=0.0225 && qdot>=0.9999)return c.cells;
                }
            }
        }
        OccupancyCache c{};
        c.revision=geometry->revision;c.is_6d=true;c.com_6d=st.com_pos;c.orient_6d=st.orient;
        c.cells=occupied_cells(b,&body_collider_6d(b));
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
    std::unordered_map<std::uint64_t,std::uint64_t> next_stamps;
    std::unordered_set<std::uint64_t> unchanged;
    next.reserve(bodies_.size());
    next_stamps.reserve(bodies_.size());
    for(const auto& b:bodies_) {
        const std::uint64_t cur_stamp=b.body.geometry_stamp();
        auto old=entity_geometry_.find(b.id);
        auto st_it=entity_geom_stamps_.find(b.id);
        if(old!=entity_geometry_.end() && cur_stamp!=0 && st_it!=entity_geom_stamps_.end() && st_it->second==cur_stamp) {
            unchanged.insert(b.id);
            next.emplace(b.id,std::move(old->second));
            next_stamps.emplace(b.id,cur_stamp);
            continue;
        }
        std::vector<BodyCell> cells;cells.reserve(b.body.cells().size());
        for(auto [p,v]:b.body.cells())cells.push_back({p,v});
        std::sort(cells.begin(),cells.end(),[](const BodyCell& a,const BodyCell& b) {
            if(a.position.y!=b.position.y)return a.position.y<b.position.y;
            if(a.position.z!=b.position.z)return a.position.z<b.position.z;
            return a.position.x<b.position.x;
        });
        bool equal=old!=entity_geometry_.end() && old->second.cells.size()==cells.size() &&
            std::equal(cells.begin(),cells.end(),old->second.cells.begin(),[](const BodyCell& a,const BodyCell& b){return a.position==b.position && a.material==b.material;});
        if(equal){
            unchanged.insert(b.id);
            next.emplace(b.id,std::move(old->second));
            next_stamps.emplace(b.id,cur_stamp);
        } else {
            if(next_geometry_revision_==std::numeric_limits<std::uint64_t>::max())throw std::runtime_error("Entity geometry revision exhausted");
            next.emplace(b.id,EntityGeometry{next_geometry_revision_++,std::move(cells)});
            next_stamps.emplace(b.id,cur_stamp);
        }
    }
    for(auto it=pending_impacts_.begin();it!=pending_impacts_.end();)
        if(!unchanged.contains(it->first))it=pending_impacts_.erase(it);else ++it;
    for(auto it=impact_energy_spent_.begin();it!=impact_energy_spent_.end();)
        if(!unchanged.contains(it->first))it=impact_energy_spent_.erase(it);else ++it;
    entity_geometry_=std::move(next);
    entity_geom_stamps_=std::move(next_stamps);
    // Geometry edits can change loads and old IDs must not accumulate.
    next_load_check_.clear();
    for(auto it=next_canopy_crush_.begin();it!=next_canopy_crush_.end();)if(!entity_geometry_.contains(it->first))it=next_canopy_crush_.erase(it);else ++it;
    for(auto it=occupancy_cache_.begin();it!=occupancy_cache_.end();)if(!entity_geometry_.contains(it->first))it=occupancy_cache_.erase(it);else ++it;
    for(auto it=collider_cache_.begin();it!=collider_cache_.end();)if(!entity_geometry_.contains(it->first))it=collider_cache_.erase(it);else ++it;
    ++entity_list_epoch_;
}
void Scene::refresh_view() {
    ++entity_list_epoch_;
    if(bodies_.empty()) {
        world_.set_body_overlay({},{});
        return;
    }
    const bool any_non_6d=std::any_of(bodies_.begin(),bodies_.end(),[](const StoredBody& b){return !b.rigid6d;});
    if(!any_non_6d) {
        std::vector<BodySpatial6D> volumes;
        volumes.reserve(bodies_.size());
        for(const auto& b:bodies_) {
            const auto& col=body_collider_6d(b);
            const auto& st=*b.rigid6d;
            const Mat3d rot=st.orient.to_mat3();
            double min_x=std::numeric_limits<double>::infinity();
            double min_y=std::numeric_limits<double>::infinity();
            double min_z=std::numeric_limits<double>::infinity();
            double max_x=-std::numeric_limits<double>::infinity();
            double max_y=-std::numeric_limits<double>::infinity();
            double max_z=-std::numeric_limits<double>::infinity();
            for(int cx=0;cx<2;++cx)for(int cy=0;cy<2;++cy)for(int cz=0;cz<2;++cz) {
                const Vec3d lc{
                    cx?col.mass.local_max.x:col.mass.local_min.x,
                    cy?col.mass.local_max.y:col.mass.local_min.y,
                    cz?col.mass.local_max.z:col.mass.local_min.z
                };
                const Vec3d wc=st.com_pos+rot.mul(lc-st.local_com);
                min_x=std::min(min_x,wc.x); max_x=std::max(max_x,wc.x);
                min_y=std::min(min_y,wc.y); max_y=std::max(max_y,wc.y);
                min_z=std::min(min_z,wc.z); max_z=std::max(max_z,wc.z);
            }
            BodySpatial6D vol{};
            vol.aabb_min={static_cast<std::int64_t>(std::floor(min_x))-1,static_cast<std::int64_t>(std::floor(min_y))-1,static_cast<std::int64_t>(std::floor(min_z))-1};
            vol.aabb_max={static_cast<std::int64_t>(std::ceil(max_x))+1,static_cast<std::int64_t>(std::ceil(max_y))+1,static_cast<std::int64_t>(std::ceil(max_z))+1};
            vol.com_x=st.com_pos.x; vol.com_y=st.com_pos.y; vol.com_z=st.com_pos.z;
            vol.lcom_x=st.local_com.x; vol.lcom_y=st.local_com.y; vol.lcom_z=st.local_com.z;
            // R^T rows: row 0 = col 0 of rot, row 1 = col 1 of rot, row 2 = col 2 of rot
            vol.r_inv={
                rot(0,0),rot(1,0),rot(2,0),
                rot(0,1),rot(1,1),rot(2,1),
                rot(0,2),rot(1,2),rot(2,2)
            };
            vol.dense_grid=col.dense_voxels.empty()?nullptr:col.dense_voxels.data();
            vol.grid_min=col.grid_min;
            vol.grid_dims={col.grid_sx,col.grid_sy,col.grid_sz};
            vol.fallback_cells=&b.body.cells();
            volumes.push_back(vol);
        }
        world_.set_body_spatial_6d(std::move(volumes));
        return;
    }
    Vec3 mru_coord{std::numeric_limits<std::int64_t>::max(),0,0};
    const Chunk* mru_chunk=nullptr;
    auto solid=[&](Vec3 p) {
        const auto a=address_of(p);
        if(!(a.chunk==mru_coord) || !mru_chunk) {
            mru_coord=a.chunk;
            mru_chunk=&world_.chunk_ref(a.chunk);
        }
        const auto v=(*mru_chunk)[index(a.x,a.y,a.z)];
        return v!=air && v!=water;
    };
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
    for(const auto& b:bodies_) {
        if(b.rigid6d) {
            const auto& occ_cells=body_occupancy(b);
            if(occupancy.bucket_count()<occupancy.size()+occ_cells.size()) {
                occupancy.reserve(occupancy.size()+occ_cells.size()*2);
            }
            for(auto q:occ_cells) {
                if(valid_voxel_position(q) && !solid(q))occupancy.insert(q);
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
    if(!occupied.empty()) {
        occupancy.reserve(occupancy.size()+occupied.size());
        for(auto [p,id]:occupied){(void)id;occupancy.insert(p);}
    }
    world_.set_body_overlay(std::move(overlay),std::move(occupancy));
}
std::string Scene::break_blocks(Vec3 centre,int radius,bool include_bodies) {
    if(!valid_voxel_position(centre))return "ERR range\n";
    if(radius<0 || radius>max_brush_radius)return "ERR radius\n";
    if(include_bodies && has_rotation())return "ERR moving\n";
    std::unordered_map<Vec3,Chunk,Vec3Hash> changed;
    changed.reserve(27);
    Vec3 br_mru_c{std::numeric_limits<std::int64_t>::max(),0,0};
    Chunk* br_mru_mut=nullptr;
    bool br_mru_valid=false;
    auto read=[&](Vec3 p)->Voxel {
        const auto a=address_of(p);
        if(!br_mru_valid || !(a.chunk==br_mru_c)) {
            br_mru_c=a.chunk;
            br_mru_valid=true;
            auto it=changed.find(a.chunk);
            br_mru_mut=(it!=changed.end())?&it->second:nullptr;
        }
        if(br_mru_mut) return (*br_mru_mut)[index(a.x,a.y,a.z)];
        return world_.chunk_ref(a.chunk)[index(a.x,a.y,a.z)];
    };
    PendingBondDamage pending_bonds;
    auto damaged=terrain_damage_query(storage_,world_,read,pending_bonds);
    auto bonded=intact_faces(damaged);
    auto write=[&](Vec3 p,Voxel v) {
            if(!pending_bonds.empty() && read(p)!=v)pending_bonds.forget(p);
        const auto a=address_of(p);
        if(!br_mru_valid || !(a.chunk==br_mru_c) || !br_mru_mut) {
            br_mru_c=a.chunk;
            br_mru_valid=true;
            auto it=changed.find(a.chunk);
            if(it==changed.end())it=changed.emplace(a.chunk,world_.chunk_ref(a.chunk)).first;
            br_mru_mut=&it->second;
        }
        (*br_mru_mut)[index(a.x,a.y,a.z)]=v;
    };
    std::int64_t broken_min_y=centre.y-radius;
    auto is_anchor=[&](Vec3 p,Voxel raw_v)->bool {
        if(!rigid6d_mode_)return world_.is_ground_anchor(p,raw_v);
        const auto a=address_of(p);
        if(!world_.has_chunk(a.chunk) && !changed.contains(a.chunk)) {
            return world_.is_intact_ground_anchor(p,raw_v);
        }
        if(p.y<=broken_min_y-8 && world_.is_ground_anchor(p,raw_v)) {
            const Vec3 below{p.x,p.y-1,p.z};
            if(valid_voxel_position(below)) {
                const Voxel bv=read(below);
                if(bv!=air && bv!=water && !is_water(bv) && !is_grain(bv)) return true;
            }
        }
        return p.y<=-vertical_coordinate_limit+2;
    };
    int removed=0;std::vector<Vec3> removed_positions;
    bool removed_load_bearing=false;
    for(int y=-radius;y<=radius;++y)for(int z=-radius;z<=radius;++z)for(int x=-radius;x<=radius;++x) {
        if(x*x+y*y+z*z>radius*radius)continue;
        Vec3 p{centre.x+x,centre.y+y,centre.z+z};
        if(valid_voxel_position(p)){
            auto cur=read(p);
            if(cur!=air && cur!=water){
                if(!is_foliage(material_of(cur)) && !is_grain(cur))removed_load_bearing=true;
                write(p,air);removed_positions.push_back(p);++removed;
            }
        }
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
    std::vector<Vec3> spawned_grains;
    for(auto [p,v]:grain_cells) {
        if(!valid_voxel_position(p) || (read(p)!=air && read(p)!=water) || body_cells.contains(p))return "ERR occupied\n";
        write(p,v);
        spawned_grains.push_back(p);
    }
    if(next.size()>body_limit)return "ERR capacity\n";

    auto emit_detached_cells=[&](const std::vector<Vec3>& comp_cells)->bool {
        if(comp_cells.empty())return true;
        Vec3 origin=comp_cells.front();
        std::vector<BodyCell> voxels;voxels.reserve(comp_cells.size());
        for(auto p:comp_cells)voxels.push_back({{p.x-origin.x,p.y-origin.y,p.z-origin.z},material_of(read(p))});
        auto body=VoxelBody::create(origin,voxels);
        if(!body)return false;
        auto disposition=classify_fragment(*body,FragmentPolicy{},default_voxel_mass_grams);
        if(disposition==FragmentDisposition::invalid)return false;
        const bool detach_as_grains = physics_enabled_ &&
            (rigid6d_mode_ ? should_convert_to_grains_6d(*body)
                           : (disposition==FragmentDisposition::granular || should_detach_terrain_as_grains(*body)));
        if(detach_as_grains) {
            for(auto p:comp_cells){
                const Voxel gm=make_grain(soil_grain_material(read(p)));
                write(p,gm);
                spawned_grains.push_back(p);
            }
            return true;
        }
        if(next.size()>=body_limit || next_id==std::numeric_limits<std::uint64_t>::max())return false;
        if(storage_.broken_bonds().size() || !pending_bonds.empty()) {
            body=inherit_terrain_damage(*body,damaged);
            if(!body)return false;
        }
        for(auto p:comp_cells)write(p,air);
        if(physics_enabled_ && rigid6d_mode_) {
            RigidState6D st=make_initial_rigid6d(*body,&centre);
            next.push_back({next_id++,std::move(*body),std::nullopt,st});
        } else {
            next.push_back({next_id++,std::move(*body)});
        }
        changed_bodies=true;
        return true;
    };

    // Helper in 6-DOF mode: attach adjacent canopy foliage belonging to a detached wood/solid skeleton
    // (24 hops covers tall spruce spires, palm fronds, weeping willow cascades & giant crowns completely,
    // while still refusing foliage directly bonded to a neighbor's standing wood!)
    auto attach_bound_foliage=[&](std::vector<Vec3>& core_cells,const std::unordered_set<Vec3,Vec3Hash>& already_extracted) {
        std::unordered_set<Vec3,Vec3Hash> in_comp(core_cells.begin(),core_cells.end());
        std::vector<std::pair<Vec3,int>> q;
        q.reserve(core_cells.size());
        for(auto p:core_cells)q.push_back({p,0});
        for(std::size_t qi=0;qi<q.size() && core_cells.size()<VoxelBody::max_voxels;++qi) {
            const auto [cur,depth]=q[qi];
            if(depth>=24)continue;
            for(auto d:dirs) {
                const Vec3 nb{cur.x+d.x,cur.y+d.y,cur.z+d.z};
                if(!valid_voxel_position(nb) || in_comp.contains(nb) || already_extracted.contains(nb))continue;
                const Voxel nv=read(nb);
                if(!is_foliage(material_of(nv)) || is_grain(nv))continue;
                // Do not steal foliage directly bonded to an external anchored trunk/branch!
                bool touches_external_wood=false;
                for(auto d2:dirs) {
                    const Vec3 wnb{nb.x+d2.x,nb.y+d2.y,nb.z+d2.z};
                    if(valid_voxel_position(wnb) && !in_comp.contains(wnb) && !already_extracted.contains(wnb) && is_wood_or_bark(material_of(read(wnb)))) {
                        touches_external_wood=true;
                        break;
                    }
                }
                if(touches_external_wood)continue;
                in_comp.insert(nb);
                core_cells.push_back(nb);
                q.push_back({nb,depth+1});
                if(core_cells.size()>=VoxelBody::max_voxels)break;
            }
        }
    };

    broken_min_y=std::numeric_limits<std::int64_t>::max();
    Vec3 hole_min{std::numeric_limits<std::int64_t>::max(),std::numeric_limits<std::int64_t>::max(),std::numeric_limits<std::int64_t>::max()};
    Vec3 hole_max{std::numeric_limits<std::int64_t>::min(),std::numeric_limits<std::int64_t>::min(),std::numeric_limits<std::int64_t>::min()};
    for(auto hole:removed_positions) {
        broken_min_y=std::min(broken_min_y,hole.y);
        hole_min.x=std::min(hole_min.x,hole.x); hole_max.x=std::max(hole_max.x,hole.x);
        hole_min.y=std::min(hole_min.y,hole.y); hole_max.y=std::max(hole_max.y,hole.y);
        hole_min.z=std::min(hole_min.z,hole.z); hole_max.z=std::max(hole_max.z,hole.z);
    }

    // Only boundary holes (holes adjacent to at least one surviving non-air voxel) can neighbor structures,
    // saving >80% redundant lookups inside large R6..R10 brush cavities.
    std::vector<Vec3> shell_holes;
    if(removed_positions.size()>27) {
        shell_holes.reserve(removed_positions.size()/2+8);
        for(auto hole:removed_positions) {
            for(auto d:dirs) {
                const Vec3 nb{hole.x+d.x,hole.y+d.y,hole.z+d.z};
                if(valid_voxel_position(nb) && read(nb)!=air) { shell_holes.push_back(hole); break; }
            }
        }
    } else {
        shell_holes=removed_positions;
    }

    std::unordered_set<Vec3,Vec3Hash> extracted,examined_supported;
    examined_supported.reserve(512);
    std::vector<Vec3> examined;
    examined.reserve(512);
    std::size_t anchored_load_solves=0;
    static constexpr std::array<Vec3,6> ordered_dirs={
        Vec3{0,1,0},Vec3{1,0,0},Vec3{-1,0,0},Vec3{0,0,1},Vec3{0,0,-1},Vec3{0,-1,0}
    };
    if(physics_enabled_)for(auto d:ordered_dirs)for(auto hole:shell_holes) {
        if(!rigid6d_mode_ && d.y<0)continue;
        Vec3 seed{hole.x+d.x,hole.y+d.y,hole.z+d.z};
        if(!valid_voxel_position(seed) || extracted.contains(seed) || examined_supported.contains(seed))continue;
        const Voxel seed_raw=read(seed);
        if(is_grain(seed_raw) || !structural_material(seed_raw))continue;
        if(is_anchor(seed,seed_raw))continue;

        const Voxel seed_mat=material_of(seed_raw);
        const bool seed_is_foliage=is_foliage(seed_mat);
        const bool seed_is_wood=is_wood_or_bark(seed_mat);
        const bool seed_is_tree=seed_is_foliage || seed_is_wood;
        examined.clear();
        const std::size_t detach_cap=seed_is_tree ? VoxelBody::max_voxels : (rigid6d_mode_?std::size_t(16384):VoxelBody::max_voxels);
        auto component=find_structure(seed,[&](Vec3 p) {
            auto v=read(p);
            if(is_loose_granular(v) || is_grain(v))return rigid6d_mode_ ? StructureCell::empty : StructureCell::anchor;
            if(!structural_material(v))return StructureCell::empty;
            const Voxel mv=material_of(v);
            // In 6-DOF mode, fragile foliage cannot anchor heavy wood/stone/soil across touching tree crowns!
            if(rigid6d_mode_ && !seed_is_foliage && is_foliage(mv))return StructureCell::empty;
            if(is_anchor(p,v))return StructureCell::anchor;
            // Standing tree roots embedded into solid terrain (>=4 solid neighbors) act as true ground anchors
            // without leaking BFS into the entire surrounding hillside soil!
            if(rigid6d_mode_ && seed_is_tree && !is_wood_or_bark(mv) && !is_foliage(mv)) {
                unsigned solid_n=0;
                for(auto d2:dirs) {
                    const Vec3 q2{p.x+d2.x,p.y+d2.y,p.z+d2.z};
                    if(valid_voxel_position(q2)) {
                        const Voxel qv=read(q2);
                        if(qv!=air && qv!=water && !is_water(qv) && !is_grain(qv))++solid_n;
                    }
                }
                if(solid_n>=4)return StructureCell::anchor;
            }
            examined.push_back(p);return StructureCell::rigid;
        },detach_cap,(storage_.broken_bonds().size() || !pending_bonds.empty())?StructureBondQuery(bonded):StructureBondQuery{});

        if(component.status==StructureStatus::detached && !component.cells.empty()) {
            std::vector<Vec3> full_cells=component.cells;
            if(rigid6d_mode_ && !seed_is_foliage)attach_bound_foliage(full_cells,extracted);
            for(auto p:full_cells)extracted.insert(p);
            if(!emit_detached_cells(full_cells))return "ERR capacity\n";
            continue;
        }

        // Universal bond-overload fracture in 6-DOF mode when a load-bearing voxel was cut:
        // gather the local superstructure at/above the cut (`p.y >= broken_min_y`) so underlying floors
        // act as the true root anchor plane without shattering healthy tree crowns from breaking 1 leaf!
        if(rigid6d_mode_ && removed_load_bearing && !seed_is_foliage && seed.y>=broken_min_y && anchored_load_solves<8) {
            ++anchored_load_solves;
            const std::size_t sub_core_cap = seed_is_wood ? std::size_t(16384) : std::size_t(3072);
            const std::size_t sub_tot_cap  = seed_is_wood ? std::size_t(28672) : std::size_t(4608);
            const std::int64_t xz_span     = seed_is_wood ? 48 : 36;
            std::unordered_set<Vec3,Vec3Hash> in_sub;
            in_sub.reserve(512);
            std::vector<Vec3> sub_q{seed};
            in_sub.insert(seed);
            for(std::size_t qi=0;qi<sub_q.size() && in_sub.size()<sub_core_cap;++qi) {
                const Vec3 cur=sub_q[qi];
                for(auto nd:dirs) {
                    const Vec3 nb{cur.x+nd.x,cur.y+nd.y,cur.z+nd.z};
                    if(nb.y<broken_min_y || !valid_voxel_position(nb) || in_sub.contains(nb) || extracted.contains(nb) || ((storage_.broken_bonds().size() || !pending_bonds.empty()) && !bonded(cur,nb)))continue;
                    if(std::abs(nb.x-seed.x)>xz_span || std::abs(nb.z-seed.z)>xz_span)continue;
                    const Voxel nv=read(nb);
                    if(nv==air || nv==water || is_water(nv) || is_grain(nv) || is_loose_granular(nv))continue;
                    if(!structural_material(nv) || is_anchor(nb,nv))continue;
                    const Voxel nm=material_of(nv);
                    if(!seed_is_foliage && is_foliage(nm))continue;
                    if(seed_is_wood && !is_wood_or_bark(nm))continue;
                    in_sub.insert(nb);
                    sub_q.push_back(nb);
                    if(in_sub.size()>=sub_core_cap)break;
                }
            }
            std::vector<Vec3> core_vec(in_sub.begin(),in_sub.end());
            if(!seed_is_foliage && in_sub.size()<sub_core_cap) {
                std::vector<Vec3> with_fol=core_vec;
                attach_bound_foliage(with_fol,extracted);
                for(auto fp:with_fol) {
                    if(in_sub.size()>=sub_tot_cap)break;
                    in_sub.insert(fp);
                }
            }
            // Reaching the core cap means traversal may be incomplete. Never
            // reinterpret the omitted part as an external load-bearing anchor.
            if(!in_sub.empty() && sub_q.size()<sub_core_cap && in_sub.size()<sub_tot_cap) {
                const Vec3 lorig=seed;
                std::vector<BodyCell> local_cells;
                local_cells.reserve(in_sub.size());
                for(auto wp:in_sub) {
                    local_cells.push_back({{wp.x-lorig.x,wp.y-lorig.y,wp.z-lorig.z},material_of(read(wp))});
                }
                auto load_res=plan_anchored_load(
                    lorig,
                    local_cells,
                    [&](Vec3 wp)->Voxel {
                        if(!valid_voxel_position(wp) || in_sub.contains(wp) || extracted.contains(wp))return air;
                        const Voxel rv=read(wp);
                        if(rv==air || rv==water || is_water(rv) || is_grain(rv) || is_loose_granular(rv))return air;
                        if(!seed_is_foliage && is_foliage(material_of(rv)))return air;
                        return material_of(rv);
                    },
                    [](Vec3,Voxel mv){return default_voxel_mass_grams(mv);},
                    realistic_bond_strength,
                    sub_tot_cap,(storage_.broken_bonds().size() || !pending_bonds.empty())?BrokenBondQuery(damaged):BrokenBondQuery{}
                );
                if(load_res.valid && (!load_res.failed_bonds.empty() || load_res.fractured)) {
                    // Only fracture when the overloaded neck is actually near the player's cut (`<= radius + 5`),
                    // preventing untouched natural tree branches far up in the canopy from self-snapping!
                    bool fracture_near_cut=false;
                    const std::int64_t near_r=std::int64_t(radius)+5;
                    const std::int64_t near_r2=near_r*near_r;
                    for(const auto& flp:load_res.fracture_cells) {
                        const Vec3 wp{lorig.x+flp.x,lorig.y+flp.y,lorig.z+flp.z};
                        const auto dx=wp.x-centre.x, dy=wp.y-centre.y, dz=wp.z-centre.z;
                        if(dx*dx+dy*dy+dz*dz<=near_r2) { fracture_near_cut=true; break; }
                    }
                    if(fracture_near_cut) {
                        pending_bonds.add(load_res.failed_bonds);
                        for(const auto& dcomp:load_res.detached_components) {
                            std::vector<Vec3> wcomp;wcomp.reserve(dcomp.size());
                            for(const auto& bc:dcomp) {
                                const Vec3 wp{lorig.x+bc.position.x,lorig.y+bc.position.y,lorig.z+bc.position.z};
                                wcomp.push_back(wp);
                                extracted.insert(wp);
                            }
                            if(!emit_detached_cells(wcomp))return "ERR capacity\n";
                        }
                        // A broken bond is not a destroyed voxel. Keep the
                        // anchored side intact rather than pulverizing a healthy trunk.
                        continue;
                    }
                }
            }
            examined_supported.insert(core_vec.begin(),core_vec.end());
            examined_supported.insert(examined.begin(),examined.end());
        } else {
            examined_supported.insert(examined.begin(),examined.end());
        }
    }

    // Post-extraction cascade in 6-DOF mode: guarantee 100% of severed upper tree tops, branches,
    // and orphaned crown foliage clusters collapse cleanly with ZERO floating remnants in the sky!
    if(physics_enabled_ && rigid6d_mode_ && !extracted.empty()) {
        std::vector<Vec3> orphan_q;
        orphan_q.reserve(extracted.size()*2);
        auto enqueue_neighbors_of=[&](const Vec3 p) {
            for(auto d:dirs) {
                const Vec3 nb{p.x+d.x,p.y+d.y,p.z+d.z};
                if(!valid_voxel_position(nb) || extracted.contains(nb))continue;
                const Voxel nv=read(nb);
                const Voxel nm=material_of(nv);
                if(!is_grain(nv) && (is_wood_or_bark(nm) || is_foliage(nm))) {
                    orphan_q.push_back(nb);
                }
            }
        };
        for(const Vec3 ep:extracted)enqueue_neighbors_of(ep);

        std::unordered_set<Vec3,Vec3Hash> verified_wood, verified_leaf;
        for(std::size_t oqi=0;oqi<orphan_q.size();++oqi) {
            const Vec3 oseed=orphan_q[oqi];
            if(extracted.contains(oseed))continue;
            const Voxel sraw=read(oseed);
            if(sraw==air || is_grain(sraw))continue;
            const Voxel smat=material_of(sraw);

            if(is_wood_or_bark(smat)) {
                if(verified_wood.contains(oseed) || is_anchor(oseed,sraw))continue;
                std::vector<Vec3> w_exam;
                auto wcomp=find_structure(oseed,[&](Vec3 p) {
                    const Voxel v=read(p);
                    if(is_loose_granular(v) || is_grain(v) || !structural_material(v))return StructureCell::empty;
                    const Voxel mv=material_of(v);
                    if(is_foliage(mv))return StructureCell::empty;
                    if(is_anchor(p,v))return StructureCell::anchor;
                    if(!is_wood_or_bark(mv)) {
                        unsigned solid_n=0;
                        for(auto d2:dirs) {
                            const Vec3 q2{p.x+d2.x,p.y+d2.y,p.z+d2.z};
                            if(valid_voxel_position(q2)) {
                                const Voxel qv=read(q2);
                                if(qv!=air && qv!=water && !is_water(qv) && !is_grain(qv))++solid_n;
                            }
                        }
                        if(solid_n>=4)return StructureCell::anchor;
                    }
                    w_exam.push_back(p);return StructureCell::rigid;
                },VoxelBody::max_voxels,(storage_.broken_bonds().size() || !pending_bonds.empty())?StructureBondQuery(bonded):StructureBondQuery{});

                if(wcomp.status==StructureStatus::detached && !wcomp.cells.empty()) {
                    std::vector<Vec3> full_top=wcomp.cells;
                    attach_bound_foliage(full_top,extracted);
                    for(const Vec3 fp:full_top)extracted.insert(fp);
                    // A canopy checked earlier may have depended on this wood.
                    verified_leaf.clear();
                    if(!emit_detached_cells(full_top))return "ERR capacity\n";
                    for(const Vec3 fp:full_top)enqueue_neighbors_of(fp);
                } else {
                    verified_wood.insert(w_exam.begin(),w_exam.end());
                }
            } else if(is_foliage(smat)) {
                if(verified_leaf.contains(oseed))continue;
                auto plan=plan_foliage_support(oseed,read,[&](Vec3 p){return extracted.contains(p);});
                verified_leaf.insert(plan.supported.begin(),plan.supported.end());
                if(plan.complete) {
                    for(const Vec3 lp:plan.loose) {
                        const Voxel lv=read(lp);
                        if(lv!=air && !is_grain(lv)) {
                            write(lp,make_grain(material_of(lv)));
                            spawned_grains.push_back(lp);
                            extracted.insert(lp);
                        }
                    }
                    for(const Vec3 lp:plan.loose)enqueue_neighbors_of(lp);
                }
            }
        }
    }
    // Disturbed loose granular blocks become active chunk grains, soil pit walls
    // enter soil_slump_frontier_, and breached lake/river banks wake into water frontier.
    std::vector<Vec3> wake_static_water;
    std::vector<Vec3> wake_soil;
    if(physics_enabled_ && !removed_positions.empty()) {
        for(auto hole:shell_holes) {
            for(auto d:dirs) {
                Vec3 p{hole.x+d.x,hole.y+d.y,hole.z+d.z};
                if(!valid_voxel_position(p) || body_cells.contains(p))continue;
                auto v=read(p);
                if(is_grain(v)) {
                    spawned_grains.push_back(p);
                } else if(is_loose_granular(v) || (rigid6d_mode_ && (v==snow || v==silt)) || (d.y>0 && (v==snow || v==silt))) {
                    write(p,make_grain(v));
                    spawned_grains.push_back(p);
                } else if(v==water) {
                    wake_static_water.push_back(p);
                }
            }
            wake_static_water.push_back(hole);
        }
        // Single deduplicated pass over the 2-voxel shell AABB instead of 125x redundant per-hole reads
        const std::int64_t r_w = std::int64_t(radius) + 2;
        const std::int64_t r_w2 = r_w * r_w;
        for(std::int64_t wy=hole_min.y-2; wy<=hole_max.y+2; ++wy) {
            const std::int64_t dy=wy-centre.y;
            for(std::int64_t wz=hole_min.z-2; wz<=hole_max.z+2; ++wz) {
                const std::int64_t dz=wz-centre.z;
                for(std::int64_t wx=hole_min.x-2; wx<=hole_max.x+2; ++wx) {
                    const std::int64_t dx=wx-centre.x;
                    const std::int64_t d2=dx*dx+dy*dy+dz*dz;
                    const Vec3 q{wx,wy,wz};
                    if(!valid_voxel_position(q))continue;
                    const Voxel qv=read(q);
                    if(qv==air)continue;
                    if(d2<=r_w2 && qv==water) {
                        wake_static_water.push_back(q);
                    } else if(is_grain(qv)) {
                        spawned_grains.push_back(q);
                    } else if(rigid6d_mode_ && is_cohesive_soil(material_of(qv)) && !is_anchor(q,qv)) {
                        wake_soil.push_back(q);
                    }
                }
            }
        }
    }
    std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(changed.size());for(auto& entry:changed)updates.push_back(entry);
    std::string error;
    const auto new_bonds=pending_bonds.list();
    if(storage_.fast_io() && !changed_bodies) {
        if((!updates.empty() || !new_bonds.empty()) && !storage_.set_chunks(world_,updates,error,new_bonds))return "ERR "+(error.empty()?std::string("storage"):error)+"\n";
        if(!bodies_.empty() && !updates.empty())dirty_=true;
    } else {
        const bool snapshot=changed_bodies || (!bodies_.empty() && !updates.empty());
        if(snapshot ? !storage_.set_scene(world_,updates,next,error,new_bonds) : !storage_.set_chunks(world_,updates,error,new_bonds))return "ERR "+(error.empty()?std::string("storage"):error)+"\n";
        if(snapshot)dirty_=false;
    }
    finite_water_settled_=false;
    for(auto gp:spawned_grains)active_grains_.insert(gp);
    for(auto sp:wake_soil)soil_slump_frontier_.insert(sp);
    for(auto wp:wake_static_water)static_water_frontier_.insert(wp);
    if(changed_bodies){bodies_=std::move(next);next_id_=next_id;refresh_entities();refresh_view();}
    if(!updates.empty() || changed_bodies)next_topple_.clear();
    return "OK "+std::to_string(removed)+"\n";
}
std::string Scene::break_entity(std::uint64_t id,std::uint64_t revision,Vec3 local,int radius) {
    if(radius<0 || radius>max_brush_radius)return "ERR radius\n";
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
        std::vector<Vec3> new_grains;
        for(const auto& [base_p,gv]:debris) {
            for(const auto& off:kProbeOffsets) {
                const Vec3 cand{base_p.x+off.x,base_p.y+off.y,base_p.z+off.z};
                if(!valid_voxel_position(cand) || new_occ.contains(cand))continue;
                auto a=address_of(cand);
                auto cit=changed.find(a.chunk);
                if(cit==changed.end())cit=changed.emplace(a.chunk,world_.chunk(a.chunk)).first;
                auto& dst=cit->second[index(a.x,a.y,a.z)];
                if(dst==air) { dst=gv; new_grains.push_back(cand); break; }
            }
        }
        std::size_t new_cks=0;
        for(const auto& [ck,_]:changed)if(!world_.has_chunk(ck))++new_cks;
        if(new_cks>world_.remaining_chunks()){changed.clear();new_grains.clear();}
        std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(changed.size());
        for(auto& entry:changed)updates.push_back(entry);
        std::string error;
        if(!storage_.set_scene(world_,updates,next,error))return "ERR "+(error.empty()?std::string("storage"):error)+"\n";
        for(auto gp:new_grains)active_grains_.insert(gp);
        finite_water_settled_=false;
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
    for(auto [gp,_]:grains)active_grains_.insert(gp);
    finite_water_settled_=false;
    bodies_=std::move(next);next_id_=next_id;dirty_=false;refresh_entities();refresh_view();next_topple_.clear();
    return "OK "+std::to_string(edits.size())+"\n";
}
bool Scene::tick(double dt,const std::function<bool(Vec3)>& external_blocked,bool angular_enabled,std::size_t max_angular_voxels) {
    if(!physics_enabled_)return false;
    if(!has_activity())return false;
    if((rigid6d_mode_ || has_rigid6d()) && !bodies_.empty())upgrade_bodies_to_rigid6d();
    if(!body_dynamics_.empty()) {
        for(auto it=body_dynamics_.begin();it!=body_dynamics_.end();) {
            const auto id=it->first;
            if(std::none_of(bodies_.begin(),bodies_.end(),[id](const StoredBody& sb){return sb.id==id;}))it=body_dynamics_.erase(it);
            else ++it;
        }
    }
    bool moved=false,geometry_changed=false;
    Vec3 col_mru_coord{std::numeric_limits<std::int64_t>::max(),0,0};
    const Chunk* col_mru_chunk=nullptr;
    auto reset_col_mru=[&]() noexcept {
        col_mru_coord={std::numeric_limits<std::int64_t>::max(),0,0};
        col_mru_chunk=nullptr;
    };
    auto read_raw_terrain=[&](Vec3 p)->Voxel {
        if(!valid_voxel_position(p))return stone;
        const auto a=address_of(p);
        if(!(a.chunk==col_mru_coord) || !col_mru_chunk) {
            col_mru_coord=a.chunk;
            col_mru_chunk=&world_.chunk_ref(a.chunk);
        }
        return (*col_mru_chunk)[index(a.x,a.y,a.z)];
    };
    auto terrain=[&](Vec3 p) {
        const auto v=read_raw_terrain(p);
        return v!=air && v!=water;
    };

    if((rigid6d_mode_ || has_rigid6d()) && !bodies_.empty()) {
        std::unordered_map<std::uint64_t,RigidState6D> pre_states;
        pre_states.reserve(bodies_.size());
        std::vector<RigidBodySlot6D> slots;
        slots.reserve(bodies_.size());
        for(auto& b:bodies_) {
            pre_states.emplace(b.id,*b.rigid6d);
            const auto& col=body_collider_6d(b);
            slots.push_back({b.id,&b.body.cells(),&col,&(*b.rigid6d)});
        }
        std::vector<RigidStepImpact6D> impacts;
        if(step_rigid6d_simulation(slots,player_actors_,read_raw_terrain,dt,&impacts)) {
            moved=true;
        }
        ++entity_list_epoch_;

        const double clamped_dt=std::clamp(dt,0.005,0.05);
        bool did_fracture_6d=false;

        // 1) Destructive 6-DOF collision against terrain structures (standing trees, branches, weak walls)
        //    and against other 6-DOF bodies: smash foliage/limbs and fell struck trees with momentum transfer!
        for(const auto& imp:impacts) {
            if(did_fracture_6d)break;
            auto bit=std::find_if(bodies_.begin(),bodies_.end(),[&](const StoredBody& sb){return sb.id==imp.body_id;});
            if(bit==bodies_.end() || !bit->rigid6d)continue;
            const auto pre_it=pre_states.find(imp.body_id);
            const RigidState6D pre_st=(pre_it!=pre_states.end())?pre_it->second:*bit->rigid6d;
            const auto& col=body_collider_6d(*bit);

            const Vec3d r_pre=imp.contact_world-pre_st.com_pos;
            const Vec3d v_pre_at=pre_st.lin_vel+pre_st.ang_vel.cross(r_pre);
            const double speed_pre=std::max(imp.normal_speed,v_pre_at.norm());
            const double avail_energy=0.5*col.mass.mass_kg*speed_pre*speed_pre;

            // 1a. World obstacle penetration (smash standing tree branches/foliage & chop/fell second tree!)
            if(imp.hit_terrain && avail_energy>=250.0 && speed_pre>=6.0) {
                std::unordered_map<Vec3,Chunk,Vec3Hash> w_changed;
                auto w_read=[&](Vec3 p)->Voxel {
                    auto a=address_of(p);
                    auto it=w_changed.find(a.chunk);if(it!=w_changed.end())return it->second[index(a.x,a.y,a.z)];
                    return read_raw_terrain(p);
                };
                PendingBondDamage w_pending_bonds;
                auto w_damaged=terrain_damage_query(storage_,world_,w_read,w_pending_bonds);
                auto w_bonded=intact_faces(w_damaged);
                auto w_write=[&](Vec3 p,Voxel v) {
                    if(!w_pending_bonds.empty() && w_read(p)!=v)w_pending_bonds.forget(p);
                    auto a=address_of(p);
                    auto it=w_changed.find(a.chunk);
                    if(it==w_changed.end())it=w_changed.emplace(a.chunk,world_.chunk_ref(a.chunk)).first;
                    it->second[index(a.x,a.y,a.z)]=v;
                };

                auto world_voxel_break_energy=[&](Vec3 q,Voxel raw_v)->double {
                    if(raw_v==air || raw_v==water || is_water(raw_v))return 0.0;
                    if(world_.is_ground_anchor(q,raw_v))return 1e18;
                    const Voxel mv=material_of(raw_v);
                    if(is_foliage(mv) || mv==snow || mv==moss)return 110.0;
                    if(mv==red_lamp || mv==green_lamp || mv==blue_lamp)return 550.0;
                    if(mv==peat || is_loose_granular(mv) || mv==silt)return 1800.0;
                    if(mv==ice)return 3200.0;
                    if(is_wood_or_bark(mv)) {
                        unsigned wood_adj=0;
                        for(auto d:dirs) {
                            const Vec3 nb{q.x+d.x,q.y+d.y,q.z+d.z};
                            if(valid_voxel_position(nb) && is_wood_or_bark(material_of(w_read(nb))))++wood_adj;
                        }
                        if(wood_adj<=2)return 1300.0; // thin twig / branch
                        if(wood_adj<=4)return 4200.0; // bough / slender stem
                        return 10500.0;               // thick standing trunk voxel
                    }
                    if(is_cohesive_soil(mv)) {
                        // Surface soil bank / sod overhang yields to heavy impacts, flat ground resists
                        const Vec3 above{q.x,q.y+1,q.z};
                        const Vec3 below{q.x,q.y-1,q.z};
                        if(valid_voxel_position(below) && w_read(below)==air)return 3800.0;
                        if(valid_voxel_position(above) && w_read(above)==air && avail_energy>=90000.0)return 24000.0;
                        return 1e18;
                    }
                    if(mv==tuff)return 160000.0;
                    if(mv==limestone || mv==sandstone || mv==terracotta)return 220000.0;
                    return 380000.0; // stone / granite / basalt / obsidian
                };

                struct WorldHitCand { Vec3 pos; Voxel mat; double cost; double dist2; };
                std::vector<WorldHitCand> wcands;
                const Vec3 epicentre=imp.hit_terrain_cell;
                const Vec3d sweep_center=imp.contact_world+imp.impact_dir*1.1;
                const int scan_r=(avail_energy>=80000.0)?4:3;
                for(int dz=-scan_r;dz<=scan_r;++dz) {
                    for(int dy=-scan_r;dy<=scan_r;++dy) {
                        for(int dx=-scan_r;dx<=scan_r;++dx) {
                            const Vec3 q{epicentre.x+dx,epicentre.y+dy,epicentre.z+dz};
                            if(!valid_voxel_position(q) || external_blocked(q))continue;
                            const Voxel rv=w_read(q);
                            if(rv==air || rv==water || is_water(rv) || is_grain(rv))continue;
                            const Vec3d qc{double(q.x)+0.5,double(q.y)+0.5,double(q.z)+0.5};
                            const double d2=(qc-sweep_center).norm_sq();
                            if(d2>double(scan_r*scan_r)+2.5)continue;
                            const double cost=world_voxel_break_energy(q,rv);
                            if(cost>0.0 && cost<=avail_energy) {
                                wcands.push_back({q,material_of(rv),cost,d2});
                            }
                        }
                    }
                }
                if(!wcands.empty()) {
                    std::sort(wcands.begin(),wcands.end(),[](const WorldHitCand& a,const WorldHitCand& b){
                        // Prioritize directly impacted zone first, breaking weaker foliage/limbs effortlessly
                        const double sa=a.dist2*400.0+a.cost*0.25;
                        const double sb=b.dist2*400.0+b.cost*0.25;
                        return sa<sb;
                    });
                    double spent_e=0.0;
                    std::vector<Vec3> smashed_positions;
                    std::vector<Vec3> new_grains;
                    for(const auto& wc:wcands) {
                        if(smashed_positions.size()>=96)break;
                        if(spent_e+wc.cost>avail_energy*0.92)continue;
                        spent_e+=wc.cost;
                        smashed_positions.push_back(wc.pos);
                        w_write(wc.pos,make_grain(soil_grain_material(wc.mat)));
                        new_grains.push_back(wc.pos);
                    }

                    if(!smashed_positions.empty()) {
                        std::vector<StoredBody> next_bodies=bodies_;
                        auto next_id=next_id_;

                        auto attach_foliage_w=[&](std::vector<Vec3>& core_cells,const std::unordered_set<Vec3,Vec3Hash>& taken) {
                            std::unordered_set<Vec3,Vec3Hash> in_c(core_cells.begin(),core_cells.end());
                            std::vector<std::pair<Vec3,int>> q;q.reserve(core_cells.size());
                            for(auto p:core_cells)q.push_back({p,0});
                            for(std::size_t qi=0;qi<q.size() && core_cells.size()<VoxelBody::max_voxels;++qi) {
                                const auto [cur,dep]=q[qi];if(dep>=24)continue;
                                for(auto d:dirs) {
                                    const Vec3 nb{cur.x+d.x,cur.y+d.y,cur.z+d.z};
                                    if(!valid_voxel_position(nb) || in_c.contains(nb) || taken.contains(nb))continue;
                                    const Voxel nv=w_read(nb);
                                    if(!is_foliage(material_of(nv)) || is_grain(nv))continue;
                                    bool ext_wood=false;
                                    for(auto d2:dirs) {
                                        const Vec3 wnb{nb.x+d2.x,nb.y+d2.y,nb.z+d2.z};
                                        if(valid_voxel_position(wnb) && !in_c.contains(wnb) && !taken.contains(wnb) && is_wood_or_bark(material_of(w_read(wnb)))) {
                                            ext_wood=true;break;
                                        }
                                    }
                                    if(ext_wood)continue;
                                    in_c.insert(nb);core_cells.push_back(nb);q.push_back({nb,dep+1});
                                }
                            }
                        };

                        double spawned_mass_kg=0.0;
                        auto spawn_struck_component=[&](const std::vector<Vec3>& comp_cells)->bool {
                            if(comp_cells.empty())return true;
                            const Vec3 orig=comp_cells.front();
                            std::vector<BodyCell> vox;vox.reserve(comp_cells.size());
                            for(auto p:comp_cells)vox.push_back({{p.x-orig.x,p.y-orig.y,p.z-orig.z},material_of(w_read(p))});
                            auto nbody=VoxelBody::create(orig,vox);
                            if(!nbody)return true;
                            if(should_convert_to_grains_6d(*nbody) || next_bodies.size()>=body_limit || next_id==std::numeric_limits<std::uint64_t>::max()) {
                                for(auto p:comp_cells) {
                                    w_write(p,make_grain(soil_grain_material(w_read(p))));
                                    new_grains.push_back(p);
                                }
                                return true;
                            }
                            if(storage_.broken_bonds().size() || !w_pending_bonds.empty()) {
                                nbody=inherit_terrain_damage(*nbody,w_damaged);
                                if(!nbody)return false;
                            }
                            for(auto p:comp_cells)w_write(p,air);
                            RigidState6D nst=make_initial_rigid6d(*nbody,&epicentre);
                            const MassProps6D nmp=MassProps6D::compute(nbody->cells());
                            spawned_mass_kg+=nmp.mass_kg;
                            // Impart real inelastic impact momentum & torque from the striking body!
                            const double transfer=std::clamp(col.mass.mass_kg/(col.mass.mass_kg+nmp.mass_kg),0.18,0.82);
                            const Vec3d push_v=imp.impact_dir*(speed_pre*transfer*0.65);
                            nst.lin_vel+=push_v;
                            const Vec3d hit_arm=imp.contact_world-nst.com_pos;
                            const Mat3d inv_in=nmp.world_inv_inertia(nst.orient.to_mat3());
                            nst.ang_vel+=inv_in.mul(hit_arm.cross(push_v*nmp.mass_kg*0.55));
                            const double av=nst.ang_vel.norm();
                            if(av>RigidState6D::max_angular_speed)nst.ang_vel*=(RigidState6D::max_angular_speed/av);
                            next_bodies.push_back({next_id++,std::move(*nbody),std::nullopt,nst});
                            return true;
                        };

                        auto w_chunk_mod=[&](Vec3 ck) noexcept {
                            return w_changed.contains(ck) || world_.has_chunk(ck);
                        };
                        auto w_intact_surface_anchor=[&](Vec3 p,Voxel v) noexcept {
                            const auto a=address_of(p);
                            if(!w_chunk_mod(a.chunk) && (a.y>0 || !w_chunk_mod({a.chunk.x,a.chunk.y-1,a.chunk.z}))) {
                                return world_.is_intact_ground_anchor(p,v);
                            }
                            return false;
                        };

                        // Extract any severed or bond-overloaded structures (e.g. felled second tree!)
                        std::unordered_set<Vec3,Vec3Hash> extracted_w,examined_sup_w;
                        for(auto hole:smashed_positions) {
                            for(auto d:dirs) {
                                const Vec3 seed{hole.x+d.x,hole.y+d.y,hole.z+d.z};
                                if(!valid_voxel_position(seed) || extracted_w.contains(seed) || examined_sup_w.contains(seed))continue;
                                const Voxel sr=w_read(seed);
                                if(is_grain(sr) || !structural_material(sr) || world_.is_ground_anchor(seed,sr) || w_intact_surface_anchor(seed,sr))continue;
                                const Voxel seed_mat=material_of(sr);
                                const bool s_fol=is_foliage(seed_mat);
                                const bool s_tree=s_fol || is_wood_or_bark(seed_mat);
                                std::vector<Vec3> exam;
                                exam.reserve(256);
                                bool seen_anchor=false;
                                bool hit_intact_continent=false;
                                auto comp=find_structure(seed,[&](Vec3 p){
                                    auto v=w_read(p);
                                    if(is_loose_granular(v) || is_grain(v))return StructureCell::empty;
                                    if(!structural_material(v))return StructureCell::empty;
                                    const Voxel mv=material_of(v);
                                    if(!s_fol && is_foliage(mv))return StructureCell::empty;
                                    if(world_.is_ground_anchor(p,v)){seen_anchor=true;return StructureCell::anchor;}
                                    if(w_intact_surface_anchor(p,v)){
                                        seen_anchor=true;
                                        if(!s_tree)hit_intact_continent=true;
                                        return StructureCell::anchor;
                                    }
                                    if(s_tree && !is_wood_or_bark(mv) && !is_foliage(mv)) {
                                        unsigned solid_n=0;
                                        for(auto d2:dirs) {
                                            const Vec3 q2{p.x+d2.x,p.y+d2.y,p.z+d2.z};
                                            if(valid_voxel_position(q2)) {
                                                const Voxel qv=w_read(q2);
                                                if(qv!=air && qv!=water && !is_water(qv) && !is_grain(qv))++solid_n;
                                            }
                                        }
                                        if(solid_n>=4){seen_anchor=true;return StructureCell::anchor;}
                                    }
                                    if(seen_anchor && exam.size()>3072)return StructureCell::anchor;
                                    exam.push_back(p);return StructureCell::rigid;
                                },VoxelBody::max_voxels,(storage_.broken_bonds().size() || !w_pending_bonds.empty())?StructureBondQuery(w_bonded):StructureBondQuery{});

                                if(comp.status==StructureStatus::detached && !comp.cells.empty()) {
                                    std::vector<Vec3> full=comp.cells;
                                    if(!s_fol)attach_foliage_w(full,extracted_w);
                                    if(spawn_struck_component(full))
                                        for(auto p:full)extracted_w.insert(p);
                                    continue;
                                }
                                if(!hit_intact_continent && !exam.empty() && exam.size()<=3072) {
                                    std::unordered_set<Vec3,Vec3Hash> in_sub;
                                    in_sub.reserve(exam.size()*2);
                                    std::int64_t sub_base_y=seed.y;
                                    for(auto ep:exam){in_sub.insert(ep);sub_base_y=std::min(sub_base_y,ep.y);}
                                    if(!s_fol) {
                                        std::vector<Vec3> cv=exam;
                                        attach_foliage_w(cv,extracted_w);
                                        for(auto fp:cv)in_sub.insert(fp);
                                    }
                                    if(in_sub.size()<=4608) {
                                        std::vector<BodyCell> lcells;lcells.reserve(in_sub.size());
                                        for(auto wp:in_sub)lcells.push_back({{wp.x-seed.x,wp.y-seed.y,wp.z-seed.z},material_of(w_read(wp))});
                                        // Apply impact shock multiplier + lateral bending moment on struck tree stems!
                                        const double shock=std::clamp(1.0+avail_energy/65000.0,1.0,6.0);
                                        const double lever_arm=s_tree
                                            ? (std::hypot(double(epicentre.x-seed.x),double(epicentre.z-seed.z))+
                                               0.75*static_cast<double>(std::clamp<std::int64_t>(epicentre.y-sub_base_y,0,24)))
                                            : 0.0;
                                        const double stem_torque=std::clamp(1.0+(1.15+avail_energy/22000.0)*lever_arm,1.0,28.0);
                                        auto lres=plan_anchored_load(
                                            seed,lcells,
                                            [&](Vec3 wp)->Voxel {
                                                if(!valid_voxel_position(wp) || in_sub.contains(wp) || extracted_w.contains(wp))return air;
                                                const Voxel rv=w_read(wp);
                                                if(rv==air || rv==water || is_water(rv) || is_grain(rv) || is_loose_granular(rv))return air;
                                                if(!s_fol && is_foliage(material_of(rv)))return air;
                                                return material_of(rv);
                                            },
                                            [&](Vec3 lp,Voxel mv)->std::uint64_t {
                                                const Vec3 wp{seed.x+lp.x,seed.y+lp.y,seed.z+lp.z};
                                                const double d2=double((wp.x-epicentre.x)*(wp.x-epicentre.x)+(wp.y-epicentre.y)*(wp.y-epicentre.y)+(wp.z-epicentre.z)*(wp.z-epicentre.z));
                                                double mult=(d2<=25.0)?shock:1.0;
                                                if(s_tree && !is_foliage(mv))mult=std::max(mult,stem_torque);
                                                return static_cast<std::uint64_t>(double(default_voxel_mass_grams(mv))*mult);
                                            },
                                            realistic_bond_strength,4608,(storage_.broken_bonds().size() || !w_pending_bonds.empty())?BrokenBondQuery(w_damaged):BrokenBondQuery{}
                                        );
                                        if(lres.valid && (!lres.failed_bonds.empty() || lres.fractured)) {
                                            w_pending_bonds.add(lres.failed_bonds);
                                            for(const auto& dc:lres.detached_components) {
                                                std::vector<Vec3> wc;wc.reserve(dc.size());
                                                for(const auto& bc:dc) {
                                                    const Vec3 wp{seed.x+bc.position.x,seed.y+bc.position.y,seed.z+bc.position.z};
                                                    wc.push_back(wp);extracted_w.insert(wp);
                                                }
                                                if(!spawn_struck_component(wc))
                                                    for(auto p:wc)extracted_w.erase(p);
                                            }
                                            continue;
                                        }
                                    }
                                }
                                for(auto ep:exam) {
                                    if(is_foliage(material_of(w_read(ep)))==s_fol)examined_sup_w.insert(ep);
                                }
                            }
                        }
                        if(!extracted_w.empty() || !smashed_positions.empty()) {
                            std::vector<Vec3> oq_w;
                            auto push_nb_w=[&](const Vec3 p) {
                                for(auto d:dirs) {
                                    const Vec3 nb{p.x+d.x,p.y+d.y,p.z+d.z};
                                    if(!valid_voxel_position(nb) || extracted_w.contains(nb))continue;
                                    const Voxel nv=w_read(nb);
                                    const Voxel nm=material_of(nv);
                                    if(!is_grain(nv) && (is_wood_or_bark(nm) || is_foliage(nm)))oq_w.push_back(nb);
                                }
                            };
                            for(const Vec3 ep:extracted_w)push_nb_w(ep);
                            for(const Vec3 sp:smashed_positions)push_nb_w(sp);
                            std::unordered_set<Vec3,Vec3Hash> ver_wood_w,ver_leaf_w;
                            for(std::size_t oi=0;oi<oq_w.size();++oi) {
                                const Vec3 oseed=oq_w[oi];
                                if(extracted_w.contains(oseed))continue;
                                const Voxel sraw=w_read(oseed);
                                if(sraw==air || is_grain(sraw))continue;
                                const Voxel smat=material_of(sraw);
                                if(is_wood_or_bark(smat)) {
                                    if(ver_wood_w.contains(oseed) || world_.is_ground_anchor(oseed,sraw) || w_intact_surface_anchor(oseed,sraw))continue;
                                    std::vector<Vec3> wex;
                                    bool seen_anc=false;
                                    auto wcomp=find_structure(oseed,[&](Vec3 p){
                                        const Voxel v=w_read(p);
                                        if(is_loose_granular(v) || is_grain(v) || !structural_material(v))return StructureCell::empty;
                                        const Voxel mv=material_of(v);
                                        if(is_foliage(mv))return StructureCell::empty;
                                        if(world_.is_ground_anchor(p,v) || w_intact_surface_anchor(p,v)){seen_anc=true;return StructureCell::anchor;}
                                        if(!is_wood_or_bark(mv)) {
                                            unsigned solid_n=0;
                                            for(auto d2:dirs) {
                                                const Vec3 q2{p.x+d2.x,p.y+d2.y,p.z+d2.z};
                                                if(valid_voxel_position(q2)) {
                                                    const Voxel qv=w_read(q2);
                                                    if(qv!=air && qv!=water && !is_water(qv) && !is_grain(qv))++solid_n;
                                                }
                                            }
                                            if(solid_n>=4){seen_anc=true;return StructureCell::anchor;}
                                        }
                                        if(seen_anc && wex.size()>4096)return StructureCell::anchor;
                                        wex.push_back(p);return StructureCell::rigid;
                                    },VoxelBody::max_voxels,(storage_.broken_bonds().size() || !w_pending_bonds.empty())?StructureBondQuery(w_bonded):StructureBondQuery{});
                                    if(wcomp.status==StructureStatus::detached && !wcomp.cells.empty()) {
                                        std::vector<Vec3> full=wcomp.cells;
                                        attach_foliage_w(full,extracted_w);
                                        if(spawn_struck_component(full)) {
                                            for(const Vec3 fp:full)extracted_w.insert(fp);
                                            // Earlier canopy checks may have used this wood as support.
                                            ver_leaf_w.clear();
                                            for(const Vec3 fp:full)push_nb_w(fp);
                                        }
                                    } else {
                                        ver_wood_w.insert(wex.begin(),wex.end());
                                    }
                                } else if(is_foliage(smat)) {
                                    if(ver_leaf_w.contains(oseed))continue;
                                    auto plan=plan_foliage_support(oseed,w_read,[&](Vec3 p){return extracted_w.contains(p);});
                                    ver_leaf_w.insert(plan.supported.begin(),plan.supported.end());
                                    if(plan.complete) {
                                        for(const Vec3 lp:plan.loose) {
                                            const Voxel lv=w_read(lp);
                                            if(lv!=air && !is_grain(lv)) {
                                                w_write(lp,make_grain(material_of(lv)));
                                                new_grains.push_back(lp);
                                                extracted_w.insert(lp);
                                            }
                                        }
                                        for(const Vec3 lp:plan.loose)push_nb_w(lp);
                                    }
                                }
                            }
                        }

                        // Spawning struck pieces can reallocate next_bodies, so
                        // acquire the attacker's iterator only after all spawns.
                        auto att_it=std::find_if(next_bodies.begin(),next_bodies.end(),[&](const StoredBody& sb){return sb.id==imp.body_id;});
                        // Restore the attacker's un-bounced momentum ONLY when the path ahead along pre_st.lin_vel
                        // was actually cleared (never re-inject downward velocity into solid rock right under crushed leaves!).
                        if(att_it!=next_bodies.end() && att_it->rigid6d) {
                            const Voxel hit_after=valid_voxel_position(imp.hit_terrain_cell)?w_read(imp.hit_terrain_cell):Voxel(stone);
                            bool path_cleared=(hit_after==air || hit_after==water || is_water(hit_after) || is_grain(hit_after));
                            if(path_cleared && pre_st.lin_vel.y<-4.0) {
                                const Vec3 under_hit{imp.hit_terrain_cell.x,imp.hit_terrain_cell.y-1,imp.hit_terrain_cell.z};
                                if(valid_voxel_position(under_hit)) {
                                    const Voxel uv=w_read(under_hit);
                                    if(uv!=air && uv!=water && !is_water(uv) && !is_grain(uv) && !is_foliage(material_of(uv))) {
                                        path_cleared=false;
                                    }
                                }
                            }
                            const double mass_ratio=col.mass.mass_kg/std::max(1.0,col.mass.mass_kg+spawned_mass_kg*0.75);
                            const double e_ratio=std::clamp(1.0-spent_e/std::max(1.0,avail_energy),0.06,0.96);
                            const double keep=std::sqrt(e_ratio)*mass_ratio;
                            if(e_ratio>0.22 && path_cleared) {
                                att_it->rigid6d->lin_vel=pre_st.lin_vel*keep;
                                att_it->rigid6d->ang_vel=pre_st.ang_vel*keep;
                                att_it->rigid6d->sleeping=false;
                                att_it->rigid6d->sleep_time=0.0;
                            }
                        }

                        // Ensure grains do not overlap any rigid body's cells using O(1) inverse-pose lookup
                        struct FastBodyPose {
                            Vec3d com,lcom;
                            Mat3d r_inv;
                            const VoxelBody::Cells* cells;
                        };
                        std::vector<FastBodyPose> poses;
                        poses.reserve(next_bodies.size());
                        for(const auto& nb:next_bodies) {
                            if(!nb.rigid6d)continue;
                            poses.push_back({nb.rigid6d->com_pos,nb.rigid6d->local_com,nb.rigid6d->orient.to_mat3().transpose(),&nb.body.cells()});
                        }
                        auto hits_any_body=[&](Vec3 gp) {
                            const Vec3d wc{double(gp.x)+0.5,double(gp.y)+0.5,double(gp.z)+0.5};
                            for(const auto& fp:poses) {
                                const Vec3d lp=fp.lcom+fp.r_inv.mul(wc-fp.com);
                                if(fp.cells->contains({static_cast<std::int64_t>(std::floor(lp.x)),
                                                       static_cast<std::int64_t>(std::floor(lp.y)),
                                                       static_cast<std::int64_t>(std::floor(lp.z))})) {
                                    return true;
                                }
                            }
                            return false;
                        };
                        for(auto gp:new_grains) {
                            if(hits_any_body(gp))w_write(gp,air);
                        }

                        std::size_t new_cks=0;
                        for(const auto& [ck,_]:w_changed)if(!world_.has_chunk(ck))++new_cks;
                        if(new_cks<=world_.remaining_chunks()) {
                            std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(w_changed.size());
                            for(auto& e:w_changed)updates.push_back(e);
                            std::string error;
                            const auto new_bonds=w_pending_bonds.list();
                            const bool pub_ok=storage_.fast_io()
                                ? storage_.stage_fast_chunks_and_mark_bodies(world_,updates,true,true,error,new_bonds)
                                : storage_.set_scene(world_,updates,next_bodies,error,new_bonds);
                            if(pub_ok) {
                                bodies_=std::move(next_bodies);
                                next_id_=next_id;
                                reset_col_mru();
                                for(auto gp:new_grains)if(is_grain(world_.get(gp)))active_grains_.insert(gp);
                                for(auto sp:smashed_positions)wake_region(sp,2);
                                refresh_entities();
                                dirty_=storage_.fast_io();
                                moved=true;
                                did_fracture_6d=true;
                                break;
                            } else if(storage_.poisoned()) {
                                throw std::runtime_error("6-DOF world impact transaction failed: "+error);
                            }
                        }
                    }
                }
            }

            // 1b. Body-vs-Body destructive branch/neck shearing when a heavy falling tree slams another 6-DOF body!
            if(!did_fracture_6d && imp.hit_body && avail_energy>=1800.0 && speed_pre>=10.0) {
                auto victim_it=std::find_if(bodies_.begin(),bodies_.end(),[&](const StoredBody& sb){return sb.id==imp.other_body_id;});
                if(victim_it!=bodies_.end() && victim_it->rigid6d && victim_it->body.cells().size()>=20) {
                    const RigidState6D vst=*victim_it->rigid6d;
                    const Mat3d vrot=vst.orient.to_mat3();
                    struct VHit { Vec3 lp; Voxel mv; double cost; double d2; };
                    std::vector<VHit> vcands;
                    for(const auto& [lp,raw_lv]:victim_it->body.cells()) {
                        const Vec3d wp=vst.com_pos+vrot.mul(Vec3d{double(lp.x)+0.5,double(lp.y)+0.5,double(lp.z)+0.5}-vst.local_com);
                        const double d2=(wp-imp.contact_world).norm_sq();
                        if(d2>16.0)continue;
                        const Voxel mv=material_of(raw_lv);
                        double cost=0.0;
                        if(is_foliage(mv) || mv==snow || mv==moss)cost=110.0;
                        else if(mv==red_lamp || mv==green_lamp || mv==blue_lamp)cost=500.0;
                        else if(is_wood_or_bark(mv)) {
                            unsigned wadj=0;
                            for(auto d:dirs) {
                                auto nit=victim_it->body.cells().find({lp.x+d.x,lp.y+d.y,lp.z+d.z});
                                if(nit!=victim_it->body.cells().end() && is_wood_or_bark(material_of(nit->second)))++wadj;
                            }
                            if(wadj<=2)cost=1400.0;
                            else if(wadj<=4 && avail_energy>=95000.0)cost=8500.0;
                            else if(avail_energy>=180000.0)cost=16000.0;
                        } else if(avail_energy>=180000.0) {
                            unsigned sadj=0;
                            for(auto d:dirs)if(victim_it->body.cells().contains({lp.x+d.x,lp.y+d.y,lp.z+d.z}))++sadj;
                            if(sadj<=3)cost=18000.0;
                        }
                        if(cost>0.0 && cost<=avail_energy)vcands.push_back({lp,mv,cost,d2});
                    }
                    if(!vcands.empty()) {
                        std::sort(vcands.begin(),vcands.end(),[](const VHit& a,const VHit& b){return (a.d2*300.0+a.cost*0.2)<(b.d2*300.0+b.cost*0.2);});
                        std::vector<BodyCell> vedits;
                        std::vector<std::pair<Vec3,Voxel>> vdebris;
                        double vspent=0.0;
                        const std::size_t vmax=std::min<std::size_t>(56,victim_it->body.cells().size()-1);
                        for(const auto& vc:vcands) {
                            if(vedits.size()>=vmax || vspent+vc.cost>avail_energy*0.85)continue;
                            vedits.push_back({vc.lp,air});
                            vspent+=vc.cost;
                            const Vec3d cw=vst.com_pos+vrot.mul(Vec3d{double(vc.lp.x)+0.5,double(vc.lp.y)+0.5,double(vc.lp.z)+0.5}-vst.local_com);
                            vdebris.emplace_back(Vec3{static_cast<std::int64_t>(std::floor(cw.x)),static_cast<std::int64_t>(std::floor(cw.y)),static_cast<std::int64_t>(std::floor(cw.z))},make_grain(soil_grain_material(vc.mv)));
                        }
                        if(!vedits.empty()) {
                            if(auto vparts=victim_it->body.edited(vedits)) {
                                const std::uint64_t vid=victim_it->id;
                                std::vector<StoredBody> next_bodies;
                                next_bodies.reserve(bodies_.size()+vparts->size());
                                for(const auto& ob:bodies_)if(ob.id!=vid)next_bodies.push_back(ob);
                                auto next_id=next_id_;bool kept_v=false,cap_ok=true;
                                for(auto& part:*vparts) {
                                    if(should_convert_to_grains_6d(part)) {
                                        for(const auto& [lp,lv]:part.cells()) {
                                            if(vdebris.size()>=384)break;
                                            const Vec3d cw=vst.com_pos+vrot.mul(Vec3d{double(lp.x)+0.5,double(lp.y)+0.5,double(lp.z)+0.5}-vst.local_com);
                                            vdebris.emplace_back(Vec3{static_cast<std::int64_t>(std::floor(cw.x)),static_cast<std::int64_t>(std::floor(cw.y)),static_cast<std::int64_t>(std::floor(cw.z))},make_grain(soil_grain_material(lv)));
                                        }
                                        continue;
                                    }
                                    if(next_bodies.size()>=body_limit || (kept_v && next_id==std::numeric_limits<std::uint64_t>::max())){cap_ok=false;break;}
                                    const MassProps6D mp=MassProps6D::compute(part.cells());
                                    RigidState6D cst{};
                                    cst.local_com=mp.local_com;
                                    const Vec3d arm_w=vrot.mul(mp.local_com-vst.local_com);
                                    cst.com_pos=vst.com_pos+arm_w;
                                    cst.orient=vst.orient;
                                    cst.lin_vel=vst.lin_vel+vst.ang_vel.cross(arm_w)+imp.impact_dir*(speed_pre*0.25);
                                    cst.ang_vel=vst.ang_vel;
                                    next_bodies.push_back({kept_v?next_id++:vid,std::move(part),std::nullopt,cst});
                                    kept_v=true;
                                }
                                if(cap_ok) {
                                    auto att2=std::find_if(next_bodies.begin(),next_bodies.end(),[&](const StoredBody& sb){return sb.id==imp.body_id;});
                                    if(att2!=next_bodies.end() && att2->rigid6d) {
                                        const double keep=std::sqrt(std::clamp(1.0-vspent/std::max(1.0,avail_energy),0.15,0.92));
                                        const double post_vy=att2->rigid6d->lin_vel.y;
                                        att2->rigid6d->lin_vel=pre_st.lin_vel*keep;
                                        if(imp.hit_terrain && att2->rigid6d->lin_vel.y<post_vy) {
                                            att2->rigid6d->lin_vel.y=post_vy;
                                        }
                                        att2->rigid6d->ang_vel=pre_st.ang_vel*keep;
                                    }
                                    struct FastBodyPoseB { Vec3d com,lcom; Mat3d r_inv; const VoxelBody::Cells* cells; };
                                    std::vector<FastBodyPoseB> poses_b;
                                    poses_b.reserve(next_bodies.size());
                                    for(const auto& nb:next_bodies) {
                                        if(!nb.rigid6d)continue;
                                        poses_b.push_back({nb.rigid6d->com_pos,nb.rigid6d->local_com,nb.rigid6d->orient.to_mat3().transpose(),&nb.body.cells()});
                                    }
                                    auto hits_body_b=[&](Vec3 gp) {
                                        const Vec3d wc{double(gp.x)+0.5,double(gp.y)+0.5,double(gp.z)+0.5};
                                        for(const auto& fp:poses_b) {
                                            const Vec3d lp=fp.lcom+fp.r_inv.mul(wc-fp.com);
                                            if(fp.cells->contains({static_cast<std::int64_t>(std::floor(lp.x)),
                                                                   static_cast<std::int64_t>(std::floor(lp.y)),
                                                                   static_cast<std::int64_t>(std::floor(lp.z))})) return true;
                                        }
                                        return false;
                                    };
                                    std::unordered_map<Vec3,Chunk,Vec3Hash> d_ch;
                                    std::vector<Vec3> sp_gr;
                                    static constexpr std::array<Vec3,6> kPr={Vec3{0,0,0},Vec3{0,1,0},Vec3{1,0,0},Vec3{-1,0,0},Vec3{0,0,1},Vec3{0,0,-1}};
                                    for(const auto& [bp,gv]:vdebris) {
                                        for(const auto& off:kPr) {
                                            const Vec3 cand{bp.x+off.x,bp.y+off.y,bp.z+off.z};
                                            if(!valid_voxel_position(cand) || hits_body_b(cand) || external_blocked(cand))continue;
                                            auto a=address_of(cand);auto cit=d_ch.find(a.chunk);
                                            if(cit==d_ch.end())cit=d_ch.emplace(a.chunk,world_.chunk_ref(a.chunk)).first;
                                            auto& dst=cit->second[index(a.x,a.y,a.z)];
                                            if(dst==air){dst=gv;sp_gr.push_back(cand);break;}
                                        }
                                    }
                                    std::size_t ncks=0;for(const auto& [ck,_]:d_ch)if(!world_.has_chunk(ck))++ncks;
                                    if(ncks<=world_.remaining_chunks()) {
                                        std::sort(next_bodies.begin(),next_bodies.end(),[](const StoredBody& a,const StoredBody& b){return a.id<b.id;});
                                        std::vector<std::pair<Vec3,Chunk>> up;up.reserve(d_ch.size());for(auto& e:d_ch)up.push_back(e);
                                        std::string error;
                                        const bool pub_ok=storage_.fast_io()
                                            ? storage_.stage_fast_chunks_and_mark_bodies(world_,up,true,true,error)
                                            : storage_.set_scene(world_,up,next_bodies,error);
                                        if(pub_ok) {
                                            bodies_=std::move(next_bodies);next_id_=next_id;
                                            reset_col_mru();
                                            for(auto gp:sp_gr)active_grains_.insert(gp);
                                            refresh_entities();dirty_=storage_.fast_io();moved=true;did_fracture_6d=true;break;
                                        } else if(storage_.poisoned()) {
                                            throw std::runtime_error("6-DOF body impact transaction failed: "+error);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // 2) Self canopy crushing & cantilevered branch buckling under the body's OWN weight and impact!
        //    Leaves never act like concrete wheels: pressed leaves crush immediately into grains, and
        //    overloaded thin branches supporting a heavy trunk snap off cleanly at the overloaded joint!
        for(const auto& imp:impacts) {
            if(did_fracture_6d)break;
            auto bit=std::find_if(bodies_.begin(),bodies_.end(),[&](const StoredBody& sb){return sb.id==imp.body_id;});
            if(bit==bodies_.end() || !bit->rigid6d || bit->body.cells().size()<16)continue;
            const auto& col=body_collider_6d(*bit);
            const RigidState6D parent_st=*bit->rigid6d;
            const Mat3d parent_rot=parent_st.orient.to_mat3();

            // Equivalent normal contact force in grams (combines static trunk weight + dynamic impact!)
            const double static_force_grams=(imp.normal_impulse/clamped_dt)*(1000.0/98.0);
            const double kinetic_grams=col.mass.mass_kg*1000.0*(imp.normal_speed*imp.normal_speed)/320.0;
            const double contact_load_grams=static_force_grams+kinetic_grams;

            // Coalesce soft canopy shedding into natural 60 ms cascades so falling crowns do not
            // invalidate geometry revisions & client meshes 50 times per second!
            if(auto cc_it=next_canopy_crush_.find(imp.body_id);
               cc_it!=next_canopy_crush_.end() && grain_tick_<cc_it->second && imp.normal_speed<28.0) {
                continue;
            }

            struct SelfBreakCand { Vec3 lp; Voxel mv; int prio; double dist2; };
            std::vector<SelfBreakCand> scands;
            std::unordered_set<Vec3,Vec3Hash> seen_lp;
            const auto& body_cells_map=bit->body.cells();

            auto consider_self_cell=[&](Vec3 lp) {
                if(!seen_lp.insert(lp).second)return;
                const Voxel raw_cell=col.voxel_at(lp,&body_cells_map);
                if(raw_cell==air)return;
                const Voxel mv=material_of(raw_cell);
                const Vec3d wp=parent_st.com_pos+parent_rot.mul(Vec3d{double(lp.x)+0.5,double(lp.y)+0.5,double(lp.z)+0.5}-parent_st.local_com);
                const double d2=(wp-imp.contact_world).norm_sq();
                if(d2>64.0 && wp.y>imp.contact_world.y+2.5)return;

                // Verify this voxel is actually touching solid non-grain terrain/obstacle
                // (never shatter mid-air foliage just because the trunk butt rests on its stump,
                // and never treat falling grains as rigid ground!).
                auto solid_non_grain = [&](Vec3 p) noexcept -> bool {
                    if(!valid_voxel_position(p))return true;
                    const Voxel rv=read_raw_terrain(p);
                    return rv!=air && rv!=water && !is_water(rv) && !is_grain(rv);
                };
                const Vec3 wcell{static_cast<std::int64_t>(std::floor(wp.x)),static_cast<std::int64_t>(std::floor(wp.y)),static_cast<std::int64_t>(std::floor(wp.z))};
                const Vec3 wbelow{wcell.x,wcell.y-1,wcell.z};
                const bool touching_ground=solid_non_grain(wcell) || solid_non_grain(wbelow);

                // Soft canopy / snow / lamps crush ONLY when actually pressed against solid ground/obstacles!
                if(is_foliage(mv) || mv==snow || mv==moss || mv==red_lamp || mv==green_lamp || mv==blue_lamp) {
                    if(touching_ground && (contact_load_grams>=1800.0 || col.mass.mass_kg>=25.0)) {
                        scands.push_back({lp,mv,0,d2});
                    }
                    return;
                }
                if(!touching_ground && d2>16.0)return;

                // Protruding branches / thin limbs buckle when the trunk's weight or impact exceeds bond shear strength!
                unsigned hard_adj=0;
                for(auto d:dirs) {
                    const Voxel nr=col.voxel_at({lp.x+d.x,lp.y+d.y,lp.z+d.z},&body_cells_map);
                    if(nr!=air) {
                        const Voxel nm=material_of(nr);
                        if(!is_foliage(nm) && nm!=snow && nm!=moss)++hard_adj;
                    }
                }
                const BondStrength bs=realistic_bond_strength(mv);
                if(hard_adj<=2 && contact_load_grams>double(bs.horizontal_grams)*double(std::max(1u,hard_adj))) {
                    scands.push_back({lp,mv,1,d2});
                } else if(hard_adj==3 && imp.normal_speed>=32.0 && contact_load_grams>double(bs.horizontal_grams)*3.2) {
                    // Only snap 3-neighbor limbs if they are genuinely cantilevered away from CoM, not compact crate corners!
                    const double arm=(Vec3d{double(lp.x)+0.5,double(lp.y)+0.5,double(lp.z)+0.5}-parent_st.local_com).norm();
                    if(arm>=4.0)scands.push_back({lp,mv,2,d2});
                }
            };

            for(Vec3 lp:imp.stressed_local_cells) {
                consider_self_cell(lp);
                // Also crush immediate neighbor leaves/twigs pressed against the ground around stressed proxies
                for(auto d:dirs)consider_self_cell({lp.x+d.x,lp.y+d.y,lp.z+d.z});
            }
            for(const auto& pr:col.proxies) {
                if(pr.soft_canopy() || pr.thin_limb())consider_self_cell(pr.cell);
            }

            if(scands.empty())continue;
            std::sort(scands.begin(),scands.end(),[](const SelfBreakCand& a,const SelfBreakCand& b){
                if(a.prio!=b.prio)return a.prio<b.prio;
                return a.dist2<b.dist2;
            });

            std::vector<BodyCell> edits;
            std::vector<std::pair<Vec3,Voxel>> debris;
            const std::size_t max_br=std::min<std::size_t>(96,bit->body.cells().size()-1);
            for(const auto& c:scands) {
                if(edits.size()>=max_br)break;
                edits.push_back({c.lp,air});
                const Vec3d cw=parent_st.com_pos+parent_rot.mul(Vec3d{double(c.lp.x)+0.5,double(c.lp.y)+0.5,double(c.lp.z)+0.5}-parent_st.local_com);
                debris.emplace_back(Vec3{static_cast<std::int64_t>(std::floor(cw.x)),static_cast<std::int64_t>(std::floor(cw.y)),static_cast<std::int64_t>(std::floor(cw.z))},make_grain(soil_grain_material(c.mv)));
            }
            if(edits.empty())continue;
            auto parts=bit->body.edited(edits);
            if(!parts)continue;

            std::vector<StoredBody> next_bodies;
            next_bodies.reserve(bodies_.size()+parts->size());
            for(const auto& ob:bodies_)if(ob.id!=imp.body_id)next_bodies.push_back(ob);
            auto next_id=next_id_;bool kept_parent=false,capacity_ok=true;
            for(auto& part:*parts) {
                if(should_convert_to_grains_6d(part)) {
                    for(const auto& [lp,lv]:part.cells()) {
                        if(debris.size()>=512)break;
                        const Vec3d cw=parent_st.com_pos+parent_rot.mul(Vec3d{double(lp.x)+0.5,double(lp.y)+0.5,double(lp.z)+0.5}-parent_st.local_com);
                        debris.emplace_back(Vec3{static_cast<std::int64_t>(std::floor(cw.x)),static_cast<std::int64_t>(std::floor(cw.y)),static_cast<std::int64_t>(std::floor(cw.z))},make_grain(soil_grain_material(lv)));
                    }
                    continue;
                }
                if(next_bodies.size()>=body_limit || (kept_parent && next_id==std::numeric_limits<std::uint64_t>::max())){capacity_ok=false;break;}
                const MassProps6D mp=MassProps6D::compute(part.cells());
                RigidState6D cst{};
                cst.local_com=mp.local_com;
                const Vec3d arm_w=parent_rot.mul(mp.local_com-parent_st.local_com);
                cst.com_pos=parent_st.com_pos+arm_w;
                cst.orient=parent_st.orient;
                cst.lin_vel=parent_st.lin_vel+parent_st.ang_vel.cross(arm_w);
                cst.ang_vel=parent_st.ang_vel;
                cst.sleeping=false;
                cst.sleep_time=0.0;
                next_bodies.push_back({kept_parent?next_id++:imp.body_id,std::move(part),std::nullopt,cst});
                kept_parent=true;
            }
            if(!capacity_ok)continue;

            struct FastBodyPoseC { Vec3d com,lcom; Mat3d r_inv; const VoxelBody::Cells* cells; };
            std::vector<FastBodyPoseC> poses_c;
            poses_c.reserve(next_bodies.size());
            for(const auto& nb:next_bodies) {
                if(!nb.rigid6d)continue;
                poses_c.push_back({nb.rigid6d->com_pos,nb.rigid6d->local_com,nb.rigid6d->orient.to_mat3().transpose(),&nb.body.cells()});
            }
            auto hits_body_c=[&](Vec3 gp) {
                const Vec3d wc{double(gp.x)+0.5,double(gp.y)+0.5,double(gp.z)+0.5};
                for(const auto& fp:poses_c) {
                    const Vec3d lp=fp.lcom+fp.r_inv.mul(wc-fp.com);
                    if(fp.cells->contains({static_cast<std::int64_t>(std::floor(lp.x)),
                                           static_cast<std::int64_t>(std::floor(lp.y)),
                                           static_cast<std::int64_t>(std::floor(lp.z))})) return true;
                }
                return false;
            };
            std::unordered_map<Vec3,Chunk,Vec3Hash> d_changed;
            std::vector<Vec3> sp_grains;
            static constexpr std::array<Vec3,7> kProbes={Vec3{0,0,0},Vec3{0,1,0},Vec3{1,0,0},Vec3{-1,0,0},Vec3{0,0,1},Vec3{0,0,-1},Vec3{0,2,0}};
            for(const auto& [bp,gv]:debris) {
                for(const auto& off:kProbes) {
                    const Vec3 cand{bp.x+off.x,bp.y+off.y,bp.z+off.z};
                    if(!valid_voxel_position(cand) || hits_body_c(cand) || external_blocked(cand))continue;
                    auto a=address_of(cand);
                    auto cit=d_changed.find(a.chunk);
                    if(cit==d_changed.end())cit=d_changed.emplace(a.chunk,world_.chunk_ref(a.chunk)).first;
                    auto& dst=cit->second[index(a.x,a.y,a.z)];
                    if(dst==air) { dst=gv; sp_grains.push_back(cand); break; }
                }
            }
            std::size_t new_cks=0;
            for(const auto& [ck,_]:d_changed)if(!world_.has_chunk(ck))++new_cks;
            if(new_cks<=world_.remaining_chunks()) {
                std::sort(next_bodies.begin(),next_bodies.end(),[](const StoredBody& a,const StoredBody& b){return a.id<b.id;});
                std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(d_changed.size());
                for(auto& e:d_changed)updates.push_back(e);
                std::string error;
                const bool pub_ok=storage_.fast_io()
                    ? storage_.stage_fast_chunks_and_mark_bodies(world_,updates,true,true,error)
                    : storage_.set_scene(world_,updates,next_bodies,error);
                if(pub_ok) {
                    bodies_=std::move(next_bodies);
                    next_id_=next_id;
                    reset_col_mru();
                    for(auto gp:sp_grains)active_grains_.insert(gp);
                    finite_water_settled_=false;
                    refresh_entities();
                    next_canopy_crush_[imp.body_id]=grain_tick_+3;
                    dirty_=storage_.fast_io();
                    moved=true;
                    did_fracture_6d=true;
                    break;
                } else if(storage_.poisoned()) {
                    throw std::runtime_error("6-DOF limb/canopy crush transaction failed: "+error);
                }
            }
        }
        if(moved) {
            if(!world_.grains().empty()) {
                std::unordered_set<Vec3,Vec3Hash> body_occ_set;
                for(const auto& b:bodies_) {
                    if(b.rigid6d && !b.rigid6d->sleeping) {
                        const auto& occ=body_occupancy(b);
                        if(body_occ_set.bucket_count()<body_occ_set.size()+occ.size()) {
                            body_occ_set.reserve(body_occ_set.size()+occ.size()*2+16);
                        }
                        for(const Vec3 q:occ) body_occ_set.insert(q);
                    }
                }
                // Displace any loose grains overlapped by moving 6-DOF bodies out to adjacent free cells
                // (O(awake_body_cells) local chunk scan instead of O(N_bodies * total_world_grains)!)
                if(!body_occ_set.empty()) {
                    std::unordered_map<Vec3,Chunk,Vec3Hash> disp_ch;
                    Vec3 dp_mru_c{std::numeric_limits<std::int64_t>::max(),0,0};
                    const Chunk* dp_mru_ro=nullptr;
                    Chunk* dp_mru_rw=nullptr;
                    auto disp_read=[&](Vec3 p)->Voxel {
                        const auto a=address_of(p);
                        if(!(a.chunk==dp_mru_c) || (!dp_mru_ro && !dp_mru_rw)) {
                            dp_mru_c=a.chunk;
                            auto it=disp_ch.find(a.chunk);
                            if(it!=disp_ch.end()) { dp_mru_rw=&it->second; dp_mru_ro=nullptr; }
                            else { dp_mru_rw=nullptr; dp_mru_ro=&world_.chunk_ref(a.chunk); }
                        }
                        return dp_mru_rw ? (*dp_mru_rw)[index(a.x,a.y,a.z)] : (*dp_mru_ro)[index(a.x,a.y,a.z)];
                    };
                    auto disp_write=[&](Vec3 p,Voxel v) {
                        const auto a=address_of(p);
                        if(!(a.chunk==dp_mru_c) || !dp_mru_rw) {
                            dp_mru_c=a.chunk;
                            auto it=disp_ch.find(a.chunk);
                            if(it==disp_ch.end()) it=disp_ch.emplace(a.chunk,world_.chunk_ref(a.chunk)).first;
                            dp_mru_rw=&it->second;
                            dp_mru_ro=nullptr;
                        }
                        (*dp_mru_rw)[index(a.x,a.y,a.z)]=v;
                    };
                    static constexpr std::array<Vec3,13> kPushDirs={
                        Vec3{1,0,0},Vec3{-1,0,0},Vec3{0,0,1},Vec3{0,0,-1},
                        Vec3{1,1,0},Vec3{-1,1,0},Vec3{0,1,1},Vec3{0,1,-1},
                        Vec3{0,1,0},Vec3{2,0,0},Vec3{-2,0,0},Vec3{0,0,2},Vec3{0,0,-2}
                    };
                    std::vector<Vec3> pushed_from,pushed_to;
                    std::size_t displaced_cnt=0;
                    for(const Vec3 q:body_occ_set) {
                        if(!valid_voxel_position(q)) continue;
                        // Also wake immediately adjacent resting grains so undermined grain piles slide naturally
                        for(auto d:dirs) {
                            const Vec3 adj{q.x+d.x,q.y+d.y,q.z+d.z};
                            if(valid_voxel_position(adj) && !body_occ_set.contains(adj) && is_grain(disp_read(adj))) {
                                active_grains_.insert(adj);
                            }
                        }
                        if(displaced_cnt>=256) continue;
                        const Voxel gv=disp_read(q);
                        if(!is_grain(gv)) continue;
                        const Voxel gm=material_of(gv);
                        const Voxel below_gv=valid_voxel_position({q.x,q.y-1,q.z})?disp_read({q.x,q.y-1,q.z}):Voxel(stone);
                        const bool organic_or_airborne=(is_foliage(gm) || is_wood_or_bark(gm) || gm==snow || gm==moss ||
                                                        below_gv==air || below_gv==water || is_water(below_gv));
                        if(!organic_or_airborne) continue;
                        const unsigned rot_off=static_cast<unsigned>((Vec3Hash{}(q)+grain_tick_)%4u);
                        bool placed_aside=false;
                        for(std::size_t di=0;di<kPushDirs.size();++di) {
                            const std::size_t idx_d=(di<4)?((di+rot_off)&3u):di;
                            const Vec3 cand{q.x+kPushDirs[idx_d].x,q.y+kPushDirs[idx_d].y,q.z+kPushDirs[idx_d].z};
                            if(!valid_voxel_position(cand) || body_occ_set.contains(cand) || external_blocked(cand)) continue;
                            if(disp_read(cand)==air) {
                                disp_write(q,air);
                                disp_write(cand,gv);
                                pushed_from.push_back(q);
                                pushed_to.push_back(cand);
                                placed_aside=true;
                                ++displaced_cnt;
                                break;
                            }
                        }
                        // If no cell is available, retain the grain rather
                        // than silently destroying matter.
                        (void)placed_aside;
                    }
                    if(!disp_ch.empty()) {
                        std::size_t ncks=0;
                        for(const auto& [ck,_]:disp_ch) if(!world_.has_chunk(ck)) ++ncks;
                        if(ncks<=world_.remaining_chunks()) {
                            std::vector<std::pair<Vec3,Chunk>> up;
                            up.reserve(disp_ch.size());
                            for(auto& e:disp_ch) up.push_back(e);
                            std::string error;
                            const bool ok=storage_.fast_io()
                                ? storage_.stage_fast_chunks(world_,up,error)
                                : storage_.set_scene(world_,up,bodies_,error);
                            if(!ok)throw std::runtime_error("Grain displacement transaction failed: "+error);
                            reset_col_mru();
                            for(auto pf:pushed_from) { active_grains_.erase(pf); grain_kinematics_.erase(pf); }
                            for(auto pt:pushed_to) active_grains_.insert(pt);
                            last_grain_count_=world_.grains().size();
                        }
                    }
                }
            }
            dirty_=true;
            refresh_view();
        }
        // Sleeping bodies may be folded back into terrain only when every
        // material voxel maps one-to-one to an empty grid cell. Conservative
        // collision occupancy is deliberately NOT a geometry conversion.
        if(grain_tick_%10==0 && bodies_.size()>256) {
            std::size_t sleeping_total=0;
            std::vector<std::size_t> candidates;
            for(std::size_t i=0;i<bodies_.size();++i) {
                auto& b=bodies_[i];
                if(!b.rigid6d || !b.rigid6d->sleeping)continue;
                ++sleeping_total;
                b.rigid6d->sleep_time+=clamped_dt*10.0;
                if(b.rigid6d->sleep_time>=2.5)candidates.push_back(i);
            }
            if(sleeping_total>256 && !candidates.empty()) {
                std::sort(candidates.begin(),candidates.end(),[&](std::size_t a,std::size_t b){return bodies_[a].id<bodies_[b].id;});
                const std::size_t max_bake=std::min<std::size_t>(sleeping_total-256,4);
                std::unordered_map<Vec3,std::size_t,Vec3Hash> occupants;
                constexpr std::size_t occupancy_budget=1048576;
                std::size_t occupancy_work=0;bool occupancy_complete=true;
                for(const auto& b:bodies_) {
                    const auto& occ=body_occupancy(b);
                    if(occ.size()>occupancy_budget-occupancy_work) {occupancy_complete=false;break;}
                    occupancy_work+=occ.size();
                    for(const Vec3 q:occ)++occupants[q];
                }
                // An incomplete occupancy map is unsafe, not an empty scene.
                if(occupancy_complete) {
                    std::unordered_map<Vec3,Chunk,Vec3Hash> changed;
                    std::unordered_set<std::uint64_t> baked_ids;
                    for(const std::size_t idx:candidates) {
                        if(baked_ids.size()>=max_bake)break;
                        const auto& b=bodies_[idx];
                        if(!b.body.broken_bonds().empty())continue;
                        auto cells=exact_grid_cells_6d(b.body.cells(),*b.rigid6d);
                        if(!cells)continue;
                        const auto& own_occ=body_occupancy(b);
                        std::unordered_set<Vec3,Vec3Hash> own(own_occ.begin(),own_occ.end());
                        bool clear=true;
                        for(const auto& cell:*cells) {
                            const Vec3 q=cell.position;
                            auto oi=occupants.find(q);
                            if(external_blocked(q) || (oi!=occupants.end() && oi->second>(own.contains(q)?1u:0u))) {clear=false;break;}
                            const auto a=address_of(q);
                            const auto it=changed.find(a.chunk);
                            const Voxel old=it==changed.end()?world_.get(q):it->second[index(a.x,a.y,a.z)];
                            // Never discard terrain, finite water, or grains.
                            if(old!=air) {clear=false;break;}
                        }
                        if(!clear)continue;
                        for(const auto& cell:*cells) {
                            const auto a=address_of(cell.position);
                            auto it=changed.find(a.chunk);
                            if(it==changed.end())it=changed.emplace(a.chunk,world_.chunk_ref(a.chunk)).first;
                            it->second[index(a.x,a.y,a.z)]=cell.material;
                        }
                        baked_ids.insert(b.id);
                    }
                    if(!baked_ids.empty()) {
                        std::size_t new_chunks=0;
                        for(const auto& [ck,_]:changed)if(!world_.has_chunk(ck))++new_chunks;
                        if(new_chunks<=world_.remaining_chunks()) {
                            // Keep the live scene untouched until the transaction
                            // succeeds, including when a storage write fails.
                            std::vector<StoredBody> kept;kept.reserve(bodies_.size()-baked_ids.size());
                            for(const auto& b:bodies_)if(!baked_ids.contains(b.id))kept.push_back(b);
                            std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(changed.size());
                            for(auto& e:changed)updates.push_back(e);
                            std::string error;
                            const bool ok=storage_.fast_io()
                                ? storage_.stage_fast_scene(world_,updates,kept,error)
                                : storage_.set_scene(world_,updates,kept,error);
                            if(ok) {
                                bodies_=std::move(kept);
                                reset_col_mru();
                                dirty_=storage_.fast_io();
                                ++entity_list_epoch_;
                                refresh_entities();refresh_view();moved=true;
                            } else if(storage_.poisoned()) {
                                throw std::runtime_error("6-DOF bake transaction failed: "+error);
                            }
                        }
                    }
                } // occupancy_complete
            }
        }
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
        const PendingBondDamage imp_pending_bonds;
        auto imp_damaged=terrain_damage_query(storage_,world_,read_imp,imp_pending_bonds);
        auto imp_bonded=intact_faces(imp_damaged);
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
            },VoxelBody::max_voxels,storage_.broken_bonds().size()?StructureBondQuery(imp_bonded):StructureBondQuery{});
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
            if(storage_.broken_bonds().size() || !imp_pending_bonds.empty()) {
                part_body=inherit_terrain_damage(*part_body,imp_damaged);
                if(!part_body)continue;
            }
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
        reset_col_mru();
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
        reset_col_mru();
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
                    if(moved_body && !b.body.broken_bonds().empty()) {
                        std::vector<VoxelBond> bonds(b.body.broken_bonds().begin(),b.body.broken_bonds().end());
                        moved_body=moved_body->with_broken_bonds(bonds);
                    }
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
                            std::vector<VoxelBond> bonds(bit->body.broken_bonds().begin(),bit->body.broken_bonds().end());
                            cont=cont->with_broken_bonds(bonds);
                            if(!cont)throw std::runtime_error("Invalid body damage after impact");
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
        if(plan.status==LoadStatus::connected_failure && !plan.failed_bonds.empty()) {
            auto damaged=b.body.with_broken_bonds(plan.failed_bonds);
            if(!damaged)throw std::runtime_error("Invalid connected body damage");
            auto next=bodies_;
            next[n].body=std::move(*damaged);
            std::string error;
            if(!storage_.set_scene(world_,{},next,error))throw std::runtime_error("Body damage transaction failed: "+error);
            bodies_=std::move(next);dirty_=false;pending_impacts_.erase(bodies_[n].id);
            return true;
        }
        if(plan.status==LoadStatus::split && plan.components.size()<=body_limit-(bodies_.size()-1) &&
           plan.components.size()-1<=std::numeric_limits<std::uint64_t>::max()-next_id_) {
            std::vector<StoredBody> next;next.reserve(bodies_.size()-1+plan.components.size());
            for(const auto& other:bodies_)if(other.id!=b.id)next.push_back(other);
            auto new_id=next_id_;bool first=true;
            std::unordered_map<Vec3,std::size_t,Vec3Hash> owner;
            for(std::size_t i=0;i<plan.components.size();++i)
                for(const auto& cell:plan.components[i])owner.emplace(cell.position,i);
            std::vector<std::vector<VoxelBond>> part_bonds(plan.components.size());
            auto keep_bond=[&](VoxelBond bond) {
                const auto a=owner.find(bond.first),z=owner.find(body_bond_other(bond));
                if(a!=owner.end() && z!=owner.end() && a->second==z->second)part_bonds[a->second].push_back(bond);
            };
            for(const auto bond:b.body.broken_bonds())keep_bond(bond);
            for(const auto bond:plan.failed_bonds)keep_bond(bond);
            for(std::size_t i=0;i<plan.components.size();++i) {
                auto body=VoxelBody::restore(b.body.origin(),plan.components[i],b.body.offset_y(),b.body.velocity_y());
                if(!body)throw std::runtime_error("Invalid load fragment");
                body=body->with_broken_bonds(part_bonds[i]);
                if(!body)throw std::runtime_error("Invalid load fragment bonds");
                next.push_back({first?b.id:new_id++,std::move(*body)});first=false;
            }
            std::string error;if(!storage_.set_scene(world_,{},next,error))throw std::runtime_error("Load fracture transaction failed: "+error);
            bodies_=std::move(next);next_id_=new_id;dirty_=false;refresh_entities();refresh_view();
            next_topple_.clear();next_load_check_.clear();return true;
        }
        // If capacity is exhausted, keep the impact and retry later. Invalid
        // or over-budget plans cannot be applied.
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
    // Incremental structural & soil slumping frontiers (6-DOF mode):
    // 1) Ensure NO unsupported voxel ever floats in mid-air and overloaded cantilevers/necks snap cleanly!
    if(rigid6d_mode_ && !structural_check_frontier_.empty()) {
        std::vector<Vec3> seeds(structural_check_frontier_.begin(),structural_check_frontier_.end());
        std::sort(seeds.begin(),seeds.end(),[](Vec3 a,Vec3 b){if(a.y!=b.y)return a.y<b.y;if(a.z!=b.z)return a.z<b.z;return a.x<b.x;});
        structural_check_frontier_.clear();
        std::unordered_map<Vec3,Chunk,Vec3Hash> st_changed;
        Vec3 st_mru_coord{std::numeric_limits<std::int64_t>::max(),0,0};
        const Chunk* st_mru_read=nullptr;
        Chunk* st_mru_write=nullptr;
        auto st_read=[&](Vec3 p)->Voxel {
            auto a=address_of(p);
            if(!(a.chunk==st_mru_coord) || !st_mru_read) {
                st_mru_coord=a.chunk;
                auto it=st_changed.find(a.chunk);
                if(it!=st_changed.end()) { st_mru_write=&it->second; st_mru_read=st_mru_write; }
                else { st_mru_write=nullptr; st_mru_read=&world_.chunk_ref(a.chunk); }
            }
            return (*st_mru_read)[index(a.x,a.y,a.z)];
        };
        PendingBondDamage st_pending_bonds;
        auto st_damaged=terrain_damage_query(storage_,world_,st_read,st_pending_bonds);
        auto st_bonded=intact_faces(st_damaged);
        auto st_write=[&](Vec3 p,Voxel v) {
            if(!st_pending_bonds.empty() && st_read(p)!=v)st_pending_bonds.forget(p);
            auto a=address_of(p);
            if(!(a.chunk==st_mru_coord) || !st_mru_write) {
                auto it=st_changed.find(a.chunk);
                if(it==st_changed.end()) it=st_changed.emplace(a.chunk,world_.chunk_ref(a.chunk)).first;
                st_mru_coord=a.chunk;
                st_mru_write=&it->second;
                st_mru_read=st_mru_write;
            }
            (*st_mru_write)[index(a.x,a.y,a.z)]=v;
        };
        auto st_chunk_mod=[&](Vec3 ck) noexcept {
            return st_changed.contains(ck) || world_.has_chunk(ck);
        };
        auto st_is_anchor=[&](Vec3 p,Voxel v) noexcept {
            if(world_.is_ground_anchor(p,v))return true;
            const auto a=address_of(p);
            if(!st_chunk_mod(a.chunk) && (a.y>0 || !st_chunk_mod({a.chunk.x,a.chunk.y-1,a.chunk.z}))) {
                return world_.is_intact_ground_anchor(p,v);
            }
            return false;
        };
        std::vector<StoredBody> next_bodies=bodies_;
        auto next_id=next_id_;
        bool bodies_added=false;
        std::vector<Vec3> sp_grains;
        std::unordered_set<Vec3,Vec3Hash> st_extracted,st_examined_sup;
        std::size_t checks_done=0;

        auto emit_st_comp=[&](const std::vector<Vec3>& comp_cells,Vec3 ref_pt)->bool {
            if(comp_cells.empty())return true;
            const Vec3 orig=comp_cells.front();
            std::vector<BodyCell> vox;vox.reserve(comp_cells.size());
            for(auto p:comp_cells)vox.push_back({{p.x-orig.x,p.y-orig.y,p.z-orig.z},material_of(st_read(p))});
            auto nbody=VoxelBody::create(orig,vox);
            if(!nbody)return true;
            if(should_convert_to_grains_6d(*nbody) || next_bodies.size()>=body_limit || next_id==std::numeric_limits<std::uint64_t>::max()) {
                for(auto p:comp_cells) {
                    st_write(p,make_grain(soil_grain_material(st_read(p))));
                    sp_grains.push_back(p);
                }
                return true;
            }
            if(storage_.broken_bonds().size() || !st_pending_bonds.empty()) {
                nbody=inherit_terrain_damage(*nbody,st_damaged);
                if(!nbody)return false;
            }
            for(auto p:comp_cells)st_write(p,air);
            RigidState6D st=make_initial_rigid6d(*nbody,&ref_pt);
            next_bodies.push_back({next_id++,std::move(*nbody),std::nullopt,st});
            bodies_added=true;
            return true;
        };

        for(std::size_t si=0;si<seeds.size();++si) {
            const Vec3 seed=seeds[si];
            if(checks_done>=24) {
                structural_check_frontier_.insert(seed);
                continue;
            }
            if(!valid_voxel_position(seed) || st_extracted.contains(seed) || st_examined_sup.contains(seed))continue;
            const Voxel sr=st_read(seed);
            if(sr==air || sr==water || is_water(sr) || is_grain(sr))continue;
            if(is_soft_loose(sr)) {
                const Vec3 below{seed.x,seed.y-1,seed.z};
                if(valid_voxel_position(below) && (st_read(below)==air || st_read(below)==water)) {
                    st_write(seed,make_grain(sr));
                    sp_grains.push_back(seed);
                }
                continue;
            }
            if(!structural_material(sr) || st_is_anchor(seed,sr))continue;
            ++checks_done;

            const Voxel seed_m=material_of(sr);
            const bool s_fol=is_foliage(seed_m);
            const bool s_tree=s_fol || is_wood_or_bark(seed_m);
            std::vector<Vec3> exam;
            exam.reserve(256);
            bool seen_anchor=false;
            auto comp=find_structure(seed,[&](Vec3 p){
                auto v=st_read(p);
                if(is_loose_granular(v) || is_grain(v))return StructureCell::empty;
                if(!structural_material(v))return StructureCell::empty;
                const Voxel mv=material_of(v);
                if(!s_fol && is_foliage(mv))return StructureCell::empty;
                if(st_is_anchor(p,v)){seen_anchor=true;return StructureCell::anchor;}
                if(s_tree && !is_wood_or_bark(mv) && !is_foliage(mv)) {
                    unsigned solid_n=0;
                    for(auto d2:dirs) {
                        const Vec3 q2{p.x+d2.x,p.y+d2.y,p.z+d2.z};
                        if(valid_voxel_position(q2)) {
                            const Voxel qv=st_read(q2);
                            if(qv!=air && qv!=water && !is_water(qv) && !is_grain(qv))++solid_n;
                        }
                    }
                    if(solid_n>=4){seen_anchor=true;return StructureCell::anchor;}
                }
                if(seen_anchor && exam.size()>=(s_tree?std::size_t(8192):std::size_t(1536)))return StructureCell::anchor;
                exam.push_back(p);return StructureCell::rigid;
            },s_tree?VoxelBody::max_voxels:std::size_t(16384),(storage_.broken_bonds().size() || !st_pending_bonds.empty())?StructureBondQuery(st_bonded):StructureBondQuery{});

            if(comp.status==StructureStatus::detached && !comp.cells.empty()) {
                std::vector<Vec3> full_st=comp.cells;
                if(!s_fol) {
                    std::unordered_set<Vec3,Vec3Hash> in_c(full_st.begin(),full_st.end());
                    std::vector<std::pair<Vec3,int>> fq;fq.reserve(full_st.size());
                    for(auto p:full_st)fq.push_back({p,0});
                    for(std::size_t qi=0;qi<fq.size() && full_st.size()<VoxelBody::max_voxels;++qi) {
                        const auto [cur,dep]=fq[qi];if(dep>=24)continue;
                        for(auto d:dirs) {
                            const Vec3 nb{cur.x+d.x,cur.y+d.y,cur.z+d.z};
                            if(!valid_voxel_position(nb) || in_c.contains(nb) || st_extracted.contains(nb))continue;
                            const Voxel nv=st_read(nb);
                            if(!is_foliage(material_of(nv)) || is_grain(nv))continue;
                            bool ext_wood=false;
                            for(auto d2:dirs) {
                                const Vec3 wnb{nb.x+d2.x,nb.y+d2.y,nb.z+d2.z};
                                if(valid_voxel_position(wnb) && !in_c.contains(wnb) && !st_extracted.contains(wnb) && is_wood_or_bark(material_of(st_read(wnb)))) {
                                    ext_wood=true;break;
                                }
                            }
                            if(ext_wood)continue;
                            in_c.insert(nb);full_st.push_back(nb);fq.push_back({nb,dep+1});
                        }
                    }
                }
                if(emit_st_comp(full_st,seed))
                    for(auto p:full_st)st_extracted.insert(p);
                continue;
            }
            // Local cantilever/overhang window around `seed`: massive walls/floors outside the window
            // act as the true clamping anchor so cantilever bending moment is measured from the wall!
            std::unordered_set<Vec3,Vec3Hash> local_sub;
            std::vector<Vec3> lq{seed};
            local_sub.insert(seed);
            const Voxel seed_mat=material_of(sr);
            for(std::size_t qi=0;qi<lq.size() && local_sub.size()<1024;++qi) {
                const Vec3 cur=lq[qi];
                for(auto nd:dirs) {
                    const Vec3 nb{cur.x+nd.x,cur.y+nd.y,cur.z+nd.z};
                    if(nb.y<seed.y-2 || !valid_voxel_position(nb) || local_sub.contains(nb) || st_extracted.contains(nb) || ((storage_.broken_bonds().size() || !st_pending_bonds.empty()) && !st_bonded(cur,nb)))continue;
                    if(std::abs(nb.x-seed.x)>32 || std::abs(nb.z-seed.z)>32)continue;
                    const Voxel nv=st_read(nb);
                    if(nv==air || nv==water || is_water(nv) || is_grain(nv) || is_loose_granular(nv))continue;
                    if(!structural_material(nv) || st_is_anchor(nb,nv))continue;
                    const Voxel nm=material_of(nv);
                    if(!s_fol && is_foliage(nm))continue;
                    // Stop at massive grounded wall/pedestal blocks (>=4 solid neighbors & stronger material)
                    if(nm!=seed_mat) {
                        unsigned solid_n=0;
                        for(auto d2:dirs) {
                            const Vec3 q2{nb.x+d2.x,nb.y+d2.y,nb.z+d2.z};
                            if(valid_voxel_position(q2)) {
                                const Voxel qv=st_read(q2);
                                if(qv!=air && qv!=water && !is_water(qv) && !is_grain(qv))++solid_n;
                            }
                        }
                        if(solid_n>=4)continue;
                    }
                    local_sub.insert(nb);
                    lq.push_back(nb);
                    if(local_sub.size()>=1024)break;
                }
            }
            // A window that hit its cell cap is incomplete. Treating cells
            // outside it as rigid supports invents forces and can tear apart an
            // unrelated slab when the convergence solver continues further.
            if(!local_sub.empty() && local_sub.size()<1024) {
                std::vector<BodyCell> lcells;lcells.reserve(local_sub.size());
                for(auto wp:local_sub)lcells.push_back({{wp.x-seed.x,wp.y-seed.y,wp.z-seed.z},material_of(st_read(wp))});
                auto lres=plan_anchored_load(
                    seed,lcells,
                    [&](Vec3 wp)->Voxel {
                        if(!valid_voxel_position(wp) || local_sub.contains(wp) || st_extracted.contains(wp))return air;
                        const Voxel rv=st_read(wp);
                        if(rv==air || rv==water || is_water(rv) || is_grain(rv) || is_loose_granular(rv))return air;
                        if(!s_fol && is_foliage(material_of(rv)))return air;
                        return material_of(rv);
                    },
                    [](Vec3,Voxel mv){return default_voxel_mass_grams(mv);},
                    realistic_bond_strength,1024,(storage_.broken_bonds().size() || !st_pending_bonds.empty())?BrokenBondQuery(st_damaged):BrokenBondQuery{}
                );
                if(lres.valid && (!lres.failed_bonds.empty() || lres.fractured)) {
                    st_pending_bonds.add(lres.failed_bonds);
                    for(const auto& dc:lres.detached_components) {
                        std::vector<Vec3> wc;wc.reserve(dc.size());
                        for(const auto& bc:dc) {
                            const Vec3 wp{seed.x+bc.position.x,seed.y+bc.position.y,seed.z+bc.position.z};
                            wc.push_back(wp);st_extracted.insert(wp);
                        }
                        if(!emit_st_comp(wc,seed))
                            for(auto p:wc)st_extracted.erase(p);
                    }
                    continue;
                }
            }
            st_examined_sup.insert(local_sub.begin(),local_sub.end());
            st_examined_sup.insert(exam.begin(),exam.end());
        }
        if(!st_changed.empty() || bodies_added || !st_pending_bonds.empty()) {
            std::size_t new_cks=0;for(const auto& [ck,_]:st_changed)if(!world_.has_chunk(ck))++new_cks;
            if(new_cks<=world_.remaining_chunks()) {
                std::vector<std::pair<Vec3,Chunk>> up;up.reserve(st_changed.size());for(auto& e:st_changed)up.push_back(e);
                std::string error;
                const bool snap=bodies_added || !bodies_.empty();
                const auto new_bonds=st_pending_bonds.list();
                const bool pub_ok=snap
                    ? (storage_.fast_io() ? storage_.stage_fast_chunks_and_mark_bodies(world_,up,true,true,error,new_bonds)
                                          : storage_.set_scene(world_,up,next_bodies,error,new_bonds))
                    : storage_.stage_fast_chunks(world_,up,error,new_bonds);
                if(pub_ok) {
                    for(auto gp:sp_grains)active_grains_.insert(gp);
                    finite_water_settled_=false;
                    if(bodies_added){bodies_=std::move(next_bodies);next_id_=next_id;refresh_entities();refresh_view();}
                    if(snap)dirty_=storage_.fast_io();
                    moved=true;
                } else if(storage_.poisoned()) {
                    throw std::runtime_error("Structural frontier transaction failed: "+error);
                }
            }
        }
    }

    // 2) Cohesive soil slumping (`dirt`, `grass`, `podzol`, `peat`, `moss`, `clay`) into excavated pits!
    //    Natural rolling hills stay 100% stable, while undermined soil lips & steep pit rims crumble into grains!
    constexpr std::array<Vec3,4> lateral={Vec3{1,0,0},Vec3{0,0,1},Vec3{-1,0,0},Vec3{0,0,-1}};
    constexpr std::array<Vec3,4> diagonal={Vec3{1,0,1},Vec3{-1,0,1},Vec3{-1,0,-1},Vec3{1,0,-1}};
    if(rigid6d_mode_ && !soil_slump_frontier_.empty()) {
        std::vector<Vec3> sfront(soil_slump_frontier_.begin(),soil_slump_frontier_.end());
        std::sort(sfront.begin(),sfront.end(),[](Vec3 a,Vec3 b){if(a.y!=b.y)return a.y<b.y;if(a.z!=b.z)return a.z<b.z;return a.x<b.x;});
        std::unordered_set<Vec3,Vec3Hash> next_soil;
        std::unordered_map<Vec3,Chunk,Vec3Hash> sl_changed;
        Vec3 sl_mru_coord{std::numeric_limits<std::int64_t>::max(),0,0};
        const Chunk* sl_mru_read=nullptr;
        Chunk* sl_mru_write=nullptr;
        auto sl_read=[&](Vec3 p)->Voxel {
            auto a=address_of(p);
            if(!(a.chunk==sl_mru_coord) || !sl_mru_read) {
                sl_mru_coord=a.chunk;
                auto it=sl_changed.find(a.chunk);
                if(it!=sl_changed.end()) { sl_mru_write=&it->second; sl_mru_read=sl_mru_write; }
                else { sl_mru_write=nullptr; sl_mru_read=&world_.chunk_ref(a.chunk); }
            }
            return (*sl_mru_read)[index(a.x,a.y,a.z)];
        };
        auto sl_write=[&](Vec3 p,Voxel v) {
            auto a=address_of(p);
            if(!(a.chunk==sl_mru_coord) || !sl_mru_write) {
                auto it=sl_changed.find(a.chunk);
                if(it==sl_changed.end()) it=sl_changed.emplace(a.chunk,world_.chunk_ref(a.chunk)).first;
                sl_mru_coord=a.chunk;
                sl_mru_write=&it->second;
                sl_mru_read=sl_mru_write;
            }
            (*sl_mru_write)[index(a.x,a.y,a.z)]=v;
        };
        auto sl_open=[&](Vec3 p)->bool {
            if(!valid_voxel_position(p) || world_.has_body_voxel(p) || external_blocked(p))return false;
            const Voxel v=sl_read(p);
            return v==air || v==water || is_water(v);
        };

        std::vector<Vec3> slumped_cells;
        for(std::size_t idx=0;idx<sfront.size();++idx) {
            const Vec3 p=sfront[idx];
            if(slumped_cells.size()>=256) {
                next_soil.insert(p);
                continue;
            }
            if(!valid_voxel_position(p) || world_.has_body_voxel(p) || external_blocked(p))continue;
            const Voxel rv=sl_read(p);
            const auto sl_a=address_of(p);
            const bool sl_anchored=(!world_.has_chunk(sl_a.chunk) && !sl_changed.contains(sl_a.chunk))
                ? world_.is_intact_ground_anchor(p,rv)
                : (p.y<=-vertical_coordinate_limit+2);
            if(is_grain(rv) || !is_cohesive_soil(material_of(rv)) || sl_anchored)continue;

            unsigned solid_lat=0;
            for(auto d:lateral) {
                const Vec3 nb{p.x+d.x,p.y,p.z+d.z};
                if(valid_voxel_position(nb)) {
                    const Voxel nv=sl_read(nb);
                    if(nv!=air && nv!=water && !is_water(nv) && !is_grain(nv))++solid_lat;
                }
            }

            bool should_slump=false;
            const Vec3 below{p.x,p.y-1,p.z};
            if(sl_open(below)) {
                // Undermined soil overhang without bottom support!
                if(solid_lat<soil_overhang_min_neighbors(rv))should_slump=true;
            } else if(solid_lat<=3) {
                // Steep pit rim slumping: if exposed at top/edge beside a vertical drop >= repose height!
                const Vec3 above{p.x,p.y+1,p.z};
                const Voxel av=valid_voxel_position(above)?sl_read(above):Voxel(air);
                const bool top_unpinned=(av==air || av==water || is_water(av) || is_grain(av) || is_soft_loose(av) || is_foliage(material_of(av)));
                if(top_unpinned) {
                    const int need_drop=soil_pit_repose_drop(rv);
                    for(auto d:lateral) {
                        const Vec3 side{p.x+d.x,p.y,p.z+d.z};
                        if(!sl_open(side))continue;
                        int drop=0;
                        for(int k=1;k<=need_drop;++k) {
                            if(sl_open({side.x,side.y-k,side.z}))++drop;
                            else break;
                        }
                        if(drop>=need_drop) { should_slump=true; break; }
                    }
                }
            }

            if(should_slump) {
                sl_write(p,make_grain(soil_grain_material(rv)));
                slumped_cells.push_back(p);
                for(auto d:dirs) {
                    const Vec3 nb{p.x+d.x,p.y+d.y,p.z+d.z};
                    if(!valid_voxel_position(nb))continue;
                    const Voxel nv=sl_read(nb);
                    if(is_cohesive_soil(material_of(nv)) && !is_grain(nv))next_soil.insert(nb);
                    else if(structural_material(nv) && !is_grain(nv) && d.y>=0)structural_check_frontier_.insert(nb);
                }
            }
        }
        soil_slump_frontier_=std::move(next_soil);
        if(!sl_changed.empty()) {
            std::size_t new_cks=0;for(const auto& [ck,_]:sl_changed)if(!world_.has_chunk(ck))++new_cks;
            if(new_cks<=world_.remaining_chunks()) {
                std::vector<std::pair<Vec3,Chunk>> up;up.reserve(sl_changed.size());for(auto& e:sl_changed)up.push_back(e);
                std::string error;
                if(storage_.fast_io()) {
                    if(!storage_.stage_fast_chunks(world_,up,error))throw std::runtime_error("Soil slump write failed: "+error);
                    if(!bodies_.empty())dirty_=true;
                } else {
                    if(!storage_.set_scene(world_,up,bodies_,error))throw std::runtime_error("Soil slump transaction failed: "+error);
                    dirty_=false;
                }
                for(auto gp:slumped_cells)active_grains_.insert(gp);
                finite_water_settled_=false;
                moved=true;
            }
        }
    }

    // 3) Active-frontier cellular automata for granular debris (`active_grains_`):
    //    Settled grains automatically sleep at zero CPU cost and wake instantly when neighbors move!
    if(world_.has_spawned_grains()) {
        world_.drain_spawned_grains(active_grains_);
    }
    last_grain_count_=world_.grains().size();
    if(!active_grains_.empty()) {
        const std::size_t max_grain_budget=rigid6d_mode_?std::size_t(4096):std::size_t(512);
        std::vector<Vec3> grains(active_grains_.begin(),active_grains_.end());
        auto grain_less=[](Vec3 a,Vec3 b){if(a.y!=b.y)return a.y<b.y;if(a.z!=b.z)return a.z<b.z;return a.x<b.x;};
        if(rigid6d_mode_ && grains.size()>max_grain_budget) {
            std::partial_sort(grains.begin(),grains.begin()+static_cast<std::ptrdiff_t>(max_grain_budget),grains.end(),grain_less);
        } else {
            std::sort(grains.begin(),grains.end(),grain_less);
        }
        std::unordered_map<Vec3,Chunk,Vec3Hash> changed;
        changed.reserve(16);
        Vec3 gr_mru_c{std::numeric_limits<std::int64_t>::max(),0,0};
        Chunk* gr_mru_mut=nullptr;
        bool gr_mru_valid=false;
        auto read=[&](Vec3 p) {
            const auto a=address_of(p);
            if(!gr_mru_valid || !(a.chunk==gr_mru_c)) {
                gr_mru_c=a.chunk;
                gr_mru_valid=true;
                auto it=changed.find(a.chunk);
                gr_mru_mut=(it!=changed.end())?&it->second:nullptr;
            }
            if(gr_mru_mut) return (*gr_mru_mut)[index(a.x,a.y,a.z)];
            return world_.chunk_ref(a.chunk)[index(a.x,a.y,a.z)];
        };
        auto write=[&](Vec3 p,Voxel v) {
            const auto a=address_of(p);
            if(!gr_mru_valid || !(a.chunk==gr_mru_c) || !gr_mru_mut) {
                gr_mru_c=a.chunk;
                gr_mru_valid=true;
                auto it=changed.find(a.chunk);
                if(it==changed.end())it=changed.emplace(a.chunk,world_.chunk_ref(a.chunk)).first;
                gr_mru_mut=&it->second;
            }
            (*gr_mru_mut)[index(a.x,a.y,a.z)]=v;
        };
        auto free=[&](Vec3 p){
            if(!valid_voxel_position(p) || world_.has_body_voxel(p) || external_blocked(p)) return false;
            const auto rv=read(p);
            return rv==air || rv==water || (rigid6d_mode_ && is_water(rv));
        };
        const auto count=std::min<std::size_t>(grains.size(),max_grain_budget);
        if(rigid6d_mode_ || grains.size()<=max_grain_budget) grain_cursor_=0;
        else grain_cursor_%=grains.size();
        const float grain_dt=static_cast<float>(std::clamp(dt,0.005,0.1));
        std::vector<Vec3> settled_grains;
        std::vector<Vec3> woken_grains;
        settled_grains.reserve(count);
        for(std::size_t i=0;i<count;++i) {
            auto p=grains[(grain_cursor_+i)%grains.size()];
            auto value=read(p);
            if(!is_grain(value)) {
                settled_grains.push_back(p);
                grain_kinematics_.erase(p);
                continue;
            }
            if(!rigid6d_mode_) {
                Vec3 dest{p.x,p.y-1,p.z};
                if(!free(dest)) {
                    unsigned bonds=0;
                    for(auto d:lateral) {Vec3 q{p.x+d.x,p.y,p.z+d.z};if(valid_voxel_position(q) && read(q)==value)++bonds;}
                    if(bonds>=2) {
                        if(!external_blocked(dest))settled_grains.push_back(p);
                        continue;
                    }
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
                    if(!found) {
                        if(!external_blocked(dest))settled_grains.push_back(p);
                        continue;
                    }
                }
                write(p,air);write(dest,value);
                settled_grains.push_back(p);
                woken_grains.push_back(dest);
                bool near_water=false;
                for(auto d:dirs) {
                    const Vec3 nb{p.x+d.x,p.y+d.y,p.z+d.z};
                    if(!valid_voxel_position(nb))continue;
                    const Voxel nv=read(nb);
                    if(nv==water){static_water_frontier_.insert(nb);near_water=true;}
                    else if(is_grain(nv))woken_grains.push_back(nb);
                }
                if(near_water)static_water_frontier_.insert(p);
                Vec3 above{p.x,p.y+1,p.z};
                if(valid_voxel_position(above)) {
                    auto v=read(above);
                    if(is_soft_loose(v)) {
                        write(above,make_grain(v));
                        woken_grains.push_back(above);
                    }
                }
                continue;
            }

            // Realistic material-dependent kinematics in 6-DOF mode:
            // rock/gravel accelerate rapidly to high terminal velocity, sand/soil pour fast
            // and spread into natural repose cones, while leaves/snow flutter with aerodynamic drag!
            const GrainMaterialPhysics phys=grain_material_physics(value);
            GrainKinematics kin{phys.initial_speed,1.0f};
            if(auto kit=grain_kinematics_.find(p);kit!=grain_kinematics_.end()) {
                kin=kit->second;
                grain_kinematics_.erase(kit);
            }

            auto try_slide_step=[&](Vec3 cur)->std::optional<Vec3> {
                const auto start=static_cast<unsigned>((Vec3Hash{}(cur)+grain_tick_)&3u);
                for(unsigned j=0;j<4;++j) {
                    const auto d=lateral[(start+j)&3u];
                    const Vec3 side{cur.x+d.x,cur.y,cur.z+d.z};
                    const Vec3 below{side.x,side.y-1,side.z};
                    if(free(side) && free(below)) return below;
                }
                for(unsigned j=0;j<4;++j) {
                    const auto d=diagonal[(start+j)&3u];
                    const Vec3 diag_side{cur.x+d.x,cur.y,cur.z+d.z};
                    const Vec3 diag_below{cur.x+d.x,cur.y-1,cur.z+d.z};
                    const Vec3 flank_a{cur.x+d.x,cur.y,cur.z};
                    const Vec3 flank_b{cur.x,cur.y,cur.z+d.z};
                    if(free(diag_side) && free(diag_below) && (free(flank_a) || free(flank_b))) return diag_below;
                }
                return std::nullopt;
            };

            Vec3 cur=p;
            const Vec3 first_below{p.x,p.y-1,p.z};
            if(free(first_below)) {
                const Voxel below_v=read(first_below);
                const bool in_water=(below_v==water || is_water(below_v));
                if(in_water) {
                    if(kin.speed>phys.terminal_water) {
                        kin.speed+=((phys.terminal_water-kin.speed)*std::min(1.0f,9.0f*grain_dt));
                    } else {
                        kin.speed=std::min(phys.terminal_water,kin.speed+phys.accel*0.4f*grain_dt);
                    }
                } else {
                    kin.speed=std::min(phys.terminal_air,kin.speed+phys.accel*grain_dt);
                }
                kin.accum+=kin.speed*grain_dt;
                const int want_steps=std::clamp(static_cast<int>(kin.accum),1,8);
                int dropped=0;
                for(int s=0;s<want_steps;++s) {
                    const Vec3 next_down{cur.x,cur.y-1,cur.z};
                    if(!free(next_down)) break;
                    cur=next_down;
                    ++dropped;
                    const Voxel entered_v=read(cur);
                    if(entered_v==water) static_water_frontier_.insert(cur);
                }
                kin.accum=std::max(0.0f,kin.accum-static_cast<float>(dropped));

                // Aerodynamic flutter for leaves/snow in free air
                if(phys.air_flutter && !in_water && dropped>=1 && (((Vec3Hash{}(cur)^grain_tick_)&7u)==0u)) {
                    const auto fdir=lateral[((Vec3Hash{}(cur)>>3)+grain_tick_)&3u];
                    const Vec3 fcand{cur.x+fdir.x,cur.y,cur.z+fdir.z};
                    if(free(fcand)) cur=fcand;
                }

                // If the falling grain hit a surface mid-tick, convert remaining momentum into lateral scatter!
                if(dropped<want_steps && !free({cur.x,cur.y-1,cur.z})) {
                    kin.accum=0.0f;
                    kin.speed*=0.40f;
                    if(auto slid=try_slide_step(cur)) cur=*slid;
                }
            } else {
                unsigned bonds=0;
                for(auto d:lateral) {
                    const Vec3 q{p.x+d.x,p.y,p.z+d.z};
                    if(valid_voxel_position(q) && material_of(read(q))==material_of(value))++bonds;
                }
                if(bonds>=phys.repose_bonds) {
                    if(!external_blocked(first_below)) settled_grains.push_back(p);
                    continue;
                }
                bool any_slid=false;
                for(int ss=0;ss<phys.slide_steps;++ss) {
                    if(free({cur.x,cur.y-1,cur.z})) {
                        cur.y-=1;
                        any_slid=true;
                        break;
                    }
                    auto slid=try_slide_step(cur);
                    if(!slid) break;
                    cur=*slid;
                    any_slid=true;
                }
                if(!any_slid) {
                    if(!external_blocked(first_below)) settled_grains.push_back(p);
                    continue;
                }
                kin.speed=std::max(phys.initial_speed,kin.speed*0.55f);
                kin.accum=0.35f;
            }

            if(cur==p) {
                if(!external_blocked(first_below)) settled_grains.push_back(p);
                continue;
            }

            write(p,air);
            write(cur,value);
            grain_kinematics_[cur]=kin;
            settled_grains.push_back(p);
            woken_grains.push_back(cur);

            bool near_water=false;
            for(auto d:dirs) {
                const Vec3 nb{p.x+d.x,p.y+d.y,p.z+d.z};
                if(!valid_voxel_position(nb))continue;
                const Voxel nv=read(nb);
                if(nv==water){static_water_frontier_.insert(nb);near_water=true;}
                else if(is_grain(nv))woken_grains.push_back(nb);
                else if(is_cohesive_soil(material_of(nv))) {
                    const auto nba=address_of(nb);
                    if(changed.contains(nba.chunk) || world_.has_chunk(nba.chunk) || !world_.is_intact_ground_anchor(nb,nv)) {
                        soil_slump_frontier_.insert(nb);
                    }
                } else if(d.y>0 && structural_material(nv)) {
                    const auto nba=address_of(nb);
                    if(changed.contains(nba.chunk) || world_.has_chunk(nba.chunk) || !world_.is_intact_ground_anchor(nb,nv)) {
                        structural_check_frontier_.insert(nb);
                    }
                }
            }
            if(near_water)static_water_frontier_.insert(p);
            Vec3 above{p.x,p.y+1,p.z};
            if(valid_voxel_position(above)) {
                auto v=read(above);
                if(is_soft_loose(v)) {
                    write(above,make_grain(v));
                    grain_kinematics_[above]=GrainKinematics{std::max(phys.initial_speed,kin.speed*0.85f),0.8f};
                    woken_grains.push_back(above);
                } else if(is_grain(v)) {
                    auto& akin=grain_kinematics_[above];
                    akin.speed=std::max(akin.speed,kin.speed*0.9f);
                    woken_grains.push_back(above);
                }
            }
        }
        grain_cursor_=(grains.size()<=max_grain_budget)?0:((grain_cursor_+count)%grains.size());
        for(auto sp:settled_grains)active_grains_.erase(sp);
        for(auto wp:woken_grains)active_grains_.insert(wp);
        if(active_grains_.empty()) grain_kinematics_.clear();
        if(!changed.empty()) {
            std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(changed.size());for(auto& e:changed)updates.push_back(e);
            std::string error;
            if(storage_.fast_io()) {
                if(!storage_.stage_fast_chunks(world_,updates,error))throw std::runtime_error("Granular chunk write failed: "+error);
                if(!bodies_.empty())dirty_=true;
            } else {
                if(!storage_.set_scene(world_,updates,bodies_,error))throw std::runtime_error("Granular transaction failed: "+error);
                dirty_=false;
            }
            last_grain_count_=world_.grains().size();
            finite_water_settled_=false;
            moved=true;
        }
    }
    ++grain_tick_;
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
        std::unordered_map<Vec3,Chunk,Vec3Hash> sw_changed;
        Vec3 sw_mru_coord{std::numeric_limits<std::int64_t>::max(),0,0};
        const Chunk* sw_mru_read=nullptr;
        Chunk* sw_mru_write=nullptr;
        auto sw_read=[&](Vec3 p)->Voxel {
            auto a=address_of(p);
            if(!(a.chunk==sw_mru_coord) || !sw_mru_read) {
                sw_mru_coord=a.chunk;
                auto it=sw_changed.find(a.chunk);
                if(it!=sw_changed.end()) { sw_mru_write=&it->second; sw_mru_read=sw_mru_write; }
                else { sw_mru_write=nullptr; sw_mru_read=&world_.chunk_ref(a.chunk); }
            }
            return (*sw_mru_read)[index(a.x,a.y,a.z)];
        };
        auto sw_write=[&](Vec3 p,Voxel v) {
            auto a=address_of(p);
            if(!(a.chunk==sw_mru_coord) || !sw_mru_write) {
                auto it=sw_changed.find(a.chunk);
                if(it==sw_changed.end()) it=sw_changed.emplace(a.chunk,world_.chunk_ref(a.chunk)).first;
                sw_mru_coord=a.chunk;
                sw_mru_write=&it->second;
                sw_mru_read=sw_mru_write;
            }
            (*sw_mru_write)[index(a.x,a.y,a.z)]=v;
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
            if(sw_moves>=512) {
                next_frontier.insert(p);
                continue;
            }
            if(!valid_voxel_position(p))continue;
            const Voxel pv=sw_read(p);
            if(pv==air && !world_.has_body_voxel(p) && !external_blocked(p)) {
                const Vec3 below{p.x,p.y-1,p.z};
                const Vec3 above{p.x,p.y+1,p.z};
                if(valid_voxel_position(below) && (!valid_voxel_position(above) || sw_read(above)==air)) {
                    const Voxel bv=sw_read(below);
                    const bool supported_below=(bv==water) || is_solid_material(material_of(bv));
                    if(supported_below) {
                        unsigned adj_w=0;
                        bool reservoir_fed=false;
                        for(auto d:lateral) {
                            const Vec3 nb{p.x+d.x,p.y,p.z+d.z};
                            if(!valid_voxel_position(nb) || sw_read(nb)!=water)continue;
                            ++adj_w;
                            const Vec3 nb_above{nb.x,nb.y+1,nb.z};
                            if(valid_voxel_position(nb_above) && sw_read(nb_above)==water) {
                                reservoir_fed=true; // submerged below surface head
                            } else {
                                const Vec3 nb_below{nb.x,nb.y-1,nb.z};
                                if(valid_voxel_position(nb_below) && sw_read(nb_below)==water) {
                                    reservoir_fed=true; // fed by >=2-deep water body at surface level
                                } else {
                                    unsigned nb_adj=0;
                                    for(auto d2:lateral) {
                                        const Vec3 n2{nb.x+d2.x,nb.y,nb.z+d2.z};
                                        if(valid_voxel_position(n2) && sw_read(n2)==water)++nb_adj;
                                    }
                                    if(nb_adj>=2)reservoir_fed=true;
                                }
                            }
                        }
                        if(adj_w>=2 || reservoir_fed) {
                            sw_write(p,water);
                            wake_around(p);
                            ++sw_moves;
                        }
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
            for(unsigned j=0;j<4;++j) {
                const auto d=diagonal[(start+j)&3u];
                const Vec3 dside{p.x+d.x,p.y,p.z+d.z};
                const Vec3 dbelow{dside.x,dside.y-1,dside.z};
                const Vec3 fa{p.x+d.x,p.y,p.z}, fb{p.x,p.y,p.z+d.z};
                if(sw_free_air(dside) && sw_free_air(dbelow) && (sw_free_air(fa) || sw_free_air(fb))) {
                    sw_write(p,air);sw_write(dbelow,water);
                    wake_around(p);wake_around(dbelow);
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
                    if(!storage_.stage_fast_chunks(world_,updates,error))throw std::runtime_error("Static water chunk write failed: "+error);
                    if(!bodies_.empty())dirty_=true;
                } else {
                    if(!storage_.set_scene(world_,updates,bodies_,error))throw std::runtime_error("Static water transaction failed: "+error);
                    dirty_=false;
                }
                finite_water_settled_=false;
                moved=true;
            }
            static_water_frontier_=std::move(next_frontier);
        } else {
            static_water_frontier_.clear();
        }
    }
    // Finite-volume water. Settled pools sleep at zero CPU cost until disturbed!
    if(world_.waters().size()!=last_water_count_) {
        finite_water_settled_=false;
        last_water_count_=world_.waters().size();
    }
    if(!world_.waters().empty() && !finite_water_settled_ && grain_tick_%2==0) {
        WaterField water_field(grain_tick_/2);
        Vec3 w_mru_coord{std::numeric_limits<std::int64_t>::max(),0,0};
        const Chunk* w_mru_chunk=nullptr;
        auto read_water=[&](Vec3 p) {
            auto a=address_of(p);
            if(!w_mru_chunk || !(a.chunk==w_mru_coord)) {
                w_mru_coord=a.chunk;
                w_mru_chunk=&world_.chunk_ref(a.chunk);
            }
            return (*w_mru_chunk)[index(a.x,a.y,a.z)];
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
                if(it==updates_by_chunk.end())it=updates_by_chunk.emplace(a.chunk,world_.chunk_ref(a.chunk)).first;
                it->second[index(a.x,a.y,a.z)]=v;
            };
            for(auto p:world_.waters()) if(water_field.get(p)!=water_amount(read_water(p)))write_water(p,air);
            for(auto [p,amount]:water_field.cells()) if(water_amount(read_water(p))!=amount)write_water(p,make_water(amount));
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
            if(new_chunks<=world_.remaining_chunks()) {
                std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(updates_by_chunk.size());for(auto& e:updates_by_chunk)updates.push_back(e);
                std::string error;
                if(storage_.fast_io()) {
                    if(!storage_.stage_fast_chunks(world_,updates,error))throw std::runtime_error("Water chunk write failed: "+error);
                    if(!bodies_.empty())dirty_=true;
                } else {
                    if(!storage_.set_scene(world_,updates,bodies_,error))throw std::runtime_error("Water transaction failed: "+error);
                    dirty_=false;
                }
                last_water_count_=world_.waters().size();
                moved=true;
            }
        } else {
            finite_water_settled_=true;
            // Settled finite water must remain finite: converting it into
            // unmetered terrain water loses the tracked quantity and can turn
            // it into an effectively inexhaustible source.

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

    std::unordered_map<Vec3,Chunk,Vec3Hash> changed;
    auto read_cell=[&](Vec3 p)->Voxel {
        auto a=address_of(p);auto it=changed.find(a.chunk);if(it!=changed.end())return it->second[index(a.x,a.y,a.z)];
        return world_.chunk_ref(a.chunk)[index(a.x,a.y,a.z)];
    };
    auto write_cell=[&](Vec3 p,Voxel v) {
        auto a=address_of(p);auto it=changed.find(a.chunk);
        if(it==changed.end())it=changed.emplace(a.chunk,world_.chunk_ref(a.chunk)).first;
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
    if(storage_.fast_io()) {
        if(!storage_.stage_fast_chunks(world_,updates,error))return false;
        if(!bodies_.empty())dirty_=true;
    } else if(!bodies_.empty()) {
        if(!storage_.set_scene(world_,updates,bodies_,error))return false;
        dirty_=false;
    } else {
        if(!storage_.set_chunks(world_,updates,error))return false;
    }
    return true;
}
bool Scene::checkpoint(std::string& error) {
    if(!dirty_ && !storage_.has_deferred()) { error.clear(); return true; }
    if(dirty_ || !bodies_.empty()) {
        if(!storage_.set_scene(world_,{},bodies_,error))return false;
        dirty_=false;
        return true;
    }
    return storage_.flush_deferred(world_,error);
}
}
