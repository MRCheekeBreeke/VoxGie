#include "voxgie/survival.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <queue>
#include <set>
#include <sstream>
#include <tuple>

namespace voxgie {

std::uint64_t survival_voxel_mass_grams(Voxel material) noexcept {
    if (material == air) return 0;
    if (is_water(material) || material == water) return 1000;
    const Voxel m = material_of(material);
    const std::uint64_t base = default_voxel_mass_grams(m);
    if (base > 0) return base;
    if (m <= runtime_max_material()) return 1500;
    return 0;
}

std::uint64_t survival_subcell_mass_grams(Voxel material, int subdiv) noexcept {
    const std::uint64_t vm = survival_voxel_mass_grams(material);
    if (vm == 0) return 0;
    const int s = std::clamp(subdiv, 1, 8);
    const std::uint64_t div = static_cast<std::uint64_t>(s) * static_cast<std::uint64_t>(s) * static_cast<std::uint64_t>(s);
    return std::max<std::uint64_t>(1u, (vm + div / 2u) / div);
}

Voxel survival_debarked_wood(Voxel material) noexcept {
    switch (material_of(material)) {
        case oak_bark:     return oak_wood;
        case spruce_bark:  return spruce_wood;
        case pine_bark:    return pine_wood;
        case birch_bark:   return birch_wood;
        case maple_bark:   return maple_wood;
        case willow_bark:  return willow_wood;
        case acacia_bark:  return acacia_wood;
        case redwood_bark: return redwood_wood;
        case cherry_bark:  return cherry_wood;
        case jungle_bark:  return jungle_wood;
        case dead_bark:    return dead_wood;
        default:           return air;
    }
}

bool survival_is_binder_material(Voxel material) noexcept {
    const Voxel m = material_of(material);
    if (is_bark_material(m)) return true;
    return m == dry_grass || m == moss || m == peat || m == clay ||
           m == bush_leaves || m == willow_leaves;
}

MaterialCategory survival_material_category(Voxel material) noexcept {
    const Voxel m = material_of(material);
    if (m == air || m == water || is_water(material)) return MaterialCategory::empty;
    if (is_foliage(m) || m == moss || m == dry_grass) return MaterialCategory::foliage;
    if (is_bark_material(m) || m == peat) return MaterialCategory::bark_fiber;
    if (m == grass || m == dirt || m == sand || m == red_sand || m == gravel ||
        m == clay || m == silt || m == loam || m == podzol || m == snow) {
        return MaterialCategory::loose_soil;
    }
    if (m == dead_wood || m == ice || m == sandstone || m == terracotta || m == tuff ||
        m == red_lamp || m == green_lamp || m == blue_lamp) {
        return MaterialCategory::soft_solid;
    }
    if (is_wood_material(m)) return MaterialCategory::timber;
    if (m == stone || m == limestone || m == slate || m == granite || m == basalt || m == obsidian) {
        return MaterialCategory::hard_rock;
    }
    if (m <= runtime_max_material()) return MaterialCategory::soft_solid;
    return MaterialCategory::empty;
}

VoxelHarvestProps survival_harvest_props(Voxel material) noexcept {
    const Voxel m = material_of(material);
    VoxelHarvestProps p{};
    p.category = survival_material_category(m);
    p.mass_grams = survival_voxel_mass_grams(m);
    switch (p.category) {
        case MaterialCategory::empty:
            return p;
        case MaterialCategory::foliage:
            p.work_required = (m == dry_grass || m == moss) ? 12.0 : 16.0;
            p.hardness = 0.8;
            return p;
        case MaterialCategory::bark_fiber:
            p.work_required = (m == peat) ? 24.0 : 28.0;
            p.hardness = 2.1;
            return p;
        case MaterialCategory::loose_soil:
            if (m == snow) { p.work_required = 12.0; p.hardness = 0.7; }
            else if (m == sand || m == red_sand || m == podzol) { p.work_required = 22.0; p.hardness = 1.3; }
            else if (m == gravel || m == clay) { p.work_required = 36.0; p.hardness = 2.2; }
            else { p.work_required = 28.0; p.hardness = 1.7; }
            return p;
        case MaterialCategory::soft_solid:
            if (m == dead_wood) {
                p.work_required = 40.0;
                p.min_cleave = 0.0;
                p.hardness = 2.6;
            } else if (m == ice) {
                p.work_required = 42.0;
                p.min_pierce = 6.0;
                p.hardness = 3.2;
            } else if (m == tuff || m == sandstone || m == terracotta) {
                p.work_required = 68.0;
                p.min_pierce = 10.0;
                p.hardness = 4.5;
                p.hand_bruise_hp = 0.5;
            } else {
                p.work_required = 45.0;
                p.hardness = 3.0;
            }
            return p;
        case MaterialCategory::timber:
            if (m == oak_wood || m == acacia_wood || m == maple_wood) {
                p.work_required = 120.0;
                p.hardness = 3.8;
            } else {
                p.work_required = 96.0;
                p.hardness = 3.3;
            }
            p.min_cleave = 14.0;
            return p;
        case MaterialCategory::hard_rock:
            if (m == limestone) {
                p.work_required = 110.0; p.min_pierce = 15.0; p.hardness = 5.6; p.hand_bruise_hp = 1.0;
            } else if (m == slate) {
                p.work_required = 132.0; p.min_pierce = 19.0; p.hardness = 6.9; p.hand_bruise_hp = 1.5;
            } else if (m == stone) {
                p.work_required = 140.0; p.min_pierce = 20.0; p.hardness = 6.6; p.hand_bruise_hp = 1.5;
            } else if (m == granite) {
                p.work_required = 175.0; p.min_pierce = 26.0; p.hardness = 7.7; p.hand_bruise_hp = 2.0;
            } else if (m == basalt) {
                p.work_required = 185.0; p.min_pierce = 27.0; p.hardness = 7.9; p.hand_bruise_hp = 2.0;
            } else { // obsidian
                p.work_required = 215.0; p.min_pierce = 32.0; p.hardness = 8.6; p.hand_bruise_hp = 2.5;
            }
            return p;
    }
    return p;
}

std::string format_mass_grams(std::uint64_t grams, bool cyrillic) {
    char buf[48];
    if (grams < 1000u) {
        std::snprintf(buf, sizeof(buf), "%llu %s",
                      static_cast<unsigned long long>(grams),
                      cyrillic ? "\xd0\xb3" : "g");
    } else if (grams < 100000u) {
        std::snprintf(buf, sizeof(buf), "%.2f %s",
                      double(grams) / 1000.0,
                      cyrillic ? "\xd0\xba\xd0\xb3" : "kg");
    } else {
        std::snprintf(buf, sizeof(buf), "%.1f %s",
                      double(grams) / 1000.0,
                      cyrillic ? "\xd0\xba\xd0\xb3" : "kg");
    }
    return std::string(buf);
}

Voxel VoxelObject::get(int x, int y, int z) const noexcept {
    for (const auto& c : cells) {
        if (c.x == x && c.y == y && c.z == z) return c.material;
    }
    return air;
}

bool VoxelObject::set(int x, int y, int z, Voxel mat) {
    if (x < 0 || y < 0 || z < 0 || x >= sx || y >= sy || z >= sz) return false;
    for (auto it = cells.begin(); it != cells.end(); ++it) {
        if (it->x == x && it->y == y && it->z == z) {
            if (mat == air) cells.erase(it);
            else it->material = mat;
            return true;
        }
    }
    if (mat == air) return true;
    cells.push_back({x, y, z, mat});
    normalize();
    return true;
}

void VoxelObject::normalize() {
    cells.erase(std::remove_if(cells.begin(), cells.end(), [](const SubVoxelCell& c) {
        return c.material == air;
    }), cells.end());
    std::sort(cells.begin(), cells.end(), [](const SubVoxelCell& a, const SubVoxelCell& b) {
        if (a.y != b.y) return a.y < b.y;
        if (a.z != b.z) return a.z < b.z;
        return a.x < b.x;
    });
}

ToolPhysicsProfile bare_hand_profile() noexcept {
    ToolPhysicsProfile p{};
    p.valid = true;
    p.connected = true;
    p.joint_bonded = true;
    p.swing_rate_hz = 2.8;
    p.stamina_cost = 0.8;
    p.reach_meters = 2.85;
    p.damage_foliage = 18.0;
    p.damage_bark = 11.0;
    p.damage_soil = 11.5;
    p.damage_soft_solid = 9.0;
    p.damage_timber = 0.0;
    p.damage_rock = 0.0;
    p.knap_power = 0.0;
    p.max_durability = 100.0;
    return p;
}

ToolPhysicsProfile raw_material_chunk_profile(Voxel mat, std::uint64_t available_grams) noexcept {
    ToolPhysicsProfile p = bare_hand_profile();
    if (mat == air || available_grams < 200u) return p;
    const auto hp = survival_harvest_props(mat);
    const std::uint64_t held_g = std::min<std::uint64_t>(available_grams, std::max<std::uint64_t>(450u, hp.mass_grams / 3u));
    p.total_grams = held_g;
    p.head_hardness = hp.hardness;
    p.swing_rate_hz = std::clamp(2.5 - double(held_g) * 0.00045, 1.3, 2.5);
    p.stamina_cost = 1.1 + double(held_g) * 0.0012;
    if (hp.hardness >= 4.5) {
        // Holding a raw stone cobble in hand works as an improvised hammerstone for knapping!
        p.knap_power = hp.hardness * 8.5 * std::clamp(double(held_g) / 500.0, 0.5, 1.6);
        p.pierce_power = hp.hardness * 1.9;
        p.damage_soft_solid = 18.0;
        p.damage_bark = 15.0;
        p.damage_soil = 14.0;
    } else if (hp.category == MaterialCategory::timber || hp.category == MaterialCategory::soft_solid) {
        p.damage_soil = 14.0;
        p.damage_foliage = 20.0;
    }
    return p;
}

namespace {

int compute_enclosed_cavity_liters(const VoxelObject& obj) {
    if (obj.cells.empty()) return 0;
    const int nx = std::clamp(obj.sx, 1, 16) + 2;
    const int ny = std::clamp(obj.sy, 1, 24) + 2;
    const int nz = std::clamp(obj.sz, 1, 16) + 2;
    auto idx3 = [&](int x, int y, int z) { return (y * nz + z) * nx + x; };
    std::vector<std::uint8_t> solid(static_cast<std::size_t>(nx * ny * nz), 0u);
    for (const auto& c : obj.cells) {
        if (c.x >= 0 && c.x < nx - 2 && c.y >= 0 && c.y < ny - 2 && c.z >= 0 && c.z < nz - 2) {
            solid[static_cast<std::size_t>(idx3(c.x + 1, c.y + 1, c.z + 1))] = 1u;
        }
    }
    // Flood-fill outside air from lateral & bottom boundaries; allow open-top bins to count interior cells
    // that are supported below and walled on all 4 horizontal sides!
    std::vector<std::uint8_t> outside_full(static_cast<std::size_t>(nx * ny * nz), 0u);
    std::queue<std::tuple<int, int, int>> q;
    auto push_out = [&](int x, int y, int z) {
        const std::size_t id = static_cast<std::size_t>(idx3(x, y, z));
        if (solid[id] || outside_full[id]) return;
        outside_full[id] = 1u;
        q.emplace(x, y, z);
    };
    for (int y = 0; y < ny; ++y) {
        for (int z = 0; z < nz; ++z) {
            for (int x = 0; x < nx; ++x) {
                if (x == 0 || x == nx - 1 || y == 0 || y == ny - 1 || z == 0 || z == nz - 1) {
                    push_out(x, y, z);
                }
            }
        }
    }
    constexpr int dx6[6] = {1, -1, 0, 0, 0, 0};
    constexpr int dy6[6] = {0, 0, 1, -1, 0, 0};
    constexpr int dz6[6] = {0, 0, 0, 0, 1, -1};
    while (!q.empty()) {
        const auto [x, y, z] = q.front();
        q.pop();
        for (int d = 0; d < 6; ++d) {
            const int xx = x + dx6[d], yy = y + dy6[d], zz = z + dz6[d];
            if (xx >= 0 && xx < nx && yy >= 0 && yy < ny && zz >= 0 && zz < nz) push_out(xx, yy, zz);
        }
    }
    int sealed_cells = 0;
    for (int y = 1; y < ny - 1; ++y) {
        for (int z = 1; z < nz - 1; ++z) {
            for (int x = 1; x < nx - 1; ++x) {
                const std::size_t id = static_cast<std::size_t>(idx3(x, y, z));
                if (!solid[id] && !outside_full[id]) ++sealed_cells;
            }
        }
    }
    // Also detect open-top bowl/crate cavities (escape only upward, blocked laterally and underneath)
    int open_top_cells = 0;
    if (sealed_cells == 0) {
        std::vector<std::uint8_t> side_bottom_leak(static_cast<std::size_t>(nx * ny * nz), 0u);
        std::queue<std::tuple<int, int, int>> sq;
        auto push_sb = [&](int x, int y, int z) {
            const std::size_t id = static_cast<std::size_t>(idx3(x, y, z));
            if (solid[id] || side_bottom_leak[id]) return;
            side_bottom_leak[id] = 1u;
            sq.emplace(x, y, z);
        };
        for (int y = 0; y < ny - 1; ++y) {
            for (int z = 0; z < nz; ++z) {
                for (int x = 0; x < nx; ++x) {
                    if (x == 0 || x == nx - 1 || y == 0 || z == 0 || z == nz - 1) push_sb(x, y, z);
                }
            }
        }
        // Propagate only horizontally and downward (so air trapped inside a cup/bin stays unvisited!)
        while (!sq.empty()) {
            const auto [x, y, z] = sq.front();
            sq.pop();
            for (int d = 0; d < 6; ++d) {
                if (dy6[d] > 0) continue; // don't spill UP over a rim and back down!
                const int xx = x + dx6[d], yy = y + dy6[d], zz = z + dz6[d];
                if (xx >= 0 && xx < nx && yy >= 0 && yy < ny - 1 && zz >= 0 && zz < nz) push_sb(xx, yy, zz);
            }
        }
        // Verify floor support below and walls on each horizontal ray
        for (int y = 1; y < ny - 1; ++y) {
            for (int z = 1; z < nz - 1; ++z) {
                for (int x = 1; x < nx - 1; ++x) {
                    const std::size_t id = static_cast<std::size_t>(idx3(x, y, z));
                    if (solid[id] || side_bottom_leak[id]) continue;
                    // Must have solid somewhere below in column
                    bool has_floor = false;
                    for (int yy = 1; yy < y; ++yy) {
                        if (solid[static_cast<std::size_t>(idx3(x, yy, z))]) { has_floor = true; break; }
                    }
                    if (has_floor) ++open_top_cells;
                }
            }
        }
    }
    const int raw_cells = sealed_cells + open_top_cells;
    if (obj.subdiv <= 1) return raw_cells;
    const int div3 = obj.subdiv * obj.subdiv * obj.subdiv;
    return (raw_cells + div3 - 1) / div3;
}

} // namespace

ToolPhysicsProfile analyze_voxel_object(const VoxelObject& obj) {
    ToolPhysicsProfile prof{};
    if (obj.cells.empty()) return prof;

    const int subdiv = std::clamp(obj.subdiv, 1, 8);
    const double cell_cm = 10.0 / double(subdiv);

    // Dense lookup grid for fast geometric analysis
    const int gx = std::max(1, obj.sx);
    const int gy = std::max(1, obj.sy);
    const int gz = std::max(1, obj.sz);
    auto gidx = [&](int x, int y, int z) -> std::size_t {
        return static_cast<std::size_t>((y * gz + z) * gx + x);
    };
    std::vector<Voxel> grid(static_cast<std::size_t>(gx * gy * gz), air);

    int min_x = gx, max_x = -1, min_y = gy, max_y = -1, min_z = gz, max_z = -1;
    std::uint64_t total_grams = 0;
    double weighted_y_cm = 0.0;
    int count_timber = 0, count_rock = 0, count_binder = 0;

    std::vector<SubVoxelCell> valid_cells;
    valid_cells.reserve(obj.cells.size());
    for (const auto& c : obj.cells) {
        if (c.material == air || c.x < 0 || c.x >= gx || c.y < 0 || c.y >= gy || c.z < 0 || c.z >= gz) continue;
        if (grid[gidx(c.x, c.y, c.z)] != air) continue;
        grid[gidx(c.x, c.y, c.z)] = c.material;
        valid_cells.push_back(c);

        min_x = std::min(min_x, c.x); max_x = std::max(max_x, c.x);
        min_y = std::min(min_y, c.y); max_y = std::max(max_y, c.y);
        min_z = std::min(min_z, c.z); max_z = std::max(max_z, c.z);

        const std::uint64_t cg = survival_subcell_mass_grams(c.material, subdiv);
        total_grams += cg;
        weighted_y_cm += double(cg) * ((double(c.y - min_y) + 0.5) * cell_cm);

        const MaterialCategory cat = survival_material_category(c.material);
        if (cat == MaterialCategory::timber || c.material == dead_wood) ++count_timber;
        if (cat == MaterialCategory::hard_rock || (cat == MaterialCategory::soft_solid && c.material != dead_wood)) ++count_rock;
        if (survival_is_binder_material(c.material)) ++count_binder;
    }

    if (valid_cells.empty() || total_grams == 0) return prof;
    prof.valid = true;
    prof.total_grams = total_grams;

    // 1. 6-connectivity check
    {
        std::vector<std::uint8_t> vis(grid.size(), 0u);
        std::queue<SubVoxelCell> bfs;
        bfs.push(valid_cells[0]);
        vis[gidx(valid_cells[0].x, valid_cells[0].y, valid_cells[0].z)] = 1u;
        std::size_t seen = 0;
        constexpr int dx[6] = {1, -1, 0, 0, 0, 0};
        constexpr int dy[6] = {0, 0, 1, -1, 0, 0};
        constexpr int dz[6] = {0, 0, 0, 0, 1, -1};
        while (!bfs.empty()) {
            const auto cur = bfs.front();
            bfs.pop();
            ++seen;
            for (int d = 0; d < 6; ++d) {
                const int nx = cur.x + dx[d], ny = cur.y + dy[d], nz = cur.z + dz[d];
                if (nx < 0 || nx >= gx || ny < 0 || ny >= gy || nz < 0 || nz >= gz) continue;
                const std::size_t ni = gidx(nx, ny, nz);
                if (grid[ni] != air && !vis[ni]) {
                    vis[ni] = 1u;
                    bfs.push({nx, ny, nz, grid[ni]});
                }
            }
        }
        prof.connected = (seen == valid_cells.size());
    }

    // 2. Heterogeneous stone-to-wood joint lashing check
    prof.has_stone_wood_joint = (count_timber > 0 && count_rock > 0);
    if (prof.has_stone_wood_joint) {
        int active_binders = 0;
        for (const auto& c : valid_cells) {
            if (!survival_is_binder_material(c.material)) continue;
            bool near_wood = false, near_rock = false;
            for (int dy = -2; dy <= 2; ++dy) {
                for (int dz = -2; dz <= 2; ++dz) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        const int nx = c.x + dx, ny = c.y + dy, nz = c.z + dz;
                        if (nx < 0 || nx >= gx || ny < 0 || ny >= gy || nz < 0 || nz >= gz) continue;
                        const Voxel nm = grid[gidx(nx, ny, nz)];
                        if (nm == air) continue;
                        const auto ncat = survival_material_category(nm);
                        if (ncat == MaterialCategory::timber || nm == dead_wood) near_wood = true;
                        if (ncat == MaterialCategory::hard_rock || (ncat == MaterialCategory::soft_solid && nm != dead_wood)) near_rock = true;
                    }
                }
            }
            if (near_wood && near_rock) ++active_binders;
        }
        if (active_binders == 0) {
            prof.joint_bonded = false;
            prof.joint_bond_strength = 0.14; // loose stone head wobbles/slips off without lashing!
        } else {
            prof.joint_bonded = true;
            prof.joint_bond_strength = std::clamp(0.45 + 0.14 * double(active_binders), 0.45, 1.0);
        }
    } else {
        prof.joint_bonded = true;
        prof.joint_bond_strength = 1.0;
    }

    // 3. Detect primary shaft/handle axis (check Y first, then longest of X/Y/Z)
    const int span[3] = {max_x - min_x + 1, max_y - min_y + 1, max_z - min_z + 1};
    int axis = 1; // default Y vertical shaft
    if (span[0] > span[1] + 2 && span[0] >= span[2]) axis = 0;
    else if (span[2] > span[1] + 2 && span[2] >= span[0]) axis = 2;

    auto coord_along = [&](const SubVoxelCell& c, int ax) -> int {
        return ax == 0 ? c.x : (ax == 1 ? c.y : c.z);
    };
    const int a_min = (axis == 0) ? min_x : ((axis == 1) ? min_y : min_z);
    const int a_max = (axis == 0) ? max_x : ((axis == 1) ? max_y : max_z);
    const int a_len = a_max - a_min + 1;

    // Cross-section counts along primary axis
    std::vector<int> slice_counts(static_cast<std::size_t>(a_len), 0);
    std::vector<double> slice_mass(static_cast<std::size_t>(a_len), 0.0);
    for (const auto& c : valid_cells) {
        const int s = coord_along(c, axis) - a_min;
        ++slice_counts[static_cast<std::size_t>(s)];
        slice_mass[static_cast<std::size_t>(s)] += double(survival_subcell_mass_grams(c.material, subdiv));
    }

    bool grip_at_low_end = true;
    const int min_handle_slices = (subdiv >= 4) ? 6 : 3;
    const double max_grip_cross_cm2 = 58.0; // comfortable hand wrap (~7.6 x 7.6 cm)
    if (a_len >= min_handle_slices) {
        const int third = std::max(2, a_len / 3);
        double low_area_cm2 = 0.0, high_area_cm2 = 0.0;
        double low_mass = 0.0, high_mass = 0.0;
        for (int i = 0; i < third; ++i) {
            low_area_cm2 += double(slice_counts[static_cast<std::size_t>(i)]) * cell_cm * cell_cm;
            low_mass += slice_mass[static_cast<std::size_t>(i)];
            const int hi = a_len - 1 - i;
            high_area_cm2 += double(slice_counts[static_cast<std::size_t>(hi)]) * cell_cm * cell_cm;
            high_mass += slice_mass[static_cast<std::size_t>(hi)];
        }
        low_area_cm2 /= double(third);
        high_area_cm2 /= double(third);
        if (low_area_cm2 <= max_grip_cross_cm2 && high_mass >= low_mass * 0.65) {
            prof.has_handle = true;
            grip_at_low_end = true;
        } else if (high_area_cm2 <= max_grip_cross_cm2 && low_mass > high_mass * 1.15) {
            prof.has_handle = true;
            grip_at_low_end = false;
        }
    }

    // Compute grip point, center of mass, and rotational moment of inertia I = sum(m * r^2)
    const double grip_slice = grip_at_low_end ? std::min(1.5, double(a_len - 1) * 0.15)
                                              : std::max(0.0, double(a_len - 1) * 0.85);
    double com_dist_cm = 0.0;
    double moment_inertia_kg_m2 = 0.0;
    for (const auto& c : valid_cells) {
        const double s = double(coord_along(c, axis) - a_min);
        const double dist_cm = std::abs(s - grip_slice) * cell_cm;
        const double mg = double(survival_subcell_mass_grams(c.material, subdiv));
        com_dist_cm += mg * dist_cm;
        const double dist_m = dist_cm * 0.01;
        moment_inertia_kg_m2 += (mg * 0.001) * (dist_m * dist_m);
    }
    com_dist_cm /= double(total_grams);
    prof.com_height_cm = com_dist_cm;
    prof.lever_length_cm = prof.has_handle ? (double(a_len) * cell_cm * 0.78) : (double(a_len) * cell_cm * 0.25);

    const double mass_kg = double(total_grams) * 0.001;
    // Swing dynamics: balanced 0.8..1.6 kg hafted tools swing briskly with high tip velocity;
    // excessively heavy boulders swing slowly and drain huge stamina.
    const double inertia_penalty = moment_inertia_kg_m2 * 4.2 + mass_kg * 0.24;
    prof.swing_rate_hz = std::clamp(2.95 / (1.0 + inertia_penalty), 0.55, 3.0);
    prof.stamina_cost = std::clamp(0.95 + mass_kg * 1.65 + moment_inertia_kg_m2 * 8.0, 0.9, 18.0);
    prof.reach_meters = std::clamp(2.85 + (prof.has_handle ? prof.lever_length_cm * 0.016 : 0.08), 2.85, 3.85);

    // Effective kinetic impact energy multiplier from lever arm + head mass (penalized if unbonded or disconnected)
    const double integrity_mult = (prof.connected ? 1.0 : 0.25) * prof.joint_bond_strength;
    const double lever_gain = prof.has_handle
        ? std::clamp(1.10 + prof.lever_length_cm * 0.042, 1.15, 2.65)
        : 1.0;
    // Optimal striking head mass is ~0.5..2.2 kg; beyond 3.5 kg human arm speed drops
    const double swing_vel_eff = std::clamp(1.30 / (0.72 + mass_kg * 0.36), 0.35, 1.35);
    const double kinetic_factor = mass_kg * swing_vel_eff * swing_vel_eff * lever_gain * integrity_mult;

    // 4. Geometric working-head profile evaluation (Head zone = distal 55% of object if hafted, or full object if hand-held)
    auto in_head_zone = [&](const SubVoxelCell& c) -> bool {
        if (!prof.has_handle) return true;
        const int s = coord_along(c, axis) - a_min;
        if (grip_at_low_end) return s >= (a_len * 4) / 10;
        return s <= (a_len * 6) / 10;
    };

    int head_cells = 0;
    double head_hardness_sum = 0.0;
    std::uint64_t head_grams = 0;
    for (const auto& c : valid_cells) {
        if (!in_head_zone(c)) continue;
        const auto hp = survival_harvest_props(c.material);
        const std::uint64_t cg = survival_subcell_mass_grams(c.material, subdiv);
        ++head_cells;
        head_grams += cg;
        head_hardness_sum += hp.hardness * double(cg);
    }
    if (head_grams > 0) prof.head_hardness = head_hardness_sum / double(head_grams);
    else prof.head_hardness = 1.5;

    // Evaluate all 4 lateral faces perpendicular to the handle axis for CLEAVE (linear sharp wedge)
    // and PIERCE (focused spike/pick point).
    const int lat_a = (axis == 0) ? 1 : 0;
    const int lat_b = (axis == 2) ? 1 : 2;
    auto get_coord = [&](const SubVoxelCell& c, int ax) -> int {
        return ax == 0 ? c.x : (ax == 1 ? c.y : c.z);
    };
    auto read_grid_axes = [&](int ca, int cl_dir, int cl_edge) -> Voxel {
        int p[3]{};
        p[axis] = ca;
        p[lat_a] = cl_dir;
        p[lat_b] = cl_edge;
        if (p[0] < 0 || p[0] >= gx || p[1] < 0 || p[1] >= gy || p[2] < 0 || p[2] >= gz) return air;
        return grid[gidx(p[0], p[1], p[2])];
    };

    double best_cleave = 0.0;
    double best_pierce = 0.0;
    double best_scoop = 0.0;
    double best_blunt = 0.0;

    auto eval_strike_direction = [&](int dir_axis, int sign) {
        // Orthogonal axes to strike direction `dir_axis`: `u_axis` (along shaft if lateral) and `v_axis` (thickness!)
        const int u_axis = (dir_axis == axis) ? lat_a : axis;
        const int v_axis = 3 - dir_axis - u_axis;
        const int d_lim = (dir_axis == 0) ? gx : ((dir_axis == 1) ? gy : gz);
        const int u_lim = (u_axis == 0) ? gx : ((u_axis == 1) ? gy : gz);
        const int v_lim = (v_axis == 0) ? gx : ((v_axis == 1) ? gy : gz);

        auto cell_at_duv = [&](int d, int u, int v) -> Voxel {
            int p[3]{};
            p[dir_axis] = d;
            p[u_axis] = u;
            p[v_axis] = v;
            if (p[0] < 0 || p[0] >= gx || p[1] < 0 || p[1] >= gy || p[2] < 0 || p[2] >= gz) return air;
            return grid[gidx(p[0], p[1], p[2])];
        };

        // Find extreme leading coordinate `d_front` in the head zone along (dir_axis * sign)
        int d_front = (sign > 0) ? -1 : d_lim;
        for (const auto& c : valid_cells) {
            if (!in_head_zone(c)) continue;
            const int d = get_coord(c, dir_axis);
            if (sign > 0) d_front = std::max(d_front, d);
            else d_front = std::min(d_front, d);
        }
        if (d_front < 0 || d_front >= d_lim) return;

        // Inspect columns at `d_front` (leading edge) and `d_back1 = d_front - sign`, `d_back2 = d_front - 2*sign`
        int front_cells = 0;
        int active_rows = 0;
        int cur_sharp_run = 0;
        int max_sharp_run = 0;
        int sharp_edge_rows = 0;      // rows where thickness along v_axis at d_front is 1 (razor) or tapers from thicker back
        int wedge_backed_rows = 0;    // rows backed by solid mass behind the edge
        double edge_hardness_sum = 0.0;

        for (int u = 0; u < u_lim; ++u) {
            // Check if this u-row is in the head zone when u_axis == axis
            if (u_axis == axis && prof.has_handle) {
                const int s = u - a_min;
                if (grip_at_low_end && s < (a_len * 4) / 10) { cur_sharp_run = 0; continue; }
                if (!grip_at_low_end && s > (a_len * 6) / 10) { cur_sharp_run = 0; continue; }
            }
            int thick_front = 0;
            double row_hard = 0.0;
            for (int v = 0; v < v_lim; ++v) {
                const Voxel m = cell_at_duv(d_front, u, v);
                if (m != air && !survival_is_binder_material(m)) {
                    ++thick_front;
                    row_hard = std::max(row_hard, survival_harvest_props(m).hardness);
                }
            }
            if (thick_front == 0) {
                cur_sharp_run = 0;
                continue;
            }
            ++active_rows;
            front_cells += thick_front;
            edge_hardness_sum += row_hard * double(thick_front);

            int thick_back1 = 0, thick_back2 = 0;
            for (int v = 0; v < v_lim; ++v) {
                if (cell_at_duv(d_front - sign, u, v) != air) ++thick_back1;
                if (cell_at_duv(d_front - 2 * sign, u, v) != air) ++thick_back2;
            }
            const int max_back = std::max(thick_back1, thick_back2);
            if (thick_front == 1 || (thick_front == 2 && max_back >= 3)) {
                ++sharp_edge_rows;
                ++cur_sharp_run;
                max_sharp_run = std::max(max_sharp_run, cur_sharp_run);
                if (max_back >= 1) ++wedge_backed_rows;
            } else {
                cur_sharp_run = 0;
            }
        }

        if (front_cells <= 0 || active_rows <= 0) return;
        const double avg_front_thickness = double(front_cells) / double(active_rows);
        const double edge_hard = edge_hardness_sum / double(front_cells);
        const double hard_edge_factor = std::clamp((edge_hard - 2.0) / 4.8, 0.15, 1.45);

        // A) CLEAVE (Axe / Hatchet / Cleaver): contiguous thin leading edge (run >= 3, avg thickness <= 1.65) backed by wedge mass
        if (max_sharp_run >= 3 && avg_front_thickness <= 1.65) {
            const double edge_len_cm = double(max_sharp_run) * cell_cm;
            const double sharpness_mult = std::clamp(1.85 - avg_front_thickness * 0.55, 0.70, 1.30);
            const double wedge_bonus = 1.0 + 0.25 * (double(wedge_backed_rows) / double(std::max(1, sharp_edge_rows)));
            const double lateral_bonus = (dir_axis != axis && prof.has_handle) ? 1.25 : 0.90;
            const double cleave = (4.5 + edge_len_cm * 0.95) * sharpness_mult * hard_edge_factor * wedge_bonus * lateral_bonus *
                                  std::clamp(kinetic_factor * 0.65, 0.30, 2.2);
            best_cleave = std::max(best_cleave, cleave);
        }

        // B) PIERCE (Pickaxe / Chisel / Spike): tiny contact area (1..3 cells) backed by hard mass
        if (front_cells <= 3 && edge_hard >= 3.2) {
            const double focus = (front_cells == 1) ? 1.45 : ((front_cells == 2) ? 1.12 : 0.85);
            const double lateral_pick_bonus = (dir_axis != axis && prof.has_handle) ? 1.20 : 0.95;
            const double pierce = 9.5 * focus * hard_edge_factor * lateral_pick_bonus *
                                  std::clamp(kinetic_factor * 0.72, 0.35, 2.4);
            best_pierce = std::max(best_pierce, pierce);
        }

        // C) BLUNT / KNAPPING HAMMER: solid broad rock face (>= 4 cells of hard stone)
        if (front_cells >= 4 && edge_hard >= 4.5) {
            const double blunt = edge_hard * 9.5 * std::clamp(double(head_grams) / 450.0, 0.45, 2.2) * integrity_mult;
            best_blunt = std::max(best_blunt, blunt);
        }
    };

    for (int ax = 0; ax < 3; ++ax) {
        eval_strike_direction(ax, +1);
        eval_strike_direction(ax, -1);
    }
    (void)read_grid_axes;

    // D) SCOOP (Shovel / Spade / Broad Paddle): thin flat broad blade in the head zone
    {
        const int hx = max_x - min_x + 1;
        const int hy = max_y - min_y + 1;
        const int hz = max_z - min_z + 1;
        int dims[3] = {hx, hy, hz};
        std::sort(dims, dims + 3);
        const double min_thick_cm = double(dims[0]) * cell_cm;
        const double mid_width_cm = double(dims[1]) * cell_cm;
        if (min_thick_cm <= 5.2 && mid_width_cm >= 10.0) {
            best_scoop = (mid_width_cm * 2.6) * std::clamp(prof.head_hardness / 3.0, 0.6, 1.6) *
                         (prof.has_handle ? 1.55 : 1.0) * integrity_mult;
            if (mid_width_cm >= 17.5 && prof.has_handle) prof.dig_radius_voxels = 2;
            else if (mid_width_cm >= 10.0) prof.dig_radius_voxels = 1;
        }
    }

    prof.cleave_power = best_cleave;
    prof.pierce_power = best_pierce;
    prof.scoop_power = best_scoop;
    prof.knap_power = std::max(best_blunt, best_pierce * 0.55);

    // Derive category harvest work per swing from emergent physical scores
    prof.damage_foliage = std::max(18.0, 16.0 + prof.cleave_power * 0.85 + prof.scoop_power * 0.35);
    prof.damage_bark = std::max(11.0, 10.0 + prof.cleave_power * 0.95 + prof.pierce_power * 0.35);
    prof.damage_soil = std::max(11.5, 11.0 + prof.scoop_power * 0.95 + prof.pierce_power * 0.35 + prof.cleave_power * 0.25);
    prof.damage_soft_solid = std::max(9.0, 8.0 + prof.cleave_power * 0.65 + prof.pierce_power * 0.75 + prof.knap_power * 0.30);
    prof.damage_timber = (prof.cleave_power >= 12.0) ? (prof.cleave_power * 1.05) : (prof.cleave_power * 0.15);
    prof.damage_rock = (prof.pierce_power >= 14.0) ? (prof.pierce_power * 0.95) : (prof.knap_power * 0.18);

    // Durability scales with head hardness, head mass, and lashing quality
    prof.max_durability = std::clamp(25.0 + prof.head_hardness * 18.0 + double(head_grams) * 0.045, 25.0, 420.0) *
                          prof.joint_bond_strength;

    // Shell / plate armor reduction if worn in an armor slot (concave or broad protective pad)
    prof.cavity_liters = compute_enclosed_cavity_liters(obj);
    if (total_grams >= 250 && total_grams <= 12000) {
        const double area_factor = std::clamp(double(valid_cells.size()) / 28.0, 0.1, 1.0);
        const double mat_tough = std::clamp(prof.head_hardness / 7.5, 0.25, 1.0);
        prof.armor_reduction = std::clamp(0.04 + 0.18 * area_factor * mat_tough, 0.0, 0.22);
    }

    return prof;
}

