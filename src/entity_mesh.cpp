#include "voxgie/entity_mesh.hpp"
#include "voxgie/ambient.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace voxgie {

EntityMesh mesh_entity(const EntityReplica& entity) {
    EntityMesh result;
    const auto& cells = entity.cells();
    if (cells.empty()) return result;
    result.anchor = cells.begin()->first;
    auto query = [&](Vec3 p) noexcept -> Voxel { return entity.voxel_at(p); };
    result.quads.reserve(cells.size() * 3);
    for (const auto& [cell, material] : cells) {
        for (int axis = 0; axis < 3; ++axis) {
            for (int dir : {-1, 1}) {
                Vec3 adjacent = cell;
                if (axis == 0) adjacent.x += dir;
                else if (axis == 1) adjacent.y += dir;
                else adjacent.z += dir;
                if (query(adjacent) != air) continue;
                const int u = (axis + 1) % 3, v = (axis + 2) % 3;
                int pos[] = {int(cell.x - result.anchor.x), int(cell.y - result.anchor.y), int(cell.z - result.anchor.z)};
                auto point = [&](int du, int dv) {
                    int p[] = {pos[0], pos[1], pos[2]};
                    p[axis] += (dir > 0);
                    p[u] += du;
                    p[v] += dv;
                    return MeshPoint{p[0], p[1], p[2]};
                };
                auto shade = ambient_corners(cell, axis, dir, query);
                MeshQuad q{};
                q.material = material;
                q.axis = axis;
                q.direction = dir;
                if (dir > 0) {
                    q.corners = {point(0, 0), point(1, 0), point(1, 1), point(0, 1)};
                    q.ambient = shade;
                } else {
                    q.corners = {point(0, 0), point(0, 1), point(1, 1), point(1, 0)};
                    q.ambient = {shade[0], shade[3], shade[2], shade[1]};
                }
                result.quads.push_back(q);
            }
        }
    }
    return result;
}

