#pragma once
#include "voxgie/entity_replica.hpp"
#include <memory>
#include <unordered_map>
#include <vector>
namespace voxgie {
// Render-only interpolation between authoritative vertical poses. Coordinates,
// edits and collision checks remain server-authoritative. Time is monotonic
// seconds supplied by the caller, making this independent of frame rate.
class EntityInterpolation {
public:
    using Snapshot=std::vector<std::shared_ptr<const EntityReplica>>;
    Snapshot sample(const Snapshot& authoritative,double now);
private:
    struct Motion {std::uint64_t revision{};std::int64_t x{},z{};double from{},to{},started{},duration=.1;};
    std::unordered_map<std::uint64_t,Motion> motions_;
};
}
