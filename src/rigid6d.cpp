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

void material_surface_props(Voxel m, double& friction, double& restitution) noexcept {
    m = material_of(m);
    switch (m) {
        case ice:
            friction = 0.06; restitution = 0.24; break;
        case snow:
            friction = 0.72; restitution = 0.03; break;
        case sand: case gravel: case silt:
            friction = 0.74; restitution = 0.04; break;
        case grass: case dirt: case podzol: case peat: case moss: case clay:
            friction = 0.64; restitution = 0.07; break;
        case oak_leaves: case spruce_leaves: case pine_leaves: case birch_leaves: case maple_leaves:
            friction = 0.68; restitution = 0.05; break;
        case oak_bark: case oak_wood: case spruce_bark: case spruce_wood:
        case pine_bark: case pine_wood: case birch_bark: case birch_wood:
        case maple_bark: case maple_wood:
            friction = 0.52; restitution = 0.22; break;
        case red_lamp: case green_lamp: case blue_lamp:
            friction = 0.42; restitution = 0.28; break;
        default: // stone, granite, basalt, limestone, sandstone, slate, terracotta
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

    static constexpr std::array<Vec3, 6> kDirs = {
        Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, -1, 0}, Vec3{0, 0, 1}, Vec3{0, 0, -1}
    };

    struct SurfCand {
        Vec3 p;
        Voxel mat;
        int adj_count;
    };
    std::vector<SurfCand> surface;
    surface.reserve(cells.size());

    for (const auto& [p, mat] : cells) {
        int adj = 0;
        for (const auto& d : kDirs) {
            if (cells.contains({p.x + d.x, p.y + d.y, p.z + d.z})) ++adj;
        }
        if (adj < 6) {
            surface.push_back({p, material_of(mat), adj});
        }
    }
    col.surface_count = surface.size();
    std::sort(surface.begin(), surface.end(), [](const SurfCand& a, const SurfCand& b) {
        if (a.p.y != b.p.y) return a.p.y < b.p.y;
        if (a.p.z != b.p.z) return a.p.z < b.p.z;
        return a.p.x < b.p.x;
    });

    constexpr std::size_t kMaxProxies = 256;
    auto make_proxy = [&](const SurfCand& s) -> HullProxy6D {
        const Vec3d center{double(s.p.x) + 0.5, double(s.p.y) + 0.5, double(s.p.z) + 0.5};
        return HullProxy6D{s.p, center - col.mass.local_com, s.mat};
    };

    if (surface.size() <= kMaxProxies) {
        col.proxies.reserve(surface.size());
        for (const auto& s : surface) col.proxies.push_back(make_proxy(s));
        return col;
    }

    std::vector<std::uint8_t> chosen(surface.size(), 0);
    col.proxies.reserve(kMaxProxies);

    // 1. Always include extremal hull vertices along all 26 3D directions so
    //    bounding corners, base rims, and outer branch tips are exact.
    for (int dx = -1; dx <= 1; ++dx) {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dz = -1; dz <= 1; ++dz) {
                if (dx == 0 && dy == 0 && dz == 0) continue;
                std::size_t best_idx = 0;
                double best_proj = -std::numeric_limits<double>::infinity();
                for (std::size_t i = 0; i < surface.size(); ++i) {
                    const double proj = double(surface[i].p.x * dx + surface[i].p.y * dy + surface[i].p.z * dz);
                    if (proj > best_proj) {
                        best_proj = proj;
                        best_idx = i;
                    }
                }
                if (!chosen[best_idx] && col.proxies.size() < kMaxProxies) {
                    chosen[best_idx] = 1;
                    col.proxies.push_back(make_proxy(surface[best_idx]));
                }
            }
        }
    }

    // 2. Prioritize sharp tips/edges (adj_count <= 2) evenly across the structure.
    std::vector<std::size_t> corners;
    for (std::size_t i = 0; i < surface.size(); ++i) {
        if (!chosen[i] && surface[i].adj_count <= 2) corners.push_back(i);
    }
    const std::size_t corner_budget = std::min<std::size_t>(corners.size(), 96);
    if (corner_budget > 0) {
        for (std::size_t k = 0; k < corner_budget && col.proxies.size() < kMaxProxies; ++k) {
            const std::size_t idx = corners[(k * corners.size()) / corner_budget];
            if (!chosen[idx]) {
                chosen[idx] = 1;
                col.proxies.push_back(make_proxy(surface[idx]));
            }
        }
    }

    // 3. Fill remaining slots uniformly across the sorted surface shell.
    const std::size_t rem = kMaxProxies - col.proxies.size();
    if (rem > 0) {
        for (std::size_t k = 0; k < rem; ++k) {
            std::size_t idx = (k * surface.size()) / rem;
            for (std::size_t step = 0; step < surface.size(); ++step) {
                const std::size_t probe = (idx + step) % surface.size();
                if (!chosen[probe]) {
                    chosen[probe] = 1;
                    col.proxies.push_back(make_proxy(surface[probe]));
                    break;
                }
            }
        }
    }
    return col;
}

