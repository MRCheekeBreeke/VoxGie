#include "voxgie/rigid6d.hpp"
#include "voxgie/fragments.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace voxgie {

Mat3d Mat3d::inverse_spd(double eps) const noexcept {
    const double a = m[0][0], b = m[0][1], c = m[0][2];
    const double d = m[1][0], e = m[1][1], f = m[1][2];
    const double g = m[2][0], h = m[2][1], k = m[2][2];

    const double c00 = e * k - f * h;
    const double c01 = -(d * k - f * g);
    const double c02 = d * h - e * g;
    const double c10 = -(b * k - c * h);
    const double c11 = a * k - c * g;
    const double c12 = -(a * h - b * g);
    const double c20 = b * f - c * e;
    const double c21 = -(a * f - c * d);
    const double c22 = a * e - b * d;

    const double det = a * c00 + b * c01 + c * c02;
    if (std::abs(det) <= eps || !std::isfinite(det)) {
        Mat3d fallback = zero();
        fallback.m[0][0] = (std::abs(a) > eps) ? (1.0 / a) : 1.0;
        fallback.m[1][1] = (std::abs(e) > eps) ? (1.0 / e) : 1.0;
        fallback.m[2][2] = (std::abs(k) > eps) ? (1.0 / k) : 1.0;
        return fallback;
    }
    const double inv_det = 1.0 / det;
    Mat3d r{};
    r.m[0][0] = c00 * inv_det; r.m[0][1] = c10 * inv_det; r.m[0][2] = c20 * inv_det;
    r.m[1][0] = c01 * inv_det; r.m[1][1] = c11 * inv_det; r.m[1][2] = c21 * inv_det;
    r.m[2][0] = c02 * inv_det; r.m[2][1] = c12 * inv_det; r.m[2][2] = c22 * inv_det;
    return r;
}

Quatd Quatd::slerp(Quatd a, Quatd b, double t) noexcept {
    a = a.normalized();
    b = b.normalized();
    t = std::clamp(std::isfinite(t) ? t : 0.0, 0.0, 1.0);
    double cos_omega = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
    if (cos_omega < 0.0) {
        cos_omega = -cos_omega;
        b = {-b.w, -b.x, -b.y, -b.z};
    }
    if (cos_omega > 0.9995) {
        return Quatd{
            a.w + (b.w - a.w) * t,
            a.x + (b.x - a.x) * t,
            a.y + (b.y - a.y) * t,
            a.z + (b.z - a.z) * t
        }.normalized();
    }
    const double omega = std::acos(std::clamp(cos_omega, -1.0, 1.0));
    const double sin_omega = std::sin(omega);
    if (sin_omega <= 1e-9) return a;
    const double s0 = std::sin((1.0 - t) * omega) / sin_omega;
    const double s1 = std::sin(t * omega) / sin_omega;
    return Quatd{
        a.w * s0 + b.w * s1,
        a.x * s0 + b.x * s1,
        a.y * s0 + b.y * s1,
        a.z * s0 + b.z * s1
    }.normalized();
}

bool RigidState6D::valid() const noexcept {
    if (!com_pos.finite() || !local_com.finite() || !orient.finite() ||
        !lin_vel.finite() || !ang_vel.finite() || !std::isfinite(sleep_time)) {
        return false;
    }
    const double qn = orient.norm();
    if (qn < 0.5 || qn > 2.0) return false;
    if (std::abs(com_pos.x) >= double(coordinate_limit) ||
        std::abs(com_pos.z) >= double(coordinate_limit) ||
        std::abs(com_pos.y) >= double(vertical_coordinate_limit)) {
        return false;
    }
    if (lin_vel.norm() > max_linear_speed * 2.0 || ang_vel.norm() > max_angular_speed * 2.0) {
        return false;
    }
    return true;
}

std::optional<std::vector<BodyCell>> exact_grid_cells_6d(
    const VoxelBody::Cells& cells,const RigidState6D& state) {
    if(cells.empty() || !state.valid())return std::nullopt;
    const Mat3d rot=state.orient.normalized().to_mat3();
    // Only orthogonal lattice rotations preserve the shape of every cube.
    constexpr double rot_epsilon=1e-10;
    for(int r=0;r<3;++r) {
        int nonzero=0;
        for(int c=0;c<3;++c) {
            const double a=std::abs(rot.m[r][c]);
            if(std::abs(a-1.0)<=rot_epsilon)++nonzero;
            else if(a>rot_epsilon)return std::nullopt;
        }
        if(nonzero!=1)return std::nullopt;
    }
    for(int c=0;c<3;++c) {
        int nonzero=0;
        for(int r=0;r<3;++r)if(std::abs(rot.m[r][c])>0.5)++nonzero;
        if(nonzero!=1)return std::nullopt;
    }
    std::vector<BodyCell> result;result.reserve(cells.size());
    std::unordered_set<Vec3,Vec3Hash> seen;seen.reserve(cells.size());
    for(const auto& [p,v]:cells) {
        const Vec3d center=state.com_pos+rot.mul(Vec3d{double(p.x)+0.5,double(p.y)+0.5,double(p.z)+0.5}-state.local_com);
        const Vec3d corner=center-Vec3d{0.5,0.5,0.5};
        if(!corner.finite())return std::nullopt;
        const double x=std::round(corner.x),y=std::round(corner.y),z=std::round(corner.z);
        constexpr double grid_epsilon=1e-7;
        if(std::abs(x-corner.x)>grid_epsilon || std::abs(y-corner.y)>grid_epsilon || std::abs(z-corner.z)>grid_epsilon ||
           x<double(-coordinate_limit) || x>=double(coordinate_limit) ||
           y<double(-vertical_coordinate_limit) || y>=double(vertical_coordinate_limit) ||
           z<double(-coordinate_limit) || z>=double(coordinate_limit))return std::nullopt;
        const Vec3 wp{static_cast<std::int64_t>(x),static_cast<std::int64_t>(y),static_cast<std::int64_t>(z)};
        if(!valid_voxel_position(wp) || !seen.insert(wp).second)return std::nullopt;
        result.push_back({wp,v});
    }
    return result;
}

void material_surface_props(Voxel m, double& friction, double& restitution) noexcept {
    m = material_of(m);
    if (is_foliage(m)) {
        friction = 0.68; restitution = 0.05; return;
    }
    if (is_wood_or_bark_material(m)) {
        friction = 0.52; restitution = 0.22; return;
    }
    switch (m) {
        case ice:
            friction = 0.06; restitution = 0.24; break;
        case snow:
            friction = 0.72; restitution = 0.03; break;
        case sand: case red_sand: case gravel: case silt:
            friction = 0.74; restitution = 0.04; break;
        case grass: case dry_grass: case dirt: case loam: case podzol: case peat: case moss: case clay:
            friction = 0.64; restitution = 0.07; break;
        case obsidian:
            friction = 0.48; restitution = 0.24; break;
        case red_lamp: case green_lamp: case blue_lamp:
            friction = 0.42; restitution = 0.28; break;
        default: // stone, granite, basalt, limestone, sandstone, slate, terracotta, tuff
            friction = 0.66; restitution = 0.16; break;
    }
}

MassProps6D MassProps6D::compute(const VoxelBody::Cells& cells) {
    MassProps6D out{};
    if (cells.empty()) {
        out.inertia_local = Mat3d::identity();
        out.inv_inertia_local = Mat3d::identity();
        return out;
    }
    double total_mass = 0.0;
    Vec3d weighted_com{};
    double sum_mu = 0.0, sum_e = 0.0;

    bool first = true;
    for (const auto& [p, mat] : cells) {
        const std::uint64_t g = default_voxel_mass_grams(material_of(mat));
        const double m = std::max(0.05, double(g) * 0.001); // kg
        const Vec3d c{double(p.x) + 0.5, double(p.y) + 0.5, double(p.z) + 0.5};
        total_mass += m;
        weighted_com += c * m;

        double mu = 0.58, e = 0.16;
        material_surface_props(mat, mu, e);
        sum_mu += mu * m;
        sum_e += e * m;

        if (first) {
            out.local_min = {double(p.x), double(p.y), double(p.z)};
            out.local_max = {double(p.x) + 1.0, double(p.y) + 1.0, double(p.z) + 1.0};
            first = false;
        } else {
            out.local_min.x = std::min(out.local_min.x, double(p.x));
            out.local_min.y = std::min(out.local_min.y, double(p.y));
            out.local_min.z = std::min(out.local_min.z, double(p.z));
            out.local_max.x = std::max(out.local_max.x, double(p.x) + 1.0);
            out.local_max.y = std::max(out.local_max.y, double(p.y) + 1.0);
            out.local_max.z = std::max(out.local_max.z, double(p.z) + 1.0);
        }
    }

    out.mass_kg = std::max(0.05, total_mass);
    out.inv_mass = 1.0 / out.mass_kg;
    out.local_com = weighted_com * out.inv_mass;
    out.friction = sum_mu * out.inv_mass;
    out.restitution = sum_e * out.inv_mass;

    double ixx = 0.0, iyy = 0.0, izz = 0.0;
    double ixy = 0.0, ixz = 0.0, iyz = 0.0;
    double max_r2 = 0.75;
    constexpr double cube_self_factor = 1.0 / 6.0; // (1/12) * (1^2 + 1^2)

    for (const auto& [p, mat] : cells) {
        const std::uint64_t g = default_voxel_mass_grams(material_of(mat));
        const double m = std::max(0.05, double(g) * 0.001);
        const Vec3d r = Vec3d{double(p.x) + 0.5, double(p.y) + 0.5, double(p.z) + 0.5} - out.local_com;
        ixx += m * (r.y * r.y + r.z * r.z + cube_self_factor);
        iyy += m * (r.x * r.x + r.z * r.z + cube_self_factor);
        izz += m * (r.x * r.x + r.y * r.y + cube_self_factor);
        ixy -= m * (r.x * r.y);
        ixz -= m * (r.x * r.z);
        iyz -= m * (r.y * r.z);

        const double corner_r = r.norm() + 0.8660254037844386; // sqrt(3)/2
        max_r2 = std::max(max_r2, corner_r * corner_r);
    }

    out.bounding_radius = std::sqrt(max_r2);
    out.inertia_local.m[0][0] = ixx; out.inertia_local.m[0][1] = ixy; out.inertia_local.m[0][2] = ixz;
    out.inertia_local.m[1][0] = ixy; out.inertia_local.m[1][1] = iyy; out.inertia_local.m[1][2] = iyz;
    out.inertia_local.m[2][0] = ixz; out.inertia_local.m[2][1] = iyz; out.inertia_local.m[2][2] = izz;
    out.inv_inertia_local = out.inertia_local.inverse_spd();
    return out;
}

