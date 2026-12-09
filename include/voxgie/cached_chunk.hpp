#pragma once
#include "voxgie/world.hpp"
#include <array>
#include <atomic>
#include <cstdint>
#include <utility>
#include <vector>

namespace voxgie {

// Bit index in [0..14] for an unordered pair of chunk faces (0=-X, 1=+X, 2=-Y, 3=+Y, 4=-Z, 5=+Z).
constexpr std::uint16_t chunk_face_pair_bit(int a, int b) noexcept {
    if (a == b) return 0u;
    if (a > b) {
        const int t = a;
        a = b;
        b = t;
    }
    constexpr std::array<int, 6> row_base = {0, 5, 9, 12, 14, 15};
    return static_cast<std::uint16_t>(1u << (row_base[std::size_t(a)] + (b - a - 1)));
}

constexpr std::uint16_t chunk_face_mask_pairs(std::uint8_t mask) noexcept {
    std::uint16_t out = 0u;
    for (int a = 0; a < 6; ++a) {
        if ((mask & (1u << a)) == 0u) continue;
        for (int b = a + 1; b < 6; ++b) {
            if ((mask & (1u << b)) != 0u) out |= chunk_face_pair_bit(a, b);
        }
    }
    return out;
}

inline constexpr std::array<std::uint16_t, 64> chunk_face_mask_pairs_lut = []() constexpr {
    std::array<std::uint16_t, 64> lut{};
    for (int m = 0; m < 64; ++m) {
        lut[std::size_t(m)] = chunk_face_mask_pairs(static_cast<std::uint8_t>(m));
    }
    return lut;
}();

// Immutable after publication. The server may construct a local snapshot and
// hand the very same allocation to the client cache, without hex encoding.
struct CachedChunk {
    inline static std::atomic<std::uint64_t> serial{0};
    const std::uint64_t identity = ++serial;
    Chunk blocks{};
    bool empty = true;
    bool all_opaque_solid = false;
    int uniform = -1;
    // 15-bit face-to-face visibility graph through see-through voxels (air / water).
    // Defaults to 0x7FFF (all faces connected) so synthetic test chunks never over-cull.
    std::uint16_t face_connectivity = 0x7FFFu;
    std::vector<std::pair<std::size_t, Voxel>> lamps;

    void index_lamps() {
        lamps.clear();
        std::array<std::uint64_t, 64> open_bits{};
        int open_count = 0;
        std::uint8_t boundary_open_faces = 0u;

        for (std::size_t i = 0; i < blocks.size(); ++i) {
            const Voxel raw = blocks[i];
            const Voxel m = material_of(raw);
            if (m == air || m == water) {
                open_bits[i >> 6u] |= (std::uint64_t{1} << (i & 63u));
                ++open_count;
                const int x = static_cast<int>(i & 15u);
                const int z = static_cast<int>((i >> 4u) & 15u);
                const int y = static_cast<int>(i >> 8u);
                if (x == 0)  boundary_open_faces |= (1u << 0);
                if (x == 15) boundary_open_faces |= (1u << 1);
                if (y == 0)  boundary_open_faces |= (1u << 2);
                if (y == 15) boundary_open_faces |= (1u << 3);
                if (z == 0)  boundary_open_faces |= (1u << 4);
                if (z == 15) boundary_open_faces |= (1u << 5);
            } else if (raw >= red_lamp && raw <= blue_lamp) {
                lamps.push_back({i, raw});
            }
        }

        all_opaque_solid = (open_count == 0);
        if (open_count == 0) {
            face_connectivity = 0x0000u;
            return;
        }
        if (open_count == static_cast<int>(chunk_volume)) {
            face_connectivity = 0x7FFFu;
            return;
        }
        if ((boundary_open_faces & (boundary_open_faces - 1u)) == 0u) {
            face_connectivity = 0x0000u;
            return;
        }

        const std::uint16_t max_possible = chunk_face_mask_pairs_lut[boundary_open_faces];
        std::uint16_t conn = 0u;
        std::array<std::uint16_t, chunk_volume> queue{};

        auto flood_from = [&](std::size_t seed_idx) noexcept {
            const std::uint64_t seed_mask = std::uint64_t{1} << (seed_idx & 63u);
            if ((open_bits[seed_idx >> 6u] & seed_mask) == 0u) return;
            open_bits[seed_idx >> 6u] &= ~seed_mask;
            std::size_t qh = 0, qt = 0;
            queue[qt++] = static_cast<std::uint16_t>(seed_idx);
            std::uint8_t touched = 0u;

            auto try_push = [&](std::size_t nb) noexcept {
                const std::uint64_t b = std::uint64_t{1} << (nb & 63u);
                auto& word = open_bits[nb >> 6u];
                if ((word & b) != 0u) {
                    word &= ~b;
                    queue[qt++] = static_cast<std::uint16_t>(nb);
                }
            };

            while (qh < qt) {
                const std::size_t cur = queue[qh++];
                const int x = static_cast<int>(cur & 15u);
                const int z = static_cast<int>((cur >> 4u) & 15u);
                const int y = static_cast<int>(cur >> 8u);

                if (x == 0) touched |= (1u << 0); else try_push(cur - 1u);
                if (x == 15) touched |= (1u << 1); else try_push(cur + 1u);

                if (y == 0) touched |= (1u << 2); else try_push(cur - 256u);
                if (y == 15) touched |= (1u << 3); else try_push(cur + 256u);

                if (z == 0) touched |= (1u << 4); else try_push(cur - 16u);
                if (z == 15) touched |= (1u << 5); else try_push(cur + 16u);
            }
            conn |= chunk_face_mask_pairs_lut[touched];
        };

        // Flood only from open voxels on the 6 outer faces of the chunk.
        for (int a = 0; a < 16 && conn != max_possible; ++a) {
            for (int b = 0; b < 16 && conn != max_possible; ++b) {
                if (boundary_open_faces & (1u << 0)) flood_from(std::size_t(0 + 16 * (b + 16 * a)));
                if (boundary_open_faces & (1u << 1)) flood_from(std::size_t(15 + 16 * (b + 16 * a)));
                if (boundary_open_faces & (1u << 2)) flood_from(std::size_t(a + 16 * (b + 16 * 0)));
                if (boundary_open_faces & (1u << 3)) flood_from(std::size_t(a + 16 * (b + 16 * 15)));
                if (boundary_open_faces & (1u << 4)) flood_from(std::size_t(a + 16 * (0 + 16 * b)));
                if (boundary_open_faces & (1u << 5)) flood_from(std::size_t(a + 16 * (15 + 16 * b)));
            }
        }
        face_connectivity = conn;
    }

