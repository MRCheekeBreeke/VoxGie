#pragma once
#include "voxgie/cached_chunk.hpp"
#include "voxgie/chunk_occlusion.hpp"
#include "voxgie/mesh.hpp"
#include "voxgie/world.hpp"
#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace voxgie {

inline constexpr int max_lod_level = 7; // S = 2^level in {2, 4, 8, 16, 32, 64, 128} voxels
inline constexpr std::uint32_t lod_seam_skirt_flag = 1u << 16;
inline constexpr std::uint16_t lod_b0_fallback_mask_flag = 1u << 12;
inline constexpr std::uint16_t lod_cave_outer_seal_flag = 1u << 13;

// Half-open box [x0, x1) x [y0, y1) x [z0, z1) in native 16-voxel chunk coordinates.
struct LodBox {
    std::int64_t x0 = 0, y0 = 0, z0 = 0;
    std::int64_t x1 = 0, y1 = 0, z1 = 0;
    bool operator==(const LodBox&) const = default;
    bool empty() const noexcept { return x0 >= x1 || y0 >= y1 || z0 >= z1; }
    bool contains_chunk(Vec3 c) const noexcept {
        return c.x >= x0 && c.x < x1 && c.y >= y0 && c.y < y1 && c.z >= z0 && c.z < z1;
    }
    bool contains_box(const LodBox& inner) const noexcept {
        return inner.empty() || (inner.x0 >= x0 && inner.x1 <= x1 &&
                                 inner.y0 >= y0 && inner.y1 <= y1 &&
                                 inner.z0 >= z0 && inner.z1 <= z1);
    }
};

struct LodCell {
    int level = 1;
    Vec3 coord{}; // in LOD-level chunk units; covers [coord * 2^level, (coord + 1) * 2^level) native chunks
    bool operator==(const LodCell&) const = default;
};

struct LodCellHash {
    std::size_t operator()(const LodCell& c) const noexcept {
        std::size_t h = Vec3Hash{}(c.coord);
        return h ^ (static_cast<std::size_t>(c.level) * 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2));
    }
};

// Nested octree-aligned clipmap boxes B_0 subset B_1 subset ... subset B_max_level.
// border_mask bits 0..5 = touches finer inner ring (-X,+X,-Y,+Y,-Z,+Z);
// bits 6..11 = touches coarser outer ring (-X,+X,-Y,+Y,-Z,+Z).
struct LodLayout {
    Vec3 centre{};
    int native_radius = 4;
    int total_radius = 4;
    int max_level = 0;
    bool enabled = false;
    std::array<LodBox, max_lod_level + 1> boxes{};

    static LodLayout compute(Vec3 centre_chunk, int native_radius, int total_radius) noexcept;

    // Returns 0 for native region, 1..max_level for LOD rings, or -1 outside total box.
    int level_for_chunk(Vec3 native_chunk) const noexcept;
    bool contains_lod_cell(const LodCell& cell) const noexcept {
        if (!enabled || cell.level < 1 || cell.level > max_level) return false;
        const std::int64_t g = std::int64_t{1} << cell.level;
        const Vec3 probe{cell.coord.x * g, cell.coord.y * g, cell.coord.z * g};
        return boxes[cell.level].contains_chunk(probe) && !boxes[cell.level - 1].contains_chunk(probe);
    }
    bool contains_b0_fallback_cell(const LodCell& cell) const noexcept {
        if (!enabled || cell.level != 1) return false;
        const Vec3 probe{cell.coord.x * 2, cell.coord.y * 2, cell.coord.z * 2};
        return boxes[0].contains_chunk(probe);
    }
    std::uint16_t border_mask(int level, Vec3 lod_coord) const noexcept;
    std::uint16_t b0_fallback_border_mask(Vec3 lod1_coord) const noexcept;
};

struct LodTarget {
    LodCell cell;
    std::uint16_t border_mask = 0;
    float approx_horiz_dist = 0.0f;
    bool subterranean = false;
};

