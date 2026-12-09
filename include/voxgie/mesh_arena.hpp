#pragma once
#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>

namespace voxgie {
// Stable offsets in a bounded linear vertex buffer. Freed ranges coalesce and
// the tail contracts; live allocations never move unless the caller compacts.
// Uses a flat cache-local sorted span array with 32-way max-summary buckets:
// zero heap node churn, in-place split/coalesce, and fast strict first-fit.
class MeshArena {
    struct Span {
        std::size_t offset = 0;
        std::size_t count = 0;
    };
    static constexpr std::size_t bucket_shift = 5;
    static constexpr std::size_t bucket_size = std::size_t{1} << bucket_shift;

    std::size_t capacity_ = 0;
    std::size_t extent_ = 0;
    std::vector<Span> free_;
    std::vector<std::size_t> bucket_max_;

    void recompute_bucket(std::size_t b) noexcept {
        const std::size_t begin = b << bucket_shift;
        const std::size_t end = std::min(begin + bucket_size, free_.size());
        std::size_t m = 0;
        for (std::size_t i = begin; i < end; ++i) {
            if (free_[i].count > m) m = free_[i].count;
        }
        bucket_max_[b] = m;
    }

    void rebuild_buckets_from(std::size_t start_span) {
        const std::size_t needed = (free_.size() + bucket_size - 1) >> bucket_shift;
        bucket_max_.resize(needed, 0);
        const std::size_t first_b = start_span >> bucket_shift;
        for (std::size_t b = first_b; b < needed; ++b) {
            recompute_bucket(b);
        }
    }

public:
    explicit MeshArena(std::size_t capacity = 0) noexcept : capacity_(capacity) {}
    std::size_t capacity() const noexcept { return capacity_; }
    std::size_t extent() const noexcept { return extent_; }
    void clear() noexcept {
        extent_ = 0;
        free_.clear();
        bucket_max_.clear();
    }
    void reset(std::size_t new_capacity) noexcept {
        capacity_ = new_capacity;
        clear();
    }
    std::optional<std::size_t> allocate(std::size_t count) {
        if (!count) return std::size_t(0);
        const std::size_t nb = bucket_max_.size();
        for (std::size_t b = 0; b < nb; ++b) {
            if (bucket_max_[b] < count) continue;
            const std::size_t begin = b << bucket_shift;
            const std::size_t end = std::min(begin + bucket_size, free_.size());
            for (std::size_t i = begin; i < end; ++i) {
                if (free_[i].count >= count) {
                    const std::size_t offset = free_[i].offset;
                    if (free_[i].count > count) {
                        free_[i].offset += count;
                        free_[i].count -= count;
                        recompute_bucket(b);
                    } else {
                        free_.erase(free_.begin() + static_cast<std::ptrdiff_t>(i));
                        rebuild_buckets_from(i);
                    }
                    return offset;
                }
            }
        }
        if (count > capacity_ - extent_) return std::nullopt;
        const std::size_t offset = extent_;
        extent_ += count;
        return offset;
    }
    bool release(std::size_t offset, std::size_t count) {
        if (!count || offset >= extent_ || count > extent_ - offset) return false;
        const auto it = std::lower_bound(
            free_.begin(), free_.end(), offset,
            [](const Span& s, std::size_t off) noexcept { return s.offset < off; });
        const std::size_t idx = static_cast<std::size_t>(it - free_.begin());
        if (idx < free_.size() && free_[idx].offset < offset + count) return false;
        if (idx > 0 && free_[idx - 1].offset + free_[idx - 1].count > offset) return false;

        const bool merge_prev = (idx > 0 && free_[idx - 1].offset + free_[idx - 1].count == offset);
        const bool merge_next = (idx < free_.size() && offset + count == free_[idx].offset);

        if (offset + count == extent_) {
            if (merge_prev) {
                extent_ = free_[idx - 1].offset;
                free_.pop_back();
                rebuild_buckets_from(idx - 1);
            } else {
                extent_ = offset;
            }
            return true;
        }

        if (merge_prev && merge_next) {
            free_[idx - 1].count += count + free_[idx].count;
            free_.erase(free_.begin() + static_cast<std::ptrdiff_t>(idx));
            rebuild_buckets_from(idx - 1);
        } else if (merge_prev) {
            free_[idx - 1].count += count;
            const std::size_t b = (idx - 1) >> bucket_shift;
            if (free_[idx - 1].count > bucket_max_[b]) bucket_max_[b] = free_[idx - 1].count;
        } else if (merge_next) {
            free_[idx].offset = offset;
            free_[idx].count += count;
            const std::size_t b = idx >> bucket_shift;
            if (free_[idx].count > bucket_max_[b]) bucket_max_[b] = free_[idx].count;
        } else {
            free_.insert(free_.begin() + static_cast<std::ptrdiff_t>(idx), Span{offset, count});
            rebuild_buckets_from(idx);
        }
        return true;
    }
};
}
