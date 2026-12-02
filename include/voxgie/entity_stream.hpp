#pragma once
#include "voxgie/entity_replica.hpp"
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace voxgie {
// Owner-thread state machine for the v9 entity protocol. It never mutates a
// published replica: snapshots are safe to share with a rendering thread.
// A list refresh can be interleaved with page requests. No incomplete or stale
// geometry is exposed. A protocol error leaves the last valid state untouched.
class EntityStream {
public:
    explicit EntityStream(bool angular_protocol=false):angular_protocol_(angular_protocol) {}
    bool apply_list(std::string_view response);
    // At most one outstanding request. An absent command means the current list
    // is fully loaded (or refresh_needed() must be handled first).
    std::optional<std::string> next_page();
    bool apply_page(std::string_view response);
    bool refresh_needed() const noexcept { return refresh_needed_; }
    bool complete() const noexcept;
    std::vector<std::shared_ptr<const EntityReplica>> snapshot() const;
private:
    struct Record {
        std::uint64_t id{},revision{};
        Vec3 origin{};
        double offset{},velocity{};
        std::optional<RotationPivot> pivot;double angle{};
        std::size_t count{};
        Vec3 first_origin{};double first_offset{};bool new_entity=false;
        std::shared_ptr<const EntityReplica> ready;
    };
    struct Download {
        std::uint64_t id{},revision{};
        std::size_t total{};
        std::vector<BodyCell> cells;
        bool outstanding=false,cancelled=false;
    };
    bool angular_protocol_=false;
    std::vector<Record> records_;
    std::optional<Download> download_;
    bool refresh_needed_=false;
};
}