// Immutable snapshot of modified (revision > 0) chunks observed by the client,
// allowing player builds and felled trees to remain visible in distant LOD rings.
class LodEditSnapshot {
public:
    struct Entry {
        Vec3 coord{};
        std::shared_ptr<const CachedChunk> chunk;
        std::uint64_t revision = 0;
    };
private:
    std::vector<Entry> entries_;
    std::unordered_map<LodCell, std::uint64_t, LodCellHash> region_hashes_;
public:
    LodEditSnapshot() = default;
    explicit LodEditSnapshot(std::vector<Entry> entries);
    bool empty() const noexcept { return entries_.empty(); }
    std::size_t size() const noexcept { return entries_.size(); }
    const std::vector<Entry>& entries() const noexcept { return entries_; }
    std::uint64_t region_signature(const LodCell& cell) const noexcept;
};

void lod_column_vertical_bounds(TerrainVersion version, int level,
                                std::int64_t lx, std::int64_t lz,
                                std::int64_t& out_ly0, std::int64_t& out_ly1,
                                std::uint64_t world_seed = 0) noexcept;

std::vector<LodTarget> build_lod_level_targets(const LodLayout& layout, int level,
                                               TerrainVersion version,
                                               const LodEditSnapshot* edits = nullptr,
                                               std::uint64_t world_seed = 0);

std::vector<LodTarget> build_lod_targets(const LodLayout& layout, TerrainVersion version,
                                         const LodEditSnapshot* edits = nullptr,
                                         std::uint64_t world_seed = 0);

std::vector<LodTarget> build_lod_b0_fallback_targets(const LodLayout& layout, TerrainVersion version,
                                                     const LodEditSnapshot* edits = nullptr,
                                                     std::uint64_t world_seed = 0);

std::vector<MeshQuad> build_lod_mesh(TerrainVersion version, int level, Vec3 lod_coord,
                                     std::uint16_t border_mask = 0,
                                     const LodEditSnapshot* edits = nullptr,
                                     std::uint64_t world_seed = 0);

std::vector<SmoothQuad> build_lod_mesh_smooth(TerrainVersion version, int level, Vec3 lod_coord,
                                              std::uint16_t border_mask = 0,
                                              const LodEditSnapshot* edits = nullptr,
                                              std::uint64_t world_seed = 0);

// Dedicated background worker pool for distant LOD rings so native chunk meshing
// on TerrainMeshWorker is never delayed by horizon generation.
template<class Vertex>
class LodMeshWorker {
public:
    struct Signature {
        TerrainVersion version = TerrainVersion::biomes;
        std::uint16_t border_mask = 0;
        std::uint64_t edit_sig = 0;
        std::uint64_t world_seed = 0;
        bool smooth_geometry = false;
        bool operator==(const Signature&) const = default;
    };
    struct Result {
        LodCell cell{};
        Signature signature{};
        std::vector<Vertex> vertices;
        std::exception_ptr error;
    };
    static constexpr std::size_t limit = 1024;
private:
    struct Job {
        LodCell cell{};
        Signature signature{};
        std::shared_ptr<const LodEditSnapshot> edits;
    };
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::deque<Result> ready_;
    std::unordered_set<LodCell, LodCellHash> pending_;
    bool stopping_ = false;
    std::function<std::vector<Vertex>(const std::vector<MeshQuad>&)> encode_;
    std::function<std::vector<Vertex>(const std::vector<SmoothQuad>&)> encode_smooth_;
    std::vector<std::thread> threads_;

    void run() {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] { return stopping_ || !jobs_.empty(); });
                if (stopping_) return;
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
            Result result{job.cell, job.signature, {}, {}};
            try {
                if (job.signature.smooth_geometry && encode_smooth_) {
                    auto sfaces = build_lod_mesh_smooth(job.signature.version, job.cell.level, job.cell.coord,
                                                        job.signature.border_mask, job.edits.get(),
                                                        job.signature.world_seed);
                    result.vertices = encode_smooth_(sfaces);
                } else {
                    auto faces = build_lod_mesh(job.signature.version, job.cell.level, job.cell.coord,
                                                job.signature.border_mask, job.edits.get(),
                                                job.signature.world_seed);
                    result.vertices = encode_(faces);
                }
            } catch (...) {
                result.error = std::current_exception();
            }
            {
                std::lock_guard lock(mutex_);
                if (stopping_) return;
                ready_.push_back(std::move(result));
            }
        }
    }
