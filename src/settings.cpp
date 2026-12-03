#include "voxgie/settings.hpp"
#include <fstream>
#include <atomic>
#include <cstdint>
#include <system_error>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif
namespace voxgie {
GraphicsSettings load_settings(const std::filesystem::path& path) {
    GraphicsSettings s; std::ifstream in(path); std::string key; int value;
    while (in >> key >> value) {
        if (key=="distance" && valid_distance(value)) s.distance=value;
        else if (key=="resolution" && (value==240 || value==320 || value==400)) s.resolution=value;
        else if (key=="vulkan_width" && (value==480 || value==640 || value==960)) s.vulkan_width=value;
        else if (key=="vsync" && (value==0 || value==1)) s.vsync=value!=0;
        else if (key=="fullscreen" && (value==0 || value==1)) s.fullscreen=value!=0;
        else if (key=="renderer" && (value==0 || value==1 || value==2)) {
#ifdef VOXGIE_HEADLESS_TEST
            s.renderer=value;
#else
            s.renderer=value==0?1:value; // migrate old RayCast settings
#endif
        }
        else if (key=="opengl_present" && (value==0 || value==1)) s.opengl_present=value!=0;
    }
    return s;
}
bool save_settings(const std::filesystem::path& path, const GraphicsSettings& s, std::string& error) {
    static std::atomic<std::uint64_t> sequence{0};
#ifdef _WIN32
    auto pid=GetCurrentProcessId();
#else
    auto pid=getpid();
#endif
    auto tmp=path; tmp += ".tmp-"+std::to_string(pid)+"-"+std::to_string(sequence++);
    {
        std::ofstream out(tmp,std::ios::trunc);
        if (!out) { error="Cannot write settings"; return false; }
        out << "distance " << s.distance << "\nresolution " << s.resolution << "\nvulkan_width " << s.vulkan_width << "\nfullscreen " << s.fullscreen << "\nvsync " << s.vsync << "\nopengl_present " << s.opengl_present << "\nrenderer " << s.renderer << '\n';
        out.close();
        if (!out) { std::error_code ignored; std::filesystem::remove(tmp,ignored); error="Cannot write settings"; return false; }
    }
#ifdef _WIN32
    if (!MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) { std::error_code ignored; std::filesystem::remove(tmp,ignored); error="Cannot replace settings"; return false; }
#else
    std::error_code ec; std::filesystem::rename(tmp,path,ec);
    if (ec) { std::error_code ignored; std::filesystem::remove(tmp,ignored); error=ec.message(); return false; }
#endif
    return true;
}
}
