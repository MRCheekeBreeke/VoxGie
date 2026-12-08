#include "voxgie/world.hpp"
#include "voxgie/generators.hpp"
#include "voxgie/world_catalog.hpp"
#include "voxgie/assets.hpp"
#include "voxgie/i18n.hpp"
#include "voxgie/splashes.hpp"
#include "voxgie/ui_glyphs.hpp"
#include "voxgie/player.hpp"
#include "voxgie/protocol.hpp"
#include "voxgie/player_model.hpp"
#include "voxgie/player_interpolation.hpp"
#include "voxgie/server.hpp"
#include "voxgie/local_transport.hpp"
#include "voxgie/secure_transport.hpp"
#include "voxgie/session_log.hpp"
#include "voxgie/social.hpp"
#include "voxgie/settings.hpp"
#include "voxgie/lod.hpp"
#include "voxgie/chunk_order.hpp"
#include "voxgie/cache_prune.hpp"
#include "voxgie/mesh.hpp"
#include "voxgie/mesh_arena.hpp"
#include "voxgie/mesh_eviction.hpp"
#include "voxgie/mesh_lookup.hpp"
#include "voxgie/drawable_meshes.hpp"
#include "voxgie/scan_budget.hpp"
#include "voxgie/frustum.hpp"
#include "voxgie/entity_stream.hpp"
#include "voxgie/entity_interpolation.hpp"
#include "voxgie/entity_mesh.hpp"
#include "voxgie/ambient.hpp"
#include "voxgie/audio.hpp"
#include "voxgie/light.hpp"
#include "voxgie/storage.hpp"
#include "materials.hpp"
#include "sdl_audio_output.hpp"
#include <SDL.h>
#include <SDL_opengl.h>
#ifdef VOXGIE_VULKAN_FIXTURE
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#endif
#include "voxgie/net.hpp"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace voxgie;

#include "client_world_cache.hpp"

namespace {

#include "client_network.hpp"
#include "client_workers.hpp"

#ifdef VOXGIE_HEADLESS_TEST
std::uint32_t rgb(int r,int g,int b) { return 0xff000000u|(std::uint32_t(std::clamp(r,0,255))<<16)|(std::uint32_t(std::clamp(g,0,255))<<8)|std::clamp(b,0,255); }
#endif
#include "gl_scene.inc"
#ifdef VOXGIE_VULKAN_FIXTURE
#include "vulkan_scene.inc"
#endif
#ifdef VOXGIE_HEADLESS_TEST
// Integration fixtures exercise game logic without a display or graphics driver.
#include "../tests/software_scene_fixture.inc"
#endif
#include "client_ui.hpp"

} // namespace

int main(int argc, char** argv) {
    unsigned port=0, smoke_seconds=3;
    std::string screenshot, early_screenshot, host="127.0.0.1";
    bool exercise=false, fly_smoke=false, graphics_smoke=false, debug_smoke=false, brush_smoke=false, jump_smoke=false,
         gl_smoke=false, external=false, menu_smoke=false, experimental_smoke=false, loading_smoke=false,
         lan_smoke=false, discover_smoke=false, social_smoke=false, social_menu_smoke=false, worlds_smoke=false,
         third_person_smoke=false;
    std::filesystem::path world_path, worlds_dir, settings_path, secure_key, cert_file, private_file, server_cert;
    std::string nickname_override, secure_identity;
    bool session_logging=true;

    for(int i=1;i<argc;++i) {
        std::string arg=argv[i];
        if(arg=="--port" && i+1<argc) { try { auto s=std::string(argv[++i]); std::size_t n; auto p=std::stoul(s,&n); if(n!=s.size()||p==0||p>65535) throw std::out_of_range("port"); port=static_cast<unsigned>(p); external=true; } catch(...) { std::cerr<<"Invalid port\n";return 1; } }
        else if(arg=="--host" && i+1<argc) host=argv[++i];
        else if(arg=="--secure-key") {
            if(i+1>=argc || !secure_key.empty() || !argv[i+1][0] || std::string(argv[i+1]).starts_with("--")) {std::cerr<<"--secure-key requires one key file\n";return 1;}
            secure_key=argv[++i];
        }
        else if(arg=="--certificate" || arg=="--private-key" || arg=="--server-cert") {
            auto& path=arg=="--certificate"?cert_file:arg=="--private-key"?private_file:server_cert;
            if(i+1>=argc || !path.empty() || !argv[i+1][0] || std::string(argv[i+1]).starts_with("--")) {std::cerr<<arg<<" requires one file\n";return 1;}
            path=argv[++i];
        }
        else if(arg=="--identity") {
            if(i+1>=argc || !secure_identity.empty() || !voxgie::valid_secure_identity(argv[i+1])) {std::cerr<<"--identity requires one valid identity\n";return 1;}
            secure_identity=argv[++i];
        }
        else if(arg=="--nickname" && i+1<argc) {nickname_override=argv[++i];if(!valid_nickname(nickname_override)) {std::cerr<<"Invalid nickname\n";return 1;}}
        else if(arg=="--no-session-log") session_logging=false;
        else if(arg=="--world" && i+1<argc) world_path=argv[++i];
        else if(arg=="--worlds-dir" && i+1<argc) worlds_dir=argv[++i];
        else if(arg=="--settings" && i+1<argc) settings_path=argv[++i];
        else if(arg=="--smoke" && i+1<argc) screenshot=argv[++i];
        else if(arg=="--smoke-seconds" && i+1<argc) {
            try { auto n=std::stoul(argv[++i]); if(n<1 || n>60) throw std::out_of_range("duration"); smoke_seconds=static_cast<unsigned>(n); }
            catch(...) { std::cerr<<"Invalid smoke duration\n";return 1; }
        }
        else if(arg=="--early-smoke" && i+1<argc) early_screenshot=argv[++i];
        else if(arg=="--exercise") exercise=true;
        else if(arg=="--fly-smoke") fly_smoke=true;
        else if(arg=="--graphics-smoke") graphics_smoke=true;
        else if(arg=="--debug-smoke") debug_smoke=true;
        else if(arg=="--brush-smoke") brush_smoke=true;
        else if(arg=="--jump-smoke") jump_smoke=true;
        else if(arg=="--gl-smoke") gl_smoke=true;
        else if(arg=="--menu-smoke") menu_smoke=true;
        else if(arg=="--experimental-smoke") experimental_smoke=true;
        else if(arg=="--loading-smoke") loading_smoke=true;
        else if(arg=="--lan-smoke") lan_smoke=true;
        else if(arg=="--discover-smoke") discover_smoke=true;
        else if(arg=="--social-smoke") social_smoke=true;
        else if(arg=="--social-menu-smoke") {social_menu_smoke=true;social_smoke=true;}
        else if(arg=="--worlds-smoke") worlds_smoke=true;
        else if(arg=="--third-person-smoke") third_person_smoke=true;
        else if(arg=="--skin" && i+1<argc) {
            PlayerSkin custom_skin=PlayerSkin::default_human();
            if(!custom_skin.load_png(argv[++i])) { std::cerr<<"Invalid player skin PNG\n"; return 1; }
            set_active_player_skin(custom_skin);
        }
        else { std::cerr<<"Usage: voxgie_game [--port PORT] [--smoke screenshot.ppm] [--skin skin.png]\n";return 1; }
    }
    if ((exercise || fly_smoke || graphics_smoke || debug_smoke || brush_smoke || jump_smoke || gl_smoke || menu_smoke || experimental_smoke || loading_smoke || lan_smoke || discover_smoke || social_smoke || worlds_smoke || third_person_smoke || !early_screenshot.empty()) && screenshot.empty()) { std::cerr << "--exercise requires --smoke\n"; return 1; }
    if(host!="127.0.0.1" && !external) { std::cerr<<"--host requires --port\n";return 1; }
    if (external && !world_path.empty()) { std::cerr << "--world cannot be used with --port\n"; return 1; }
    if((!secure_key.empty() || !cert_file.empty() || !private_file.empty() || !server_cert.empty()) && !external) {std::cerr<<"Secure transport requires --port\n";return 1;}
    const bool cert_mode=!cert_file.empty() || !private_file.empty() || !server_cert.empty();
    if(cert_mode && (cert_file.empty() || private_file.empty() || server_cert.empty() || !secure_key.empty() || !secure_identity.empty())) {std::cerr<<"Certificate mode requires --certificate, --private-key and --server-cert, without PSK options\n";return 1;}
    if(!secure_identity.empty() && secure_key.empty()) {std::cerr<<"--identity requires --secure-key\n";return 1;}
    std::shared_ptr<SecureConfig> secure;
    if(!secure_key.empty()) {std::string error;secure=SecureConfig::load(secure_key,false,error,secure_identity);if(!secure){std::cerr<<"Secure mode: "<<error<<'\n';return 1;}}
    if(cert_mode) {std::string error;secure=SecureConfig::load_certificates(cert_file,private_file,server_cert,false,error);if(!secure){std::cerr<<"Secure mode: "<<error<<'\n';return 1;}}

    std::filesystem::path exe_dir;
    try { exe_dir=executable_directory(argv[0]); }
    catch(const std::exception& e) {
        if(settings_path.empty() || (world_path.empty() && worlds_dir.empty() && !external)) {
            std::cerr<<"Executable path: "<<e.what()<<'\n'; return 1;
        }
    }
    if (settings_path.empty()) settings_path=exe_dir/"settings.cfg";
    if (worlds_dir.empty() && !exe_dir.empty()) worlds_dir=exe_dir/"worlds";
    const bool has_cli_world = !world_path.empty();

    SessionLog session_log("client",session_logging);
    if(session_logging && !session_log.active()) std::cerr<<"Warning: cannot open client session log\n";
    if(session_log.active()) std::cerr<<"SESSION LOG "<<session_log.path()<<std::endl;
    session_log.write("session_start",{{"role","client"},{"privacy","contains IPs and player activity"}});

    try {

#ifndef VOXGIE_HEADLESS_TEST
    const bool first_run_no_settings = !std::filesystem::exists(settings_path);
#endif
    GraphicsSettings settings=load_settings(settings_path);
#ifndef VOXGIE_HEADLESS_TEST
    if(first_run_no_settings && screenshot.empty()) {
        settings.distance = 12;
        settings.total_distance = 1024;
    }
#endif
    if(!nickname_override.empty())settings.nickname=nickname_override;

    // External assets, bitmap fonts, resource packs, and localization bootstrap
    const AssetPaths asset_paths = AssetPaths::discover(argv[0]);
    MaterialAtlas material_atlas;
    Localization i18n;
    AudioEngine audio_engine;
    SdlAudioOutput sdl_audio;
    WorldAudioDirector audio_director(&audio_engine);
    auto sync_audio_volumes = [&]() noexcept {
        AudioVolumeSettings vols{};
        vols.master   = static_cast<float>(std::clamp(settings.audio_master_pct,   0, 125)) * 0.01f;
        vols.music    = static_cast<float>(std::clamp(settings.audio_music_pct,    0, 125)) * 0.01f;
        vols.world    = static_cast<float>(std::clamp(settings.audio_world_pct,    0, 125)) * 0.01f;
        vols.ambience = static_cast<float>(std::clamp(settings.audio_ambience_pct, 0, 125)) * 0.01f;
        vols.ui       = static_cast<float>(std::clamp(settings.audio_ui_pct,       0, 125)) * 0.01f;
        audio_engine.set_volumes(vols);
    };
    const bool has_cli_skin = [&]() {
        for(int i=1;i<argc;++i) if(std::string_view(argv[i])=="--skin") return true;
        return false;
    }();
    auto reload_assets_and_lang = [&](GLScene* active_gl) {
        const auto pack_dir = asset_paths.resolve_pack_dir(settings.resource_pack);
        if (!pack_dir.empty() && std::filesystem::exists(pack_dir / "fonts" / "cjk_12px.vfont")) {
            (void)load_cjk_font_file(pack_dir / "fonts" / "cjk_12px.vfont");
        } else if (!asset_paths.assets_dir.empty()) {
            (void)load_cjk_font_file(asset_paths.assets_dir / "fonts" / "cjk_12px.vfont");
        }
        i18n.load(settings.language, asset_paths.assets_dir, pack_dir);
        material_atlas.load(asset_paths.assets_dir, pack_dir);
        if (audio_engine.initialized()) {
            audio_engine.reload_overrides(asset_paths.assets_dir, pack_dir);
        }
        if (!has_cli_skin) {
            PlayerSkin skin = PlayerSkin::default_human();
            if (!pack_dir.empty() && std::filesystem::exists(pack_dir / "player_skin.png")) {
                (void)skin.load_png(pack_dir / "player_skin.png");
            } else if (!asset_paths.assets_dir.empty() && std::filesystem::exists(asset_paths.assets_dir / "player_skin.png")) {
                (void)skin.load_png(asset_paths.assets_dir / "player_skin.png");
            }
            set_active_player_skin(skin);
        }
        if (active_gl) active_gl->reload_material_pixels(material_atlas.packed_pixels().data());
    };
    reload_assets_and_lang(nullptr);

    NetRuntime net; if (!net.ok) { std::cerr << "Socket initialization failed\n"; return 1; }
    session_log.write("hardware",{{"platform",SDL_GetPlatform()},{"cpu_cores",std::to_string(SDL_GetCPUCount())},{"system_ram_mb",std::to_string(SDL_GetSystemRAM())},{"cpu_cache_line",std::to_string(SDL_GetCPUCacheLineSize())}});
    if(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_TIMER)!=0) { session_log.write("error",{{"message","SDL init failed"},{"detail",SDL_GetError()}}); std::cerr<<"SDL: "<<SDL_GetError()<<'\n';return 1; }
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE,24);
    SDL_Window* win=SDL_CreateWindow("VoxGie 0.0.7b - prototype",SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,960,540,SDL_WINDOW_RESIZABLE);
    if(!win) { session_log.write("error",{{"message","window creation failed"},{"detail",SDL_GetError()}}); std::cerr<<"Window: "<<SDL_GetError()<<'\n';SDL_Quit();return 1; }

    int rw=settings.resolution, rh=rw*9/16;
    SDL_Renderer* renderer=nullptr; SDL_Texture* tex=nullptr;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(rw)*rh);
    std::string graphics_message;
    std::unique_ptr<GLScene> gl_scene;
    auto rebuild_renderer = [&]() {
        gl_scene.reset();
        if(tex) { SDL_DestroyTexture(tex); tex=nullptr; }
        if(renderer) { SDL_DestroyRenderer(renderer); renderer=nullptr; }
        SDL_SetHint(SDL_HINT_RENDER_DRIVER,"opengl");
        Uint32 flags=SDL_RENDERER_ACCELERATED|(settings.vsync?SDL_RENDERER_PRESENTVSYNC:0);
        renderer=SDL_CreateRenderer(win,-1,flags);
#ifdef VOXGIE_HEADLESS_TEST
        if(!renderer) { SDL_ResetHint(SDL_HINT_RENDER_DRIVER); renderer=SDL_CreateRenderer(win,-1,settings.vsync?SDL_RENDERER_PRESENTVSYNC:0); }
        SDL_SetHint(SDL_HINT_RENDER_DRIVER,"");
#else
        SDL_SetHint(SDL_HINT_RENDER_DRIVER,"");
        SDL_RendererInfo info{};
        if(renderer && (SDL_GetRendererInfo(renderer,&info)!=0 || !info.name || std::string_view(info.name)!="opengl")) {
            SDL_DestroyRenderer(renderer); renderer=nullptr;
        }
#endif
        if(!renderer) return false;
        SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_BLEND);
        SDL_RenderSetLogicalSize(renderer,960,540);
        tex=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STREAMING,rw,rh);
        if(!tex) return false;
        if(settings.renderer==1) {
            auto candidate=std::make_unique<GLScene>(win,512u*1024u*1024u,true);
            if(candidate->init()) {
                candidate->configure_auto_vram_budgets(SDL_GetSystemRAM());
                candidate->reload_material_pixels(material_atlas.packed_pixels().data());
                session_log.write("gpu_init",{
                    {"renderer",candidate->gpu_renderer()},
                    {"version",candidate->gpu_version()},
                    {"detected_vram_mb",std::to_string(candidate->detected_vram_mb())},
                    {"native_budget_mb",std::to_string(candidate->budget_bytes()/(1024u*1024u))},
                    {"lod_budget_mb",std::to_string(candidate->lod_budget_bytes()/(1024u*1024u))},
                    {"native_workers",std::to_string(candidate->native_worker_threads())},
                    {"lod_workers",std::to_string(candidate->lod_worker_threads())}
                });
                gl_scene=std::move(candidate);
            } else {
#ifdef VOXGIE_HEADLESS_TEST
                settings.renderer=0; graphics_message="OPENGL UNAVAILABLE - TEST FIXTURE";
#else
                return false;
#endif
            }
        }
        return true;
    };
    if(settings.fullscreen && SDL_SetWindowFullscreen(win,SDL_WINDOW_FULLSCREEN_DESKTOP)!=0) {
        settings.fullscreen=false; graphics_message=i18n.str("settings.fullscreen_unavail");
    }
    if(!rebuild_renderer()) { session_log.write("error",{{"message","renderer creation failed"},{"detail",SDL_GetError()}}); std::cerr<<"No usable GPU renderer. OpenGL is required when Vulkan is unavailable.\n";SDL_DestroyWindow(win);SDL_Quit();return 1; }

    const char* force_audio_env = std::getenv("VOXGIE_AUDIO");
    if(screenshot.empty() || (force_audio_env && std::strcmp(force_audio_env, "1") == 0)) {
        audio_engine.init(asset_paths.assets_dir, asset_paths.resolve_pack_dir(settings.resource_pack));
        sync_audio_volumes();
        const bool audio_ok = sdl_audio.start(&audio_engine);
        session_log.write("audio_init", {
            {"active", audio_ok ? "yes" : "no"},
            {"driver", audio_ok ? sdl_audio.driver_name() : sdl_audio.last_error()},
            {"sample_rate", std::to_string(AudioEngine::kSampleRate)},
            {"buffer_frames", std::to_string(sdl_audio.buffer_frames())},
            {"clips_generated", std::to_string(audio_engine.total_clips_generated())},
            {"wav_overrides", std::to_string(audio_engine.external_wav_overrides_loaded())}
        });
    }

    static_assert(default_control_bindings[static_cast<std::size_t>(ControlAction::sneak)] == SDLK_LSHIFT);
    static_assert(default_control_bindings[static_cast<std::size_t>(ControlAction::sprint)] == SDLK_LCTRL);
    static_assert(default_control_bindings[static_cast<std::size_t>(ControlAction::camera_mode)] == SDLK_F5);
    static_assert(default_control_bindings[static_cast<std::size_t>(ControlAction::debug_overlay)] == SDLK_F3);
    bool fullbright_enabled = false;
    bool f3_held = false;
    bool f3_toggled_debug_this_hold = false;

    bool running=true, paused=false, options_hub=false, graphics=false, audio_open=false, controls_open=false, lang_in_pause=false, experimental=false, debug=false, jump_requested=false, catalog_open=false;
    int dragging_slider=0;
    int rebinding_action=-1;
    std::size_t controls_scroll=0;
    static constexpr std::size_t controls_visible_rows=6;
    double yaw=0, pitch=-0.12; int brush_radius=0;
    std::array<Voxel, 9> hotbar_slots{};
    for(std::size_t si=0; si<9; ++si) {
        const std::uint8_t sv = settings.hotbar[si];
        hotbar_slots[si] = (sv >= 1 && sv <= max_material) ? static_cast<Voxel>(sv) : grass;
    }
    int hotbar_slot = std::clamp(settings.hotbar_slot, 0, 8); // 1..9 switch any slot, E opens full 63-block catalog!
    double hotbar_label_timer = 0.0;
    double last_jump_tap_sec = -10.0;
    Player player;

    auto binding_label_key = [](ControlAction a) -> const char* {
        switch(a) {
        case ControlAction::move_forward:  return "controls.bind_forward";
        case ControlAction::move_back:     return "controls.bind_back";
        case ControlAction::move_left:     return "controls.bind_left";
        case ControlAction::move_right:    return "controls.bind_right";
        case ControlAction::jump:          return "controls.bind_jump";
        case ControlAction::sneak:         return "controls.bind_sneak";
        case ControlAction::sprint:        return "controls.bind_sprint";
        case ControlAction::attack_break:  return "controls.bind_attack";
        case ControlAction::place_block:   return "controls.bind_place";
        case ControlAction::pick_block:    return "controls.bind_pick";
        case ControlAction::inventory:     return "controls.bind_inventory";
        case ControlAction::camera_mode:   return "controls.bind_camera";
        case ControlAction::debug_overlay: return "controls.bind_debug";
        default:                           return "controls.title";
        }
    };
    auto binding_display_name = [&](std::int32_t code) -> std::string {
        if(code == 0) return "---";
        if(code == -1) return i18n.str("controls.mouse1");
        if(code == -2) return i18n.str("controls.mouse2");
        if(code == -3) return i18n.str("controls.mouse3");
        if(code == -4) return i18n.str("controls.mouse4");
        if(code <= -5) return i18n.str("controls.mouse5");
        if(code == SDLK_LSHIFT) return "LSHIFT";
        if(code == SDLK_RSHIFT) return "RSHIFT";
        if(code == SDLK_LCTRL)  return "LCTRL";
        if(code == SDLK_RCTRL)  return "RCTRL";
        if(code == SDLK_SPACE)  return "SPACE";
        const char* raw = SDL_GetKeyName(static_cast<SDL_Keycode>(code));
        if(!raw || !raw[0]) return "KEY " + std::to_string(code);
        std::string out(raw);
        for(char& ch : out) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        return out;
    };
    auto is_binding_down = [&](ControlAction act, const Uint8* keys, Uint32 mouse_mask) noexcept -> bool {
        const std::int32_t code = settings.binding(act);
        if(code == 0) return false;
        if(code < 0) {
            const int btn = -code;
            return (btn >= 1 && btn <= 8) && ((mouse_mask & SDL_BUTTON(btn)) != 0u);
        }
        const SDL_Scancode sc = SDL_GetScancodeFromKey(static_cast<SDL_Keycode>(code));
        if(sc != SDL_SCANCODE_UNKNOWN && keys[sc]) return true;
        if(code == SDLK_LSHIFT && keys[SDL_SCANCODE_RSHIFT]) return true;
        if(code == SDLK_LCTRL  && keys[SDL_SCANCODE_RCTRL])  return true;
        return false;
    };
    auto matches_binding_event = [&](ControlAction act, const SDL_Event& ev) noexcept -> bool {
        const std::int32_t code = settings.binding(act);
        if(code == 0) return false;
        if(code < 0) {
            return ev.type == SDL_MOUSEBUTTONDOWN && static_cast<int>(ev.button.button) == -code;
        }
        if(ev.type != SDL_KEYDOWN || ev.key.repeat) return false;
        const SDL_Keycode sym = ev.key.keysym.sym;
        if(sym == static_cast<SDL_Keycode>(code)) return true;
        if(code == SDLK_LSHIFT && sym == SDLK_RSHIFT) return true;
        if(code == SDLK_LCTRL  && sym == SDLK_RCTRL)  return true;
        return false;
    };
    auto set_sensitivity_from_x = [&](float x) {
        const double ratio = std::clamp((double(x) - 240.0) / 460.0, 0.0, 1.0);
        settings.mouse_sensitivity_pct = std::clamp(static_cast<int>(std::lround(15.0 + ratio * 285.0)), 15, 300);
    };
    int prev_audio_tick_bucket = -1;
    auto set_audio_slider_from_x = [&](int which, float x) {
        const double ratio = std::clamp((double(x) - 240.0) / 460.0, 0.0, 1.0);
        const int pct = std::clamp(static_cast<int>(std::lround(ratio * 125.0)), 0, 125);
        if (which == 4) settings.audio_master_pct = pct;
        else if (which == 5) settings.audio_music_pct = pct;
        else if (which == 6) settings.audio_world_pct = pct;
        else if (which == 7) settings.audio_ambience_pct = pct;
        else if (which == 8) settings.audio_ui_pct = pct;
        sync_audio_volumes();
        const int bucket = pct / 5;
        if (bucket != prev_audio_tick_bucket) {
            prev_audio_tick_bucket = bucket;
            audio_engine.play_ui(WorldSoundEffect::ui_slider_tick, 0.55f, 0.85f + 0.35f * float(pct) / 125.0f);
        }
    };
    auto play_3d_sound_preview = [&]() {
        if (!audio_engine.initialized()) return;
        AudioListenerState demo_l{};
        demo_l.position = {0.0, 0.0, 0.0};
        demo_l.forward  = {0.0, 0.0, 1.0};
        demo_l.up       = {0.0, 1.0, 0.0};
        demo_l.right    = {1.0, 0.0, 0.0};
        if (!paused) audio_engine.update_listener(demo_l);

        SoundPlayParams left_wood{};
        left_wood.position = paused
            ? AudioVec3{player.feet.x - std::cos(yaw) * 32.0, player.feet.y + 12.0, player.feet.z + std::sin(yaw) * 32.0}
            : AudioVec3{-32.0, 2.0, 18.0};
        left_wood.gain = 0.95f;
        audio_engine.play_voxel_action(oak_wood, MaterialSoundAction::block_place, left_wood);

        SoundPlayParams right_stone{};
        right_stone.position = paused
            ? AudioVec3{player.feet.x + std::cos(yaw) * 34.0, player.feet.y + 12.0, player.feet.z - std::sin(yaw) * 34.0}
            : AudioVec3{34.0, 2.0, 18.0};
        right_stone.gain = 0.90f;
        audio_engine.play_voxel_action(granite, MaterialSoundAction::dig_hit, right_stone);

        audio_engine.play_ui(WorldSoundEffect::ui_world_enter, 0.65f, 1.04f);
    };

    auto save_config = [&] {
        for(std::size_t hi=0; hi<9; ++hi) {
            settings.hotbar[hi] = static_cast<std::uint8_t>(std::clamp<int>(hotbar_slots[hi], 1, max_material));
        }
        settings.hotbar_slot = std::clamp(hotbar_slot, 0, 8);
        std::string error;
        if(!save_settings(settings_path,settings,error)) graphics_message="SAVE FAILED - CHECK DISK";
        else if(graphics_message=="SAVE FAILED - CHECK DISK") graphics_message.clear();
    };
    auto erase_last_word_utf8 = [](std::string& s) {
        while(!s.empty() && s.back()==' ') s.pop_back();
        while(!s.empty() && s.back()!=' ') erase_last_utf8(s);
    };
    auto read_clipboard_clean = []() -> std::string {
        if(!SDL_HasClipboardText()) return {};
        char* raw = SDL_GetClipboardText();
        if(!raw) return {};
        std::string out;
        for(const char* p = raw; *p; ++p) {
            const unsigned char c = static_cast<unsigned char>(*p);
            if(c == '\r' || c == '\n' || c == '\t') out.push_back(' ');
            else if(c >= 32u) out.push_back(*p);
        }
        SDL_free(raw);
        return out;
    };