    bool is_fully_opaque_solid() const noexcept {
        return all_opaque_solid || (uniform > 0 && uniform != int(water));
    }

    std::uint16_t effective_face_connectivity() const noexcept {
        if (empty || uniform == int(air) || uniform == int(water)) return 0x7FFFu;
        if (is_fully_opaque_solid()) return 0x0000u;
        return face_connectivity;
    }

    // Returns the 6-bit mask of chunk faces reachable through air/water from a local voxel box.
    // If the seed box contains only solid blocks (camera pressed into rock), conservatively returns 0x3F.
    std::uint8_t reachable_faces_from_box(int x0, int y0, int z0, int x1, int y1, int z1) const noexcept {
        if (empty || uniform == int(air) || uniform == int(water)) return 0x3Fu;
        if (is_fully_opaque_solid()) return 0x3Fu;

        std::array<std::uint64_t, 64> open_bits{};
        for (std::size_t i = 0; i < blocks.size(); ++i) {
            const Voxel m = material_of(blocks[i]);
            if (m == air || m == water) {
                open_bits[i >> 6u] |= (std::uint64_t{1} << (i & 63u));
            }
        }

        std::array<std::uint16_t, chunk_volume> queue{};
        std::size_t qh = 0, qt = 0;
        for (int y = y0; y <= y1; ++y) {
            if (y < 0 || y >= 16) continue;
            for (int z = z0; z <= z1; ++z) {
                if (z < 0 || z >= 16) continue;
                for (int x = x0; x <= x1; ++x) {
                    if (x < 0 || x >= 16) continue;
                    const std::size_t idx = std::size_t(x + 16 * (z + 16 * y));
                    const std::uint64_t b = std::uint64_t{1} << (idx & 63u);
                    if ((open_bits[idx >> 6u] & b) != 0u) {
                        open_bits[idx >> 6u] &= ~b;
                        queue[qt++] = static_cast<std::uint16_t>(idx);
                    }
                }
            }
        }
        if (qt == 0) return 0x3Fu;

        auto try_push = [&](std::size_t nb) noexcept {
            const std::uint64_t b = std::uint64_t{1} << (nb & 63u);
            auto& word = open_bits[nb >> 6u];
            if ((word & b) != 0u) {
                word &= ~b;
                queue[qt++] = static_cast<std::uint16_t>(nb);
            }
        };

        std::uint8_t touched = 0u;
        while (qh < qt) {
            const std::size_t cur = queue[qh++];
            const int x = static_cast<int>(cur & 15u);
            const int z = static_cast<int>((cur >> 4u) & 15u);
            const int y = static_cast<int>(cur >> 8u);

            if (x == 0) touched |= (1u << 0); else try_push(cur - 1u);
            if (x == 15) touched |= (1u << 1); else try_push(cur + 1u);

            if (y == 0) touched |= (1u << 2); else try_push(cur - 256u);
            if (y == 15) touched |= (1u << 3); else try_push(cur + 256u);

            if (z == 0) touched |= (1u << 4); else try_push(cur - 16u);
            if (z == 15) touched |= (1u << 5); else try_push(cur + 16u);

            if (touched == 0x3Fu) break;
        }
        return touched;
    }
};

} // namespace voxgie
