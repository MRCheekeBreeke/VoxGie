#pragma once
#include "voxgie/world.hpp"
#include <filesystem>
#include <array>
#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
namespace voxgie {
inline constexpr std::array<int,26> distance_steps = {3,4,5,6,7,8,9,10,12,14,16,18,20,24,28,32,48,64,86,128,192,256,384,512,768,1024};
inline constexpr std::array<int,28> total_distance_steps = {3,4,5,6,7,8,9,10,12,14,16,18,20,24,28,32,48,64,86,128,192,256,384,512,768,1024,1536,2048};
inline constexpr std::array<std::pair<int,int>,9> window_resolution_steps = {{
    {640, 360}, {854, 480}, {960, 540}, {1280, 720}, {1366, 768},
    {1600, 900}, {1920, 1080}, {2560, 1440}, {3840, 2160}
}};
// Minimum (index 0) = 0 (Unlimited FPS), intermediate = cap, Maximum (last index) = -1 (VSync)
inline constexpr std::array<int,9> fps_slider_steps = {0, 30, 60, 90, 120, 144, 165, 240, -1};

// Bound the native full-detail loaded radius independently of distant LOD rings.
inline constexpr int max_effective_distance = 63;
inline bool valid_distance(int n) { return std::find(distance_steps.begin(),distance_steps.end(),n)!=distance_steps.end(); }
inline bool valid_total_distance(int n) { return std::find(total_distance_steps.begin(),total_distance_steps.end(),n)!=total_distance_steps.end(); }
inline bool valid_fps_cap(int n) { return n == 0 || n == 30 || n == 60 || n == 90 || n == 120 || n == 144 || n == 165 || n == 240; }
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
//   == 0: unbound
//   < 0 : -SDL_MouseButton (-1 = Left, -2 = Middle, -3 = Right, -4 = X1, -5 = X2) without modifiers
//   > 0 : key or mouse chord with optional modifier flags in bits 25..28:
//         bit 25 = Ctrl, bit 26 = Shift, bit 27 = Alt, bit 28 = MouseButton (btn in bits 0..7)
//         otherwise base keycode is (code & ~bind_meta_mask), preserving (1<<30) SDLK_SCANCODE_MASK!
inline constexpr std::int32_t sdlk_scancode_mask = (1 << 30);
inline constexpr std::int32_t bind_mod_ctrl      = (1 << 25);
inline constexpr std::int32_t bind_mod_shift     = (1 << 26);
inline constexpr std::int32_t bind_mod_alt       = (1 << 27);
inline constexpr std::int32_t bind_mouse_bit     = (1 << 28);
inline constexpr std::int32_t bind_mod_mask      = bind_mod_ctrl | bind_mod_shift | bind_mod_alt;
inline constexpr std::int32_t bind_meta_mask     = bind_mod_mask | bind_mouse_bit;

inline constexpr std::int32_t bind_extract_mods(std::int32_t code) noexcept {
    return (code > 0) ? (code & bind_mod_mask) : 0;
}
inline constexpr bool bind_is_mouse(std::int32_t code) noexcept {
    return code < 0 || (code > 0 && (code & bind_mouse_bit) != 0);
}
inline constexpr int bind_mouse_button(std::int32_t code) noexcept {
    return (code < 0) ? static_cast<int>(-code) : static_cast<int>(code & 0xFF);
}
inline constexpr std::int32_t bind_base_key(std::int32_t code) noexcept {
    return (code > 0 && (code & bind_mouse_bit) == 0) ? (code & ~bind_meta_mask) : 0;
}
inline constexpr std::int32_t encode_key_combo(std::int32_t base_key, std::int32_t mods) noexcept {
    return (base_key > 0) ? ((base_key & ~bind_meta_mask) | (mods & bind_mod_mask)) : 0;
}
inline constexpr std::int32_t encode_mouse_combo(int btn, std::int32_t mods) noexcept {
    if (btn < 1 || btn > 5) return 0;
    const std::int32_t m = mods & bind_mod_mask;
    return (m == 0) ? -static_cast<std::int32_t>(btn)
                    : (bind_mouse_bit | m | static_cast<std::int32_t>(btn));
}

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

inline constexpr std::array<const char*, control_action_count> control_alt_action_keys = {
    "bind_alt_forward",
    "bind_alt_back",
    "bind_alt_left",
    "bind_alt_right",
    "bind_alt_jump",
    "bind_alt_sneak",
    "bind_alt_sprint",
    "bind_alt_attack",
    "bind_alt_place",
    "bind_alt_pick",
    "bind_alt_inventory",
    "bind_alt_camera",
    "bind_alt_debug"
};

enum class CloudMode : int {
    off = 0,            // 1) Disabled
    fast_2d = 1,        // 2) Fast (2D Texture)
    balanced_voxel = 2, // 3) Balanced (Volumetric, Static World Voxels fading opacity)
    fancy_realistic = 3 // 4) Fancy (Hyper-realistic multi-scattering clouds)
};
constexpr bool valid_cloud_mode(int m) noexcept { return m >= 0 && m <= 3; }

// Session log category filter bitmask
inline constexpr std::uint32_t log_cat_system  = (1u << 0); // session_start/end, hardware, gpu_init, audio_init
inline constexpr std::uint32_t log_cat_perf    = (1u << 1); // frame_timing
inline constexpr std::uint32_t log_cat_network = (1u << 2); // connect/disconnect, request/request_batch
inline constexpr std::uint32_t log_cat_chunks  = (1u << 3); // local_chunk_snapshot / batch
inline constexpr std::uint32_t log_cat_world   = log_cat_chunks;
inline constexpr std::uint32_t log_cat_errors  = (1u << 4); // error, fatal_exception, protocol_error
inline constexpr std::uint32_t log_cat_all     = 0x1Fu;

struct GraphicsSettings {
    std::string nickname; // empty: server assigns a unique name
    std::string language = "en"; // UI language code: en, ru, de, es, zh, zoomer, ...
    std::string resource_pack; // empty = default assets/; otherwise folder under resourcepacks/
    int fov_degrees = 70; // 30..110 degrees
    bool dynamic_fov = true; // speed/sprint/flight dynamic FOV kick
    int distance = 4; // native-detail chunk radius around player (capped at max_effective_distance)
    int total_distance = 4; // overall render distance in chunks (extended beyond native radius via LOD)
    bool lod_distant_x2 = false; // experimental 2x distant LOD horizon multiplier
    bool no_sharp_cubes = false; // experimental non-voxel organic geometry & shading smoothing (visual only)
    int cloud_mode = static_cast<int>(CloudMode::fancy_realistic); // 0=Off, 1=Fast 2D, 2=Balanced Voxel, 3=Fancy Realistic
    bool dynamic_leaves = true;  // Game Elements: false = Static, true = Dynamic wind sway (visual only)
    bool particles_3d = false;   // Game Elements: 3D particles (reserved/locked)
    bool weather_effects = false;// Game Elements: Weather effects (reserved/locked)
    bool fog_enabled = true;     // Game Elements: Atmospheric fog toggle
    bool vignette = true;        // Game Elements: Subtle screen-space gameplay vignette
    bool fancy_sky = true;       // Game Elements: Atmospheric sky gradient & stars (false = solid color by time of day)
    int star_density = 2;        // Game Elements: 0=None, 1=Low, 2=Normal, 3=High (locked when fancy_sky is off)
    int resolution = 320; // raycast fixture width, 240/320/400
    int window_width = 960;
    int window_height = 540;
    bool fullscreen = false;
    bool borderless = false;
    int lighting_quality = 1; // 0 = Fast (per-voxel lighting), 1 = Fancy (smooth soft lighting)
    bool view_bobbing = true; // camera walk/sprint bobbing
    int ui_scale = 0;         // 0 = Auto, 1 = Small, 2 = Normal, 3 = Large
    int entity_shadows = 2;   // 0 = Off, 1 = Fast, 2 = Fancy
    int brightness_pct = 100; // 0..200%
    int contrast_pct = 100;   // 50..150%
#ifdef VOXGIE_HEADLESS_TEST
    bool vsync = true;
#else
    bool vsync = false; // uncapped unless the user enables synchronization
#endif
    int fps_cap = 0; // 0 = Unlimited (when !vsync), or 30/60/90/120/144/165/240
    bool opengl_present = false; // legacy SDL presentation preference
#ifdef VOXGIE_HEADLESS_TEST
    int renderer = 0; // test fixture only
#else
    int renderer = 1; // only OpenGL is available in the game
#endif
    int mouse_sensitivity_pct = 100; // 15..300%
    bool mouse_invert_y = false;
    int audio_master_pct = 90;       // 0..125%
    int audio_music_pct = 85;        // 0..125%
    int audio_world_pct = 100;       // 0..125% (voxels: breaking, placing, debris, water)
    int audio_ambience_pct = 85;     // 0..125% (wind, birds, crickets, caves)
    int audio_players_pct = 100;     // 0..125% (player footsteps, jumps, landings, foley)
    int audio_ui_pct = 80;           // 0..125%
    bool log_enabled = true;
    std::uint32_t log_categories = log_cat_all;
    int hotbar_slot = 5;             // 0..8
    std::array<Voxel, 9> hotbar = {1, 3, 7, 8, 4, 22, 23, 24, 25};
    std::array<std::int32_t, control_action_count> controls = default_control_bindings;
    std::array<std::int32_t, control_action_count> controls_alt{};