VoxelObject make_natural_branch_object(Voxel wood_mat, Voxel bark_mat, int length_cells) {
    VoxelObject b{};
    b.subdiv = 4;
    b.sx = 8;
    b.sy = 16;
    b.sz = 8;
    const int len = std::clamp(length_cells, 8, 15);
    for (int y = 0; y < len; ++y) {
        // Natural slightly organic 2x2 wooden shaft (~5x5 cm diameter) with bark collar near the base
        const Voxel m = (y < 2 && bark_mat != air) ? bark_mat : wood_mat;
        b.cells.push_back({3, y, 3, m});
        b.cells.push_back({4, y, 3, wood_mat});
        b.cells.push_back({3, y, 4, wood_mat});
        if (y < len - 2) {
            b.cells.push_back({4, y, 4, (y == 0 && bark_mat != air) ? bark_mat : wood_mat});
        }
    }
    b.normalize();
    const auto prof = analyze_voxel_object(b);
    b.max_durability = std::max(30.0, prof.max_durability);
    b.durability = b.max_durability;
    return b;
}

VoxelObject make_hammerstone_object(Voxel rock_mat) {
    VoxelObject h{};
    h.subdiv = 4;
    h.sx = 8;
    h.sy = 16;
    h.sz = 8;
    // Rounded river cobble ~7.5 x 10 x 7.5 cm (~1.1 kg): ideal palm-sized hammerstone for knapping!
    for (int y = 1; y <= 4; ++y) {
        for (int z = 2; z <= 4; ++z) {
            for (int x = 2; x <= 4; ++x) {
                const bool corner = ((y == 1 || y == 4) && (x == 2 || x == 4) && (z == 2 || z == 4));
                if (!corner) h.cells.push_back({x, y, z, rock_mat});
            }
        }
    }
    h.normalize();
    const auto prof = analyze_voxel_object(h);
    h.max_durability = std::max(80.0, prof.max_durability);
    h.durability = h.max_durability;
    return h;
}

