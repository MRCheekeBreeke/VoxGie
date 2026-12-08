#pragma once
#include "voxgie/entity_replica.hpp"
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace voxgie {
enum class EntityProtocolMode {
    v9_vertical = 0,
    v11_angular = 1,
    v12_rigid6d = 2,
};

// Owner-thread state machine for the v9/v11/v12 entity protocol. It never mutates a
// published replica: snapshots are safe to share with a rendering thread.
// A list refresh can be interleaved with page requests. No incomplete
// geometry is exposed. A protocol error leaves the last valid state untouched.
class EntityStream {
public:
    explicit EntityStream(bool angular_protocol=false)
        : mode_(angular_protocol ? EntityProtocolMode::v11_angular : EntityProtocolMode::v9_vertical) {}
    explicit EntityStream(EntityProtocolMode mode) : mode_(mode) {}

    bool apply_list(std::string_view response);
    // At most one outstanding request. An absent command means the current list
    // is fully loaded (or refresh_needed() must be handled first).
    std::optional<std::string> next_page();
    bool apply_page(std::string_view response);
    bool refresh_needed() const noexcept { return refresh_needed_; }
    bool complete() const noexcept;
    std::vector<std::shared_ptr<const EntityReplica>> snapshot() const;
    EntityProtocolMode mode() const noexcept { return mode_; }
private:
    struct Record {
        std::uint64_t id{},revision{};
        Vec3 origin{};
        double offset{},velocity{};
        std::optional<RotationPivot> pivot;double angle{};
        std::optional<EntityPose6D> pose6d;
        std::size_t count{};
        Vec3 first_origin{};double first_offset{};bool new_entity=false;
        std::shared_ptr<const EntityReplica> ready;
        std::shared_ptr<const EntityReplica> fallback_ready;
    };
    struct Download {
        std::uint64_t id{},revision{};
        std::size_t total{};
        std::vector<BodyCell> cells;
        bool outstanding=false,cancelled=false;
    };
    EntityProtocolMode mode_=EntityProtocolMode::v9_vertical;
    std::vector<Record> records_;
    std::optional<Download> download_;
    std::string last_list_payload_;
    bool refresh_needed_=false;
};
}
