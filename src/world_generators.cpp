#include "voxgie/generators.hpp"
#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <mutex>
#include <random>

namespace voxgie {
namespace {

std::int64_t fdiv(std::int64_t n, std::int64_t d) noexcept {
    const auto q = n / d, r = n % d;
    return q - (r < 0 ? 1 : 0);
}

std::uint64_t mix64(std::uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

std::uint64_t seed_salt(std::uint64_t seed) noexcept {
    return seed == 0 ? 0ULL : mix64(seed ^ 0xA5A5F0F012345678ULL);
}

double hash2d(std::int64_t x, std::int64_t z, std::uint64_t salt) noexcept {
    const auto h = mix64(static_cast<std::uint64_t>(x) ^ mix64(static_cast<std::uint64_t>(z) + salt));
    return double(h >> 11) * (1.0 / 9007199254740992.0) * 2.0 - 1.0;
}

double smooth5(double t) noexcept {
    return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
}

double vnoise2(double x, double z, double scale, std::uint64_t salt) noexcept {
    const double sx = x / scale;
    const double sz = z / scale;
    const auto ix = static_cast<std::int64_t>(std::floor(sx));
    const auto iz = static_cast<std::int64_t>(std::floor(sz));
    const double fx = smooth5(sx - double(ix));
    const double fz = smooth5(sz - double(iz));
    const double v00 = hash2d(ix, iz, salt);
    const double v10 = hash2d(ix + 1, iz, salt);
    const double v01 = hash2d(ix, iz + 1, salt);
    const double v11 = hash2d(ix + 1, iz + 1, salt);
    const double vx0 = v00 + (v10 - v00) * fx;
    const double vx1 = v01 + (v11 - v01) * fx;
    return vx0 + (vx1 - vx0) * fz;
}

double fbm2(double x, double z, double base_scale, int octaves, std::uint64_t salt) noexcept {
    double sum = 0.0, amp = 1.0, norm = 0.0, sc = base_scale;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * vnoise2(x, z, sc, salt + std::uint64_t(i) * 0x27d4eb2f165667c5ULL);
        norm += amp;
        amp *= 0.5;
        sc *= 0.5;
    }
    return sum / norm;
}

Voxel overlay_tree_voxel(Voxel existing, Voxel add) noexcept {
    return (is_foliage(add) && existing != air) ? existing : add;
}

void add_candidate_span(IslandColumn& col, IslandSpan cand) noexcept {
    if (!cand.valid()) return;
    if (!col.lower.valid()) {
        col.lower = cand;
        return;
    }
    auto fuse = [](IslandSpan a, IslandSpan b) noexcept -> IslandSpan {
        IslandSpan out{};
        out.bot_y = std::min(a.bot_y, b.bot_y);
        out.top_y = std::max(a.top_y, b.top_y);
        out.style = (b.top_y >= a.top_y) ? b.style : a.style;
        out.slope = (b.top_y >= a.top_y) ? b.slope : a.slope;
        return out;
    };

    if (cand.top_y < col.lower.bot_y - 8) {
        if (!col.upper.valid()) {
            col.upper = col.lower;
            col.lower = cand;
        } else if (col.lower.top_y >= col.upper.bot_y - 8) {
            col.upper = fuse(col.lower, col.upper);
            col.lower = cand;
        } else if ((cand.top_y - cand.bot_y) > (col.lower.top_y - col.lower.bot_y)) {
            col.lower = cand;
        }
        return;
    }

    if (cand.bot_y <= col.lower.top_y + 8) {
        col.lower = fuse(col.lower, cand);
        if (col.upper.valid() && col.upper.bot_y <= col.lower.top_y + 8) {
            col.lower = fuse(col.lower, col.upper);
            col.upper = IslandSpan{};
        }
        return;
    }

    if (!col.upper.valid()) {
        col.upper = cand;
    } else if (cand.bot_y <= col.upper.top_y + 8 && cand.top_y >= col.upper.bot_y - 8) {
        col.upper = fuse(col.upper, cand);
    } else if ((cand.top_y - cand.bot_y) > (col.upper.top_y - col.upper.bot_y)) {
        col.upper = cand;
    }
}

std::uint8_t choose_island_style(double x, double z, int top_y, std::uint64_t seed_hint, std::uint64_t sm) noexcept {
    if (top_y >= 166) return 2;
    const double province = vnoise2(x, z, 420.0, 0x714a9b23ULL ^ sm) + 0.25 * double((seed_hint & 7u) - 3.5) / 3.5;
    if (province > 0.34) return 1;
    if (province < -0.44) return 3;
    return 0;
}

IslandColumn eval_raw_island_column(std::int64_t x, std::int64_t z, std::uint64_t seed) noexcept {
    IslandColumn out{};
    const double wx = double(x);
    const double wz = double(z);
    const std::uint64_t sm = seed_salt(seed);

    // 1. Spawn Sanctuary Island centered around (36, 36)
    {
        const double dx = wx - 36.0;
        const double dz = wz - 36.0;
        const double r2 = dx * dx + dz * dz;
        if (r2 < 78.0 * 78.0) {
            const double warp_r = 54.0 + 11.0 * fbm2(wx, wz, 28.0, 3, 0x10a1ULL ^ sm);
            const double dist = std::sqrt(r2);
            if (dist < warp_r) {
                const double t = std::clamp(1.0 - dist / warp_r, 0.0, 1.0);
                const double hill = 5.5 * fbm2(wx, wz, 34.0, 2, 0x10a2ULL ^ sm);
                const double spire = std::max(0.0, vnoise2(wx, wz, 11.0, 0x10a3ULL ^ sm)) * 16.0 * t;
                const int top_y = int(std::lround(65.0 + 5.0 * std::sqrt(t) + hill * t));
                const int depth = std::max(3, int(std::lround(5.0 + 36.0 * std::pow(t, 1.35) + spire)));
                IslandSpan s{};
                s.top_y = static_cast<std::int16_t>(top_y);
                s.bot_y = static_cast<std::int16_t>(top_y - depth + 1);
                s.style = 0;
                add_candidate_span(out, s);
            }
        }
    }

    // 2. Colossal Domain-Warped Continents, Sky-Atolls & Terraced Mesas
    {
        const double qx = wx + 52.0 * fbm2(wx, wz, 190.0, 2, 0x2101ULL ^ sm);
        const double qz = wz + 52.0 * fbm2(wx + 413.0, wz - 271.0, 190.0, 2, 0x2102ULL ^ sm);
        const double field = fbm2(qx, qz, 265.0, 3, 0x2103ULL ^ sm);
        const double ring_cut = vnoise2(qx, qz, 82.0, 0x2104ULL ^ sm);
        const bool is_atoll_hole = (field > 0.44 && ring_cut > 0.52);
        if (field > 0.14 && !is_atoll_hole) {
            const double m = std::clamp((field - 0.14) / 0.42, 0.0, 1.35);
            const double alt_wave = 78.0 + 58.0 * vnoise2(wx, wz, 520.0, 0x2105ULL ^ sm);
            double relief = 18.0 * fbm2(wx, wz, 56.0, 3, 0x2106ULL ^ sm);
            const std::uint8_t style = choose_island_style(wx, wz, int(alt_wave), 1u, sm);
            if (style == 1 && relief > 3.0) {
                relief = std::floor(relief / 5.0) * 5.0 + 1.5;
            }
            const double stalactite = std::pow(std::max(0.0, vnoise2(wx, wz, 13.0, 0x2107ULL ^ sm)), 1.6) * 26.0 * std::min(1.0, m);
            const int top_y = int(std::lround(alt_wave + (8.0 + relief) * std::min(1.0, std::sqrt(m))));
            const int thickness = std::max(3, int(std::lround(4.0 + 48.0 * std::pow(std::min(1.2, m), 1.3) + stalactite)));
            IslandSpan s{};
            s.top_y = static_cast<std::int16_t>(std::clamp(top_y, islands_min_world_y + 16, islands_max_world_y - 16));
            s.bot_y = static_cast<std::int16_t>(std::max<int>(islands_min_world_y, int(s.top_y) - thickness + 1));
            s.style = choose_island_style(wx, wz, s.top_y, 3u, sm);
            add_candidate_span(out, s);
        }
    }

    // 3. Medium Sculpted Sky-Islands in 112x112 Jittered Cells
    {
        constexpr std::int64_t cell = 112;
        const std::int64_t cx0 = fdiv(x, cell);
        const std::int64_t cz0 = fdiv(z, cell);
        for (std::int64_t dzc = -1; dzc <= 1; ++dzc) {
            for (std::int64_t dxc = -1; dxc <= 1; ++dxc) {
                const std::int64_t gx = cx0 + dxc;
                const std::int64_t gz = cz0 + dzc;
                if (gx == 0 && gz == 0) continue;
                std::uint64_t h = mix64(static_cast<std::uint64_t>(gx) ^ mix64(static_cast<std::uint64_t>(gz) + (0x3301ULL ^ sm)));
                if ((h & 255u) >= 200u) continue;
                auto next_u = [&]() noexcept -> double {
                    h = mix64(h);
                    return double(h & 0xFFFFFFu) / double(0x1000000u);
                };
                const double ix = (double(gx) + 0.18 + 0.64 * next_u()) * double(cell);
                const double iz = (double(gz) + 0.18 + 0.64 * next_u()) * double(cell);
                const int shape = int(next_u() * 4.0);
                const double angle = next_u() * 6.283185307179586;
                const double rx = (shape == 1) ? (30.0 + 22.0 * next_u())
                                : (shape == 3) ? (12.0 + 14.0 * next_u())
                                               : (16.0 + 22.0 * next_u());
                const double rz = (shape == 1) ? (8.5 + 8.5 * next_u())
                                : (shape == 3) ? (12.0 + 14.0 * next_u())
                                               : (15.0 + 21.0 * next_u());
                const double max_r = std::max(rx, rz) + 8.0;
                const double ddx = wx - ix;
                const double ddz = wz - iz;
                if (std::abs(ddx) > max_r || std::abs(ddz) > max_r) continue;

                const double ca = std::cos(angle), sa = std::sin(angle);
                const double ux = (ddx * ca + ddz * sa) / rx;
                const double uz = (-ddx * sa + ddz * ca) / rz;
                const double edge_warp = 0.16 * vnoise2(wx, wz, 14.0, (0x3309ULL ^ sm) + (h & 0xFFFFu));
                double d_norm = std::sqrt(ux * ux + uz * uz) + edge_warp;

                if (shape == 2) {
                    const double bx = ux - 0.48;
                    const double bz = uz - 0.12;
                    const double bite = std::sqrt(bx * bx + bz * bz);
                    if (bite < 0.66) {
                        d_norm = std::max(d_norm, 1.0 - (0.66 - bite) * 2.1);
                    }
                }
                if (d_norm >= 1.0) continue;

                const double t = std::clamp(1.0 - d_norm, 0.0, 1.0);
                const int base_alt = int(std::lround(-4.0 + 196.0 * next_u()));
                const double dome = (shape == 3)
                    ? std::min(1.0, t * 3.2) * 8.0
                    : std::sqrt(t) * (4.0 + 7.0 * std::max(0.0, vnoise2(wx, wz, 22.0, 0x3311ULL ^ sm)));
                const double spire_tip = (shape == 3 ? 28.0 : 14.0) *
                    std::pow(t, 1.45) * (0.55 + 0.45 * std::max(0.0, vnoise2(wx, wz, 9.0, 0x3312ULL ^ sm)));
                const int top_y = std::clamp(base_alt + int(std::lround(dome)), islands_min_world_y + 12, islands_max_world_y - 12);
                const int depth = std::max(2, int(std::lround(3.0 + (shape == 1 ? 12.0 : 24.0) * std::pow(t, 1.25) + spire_tip)));
                IslandSpan s{};
                s.top_y = static_cast<std::int16_t>(top_y);
                s.bot_y = static_cast<std::int16_t>(std::max<int>(islands_min_world_y, top_y - depth + 1));
                s.style = choose_island_style(wx, wz, top_y, h, sm);
                add_candidate_span(out, s);
            }
        }
    }

    // 4. Small Drifting Stepping-Stone Islets & High-Altitude Shards in 44x44 Cells
    {
        constexpr std::int64_t cell = 44;
        const std::int64_t cx0 = fdiv(x, cell);
        const std::int64_t cz0 = fdiv(z, cell);
        for (std::int64_t dzc = -1; dzc <= 1; ++dzc) {
            for (std::int64_t dxc = -1; dxc <= 1; ++dxc) {
                const std::int64_t gx = cx0 + dxc;
                const std::int64_t gz = cz0 + dzc;
                if (gx >= 0 && gx <= 1 && gz >= 0 && gz <= 1) continue;
                std::uint64_t h = mix64(static_cast<std::uint64_t>(gx) ^ mix64(static_cast<std::uint64_t>(gz) + (0x4401ULL ^ sm)));
                if ((h & 255u) >= 166u) continue;
                auto next_u = [&]() noexcept -> double {
                    h = mix64(h);
                    return double(h & 0xFFFFFFu) / double(0x1000000u);
                };
                const double ix = (double(gx) + 0.20 + 0.60 * next_u()) * double(cell);
                const double iz = (double(gz) + 0.20 + 0.60 * next_u()) * double(cell);
                const double rad = 4.2 + 9.2 * next_u();
                const double stretch = 0.65 + 0.70 * next_u();
                const double ddx = wx - ix;
                const double ddz = (wz - iz) * stretch;
                const double bound = rad + 3.0;
                if (std::abs(ddx) > bound || std::abs(ddz) > bound) continue;
                const double dist = std::sqrt(ddx * ddx + ddz * ddz) +
                                    1.6 * vnoise2(wx, wz, 7.5, (0x4409ULL ^ sm) + (h & 0xFFFu));
                if (dist >= rad) continue;
                const double t = std::clamp(1.0 - dist / rad, 0.0, 1.0);
                const int base_alt = int(std::lround(14.0 + 216.0 * next_u()));
                const int top_y = std::clamp(base_alt + int(std::lround(2.5 * t)), islands_min_world_y + 8, islands_max_world_y - 8);
                const int depth = std::max(2, int(std::lround(2.0 + (rad * 1.15) * std::pow(t, 1.2))));
                IslandSpan s{};
                s.top_y = static_cast<std::int16_t>(top_y);
                s.bot_y = static_cast<std::int16_t>(top_y - depth + 1);
                s.style = choose_island_style(wx, wz, top_y, h, sm);
                add_candidate_span(out, s);
            }
        }
    }

    return out;
}

Voxel sample_span_voxel(const IslandSpan& sp, std::int64_t x, std::int64_t y, std::int64_t z, std::uint64_t sm) noexcept {
    const int depth = int(sp.top_y) - int(y);
    const int from_bot = int(y) - int(sp.bot_y);
    const int thickness = int(sp.top_y) - int(sp.bot_y) + 1;
    const auto hmix = mix64((static_cast<std::uint64_t>(x) * 0x9e3779b1u ^
                             static_cast<std::uint64_t>(z) * 0x85ebca77u ^
                             static_cast<std::uint64_t>(y) * 0xc2b2ae3du) ^ sm);
    const int jitter = int(hmix & 7u);

    if (thickness >= 8 && from_bot <= 1) {
        if (sp.style == 2) return (jitter < 5) ? ice : slate;
        if (sp.style == 3) return basalt;
        if (sp.style == 1) return (jitter < 4) ? sandstone : granite;
        return (jitter < 5) ? limestone : granite;
    }

    if (depth == 0) {
        switch (sp.style) {
            case 2: return (jitter < 2) ? ice : snow;
            case 1: return (sp.slope >= 6) ? terracotta : ((jitter < 3) ? podzol : (jitter < 5 ? moss : grass));
            case 3: return (sp.slope >= 6 || jitter == 0) ? basalt : ((jitter < 5) ? moss : grass);
            default: return (sp.slope >= 7) ? limestone : ((jitter == 0) ? moss : grass);
        }
    }

    if (depth <= 4) {
        switch (sp.style) {
            case 2: return (depth <= 2) ? snow : ice;
            case 1: return (depth <= 2) ? dirt : terracotta;
            case 3: return (depth <= 2) ? peat : basalt;
            default: return dirt;
        }
    }

    if (sp.style == 1) {
        return (((y + 512) % 5) < 2) ? terracotta : sandstone;
    }
    if (sp.style == 2) {
        return (depth <= 9 && jitter < 4) ? ice : slate;
    }
    if (sp.style == 3) {
        return (jitter < 6) ? basalt : granite;
    }
    return (depth <= 10 && jitter < 3) ? clay : ((hmix & 16u) ? limestone : stone);
}

struct IslandTreePlan {
    bool valid = false;
    bool conical = false;
    std::int64_t x = 0, z = 0;
    int top_y = 0;
    int height = 0;
    double crown_radius = 6.0;
    Voxel bark = oak_bark, wood = oak_wood, leaves = oak_leaves;
    std::uint64_t seed = 0;
};

IslandTreePlan plan_island_tree(std::int64_t gx, std::int64_t gz, std::uint64_t world_seed) noexcept {
    IslandTreePlan out{};
    const std::uint64_t sm = seed_salt(world_seed);
    std::uint64_t h = mix64(static_cast<std::uint64_t>(gx) ^ mix64(static_cast<std::uint64_t>(gz) + (0x7719ULL ^ sm)));
    auto rnd = [&]() noexcept -> double {
        h = mix64(h);
        return double(h & 0xFFFFFFu) / double(0x1000000u);
    };
    const std::int64_t tx = gx * 80 + 16 + std::int64_t(rnd() * 48.0);
    const std::int64_t tz = gz * 80 + 16 + std::int64_t(rnd() * 48.0);
    if (tx < -coordinate_limit + 64 || tx >= coordinate_limit - 64 ||
        tz < -coordinate_limit + 64 || tz >= coordinate_limit - 64) {
        return out;
    }
    if ((tx - 36) * (tx - 36) + (tz - 36) * (tz - 36) < 32 * 32) return out;
    if (rnd() < 0.22) return out;

    const IslandColumn center = eval_raw_island_column(tx, tz, world_seed);
    const IslandSpan sp = (center.upper.valid() && (center.upper.top_y - center.upper.bot_y) >= 8)
                              ? center.upper
                              : center.lower;
    if (!sp.valid() || (sp.top_y - sp.bot_y) < 8) return out;

    for (auto [ox, oz] : {std::pair{-3, 0}, std::pair{3, 0}, std::pair{0, -3}, std::pair{0, 3}}) {
        const IslandColumn nb = eval_raw_island_column(tx + ox, tz + oz, world_seed);
        const bool match_main = nb.lower.valid() && std::abs(int(nb.lower.top_y) - int(sp.top_y)) <= 4;
        const bool match_up = nb.upper.valid() && std::abs(int(nb.upper.top_y) - int(sp.top_y)) <= 4;
        if (!match_main && !match_up) return out;
    }

    out.valid = true;
    out.x = tx;
    out.z = tz;
    out.top_y = sp.top_y;
    out.seed = h;
    const int pick = int(rnd() * 10.0);
    if (sp.style == 2) {
        out.conical = true;
        out.bark = spruce_bark; out.wood = spruce_wood; out.leaves = spruce_leaves;
        out.height = 18 + int(rnd() * 14.0);
        out.crown_radius = 5.5 + rnd() * 2.5;
    } else if (sp.style == 1) {
        if (pick < 6) {
            out.bark = pine_bark; out.wood = pine_wood; out.leaves = pine_leaves;
        } else {
            out.bark = maple_bark; out.wood = maple_wood; out.leaves = maple_leaves;
        }
        out.height = 15 + int(rnd() * 12.0);
        out.crown_radius = 6.5 + rnd() * 3.0;
    } else {
        if (pick < 4) {
            out.bark = oak_bark; out.wood = oak_wood; out.leaves = oak_leaves;
        } else if (pick < 7) {
            out.bark = birch_bark; out.wood = birch_wood; out.leaves = birch_leaves;
        } else if (pick < 9) {
            out.bark = maple_bark; out.wood = maple_wood; out.leaves = maple_leaves;
        } else {
            out.conical = true;
            out.bark = spruce_bark; out.wood = spruce_wood; out.leaves = spruce_leaves;
        }
        out.height = 16 + int(rnd() * 15.0);
        out.crown_radius = 6.5 + rnd() * 3.5;
    }
    return out;
}

OrganicTree build_island_tree(const IslandTreePlan& plan) {
    OrganicTree tree{};
    if (!plan.valid) return tree;
    tree.trunks = 1;
    tree.ground_y = plan.top_y;
    tree.collar_y = plan.top_y + 1;
    tree.height = plan.height;

    auto put = [&](Vec3 p, Voxel v) {
        if (!valid_voxel_position(p)) return;
        auto [it, inserted] = tree.blocks.emplace(p, v);
        if (!inserted && is_foliage(it->second) && !is_foliage(v)) {
            it->second = v;
        }
    };

    std::uint64_t s = plan.seed ^ 0x9e3779b97f4a7c15ULL;
    auto rnd = [&]() noexcept -> double {
        s = mix64(s);
        return double(s & 0xFFFFFFu) / double(0x1000000u);
    };
    const double lean_x = (rnd() - 0.5) * 2.6;
    const double lean_z = (rnd() - 0.5) * 2.6;

    for (int dy = -2; dy <= plan.height; ++dy) {
        const double t = std::clamp(double(dy) / double(std::max(1, plan.height)), 0.0, 1.0);
        const double cx = double(plan.x) + lean_x * t * t;
        const double cz = double(plan.z) + lean_z * t * t;
        const double rad = (dy <= 1) ? 1.55 : (1.35 * (1.0 - 0.45 * t));
        const int r_ceil = int(std::ceil(rad));
        const std::int64_t wy = std::int64_t(plan.top_y) + dy;
        for (int oz = -r_ceil; oz <= r_ceil; ++oz) {
            for (int ox = -r_ceil; ox <= r_ceil; ++ox) {
                const double dx = (double(std::lround(cx)) + ox) - cx;
                const double dz = (double(std::lround(cz)) + oz) - cz;
                const double d2 = dx * dx + dz * dz;
                if (d2 <= rad * rad) {
                    const Voxel mat = (rad > 1.05 && d2 < (rad - 0.8) * (rad - 0.8)) ? plan.wood : plan.bark;
                    put({std::int64_t(std::lround(cx)) + ox, wy, std::int64_t(std::lround(cz)) + oz}, mat);
                }
            }
        }
    }

    if (plan.conical) {
        const int crown_lo = std::max(5, plan.height / 4);
        for (int dy = crown_lo; dy <= plan.height + 3; ++dy) {
            const double u = double(dy - crown_lo) / double(std::max(1, plan.height + 3 - crown_lo));
            const double tier = 0.78 + 0.22 * std::sin(double(dy) * 1.9);
            const double r = std::max(1.2, plan.crown_radius * (1.0 - 0.82 * u) * tier);
            const int rc = int(std::ceil(r));
            const std::int64_t tx = std::int64_t(std::lround(double(plan.x) + lean_x * u * u));
            const std::int64_t tz = std::int64_t(std::lround(double(plan.z) + lean_z * u * u));
            const std::int64_t wy = std::int64_t(plan.top_y) + dy;
            for (int oz = -rc; oz <= rc; ++oz) {
                for (int ox = -rc; ox <= rc; ++ox) {
                    if (ox * ox + oz * oz <= r * r) put({tx + ox, wy, tz + oz}, plan.leaves);
                }
            }
        }
    } else {
        const double top_cx = double(plan.x) + lean_x;
        const double top_cz = double(plan.z) + lean_z;
        const double top_cy = double(plan.top_y + plan.height);
        auto stamp_lobe = [&](double lx, double ly, double lz, double rx, double ry) {
            const int ix0 = int(std::floor(lx - rx)), ix1 = int(std::ceil(lx + rx));
            const int iy0 = int(std::floor(ly - ry)), iy1 = int(std::ceil(ly + ry));
            const int iz0 = int(std::floor(lz - rx)), iz1 = int(std::ceil(lz + rx));
            for (int y = iy0; y <= iy1; ++y) {
                for (int z = iz0; z <= iz1; ++z) {
                    for (int x = ix0; x <= ix1; ++x) {
                        const double nx = (double(x) - lx) / rx;
                        const double ny = (double(y) - ly) / ry;
                        const double nz = (double(z) - lz) / rx;
                        const double n2 = nx * nx + ny * ny + nz * nz;
                        const auto jitter = mix64(std::uint64_t(x) * 73856093u ^ std::uint64_t(y) * 19349663u ^ std::uint64_t(z) * 83492791u);
                        if (n2 <= 0.92 + 0.16 * double(jitter & 15u) / 15.0) {
                            put({x, y, z}, plan.leaves);
                        }
                    }
                }
            }
        };
        stamp_lobe(top_cx, top_cy + 1.0, top_cz, plan.crown_radius * 0.88, plan.crown_radius * 0.62);
        const int branches = 4;
        for (int b = 0; b < branches; ++b) {
            const double ang = double(b) * (6.283185307179586 / double(branches)) + rnd() * 0.9;
            const double dist = plan.crown_radius * (0.52 + 0.25 * rnd());
            const double bx = top_cx + std::cos(ang) * dist;
            const double bz = top_cz + std::sin(ang) * dist;
            const double by = top_cy - 1.5 + rnd() * 2.5;
            for (int st = 1; st <= 6; ++st) {
                const double f = double(st) / 6.0;
                put({std::int64_t(std::lround(top_cx + (bx - top_cx) * f)),
                     std::int64_t(std::lround((top_cy - 3.0) + (by - (top_cy - 3.0)) * f)),
                     std::int64_t(std::lround(top_cz + (bz - top_cz) * f))}, plan.bark);
            }
            stamp_lobe(bx, by, bz, plan.crown_radius * 0.58, plan.crown_radius * 0.46);
        }
    }

    for (const auto& [pos, v] : tree.blocks) {
        const auto a = address_of(pos);
        tree.by_chunk[a.chunk].emplace_back(index(a.x, a.y, a.z), v);
    }
    tree.finalize_index();
    return tree;
}

std::string_view trim_ascii(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

} // namespace

std::uint64_t generate_random_world_seed() noexcept {
    static std::atomic<std::uint64_t> counter{1};
    std::random_device rd;
    const std::uint64_t r0 = (static_cast<std::uint64_t>(rd()) << 32) ^ static_cast<std::uint64_t>(rd());
    const std::uint64_t t0 = static_cast<std::uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const std::uint64_t c0 = counter.fetch_add(0x9e3779b97f4a7c15ULL, std::memory_order_relaxed);
    std::uint64_t s = mix64(r0 ^ mix64(t0 + c0));
    if (s == 0) s = 0x517cc1b727220a95ULL;
    return s;
}

std::uint64_t parse_world_seed_input(std::string_view text) noexcept {
    const std::string_view sv = trim_ascii(text);
    if (sv.empty()) return generate_random_world_seed();

    // Support unsigned 64-bit decimal or signed 64-bit decimal integers directly:
    if (sv.front() == '-' && sv.size() > 1) {
        std::int64_t signed_val = 0;
        const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), signed_val, 10);
        if (ec == std::errc{} && ptr == sv.data() + sv.size()) {
            const auto u = static_cast<std::uint64_t>(signed_val);
            return u == 0 ? 0x9e3779b97f4a7c15ULL : u;
        }
    } else {
        std::string_view digits = (sv.front() == '+' && sv.size() > 1) ? sv.substr(1) : sv;
        std::uint64_t unsigned_val = 0;
        const auto [ptr, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), unsigned_val, 10);
        if (ec == std::errc{} && ptr == digits.data() + digits.size()) {
            // Even if user explicitly typed "0", map to a non-zero canonical seed so WORLD_INFO
            // transmits it explicitly and distinguishes user-seeded "0" from legacy unseeded worlds!
            return unsigned_val == 0 ? 0x9e3779b97f4a7c15ULL : unsigned_val;
        }
    }

    // Arbitrary text phrase: 64-bit FNV-1a + SplitMix64 avalanche
    std::uint64_t h = 0xcbf29ce484222325ULL;
    for (unsigned char ch : sv) {
        h ^= static_cast<std::uint64_t>(ch);
        h *= 0x100000001b3ULL;
    }
    h = mix64(h);
    return h == 0 ? 0x517cc1b727220a95ULL : h;
}