#ifdef VOXGIE_HEADLESS_TEST
    auto set_quality = [&] {
        settings.resolution = settings.resolution==240 ? 320 : settings.resolution==320 ? 400 : 240;
        rw=settings.resolution; rh=rw*9/16; pixels.assign(static_cast<std::size_t>(rw)*rh,0);
        SDL_DestroyTexture(tex); tex=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STREAMING,rw,rh);
        save_config();
    };
#endif
    auto set_fullscreen = [&] {
        bool target=!settings.fullscreen;
        if(SDL_SetWindowFullscreen(win,target?SDL_WINDOW_FULLSCREEN_DESKTOP:0)!=0) { graphics_message=i18n.str("settings.fullscreen_failed"); return; }
        settings.fullscreen=target; SDL_RenderSetLogicalSize(renderer,960,540); graphics_message.clear(); save_config();
    };
    auto set_vsync = [&] {
        auto old=settings.vsync; settings.vsync=!settings.vsync;
        if(!rebuild_renderer()) { settings.vsync=old; rebuild_renderer(); graphics_message=i18n.str("settings.vsync_failed"); return; }
        graphics_message.clear(); save_config();
    };
    auto set_lod_distant_x2 = [&] {
        settings.lod_distant_x2=!settings.lod_distant_x2;
        graphics_message.clear(); save_config();
    };
#ifdef VOXGIE_HEADLESS_TEST
    auto set_backend = [&](int target) {
        auto old=settings.renderer; settings.renderer=target;
        if(!rebuild_renderer()) { settings.renderer=old; rebuild_renderer(); graphics_message="RENDERER SWITCH FAILED"; return; }
        if(settings.renderer!=target) return;
        graphics_message.clear(); save_config();
    };
