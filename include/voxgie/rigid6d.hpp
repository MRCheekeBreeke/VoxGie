#pragma once
#include "voxgie/rigid_body.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

namespace voxgie {

struct Vec3d {
    double x = 0.0, y = 0.0, z = 0.0;

    constexpr Vec3d operator+(const Vec3d& o) const noexcept { return {x + o.x, y + o.y, z + o.z}; }
    constexpr Vec3d operator-(const Vec3d& o) const noexcept { return {x - o.x, y - o.y, z - o.z}; }
    constexpr Vec3d operator-() const noexcept { return {-x, -y, -z}; }
    constexpr Vec3d operator*(double s) const noexcept { return {x * s, y * s, z * s}; }
    constexpr Vec3d operator/(double s) const noexcept { return {x / s, y / s, z / s}; }
    constexpr Vec3d& operator+=(const Vec3d& o) noexcept { x += o.x; y += o.y; z += o.z; return *this; }
    constexpr Vec3d& operator-=(const Vec3d& o) noexcept { x -= o.x; y -= o.y; z -= o.z; return *this; }
    constexpr Vec3d& operator*=(double s) noexcept { x *= s; y *= s; z *= s; return *this; }
    bool operator==(const Vec3d&) const = default;

    constexpr double dot(const Vec3d& o) const noexcept { return x * o.x + y * o.y + z * o.z; }
    constexpr Vec3d cross(const Vec3d& o) const noexcept {
        return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x};
    }
    constexpr double norm_sq() const noexcept { return x * x + y * y + z * z; }
    double norm() const noexcept { return std::sqrt(norm_sq()); }
    bool finite() const noexcept { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z); }
    Vec3d normalized(Vec3d fallback = {0.0, 1.0, 0.0}) const noexcept {
        const double n = norm();
        return (n > 1e-12 && std::isfinite(n)) ? (*this * (1.0 / n)) : fallback;
    }
};

struct Mat3d {
    // Row-major 3x3 matrix: m[row][col]
    double m[3][3] = {{1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}};

    constexpr double operator()(int r, int c) const noexcept { return m[r][c]; }
    constexpr double& operator()(int r, int c) noexcept { return m[r][c]; }
    static constexpr Mat3d identity() noexcept { return Mat3d{}; }
    static constexpr Mat3d zero() noexcept {
        Mat3d r{};
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                r.m[i][j] = 0.0;
        return r;
    }

    constexpr Vec3d mul(const Vec3d& v) const noexcept {
        return {
            m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z,
            m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
            m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z
        };
    }
    constexpr Vec3d mul_transpose(const Vec3d& v) const noexcept {
        return {
            m[0][0] * v.x + m[1][0] * v.y + m[2][0] * v.z,
            m[0][1] * v.x + m[1][1] * v.y + m[2][1] * v.z,
            m[0][2] * v.x + m[1][2] * v.y + m[2][2] * v.z
        };
    }
    constexpr Mat3d transpose() const noexcept {
        Mat3d r{};
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                r.m[i][j] = m[j][i];
        return r;
    }
    constexpr Mat3d operator*(const Mat3d& b) const noexcept {
        Mat3d r = zero();
        for (int i = 0; i < 3; ++i)
            for (int k = 0; k < 3; ++k)
                for (int j = 0; j < 3; ++j)
                    r.m[i][j] += m[i][k] * b.m[k][j];
        return r;
    }
    Mat3d inverse_spd(double eps = 1e-9) const noexcept;
};

struct Quatd {
    double w = 1.0, x = 0.0, y = 0.0, z = 0.0;

    bool operator==(const Quatd&) const = default;
    bool finite() const noexcept {
        return std::isfinite(w) && std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
    }
    double norm_sq() const noexcept { return w * w + x * x + y * y + z * z; }
    double norm() const noexcept { return std::sqrt(norm_sq()); }

