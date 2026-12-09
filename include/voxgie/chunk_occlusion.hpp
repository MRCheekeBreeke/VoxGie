#pragma once
#include "voxgie/cached_chunk.hpp"
#include "voxgie/world.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace voxgie {

// Conservative topological chunk & cave occlusion culler (monotone face-connectivity BFS).
//
// Any straight sight ray leaving the camera chunk `eye_chunk` is monotone along each world axis
// (it never steps both +X and -X, both +Y and -Y, or both +Z and -Z). Propagating face-to-face
// connectivity (`CachedChunk::effective_face_connectivity()`) along monotone paths guarantees:
//   - ZERO false negatives (every chunk reachable by a straight line of sight through air/water is marked visible),
//   - Complete culling of underground cave networks sealed beneath terrain and chunks hidden behind solid mountains,
//   - When inside a cave, complete culling of adjacent disconnected caves AND the mountain exterior/trees above.
class ChunkVisibilityCuller {
public:
    static constexpr int max_supported_radius = 64;

    void reset() noexcept {
        valid_ = false;
        radius_ = 0;
        epoch_ = 0;
    }

    template <class GetChunkFn>
    void update(Vec3 eye_chunk, double eye_x, double eye_y, double eye_z,
                int radius, std::uint64_t cache_epoch, GetChunkFn&& get_chunk) {
        if (radius <= 0) {
            valid_ = false;
            return;
        }
        const int eff_r = std::clamp(radius, 2, max_supported_radius);
        const int ex = std::clamp(static_cast<int>(std::floor(eye_x)) - static_cast<int>(eye_chunk.x * chunk_edge), 0, chunk_edge - 1);
        const int ey = std::clamp(static_cast<int>(std::floor(eye_y)) - static_cast<int>(eye_chunk.y * chunk_edge), 0, chunk_edge - 1);
        const int ez = std::clamp(static_cast<int>(std::floor(eye_z)) - static_cast<int>(eye_chunk.z * chunk_edge), 0, chunk_edge - 1);

        if (valid_ && centre_ == eye_chunk && radius_ == eff_r && epoch_ == cache_epoch) {
            if (eye_local_x_ == ex && eye_local_y_ == ey && eye_local_z_ == ez) {
                return;
            }
            std::uint8_t moved_root_exits = 0x3Fu;
            if (const CachedChunk* root_ch = get_chunk(eye_chunk)) {
                moved_root_exits = root_ch->reachable_faces_from_box(ex - 1, ey - 1, ez - 1, ex + 1, ey + 1, ez + 1);
            }
            if (moved_root_exits == root_exits_) {
                eye_local_x_ = ex;
                eye_local_y_ = ey;
                eye_local_z_ = ez;
                return;
            }
        }

        std::uint8_t root_exits = 0x3Fu;
        if (const CachedChunk* root_ch = get_chunk(eye_chunk)) {
            // Seed flood-fill from a 3x3x3 voxel box around the eye for sub-voxel grazing stability.
            root_exits = root_ch->reachable_faces_from_box(ex - 1, ey - 1, ez - 1, ex + 1, ey + 1, ez + 1);
        }

        centre_ = eye_chunk;
        radius_ = eff_r;
        side_ = 2 * eff_r + 1;
        epoch_ = cache_epoch;
        eye_local_x_ = ex;
        eye_local_y_ = ey;
        eye_local_z_ = ez;
        root_exits_ = root_exits;

        const std::size_t total = static_cast<std::size_t>(side_) * static_cast<std::size_t>(side_) * static_cast<std::size_t>(side_);
        entered_faces_.assign(total, 0u);
        visible_.assign(total, 0u);
        conn_cache_.assign(total, 0xFFFFu);
        queue_.clear();
        if (queue_.capacity() < std::min<std::size_t>(total * 2u, 65536u)) {
            queue_.reserve(std::min<std::size_t>(total * 2u, 65536u));
        }

        auto grid_idx = [&](int dx, int dy, int dz) noexcept -> std::size_t {
            return static_cast<std::size_t>((dx + eff_r) + side_ * ((dz + eff_r) + side_ * (dy + eff_r)));
        };

        // Mark immediate 3x3x3 neighborhood around camera chunk visible to prevent any sub-pixel
        // diagonal corner artifacts when the camera hugs a chunk boundary.
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dz = -1; dz <= 1; ++dz) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (std::abs(dx) <= eff_r && std::abs(dy) <= eff_r && std::abs(dz) <= eff_r) {
                        visible_[grid_idx(dx, dy, dz)] = 1u;
                    }
                }
            }
        }

        static constexpr std::array<int, 6> step_dx = {-1, 1, 0, 0, 0, 0};
        static constexpr std::array<int, 6> step_dy = {0, 0, -1, 1, 0, 0};
        static constexpr std::array<int, 6> step_dz = {0, 0, 0, 0, -1, 1};

        auto enqueue_step = [&](int nx, int ny, int nz, int entry_face) {
            if (std::abs(nx) > eff_r || std::abs(ny) > eff_r || std::abs(nz) > eff_r) return;
            const std::size_t nidx = grid_idx(nx, ny, nz);
            visible_[nidx] = 1u;
            const std::uint8_t ebit = static_cast<std::uint8_t>(1u << entry_face);
            if ((entered_faces_[nidx] & ebit) != 0u) return;
            entered_faces_[nidx] |= ebit;
            queue_.push_back(QueueItem{
                static_cast<std::int8_t>(nx),
                static_cast<std::int8_t>(ny),
                static_cast<std::int8_t>(nz),
                static_cast<std::uint8_t>(entry_face)
            });
        };

        for (int d = 0; d < 6; ++d) {
            if ((root_exits & (1u << d)) != 0u) {
                enqueue_step(step_dx[d], step_dy[d], step_dz[d], d ^ 1);
            }
        }

        std::size_t qh = 0;
        while (qh < queue_.size()) {
            const QueueItem cur = queue_[qh++];
            const std::size_t cidx = grid_idx(cur.dx, cur.dy, cur.dz);
            std::uint16_t conn = conn_cache_[cidx];
            if (conn == 0xFFFFu) {
                const Vec3 wc{centre_.x + cur.dx, centre_.y + cur.dy, centre_.z + cur.dz};
                const CachedChunk* ch = get_chunk(wc);
                // Unloaded chunks (`nullptr`) conservatively pass sight rays so progressive streaming never flickers;
                // loaded solid chunks (`conn == 0`) and surface crusts (`+Y` disconnected from `-Y`) seal everything behind them!
                conn = ch ? ch->effective_face_connectivity() : 0x7FFFu;
                conn_cache_[cidx] = conn;
            }
            if (conn == 0u) continue;

            // Monotone ray constraint: a straight ray at offset (dx, dy, dz) can never reverse sign along any axis.
            for (int out_d = 0; out_d < 6; ++out_d) {
                if (out_d == cur.entry_face) continue;
                if (out_d == 0 && cur.dx > 0) continue;
                if (out_d == 1 && cur.dx < 0) continue;
                if (out_d == 2 && cur.dy > 0) continue;
                if (out_d == 3 && cur.dy < 0) continue;
                if (out_d == 4 && cur.dz > 0) continue;
                if (out_d == 5 && cur.dz < 0) continue;
                if ((conn & chunk_face_pair_bit(cur.entry_face, out_d)) == 0u) continue;
                enqueue_step(cur.dx + step_dx[out_d], cur.dy + step_dy[out_d], cur.dz + step_dz[out_d], out_d ^ 1);
            }
        }
        valid_ = true;
    }

    bool active() const noexcept { return valid_; }

    bool is_visible(Vec3 c) const noexcept {
        if (!valid_) return true;
        const std::int64_t dx = c.x - centre_.x;
        const std::int64_t dy = c.y - centre_.y;
        const std::int64_t dz = c.z - centre_.z;
        if (std::abs(dx) > radius_ || std::abs(dy) > radius_ || std::abs(dz) > radius_) {
            return true;
        }
        const std::size_t idx = static_cast<std::size_t>(
            (static_cast<int>(dx) + radius_) +
            side_ * ((static_cast<int>(dz) + radius_) + side_ * (static_cast<int>(dy) + radius_)));
        return visible_[idx] != 0u;
    }

private:
    struct QueueItem {
        std::int8_t dx{};
        std::int8_t dy{};
        std::int8_t dz{};
        std::uint8_t entry_face{};
    };

    bool valid_ = false;
    Vec3 centre_{};
    int radius_ = 0;
    int side_ = 0;
    std::uint64_t epoch_ = 0;
    int eye_local_x_ = -1;
    int eye_local_y_ = -1;
    int eye_local_z_ = -1;
    std::uint8_t root_exits_ = 0xFFu;
    std::vector<std::uint8_t> entered_faces_;
    std::vector<std::uint8_t> visible_;
    std::vector<std::uint16_t> conn_cache_;
    std::vector<QueueItem> queue_;
};

} // namespace voxgie