    std::int32_t binding(ControlAction a, int slot = 0) const noexcept {
        const auto idx = static_cast<std::size_t>(a);
        return (slot == 1) ? controls_alt[idx] : controls[idx];
    }
    void set_binding(ControlAction a, std::int32_t code, int slot = 0) noexcept {
        const auto idx = static_cast<std::size_t>(a);
        if (slot == 1) controls_alt[idx] = code;
        else controls[idx] = code;
    }
    void reset_controls() noexcept {
        mouse_sensitivity_pct = 100;
        mouse_invert_y = false;
        controls = default_control_bindings;
        controls_alt.fill(0);
    }
    void reset_audio() noexcept {
        audio_master_pct = 90;
        audio_music_pct = 85;
        audio_world_pct = 100;
        audio_ambience_pct = 85;
        audio_players_pct = 100;
        audio_ui_pct = 80;
    }
    double mouse_sensitivity_scale() const noexcept {
        return static_cast<double>(std::clamp(mouse_sensitivity_pct, 15, 300)) * 0.01;
    }
    std::size_t fps_slider_index() const noexcept {
        if (vsync) return fps_slider_steps.size() - 1;
        if (fps_cap <= 0) return 0;
        for (std::size_t i = 1; i + 1 < fps_slider_steps.size(); ++i) {
            if (fps_slider_steps[i] >= fps_cap) return i;
        }
        return fps_slider_steps.size() - 2;
    }
};
inline int effective_total_distance(const GraphicsSettings& s) {
    return effective_total_distance(s.distance, s.total_distance, s.lod_distant_x2);
}
GraphicsSettings load_settings(const std::filesystem::path& path);
bool save_settings(const std::filesystem::path& path, const GraphicsSettings& value, std::string& error);
}