VoxelObject make_raw_stone_nodule(Voxel rock_mat, int sx, int sy, int sz) {
    VoxelObject n{};
    n.subdiv = 4;
    n.sx = std::clamp(sx, 8, 12);
    n.sy = std::clamp(sy, 12, 20);
    n.sz = std::clamp(sz, 8, 12);
    // Flat blank slab positioned at upper head height (y = 9..13) so the player can chip one side into a sharp
    // blade and attach a wooden branch underneath in the same workspace!
    const int y0 = std::clamp(n.sy - 7, 4, n.sy - 5);
    const int cx = n.sx / 2;
    const int cz = n.sz / 2;
    for (int y = y0; y < y0 + 4; ++y) {
        for (int z = cz - 1; z <= cz; ++z) {
            for (int x = cx - 2; x <= cx + 2; ++x) {
                if (x >= 0 && x < n.sx && z >= 0 && z < n.sz) {
                    n.cells.push_back({x, y, z, rock_mat});
                }
            }
        }
    }
    n.normalize();
    const auto prof = analyze_voxel_object(n);
    n.max_durability = std::max(80.0, prof.max_durability);
    n.durability = n.max_durability;
    return n;
}

std::uint64_t WorldContainerData::stored_grams() const noexcept {
    std::uint64_t total = 0;
    for (const auto& [m, g] : material_grams) {
        (void)m;
        total += g;
    }
    for (const auto& it : items) {
        if (it.kind == SurvivalSlotKind::voxel_object) {
            total += analyze_voxel_object(it.object).total_grams;
        }
    }
    return total;
}

