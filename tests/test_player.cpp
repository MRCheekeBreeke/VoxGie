#include "voxgie/player.hpp"
#include "voxgie/player_model.hpp"
#include <cmath>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#define CHECK(x) do { if (!(x)) { std::cerr << "FAIL " << __LINE__ << " " << #x << '\n'; std::exit(1); } } while (0)
int main() {
    using namespace voxgie;
    auto floor=[](Vec3 p) { return p.y < 0; };
    CHECK(!player_collides({0,0,0},floor)); CHECK(player_collides({0,-0.1,0},floor));
    Player p; p.feet={0,10,0};
    for(int i=0;i<200;++i) move_player(p,0,0,0,0.016,floor);
    CHECK(p.feet.y>=-0.001 && p.feet.y<0.001);
    CHECK(player_jump(p,floor));
    double base=p.feet.y, peak=base;
    CHECK(!player_jump(p,floor)); // no double jump
    for(int i=0;i<150;++i) { move_player(p,0,0,0,0.016,floor); peak=std::max(peak,p.feet.y); }
    CHECK(peak>base+6 && peak<base+9); CHECK(p.feet.y<0.001);
    CHECK(player_jump(p,floor));
    p.feet={0,10,0};p.velocity_y=-5; CHECK(!player_jump(p,floor));
    p.feet={0,0,0};p.velocity_y=0;
    auto low_ceiling=[](Vec3 v) { return v.y<0 || v.y>=20; };
    CHECK(player_jump(p,low_ceiling));
    for(int i=0;i<100;++i) move_player(p,0,0,0,0.016,low_ceiling);
    CHECK(p.feet.y<0.001); CHECK(p.velocity_y==0);
    double y=p.feet.y; p.flying=true; CHECK(!player_jump(p,floor));
    for(int i=0;i<30;++i) move_player(p,0,0,1,0.016,floor);
    CHECK(p.feet.y>y+20); y=p.feet.y;
    for(int i=0;i<30;++i) move_player(p,0,0,-1,0.016,floor);
    CHECK(p.feet.y<y-20);
    auto wall=[](Vec3 v) { return v.y<0 || v.x>=5; };
    p.feet={0,0,0}; p.flying=false; p.velocity_y=0;
    for(int i=0;i<30;++i) move_player(p,1,0,0,0.016,wall);
    CHECK(p.feet.x<=2.001); // body has radius 3 voxels
    auto step=[](Vec3 v) { return v.y<0 || (v.x>=5 && v.y==0); };
    p.feet={0,0,0};p.velocity_y=0;
    for(int i=0;i<40;++i) move_player(p,0.5,0,0,0.016,step);
    CHECK(p.feet.x>5 && p.feet.y>=0.999);
    auto ceiling=[](Vec3 v) { return v.y<0 || v.y>=20; };
    p.feet={0,0,0};p.flying=true;
    for(int i=0;i<60;++i) move_player(p,0,0,1,0.016,ceiling);
    CHECK(p.feet.y<=2.001);

    // 64-bit world coordinate limit (±2^42 voxels) and invisible world-edge barrier:
    CHECK(world_chunks == (std::int64_t{1} << 39));
    CHECK(coordinate_limit == (std::int64_t{1} << 42));
    auto empty_world = [](Vec3) { return false; };
    const double barrier = static_cast<double>(player_coordinate_barrier);
    p.feet = {barrier - 8.0, 100.0, 0.0};
    p.flying = true;
    p.velocity_y = 0.0;
    for (int i = 0; i < 60; ++i) move_player(p, 1.0, 0.0, 0.0, 0.05, empty_world);
    CHECK(std::isfinite(p.feet.x) && p.feet.x <= barrier + 1e-6);
    CHECK(p.feet.x >= barrier - 4.0);
    // Moving back inward from the barrier works smoothly:
    for (int i = 0; i < 20; ++i) move_player(p, -1.0, 0.0, 0.0, 0.05, empty_world);
    CHECK(p.feet.x < barrier - 10.0);

    // Negative X/Z barrier + NaN/Inf sanitization:
    p.feet = {-barrier + 8.0, 100.0, -barrier + 8.0};
    for (int i = 0; i < 60; ++i) move_player(p, -1.0, -1.0, 0.0, 0.05, empty_world);
    CHECK(p.feet.x >= -barrier - 1e-6 && p.feet.z >= -barrier - 1e-6);
    p.feet = {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN(), -1e30};
    move_player(p, 0.0, 0.0, 0.0, 0.016, empty_world);
    CHECK(std::isfinite(p.feet.x) && std::isfinite(p.feet.y) && std::isfinite(p.feet.z));
    CHECK(std::abs(p.feet.x) <= barrier && std::abs(p.feet.z) <= barrier);

    // Anatomical 2.5cm micro-voxel human model & custom PNG skin loading:
    const auto def_skin = PlayerSkin::default_human();
    const auto model = PlayerVoxelModel::from_skin(def_skin);
    CHECK(!model.quads.empty() && model.quads.size() < 2000);

    // Ray into chest hits vibrant crimson-red T-shirt (R > 180, G < 90, B < 90):
    double dist = 0.0, nx = 0.0, ny = 0.0, nz = 0.0;
    std::uint32_t rgba = 0u;
    CHECK(model.trace_ray(0.0, 11.0, -12.0, 0.0, 0.0, 1.0, {0.0, 0.0, 0.0}, 50.0, dist, nx, ny, nz, rgba));
    CHECK((rgba & 0xFFu) > 180u && ((rgba >> 8) & 0xFFu) < 90u && ((rgba >> 16) & 0xFFu) < 90u);

    // Ray into jeans hits charcoal-black denim (R,G,B < 65):
    CHECK(model.trace_ray(-0.9, 5.0, -12.0, 0.0, 0.0, 1.0, {0.0, 0.0, 0.0}, 50.0, dist, nx, ny, nz, rgba));
    CHECK((rgba & 0xFFu) < 65u && ((rgba >> 8) & 0xFFu) < 65u && ((rgba >> 16) & 0xFFu) < 75u);

    // Ray between separated lower legs or outside narrowed waist misses (non-blocky human silhouette!):
    CHECK(!model.trace_ray(0.0, 3.0, -12.0, 0.0, 0.0, 1.0, {0.0, 0.0, 0.0}, 50.0, dist, nx, ny, nz, rgba));
    CHECK(!model.trace_ray(2.85, 16.0, -12.0, 0.0, 0.0, 1.0, {0.0, 0.0, 0.0}, 50.0, dist, nx, ny, nz, rgba));

    // Load a real PNG into PlayerSkin (e.g. from assets/materials/water.png) to verify PNG skin pipeline:
    const auto paths = AssetPaths::discover();
    if (!paths.assets_dir.empty() && std::filesystem::exists(paths.assets_dir / "materials" / "water.png")) {
        PlayerSkin custom = PlayerSkin::default_human();
        const auto old_rev = custom.revision;
        CHECK(custom.load_png(paths.assets_dir / "materials" / "water.png"));
        CHECK(custom.revision == old_rev + 1);
        const auto custom_model = PlayerVoxelModel::from_skin(custom);
        CHECK(!custom_model.quads.empty());
    }

    // Head yaw rotation sign verification: looking toward +X (yaw = +0.55 => look = (+sin, 0, +cos))
    // with body_yaw = 0 MUST rotate the front face of the head (local -Z) toward +X, never -X!
    {
        AvatarPose pose{};
        pose.oriented = true;
        pose.position = {0.0, 0.0, 0.0};
        pose.body_yaw = 0.0;
        pose.head_yaw_rel = 0.55;
        pose.head_pitch = 0.0;
        PlayerModelQuad face_q{};
        face_q.anim_group = 1u; // Head
        for (int vi = 0; vi < 4; ++vi) { face_q.p[vi][0] = 0.0f; face_q.p[vi][1] = 16.0f; face_q.p[vi][2] = -2.0f; }
        face_q.nx = 0.0f; face_q.ny = 0.0f; face_q.nz = -1.0f;
        const auto out_q = PlayerVoxelModel::transform_quad(face_q, pose, 0.0, 0.0, 0.0);
        CHECK(out_q.p[0][0] > 0.8f && out_q.nx > 0.4f && out_q.nz > 0.7f);
    }

    // Crouch & Swim poses lower head height appropriately:
    {
        double body_yaw = 0.0;
        const auto stand_pose  = evaluate_avatar_kinematics(1, {0, 0, 0}, 0.0, 0.0, 0.0, 0.0, true, 0.0, 0.0, body_yaw, 0.016, true, false, false);
        const auto crouch_pose = evaluate_avatar_kinematics(1, {0, 0, 0}, 0.0, 0.0, 0.0, 0.0, true, 0.0, 0.0, body_yaw, 0.016, true, true,  false);
        const auto swim_pose   = evaluate_avatar_kinematics(1, {0, 0, 0}, 0.0, 0.0, 12.0, 0.0, false, 1.0, 0.0, body_yaw, 0.016, true, false, true);
        CHECK(crouch_pose.crouch_amount > 0.9 && !crouch_pose.swimming);
        CHECK(swim_pose.swimming);
        PlayerModelQuad crown{};
        crown.anim_group = 1u; // Head
        for (int vi = 0; vi < 4; ++vi) { crown.p[vi][0] = 0.0f; crown.p[vi][1] = 18.0f; crown.p[vi][2] = 0.0f; }
        crown.nx = 0.0f; crown.ny = 1.0f; crown.nz = 0.0f;
        const float y_stand  = PlayerVoxelModel::transform_quad(crown, stand_pose, 0, 0, 0).p[0][1];
        const float y_crouch = PlayerVoxelModel::transform_quad(crown, crouch_pose, 0, 0, 0).p[0][1];
        const float y_swim   = PlayerVoxelModel::transform_quad(crown, swim_pose, 0, 0, 0).p[0][1];
        CHECK(y_crouch < y_stand - 1.5f);
        CHECK(y_swim < y_stand - 2.0f && swim_pose.right_arm_pitch > 0.4);
    }

    // Realistic client locomotion (`step_player_movement`): sprint > walk, sneak lowers eye & prevents ledge fall,
    // high-altitude freefall accelerates past -160 vox/s, and swimming buoys & hops onto shore!
    {
        auto no_water = [](Vec3) { return false; };
        Player walker{}, sprinter{};
        walker.feet = {0.0, 0.0, 0.0};
        sprinter.feet = {0.0, 0.0, 0.0};
        PlayerMoveInput walk_in{0.0, 1.0, false, false, false, false};
        PlayerMoveInput spr_in {0.0, 1.0, false, false, false, true};
        for (int i = 0; i < 60; ++i) {
            step_player_movement(walker, walk_in, 0.016, floor, no_water);
            step_player_movement(sprinter, spr_in, 0.016, floor, no_water);
        }
        CHECK(walker.feet.z > 20.0);
        CHECK(sprinter.feet.z > walker.feet.z * 1.45 && sprinter.sprinting);

        // Sneaking on a narrow pillar [x in -4..4, z in -4..4, y < 0] MUST NOT fall off the z=+4 edge!
        auto pillar = [](Vec3 cell) { return cell.y < 0 && std::abs(cell.x) <= 4 && std::abs(cell.z) <= 4; };
        Player sneaker{};
        sneaker.feet = {0.0, 0.0, 0.0};
        PlayerMoveInput sneak_in{0.0, 1.0, false, false, true, false};
        for (int i = 0; i < 120; ++i) {
            step_player_movement(sneaker, sneak_in, 0.016, pillar, no_water);
        }
        CHECK(sneaker.sneaking);
        CHECK(sneaker.eye_offset_y < 14.2);
        CHECK(sneaker.feet.y >= -0.01); // stayed safely on the ledge!

        // Accelerating high-altitude freefall reaches > 165 vox/s downward speed
        Player diver{};
        diver.feet = {0.0, 500.0, 0.0};
        PlayerMoveInput fall_in{};
        for (int i = 0; i < 120; ++i) {
            step_player_movement(diver, fall_in, 0.016, empty_world, no_water);
        }
        CHECK(diver.velocity_y < -165.0 && diver.velocity_y >= -265.0);

        // Buoyant water swimming rises toward surface and hops out onto shore bank
        auto pool_solid = [](Vec3 c) { return c.y < 0 || (c.z >= 10 && c.y <= 14); };
        auto pool_water = [](Vec3 c) { return c.y >= 0 && c.y <= 13 && c.z < 10; };
        Player swimmer{};
        swimmer.feet = {0.0, 1.0, 0.0};
        PlayerMoveInput swim_in{0.0, 1.0, false, true, false, false};
        bool saw_swim = false;
        for (int i = 0; i < 160; ++i) {
            step_player_movement(swimmer, swim_in, 0.016, pool_solid, pool_water);
            if (swimmer.swimming) saw_swim = true;
        }
        CHECK(saw_swim);
        CHECK(swimmer.feet.y >= 14.5 && swimmer.feet.z > 8.0); // climbed out onto the y=15 shore!

        // Smooth hill/staircase ascent (`step_smooth_y` eliminates 1-voxel camera staircase jolts):
        auto slope_solid = [](Vec3 c) {
            const std::int64_t step_h = (c.z > 0) ? (c.z / 3) : 0;
            return c.y < step_h;
        };
        Player climber{};
        climber.feet = {0.0, 0.0, 0.0};
        PlayerMoveInput climb_in{0.0, 1.0, false, false, false, true};
        double prev_smooth_eye_y = climber.feet.y + climber.step_smooth_y + climber.eye_offset_y;
        double max_frame_eye_jump = 0.0;
        for (int i = 0; i < 90; ++i) {
            step_player_movement(climber, climb_in, 0.016, slope_solid, no_water);
            const double cur_smooth_eye_y = climber.feet.y + climber.step_smooth_y + climber.eye_offset_y;
            max_frame_eye_jump = std::max(max_frame_eye_jump, std::abs(cur_smooth_eye_y - prev_smooth_eye_y));
            prev_smooth_eye_y = cur_smooth_eye_y;
        }
        CHECK(climber.feet.y >= 8.0);          // climbed multiple 1-voxel steps uphill
        CHECK(max_frame_eye_jump < 0.45);      // zero raw 1.0-voxel staircase snaps!

        // Full horizontal swimming pose: legs trail behind torso and arms sweep across stroke cycle:
        double sw_body_yaw = 0.0;
        const auto stroke_a = evaluate_avatar_kinematics(1, {0, 0, 0}, 0.0, 0.0, 27.0, 0.0, false, 1.4, 0.0, sw_body_yaw, 0.016, true, false, true);
        const auto stroke_b = evaluate_avatar_kinematics(1, {0, 0, 0}, 0.0, 0.0, 27.0, 0.0, false, 4.5, 0.0, sw_body_yaw, 0.016, true, false, true);
        CHECK(stroke_a.swim_amount > 0.95 && stroke_a.swim_body_pitch < -0.95);
        CHECK(std::abs(stroke_a.right_arm_pitch - stroke_b.right_arm_pitch) > 0.8);
        PlayerModelQuad r_boot_q{}, l_boot_q{};
        r_boot_q.anim_group = 4u; // RightLeg
        l_boot_q.anim_group = 5u; // LeftLeg
        for (int vi = 0; vi < 4; ++vi) {
            r_boot_q.p[vi][0] = -0.9f; r_boot_q.p[vi][1] = 0.5f; r_boot_q.p[vi][2] = 0.0f;
            l_boot_q.p[vi][0] =  0.9f; l_boot_q.p[vi][1] = 0.5f; l_boot_q.p[vi][2] = 0.0f;
        }
        const auto r_boot_sw = PlayerVoxelModel::transform_quad(r_boot_q, stroke_a, 0, 0, 0);
        const auto l_boot_sw = PlayerVoxelModel::transform_quad(l_boot_q, stroke_a, 0, 0, 0);
        // Facing +Z (yaw = 0) while swimming horizontally trails both boots behind origin (-Z) with active flutter kick!
        CHECK(r_boot_sw.p[0][2] < -5.5f && l_boot_sw.p[0][2] < -5.5f);
        CHECK(0.5f * (r_boot_sw.p[0][1] + l_boot_sw.p[0][1]) > 4.5f);
        CHECK(std::abs(r_boot_sw.p[0][1] - l_boot_sw.p[0][1]) > 3.0f);
    }

    std::cout << "Player tests passed\n";
}