BodyCollider6D BodyCollider6D::build(const VoxelBody::Cells& cells) {
    BodyCollider6D col{};
    col.mass = MassProps6D::compute(cells);
    if (cells.empty()) return col;

    // Build dense O(1) local voxel table when local bounding box fits in <= 524,288 cells
    const std::int64_t gxmin = static_cast<std::int64_t>(std::floor(col.mass.local_min.x));
    const std::int64_t gymin = static_cast<std::int64_t>(std::floor(col.mass.local_min.y));
    const std::int64_t gzmin = static_cast<std::int64_t>(std::floor(col.mass.local_min.z));
    const std::int64_t gsx = static_cast<std::int64_t>(std::ceil(col.mass.local_max.x)) - gxmin;
    const std::int64_t gsy = static_cast<std::int64_t>(std::ceil(col.mass.local_max.y)) - gymin;
    const std::int64_t gsz = static_cast<std::int64_t>(std::ceil(col.mass.local_max.z)) - gzmin;
    if (gsx > 0 && gsy > 0 && gsz > 0 && gsx <= 512 && gsy <= 512 && gsz <= 512 &&
        static_cast<std::uint64_t>(gsx) * static_cast<std::uint64_t>(gsy) * static_cast<std::uint64_t>(gsz) <= 524288ull) {
        col.grid_min = {gxmin, gymin, gzmin};
        col.grid_sx = static_cast<int>(gsx);
        col.grid_sy = static_cast<int>(gsy);
        col.grid_sz = static_cast<int>(gsz);
        col.dense_voxels.assign(static_cast<std::size_t>(gsx * gsy * gsz), air);
        for (const auto& [p, raw_mat] : cells) {
            const std::size_t idx = (static_cast<std::size_t>(p.y - gymin) * static_cast<std::size_t>(gsz) +
                                     static_cast<std::size_t>(p.z - gzmin)) * static_cast<std::size_t>(gsx) +
                                    static_cast<std::size_t>(p.x - gxmin);
            col.dense_voxels[idx] = raw_mat;
        }
    }

    static constexpr std::array<Vec3, 6> kDirs = {
        Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, -1, 0}, Vec3{0, 0, 1}, Vec3{0, 0, -1}
    };

    auto is_soft_shell_mat = [](Voxel m) noexcept {
        return is_foliage(m) || m == snow || m == moss || m == peat ||
               m == red_lamp || m == green_lamp || m == blue_lamp;
    };

    struct SurfCand {
        Vec3 p;
        Voxel mat;
        int adj_count;
        int solid_adj;
        std::uint8_t flags;
    };
    std::vector<SurfCand> solid_surface;
    std::vector<SurfCand> soft_surface;
    solid_surface.reserve(cells.size());
    col.boundary_cells.reserve(cells.size() / 2 + 8);
    col.interior_cells.reserve(cells.size() / 2 + 8);

    const bool can_have_limbs = cells.size() >= 24;
    for (const auto& [p, raw_mat] : cells) {
        const Voxel mat = material_of(raw_mat);
        int adj = 0;
        int solid_adj = 0;
        for (const auto& d : kDirs) {
            const Voxel nb_v = col.voxel_at({p.x + d.x, p.y + d.y, p.z + d.z}, &cells);
            if (nb_v != air) {
                ++adj;
                if (!is_soft_shell_mat(material_of(nb_v))) ++solid_adj;
            }
        }
        if (adj < 6) {
            col.boundary_cells.push_back(p);
            const bool soft = is_soft_shell_mat(mat);
            std::uint8_t fl = 0;
            if (soft) fl |= HullProxy6D::kSoftCanopy;
            else if (can_have_limbs && solid_adj <= 2) fl |= HullProxy6D::kThinLimb;
            if (soft) soft_surface.push_back({p, mat, adj, solid_adj, fl});
            else solid_surface.push_back({p, mat, adj, solid_adj, fl});
        } else {
            col.interior_cells.push_back(p);
        }
    }

    // If a body consists solely of soft voxels, treat them as its structural hull so it doesn't ghost through floors.
    if (solid_surface.empty() && !soft_surface.empty()) {
        for (auto& s : soft_surface) s.flags &= ~HullProxy6D::kSoftCanopy;
        solid_surface = std::move(soft_surface);
        soft_surface.clear();
    }

    auto cand_less = [](const SurfCand& a, const SurfCand& b) {
        if (a.p.y != b.p.y) return a.p.y < b.p.y;
        if (a.p.z != b.p.z) return a.p.z < b.p.z;
        return a.p.x < b.p.x;
    };
    std::sort(solid_surface.begin(), solid_surface.end(), cand_less);
    std::sort(soft_surface.begin(), soft_surface.end(), cand_less);
    col.surface_count = solid_surface.size() + soft_surface.size();

    auto make_proxy = [&](const SurfCand& s) -> HullProxy6D {
        const Vec3d center{double(s.p.x) + 0.5, double(s.p.y) + 0.5, double(s.p.z) + 0.5};
        return HullProxy6D{s.p, center - col.mass.local_com, s.mat, s.flags};
    };

    auto sample_hull_set = [&](const std::vector<SurfCand>& surf, std::size_t budget) {
        if (surf.empty() || budget == 0) return;
        if (surf.size() <= budget) {
            for (const auto& s : surf) col.proxies.push_back(make_proxy(s));
            return;
        }
        std::vector<std::uint8_t> chosen(surf.size(), 0);
        std::size_t added = 0;

        // 1. Extremal hull vertices along all 26 3D directions
        for (int dx = -1; dx <= 1; ++dx) {
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dz = -1; dz <= 1; ++dz) {
                    if (dx == 0 && dy == 0 && dz == 0) continue;
                    std::size_t best_idx = 0;
                    double best_proj = -std::numeric_limits<double>::infinity();
                    for (std::size_t i = 0; i < surf.size(); ++i) {
                        const double proj = double(surf[i].p.x * dx + surf[i].p.y * dy + surf[i].p.z * dz);
                        if (proj > best_proj) {
                            best_proj = proj;
                            best_idx = i;
                        }
                    }
                    if (!chosen[best_idx] && added < budget) {
                        chosen[best_idx] = 1;
                        col.proxies.push_back(make_proxy(surf[best_idx]));
                        ++added;
                    }
                }
            }
        }

        // 2. Sharp tips/limbs (solid_adj <= 2) evenly across the structure
        std::vector<std::size_t> corners;
        for (std::size_t i = 0; i < surf.size(); ++i) {
            if (!chosen[i] && surf[i].solid_adj <= 2) corners.push_back(i);
        }
        const std::size_t corner_budget = std::min<std::size_t>(corners.size(), budget / 2);
        if (corner_budget > 0) {
            for (std::size_t k = 0; k < corner_budget && added < budget; ++k) {
                const std::size_t idx = corners[(k * corners.size()) / corner_budget];
                if (!chosen[idx]) {
                    chosen[idx] = 1;
                    col.proxies.push_back(make_proxy(surf[idx]));
                    ++added;
                }
            }
        }

        // 3. Uniform coverage across remaining hull cells
        const std::size_t rem = budget - added;
        if (rem > 0) {
            for (std::size_t k = 0; k < rem; ++k) {
                std::size_t idx = (k * surf.size()) / rem;
                for (std::size_t step = 0; step < surf.size(); ++step) {
                    const std::size_t probe = (idx + step) % surf.size();
                    if (!chosen[probe]) {
                        chosen[probe] = 1;
                        col.proxies.push_back(make_proxy(surf[probe]));
                        ++added;
                        break;
                    }
                }
            }
        }
    };

    const std::size_t soft_budget = soft_surface.empty() ? 0u : std::min<std::size_t>(48, soft_surface.size());
    const std::size_t solid_budget = 256u - soft_budget;
    col.proxies.reserve(std::min<std::size_t>(256, col.surface_count));
    sample_hull_set(solid_surface, solid_budget);
    sample_hull_set(soft_surface, soft_budget);
    std::sort(col.proxies.begin(), col.proxies.end(), [](const HullProxy6D& a, const HullProxy6D& b) {
        if (a.soft_canopy() != b.soft_canopy()) return !a.soft_canopy();
        if (a.cell.y != b.cell.y) return a.cell.y < b.cell.y;
        if (a.cell.z != b.cell.z) return a.cell.z < b.cell.z;
        return a.cell.x < b.cell.x;
    });
    return col;
}

