#pragma once
#include <filesystem>
#include <array>
#include <algorithm>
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
struct GraphicsSettings {
    std::string nickname; // empty: server assigns a unique name
    std::string language = "en"; // UI language code: en, ru, de, es, zh, zoomer
    std::string resource_pack; // empty = default assets/; otherwise folder under resourcepacks/
    int distance = 4; // native-detail chunk radius around player (capped at max_effective_distance)
    int total_distance = 4; // overall render distance in chunks (extended beyond native radius via LOD)
    bool lod_distant_x2 = false; // experimental 2x distant LOD horizon multiplier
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
};
inline int effective_total_distance(const GraphicsSettings& s) {
    return effective_total_distance(s.distance, s.total_distance, s.lod_distant_x2);
}
GraphicsSettings load_settings(const std::filesystem::path& path);
bool save_settings(const std::filesystem::path& path, const GraphicsSettings& value, std::string& error);
}