std::uint64_t SurvivalState::raw_grams(Voxel mat) const noexcept {
    const auto it = material_grams.find(material_of(mat));
    return (it == material_grams.end()) ? 0u : it->second;
}

std::uint64_t SurvivalState::add_raw_grams(Voxel mat, std::uint64_t grams) {
    const Voxel m = material_of(mat);
    if (m == air || grams == 0) return 0;
    const std::uint64_t cur_total = total_carried_grams();
    if (cur_total >= max_carry_grams) return 0;
    const std::uint64_t room = max_carry_grams - cur_total;
    const std::uint64_t added = std::min(grams, room);
    material_grams[m] += added;
    return added;
}

bool SurvivalState::consume_raw_grams(Voxel mat, std::uint64_t grams) noexcept {
    const Voxel m = material_of(mat);
    if (grams == 0) return true;
    auto it = material_grams.find(m);
    if (it == material_grams.end() || it->second < grams) return false;
    it->second -= grams;
    if (it->second == 0) material_grams.erase(it);
    return true;
}

std::uint64_t SurvivalState::total_carried_grams() const noexcept {
    std::uint64_t sum = 0;
    for (const auto& [m, g] : material_grams) {
        (void)m;
        sum += g;
    }
    auto add_slot = [&](const SurvivalItem& s) {
        if (s.kind == SurvivalSlotKind::voxel_object && !s.object.empty()) {
            for (const auto& c : s.object.cells) {
                sum += survival_subcell_mass_grams(c.material, s.object.subdiv);
            }
        }
    };
    for (const auto& s : hotbar) add_slot(s);
    for (const auto& s : backpack) add_slot(s);
    for (const auto& s : armor) add_slot(s);
    return sum;
}