public:
    explicit LodMeshWorker(std::function<std::vector<Vertex>(const std::vector<MeshQuad>&)> encode,
                           std::size_t worker_count = 0,
                           std::function<std::vector<Vertex>(const std::vector<SmoothQuad>&)> encode_smooth = {})
        : encode_(std::move(encode)), encode_smooth_(std::move(encode_smooth)) {
        if (worker_count == 0) {
            const unsigned hw = std::thread::hardware_concurrency();
            worker_count = hw >= 14 ? 10 : (hw >= 10 ? 8 : (hw >= 6 ? 5 : (hw >= 4 ? 4 : 3)));
        }
        threads_.reserve(worker_count);
        try {
            for (std::size_t i = 0; i < worker_count; ++i)
                threads_.emplace_back(&LodMeshWorker::run, this);
        } catch (...) {
            {
                std::lock_guard lock(mutex_);
                stopping_ = true;
            }
            wake_.notify_all();
            for (auto& t : threads_) if (t.joinable()) t.join();
            throw;
        }
    }
    ~LodMeshWorker() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
            jobs_.clear();
        }
        wake_.notify_all();
        for (auto& t : threads_) if (t.joinable()) t.join();
    }
    std::size_t worker_count() const noexcept { return threads_.size(); }
    bool submit(LodCell cell, Signature sig, std::shared_ptr<const LodEditSnapshot> edits,
                bool* full_out = nullptr, bool urgent = false) {
        {
            std::lock_guard lock(mutex_);
            if (pending_.contains(cell)) {
                if (urgent) {
                    for (auto it = jobs_.begin(); it != jobs_.end(); ++it) {
                        if (it->cell == cell) {
                            if (it != jobs_.begin()) {
                                Job promoted = std::move(*it);
                                jobs_.erase(it);
                                jobs_.push_front(std::move(promoted));
                            }
                            break;
                        }
                    }
                }
                if (full_out) *full_out = pending_.size() >= limit;
                return false;
            }
            const std::size_t cap = urgent ? (limit + 128) : limit;
            if (pending_.size() >= cap) {
                if (full_out) *full_out = true;
                return false;
            }
            auto [it, inserted] = pending_.insert(cell);
            (void)inserted;
            try {
                if (urgent) jobs_.push_front({cell, sig, std::move(edits)});
                else        jobs_.push_back({cell, sig, std::move(edits)});
            } catch (...) {
                pending_.erase(it);
                if (full_out) *full_out = pending_.size() >= limit;
                throw;
            }
            if (full_out) *full_out = pending_.size() >= limit;
        }
        wake_.notify_one();
        return true;
    }
    bool full() {
        std::lock_guard lock(mutex_);
        return pending_.size() >= limit;
    }
    bool idle() {
        std::lock_guard lock(mutex_);
        return jobs_.empty() && ready_.empty() && pending_.empty();
    }
    void discard_stale(const LodLayout& layout, TerrainVersion version, const LodEditSnapshot* edits,
                       std::uint64_t world_seed = 0, bool smooth_geometry = false) {
        std::lock_guard lock(mutex_);
        auto valid = [&](const LodCell& cell, const Signature& sig) noexcept {
            if (!layout.contains_lod_cell(cell)) return false;
            if (sig.version != version || sig.world_seed != world_seed || sig.smooth_geometry != smooth_geometry) return false;
            if (sig.border_mask != layout.border_mask(cell.level, cell.coord)) return false;
            const std::uint64_t expected_edit = edits ? edits->region_signature(cell) : 0;
            return sig.edit_sig == expected_edit;
        };
        for (auto it = jobs_.begin(); it != jobs_.end();) {
            if (!valid(it->cell, it->signature)) {
                pending_.erase(it->cell);
                it = jobs_.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = ready_.begin(); it != ready_.end();) {
            if (!valid(it->cell, it->signature)) {
                pending_.erase(it->cell);
                it = ready_.erase(it);
            } else {
                ++it;
            }
        }
    }
    bool pop(Result& result) {
        std::lock_guard lock(mutex_);
        if (ready_.empty()) return false;
        result = std::move(ready_.front());
        ready_.pop_front();
        pending_.erase(result.cell);
        return true;
    }
};

} // namespace voxgie
