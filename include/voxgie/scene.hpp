#pragma once
#include "voxgie/storage.hpp"
#include "voxgie/fragments.hpp"
#include <functional>
#include <string>
#include <unordered_set>
namespace voxgie {
// Server-authoritative provisional scene. Bodies have their own saved geometry
// and motion. The chunk overlay exists only for legacy v8 clients; v9 exposes
// separate entity and terrain streams.
class Scene {
public:
    Scene(World& world,Storage& storage,bool physics_enabled=true);
    std::string break_blocks(Vec3 centre,int radius,bool include_bodies=true);
    // Entity-local edit: id/revision guard against editing a stale or replaced
    // geometry while it moves. Does not damage terrain or other entities.
    std::string break_entity(std::uint64_t id,std::uint64_t revision,Vec3 local,int radius);
    struct EntityGeometry {std::uint64_t revision=0;std::vector<BodyCell> cells;};
    const EntityGeometry* entity_geometry(std::uint64_t id) const;
    bool tick(double dt,const std::function<bool(Vec3)>& external_blocked,bool angular_enabled=false,std::size_t max_angular_voxels=VoxelBody::max_rotating_voxels);
    bool step_player_footprint(double old_x,double old_y,double old_z,double new_x,double new_y,double new_z,bool& right_foot);
    bool checkpoint(std::string& error);
    bool has_rotation() const noexcept;
    bool has_rotation_over(std::size_t limit) const noexcept;
    bool physics_enabled() const noexcept {return physics_enabled_;}
    bool has_bodies() const noexcept {return !bodies_.empty();}
    bool has_activity() const noexcept {return !bodies_.empty() || !world_.grains().empty() || !world_.waters().empty() || !static_water_frontier_.empty();}
    const std::vector<StoredBody>& bodies() const noexcept {return bodies_;}
private:
    World& world_;Storage& storage_;bool physics_enabled_;
    std::vector<StoredBody> bodies_;
    std::uint64_t next_id_=1;
    bool dirty_=false;
    std::size_t grain_cursor_=0,rotation_cursor_=0,load_cursor_=0;
    std::unordered_map<std::uint64_t,std::uint64_t> next_topple_,next_load_check_;
    // Transient impacts wait their turn for the bounded structural solver.
    std::unordered_map<std::uint64_t,std::uint32_t> pending_impacts_;
    std::unordered_map<std::uint64_t,std::uint64_t> impact_energy_spent_;
    struct BodyDynamics {double omega=0.0;double tilted_vy=0.0;double tilted_fall_accum=0.0;};
    std::unordered_map<std::uint64_t,BodyDynamics> body_dynamics_;
    std::unordered_set<Vec3,Vec3Hash> static_water_frontier_;
    std::uint64_t grain_tick_=0;
    std::uint64_t next_geometry_revision_=1;
    std::unordered_map<std::uint64_t,EntityGeometry> entity_geometry_;
    struct OccupancyCache {std::uint64_t revision{};Vec3 origin{},pivot{};double offset{},angle{};int axis=-1,sign=0;std::vector<Vec3> cells;};
    std::unordered_map<std::uint64_t,OccupancyCache> occupancy_cache_;
    const std::vector<Vec3>& body_occupancy(const StoredBody& body);
    void refresh_entities();
    void refresh_view();
};
}