double SurvivalState::encumbrance_speed_scale() const noexcept {
    const std::uint64_t g = total_carried_grams();
    if (g <= comfort_carry_grams) return 1.0;
    if (g >= max_carry_grams) return 0.42;
    const double t = double(g - comfort_carry_grams) / double(max_carry_grams - comfort_carry_grams);
    return 1.0 - 0.58 * t;
}

double SurvivalState::encumbrance_stamina_mult() const noexcept {
    const std::uint64_t g = total_carried_grams();
    if (g <= comfort_carry_grams) return 1.0;
    const double t = std::clamp(double(g - comfort_carry_grams) / double(max_carry_grams - comfort_carry_grams), 0.0, 1.2);
    return 1.0 + 1.5 * t;
}

double SurvivalState::total_armor_reduction() const noexcept {
    double r = 0.0;
    for (const auto& s : armor) {
        if (s.kind == SurvivalSlotKind::voxel_object && !s.object.empty()) {
            r += analyze_voxel_object(s.object).armor_reduction;
        }
    }
    return std::clamp(r, 0.0, 0.72);
}

bool SurvivalState::give_item(const SurvivalItem& item) {
    if (item.is_empty()) return false;
    if (item.kind == SurvivalSlotKind::voxel_object) {
        std::uint64_t item_g = 0;
        for (const auto& c : item.object.cells) {
            item_g += survival_subcell_mass_grams(c.material, item.object.subdiv);
        }
        if (total_carried_grams() + item_g > max_carry_grams) return false;
    }
    for (auto& s : hotbar) {
        if (s.is_empty()) { s = item; return true; }
    }
    for (auto& s : backpack) {
        if (s.is_empty()) { s = item; return true; }
    }
    return false;
}

int SurvivalState::bind_material_to_hotbar(Voxel mat, int preferred_slot) {
    const Voxel m = material_of(mat);
    if (m == air) return -1;
    for (int i = 0; i < 9; ++i) {
        if (hotbar[static_cast<std::size_t>(i)].kind == SurvivalSlotKind::material_feed &&
            hotbar[static_cast<std::size_t>(i)].material == m) {
            return i;
        }
    }
    const int p = std::clamp(preferred_slot, 0, 8);
    if (hotbar[static_cast<std::size_t>(p)].is_empty() ||
        hotbar[static_cast<std::size_t>(p)].kind == SurvivalSlotKind::material_feed) {
        hotbar[static_cast<std::size_t>(p)].kind = SurvivalSlotKind::material_feed;
        hotbar[static_cast<std::size_t>(p)].material = m;
        hotbar[static_cast<std::size_t>(p)].object.clear();
        return p;
    }
    for (int i = 0; i < 9; ++i) {
        if (hotbar[static_cast<std::size_t>(i)].is_empty()) {
            hotbar[static_cast<std::size_t>(i)].kind = SurvivalSlotKind::material_feed;
            hotbar[static_cast<std::size_t>(i)].material = m;
            return i;
        }
    }
    // Move displaced object in preferred_slot to backpack if space exists
    for (auto& b : backpack) {
        if (b.is_empty()) {
            b = hotbar[static_cast<std::size_t>(p)];
            hotbar[static_cast<std::size_t>(p)].kind = SurvivalSlotKind::material_feed;
            hotbar[static_cast<std::size_t>(p)].material = m;
            hotbar[static_cast<std::size_t>(p)].object.clear();
            return p;
        }
    }
    return -1;
}

