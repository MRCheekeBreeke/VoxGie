#include "voxgie/survival.hpp"
#include <cassert>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <unordered_map>

using namespace voxgie;

int main() {
    // 1. Real material mass in grams (1 voxel = 1 liter = 10x10x10 cm)
    assert(survival_voxel_mass_grams(stone) == 2600);
    assert(survival_voxel_mass_grams(granite) == 2750);
    assert(survival_voxel_mass_grams(oak_wood) == 600);
    assert(survival_voxel_mass_grams(water) == 1000);
    assert(survival_subcell_mass_grams(stone, 4) == (2600 + 32) / 64);

    // 2. Fresh survival state starts with empty hotbar, 100 HP/O2/Hunger/Stamina, 0 carried grams
    SurvivalState st{};
    for (const auto& s : st.hotbar) assert(s.is_empty());
    assert(st.total_carried_grams() == 0);
    assert(st.stats.health == 100.0 && st.stats.oxygen == 100.0 &&
           st.stats.hunger == 100.0 && st.stats.stamina == 100.0);

    // 3. Bare hands can dig loose soil & peel bark, CANNOT chop living oak_wood or break solid stone (bruises hand!)
    {
        auto soil_hit = evaluate_voxel_strike(st, 0, dirt, false);
        assert(soil_hit.can_damage && soil_hit.progress_added > 0.25);

        auto bark_peel = evaluate_voxel_strike(st, 0, oak_bark, true);
        assert(bark_peel.can_damage && bark_peel.stripped_bark);
        assert(survival_debarked_wood(oak_bark) == oak_wood);

        auto trunk_hit = evaluate_voxel_strike(st, 0, oak_wood, false);
        assert(!trunk_hit.can_damage && trunk_hit.hint_key == "surv.hint.need_axe_edge");

        const double hp_before = st.stats.health;
        auto rock_hit = evaluate_voxel_strike(st, 0, granite, false);
        assert(!rock_hit.can_damage && rock_hit.bruise_damage > 0.5 && st.stats.health < hp_before);
        st.stats.health = 100.0;
        st.stats.stamina = 100.0;
    }

    // 4. Emergent shape physics:
    //    - Blunt hammerstone: high knap_power, low cleave_power
    //    - Unlashed stone head + wooden branch: joint_bonded == false -> fails to chop timber!
    //    - Properly knapped wedge stone axe head + wooden branch + bark lashing: high cleave_power -> chops oak_wood in ~2 swings!
    const VoxelObject hammer = make_hammerstone_object(stone);
    const auto hammer_prof = analyze_voxel_object(hammer);
    assert(hammer_prof.valid && hammer_prof.connected);
    assert(hammer_prof.knap_power > 40.0);
    assert(hammer_prof.cleave_power < 14.0);

    // Sculpt a proper hafted stone axe on an 8x16x8 2.5cm grid:
    VoxelObject axe = make_natural_branch_object(oak_wood, oak_bark, 13);
    // Attach stone wedge head near top of shaft (y = 9..13):
    // Back spine (x = 4..5, thickness 2 along z=3..4) + tapered razor front edge (x = 6..7, thickness 1 at z=3!)
    for (int y = 9; y <= 13; ++y) {
        axe.set(5, y, 3, slate);
        axe.set(5, y, 4, slate);
        axe.set(6, y, 3, slate);
        if (y >= 10 && y <= 12) {
            axe.set(6, y, 4, slate); // wedge cheek
        }
        axe.set(7, y, 3, slate); // 1-subvoxel sharp leading edge!
    }
    // First test WITHOUT bark lashing around the stone-wood joint (remove base bark and check unlashed joint):
    VoxelObject unlashed = axe;
    for (auto& c : unlashed.cells) {
        if (is_bark_material(c.material)) c.material = oak_wood;
    }
    const auto unlashed_prof = analyze_voxel_object(unlashed);
    assert(unlashed_prof.has_stone_wood_joint && !unlashed_prof.joint_bonded);

    // Now wrap bark lashing around the neck (y = 8..10 around x=3..5, z=2..5)
    axe.set(3, 9, 2, oak_bark);
    axe.set(4, 9, 2, oak_bark);
    axe.set(4, 9, 5, oak_bark);
    axe.set(3, 10, 2, oak_bark);
    axe.set(4, 10, 5, oak_bark);
    const auto axe_prof = analyze_voxel_object(axe);
    std::cout << "Crafted Stone Axe: mass=" << axe_prof.total_grams << "g"
              << " handle=" << axe_prof.has_handle
              << " bonded=" << axe_prof.joint_bonded
              << " swing=" << axe_prof.swing_rate_hz << "Hz"
              << " cleave=" << axe_prof.cleave_power
              << " timber_dmg=" << axe_prof.damage_timber << "\n";
    assert(axe_prof.valid && axe_prof.connected && axe_prof.has_handle && axe_prof.joint_bonded);
    assert(axe_prof.cleave_power >= 35.0 && axe_prof.damage_timber >= 35.0);

    // Verify crafted axe chops living oak_wood cleanly!
    st.hotbar[0].kind = SurvivalSlotKind::voxel_object;
    st.hotbar[0].object = axe;
    st.stats.stamina = 100.0;
    auto chop = evaluate_voxel_strike(st, 0, oak_wood, false);
    assert(chop.can_damage && chop.progress_added >= 0.28);

    // 5. Sculpt a pointed stone pick on a branch -> fractures hard rock!
    VoxelObject pick = make_natural_branch_object(oak_wood, oak_bark, 13);
    for (int x = 4; x <= 6; ++x) {
        pick.set(x, 11, 3, granite);
        pick.set(x, 11, 4, granite);
    }
    pick.set(7, 11, 3, granite); // sharp single-cell pick point!
    pick.set(3, 10, 2, oak_bark);
    pick.set(4, 10, 2, oak_bark);
    pick.set(4, 10, 5, oak_bark);
    pick.set(4, 12, 3, oak_bark);
    const auto pick_prof = analyze_voxel_object(pick);
    std::cout << "Crafted Stone Pick: pierce=" << pick_prof.pierce_power
              << " rock_dmg=" << pick_prof.damage_rock << "\n";
    assert(pick_prof.pierce_power >= 28.0);
    st.hotbar[1].kind = SurvivalSlotKind::voxel_object;
    st.hotbar[1].object = pick;
    st.stats.stamina = 100.0;
    auto mine = evaluate_voxel_strike(st, 1, stone, false);
    assert(mine.can_damage && mine.progress_added > 0.15);

    // 6. Sculpt a broad flat shovel paddle -> wide scoop_power & dig_radius_voxels >= 1!
    VoxelObject shovel = make_natural_branch_object(oak_wood, oak_bark, 12);
    for (int y = 0; y <= 4; ++y) {
        for (int x = 2; x <= 6; ++x) {
            shovel.set(x, y, 3, oak_wood);
        }
    }
    // Hold from top end (y = 6..11 narrow shaft, y = 0..4 wide thin blade!)
    const auto shovel_prof = analyze_voxel_object(shovel);
    std::cout << "Crafted Wooden Shovel: scoop=" << shovel_prof.scoop_power
              << " dig_radius=" << shovel_prof.dig_radius_voxels << "\n";
    assert(shovel_prof.scoop_power >= 25.0 && shovel_prof.dig_radius_voxels >= 1);

    // 7. World geometry workstation & hollow crate container detection
    std::unordered_map<Vec3, Voxel, Vec3Hash> world_cells;
    for (int z = -8; z <= 8; ++z)
        for (int x = -8; x <= 8; ++x)
            world_cells[{x, 0, z}] = dirt; // ground floor

    // 3x3 stone anvil slab at y = 1
    for (int z = 0; z < 3; ++z)
        for (int x = 0; x < 3; ++x)
            world_cells[{x, 1, z}] = stone;

    auto sampler = [&](Vec3 p) -> Voxel {
        auto it = world_cells.find(p);
        return (it == world_cells.end()) ? Voxel(air) : it->second;
    };
    const auto ws_stone = inspect_world_workstation(sampler, {1, 1, 1});
    assert(ws_stone.valid && ws_stone.has_stone_anvil && ws_stone.span_x == 3 && ws_stone.span_z == 3);

    // Hollow 4x4x4 wooden chest at (4..7, 1..4, 0..3) with 2x2x2 = 8 liter air cavity inside!
    for (int y = 1; y <= 4; ++y) {
        for (int z = 0; z < 4; ++z) {
            for (int x = 4; x < 8; ++x) {
                const bool inside = (x >= 5 && x <= 6 && y >= 2 && y <= 3 && z >= 1 && z <= 2);
                if (!inside) world_cells[{x, y, z}] = oak_wood;
            }
        }
    }
    const auto chest = inspect_world_container(sampler, {4, 2, 1});
    assert(chest.valid && chest.has_lid && chest.cavity_liters == 8);

    // 8. Vitals: oxygen underwater, frozen hunger at 100, stamina drain & fall damage
    st.stats = SurvivalStats{};
    step_survival_vitals(st, 5.0, true, true, true, false, true, false, 0.0);
    assert(st.stats.oxygen < 100.0);
    assert(st.stats.hunger == 100.0); // hunger must NOT change in ALPHA!
    assert(st.stats.stamina < 100.0);
    step_survival_vitals(st, 0.05, false, false, false, false, false, false, 125.0);
    assert(st.stats.health < 100.0);

    // 9. Save & load round-trip
    st.add_raw_grams(stone, 5200);
    st.add_raw_grams(oak_bark, 600);
    const auto tmp_dir = std::filesystem::temp_directory_path() / "voxgie_surv_unit_test";
    std::filesystem::remove_all(tmp_dir);
    assert(save_survival_state(tmp_dir, st, Point{12.5, 42.0, -7.25}, 1.25, -0.3, true));

    SurvivalState loaded{};
    Point lp{};
    double ly = 0.0, lpt = 0.0;
    bool has_pose = false;
    assert(load_survival_state(tmp_dir, loaded, &lp, &ly, &lpt, &has_pose));
    assert(has_pose && std::abs(lp.x - 12.5) < 0.01);
    assert(loaded.raw_grams(stone) == 5200);
    assert(loaded.raw_grams(oak_bark) == 600);
    assert(loaded.hotbar[0].kind == SurvivalSlotKind::voxel_object);
    assert(loaded.hotbar[0].object.cells.size() == axe.cells.size());
    std::filesystem::remove_all(tmp_dir);

    std::cout << "SURVIVAL UNIT TESTS PASSED\n";
    return 0;
}
