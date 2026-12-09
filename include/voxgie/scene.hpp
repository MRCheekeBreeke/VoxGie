#pragma once
#include "voxgie/storage.hpp"
#include "voxgie/fragments.hpp"
#include "voxgie/rigid6d.hpp"
#include <functional>
#include <string>
#include <unordered_set>
namespace voxgie {
// Server-authoritative scene. Bodies have their own saved geometry and motion.
// Legacy v8 clients use chunk overlays; v9..v11 use 1D/hinge streams; v12 uses full 6-DOF rigid body dynamics.
class Scene {
public:
    Scene(World& world,Storage& storage,bool physics_enabled=true);
    ~Scene();
    std::string break_blocks(Vec3 centre,int radius,bool include_bodies=true);
    // Entity-local edit: id/revision guard against editing a stale or replaced
    // geometry while it moves. Does not damage terrain or other entities.
    std::string break_entity(std::uint64_t id,std::uint64_t revision,Vec3 local,int radius);
    struct EntityGeometry {std::uint64_t revision=0;std::vector<BodyCell> cells;};
    const EntityGeometry* entity_geometry(std::uint64_t id) const;
    void set_rigid6d_mode(bool enabled);
    bool rigid6d_mode() const noexcept {return rigid6d_mode_;}
    void set_player_actors(std::vector<PlayerActor6D> actors);
    void notify_voxel_placed(Vec3 pos);
    void notify_region_placed(Vec3 centre,int radius);
    void wake_region(Vec3 centre,int radius=2);
    bool tick(double dt,const std::function<bool(Vec3)>& external_blocked,bool angular_enabled=false,std::size_t max_angular_voxels=VoxelBody::max_rotating_voxels);
    bool step_player_footprint(double old_x,double old_y,double old_z,double new_x,double new_y,double new_z,bool& right_foot);
    bool checkpoint(std::string& error);
    bool has_rotation() const noexcept;
    bool has_rotation_over(std::size_t limit) const noexcept;
    bool has_rigid6d() const noexcept;
    bool physics_enabled() const noexcept {return physics_enabled_;}
    bool has_bodies() const noexcept {return !bodies_.empty();}
    bool has_activity() const noexcept;
    std::uint64_t entity_list_epoch() const noexcept {return entity_list_epoch_;}
    const std::vector<StoredBody>& bodies() const noexcept {return bodies_;}
    const BodyCollider6D& body_collider_6d(const StoredBody& b);
private:
    World& world_;Storage& storage_;bool physics_enabled_;
    bool rigid6d_mode_=false;
    std::uint64_t entity_list_epoch_=1;
    std::vector<StoredBody> bodies_;
    std::vector<PlayerActor6D> player_actors_;
    std::uint64_t next_id_=1;
    bool dirty_=false;
    std::size_t grain_cursor_=0,rotation_cursor_=0,load_cursor_=0;
    std::unordered_map<std::uint64_t,std::uint64_t> next_topple_,next_load_check_,next_canopy_crush_;
    // Transient impacts wait their turn for the bounded structural solver.
    std::unordered_map<std::uint64_t,std::uint32_t> pending_impacts_;
    std::unordered_map<std::uint64_t,std::uint64_t> impact_energy_spent_;
    struct BodyDynamics {double omega=0.0;double tilted_vy=0.0;double tilted_fall_accum=0.0;};
    std::unordered_map<std::uint64_t,BodyDynamics> body_dynamics_;
    struct GrainKinematics {float speed=0.0f;float accum=0.0f;};
    std::unordered_set<Vec3,Vec3Hash> active_grains_;
    std::unordered_map<Vec3,GrainKinematics,Vec3Hash> grain_kinematics_;
    std::size_t last_grain_count_=0;
    bool grains_seeded_=false;
    std::unordered_set<Vec3,Vec3Hash> soil_slump_frontier_;
    std::unordered_set<Vec3,Vec3Hash> structural_check_frontier_;
    std::unordered_set<Vec3,Vec3Hash> static_water_frontier_;
    bool finite_water_settled_=false;
    std::size_t last_water_count_=0;
    std::uint64_t grain_tick_=0;
    std::uint64_t next_geometry_revision_=1;
    std::unordered_map<std::uint64_t,EntityGeometry> entity_geometry_;
    std::unordered_map<std::uint64_t,std::uint64_t> entity_geom_stamps_;
    struct ColliderCacheEntry {std::uint64_t revision{};BodyCollider6D collider;};
    std::unordered_map<std::uint64_t,ColliderCacheEntry> collider_cache_;
    struct OccupancyCache {
        std::uint64_t revision{};
        Vec3 origin{},pivot{};
        double offset{},angle{};
        int axis=-1,sign=0;
        bool is_6d=false;
        Vec3d com_6d{};
        Quatd orient_6d{};
        std::vector<Vec3> cells;
    };
    std::unordered_map<std::uint64_t,OccupancyCache> occupancy_cache_;
    const std::vector<Vec3>& body_occupancy(const StoredBody& body);
    void upgrade_bodies_to_rigid6d();
    void refresh_entities();
    void refresh_view();
};
}
