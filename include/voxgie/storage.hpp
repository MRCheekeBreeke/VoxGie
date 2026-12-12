#pragma once
#include "voxgie/world.hpp"
#include "voxgie/body_storage.hpp"
#include "voxgie/broken_bonds.hpp"
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
namespace voxgie {
// Single-writer on-disk chunk store. Throws on corrupt data, locking or I/O errors.
class Storage {
public:
    explicit Storage(std::filesystem::path directory);
    ~Storage();
    Storage(const Storage&) = delete;
    Storage& operator=(const Storage&) = delete;
    void load(World& world);
    // Persist before updating memory; returns false on capacity or storage errors.
    bool set(World& world, Vec3 p, Voxel value, std::string& error);
    // Atomically replace one chunk.
    bool set_chunk(World& world, Vec3 c, const Chunk& chunk, std::string& error);
    // Durable roll-forward transaction. Once committed, failures poison the store;
    // the server must stop, and the next load must finish replay before serving.
    bool set_chunks(World& world, const std::vector<std::pair<Vec3,Chunk>>& chunks, std::string& error,const std::vector<VoxelBond>& new_bonds={});
    // Atomically publish the whole body snapshot together with terrain edits.
    // Returns success only after all data is durable; failures after journal
    // publication poison the store and require recovery before serving.
    bool set_scene(World& world,const std::vector<std::pair<Vec3,Chunk>>& chunks,const std::vector<StoredBody>& bodies,std::string& error,const std::vector<VoxelBond>& new_bonds={});
    // In fast_io_ mode, validates & publishes tick updates immediately into RAM (`world`) while
    // coalescing disk journal/chunk writes until checkpoint/explicit commit. Falls back to synchronous
    // durable commit when fast_io_ is disabled.
    bool stage_fast_chunks(World& world,const std::vector<std::pair<Vec3,Chunk>>& chunks,std::string& error,const std::vector<VoxelBond>& new_bonds={});
    bool stage_fast_scene(World& world,const std::vector<std::pair<Vec3,Chunk>>& chunks,const std::vector<StoredBody>& bodies,std::string& error,const std::vector<VoxelBond>& new_bonds={});
    bool stage_fast_chunks_and_mark_bodies(World& world,const std::vector<std::pair<Vec3,Chunk>>& chunks,bool has_rotation,bool has_rigid6d,std::string& error,const std::vector<VoxelBond>& new_bonds={});
    bool flush_deferred(World& world,std::string& error);
    bool has_deferred() const noexcept { return !deferred_disk_chunks_.empty() || deferred_body_snapshot_.has_value() || deferred_bond_snapshot_.has_value(); }
    // Call only after load() has recovered a pending transaction.
    std::vector<StoredBody> load_bodies() const;
    const BrokenBonds& broken_bonds() const noexcept {return broken_bonds_;}
    bool bond_broken(VoxelBond b) const noexcept {return broken_bonds_.contains(b);}
    // Live server gameplay uses atomic temp-write + rename without per-file hardware barriers
    // so multi-chunk edits (tree felling, active grains) never stall the event loop for seconds.
    void set_fast_io(bool enabled) noexcept { fast_io_ = enabled; }
    bool fast_io() const noexcept { return fast_io_; }
    void flush_durable() noexcept;
    bool poisoned() const noexcept { return poisoned_; }
    const std::filesystem::path& path() const { return directory_; }
private:
    std::filesystem::path directory_;
    bool preexisting_world_=false;
    bool poisoned_=false;
    bool fast_io_=false;
    bool body_format_=false;
    bool grain_format_=false;
    bool water_format_=false;
    bool rotation_format_=false;
    bool rigid6d_format_=false;
    bool voxels16_format_=false;
    bool bond_format_=false;
    bool body_bond_format_=false;
    BrokenBonds broken_bonds_;
    std::unordered_map<Vec3,Chunk,Vec3Hash> deferred_disk_chunks_;
    std::optional<std::vector<std::uint8_t>> deferred_body_snapshot_;
    std::optional<std::vector<std::uint8_t>> deferred_bond_snapshot_;
    bool prepare_bonds(const World& world,const std::vector<std::pair<Vec3,Chunk>>& chunks,
                       const std::vector<VoxelBond>& added,std::optional<BrokenBonds>& candidate,std::string& error) const;
    bool write_chunk(World& world, Vec3 c, const Chunk& chunk, std::string& error, bool force_disk=false);
    bool stage_fast_impl(World& world,const std::vector<std::pair<Vec3,Chunk>>& input,const std::vector<std::uint8_t>* body_snapshot,std::string& error,const std::vector<VoxelBond>& new_bonds={});
    void recover(World& world);
    void write_format_metadata();
    void pin_body_format();
    void pin_grain_format();
    void pin_water_format();
    void pin_rotation_format();
    void pin_rigid6d_format();
    void pin_voxels16_format();
    void pin_bond_format();
    void pin_body_bond_format();
    bool commit(World& world,const std::vector<std::pair<Vec3,Chunk>>& chunks,const std::vector<std::uint8_t>* body_snapshot,std::string& error,const std::vector<VoxelBond>& new_bonds={});
#ifdef _WIN32
    void* lock_handle_ = nullptr;
#else
    int lock_fd_ = -1;
#endif
};
std::filesystem::path executable_directory(const char* argv0);
}
