#pragma once
#include <filesystem>
#include <array>
#include <algorithm>
#include <string>
namespace voxgie {
inline constexpr std::array<int,26> distance_steps = {3,4,5,6,7,8,9,10,12,14,16,18,20,24,28,32,48,64,86,128,192,256,384,512,768,1024};
// Bound the loaded radius independently of the much larger world extent.
inline constexpr int max_effective_distance = 63;
inline bool valid_distance(int n) { return std::find(distance_steps.begin(),distance_steps.end(),n)!=distance_steps.end(); }
inline int effective_distance(int n) { return std::min(n,max_effective_distance); }
struct GraphicsSettings {
    std::string nickname; // empty: server assigns a unique name
    int distance = 4; // requested radius; actual streaming has a temporary cap
    int resolution = 320; // raycast width, 240/320/400
    int vulkan_width = 960; // 480, 640 or 960; lower resolution reduces readback cost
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
    int renderer = 1; // OpenGL by default; 2=experimental Vulkan
#endif
};
GraphicsSettings load_settings(const std::filesystem::path& path);
bool save_settings(const std::filesystem::path& path, const GraphicsSettings& value, std::string& error);
}