    Quatd normalized() const noexcept {
        const double n = norm();
        if (!(n > 1e-12) || !std::isfinite(n)) return {1.0, 0.0, 0.0, 0.0};
        const double inv = 1.0 / n;
        return {w * inv, x * inv, y * inv, z * inv};
    }
    constexpr Quatd conjugate() const noexcept { return {w, -x, -y, -z}; }
    constexpr Quatd operator*(const Quatd& b) const noexcept {
        return {
            w * b.w - x * b.x - y * b.y - z * b.z,
            w * b.x + x * b.w + y * b.z - z * b.y,
            w * b.y - x * b.z + y * b.w + z * b.x,
            w * b.z + x * b.y - y * b.x + z * b.w
        };
    }
    static Quatd from_axis_angle(Vec3d axis, double angle_rad) noexcept {
        const double len = axis.norm();
        if (len <= 1e-12 || !std::isfinite(angle_rad)) return {1.0, 0.0, 0.0, 0.0};
        const double half = 0.5 * angle_rad;
        const double s = std::sin(half) / len;
        return Quatd{std::cos(half), axis.x * s, axis.y * s, axis.z * s}.normalized();
    }
    Mat3d to_mat3() const noexcept {
        const Quatd q = normalized();
        const double xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
        const double xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
        const double wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
        Mat3d r{};
        r.m[0][0] = 1.0 - 2.0 * (yy + zz);
        r.m[0][1] = 2.0 * (xy - wz);
        r.m[0][2] = 2.0 * (xz + wy);
        r.m[1][0] = 2.0 * (xy + wz);
        r.m[1][1] = 1.0 - 2.0 * (xx + zz);
        r.m[1][2] = 2.0 * (yz - wx);
        r.m[2][0] = 2.0 * (xz - wy);
        r.m[2][1] = 2.0 * (yz + wx);
        r.m[2][2] = 1.0 - 2.0 * (xx + yy);
        return r;
    }
    Vec3d rotate(Vec3d v) const noexcept { return to_mat3().mul(v); }
    Vec3d rotate_inv(Vec3d v) const noexcept { return to_mat3().mul_transpose(v); }
    Vec3d inverse_rotate(Vec3d v) const noexcept { return rotate_inv(v); }

    Quatd integrate(Vec3d omega_world, double dt) const noexcept {
        const double mag = omega_world.norm();
        if (mag <= 1e-12 || dt <= 0.0) return normalized();
        const Quatd dq = from_axis_angle(omega_world, mag * dt);
        return (dq * (*this)).normalized();
    }
    static Quatd slerp(Quatd a, Quatd b, double t) noexcept;
};

// Full 6-DOF kinematic & dynamic state of a rigid voxel body.
// Local coordinates `lp` match VoxelBody::Cells directly (relative to body.origin()).
// World transform of any local point `p`: `com_pos + orient.rotate(p - local_com)`.
struct RigidState6D {
    Vec3d com_pos{};
    Vec3d local_com{};
    Quatd orient{1.0, 0.0, 0.0, 0.0};
    Vec3d lin_vel{};
    Vec3d ang_vel{};
    double sleep_time = 0.0;
    bool sleeping = false;

    static constexpr double max_linear_speed = 140.0;  // voxels/s (14 m/s)
    static constexpr double max_angular_speed = 24.0;  // rad/s

    bool valid() const noexcept;
    Vec3d local_to_world(Vec3d p_local) const noexcept {
        return com_pos + orient.rotate(p_local - local_com);
    }
    Vec3d world_to_local(Vec3d p_world) const noexcept {
        return local_com + orient.rotate_inv(p_world - com_pos);
    }
};

struct MassProps6D {
    double mass_kg = 1.0;
    double inv_mass = 1.0;
    Vec3d local_com{};
    Mat3d inertia_local{};
    Mat3d inv_inertia_local{};
    Vec3d local_min{};
    Vec3d local_max{};
    double bounding_radius = 1.0;
    double friction = 0.58;
    double restitution = 0.16;

    static MassProps6D compute(const VoxelBody::Cells& cells);

    Mat3d world_inv_inertia(const Mat3d& rot) const noexcept {
        return rot * inv_inertia_local * rot.transpose();
    }
};

struct HullProxy6D {
    static constexpr std::uint8_t kSoftCanopy = 1;
    static constexpr std::uint8_t kThinLimb = 2;

