#pragma once
#include "voxgie/world.hpp"
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>
namespace voxgie {
// Experimental RGB block-light solver, not yet connected to renderer/server.
// Channels use 0..15 and independently lose one unit per face step.
struct RgbLight { std::uint8_t r{},g{},b{}; bool operator==(const RgbLight&) const = default; };
struct LightSource { Vec3 position; RgbLight intensity; };
using LightCells=std::unordered_map<Vec3,RgbLight,Vec3Hash>;
// Rebuilds from scratch so source removal and newly opaque blocks cannot leave
// stale light. The callback treats unloaded cells as opaque. It should be a
// stable world snapshot for the whole computation. Sources are limited to a
// radius of 14 voxels by attenuation; callers must select a bounded region.
LightCells propagate_rgb(const std::vector<LightSource>& sources,const std::function<bool(Vec3)>& opaque);
}
