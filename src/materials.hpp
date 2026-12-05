#pragma once
#include "voxgie/world.hpp"
#include <array>
#include <cstdint>
namespace voxgie {
inline constexpr int texture_size=64, texture_layers=37;
// RGBA8, packed as R in the low byte. The map is 6.4 m across, not per-block.
inline constexpr std::array<std::uint32_t,texture_size*texture_size*texture_layers> material_pixels={
#include "material_pixels.inc"
};
inline int material_layer(Voxel material, int axis, int direction) noexcept {
    (void)axis; (void)direction;
    switch(material) {
    case grass: return 0;
    case dirt: return 1; case stone: return 2; case sand: return 3;
    case gravel: return 4; case oak_bark: return 5; case oak_wood: return 6;
    case oak_leaves: return 7;
    default: return material>=spruce_bark && material<=max_material ? int(material)-1 : -1;
    }
}
inline std::uint32_t material_pixel(Voxel material,Vec3 cell,int axis,int direction) noexcept {
    const int layer=material_layer(material,axis,direction);
    if(layer<0) return 0xff5578e0u;
    auto u=axis==0 ? cell.z : cell.x;
    auto v=axis==1 ? cell.z : cell.y;
    auto uu=static_cast<std::uint64_t>(u)&63u, vv=static_cast<std::uint64_t>(v)&63u;
    return material_pixels[static_cast<std::size_t>(layer)*texture_size*texture_size+vv*texture_size+uu];
}
}
