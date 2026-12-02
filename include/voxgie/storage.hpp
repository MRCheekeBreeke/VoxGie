#pragma once
#include "voxgie/world.hpp"
#include <filesystem>
#include <string>
#include <vector>
#include <utility>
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
    bool set_chunks(World& world, const std::vector<std::pair<Vec3,Chunk>>& chunks, std::string& error);
    bool poisoned() const noexcept { return poisoned_; }
    const std::filesystem::path& path() const { return directory_; }
private:
    std::filesystem::path directory_;
    bool preexisting_world_=false;
    bool poisoned_=false;
    bool write_chunk(World& world, Vec3 c, const Chunk& chunk, std::string& error);
    void recover(World& world);
#ifdef _WIN32
    void* lock_handle_ = nullptr;
#else
    int lock_fd_ = -1;
#endif
};
std::filesystem::path executable_directory(const char* argv0);
}
