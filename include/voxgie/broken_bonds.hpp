#pragma once
#include "voxgie/world.hpp"
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace voxgie {
// The bound applies per world and limits snapshot size and recovery work.
inline constexpr std::size_t max_broken_bonds=262144;
inline constexpr std::size_t max_bond_snapshot_bytes=5+4+max_broken_bonds*25+4;

// A canonical set of broken face bonds, indexed by both endpoint chunks so an
// unrelated voxel update does not scan the world's entire damage history.
class BrokenBonds {
public:
    using Set=std::unordered_set<VoxelBond,VoxelBondHash>;
    bool contains(VoxelBond b) const noexcept {return bonds_.contains(b);}
    bool touches_chunk(Vec3 chunk) const noexcept {return by_chunk_.contains(chunk);}
    const Set* in_chunk(Vec3 chunk) const noexcept {
        auto it=by_chunk_.find(chunk);return it==by_chunk_.end()?nullptr:&it->second;
    }
    const Set& entries() const noexcept {return bonds_;}
    std::size_t size() const noexcept {return bonds_.size();}
    // False for an invalid key or a new key exceeding the bound. A duplicate
    // valid key succeeds without modifying the set.
    bool insert(VoxelBond b);
    bool erase(VoxelBond b);
private:
    Set bonds_;
    std::unordered_map<Vec3,Set,Vec3Hash> by_chunk_;
};

// Canonical sorted format, length-bounded and checksummed. Decode validates
// every coordinate, face and duplicate before returning any state.
std::vector<std::uint8_t> encode_broken_bonds(const BrokenBonds& bonds);
BrokenBonds decode_broken_bonds(const std::vector<std::uint8_t>& bytes);
}