std::string format_world_seed(std::uint64_t seed) {
    return std::to_string(seed);
}

TerrainVersion preset_to_terrain_version(WorldGeneratorPreset preset) noexcept {
    switch (preset) {
        case WorldGeneratorPreset::realistic: return TerrainVersion::realistic;
        case WorldGeneratorPreset::classic:   return TerrainVersion::canopy;
        case WorldGeneratorPreset::flat:      return TerrainVersion::flat;
        case WorldGeneratorPreset::islands:   return TerrainVersion::islands;
        case WorldGeneratorPreset::custom:    return TerrainVersion::realistic;
    }
    return TerrainVersion::realistic;
}

WorldGeneratorPreset terrain_version_to_preset(TerrainVersion version) noexcept {
    switch (version) {
        case TerrainVersion::flat:      return WorldGeneratorPreset::flat;
        case TerrainVersion::islands:   return WorldGeneratorPreset::islands;
        case TerrainVersion::biomes:    return WorldGeneratorPreset::realistic;
        case TerrainVersion::realistic: return WorldGeneratorPreset::realistic;
        default:                        return WorldGeneratorPreset::classic;
    }
}

std::string_view terrain_version_tag(TerrainVersion version) noexcept {
    switch (version) {
        case TerrainVersion::legacy:    return "legacy-1";
        case TerrainVersion::natural:   return "natural-2";
        case TerrainVersion::leafy:     return "leafy-3";
        case TerrainVersion::organic:   return "organic-4";
        case TerrainVersion::expanded:  return "expanded-5";
        case TerrainVersion::canopy:    return "canopy-6";
        case TerrainVersion::biomes:    return "biomes-7";
        case TerrainVersion::flat:      return "flat-8";
        case TerrainVersion::islands:   return "islands-9";
        case TerrainVersion::realistic: return "realistic-10";
    }
    return "realistic-10";
}

