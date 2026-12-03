#pragma once
#include "voxgie/world.hpp"
#include <cstdint>
#include <functional>
#include <unordered_map>
namespace voxgie {
// Finite-volume solver used by the server scene. Amounts are eighths of a voxel;
// persistence and the simplified network/render representation live in Scene.
class WaterField {
public:
    explicit WaterField(std::uint64_t phase=0):tick_(phase) {}
    using Cells=std::unordered_map<Vec3,std::uint8_t,Vec3Hash>;
    using Blocked=std::function<bool(Vec3)>; // solids and unloaded areas are blocked
    bool set(Vec3 p,unsigned amount);
    unsigned get(Vec3 p) const;
    std::uint64_t units() const;
    const Cells& cells() const noexcept {return cells_;}
    // One conservative step. No water is created or lost; there are no sources.
    // Caller must not mutate this field or the collision snapshot during a step.
    bool tick(const Blocked& blocked);
private:
    Cells cells_;
    std::uint64_t tick_=0;
};
}
