#pragma once
#include "voxgie/rigid_body.hpp"
#include "voxgie/rigid6d.hpp"
#include <optional>
#include <memory>
#include <vector>
#include <unordered_set>

namespace voxgie {
// Client-side immutable entity geometry and a separate, replaceable pose.
// This representation never writes entity voxels into terrain chunks.
struct EntityPoint { double x{},y{},z{}; };
struct EntityRayHit {
    std::uint64_t id{},geometry_revision{};
    Vec3 local_cell{},normal{};
    Voxel material=air;
    double distance=0;
};
struct EntityPose6D {
    Vec3d com_pos{};
    Vec3d local_com{};
    Quatd orient{1.0, 0.0, 0.0, 0.0};
    Vec3d lin_vel{};
    Vec3d ang_vel{};
};
class EntityReplica {
public:
    static std::optional<EntityReplica> create(std::uint64_t id,std::uint64_t revision,
        Vec3 origin,double offset_y,const std::vector<BodyCell>& cells);
    static std::optional<EntityReplica> create_6d(std::uint64_t id,std::uint64_t revision,
        const EntityPose6D& pose,const std::vector<BodyCell>& cells);
    bool set_pose(Vec3 origin,double offset_y);
    // Rotation is around a body-local pivot in the X/Y or Z/Y plane. The
    // optional broad-phase occupancy is rebuilt atomically for this pose.
    bool set_rotation(std::optional<RotationPivot> pivot,double angle=0);
    std::optional<RotationPivot> rotation_pivot() const noexcept {return rotation_;}
    double rotation_angle() const noexcept {return angle_;}

    bool set_pose6d(const EntityPose6D& pose) noexcept;
    const std::optional<EntityPose6D>& pose6d() const noexcept { return pose6d_; }

    EntityPoint world_point(EntityPoint local) const noexcept;
    EntityPoint local_point(EntityPoint world) const noexcept;
    EntityPoint world_direction(EntityPoint local) const noexcept;
    EntityPoint local_direction(EntityPoint world) const noexcept;
    // First observed pose is presentation metadata for a newly streamed entity;
    // it is not used for authoritative physics or local-space edits.
    bool set_initial_pose(Vec3 origin,double offset_y);
    std::optional<std::pair<Vec3,double>> initial_pose() const noexcept {return initial_pose_;}
    std::uint64_t id() const noexcept {return id_;}
    std::uint64_t revision() const noexcept {return revision_;}
    Vec3 origin() const noexcept {return origin_;}
    double offset_y() const noexcept {return offset_y_;}
    Vec3 local_min() const noexcept {return min_;}
    Vec3 local_max() const noexcept {return max_;}
    Vec3 world_min() const noexcept {return world_min_;}
    Vec3 world_max() const noexcept {return world_max_;}
    const VoxelBody::Cells& cells() const noexcept {return *cells_;}
    Voxel voxel_at(Vec3 local) const noexcept;
    // Conservative cell occupancy, covering both voxel rows for a fractional Y.
    bool intersects_cell(Vec3 world_cell) const noexcept;
    // Ray uses world coordinates and parametric distance: point=origin+t*dir.
    std::optional<EntityRayHit> trace(EntityPoint ray_origin,EntityPoint dir,double max_distance) const;
private:
    struct DenseLocalGrid {
        Vec3 min{};
        int sx=0, sy=0, sz=0;
        std::vector<Voxel> voxels;
    };
    void build_dense_grid();
    void update_world_bounds() noexcept;

    std::uint64_t id_=0,revision_=0;
    Vec3 origin_{},min_{},max_{};
    Vec3 world_min_{},world_max_{};
    double offset_y_=0;
    std::optional<std::pair<Vec3,double>> initial_pose_;
    std::shared_ptr<const VoxelBody::Cells> cells_;
    std::shared_ptr<const DenseLocalGrid> dense_grid_;
    std::optional<RotationPivot> rotation_;
    double angle_=0;
    std::shared_ptr<const std::unordered_set<Vec3,Vec3Hash>> rotated_occupancy_;
    std::optional<EntityPose6D> pose6d_;
    Mat3d rot6d_{};
    Vec3d half_local6d_{0.5,0.5,0.5};
    Vec3d half_world6d_{0.5,0.5,0.5};
};
}