std::vector<Vec3> compute_occupied_cells_6d(const VoxelBody::Cells& cells, const RigidState6D& state) {
    std::unordered_set<Vec3, Vec3Hash> seen;
    seen.reserve(cells.size() * 2 + 8);
    const Mat3d rot = state.orient.to_mat3();
    for (const auto& [p, _] : cells) {
        const Vec3d center_local{double(p.x) + 0.5, double(p.y) + 0.5, double(p.z) + 0.5};
        const Vec3d cw = state.com_pos + rot.mul(center_local - state.local_com);
        // Sample center + 8 octant sub-centers so tilted voxels never leave holes in occupancy
        seen.insert({static_cast<std::int64_t>(std::floor(cw.x)),
                     static_cast<std::int64_t>(std::floor(cw.y)),
                     static_cast<std::int64_t>(std::floor(cw.z))});
        for (double ox : {-0.32, 0.32}) {
            for (double oy : {-0.32, 0.32}) {
                for (double oz : {-0.32, 0.32}) {
                    const Vec3d q = cw + rot.mul({ox, oy, oz});
                    const Vec3 cell{
                        static_cast<std::int64_t>(std::floor(q.x)),
                        static_cast<std::int64_t>(std::floor(q.y)),
                        static_cast<std::int64_t>(std::floor(q.z))
                    };
                    if (valid_voxel_position(cell)) seen.insert(cell);
                }
            }
        }
    }
    std::vector<Vec3> out(seen.begin(), seen.end());
    return out;
}

namespace {

constexpr bool is_solid_terrain_voxel(Voxel v) noexcept {
    return v != air && v != water && !is_water(v);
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
    double depth = 0.0;
    double friction = 0.6;
    double restitution = 0.15;
    double bias = 0.0;
    double eff_n = 0.0, eff_t1 = 0.0, eff_t2 = 0.0;
    double jn = 0.0, jt1 = 0.0, jt2 = 0.0;
};

void select_representative_contacts(std::vector<ContactConstraint6D>& raw, std::size_t max_keep) {
    if (raw.size() <= max_keep) return;
    std::vector<std::uint8_t> kept(raw.size(), 0);
    std::vector<ContactConstraint6D> selected;
    selected.reserve(max_keep);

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
    std::vector<std::size_t> rest;
    rest.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (!kept[i]) rest.push_back(i);
    }
    std::sort(rest.begin(), rest.end(), [&](std::size_t ia, std::size_t ib) {
        return raw[ia].depth > raw[ib].depth;
    });
    for (std::size_t idx : rest) {
        if (selected.size() >= max_keep) break;
        selected.push_back(raw[idx]);
    }
    raw = std::move(selected);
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
    constexpr int kSubsteps = 8;
    constexpr int kVelocityIters = 10;
    constexpr int kPositionIters = 3;
    constexpr double kGravity = 98.0; // voxels / s^2 (9.8 m/s^2 at 10 vox/m)
    constexpr double kProxyRadius = 0.5;
    constexpr double kSlop = 0.012;
    constexpr double kBaumgarte = 0.20;

    const double sub_dt = clamped_dt / double(kSubsteps);
    const std::size_t nb = bodies.size();