std::optional<TerrainVersion> parse_terrain_version_tag(std::string_view tag) noexcept {
    if (tag == "legacy-1" || tag == "legacy")       return TerrainVersion::legacy;
    if (tag == "natural-2" || tag == "natural")     return TerrainVersion::natural;
    if (tag == "leafy-3" || tag == "leafy")         return TerrainVersion::leafy;
    if (tag == "organic-4" || tag == "organic")     return TerrainVersion::organic;
    if (tag == "expanded-5" || tag == "expanded")   return TerrainVersion::expanded;
    if (tag == "canopy-6" || tag == "canopy" || tag == "classic") return TerrainVersion::canopy;
    if (tag == "biomes-7" || tag == "biomes")       return TerrainVersion::biomes;
    if (tag == "flat-8" || tag == "flat")           return TerrainVersion::flat;
    if (tag == "islands-9" || tag == "islands")     return TerrainVersion::islands;
    if (tag == "realistic-10" || tag == "realistic") return TerrainVersion::realistic;
    return std::nullopt;
}

std::string_view generator_name_key(WorldGeneratorPreset preset) noexcept {
    switch (preset) {
        case WorldGeneratorPreset::realistic: return "gen.realistic.name";
        case WorldGeneratorPreset::classic:   return "gen.classic.name";
        case WorldGeneratorPreset::flat:      return "gen.flat.name";
        case WorldGeneratorPreset::islands:   return "gen.islands.name";
        case WorldGeneratorPreset::custom:    return "gen.custom.name";
    }
    return "gen.realistic.name";
}

