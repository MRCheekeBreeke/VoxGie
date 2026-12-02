#pragma once
#include "voxgie/world.hpp"
#include <filesystem>
#include <string>
namespace voxgie {
// Single-writer on-disk chunk store. Throws on corrupt data, locking or I/O errors.
class Storage {
public:
    explicit Storage(std::filesystem::path directory);
    ~Storage();
    Storage(const Storage&) = delete;
    Storage& operator=(const Storage&) = delete;
    void load(World& world) const;
    // Persist before updating memory; returns false on capacity or storage errors.
    bool set(World& world, Vec3 p, Voxel value, std::string& error);
    // Atomically replace one chunk; a multi-chunk brush is not an atomic transaction.
    bool set_chunk(World& world, Vec3 c, const Chunk& chunk, std::string& error);
    const std::filesystem::path& path() const { return directory_; }
private:
    std::filesystem::path directory_;
    bool preexisting_world_=false;
#ifdef _WIN32
    void* lock_handle_ = nullptr;
#else
    int lock_fd_ = -1;
#endif
};
std::filesystem::path executable_directory(const char* argv0);
}
