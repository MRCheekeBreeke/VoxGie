#include "voxgie/settings.hpp"
#include "voxgie/i18n.hpp"
#include "voxgie/social.hpp"
#include <sstream>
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
    GraphicsSettings s; std::ifstream in(path); std::string line;
    bool saw_distance=false, saw_total_distance=false;
    while(std::getline(in,line)) {
        std::istringstream row(line);std::string key,raw,extra;
        if(!(row>>key>>raw) || (row>>extra))continue;
        if(key=="nickname_hex") {std::string nick;if(social_unhex(raw,nick,social_nick_bytes) && valid_nickname(nick))s.nickname=std::move(nick);continue;}
        if(key=="language") {if(valid_language_code(raw))s.language=raw;continue;}
        if(key=="resource_pack") {
            if(raw=="default" || raw=="-") s.resource_pack.clear();
            else if(raw.size()<=64 && raw!="." && raw!=".." && raw.find_first_of("/\\:")==std::string::npos) s.resource_pack=raw;
            continue;
        }
        long long value_ll=0;std::istringstream number(raw);if(!(number>>value_ll) || !number.eof())continue;
        if(value_ll<-2147483647LL || value_ll>2147483647LL)continue;
        const int value=static_cast<int>(value_ll);
        if (key=="distance" && valid_distance(value)) { s.distance=value; saw_distance=true; }
        else if (key=="total_distance" && valid_total_distance(value)) { s.total_distance=value; saw_total_distance=true; }
        else if (key=="lod_distant_x2" && (value==0 || value==1)) s.lod_distant_x2=value!=0;
        else if (key=="clouds" && valid_cloud_mode(value)) s.cloud_mode=value;
        else if (key=="resolution" && (value==240 || value==320 || value==400)) s.resolution=value;
        else if (key=="vsync" && (value==0 || value==1)) s.vsync=value!=0;
        else if (key=="fullscreen" && (value==0 || value==1)) s.fullscreen=value!=0;
        else if (key=="renderer" && (value==0 || value==1 || value==2)) {
#ifdef VOXGIE_HEADLESS_TEST
            s.renderer=value==2?0:value; // Vulkan is disabled; software is test-only
#else
            s.renderer=1; // migrate all legacy backends to OpenGL
#endif
        }
        else if (key=="opengl_present" && (value==0 || value==1)) s.opengl_present=value!=0;
        else if (key=="mouse_sensitivity" && value>=15 && value<=300) s.mouse_sensitivity_pct=value;
        else if (key=="audio_master" && value>=0 && value<=125) s.audio_master_pct=value;
        else if (key=="audio_music" && value>=0 && value<=125) s.audio_music_pct=value;
        else if (key=="audio_world" && value>=0 && value<=125) s.audio_world_pct=value;
        else if (key=="audio_ambience" && value>=0 && value<=125) s.audio_ambience_pct=value;
        else if (key=="audio_ui" && value>=0 && value<=125) s.audio_ui_pct=value;
        else if (key=="hotbar_slot" && value>=0 && value<9) s.hotbar_slot=value;
        else if (key.size()==8 && key.starts_with("hotbar_") && key[7]>='0' && key[7]<='8') {
            if (value>=1 && value<=63) s.hotbar[static_cast<std::size_t>(key[7]-'0')]=static_cast<std::uint8_t>(value);
        }
        else {
            for(std::size_t ai=0;ai<control_action_count;++ai) {
                if(key==control_action_keys[ai]) {
                    if(value>=-8 && value!=0) s.controls[ai]=static_cast<std::int32_t>(value);
                    break;
                }
            }
        }
    }
    if(saw_distance && !saw_total_distance) s.total_distance=s.distance;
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
        out << "distance " << s.distance << "\ntotal_distance " << s.total_distance << "\nlod_distant_x2 " << s.lod_distant_x2 << "\nclouds " << std::clamp(s.cloud_mode,0,3) << "\nresolution " << s.resolution << "\nfullscreen " << s.fullscreen << "\nvsync " << s.vsync << "\nopengl_present " << s.opengl_present << "\nrenderer "
#ifdef VOXGIE_HEADLESS_TEST
            << s.renderer
#else
            << 1
#endif
            << "\nmouse_sensitivity " << std::clamp(s.mouse_sensitivity_pct,15,300)
            << "\naudio_master " << std::clamp(s.audio_master_pct,0,125)
            << "\naudio_music " << std::clamp(s.audio_music_pct,0,125)
            << "\naudio_world " << std::clamp(s.audio_world_pct,0,125)
            << "\naudio_ambience " << std::clamp(s.audio_ambience_pct,0,125)
            << "\naudio_ui " << std::clamp(s.audio_ui_pct,0,125)
            << "\nhotbar_slot " << std::clamp(s.hotbar_slot,0,8) << '\n';
        for(std::size_t hi=0;hi<9;++hi) {
            const int hv = (s.hotbar[hi]>=1 && s.hotbar[hi]<=63) ? int(s.hotbar[hi]) : 1;
            out << "hotbar_" << hi << ' ' << hv << '\n';
        }
        for(std::size_t ai=0;ai<control_action_count;++ai) {
            out << control_action_keys[ai] << ' ' << s.controls[ai] << '\n';
        }
        if(!s.language.empty() && valid_language_code(s.language))out << "language " << s.language << '\n';
        if(!s.resource_pack.empty() && s.resource_pack.find_first_of(" \t/\\:")==std::string::npos)out << "resource_pack " << s.resource_pack << '\n';
        if(!s.nickname.empty() && valid_nickname(s.nickname))out << "nickname_hex " << social_hex(s.nickname) << '\n';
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
