#include "voxgie/settings.hpp"
#include "voxgie/creative_hotbar.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#define CHECK(x) do { if(!(x)) {std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';return 1;} } while(0)
int main(int argc,char** argv) {
    using namespace voxgie;
    if(argc!=2)return 1;
    const std::filesystem::path path=argv[1];std::filesystem::remove(path);
    auto defaults=load_settings(path);
    CHECK(defaults.renderer==1 && !defaults.vsync && !defaults.lod_distant_x2 && !defaults.no_sharp_cubes && defaults.distance==4 && defaults.total_distance==4 && defaults.cloud_mode==static_cast<int>(CloudMode::fancy_realistic));
    CHECK(valid_cloud_mode(0) && valid_cloud_mode(1) && valid_cloud_mode(2) && valid_cloud_mode(3) && !valid_cloud_mode(-1) && !valid_cloud_mode(4));
    CHECK(valid_total_distance(3) && valid_total_distance(64) && valid_total_distance(2048) && !valid_total_distance(2) && !valid_total_distance(4096));
    CHECK(effective_total_distance(16,4)==16 && effective_total_distance(16,512)==512 && effective_total_distance(1024,32)==63 && effective_total_distance(1024,2048)==2048);
    CHECK(effective_total_distance(16,16,true)==32 && effective_total_distance(16,512,true)==1024 && effective_total_distance(16,2048,true)==4096);
    {std::ofstream f(path);f<<"renderer 0\nvsync 1\nvulkan_width 640\n";}
    auto migrated=load_settings(path);
    CHECK(migrated.renderer==1 && migrated.vsync && !migrated.lod_distant_x2 && migrated.distance==4 && migrated.total_distance==4);
    // Legacy config with distance but no total_distance migrates total_distance to match distance.
    {std::ofstream f(path);f<<"renderer 2\nvsync 1\nfullscreen 1\ndistance 32\nvulkan_width 640\n";}
    migrated=load_settings(path);
    CHECK(migrated.renderer==1 && migrated.vsync && migrated.fullscreen && migrated.distance==32 && migrated.total_distance==32);
    migrated.renderer=2;migrated.vsync=false;migrated.distance=16;migrated.total_distance=2048;migrated.lod_distant_x2=true;
    migrated.language="zh";migrated.resource_pack="neon_pack";
    migrated.hotbar_slot=7;migrated.hotbar={63,46,49,56,60,22,23,24,25};
    std::string error;CHECK(save_settings(path,migrated,error));
    {std::ifstream in(path);std::string saved((std::istreambuf_iterator<char>(in)),{});CHECK(saved.find("renderer 1\n")!=std::string::npos && saved.find("distance 16\n")!=std::string::npos && saved.find("total_distance 2048\n")!=std::string::npos && saved.find("lod_distant_x2 1\n")!=std::string::npos && saved.find("language zh\n")!=std::string::npos && saved.find("resource_pack neon_pack\n")!=std::string::npos && saved.find("hotbar_slot 7\n")!=std::string::npos && saved.find("hotbar_0 63\n")!=std::string::npos && saved.find("vulkan_width")==std::string::npos);}
    auto restored=load_settings(path);
    CHECK(restored.renderer==1 && !restored.vsync && restored.lod_distant_x2 && effective_total_distance(restored)==4096 && restored.distance==16 && restored.total_distance==2048 && restored.language=="zh" && restored.resource_pack=="neon_pack" && restored.hotbar_slot==7 && restored.hotbar[0]==63 && restored.hotbar[1]==46 && restored.hotbar[4]==60);
    {std::ofstream f(path);f<<"renderer 99\nvsync 9\nlod_distant_x2 9\ntotal_distance 99999\nclouds 99\nvulkan_width 123\n";}
    auto invalid=load_settings(path);
    CHECK(invalid.renderer==1 && !invalid.vsync && !invalid.lod_distant_x2 && invalid.total_distance==4 && invalid.cloud_mode==static_cast<int>(CloudMode::fancy_realistic));
    for(int cm=0;cm<=3;++cm) {
        GraphicsSettings gs{};
        gs.cloud_mode=cm;
        CHECK(save_settings(path,gs,error));
        auto roundtrip=load_settings(path);
        CHECK(roundtrip.cloud_mode==cm);
    }

    // Catalog-to-hotbar, swap, remove, and cancelled drag behavior.
    {
        std::array<Voxel, 9> slots{1, 2, 0, 0, 0, 0, 0, 0, 0};
        CHECK(creative_hotbar_drop(slots, 7, -1, 2, false) && slots[2] == 7);
        CHECK(creative_hotbar_drop(slots, 1, 0, 1, false) && slots[0] == 2 && slots[1] == 1);
        CHECK(!creative_hotbar_drop(slots, 2, 0, -1, false) && slots[0] == 2);
        CHECK(!creative_hotbar_drop(slots, 2, 0, 0, false) && slots[0] == 2);
        CHECK(creative_hotbar_drop(slots, 2, 0, -1, true) && slots[0] == air);
        CHECK(!creative_hotbar_drop(slots, 7, -1, -1, true));
    }

    // Verify all reformed menu settings, dual keybind slots, and key/mouse chord encoding!
    {
        GraphicsSettings s{};
        s.fov_degrees = 95;
        s.dynamic_fov = false;
        s.window_width = 1600;
        s.window_height = 900;
        s.borderless = true;
        s.lighting_quality = 0;
        s.view_bobbing = false;
        s.ui_scale = 3;
        s.entity_shadows = 1;
        s.brightness_pct = 135;
        s.contrast_pct = 85;
        s.vsync = false;
        s.fps_cap = 144;
        s.audio_players_pct = 42;
        s.mouse_invert_y = true;
        s.log_enabled = false;
        s.log_categories = log_cat_system | log_cat_errors;
        s.no_sharp_cubes = true;
        s.dynamic_leaves = false;
        s.particles_3d = true;
        s.weather_effects = true;
        s.fog_enabled = false;
        s.vignette = false;
        s.fancy_sky = false;
        s.star_density = 3;

        const std::int32_t chord_key = encode_key_combo(static_cast<std::int32_t>('e'), bind_mod_ctrl | bind_mod_shift);
        const std::int32_t chord_sc  = encode_key_combo(sdlk_scancode_mask | 60, bind_mod_alt);
        const std::int32_t chord_ms  = encode_mouse_combo(3, bind_mod_ctrl);
        CHECK(!bind_is_mouse(chord_key) && bind_base_key(chord_key) == 'e' && bind_extract_mods(chord_key) == (bind_mod_ctrl | bind_mod_shift));
        CHECK(!bind_is_mouse(chord_sc)  && bind_base_key(chord_sc) == (sdlk_scancode_mask | 60) && bind_extract_mods(chord_sc) == bind_mod_alt);
        CHECK(bind_is_mouse(chord_ms)   && bind_mouse_button(chord_ms) == 3 && bind_extract_mods(chord_ms) == bind_mod_ctrl);

        s.controls[static_cast<std::size_t>(ControlAction::inventory)] = chord_key;
        s.controls_alt[static_cast<std::size_t>(ControlAction::inventory)] = chord_sc;
        s.controls_alt[static_cast<std::size_t>(ControlAction::place_block)] = chord_ms;
        s.hotbar[3] = 0;
        s.hotbar[8] = 0;

        CHECK(save_settings(path, s, error));
        const auto rt = load_settings(path);
        CHECK(rt.hotbar[3] == 0 && rt.hotbar[8] == 0 && rt.hotbar[0] == 1);
        CHECK(rt.fov_degrees == 95 && !rt.dynamic_fov);
        CHECK(rt.window_width == 1600 && rt.window_height == 900 && rt.borderless);
        CHECK(rt.lighting_quality == 0 && !rt.view_bobbing && rt.ui_scale == 3 && rt.entity_shadows == 1);
        CHECK(rt.brightness_pct == 135 && rt.contrast_pct == 85 && !rt.vsync && rt.fps_cap == 144);
        CHECK(rt.audio_players_pct == 42 && rt.mouse_invert_y);
        CHECK(!rt.log_enabled && rt.log_categories == (log_cat_system | log_cat_errors));
        CHECK(rt.no_sharp_cubes);
        CHECK(!rt.dynamic_leaves && rt.particles_3d && rt.weather_effects);
        CHECK(!rt.fog_enabled && !rt.vignette && !rt.fancy_sky && rt.star_density == 3);
        CHECK(rt.controls[static_cast<std::size_t>(ControlAction::inventory)] == chord_key);
        CHECK(rt.controls_alt[static_cast<std::size_t>(ControlAction::inventory)] == chord_sc);
        CHECK(rt.controls_alt[static_cast<std::size_t>(ControlAction::place_block)] == chord_ms);
    }
    std::filesystem::remove(path);std::cout<<"Legacy renderer settings, total_distance migration, 4-mode clouds, dual/chord binds, and reformed menu settings verified\n";
}