#endif
    auto set_distance_from_x = [&](float x) {
        double ratio=std::clamp((double(x)-300.0)/380.0,0.0,1.0);
        auto i=static_cast<std::size_t>(std::llround(ratio*double(distance_steps.size()-1)));
        settings.distance=distance_steps[i];
    };
    auto set_total_distance_from_x = [&](float x) {
        double ratio=std::clamp((double(x)-300.0)/380.0,0.0,1.0);
        auto i=static_cast<std::size_t>(std::llround(ratio*double(total_distance_steps.size()-1)));
        settings.total_distance=total_distance_steps[i];
    };
    auto step_distance = [&] {
        auto it=std::find(distance_steps.begin(),distance_steps.end(),settings.distance);
        if(it==distance_steps.end() || *it>=max_effective_distance || ++it==distance_steps.end()) {
            settings.distance=distance_steps.front();
        } else {
            settings.distance=*it;
        }
        save_config();
    };
    auto step_total_distance = [&] {
        const int min_native=effective_distance(settings.distance);
        const int cur_total=effective_total_distance(settings.distance,settings.total_distance);
        auto it=std::upper_bound(total_distance_steps.begin(),total_distance_steps.end(),cur_total);
        if(it==total_distance_steps.end()) {
            auto reset_it=std::lower_bound(total_distance_steps.begin(),total_distance_steps.end(),min_native);
            if(reset_it!=total_distance_steps.end() && *reset_it>min_native && reset_it!=total_distance_steps.begin())--reset_it;
            settings.total_distance=reset_it==total_distance_steps.end()?total_distance_steps.front():*reset_it;
        } else {
            settings.total_distance=*it;
        }
        save_config();
    };
    auto cycle_language = [&] {
        const auto langs = i18n.available_languages(asset_paths.assets_dir, asset_paths.resolve_pack_dir(settings.resource_pack));
        if (langs.empty()) return;
        std::size_t idx = 0;
        for (std::size_t i = 0; i < langs.size(); ++i) {
            if (langs[i].code == settings.language) { idx = (i + 1) % langs.size(); break; }
        }
        settings.language = langs[idx].code;
        reload_assets_and_lang(gl_scene.get());
        save_config();
    };
    auto cycle_resource_pack = [&] {
        const auto packs = discover_resource_packs(asset_paths.resourcepacks_dir);
        if (packs.empty()) return;
        std::size_t idx = 0;
        for (std::size_t i = 0; i < packs.size(); ++i) {
            if (packs[i].id == settings.resource_pack) { idx = (i + 1) % packs.size(); break; }
        }
        settings.resource_pack = packs[idx].id;
        reload_assets_and_lang(gl_scene.get());
        save_config();
    };

    const bool initial_external = external;
    const std::string initial_host = host;
    const unsigned initial_port = port;
    const std::filesystem::path initial_world_path = world_path;
    const bool can_return_to_menu = screenshot.empty() && !initial_external && !has_cli_world;

    int result=0;
    while(running) {
    external = initial_external;
    host = initial_host;
    port = initial_port;
    world_path = initial_world_path;
    paused = false; options_hub = false; graphics = false; audio_open = false; controls_open = false; lang_in_pause = false; experimental = false; jump_requested = false; catalog_open = false;
    dragging_slider = 0; rebinding_action = -1; controls_scroll = 0;
    yaw = 0; pitch = -0.12;
    player = Player{};
    last_jump_tap_sec = -10.0;
    hotbar_label_timer = 2.0;
    audio_director.reset_session();
    audio_engine.set_paused(false);
    bool return_to_menu = false;
    std::string active_world_title;

    auto draw_options_hub_panel = [&](int mx, int my, int top_y) {
        ui_panel(renderer, 236, top_y, 488, 344);
        text_centered(renderer, 256, 448, top_y + 20, i18n.str("options.title"), 3, {236, 248, 240, 255});
        hgrad_rect(renderer, 280, top_y + 56, 200, 1, {96, 188, 148, 0}, {132, 228, 182, 145});
        hgrad_rect(renderer, 480, top_y + 56, 200, 1, {132, 228, 182, 145}, {96, 188, 148, 0});

        ui_button(renderer, 260, top_y + 74, 440, 40, i18n.str("options.video"), 2, UiBtnStyle::secondary,
                  pt_in_rect(mx, my, 260, top_y + 74, 440, 40));
        ui_button(renderer, 260, top_y + 122, 440, 40, i18n.str("options.audio"), 2, UiBtnStyle::secondary,
                  pt_in_rect(mx, my, 260, top_y + 122, 440, 40));
        ui_button(renderer, 260, top_y + 170, 440, 40, i18n.str("options.controls"), 2, UiBtnStyle::secondary,
                  pt_in_rect(mx, my, 260, top_y + 170, 440, 40));
        ui_button(renderer, 260, top_y + 218, 440, 40, i18n.str("options.language") + "  [" + i18n.language_name() + "]", 2, UiBtnStyle::accent,
                  pt_in_rect(mx, my, 260, top_y + 218, 440, 40));
        ui_button(renderer, 260, top_y + 270, 440, 42, i18n.str("options.done"), 2, UiBtnStyle::primary,
                  pt_in_rect(mx, my, 260, top_y + 270, 440, 42));
    };

    auto draw_audio_panel = [&](int mx, int my) {
        ui_panel(renderer, 160, 62, 640, 444);
        text_centered(renderer, 180, 600, 76, i18n.str("audio.title"), 2, {234, 248, 238, 255});

        auto draw_vol_row = [&](int slot_id, int label_y, int slider_y, const char* key, int pct) {
            const std::string lbl = i18n.str(key) + ": " + std::to_string(pct) + "%";
            text_centered(renderer, 190, 580, label_y, lbl, 1, {192, 228, 206, 255});
            const std::size_t step = static_cast<std::size_t>(std::clamp(pct, 0, 125));
            ui_slider(renderer, 190, slider_y, 580, 32, 240, 460, step, 126,
                      pt_in_rect(mx, my, 190, slider_y, 580, 32), dragging_slider == slot_id);
        };
        draw_vol_row(4, 100, 113, "audio.master",   settings.audio_master_pct);
        draw_vol_row(5, 154, 167, "audio.music",    settings.audio_music_pct);
        draw_vol_row(6, 208, 221, "audio.world",    settings.audio_world_pct);
        draw_vol_row(7, 262, 275, "audio.ambience", settings.audio_ambience_pct);
        draw_vol_row(8, 316, 329, "audio.ui",       settings.audio_ui_pct);

        text_centered(renderer, 184, 592, 378, i18n.str("audio.hint"), 1, {164, 202, 186, 235});
        if (sdl_audio.active()) {
            std::string drv_info = "48 KHZ STEREO BINAURAL 3D  /  " +
                std::to_string(audio_engine.total_clips_generated()) + " WAV SOUNDS  +  " +
                std::to_string(music_track_count) + " OST TRACKS";
            if (audio_engine.external_wav_overrides_loaded() > 0) {
                drv_info += " (+" + std::to_string(audio_engine.external_wav_overrides_loaded()) + " PACK)";
            }
            text_centered(renderer, 184, 592, 398, drv_info, 1, {138, 214, 178, 220});

            std::string ost_line = "OST: VOXGIE - VOLUME 0: PRE-ALPHA";
            if (audio_engine.is_music_playing()) {
                ost_line += "  |  " + std::string(music_track_title(audio_engine.current_music_track()));
            }
            text_centered(renderer, 184, 592, 416, ost_line, 1, {186, 232, 208, 220});
        }

        ui_button(renderer, 184, 446, 206, 38, i18n.str("audio.test_btn"), 1, UiBtnStyle::accent,
                  pt_in_rect(mx, my, 184, 446, 206, 38));
        ui_button(renderer, 400, 446, 172, 38, i18n.str("audio.reset"), 1, UiBtnStyle::danger,
                  pt_in_rect(mx, my, 400, 446, 172, 38));
        ui_button(renderer, 582, 446, 194, 38, i18n.str("options.done"), 2, UiBtnStyle::primary,
                  pt_in_rect(mx, my, 582, 446, 194, 38));
    };

    auto draw_controls_panel = [&](int mx, int my) {
        ui_panel(renderer, 160, 72, 640, 434);
        text_centered(renderer, 180, 600, 86, i18n.str("controls.title"), 2, {234, 248, 238, 255});

        const std::string sens_lbl = i18n.str("controls.sensitivity") + ": " + std::to_string(settings.mouse_sensitivity_pct) + "%";
        text_centered(renderer, 190, 580, 112, sens_lbl, 1, {192, 228, 206, 255});
        const std::size_t sens_step = static_cast<std::size_t>(std::clamp(settings.mouse_sensitivity_pct - 15, 0, 285));
        ui_slider(renderer, 190, 126, 580, 34, 240, 460, sens_step, 286,
                  pt_in_rect(mx, my, 190, 126, 580, 34), dragging_slider == 3);

        rect(renderer, 184, 168, 556, 266, {10, 22, 27, 235});
        rect_outline(renderer, 184, 168, 556, 266, {56, 98, 92, 185});
        for(std::size_t r = 0; r < controls_visible_rows && (controls_scroll + r) < control_action_count; ++r) {
            const std::size_t ai = controls_scroll + r;
            const auto act = static_cast<ControlAction>(ai);
            const int ry = 174 + static_cast<int>(r) * 42;
            rect(renderer, 190, ry, 544, 36, (r & 1u) ? SDL_Color{16, 32, 38, 200} : SDL_Color{13, 26, 32, 200});
            text_fit(renderer, 202, ry + 13, 304, i18n.str(binding_label_key(act)), 1, {226, 244, 232, 255});
            const bool active_rebind = (rebinding_action == static_cast<int>(ai));
            const std::string key_txt = active_rebind ? i18n.str("controls.press_key") : binding_display_name(settings.controls[ai]);
            ui_button(renderer, 516, ry + 2, 210, 32, key_txt, 1,
                      active_rebind ? UiBtnStyle::primary : UiBtnStyle::secondary,
                      pt_in_rect(mx, my, 516, ry + 2, 210, 32), active_rebind);
        }
        ui_button(renderer, 746, 174, 36, 40, "^", 2, controls_scroll > 0 ? UiBtnStyle::secondary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, 746, 174, 36, 40));
        ui_button(renderer, 746, 388, 36, 40, "V", 2, (controls_scroll + controls_visible_rows < control_action_count) ? UiBtnStyle::secondary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, 746, 388, 36, 40));

        text_centered(renderer, 184, 592, 438, i18n.str("controls.scroll_hint"), 1, {164, 202, 186, 235});
        ui_button(renderer, 184, 454, 286, 38, i18n.str("controls.reset"), 2, UiBtnStyle::danger,
                  pt_in_rect(mx, my, 184, 454, 286, 38));
        ui_button(renderer, 486, 454, 296, 38, i18n.str("options.done"), 2, UiBtnStyle::primary,
                  pt_in_rect(mx, my, 486, 454, 296, 38));
    };

    // Interactive front end. CLI --port and automated direct smoke runs retain direct launch.
    if((screenshot.empty() && !external) || menu_smoke || experimental_smoke || discover_smoke || social_menu_smoke || worlds_smoke) {
        enum class Menu { home, worlds, create_world, servers, options, settings, audio, controls, experimental, language };
        Menu page = Menu::home;
        Menu lang_return_page = Menu::home;
        int menu_dragging_slider = 0;
        bool chosen=false, editing_nickname=false, editing_world_name=false, editing_world_seed=false;
        std::string nickname_backup;
        int menu_stage=0; auto menu_start=Clock::now();
        std::size_t splash_idx = static_cast<std::size_t>(
            std::chrono::high_resolution_clock::now().time_since_epoch().count() / 1009ull) % splash_count();
        int menu_mx = -1, menu_my = -1;
        std::string address="127.0.0.1:27022", menu_message;
        struct FoundServer { std::string ip; unsigned port; Clock::time_point seen; };
        std::vector<FoundServer> found;

        // Unlimited Multi-World state
        std::vector<WorldEntry> saved_worlds;
        std::size_t selected_world_idx = 0;
        std::size_t world_scroll = 0;
        bool delete_confirm = false;
        std::string new_world_name;
        std::string new_world_seed;
        WorldGeneratorPreset new_world_preset = WorldGeneratorPreset::realistic;

        auto refresh_worlds = [&] {
            saved_worlds = list_saved_worlds(worlds_dir);
            if (selected_world_idx >= saved_worlds.size()) {
                selected_world_idx = saved_worlds.empty() ? 0 : (saved_worlds.size() - 1);
            }
            if (world_scroll > selected_world_idx) world_scroll = selected_world_idx;
            if (selected_world_idx >= world_scroll + 5) world_scroll = selected_world_idx - 4;
            delete_confirm = false;
        };
        auto open_create_world = [&] {
            refresh_worlds();
            new_world_name = i18n.str("create.default_name") + " " + std::to_string(saved_worlds.size() + 1);
            new_world_seed.clear();
            new_world_preset = WorldGeneratorPreset::realistic;
            editing_world_name = false;
            editing_world_seed = false;
            menu_message.clear();
            page = Menu::create_world;
        };
        auto launch_world_entry = [&](const WorldEntry& entry) {
            world_path = entry.path;
            active_world_title = entry.display_name;
            touch_world_last_played(entry.path, entry.display_name);
            chosen = true;
        };

        Socket scan=socket(AF_INET,SOCK_DGRAM,0);
        if(scan!=invalid_socket) {
            int yes=1; setsockopt(scan,SOL_SOCKET,SO_BROADCAST,reinterpret_cast<const char*>(&yes),sizeof(yes));
            if(!net_nonblocking(scan)) {net_close(scan);scan=invalid_socket;}
        }
        auto last_scan=Clock::time_point{};
        auto finish_nickname=[&] {if(editing_nickname) {editing_nickname=false;SDL_StopTextInput();save_config();}};
        auto finish_world_name=[&] {if(editing_world_name || editing_world_seed) {editing_world_name=false;editing_world_seed=false;SDL_StopTextInput();}};
        SDL_SetRelativeMouseMode(SDL_FALSE);
        auto select_address=[&](std::string value) {
            auto colon=value.rfind(':'); std::string ip=value.substr(0,colon);
            unsigned p=27022; in_addr parsed{};
            if(colon==std::string::npos) ip=value;
            else {auto [end,ec]=std::from_chars(value.data()+colon+1,value.data()+value.size(),p);if(ec!=std::errc{} || end!=value.data()+value.size()) p=0;}
            if(inet_pton(AF_INET,ip.c_str(),&parsed)!=1 || p==0 || p>65535) {menu_message=i18n.str("servers.bad_addr");return;}
            host=ip;port=p;external=true;chosen=true;
            std::cout<<"CONNECTING TO "<<host<<":"<<port<<std::endl;
        };

        {
            AudioEnvironmentState menu_env{};
            menu_env.in_main_menu = true;
            audio_engine.update_environment(menu_env);
        }
        while(running && !chosen) {
            auto now=Clock::now();
            if(menu_smoke || experimental_smoke || discover_smoke || social_menu_smoke || worlds_smoke) {
                auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-menu_start).count();
                auto click=[&](int x,int y){SDL_Event ev{};ev.type=SDL_MOUSEBUTTONDOWN;ev.button.button=SDL_BUTTON_LEFT;ev.button.windowID=SDL_GetWindowID(win);SDL_RenderLogicalToWindow(renderer,float(x),float(y),&ev.button.x,&ev.button.y);SDL_PushEvent(&ev);};
                if(worlds_smoke) {
                    // Exercise Language menu (Chinese -> Zoomer -> English), Unlimited Worlds browser,
                    // locked Custom card rejection, automatic random seed, and Islands generator creation!
                    if(menu_stage==0 && elapsed>120) {click(480,476);++menu_stage;} // Main -> Language
                    else if(menu_stage==1 && elapsed>240) {click(330,275);++menu_stage;} // Select Chinese (zh)
                    else if(menu_stage==2 && elapsed>360) {click(630,275);++menu_stage;} // Select Zoomer
                    else if(menu_stage==3 && elapsed>480) {click(330,158);++menu_stage;} // Select English
                    else if(menu_stage==4 && elapsed>600) {click(480,450);++menu_stage;} // Back to Main
                    else if(menu_stage==5 && elapsed>720) {click(480,240);++menu_stage;} // Main -> Worlds
                    else if(menu_stage==6 && elapsed>840) {click(535,426);++menu_stage;} // Worlds -> Create World
                    else if(menu_stage==7 && elapsed>940) {click(480,325);++menu_stage;} // Click locked Custom card (must remain Realistic!)
                    else if(menu_stage==8 && elapsed>1040) {
                        if(new_world_preset != WorldGeneratorPreset::realistic) {
                            std::cerr<<"Locked Custom preset was selectable!\n"; running=false;
                        } else {
                            click(644,269);++menu_stage; // Select Islands generator
                        }
                    }
                    else if(menu_stage==9 && elapsed>1160) {click(316,432);++menu_stage;} // Create & Play (auto-generates random seed!)
                } else if(social_menu_smoke) {
                    if(menu_stage==0 && elapsed>150) {click(480,185);++menu_stage;}
                    else if(menu_stage==1 && elapsed>300) {
                        SDL_Event ev{};ev.type=SDL_TEXTINPUT;std::snprintf(ev.text.text,sizeof(ev.text.text),"%s","\xd0\x98\xd0\xb3\xd1\x80\xd0\xbe\xd0\xba");SDL_PushEvent(&ev);
                        SDL_Event key{};key.type=SDL_KEYDOWN;key.key.keysym.sym=SDLK_BACKSPACE;SDL_PushEvent(&key);
                        std::snprintf(ev.text.text,sizeof(ev.text.text),"%s","\xd0\xba");SDL_PushEvent(&ev);++menu_stage;
                    } else if(menu_stage==2 && elapsed>450) {SDL_Event key{};key.type=SDL_KEYDOWN;key.key.keysym.sym=SDLK_RETURN;SDL_PushEvent(&key);++menu_stage;}
                    else if(menu_stage==3 && elapsed>600) {click(480,240);++menu_stage;}
                } else if(experimental_smoke) {
                    if(menu_stage==0 && elapsed>150) {click(480,360);++menu_stage;}
                    else if(menu_stage==1 && elapsed>300) {click(595,117);++menu_stage;}
                    else if(menu_stage==2 && elapsed>450) {click(480,205);++menu_stage;}
                    else if(menu_stage==3 && elapsed>600) {click(480,450);++menu_stage;}
                    else if(menu_stage==4 && elapsed>750) {click(480,450);++menu_stage;}
                    else if(menu_stage==5 && elapsed>900) {click(480,240);++menu_stage;}
                } else if(menu_smoke) {
                    if(menu_stage==0 && elapsed>200) {click(480,360);++menu_stage;}
                    else if(menu_stage==1 && elapsed>400) {
                        click(480,325);SDL_Event key{};key.type=SDL_KEYDOWN;key.key.keysym.sym=SDLK_v;SDL_PushEvent(&key);++menu_stage;
                    }
                    else if(menu_stage==2 && elapsed>600) {click(480,450);++menu_stage;}
                    else if(menu_stage==3 && elapsed>800) {click(480,240);++menu_stage;}
                } else {
                    if(menu_stage==0 && elapsed>200) {click(480,300);++menu_stage;}
                    else if(menu_stage==1 && !found.empty()) {click(480,268);++menu_stage;}
                    else if(elapsed>8000) {std::cerr<<"Discovery smoke timed out\n";running=false;}
                }
            }

            if(page==Menu::servers && scan!=invalid_socket) {
                if(now-last_scan>std::chrono::seconds(2)) {
                    const std::string query="VOXGIE_DISCOVER_8"; sockaddr_in dest{}; dest.sin_family=AF_INET;dest.sin_port=htons(27021);
                    dest.sin_addr.s_addr=htonl(INADDR_BROADCAST);sendto(scan,query.data(),static_cast<int>(query.size()),0,reinterpret_cast<sockaddr*>(&dest),sizeof(dest));
                    dest.sin_addr.s_addr=htonl(INADDR_LOOPBACK);sendto(scan,query.data(),static_cast<int>(query.size()),0,reinterpret_cast<sockaddr*>(&dest),sizeof(dest));
                    last_scan=now;
                }
                char buf[128]; sockaddr_in peer{};NetSockLen len=sizeof(peer); int n;
                while((n=static_cast<int>(recvfrom(scan,buf,sizeof(buf),0,reinterpret_cast<sockaddr*>(&peer),&len)))>0) {
                    std::string reply(buf,static_cast<std::size_t>(n));const std::string prefix="VOXGIE_SERVER_8 ";
                    if(!reply.starts_with(prefix) || ntohs(peer.sin_port)!=27021) continue;
                    unsigned advertised=0;auto [end,ec]=std::from_chars(reply.data()+prefix.size(),reply.data()+reply.size(),advertised);
                    char ip[INET_ADDRSTRLEN]{};
                    if(ec!=std::errc{} || end!=reply.data()+reply.size() || advertised==0 || advertised>65535 || !inet_ntop(AF_INET,&peer.sin_addr,ip,sizeof(ip))) continue;
                    auto it=std::find_if(found.begin(),found.end(),[&](const auto& s){return s.ip==ip && s.port==advertised;});
                    if(it!=found.end()) it->seen=now; else if(found.size()<6) found.push_back({ip,advertised,now});
                }
                found.erase(std::remove_if(found.begin(),found.end(),[&](const auto& s){return now-s.seen>std::chrono::seconds(6);}),found.end());
            }

            SDL_Event e;
            while(SDL_PollEvent(&e)) {
                if(e.type==SDL_QUIT) running=false;
                if(e.type==SDL_MOUSEMOTION) { menu_mx=e.motion.x; menu_my=e.motion.y; }
                if(page==Menu::home && editing_nickname && e.type==SDL_TEXTINPUT) {
                    auto candidate=settings.nickname+std::string(e.text.text);
                    if(candidate.empty() || valid_nickname(candidate)) settings.nickname=std::move(candidate);
                }
                if(page==Menu::create_world && editing_world_name && e.type==SDL_TEXTINPUT) {
                    auto candidate=new_world_name+std::string(e.text.text);
                    if(valid_world_title_input(candidate)) new_world_name=std::move(candidate);
                }
                if(page==Menu::create_world && editing_world_seed && e.type==SDL_TEXTINPUT) {
                    auto candidate=new_world_seed+std::string(e.text.text);
                    if(candidate.size()<=32 && valid_world_title_input(candidate)) new_world_seed=std::move(candidate);
                }
                if(page==Menu::servers && e.type==SDL_TEXTINPUT) {
                    for(char c:std::string(e.text.text)) if(((c>='0'&&c<='9')||c=='.'||c==':') && address.size()<21) address.push_back(c);
                }
                if(page==Menu::worlds && e.type==SDL_MOUSEWHEEL && saved_worlds.size()>5) {
                    int dy=e.wheel.direction==SDL_MOUSEWHEEL_FLIPPED ? -e.wheel.y : e.wheel.y;
                    if(dy>0 && world_scroll>0) --world_scroll;
                    else if(dy<0 && world_scroll+5<saved_worlds.size()) ++world_scroll;
                }
                if(e.type==SDL_KEYDOWN) {
                    auto key=e.key.keysym.sym;
                    const bool ctrl_held=(e.key.keysym.mod & (KMOD_CTRL | KMOD_GUI)) != 0;
                    if(page==Menu::home && editing_nickname) {
                        if(key==SDLK_ESCAPE) {settings.nickname=nickname_backup;editing_nickname=false;SDL_StopTextInput();}
                        else if(key==SDLK_RETURN || key==SDLK_KP_ENTER) finish_nickname();
                        else if(key==SDLK_BACKSPACE) { if(ctrl_held) erase_last_word_utf8(settings.nickname); else erase_last_utf8(settings.nickname); }
                        else if(ctrl_held && key==SDLK_v) {
                            auto candidate=settings.nickname+read_clipboard_clean();
                            if(candidate.empty() || valid_nickname(candidate)) settings.nickname=std::move(candidate);
                        }
                        continue;
                    }
                    if(page==Menu::create_world && (editing_world_name || editing_world_seed)) {
                        std::string& field = editing_world_seed ? new_world_seed : new_world_name;
                        if(key==SDLK_ESCAPE || key==SDLK_RETURN || key==SDLK_KP_ENTER) finish_world_name();
                        else if(key==SDLK_BACKSPACE) { if(ctrl_held) erase_last_word_utf8(field); else erase_last_utf8(field); }
                        else if(ctrl_held && key==SDLK_v) {
                            auto candidate=field+read_clipboard_clean();
                            if((!editing_world_seed || candidate.size()<=32) && valid_world_title_input(candidate)) field=std::move(candidate);
                        }
                        continue;
                    }
                    if(key==SDLK_ESCAPE) {
                        if(page==Menu::home) running=false;
                        else if(page==Menu::experimental) page=Menu::settings;
                        else if(page==Menu::create_world) {page=Menu::worlds;refresh_worlds();}
                        else if(page==Menu::language) page=lang_return_page;
                        else {page=Menu::home;SDL_StopTextInput();}
                    }
                    else if(page==Menu::worlds && key==SDLK_UP && selected_world_idx>0) {
                        --selected_world_idx; delete_confirm=false;
                        if(selected_world_idx<world_scroll) world_scroll=selected_world_idx;
                    }
                    else if(page==Menu::worlds && key==SDLK_DOWN && selected_world_idx+1<saved_worlds.size()) {
                        ++selected_world_idx; delete_confirm=false;
                        if(selected_world_idx>=world_scroll+5) world_scroll=selected_world_idx-4;
                    }
                    else if(page==Menu::worlds && (key==SDLK_RETURN || key==SDLK_KP_ENTER)) {
                        if(!saved_worlds.empty()) launch_world_entry(saved_worlds[selected_world_idx]);
                        else open_create_world();
                    }
                    else if(page==Menu::create_world && (key==SDLK_RETURN || key==SDLK_KP_ENTER)) {
                        std::string err;
                        if(auto created=create_new_world(worlds_dir,new_world_name,new_world_preset,err,new_world_seed)) launch_world_entry(*created);
                        else menu_message=err;
                    }
                    else if(page==Menu::servers && key==SDLK_BACKSPACE && !address.empty()) address.pop_back();
                    else if(page==Menu::servers && key==SDLK_RETURN) select_address(address);
                    else if(page==Menu::settings && key==SDLK_d) step_distance();
                    else if(page==Menu::settings && key==SDLK_l) step_total_distance();
#ifdef VOXGIE_HEADLESS_TEST
                    else if(page==Menu::settings && key==SDLK_r) set_quality();
#endif
                    else if(page==Menu::settings && key==SDLK_f) set_fullscreen();
                    else if(page==Menu::settings && key==SDLK_t) set_vsync();
                    else if(page==Menu::settings && key==SDLK_e) page=Menu::experimental;
                    else if(page==Menu::experimental && key==SDLK_x) set_lod_distant_x2();
                    else if(page==Menu::audio && key==SDLK_ESCAPE) { menu_dragging_slider=0; save_config(); page=Menu::settings; audio_engine.play_ui(WorldSoundEffect::ui_back); }
                }
                if(page==Menu::audio && menu_dragging_slider>=4 && menu_dragging_slider<=8) {
                    if(e.type==SDL_MOUSEMOTION) {
                        set_audio_slider_from_x(menu_dragging_slider, float(e.motion.x));
                        continue;
                    }
                    if(e.type==SDL_MOUSEBUTTONUP && e.button.button==SDL_BUTTON_LEFT) {
                        set_audio_slider_from_x(menu_dragging_slider, float(e.button.x));
                        menu_dragging_slider=0;
                        dragging_slider=0;
                        save_config();
                        continue;
                    }
                }
                if(e.type==SDL_MOUSEBUTTONDOWN && e.button.button==SDL_BUTTON_LEFT) {
                    int x=e.button.x, y=e.button.y;
                    audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                    if(page==Menu::home) {
                        if(x>=260 && x<=740 && y>=18 && y<118) {
                            splash_idx = (splash_idx + 1 + std::size_t((x * 13 + y * 7) % 19)) % splash_count();
                        }
                        if(x>=300 && x<=660) {
                            if(y>=170 && y<210) {if(!editing_nickname){nickname_backup=settings.nickname;editing_nickname=true;SDL_StartTextInput();}}
                            else if(y>=220 && y<260) {
                                finish_nickname();
                                if(has_cli_world || external || menu_smoke || experimental_smoke || social_menu_smoke) { chosen=true; }
                                else { refresh_worlds(); page=Menu::worlds; }
                            }
                            else if(y>=280 && y<320) {finish_nickname();page=Menu::servers;SDL_StartTextInput();last_scan=Clock::time_point{};}
                            else if(y>=340 && y<380) {finish_nickname();page=Menu::settings;}
                            else if(y>=400 && y<440) running=false;
                            else if(y>=456 && y<496) {finish_nickname();lang_return_page=Menu::home;page=Menu::language;}
                        } else if(editing_nickname) {
                            finish_nickname();
                        }
                    } else if(page==Menu::worlds) {
                        // World list rows: x in [160..800], up to 5 rows at y = 128 + r * 52, h = 46
                        if(x>=160 && x<=800 && y>=128 && y<388) {
                            const std::size_t row = std::size_t((y - 128) / 52);
                            const int in_row_y = (y - 128) % 52;
                            if(in_row_y < 46 && world_scroll + row < saved_worlds.size()) {
                                const std::size_t idx = world_scroll + row;
                                if(selected_world_idx == idx && e.button.clicks >= 2) {
                                    launch_world_entry(saved_worlds[idx]);
                                } else {
                                    selected_world_idx = idx;
                                    delete_confirm = false;
                                }
                            }
                        } else if(saved_worlds.size() > 5 && x>=810 && x<=856) {
                            if(y>=128 && y<174 && world_scroll>0) --world_scroll;
                            else if(y>=342 && y<388 && world_scroll+5<saved_worlds.size()) ++world_scroll;
                        } else if(y>=406 && y<446) {
                            if(x>=160 && x<=395) {
                                if(!saved_worlds.empty()) launch_world_entry(saved_worlds[selected_world_idx]);
                                else open_create_world();
                            } else if(x>=410 && x<=665) {
                                open_create_world();
                            } else if(x>=680 && x<=800 && !saved_worlds.empty()) {
                                if(!delete_confirm) {
                                    delete_confirm = true;
                                } else {
                                    std::string err;
                                    if(!delete_saved_world(worlds_dir, saved_worlds[selected_world_idx].folder_id, err)) {
                                        menu_message = err;
                                    }
                                    refresh_worlds();
                                }
                            }
                        } else if(x>=300 && x<=660 && y>=458 && y<498) {
                            delete_confirm = false;
                            page = Menu::home;
                        }
                    } else if(page==Menu::create_world) {
                        if(x>=160 && x<=472 && y>=124 && y<162) {
                            editing_world_seed = false;
                            if(!editing_world_name) { editing_world_name = true; SDL_StartTextInput(); }
                        } else if(x>=488 && x<=702 && y>=124 && y<162) {
                            editing_world_name = false;
                            if(!editing_world_seed) { editing_world_seed = true; SDL_StartTextInput(); }
                        } else if(x>=708 && x<=800 && y>=124 && y<162) {
                            finish_world_name();
                            new_world_seed = format_world_seed(generate_random_world_seed());
                        } else {
                            finish_world_name();
                            // Generator cards:
                            // (160..472, 186..236) Realistic | (488..800, 186..236) Classic
                            // (160..472, 244..294) Flat      | (488..800, 244..294) Islands
                            // (160..800, 302..348) Custom [LOCKED]
                            if(y>=186 && y<236) {
                                menu_message.clear();
                                if(x>=160 && x<=472) new_world_preset = WorldGeneratorPreset::realistic;
                                else if(x>=488 && x<=800) new_world_preset = WorldGeneratorPreset::classic;
                            } else if(y>=244 && y<294) {
                                menu_message.clear();
                                if(x>=160 && x<=472) new_world_preset = WorldGeneratorPreset::flat;
                                else if(x>=488 && x<=800) new_world_preset = WorldGeneratorPreset::islands;
                            } else if(x>=160 && x<=800 && y>=302 && y<348) {
                                // Locked Custom generator — intentionally cannot be selected or launched yet!
                                menu_message = i18n.str("gen.custom.desc");
                            } else if(y>=412 && y<452) {
                                if(x>=160 && x<=472) {
                                    std::string err;
                                    if(auto created=create_new_world(worlds_dir,new_world_name,new_world_preset,err,new_world_seed)) {
                                        launch_world_entry(*created);
                                    } else {
                                        menu_message = err;
                                    }
                                } else if(x>=488 && x<=800) {
                                    refresh_worlds();
                                    page = Menu::worlds;
                                }
                            }
                        }
                    } else if(page==Menu::language) {
                        const auto langs = i18n.available_languages(asset_paths.assets_dir, asset_paths.resolve_pack_dir(settings.resource_pack));
                        for(std::size_t i=0; i<langs.size() && i<6; ++i) {
                            const int bx = (i % 2 == 0) ? 190 : 490;
                            const int by = 136 + int(i / 2) * 58;
                            if(x>=bx && x<=bx+280 && y>=by && y<by+46) {
                                settings.language = langs[i].code;
                                reload_assets_and_lang(gl_scene.get());
                                save_config();
                            }
                        }
                        if(x>=190 && x<=770 && y>=326 && y<368) {
                            cycle_resource_pack();
                        } else if(x>=300 && x<=660 && y>=430 && y<470) {
                            page = lang_return_page;
                        }
                    } else if(page==Menu::servers && x>=220 && x<=740) {
                        if(y>=143 && y<183) address.clear();
                        else if(y>=195 && y<235) select_address(address);
                        else if(y>=260 && y<404) {auto i=std::size_t((y-260)/24);if(i<found.size()) select_address(found[i].ip+":"+std::to_string(found[i].port));}
                        else if(y>=430 && y<470) {page=Menu::home;SDL_StopTextInput();}
                    } else if(page==Menu::settings && x>=260 && x<=700) {
                        if(x>=490 && y>=100 && y<136) page=Menu::experimental;
                        else if(x>=350 && x<=480 && y>=100 && y<136) { lang_return_page=Menu::settings; page=Menu::language; }
                        else if(x>=260 && x<=344 && y>=100 && y<136) page=Menu::audio;
                        else if(y>=145 && y<185) step_distance();
#ifdef VOXGIE_HEADLESS_TEST
                        else if(y>=200 && y<240) set_quality();
#endif
                        else if(y>=255 && y<295) set_fullscreen();
                        else if(y>=330 && y<370) step_total_distance();
                        else if(y>=380 && y<420) set_vsync();
                        else if(y>=430 && y<470) page=Menu::home;
                    } else if(page==Menu::audio) {
                        if(x>=190 && x<=770) {
                            if(y>=113 && y<145) { menu_dragging_slider=4; dragging_slider=4; set_audio_slider_from_x(4, float(x)); }
                            else if(y>=167 && y<199) { menu_dragging_slider=5; dragging_slider=5; set_audio_slider_from_x(5, float(x)); }
                            else if(y>=221 && y<253) { menu_dragging_slider=6; dragging_slider=6; set_audio_slider_from_x(6, float(x)); }
                            else if(y>=275 && y<307) { menu_dragging_slider=7; dragging_slider=7; set_audio_slider_from_x(7, float(x)); }
                            else if(y>=329 && y<361) { menu_dragging_slider=8; dragging_slider=8; set_audio_slider_from_x(8, float(x)); }
                        }
                        if(y>=446 && y<484) {
                            if(x>=184 && x<=390) play_3d_sound_preview();
                            else if(x>=400 && x<=572) { settings.reset_audio(); sync_audio_volumes(); save_config(); }
                            else if(x>=582 && x<=776) { menu_dragging_slider=0; dragging_slider=0; save_config(); page=Menu::settings; }
                        }
                    } else if(page==Menu::experimental && x>=260 && x<=700) {
                        if(y>=185 && y<225) set_lod_distant_x2();
                        else if(y>=430 && y<470) page=Menu::settings;
                    }
                }
            }

            const double menu_t = std::chrono::duration<double>(Clock::now() - menu_start).count();
            draw_menu_backdrop(renderer, menu_t);
            const std::string_view active_splash = pick_splash(settings.language, splash_idx);
            draw_voxgie_hero(renderer, (page == Menu::home) ? 30 : 20, menu_t, active_splash, page == Menu::home);

            if(page==Menu::home) {
                ui_panel(renderer, 274, 122, 412, 386);
                text_centered(renderer, 284, 392, 136, i18n.str("menu.subtitle"), 2, {194, 232, 210, 255});
                hgrad_rect(renderer, 304, 158, 176, 1, {96, 185, 148, 0}, {126, 224, 178, 130});
                hgrad_rect(renderer, 480, 158, 176, 1, {126, 224, 178, 130}, {96, 185, 148, 0});

                const std::string nick_label = i18n.str("menu.nick") + " " +
                    (settings.nickname.empty() ? i18n.str("menu.nick_auto") : settings.nickname) +
                    (editing_nickname ? "_" : "");
                ui_button(renderer, 300, 170, 360, 40, nick_label, 2, UiBtnStyle::input,
                          pt_in_rect(menu_mx, menu_my, 300, 170, 360, 40), editing_nickname);

                ui_button(renderer, 300, 220, 360, 40, i18n.str("menu.singleplayer"), 2, UiBtnStyle::primary,
                          pt_in_rect(menu_mx, menu_my, 300, 220, 360, 40));
                ui_button(renderer, 300, 280, 360, 40, i18n.str("menu.servers"), 2, UiBtnStyle::secondary,
                          pt_in_rect(menu_mx, menu_my, 300, 280, 360, 40));
                ui_button(renderer, 300, 340, 360, 40, i18n.str("menu.settings"), 2, UiBtnStyle::secondary,
                          pt_in_rect(menu_mx, menu_my, 300, 340, 360, 40));
                ui_button(renderer, 300, 400, 360, 40, i18n.str("menu.quit"), 2, UiBtnStyle::danger,
                          pt_in_rect(menu_mx, menu_my, 300, 400, 360, 40));
                ui_button(renderer, 300, 456, 360, 40, i18n.str("menu.language") + ": " + i18n.language_name(), 2, UiBtnStyle::accent,
                          pt_in_rect(menu_mx, menu_my, 300, 456, 360, 40));
            } else if(page==Menu::worlds) {
                ui_panel(renderer, 140, 84, 730, 428);
                text_centered(renderer, 160, 640, 98, i18n.str("worlds.title") + " (" + std::to_string(saved_worlds.size()) + ")", 2, {226, 246, 232, 255});
                rect(renderer, 154, 122, 652, 272, {10, 22, 27, 235});
                rect_outline(renderer, 154, 122, 652, 272, {56, 98, 92, 185});
                if(saved_worlds.empty()) {
                    text_centered(renderer, 160, 640, 248, i18n.str("worlds.empty"), 2, {178, 212, 194, 255});
                } else {
                    for(std::size_t row=0; row<5 && world_scroll+row<saved_worlds.size(); ++row) {
                        const std::size_t idx = world_scroll + row;
                        const auto& w = saved_worlds[idx];
                        const bool sel = (idx == selected_world_idx);
                        const int ry = 128 + int(row) * 52;
                        const bool hov = pt_in_rect(menu_mx, menu_my, 160, ry, 640, 46);
                        ui_button(renderer, 160, ry, 640, 46, "", 1, UiBtnStyle::secondary, hov, sel);
                        const Voxel icon_mat = (w.terrain_version == TerrainVersion::islands)   ? oak_leaves
                                             : (w.terrain_version == TerrainVersion::flat)      ? sandstone
                                             : (w.terrain_version == TerrainVersion::realistic) ? grass : stone;
                        draw_voxel_iso_icon(renderer, 184.0f, float(ry + 25), 11.5f, material_atlas, icon_mat);
                        text_fit(renderer, 204, ry + 8, 410, w.display_name, 2, {242, 252, 245, 255});
                        const std::string gen_badge = i18n.str(terrain_version_name_key(w.terrain_version));
                        const std::string seed_badge = (w.seed != 0)
                            ? ("  /  " + i18n.str("worlds.seed") + " " + format_world_seed(w.seed))
                            : "";
                        const std::string meta = gen_badge + seed_badge + "  /  " + i18n.str("worlds.chunks_edited") + " " + std::to_string(w.modified_chunks) + "  /  " + w.folder_id;
                        text_fit(renderer, 204, ry + 30, 584, meta, 1, {182, 224, 200, 255});
                    }
                    if(saved_worlds.size() > 5) {
                        ui_button(renderer, 812, 128, 44, 44, "^", 2, world_scroll > 0 ? UiBtnStyle::secondary : UiBtnStyle::locked,
                                  pt_in_rect(menu_mx, menu_my, 812, 128, 44, 44));
                        ui_button(renderer, 812, 342, 44, 44, "V", 2, (world_scroll + 5 < saved_worlds.size()) ? UiBtnStyle::secondary : UiBtnStyle::locked,
                                  pt_in_rect(menu_mx, menu_my, 812, 342, 44, 44));
                    }
                }
                ui_button(renderer, 160, 406, 235, 40, i18n.str("worlds.play"), 2, UiBtnStyle::primary,
                          pt_in_rect(menu_mx, menu_my, 160, 406, 235, 40));
                ui_button(renderer, 410, 406, 255, 40, i18n.str("worlds.create"), 2, UiBtnStyle::secondary,
                          pt_in_rect(menu_mx, menu_my, 410, 406, 255, 40));
                ui_button(renderer, 680, 406, 120, 40, i18n.str(delete_confirm ? "worlds.confirm_delete" : "worlds.delete"), 2,
                          saved_worlds.empty() ? UiBtnStyle::locked : UiBtnStyle::danger,
                          pt_in_rect(menu_mx, menu_my, 680, 406, 120, 40), delete_confirm);
                ui_button(renderer, 300, 458, 360, 40, i18n.str("menu.back"), 2, UiBtnStyle::secondary,
                          pt_in_rect(menu_mx, menu_my, 300, 458, 360, 40));
                if(!menu_message.empty()) text_centered(renderer, 160, 640, 502, menu_message, 1, {255, 195, 170, 255});
            } else if(page==Menu::create_world) {
                ui_panel(renderer, 140, 74, 680, 402);
                text_centered(renderer, 160, 640, 86, i18n.str("create.title"), 2, {226, 246, 232, 255});
                text_fit(renderer, 160, 110, 312, i18n.str("create.name_label"), 1, {188, 224, 204, 255});
                ui_button(renderer, 160, 124, 312, 38, new_world_name + (editing_world_name ? "_" : ""), 2, UiBtnStyle::input,
                          pt_in_rect(menu_mx, menu_my, 160, 124, 312, 38), editing_world_name);

                text_fit(renderer, 488, 110, 312, i18n.str("create.seed_label"), 1, {188, 224, 204, 255});
                ui_button(renderer, 488, 124, 214, 38, "", 2, UiBtnStyle::input,
                          pt_in_rect(menu_mx, menu_my, 488, 124, 214, 38), editing_world_seed);
                if(new_world_seed.empty() && !editing_world_seed) {
                    text_fit(renderer, 500, 139, 190, i18n.str("create.seed_random"), 1, {144, 186, 168, 255});
                } else {
                    text_fit(renderer, 500, 136, 190, new_world_seed + (editing_world_seed ? "_" : ""), 2, {236, 247, 240, 255});
                }
                ui_button(renderer, 708, 124, 92, 38, i18n.str("create.seed_reroll"), 1, UiBtnStyle::accent,
                          pt_in_rect(menu_mx, menu_my, 708, 124, 92, 38));

                text_shadowed(renderer, 160, 171, i18n.str("create.generator"), 1, {188, 224, 204, 255});

                for(std::size_t gi=0; gi<4; ++gi) {
                    const auto preset = all_generator_presets[gi];
                    const bool active = (preset == new_world_preset);
                    const int gx = (gi % 2 == 0) ? 160 : 488;
                    const int gy = (gi < 2) ? 186 : 244;
                    ui_button(renderer, gx, gy, 312, 50, "", 1, UiBtnStyle::secondary,
                              pt_in_rect(menu_mx, menu_my, gx, gy, 312, 50), active);
                    text_centered(renderer, gx, 312, gy + 10, i18n.str(generator_name_key(preset)), 2, {242, 252, 245, 255});
                    text_centered(renderer, gx, 312, gy + 33, std::string(terrain_version_tag(preset_to_terrain_version(preset))), 1, {186, 228, 204, 255});
                }
                // Locked Custom ("Настраиваемый") generator card
                ui_button(renderer, 160, 302, 640, 46, "", 1, UiBtnStyle::locked, false, false);
                text_fit(renderer, 176, 311, 430, i18n.str(generator_name_key(WorldGeneratorPreset::custom)), 2, {154, 174, 180, 255});
                text_fit(renderer, 176, 332, 450, i18n.str(generator_desc_key(WorldGeneratorPreset::custom)), 1, {126, 148, 154, 255});
                rect(renderer, 640, 312, 144, 26, {56, 48, 34, 245});
                rect_outline(renderer, 640, 312, 144, 26, {178, 152, 88, 235});
                text_centered(renderer, 640, 144, 321, i18n.str("gen.locked_badge"), 1, {244, 212, 128, 255});

                rect(renderer, 160, 356, 640, 44, {12, 28, 34, 235});
                rect_outline(renderer, 160, 356, 640, 44, {64, 114, 104, 180});
                text_centered(renderer, 160, 640, 374, i18n.str(generator_desc_key(new_world_preset)), 1, {212, 240, 222, 255});

                ui_button(renderer, 160, 412, 312, 40, i18n.str("create.start"), 2, UiBtnStyle::primary,
                          pt_in_rect(menu_mx, menu_my, 160, 412, 312, 40));
                ui_button(renderer, 488, 412, 312, 40, i18n.str("menu.back"), 2, UiBtnStyle::secondary,
                          pt_in_rect(menu_mx, menu_my, 488, 412, 312, 40));
                if(!menu_message.empty()) text_centered(renderer, 160, 640, 482, menu_message, 1, {255, 205, 155, 255});
            } else if(page==Menu::language) {
                ui_panel(renderer, 170, 86, 620, 402);
                text_centered(renderer, 190, 580, 102, i18n.str("menu.select_language"), 2, {226, 246, 232, 255});
                const auto langs = i18n.available_languages(asset_paths.assets_dir, asset_paths.resolve_pack_dir(settings.resource_pack));
                for(std::size_t i=0; i<langs.size() && i<6; ++i) {
                    const int bx = (i % 2 == 0) ? 190 : 490;
                    const int by = 136 + int(i / 2) * 58;
                    const bool active = (langs[i].code == settings.language);
                    ui_button(renderer, bx, by, 280, 46, langs[i].display_name, 2,
                              active ? UiBtnStyle::primary : UiBtnStyle::secondary,
                              pt_in_rect(menu_mx, menu_my, bx, by, 280, 46), active);
                }
                const std::string pack_disp = settings.resource_pack.empty() ? i18n.str("menu.pack_default") : settings.resource_pack;
                ui_button(renderer, 190, 326, 580, 42, i18n.str("menu.resource_pack") + " " + pack_disp, 2, UiBtnStyle::accent,
                          pt_in_rect(menu_mx, menu_my, 190, 326, 580, 42));
                text_centered(renderer, 190, 580, 384, "ASSETS/ + RESOURCEPACKS/ (" + std::to_string(material_atlas.external_layers_loaded()) + "/37 PNG)", 1, {176, 218, 198, 255});
                ui_button(renderer, 300, 430, 360, 40, i18n.str("menu.back"), 2, UiBtnStyle::secondary,
                          pt_in_rect(menu_mx, menu_my, 300, 430, 360, 40));
            } else if(page==Menu::options) {
                draw_options_hub_panel(menu_mx, menu_my, 102);
            } else if(page==Menu::audio) {
                draw_audio_panel(menu_mx, menu_my);
            } else if(page==Menu::controls) {
                draw_controls_panel(menu_mx, menu_my);
            } else if(page==Menu::settings) {
                const int eff_native=effective_distance(settings.distance);
                const int eff_total=effective_total_distance(settings);
                ui_panel(renderer, 236, 74, 488, 424);
                text_centered(renderer, 256, 448, 82, i18n.str("settings.title"), 2, {226, 246, 232, 255});
                ui_button(renderer, 260, 102, 84, 32, i18n.str("audio.btn"), 1, UiBtnStyle::accent,
                          pt_in_rect(menu_mx, menu_my, 260, 102, 84, 32));
                ui_button(renderer, 350, 102, 130, 32, i18n.language_name(), 1, UiBtnStyle::accent,
                          pt_in_rect(menu_mx, menu_my, 350, 102, 130, 32));
                ui_button(renderer, 490, 102, 210, 32, i18n.str("settings.experimental_btn"), 2, UiBtnStyle::accent,
                          pt_in_rect(menu_mx, menu_my, 490, 102, 210, 32));

                ui_button(renderer, 260, 145, 440, 40,
                          i18n.str("settings.native_dist") + " " + std::to_string(eff_native) + " (" + std::to_string((eff_native * 16 + 5) / 10) + " M)",
                          2, UiBtnStyle::secondary, pt_in_rect(menu_mx, menu_my, 260, 145, 440, 40));
#ifdef VOXGIE_HEADLESS_TEST
                ui_button(renderer, 260, 200, 440, 40, i18n.str("settings.resolution") + " " + std::to_string(settings.resolution),
                          2, UiBtnStyle::secondary, pt_in_rect(menu_mx, menu_my, 260, 200, 440, 40));
#endif
                ui_button(renderer, 260, 255, 440, 40, i18n.str(settings.fullscreen ? "settings.fullscreen_on" : "settings.fullscreen_off"),
                          2, UiBtnStyle::secondary, pt_in_rect(menu_mx, menu_my, 260, 255, 440, 40), settings.fullscreen);
                ui_button(renderer, 260, 330, 440, 40,
                          i18n.str("settings.total_dist") + " " + std::to_string(eff_total) + (eff_total > eff_native ? (settings.lod_distant_x2 ? " LOD X2" : " LOD") : ""),
                          2, UiBtnStyle::secondary, pt_in_rect(menu_mx, menu_my, 260, 330, 440, 40));
                ui_button(renderer, 260, 380, 440, 40, i18n.str(settings.vsync ? "settings.vsync_on" : "settings.vsync_off"),
                          2, UiBtnStyle::secondary, pt_in_rect(menu_mx, menu_my, 260, 380, 440, 40), settings.vsync);
                ui_button(renderer, 260, 430, 440, 40, i18n.str("menu.back"), 2, UiBtnStyle::primary,
                          pt_in_rect(menu_mx, menu_my, 260, 430, 440, 40));
                if(!graphics_message.empty()) text_fit(renderer, 260, 482, 440, graphics_message, 1, {255, 190, 170, 255});
            } else if(page==Menu::experimental) {
                const int eff_total=effective_total_distance(settings);
                ui_panel(renderer, 236, 86, 488, 404, {18, 38, 48, 240}, {11, 23, 31, 246}, {110, 198, 245, 140});
                text_fit(renderer, 260, 108, 440, i18n.str("exp.title"), 2, {214, 240, 255, 255});
                text_fit(renderer, 260, 144, 440, i18n.str("exp.warning"), 1, {255, 208, 152, 255});
                ui_button(renderer, 260, 185, 440, 40, i18n.str(settings.lod_distant_x2 ? "exp.lod_x2_on" : "exp.lod_x2_off"),
                          2, settings.lod_distant_x2 ? UiBtnStyle::primary : UiBtnStyle::secondary,
                          pt_in_rect(menu_mx, menu_my, 260, 185, 440, 40), settings.lod_distant_x2);
                text_fit(renderer, 260, 244, 440, i18n.str("exp.desc1"), 1, {188, 222, 204, 255});
                text_fit(renderer, 260, 264, 440, i18n.str("exp.effective_view") + " " + std::to_string(eff_total) + " " + i18n.str("settings.chunks") + " (" + std::to_string((eff_total * 16 + 5) / 10) + " M)", 1, {164, 238, 198, 255});
                ui_button(renderer, 260, 430, 440, 40, i18n.str("exp.back_graphics"), 2, UiBtnStyle::primary,
                          pt_in_rect(menu_mx, menu_my, 260, 430, 440, 40));
            } else {
                ui_panel(renderer, 200, 96, 560, 404);
                text_fit(renderer, 220, 118, 520, i18n.str("servers.prompt"), 1, {188, 224, 204, 255});
                ui_button(renderer, 220, 143, 520, 40, address + "_", 2, UiBtnStyle::input,
                          pt_in_rect(menu_mx, menu_my, 220, 143, 520, 40), true);
                ui_button(renderer, 220, 195, 520, 40, i18n.str("servers.connect"), 2, UiBtnStyle::primary,
                          pt_in_rect(menu_mx, menu_my, 220, 195, 520, 40));
                text_fit(renderer, 220, 244, 520, i18n.str("servers.local_title"), 1, {188, 224, 204, 255});
                rect(renderer, 220, 258, 520, 154, {10, 22, 27, 225});
                rect_outline(renderer, 220, 258, 520, 154, {56, 98, 92, 175});
                for(std::size_t i=0; i<found.size() && i<6; ++i) {
                    const int sy = 260 + int(i) * 24;
                    if(pt_in_rect(menu_mx, menu_my, 222, sy, 516, 22)) rect(renderer, 222, sy, 516, 22, {48, 94, 82, 185});
                    text_shadowed(renderer, 232, sy + 4, found[i].ip + ":" + std::to_string(found[i].port), 2, {236, 248, 240, 255});
                }
                if(found.empty()) text_fit(renderer, 234, 278, 492, i18n.str("servers.searching"), 1, {162, 196, 182, 255});
                ui_button(renderer, 220, 430, 520, 40, i18n.str("menu.back"), 2, UiBtnStyle::secondary,
                          pt_in_rect(menu_mx, menu_my, 220, 430, 520, 40));
                if(!menu_message.empty()) text_fit(renderer, 220, 480, 520, menu_message, 1, {255, 190, 170, 255});
            }
            text_centered(renderer, 20, 920, 522,
                          session_log.active() ? i18n.str("hud.session_log_active")
                                               : session_logging ? i18n.str("hud.session_log_unavail") : i18n.str("hud.session_log_off"),
                          1, {168, 204, 192, 215});
            SDL_RenderPresent(renderer);SDL_Delay(16);
        }
        SDL_StopTextInput();if(scan!=invalid_socket) net_close(scan);
        if(!running) { sdl_audio.shutdown(); gl_scene.reset();SDL_DestroyTexture(tex);SDL_DestroyRenderer(renderer);SDL_DestroyWindow(win);SDL_Quit();return 0; }
        SDL_SetRelativeMouseMode(SDL_TRUE);
    }
    {
        AudioEnvironmentState world_init_env{};
        world_init_env.in_main_menu = false;
        audio_engine.update_environment(world_init_env);
    }

    LanControl lan; if(lan_smoke) lan.tcp_port=27023;
    std::atomic<bool> server_running{true};
    std::thread local_server;
    auto local_transport = external ? std::shared_ptr<LocalTransport>{} : std::make_shared<LocalTransport>();
    if (!external) {
        try {
            if (world_path.empty()) world_path=worlds_dir/"default";
            if (active_world_title.empty()) {
                for(const auto& w : list_saved_worlds(world_path.parent_path())) {
                    if(w.folder_id == world_path.filename().string()) { active_world_title = w.display_name; break; }
                }
            }
            std::promise<ServerStart> ready; auto future=ready.get_future();
            const auto srv_wait_start = Clock::now();
            local_server=std::thread([&] {
                try {
                    run_server(0,world_path,[&]{return server_running.load();},&ready,&lan,local_transport,session_logging);
                } catch(const std::exception& e) {
                    session_log.write("error",{{"source","local_server"},{"detail",e.what()}});
                    try { ready.set_value({0, e.what()}); } catch(...) {}
                } catch(...) {
                    session_log.write("error",{{"source","local_server"},{"detail","unknown exception"}});
                    try { ready.set_value({0, "unknown server exception"}); } catch(...) {}
                }
            });
            while(future.wait_for(std::chrono::milliseconds(16))!=std::future_status::ready) {
                SDL_Event event;while(SDL_PollEvent(&event)) {
                    if(event.type==SDL_QUIT) {running=false;server_running=false;}
                    else if(event.type==SDL_KEYDOWN && event.key.keysym.sym==SDLK_ESCAPE) {
                        if(can_return_to_menu) return_to_menu=true;
                        running=false; server_running=false;
                    }
                }
                const double wt = std::chrono::duration<double>(Clock::now() - srv_wait_start).count();
                draw_menu_backdrop(renderer, wt);
                ui_panel(renderer, 210, 172, 540, 196);
                text_centered(renderer, 220, 520, 204, i18n.str("loading.title"), 4, {166, 244, 200, 255});
                text_centered(renderer, 220, 520, 276, i18n.str("loading.starting_server"), 2, {226, 244, 232, 255});
                text_centered(renderer, 220, 520, 322, i18n.str("loading.esc_cancel"), 1, {172, 206, 190, 255});
                SDL_RenderPresent(renderer);
            }
            auto started=future.get();
            if(!running) {
                server_running=false; if(local_server.joinable()) local_server.join();
                if(can_return_to_menu && return_to_menu) { running=true; SDL_SetRelativeMouseMode(SDL_FALSE); continue; }
                sdl_audio.shutdown(); gl_scene.reset();SDL_DestroyTexture(tex);SDL_DestroyRenderer(renderer);SDL_DestroyWindow(win);SDL_Quit();return 0;
            }
            if (!started.error.empty()) {
                if(screenshot.empty()) {
                    SDL_SetRelativeMouseMode(SDL_FALSE);
                    bool waiting=true;
                    while(waiting) {
                        SDL_Event event;while(SDL_PollEvent(&event)) if(event.type==SDL_QUIT || event.type==SDL_KEYDOWN || event.type==SDL_MOUSEBUTTONDOWN) waiting=false;
                        SDL_SetRenderDrawColor(renderer,25,17,18,255);SDL_RenderClear(renderer);
                        text_centered(renderer,0,960,190,i18n.str("loading.failed"),3,{255,185,165,255});
                        std::string error=started.error;for(char& c:error)c=static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                        text_centered(renderer,40,880,265,error.substr(0,115),1,{240,220,210,255});
                        text_centered(renderer,40,880,315,i18n.str("loading.failed_hint"),1,{220,195,180,255});
                        SDL_RenderPresent(renderer);SDL_Delay(16);
                    }
                }
                local_server.join(); sdl_audio.shutdown(); gl_scene.reset(); SDL_DestroyTexture(tex);SDL_DestroyRenderer(renderer);SDL_DestroyWindow(win);SDL_Quit();
                std::cerr << "Could not start local world: " << started.error << '\n'; return 1;
            }
            port=started.port;
            std::cout << "LOCAL SERVER PORT " << port << std::endl;
            std::cout << "LOCAL CLIENT TRANSPORT IN-PROCESS" << std::endl;
        } catch (const std::exception& e) {
            server_running=false; if(local_server.joinable()) local_server.join();
            sdl_audio.shutdown(); gl_scene.reset(); SDL_DestroyTexture(tex);SDL_DestroyRenderer(renderer);SDL_DestroyWindow(win);SDL_Quit();
            std::cerr << "Could not start local world: " << e.what() << '\n'; return 1;
        }
    }

    {
    Network network(port,host,local_transport,&session_log,settings.nickname,secure);
    EntityInterpolation interpolation; PlayerInterpolation player_interpolation; EntitySnapshot visual_entities;
    auto last=Clock::now(), started=last; int frames=0;
    const auto* gl_timing_env=std::getenv("VOXGIE_GL_TIMING");
    const bool gl_timing_enabled=session_log.active() && gl_timing_env && std::strcmp(gl_timing_env,"1")==0;
    double fps=0, frame_ms=0, render_ms=0, max_frame_ms=0;
    int slow_frames=0;
    struct FrameStats {
        unsigned count=0,over_16=0,over_33=0,over_100=0,paused=0,loading=0,backends=0,gl_frames=0;
        double frame_sum=0,frame_max=0,scene_sum=0,scene_max=0,present_sum=0,present_max=0;
        double gl_prepare_sum=0,gl_prepare_max=0,gl_prune_sum=0,gl_prune_max=0,gl_draw_sum=0,gl_draw_max=0;
        double gl_lod_prepare_sum=0,gl_lod_prepare_max=0,gl_lod_draw_sum=0,gl_lod_draw_max=0;
        std::size_t gl_mesh_entries_max=0,gl_terrain_draws_max=0,gl_lod_mesh_entries_max=0,gl_lod_draws_max=0,gl_lod_gpu_bytes_max=0;
    } frame_stats;
    auto last_frame_log=last;
    bool sent_click=false, sent_pause=false, sent_resume=false, sent_second_pause=false;
    int graphics_stage=0, exp_stage=0, brush_stage=0, jump_stage=0, gl_stage=0, lan_stage=0, social_stage=0;
    double prev_fog_dist=0.0; int prev_fog_total_dist=0; bool fog_regressed=false;
    double jump_start=0, jump_peak=-10000;
    bool early_saved=false, lan_confirm=false, chat_active=false, show_players=false;
    std::string chat_input, chat_notice, prev_chat_notice;
    std::vector<std::string> chat_sent_history;
    int chat_history_cursor = -1;
    std::string chat_draft_backup;
    Clock::time_point chat_last_activity{};
    bool chat_ever_active=false;
    std::size_t prev_social_msg_count=0;
    std::string prev_last_social_msg;
    bool loading=screenshot.empty() || loading_smoke;
    bool have_spawn=false; int loading_count=0,loading_total=0;
    int camera_mode=0;
    double local_body_yaw=yaw, local_walk_phase=0.0, local_swing_until=-1.0, local_swim_blend=0.0;
    Point prev_feet=player.feet;
    double local_vx=0.0, local_vy=0.0, local_vz=0.0;
    double day_phase=0.23, cloud_time=0.0;
    auto step_time_of_day=[&]() noexcept {
        day_phase+=0.125;
        day_phase-=std::floor(day_phase);
    };
    auto time_of_day_label=[&](double phase) {
        const double p=phase-std::floor(phase);
        const int total_minutes=static_cast<int>(std::lround(p*24.0*60.0)+6*60)%(24*60);
        const int hh=total_minutes/60, mm=total_minutes%60;
        char buf[32];
        std::snprintf(buf,sizeof(buf),"%02d:%02d",hh,mm);
        return std::string(buf) + " (" + i18n.time_period_name(hh) + ")";
    };

    if (exercise || fly_smoke || brush_smoke || gl_smoke || worlds_smoke) {
        SDL_Event key{}; key.type=SDL_KEYDOWN; key.key.keysym.sym=SDLK_SPACE;
        SDL_PushEvent(&key); SDL_PushEvent(&key); // Double-tap SPACE toggles creative flight!
    }
    if (debug_smoke) { SDL_Event key{}; key.type=SDL_KEYDOWN; key.key.keysym.sym=SDLK_F3; SDL_PushEvent(&key); }
    if (third_person_smoke) { SDL_Event key{}; key.type=SDL_KEYDOWN; key.key.keysym.sym=SDLK_F5; SDL_PushEvent(&key); }

    while(running && !return_to_menu) {
        auto now=Clock::now(); double dt=std::chrono::duration<double>(now-last).count();last=now;
        if (dt>0) { frame_ms=frame_ms==0?dt*1000:frame_ms*0.9+dt*100; fps=1000.0/frame_ms; if(frames>0) { max_frame_ms=std::max(max_frame_ms,dt*1000); if(dt>0.1) ++slow_frames; } }
        if (exercise && !sent_click && now-started>std::chrono::milliseconds(1400)) {
            SDL_Event click{}; click.type=SDL_MOUSEBUTTONDOWN; click.button.button=SDL_BUTTON_LEFT; SDL_PushEvent(&click); sent_click=true;
        }
        if (exercise && !sent_pause && now-started>std::chrono::milliseconds(2200)) {
            SDL_Event key{}; key.type=SDL_KEYDOWN; key.key.keysym.sym=SDLK_ESCAPE; SDL_PushEvent(&key); sent_pause=true;
        }
        if (exercise && !sent_resume && now-started>std::chrono::milliseconds(2450)) {
            SDL_Event click{}; click.type=SDL_MOUSEBUTTONDOWN; click.button.button=SDL_BUTTON_LEFT; click.button.x=480; click.button.y=280; SDL_PushEvent(&click); sent_resume=true;
        }
        if (exercise && !sent_second_pause && now-started>std::chrono::milliseconds(2750)) {
            SDL_Event key{}; key.type=SDL_KEYDOWN; key.key.keysym.sym=SDLK_ESCAPE; SDL_PushEvent(&key); sent_second_pause=true;
        }
        if (graphics_smoke) {
            auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-started).count();
            auto press=[](SDL_Keycode key) { SDL_Event e{}; e.type=SDL_KEYDOWN; e.key.keysym.sym=key; SDL_PushEvent(&e); };
            auto click=[&](Uint32 type, float x, float y) {
                SDL_Event e{}; e.type=type; e.button.button=SDL_BUTTON_LEFT; e.button.windowID=SDL_GetWindowID(win);
                SDL_RenderLogicalToWindow(renderer,x,y,&e.button.x,&e.button.y); SDL_PushEvent(&e);
            };
            if(graphics_stage==0 && elapsed>250) { press(SDLK_F3); ++graphics_stage; }
            else if(graphics_stage==1 && elapsed>500) { press(SDLK_ESCAPE); ++graphics_stage; }
            else if(graphics_stage==2 && elapsed>750) { click(SDL_MOUSEBUTTONDOWN,480,336); ++graphics_stage; } // Pause -> Options
            else if(graphics_stage==3 && elapsed>1000) { click(SDL_MOUSEBUTTONDOWN,480,200); ++graphics_stage; } // Options -> Video Settings
            else if(graphics_stage==4 && elapsed>1250) { press(SDLK_d); ++graphics_stage; }
            else if(graphics_stage==5 && elapsed>1500) { press(SDLK_r); ++graphics_stage; }
            else if(graphics_stage==6 && elapsed>1750) { press(SDLK_f); ++graphics_stage; }
            else if(graphics_stage==7 && elapsed>2050) { click(SDL_MOUSEBUTTONDOWN,680,195); ++graphics_stage; }
            else if(graphics_stage==8 && elapsed>2250) { click(SDL_MOUSEBUTTONUP,680,195); ++graphics_stage; }
            else if(graphics_stage==9 && elapsed>2500) { click(SDL_MOUSEBUTTONDOWN,480,425); ++graphics_stage; }
        }
        if(gl_smoke) {
            auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-started).count();
            auto press=[](SDL_Keycode key) { SDL_Event e{};e.type=SDL_KEYDOWN;e.key.keysym.sym=key;SDL_PushEvent(&e); };
            auto click=[&](float x,float y) { SDL_Event e{};e.type=SDL_MOUSEBUTTONDOWN;e.button.button=SDL_BUTTON_LEFT;e.button.windowID=SDL_GetWindowID(win);SDL_RenderLogicalToWindow(renderer,x,y,&e.button.x,&e.button.y);SDL_PushEvent(&e); };
            if(gl_stage==0 && elapsed>400) { press(SDLK_ESCAPE);++gl_stage; }
            else if(gl_stage==1 && elapsed>700) { click(480,336);++gl_stage; } // Pause -> Options
            else if(gl_stage==2 && elapsed>1000) { click(480,200);++gl_stage; } // Options -> Video Settings
            else if(gl_stage==3 && elapsed>1300) { click(480,425);++gl_stage; } // Toggle VSync
            else if(gl_stage==4 && elapsed>1600) { press(SDLK_f);++gl_stage; } // Toggle Fullscreen
            else if(gl_stage==5 && elapsed>1900) { click(480,475);++gl_stage; } // Back to Options
            else if(gl_stage==6 && elapsed>2200) { click(480,388);++gl_stage; } // Options -> Done
            else if(gl_stage==7 && elapsed>2500) { click(480,280);++gl_stage; } // Resume
        }
        if(experimental_smoke && !loading) {
            auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-started).count();
            auto press=[](SDL_Keycode key) { SDL_Event e{};e.type=SDL_KEYDOWN;e.key.keysym.sym=key;SDL_PushEvent(&e); };
            auto click=[&](float x,float y) { SDL_Event e{};e.type=SDL_MOUSEBUTTONDOWN;e.button.button=SDL_BUTTON_LEFT;e.button.windowID=SDL_GetWindowID(win);SDL_RenderLogicalToWindow(renderer,x,y,&e.button.x,&e.button.y);SDL_PushEvent(&e); };
            if(exp_stage==0 && elapsed>450) { press(SDLK_ESCAPE);++exp_stage; }
            else if(exp_stage==1 && elapsed>750) { click(480,336);++exp_stage; } // Pause -> Options
            else if(exp_stage==2 && elapsed>1050) { click(480,200);++exp_stage; } // Options -> Video Settings
            else if(exp_stage==3 && elapsed>1350) { click(595,114);++exp_stage; } // Video -> Experimental
        }
        if (jump_smoke && jump_stage==0 && now-started>std::chrono::seconds(2)) {
            jump_start=player.feet.y; jump_peak=jump_start;
            SDL_Event e{}; e.type=SDL_KEYDOWN; e.key.keysym.sym=SDLK_SPACE; SDL_PushEvent(&e); ++jump_stage;
        }
        if(lan_smoke) {
            auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-started).count();
            auto click=[&](float x,float y){SDL_Event e{};e.type=SDL_MOUSEBUTTONDOWN;e.button.button=SDL_BUTTON_LEFT;e.button.windowID=SDL_GetWindowID(win);SDL_RenderLogicalToWindow(renderer,x,y,&e.button.x,&e.button.y);SDL_PushEvent(&e);};
            if(lan_stage==0 && elapsed>300) {SDL_Event e{};e.type=SDL_KEYDOWN;e.key.keysym.sym=SDLK_ESCAPE;SDL_PushEvent(&e);++lan_stage;}
            else if(lan_stage==1 && elapsed>600) {click(480,440);++lan_stage;}
            else if(lan_stage==2 && elapsed>900) {click(480,440);++lan_stage;}
            else if(lan_stage==3 && elapsed>5000) {click(480,440);++lan_stage;}
        }
        if(social_smoke) {
            std::vector<SocialPlayer> p;std::vector<SocialMessage> m;int state=-1;network.social_snapshot(p,m,state);
            if(social_stage==0 && state==1 && now-started>std::chrono::milliseconds(700)) {
                SDL_Event key{};key.type=SDL_KEYDOWN;key.key.keysym.sym=SDLK_t;SDL_PushEvent(&key);
                SDL_Event input{};input.type=SDL_TEXTINPUT;std::snprintf(input.text.text,sizeof(input.text.text),"%s","\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82");SDL_PushEvent(&input);
                key.key.keysym.sym=SDLK_RETURN;SDL_PushEvent(&key);social_stage=1;
            } else if(social_stage==1 && !m.empty()) {
                SDL_Event key{};key.type=SDL_KEYDOWN;key.key.keysym.sym=SDLK_TAB;SDL_PushEvent(&key);social_stage=2;
            }
        }
        if (brush_smoke) {
            auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-started).count();
            if(brush_stage==0 && elapsed>900) {
                SDL_SetModState(KMOD_LSHIFT); SDL_Event e{}; e.type=SDL_MOUSEWHEEL; e.wheel.y=2; SDL_PushEvent(&e); ++brush_stage;
            } else if(brush_stage==1 && elapsed>1400) {
                SDL_Event e{}; e.type=SDL_MOUSEBUTTONDOWN; e.button.button=SDL_BUTTON_LEFT; SDL_PushEvent(&e); ++brush_stage;
            } else if(brush_stage==2 && elapsed>1700) { SDL_SetModState(KMOD_NONE); ++brush_stage; }
        }

        SDL_Event e;
        while(SDL_PollEvent(&e)) {
            if(e.type==SDL_QUIT) running=false;
            if(e.type==SDL_WINDOWEVENT && e.window.event==SDL_WINDOWEVENT_FOCUS_LOST) {
                show_players=false;
                f3_held=false;
                f3_toggled_debug_this_hold=false;
            }
            if(e.type==SDL_KEYUP && e.key.keysym.sym==SDLK_F3) {
                f3_held=false;
                f3_toggled_debug_this_hold=false;
            }
            if(e.type==SDL_KEYUP && e.key.keysym.sym==SDLK_TAB)show_players=false;
            if(loading) {
                if(e.type==SDL_KEYDOWN && e.key.keysym.sym==SDLK_ESCAPE) {
                    if(can_return_to_menu) return_to_menu=true;
                    else running=false;
                }
                continue;
            }
            if(chat_active) {
                if(e.type==SDL_TEXTINPUT) {
                    auto candidate=chat_input+std::string(e.text.text);
                    if(candidate.size()<=social_chat_bytes && (valid_chat(candidate) || candidate.find_first_not_of(' ')==std::string::npos))chat_input=std::move(candidate);
                    chat_history_cursor=-1;
                }
                if(e.type==SDL_KEYDOWN) {
                    auto key=e.key.keysym.sym;
                    const bool ctrl_held=(e.key.keysym.mod & (KMOD_CTRL | KMOD_GUI)) != 0;
                    if(key==SDLK_BACKSPACE) {
                        if(ctrl_held) erase_last_word_utf8(chat_input);
                        else erase_last_utf8(chat_input);
                    } else if(ctrl_held && key==SDLK_v) {
                        auto candidate=chat_input+read_clipboard_clean();
                        if(candidate.size()>social_chat_bytes) candidate.resize(social_chat_bytes);
                        if(valid_chat(candidate) || candidate.find_first_not_of(' ')==std::string::npos) chat_input=std::move(candidate);
                    } else if(ctrl_held && key==SDLK_c) {
                        if(!chat_input.empty()) SDL_SetClipboardText(chat_input.c_str());
                    } else if(key==SDLK_UP && !chat_sent_history.empty()) {
                        if(chat_history_cursor<0) {
                            chat_draft_backup=chat_input;
                            chat_history_cursor=static_cast<int>(chat_sent_history.size())-1;
                        } else if(chat_history_cursor>0) {
                            --chat_history_cursor;
                        }
                        chat_input=chat_sent_history[static_cast<std::size_t>(chat_history_cursor)];
                    } else if(key==SDLK_DOWN && chat_history_cursor>=0) {
                        if(chat_history_cursor+1<static_cast<int>(chat_sent_history.size())) {
                            ++chat_history_cursor;
                            chat_input=chat_sent_history[static_cast<std::size_t>(chat_history_cursor)];
                        } else {
                            chat_history_cursor=-1;
                            chat_input=chat_draft_backup;
                        }
                    } else if(!e.key.repeat && (key==SDLK_RETURN || key==SDLK_KP_ENTER || key==SDLK_ESCAPE)) {
                        if(key!=SDLK_ESCAPE && valid_chat(chat_input)) {
                            if(!network.send_chat(chat_input)) chat_notice=i18n.str("chat.unavailable");
                            if(chat_sent_history.empty() || chat_sent_history.back()!=chat_input) {
                                if(chat_sent_history.size()>=32) chat_sent_history.erase(chat_sent_history.begin());
                                chat_sent_history.push_back(chat_input);
                            }
                        }
                        chat_history_cursor=-1;
                        chat_input.clear();chat_active=false;SDL_StopTextInput();SDL_SetRelativeMouseMode(SDL_TRUE);
                    }
                }
                continue;
            }
            if(paused && controls_open && rebinding_action>=0) {
                if(e.type==SDL_KEYDOWN && !e.key.repeat) {
                    if(e.key.keysym.sym!=SDLK_ESCAPE) {
                        settings.controls[static_cast<std::size_t>(rebinding_action)]=static_cast<std::int32_t>(e.key.keysym.sym);
                        save_config();
                    }
                    rebinding_action=-1;
                    continue;
                }
                if(e.type==SDL_MOUSEBUTTONDOWN && e.button.button>=1 && e.button.button<=5) {
                    settings.controls[static_cast<std::size_t>(rebinding_action)]=-static_cast<std::int32_t>(e.button.button);
                    save_config();
                    rebinding_action=-1;
                    continue;
                }
            }
            if(catalog_open && !paused) {
                if(e.type==SDL_KEYDOWN && !e.key.repeat) {
                    const auto key=e.key.keysym.sym;
                    if(key==SDLK_ESCAPE || matches_binding_event(ControlAction::inventory,e)) {
                        catalog_open=false;
                        audio_engine.play_ui(WorldSoundEffect::ui_catalog_close);
                        SDL_SetRelativeMouseMode(SDL_TRUE);
                    } else if(key>=SDLK_1 && key<=SDLK_9) {
                        const int target_slot=int(key-SDLK_1);
                        int win_mx=0,win_my=0; SDL_GetMouseState(&win_mx,&win_my);
                        float lx=0.f,ly=0.f; SDL_RenderWindowToLogical(renderer,win_mx,win_my,&lx,&ly);
                        const int cx=int(lx), cy=int(ly);
                        if(cx>=246 && cx<714 && cy>=78 && cy<386) {
                            const int col=(cx-246)/52, row=(cy-78)/44;
                            const int idx=row*9+col;
                            if(col>=0 && col<9 && row>=0 && row<7 && ((cx-246)%52)<46 && ((cy-78)%44)<40 && idx>=0 && idx<int(max_material)) {
                                hotbar_slots[static_cast<std::size_t>(target_slot)]=static_cast<Voxel>(idx+1);
                                hotbar_slot=target_slot;
                                hotbar_label_timer=2.2;
                                save_config();
                                audio_engine.play_ui(WorldSoundEffect::ui_pick_block, 0.72f);
                            }
                        }
                    }
                } else if(e.type==SDL_MOUSEBUTTONDOWN && e.button.button==SDL_BUTTON_LEFT) {
                    const int cx=e.button.x, cy=e.button.y;
                    if(cx>=246 && cx<714 && cy>=78 && cy<386) {
                        const int col=(cx-246)/52, row=(cy-78)/44;
                        const int idx=row*9+col;
                        if(col>=0 && col<9 && row>=0 && row<7 && ((cx-246)%52)<46 && ((cy-78)%44)<40 && idx>=0 && idx<int(max_material)) {
                            hotbar_slots[static_cast<std::size_t>(hotbar_slot)]=static_cast<Voxel>(idx+1);
                            hotbar_label_timer=2.2;
                            save_config();
                            catalog_open=false;
                            audio_engine.play_ui(WorldSoundEffect::ui_pick_block, 0.72f);
                            SDL_SetRelativeMouseMode(SDL_TRUE);
                        }
                    } else if(!pt_in_rect(cx,cy,220,32,520,440)) {
                        catalog_open=false;
                        audio_engine.play_ui(WorldSoundEffect::ui_catalog_close);
                        SDL_SetRelativeMouseMode(SDL_TRUE);
                    }
                }
                continue;
            }
            if(paused && controls_open && e.type==SDL_MOUSEWHEEL) {
                int dy=e.wheel.direction==SDL_MOUSEWHEEL_FLIPPED ? -e.wheel.y : e.wheel.y;
                if(dy>0 && controls_scroll>0) --controls_scroll;
                else if(dy<0 && controls_scroll+controls_visible_rows<control_action_count) ++controls_scroll;
                continue;
            }
            if(e.type==SDL_KEYDOWN && !e.key.repeat) {
                auto key=e.key.keysym.sym;
                const Uint8* kb_state=SDL_GetKeyboardState(nullptr);
                const bool f3_combo_active=f3_held || (kb_state && kb_state[SDL_SCANCODE_F3]!=0);
                if(!paused && key==SDLK_f && f3_combo_active) {
                    if(f3_toggled_debug_this_hold) {
                        debug=!debug;
                        f3_toggled_debug_this_hold=false;
                    }
                    fullbright_enabled=!fullbright_enabled;
                    if(gl_scene) gl_scene->set_fullbright(fullbright_enabled);
                    graphics_message=i18n.str(fullbright_enabled ? "hud.fullbright_on" : "hud.fullbright_off");
                    audio_engine.play_ui(WorldSoundEffect::ui_click, 0.62f, fullbright_enabled ? 1.12f : 0.92f);
                    continue;
                }
                if(!paused && key==SDLK_TAB) {show_players=true;continue;}
                if(!paused && key==SDLK_t) {chat_active=true;chat_notice.clear();chat_input.clear();SDL_SetRelativeMouseMode(SDL_FALSE);SDL_StartTextInput();continue;}
                if(matches_binding_event(ControlAction::debug_overlay,e)) {
                    debug=!debug;
                    if(key==SDLK_F3) {
                        f3_held=true;
                        f3_toggled_debug_this_hold=true;
                    }
                    continue;
                }
                if(!paused && matches_binding_event(ControlAction::camera_mode,e)) { camera_mode=(camera_mode+1)%3; continue; }
                if(!paused && matches_binding_event(ControlAction::inventory,e)) {
                    catalog_open=true;
                    audio_engine.play_ui(WorldSoundEffect::ui_catalog_open);
                    SDL_SetRelativeMouseMode(SDL_FALSE);
                    continue;
                }
                if(key==SDLK_ESCAPE) {
                    if(dragging_slider) { dragging_slider=0; save_config(); }
                    rebinding_action=-1;
                    audio_engine.play_ui(WorldSoundEffect::ui_back, 0.55f);
                    if(experimental) experimental=false;
                    else if(graphics) { graphics=false; options_hub=true; }
                    else if(audio_open) { audio_open=false; options_hub=true; }
                    else if(controls_open) { controls_open=false; options_hub=true; }
                    else if(lang_in_pause) { lang_in_pause=false; options_hub=true; }
                    else if(options_hub) options_hub=false;
                    else { catalog_open=false; paused=!paused; SDL_SetRelativeMouseMode(paused?SDL_FALSE:SDL_TRUE); }
                    continue;
                }
                if(experimental) {
                    if(key==SDLK_x) set_lod_distant_x2();
                    continue;
                }
                if(graphics) {
                    if(key==SDLK_d) step_distance();
                    else if(key==SDLK_l) step_total_distance();
#ifdef VOXGIE_HEADLESS_TEST
                    else if(key==SDLK_r) set_quality();
#endif
                    else if(key==SDLK_f) set_fullscreen();
                    else if(key==SDLK_t) set_vsync();
                    else if(key==SDLK_e) { dragging_slider=0; experimental=true; }
                    else if(key==SDLK_n) step_time_of_day();
                    continue;
                }
                if(paused) {
                    if(key==SDLK_q && !options_hub && !audio_open && !controls_open && !lang_in_pause) {
                        if(can_return_to_menu) return_to_menu=true;
                        else running=false;
                    }
                    continue;
                }
                if(key==SDLK_n) { step_time_of_day(); continue; }
                if(key==SDLK_LEFTBRACKET)  {
                    brush_radius=std::clamp(brush_radius-1,0,max_brush_radius);
                    audio_engine.play_ui(WorldSoundEffect::ui_brush_step, 0.60f, 1.16f - 0.032f * float(brush_radius));
                    continue;
                }
                if(key==SDLK_RIGHTBRACKET) {
                    brush_radius=std::clamp(brush_radius+1,0,max_brush_radius);
                    audio_engine.play_ui(WorldSoundEffect::ui_brush_step, 0.60f, 1.16f - 0.032f * float(brush_radius));
                    continue;
                }
                if(key>=SDLK_1 && key<=SDLK_9) {
                    hotbar_slot=int(key-SDLK_1);
                    hotbar_label_timer=2.2;
                    audio_engine.play_ui(WorldSoundEffect::ui_hotbar_select, 0.52f, 0.94f + 0.016f * float(hotbar_slot));
                    continue;
                }
            }
            if(!paused && !catalog_open && matches_binding_event(ControlAction::jump,e)) {
                const double tap_now=std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
                if(tap_now-last_jump_tap_sec<=0.34) {
                    player.flying=!player.flying;
                    player.velocity_y=0.0;
                    player.swimming=false;
                    jump_requested=false;
                    last_jump_tap_sec=-10.0;
                } else {
                    last_jump_tap_sec=tap_now;
                    if(!player.flying) jump_requested=true;
                }
            }
            if(!paused && !catalog_open && e.type==SDL_MOUSEMOTION) {
                const double sens=0.0025*settings.mouse_sensitivity_scale();
                yaw+=double(e.motion.xrel)*sens;
                pitch=std::clamp(pitch-double(e.motion.yrel)*sens,-1.54,1.54);
            }
            if(paused && dragging_slider && e.type==SDL_MOUSEMOTION) {
                if(dragging_slider==1 && graphics && !experimental) set_distance_from_x(float(e.motion.x));
                else if(dragging_slider==2 && graphics && !experimental) set_total_distance_from_x(float(e.motion.x));
                else if(dragging_slider==3 && controls_open) set_sensitivity_from_x(float(e.motion.x));
                else if(dragging_slider>=4 && dragging_slider<=8 && audio_open) set_audio_slider_from_x(dragging_slider, float(e.motion.x));
                continue;
            }
            if(paused && dragging_slider && e.type==SDL_MOUSEBUTTONUP && e.button.button==SDL_BUTTON_LEFT) {
                if(dragging_slider==1 && graphics && !experimental) set_distance_from_x(float(e.button.x));
                else if(dragging_slider==2 && graphics && !experimental) set_total_distance_from_x(float(e.button.x));
                else if(dragging_slider==3 && controls_open) set_sensitivity_from_x(float(e.button.x));
                else if(dragging_slider>=4 && dragging_slider<=8 && audio_open) set_audio_slider_from_x(dragging_slider, float(e.button.x));
                dragging_slider=0; save_config(); continue;
            }
            if(paused && e.type==SDL_MOUSEBUTTONDOWN && e.button.button==SDL_BUTTON_LEFT) {
                const float mx=float(e.button.x), my=float(e.button.y);
                const int imx=int(mx), imy=int(my);
                audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                if(experimental && mx>=255 && mx<=705) {
                    if(my>=195 && my<235) set_lod_distant_x2();
                    else if(my>=455 && my<495) experimental=false;
                } else if(graphics && mx>=255 && mx<=705) {
                    if(mx>=485 && my>=96 && my<132) { dragging_slider=0; experimental=true; }
                    else if(my>=170 && my<210) { set_distance_from_x(mx); dragging_slider=1; }
#ifdef VOXGIE_HEADLESS_TEST
                    else if(my>=215 && my<255) set_quality();
#endif
                    else if(my>=260 && my<300) set_fullscreen();
                    else if(my>=336 && my<376) { set_total_distance_from_x(mx); dragging_slider=2; }
                    else if(my>=405 && my<445) set_vsync();
                    else if(my>=455 && my<495) { graphics=false; options_hub=true; }
                } else if(audio_open) {
                    if(imx>=190 && imx<=770) {
                        if(imy>=113 && imy<145) { dragging_slider=4; set_audio_slider_from_x(4, mx); }
                        else if(imy>=167 && imy<199) { dragging_slider=5; set_audio_slider_from_x(5, mx); }
                        else if(imy>=221 && imy<253) { dragging_slider=6; set_audio_slider_from_x(6, mx); }
                        else if(imy>=275 && imy<307) { dragging_slider=7; set_audio_slider_from_x(7, mx); }
                        else if(imy>=329 && imy<361) { dragging_slider=8; set_audio_slider_from_x(8, mx); }
                    }
                    if(imy>=446 && imy<484) {
                        if(imx>=184 && imx<=390) play_3d_sound_preview();
                        else if(imx>=400 && imx<=572) { settings.reset_audio(); sync_audio_volumes(); save_config(); }
                        else if(imx>=582 && imx<=776) { dragging_slider=0; save_config(); audio_open=false; options_hub=true; }
                    }
                } else if(controls_open) {
                    if(imx>=190 && imx<=770 && imy>=126 && imy<160) {
                        set_sensitivity_from_x(mx); dragging_slider=3;
                    } else if(imx>=516 && imx<=726 && imy>=174 && imy<426) {
                        const std::size_t row=static_cast<std::size_t>((imy-174)/42);
                        if(((imy-174)%42)<36 && controls_scroll+row<control_action_count) {
                            rebinding_action=static_cast<int>(controls_scroll+row);
                        }
                    } else if(imx>=746 && imx<=782) {
                        if(imy>=174 && imy<214 && controls_scroll>0) --controls_scroll;
                        else if(imy>=388 && imy<428 && controls_scroll+controls_visible_rows<control_action_count) ++controls_scroll;
                    } else if(imy>=454 && imy<492) {
                        if(imx>=184 && imx<=470) { settings.reset_controls(); save_config(); rebinding_action=-1; }
                        else if(imx>=486 && imx<=782) { rebinding_action=-1; controls_open=false; options_hub=true; }
                    }
                } else if(lang_in_pause) {
                    const auto langs = i18n.available_languages(asset_paths.assets_dir, asset_paths.resolve_pack_dir(settings.resource_pack));
                    for(std::size_t i=0; i<langs.size() && i<6; ++i) {
                        const int bx = (i % 2 == 0) ? 190 : 490;
                        const int by = 136 + int(i / 2) * 58;
                        if(imx>=bx && imx<=bx+280 && imy>=by && imy<by+46) {
                            settings.language = langs[i].code;
                            reload_assets_and_lang(gl_scene.get());
                            save_config();
                        }
                    }
                    if(imx>=190 && imx<=770 && imy>=326 && imy<368) {
                        cycle_resource_pack();
                    } else if(imx>=300 && imx<=660 && imy>=430 && imy<470) {
                        lang_in_pause=false; options_hub=true;
                    }
                } else if(options_hub && imx>=260 && imx<=700) {
                    constexpr int top_y=102;
                    if(imy>=top_y+74 && imy<top_y+114) { options_hub=false; graphics=true; }
                    else if(imy>=top_y+122 && imy<top_y+162) { options_hub=false; audio_open=true; }
                    else if(imy>=top_y+170 && imy<top_y+210) { options_hub=false; rebinding_action=-1; controls_scroll=0; controls_open=true; }
                    else if(imy>=top_y+218 && imy<top_y+258) { options_hub=false; lang_in_pause=true; }
                    else if(imy>=top_y+270 && imy<top_y+312) { options_hub=false; }
                } else if(!graphics && !experimental && !options_hub && !audio_open && !controls_open && !lang_in_pause) {
                    if(mx>=700 && mx<=944 && my>=48 && my<=84) {
                        cycle_language();
                    } else if(mx>=350 && mx<=610) {
                        if(my>=260 && my<=300) { paused=false;SDL_SetRelativeMouseMode(SDL_TRUE); }
                        else if(my>=316 && my<=356) options_hub=true;
                        else if(my>=372 && my<=412) {
                            if(can_return_to_menu) return_to_menu=true;
                            else running=false;
                        }
                        else if(my>=422 && my<=462 && !external) {
                            if(lan.status==1 || lan.requested) {lan.requested=false;lan_confirm=false;}
                            else if(lan_confirm) {lan.requested=true;lan_confirm=false;}
                            else lan_confirm=true;
                        }
                    }
                }
                continue;
            }
            if(!paused && !catalog_open && e.type==SDL_MOUSEWHEEL) {
                int dy=e.wheel.direction==SDL_MOUSEWHEEL_FLIPPED ? -e.wheel.y : e.wheel.y;
                if(SDL_GetModState() & KMOD_SHIFT) {
                    const int prev_r = brush_radius;
                    brush_radius=std::clamp(brush_radius+dy,0,max_brush_radius);
                    if(brush_radius != prev_r) {
                        audio_engine.play_ui(WorldSoundEffect::ui_brush_step, 0.60f, 1.16f - 0.032f * float(brush_radius));
                    }
                } else if(dy!=0) {
                    hotbar_slot = ((hotbar_slot - (dy > 0 ? 1 : -1)) % 9 + 9) % 9;
                    hotbar_label_timer = 2.2;
                    audio_engine.play_ui(WorldSoundEffect::ui_hotbar_select, 0.50f, 0.94f + 0.016f * float(hotbar_slot));
                }
                continue;
            }
            if(!paused && !catalog_open && network.connected()) {
                const bool do_attack = matches_binding_event(ControlAction::attack_break, e);
                const bool do_place  = matches_binding_event(ControlAction::place_block, e);
                const bool do_pick   = matches_binding_event(ControlAction::pick_block, e);
                if(do_attack || do_place || do_pick) {
                    if(do_attack || do_place) local_swing_until=std::chrono::duration<double>(now.time_since_epoch()).count()+0.30;
                    std::string status;bool entities_ready=false;std::shared_ptr<const EntitySnapshot> entities;auto cache=network.snapshot(status,nullptr,nullptr,&entities,&entities_ready);
                    Vector eye{player.feet.x,player.feet.y+player.eye_offset_y,player.feet.z};
                    const AudioVec3 ear_vec{eye.x, eye.y, eye.z};
                    const auto& picking=same_entity_geometry(visual_entities,*entities)?visual_entities:*entities;
                    auto hit=trace_scene(*cache,picking,eye,look(yaw,pitch),50,true);
                    if(hit.voxel && hit.voxel!=255) {
                        if(do_pick) {
                            const Voxel picked = material_of(hit.voxel);
                            if(picked >= 1 && picked <= max_material) {
                                int existing = -1;
                                for(int si=0; si<9; ++si) if(hotbar_slots[std::size_t(si)]==picked) { existing=si; break; }
                                if(existing >= 0) hotbar_slot = existing;
                                else hotbar_slots[std::size_t(hotbar_slot)] = picked;
                                hotbar_label_timer = 2.2;
                                save_config();
                                audio_engine.play_ui(WorldSoundEffect::ui_pick_block, 0.72f);
                            }
                        } else if(do_attack) {
                            audio_director.on_block_break(*cache, ear_vec, hit.entity, hit.cell, hit.local, hit.voxel, brush_radius);
                            if(hit.entity)network.remove_entity(hit.entity->id(),hit.entity->revision(),hit.local,brush_radius);
                            else network.remove(hit.cell,brush_radius);
                        } else if(!(hit.entity && (hit.entity->rotation_pivot() || hit.entity->pose6d()))) {
                            const Voxel active_mat = hotbar_slots[static_cast<std::size_t>(hotbar_slot)];
                            const Vec3 place{
                                hit.cell.x+static_cast<std::int64_t>(std::lround(hit.normal.x)),
                                hit.cell.y+static_cast<std::int64_t>(std::lround(hit.normal.y)),
                                hit.cell.z+static_cast<std::int64_t>(std::lround(hit.normal.z))
                            };
                            const auto a=address_of(place);
                            if(valid_voxel_position(place) && cache->get(a.chunk)) {
                                if(brush_radius == 0) {
                                    const Voxel cur_place=sample(*cache,place,false);
                                    if((cur_place==air || cur_place==water) &&
                                       !entity_solid(*entities,place) &&
                                       !entity_solid(picking,place) &&
                                       (active_mat==water || !make_player_block_box(player.feet.x,player.feet.y,player.feet.z).contains(place))) {
                                        audio_director.on_block_place(*cache, ear_vec, place, active_mat, 0);
                                        network.place(place,active_mat,0);
                                    }
                                } else {
                                    audio_director.on_block_place(*cache, ear_vec, place, active_mat, brush_radius);
                                    network.place(place,active_mat,brush_radius);
                                }
                            }
                        }
                    } else if(do_attack) {
                        audio_director.on_empty_swing();
                    }
                }
            }
        }
        if (!running || return_to_menu) break;

        const double now_sec=std::chrono::duration<double>(now.time_since_epoch()).count();
        Point spawn;
        if (network.take_spawn(spawn)) { player.feet=spawn; prev_feet=spawn; player.velocity_y=0; local_vx=local_vy=local_vz=0.0; local_body_yaw=yaw; have_spawn=true; }
        std::vector<SocialPlayer> social_players;std::vector<SocialMessage> social_messages;int social_status=-1;std::uint64_t self_id=0;std::string social_notice;network.social_snapshot(social_players,social_messages,social_status,&self_id,&social_notice);
        std::string status; std::vector<RemotePlayer> authoritative_others; NetworkStats net_stats;bool entities_ready=false;std::shared_ptr<const EntitySnapshot> entities;
        auto cache_snapshot=network.snapshot(status,&authoritative_others,&net_stats,&entities,&entities_ready);const Cache& cache=*cache_snapshot;
        auto others=player_interpolation.sample_avatars(authoritative_others,now_sec);
        const std::string localized_status = translate_status_label(i18n, status);
        visual_entities=interpolation.sample(*entities,now_sec);

        if(loading) {
            loading_count=loading_total=0;
            if(have_spawn) {
                auto centre=address_of({static_cast<std::int64_t>(std::floor(player.feet.x)),static_cast<std::int64_t>(std::floor(player.feet.y)),static_cast<std::int64_t>(std::floor(player.feet.z))}).chunk;
                for(int y=-1;y<=2;++y) for(int z=-1;z<=1;++z) for(int x=-1;x<=1;++x) {
                    Vec3 c{centre.x+x,centre.y+y,centre.z+z};if(!valid_chunk_position(c)) continue;
                    ++loading_total;if(cache.get(c)) ++loading_count;
                }
                if(network.connected() && entities_ready && loading_total>0 && loading_count==loading_total) {
                    loading=false;std::cout<<"LOADING READY "<<loading_count<<"/"<<loading_total<<std::endl;
                }
            }
        }
        // Pre-filter nearby entities once per frame & deduplicate pointers across authoritative/visual snapshots
        std::vector<const EntityReplica*> player_nearby_entities;
        if (!entities->empty() || !visual_entities.empty()) {
            const std::int64_t pbx0 = static_cast<std::int64_t>(std::floor(player.feet.x)) - 20;
            const std::int64_t pbx1 = static_cast<std::int64_t>(std::floor(player.feet.x)) + 20;
            const std::int64_t pby0 = static_cast<std::int64_t>(std::floor(player.feet.y)) - 20;
            const std::int64_t pby1 = static_cast<std::int64_t>(std::floor(player.feet.y)) + 38;
            const std::int64_t pbz0 = static_cast<std::int64_t>(std::floor(player.feet.z)) - 20;
            const std::int64_t pbz1 = static_cast<std::int64_t>(std::floor(player.feet.z)) + 20;
            auto consider_entity = [&](const std::shared_ptr<const EntityReplica>& e) {
                if (!e) return;
                const Vec3 wmin = e->world_min(), wmax = e->world_max();
                if (wmax.x < pbx0 || wmin.x > pbx1 ||
                    wmax.y < pby0 || wmin.y > pby1 ||
                    wmax.z < pbz0 || wmin.z > pbz1) return;
                const EntityReplica* raw = e.get();
                if (std::find(player_nearby_entities.begin(), player_nearby_entities.end(), raw) == player_nearby_entities.end()) {
                    player_nearby_entities.push_back(raw);
                }
            };
            for (const auto& e : *entities) consider_entity(e);
            for (const auto& e : visual_entities) consider_entity(e);
        }
        Vec3 move_mru_coord{std::numeric_limits<std::int64_t>::max(), 0, 0};
        const CachedChunk* move_mru_chunk = nullptr;
        bool move_mru_valid = false;
        auto sample_player_fast = [&](Vec3 p, bool unloaded_solid) -> Voxel {
            if (!valid_voxel_position(p)) return unloaded_solid ? stone : air;
            const auto a = address_of(p);
            if (!move_mru_valid || !(a.chunk == move_mru_coord)) {
                move_mru_coord = a.chunk;
                move_mru_chunk = cache.get(a.chunk);
                move_mru_valid = true;
            }
            if (!move_mru_chunk) return unloaded_solid ? stone : air;
            if (move_mru_chunk->empty) return air;
            return move_mru_chunk->blocks[index(a.x, a.y, a.z)];
        };
        const auto solid_query = [&](Vec3 p) {
            const auto v = sample_player_fast(p, true);
            if (v != air && v != water) return true;
            for (const EntityReplica* ent : player_nearby_entities) {
                if (ent->intersects_cell(p)) return true;
            }
            return false;
        };
        const auto water_query = [&](Vec3 p) { return sample_player_fast(p, false) == water; };
        prev_feet=player.feet;
        if(!paused && !loading && !chat_active && !catalog_open && network.connected()) {
            const Uint8* keys=SDL_GetKeyboardState(nullptr);
            const Uint32 mouse_mask=SDL_GetMouseState(nullptr,nullptr);
            double fwd = double(is_binding_down(ControlAction::move_forward,keys,mouse_mask)) - double(is_binding_down(ControlAction::move_back,keys,mouse_mask));
            double str = double(is_binding_down(ControlAction::move_right,keys,mouse_mask))   - double(is_binding_down(ControlAction::move_left,keys,mouse_mask));
            const double len = std::hypot(fwd, str);
            if(len > 1.0) { fwd /= len; str /= len; }
            PlayerMoveInput mv{};
            mv.wish_dir_x = std::sin(yaw) * fwd + std::cos(yaw) * str;
            mv.wish_dir_z = std::cos(yaw) * fwd - std::sin(yaw) * str;
            mv.jump_pressed = jump_requested;
            mv.jump_held  = is_binding_down(ControlAction::jump,keys,mouse_mask);
            mv.sneak_held = is_binding_down(ControlAction::sneak,keys,mouse_mask);
            mv.sprint_held = is_binding_down(ControlAction::sprint,keys,mouse_mask) && (fwd > 0.1 || player.flying || player.swimming);
            step_player_movement(player, mv, dt, solid_query, water_query);
        } else if(!paused && !loading) {
            PlayerMoveInput idle_mv{};
            step_player_movement(player, idle_mv, dt, solid_query, water_query);
        }
        // Carry player horizontally along moving / floating 6-DOF bodies underfoot (platform friction):
        if(!paused && !loading && !player.flying && dt > 1e-4 && std::abs(player.velocity_y) < 0.25 && !player_nearby_entities.empty()) {
            const double cdt = std::min(dt, 0.05);
            const Vec3 under_foot{
                static_cast<std::int64_t>(std::floor(player.feet.x)),
                static_cast<std::int64_t>(std::floor(player.feet.y - 0.12)),
                static_cast<std::int64_t>(std::floor(player.feet.z))
            };
            for(const EntityReplica* ent : player_nearby_entities) {
                if(!ent || !ent->pose6d() || !ent->intersects_cell(under_foot)) continue;
                const auto& p6 = *ent->pose6d();
                const Vec3d arm{player.feet.x - p6.com_pos.x, player.feet.y - p6.com_pos.y, player.feet.z - p6.com_pos.z};
                const Vec3d v_sup = p6.lin_vel + p6.ang_vel.cross(arm);
                const double dx_c = std::clamp(v_sup.x * cdt, -6.0, 6.0);
                const double dz_c = std::clamp(v_sup.z * cdt, -6.0, 6.0);
                if(std::abs(dx_c) + std::abs(dz_c) > 1e-5) {
                    const Point cand{player.feet.x + dx_c, player.feet.y, player.feet.z + dz_c};
                    if(!player_collides(cand, solid_query)) player.feet = cand;
                }
                break;
            }
        }
        if(dt>1e-4 && !paused && !loading) {
            const double inv_dt=1.0/std::max(dt,0.002);
            local_vx=std::clamp((player.feet.x-prev_feet.x)*inv_dt,-350.0,350.0);
            local_vy=std::clamp((player.feet.y-prev_feet.y)*inv_dt,-350.0,350.0);
            local_vz=std::clamp((player.feet.z-prev_feet.z)*inv_dt,-350.0,350.0);
        } else {
            local_vx=local_vy=local_vz=0.0;
        }
        const bool local_grounded=!player.flying && !player.swimming && std::abs(player.velocity_y)<0.05 &&
                                  player_collides({player.feet.x,player.feet.y-0.05,player.feet.z},solid_query);
        Vec3 pos{static_cast<std::int64_t>(std::floor(player.feet.x)),static_cast<std::int64_t>(std::floor(player.feet.y)),static_cast<std::int64_t>(std::floor(player.feet.z))};
        {
            std::uint32_t net_flags=avatar_flag_oriented;
            if(local_grounded)   net_flags|=avatar_flag_grounded;
            if(player.sneaking)  net_flags|=avatar_flag_crouching;
            if(player.sprinting) net_flags|=avatar_flag_sprinting;
            if(player.swimming)  net_flags|=avatar_flag_swimming;
            if(now_sec<local_swing_until) net_flags|=avatar_flag_swing;
            network.update(address_of(pos).chunk, player.feet, effective_distance(settings.distance),
                           yaw, pitch, local_vx, local_vy, local_vz, net_flags);
        }
        if(!paused && !loading && dt>0) {
            const double sim_dt=std::min(dt,0.1);
            day_phase+=sim_dt/600.0;
            day_phase-=std::floor(day_phase);
            cloud_time+=sim_dt;
            if(hotbar_label_timer>0.0) hotbar_label_timer=std::max(0.0,hotbar_label_timer-sim_dt);
            const double lhspeed=std::hypot(local_vx,local_vz);
            const double swim_target=player.swimming?1.0:0.0;
            local_swim_blend+=(swim_target-local_swim_blend)*(1.0-std::exp(-8.5*sim_dt));
            if(std::abs(local_swim_blend-swim_target)<1e-4)local_swim_blend=swim_target;
            if(lhspeed>0.8 || player.swimming) {
                const double cadence = avatar_walk_cadence(lhspeed, player.swimming);
                local_walk_phase=std::fmod(local_walk_phase+sim_dt*cadence,6.283185307179586);
            } else {
                local_walk_phase-=std::sin(local_walk_phase)*std::clamp(sim_dt*9.0,0.0,0.8);
            }
        }
        jump_requested=false;
        if(jump_stage) jump_peak=std::max(jump_peak,player.feet.y);
        const double smooth_feet_y=player.feet.y+player.step_smooth_y;
        const double swim_bob=(local_swim_blend>0.01)?(0.16*std::sin(local_walk_phase)*local_swim_blend):0.0;
        Vector eye{player.feet.x,smooth_feet_y+player.eye_offset_y+swim_bob,player.feet.z};
        Hit selected;
        if(!paused && !loading && !chat_active && !catalog_open && network.connected() && camera_mode!=2) selected=trace_scene(cache,visual_entities,eye,look(yaw,pitch),50,true);

        const double local_swing_prog=(local_swing_until>now_sec)?(1.0-(local_swing_until-now_sec)/0.30):0.0;
        const AvatarPose self_pose=evaluate_avatar_kinematics(
            self_id,Point{player.feet.x,smooth_feet_y,player.feet.z},yaw,pitch,
            std::hypot(local_vx,local_vz),local_vy,
            local_grounded,local_walk_phase,local_swing_prog,local_body_yaw,std::min(dt,0.1),true,
            player.sneaking,player.swimming,local_swim_blend
        );

        Vector render_eye=eye;
        double render_yaw=yaw, render_pitch=pitch;
        std::vector<AvatarPose> render_players=others;
        const AvatarPose* first_person_shadow = &self_pose;
        if(camera_mode!=0) {
            render_players.push_back(self_pose);
            first_person_shadow = nullptr; // already in render_players!
            const Vector cam_pivot{player.feet.x,smooth_feet_y+player.eye_offset_y-0.6,player.feet.z};
            constexpr double max_cam_dist=36.0;
            if(camera_mode==1) {
                const Vector f_dir=look(yaw,pitch);
                const Vector back_dir{-f_dir.x,-f_dir.y,-f_dir.z};
                const auto cam_hit=trace_scene(cache,visual_entities,cam_pivot,back_dir,max_cam_dist,true);
                const double pull=cam_hit.voxel?std::max(3.5,cam_hit.dist-2.2):max_cam_dist;
                render_eye={cam_pivot.x+back_dir.x*pull,cam_pivot.y+back_dir.y*pull,cam_pivot.z+back_dir.z*pull};
            } else {
                const Vector front_dir=look(yaw,pitch);
                const auto cam_hit=trace_scene(cache,visual_entities,cam_pivot,front_dir,max_cam_dist,true);
                const double pull=cam_hit.voxel?std::max(3.5,cam_hit.dist-2.2):max_cam_dist;
                render_eye={cam_pivot.x+front_dir.x*pull,cam_pivot.y+front_dir.y*pull,cam_pivot.z+front_dir.z*pull};
                render_yaw=wrap_angle_rad(yaw+3.14159265358979323846);
                render_pitch=-pitch;
            }
        }
        {
            const Vector af = look(render_yaw, render_pitch);
            const Vector ar{std::cos(render_yaw), 0.0, -std::sin(render_yaw)};
            const Vector au{-std::sin(render_yaw)*std::sin(render_pitch), std::cos(render_pitch), -std::cos(render_yaw)*std::sin(render_pitch)};
            audio_director.step_frame(
                dt, loading, paused, cache, player,
                local_vx, local_vy, local_vz, local_grounded, local_walk_phase,
                AudioVec3{render_eye.x, render_eye.y, render_eye.z},
                AudioVec3{af.x, af.y, af.z},
                AudioVec3{au.x, au.y, au.z},
                AudioVec3{ar.x, ar.y, ar.z},
                player_nearby_entities, visual_entities, others,
                static_cast<TerrainVersion>(network.terrain_version()),
                network.world_seed(), day_phase);
        }

        const int native_dist=effective_distance(settings.distance);
        const int total_dist=effective_total_distance(settings);
        auto render_start=Clock::now();GLSceneTiming gl_timing{};
        if(!(gl_scene && (!loading || have_spawn))) {
            SDL_SetRenderDrawColor(renderer,0,0,0,255); SDL_RenderClear(renderer);
        }
        if(gl_scene && (!loading || have_spawn)) {
            TerrainVersion lod_terrain_ver=TerrainVersion::biomes;
            std::uint64_t lod_world_seed=0;
            std::shared_ptr<const LodEditSnapshot> all_edits, lod_edits;
            network.lod_state(lod_terrain_ver,all_edits,&lod_world_seed);
            if(total_dist>native_dist)lod_edits=std::move(all_edits);
            const double gl_maxdist=double(total_dist*chunk_edge);
            const Vec3 stream_centre_chunk=address_of(pos).chunk;
            gl_scene->set_fullbright(fullbright_enabled);
            SDL_RenderFlush(renderer);
            gl_scene->render(cache_snapshot,visual_entities,render_players,render_eye,render_yaw,render_pitch,gl_maxdist,selected,brush_radius,network.order_snapshot(),gl_timing_enabled?&gl_timing:nullptr,native_dist,total_dist,lod_terrain_ver,lod_edits,stream_centre_chunk,day_phase,cloud_time,lod_world_seed,network.optimistic_edit_epoch(),first_person_shadow);
            if(!loading) {
                const double cur_fog=gl_scene->current_fog_distance();
                if(prev_fog_total_dist==total_dist && prev_fog_dist<=gl_maxdist+0.01 && cur_fog+0.01<prev_fog_dist) fog_regressed=true;
                prev_fog_dist=cur_fog; prev_fog_total_dist=total_dist;
            }
#ifdef VOXGIE_HEADLESS_TEST
            if(gl_scene->entity_budget_hit()) {
                std::cerr<<"OpenGL entity mesh limit; switching to raycast\n";
                set_backend(0);graphics_message="ENTITY MESH LIMIT - RAYCAST";
            }
        }
        if(!running) break;
        if(!gl_scene) {
            render_scene(pixels,rw,rh,cache,visual_entities,render_players,render_eye,render_yaw,render_pitch,settings.distance*double(chunk_edge),selected,brush_radius);SDL_UpdateTexture(tex,nullptr,pixels.data(),rw*4);
            SDL_RenderCopy(renderer,tex,nullptr,nullptr);
        }
