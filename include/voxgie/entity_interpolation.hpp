#pragma once
#include "voxgie/entity_replica.hpp"
#include <memory>
#include <unordered_map>
#include <vector>
namespace voxgie {
// Render-only interpolation between authoritative vertical, hinge-angular, and 6-DOF poses.
// Coordinates, edits and collision checks remain server-authoritative. Time is monotonic
// seconds supplied by the caller, making this independent of frame rate.
class EntityInterpolation {
public:
    using Snapshot=std::vector<std::shared_ptr<const EntityReplica>>;
    Snapshot sample(const Snapshot& authoritative,double now);
private:
    struct Motion {std::uint64_t revision{};std::int64_t x{},z{};double from{},to{},started{},duration=.1;};
    struct Angular {std::uint64_t revision{};RotationPivot pivot{};double from{},to{},started{};};
    struct Track6D {
        std::uint64_t revision{};
        Vec3d from_pos{},to_pos{};
        Quatd from_orient{},to_orient{};
        Vec3d local_com{};
        Vec3d lin_vel{},ang_vel{};
        double started{};
        double last_packet{};
        double duration=.034;
    };
    std::unordered_map<std::uint64_t,Motion> motions_;
    std::unordered_map<std::uint64_t,Angular> angular_;
    std::unordered_map<std::uint64_t,Track6D> tracks6d_;
};
}