std::string_view generator_desc_key(WorldGeneratorPreset preset) noexcept {
    switch (preset) {
        case WorldGeneratorPreset::realistic: return "gen.realistic.desc";
        case WorldGeneratorPreset::classic:   return "gen.classic.desc";
        case WorldGeneratorPreset::flat:      return "gen.flat.desc";
        case WorldGeneratorPreset::islands:   return "gen.islands.desc";
        case WorldGeneratorPreset::custom:    return "gen.custom.desc";
    }
    return "gen.realistic.desc";
}

std::string_view terrain_version_name_key(TerrainVersion version) noexcept {
    switch (version) {
        case TerrainVersion::biomes:    return "gen.realistic.name";
        case TerrainVersion::realistic: return "gen.realistic.name";
        case TerrainVersion::flat:      return "gen.flat.name";
        case TerrainVersion::islands:   return "gen.islands.name";
        default:                        return "gen.classic.name";
    }
}

Voxel sample_flat_voxel(std::int64_t y) noexcept {
    if (y > flat_ground_y) return air;
    if (y == flat_ground_y) return grass;
    if (y >= flat_ground_y - 12) return dirt;
    return stone;
}

void generate_flat_chunk(Vec3 c, Chunk& out) noexcept {
    const std::int64_t base_y = c.y * chunk_edge;
    if (base_y > flat_ground_y) {
        out.fill(air);
        return;
    }
    if (base_y + chunk_edge - 1 < flat_ground_y - 12) {
        out.fill(stone);
        return;
    }
    for (int y = 0; y < chunk_edge; ++y) {
        const Voxel v = sample_flat_voxel(base_y + y);
        for (int z = 0; z < chunk_edge; ++z) {
            for (int x = 0; x < chunk_edge; ++x) {
                out[index(x, y, z)] = v;
            }
        }
    }
}