void step_survival_vitals(SurvivalState& state,
                          double dt,
                          bool head_underwater,
                          bool sprinting,
                          bool moving_horizontally,
                          bool sneaking,
                          bool swimming,
                          bool jumped_this_frame,
                          double landing_impact_vy_vox_per_sec) {
    if (state.stats.dead || dt <= 0.0) return;
    const double cdt = std::min(dt, 0.25);
    state.stats.time_since_damage += cdt;

    // 1. Hunger stays fixed at 100% in Survival ALPHA ("голод (Пока не работает)")
    state.stats.hunger = state.stats.max_hunger;

    // 2. Oxygen & drowning
    if (head_underwater) {
        const double drain = (sprinting ? 8.5 : 5.8) * cdt;
        state.stats.oxygen = std::max(0.0, state.stats.oxygen - drain);
        if (state.stats.oxygen <= 0.0) {
            state.stats.health = std::max(0.0, state.stats.health - 8.0 * cdt);
            state.stats.time_since_damage = 0.0;
        }
    } else {
        state.stats.oxygen = std::min(state.stats.max_oxygen, state.stats.oxygen + 28.0 * cdt);
    }

    // 3. Fall impact damage (1 voxel = 0.1 m; safe drop ~3.2 m -> vy ~ 79 voxels/s)
    if (!swimming && landing_impact_vy_vox_per_sec > 79.0) {
        const double excess = landing_impact_vy_vox_per_sec - 79.0;
        const double raw_dmg = 0.042 * excess * excess * state.encumbrance_stamina_mult();
        const double mitigated = raw_dmg * (1.0 - state.total_armor_reduction() * 0.5);
        if (mitigated >= 0.5) {
            state.stats.health = std::max(0.0, state.stats.health - mitigated);
            state.stats.time_since_damage = 0.0;
        }
    }

    // 4. Stamina drain & recovery
    const double enc_mult = state.encumbrance_stamina_mult();
    if (jumped_this_frame) {
        state.stats.stamina = std::max(0.0, state.stats.stamina - 5.5 * enc_mult);
    }
    if (sprinting && moving_horizontally) {
        state.stats.stamina = std::max(0.0, state.stats.stamina - 9.2 * enc_mult * cdt);
    } else if (swimming && moving_horizontally) {
        state.stats.stamina = std::max(0.0, state.stats.stamina - 3.6 * enc_mult * cdt);
    } else {
        const double regen_rate = sneaking ? 17.5 : (moving_horizontally ? 8.5 : 14.0);
        state.stats.stamina = std::min(state.stats.max_stamina, state.stats.stamina + regen_rate * cdt);
    }

    // 5. Slow natural health recovery when rested and breathing
    if (state.stats.health > 0.0 &&
        state.stats.health < state.stats.max_health &&
        state.stats.oxygen > 50.0 &&
        state.stats.stamina > 72.0 &&
        state.stats.time_since_damage > 6.0) {
        state.stats.health = std::min(state.stats.max_health, state.stats.health + 0.65 * cdt);
    }

    if (state.stats.health <= 0.0) {
        state.stats.health = 0.0;
        state.stats.dead = true;
    }
}

StrikeOutcome evaluate_voxel_strike(SurvivalState& state,
                                    int active_hotbar_slot,
                                    Voxel target_material,
                                    bool target_has_wood_core_neighbor) {
    StrikeOutcome out{};
    const Voxel tm = material_of(target_material);
    const auto hp = survival_harvest_props(tm);
    if (hp.category == MaterialCategory::empty) return out;

    const int slot_idx = std::clamp(active_hotbar_slot, 0, 8);
    SurvivalItem& held = state.hotbar[static_cast<std::size_t>(slot_idx)];

    ToolPhysicsProfile prof = bare_hand_profile();
    bool using_voxel_tool = false;
    if (held.kind == SurvivalSlotKind::voxel_object && !held.object.empty()) {
        prof = analyze_voxel_object(held.object);
        using_voxel_tool = true;
    } else if (held.kind == SurvivalSlotKind::material_feed && held.material != air) {
        prof = raw_material_chunk_profile(held.material, state.raw_grams(held.material));
    }

    // Fatigue scales strike force down if completely out of breath
    const double stamina_factor = (state.stats.stamina >= prof.stamina_cost)
        ? 1.0
        : std::clamp(0.32 + 0.68 * (state.stats.stamina / std::max(1.0, prof.stamina_cost)), 0.32, 1.0);
    state.stats.stamina = std::max(0.0, state.stats.stamina - prof.stamina_cost * state.encumbrance_stamina_mult());

    if (using_voxel_tool && !prof.connected) {
        out.can_damage = false;
        out.hint_key = "surv.hint.tool_disconnected";
        return out;
    }
    if (using_voxel_tool && prof.has_stone_wood_joint && !prof.joint_bonded &&
        (hp.category == MaterialCategory::timber || hp.category == MaterialCategory::hard_rock)) {
        out.can_damage = false;
        out.hint_key = "surv.hint.head_unlased";
        return out;
    }

    double work = 0.0;
    switch (hp.category) {
        case MaterialCategory::foliage:
            work = prof.damage_foliage;
            if (prof.dig_radius_voxels > 0) out.break_radius = 1;
            break;
        case MaterialCategory::bark_fiber:
            work = prof.damage_bark;
            if (is_bark_material(tm) && target_has_wood_core_neighbor && prof.cleave_power < 14.0) {
                // Bare hand / blunt cobble peels the outer bark off the living trunk!
                out.stripped_bark = true;
            }
            break;
        case MaterialCategory::loose_soil:
            work = prof.damage_soil;
            out.break_radius = prof.dig_radius_voxels;
            break;
        case MaterialCategory::soft_solid:
            if (hp.min_pierce > 0.0 && prof.pierce_power < hp.min_pierce && prof.knap_power < hp.min_pierce * 2.2) {
                out.can_damage = false;
                out.bruise_damage = (!using_voxel_tool && held.is_empty()) ? hp.hand_bruise_hp : 0.0;
                out.hint_key = "surv.hint.need_hard_striker";
                break;
            }
            work = prof.damage_soft_solid;
            break;
        case MaterialCategory::timber:
            if (prof.cleave_power < hp.min_cleave) {
                out.can_damage = false;
                out.hint_key = "surv.hint.need_axe_edge";
                break;
            }
            work = prof.damage_timber;
            break;
        case MaterialCategory::hard_rock:
            if (prof.pierce_power < hp.min_pierce && prof.knap_power < hp.min_pierce * 3.8) {
                out.can_damage = false;
                if (held.is_empty()) out.bruise_damage = hp.hand_bruise_hp;
                out.hint_key = "surv.hint.need_pick_point";
                break;
            }
            if (prof.head_hardness + 1.2 < hp.hardness) {
                out.can_damage = false;
                out.hint_key = "surv.hint.tool_too_soft";
                break;
            }
            work = prof.damage_rock;
            break;
        case MaterialCategory::empty:
            break;
    }

    if (out.bruise_damage > 0.0) {
        state.stats.health = std::max(0.0, state.stats.health - out.bruise_damage);
        state.stats.time_since_damage = 0.0;
        if (state.stats.health <= 0.0) state.stats.dead = true;
    }

    if (work <= 0.01) return out;

    out.can_damage = true;
    out.progress_added = (work * stamina_factor) / std::max(1.0, hp.work_required);

    if (using_voxel_tool) {
        const double hardness_wear = std::clamp(hp.hardness / std::max(1.0, prof.head_hardness), 0.25, 3.0);
        held.object.durability -= 0.42 * hardness_wear;
        if (held.object.durability <= 0.0) {
            held.clear();
            out.tool_wore_out = true;
        }
    }
    return out;
}

