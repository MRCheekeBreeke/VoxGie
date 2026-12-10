#pragma once
#include "voxgie/world.hpp"
#include <array>
#include <utility>

namespace voxgie {
// Apply a completed drag; source -1 denotes the creative catalog. A drop
// outside both the catalog and hotbar is cancelled without losing anything.
inline bool creative_hotbar_drop(std::array<Voxel, 9>& slots, Voxel material,
                                 int source, int target, bool over_catalog) noexcept {
    if (material == air || source < -1 || source >= 9 || target < -1 || target >= 9) return false;
    if (target >= 0) {
        if (source >= 0) {
            if (source == target) return false;
            std::swap(slots[static_cast<std::size_t>(source)], slots[static_cast<std::size_t>(target)]);
        } else {
            slots[static_cast<std::size_t>(target)] = material;
        }
        return true;
    }
    if (source >= 0 && over_catalog) {
        slots[static_cast<std::size_t>(source)] = air;
        return true;
    }
    return false;
}
} // namespace voxgie
