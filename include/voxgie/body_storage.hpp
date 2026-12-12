#pragma once
#include "voxgie/rotation_motion.hpp"
#include "voxgie/rigid6d.hpp"
#include <cstdint>
#include <optional>
#include <vector>
namespace voxgie {
struct StoredBody {
    std::uint64_t id;
    VoxelBody body;
    std::optional<RotationMotion> rotation;
    std::optional<RigidState6D> rigid6d;
};
// Snapshot limits bound memory and recovery time. Bodies are independent from
// terrain chunks; callers must atomically commit both through Storage::set_scene.
inline constexpr std::size_t max_stored_bodies=65536, max_stored_body_voxels=4194304;
inline constexpr std::size_t max_stored_body_bonds=262144;
inline constexpr std::size_t max_body_snapshot_bytes=5+4+max_stored_bodies*200+max_stored_body_voxels*26+max_stored_body_bonds*25+4;
// Canonical order by body ID and voxel coordinates, with checksum and validation.
// Throws std::runtime_error on invalid data. No I/O or world mutation.
std::vector<std::uint8_t> encode_bodies(const std::vector<StoredBody>& bodies);
std::vector<StoredBody> decode_bodies(const std::vector<std::uint8_t>& bytes);
}