WorkstationInspection inspect_world_workstation(const WorldVoxelSampler& sample, Vec3 hit_cell) {
    WorkstationInspection res{};
    if (!sample) return res;

    // Walk up at most 3 voxels if the player clicked the side of a low table/anvil
    Vec3 top_seed = hit_cell;
    for (int step = 0; step < 3; ++step) {
        const Voxel above = sample({top_seed.x, top_seed.y + 1, top_seed.z});
        if (is_solid_material(above) && !is_foliage(above)) {
            top_seed.y += 1;
        } else {
            break;
        }
    }
    const Voxel center_mat = sample(top_seed);
    if (!is_solid_material(center_mat) || is_foliage(center_mat)) {
        res.reason_key = "surv.ws.not_solid";
        return res;
    }

    // Check which cells in a 13x13 horizontal window at y = top_seed.y qualify as flat cleared worktop
    constexpr int R = 6;
    constexpr int W = 2 * R + 1;
    std::array<std::uint8_t, W * W> valid_top{};
    std::array<Voxel, W * W> top_mats{};
    for (int dz = -R; dz <= R; ++dz) {
        for (int dx = -R; dx <= R; ++dx) {
            const Vec3 p{top_seed.x + dx, top_seed.y, top_seed.z + dz};
            const Voxel m = material_of(sample(p));
            const auto cat = survival_material_category(m);
            const bool usable_mat = (cat == MaterialCategory::hard_rock ||
                                     cat == MaterialCategory::timber ||
                                     cat == MaterialCategory::bark_fiber ||
                                     (cat == MaterialCategory::soft_solid && m != ice));
            if (!usable_mat) continue;
            // Require 4 voxels (40 cm) of clear air headroom above the worktop cell
            bool clear_above = true;
            for (int dy = 1; dy <= 4; ++dy) {
                const Voxel ab = sample({p.x, p.y + dy, p.z});
                if (ab != air) { clear_above = false; break; }
            }
            if (!clear_above) continue;
            valid_top[static_cast<std::size_t>((dz + R) * W + (dx + R))] = 1u;
            top_mats[static_cast<std::size_t>((dz + R) * W + (dx + R))] = m;
        }
    }

    if (!valid_top[static_cast<std::size_t>(R * W + R)]) {
        res.reason_key = "surv.ws.blocked_above";
        return res;
    }

    // Keep only cells 4-connected to the clicked top_seed cell
    std::array<std::uint8_t, W * W> conn{};
    std::queue<std::pair<int, int>> q;
    conn[static_cast<std::size_t>(R * W + R)] = 1u;
    q.emplace(R, R);
    while (!q.empty()) {
        const auto [ix, iz] = q.front();
        q.pop();
        constexpr int d4x[4] = {1, -1, 0, 0};
        constexpr int d4z[4] = {0, 0, 1, -1};
        for (int d = 0; d < 4; ++d) {
            const int nx = ix + d4x[d], nz = iz + d4z[d];
            if (nx < 0 || nx >= W || nz < 0 || nz >= W) continue;
            const std::size_t ni = static_cast<std::size_t>(nz * W + nx);
            if (valid_top[ni] && !conn[ni]) {
                conn[ni] = 1u;
                q.emplace(nx, nz);
            }
        }
    }

    // Find the largest solid rectangle inside `conn` that contains (R, R) and is at least 3x3!
    int best_area = 0;
    int best_x0 = R, best_z0 = R, best_w = 1, best_d = 1;
    for (int z0 = 0; z0 <= R; ++z0) {
        for (int x0 = 0; x0 <= R; ++x0) {
            for (int z1 = R; z1 < W; ++z1) {
                for (int x1 = R; x1 < W; ++x1) {
                    const int rw = x1 - x0 + 1;
                    const int rd = z1 - z0 + 1;
                    if (rw * rd <= best_area) continue;
                    bool all_ok = true;
                    for (int zz = z0; zz <= z1 && all_ok; ++zz) {
                        for (int xx = x0; xx <= x1; ++xx) {
                            if (!conn[static_cast<std::size_t>(zz * W + xx)]) { all_ok = false; break; }
                        }
                    }
                    if (all_ok) {
                        best_area = rw * rd;
                        best_x0 = x0; best_z0 = z0;
                        best_w = rw;  best_d = rd;
                    }
                }
            }
        }
    }

    if (best_w < 3 || best_d < 3) {
        res.reason_key = "surv.ws.too_small";
        return res;
    }

    // Verify ground/floor support under at least one leg/column of the rectangle within 10 voxels below
    bool supported = false;
    for (int zz = best_z0; zz < best_z0 + best_d && !supported; ++zz) {
        for (int xx = best_x0; xx < best_x0 + best_w && !supported; ++xx) {
            const std::int64_t wx = top_seed.x + (xx - R);
            const std::int64_t wz = top_seed.z + (zz - R);
            if (is_solid_material(sample({wx, top_seed.y - 1, wz}))) supported = true;
        }
    }
    if (!supported) {
        res.reason_key = "surv.ws.unsupported";
        return res;
    }

    int rock_cells = 0, wood_cells = 0;
    double max_hard = 0.0;
    for (int zz = best_z0; zz < best_z0 + best_d; ++zz) {
        for (int xx = best_x0; xx < best_x0 + best_w; ++xx) {
            const Voxel m = top_mats[static_cast<std::size_t>(zz * W + xx)];
            const auto hp = survival_harvest_props(m);
            max_hard = std::max(max_hard, hp.hardness);
            if (hp.category == MaterialCategory::hard_rock) ++rock_cells;
            if (hp.category == MaterialCategory::timber || hp.category == MaterialCategory::bark_fiber) ++wood_cells;
        }
    }

    res.valid = true;
    res.top_origin = {top_seed.x + (best_x0 - R), top_seed.y, top_seed.z + (best_z0 - R)};
    res.span_x = best_w;
    res.span_z = best_d;
    res.has_stone_anvil = (rock_cells >= 9);
    res.has_wood_bench = (wood_cells >= 9);
    res.surface_hardness = max_hard;

    const int min_span = std::min(best_w, best_d);
    const int max_span = std::max(best_w, best_d);
    if (min_span >= 5 || best_area >= 24) {
        res.craft_sx = 12;
        res.craft_sy = 20;
        res.craft_sz = 12;
        res.allows_macro_structures = true;
    } else if (max_span >= 4) {
        res.craft_sx = 10;
        res.craft_sy = 18;
        res.craft_sz = 10;
    } else {
        res.craft_sx = 8;
        res.craft_sy = 16;
        res.craft_sz = 8;
    }
    return res;
}

ContainerInspection inspect_world_container(const WorldVoxelSampler& sample, Vec3 hit_cell) {
    ContainerInspection out{};
    if (!sample) return out;

    // Probe immediate air neighbors of the clicked wall/lid/rim voxel to see if one lies inside a bounded cavity
    constexpr std::array<Vec3, 7> probes = {{
        {0, 0, 0}, {0, 1, 0}, {0, -1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}
    }};

    for (const Vec3& off : probes) {
        const Vec3 seed{hit_cell.x + off.x, hit_cell.y + off.y, hit_cell.z + off.z};
        if (sample(seed) != air) continue;

        // Try 1: Fully enclosed cavity (e.g. chest/crate with closed lid, up to 256 air voxels)
        {
            std::set<std::tuple<std::int64_t, std::int64_t, std::int64_t>> vis;
            std::queue<Vec3> q;
            vis.emplace(seed.x, seed.y, seed.z);
            q.push(seed);
            bool leaked = false;
            Vec3 anchor = seed;
            constexpr int dx[6] = {1, -1, 0, 0, 0, 0};
            constexpr int dy[6] = {0, 0, 1, -1, 0, 0};
            constexpr int dz[6] = {0, 0, 0, 0, 1, -1};
            while (!q.empty()) {
                const Vec3 cur = q.front();
                q.pop();
                if (Vec3Less{}(cur, anchor)) anchor = cur;
                if (std::abs(cur.x - seed.x) > 8 || std::abs(cur.y - seed.y) > 8 || std::abs(cur.z - seed.z) > 8 ||
                    vis.size() > 256) {
                    leaked = true;
                    break;
                }
                for (int d = 0; d < 6; ++d) {
                    const Vec3 nb{cur.x + dx[d], cur.y + dy[d], cur.z + dz[d]};
                    const Voxel m = sample(nb);
                    if (m == air) {
                        if (vis.emplace(nb.x, nb.y, nb.z).second) q.push(nb);
                    } else if (!is_solid_material(m)) {
                        leaked = true;
                        break;
                    }
                }
                if (leaked) break;
            }
            if (!leaked && !vis.empty()) {
                out.valid = true;
                out.cavity_anchor = anchor;
                out.cavity_liters = static_cast<int>(vis.size());
                out.has_lid = true;
                return out;
            }
        }

        // Try 2: Open-top bin / trough / basket (bounded on all 4 horizontal sides & floor, open at rim)
        {
            // Check that `seed` itself sits below or flush with surrounding rim walls on +/-X and +/-Z and has floor
            if (!is_solid_material(sample({seed.x, seed.y - 1, seed.z})) &&
                !is_solid_material(sample({seed.x, seed.y - 2, seed.z}))) {
                continue;
            }
            std::set<std::tuple<std::int64_t, std::int64_t, std::int64_t>> vis;
            std::queue<Vec3> q;
            vis.emplace(seed.x, seed.y, seed.z);
            q.push(seed);
            bool leaked = false;
            Vec3 anchor = seed;
            // Flood-fill horizontally and downward at or below seed.y + 1
            constexpr int dx[5] = {1, -1, 0, 0, 0};
            constexpr int dy[5] = {0, 0, -1, 0, 0};
            constexpr int dz[5] = {0, 0, 0, 1, -1};
            while (!q.empty()) {
                const Vec3 cur = q.front();
                q.pop();
                if (Vec3Less{}(cur, anchor)) anchor = cur;
                if (std::abs(cur.x - seed.x) > 6 || std::abs(cur.y - seed.y) > 6 || std::abs(cur.z - seed.z) > 6 ||
                    vis.size() > 128) {
                    leaked = true;
                    break;
                }
                for (int d = 0; d < 5; ++d) {
                    const Vec3 nb{cur.x + dx[d], cur.y + dy[d], cur.z + dz[d]};
                    const Voxel m = sample(nb);
                    if (m == air) {
                        if (vis.emplace(nb.x, nb.y, nb.z).second) q.push(nb);
                    } else if (!is_solid_material(m)) {
                        leaked = true;
                        break;
                    }
                }
                if (leaked) break;
            }
            if (!leaked && !vis.empty()) {
                out.valid = true;
                out.cavity_anchor = anchor;
                out.cavity_liters = static_cast<int>(vis.size());
                out.has_lid = false;
                return out;
            }
        }
    }
    return out;
}

