#pragma once
#include "voxgie/world.hpp"
#include <cstdint>
#include <functional>
#include <optional>
#include <unordered_map>
#include <vector>
namespace voxgie {
// RGB block-light solver used by the client renderers.
// Channels use 0..15 and independently lose one unit per face step.
struct RgbLight { std::uint8_t r{},g{},b{}; bool operator==(const RgbLight&) const = default; };
struct LightSource { Vec3 position; RgbLight intensity; };
using LightCells=std::unordered_map<Vec3,RgbLight,Vec3Hash>;
// Rebuilds from scratch so source removal and newly opaque blocks cannot leave
// stale light. The callback treats unloaded cells as opaque. It should be a
// stable world snapshot for the whole computation. Sources are limited to a
// radius of 14 voxels by attenuation; callers must select a bounded region.
LightCells propagate_rgb(const std::vector<LightSource>& sources,const std::function<bool(Vec3)>& opaque);
// Bounded skylight field: directly sky-exposed air has level 15, indirect
// light loses one level per face step. Callers must supply trustworthy sky
// visibility for the complete column and a 14-cell halo around their target;
// this solver does not infer visibility from missing/unloaded chunks.
struct SkyField {
    Vec3 origin{};
    int width{},height{},depth{};
    std::vector<std::uint8_t> levels;
    std::uint8_t at(Vec3 position) const noexcept;
};
std::optional<SkyField> propagate_sky(Vec3 origin,int width,int height,int depth,
    const std::function<bool(Vec3)>& opaque,const std::function<bool(Vec3)>& sky_exposed);
// Variant with a 0..15 direct-light seed, for stylized shaft attenuation.
std::optional<SkyField> propagate_sky_levels(Vec3 origin,int width,int height,int depth,
    const std::function<bool(Vec3)>& opaque,const std::function<std::uint8_t(Vec3)>& direct_level);
}