    // Fast cached terrain sampler across all 8 substeps of this tick
    std::unordered_map<Vec3, Voxel, Vec3Hash> terrain_cache;
    terrain_cache.reserve(2048);
    auto get_terrain = [&](Vec3 p) -> Voxel {
        if (!valid_voxel_position(p)) return stone;
        auto it = terrain_cache.find(p);
        if (it != terrain_cache.end()) return it->second;
        const Voxel v = sample_terrain(p);
        terrain_cache.emplace(p, v);
        return v;
    };
    auto solid_terrain = [&](Vec3 p) -> bool {
        return is_solid_terrain_voxel(get_terrain(p));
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

    // Track strongest impact per body across substeps
    std::vector<RigidStepImpact6D> best_impacts(nb);
    for (std::size_t i = 0; i < nb; ++i) best_impacts[i].body_id = bodies[i].id;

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
                const Vec3d wp = st.com_pos + rot.mul(pr.local_offset);
                // Closest point on player box [feet.x-hw..+hw] x [feet.y..feet.y+h] x [feet.z-hw..+hw]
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
                    // Effective player push velocity: even gentle walking nudges objects out of overlap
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

        // Support check for sleeping bodies: if ground beneath was dug away, wake immediately!
        if (st.sleeping) {
            const Mat3d rot = st.orient.to_mat3();
            bool has_support = false;
            for (const auto& pr : col.proxies) {
                const Vec3d wp = st.com_pos + rot.mul(pr.local_offset);
                const Vec3 below{
                    static_cast<std::int64_t>(std::floor(wp.x)),
                    static_cast<std::int64_t>(std::floor(wp.y - kProxyRadius - 0.12)),
                    static_cast<std::int64_t>(std::floor(wp.z))
                };
                if (solid_terrain(below)) { has_support = true; break; }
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

    std::vector<Mat3d> rot_mats(nb);
    std::vector<Mat3d> world_inv_i(nb);
    std::vector<Vec3d> aabb_min(nb), aabb_max(nb);

    for (int sub = 0; sub < kSubsteps; ++sub) {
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

            const double lv = st.lin_vel.norm();
            if (lv > RigidState6D::max_linear_speed) st.lin_vel *= (RigidState6D::max_linear_speed / lv);
            const double av = st.ang_vel.norm();
            if (av > RigidState6D::max_angular_speed) st.ang_vel *= (RigidState6D::max_angular_speed / av);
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

        std::vector<ContactConstraint6D> contacts;
        contacts.reserve(nb * 12);

        // 1. Body vs Voxel World narrowphase (with internal-edge seam filtering)
        std::vector<ContactConstraint6D> body_world_raw;
        for (std::size_t i = 0; i < nb; ++i) {
            auto& st = *bodies[i].state;
            if (st.sleeping) continue;
            const auto& col = *bodies[i].collider;
            body_world_raw.clear();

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
                bool found_cell = false;

                for (std::int64_t cz = z0; cz <= z1; ++cz) {
                    for (std::int64_t cy = y0; cy <= y1; ++cy) {
                        for (std::int64_t cx = x0; cx <= x1; ++cx) {
                            const Vec3 tcell{cx, cy, cz};
                            const Voxel tv = get_terrain(tcell);
                            if (!is_solid_terrain_voxel(tv)) continue;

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

                                // Eliminate internal voxel-grid seam normals between adjacent solid blocks!
                                Vec3d filtered = n;
                                if (filtered.x > 1e-4 && solid_terrain({cx + 1, cy, cz})) filtered.x = 0.0;
                                else if (filtered.x < -1e-4 && solid_terrain({cx - 1, cy, cz})) filtered.x = 0.0;
                                if (filtered.y > 1e-4 && solid_terrain({cx, cy + 1, cz})) filtered.y = 0.0;
                                else if (filtered.y < -1e-4 && solid_terrain({cx, cy - 1, cz})) filtered.y = 0.0;
                                if (filtered.z > 1e-4 && solid_terrain({cx, cy, cz + 1})) filtered.z = 0.0;
                                else if (filtered.z < -1e-4 && solid_terrain({cx, cy, cz - 1})) filtered.z = 0.0;

                                const double fn = filtered.norm();
                                if (fn <= 1e-6) continue; // Completely internal shared edge/corner
                                if (std::abs(fn - 1.0) > 1e-4) {
                                    n = filtered * (1.0 / fn);
                                    // Project penetration onto the exposed face normal
                                    depth *= n.dot(diff * (1.0 / dist));
                                    if (depth <= 1e-6) continue;
                                }
                            } else {
                                // Proxy center is inside the terrain voxel: find nearest exposed face!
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
                                    if (!solid_terrain(f.nb) && f.dist_to_face < min_face) {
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

                            if (depth > best_cell_depth) {
                                double mu_a = 0.58, e_a = 0.16, mu_b = 0.64, e_b = 0.15;
                                material_surface_props(pr.material, mu_a, e_a);
                                material_surface_props(tv, mu_b, e_b);
                                best_cell_depth = depth;
                                best_cell_contact.a = static_cast<int>(i);
                                best_cell_contact.b = -1;
                                best_cell_contact.point = cpoint;
                                best_cell_contact.normal = n;
                                best_cell_contact.depth = depth;
                                best_cell_contact.friction = std::sqrt(mu_a * mu_b);
                                best_cell_contact.restitution = std::max(e_a, e_b);
                                found_cell = true;
                            }
                        }
                    }
                }

                if (found_cell) {
                    const Vec3d r_a = best_cell_contact.point - st.com_pos;
                    const double vn = (st.lin_vel + st.ang_vel.cross(r_a)).dot(best_cell_contact.normal);
                    if (-vn > best_impacts[i].normal_speed) {
                        best_impacts[i].normal_speed = -vn;
                        best_impacts[i].contact_world = best_cell_contact.point;
                        best_impacts[i].hit_terrain = true;
                    }
                    build_tangent_basis(best_cell_contact.normal, best_cell_contact.t1, best_cell_contact.t2);
                    body_world_raw.push_back(best_cell_contact);
                }
            }

            select_representative_contacts(body_world_raw, 16);
            contacts.insert(contacts.end(), body_world_raw.begin(), body_world_raw.end());
        }

        // 2. Body vs Body 3D narrowphase (exact hull proxies vs rotated local voxel hash maps)
        std::vector<ContactConstraint6D> pair_raw;
        for (std::size_t i = 0; i < nb; ++i) {
            for (std::size_t j = i + 1; j < nb; ++j) {
                if (bodies[i].state->sleeping && bodies[j].state->sleeping) continue;
                if (aabb_max[i].x < aabb_min[j].x || aabb_min[i].x > aabb_max[j].x ||
                    aabb_max[i].y < aabb_min[j].y || aabb_min[i].y > aabb_max[j].y ||
                    aabb_max[i].z < aabb_min[j].z || aabb_min[i].z > aabb_max[j].z) {
                    continue;
                }
                pair_raw.clear();

                auto test_one_way = [&](std::size_t probe_idx, std::size_t grid_idx, double sign_flip) {
                    const auto& st_p = *bodies[probe_idx].state;
                    const auto& st_g = *bodies[grid_idx].state;
                    const auto& col_p = *bodies[probe_idx].collider;
                    const auto& cells_g = *bodies[grid_idx].cells;

                    for (const auto& pr : col_p.proxies) {
                        const Vec3d wp = st_p.com_pos + rot_mats[probe_idx].mul(pr.local_offset);
                        const Vec3d lg = st_g.local_com + rot_mats[grid_idx].mul_transpose(wp - st_g.com_pos);
                        const auto& gm = bodies[grid_idx].collider->mass;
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
                                    auto git = cells_g.find({cx, cy, cz});
                                    if (git == cells_g.end()) continue;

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

                                    // World normal from B (j) toward A (i)
                                    const Vec3d nw = rot_mats[grid_idx].mul(nl) * sign_flip;
                                    const Vec3d cpw = st_g.com_pos + rot_mats[grid_idx].mul(closest_l - st_g.local_com);

                                    double mu_a = 0.58, e_a = 0.16, mu_b = 0.58, e_b = 0.16;
                                    material_surface_props(pr.material, mu_a, e_a);
                                    material_surface_props(git->second, mu_b, e_b);

                                    ContactConstraint6D c{};
                                    c.a = static_cast<int>(i);
                                    c.b = static_cast<int>(j);
                                    c.point = cpw;
                                    c.normal = nw.normalized({0.0, 1.0, 0.0});
                                    c.depth = depth;
                                    c.friction = std::sqrt(mu_a * mu_b);
                                    c.restitution = std::max(e_a, e_b);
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
                    select_representative_contacts(pair_raw, 8);
                    for (const auto& pc : pair_raw) {
                        const auto& sa = *bodies[i].state;
                        const auto& sb = *bodies[j].state;
                        const Vec3d vrel = (sa.lin_vel + sa.ang_vel.cross(pc.point - sa.com_pos)) -
                                           (sb.lin_vel + sb.ang_vel.cross(pc.point - sb.com_pos));
                        const double closing = -vrel.dot(pc.normal);
                        if (closing > best_impacts[i].normal_speed) {
                            best_impacts[i] = {bodies[i].id, closing, pc.point, false};
                        }
                        if (closing > best_impacts[j].normal_speed) {
                            best_impacts[j] = {bodies[j].id, closing, pc.point, false};
                        }
                    }
                    contacts.insert(contacts.end(), pair_raw.begin(), pair_raw.end());
                }
            }
        }

        // 2b. Immediate positional projection for any deep overlaps (> 0.20 vox) before velocity solve
        for (int piter = 0; piter < kPositionIters && !contacts.empty(); ++piter) {
            bool any_deep = false;
            for (auto& c : contacts) {
                if (c.depth <= 0.20) continue;
                any_deep = true;
                const double corr_depth = std::min(0.30, (c.depth - 0.20) * 0.45);
                auto& sa = *bodies[c.a].state;
                const double inv_ma = bodies[c.a].collider->mass.inv_mass;
                const Mat3d inv_ia = world_inv_i[c.a];
                const Vec3d ra = c.point - sa.com_pos;

                RigidState6D* sb = (c.b >= 0) ? bodies[c.b].state : nullptr;
                const double inv_mb = sb ? bodies[c.b].collider->mass.inv_mass : 0.0;
                const Mat3d inv_ib = sb ? world_inv_i[c.b] : Mat3d::zero();
                const Vec3d rb = sb ? (c.point - sb->com_pos) : Vec3d{};

                double k = inv_ma + inv_mb + inv_ia.mul(ra.cross(c.normal)).cross(ra).dot(c.normal);
                if (sb) k += inv_ib.mul(rb.cross(c.normal)).cross(rb).dot(c.normal);
                if (k <= 1e-12) continue;

                const Vec3d p_imp = c.normal * (corr_depth / k);
                if (!sa.sleeping) {
                    sa.com_pos += p_imp * inv_ma;
                    sa.orient = sa.orient.integrate(inv_ia.mul(ra.cross(p_imp)), 1.0);
                }
                if (sb && !sb->sleeping) {
                    sb->com_pos -= p_imp * inv_mb;
                    sb->orient = sb->orient.integrate(inv_ib.mul(rb.cross(-p_imp)), 1.0);
                }
                c.depth -= corr_depth;
            }
            if (!any_deep) break;
        }

        // 3. Precompute effective normal & tangent masses + restitution/Baumgarte bias
        for (auto& c : contacts) {
            const auto& sa = *bodies[c.a].state;
            const double inv_ma = bodies[c.a].collider->mass.inv_mass;
            const Mat3d& inv_ia = world_inv_i[c.a];
            const Vec3d ra = c.point - sa.com_pos;

            double inv_mb = 0.0;
            Mat3d inv_ib = Mat3d::zero();
            Vec3d rb{};
            Vec3d vb_at{};
            if (c.b >= 0) {
                const auto& sb = *bodies[c.b].state;
                inv_mb = bodies[c.b].collider->mass.inv_mass;
                inv_ib = world_inv_i[c.b];
                rb = c.point - sb.com_pos;
                vb_at = sb.lin_vel + sb.ang_vel.cross(rb);
            }

            auto eff_mass_along = [&](const Vec3d& axis) -> double {
                double k = inv_ma + inv_mb;
                k += inv_ia.mul(ra.cross(axis)).cross(ra).dot(axis);
                if (c.b >= 0) k += inv_ib.mul(rb.cross(axis)).cross(rb).dot(axis);
                return (k > 1e-12) ? (1.0 / k) : 0.0;
            };

            c.eff_n = eff_mass_along(c.normal);
            c.eff_t1 = eff_mass_along(c.t1);
            c.eff_t2 = eff_mass_along(c.t2);

            const Vec3d va_at = sa.lin_vel + sa.ang_vel.cross(ra);
            const double vn = (va_at - vb_at).dot(c.normal);
            const double bounce = (vn < -9.0) ? (-c.restitution * vn) : 0.0;
            const double baumgarte = (kBaumgarte / sub_dt) * std::max(0.0, c.depth - kSlop);
            c.bias = std::max(bounce, baumgarte);
        }

        // 4. Projected Gauss-Seidel (Sequential Impulse) solver with isotropic 2D Coulomb friction cone
        for (int iter = 0; iter < kVelocityIters; ++iter) {
            for (auto& c : contacts) {
                auto& sa = *bodies[c.a].state;
                const double inv_ma = bodies[c.a].collider->mass.inv_mass;
                const Mat3d& inv_ia = world_inv_i[c.a];
                const Vec3d ra = c.point - sa.com_pos;

                RigidState6D* sb = (c.b >= 0) ? bodies[c.b].state : nullptr;
                const double inv_mb = (c.b >= 0) ? bodies[c.b].collider->mass.inv_mass : 0.0;
                const Mat3d inv_ib = (c.b >= 0) ? world_inv_i[c.b] : Mat3d::zero();
                const Vec3d rb = sb ? (c.point - sb->com_pos) : Vec3d{};

                auto rel_vel = [&]() -> Vec3d {
                    const Vec3d va = sa.lin_vel + sa.ang_vel.cross(ra);
                    const Vec3d vb = sb ? (sb->lin_vel + sb->ang_vel.cross(rb)) : Vec3d{};
                    return va - vb;
                };
                auto apply_impulse = [&](const Vec3d& imp) {
                    sa.lin_vel += imp * inv_ma;
                    sa.ang_vel += inv_ia.mul(ra.cross(imp));
                    if (sb) {
                        sb->lin_vel -= imp * inv_mb;
                        sb->ang_vel -= inv_ib.mul(rb.cross(imp));
                    }
                };

                // Normal non-penetration impulse
                const double vn = rel_vel().dot(c.normal);
                double djn = (-vn + c.bias) * c.eff_n;
                const double new_jn = std::max(0.0, c.jn + djn);
                djn = new_jn - c.jn;
                c.jn = new_jn;
                if (std::abs(djn) > 1e-12) {
                    apply_impulse(c.normal * djn);
                }

                // 2D Isotropic Coulomb Friction Cone
                const Vec3d rv_t = rel_vel();
                const double vt1 = rv_t.dot(c.t1);
                const double vt2 = rv_t.dot(c.t2);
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
                if (std::abs(djt1) > 1e-12 || std::abs(djt2) > 1e-12) {
                    apply_impulse(c.t1 * djt1 + c.t2 * djt2);
                }
            }
        }

        // 5. Symplectic pose integration
        for (std::size_t i = 0; i < nb; ++i) {
            auto& st = *bodies[i].state;
            if (st.sleeping) continue;

            // Rolling & resting contact micro-damping when supported
            bool in_contact = false;
            for (const auto& c : contacts) {
                if ((c.a == int(i) || c.b == int(i)) && c.jn > 0.0) { in_contact = true; break; }
            }
            if (in_contact) {
                st.ang_vel *= std::max(0.0, 1.0 - 1.15 * sub_dt);
                st.lin_vel *= std::max(0.0, 1.0 - 0.35 * sub_dt);
            }

            st.com_pos += st.lin_vel * sub_dt;
            st.orient = st.orient.integrate(st.ang_vel, sub_dt);

            // Clamp inside valid world bounds
            const double r_lim = bodies[i].collider->mass.bounding_radius + 2.0;
            const double max_xz = double(coordinate_limit) - r_lim;
            const double max_y = double(vertical_coordinate_limit) - r_lim;
            st.com_pos.x = std::clamp(st.com_pos.x, -max_xz, max_xz);
            st.com_pos.z = std::clamp(st.com_pos.z, -max_xz, max_xz);
            st.com_pos.y = std::clamp(st.com_pos.y, -max_y, max_y);
        }
    }

    // Sleep evaluation & movement detection
    bool any_moved = false;
    for (std::size_t i = 0; i < nb; ++i) {
        auto& st = *bodies[i].state;
        if (!st.sleeping) {
            const double lin_spd = st.lin_vel.norm();
            const double ang_spd = st.ang_vel.norm() * std::max(1.0, bodies[i].collider->mass.bounding_radius * 0.25);
            if (lin_spd < 0.45 && ang_spd < 0.14) {
                st.sleep_time += clamped_dt;
                if (st.sleep_time >= 0.55) {
                    st.sleeping = true;
                    st.lin_vel = {};
                    st.ang_vel = {};
                }
            } else {
                st.sleep_time = 0.0;
            }
        }

        const double dp = (st.com_pos - start_poses[i].pos).norm_sq();
        const double qdot = std::abs(st.orient.w * start_poses[i].rot.w +
                                     st.orient.x * start_poses[i].rot.x +
                                     st.orient.y * start_poses[i].rot.y +
                                     st.orient.z * start_poses[i].rot.z);
        if (dp > 1e-10 || qdot < 0.9999995 || st.sleeping != start_poses[i].sleeping) {
            any_moved = true;
        }
    }

    if (out_impacts) {
        out_impacts->clear();
        for (const auto& imp : best_impacts) {
            if (imp.normal_speed > 1.0) out_impacts->push_back(imp);
        }
    }
    return any_moved;
}

} // namespace voxgie
