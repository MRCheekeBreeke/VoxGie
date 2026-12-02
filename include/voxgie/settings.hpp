#pragma once
#include <filesystem>
#include <array>
#include <algorithm>
#include <string>
namespace voxgie {
inline constexpr std::array<int,26> distance_steps = {3,4,5,6,7,8,9,10,12,14,16,18,20,24,28,32,48,64,86,128,192,256,384,512,768,1024};
// X/Z fit within 64 chunks; vertical streaming is temporarily capped at 63.
inline constexpr int max_effective_distance = 63;
inline bool valid_distance(int n) { return std::find(distance_steps.begin(),distance_steps.end(),n)!=distance_steps.end(); }
inline int effective_distance(int n) { return std::min(n,max_effective_distance); }
struct GraphicsSettings {
    int distance = 4; // requested radius; vertical streaming has a temporary cap
    int resolution = 320; // raycast width, 240/320/400
    bool fullscreen = false;
    bool opengl_present = false; // legacy SDL presentation preference
    int renderer = 0; // 0=CPU raycast, 1=OpenGL, 2=Vulkan
};
GraphicsSettings load_settings(const std::filesystem::path& path);
bool save_settings(const std::filesystem::path& path, const GraphicsSettings& value, std::string& error);
}