namespace {

void write_item_line(std::ostream& os, std::string_view prefix, const SurvivalItem& item) {
    if (item.is_empty()) return;
    if (item.kind == SurvivalSlotKind::material_feed) {
        os << prefix << " FEED " << unsigned(item.material) << "\n";
        return;
    }
    if (item.kind == SurvivalSlotKind::voxel_object && !item.object.empty()) {
        os << prefix << " OBJ "
           << item.object.subdiv << " "
           << item.object.sx << " " << item.object.sy << " " << item.object.sz << " "
           << std::fixed << std::setprecision(2) << item.object.durability << " " << item.object.max_durability << " "
           << item.object.cells.size();
        for (const auto& c : item.object.cells) {
            os << " " << c.x << "," << c.y << "," << c.z << ":" << unsigned(c.material);
        }
        os << "\n";
    }
}

bool parse_item_tokens(std::istream& is, SurvivalItem& out) {
    std::string tag;
    if (!(is >> tag)) return false;
    if (tag == "FEED") {
        unsigned mat = 0;
        if (!(is >> mat)) return false;
        out.clear();
        out.kind = SurvivalSlotKind::material_feed;
        out.material = static_cast<Voxel>(mat);
        return true;
    }
    if (tag == "OBJ") {
        VoxelObject obj{};
        std::size_t n = 0;
        if (!(is >> obj.subdiv >> obj.sx >> obj.sy >> obj.sz >> obj.durability >> obj.max_durability >> n)) return false;
        obj.subdiv = std::clamp(obj.subdiv, 1, 8);
        obj.sx = std::clamp(obj.sx, 1, 24);
        obj.sy = std::clamp(obj.sy, 1, 32);
        obj.sz = std::clamp(obj.sz, 1, 24);
        if (n > 8192) return false;
        obj.cells.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            std::string tok;
            if (!(is >> tok)) return false;
            int cx = 0, cy = 0, cz = 0;
            unsigned cm = 0;
            if (std::sscanf(tok.c_str(), "%d,%d,%d:%u", &cx, &cy, &cz, &cm) == 4 && cm > 0) {
                obj.cells.push_back({cx, cy, cz, static_cast<Voxel>(cm)});
            }
        }
        obj.normalize();
        out.clear();
        if (!obj.empty()) {
            out.kind = SurvivalSlotKind::voxel_object;
            out.object = std::move(obj);
        }
        return true;
    }
    return false;
}

} // namespace

bool save_survival_state(const std::filesystem::path& world_dir,
                         const SurvivalState& state,
                         Point player_feet,
                         double yaw,
                         double pitch,
                         bool has_saved_pose) {
    std::error_code ec;
    std::filesystem::create_directories(world_dir, ec);
    const auto path = world_dir / "survival.cfg";
    const auto tmp = world_dir / "survival.cfg.tmp";
    std::ofstream os(tmp, std::ios::trunc);
    if (!os) return false;

    os << "VOXGIE_SURVIVAL_V1\n";
    os << std::fixed << std::setprecision(3);
    os << "STATS " << state.stats.health << " " << state.stats.oxygen << " "
       << state.stats.hunger << " " << state.stats.stamina << " " << (state.stats.dead ? 1 : 0) << "\n";
    if (has_saved_pose) {
        os << "POSE " << player_feet.x << " " << player_feet.y << " " << player_feet.z << " "
           << yaw << " " << pitch << "\n";
    }
    for (const auto& [mat, grams] : state.material_grams) {
        if (mat != air && grams > 0) {
            os << "GRAMS " << unsigned(mat) << " " << grams << "\n";
        }
    }
    for (std::size_t i = 0; i < state.hotbar.size(); ++i) {
        write_item_line(os, "HOTBAR " + std::to_string(i), state.hotbar[i]);
    }
    for (std::size_t i = 0; i < state.backpack.size(); ++i) {
        write_item_line(os, "BACKPACK " + std::to_string(i), state.backpack[i]);
    }
    for (std::size_t i = 0; i < state.armor.size(); ++i) {
        write_item_line(os, "ARMOR " + std::to_string(i), state.armor[i]);
    }
    for (const auto& [anchor, cont] : state.containers) {
        os << "CONTAINER " << anchor.x << " " << anchor.y << " " << anchor.z << " " << cont.capacity_liters << "\n";
        for (const auto& [m, g] : cont.material_grams) {
            if (m != air && g > 0) {
                os << "CGRAMS " << anchor.x << " " << anchor.y << " " << anchor.z << " "
                   << unsigned(m) << " " << g << "\n";
            }
        }
        for (const auto& it : cont.items) {
            write_item_line(os, "CITEM " + std::to_string(anchor.x) + " " +
                                std::to_string(anchor.y) + " " + std::to_string(anchor.z), it);
        }
    }
    os.flush();
    if (!os) return false;
    os.close();
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::copy_file(tmp, path, std::filesystem::copy_options::overwrite_existing, ec);
        std::filesystem::remove(tmp, ec);
    }
    return !ec;
}

bool load_survival_state(const std::filesystem::path& world_dir,
                         SurvivalState& state,
                         Point* out_player_feet,
                         double* out_yaw,
                         double* out_pitch,
                         bool* out_has_pose) {
    if (out_has_pose) *out_has_pose = false;
    const auto path = world_dir / "survival.cfg";
    std::ifstream is(path);
    if (!is) return false;

    std::string header;
    if (!std::getline(is, header) || header.find("VOXGIE_SURVIVAL_V1") == std::string::npos) {
        return false;
    }

    state = SurvivalState{};
    std::string line;
    while (std::getline(is, line)) {
        if (line.empty()) continue;
        std::istringstream ls(line);
        std::string cmd;
        if (!(ls >> cmd)) continue;
        if (cmd == "STATS") {
            int dead_i = 0;
            ls >> state.stats.health >> state.stats.oxygen >> state.stats.hunger >> state.stats.stamina >> dead_i;
            state.stats.dead = (dead_i != 0);
        } else if (cmd == "POSE") {
            Point p{};
            double yw = 0.0, pt = 0.0;
            if (ls >> p.x >> p.y >> p.z >> yw >> pt) {
                if (out_player_feet) *out_player_feet = p;
                if (out_yaw) *out_yaw = yw;
                if (out_pitch) *out_pitch = pt;
                if (out_has_pose) *out_has_pose = true;
            }
        } else if (cmd == "GRAMS") {
            unsigned mat = 0;
            std::uint64_t g = 0;
            if ((ls >> mat >> g) && mat > 0 && g > 0) {
                state.material_grams[static_cast<Voxel>(mat)] = g;
            }
        } else if (cmd == "HOTBAR") {
            std::size_t idx = 0;
            if ((ls >> idx) && idx < state.hotbar.size()) parse_item_tokens(ls, state.hotbar[idx]);
        } else if (cmd == "BACKPACK") {
            std::size_t idx = 0;
            if ((ls >> idx) && idx < state.backpack.size()) parse_item_tokens(ls, state.backpack[idx]);
        } else if (cmd == "ARMOR") {
            std::size_t idx = 0;
            if ((ls >> idx) && idx < state.armor.size()) parse_item_tokens(ls, state.armor[idx]);
        } else if (cmd == "CONTAINER") {
            Vec3 a{};
            int cap = 8;
            if (ls >> a.x >> a.y >> a.z >> cap) {
                auto& c = state.containers[a];
                c.anchor = a;
                c.capacity_liters = std::max(1, cap);
            }
        } else if (cmd == "CGRAMS") {
            Vec3 a{};
            unsigned mat = 0;
            std::uint64_t g = 0;
            if ((ls >> a.x >> a.y >> a.z >> mat >> g) && mat > 0 && g > 0) {
                auto& c = state.containers[a];
                c.anchor = a;
                c.material_grams[static_cast<Voxel>(mat)] = g;
            }
        } else if (cmd == "CITEM") {
            Vec3 a{};
            if (ls >> a.x >> a.y >> a.z) {
                SurvivalItem it{};
                if (parse_item_tokens(ls, it) && !it.is_empty()) {
                    auto& c = state.containers[a];
                    c.anchor = a;
                    c.items.push_back(std::move(it));
                }
            }
        }
    }
    return true;
}

} // namespace voxgie