std::vector<Vec3> compute_occupied_cells_6d(
    const VoxelBody::Cells& cells,
    const RigidState6D& state,
    const BodyCollider6D* collider)
{
    if (cells.empty()) return {};
    const Mat3d rot = state.orient.to_mat3();

    std::int64_t lmin_x = 0, lmin_y = 0, lmin_z = 0;
    std::int64_t lmax_x = 0, lmax_y = 0, lmax_z = 0;
    if (collider) {
        lmin_x = static_cast<std::int64_t>(std::floor(collider->mass.local_min.x));
        lmin_y = static_cast<std::int64_t>(std::floor(collider->mass.local_min.y));
        lmin_z = static_cast<std::int64_t>(std::floor(collider->mass.local_min.z));
        lmax_x = static_cast<std::int64_t>(std::ceil(collider->mass.local_max.x));
        lmax_y = static_cast<std::int64_t>(std::ceil(collider->mass.local_max.y));
        lmax_z = static_cast<std::int64_t>(std::ceil(collider->mass.local_max.z));
    } else {
        lmin_x = std::numeric_limits<std::int64_t>::max();
        lmin_y = std::numeric_limits<std::int64_t>::max();
        lmin_z = std::numeric_limits<std::int64_t>::max();
        lmax_x = std::numeric_limits<std::int64_t>::min();
        lmax_y = std::numeric_limits<std::int64_t>::min();
        lmax_z = std::numeric_limits<std::int64_t>::min();
        for (const auto& [p, _] : cells) {
            lmin_x = std::min(lmin_x, p.x); lmax_x = std::max(lmax_x, p.x + 1);
            lmin_y = std::min(lmin_y, p.y); lmax_y = std::max(lmax_y, p.y + 1);
            lmin_z = std::min(lmin_z, p.z); lmax_z = std::max(lmax_z, p.z + 1);
        }
    }

    double wmin_xd = std::numeric_limits<double>::infinity();
    double wmin_yd = std::numeric_limits<double>::infinity();
    double wmin_zd = std::numeric_limits<double>::infinity();
    double wmax_xd = -std::numeric_limits<double>::infinity();
    double wmax_yd = -std::numeric_limits<double>::infinity();
    double wmax_zd = -std::numeric_limits<double>::infinity();
    for (int cx = 0; cx < 2; ++cx) {
        for (int cy = 0; cy < 2; ++cy) {
            for (int cz = 0; cz < 2; ++cz) {
                const Vec3d lc{
                    double(cx ? lmax_x : lmin_x),
                    double(cy ? lmax_y : lmin_y),
                    double(cz ? lmax_z : lmin_z)
                };
                const Vec3d wc = state.com_pos + rot.mul(lc - state.local_com);
                wmin_xd = std::min(wmin_xd, wc.x); wmax_xd = std::max(wmax_xd, wc.x);
                wmin_yd = std::min(wmin_yd, wc.y); wmax_yd = std::max(wmax_yd, wc.y);
                wmin_zd = std::min(wmin_zd, wc.z); wmax_zd = std::max(wmax_zd, wc.z);
            }
        }
    }

    const std::int64_t bx0 = static_cast<std::int64_t>(std::floor(wmin_xd)) - 1;
    const std::int64_t by0 = static_cast<std::int64_t>(std::floor(wmin_yd)) - 1;
    const std::int64_t bz0 = static_cast<std::int64_t>(std::floor(wmin_zd)) - 1;
    const std::int64_t sx = static_cast<std::int64_t>(std::ceil(wmax_xd)) - bx0 + 2;
    const std::int64_t sy = static_cast<std::int64_t>(std::ceil(wmax_yd)) - by0 + 2;
    const std::int64_t sz = static_cast<std::int64_t>(std::ceil(wmax_zd)) - bz0 + 2;

    // Precompute the 8 rotated octant offsets once per body instead of per voxel
    Vec3d oct_offsets[8];
    int oi = 0;
    for (double ox : {-0.32, 0.32})
        for (double oy : {-0.32, 0.32})
            for (double oz : {-0.32, 0.32})
                oct_offsets[oi++] = rot.mul({ox, oy, oz});

    // Zero-allocation generation-stamped flat grid path whenever oriented AABB volume <= 1M cells
    if (sx > 0 && sy > 0 && sz > 0 && sx <= 256 && sy <= 256 && sz <= 256 &&
        static_cast<std::uint64_t>(sx) * static_cast<std::uint64_t>(sy) * static_cast<std::uint64_t>(sz) <= 1048576ull) {
        const std::size_t stride_y = static_cast<std::size_t>(sx);
        const std::size_t stride_z = static_cast<std::size_t>(sx) * static_cast<std::size_t>(sy);
        const std::size_t needed = stride_z * static_cast<std::size_t>(sz);

        thread_local std::vector<std::uint32_t> tls_stamp_grid;
        thread_local std::uint32_t tls_stamp_gen = 1u;
        if (tls_stamp_grid.size() < needed) {
            tls_stamp_grid.resize(needed, 0u);
        }
        ++tls_stamp_gen;
        if (tls_stamp_gen == 0u) {
            std::fill(tls_stamp_grid.begin(), tls_stamp_grid.end(), 0u);
            tls_stamp_gen = 1u;
        }
        const std::uint32_t cur_gen = tls_stamp_gen;
        std::uint32_t* const stamp_ptr = tls_stamp_grid.data();

        std::vector<Vec3> out;
        out.reserve(cells.size() * 2 + 16);

        auto mark_world = [&](const Vec3d& w) {
            const Vec3 cell{
                static_cast<std::int64_t>(std::floor(w.x)),
                static_cast<std::int64_t>(std::floor(w.y)),
                static_cast<std::int64_t>(std::floor(w.z))
            };
            const std::int64_t gx = cell.x - bx0;
            const std::int64_t gy = cell.y - by0;
            const std::int64_t gz = cell.z - bz0;
            if (gx >= 0 && gx < sx && gy >= 0 && gy < sy && gz >= 0 && gz < sz) {
                const std::size_t flat = static_cast<std::size_t>(gx) +
                                         static_cast<std::size_t>(gy) * stride_y +
                                         static_cast<std::size_t>(gz) * stride_z;
                if (stamp_ptr[flat] != cur_gen) {
                    stamp_ptr[flat] = cur_gen;
                    if (valid_voxel_position(cell)) out.push_back(cell);
                }
            }
        };

        if (collider) {
            for (const Vec3& p : collider->interior_cells) {
                const Vec3d center_local{double(p.x) + 0.5, double(p.y) + 0.5, double(p.z) + 0.5};
                const Vec3d cw = state.com_pos + rot.mul(center_local - state.local_com);
                mark_world(cw);
                mark_world(cw + oct_offsets[0]);
                mark_world(cw + oct_offsets[7]);
            }
            for (const Vec3& p : collider->boundary_cells) {
                const Vec3d center_local{double(p.x) + 0.5, double(p.y) + 0.5, double(p.z) + 0.5};
                const Vec3d cw = state.com_pos + rot.mul(center_local - state.local_com);
                mark_world(cw);
                for (int k = 0; k < 8; ++k) mark_world(cw + oct_offsets[k]);
            }
            return out;
        }

        for (const auto& [p, _] : cells) {
            const Vec3d center_local{double(p.x) + 0.5, double(p.y) + 0.5, double(p.z) + 0.5};
            const Vec3d cw = state.com_pos + rot.mul(center_local - state.local_com);
            mark_world(cw);
            const bool enclosed = cells.contains({p.x + 1, p.y, p.z}) && cells.contains({p.x - 1, p.y, p.z}) &&
                                  cells.contains({p.x, p.y + 1, p.z}) && cells.contains({p.x, p.y - 1, p.z}) &&
                                  cells.contains({p.x, p.y, p.z + 1}) && cells.contains({p.x, p.y, p.z - 1});
            if (enclosed) {
                mark_world(cw + oct_offsets[0]);
                mark_world(cw + oct_offsets[7]);
            } else {
                for (int k = 0; k < 8; ++k) mark_world(cw + oct_offsets[k]);
            }
        }
        return out;
    }

    // Fallback hash-set path for sparse ultra-wide structures
    std::unordered_set<Vec3, Vec3Hash> seen;
    seen.reserve(cells.size() * 2 + 8);
    for (const auto& [p, _] : cells) {
        const Vec3d center_local{double(p.x) + 0.5, double(p.y) + 0.5, double(p.z) + 0.5};
        const Vec3d cw = state.com_pos + rot.mul(center_local - state.local_com);
        const Vec3 c0{static_cast<std::int64_t>(std::floor(cw.x)),
                      static_cast<std::int64_t>(std::floor(cw.y)),
                      static_cast<std::int64_t>(std::floor(cw.z))};
        if (valid_voxel_position(c0)) seen.insert(c0);
        for (int k = 0; k < 8; ++k) {
            const Vec3d q = cw + oct_offsets[k];
            const Vec3 cell{
                static_cast<std::int64_t>(std::floor(q.x)),
                static_cast<std::int64_t>(std::floor(q.y)),
                static_cast<std::int64_t>(std::floor(q.z))
            };
            if (valid_voxel_position(cell)) seen.insert(cell);
        }
    }
    return std::vector<Vec3>(seen.begin(), seen.end());
}