    Vec3 cell{};
    Vec3d local_offset{}; // (cell + 0.5) - local_com
    Voxel material = stone;
    std::uint8_t flags = 0;

    constexpr bool soft_canopy() const noexcept { return (flags & kSoftCanopy) != 0; }
    constexpr bool thin_limb() const noexcept { return (flags & kThinLimb) != 0; }
};

struct BodyCollider6D {
    MassProps6D mass;
    std::vector<HullProxy6D> proxies;
    std::vector<Vec3> interior_cells;
    std::vector<Vec3> boundary_cells;
    std::size_t surface_count = 0;

    // Dense O(1) local 3D voxel lookup table for fast narrowphase & neighborhood queries
    Vec3 grid_min{};
    int grid_sx = 0;
    int grid_sy = 0;
    int grid_sz = 0;
    std::vector<Voxel> dense_voxels;

    Voxel voxel_at(Vec3 p, const VoxelBody::Cells* fallback = nullptr) const noexcept {
        if (!dense_voxels.empty()) {
            const std::int64_t lx = p.x - grid_min.x;
            const std::int64_t ly = p.y - grid_min.y;
            const std::int64_t lz = p.z - grid_min.z;
            if (lx < 0 || lx >= grid_sx || ly < 0 || ly >= grid_sy || lz < 0 || lz >= grid_sz) return air;
            const std::size_t idx = (static_cast<std::size_t>(ly) * static_cast<std::size_t>(grid_sz) +
                                     static_cast<std::size_t>(lz)) * static_cast<std::size_t>(grid_sx) +
                                    static_cast<std::size_t>(lx);
            return dense_voxels[idx];
        }
        if (fallback) {
            auto it = fallback->find(p);
            return it != fallback->end() ? it->second : Voxel(air);
        }
        return Voxel(air);
    }

    static BodyCollider6D build(const VoxelBody::Cells& cells);
};

// Player collider capsule/box for two-way player-to-rigid-body interaction
struct PlayerActor6D {
    Vec3d feet{};
    Vec3d velocity{};
    double half_width = 3.0; // 0.6 m wide = [-3..+3] voxels
    double height = 18.0;    // 1.8 m tall = [0..18] voxels
    double mass_kg = 82.0;
};

struct RigidStepImpact6D {
    std::uint64_t body_id = 0;
    double normal_speed = 0.0;
    double normal_impulse = 0.0; // accumulated normal impulse (kg * vox/s)
    Vec3d contact_world{};
    Vec3d impact_dir{0.0, -1.0, 0.0};
    bool hit_terrain = false;
    Vec3 hit_terrain_cell{};
    bool hit_body = false;
    std::uint64_t other_body_id = 0;
    std::vector<Vec3> stressed_local_cells;
};

struct RigidBodySlot6D {
    std::uint64_t id = 0;
    const VoxelBody::Cells* cells = nullptr;
    const BodyCollider6D* collider = nullptr;
    RigidState6D* state = nullptr;
};

// Material surface coefficients (Coulomb friction mu, coefficient of restitution e)
void material_surface_props(Voxel m, double& friction, double& restitution) noexcept;

// Return the exact world-grid material cells only for a lattice-aligned pose.
// A rotated or shifted pose which cannot be represented without changing the
// geometry returns nullopt. This is not the conservative collision projection.
std::optional<std::vector<BodyCell>> exact_grid_cells_6d(
    const VoxelBody::Cells& cells,const RigidState6D& state);

// Conservative integer world cells overlapped by a 6-DOF oriented voxel body
std::vector<Vec3> compute_occupied_cells_6d(
    const VoxelBody::Cells& cells,
    const RigidState6D& state,
    const BodyCollider6D* collider = nullptr);

// Full 3D 6-DOF Sequential Impulse + Coulomb friction + Baumgarte multi-contact step
bool step_rigid6d_simulation(
    std::vector<RigidBodySlot6D>& bodies,
    const std::vector<PlayerActor6D>& players,
    const std::function<Voxel(Vec3)>& sample_terrain,
    double dt,
    std::vector<RigidStepImpact6D>* out_impacts = nullptr);

} // namespace voxgie
