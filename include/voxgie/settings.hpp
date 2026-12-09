#pragma once
#include <filesystem>
#include <array>
#include <algorithm>
#include <cstdint>
#include <string>
namespace voxgie {
inline constexpr std::array<int,26> distance_steps = {3,4,5,6,7,8,9,10,12,14,16,18,20,24,28,32,48,64,86,128,192,256,384,512,768,1024};
inline constexpr std::array<int,28> total_distance_steps = {3,4,5,6,7,8,9,10,12,14,16,18,20,24,28,32,48,64,86,128,192,256,384,512,768,1024,1536,2048};
// Bound the native full-detail loaded radius independently of distant LOD rings.
inline constexpr int max_effective_distance = 63;
inline bool valid_distance(int n) { return std::find(distance_steps.begin(),distance_steps.end(),n)!=distance_steps.end(); }
inline bool valid_total_distance(int n) { return std::find(total_distance_steps.begin(),total_distance_steps.end(),n)!=total_distance_steps.end(); }
inline int effective_distance(int n) { return std::min(n,max_effective_distance); }
inline int effective_total_distance(int native_distance, int total_distance, bool lod_distant_x2 = false) {
    const int base = std::max(effective_distance(native_distance), total_distance);
    return lod_distant_x2 ? std::min(base * 2, 4096) : base;
}

enum class ControlAction : std::size_t {
    move_forward = 0,
    move_back,
    move_left,
    move_right,
    jump,
    sneak,
    sprint,
    attack_break,
    place_block,
    pick_block,
    inventory,
    camera_mode,
    debug_overlay,
    count
};

inline constexpr std::size_t control_action_count = static_cast<std::size_t>(ControlAction::count);

// Binding code convention (SDL2-compatible without requiring SDL headers here):
//   > 0 : SDL_Keycode (ASCII lowercase or (1<<30)|SDL_Scancode)
//   < 0 : -SDL_MouseButton (-1 = Left, -2 = Middle, -3 = Right, -4 = X1, -5 = X2)
//   == 0: unbound
inline constexpr std::int32_t sdlk_scancode_mask = (1 << 30);
inline constexpr std::array<std::int32_t, control_action_count> default_control_bindings = {
    static_cast<std::int32_t>('w'),                 // move_forward
    static_cast<std::int32_t>('s'),                 // move_back
    static_cast<std::int32_t>('a'),                 // move_left
    static_cast<std::int32_t>('d'),                 // move_right
    static_cast<std::int32_t>(' '),                 // jump (double-tap toggles creative flight)
    sdlk_scancode_mask | 225,                       // sneak (SDLK_LSHIFT)
    sdlk_scancode_mask | 224,                       // sprint (SDLK_LCTRL)
    -1,                                             // attack_break (SDL_BUTTON_LEFT)
    -3,                                             // place_block (SDL_BUTTON_RIGHT)
    -2,                                             // pick_block (SDL_BUTTON_MIDDLE)
    static_cast<std::int32_t>('e'),                 // inventory / block catalog
    sdlk_scancode_mask | 62,                        // camera_mode (SDLK_F5)
    sdlk_scancode_mask | 60                         // debug_overlay (SDLK_F3)
};

inline constexpr std::array<const char*, control_action_count> control_action_keys = {
    "bind_forward",
    "bind_back",
    "bind_left",
    "bind_right",
    "bind_jump",
    "bind_sneak",
    "bind_sprint",
    "bind_attack",
    "bind_place",
    "bind_pick",
    "bind_inventory",
    "bind_camera",
    "bind_debug"
};

enum class CloudMode : int {
    off = 0,            // 1) Disabled
    fast_2d = 1,        // 2) Fast (2D Texture)
    balanced_voxel = 2, // 3) Balanced (Volumetric, Static World Voxels fading opacity)
    fancy_realistic = 3 // 4) Fancy (Hyper-realistic multi-scattering clouds)
};
constexpr bool valid_cloud_mode(int m) noexcept { return m >= 0 && m <= 3; }

struct GraphicsSettings {
    std::string nickname; // empty: server assigns a unique name
    std::string language = "en"; // UI language code: en, ru, de, es, zh, zoomer
    std::string resource_pack; // empty = default assets/; otherwise folder under resourcepacks/
    int distance = 4; // native-detail chunk radius around player (capped at max_effective_distance)
    int total_distance = 4; // overall render distance in chunks (extended beyond native radius via LOD)
    bool lod_distant_x2 = false; // experimental 2x distant LOD horizon multiplier
    int cloud_mode = static_cast<int>(CloudMode::fancy_realistic); // 0=Off, 1=Fast 2D, 2=Balanced Voxel, 3=Fancy Realistic
    int resolution = 320; // raycast width, 240/320/400
    bool fullscreen = false;
#ifdef VOXGIE_HEADLESS_TEST
    bool vsync = true;
#else
    bool vsync = false; // uncapped unless the user enables synchronization
#endif
    bool opengl_present = false; // legacy SDL presentation preference
#ifdef VOXGIE_HEADLESS_TEST
    int renderer = 0; // test fixture only
#else
    int renderer = 1; // only OpenGL is available in the game
#endif
    int mouse_sensitivity_pct = 100; // 15..300%
    int audio_master_pct = 90;       // 0..125%
    int audio_music_pct = 85;        // 0..125%
    int audio_world_pct = 100;       // 0..125%
    int audio_ambience_pct = 85;     // 0..125%
    int audio_ui_pct = 80;           // 0..125%
    int hotbar_slot = 5;             // 0..8
    std::array<std::uint8_t, 9> hotbar = {1, 3, 7, 8, 4, 22, 23, 24, 25};
    std::array<std::int32_t, control_action_count> controls = default_control_bindings;

    std::int32_t binding(ControlAction a) const noexcept {
        return controls[static_cast<std::size_t>(a)];
    }
    void set_binding(ControlAction a, std::int32_t code) noexcept {
        controls[static_cast<std::size_t>(a)] = code;
    }
    void reset_controls() noexcept {
        mouse_sensitivity_pct = 100;
        controls = default_control_bindings;
    }
    void reset_audio() noexcept {
        audio_master_pct = 90;
        audio_music_pct = 85;
        audio_world_pct = 100;
        audio_ambience_pct = 85;
        audio_ui_pct = 80;
    }
    double mouse_sensitivity_scale() const noexcept {
        return static_cast<double>(std::clamp(mouse_sensitivity_pct, 15, 300)) * 0.01;
    }
};
inline int effective_total_distance(const GraphicsSettings& s) {
    return effective_total_distance(s.distance, s.total_distance, s.lod_distant_x2);
}
GraphicsSettings load_settings(const std::filesystem::path& path);
bool save_settings(const std::filesystem::path& path, const GraphicsSettings& value, std::string& error);
}