namespace {

constexpr bool is_solid_terrain_voxel(Voxel v) noexcept {
    return v != air && v != water && !is_water(v);
}

constexpr bool is_wood_or_bark(Voxel v) noexcept {
    return is_wood_or_bark_material(v);
}

constexpr bool is_soft_crushable_voxel(Voxel v) noexcept {
    const Voxel m = material_of(v);
    if (is_grain(v) && (is_foliage(m) || is_wood_or_bark(m) || m == snow || m == moss)) return true;
    return is_foliage(m) || m == snow || m == moss ||
           m == red_lamp || m == green_lamp || m == blue_lamp;
}

constexpr bool is_liquid_voxel(Voxel v) noexcept {
    return v == water || is_water(v);
}

void build_tangent_basis(const Vec3d& n, Vec3d& t1, Vec3d& t2) noexcept {
    if (std::abs(n.y) < 0.9) {
        t1 = Vec3d{0.0, 1.0, 0.0}.cross(n).normalized({1.0, 0.0, 0.0});
    } else {
        t1 = Vec3d{1.0, 0.0, 0.0}.cross(n).normalized({0.0, 0.0, 1.0});
    }
    t2 = n.cross(t1).normalized({0.0, 0.0, 1.0});
}

struct ContactConstraint6D {
    int a = -1; // index into bodies (>= 0)
    int b = -1; // index into bodies (>= 0) or -1 for static world
    Vec3d point{};
    Vec3d normal{}; // points from B (or world) toward A
    Vec3d t1{}, t2{};
    Vec3d ra_x_n{}, rb_x_n{};
    Vec3d ra_x_t1{}, rb_x_t1{};
    Vec3d ra_x_t2{}, rb_x_t2{};
    Vec3d inv_ia_ra_n{}, inv_ib_rb_n{};
    Vec3d inv_ia_ra_t1{}, inv_ib_rb_t1{};
    Vec3d inv_ia_ra_t2{}, inv_ib_rb_t2{};
    double depth = 0.0;
    double friction = 0.6;
    double restitution = 0.15;
    double bias = 0.0;
    double eff_n = 0.0, eff_t1 = 0.0, eff_t2 = 0.0;
    double jn = 0.0, jt1 = 0.0, jt2 = 0.0;
    double max_jn = std::numeric_limits<double>::infinity();
    bool soft_canopy_contact = false;
};

void select_representative_contacts(std::vector<ContactConstraint6D>& raw, std::size_t max_keep) {
    if (raw.size() <= max_keep) return;
    thread_local std::vector<std::uint8_t> kept;
    thread_local std::vector<ContactConstraint6D> selected;
    thread_local std::vector<std::size_t> rest;
    kept.assign(raw.size(), 0);
    selected.clear();
    if (selected.capacity() < max_keep) selected.reserve(max_keep);

    // 1. Keep deepest contact first.
    std::size_t deepest = 0;
    for (std::size_t i = 1; i < raw.size(); ++i) {
        if (raw[i].depth > raw[deepest].depth) deepest = i;
    }
    kept[deepest] = 1;
    selected.push_back(raw[deepest]);

    // 2. Keep perimeter extremes in tangent plane of the primary normal so wide bases stay rock-stable!
    const Vec3d u = raw[deepest].t1;
    const Vec3d v = raw[deepest].t2;
    static constexpr double kAngles[8][2] = {
        {1.0, 0.0}, {-1.0, 0.0}, {0.0, 1.0}, {0.0, -1.0},
        {0.7071, 0.7071}, {-0.7071, 0.7071}, {0.7071, -0.7071}, {-0.7071, -0.7071}
    };
    for (const auto& dir : kAngles) {
        if (selected.size() >= max_keep) break;
        const Vec3d axis = u * dir[0] + v * dir[1];
        std::size_t best_i = raw.size();
        double best_score = -std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < raw.size(); ++i) {
            if (kept[i]) continue;
            const double score = raw[i].point.dot(axis) + raw[i].depth * 2.0;
            if (score > best_score) {
                best_score = score;
                best_i = i;
            }
        }
        if (best_i < raw.size()) {
            kept[best_i] = 1;
            selected.push_back(raw[best_i]);
        }
    }

    // 3. Fill remaining slots by descending penetration depth.
    rest.clear();
    if (rest.capacity() < raw.size()) rest.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (!kept[i]) rest.push_back(i);
    }
    const std::size_t need_more = max_keep - selected.size();
    if (need_more < rest.size()) {
        std::nth_element(rest.begin(), rest.begin() + static_cast<std::ptrdiff_t>(need_more), rest.end(),
            [&](std::size_t ia, std::size_t ib) { return raw[ia].depth > raw[ib].depth; });
        rest.resize(need_more);
    }
    for (std::size_t idx : rest) {
        selected.push_back(raw[idx]);
    }
    raw.assign(selected.begin(), selected.end());
}

} // namespace