#else
            if(gl_scene->entity_budget_hit()) graphics_message=i18n.str("hud.mesh_limit");
        }
#endif
        render_ms=std::chrono::duration<double,std::milli>(Clock::now()-render_start).count();

        // Live logical mouse coordinates for Pause/Settings/Catalog hover highlights
        int ui_mx = -1, ui_my = -1;
        if (paused || catalog_open) {
            int win_mx = 0, win_my = 0;
            SDL_GetMouseState(&win_mx, &win_my);
            float lx = 0.f, ly = 0.f;
            SDL_RenderWindowToLogical(renderer, win_mx, win_my, &lx, &ly);
            ui_mx = int(lx); ui_my = int(ly);
        }

        if(!loading) {
            // --- 3D-Projected Floating Player Nameplates above Remote Avatars ---
            if(!others.empty() && !social_players.empty()) {
                const Vector cam_f=look(render_yaw,render_pitch);
                const Vector cam_r{std::cos(render_yaw),0.0,-std::sin(render_yaw)};
                const Vector cam_u{-std::sin(render_yaw)*std::sin(render_pitch),std::cos(render_pitch),-std::cos(render_yaw)*std::sin(render_pitch)};
                constexpr double aspect=960.0/540.0;
                for(const auto& rp:others) {
                    auto sit=std::find_if(social_players.begin(),social_players.end(),[&](const SocialPlayer& sp){return sp.id==rp.id;});
                    const std::string nick=(sit!=social_players.end() && !sit->nickname.empty())?sit->nickname:("P"+std::to_string(rp.id));
                    const Vector tag_pos{rp.position.x,rp.position.y+19.8,rp.position.z};
                    const Vector rel{tag_pos.x-render_eye.x,tag_pos.y-render_eye.y,tag_pos.z-render_eye.z};
                    const double cz=rel.x*cam_f.x+rel.y*cam_f.y+rel.z*cam_f.z;
                    if(cz<=0.35 || cz>640.0)continue;
                    const double cx=rel.x*cam_r.x+rel.y*cam_r.y+rel.z*cam_r.z;
                    const double cy=rel.x*cam_u.x+rel.y*cam_u.y+rel.z*cam_u.z;
                    const double ndc_x=cx/(cz*aspect*0.65);
                    const double ndc_y=cy/(cz*0.65);
                    if(std::abs(ndc_x)>1.12 || std::abs(ndc_y)>1.12)continue;
                    const double dist3d=std::sqrt(rel.x*rel.x+rel.y*rel.y+rel.z*rel.z);
                    bool occluded=false;
                    if(dist3d>1.0) {
                        const Vector ray_d{rel.x/dist3d,rel.y/dist3d,rel.z/dist3d};
                        const auto los=trace_scene(cache,visual_entities,render_eye,ray_d,dist3d,true);
                        if(los.voxel && los.dist+1.8<dist3d)occluded=true;
                    }
                    if(occluded && dist3d>240.0)continue;
                    const int sx=static_cast<int>(std::lround((ndc_x*0.5+0.5)*960.0));
                    const int sy=static_cast<int>(std::lround((0.5-ndc_y*0.5)*540.0));
                    const int tw=std::clamp(measure_ui_text_width(nick,1)+14,32,240);
                    const int tx=sx-tw/2;
                    const int ty=sy-16;
                    const Uint8 bg_a=occluded?Uint8(88):Uint8(178);
                    const Uint8 bd_a=occluded?Uint8(70):Uint8(145);
                    const Uint8 fg_a=occluded?Uint8(135):Uint8(255);
                    rect(renderer,tx,ty,tw,15,{10,22,28,bg_a});
                    rect_outline(renderer,tx,ty,tw,15,{96,192,158,bd_a});
                    text_centered(renderer,tx,tw,ty+4,nick,1,{234,248,242,fg_a});
                }
            }

            const bool has_target = (selected.voxel != 0 && selected.voxel != 255);
            // Unobtrusive warning pill only when network is degraded or GPU budget is hit
            if (!debug && (status != "CONNECTED" || (gl_scene && gl_scene->budget_hit()))) {
                const std::string warn_txt = (status != "CONNECTED") ? localized_status : i18n.str("hud.mesh_limit");
                const int ww = std::clamp(measure_ui_text_width(warn_txt, 1) + 28, 96, 360);
                rect(renderer, 952 - ww, 8, ww, 20, {12, 24, 30, 195});
                rect_outline(renderer, 952 - ww, 8, ww, 20, {245, 196, 102, 180});
                text_centered(renderer, 952 - ww, ww, 14, warn_txt, 1, {255, 224, 162, 255});
            }

            // --- Clean Minimalist HUD: Compact Crosshair + 9-Slot Block Hotbar ---
            if (!paused) {
                if (!catalog_open) {
                    draw_hud_crosshair(renderer, has_target, selected.entity != nullptr);
                }

                // Centered 9-slot hotbar at bottom of screen
                constexpr int slot_w = 40, slot_step = 42;
                constexpr int bar_w = 9 * slot_step + 6;
                constexpr int bar_x = (960 - bar_w) / 2;
                constexpr int bar_y = 486;
                rect(renderer, bar_x, bar_y, bar_w, 46, {10, 20, 26, 212});
                rect_outline(renderer, bar_x, bar_y, bar_w, 46, {74, 134, 116, 175});
                static const std::array<std::string, 9> kSlotDigits = {"1","2","3","4","5","6","7","8","9"};
                for (int si = 0; si < 9; ++si) {
                    const int sx = bar_x + 4 + si * slot_step;
                    const int sy = bar_y + 3;
                    const bool sel = (si == hotbar_slot);
                    vgrad_rect(renderer, sx, sy, slot_w, 40,
                               sel ? SDL_Color{56, 112, 92, 246} : SDL_Color{20, 38, 44, 226},
                               sel ? SDL_Color{30, 68, 56, 248}  : SDL_Color{12, 24, 30, 232});
                    rect_outline(renderer, sx, sy, slot_w, 40,
                                 sel ? SDL_Color{245, 252, 248, 255} : SDL_Color{56, 92, 88, 175});
                    if (sel) rect_outline(renderer, sx - 1, sy - 1, slot_w + 2, 42, {158, 242, 198, 210});
                    draw_voxel_iso_icon(renderer, float(sx + 20), float(sy + 23), sel ? 11.2f : 9.8f,
                                        material_atlas, hotbar_slots[std::size_t(si)]);
                    text_shadowed(renderer, sx + 3, sy + 3, kSlotDigits[std::size_t(si)], 1,
                                  sel ? SDL_Color{255, 238, 132, 255} : SDL_Color{146, 182, 172, 195});
                }

                // Subtle brush badge next to hotbar when sphere brush > R0 (or flight indicator)
                if (brush_radius > 0 || player.flying) {
                    std::string badge;
                    if (brush_radius > 0) badge = "R" + std::to_string(brush_radius);
                    if (player.flying) badge += (badge.empty() ? "FLY" : " FLY");
                    const int bw = std::max(38, measure_ui_text_width(badge, 1) + 14);
                    rect(renderer, bar_x + bar_w + 6, bar_y + 13, bw, 20, {12, 26, 32, 200});
                    rect_outline(renderer, bar_x + bar_w + 6, bar_y + 13, bw, 20,
                                 player.flying ? SDL_Color{122, 218, 252, 195} : SDL_Color{116, 218, 168, 190});
                    text_centered(renderer, bar_x + bar_w + 6, bw, bar_y + 19, badge, 1, {222, 248, 236, 255});
                }

                // Fading active block name above hotbar on slot switch
                if (hotbar_label_timer > 0.01 && !catalog_open) {
                    const double a_f = std::clamp(hotbar_label_timer / 0.6, 0.0, 1.0);
                    const Uint8 a_u = static_cast<Uint8>(std::lround(245.0 * a_f));
                    const Uint8 bg_u = static_cast<Uint8>(std::lround(155.0 * a_f));
                    const std::string item_name = i18n.block_name(hotbar_slots[static_cast<std::size_t>(hotbar_slot)]);
                    const int nw = measure_ui_text_width(item_name, 1) + 16;
                    rect(renderer, (960 - nw) / 2, bar_y - 22, nw, 17, {8, 18, 24, bg_u});
                    text_centered(renderer, (960 - nw) / 2, nw, bar_y - 17, item_name, 1, {242, 252, 246, a_u});
                }

                // Full 63-Block Creative Selection Catalog (9x7 grid, 'E' by default)
                if (catalog_open) {
                    vgrad_rect(renderer, 0, 0, 960, 480, {4, 10, 15, 148}, {6, 16, 20, 176});
                    ui_panel(renderer, 220, 32, 520, 440);
                    text_centered(renderer, 240, 480, 46, i18n.str("catalog.title"), 2, {234, 248, 238, 255});
                    Voxel hovered_mat = air;
                    for (int idx = 0; idx < int(max_material); ++idx) {
                        const int col = idx % 9, row = idx / 9;
                        const int cx = 246 + col * 52;
                        const int cy = 78 + row * 44;
                        const Voxel mat = static_cast<Voxel>(idx + 1);
                        const bool hov = pt_in_rect(ui_mx, ui_my, cx, cy, 46, 40);
                        const bool in_cur = (hotbar_slots[static_cast<std::size_t>(hotbar_slot)] == mat);
                        if (hov) hovered_mat = mat;
                        vgrad_rect(renderer, cx, cy, 46, 40,
                                   hov ? SDL_Color{58, 116, 94, 248} : SDL_Color{20, 38, 44, 236},
                                   hov ? SDL_Color{32, 72, 58, 250}  : SDL_Color{12, 24, 30, 242});
                        rect_outline(renderer, cx, cy, 46, 40,
                                     hov ? SDL_Color{255, 236, 122, 255}
                                         : (in_cur ? SDL_Color{142, 240, 192, 230} : SDL_Color{58, 96, 92, 185}));
                        draw_voxel_iso_icon(renderer, float(cx + 23), float(cy + 22), hov ? 11.4f : 10.0f, material_atlas, mat);
                    }
                    const std::string hover_lbl = (hovered_mat != air)
                        ? (i18n.block_name(hovered_mat) + "  (#" + std::to_string(unsigned(hovered_mat)) + ")")
                        : i18n.block_name(hotbar_slots[static_cast<std::size_t>(hotbar_slot)]);
                    text_centered(renderer, 240, 480, 398, hover_lbl, 2, {182, 244, 208, 255});
                    text_centered(renderer, 232, 496, 434, i18n.str("catalog.hint"), 1, {172, 208, 192, 240});
                }
            }
        }

        if(!loading && !paused) {
            const std::string cur_last_msg = social_messages.empty()
                ? std::string{}
                : (social_messages.back().nickname + "\n" + social_messages.back().text);
            if(chat_active ||
               social_messages.size() != prev_social_msg_count ||
               cur_last_msg != prev_last_social_msg ||
               (!chat_notice.empty() && chat_notice != prev_chat_notice)) {
                if (!cur_last_msg.empty() && cur_last_msg != prev_last_social_msg && prev_social_msg_count > 0) {
                    audio_engine.play_ui(WorldSoundEffect::ui_chat_message, 0.55f);
                }
                chat_last_activity = now;
                chat_ever_active = true;
            }
            prev_social_msg_count = social_messages.size();
            prev_last_social_msg = cur_last_msg;
            prev_chat_notice = chat_notice;

            double chat_alpha = 0.0;
            if(chat_active) {
                chat_alpha = 1.0;
            } else if(chat_ever_active) {
                const double idle_s = std::chrono::duration<double>(now - chat_last_activity).count();
                if(idle_s <= 6.0) chat_alpha = 1.0;
                else if(idle_s < 7.5) chat_alpha = (7.5 - idle_s) / 1.5;
                else { chat_alpha = 0.0; chat_notice.clear(); prev_chat_notice.clear(); }
            }
            auto scale_chat_a = [&](Uint8 a) noexcept -> Uint8 {
                return static_cast<Uint8>(std::clamp(std::lround(double(a) * chat_alpha), 0L, 255L));
            };

            if(chat_alpha > 0.01 && !social_messages.empty()) {
                auto start=social_messages.size()>6?social_messages.size()-6:0;
                const int msg_rows = static_cast<int>(social_messages.size() - start);
                const int box_h = 14 + msg_rows * 14;
                ui_panel(renderer, 10, 424 - box_h, 430, box_h,
                         {10, 22, 28, scale_chat_a(198)},
                         {7, 15, 20, scale_chat_a(212)},
                         {78, 152, 128, scale_chat_a(105)});
                for(std::size_t i=start;i<social_messages.size();++i) {
                    text_fit(renderer, 20, 424 - box_h + 7 + int(i-start)*14, 410,
                             social_messages[i].nickname + ": " + social_messages[i].text, 1,
                             {232, 246, 236, scale_chat_a(255)});
                }
            }
            if(chat_alpha > 0.01 && !chat_notice.empty()) {
                text_shadowed(renderer, 18, 446, chat_notice, 1, {255, 192, 168, scale_chat_a(255)});
            }
            if(chat_active) {
                ui_button(renderer, 10, 430, 440, 28, "> " + chat_input + "_", 1, UiBtnStyle::input, false, true);
            }
            if(show_players) {
                ui_panel(renderer, 180, 56, 600, 382, {14, 30, 38, 238}, {9, 19, 26, 246}, {108, 204, 166, 155});
                text_fit(renderer, 202, 70, 556, i18n.str("hud.players_header") + " (" + std::to_string(social_players.size()) + ")", 2, {168, 242, 202, 255});
                hgrad_rect(renderer, 200, 94, 560, 1, {118, 216, 174, 155}, {118, 216, 174, 20});
                if(social_status!=1) text_fit(renderer, 202, 106, 556, social_status==0?i18n.str("hud.no_player_list"):i18n.str("hud.connecting"), 1, {255, 194, 172, 255});
                if(!social_notice.empty()) text_fit(renderer, 202, 418, 556, translate_status_label(i18n,social_notice), 1, {255, 194, 172, 255});
                for(std::size_t i=0;i<social_players.size() && i<32;++i) {
                    const auto& p=social_players[i];
                    const int px=200+int(i/16)*284, py=104+int(i%16)*19;
                    rect(renderer, px, py - 2, 274, 16, (p.id == self_id) ? SDL_Color{34, 72, 60, 185} : SDL_Color{18, 36, 42, 145});
                    text_fit(renderer, px + 6, py + 2, 262,
                             p.nickname + (p.id==self_id?(" "+i18n.str("hud.you")):"") + "   " + (p.ping<0?"--":std::to_string(p.ping)+" MS"),
                             1, {232, 248, 236, 255});
                }
            }
        }
        if(debug) {
            // Minecraft-style two-column F3 diagnostic overlay with crisp per-line dark strips!
            auto fmt1=[](double d) { char b[48]; std::snprintf(b,sizeof(b),"%.1f",d); return std::string(b); };
            auto fmt2=[](double d) { char b[48]; std::snprintf(b,sizeof(b),"%.2f",d); return std::string(b); };
            auto draw_dbg_left=[&](int row, const std::string& line, SDL_Color col={232,240,236,255}) {
                if(line.empty()) return;
                const int ly = 6 + row * 12;
                const int lw = std::min(466, measure_ui_text_width(line, 1) + 6);
                rect(renderer, 4, ly - 2, lw, 11, {12, 16, 20, 148});
                text_fit(renderer, 7, ly, 460, line, 1, col);
            };
            auto draw_dbg_right=[&](int row, const std::string& line, SDL_Color col={232,240,236,255}) {
                if(line.empty()) return;
                const int ly = 6 + row * 12;
                const int tw = std::min(460, measure_ui_text_width(line, 1));
                rect(renderer, 956 - tw - 6, ly - 2, tw + 6, 11, {12, 16, 20, 148});
                text_fit(renderer, 953 - tw, ly, tw + 2, line, 1, col);
            };

            const auto addr = address_of(pos);
            const auto cp = addr.chunk;
            const int lx = int(pos.x - cp.x * 16), ly_c = int(pos.y - cp.y * 16), lz = int(pos.z - cp.z * 16);
            int sky_lv = 15;
            const Vec3 head_pos{pos.x, static_cast<std::int64_t>(std::floor(eye.y)), pos.z};
            const Vec3 head_c{
                static_cast<std::int64_t>(std::floor(double(head_pos.x)/16.0)),
                static_cast<std::int64_t>(std::floor(double(head_pos.y)/16.0)),
                static_cast<std::int64_t>(std::floor(double(head_pos.z)/16.0))
            };
            if(auto sk = cache.sky_chunk(head_c)) sky_lv = int(sk->at(head_pos));
            int blk_lv = 0;
            if(auto lt = cache.light_chunk(head_c)) {
                auto lit = lt->find(head_pos);
                if(lit != lt->end()) blk_lv = std::max({int(lit->second.r), int(lit->second.g), int(lit->second.b)});
            }
            const int tot_lv = std::max(sky_lv, blk_lv);

            constexpr double kRad2Deg = 180.0 / 3.14159265358979323846;
            const double yaw_deg = std::fmod(std::fmod(yaw * kRad2Deg, 360.0) + 540.0, 360.0) - 180.0;
            const double pitch_deg = -pitch * kRad2Deg;
            const Vector f_vec = look(yaw, 0.0);
            const char* facing_str = (std::abs(f_vec.z) >= std::abs(f_vec.x))
                ? (f_vec.z >= 0.0 ? "SOUTH (+Z)" : "NORTH (-Z)")
                : (f_vec.x >= 0.0 ? "EAST (+X)"  : "WEST (-X)");

            const char* move_state = player.flying ? "FLY" : (player.swimming ? "SWIM" : (player.sneaking ? "SNEAK" : (player.sprinting ? "SPRINT" : "WALK")));
            const double spd_vox = std::sqrt(local_vx*local_vx + local_vy*local_vy + local_vz*local_vz);
            const std::uint64_t dbg_seed = network.world_seed();

            // Left column
            draw_dbg_left(0, "VOXGIE 0.0.7b (" + std::to_string(int(std::lround(fps))) + " FPS, " + fmt1(frame_ms) + " MS, SCENE " + fmt1(render_ms) + " MS)", {172, 244, 204, 255});
            draw_dbg_left(1, "C: " + std::to_string(gl_scene ? gl_scene->drawable_mesh_count() : cache.size()) + "/" + std::to_string(cache.size()) +
                             "  D: " + std::to_string(native_dist) + " (LOD " + std::to_string(total_dist) + ")  E: " + std::to_string(visual_entities.size()) +
                             "  P: " + std::to_string(others.size() + 1));
            draw_dbg_left(3, "XYZ: " + fmt2(player.feet.x) + " / " + fmt2(player.feet.y) + " / " + fmt2(player.feet.z) +
                             "  (" + fmt1(player.feet.x*voxel_meters) + ", " + fmt1(player.feet.y*voxel_meters) + ", " + fmt1(player.feet.z*voxel_meters) + " M)");
            draw_dbg_left(4, "BLOCK: " + std::to_string(pos.x) + " " + std::to_string(pos.y) + " " + std::to_string(pos.z) +
                             "  [" + std::to_string(lx) + " " + std::to_string(ly_c) + " " + std::to_string(lz) + "]");
            draw_dbg_left(5, "CHUNK: " + std::to_string(cp.x) + " " + std::to_string(cp.y) + " " + std::to_string(cp.z));
            draw_dbg_left(6, std::string("FACING: ") + facing_str + " (" + fmt1(yaw_deg) + " / " + fmt1(pitch_deg) + ")");
            draw_dbg_left(7, "CLIENT LIGHT: " + std::to_string(tot_lv) + " (" + std::to_string(sky_lv) + " SKY, " + std::to_string(blk_lv) + " BLOCK)");
            draw_dbg_left(8, i18n.str("debug.biome") + ": " + i18n.biome_name(network.terrain_version(), pos, dbg_seed));
            draw_dbg_left(9, i18n.str("debug.time") + ": " + time_of_day_label(day_phase) + "  [N]");
            draw_dbg_left(10, std::string("STATE: ") + move_state + "  SPEED: " + fmt1(spd_vox) + " VOX/S (" + fmt1(spd_vox*voxel_meters) + " M/S)  BRUSH: R" + std::to_string(brush_radius));
            draw_dbg_left(11, (external ? ("SERVER: " + host) : i18n.str("debug.server_local")) +
                              (dbg_seed != 0 ? ("  " + i18n.str("debug.seed") + ": " + format_world_seed(dbg_seed)) : ""));

            // Right column
            int out_w = 960, out_h = 540;
            SDL_GetRendererOutputSize(renderer, &out_w, &out_h);
            draw_dbg_right(0, "CPU: " + std::to_string(SDL_GetCPUCount()) + " CORES  RAM: " + std::to_string(SDL_GetSystemRAM()) + " MB");
            if (gl_scene) {
                const std::size_t used_mb = (gl_scene->gpu_bytes() + gl_scene->lod_gpu_bytes()) / (1024u * 1024u);
                const std::size_t lod_mb  = gl_scene->lod_gpu_bytes() / (1024u * 1024u);
                const std::size_t lbud_mb = gl_scene->lod_budget_bytes() / (1024u * 1024u);
                const std::size_t bud_mb  = (gl_scene->budget_bytes() + gl_scene->lod_budget_bytes()) / (1024u * 1024u);
                draw_dbg_right(1, "VRAM MESHES: " + std::to_string(used_mb) + " / " + std::to_string(bud_mb) + " MB  (LOD " +
                                  std::to_string(lod_mb) + "/" + std::to_string(lbud_mb) + " MB)");
                draw_dbg_right(3, "DISPLAY: " + std::to_string(out_w) + "X" + std::to_string(out_h) + (settings.vsync ? " (VSYNC)" : ""));
                if (!gl_scene->gpu_renderer().empty()) {
                    const std::size_t vram_det = gl_scene->detected_vram_mb();
                    draw_dbg_right(4, "GPU: " + gl_scene->gpu_renderer() + (vram_det > 0 ? (" (" + std::to_string(vram_det) + " MB)") : ""));
                }
                if (!gl_scene->gpu_version().empty())  draw_dbg_right(5, "OPENGL: " + gl_scene->gpu_version());
                draw_dbg_right(6, "WORKERS: " + std::to_string(gl_scene->native_worker_threads()) + " NATIVE + " + std::to_string(gl_scene->lod_worker_threads()) + " LOD");
            } else {
                draw_dbg_right(1, "DISPLAY: " + std::to_string(rw) + "X" + std::to_string(rh) + " (SOFTWARE FIXTURE)");
            }
            draw_dbg_right(7, "NET: " + localized_status + "  FULL " + std::to_string(net_stats.full_chunks) + " / SAME " + std::to_string(net_stats.unchanged_chunks));
            if (audio_engine.initialized()) {
                draw_dbg_right(8, "AUDIO: 48 KHZ 3D (" + (sdl_audio.active() ? sdl_audio.driver_name() : std::string("MUTED")) +
                                  ", VOICES " + std::to_string(audio_engine.active_voice_count()) + "/64)");
            }
            if (selected.voxel && selected.voxel != 255) {
                draw_dbg_right(9, std::string(selected.entity ? "TARGETED ENTITY: " : "TARGETED BLOCK: ") +
                                  std::to_string(selected.cell.x) + ", " + std::to_string(selected.cell.y) + ", " + std::to_string(selected.cell.z),
                               {184, 244, 206, 255});
                draw_dbg_right(10, i18n.block_name(selected.voxel) + " (#" + std::to_string(unsigned(selected.voxel)) + ")", {255, 232, 134, 255});
            }
        }
        if(loading) {
            const double load_t = std::chrono::duration<double>(now - started).count();
            draw_menu_backdrop(renderer, load_t);
            ui_panel(renderer, 200, 146, 560, 248);
            text_centered(renderer, 216, 528, 172, i18n.str("loading.title"), 4, {166, 244, 200, 255});
            text_centered(renderer, 216, 528, 234, i18n.str(have_spawn ? "loading.nearby_chunks" : "loading.connecting"), 2, {226, 244, 232, 255});
            text_centered(renderer, 216, 528, 272, i18n.str("loading.chunks") + " " + std::to_string(loading_count) + " / " + std::to_string(loading_total), 2, {194, 232, 210, 255});
            rect(renderer, 263, 308, 434, 20, {10, 20, 25, 245});
            rect_outline(renderer, 263, 308, 434, 20, {68, 118, 108, 215});
            if(loading_total > 0 && loading_count > 0) {
                const int bar_w = std::clamp(430 * loading_count / loading_total, 0, 430);
                hgrad_rect(renderer, 265, 310, bar_w, 16, {64, 158, 116, 255}, {144, 242, 188, 255});
            }
            text_centered(renderer, 216, 528, 352, i18n.str("loading.status") + " " + localized_status + "  /  " + i18n.str("loading.esc_cancel"), 1, {174, 208, 192, 255});
        }
        if(paused && !loading) {
            vgrad_rect(renderer, 0, 0, 960, 540, {4, 10, 15, 178}, {6, 16, 20, 206});
            if(experimental) {
                ui_panel(renderer, 225, 85, 510, 440, {18, 38, 48, 244}, {11, 23, 31, 250}, {112, 202, 248, 150});
                text_fit(renderer, 255, 104, 450, i18n.str("exp.title"), 3, {214, 242, 255, 255});
                text_fit(renderer, 255, 146, 450, i18n.str("exp.warning"), 1, {255, 208, 156, 255});
                text_fit(renderer, 255, 166, 450, i18n.str("exp.toggle_hint"), 1, {182, 212, 198, 255});
                ui_button(renderer, 255, 195, 450, 40, i18n.str(settings.lod_distant_x2 ? "exp.lod_x2_on" : "exp.lod_x2_off"),
                          2, settings.lod_distant_x2 ? UiBtnStyle::primary : UiBtnStyle::secondary,
                          pt_in_rect(ui_mx, ui_my, 255, 195, 450, 40), settings.lod_distant_x2);
                text_fit(renderer, 255, 252, 450, i18n.str("exp.desc1"), 1, {192, 224, 206, 255});
                text_fit(renderer, 255, 270, 450, i18n.str("exp.desc2"), 1, {192, 224, 206, 255});
                text_fit(renderer, 255, 298, 450, i18n.str("exp.effective_view") + " " + std::to_string(total_dist) + " " + i18n.str("settings.chunks") + " (" + std::to_string((total_dist * 16 + 5) / 10) + " M)", 1, {164, 240, 198, 255});
                ui_button(renderer, 255, 455, 450, 40, i18n.str("exp.back_graphics"), 2, UiBtnStyle::primary,
                          pt_in_rect(ui_mx, ui_my, 255, 455, 450, 40));
                if(!graphics_message.empty()) text_fit(renderer, 260, 506, 440, graphics_message, 1, {255, 190, 170, 255});
            } else if(graphics) {
                ui_panel(renderer, 225, 85, 510, 440);
                text_fit(renderer, 255, 102, 220, i18n.str("settings.title"), 3, {236, 248, 240, 255});
                ui_button(renderer, 485, 96, 220, 36, i18n.str("settings.experimental_btn"), 2, UiBtnStyle::accent,
                          pt_in_rect(ui_mx, ui_my, 485, 96, 220, 36));

                text_fit(renderer, 260, 150, 445, i18n.str("settings.native_detail") + " " + std::to_string(native_dist) + " " + i18n.str("settings.chunks") + " (" + std::to_string((native_dist * 16 + 5) / 10) + " M)", 1, {192, 226, 206, 255});
                auto slider_it=std::find(distance_steps.begin(),distance_steps.end(),settings.distance);
                const std::size_t slider_index = slider_it==distance_steps.end() ? 0u : std::size_t(std::distance(distance_steps.begin(),slider_it));
                ui_slider(renderer, 255, 170, 450, 40, 300, 380, slider_index, distance_steps.size(),
                          pt_in_rect(ui_mx, ui_my, 255, 170, 450, 40), dragging_slider == 1);
#ifdef VOXGIE_HEADLESS_TEST
                ui_button(renderer, 255, 215, 450, 40, i18n.str("settings.cpu_res") + " " + std::to_string(rw) + " X " + std::to_string(rh),
                          2, UiBtnStyle::secondary, pt_in_rect(ui_mx, ui_my, 255, 215, 450, 40));
#endif
                ui_button(renderer, 255, 260, 450, 40, i18n.str(settings.fullscreen ? "settings.fullscreen_on" : "settings.fullscreen_off"),
                          2, UiBtnStyle::secondary, pt_in_rect(ui_mx, ui_my, 255, 260, 450, 40), settings.fullscreen);

                text_fit(renderer, 260, 316, 445, i18n.str("settings.total_view") + " " + std::to_string(total_dist) + " " + i18n.str("settings.chunks") + " (" + std::to_string((total_dist * 16 + 5) / 10) + " M / " + i18n.str(total_dist > native_dist ? (settings.lod_distant_x2 ? "settings.smooth_lod_x2" : "settings.smooth_lod") : "settings.lod_off") + ")", 1, {192, 226, 206, 255});
                const int base_tot_dist=effective_total_distance(settings.distance,settings.total_distance,false);
                auto tot_it=std::lower_bound(total_distance_steps.begin(),total_distance_steps.end(),base_tot_dist);
                const std::size_t tot_index = tot_it==total_distance_steps.end() ? (total_distance_steps.size()-1) : std::size_t(std::distance(total_distance_steps.begin(),tot_it));
                ui_slider(renderer, 255, 336, 450, 40, 300, 380, tot_index, total_distance_steps.size(),
                          pt_in_rect(ui_mx, ui_my, 255, 336, 450, 40), dragging_slider == 2);

                text_fit(renderer, 260, 384, 445, i18n.str("settings.sliders_hint"), 1, {172, 202, 188, 255});
                ui_button(renderer, 255, 405, 450, 40, i18n.str(settings.vsync ? "settings.vsync_on" : "settings.vsync_off"),
                          2, UiBtnStyle::secondary, pt_in_rect(ui_mx, ui_my, 255, 405, 450, 40), settings.vsync);
                ui_button(renderer, 255, 455, 450, 40, i18n.str("menu.back"), 2, UiBtnStyle::primary,
                          pt_in_rect(ui_mx, ui_my, 255, 455, 450, 40));
                if(!graphics_message.empty()) text_fit(renderer, 260, 506, 440, graphics_message, 1, {255, 190, 170, 255});
            } else if(audio_open) {
                draw_audio_panel(ui_mx, ui_my);
            } else if(controls_open) {
                draw_controls_panel(ui_mx, ui_my);
            } else if(lang_in_pause) {
                ui_panel(renderer, 170, 86, 620, 402);
                text_centered(renderer, 190, 580, 102, i18n.str("menu.select_language"), 2, {226, 246, 232, 255});
                const auto langs = i18n.available_languages(asset_paths.assets_dir, asset_paths.resolve_pack_dir(settings.resource_pack));
                for(std::size_t i=0; i<langs.size() && i<6; ++i) {
                    const int bx = (i % 2 == 0) ? 190 : 490;
                    const int by = 136 + int(i / 2) * 58;
                    const bool active = (langs[i].code == settings.language);
                    ui_button(renderer, bx, by, 280, 46, langs[i].display_name, 2,
                              active ? UiBtnStyle::primary : UiBtnStyle::secondary,
                              pt_in_rect(ui_mx, ui_my, bx, by, 280, 46), active);
                }
                const std::string pack_disp = settings.resource_pack.empty() ? i18n.str("menu.pack_default") : settings.resource_pack;
                ui_button(renderer, 190, 326, 580, 42, i18n.str("menu.resource_pack") + " " + pack_disp, 2, UiBtnStyle::accent,
                          pt_in_rect(ui_mx, ui_my, 190, 326, 580, 42));
                ui_button(renderer, 300, 430, 360, 40, i18n.str("options.done"), 2, UiBtnStyle::primary,
                          pt_in_rect(ui_mx, ui_my, 300, 430, 360, 40));
            } else if(options_hub) {
                draw_options_hub_panel(ui_mx, ui_my, 102);
            } else {
                // Quick language cycle pill in top-right corner of Pause screen
                ui_button(renderer, 700, 48, 244, 36, i18n.str("menu.language") + ": " + i18n.language_name(), 1,
                          UiBtnStyle::accent, pt_in_rect(ui_mx, ui_my, 700, 48, 244, 36));

                ui_panel(renderer, 300, 120, 360, 396);
                text_centered(renderer, 310, 340, 144, "VOXGIE", 2, {126, 214, 172, 225});
                text_centered(renderer, 310, 340, 172, i18n.str("pause.title"), 3, {238, 250, 242, 255});
                hgrad_rect(renderer, 330, 208, 150, 1, {96, 188, 148, 0}, {132, 228, 182, 145});
                hgrad_rect(renderer, 480, 208, 150, 1, {132, 228, 182, 145}, {96, 188, 148, 0});
                text_centered(renderer, 310, 340, 222, i18n.str("pause.server_running"), 1, {168, 208, 188, 255});

                ui_button(renderer, 350, 260, 260, 40, i18n.str("pause.resume"), 2, UiBtnStyle::primary,
                          pt_in_rect(ui_mx, ui_my, 350, 260, 260, 40));
                ui_button(renderer, 350, 316, 260, 40, i18n.str("pause.options"), 2, UiBtnStyle::secondary,
                          pt_in_rect(ui_mx, ui_my, 350, 316, 260, 40));
                ui_button(renderer, 350, 372, 260, 40, i18n.str("pause.quit"), 2, UiBtnStyle::danger,
                          pt_in_rect(ui_mx, ui_my, 350, 372, 260, 40));
                if(!external) {
                    const UiBtnStyle lan_style = (lan.status == 1) ? UiBtnStyle::accent
                                               : lan_confirm       ? UiBtnStyle::danger
                                                                   : UiBtnStyle::secondary;
                    ui_button(renderer, 350, 422, 260, 40,
                              i18n.str(lan.status == 1 ? "pause.close_lan" : lan_confirm ? "pause.confirm_lan" : "pause.open_lan"),
                              2, lan_style, pt_in_rect(ui_mx, ui_my, 350, 422, 260, 40), lan.status == 1);
                    text_centered(renderer, 312, 336, 478,
                                  i18n.str(lan.status == -1 ? "pause.lan_busy" : lan.status == 1 ? "pause.lan_open_info" : "pause.lan_warn"),
                                  1, (lan.status == 1) ? SDL_Color{164, 232, 255, 255} : SDL_Color{255, 194, 170, 255});
                } else {
                    text_centered(renderer, 312, 336, 478, i18n.str("pause.esc_hint"), 1, {180, 212, 196, 255});
                }
            }
        }
        ++frames;
        if(!early_screenshot.empty() && !early_saved && Clock::now()-started>std::chrono::seconds(3)) {
            if(!save_screenshot(renderer,early_screenshot.c_str())) { std::cerr<<"Early screenshot failed\n"; result=1; running=false; }
            early_saved=true;
        }
        if(!screenshot.empty() && Clock::now()-started>std::chrono::seconds(smoke_seconds)) {
            if(!network.connected() || cache.empty() || fog_regressed ||
               (exercise && (!player.flying || !paused || !sent_resume || !sent_second_pause)) ||
               (graphics_smoke && (!debug || !graphics || settings.distance!=1024 || graphics_stage!=10 || !graphics_message.empty() || settings.resolution!=400 || !settings.fullscreen || settings.opengl_present)) ||
               (experimental_smoke && (!paused || !graphics || !experimental || exp_stage!=4 || !settings.lod_distant_x2)) ||
               (debug_smoke && !debug) ||
               (brush_smoke && (!player.flying || brush_radius!=2 || brush_stage!=3)) ||
               (loading_smoke && loading) ||
               (lan_smoke && (lan_stage!=4 || lan.status!=0)) ||
               (discover_smoke && !external) ||
               (social_smoke && (social_stage!=2 || !show_players || social_status!=1 || social_players.empty() || social_messages.empty() || social_messages.back().text!="\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82")) ||
               (jump_smoke && (jump_stage!=1 || jump_peak<jump_start+5 || std::abs(player.feet.y-jump_start)>0.1)) ||
               (gl_smoke && (!gl_scene || gl_stage!=8 || !settings.fullscreen || paused || gl_scene->mesh_count()==0)) ||
               (worlds_smoke && (network.terrain_version()!=static_cast<int>(TerrainVersion::islands) || network.world_seed()==0 || active_world_title.empty())) ||
               !save_screenshot(renderer,screenshot.c_str())) {
                std::cerr<<"Smoke test failed: "<<status<<" stage="<<graphics_stage<<" debug="<<debug<<" graphics="<<graphics<<" experimental="<<experimental<<" distance="<<settings.distance<<" resolution="<<settings.resolution<<" fullscreen="<<settings.fullscreen<<" lod_x2="<<settings.lod_distant_x2<<" fog_regressed="<<fog_regressed<<" tv="<<network.terrain_version()<<" message="<<graphics_message<<'\n';
                result=1;
            }
            if(social_smoke && result==0)std::cout<<"SOCIAL SMOKE OK "<<social_players.size()<<" "<<social_messages.size()<<std::endl;
            if(worlds_smoke && result==0)std::cout<<"WORLDS SMOKE OK tv="<<network.terrain_version()<<" seed="<<network.world_seed()<<" title="<<active_world_title<<std::endl;
            std::cout << "Frames: " << frames << " in " << std::chrono::duration<double>(Clock::now()-started).count() << " seconds; loaded chunks: " << cache.size() << "; full chunks: " << net_stats.full_chunks << "; same chunks: " << net_stats.unchanged_chunks << "; backend: " << (gl_scene?"OPENGL":"TEST") << "; max frame ms: " << max_frame_ms << "; frames over 100ms: " << slow_frames << "\n";
            running=false;
        }
        const auto present_start=session_log.active()?Clock::now():Clock::time_point{};SDL_RenderPresent(renderer);
        if(session_log.active() && frames>1 && dt>0) {
            const auto present_end=Clock::now();
            const double elapsed=dt*1000, present=std::chrono::duration<double,std::milli>(present_end-present_start).count();
            ++frame_stats.count;frame_stats.frame_sum+=elapsed;frame_stats.frame_max=std::max(frame_stats.frame_max,elapsed);
            frame_stats.over_16+=elapsed>16.667;frame_stats.over_33+=elapsed>33.333;frame_stats.over_100+=elapsed>100.;
            frame_stats.scene_sum+=render_ms;frame_stats.scene_max=std::max(frame_stats.scene_max,render_ms);
            frame_stats.present_sum+=present;frame_stats.present_max=std::max(frame_stats.present_max,present);
            if(gl_scene && gl_timing_enabled) {
                ++frame_stats.gl_frames;
                frame_stats.gl_prepare_sum+=gl_timing.prepare_ms;frame_stats.gl_prepare_max=std::max(frame_stats.gl_prepare_max,gl_timing.prepare_ms);
                frame_stats.gl_prune_sum+=gl_timing.prune_ms;frame_stats.gl_prune_max=std::max(frame_stats.gl_prune_max,gl_timing.prune_ms);
                frame_stats.gl_draw_sum+=gl_timing.terrain_draw_ms;frame_stats.gl_draw_max=std::max(frame_stats.gl_draw_max,gl_timing.terrain_draw_ms);
                frame_stats.gl_lod_prepare_sum+=gl_timing.lod_prepare_ms;frame_stats.gl_lod_prepare_max=std::max(frame_stats.gl_lod_prepare_max,gl_timing.lod_prepare_ms);
                frame_stats.gl_lod_draw_sum+=gl_timing.lod_draw_ms;frame_stats.gl_lod_draw_max=std::max(frame_stats.gl_lod_draw_max,gl_timing.lod_draw_ms);
                frame_stats.gl_mesh_entries_max=std::max(frame_stats.gl_mesh_entries_max,gl_timing.mesh_entries);
                frame_stats.gl_terrain_draws_max=std::max(frame_stats.gl_terrain_draws_max,gl_timing.terrain_draws);
                frame_stats.gl_lod_mesh_entries_max=std::max(frame_stats.gl_lod_mesh_entries_max,gl_timing.lod_mesh_entries);
                frame_stats.gl_lod_draws_max=std::max(frame_stats.gl_lod_draws_max,gl_timing.lod_draws);
                frame_stats.gl_lod_gpu_bytes_max=std::max(frame_stats.gl_lod_gpu_bytes_max,gl_timing.lod_gpu_bytes);
            }
            frame_stats.paused+=paused;frame_stats.loading+=loading;frame_stats.backends|=gl_scene?1u:4u;
            if(present_end-last_frame_log>=std::chrono::seconds(2)) {
                const double n=frame_stats.count;
                session_log.write("frame_timing",{{"frames",std::to_string(frame_stats.count)},
                    {"frame_ms_mean",std::to_string(frame_stats.frame_sum/n)},{"frame_ms_max",std::to_string(frame_stats.frame_max)},
                    {"over_16_7ms",std::to_string(frame_stats.over_16)},{"over_33_3ms",std::to_string(frame_stats.over_33)},
                    {"over_100ms",std::to_string(frame_stats.over_100)},{"scene_cpu_ms_mean",std::to_string(frame_stats.scene_sum/n)},
                    {"scene_cpu_ms_max",std::to_string(frame_stats.scene_max)},{"present_cpu_ms_mean",std::to_string(frame_stats.present_sum/n)},
                    {"present_cpu_ms_max",std::to_string(frame_stats.present_max)},{"paused_frames",std::to_string(frame_stats.paused)},
                    {"loading_frames",std::to_string(frame_stats.loading)},{"backend",frame_stats.backends==1?"OPENGL":frame_stats.backends==4?"TEST":"MIXED"},
                    {"gl_timing_enabled",gl_timing_enabled?"yes":"no"},{"gl_frames",std::to_string(frame_stats.gl_frames)},
                    {"gl_prepare_cpu_ms_mean",std::to_string(frame_stats.gl_frames?frame_stats.gl_prepare_sum/frame_stats.gl_frames:0)},
                    {"gl_prepare_cpu_ms_max",std::to_string(frame_stats.gl_prepare_max)},
                    {"gl_prune_cpu_ms_mean",std::to_string(frame_stats.gl_frames?frame_stats.gl_prune_sum/frame_stats.gl_frames:0)},
                    {"gl_prune_cpu_ms_max",std::to_string(frame_stats.gl_prune_max)},
                    {"gl_terrain_draw_cpu_ms_mean",std::to_string(frame_stats.gl_frames?frame_stats.gl_draw_sum/frame_stats.gl_frames:0)},
                    {"gl_terrain_draw_cpu_ms_max",std::to_string(frame_stats.gl_draw_max)},
                    {"gl_lod_prepare_cpu_ms_mean",std::to_string(frame_stats.gl_frames?frame_stats.gl_lod_prepare_sum/frame_stats.gl_frames:0)},
                    {"gl_lod_prepare_cpu_ms_max",std::to_string(frame_stats.gl_lod_prepare_max)},
                    {"gl_lod_draw_cpu_ms_mean",std::to_string(frame_stats.gl_frames?frame_stats.gl_lod_draw_sum/frame_stats.gl_frames:0)},
                    {"gl_lod_draw_cpu_ms_max",std::to_string(frame_stats.gl_lod_draw_max)},
                    {"gl_mesh_entries_max",std::to_string(frame_stats.gl_mesh_entries_max)},
                    {"gl_terrain_draws_max",std::to_string(frame_stats.gl_terrain_draws_max)},
                    {"gl_lod_mesh_entries_max",std::to_string(frame_stats.gl_lod_mesh_entries_max)},
                    {"gl_lod_draws_max",std::to_string(frame_stats.gl_lod_draws_max)},
                    {"gl_lod_gpu_bytes_max",std::to_string(frame_stats.gl_lod_gpu_bytes_max)}});
                frame_stats={};last_frame_log=present_end;
            }
        }
        SDL_Delay(paused || loading ? 1 : 0);
    }
    }
    server_running=false;
    if (local_server.joinable()) local_server.join();
    if (return_to_menu && running) {
        SDL_SetRelativeMouseMode(SDL_FALSE);
        SDL_StopTextInput();
        if (gl_scene) {
            gl_scene.reset();
            auto candidate=std::make_unique<GLScene>(win,512u*1024u*1024u,true);
            if(candidate->init()) {
                candidate->configure_auto_vram_budgets(SDL_GetSystemRAM());
                candidate->reload_material_pixels(material_atlas.packed_pixels().data());
                gl_scene=std::move(candidate);
            }
        }
        continue;
    }
    break;
    }
    sdl_audio.shutdown();
    gl_scene.reset(); SDL_DestroyTexture(tex);SDL_DestroyRenderer(renderer);SDL_DestroyWindow(win);SDL_Quit();
    session_log.write("client_stop",{{"result",std::to_string(result)}});
    return result;
    } catch(const std::exception& e) {
        session_log.write("fatal_exception",{{"detail",e.what()}});
        std::cerr<<"Fatal exception: "<<e.what()<<'\n';
        return 1;
    } catch(...) {
        session_log.write("fatal_exception",{{"detail","unknown exception"}});
        std::cerr<<"Fatal exception: unknown\n";
        return 1;
    }
}