EntityMesh mesh_entity_merged(const EntityReplica& entity) {
    EntityMesh unit = mesh_entity(entity);
    if (unit.quads.size() <= 4) return unit;

    const Vec3 lmin = entity.local_min();
    const Vec3 lmax = entity.local_max();
    const std::int64_t dx = lmax.x - lmin.x + 1;
    const std::int64_t dy = lmax.y - lmin.y + 1;
    const std::int64_t dz = lmax.z - lmin.z + 1;
    // Fallback to unmerged unit quads if bounding box slice is unusually huge
    if (dx > 512 || dy > 512 || dz > 512) return unit;

    struct SliceKey {
        int axis;
        int dir;
        int w; // coordinate along `axis` relative to anchor
        bool operator==(const SliceKey&) const = default;
    };
    struct SliceHash {
        std::size_t operator()(const SliceKey& k) const noexcept {
            return static_cast<std::size_t>(k.w) * 1315423911u ^
                   static_cast<std::size_t>((k.axis << 2) | (k.dir > 0 ? 1 : 0));
        }
    };
    struct FaceTile {
        int u = 0;
        int v = 0;
        std::uint32_t token = 0; // non-zero packed (material | ao0..ao3)
        Voxel material = air;
        std::array<std::uint8_t, 4> ambient{};
    };

    auto comp = [](MeshPoint p, int a) noexcept { return a == 0 ? p.x : (a == 1 ? p.y : p.z); };

    std::unordered_map<SliceKey, std::vector<FaceTile>, SliceHash> slices;
    slices.reserve(64);
    for (const auto& q : unit.quads) {
        const int u = (q.axis + 1) % 3, v = (q.axis + 2) % 3;
        const int w_plane = comp(q.corners[0], q.axis);
        const int u0 = comp(q.corners[0], u);
        const int v0 = comp(q.corners[0], v);
        const std::uint32_t tok = (1u << 24) |
                                  (static_cast<std::uint32_t>(q.material) << 16) |
                                  (static_cast<std::uint32_t>(q.ambient[0] & 3u) << 6) |
                                  (static_cast<std::uint32_t>(q.ambient[1] & 3u) << 4) |
                                  (static_cast<std::uint32_t>(q.ambient[2] & 3u) << 2) |
                                  static_cast<std::uint32_t>(q.ambient[3] & 3u);
        slices[{q.axis, q.direction, w_plane}].push_back({u0, v0, tok, q.material, q.ambient});
    }

    EntityMesh out;
    out.anchor = unit.anchor;
    out.quads.reserve(unit.quads.size() / 2 + 4);

    std::vector<FaceTile> grid;
    for (auto& [sk, tiles] : slices) {
        if (tiles.size() == 1) {
            const auto& t = tiles[0];
            const int u = (sk.axis + 1) % 3, v = (sk.axis + 2) % 3;
            auto mk = [&](int pu, int pv) {
                int c[3] = {0, 0, 0};
                c[sk.axis] = sk.w;
                c[u] = pu;
                c[v] = pv;
                return MeshPoint{c[0], c[1], c[2]};
            };
            MeshQuad q{};
            q.material = t.material;
            q.axis = sk.axis;
            q.direction = sk.dir;
            q.ambient = t.ambient;
            if (sk.dir > 0) q.corners = {mk(t.u, t.v), mk(t.u + 1, t.v), mk(t.u + 1, t.v + 1), mk(t.u, t.v + 1)};
            else q.corners = {mk(t.u, t.v), mk(t.u, t.v + 1), mk(t.u + 1, t.v + 1), mk(t.u + 1, t.v)};
            out.quads.push_back(q);
            continue;
        }

        int umin = tiles[0].u, umax = tiles[0].u;
        int vmin = tiles[0].v, vmax = tiles[0].v;
        for (const auto& t : tiles) {
            umin = std::min(umin, t.u); umax = std::max(umax, t.u);
            vmin = std::min(vmin, t.v); vmax = std::max(vmax, t.v);
        }
        const int su = umax - umin + 1;
        const int sv = vmax - vmin + 1;
        grid.assign(static_cast<std::size_t>(su * sv), FaceTile{});
        for (const auto& t : tiles) {
            grid[static_cast<std::size_t>((t.v - vmin) * su + (t.u - umin))] = t;
        }

        const int u_ax = (sk.axis + 1) % 3, v_ax = (sk.axis + 2) % 3;
        auto mk = [&](int pu, int pv) {
            int c[3] = {0, 0, 0};
            c[sk.axis] = sk.w;
            c[u_ax] = pu;
            c[v_ax] = pv;
            return MeshPoint{c[0], c[1], c[2]};
        };

        for (int j = 0; j < sv; ++j) {
            for (int i = 0; i < su;) {
                const FaceTile base = grid[static_cast<std::size_t>(j * su + i)];
                if (base.token == 0u) { ++i; continue; }
                int w_len = 1;
                while (i + w_len < su && grid[static_cast<std::size_t>(j * su + i + w_len)].token == base.token) {
                    ++w_len;
                }
                int h_len = 1;
                while (j + h_len < sv) {
                    bool row_ok = true;
                    for (int k = 0; k < w_len; ++k) {
                        if (grid[static_cast<std::size_t>((j + h_len) * su + i + k)].token != base.token) {
                            row_ok = false;
                            break;
                        }
                    }
                    if (!row_ok) break;
                    ++h_len;
                }
                for (int dj = 0; dj < h_len; ++dj) {
                    for (int di = 0; di < w_len; ++di) {
                        grid[static_cast<std::size_t>((j + dj) * su + i + di)].token = 0u;
                    }
                }
                const int u0 = umin + i, u1 = u0 + w_len;
                const int v0 = vmin + j, v1 = v0 + h_len;
                MeshQuad q{};
                q.material = base.material;
                q.axis = sk.axis;
                q.direction = sk.dir;
                q.ambient = base.ambient;
                if (sk.dir > 0) q.corners = {mk(u0, v0), mk(u1, v0), mk(u1, v1), mk(u0, v1)};
                else q.corners = {mk(u0, v0), mk(u0, v1), mk(u1, v1), mk(u1, v0)};
                out.quads.push_back(q);
                i += w_len;
            }
        }
    }
    return out;
}

} // namespace voxgie