bool step_rigid6d_simulation(
    std::vector<RigidBodySlot6D>& bodies,
    const std::vector<PlayerActor6D>& players,
    const std::function<Voxel(Vec3)>& sample_terrain,
    double dt,
    std::vector<RigidStepImpact6D>* out_impacts)
{
    if (bodies.empty() || !std::isfinite(dt) || dt <= 0.0) return false;
    const double clamped_dt = std::min(dt, 0.05);
    constexpr int kVelocityIters = 10;
    constexpr int kPositionIters = 3;
    constexpr double kGravity = 98.0; // voxels / s^2 (9.8 m/s^2 at 10 vox/m)
    constexpr double kProxyRadius = 0.5;
    constexpr double kSlop = 0.012;

    const std::size_t nb = bodies.size();

    // Zero-allocation 2-way set-associative terrain probe cache across all substeps of this tick
    struct TerrainProbeSlot {
        Vec3 key{};
        std::uint32_t gen = 0u;
        Voxel val = air;
    };
    static constexpr std::size_t kTerrainSets = 4096u; // 8192 total entries (~256 KB in TLS)
    thread_local std::array<TerrainProbeSlot, kTerrainSets * 2u> tls_terrain_cache{};
    thread_local std::uint32_t tls_terrain_gen = 1u;
    ++tls_terrain_gen;
    if (tls_terrain_gen == 0u) {
        for (auto& slot : tls_terrain_cache) slot.gen = 0u;
        tls_terrain_gen = 1u;
    }
    const std::uint32_t cur_tgen = tls_terrain_gen;

    auto get_terrain = [&](Vec3 p) -> Voxel {
        if (!valid_voxel_position(p)) return stone;
        const std::uint64_t h =
            static_cast<std::uint64_t>(p.x) * 0x9E3779B97F4A7C15ull ^
            static_cast<std::uint64_t>(p.y) * 0xBF58476D1CE4E5B9ull ^
            static_cast<std::uint64_t>(p.z) * 0x94D049BB133111EBull;
        const std::size_t base = static_cast<std::size_t>((h ^ (h >> 29)) & (kTerrainSets - 1u)) * 2u;
        auto& s0 = tls_terrain_cache[base];
        if (s0.gen == cur_tgen && s0.key == p) return s0.val;
        auto& s1 = tls_terrain_cache[base + 1u];
        if (s1.gen == cur_tgen && s1.key == p) return s1.val;
        const Voxel v = sample_terrain(p);
        s1 = s0;
        s0.key = p;
        s0.gen = cur_tgen;
        s0.val = v;
        return v;
    };
    auto solid_terrain = [&](Vec3 p) -> bool {
        return is_solid_terrain_voxel(get_terrain(p));
    };
    auto hard_terrain = [&](Vec3 p) -> bool {
        const Voxel v = get_terrain(p);
        return is_solid_terrain_voxel(v) && !is_soft_crushable_voxel(v);
    };

    struct InitialPose {
        Vec3d pos;
        Quatd rot;
        bool sleeping;
    };
    std::vector<InitialPose> start_poses(nb);
    for (std::size_t i = 0; i < nb; ++i) {
        auto& st = *bodies[i].state;
        st.orient = st.orient.normalized();
        start_poses[i] = {st.com_pos, st.orient, st.sleeping};
    }

    // Track strongest impact & stressed cells per body across substeps
    std::vector<RigidStepImpact6D> best_impacts(nb);
    for (std::size_t i = 0; i < nb; ++i) best_impacts[i].body_id = bodies[i].id;
    auto record_stressed = [&](std::size_t bi, Vec3 lp) {
        auto& vec = best_impacts[bi].stressed_local_cells;
        if (vec.size() >= 64) return;
        if (std::find(vec.begin(), vec.end(), lp) == vec.end()) vec.push_back(lp);
    };

    // Wake sleeping bodies if terrain support disappeared or if a player walks into them!
    for (std::size_t i = 0; i < nb; ++i) {
        auto& st = *bodies[i].state;
        const auto& col = *bodies[i].collider;

        // Player interaction & wake check
        for (const auto& pl : players) {
            const Vec3d pl_center{pl.feet.x, pl.feet.y + pl.height * 0.5, pl.feet.z};
            const double reach = col.mass.bounding_radius + pl.height * 0.6 + 2.0;
            if ((st.com_pos - pl_center).norm_sq() > reach * reach) continue;

            const Mat3d rot = st.orient.to_mat3();
            for (const auto& pr : col.proxies) {
                if (pr.soft_canopy()) continue;
                const Vec3d wp = st.com_pos + rot.mul(pr.local_offset);
                const Vec3d closest{
                    std::clamp(wp.x, pl.feet.x - pl.half_width, pl.feet.x + pl.half_width),
                    std::clamp(wp.y, pl.feet.y, pl.feet.y + pl.height),
                    std::clamp(wp.z, pl.feet.z - pl.half_width, pl.feet.z + pl.half_width)
                };
                const Vec3d diff = wp - closest;
                const double dist = diff.norm();
                if (dist < kProxyRadius + 0.35) {
                    Vec3d push_n = (dist > 1e-6) ? (diff * (1.0 / dist))
                                                 : (st.com_pos - pl_center).normalized({1.0, 0.0, 0.0});
                    push_n.y = std::clamp(push_n.y, -0.15, 0.35);
                    push_n = push_n.normalized({1.0, 0.0, 0.0});

                    const Vec3d r_arm = wp - st.com_pos;
                    const Vec3d body_v_at = st.lin_vel + st.ang_vel.cross(r_arm);
                    Vec3d eff_pl_vel = pl.velocity;
                    const double pen = (kProxyRadius + 0.35) - dist;
                    if (pen > 0.02) {
                        eff_pl_vel += push_n * std::min(18.0, pen * 22.0);
                    }
                    const double rel_vn = (body_v_at - eff_pl_vel).dot(push_n);
                    if (rel_vn < 0.0) {
                        st.sleeping = false;
                        st.sleep_time = 0.0;
                        const Mat3d inv_i = col.mass.world_inv_inertia(rot);
                        const double inv_m_pl = 1.0 / std::max(10.0, pl.mass_kg);
                        const double ang_term = inv_i.mul(r_arm.cross(push_n)).cross(r_arm).dot(push_n);
                        const double k_eff = col.mass.inv_mass + inv_m_pl + ang_term;
                        if (k_eff > 1e-9) {
                            const double j = std::min(-(1.08) * rel_vn / k_eff, pl.mass_kg * 18.0);
                            const Vec3d imp = push_n * j;
                            st.lin_vel += imp * col.mass.inv_mass;
                            st.ang_vel += inv_i.mul(r_arm.cross(imp));
                        }
                    }
                }
            }
        }

        // Support check for sleeping bodies: only hard structural hull proxies can support a sleeping body!
        if (st.sleeping) {
            const Mat3d rot = st.orient.to_mat3();
            bool has_support = false;
            for (const auto& pr : col.proxies) {
                if (pr.soft_canopy()) continue;
                const Vec3d wp = st.com_pos + rot.mul(pr.local_offset);
                const Vec3 below{
                    static_cast<std::int64_t>(std::floor(wp.x)),
                    static_cast<std::int64_t>(std::floor(wp.y - kProxyRadius - 0.14)),
                    static_cast<std::int64_t>(std::floor(wp.z))
                };
                if (hard_terrain(below) || is_liquid_voxel(get_terrain(below))) { has_support = true; break; }
            }
            if (!has_support) {
                for (std::size_t j = 0; j < nb; ++j) {
                    if (j == i) continue;
                    const double rsum = col.mass.bounding_radius + bodies[j].collider->mass.bounding_radius + 0.5;
                    if ((st.com_pos - bodies[j].state->com_pos).norm_sq() <= rsum * rsum) {
                        has_support = true;
                        break;
                    }
                }
            }
            if (!has_support) {
                st.sleeping = false;
                st.sleep_time = 0.0;
            }
        }
    }

    bool any_awake_init = false;
    double max_surf_spd = 0.0;
    for (std::size_t i = 0; i < nb; ++i) {
        const auto& st = *bodies[i].state;
        if (!st.sleeping) {
            any_awake_init = true;
            const double spd = st.lin_vel.norm() + st.ang_vel.norm() * bodies[i].collider->mass.bounding_radius;
            if (spd > max_surf_spd) max_surf_spd = spd;
        }
    }
    if (!any_awake_init) {
        if (out_impacts) out_impacts->clear();
        return false;
    }

    const double max_disp_est = (max_surf_spd + kGravity * clamped_dt) * clamped_dt;
    const int min_substeps = (clamped_dt > 0.03) ? 3 : 2;
    const int num_substeps = std::clamp(static_cast<int>(std::ceil(max_disp_est / 0.36)), min_substeps, 8);
    const double sub_dt = clamped_dt / double(num_substeps);

    thread_local std::vector<Mat3d> rot_mats;
    thread_local std::vector<Mat3d> world_inv_i;
    thread_local std::vector<Vec3d> aabb_min, aabb_max;
    thread_local std::vector<std::uint8_t> body_near_water;
    thread_local std::vector<std::uint8_t> body_hard_contact;
    thread_local std::vector<ContactConstraint6D> contacts;
    thread_local std::vector<ContactConstraint6D> body_world_hard;
    thread_local std::vector<ContactConstraint6D> body_world_soft;
    thread_local std::vector<ContactConstraint6D> pair_raw;
    rot_mats.resize(nb);
    world_inv_i.resize(nb);
    aabb_min.resize(nb);
    aabb_max.resize(nb);
    body_near_water.assign(nb, 1u);
    body_hard_contact.assign(nb, 0u);
    contacts.clear();
    if (contacts.capacity() < nb * 12) contacts.reserve(nb * 12);
    if (body_world_hard.capacity() < 128) body_world_hard.reserve(128);
    if (body_world_soft.capacity() < 64) body_world_soft.reserve(64);
    if (pair_raw.capacity() < 128) pair_raw.reserve(128);

    for (int sub = 0; sub < num_substeps; ++sub) {
        bool any_awake = false;
        for (std::size_t i = 0; i < nb; ++i) {
            auto& st = *bodies[i].state;
            if (st.sleeping) continue;
            any_awake = true;

            // Semi-implicit Euler force integration: gravity + realistic aerodynamic drag
            st.lin_vel.y -= kGravity * sub_dt;
            const double lin_damp = std::max(0.0, 1.0 - 0.18 * sub_dt);
            const double ang_damp = std::max(0.0, 1.0 - 0.32 * sub_dt);
            st.lin_vel *= lin_damp;

            // Gyroscopic Precession torque: omega_dot = -I^-1 (omega x (I * omega))
            const Mat3d rot0 = st.orient.to_mat3();
            const Mat3d i_world = rot0 * bodies[i].collider->mass.inertia_local * rot0.transpose();
            const Mat3d inv_i0 = bodies[i].collider->mass.world_inv_inertia(rot0);
            const Vec3d gyro = inv_i0.mul(st.ang_vel.cross(i_world.mul(st.ang_vel)));
            st.ang_vel = (st.ang_vel - gyro * sub_dt) * ang_damp;

            // Archimedes buoyancy & hydrodynamic drag when proxies are submerged in water
            const auto& col = *bodies[i].collider;
            if (!col.proxies.empty() && body_near_water[i] != 0u) {
                std::size_t submerged = 0;
                bool saw_nearby_water = false;
                Vec3d buoy_center{};
                for (const auto& pr : col.proxies) {
                    const Vec3d wp = st.com_pos + rot0.mul(pr.local_offset);
                    const Vec3 wc{
                        static_cast<std::int64_t>(std::floor(wp.x)),
                        static_cast<std::int64_t>(std::floor(wp.y)),
                        static_cast<std::int64_t>(std::floor(wp.z))
                    };
                    if (is_liquid_voxel(get_terrain(wc))) {
                        ++submerged;
                        saw_nearby_water = true;
                        buoy_center += wp;
                    } else if (sub == 0 && !saw_nearby_water && is_liquid_voxel(get_terrain({wc.x, wc.y - 2, wc.z}))) {
                        saw_nearby_water = true;
                    }
                }
                if (sub == 0 && !saw_nearby_water) {
                    body_near_water[i] = 0u;
                }
                if (submerged > 0) {
                    const double sub_frac = double(submerged) / double(col.proxies.size());
                    buoy_center *= (1.0 / double(submerged));
                    // 1 voxel = 1 liter = 1.0 kg displaced water; total displaced mass = cells.size() * 1.0 kg * sub_frac
                    const double displaced_kg = double(bodies[i].cells->size()) * 1.0 * sub_frac;
                    const Vec3d f_buoy{0.0, displaced_kg * kGravity, 0.0};
                    st.lin_vel += f_buoy * (col.mass.inv_mass * sub_dt);
                    const Vec3d r_buoy = buoy_center - st.com_pos;
                    st.ang_vel += inv_i0.mul(r_buoy.cross(f_buoy * sub_dt));
                    // Hydrodynamic drag proportional to submerged fraction
                    st.lin_vel *= std::max(0.0, 1.0 - 2.6 * sub_frac * sub_dt);
                    st.ang_vel *= std::max(0.0, 1.0 - 3.2 * sub_frac * sub_dt);
                }
            }

            const double lv = st.lin_vel.norm();
            if (lv > RigidState6D::max_linear_speed) st.lin_vel *= (RigidState6D::max_linear_speed / lv);
            // Radius-scaled angular velocity cap prevents tall tree tips from exceeding ~85 vox/s and tunneling!
            const double max_omega = std::clamp(85.0 / std::max(3.5, col.mass.bounding_radius), 3.2, RigidState6D::max_angular_speed);
            const double av = st.ang_vel.norm();
            if (av > max_omega) st.ang_vel *= (max_omega / av);
        }
        if (!any_awake) break;

        for (std::size_t i = 0; i < nb; ++i) {
            const auto& st = *bodies[i].state;
            rot_mats[i] = st.orient.to_mat3();
            world_inv_i[i] = bodies[i].collider->mass.world_inv_inertia(rot_mats[i]);
            const double r = bodies[i].collider->mass.bounding_radius + 0.6;
            aabb_min[i] = {st.com_pos.x - r, st.com_pos.y - r, st.com_pos.z - r};
            aabb_max[i] = {st.com_pos.x + r, st.com_pos.y + r, st.com_pos.z + r};
        }

        contacts.clear();

        // 1. Body vs Voxel World narrowphase (with internal-edge seam filtering & soft canopy crush)
        for (std::size_t i = 0; i < nb; ++i) {
            auto& st = *bodies[i].state;
            if (st.sleeping) continue;
            const auto& col = *bodies[i].collider;
            body_world_hard.clear();
            body_world_soft.clear();

            for (const auto& pr : col.proxies) {
                const Vec3d wp = st.com_pos + rot_mats[i].mul(pr.local_offset);
                const std::int64_t x0 = static_cast<std::int64_t>(std::floor(wp.x - kProxyRadius));
                const std::int64_t x1 = static_cast<std::int64_t>(std::floor(wp.x + kProxyRadius));
                const std::int64_t y0 = static_cast<std::int64_t>(std::floor(wp.y - kProxyRadius));
                const std::int64_t y1 = static_cast<std::int64_t>(std::floor(wp.y + kProxyRadius));
                const std::int64_t z0 = static_cast<std::int64_t>(std::floor(wp.z - kProxyRadius));
                const std::int64_t z1 = static_cast<std::int64_t>(std::floor(wp.z + kProxyRadius));

                double best_cell_depth = 0.0;
                ContactConstraint6D best_cell_contact{};
                Vec3 best_tcell{};
                bool found_cell = false;

                for (std::int64_t cz = z0; cz <= z1; ++cz) {
                    for (std::int64_t cy = y0; cy <= y1; ++cy) {
                        for (std::int64_t cx = x0; cx <= x1; ++cx) {
                            const Vec3 tcell{cx, cy, cz};
                            const Voxel tv = get_terrain(tcell);
                            if (!is_solid_terrain_voxel(tv)) continue;
                            if (is_grain(tv)) {
                                const Voxel tm = material_of(tv);
                                // Airborne falling grains of ANY material and settled organic/wood-chip/leaf
                                // grains never block or bounce 6-DOF bodies; settled mineral ground grains
                                // resting on solid support cushion impacts inelastically (zero restitution).
                                if (is_foliage(tm) || is_wood_or_bark(tm) || tm == snow || tm == moss ||
                                    !is_solid_terrain_voxel(get_terrain({cx, cy - 1, cz}))) {
                                    continue;
                                }
                            }

                            const bool tv_soft = is_soft_crushable_voxel(tv);
                            const bool contact_soft = pr.soft_canopy() || tv_soft;

                            const Vec3d bmin{double(cx), double(cy), double(cz)};
                            const Vec3d bmax{double(cx + 1), double(cy + 1), double(cz + 1)};
                            const Vec3d closest{
                                std::clamp(wp.x, bmin.x, bmax.x),
                                std::clamp(wp.y, bmin.y, bmax.y),
                                std::clamp(wp.z, bmin.z, bmax.z)
                            };
                            const Vec3d diff = wp - closest;
                            const double dist = diff.norm();

                            Vec3d n{};
                            double depth = 0.0;
                            Vec3d cpoint = closest;

                            if (dist > 1e-7) {
                                if (dist >= kProxyRadius) continue;
                                n = diff * (1.0 / dist);
                                depth = kProxyRadius - dist;

                                // Eliminate internal voxel-grid seam normals between adjacent blocks!
                                Vec3d filtered = n;
                                auto seam_solid = [&](Vec3 nb_p) {
                                    return contact_soft ? solid_terrain(nb_p) : hard_terrain(nb_p);
                                };
                                if (filtered.x > 1e-4 && seam_solid({cx + 1, cy, cz})) filtered.x = 0.0;
                                else if (filtered.x < -1e-4 && seam_solid({cx - 1, cy, cz})) filtered.x = 0.0;
                                if (filtered.y > 1e-4 && seam_solid({cx, cy + 1, cz})) filtered.y = 0.0;
                                else if (filtered.y < -1e-4 && seam_solid({cx, cy - 1, cz})) filtered.y = 0.0;
                                if (filtered.z > 1e-4 && seam_solid({cx, cy, cz + 1})) filtered.z = 0.0;
                                else if (filtered.z < -1e-4 && seam_solid({cx, cy, cz - 1})) filtered.z = 0.0;

                                const double fn = filtered.norm();
                                if (fn <= 1e-6) continue;
                                if (std::abs(fn - 1.0) > 1e-4) {
                                    n = filtered * (1.0 / fn);
                                    depth *= n.dot(diff * (1.0 / dist));
                                    if (depth <= 1e-6) continue;
                                }
                            } else {
                                struct FaceEscape { Vec3 nb; Vec3d normal; double dist_to_face; };
                                const FaceEscape faces[6] = {
                                    {{cx, cy + 1, cz}, {0.0, 1.0, 0.0}, bmax.y - wp.y},
                                    {{cx, cy - 1, cz}, {0.0, -1.0, 0.0}, wp.y - bmin.y},
                                    {{cx + 1, cy, cz}, {1.0, 0.0, 0.0}, bmax.x - wp.x},
                                    {{cx - 1, cy, cz}, {-1.0, 0.0, 0.0}, wp.x - bmin.x},
                                    {{cx, cy, cz + 1}, {0.0, 0.0, 1.0}, bmax.z - wp.z},
                                    {{cx, cy, cz - 1}, {0.0, 0.0, -1.0}, wp.z - bmin.z}
                                };
                                double min_face = std::numeric_limits<double>::infinity();
                                Vec3d best_n{0.0, 1.0, 0.0};
                                for (const auto& f : faces) {
                                    const bool open_nb = contact_soft ? !solid_terrain(f.nb) : !hard_terrain(f.nb);
                                    if (open_nb && f.dist_to_face < min_face) {
                                        min_face = f.dist_to_face;
                                        best_n = f.normal;
                                    }
                                }
                                if (!std::isfinite(min_face)) {
                                    best_n = {0.0, 1.0, 0.0};
                                    min_face = bmax.y - wp.y;
                                }
                                n = best_n;
                                depth = std::min(1.5, min_face + kProxyRadius);
                                cpoint = wp + n * min_face;
                            }

                            // Prefer hard structural contacts over soft canopy contacts at the same proxy
                            const double eff_score = contact_soft ? (depth * 0.25) : (depth + 2.0);
                            const double prev_score = !found_cell ? -1.0
                                : (best_cell_contact.soft_canopy_contact ? (best_cell_depth * 0.25) : (best_cell_depth + 2.0));
                            if (eff_score > prev_score) {
                                double mu_a = 0.58, e_a = 0.16, mu_b = 0.64, e_b = 0.15;
                                material_surface_props(pr.material, mu_a, e_a);
                                material_surface_props(tv, mu_b, e_b);
                                best_cell_depth = depth;
                                best_cell_contact.a = static_cast<int>(i);
                                best_cell_contact.b = -1;
                                best_cell_contact.point = cpoint;
                                best_cell_contact.normal = n;
                                best_cell_contact.depth = depth;
                                best_cell_contact.friction = contact_soft ? 0.22 : std::sqrt(mu_a * mu_b);
                                best_cell_contact.restitution = (contact_soft || is_grain(tv)) ? 0.0 : std::max(e_a, e_b);
                                best_cell_contact.soft_canopy_contact = contact_soft;
                                best_cell_contact.max_jn = contact_soft
                                    ? (0.42 * kGravity * sub_dt)
                                    : std::numeric_limits<double>::infinity();
                                best_tcell = tcell;
                                found_cell = true;
                            }
                        }
                    }
                }

                if (found_cell) {
                    if (pr.soft_canopy() || pr.thin_limb() || best_cell_depth > 0.08) {
                        record_stressed(i, pr.cell);
                    }
                    const Vec3d r_a = best_cell_contact.point - st.com_pos;
                    const Vec3d v_at = st.lin_vel + st.ang_vel.cross(r_a);
                    const double vn = v_at.dot(best_cell_contact.normal);
                    if (-vn > best_impacts[i].normal_speed || (!best_impacts[i].hit_terrain && best_cell_depth > 0.02)) {
                        if (-vn > best_impacts[i].normal_speed) {
                            best_impacts[i].normal_speed = -vn;
                            best_impacts[i].impact_dir = v_at.normalized(-best_cell_contact.normal);
                        }
                        if (!best_cell_contact.soft_canopy_contact || !best_impacts[i].hit_terrain) {
                            best_impacts[i].contact_world = best_cell_contact.point;
                            best_impacts[i].hit_terrain = true;
                            best_impacts[i].hit_terrain_cell = best_tcell;
                        }
                    }
                    build_tangent_basis(best_cell_contact.normal, best_cell_contact.t1, best_cell_contact.t2);
                    if (best_cell_contact.soft_canopy_contact) body_world_soft.push_back(best_cell_contact);
                    else body_world_hard.push_back(best_cell_contact);
                }
            }

            select_representative_contacts(body_world_hard, 16);
            select_representative_contacts(body_world_soft, 6);
            contacts.insert(contacts.end(), body_world_hard.begin(), body_world_hard.end());
            contacts.insert(contacts.end(), body_world_soft.begin(), body_world_soft.end());
        }

        // 2. Body vs Body 3D narrowphase (Sweep-and-Prune along X + exact hull proxies vs rotated local dense voxel grids)
        thread_local std::vector<std::size_t> sap_order;
        sap_order.resize(nb);
        for (std::size_t k = 0; k < nb; ++k) sap_order[k] = k;
        std::sort(sap_order.begin(), sap_order.end(), [&](std::size_t lhs, std::size_t rhs) noexcept {
            return aabb_min[lhs].x < aabb_min[rhs].x;
        });
        for (std::size_t si = 0; si < nb; ++si) {
            const std::size_t u = sap_order[si];
            const double u_max_x = aabb_max[u].x;
            for (std::size_t sj = si + 1; sj < nb; ++sj) {
                const std::size_t v = sap_order[sj];
                if (aabb_min[v].x > u_max_x) break;
                const std::size_t i = std::min(u, v);
                const std::size_t j = std::max(u, v);
                if (bodies[i].state->sleeping && bodies[j].state->sleeping) continue;
                if (aabb_max[i].y < aabb_min[j].y || aabb_min[i].y > aabb_max[j].y ||
                    aabb_max[i].z < aabb_min[j].z || aabb_min[i].z > aabb_max[j].z) {
                    continue;
                }
                const double rsum = bodies[i].collider->mass.bounding_radius + bodies[j].collider->mass.bounding_radius + 1.2;
                if ((bodies[i].state->com_pos - bodies[j].state->com_pos).norm_sq() > rsum * rsum) continue;
                pair_raw.clear();

                auto test_one_way = [&](std::size_t probe_idx, std::size_t grid_idx, double sign_flip) {
                    const auto& st_p = *bodies[probe_idx].state;
                    const auto& st_g = *bodies[grid_idx].state;
                    const auto& col_p = *bodies[probe_idx].collider;
                    const auto& col_g = *bodies[grid_idx].collider;
                    const auto& cells_g = *bodies[grid_idx].cells;

                    for (const auto& pr : col_p.proxies) {
                        const Vec3d wp = st_p.com_pos + rot_mats[probe_idx].mul(pr.local_offset);
                        const Vec3d lg = st_g.local_com + rot_mats[grid_idx].mul_transpose(wp - st_g.com_pos);
                        const auto& gm = col_g.mass;
                        if (lg.x < gm.local_min.x - kProxyRadius || lg.x > gm.local_max.x + kProxyRadius ||
                            lg.y < gm.local_min.y - kProxyRadius || lg.y > gm.local_max.y + kProxyRadius ||
                            lg.z < gm.local_min.z - kProxyRadius || lg.z > gm.local_max.z + kProxyRadius) {
                            continue;
                        }

                        const std::int64_t lx0 = static_cast<std::int64_t>(std::floor(lg.x - kProxyRadius));
                        const std::int64_t lx1 = static_cast<std::int64_t>(std::floor(lg.x + kProxyRadius));
                        const std::int64_t ly0 = static_cast<std::int64_t>(std::floor(lg.y - kProxyRadius));
                        const std::int64_t ly1 = static_cast<std::int64_t>(std::floor(lg.y + kProxyRadius));
                        const std::int64_t lz0 = static_cast<std::int64_t>(std::floor(lg.z - kProxyRadius));
                        const std::int64_t lz1 = static_cast<std::int64_t>(std::floor(lg.z + kProxyRadius));

                        for (std::int64_t cz = lz0; cz <= lz1; ++cz) {
                            for (std::int64_t cy = ly0; cy <= ly1; ++cy) {
                                for (std::int64_t cx = lx0; cx <= lx1; ++cx) {
                                    const Voxel gmat = col_g.voxel_at({cx, cy, cz}, &cells_g);
                                    if (gmat == air) continue;

                                    const Vec3d closest_l{
                                        std::clamp(lg.x, double(cx), double(cx + 1)),
                                        std::clamp(lg.y, double(cy), double(cy + 1)),
                                        std::clamp(lg.z, double(cz), double(cz + 1))
                                    };
                                    const Vec3d diff_l = lg - closest_l;
                                    const double dist = diff_l.norm();
                                    Vec3d nl{};
                                    double depth = 0.0;
                                    if (dist > 1e-7) {
                                        if (dist >= kProxyRadius) continue;
                                        nl = diff_l * (1.0 / dist);
                                        depth = kProxyRadius - dist;
                                    } else {
                                        nl = (st_p.com_pos - st_g.com_pos).normalized({0.0, 1.0, 0.0});
                                        nl = rot_mats[grid_idx].mul_transpose(nl);
                                        depth = kProxyRadius;
                                    }

                                    const bool soft_pair = pr.soft_canopy() || is_soft_crushable_voxel(gmat);
                                    record_stressed(probe_idx, pr.cell);
                                    record_stressed(grid_idx, {cx, cy, cz});

                                    // World normal from B (j) toward A (i)
                                    const Vec3d nw = rot_mats[grid_idx].mul(nl) * sign_flip;
                                    const Vec3d cpw = st_g.com_pos + rot_mats[grid_idx].mul(closest_l - st_g.local_com);

                                    double mu_a = 0.58, e_a = 0.16, mu_b = 0.58, e_b = 0.16;
                                    material_surface_props(pr.material, mu_a, e_a);
                                    material_surface_props(gmat, mu_b, e_b);

                                    ContactConstraint6D c{};
                                    c.a = static_cast<int>(i);
                                    c.b = static_cast<int>(j);
                                    c.point = cpw;
                                    c.normal = nw.normalized({0.0, 1.0, 0.0});
                                    c.depth = depth;
                                    c.friction = soft_pair ? 0.22 : std::sqrt(mu_a * mu_b);
                                    c.restitution = soft_pair ? 0.0 : std::max(e_a, e_b);
                                    c.soft_canopy_contact = soft_pair;
                                    c.max_jn = soft_pair ? (0.45 * kGravity * sub_dt) : std::numeric_limits<double>::infinity();
                                    build_tangent_basis(c.normal, c.t1, c.t2);
                                    pair_raw.push_back(c);
                                }
                            }
                        }
                    }
                };

                test_one_way(i, j, 1.0);
                test_one_way(j, i, -1.0);

                if (!pair_raw.empty()) {
                    bodies[i].state->sleeping = false;
                    bodies[i].state->sleep_time = 0.0;
                    bodies[j].state->sleeping = false;
                    bodies[j].state->sleep_time = 0.0;
                    select_representative_contacts(pair_raw, 10);
                    for (const auto& pc : pair_raw) {
                        const auto& sa = *bodies[i].state;
                        const auto& sb = *bodies[j].state;
                        const Vec3d va = sa.lin_vel + sa.ang_vel.cross(pc.point - sa.com_pos);
                        const Vec3d vb = sb.lin_vel + sb.ang_vel.cross(pc.point - sb.com_pos);
                        const Vec3d vrel = va - vb;
                        const double closing = -vrel.dot(pc.normal);
                        if (closing > best_impacts[i].normal_speed) {
                            best_impacts[i].normal_speed = closing;
                            best_impacts[i].contact_world = pc.point;
                            best_impacts[i].impact_dir = vrel.normalized(-pc.normal);
                            best_impacts[i].hit_body = true;
                            best_impacts[i].other_body_id = bodies[j].id;
                        }
                        if (closing > best_impacts[j].normal_speed) {
                            best_impacts[j].normal_speed = closing;
                            best_impacts[j].contact_world = pc.point;
                            best_impacts[j].impact_dir = (-vrel).normalized(pc.normal);
                            best_impacts[j].hit_body = true;
                            best_impacts[j].other_body_id = bodies[i].id;
                        }
                    }
                    contacts.insert(contacts.end(), pair_raw.begin(), pair_raw.end());
                }
            }
        }

        // 2b. Inertia-free split-impulse positional projection (eliminates overlap without injecting velocity jitter!)
        for (int piter = 0; piter < kPositionIters && !contacts.empty(); ++piter) {
            bool any_corr = false;
            for (auto& c : contacts) {
                if (c.soft_canopy_contact || c.depth <= kSlop) continue;
                any_corr = true;
                const double corr_depth = std::min(0.28, (c.depth - kSlop) * 0.52);
                auto& sa = *bodies[c.a].state;
                const double inv_ma = bodies[c.a].collider->mass.inv_mass;
                const Mat3d& inv_ia = world_inv_i[c.a];
                const Vec3d ra = c.point - sa.com_pos;
                const Vec3d ra_x_n = ra.cross(c.normal);
                const Vec3d inv_ia_rn = inv_ia.mul(ra_x_n);

                RigidState6D* sb = (c.b >= 0) ? bodies[c.b].state : nullptr;
                const double inv_mb = sb ? bodies[c.b].collider->mass.inv_mass : 0.0;
                Vec3d rb_x_n{}, inv_ib_rn{};
                if (sb) {
                    const Vec3d rb = c.point - sb->com_pos;
                    rb_x_n = rb.cross(c.normal);
                    inv_ib_rn = world_inv_i[c.b].mul(rb_x_n);
                }

                double k = inv_ma + inv_mb + inv_ia_rn.dot(ra_x_n);
                if (sb) k += inv_ib_rn.dot(rb_x_n);
                if (k <= 1e-12) continue;

                const double p_mag = corr_depth / k;
                if (!sa.sleeping) {
                    sa.com_pos += c.normal * (p_mag * inv_ma);
                    sa.orient = sa.orient.integrate(inv_ia_rn * p_mag, 1.0);
                }
                if (sb && !sb->sleeping) {
                    sb->com_pos -= c.normal * (p_mag * inv_mb);
                    sb->orient = sb->orient.integrate(inv_ib_rn * (-p_mag), 1.0);
                }
                c.depth -= corr_depth;
            }
            if (!any_corr) break;
        }

        // 3. Precompute contact Jacobians, effective masses & velocity restitution bias
        for (auto& c : contacts) {
            const auto& sa = *bodies[c.a].state;
            const double inv_ma = bodies[c.a].collider->mass.inv_mass;
            const Mat3d& inv_ia = world_inv_i[c.a];
            const Vec3d ra = c.point - sa.com_pos;
            c.ra_x_n = ra.cross(c.normal);
            c.ra_x_t1 = ra.cross(c.t1);
            c.ra_x_t2 = ra.cross(c.t2);
            c.inv_ia_ra_n = inv_ia.mul(c.ra_x_n);
            c.inv_ia_ra_t1 = inv_ia.mul(c.ra_x_t1);
            c.inv_ia_ra_t2 = inv_ia.mul(c.ra_x_t2);

            double inv_mb = 0.0;
            Vec3d vb_at{};
            if (c.b >= 0) {
                const auto& sb = *bodies[c.b].state;
                inv_mb = bodies[c.b].collider->mass.inv_mass;
                const Mat3d& inv_ib = world_inv_i[c.b];
                const Vec3d rb = c.point - sb.com_pos;
                c.rb_x_n = rb.cross(c.normal);
                c.rb_x_t1 = rb.cross(c.t1);
                c.rb_x_t2 = rb.cross(c.t2);
                c.inv_ib_rb_n = inv_ib.mul(c.rb_x_n);
                c.inv_ib_rb_t1 = inv_ib.mul(c.rb_x_t1);
                c.inv_ib_rb_t2 = inv_ib.mul(c.rb_x_t2);
                vb_at = sb.lin_vel + sb.ang_vel.cross(rb);
            } else {
                c.rb_x_n = {}; c.rb_x_t1 = {}; c.rb_x_t2 = {};
                c.inv_ib_rb_n = {}; c.inv_ib_rb_t1 = {}; c.inv_ib_rb_t2 = {};
            }

            const double kn = inv_ma + inv_mb + c.inv_ia_ra_n.dot(c.ra_x_n) + ((c.b >= 0) ? c.inv_ib_rb_n.dot(c.rb_x_n) : 0.0);
            const double kt1 = inv_ma + inv_mb + c.inv_ia_ra_t1.dot(c.ra_x_t1) + ((c.b >= 0) ? c.inv_ib_rb_t1.dot(c.rb_x_t1) : 0.0);
            const double kt2 = inv_ma + inv_mb + c.inv_ia_ra_t2.dot(c.ra_x_t2) + ((c.b >= 0) ? c.inv_ib_rb_t2.dot(c.rb_x_t2) : 0.0);
            c.eff_n = (kn > 1e-12) ? (1.0 / kn) : 0.0;
            c.eff_t1 = (kt1 > 1e-12) ? (1.0 / kt1) : 0.0;
            c.eff_t2 = (kt2 > 1e-12) ? (1.0 / kt2) : 0.0;

            if (c.soft_canopy_contact) {
                c.bias = 0.0;
            } else {
                const Vec3d va_at = sa.lin_vel + sa.ang_vel.cross(ra);
                const double vn = (va_at - vb_at).dot(c.normal);
                const double bounce = (vn < -9.0) ? (-c.restitution * vn) : 0.0;
                // Keep velocity-level Baumgarte zero for shallow resting contacts (<= 0.045 vox)
                // so bodies never vibrate or seesaw endlessly on stair-stepped terrain!
                const double baumgarte = (c.depth > 0.045)
                    ? std::min(1.5, (0.14 / sub_dt) * (c.depth - 0.045))
                    : 0.0;
                c.bias = std::max(bounce, baumgarte);
            }
        }

        // 4. Fast Precomputed-Jacobian Projected Gauss-Seidel solver with isotropic 2D Coulomb friction cone
        for (int iter = 0; iter < kVelocityIters && !contacts.empty(); ++iter) {
            double max_delta = 0.0;
            for (auto& c : contacts) {
                auto& sa = *bodies[c.a].state;
                const double inv_ma = bodies[c.a].collider->mass.inv_mass;
                RigidState6D* sb = (c.b >= 0) ? bodies[c.b].state : nullptr;
                const double inv_mb = sb ? bodies[c.b].collider->mass.inv_mass : 0.0;

                // Normal non-penetration impulse using precomputed Jacobians
                Vec3d dv_lin = sa.lin_vel;
                if (sb) dv_lin -= sb->lin_vel;
                double vn = dv_lin.dot(c.normal) + sa.ang_vel.dot(c.ra_x_n);
                if (sb) vn -= sb->ang_vel.dot(c.rb_x_n);

                double djn = (-vn + c.bias) * c.eff_n;
                const double new_jn = std::clamp(c.jn + djn, 0.0, c.max_jn);
                djn = new_jn - c.jn;
                c.jn = new_jn;
                const double adn = std::abs(djn);
                if (adn > max_delta) max_delta = adn;
                if (adn > 1e-12) {
                    sa.lin_vel += c.normal * (djn * inv_ma);
                    sa.ang_vel += c.inv_ia_ra_n * djn;
                    if (sb) {
                        sb->lin_vel -= c.normal * (djn * inv_mb);
                        sb->ang_vel -= c.inv_ib_rb_n * djn;
                    }
                }

                // 2D Isotropic Coulomb Friction Cone
                Vec3d dv_t = sa.lin_vel;
                if (sb) dv_t -= sb->lin_vel;
                double vt1 = dv_t.dot(c.t1) + sa.ang_vel.dot(c.ra_x_t1);
                double vt2 = dv_t.dot(c.t2) + sa.ang_vel.dot(c.ra_x_t2);
                if (sb) {
                    vt1 -= sb->ang_vel.dot(c.rb_x_t1);
                    vt2 -= sb->ang_vel.dot(c.rb_x_t2);
                }

                double next_jt1 = c.jt1 - vt1 * c.eff_t1;
                double next_jt2 = c.jt2 - vt2 * c.eff_t2;
                const double max_jf = c.friction * c.jn;
                const double jf_len = std::hypot(next_jt1, next_jt2);
                if (jf_len > max_jf && jf_len > 1e-12) {
                    const double scale = max_jf / jf_len;
                    next_jt1 *= scale;
                    next_jt2 *= scale;
                }
                const double djt1 = next_jt1 - c.jt1;
                const double djt2 = next_jt2 - c.jt2;
                c.jt1 = next_jt1;
                c.jt2 = next_jt2;
                const double adt = std::max(std::abs(djt1), std::abs(djt2));
                if (adt > max_delta) max_delta = adt;
                if (adt > 1e-12) {
                    const Vec3d imp_t = c.t1 * djt1 + c.t2 * djt2;
                    sa.lin_vel += imp_t * inv_ma;
                    sa.ang_vel += c.inv_ia_ra_t1 * djt1 + c.inv_ia_ra_t2 * djt2;
                    if (sb) {
                        sb->lin_vel -= imp_t * inv_mb;
                        sb->ang_vel -= c.inv_ib_rb_t1 * djt1 + c.inv_ib_rb_t2 * djt2;
                    }
                }
            }
            if (iter >= 2 && max_delta < 1e-4) break;
        }

        // Accumulate total normal impulse & O(1) hard-contact count per body
        std::fill(body_hard_contact.begin(), body_hard_contact.end(), 0u);
        for (const auto& c : contacts) {
            if (c.jn > 0.0) {
                best_impacts[c.a].normal_impulse += c.jn;
                if (c.b >= 0) best_impacts[c.b].normal_impulse += c.jn;
                if (!c.soft_canopy_contact) {
                    if (body_hard_contact[static_cast<std::size_t>(c.a)] < 250u) ++body_hard_contact[static_cast<std::size_t>(c.a)];
                    if (c.b >= 0 && body_hard_contact[static_cast<std::size_t>(c.b)] < 250u) ++body_hard_contact[static_cast<std::size_t>(c.b)];
                }
            }
        }

        // 5. Symplectic pose integration + resting contact stiction
        for (std::size_t i = 0; i < nb; ++i) {
            auto& st = *bodies[i].state;
            if (st.sleeping) continue;

            const unsigned hc = body_hard_contact[i];
            if (hc != 0u) {
                const double multi_support = (hc >= 3u) ? 1.55 : 1.0;
                st.ang_vel *= std::max(0.0, 1.0 - 1.35 * multi_support * sub_dt);
                st.lin_vel *= std::max(0.0, 1.0 - 0.45 * multi_support * sub_dt);
                // Extra stiction damping when creeping slowly on stepped ground so thin branches settle cleanly
                const double r_eff = std::clamp(bodies[i].collider->mass.bounding_radius * 0.22, 1.0, 3.5);
                const double ang_tip = st.ang_vel.norm() * r_eff;
                const double lin_thr = (hc >= 3u) ? 5.2 : 3.24;
                const double ang_thr = (hc >= 3u) ? 1.05 : 0.55;
                if (st.lin_vel.norm_sq() < lin_thr && ang_tip < ang_thr) {
                    const double stic = std::max(0.0, 1.0 - ((hc >= 3u) ? 6.5 : 4.5) * sub_dt);
                    st.lin_vel *= stic;
                    st.ang_vel *= stic;
                }
            }

            st.com_pos += st.lin_vel * sub_dt;
            st.orient = st.orient.integrate(st.ang_vel, sub_dt);

            const double r_lim = bodies[i].collider->mass.bounding_radius + 2.0;
            const double max_xz = double(coordinate_limit) - r_lim;
            const double max_y = double(vertical_coordinate_limit) - r_lim;
            st.com_pos.x = std::clamp(st.com_pos.x, -max_xz, max_xz);
            st.com_pos.z = std::clamp(st.com_pos.z, -max_xz, max_xz);
            st.com_pos.y = std::clamp(st.com_pos.y, -max_y, max_y);
        }
    }

    // Sleep evaluation & movement detection (uses both instantaneous speed & actual tick displacement)
    bool any_moved = false;
    for (std::size_t i = 0; i < nb; ++i) {
        auto& st = *bodies[i].state;
        const double dp2 = (st.com_pos - start_poses[i].pos).norm_sq();
        const double qdot = std::abs(st.orient.w * start_poses[i].rot.w +
                                     st.orient.x * start_poses[i].rot.x +
                                     st.orient.y * start_poses[i].rot.y +
                                     st.orient.z * start_poses[i].rot.z);
        if (!st.sleeping) {
            const double r_eff = std::max(1.0, bodies[i].collider->mass.bounding_radius * 0.25);
            const double lin_spd = st.lin_vel.norm();
            const double ang_spd = st.ang_vel.norm() * r_eff;
            const double disp_spd = std::sqrt(dp2) / clamped_dt;
            const double rot_angle = 2.0 * std::acos(std::clamp(qdot, 0.0, 1.0));
            const double rot_spd = (rot_angle / clamped_dt) * r_eff;
            const bool quiet_vel = (lin_spd < 0.65 && ang_spd < 0.22);
            const bool quiet_grounded = (body_hard_contact[i] != 0u && disp_spd < 0.40 && rot_spd < 0.16 && lin_spd < 1.8);
            if (quiet_vel || quiet_grounded) {
                st.sleep_time += clamped_dt;
                if (st.sleep_time >= 0.38) {
                    st.sleeping = true;
                    st.lin_vel = {};
                    st.ang_vel = {};
                }
            } else {
                st.sleep_time = std::max(0.0, st.sleep_time - clamped_dt * 2.0);
            }
        }

        if (dp2 > 1e-10 || qdot < 0.9999995 || st.sleeping != start_poses[i].sleeping) {
            any_moved = true;
        }
    }

    if (out_impacts) {
        out_impacts->clear();
        for (auto& imp : best_impacts) {
            if (imp.normal_speed > 1.0 || imp.normal_impulse > 0.5 || !imp.stressed_local_cells.empty()) {
                out_impacts->push_back(std::move(imp));
            }
        }
    }
    return any_moved;
}

} // namespace voxgie