IslandColumn sample_island_column(std::int64_t x, std::int64_t z, std::uint64_t seed) noexcept {
    IslandColumn col = eval_raw_island_column(x, z, seed);
    if (col.lower.valid() || col.upper.valid()) {
        const IslandColumn px = eval_raw_island_column(x + 2, z, seed);
        const IslandColumn pz = eval_raw_island_column(x, z + 2, seed);
        if (col.lower.valid()) {
            const int dx = px.lower.valid() ? std::abs(int(px.lower.top_y) - int(col.lower.top_y)) : 6;
            const int dz = pz.lower.valid() ? std::abs(int(pz.lower.top_y) - int(col.lower.top_y)) : 6;
            col.lower.slope = static_cast<std::uint8_t>(std::clamp(dx + dz, 0, 255));
        }
        if (col.upper.valid()) {
            const int dx = px.upper.valid() ? std::abs(int(px.upper.top_y) - int(col.upper.top_y)) : 6;
            const int dz = pz.upper.valid() ? std::abs(int(pz.upper.top_y) - int(col.upper.top_y)) : 6;
            col.upper.slope = static_cast<std::uint8_t>(std::clamp(dx + dz, 0, 255));
        }
    }
    return col;
}

std::shared_ptr<const ChunkIslandColumns> cached_chunk_island_columns(std::int64_t cx, std::int64_t cz, std::uint64_t seed) {
    struct Slot {
        std::int64_t cx = 0x7fffffffffffffffLL, cz = 0x7fffffffffffffffLL;
        std::uint64_t seed = 0;
        std::shared_ptr<const ChunkIslandColumns> value;
    };
    struct Shard {
        std::mutex m;
        std::array<Slot, 64> slots{};
    };
    static std::array<Shard, 16> shards;
    const std::uint64_t h = mix64(static_cast<std::uint64_t>(cx) ^ mix64(static_cast<std::uint64_t>(cz) + (0x91e10da5ULL ^ seed)));
    auto& shard = shards[h & 15u];
    const std::size_t slot_idx = static_cast<std::size_t>((h >> 4) & 63u);
    {
        std::lock_guard lock(shard.m);
        const auto& s = shard.slots[slot_idx];
        if (s.value && s.cx == cx && s.cz == cz && s.seed == seed) return s.value;
    }

    std::array<IslandColumn, 18 * 18> raw{};
    const std::int64_t wx0 = cx * chunk_edge;
    const std::int64_t wz0 = cz * chunk_edge;
    for (int iz = 0; iz < 18; ++iz) {
        for (int ix = 0; ix < 18; ++ix) {
            if (ix >= 16 && iz >= 16) continue;
            raw[std::size_t(iz * 18 + ix)] = eval_raw_island_column(wx0 + ix, wz0 + iz, seed);
        }
    }

    auto built = std::make_shared<ChunkIslandColumns>();
    for (int lz = 0; lz < chunk_edge; ++lz) {
        for (int lx = 0; lx < chunk_edge; ++lx) {
            IslandColumn col = raw[std::size_t(lz * 18 + lx)];
            const IslandColumn& px = raw[std::size_t(lz * 18 + (lx + 2))];
            const IslandColumn& pz = raw[std::size_t((lz + 2) * 18 + lx)];
            if (col.lower.valid()) {
                const int dx = px.lower.valid() ? std::abs(int(px.lower.top_y) - int(col.lower.top_y)) : 6;
                const int dz = pz.lower.valid() ? std::abs(int(pz.lower.top_y) - int(col.lower.top_y)) : 6;
                col.lower.slope = static_cast<std::uint8_t>(std::clamp(dx + dz, 0, 255));
                built->any_valid = true;
                built->min_bot_y = std::min(built->min_bot_y, int(col.lower.bot_y));
                built->max_top_y = std::max(built->max_top_y, int(col.lower.top_y));
            }
            if (col.upper.valid()) {
                const int dx = px.upper.valid() ? std::abs(int(px.upper.top_y) - int(col.upper.top_y)) : 6;
                const int dz = pz.upper.valid() ? std::abs(int(pz.upper.top_y) - int(col.upper.top_y)) : 6;
                col.upper.slope = static_cast<std::uint8_t>(std::clamp(dx + dz, 0, 255));
                built->any_valid = true;
                built->min_bot_y = std::min(built->min_bot_y, int(col.upper.bot_y));
                built->max_top_y = std::max(built->max_top_y, int(col.upper.top_y));
            }
            built->cols[std::size_t(lz * chunk_edge + lx)] = col;
        }
    }

    {
        std::lock_guard lock(shard.m);
        shard.slots[slot_idx] = {cx, cz, seed, built};
    }
    return built;
}

