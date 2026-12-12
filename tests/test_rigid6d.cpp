#include "voxgie/rigid6d.hpp"
#include "voxgie/body_storage.hpp"
#include "voxgie/entity_interpolation.hpp"
#include "voxgie/entity_mesh.hpp"
#include "voxgie/entity_replica.hpp"
#include "voxgie/entity_stream.hpp"
#include "voxgie/player_interpolation.hpp"
#include "voxgie/player_model.hpp"
#include "voxgie/protocol.hpp"
#include "voxgie/scene.hpp"
#include "voxgie/water.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>

#define CHECK(x)                                                                 \
    do {                                                                         \
        if (!(x)) {                                                              \
            std::cerr << "FAIL " << __LINE__ << " " << #x << '\n';               \
            std::exit(1);                                                        \
        }                                                                        \
    } while (0)

using namespace voxgie;
namespace fs = std::filesystem;

int main() {
    const auto base_dir = fs::temp_directory_path() /
        ("voxgie-rigid6d-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(base_dir);

    // 1. 3D Mass Properties & Asymmetric 3x3 Inertia Tensor + SPD Inverse
    {
        VoxelBody::Cells l_shape;
        for (int x = 0; x < 6; ++x) l_shape[{x, 0, 0}] = oak_wood;
        for (int y = 1; y < 5; ++y) l_shape[{0, y, 0}] = oak_wood;
        for (int z = 1; z < 4; ++z) l_shape[{0, 4, z}] = stone;

        const MassProps6D mp = MassProps6D::compute(l_shape);
        CHECK(mp.mass_kg > 12.0 && mp.inv_mass > 0.0);
        CHECK(std::abs(mp.mass_kg * mp.inv_mass - 1.0) < 1e-12);
        CHECK(mp.local_com.x > 0.5 && mp.local_com.y > 0.5 && mp.local_com.z > 0.1);
        // Asymmetric 3D shape must produce non-zero off-diagonal products of inertia.
        CHECK(std::abs(mp.inertia_local(0, 1)) > 0.05 || std::abs(mp.inertia_local(1, 2)) > 0.05);
        const Mat3d ident = mp.inertia_local * mp.inv_inertia_local;
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) {
                CHECK(std::abs(ident(r, c) - (r == c ? 1.0 : 0.0)) < 1e-6);
            }
        }
    }

    // Grid conversion is exact and preserves material, or refuses conversion.
    {
        VoxelBody::Cells cells{{{0,0,0},oak_wood},{{1,0,0},stone},{{1,1,0},red_lamp}};
        RigidState6D st{};st.com_pos={10.5,20.5,30.5};st.local_com={0.5,0.5,0.5};
        auto projected=exact_grid_cells_6d(cells,st);CHECK(projected && projected->size()==cells.size());
        std::unordered_map<Vec3,Voxel,Vec3Hash> mapped;
        for(const auto& c:*projected)CHECK(mapped.emplace(c.position,c.material).second);
        CHECK(mapped.at({10,20,30})==oak_wood && mapped.at({11,20,30})==stone && mapped.at({11,21,30})==red_lamp);
        st.orient=Quatd::from_axis_angle({0,0,1},std::acos(-1.0)/2);
        projected=exact_grid_cells_6d(cells,st);CHECK(projected && projected->size()==cells.size());
        mapped.clear();for(const auto& c:*projected)CHECK(mapped.emplace(c.position,c.material).second);
        CHECK(mapped.at({10,20,30})==oak_wood && mapped.at({10,21,30})==stone && mapped.at({9,21,30})==red_lamp);
        st.orient=Quatd::from_axis_angle({0,0,1},0.2);CHECK(!exact_grid_cells_6d(cells,st));
        st.orient={1,0,0,0};st.com_pos.x+=0.2;CHECK(!exact_grid_cells_6d(cells,st));
        st.com_pos.x=double(coordinate_limit)-0.5;CHECK(!exact_grid_cells_6d(cells,st));
    }

    // 2. Full 6-DOF Ledge Toppling, Arbitrary-Angle Settling, VGO03 Persistence & Reload
    {
        const auto ledge_dir = base_dir / "ledge";
        fs::create_directories(ledge_dir);
        Quatd saved_orient{};
        Vec3d saved_com{};
        {
            World w;
            Storage s(ledge_dir);
            s.load(w);
            s.set_fast_io(true);
            std::string err;

            // Anchor platform to natural terrain bedrock so the floor/ledge is true grounded terrain!
            for (int y = 0; y <= 190; ++y) CHECK(s.set(w, {40, y, 0}, stone, err));
            for (int x = 34; x <= 62; ++x)
                for (int z = -10; z <= 10; ++z)
                    CHECK(s.set(w, {x, 190, z}, stone, err));
            for (int x = 40; x <= 42; ++x)
                for (int z = -3; z <= 3; ++z)
                    for (int y = 191; y <= 195; ++y)
                        CHECK(s.set(w, {x, y, z}, stone, err));
            // Diagonal ledge corner (supports only z <= -1 on x=43..44) so overhanging beam twists around BOTH X and Z!
            for (int x = 43; x <= 44; ++x)
                for (int z = -3; z <= -1; ++z)
                    for (int y = 191; y <= 195; ++y)
                        CHECK(s.set(w, {x, y, z}, stone, err));
            for (int x = 48; x <= 50; ++x)
                for (int z = 0; z <= 3; ++z)
                    for (int y = 191; y <= 192; ++y)
                        CHECK(s.set(w, {x, y, z}, stone, err));

            // Build a 3D overhanging L-beam held by a single support block at (40, 196, 0) connected to the ledge:
            // extends far out over the ledge (x=41..51, y=197..198) and asymmetrically in +Z so torque has multiple axes!
            CHECK(s.set(w, {40, 196, 0}, oak_wood, err));
            CHECK(s.set(w, {40, 197, 0}, oak_wood, err));
            for (int x = 41; x <= 51; ++x) {
                for (int z = -1; z <= 1; ++z) {
                    CHECK(s.set(w, {x, 197, z}, oak_wood, err));
                    CHECK(s.set(w, {x, 198, z}, oak_wood, err));
                }
            }
            for (int z = 2; z <= 4; ++z) {
                CHECK(s.set(w, {50, 197, z}, oak_wood, err));
                CHECK(s.set(w, {51, 197, z}, oak_wood, err));
            }

            Scene scene(w, s);
            scene.set_rigid6d_mode(true);
            CHECK(scene.break_blocks({40, 196, 0}, 0) == "OK 1\n");
            CHECK(scene.has_rigid6d());
            CHECK(scene.bodies().size() == 1);
            CHECK(scene.bodies()[0].rigid6d.has_value());

            bool saw_multi_axis_rotation = false;
            for (int step = 0; step < 220; ++step) {
                scene.tick(0.05, [](Vec3) { return false; });
                const auto& st = *scene.bodies()[0].rigid6d;
                const double tilt = 2.0 * std::acos(std::clamp(std::abs(st.orient.w), 0.0, 1.0));
                if (tilt > 0.15 && (std::abs(st.orient.x) > 0.01 || std::abs(st.orient.y) > 0.01) && std::abs(st.orient.z) > 0.05) {
                    saw_multi_axis_rotation = true;
                }
                if (st.sleeping && step > 30) break;
            }
            CHECK(saw_multi_axis_rotation);

            const auto& final_st = *scene.bodies()[0].rigid6d;
            CHECK(final_st.com_pos.finite() && final_st.orient.finite());
            // Must not tunnel through floor y=190, and must settle at a genuine non-orthogonal tilt!
            CHECK(final_st.com_pos.y > 191.2 && final_st.com_pos.y < 200.0);
            const double final_angle = 2.0 * std::acos(std::clamp(std::abs(final_st.orient.w), 0.0, 1.0));
            CHECK(final_angle > 0.12);
            // Not snapped to 0 or 90 degrees:
            CHECK(std::abs(final_angle - 1.57079632679) > 0.05);

            saved_orient = final_st.orient;
            saved_com = final_st.com_pos;
            s.set_fast_io(false);
            CHECK(scene.checkpoint(err));
            s.flush_durable();
        }
        // Reload from VGO03 on disk and verify exact 6-DOF pose preservation
        {
            World w2;
            Storage s2(ledge_dir);
            s2.load(w2);
            Scene scene2(w2, s2);
            CHECK(scene2.has_rigid6d());
            CHECK(scene2.bodies().size() == 1 && scene2.bodies()[0].rigid6d.has_value());
            const auto& reloaded = *scene2.bodies()[0].rigid6d;
            CHECK((reloaded.com_pos - saved_com).norm() < 1e-9);
            CHECK(std::abs(reloaded.orient.w - saved_orient.w) < 1e-9);
            CHECK(std::abs(reloaded.orient.x - saved_orient.x) < 1e-9);
            CHECK(std::abs(reloaded.orient.y - saved_orient.y) < 1e-9);
            CHECK(std::abs(reloaded.orient.z - saved_orient.z) < 1e-9);
        }
    }

    // 3. Body-to-Body 6-DOF Collision & Two-Way Player <-> 6-DOF Crate Interaction
    {
        const auto col_dir = base_dir / "collisions";
        fs::create_directories(col_dir);
        World w;
        Storage s(col_dir);
        s.load(w);
        s.set_fast_io(true);
        std::string err;
        for (int y = 0; y <= 190; ++y) CHECK(s.set(w, {0, y, 0}, stone, err));
        for (int x = -20; x <= 25; ++x)
            for (int z = -20; z <= 20; ++z)
                CHECK(s.set(w, {x, 190, z}, stone, err));

        // Crate A supported at (0, 191, 0) under x=0..3, y=192..194, z=0..3 (48 oak_wood voxels > 32 grain threshold)
        CHECK(s.set(w, {0, 191, 0}, oak_wood, err));
        for (int x = 0; x < 4; ++x)
            for (int y = 192; y < 195; ++y)
                for (int z = 0; z < 4; ++z)
                    CHECK(s.set(w, {x, y, z}, oak_wood, err));

        // Grounded 2x2 stone pillar at x=5..6, z=0..1, y=191..205 + single stone cap (5, 206, 0)
        // holding Crate B (x=2..5, y=207..209, z=0..3) so Crate B tips off the pillar and crashes onto Crate A!
        for (int y = 191; y <= 205; ++y)
            for (int z = 0; z <= 1; ++z)
                for (int x = 5; x <= 6; ++x)
                    CHECK(s.set(w, {x, y, z}, stone, err));
        CHECK(s.set(w, {5, 206, 0}, stone, err));
        for (int x = 2; x < 6; ++x)
            for (int y = 207; y < 210; ++y)
                for (int z = 0; z < 4; ++z)
                    CHECK(s.set(w, {x, y, z}, oak_wood, err));

        Scene scene(w, s);
        scene.set_rigid6d_mode(true);
        CHECK(scene.break_blocks({0, 191, 0}, 0, false) == "OK 1\n");
        CHECK(scene.bodies().size() >= 1);
        const double crate_a_initial_x = scene.bodies()[0].rigid6d->com_pos.x;
        if (scene.bodies().size() == 1) {
            CHECK(scene.break_blocks({5, 206, 0}, 0, false) == "OK 1\n");
        }
        CHECK(scene.bodies().size() == 2);
        bool crate_a_pushed = false;
        for (int i = 0; i < 80; ++i) {
            scene.tick(0.05, [](Vec3) { return false; });
            if (std::abs(scene.bodies()[0].rigid6d->com_pos.x - crate_a_initial_x) > 0.15) {
                crate_a_pushed = true;
            }
        }
        CHECK(crate_a_pushed);

        // Now push Crate A horizontally with a moving PlayerActor6D!
        const double before_push_x = scene.bodies()[0].rigid6d->com_pos.x;
        const double crate_z = scene.bodies()[0].rigid6d->com_pos.z;
        for (int i = 0; i < 25; ++i) {
            const double px = (before_push_x - 3.6) + i * 0.28;
            scene.set_player_actors({{{px, 191.0, crate_z}, {12.0, 0.0, 0.0}, 3.0, 18.0}});
            scene.tick(0.05, [](Vec3) { return false; });
        }
        CHECK(scene.bodies()[0].rigid6d->com_pos.x > before_push_x + 0.35);
    }

    // 4. Aggressive Granular (`grain`) Crumbling & Zero-Freeze Tree Felling
    {
        const auto tree_dir = base_dir / "tree";
        fs::create_directories(tree_dir);
        World w;
        Storage s(tree_dir);
        s.load(w);
        s.set_fast_io(true);
        std::string err;

        for (int y = 0; y <= 190; ++y) CHECK(s.set(w, {-10, y, 0}, stone, err));
        for (int x = -24; x <= 24; ++x)
            for (int z = -24; z <= 24; ++z)
                CHECK(s.set(w, {x, 190, z}, grass, err));

        // Build a realistic thick tree trunk (3x3x14 = 126 wood voxels) + thin twigs + ~450 canopy leaves
        // plus an off-center branch weight on +X so the felled tree tips over onto the ground!
        for (int y = 191; y <= 204; ++y)
            for (int x = -1; x <= 1; ++x)
                for (int z = -1; z <= 1; ++z)
                    CHECK(s.set(w, {x, y, z}, oak_wood, err));
        // Heavy +X bough so trunk topples sideways when undercut
        for (int x = 2; x <= 7; ++x)
            for (int z = -1; z <= 1; ++z)
                CHECK(s.set(w, {x, 202, z}, oak_wood, err));
        // Canopy leaves around top + detached small twig cluster that will sever on chop
        for (int y = 203; y <= 208; ++y)
            for (int x = -5; x <= 8; ++x)
                for (int z = -5; z <= 5; ++z)
                    if (w.get({x, y, z}) == air && (x * x + z * z <= 28))
                        CHECK(s.set(w, {x, y, z}, oak_leaves, err));
        // Small 6-voxel splinter branch attached only near base cut zone
        for (int x = -4; x <= -2; ++x) {
            CHECK(s.set(w, {x, 192, 0}, oak_wood, err));
            CHECK(s.set(w, {x, 192, 1}, oak_wood, err));
        }

        Scene scene(w, s);
        scene.set_rigid6d_mode(true);

        const auto t0 = std::chrono::steady_clock::now();
        // Chop base with radius 2: severs trunk, small 6-voxel wood branch, and lower leaves!
        const auto break_resp = scene.break_blocks({0, 191, 0}, 2);
        CHECK(break_resp.starts_with("OK "));
        const auto chop_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        // Must execute without any 2-second disk/fragmentation freeze (allow shared CI runner I/O jitter)!
        CHECK(chop_ms < 1000.0);

        // Only the main structural trunk is a rigid 6-DOF body; small wood chips & loose leaves became grains!
        CHECK(scene.bodies().size() == 1);
        CHECK(scene.bodies()[0].rigid6d.has_value());
        CHECK(!w.grains().empty());

        const std::size_t initial_trunk_cells = scene.bodies()[0].body.cells().size();
        for (int i = 0; i < 140; ++i) {
            scene.tick(0.05, [](Vec3) { return false; });
        }
        // As the trunk topples and hits the ground, canopy leaves shatter into grains!
        CHECK(scene.bodies()[0].body.cells().size() <= initial_trunk_cells);
        const double trunk_tilt = 2.0 * std::acos(std::clamp(std::abs(scene.bodies()[0].rigid6d->orient.w), 0.0, 1.0));
        CHECK(trunk_tilt > 0.35);
    }

    // 5. Client v12 EntityStream (2048-cell pages + seamless fallback_ready) + EntityInterpolation (SLERP) + 6-DOF Raycast
    {
        EntityStream stream(EntityProtocolMode::v12_rigid6d);

        const Quatd q0 = Quatd::from_axis_angle({0.3, 0.8, 0.5}, 0.55);
        const Quatd q1 = Quatd::from_axis_angle({0.3, 0.8, 0.5}, 1.05);
        std::ostringstream list1;
        list1 << std::setprecision(12)
              << "OK 1 77 1 10.0 25.0 -4.0 1.5 1.5 1.5 "
              << q0.w << ' ' << q0.x << ' ' << q0.y << ' ' << q0.z
              << " 1.0 -2.0 0.5 0.1 0.4 -0.2 300";
        CHECK(stream.apply_list(list1.str()));
        auto req = stream.next_page();
        CHECK(req.has_value() && *req == "ENTITY_PAGE 77 1 0 2048");

        // Deliver all 300 cells in ONE single page (>128 old limit!)
        std::ostringstream page1;
        page1 << "OK 77 1 0 300 300";
        std::vector<BodyCell> raw_cells;
        for (int i = 0; i < 300; ++i) {
            const int x = i % 10, y = (i / 10) % 6, z = i / 60;
            page1 << ' ' << x << ' ' << y << ' ' << z << " 7";
            raw_cells.push_back({{x, y, z}, oak_wood});
        }
        CHECK(stream.apply_page(page1.str()));
        CHECK(stream.complete());
        CHECK(stream.snapshot().size() == 1 && stream.snapshot()[0]->pose6d().has_value());

        // Advance to revision 2 (e.g. leaves shed or player chipped a block):
        // snapshot() MUST remain populated via fallback_ready using revision 1's geometry with live 6D pose!
        std::ostringstream list2;
        list2 << std::setprecision(12)
              << "OK 1 77 2 10.2 24.6 -3.9 1.4 1.5 1.5 "
              << q1.w << ' ' << q1.x << ' ' << q1.y << ' ' << q1.z
              << " 1.0 -2.5 0.5 0.1 0.4 -0.2 295";
        CHECK(stream.apply_list(list2.str()));
        CHECK(!stream.complete());
        CHECK(stream.snapshot().size() == 1 && stream.snapshot()[0]->pose6d().has_value());

        // Test 6-DOF SLERP interpolation + tilted raycast & occupancy
        EntityInterpolation interp;
        EntityInterpolation::Snapshot snap0 = stream.snapshot();
        (void)interp.sample(snap0, 1.05);

        EntityPose6D target_pose = *snap0[0]->pose6d();
        target_pose.com_pos = {12.0, 22.0, -3.0};
        target_pose.orient = Quatd::from_axis_angle({0.0, 0.0, 1.0}, 1.25);
        auto rep1_opt = EntityReplica::create_6d(77, 2, target_pose, raw_cells);
        CHECK(rep1_opt.has_value());
        auto rep1 = std::make_shared<const EntityReplica>(std::move(*rep1_opt));
        EntityInterpolation::Snapshot snap1{rep1};
        const auto mid = interp.sample(snap1, 1.075);
        CHECK(mid.size() == 1 && mid[0]->pose6d().has_value());
        CHECK(mid[0]->pose6d()->com_pos.x > 10.2 && mid[0]->pose6d()->com_pos.x < 12.0);

        // Raycast directly against a tilted cell of `rep1` from outside along tilted local normal!
        const EntityPoint cell_center = rep1->world_point({0.5, 0.5, 0.5});
        const EntityPoint out_dir = rep1->world_direction({0.0, 0.0, -1.0});
        const EntityPoint ray_orig{
            cell_center.x + out_dir.x * 4.0,
            cell_center.y + out_dir.y * 4.0,
            cell_center.z + out_dir.z * 4.0
        };
        const EntityPoint ray_dir{-out_dir.x, -out_dir.y, -out_dir.z};
        const auto rhit = rep1->trace(ray_orig, ray_dir, 10.0);
        CHECK(rhit.has_value());
        CHECK(rhit->local_cell == (Vec3{0, 0, 0}));
        CHECK(rep1->intersects_cell({
            static_cast<std::int64_t>(std::floor(cell_center.x)),
            static_cast<std::int64_t>(std::floor(cell_center.y)),
            static_cast<std::int64_t>(std::floor(cell_center.z))
        }));
    }

    // 6. Articulated PlayerVoxelModel Kinematics, Quad Transform, Raycast & 50 Hz PlayerInterpolation
    {
        double body_yaw = 0.0;
        // Player looking 0.5 rad right & 0.35 rad up while walking & swinging right arm
        const AvatarPose pose = evaluate_avatar_kinematics(
            7, {10.0, 40.0, 20.0}, 0.5, 0.35, 28.0, 0.0, true, 1.2, 0.45, body_yaw, 0.02, true
        );
        CHECK(pose.oriented);
        CHECK(std::abs(pose.head_pitch - 0.35) < 1e-6);
        CHECK(std::abs(pose.body_yaw + pose.head_yaw_rel - 0.5) < 1e-6);
        CHECK(std::abs(pose.right_leg_pitch) > 0.25 && std::abs(pose.left_leg_pitch) > 0.25);
        CHECK(pose.right_leg_pitch * pose.left_leg_pitch < 0.0); // counter-phase walk stride
        // Mining/placing swing lifts right arm noticeably forward/up!
        CHECK(pose.right_arm_pitch > 0.6);

        const auto model = active_player_voxel_model();
        CHECK(model && !model->quads.empty());
        // Verify raycast hits the posed player's rotated head around y = 40 + 16.2 = 56.2
        double hit_t = 0.0, hnx = 0.0, hny = 0.0, hnz = 0.0;
        std::uint32_t hit_rgba = 0;
        CHECK(model->trace_posed_ray(10.0, 56.2, 10.0, 0.0, 0.0, 1.0, pose, 25.0, hit_t, hnx, hny, hnz, hit_rgba));
        CHECK(hit_t > 5.0 && hit_t < 15.0 && hit_rgba != 0);

        // Verify 10-token v12 STATE parsing & 50 Hz smooth avatar sampling
        std::vector<RemotePlayer> parsed;
        CHECK(parse_player_state(
            "OK 1 42 12.000000 40.000000 30.000000 0.800000 -0.250000 20.000000 0.000000 15.000000 " +
                std::to_string(avatar_flag_grounded | avatar_flag_swing | avatar_flag_oriented),
            999, parsed
        ));
        CHECK(parsed.size() == 1 && parsed[0].has_pose && parsed[0].id == 42);

        PlayerInterpolation pinterp;
        const auto sampled0 = pinterp.sample_avatars(parsed, 10.0);
        CHECK(sampled0.size() == 1 && sampled0[0].oriented);

        std::vector<RemotePlayer> parsed2;
        CHECK(parse_player_state(
            "OK 1 42 12.400000 40.000000 30.300000 1.000000 -0.200000 20.000000 0.000000 15.000000 " +
                std::to_string(avatar_flag_grounded | avatar_flag_swing | avatar_flag_oriented),
            999, parsed2
        ));
        const auto sampled1 = pinterp.sample_avatars(parsed2, 10.03);
        CHECK(sampled1.size() == 1);
        CHECK(sampled1[0].right_arm_pitch > 0.4); // remote arm swing active!
    }

    // 7. Soft Canopy Crushing Under Trunk Weight (Leaves Never Act Like Concrete Wheels!)
    //    & Two Adjacent Trees With Touching Crowns + Domino Tree Felling!
    {
        const auto dom_dir = base_dir / "domino_trees";
        fs::create_directories(dom_dir);
        World w;
        Storage s(dom_dir);
        s.load(w);
        s.set_fast_io(true);
        std::string err;

        // Grounded solid stone foundation up to y=190
        for (int y = 0; y <= 190; ++y) CHECK(s.set(w, {0, y, 0}, stone, err));
        for (int x = -12; x <= 32; ++x)
            for (int z = -14; z <= 14; ++z)
                CHECK(s.set(w, {x, 190, z}, stone, err));

        // Tree 1 at x = 0..1, z = 0..1, height y = 191..210 (2x2x20 = 80 wood voxels + heavy +X limb & crown)
        for (int y = 191; y <= 210; ++y)
            for (int x = 0; x <= 1; ++x)
                for (int z = 0; z <= 1; ++z)
                    CHECK(s.set(w, {x, y, z}, oak_wood, err));
        // Heavy asymmetric bough toward +X so Tree 1 tips strongly into Tree 2!
        for (int x = 2; x <= 6; ++x)
            for (int y = 207; y <= 209; ++y)
                for (int z = 0; z <= 1; ++z)
                    CHECK(s.set(w, {x, y, z}, oak_wood, err));
        // Wide leaf crown around Tree 1 (x = -3..7, z = -4..5, y = 205..212)
        for (int y = 205; y <= 212; ++y)
            for (int x = -3; x <= 7; ++x)
                for (int z = -4; z <= 5; ++z)
                    if (w.get({x, y, z}) == air && (x * x + z * z) <= 34)
                        CHECK(s.set(w, {x, y, z}, oak_leaves, err));

        // Tree 2 standing directly in the fall path at x = 11, z = 0..1 (slender 1x2x16 stem + crown)
        // WITH ITS LEAF CROWN DIRECTLY TOUCHING TREE 1's CROWN at x = 7..8!
        for (int y = 191; y <= 206; ++y)
            for (int z = 0; z <= 1; ++z)
                CHECK(s.set(w, {11, y, z}, birch_wood, err));
        for (int y = 203; y <= 209; ++y)
            for (int x = 7; x <= 14; ++x)
                for (int z = -3; z <= 4; ++z)
                    if (w.get({x, y, z}) == air)
                        CHECK(s.set(w, {x, y, z}, birch_leaves, err));

        Scene scene(w, s);
        scene.set_rigid6d_mode(true);
        // Chop the base of Tree 1 cleanly across y = 191:
        // Touching birch_leaves MUST NOT hold Tree 1 suspended in mid-air, and heavy +X bough tips it into Tree 2!
        for (int x = 0; x <= 1; ++x)
            for (int z = 0; z <= 1; ++z)
                if (w.get({x, 191, z}) != air)
                    CHECK(scene.break_blocks({x, 191, z}, 0, false) == "OK 1\n");
        CHECK(scene.bodies().size() >= 1);
        const std::size_t tree1_initial_cells = scene.bodies()[0].body.cells().size();

        bool felled_second_tree = false;
        for (int step = 0; step < 120; ++step) {
            scene.tick(0.025, [](Vec3) { return false; });
            // A second body alone is not proof that the neighbouring tree
            // survived: it could be a detached branch of the first tree.
            for(const auto& body:scene.bodies()) {
                std::size_t birch=0;
                for(const auto& [position,material]:body.body.cells()) {
                    (void)position;
                    if(material_of(material)==birch_wood)++birch;
                }
                if(birch>=8)felled_second_tree=true;
            }
        }
        // Tree 1 smashed through Tree 2's crown & stem, felling Tree 2 as a second 6-DOF body!
        CHECK(felled_second_tree);
        // Leaves crushed into granular debris on impact instead of holding the trunk high in the air!
        CHECK(!w.grains().empty());
        CHECK(scene.bodies()[0].body.cells().size() < tree1_initial_cells);
        CHECK(scene.bodies()[0].rigid6d->com_pos.y < 197.5);
    }

    // A superficial bark cut must not pulverize or detach a thick supported trunk.
    {
        const auto bark_dir = base_dir / "bark_cut";
        fs::create_directories(bark_dir);
        World w; Storage storage(bark_dir); storage.load(w); storage.set_fast_io(true);
        std::string err;
        for (int x=-3; x<=3; ++x) for (int z=-3; z<=3; ++z)
            CHECK(storage.set(w, {x,190,z}, stone, err));
        for (int y=191; y<=200; ++y) for (int x=-1; x<=1; ++x) for (int z=-1; z<=1; ++z)
            CHECK(storage.set(w, {x,y,z}, (x==0 && z==0) ? oak_wood : oak_bark, err));
        Scene scene(w, storage); scene.set_rigid6d_mode(true);
        CHECK(scene.break_blocks({1,197,1}, 0, false)=="OK 1\n");
        for (int y=191; y<=200; ++y) for (int x=-1; x<=1; ++x) for (int z=-1; z<=1; ++z) {
            if(x==1 && y==197 && z==1) continue;
            CHECK(w.get({x,y,z}) == ((x==0 && z==0) ? oak_wood : oak_bark));
        }
        CHECK(scene.bodies().empty());
    }

    // Removing one branch must not fell either supporting trunk, even when
    // the neighbouring tree's crown touches the affected canopy.
    {
        const auto branch_dir = base_dir / "local_branch_and_neighbour";
        fs::create_directories(branch_dir);
        World w; Storage storage(branch_dir); storage.load(w); storage.set_fast_io(true);
        std::string err;
        for (int x=-3;x<=15;++x) for(int z=-3;z<=3;++z)
            CHECK(storage.set(w,{x,190,z},stone,err));
        for(int y=191;y<=200;++y) for(int x=-1;x<=1;++x) for(int z=-1;z<=1;++z) {
            CHECK(storage.set(w,{x,y,z},oak_wood,err));
            CHECK(storage.set(w,{x+12,y,z},birch_wood,err));
        }
        for(int x=2;x<=7;++x) CHECK(storage.set(w,{x,198,0},oak_wood,err));
        for(int x=4;x<=10;++x) CHECK(storage.set(w,{x,199,0},oak_leaves,err));
        Scene scene(w,storage);scene.set_rigid6d_mode(true);
        CHECK(scene.break_blocks({3,198,0},0,false)=="OK 1\n");
        for(int y=191;y<=200;++y) for(int x=-1;x<=1;++x) for(int z=-1;z<=1;++z) {
            CHECK(w.get({x,y,z})==oak_wood);
            CHECK(w.get({x+12,y,z})==birch_wood);
        }
        const auto detached=w.get({5,198,0});
        CHECK(detached==air || is_grain(detached));
    }

    // 8. Progressive Structural Bond Overload (Undercut Tree Neck & Cantilevered Soil/Wood Beams)
    {
        const auto load_dir = base_dir / "bond_overload";
        fs::create_directories(load_dir);
        World w;
        Storage s(load_dir);
        s.load(w);
        s.set_fast_io(true);
        std::string err;

        for (int y = 0; y <= 190; ++y) CHECK(s.set(w, {0, y, 0}, stone, err));
        for (int x = -8; x <= 28; ++x)
            for (int z = -8; z <= 8; ++z)
                CHECK(s.set(w, {x, 190, z}, stone, err));

        // Heavy timber tower + overhanging crown (total > 220 wood voxels = > 132 kg)
        // supported at y = 191 by 2 wood voxels (0,191,0) and (1,191,0)
        CHECK(s.set(w, {0, 191, 0}, oak_wood, err));
        CHECK(s.set(w, {1, 191, 0}, oak_wood, err));
        for (int y = 192; y <= 202; ++y)
            for (int x = 0; x <= 4; ++x)
                for (int z = -2; z <= 2; ++z)
                    CHECK(s.set(w, {x, y, z}, oak_wood, err));

        Scene scene(w, s);
        scene.set_rigid6d_mode(true);
        // Chop ONLY (1, 191, 0): the remaining single wood neck (0, 191, 0) cannot hold >160 kg eccentric load
        // and MUST snap immediately via `plan_anchored_load` without needing to break every voxel!
        CHECK(scene.break_blocks({1, 191, 0}, 0, false) == "OK 1\n");
        CHECK(!scene.bodies().empty());

        // Also place an excessively long dirt cantilever via `notify_voxel_placed` and verify it snaps!
        for (int y = 191; y <= 196; ++y) CHECK(s.set(w, {-4, y, 0}, stone, err));
        for (int x = -3; x <= 4; ++x) {
            CHECK(s.set(w, {x, 196, 0}, dirt, err));
            scene.notify_voxel_placed({x, 196, 0});
        }
        for (int i = 0; i < 10; ++i) scene.tick(0.025, [](Vec3) { return false; });
        CHECK(w.get({4, 196, 0}) != dirt); // cantilevered dirt snapped off!
    }

    // A frontier load solve must not pulverize the anchored side of a broken
    // bond. This distant part of the slab was never struck or removed.
    {
        const auto path=base_dir/"floor_frontier";fs::create_directories(path);
        World w;Storage s(path);s.load(w);s.set_fast_io(true);std::string err;
        for(int y=0;y<=190;++y)CHECK(s.set(w,{0,y,0},stone,err));
        for(int x=-12;x<=32;++x)for(int z=-14;z<=14;++z)CHECK(s.set(w,{x,190,z},stone,err));
        Scene scene(w,s);scene.set_rigid6d_mode(true);scene.notify_voxel_placed({17,190,-2});
        scene.tick(0.025,[](Vec3){return false;});
        CHECK(w.get({2,190,-14})==stone);
        // No part of this remote strip may be detached merely because the
        // nearby structural window reached its traversal limit.
        for(int x=-12;x<=4;++x)for(int z=-14;z<=-10;++z)
            CHECK(w.get({x,190,z})==stone);
    }

    // Slender but substantial wood is a rigid log rather than granular dust.
    // Cover both sides of the old 32/64-voxel heuristic boundaries.
    for(const int length:{7,8,32,33,64,65}) {
        const auto path=base_dir/("thin_log_"+std::to_string(length));fs::create_directories(path);
        World w;Storage s(path);s.load(w);s.set_fast_io(true);std::string err;
        CHECK(s.set(w,{1000,300,1000},red_lamp,err));
        for(int y=301;y<301+length;++y)CHECK(s.set(w,{1000,y,1000},oak_wood,err));
        Scene scene(w,s);scene.set_rigid6d_mode(true);
        CHECK(scene.break_blocks({1000,300,1000},0,false)=="OK 1\n");
        if(length<8) {
            CHECK(scene.bodies().empty());CHECK(w.grains().size()==static_cast<std::size_t>(length));
        } else {
            CHECK(scene.bodies().size()==1);
            CHECK(scene.bodies()[0].body.cells().size()==static_cast<std::size_t>(length));
            CHECK(w.grains().empty());
        }
    }

    // 9. Cohesive Soil Pit Slumping (`dirt` / `grass`) & Undermined Boulder Collapse
    {
        const auto soil_dir = base_dir / "soil_slump";
        fs::create_directories(soil_dir);
        World w;
        Storage s(soil_dir);
        s.load(w);
        s.set_fast_io(true);
        std::string err;

        for (int y = 0; y <= 186; ++y) CHECK(s.set(w, {0, y, 0}, stone, err));
        for (int x = -8; x <= 8; ++x)
            for (int z = -8; z <= 8; ++z) {
                CHECK(s.set(w, {x, 186, z}, stone, err));
                for (int y = 187; y <= 193; ++y)
                    CHECK(s.set(w, {x, y, z}, (y == 193) ? grass : dirt, err));
            }
        // Place a 4x4x3 stone boulder (48 voxels) resting purely on a thin dirt lip at x=1..4, y=194..196, z=-1..2
        for (int x = 1; x <= 4; ++x)
            for (int y = 194; y <= 196; ++y)
                for (int z = -1; z <= 2; ++z)
                    CHECK(s.set(w, {x, y, z}, stone, err));

        Scene scene(w, s);
        scene.set_rigid6d_mode(true);
        // Excavate a steep pit at (-1..1, 189..193, 0) & undermine under the dirt lip!
        CHECK(scene.break_blocks({0, 191, 0}, 2, false).starts_with("OK "));
        for (int step = 0; step < 40; ++step) {
            scene.tick(0.025, [](Vec3) { return false; });
        }
        // Steep dirt pit walls slumped into granular clumps at the bottom of the pit!
        CHECK(!w.grains().empty());
        // Once grains and collapsed boulder settle, scene reaches full sleep at zero CPU!
        for (int step = 0; step < 140; ++step) {
            if (!scene.has_activity()) break;
            scene.tick(0.025, [](Vec3) { return false; });
        }
        CHECK(!scene.has_activity());
    }

    // 10. Hydrostatic Buoyancy in Water (Wood Floats, Stone Sinks) & Diagonal Finite-Water Equalization
    {
        const auto water_dir = base_dir / "water_buoyancy";
        fs::create_directories(water_dir);
        World w;
        Storage s(water_dir);
        s.load(w);
        s.set_fast_io(true);
        std::string err;

        for (int y = 0; y <= 185; ++y) CHECK(s.set(w, {0, y, 0}, stone, err));
        // Stone basin x = -8..8, z = -8..8, floor y = 185, walls y = 186..196, filled with water y = 186..194
        {
            std::unordered_map<Vec3, Chunk, Vec3Hash> basin_chunks;
            auto put = [&](Vec3 p, Voxel v) {
                auto a = address_of(p);
                auto it = basin_chunks.find(a.chunk);
                if (it == basin_chunks.end()) it = basin_chunks.emplace(a.chunk, w.chunk(a.chunk)).first;
                it->second[index(a.x, a.y, a.z)] = v;
            };
            for (int x = -8; x <= 8; ++x)
                for (int z = -8; z <= 8; ++z) {
                    put({x, 185, z}, stone);
                    for (int y = 186; y <= 196; ++y) {
                        if (std::abs(x) == 8 || std::abs(z) == 8) put({x, y, z}, stone);
                        else if (y <= 194) put({x, y, z}, water);
                    }
                }
            std::vector<std::pair<Vec3, Chunk>> updates(basin_chunks.begin(), basin_chunks.end());
            CHECK(s.set_chunks(w, updates, err));
        }

        // Wood log (4x3x3 = 36 oak_wood voxels, density 0.6 < water 1.0) suspended on 1 lamp at (-4, 196, 0)
        CHECK(s.set(w, {-4, 196, 0}, red_lamp, err));
        for (int x = -5; x <= -2; ++x)
            for (int y = 197; y <= 199; ++y)
                for (int z = -1; z <= 1; ++z)
                    CHECK(s.set(w, {x, y, z}, oak_wood, err));

        // Stone boulder (4x3x3 = 36 stone voxels, density 2.6 > water 1.0) suspended on 1 lamp at (3, 196, 0)
        CHECK(s.set(w, {3, 196, 0}, red_lamp, err));
        for (int x = 2; x <= 5; ++x)
            for (int y = 197; y <= 199; ++y)
                for (int z = -1; z <= 1; ++z)
                    CHECK(s.set(w, {x, y, z}, stone, err));

        Scene scene(w, s);
        scene.set_rigid6d_mode(true);
        CHECK(scene.break_blocks({-4, 196, 0}, 0, false) == "OK 1\n");
        CHECK(scene.break_blocks({3, 196, 0}, 0, false) == "OK 1\n");
        CHECK(scene.bodies().size() == 2);

        for (int step = 0; step < 120; ++step) {
            scene.tick(0.025, [](Vec3) { return false; });
        }
        const double wood_y = scene.bodies()[0].rigid6d->com_pos.y;
        const double stone_y = scene.bodies()[1].rigid6d->com_pos.y;
        // Wood log floats near the y=195 water surface, while stone boulder sinks to the y=186 floor!
        CHECK(wood_y > 192.2);
        CHECK(stone_y < 188.5);

        // Diagonal finite-water flow check through a diagonal corner gap
        WaterField wf(1);
        wf.set({0, 10, 0}, 8);
        const bool moved_diag = wf.tick([](Vec3 p) {
            if (p.y == 9) return true; // solid floor
            // Block both cardinal neighbors (1,10,0) and (0,10,1), leaving (1,10,1) & (-1,10,0) open:
            return (p == Vec3{1, 10, 0}) || (p == Vec3{-1, 10, 0}) || (p == Vec3{0, 10, -1});
        });
        CHECK(moved_diag);
        CHECK(wf.units() == 8);
    }

    // 11. Smooth Velocity-Extrapolated 6-DOF Client Interpolation (Zero Inter-Packet Stutter)
    {
        std::vector<BodyCell> cells;
        for (int x = 0; x < 4; ++x)
            for (int y = 0; y < 4; ++y)
                for (int z = 0; z < 4; ++z)
                    cells.push_back({{x, y, z}, oak_wood});
        EntityPose6D p0{};
        p0.com_pos = {0.0, 50.0, 0.0};
        p0.local_com = {2.0, 2.0, 2.0};
        p0.orient = Quatd{};
        p0.lin_vel = {20.0, -10.0, 0.0};
        p0.ang_vel = {0.0, 0.0, 2.0};
        auto r0 = std::make_shared<const EntityReplica>(*EntityReplica::create_6d(501, 1, p0, cells));

        EntityInterpolation interp;
        EntityInterpolation::Snapshot snap{r0};
        (void)interp.sample(snap, 1.000);
        // Even before the next packet arrives at t=1.020, 120 Hz frames at 1.008 & 1.016 advance smoothly!
        const auto f1 = interp.sample(snap, 1.008);
        const auto f2 = interp.sample(snap, 1.016);
        CHECK(f1[0]->pose6d()->com_pos.x > 0.05);
        CHECK(f2[0]->pose6d()->com_pos.x > f1[0]->pose6d()->com_pos.x);

        // Next 50 Hz packet arrives at t=1.020: transition must remain C^0 continuous with zero backward snap!
        EntityPose6D p1 = p0;
        p1.com_pos = {0.42, 49.78, 0.0};
        p1.orient = Quatd::from_axis_angle({0.0, 0.0, 1.0}, 0.04);
        auto r1 = std::make_shared<const EntityReplica>(*EntityReplica::create_6d(501, 1, p1, cells));
        EntityInterpolation::Snapshot snap1{r1};
        const auto f3 = interp.sample(snap1, 1.020);
        const auto f4 = interp.sample(snap1, 1.028);
        CHECK(std::abs(f3[0]->pose6d()->com_pos.x - f2[0]->pose6d()->com_pos.x) < 0.12);
        CHECK(f4[0]->pose6d()->com_pos.x > f3[0]->pose6d()->com_pos.x);
    }

    // 12. Large-Brush (R8) Tree Felling Preserves Intact Ground Anchor (No Floating Terrain Island!)
    {
        const auto tree_dir = base_dir / "world_r8_tree";
        fs::create_directories(tree_dir);
        World w(4096);
        Storage s(tree_dir);
        s.load(w);
        w.set_terrain_version(TerrainVersion::realistic);
        w.set_seed(777u);
        s.set_fast_io(true);
        std::string err;
        // Find ground height at (32, 32)
        int gy = 0;
        for (int y = 900; y >= -64; --y) {
            const Voxel v = w.get({32, y, 32});
            if (v != air && v != water && v != oak_leaves) { gy = y; break; }
        }
        // Build a sturdy 2x2 oak trunk + leafy canopy rooted in natural ground at (32, gy+1..gy+18, 32)
        for (int dy = 1; dy <= 14; ++dy)
            for (int dx = 0; dx <= 1; ++dx)
                for (int dz = 0; dz <= 1; ++dz)
                    CHECK(s.set(w, {32 + dx, gy + dy, 32 + dz}, oak_wood, err));
        for (int dy = 11; dy <= 17; ++dy)
            for (int dx = -3; dx <= 4; ++dx)
                for (int dz = -3; dz <= 4; ++dz)
                    if (dx * dx + dz * dz <= 14 && w.get({32 + dx, gy + dy, 32 + dz}) == air)
                        CHECK(s.set(w, {32 + dx, gy + dy, 32 + dz}, oak_leaves, err));

        Scene scene(w, s);
        scene.set_rigid6d_mode(true);
        // Cut base of tree & crater with large R6 brush: trunk+canopy must detach as 6-DOF,
        // while surrounding natural hillside terrain stays firmly anchored in the static world!
        const std::string res = scene.break_blocks({32, gy + 2, 32}, 6, false);
        CHECK(res.starts_with("OK "));
        bool saw_tree_body = false;
        for (const auto& b : scene.bodies()) {
            CHECK(b.rigid6d.has_value());
            // Ensure no huge terrain slab of stone/dirt (> 400 ground blocks) was ripped into the sky!
            int ground_cells = 0, wood_cells = 0;
            for (const auto& [lp, mv] : b.body.cells()) {
                (void)lp;
                if (mv == stone || mv == dirt || mv == grass) ++ground_cells;
                if (mv == oak_wood) ++wood_cells;
            }
            CHECK(ground_cells < 64);
            if (wood_cells > 0) saw_tree_body = true;
        }
        CHECK(saw_tree_body);
    }

    // 13. Hydrostatic Reservoir Refill: Shoreline Trench & Underwater Pit Fill Smoothly Without Draining Lake
    {
        const auto trench_dir = base_dir / "world_hydro_trench";
        fs::create_directories(trench_dir);
        World w(2048);
        Storage s(trench_dir);
        s.load(w);
        w.set_terrain_version(TerrainVersion::flat);
        s.set_fast_io(true);
        std::string err;
        // Carve a 7x7x4 static water lake in an anchored stone-rimmed shore (surface y = 0, floor y = -4, anchored down to y = -14)
        {
            std::unordered_map<Vec3, Chunk, Vec3Hash> lake_chunks;
            auto put = [&](Vec3 p, Voxel v) {
                const auto a = address_of(p);
                auto it = lake_chunks.find(a.chunk);
                if (it == lake_chunks.end()) it = lake_chunks.emplace(a.chunk, w.chunk(a.chunk)).first;
                it->second[index(a.x, a.y, a.z)] = v;
            };
            for (int x = -1; x <= 11; ++x)
                for (int z = -1; z <= 7; ++z)
                    for (int y = -14; y <= 0; ++y) {
                        if (x >= 0 && x <= 6 && z >= 0 && z <= 6 && y >= -3) put({x, y, z}, water);
                        else put({x, y, z}, stone);
                    }
            std::vector<std::pair<Vec3, Chunk>> updates(lake_chunks.begin(), lake_chunks.end());
            CHECK(s.set_chunks(w, updates, err));
        }

        Scene scene(w, s);
        scene.set_rigid6d_mode(true);
        // Dig a 2-voxel-deep dry trench right next to the lake shore at (7..9, -1..0, 3)
        CHECK(scene.break_blocks({8, -1, 3}, 2, false).starts_with("OK "));
        CHECK(w.get({7, 0, 3}) == air && w.get({8, -1, 3}) == air);

        for (int step = 0; step < 30; ++step) {
            scene.tick(0.02, [](Vec3) { return false; });
        }
        // Trench must fill up to the lake's y=0 water level AND the lake itself must remain full!
        CHECK(w.get({7, 0, 3}) == water && w.get({8, -1, 3}) == water && w.get({8, 0, 3}) == water);
        CHECK(w.get({3, 0, 3}) == water && w.get({0, 0, 0}) == water);
        // Water must never rise above the y=0 surface level!
        CHECK(w.get({7, 1, 3}) == air && w.get({3, 1, 3}) == air);
    }

    // 14. Spherical PLACE Brush (R0..R10) + PlayerBlockBox Safety + Region Physics Wakeup
    {
        const auto sp_dir = base_dir / "world_sphere_place";
        fs::create_directories(sp_dir);
        World w(2048);
        Storage s(sp_dir);
        s.load(w);
        w.set_terrain_version(TerrainVersion::flat);
        s.set_fast_io(true);
        Scene scene(w, s);
        scene.set_rigid6d_mode(true);

        // Stand a player right next to the sphere so part of R3 overlaps their hitbox
        const std::vector<PlayerBlockBox> players{make_player_block_box(4.5, 19.0, 0.5)};
        const std::string r3 = handle_request(w, "PLACE 0 20 0 " + std::to_string(int(stone)) + " 3", &s, true, &players);
        CHECK(r3 == "OK\n");
        // Centre & opposite side of R3 sphere placed, outside R3 remains air, player feet cell (x=2..3) stays clear!
        CHECK(w.get({0, 20, 0}) == stone);
        CHECK(w.get({-3, 20, 0}) == stone);
        CHECK(w.get({-4, 20, 0}) == air);
        CHECK(w.get({2, 20, 0}) == air);

        // Place an R2 sand sphere suspended in mid-air and wake physics via notify_region_placed
        const std::string rsand = handle_request(w, "PLACE 20 25 0 " + std::to_string(int(sand)) + " 2", &s, true, nullptr);
        CHECK(rsand == "OK\n");
        CHECK(w.get({20, 25, 0}) == sand);
        scene.notify_region_placed({20, 25, 0}, 2);
        for (int step = 0; step < 35; ++step) {
            scene.tick(0.02, [](Vec3) { return false; });
        }
        // Suspended sand sphere must detach/crumble downward instead of hanging frozen at y=25!
        CHECK(w.get({20, 25, 0}) == air);
    }

    // 15. Large-Brush (R6) Break + 6-DOF Tick Throughput Guard (Zero Multi-Second Stalls)
    {
        const auto perf_dir = base_dir / "world_perf_guard";
        fs::create_directories(perf_dir);
        World w(4096);
        Storage s(perf_dir);
        s.load(w);
        w.set_terrain_version(TerrainVersion::realistic);
        w.set_seed(1337u);
        s.set_fast_io(true);
        std::string err;
        int gy = 0;
        for (int y = 900; y >= -64; --y) {
            const Voxel v = w.get({0, y, 0});
            if (v != air && v != water && v != oak_leaves) { gy = y; break; }
        }
        for (int dy = 1; dy <= 12; ++dy)
            CHECK(s.set(w, {0, gy + dy, 0}, oak_wood, err));
        for (int dy = 9; dy <= 14; ++dy)
            for (int dx = -3; dx <= 3; ++dx)
                for (int dz = -3; dz <= 3; ++dz)
                    if (dx * dx + dz * dz <= 10 && w.get({dx, gy + dy, dz}) == air)
                        CHECK(s.set(w, {dx, gy + dy, dz}, oak_leaves, err));

        Scene scene(w, s);
        s.set_fast_io(true);
        scene.set_rigid6d_mode(true);
        const auto t0 = std::chrono::steady_clock::now();
        CHECK(scene.break_blocks({0, gy + 1, 0}, 6, false).starts_with("OK "));
        for (int step = 0; step < 30; ++step) {
            scene.tick(0.02, [](Vec3) { return false; });
        }
        const double elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        CHECK(elapsed_ms < 15000.0);
    }

    // 16. Realistic Material-Dependent Grain Kinematics (Rock > Sand > Leaves)
    {
        const auto gkin_dir = base_dir / "world_grain_kinematics";
        fs::create_directories(gkin_dir);
        World w(2048);
        Storage s(gkin_dir);
        s.load(w);
        w.set_terrain_version(TerrainVersion::flat);
        s.set_fast_io(true);
        std::string err;

        auto put_grain = [](World& world, Storage& store, Vec3 p, Voxel mat) {
            const auto a = address_of(p);
            Chunk ch = world.chunk(a.chunk);
            ch[index(a.x, a.y, a.z)] = make_grain(mat);
            std::string e;
            return store.set_chunks(world, {{a.chunk, ch}}, e);
        };

        // Drop stone, sand, and oak_leaves grains simultaneously from y = 260 in free air
        CHECK(put_grain(w, s, {0, 260, 0}, stone));
        CHECK(put_grain(w, s, {10, 260, 0}, sand));
        CHECK(put_grain(w, s, {20, 260, 0}, oak_leaves));

        Scene scene(w, s);
        scene.set_rigid6d_mode(true);

        // Advance 25 ticks of 20 ms (0.50 s of free fall)
        for (int step = 0; step < 25; ++step) {
            scene.tick(0.02, [](Vec3) { return false; });
        }

        auto find_grain_y = [&](std::int64_t x0, Voxel expected_mat) -> std::int64_t {
            for (const Vec3 gp : w.grains()) {
                if (std::abs(gp.x - x0) <= 4 && material_of(w.get(gp)) == expected_mat) {
                    return gp.y;
                }
            }
            return 9999;
        };

        const std::int64_t y_stone = find_grain_y(0, stone);
        const std::int64_t y_sand = find_grain_y(10, sand);
        const std::int64_t y_leaf = find_grain_y(20, oak_leaves);

        // All three fell much faster than legacy, and dense rock outpaced sand which outpaced leaves!
        CHECK(y_stone < 236);
        CHECK(y_stone <= y_sand);
        CHECK(y_sand < y_leaf);
        CHECK(y_leaf < 245);
    }

    // 17. Smooth Tree Felling Through Loose Grains (Zero Grain Collisions/Bounces + Grain Displacement)
    {
        const auto smooth_dir = base_dir / "world_smooth_tree_fall";
        fs::create_directories(smooth_dir);
        World w(2048);
        Storage s(smooth_dir);
        s.load(w);
        w.set_terrain_version(TerrainVersion::flat);
        s.set_fast_io(true);
        std::string err;

        auto put_grain = [](World& world, Storage& store, Vec3 p, Voxel mat) {
            const auto a = address_of(p);
            Chunk ch = world.chunk(a.chunk);
            ch[index(a.x, a.y, a.z)] = make_grain(mat);
            std::string e;
            return store.set_chunks(world, {{a.chunk, ch}}, e);
        };

        // Solid ground slab at y = 190
        for (int x = -6; x <= 20; ++x)
            for (int z = -6; z <= 6; ++z)
                CHECK(s.set(w, {x, 190, z}, stone, err));

        // Build a 12-voxel oak trunk at x=0, z=0, y=191..202 with an asymmetric +X canopy
        for (int y = 191; y <= 202; ++y)
            CHECK(s.set(w, {0, y, 0}, oak_wood, err));
        for (int y = 199; y <= 203; ++y)
            for (int x = 0; x <= 3; ++x)
                for (int z = -1; z <= 1; ++z)
                    if (w.get({x, y, z}) == air)
                        CHECK(s.set(w, {x, y, z}, oak_leaves, err));

        // Scatter loose crumbling bark, wood, sand, and leaf grains directly in the fall path & landing zone!
        for (int x = 2; x <= 10; ++x) {
            CHECK(put_grain(w, s, {x, 191, 0}, oak_bark));
            CHECK(put_grain(w, s, {x, 195, 0}, oak_leaves));
            CHECK(put_grain(w, s, {x, 198, 0}, sand));
        }

        Scene scene(w, s);
        scene.set_rigid6d_mode(true);
        // Chop base at (0, 191, 0) from (-1, 191, 0) so the tree tips smoothly toward +X
        CHECK(scene.break_blocks({0, 191, 0}, 0, false).starts_with("OK "));
        CHECK(!scene.bodies().empty());

        int reversals = 0;
        double prev_wz = 0.0;
        for (int step = 0; step < 35; ++step) {
            scene.tick(0.02, [](Vec3) { return false; });
            if (scene.bodies().empty() || !scene.bodies()[0].rigid6d) break;
            const auto& st = *scene.bodies()[0].rigid6d;
            // Before hitting ground (com_pos.y > 193.5), tipping angular velocity around Z (-wz for +X lean)
            // must never reverse sign from mid-air grain collisions!
            if (st.com_pos.y > 194.0 && step >= 2) {
                if (prev_wz < -0.05 && st.ang_vel.z > 0.05) ++reversals;
                prev_wz = st.ang_vel.z;
            }
        }
        CHECK(reversals == 0);

        // Let tree finish landing and displacing settled grains
        for (int step = 0; step < 90; ++step) {
            if (!scene.tick(0.02, [](Vec3) { return false; })) break;
        }
        CHECK(!scene.bodies().empty());
        CHECK(scene.bodies()[0].rigid6d.has_value());
        // Trunk settled low onto the y=190 slab instead of perching on top of rigidified bark grains!
        CHECK(scene.bodies()[0].rigid6d->com_pos.y < 193.0);
    }

    // 18. Regression: No Floor Tunneling Through Crushed Foliage, Clean Sleep Idle With Nearby Player,
    //     & Zero-Freeze Grain Avalanche + Log Drop on Untouched Biomes Terrain
    {
        const auto reg_dir = base_dir / "perf_and_tunnel_reg";
        fs::create_directories(reg_dir);
        World w(2048);
        Storage s(reg_dir);
        s.load(w);
        w.set_terrain_version(TerrainVersion::biomes);
        s.set_fast_io(true);
        std::string err;

        // Build a solid 3-layer stone slab at y = 188..190, covered by a soft leaf cushion at y = 191,
        // and a heavy 4x4x4 stone boulder perched on a single sacrificial wood prop at y = 212.
        std::unordered_map<Vec3, Chunk, Vec3Hash> init_chunks;
        auto fast_put = [&](Vec3 p, Voxel v) {
            const auto a = address_of(p);
            auto it = init_chunks.find(a.chunk);
            if (it == init_chunks.end()) it = init_chunks.emplace(a.chunk, w.chunk_ref(a.chunk)).first;
            it->second[index(a.x, a.y, a.z)] = v;
        };
        const int base_gy = terrain_ground_height(TerrainVersion::biomes, -8, -8, w.seed());
        for (int y = base_gy; y <= 190; ++y)
            for (int px = -9; px <= -7; ++px)
                for (int pz = -9; pz <= -7; ++pz)
                    fast_put({px, y, pz}, stone);
        for (int y = 188; y <= 190; ++y)
            for (int x = -10; x <= 10; ++x)
                for (int z = -10; z <= 10; ++z)
                    fast_put({x, y, z}, stone);
        for (int x = -5; x <= 5; ++x)
            for (int z = -5; z <= 5; ++z)
                fast_put({x, 191, z}, oak_leaves);
        fast_put({0, 211, 0}, oak_wood);
        for (int y = 212; y <= 215; ++y)
            for (int x = -1; x <= 2; ++x)
                for (int z = -1; z <= 2; ++z)
                    fast_put({x, y, z}, stone);

        // Also seed 800 falling grains above untouched natural Biomes terrain around (80, ground_y + 6, 80)
        const int bg_y = terrain_ground_height(TerrainVersion::biomes, 80, 80, w.seed());
        for (int dx = 0; dx < 20; ++dx) {
            for (int dz = 0; dz < 20; ++dz) {
                fast_put({70 + dx, bg_y + 12, 70 + dz}, make_grain(sand));
                fast_put({70 + dx, bg_y + 14, 70 + dz}, make_grain(oak_leaves));
            }
        }

        std::vector<std::pair<Vec3, Chunk>> batch(init_chunks.begin(), init_chunks.end());
        CHECK(s.stage_fast_chunks(w, batch, err));

        Scene scene(w, s);
        scene.set_rigid6d_mode(true);
        // Release the heavy 4x4x4 stone boulder onto the leaf-covered stone floor!
        CHECK(scene.break_blocks({0, 211, 0}, 0, false).starts_with("OK "));
        CHECK(scene.bodies().size() == 1);

        const auto t0 = std::chrono::steady_clock::now();
        double min_boulder_y = 999.0;
        for (int step = 0; step < 95; ++step) {
            scene.tick(0.025, [](Vec3) { return false; });
            if (!scene.bodies().empty() && scene.bodies()[0].rigid6d) {
                min_boulder_y = std::min(min_boulder_y, scene.bodies()[0].rigid6d->com_pos.y);
            }
        }
        const double total_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        // 95 ticks of boulder impact + 800 grains rolling on untouched Biomes hills must finish well under 450 ms!
        CHECK(total_ms < 450.0);
        CHECK(!scene.bodies().empty() && scene.bodies()[0].rigid6d.has_value());
        // Must NEVER tunnel through the solid y=190 stone slab after crushing the y=191 foliage layer!
        CHECK(min_boulder_y > 191.2);
        CHECK(scene.bodies()[0].rigid6d->com_pos.y > 191.5 && scene.bodies()[0].rigid6d->com_pos.y < 194.5);

        // Drain any remaining grain motion and verify the boulder enters clean sleep and stays idle
        // even when a stationary player stands nearby on the slab!
        scene.set_player_actors({{{8.0, 191.0, 0.0}, {0.0, 0.0, 0.0}, 3.0, 18.0}});
        for (int step = 0; step < 80; ++step) {
            scene.tick(0.025, [](Vec3) { return false; });
        }
        CHECK(scene.bodies()[0].rigid6d->sleeping);
        CHECK(!scene.has_activity());
    }

    // 13. Uncapped >100 Simultaneous 6-DOF Bodies (No 64-body "ERR capacity") + 100% Tall Tree Collapse (Zero Floating Crown)
    {
        const auto tall_dir = base_dir / "uncapped_and_tall_tree";
        fs::create_directories(tall_dir);
        World w;
        Storage s(tall_dir);
        s.load(w);
        s.set_fast_io(true);
        w.set_terrain_version(TerrainVersion::flat);
        std::string err;

        // Spawn 105 independent 4x3x3 tuff boulders (36 voxels each > 32 grain threshold) anchored via 1 red_lamp at y=1
        for (int i = 0; i < 105; ++i) {
            const int bx = (i % 15) * 7 - 56;
            const int bz = (i / 15) * 7 - 21;
            CHECK(s.set(w, {bx, 1, bz}, red_lamp, err));
            for (int dx = 0; dx < 4; ++dx)
                for (int dy = 1; dy <= 3; ++dy)
                    for (int dz = 0; dz < 3; ++dz)
                        CHECK(s.set(w, {bx + dx, 1 + dy, bz + dz}, tuff, err));
        }

        // Also build a towering 94-voxel redwood tree at (80, 1..94, 0) standing directly on natural flat ground (y=0)
        for (int y = 1; y <= 88; ++y) {
            for (int dx = -1; dx <= 1; ++dx) {
                for (int dz = -1; dz <= 1; ++dz) {
                    if (y > 60 && (std::abs(dx) + std::abs(dz) > 1)) continue;
                    const Voxel m = (dx == 0 && dz == 0) ? redwood_wood : redwood_bark;
                    CHECK(s.set(w, {80 + dx, y, dz}, m, err));
                }
            }
            if (y >= 42 && (y % 8) == 0) {
                const int br = (y < 72) ? 9 : 5;
                for (int r = 1; r <= br; ++r) {
                    CHECK(s.set(w, {80 + r, y, 0}, redwood_bark, err));
                    CHECK(s.set(w, {80 - r, y, 0}, redwood_bark, err));
                    CHECK(s.set(w, {80, y, r}, redwood_bark, err));
                    CHECK(s.set(w, {80, y, -r}, redwood_bark, err));
                }
                for (int lx = -br - 3; lx <= br + 3; ++lx) {
                    for (int lz = -br - 3; lz <= br + 3; ++lz) {
                        if (lx * lx + lz * lz > (br + 3) * (br + 3)) continue;
                        for (int ly = -1; ly <= 2; ++ly) {
                            if (w.get({80 + lx, y + ly, lz}) == air)
                                CHECK(s.set(w, {80 + lx, y + ly, lz}, redwood_leaves, err));
                        }
                    }
                }
            }
        }
        for (int y = 89; y <= 94; ++y) {
            for (int lx = -2; lx <= 2; ++lx)
                for (int lz = -2; lz <= 2; ++lz)
                    if (lx * lx + lz * lz <= 5 && w.get({80 + lx, y, lz}) == air)
                        CHECK(s.set(w, {80 + lx, y, lz}, redwood_leaves, err));
        }

        Scene scene(w, s);
        scene.set_rigid6d_mode(true);
        for (int i = 0; i < 105; ++i) {
            const int bx = (i % 15) * 7 - 56;
            const int bz = (i / 15) * 7 - 21;
            CHECK(scene.break_blocks({bx, 1, bz}, 0, false) == "OK 1\n");
        }
        CHECK(scene.bodies().size() == 105);

        // Verify EntityStream v12 cleanly accepts > 100 simultaneous entities!
        std::ostringstream list_ss;
        list_ss << "OK " << scene.bodies().size();
        for (const auto& b : scene.bodies()) {
            const auto& st = *b.rigid6d;
            list_ss << ' ' << b.id << " 1 "
                    << st.com_pos.x << ' ' << st.com_pos.y << ' ' << st.com_pos.z << ' '
                    << st.local_com.x << ' ' << st.local_com.y << ' ' << st.local_com.z << ' '
                    << st.orient.w << ' ' << st.orient.x << ' ' << st.orient.y << ' ' << st.orient.z << ' '
                    << st.lin_vel.x << ' ' << st.lin_vel.y << ' ' << st.lin_vel.z << ' '
                    << st.ang_vel.x << ' ' << st.ang_vel.y << ' ' << st.ang_vel.z << ' '
                    << b.body.cells().size();
        }
        EntityStream stream_large(EntityProtocolMode::v12_rigid6d);
        CHECK(stream_large.apply_list(list_ss.str()));

        // Sever the base of the 94-voxel tall redwood at y=3 with brush radius 2 (cuts y=1..5 cleanly above y=0 ground):
        // 100% of the upper trunk, branches, spire, and crown foliage MUST detach with ZERO static voxels left floating!
        const std::string tree_cut = scene.break_blocks({80, 3, 0}, 2, false);
        CHECK(tree_cut.starts_with("OK "));
        CHECK(scene.bodies().size() >= 106);

        int floating_static_tree_voxels = 0;
        for (int y = 8; y <= 96; ++y) {
            for (int z = -15; z <= 15; ++z) {
                for (int x = 65; x <= 95; ++x) {
                    const Voxel v = w.get({x, y, z});
                    if (v != air && !is_grain(v)) ++floating_static_tree_voxels;
                }
            }
        }
        CHECK(floating_static_tree_voxels == 0);
    }

    // Old sleeping bodies must never be rasterized approximately, overwrite a
    // solid, or lose material. The eligible exact body survives reload as terrain.
    for(int mode=0;mode<3;++mode) {
        const auto path=base_dir/("safe-bake-"+std::to_string(mode));fs::create_directories(path);
        {std::ofstream meta(path/"generator.txt");meta<<"flat-8\n";}
        {
            World w;Storage store(path);store.load(w);std::string err;
            std::unordered_map<Vec3,Chunk,Vec3Hash> chunks;
            auto set=[&](Vec3 p,Voxel v){auto a=address_of(p);auto it=chunks.find(a.chunk);if(it==chunks.end())it=chunks.emplace(a.chunk,w.chunk(a.chunk)).first;it->second[index(a.x,a.y,a.z)]=v;};
            std::vector<StoredBody> bodies;
            for(int i=0;i<259;++i) {
                const Vec3 origin{std::int64_t(i)*4,81,0};
                set({origin.x,80,0},stone);
                if(i==1)set(origin,stone); // already occupied: refuse conversion
                auto body=VoxelBody::create(origin,{{{0,0,0},oak_wood}});CHECK(body);
                RigidState6D st{};st.com_pos={double(origin.x)+0.5,81.5,0.5};st.local_com={0.5,0.5,0.5};
                st.sleeping=(i!=258);st.sleep_time=3;
                if(i==0)st.orient=Quatd::from_axis_angle({0,0,1},0.2);
                bodies.push_back({std::uint64_t(i+1),std::move(*body),std::nullopt,st});
            }
            std::vector<std::pair<Vec3,Chunk>> updates;for(auto& c:chunks)updates.push_back(c);
            CHECK(store.set_scene(w,updates,bodies,err));
            if(mode==1)store.set_fast_io(true);
            Scene scene(w,store);scene.set_rigid6d_mode(true);
            if(mode==2) {fs::remove(path/"bodies.vgo");fs::create_directory(path/"bodies.vgo");}
            bool failed=false;
            try {scene.tick(0.05,[](Vec3){return false;});}catch(const std::exception&){failed=true;}
            auto has=[&](std::uint64_t id){return std::any_of(scene.bodies().begin(),scene.bodies().end(),[&](const StoredBody& b){return b.id==id;});};
            if(mode==2) {
                CHECK(failed && store.poisoned() && has(1) && has(2) && has(3));
                CHECK(fs::exists(path/".transaction.vgj"));
            } else {
                CHECK(!failed && has(1) && has(2) && !has(3));
                CHECK(w.get({4,81,0})==stone && w.get({8,81,0})==oak_wood);
                CHECK(scene.checkpoint(err));
            }
        }
        if(mode==2)fs::remove(path/"bodies.vgo");
        {World w;Storage store(path);store.load(w);Scene scene(w,store);CHECK(w.get({4,81,0})==stone && w.get({8,81,0})==oak_wood);
         CHECK(std::any_of(scene.bodies().begin(),scene.bodies().end(),[](const StoredBody& b){return b.id==1;}));
         CHECK(std::any_of(scene.bodies().begin(),scene.bodies().end(),[](const StoredBody& b){return b.id==2;}));
         CHECK(std::none_of(scene.bodies().begin(),scene.bodies().end(),[](const StoredBody& b){return b.id==3;}));}
    }

    fs::remove_all(base_dir);
    std::cout << "6-DOF rigid body physics, granular tree crumbling, VGO03 persistence, v12 streaming and articulated avatars verified\n";
    return 0;
}
