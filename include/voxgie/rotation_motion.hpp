#pragma once
#include "voxgie/rigid_body.hpp"
#include <optional>
#include <vector>

namespace voxgie {
// A bounded, collision-checked angular motion. The body geometry and origin
// is owned by the motion and cannot change while it is in use.
class RotationMotion {
public:
    enum class Step { moved, stopped, complete, limit, invalid };
    // Restore a previously validated state. Current occupancy must remain
    // clear in the supplied world; rejects invalid values and over-budget poses.
    static std::optional<RotationMotion> restore(const VoxelBody& body,RotationPivot pivot,double angle,bool stopped,
        const VoxelBody::Blocked& blocked,std::size_t max_checks);
    static std::optional<RotationMotion> begin(const VoxelBody& body,RotationPivot pivot,
        const VoxelBody::Blocked& blocked,std::size_t max_checks);
    // The positive speed is radians/second, regardless of pivot direction.
    // Blockers cause a bounded search for a safe angle, then stop the body.
    // Budget/validation failures do not change the state. max_checks limits
    // each sweep, not the full search (up to nine sweeps per step).
    Step advance(double dt,double speed,const VoxelBody::Blocked& blocked,std::size_t max_checks);
    const VoxelBody& body() const noexcept {return body_;}
    RotationPivot pivot() const noexcept {return pivot_;}
    double angle() const noexcept {return angle_;}
    bool stopped() const noexcept {return stopped_;}
private:
    VoxelBody body_;
    RotationPivot pivot_{};
    double angle_=0;
    bool stopped_=false;
};
}