Voxel sample_island_voxel(const IslandColumn& col, std::int64_t x, std::int64_t y, std::int64_t z, std::uint64_t seed) noexcept {
    const std::uint64_t sm = seed_salt(seed);
    if (col.lower.valid() && y >= col.lower.bot_y && y <= col.lower.top_y) {
        return sample_span_voxel(col.lower, x, y, z, sm);
    }
    if (col.upper.valid() && y >= col.upper.bot_y && y <= col.upper.top_y) {
        return sample_span_voxel(col.upper, x, y, z, sm);
    }
    return air;
}

std::array<float, 3> island_grass_tint(std::int64_t x, std::int64_t z, std::uint64_t seed) noexcept {
    const double p = vnoise2(double(x), double(z), 420.0, 0x714a9b23ULL ^ seed_salt(seed));
    if (p > 0.25) {
        const float w = static_cast<float>(std::clamp((p - 0.25) / 0.35, 0.0, 1.0));
        return {0.82f + 0.42f * w, 1.18f - 0.14f * w, 0.72f - 0.08f * w};
    }
    if (p < -0.25) {
        const float w = static_cast<float>(std::clamp((-0.25 - p) / 0.35, 0.0, 1.0));
        return {0.82f - 0.10f * w, 1.18f - 0.20f * w, 0.72f + 0.36f * w};
    }
    return {0.82f, 1.18f, 0.72f};
}

