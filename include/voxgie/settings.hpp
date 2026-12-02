#pragma once
#include <filesystem>
#include <string>
namespace voxgie {
struct GraphicsSettings {
    int distance = 4; // chunk radius, 2..5
    int resolution = 320; // raycast width, 240/320/400
    bool fullscreen = false;
    bool opengl_present = false; // CPU raycast scene; OpenGL is only the SDL presentation backend.
};
GraphicsSettings load_settings(const std::filesystem::path& path);
bool save_settings(const std::filesystem::path& path, const GraphicsSettings& value, std::string& error);
}
