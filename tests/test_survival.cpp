#include "voxgie/survival.hpp"
#include "voxgie/player_position_store.hpp"

#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <fstream>
#include <cmath>
#include <filesystem>
#include <iostream>

using namespace voxgie;

int main() {
    // 1. Fresh state starts with 100 HP / Stamina / Oxygen / Hunger and alive
    SurvivalState st{};
    assert(std::abs(st.stats.hp - 100.0) < 1e-6);
    assert(std::abs(st.stats.stamina - 100.0) < 1e-6);
    assert(std::abs(st.stats.oxygen - 100.0) < 1e-6);
    assert(std::abs(st.stats.hunger - 100.0) < 1e-6);
    assert(!st.stats.dead);

    // 2. Small hop (<= 3.0 m -> <= 77 vox/s) deals zero fall damage
    const double safe_dmg = step_survival_vitals(st, 0.05, false, 0.0, false, false, false, 72.0, 20.0);
    assert(safe_dmg == 0.0);
    assert(std::abs(st.stats.hp - 100.0) < 1e-6);

    // 3. Medium fall (~8 m -> ~125 vox/s) deals noticeable damage and triggers hit flash
    const double mid_dmg = step_survival_vitals(st, 0.05, false, 0.0, false, false, false, 125.0, 20.0);
    assert(mid_dmg > 25.0 && mid_dmg < 70.0);
    assert(st.stats.hp < 75.0 && !st.stats.dead);
    assert(st.stats.damage_flash > 0.2);

    // 4. Water cushions high fall completely
    const double hp_before_water = st.stats.hp;
    const double water_dmg = step_survival_vitals(st, 0.05, true, 0.0, false, true, false, 190.0, 20.0);
    assert(water_dmg == 0.0);
    assert(std::abs(st.stats.hp - hp_before_water) < 1e-6);

    // 5. Lethal fall (~16 m -> ~177 vox/s) kills the player; respawn restores full vitals
    SurvivalState lethal{};
    step_survival_vitals(lethal, 0.05, false, 0.0, false, false, false, 180.0, 20.0);
    assert(lethal.stats.dead && lethal.stats.hp == 0.0);
    lethal.respawn();
    assert(!lethal.stats.dead && std::abs(lethal.stats.hp - 100.0) < 1e-6);

    // 6. Underwater oxygen depletion and drowning damage
    SurvivalState diver{};
    for (int i = 0; i < 180; ++i) {
        step_survival_vitals(diver, 0.1, true, 12.0, false, true, false, 0.0, 10.0);
    }
    assert(diver.stats.oxygen == 0.0);
    assert(diver.stats.hp < 90.0);

    // 7. Sprint stamina drain and exhaustion gate
    SurvivalState runner{};
    for (int i = 0; i < 120; ++i) {
        step_survival_vitals(runner, 0.1, false, 58.0, true, false, false, 0.0, 20.0);
    }
    assert(runner.stats.sprint_exhausted);

    // 8. Persistence round-trip (VOXGIE_SURVIVAL_V2)
    const auto tmp_file = std::filesystem::temp_directory_path() / "voxgie_test_survival_v2.cfg";
    st.stats.hp = 63.5;
    st.stats.stamina = 42.0;
    st.stats.oxygen = 81.25;
    assert(save_survival_state(tmp_file, st, Point{12.5, 48.0, -33.25}, 1.25, -0.35, true));

    SurvivalState loaded{};
    Point lpos{};
    double lyaw = 0.0, lpitch = 0.0;
    bool has_pose = false;
    assert(load_survival_state(tmp_file, loaded, &lpos, &lyaw, &lpitch, &has_pose));
    assert(has_pose);
    assert(std::abs(loaded.stats.hp - 63.5) < 1e-3);
    assert(std::abs(loaded.stats.stamina - 42.0) < 1e-3);
    assert(std::abs(loaded.stats.oxygen - 81.25) < 1e-3);
    assert(std::abs(loaded.stats.hunger - 100.0) < 1e-3);
    assert(std::abs(lpos.x - 12.5) < 1e-3 && std::abs(lpos.z + 33.25) < 1e-3);

    // V1 saves used hp, oxygen, hunger, stamina; discarded inventory must not alter vitals.
    {
        std::ofstream old(tmp_file, std::ios::trunc);
        old << "VOXGIE_SURVIVAL_V1\nSTATS 50 20 30 80 0\nPOSE 1 2 3 0.5 0.25\nGRAMS 1 500\n";
    }
    assert(load_survival_state(tmp_file, loaded, &lpos, &lyaw, &lpitch, &has_pose));
    assert(loaded.stats.hp == 50 && loaded.stats.oxygen == 20 && loaded.stats.stamina == 80);
    assert(loaded.stats.hunger == 100 && has_pose && lpos.x == 1);
    const auto world = std::filesystem::temp_directory_path() / "voxgie_test_survival_position_migration";
    std::filesystem::remove_all(world);
    std::filesystem::create_directories(world);
    std::filesystem::copy_file(tmp_file, world / "survival.cfg");
    assert(migrate_local_survival_position(world));
    PlayerPositionStore positions(world);
    Point saved{};
    assert(positions.load("local-host", saved) && saved.x == 1 && saved.y == 2 && saved.z == 3);
    assert(positions.save("local-host", Point{20,30,40}));
    assert(migrate_local_survival_position(world));
    assert(positions.load("local-host", saved) && saved.x == 20 && saved.y == 30 && saved.z == 40);
    const auto profile = world / "players" / (social_hex("local-host") + ".pos");
    { std::ofstream bad(profile, std::ios::trunc); bad << "invalid"; }
    assert(migrate_local_survival_position(world));
    assert(!positions.load("local-host", saved)); // corrupt existing profiles are not overwritten
    std::filesystem::remove_all(world);
    std::filesystem::remove(tmp_file);

    std::cout << "SURVIVAL UNIT TESTS PASSED\n";
    return 0;
}