DistantTreeSummary describe_island_tree(std::int64_t gx, std::int64_t gz, std::uint64_t seed) noexcept {
    DistantTreeSummary out{};
    const auto plan = plan_island_tree(gx, gz, seed);
    if (!plan.valid) return out;
    out.valid = true;
    out.conical = plan.conical;
    out.x = plan.x;
    out.base_y = plan.top_y;
    out.z = plan.z;
    out.height = plan.height;
    out.crown_start = plan.conical ? std::max(5, plan.height / 4) : std::max(6, plan.height - 6);
    out.crown_radius = plan.crown_radius;
    out.trunk_radius = 1.35;
    out.bark = plan.bark;
    out.leaves = plan.leaves;
    return out;
}

std::shared_ptr<const OrganicTree> cached_island_tree(std::int64_t gx, std::int64_t gz, std::uint64_t seed) {
    struct Entry {
        std::int64_t gx = 0x7fffffffffffffffLL, gz = 0x7fffffffffffffffLL;
        std::uint64_t seed = 0;
        std::shared_ptr<const OrganicTree> tree;
    };
    struct Shard {
        std::mutex m;
        std::array<Entry, 32> slots{};
    };
    static std::array<Shard, 16> shards;
    const auto h = mix64(static_cast<std::uint64_t>(gx) ^ mix64(static_cast<std::uint64_t>(gz) + (0x5571ULL ^ seed)));
    auto& shard = shards[h & 15u];
    const std::size_t idx = static_cast<std::size_t>((h >> 4) & 31u);
    {
        std::lock_guard lock(shard.m);
        if (shard.slots[idx].tree && shard.slots[idx].gx == gx && shard.slots[idx].gz == gz && shard.slots[idx].seed == seed) {
            return shard.slots[idx].tree;
        }
    }
    auto built = std::make_shared<const OrganicTree>(build_island_tree(plan_island_tree(gx, gz, seed)));
    {
        std::lock_guard lock(shard.m);
        shard.slots[idx] = {gx, gz, seed, built};
    }
    return built;
}

void generate_islands_chunk(Vec3 c, Chunk& out, std::uint64_t seed) {
    const std::int64_t base_y = c.y * chunk_edge;
    if (base_y > islands_max_world_y + 40 || base_y + chunk_edge - 1 < islands_min_world_y) {
        out.fill(air);
        return;
    }
    const auto cic = cached_chunk_island_columns(c.x, c.z, seed);
    out.fill(air);
    if (cic->any_valid && base_y <= std::int64_t(cic->max_top_y) && base_y + chunk_edge - 1 >= std::int64_t(cic->min_bot_y)) {
        const std::int64_t wx0 = c.x * chunk_edge;
        const std::int64_t wz0 = c.z * chunk_edge;
        for (int lz = 0; lz < chunk_edge; ++lz) {
            for (int lx = 0; lx < chunk_edge; ++lx) {
                const auto& col = cic->cols[std::size_t(lz * chunk_edge + lx)];
                if (!col.any()) continue;
                for (int ly = 0; ly < chunk_edge; ++ly) {
                    const std::int64_t wy = base_y + ly;
                    out[index(lx, ly, lz)] = sample_island_voxel(col, wx0 + lx, wy, wz0 + lz, seed);
                }
            }
        }
    }

    const std::int64_t gx0 = fdiv(c.x * chunk_edge + 8, 80);
    const std::int64_t gz0 = fdiv(c.z * chunk_edge + 8, 80);
    for (std::int64_t dz = -1; dz <= 1; ++dz) {
        for (std::int64_t dx = -1; dx <= 1; ++dx) {
            const auto tree = cached_island_tree(gx0 + dx, gz0 + dz, seed);
            if (tree->blocks.empty()) continue;
            auto it = tree->by_chunk.find(c);
            if (it == tree->by_chunk.end()) continue;
            for (auto [idx, v] : it->second) {
                out[idx] = overlay_tree_voxel(out[idx], v);
            }
        }
    }
}

Voxel sample_islands_world_voxel(Vec3 p, std::uint64_t seed) {
    if (p.y > islands_max_world_y + 40 || p.y < islands_min_world_y) return air;
    const auto col = sample_island_column(p.x, p.z, seed);
    Voxel v = sample_island_voxel(col, p.x, p.y, p.z, seed);
    const std::int64_t gx0 = fdiv(p.x, 80);
    const std::int64_t gz0 = fdiv(p.z, 80);
    for (std::int64_t dz = -1; dz <= 1; ++dz) {
        for (std::int64_t dx = -1; dx <= 1; ++dx) {
            const auto tree = cached_island_tree(gx0 + dx, gz0 + dz, seed);
            if (tree->blocks.empty()) continue;
            auto it = tree->blocks.find(p);
            if (it != tree->blocks.end()) v = overlay_tree_voxel(v, it->second);
        }
    }
    return v;
}

} // namespace voxgie
