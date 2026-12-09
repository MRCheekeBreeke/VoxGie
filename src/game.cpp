#include "voxgie/world.hpp"
#include "voxgie/generators.hpp"
#include "voxgie/world_catalog.hpp"
#include "voxgie/survival.hpp"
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
#include "survival_ui.hpp"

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

    SessionLog session_log("client", session_logging && settings.log_enabled);
    session_log.set_category_mask(settings.log_categories);
    if(session_logging && settings.log_enabled && !session_log.active()) std::cerr<<"Warning: cannot open client session log\n";
    if(session_log.active()) std::cerr<<"SESSION LOG "<<session_log.path()<<std::endl;
    session_log.write("session_start",{{"role","client"},{"privacy","contains IPs and player activity"}});

    try {
    auto sync_logging_settings = [&]() noexcept {
        session_log.set_category_mask(settings.log_categories);
        session_log.set_runtime_enabled(session_logging && settings.log_enabled);
    };
    sync_logging_settings();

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
        vols.players  = static_cast<float>(std::clamp(settings.audio_players_pct,  0, 125)) * 0.01f;
        audio_engine.set_volumes(vols);
    };
    const bool has_cli_skin = [&]() {
        for(int i=1;i<argc;++i) if(std::string_view(argv[i])=="--skin") return true;
        return false;
    }();
    auto reload_language_only = [&]() {
        const auto pack_dir = asset_paths.resolve_pack_dir(settings.resource_pack);
        i18n.load(settings.language, asset_paths.assets_dir, pack_dir);
    };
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
        if (active_gl) active_gl->reload_material_atlas(material_atlas);
    };
    reload_assets_and_lang(nullptr);

    NetRuntime net; if (!net.ok) { std::cerr << "Socket initialization failed\n"; return 1; }
    session_log.write("hardware",{{"platform",SDL_GetPlatform()},{"cpu_cores",std::to_string(SDL_GetCPUCount())},{"system_ram_mb",std::to_string(SDL_GetSystemRAM())},{"cpu_cache_line",std::to_string(SDL_GetCPUCacheLineSize())}});
    if(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_TIMER)!=0) { session_log.write("error",{{"message","SDL init failed"},{"detail",SDL_GetError()}}); std::cerr<<"SDL: "<<SDL_GetError()<<'\n';return 1; }
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE,24);
    const int init_win_w = screenshot.empty() ? std::clamp(settings.window_width, 640, 7680) : 960;
    const int init_win_h = screenshot.empty() ? std::clamp(settings.window_height, 360, 4320) : 540;
    Uint32 init_win_flags = SDL_WINDOW_RESIZABLE | (settings.borderless ? SDL_WINDOW_BORDERLESS : 0u);
    SDL_Window* win=SDL_CreateWindow("VoxGie 0.0.8 - prototype",SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,init_win_w,init_win_h,init_win_flags);
    if(!win) { session_log.write("error",{{"message","window creation failed"},{"detail",SDL_GetError()}}); std::cerr<<"Window: "<<SDL_GetError()<<'\n';SDL_Quit();return 1; }

    int ui_w = 960, ui_h = 540, ui_ox = 0, ui_oy = 0;
    int rw=settings.resolution, rh=rw*9/16;
    SDL_Renderer* renderer=nullptr; SDL_Texture* tex=nullptr;
    auto apply_ui_scale = [&]() noexcept {
        int cur_w = 960, cur_h = 540;
        if (win) SDL_GetWindowSize(win, &cur_w, &cur_h);
        switch (std::clamp(settings.ui_scale, 0, 3)) {
            case 1: ui_w = 1200; ui_h = 675; break; // Small
            case 2: ui_w = 960;  ui_h = 540; break; // Normal
            case 3: ui_w = 800;  ui_h = 450; break; // Large
            case 0:
            default:
                if (cur_w >= 2400) { ui_w = 800; ui_h = 450; }
                else               { ui_w = 960; ui_h = 540; }
                break;
        }
        ui_ox = (ui_w - 960) / 2;
        ui_oy = (ui_h - 540) / 2;
        if (renderer) SDL_RenderSetLogicalSize(renderer, ui_w, ui_h);
    };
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
        apply_ui_scale();
        tex=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STREAMING,rw,rh);
        if(!tex) return false;
        if(settings.renderer==1) {
            auto candidate=std::make_unique<GLScene>(win,512u*1024u*1024u,true,1024);
            if(candidate->init()) {
                candidate->configure_auto_vram_budgets(SDL_GetSystemRAM());
                candidate->reload_material_atlas(material_atlas);
                candidate->set_no_sharp_cubes(settings.no_sharp_cubes);
                candidate->set_dynamic_leaves(settings.dynamic_leaves);
                candidate->set_fog_enabled(settings.fog_enabled);
                candidate->set_fancy_sky(settings.fancy_sky);
                candidate->set_star_density(settings.star_density);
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

    bool running=true, paused=false, options_hub=false, graphics=false, game_elements_open=false, audio_open=false, controls_open=false, lang_in_pause=false, logging_open=false, experimental=false, debug=false, jump_requested=false, catalog_open=false;
    int catalog_scroll_row=0;
    int dragging_slider=0;
    bool vsync_before_drag = settings.vsync;
    int rebinding_action=-1;
    int rebinding_slot=0;
    SDL_Keycode rebinding_solo_mod = SDLK_UNKNOWN;
    std::size_t controls_scroll=0;
    std::size_t lang_scroll=0;
    static constexpr std::size_t controls_visible_rows=6;
    static constexpr std::size_t lang_visible_rows=6;
    double yaw=0, pitch=-0.12; int brush_radius=0;
    std::array<Voxel, 9> hotbar_slots{};
    for(std::size_t si=0; si<9; ++si) {
        const Voxel sv = settings.hotbar[si];
        hotbar_slots[si] = (sv >= 1 && sv <= runtime_max_material()) ? sv : static_cast<Voxel>(grass);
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
    auto is_modifier_sym = [](SDL_Keycode sym) noexcept -> bool {
        return sym == SDLK_LCTRL || sym == SDLK_RCTRL ||
               sym == SDLK_LSHIFT || sym == SDLK_RSHIFT ||
               sym == SDLK_LALT || sym == SDLK_RALT;
    };
    auto current_kb_mod_bits = [](const Uint8* keys) noexcept -> std::int32_t {
        if (!keys) return 0;
        std::int32_t m = 0;
        if (keys[SDL_SCANCODE_LCTRL]  || keys[SDL_SCANCODE_RCTRL])  m |= bind_mod_ctrl;
        if (keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT]) m |= bind_mod_shift;
        if (keys[SDL_SCANCODE_LALT]   || keys[SDL_SCANCODE_RALT])   m |= bind_mod_alt;
        return m;
    };
    auto format_mod_prefix = [](std::int32_t mods) -> std::string {
        std::string p;
        if (mods & bind_mod_ctrl)  p += "CTRL+";
        if (mods & bind_mod_shift) p += "SHIFT+";
        if (mods & bind_mod_alt)   p += "ALT+";
        return p;
    };
    auto mouse_btn_name = [&](int btn) -> std::string {
        if (btn == 1) return i18n.str("controls.mouse1");
        if (btn == 2) return i18n.str("controls.mouse2");
        if (btn == 3) return i18n.str("controls.mouse3");
        if (btn == 4) return i18n.str("controls.mouse4");
        return i18n.str("controls.mouse5");
    };
    auto binding_display_name = [&](std::int32_t code) -> std::string {
        if(code == 0) return i18n.str("controls.unbound");
        const std::int32_t mods = bind_extract_mods(code);
        const std::string prefix = format_mod_prefix(mods);
        if(bind_is_mouse(code)) {
            return prefix + mouse_btn_name(bind_mouse_button(code));
        }
        const std::int32_t base = bind_base_key(code);
        if(base == SDLK_LSHIFT) return prefix + "LSHIFT";
        if(base == SDLK_RSHIFT) return prefix + "RSHIFT";
        if(base == SDLK_LCTRL)  return prefix + "LCTRL";
        if(base == SDLK_RCTRL)  return prefix + "RCTRL";
        if(base == SDLK_LALT)   return prefix + "LALT";
        if(base == SDLK_RALT)   return prefix + "RALT";
        if(base == SDLK_SPACE)  return prefix + "SPACE";
        const char* raw = SDL_GetKeyName(static_cast<SDL_Keycode>(base));
        if(!raw || !raw[0]) return prefix + "KEY " + std::to_string(base);
        std::string out(raw);
        for(char& ch : out) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        return prefix + out;
    };
    auto code_is_down = [&](std::int32_t code, const Uint8* keys, Uint32 mouse_mask, std::int32_t active_mods) noexcept -> bool {
        if(code == 0) return false;
        const std::int32_t req_mods = bind_extract_mods(code);
        if((active_mods & req_mods) != req_mods) return false;
        if(bind_is_mouse(code)) {
            const int btn = bind_mouse_button(code);
            return (btn >= 1 && btn <= 8) && ((mouse_mask & SDL_BUTTON(btn)) != 0u);
        }
        const std::int32_t base = bind_base_key(code);
        const SDL_Scancode sc = SDL_GetScancodeFromKey(static_cast<SDL_Keycode>(base));
        if(sc != SDL_SCANCODE_UNKNOWN && keys && keys[sc]) return true;
        if(keys && base == SDLK_LSHIFT && keys[SDL_SCANCODE_RSHIFT]) return true;
        if(keys && base == SDLK_LCTRL  && keys[SDL_SCANCODE_RCTRL])  return true;
        if(keys && base == SDLK_LALT   && keys[SDL_SCANCODE_RALT])   return true;
        return false;
    };
    auto is_binding_down = [&](ControlAction act, const Uint8* keys, Uint32 mouse_mask) noexcept -> bool {
        const std::int32_t active_mods = current_kb_mod_bits(keys);
        return code_is_down(settings.binding(act, 0), keys, mouse_mask, active_mods) ||
               code_is_down(settings.binding(act, 1), keys, mouse_mask, active_mods);
    };
    auto code_matches_event = [&](std::int32_t code, const SDL_Event& ev, std::int32_t active_mods) noexcept -> bool {
        if(code == 0) return false;
        const std::int32_t req_mods = bind_extract_mods(code);
        if(bind_is_mouse(code)) {
            if(ev.type != SDL_MOUSEBUTTONDOWN || static_cast<int>(ev.button.button) != bind_mouse_button(code)) return false;
            return req_mods == 0 ? true : ((active_mods & req_mods) == req_mods);
        }
        if(ev.type != SDL_KEYDOWN || ev.key.repeat) return false;
        const SDL_Keycode sym = ev.key.keysym.sym;
        const std::int32_t base = bind_base_key(code);
        bool key_ok = (sym == static_cast<SDL_Keycode>(base)) ||
                      (base == SDLK_LSHIFT && sym == SDLK_RSHIFT) ||
                      (base == SDLK_LCTRL  && sym == SDLK_RCTRL)  ||
                      (base == SDLK_LALT   && sym == SDLK_RALT);
        if(!key_ok) return false;
        if(req_mods != 0) return (active_mods & req_mods) == req_mods;
        return true;
    };
    auto has_exact_combo_override = [&](const SDL_Event& ev, std::int32_t active_mods, ControlAction self_act) noexcept -> bool {
        if(active_mods == 0) return false;
        for(std::size_t ai = 0; ai < control_action_count; ++ai) {
            if(static_cast<ControlAction>(ai) == self_act) continue;
            for(int sl = 0; sl < 2; ++sl) {
                const std::int32_t c = (sl == 0) ? settings.controls[ai] : settings.controls_alt[ai];
                const std::int32_t cm = bind_extract_mods(c);
                if(cm != 0 && (active_mods & cm) == cm && code_matches_event(c, ev, active_mods)) return true;
            }
        }
        return false;
    };
    auto matches_binding_event = [&](ControlAction act, const SDL_Event& ev) noexcept -> bool {
        const Uint8* keys = SDL_GetKeyboardState(nullptr);
        std::int32_t active_mods = current_kb_mod_bits(keys);
        if (ev.type == SDL_KEYDOWN) {
            if (ev.key.keysym.mod & KMOD_CTRL)  active_mods |= bind_mod_ctrl;
            if (ev.key.keysym.mod & KMOD_SHIFT) active_mods |= bind_mod_shift;
            if (ev.key.keysym.mod & KMOD_ALT)   active_mods |= bind_mod_alt;
        }
        for (int sl = 0; sl < 2; ++sl) {
            const std::int32_t c = settings.binding(act, sl);
            if (!code_matches_event(c, ev, active_mods)) continue;
            if (bind_extract_mods(c) == 0 && has_exact_combo_override(ev, active_mods, act)) continue;
            return true;
        }
        return false;
    };
    auto slider_ratio_in_cell = [](float mx, int cell_x, int cell_w) noexcept -> double {
        int tx = 0, tw = 0;
        ui_slider_cell_track(cell_x, cell_w, tx, tw);
        return std::clamp((double(mx) - double(tx)) / double(std::max(1, tw)), 0.0, 1.0);
    };
    int prev_audio_tick_bucket = -1;
    auto play_slider_tick = [&](int bucket_val, float pitch_t) {
        if (bucket_val != prev_audio_tick_bucket) {
            prev_audio_tick_bucket = bucket_val;
            audio_engine.play_ui(WorldSoundEffect::ui_slider_tick, 0.50f, 0.85f + 0.35f * std::clamp(pitch_t, 0.0f, 1.0f));
        }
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
    auto apply_window_mode_and_size = [&]() {
        if (!settings.fullscreen) {
            SDL_SetWindowBordered(win, settings.borderless ? SDL_FALSE : SDL_TRUE);
            if (screenshot.empty()) {
                SDL_SetWindowSize(win, settings.window_width, settings.window_height);
            }
        }
        apply_ui_scale();
    };
    auto set_fullscreen = [&] {
        bool target=!settings.fullscreen;
        if(SDL_SetWindowFullscreen(win,target?SDL_WINDOW_FULLSCREEN_DESKTOP:0)!=0) { graphics_message=i18n.str("settings.fullscreen_failed"); return; }
        settings.fullscreen=target;
        if(!settings.fullscreen) SDL_SetWindowBordered(win, settings.borderless ? SDL_FALSE : SDL_TRUE);
        apply_ui_scale();
        graphics_message.clear(); save_config();
    };
    auto toggle_borderless = [&] {
        settings.borderless = !settings.borderless;
        if (settings.fullscreen && settings.borderless) {
            (void)SDL_SetWindowFullscreen(win, 0);
            settings.fullscreen = false;
        }
        SDL_SetWindowBordered(win, settings.borderless ? SDL_FALSE : SDL_TRUE);
        apply_ui_scale();
        graphics_message.clear();
        save_config();
    };
    auto set_vsync = [&] {
        auto old=settings.vsync; settings.vsync=!settings.vsync;
        if(!settings.vsync && settings.fps_cap == 0) settings.fps_cap = 0;
        if(!rebuild_renderer()) { settings.vsync=old; rebuild_renderer(); graphics_message=i18n.str("settings.vsync_failed"); return; }
        graphics_message.clear(); save_config();
    };
    auto commit_vsync_change_if_needed = [&](bool prev_vsync) {
        if (settings.vsync == prev_vsync) return;
        const bool wanted = settings.vsync;
        if (!rebuild_renderer()) {
            settings.vsync = prev_vsync;
            rebuild_renderer();
            graphics_message = i18n.str("settings.vsync_failed");
            return;
        }
        settings.vsync = wanted;
        graphics_message.clear();
    };
    auto set_lod_distant_x2 = [&] {
        settings.lod_distant_x2=!settings.lod_distant_x2;
        graphics_message.clear(); save_config();
    };
    auto set_no_sharp_cubes = [&] {
        settings.no_sharp_cubes=!settings.no_sharp_cubes;
        if (gl_scene) gl_scene->set_no_sharp_cubes(settings.no_sharp_cubes);
        graphics_message.clear();
        save_config();
    };
    auto step_cloud_mode = [&] {
        settings.cloud_mode = (std::clamp(settings.cloud_mode, 0, 3) + 1) % 4;
        if (gl_scene) gl_scene->set_cloud_mode(settings.cloud_mode);
        graphics_message.clear();
        save_config();
    };
    auto toggle_dynamic_leaves = [&] {
        settings.dynamic_leaves = !settings.dynamic_leaves;
        if (gl_scene) gl_scene->set_dynamic_leaves(settings.dynamic_leaves);
        graphics_message.clear();
        save_config();
    };
    auto toggle_fog_enabled = [&] {
        settings.fog_enabled = !settings.fog_enabled;
        if (gl_scene) gl_scene->set_fog_enabled(settings.fog_enabled);
        graphics_message.clear();
        save_config();
    };
    auto toggle_vignette = [&] {
        settings.vignette = !settings.vignette;
        graphics_message.clear();
        save_config();
    };
    auto toggle_fancy_sky = [&] {
        settings.fancy_sky = !settings.fancy_sky;
        if (gl_scene) gl_scene->set_fancy_sky(settings.fancy_sky);
        graphics_message.clear();
        save_config();
    };
    auto step_star_density = [&] {
        if (!settings.fancy_sky) return;
        settings.star_density = (std::clamp(settings.star_density, 0, 3) + 1) % 4;
        if (gl_scene) gl_scene->set_star_density(settings.star_density);
        graphics_message.clear();
        save_config();
    };
    auto elements_clouds_value = [&]() -> std::string {
        switch (std::clamp(settings.cloud_mode, 0, 3)) {
            case 0: return i18n.str("elements.clouds_off");
            case 1: return i18n.str("elements.clouds_fast");
            case 2: return i18n.str("elements.clouds_balanced");
            case 3:
            default: return i18n.str("elements.clouds_fancy");
        }
    };
    auto elements_stars_value = [&]() -> std::string {
        switch (std::clamp(settings.star_density, 0, 3)) {
            case 0: return i18n.str("elements.stars_none");
            case 1: return i18n.str("elements.stars_low");
            case 2: return i18n.str("elements.stars_normal");
            case 3:
            default: return i18n.str("elements.stars_high");
        }
    };
#ifdef VOXGIE_HEADLESS_TEST
    auto set_backend = [&](int target) {
        auto old=settings.renderer; settings.renderer=target;
        if(!rebuild_renderer()) { settings.renderer=old; rebuild_renderer(); graphics_message="RENDERER SWITCH FAILED"; return; }
        if(settings.renderer!=target) return;
        graphics_message.clear(); save_config();
    };
#endif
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
    auto window_res_step_index = [&]() noexcept -> std::size_t {
        std::size_t best = 0;
        int best_diff = 100000000;
        for (std::size_t i = 0; i < window_resolution_steps.size(); ++i) {
            const int d = std::abs(window_resolution_steps[i].first - settings.window_width) +
                          std::abs(window_resolution_steps[i].second - settings.window_height);
            if (d < best_diff) { best_diff = d; best = i; }
        }
        return best;
    };
    auto fps_slider_step_index = [&]() noexcept -> std::size_t {
        if (settings.vsync) return fps_slider_steps.size() - 1;
        if (settings.fps_cap <= 0) return 0;
        std::size_t best = 1;
        int best_diff = 1000000;
        for (std::size_t i = 1; i + 1 < fps_slider_steps.size(); ++i) {
            const int d = std::abs(fps_slider_steps[i] - settings.fps_cap);
            if (d < best_diff) { best_diff = d; best = i; }
        }
        return best;
    };
    auto ui_scale_name = [&]() -> std::string {
        switch (std::clamp(settings.ui_scale, 0, 3)) {
            case 1: return i18n.str("video.ui_small");
            case 2: return i18n.str("video.ui_normal");
            case 3: return i18n.str("video.ui_large");
            case 0:
            default: return i18n.str("video.ui_auto");
        }
    };
    auto entity_shadows_name = [&]() -> std::string {
        switch (std::clamp(settings.entity_shadows, 0, 2)) {
            case 0: return i18n.str("video.off");
            case 1: return i18n.str("video.fast");
            case 2:
            default: return i18n.str("video.fancy");
        }
    };
    // Slider IDs:
    //  1 = Chunk Distance [3.1]
    //  2 = LOD Distance [3.2]
    //  3 = Mouse Sensitivity
    //  4 = Sound Master [1.1]
    //  5 = Sound Music [2.1]
    //  6 = Sound Voxels [3.1]
    //  7 = Sound Ambience [3.2]
    //  8 = Sound Players [4.2]
    // 10 = Options FOV [1.1]
    // 11 = Screen Resolution [1.1]
    // 12 = Brightness [6.1]
    // 13 = Contrast [6.2]
    // 14 = Framerate / VSync [7.2]
    auto update_slider_by_id = [&](int id, float mx) {
        const int ox = ui_ox;
        if (id == 10) {
            const double r = slider_ratio_in_cell(mx, ox + 210, 264);
            settings.fov_degrees = std::clamp(static_cast<int>(std::lround(30.0 + r * 80.0)), 30, 110);
            play_slider_tick(settings.fov_degrees / 4, float(r));
        } else if (id == 11) {
            const double r = slider_ratio_in_cell(mx, ox + 184, 592);
            const auto idx = static_cast<std::size_t>(std::llround(r * double(window_resolution_steps.size() - 1)));
            settings.window_width  = window_resolution_steps[idx].first;
            settings.window_height = window_resolution_steps[idx].second;
            play_slider_tick(int(idx), float(r));
        } else if (id == 1) {
            const double r = slider_ratio_in_cell(mx, ox + 184, 290);
            const auto idx = static_cast<std::size_t>(std::llround(r * double(distance_steps.size() - 1)));
            settings.distance = distance_steps[idx];
            play_slider_tick(int(idx), float(r));
        } else if (id == 2) {
            const double r = slider_ratio_in_cell(mx, ox + 486, 290);
            const auto idx = static_cast<std::size_t>(std::llround(r * double(total_distance_steps.size() - 1)));
            settings.total_distance = total_distance_steps[idx];
            play_slider_tick(int(idx), float(r));
        } else if (id == 12) {
            const double r = slider_ratio_in_cell(mx, ox + 184, 290);
            settings.brightness_pct = std::clamp(static_cast<int>(std::lround(50.0 + r * 100.0)), 50, 150);
            play_slider_tick(settings.brightness_pct / 5, float(r));
        } else if (id == 13) {
            const double r = slider_ratio_in_cell(mx, ox + 486, 290);
            settings.contrast_pct = std::clamp(static_cast<int>(std::lround(50.0 + r * 100.0)), 50, 150);
            play_slider_tick(settings.contrast_pct / 5, float(r));
        } else if (id == 14) {
            const double r = slider_ratio_in_cell(mx, ox + 486, 290);
            const auto idx = static_cast<std::size_t>(std::llround(r * double(fps_slider_steps.size() - 1)));
            const int step_v = fps_slider_steps[idx];
            if (step_v < 0) {
                settings.vsync = true;
            } else {
                settings.vsync = false;
                settings.fps_cap = step_v;
            }
            play_slider_tick(int(idx), float(r));
        } else if (id == 3) {
            const double r = slider_ratio_in_cell(mx, ox + 172, 312);
            settings.mouse_sensitivity_pct = std::clamp(static_cast<int>(std::lround(15.0 + r * 285.0)), 15, 300);
            play_slider_tick(settings.mouse_sensitivity_pct / 10, float(r));
        } else if (id >= 4 && id <= 8) {
            int cx = ox + 184, cw = 290;
            if (id == 4) { cx = ox + 184; cw = 592; }
            else if (id == 5 || id == 6) { cx = ox + 184; cw = 290; }
            else { cx = ox + 486; cw = 290; }
            const double r = slider_ratio_in_cell(mx, cx, cw);
            const int pct = std::clamp(static_cast<int>(std::lround(r * 100.0)), 0, 100);
            if (id == 4) settings.audio_master_pct = pct;
            else if (id == 5) settings.audio_music_pct = pct;
            else if (id == 6) settings.audio_world_pct = pct;
            else if (id == 7) settings.audio_ambience_pct = pct;
            else if (id == 8) settings.audio_players_pct = pct;
            sync_audio_volumes();
            play_slider_tick(pct / 5, float(r));
        }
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
    paused = false; options_hub = false; graphics = false; game_elements_open = false; audio_open = false; controls_open = false; lang_in_pause = false; logging_open = false; experimental = false; jump_requested = false; catalog_open = false; catalog_scroll_row = 0;
    dragging_slider = 0; rebinding_action = -1; rebinding_slot = 0; rebinding_solo_mod = SDLK_UNKNOWN; controls_scroll = 0; lang_scroll = 0;
    yaw = 0; pitch = -0.12;
    player = Player{};
    last_jump_tap_sec = -10.0;
    hotbar_label_timer = 2.0;
    audio_director.reset_session();
    audio_engine.set_paused(false);
    bool return_to_menu = false;
    std::string active_world_title;
    WorldGameMode active_world_mode = WorldGameMode::creative;

    auto draw_options_hub_panel = [&](int mx, int my) {
        const int ox = ui_ox, oy = ui_oy;
        ui_panel(renderer, ox + 180, oy + 84, 600, 344);
        text_centered(renderer, ox + 200, 560, oy + 98, i18n.str("options.title"), 2, {236, 248, 240, 255});

        // [1.1] FOV slider | [1.2] Online Settings (LOCKED)
        const std::string fov_lbl = i18n.str("options.fov") + ": " + std::to_string(settings.fov_degrees);
        const double fov_frac = double(std::clamp(settings.fov_degrees, 30, 110) - 30) / 80.0;
        ui_slider_cell_frac(renderer, ox + 210, oy + 134, 264, 38, fov_lbl, 1, fov_frac,
                            pt_in_rect(mx, my, ox + 210, oy + 134, 264, 38), dragging_slider == 10, false);
        ui_button(renderer, ox + 486, oy + 134, 264, 38, i18n.str("options.online"), 1, UiBtnStyle::locked, false, false);

        // [2] EMPTY SEPARATOR ROW
        hgrad_rect(renderer, ox + 230, oy + 188, 250, 1, {96, 188, 148, 0}, {132, 228, 182, 130});
        hgrad_rect(renderer, ox + 480, oy + 188, 250, 1, {132, 228, 182, 130}, {96, 188, 148, 0});

        // [3.1] Graphics Settings | [3.2] Music & Sounds
        ui_button(renderer, ox + 210, oy + 204, 264, 38, i18n.str("options.graphics"), 1, UiBtnStyle::secondary,
                  pt_in_rect(mx, my, ox + 210, oy + 204, 264, 38));
        ui_button(renderer, ox + 486, oy + 204, 264, 38, i18n.str("options.music_sounds"), 1, UiBtnStyle::secondary,
                  pt_in_rect(mx, my, ox + 486, oy + 204, 264, 38));

        // [4.1] Language | [4.2] Controls
        ui_button(renderer, ox + 210, oy + 250, 264, 38, i18n.str("options.lang_btn") + ": " + i18n.language_name(), 1, UiBtnStyle::secondary,
                  pt_in_rect(mx, my, ox + 210, oy + 250, 264, 38));
        ui_button(renderer, ox + 486, oy + 250, 264, 38, i18n.str("options.controls_btn"), 1, UiBtnStyle::secondary,
                  pt_in_rect(mx, my, ox + 486, oy + 250, 264, 38));

        // [5.1] Resource Packs (LOCKED) | [5.2] Logging Settings
        ui_button(renderer, ox + 210, oy + 296, 264, 38, i18n.str("options.resource_packs"), 1, UiBtnStyle::locked, false, false);
        ui_button(renderer, ox + 486, oy + 296, 264, 38, i18n.str("options.logging"), 1, UiBtnStyle::secondary,
                  pt_in_rect(mx, my, ox + 486, oy + 296, 264, 38));

        // [6.1] Apply Settings
        ui_button(renderer, ox + 210, oy + 352, 540, 40, i18n.str("options.apply"), 2, UiBtnStyle::primary,
                  pt_in_rect(mx, my, ox + 210, oy + 352, 540, 40));
    };

    auto draw_logging_panel = [&](int mx, int my) {
        const int ox = ui_ox, oy = ui_oy;
        ui_panel(renderer, ox + 200, oy + 68, 560, 404);
        text_centered(renderer, ox + 220, 520, oy + 82, i18n.str("logging.title"), 2, {234, 248, 238, 255});

        ui_button(renderer, ox + 230, oy + 114, 500, 38,
                  i18n.str(settings.log_enabled ? "logging.enabled_on" : "logging.enabled_off"), 2,
                  settings.log_enabled ? UiBtnStyle::primary : UiBtnStyle::danger,
                  pt_in_rect(mx, my, ox + 230, oy + 114, 500, 38), settings.log_enabled);

        struct LogCatItem { std::uint32_t bit; const char* key; };
        static constexpr std::array<LogCatItem, 5> kCats{{
            {log_cat_system,  "logging.cat_system"},
            {log_cat_perf,    "logging.cat_perf"},
            {log_cat_network, "logging.cat_network"},
            {log_cat_world,   "logging.cat_world"},
            {log_cat_errors,  "logging.cat_errors"},
        }};
        for (std::size_t i = 0; i < kCats.size(); ++i) {
            const int by = oy + 164 + int(i) * 42;
            const bool cat_on = (settings.log_categories & kCats[i].bit) != 0u;
            const std::string lbl = i18n.str(kCats[i].key) + ": " + i18n.str(cat_on ? "video.on" : "video.off");
            if (!settings.log_enabled) {
                ui_button(renderer, ox + 230, by, 500, 36, lbl, 1, UiBtnStyle::locked, false, false);
            } else {
                ui_button(renderer, ox + 230, by, 500, 36, lbl, 1,
                          cat_on ? UiBtnStyle::secondary : UiBtnStyle::danger,
                          pt_in_rect(mx, my, ox + 230, by, 500, 36), cat_on);
            }
        }
        ui_button(renderer, ox + 230, oy + 388, 500, 40, i18n.str("logging.done"), 2, UiBtnStyle::primary,
                  pt_in_rect(mx, my, ox + 230, oy + 388, 500, 40));
    };

    auto draw_audio_panel = [&](int mx, int my) {
        const int ox = ui_ox, oy = ui_oy;
        ui_panel(renderer, ox + 160, oy + 92, 640, 316);
        text_centered(renderer, ox + 180, 600, oy + 106, i18n.str("sound.title"), 2, {234, 248, 238, 255});

        auto pct_lbl = [&](const char* key, int pct) {
            return i18n.str(key) + ": " + std::to_string(std::clamp(pct, 0, 100)) + "%";
        };
        auto pct_frac = [](int pct) noexcept {
            return double(std::clamp(pct, 0, 100)) * 0.01;
        };

        // [1.1] Master Volume
        ui_slider_cell_frac(renderer, ox + 184, oy + 140, 592, 38,
                            pct_lbl("sound.master", settings.audio_master_pct), 1, pct_frac(settings.audio_master_pct),
                            pt_in_rect(mx, my, ox + 184, oy + 140, 592, 38), dragging_slider == 4, false);

        // [2.1] Music Volume | [2.2] Weather Volume (LOCKED SLIDER)
        ui_slider_cell_frac(renderer, ox + 184, oy + 188, 290, 38,
                            pct_lbl("sound.music", settings.audio_music_pct), 1, pct_frac(settings.audio_music_pct),
                            pt_in_rect(mx, my, ox + 184, oy + 188, 290, 38), dragging_slider == 5, false);
        ui_slider_cell_frac(renderer, ox + 486, oy + 188, 290, 38,
                            pct_lbl("sound.weather", 100), 1, 1.0, false, false, true);

        // [3.1] Voxels Volume | [3.2] Ambience Volume
        ui_slider_cell_frac(renderer, ox + 184, oy + 236, 290, 38,
                            pct_lbl("sound.voxels", settings.audio_world_pct), 1, pct_frac(settings.audio_world_pct),
                            pt_in_rect(mx, my, ox + 184, oy + 236, 290, 38), dragging_slider == 6, false);
        ui_slider_cell_frac(renderer, ox + 486, oy + 236, 290, 38,
                            pct_lbl("sound.ambience", settings.audio_ambience_pct), 1, pct_frac(settings.audio_ambience_pct),
                            pt_in_rect(mx, my, ox + 486, oy + 236, 290, 38), dragging_slider == 7, false);

        // [4.1] Entities Volume (LOCKED SLIDER) | [4.2] Players Volume
        ui_slider_cell_frac(renderer, ox + 184, oy + 284, 290, 38,
                            pct_lbl("sound.entities", 100), 1, 1.0, false, false, true);
        ui_slider_cell_frac(renderer, ox + 486, oy + 284, 290, 38,
                            pct_lbl("sound.players", settings.audio_players_pct), 1, pct_frac(settings.audio_players_pct),
                            pt_in_rect(mx, my, ox + 486, oy + 284, 290, 38), dragging_slider == 8, false);

        // [5.1] Done
        ui_button(renderer, ox + 184, oy + 342, 592, 40, i18n.str("options.done"), 2, UiBtnStyle::primary,
                  pt_in_rect(mx, my, ox + 184, oy + 342, 592, 40));
    };

    auto draw_controls_panel = [&](int mx, int my) {
        const int ox = ui_ox, oy = ui_oy;
        ui_panel(renderer, ox + 148, oy + 54, 664, 432);
        text_centered(renderer, ox + 168, 624, oy + 66, i18n.str("controls.title"), 2, {234, 248, 238, 255});

        // Top section: Mouse Settings (Sensitivity slider + Invert Y toggle)
        const std::string sens_lbl = i18n.str("controls.sensitivity") + ": " + std::to_string(settings.mouse_sensitivity_pct) + "%";
        const double sens_frac = double(std::clamp(settings.mouse_sensitivity_pct, 15, 300) - 15) / 285.0;
        ui_slider_cell_frac(renderer, ox + 172, oy + 92, 312, 36, sens_lbl, 1, sens_frac,
                            pt_in_rect(mx, my, ox + 172, oy + 92, 312, 36), dragging_slider == 3, false);
        const std::string inv_lbl = i18n.str("controls.invert_y") + ": " + i18n.str(settings.mouse_invert_y ? "video.on" : "video.off");
        ui_button(renderer, ox + 496, oy + 92, 292, 36, inv_lbl, 1, UiBtnStyle::secondary,
                  pt_in_rect(mx, my, ox + 496, oy + 92, 292, 36), settings.mouse_invert_y);

        // Column headers for dual slots: Primary & Alternative
        text_centered(renderer, ox + 434, 152, oy + 136, i18n.str("controls.primary_hdr"), 1, {178, 224, 200, 245});
        text_centered(renderer, ox + 592, 152, oy + 136, i18n.str("controls.alt_hdr"), 1, {178, 224, 200, 245});

        // Scrollable action list
        rect(renderer, ox + 172, oy + 150, 578, 250, {10, 22, 27, 235});
        rect_outline(renderer, ox + 172, oy + 150, 578, 250, {56, 98, 92, 185});
        const Uint8* kb_now = SDL_GetKeyboardState(nullptr);
        const std::string live_mod_prefix = format_mod_prefix(current_kb_mod_bits(kb_now));

        for(std::size_t r = 0; r < controls_visible_rows && (controls_scroll + r) < control_action_count; ++r) {
            const std::size_t ai = controls_scroll + r;
            const auto act = static_cast<ControlAction>(ai);
            const int ry = oy + 155 + static_cast<int>(r) * 40;
            rect(renderer, ox + 178, ry, 566, 36, (r & 1u) ? SDL_Color{16, 32, 38, 200} : SDL_Color{13, 26, 32, 200});
            text_fit(renderer, ox + 188, ry + 13, 238, i18n.str(binding_label_key(act)), 1, {226, 244, 232, 255});

            for (int sl = 0; sl < 2; ++sl) {
                const int bx = ox + (sl == 0 ? 434 : 592);
                const bool active_rebind = (rebinding_action == static_cast<int>(ai) && rebinding_slot == sl);
                const std::int32_t cur_code = (sl == 0) ? settings.controls[ai] : settings.controls_alt[ai];
                std::string key_txt;
                if (active_rebind) {
                    key_txt = live_mod_prefix.empty() ? i18n.str("controls.press_key") : ("> " + live_mod_prefix + "... <");
                } else {
                    key_txt = binding_display_name(cur_code);
                }
                ui_button(renderer, bx, ry + 2, 150, 32, key_txt, 1,
                          active_rebind ? UiBtnStyle::primary : UiBtnStyle::secondary,
                          pt_in_rect(mx, my, bx, ry + 2, 150, 32), active_rebind);
            }
        }
        ui_button(renderer, ox + 756, oy + 155, 32, 38, "^", 2, controls_scroll > 0 ? UiBtnStyle::secondary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, ox + 756, oy + 155, 32, 38));
        ui_button(renderer, ox + 756, oy + 357, 32, 38, "V", 2, (controls_scroll + controls_visible_rows < control_action_count) ? UiBtnStyle::secondary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, ox + 756, oy + 357, 32, 38));

        text_centered(renderer, ox + 172, 616, oy + 408, i18n.str("controls.combo_hint"), 1, {164, 202, 186, 235});
        ui_button(renderer, ox + 172, oy + 428, 296, 38, i18n.str("controls.reset"), 2, UiBtnStyle::danger,
                  pt_in_rect(mx, my, ox + 172, oy + 428, 296, 38));
        ui_button(renderer, ox + 484, oy + 428, 304, 38, i18n.str("options.done"), 2, UiBtnStyle::primary,
                  pt_in_rect(mx, my, ox + 484, oy + 428, 304, 38));
    };

    auto draw_video_panel = [&](int mx, int my) {
        const int ox = ui_ox, oy = ui_oy;
        const int eff_native = effective_distance(settings.distance);
        const int eff_total = effective_total_distance(settings);
        ui_panel(renderer, ox + 160, oy + 48, 640, 418);
        text_centered(renderer, ox + 184, 592, oy + 58, i18n.str("settings.title"), 2, {236, 248, 240, 255});

        // [1.1] Screen Resolution (Slider)
        const std::size_t wres_idx = window_res_step_index();
        const std::string res_lbl = i18n.str("video.screen_res") + ": " +
            std::to_string(settings.window_width) + "X" + std::to_string(settings.window_height);
        ui_slider_cell(renderer, ox + 184, oy + 82, 592, 32, res_lbl, 1,
                       wres_idx, window_resolution_steps.size(),
                       pt_in_rect(mx, my, ox + 184, oy + 82, 592, 32), dragging_slider == 11, false);

        // [2.1] Fullscreen | [2.2] Borderless
        ui_button(renderer, ox + 184, oy + 118, 290, 32,
                  i18n.str("video.fullscreen") + ": " + i18n.str(settings.fullscreen ? "video.on" : "video.off"),
                  1, UiBtnStyle::secondary, pt_in_rect(mx, my, ox + 184, oy + 118, 290, 32), settings.fullscreen);
        ui_button(renderer, ox + 486, oy + 118, 290, 32,
                  i18n.str("video.borderless") + ": " + i18n.str(settings.borderless ? "video.on" : "video.off"),
                  1, UiBtnStyle::secondary, pt_in_rect(mx, my, ox + 486, oy + 118, 290, 32), settings.borderless);

        // [3.1] Chunk Distance (Slider) | [3.2] LOD Distance (Slider)
        auto d_it = std::find(distance_steps.begin(), distance_steps.end(), settings.distance);
        const std::size_t d_idx = (d_it == distance_steps.end()) ? 0u : std::size_t(std::distance(distance_steps.begin(), d_it));
        const std::string chunk_lbl = i18n.str("video.chunk_dist") + ": " + std::to_string(eff_native);
        ui_slider_cell(renderer, ox + 184, oy + 154, 290, 32, chunk_lbl, 1,
                       d_idx, distance_steps.size(),
                       pt_in_rect(mx, my, ox + 184, oy + 154, 290, 32), dragging_slider == 1, false);

        const int base_tot = effective_total_distance(settings.distance, settings.total_distance, false);
        auto tot_it = std::lower_bound(total_distance_steps.begin(), total_distance_steps.end(), base_tot);
        const std::size_t tot_idx = (tot_it == total_distance_steps.end())
            ? (total_distance_steps.size() - 1)
            : std::size_t(std::distance(total_distance_steps.begin(), tot_it));
        const std::string lod_lbl = i18n.str("video.lod_dist") + ": " + std::to_string(eff_total);
        ui_slider_cell(renderer, ox + 486, oy + 154, 290, 32, lod_lbl, 1,
                       tot_idx, total_distance_steps.size(),
                       pt_in_rect(mx, my, ox + 486, oy + 154, 290, 32), dragging_slider == 2, false);

        // [4.1] Lighting Quality | [4.2] View Bobbing
        ui_button(renderer, ox + 184, oy + 190, 290, 32,
                  i18n.str("video.lighting") + ": " + i18n.str(settings.lighting_quality > 0 ? "video.fancy" : "video.fast"),
                  1, UiBtnStyle::secondary, pt_in_rect(mx, my, ox + 184, oy + 190, 290, 32), settings.lighting_quality > 0);
        ui_button(renderer, ox + 486, oy + 190, 290, 32,
                  i18n.str("video.view_bobbing") + ": " + i18n.str(settings.view_bobbing ? "video.on" : "video.off"),
                  1, UiBtnStyle::secondary, pt_in_rect(mx, my, ox + 486, oy + 190, 290, 32), settings.view_bobbing);

        // [5.1] UI Scale | [5.2] Entity Shadows
        ui_button(renderer, ox + 184, oy + 226, 290, 32,
                  i18n.str("video.ui_scale") + ": " + ui_scale_name(),
                  1, UiBtnStyle::secondary, pt_in_rect(mx, my, ox + 184, oy + 226, 290, 32));
        ui_button(renderer, ox + 486, oy + 226, 290, 32,
                  i18n.str("video.entity_shadows") + ": " + entity_shadows_name(),
                  1, UiBtnStyle::secondary, pt_in_rect(mx, my, ox + 486, oy + 226, 290, 32), settings.entity_shadows > 0);

        // [6.1] Brightness (Slider) | [6.2] Contrast (Slider)
        const double br_frac = double(std::clamp(settings.brightness_pct, 50, 150) - 50) / 100.0;
        ui_slider_cell_frac(renderer, ox + 184, oy + 262, 290, 32,
                            i18n.str("video.brightness") + ": " + std::to_string(settings.brightness_pct) + "%", 1,
                            br_frac, pt_in_rect(mx, my, ox + 184, oy + 262, 290, 32), dragging_slider == 12, false);
        const double ct_frac = double(std::clamp(settings.contrast_pct, 50, 150) - 50) / 100.0;
        ui_slider_cell_frac(renderer, ox + 486, oy + 262, 290, 32,
                            i18n.str("video.contrast") + ": " + std::to_string(settings.contrast_pct) + "%", 1,
                            ct_frac, pt_in_rect(mx, my, ox + 486, oy + 262, 290, 32), dragging_slider == 13, false);

        // [7.1] Dynamic FOV | [7.2] Max Framerate / VSync (Slider)
        ui_button(renderer, ox + 184, oy + 298, 290, 32,
                  i18n.str("video.dynamic_fov") + ": " + i18n.str(settings.dynamic_fov ? "video.on" : "video.off"),
                  1, UiBtnStyle::secondary, pt_in_rect(mx, my, ox + 184, oy + 298, 290, 32), settings.dynamic_fov);
        const std::size_t fps_idx = fps_slider_step_index();
        std::string fps_val_str;
        if (settings.vsync) fps_val_str = i18n.str("video.fps_vsync");
        else if (settings.fps_cap <= 0) fps_val_str = i18n.str("video.fps_unlimited");
        else fps_val_str = std::to_string(settings.fps_cap) + " FPS";
        ui_slider_cell(renderer, ox + 486, oy + 298, 290, 32,
                       i18n.str("video.fps_limit") + ": " + fps_val_str, 1,
                       fps_idx, fps_slider_steps.size(),
                       pt_in_rect(mx, my, ox + 486, oy + 298, 290, 32), dragging_slider == 14, false);

        // [8.1] Shaders (LOCKED) | [8.2] Experimental Features
        ui_button(renderer, ox + 184, oy + 334, 290, 32, i18n.str("video.shaders"), 1, UiBtnStyle::locked, false, false);
        ui_button(renderer, ox + 486, oy + 334, 290, 32, i18n.str("video.experimental"), 1, UiBtnStyle::accent,
                  pt_in_rect(mx, my, ox + 486, oy + 334, 290, 32));

        // [9.1] Game Elements | [9.2] Animation (LOCKED)
        ui_button(renderer, ox + 184, oy + 370, 290, 32, i18n.str("video.game_elements"), 1, UiBtnStyle::secondary,
                  pt_in_rect(mx, my, ox + 184, oy + 370, 290, 32));
        ui_button(renderer, ox + 486, oy + 370, 290, 32, i18n.str("video.animation"), 1, UiBtnStyle::locked, false, false);

        // [10.1] Done
        ui_button(renderer, ox + 184, oy + 412, 592, 36, i18n.str("options.done"), 2, UiBtnStyle::primary,
                  pt_in_rect(mx, my, ox + 184, oy + 412, 592, 36));
        if (!graphics_message.empty()) text_fit(renderer, ox + 184, oy + 453, 592, graphics_message, 1, {255, 190, 170, 255});
    };

    auto draw_game_elements_panel = [&](int mx, int my) {
        const int ox = ui_ox, oy = ui_oy;
        ui_panel(renderer, ox + 160, oy + 76, 640, 308);
        text_centered(renderer, ox + 184, 592, oy + 90, i18n.str("video.game_elements"), 2, {236, 248, 240, 255});

        // [1.1] Clouds | [1.2] Leaves (Static / Dynamic)
        ui_button(renderer, ox + 184, oy + 128, 290, 38,
                  i18n.str("elements.clouds") + ": " + elements_clouds_value(),
                  1, UiBtnStyle::secondary, pt_in_rect(mx, my, ox + 184, oy + 128, 290, 38), settings.cloud_mode > 0);
        ui_button(renderer, ox + 486, oy + 128, 290, 38,
                  i18n.str("elements.leaves") + ": " + i18n.str(settings.dynamic_leaves ? "elements.leaves_dynamic" : "elements.leaves_static"),
                  1, UiBtnStyle::secondary, pt_in_rect(mx, my, ox + 486, oy + 128, 290, 38), settings.dynamic_leaves);

        // [2.1] 3D Particles (LOCKED) | [2.2] Weather Effects (LOCKED)
        ui_button(renderer, ox + 184, oy + 174, 290, 38,
                  i18n.str("elements.particles_3d") + ": " + i18n.str(settings.particles_3d ? "video.on" : "video.off"),
                  1, UiBtnStyle::locked, false, false);
        ui_button(renderer, ox + 486, oy + 174, 290, 38,
                  i18n.str("elements.weather_fx") + ": " + i18n.str(settings.weather_effects ? "video.on" : "video.off"),
                  1, UiBtnStyle::locked, false, false);

        // [3.1] Fog | [3.2] Vignette
        ui_button(renderer, ox + 184, oy + 220, 290, 38,
                  i18n.str("elements.fog") + ": " + i18n.str(settings.fog_enabled ? "video.on" : "video.off"),
                  1, UiBtnStyle::secondary, pt_in_rect(mx, my, ox + 184, oy + 220, 290, 38), settings.fog_enabled);
        ui_button(renderer, ox + 486, oy + 220, 290, 38,
                  i18n.str("elements.vignette") + ": " + i18n.str(settings.vignette ? "video.on" : "video.off"),
                  1, UiBtnStyle::secondary, pt_in_rect(mx, my, ox + 486, oy + 220, 290, 38), settings.vignette);

        // [4.1] Fancy Sky | [4.2] Star Count (LOCKED when Fancy Sky is disabled)
        ui_button(renderer, ox + 184, oy + 266, 290, 38,
                  i18n.str("elements.fancy_sky") + ": " + i18n.str(settings.fancy_sky ? "video.on" : "video.off"),
                  1, UiBtnStyle::secondary, pt_in_rect(mx, my, ox + 184, oy + 266, 290, 38), settings.fancy_sky);
        const std::string stars_lbl = i18n.str("elements.stars") + ": " + elements_stars_value();
        if (!settings.fancy_sky) {
            ui_button(renderer, ox + 486, oy + 266, 290, 38, stars_lbl, 1, UiBtnStyle::locked, false, false);
        } else {
            ui_button(renderer, ox + 486, oy + 266, 290, 38, stars_lbl, 1, UiBtnStyle::secondary,
                      pt_in_rect(mx, my, ox + 486, oy + 266, 290, 38), settings.star_density > 0);
        }

        // [5.1] Back to Graphics
        ui_button(renderer, ox + 184, oy + 324, 592, 40, i18n.str("exp.back_graphics"), 2, UiBtnStyle::primary,
                  pt_in_rect(mx, my, ox + 184, oy + 324, 592, 40));
    };

    auto draw_experimental_panel = [&](int mx, int my) {
        const int ox = ui_ox, oy = ui_oy;
        const int eff_total = effective_total_distance(settings);
        ui_panel(renderer, ox + 225, oy + 65, 510, 420, {18, 38, 48, 244}, {11, 23, 31, 250}, {112, 202, 248, 150});
        text_fit(renderer, ox + 255, oy + 84, 450, i18n.str("exp.title"), 2, {214, 242, 255, 255});
        text_fit(renderer, ox + 255, oy + 120, 450, i18n.str("exp.warning"), 1, {255, 208, 156, 255});
        text_fit(renderer, ox + 255, oy + 140, 450, i18n.str("exp.toggle_hint"), 1, {182, 212, 198, 255});
        ui_button(renderer, ox + 255, oy + 168, 450, 40,
                  i18n.str(settings.lod_distant_x2 ? "exp.lod_x2_on" : "exp.lod_x2_off"),
                  2, settings.lod_distant_x2 ? UiBtnStyle::primary : UiBtnStyle::secondary,
                  pt_in_rect(mx, my, ox + 255, oy + 168, 450, 40), settings.lod_distant_x2);
        text_fit(renderer, ox + 255, oy + 220, 450, i18n.str("exp.desc1"), 1, {192, 224, 206, 255});
        text_fit(renderer, ox + 255, oy + 238, 450, i18n.str("exp.desc2"), 1, {192, 224, 206, 255});
        text_fit(renderer, ox + 255, oy + 266, 450,
                 i18n.str("exp.effective_view") + " " + std::to_string(eff_total) + " " +
                 i18n.str("settings.chunks") + " (" + std::to_string((eff_total * 16 + 5) / 10) + " M)",
                 1, {164, 240, 198, 255});

        ui_button(renderer, ox + 255, oy + 332, 450, 44,
                  i18n.str(settings.no_sharp_cubes ? "exp.no_sharp_cubes_on" : "exp.no_sharp_cubes_off"),
                  1, settings.no_sharp_cubes ? UiBtnStyle::primary : UiBtnStyle::secondary,
                  pt_in_rect(mx, my, ox + 255, oy + 332, 450, 44), settings.no_sharp_cubes);
        text_fit(renderer, ox + 255, oy + 386, 450, i18n.str("exp.no_sharp_cubes_desc"), 1, {176, 226, 214, 255});

        ui_button(renderer, ox + 255, oy + 420, 450, 40, i18n.str("exp.back_graphics"), 2, UiBtnStyle::primary,
                  pt_in_rect(mx, my, ox + 255, oy + 420, 450, 40));
        if (!graphics_message.empty()) text_fit(renderer, ox + 260, oy + 468, 440, graphics_message, 1, {255, 190, 170, 255});
    };

    auto draw_language_panel = [&](int mx, int my) {
        const int ox = ui_ox, oy = ui_oy;
        ui_panel(renderer, ox + 200, oy + 76, 560, 382);
        text_centered(renderer, ox + 220, 520, oy + 92, i18n.str("menu.select_language"), 2, {226, 246, 232, 255});

        const auto langs = i18n.available_languages(asset_paths.assets_dir, asset_paths.resolve_pack_dir(settings.resource_pack));
        if (lang_scroll > 0 && lang_scroll + lang_visible_rows > langs.size()) {
            lang_scroll = (langs.size() > lang_visible_rows) ? (langs.size() - lang_visible_rows) : 0;
        }
        rect(renderer, ox + 224, oy + 118, 474, 260, {10, 22, 27, 235});
        rect_outline(renderer, ox + 224, oy + 118, 474, 260, {56, 98, 92, 185});
        for (std::size_t r = 0; r < lang_visible_rows && (lang_scroll + r) < langs.size(); ++r) {
            const std::size_t i = lang_scroll + r;
            const int by = oy + 124 + int(r) * 42;
            const bool active = (langs[i].code == settings.language);
            ui_button(renderer, ox + 232, by, 458, 38, langs[i].display_name, 2,
                      active ? UiBtnStyle::primary : UiBtnStyle::secondary,
                      pt_in_rect(mx, my, ox + 232, by, 458, 38), active);
        }
        ui_button(renderer, ox + 704, oy + 124, 34, 38, "^", 2,
                  lang_scroll > 0 ? UiBtnStyle::secondary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, ox + 704, oy + 124, 34, 38));
        ui_button(renderer, ox + 704, oy + 336, 34, 38, "V", 2,
                  (lang_scroll + lang_visible_rows < langs.size()) ? UiBtnStyle::secondary : UiBtnStyle::locked,
                  pt_in_rect(mx, my, ox + 704, oy + 336, 34, 38));

        // Bottom: ONLY the button returning to Settings menu
        ui_button(renderer, ox + 260, oy + 394, 440, 40, i18n.str("menu.back"), 2, UiBtnStyle::primary,
                  pt_in_rect(mx, my, ox + 260, oy + 394, 440, 40));
    };

    // Single shared options event processor used identically by both Main Menu and Pause Menu!
    auto handle_unified_options_event = [&](const SDL_Event& e, auto&& on_close_hub, auto&& on_close_lang) -> bool {
        const bool any_open = options_hub || graphics || game_elements_open || experimental || audio_open || controls_open || lang_in_pause || logging_open;
        if (!any_open) return false;
        const int ox = ui_ox, oy = ui_oy;

        if (controls_open && rebinding_action >= 0) {
            auto& target_arr = (rebinding_slot == 1) ? settings.controls_alt : settings.controls;
            if (e.type == SDL_KEYDOWN && !e.key.repeat) {
                const SDL_Keycode sym = e.key.keysym.sym;
                if (sym == SDLK_ESCAPE) {
                    rebinding_action = -1;
                    rebinding_solo_mod = SDLK_UNKNOWN;
                    return true;
                }
                if (sym == SDLK_DELETE || sym == SDLK_BACKSPACE) {
                    target_arr[static_cast<std::size_t>(rebinding_action)] = 0;
                    save_config();
                    rebinding_action = -1;
                    rebinding_solo_mod = SDLK_UNKNOWN;
                    return true;
                }
                if (is_modifier_sym(sym)) {
                    rebinding_solo_mod = sym;
                    return true;
                }
                const Uint8* kb = SDL_GetKeyboardState(nullptr);
                std::int32_t mods = current_kb_mod_bits(kb);
                if (e.key.keysym.mod & KMOD_CTRL)  mods |= bind_mod_ctrl;
                if (e.key.keysym.mod & KMOD_SHIFT) mods |= bind_mod_shift;
                if (e.key.keysym.mod & KMOD_ALT)   mods |= bind_mod_alt;
                target_arr[static_cast<std::size_t>(rebinding_action)] = encode_key_combo(static_cast<std::int32_t>(sym), mods);
                save_config();
                rebinding_action = -1;
                rebinding_solo_mod = SDLK_UNKNOWN;
                return true;
            }
            if (e.type == SDL_KEYUP && rebinding_solo_mod != SDLK_UNKNOWN && e.key.keysym.sym == rebinding_solo_mod) {
                target_arr[static_cast<std::size_t>(rebinding_action)] = static_cast<std::int32_t>(rebinding_solo_mod);
                save_config();
                rebinding_action = -1;
                rebinding_solo_mod = SDLK_UNKNOWN;
                return true;
            }
            if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button >= 1 && e.button.button <= 5) {
                const Uint8* kb = SDL_GetKeyboardState(nullptr);
                const std::int32_t mods = current_kb_mod_bits(kb);
                target_arr[static_cast<std::size_t>(rebinding_action)] = encode_mouse_combo(static_cast<int>(e.button.button), mods);
                save_config();
                rebinding_action = -1;
                rebinding_solo_mod = SDLK_UNKNOWN;
                return true;
            }
        }

        if (e.type == SDL_MOUSEWHEEL) {
            const int dy = e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e.wheel.y : e.wheel.y;
            if (controls_open) {
                if (dy > 0 && controls_scroll > 0) --controls_scroll;
                else if (dy < 0 && controls_scroll + controls_visible_rows < control_action_count) ++controls_scroll;
                return true;
            }
            if (lang_in_pause) {
                const auto langs = i18n.available_languages(asset_paths.assets_dir, asset_paths.resolve_pack_dir(settings.resource_pack));
                if (dy > 0 && lang_scroll > 0) --lang_scroll;
                else if (dy < 0 && lang_scroll + lang_visible_rows < langs.size()) ++lang_scroll;
                return true;
            }
        }

        if (dragging_slider && e.type == SDL_MOUSEMOTION) {
            update_slider_by_id(dragging_slider, float(e.motion.x));
            return true;
        }

        if (dragging_slider && e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT) {
            const int finished_id = dragging_slider;
            update_slider_by_id(finished_id, float(e.button.x));
            dragging_slider = 0;
            if (finished_id == 11) apply_window_mode_and_size();
            else if (finished_id == 14) commit_vsync_change_if_needed(vsync_before_drag);
            save_config();
            return true;
        }

        if (e.type == SDL_KEYDOWN && !e.key.repeat) {
            const auto key = e.key.keysym.sym;
            if (key == SDLK_ESCAPE) {
                if (dragging_slider) {
                    const int finished_id = dragging_slider;
                    dragging_slider = 0;
                    if (finished_id == 11) apply_window_mode_and_size();
                    else if (finished_id == 14) commit_vsync_change_if_needed(vsync_before_drag);
                    save_config();
                }
                rebinding_action = -1;
                rebinding_solo_mod = SDLK_UNKNOWN;
                audio_engine.play_ui(WorldSoundEffect::ui_back, 0.55f);
                if (game_elements_open) game_elements_open = false;
                else if (experimental) experimental = false;
                else if (graphics) { graphics = false; options_hub = true; }
                else if (audio_open) { audio_open = false; options_hub = true; }
                else if (controls_open) { controls_open = false; options_hub = true; }
                else if (logging_open) { logging_open = false; options_hub = true; }
                else if (lang_in_pause) { lang_in_pause = false; on_close_lang(); }
                else if (options_hub) { save_config(); options_hub = false; on_close_hub(); }
                return true;
            }
            if (lang_in_pause) {
                const auto langs = i18n.available_languages(asset_paths.assets_dir, asset_paths.resolve_pack_dir(settings.resource_pack));
                if (key == SDLK_UP && lang_scroll > 0) --lang_scroll;
                else if (key == SDLK_DOWN && lang_scroll + lang_visible_rows < langs.size()) ++lang_scroll;
                return true;
            }
            if (game_elements_open) {
                if (key == SDLK_c) step_cloud_mode();
                return true;
            }
            if (experimental) {
                if (key == SDLK_x) set_lod_distant_x2();
                else if (key == SDLK_n) set_no_sharp_cubes();
                return true;
            }
            if (graphics) {
                if (key == SDLK_d) step_distance();
                else if (key == SDLK_l) step_total_distance();
                else if (key == SDLK_c) step_cloud_mode();
#ifdef VOXGIE_HEADLESS_TEST
                else if (key == SDLK_r) set_quality();
#endif
                else if (key == SDLK_f) set_fullscreen();
                else if (key == SDLK_t) set_vsync();
                else if (key == SDLK_e) { dragging_slider = 0; experimental = true; }
                return true;
            }
            return true;
        }

        if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_RIGHT && controls_open && rebinding_action < 0) {
            const int rx = e.button.x - ox, ry = e.button.y - oy;
            if (ry >= 155 && ry < 395 && ((ry - 155) % 40) < 36) {
                const std::size_t row = static_cast<std::size_t>((ry - 155) / 40);
                if (controls_scroll + row < control_action_count) {
                    if (rx >= 434 && rx < 584) {
                        settings.controls[controls_scroll + row] = 0;
                        audio_engine.play_ui(WorldSoundEffect::ui_back, 0.50f);
                        save_config();
                        return true;
                    } else if (rx >= 592 && rx < 742) {
                        settings.controls_alt[controls_scroll + row] = 0;
                        audio_engine.play_ui(WorldSoundEffect::ui_back, 0.50f);
                        save_config();
                        return true;
                    }
                }
            }
        }

        if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
            const float mx = float(e.button.x), my = float(e.button.y);
            const int rx = int(mx) - ox, ry = int(my) - oy;
            if (game_elements_open) {
                if (ry >= 128 && ry < 166) {
                    if (rx >= 184 && rx < 474) { audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); step_cloud_mode(); }
                    else if (rx >= 486 && rx <= 776) { audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); toggle_dynamic_leaves(); }
                } else if (ry >= 174 && ry < 212) {
                    // [2.1] 3D Particles and [2.2] Weather Effects are LOCKED (intentional no-op)
                } else if (ry >= 220 && ry < 258) {
                    if (rx >= 184 && rx < 474) { audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); toggle_fog_enabled(); }
                    else if (rx >= 486 && rx <= 776) { audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); toggle_vignette(); }
                } else if (ry >= 266 && ry < 304) {
                    if (rx >= 184 && rx < 474) { audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); toggle_fancy_sky(); }
                    else if (rx >= 486 && rx <= 776 && settings.fancy_sky) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        step_star_density();
                    }
                } else if (ry >= 324 && ry < 364 && rx >= 184 && rx <= 776) {
                    audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                    game_elements_open = false;
                }
            } else if (experimental) {
                if (rx >= 255 && rx <= 705) {
                    if (ry >= 168 && ry < 208) { audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); set_lod_distant_x2(); }
                    else if (ry >= 332 && ry < 376) { audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); set_no_sharp_cubes(); }
                    else if (ry >= 420 && ry < 460) { audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); experimental = false; }
                }
            } else if (graphics) {
                if (rx >= 184 && rx <= 776 && ry >= 82 && ry < 114) {
                    audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                    dragging_slider = 11; update_slider_by_id(11, mx);
                } else if (ry >= 118 && ry < 150) {
                    if (rx >= 184 && rx < 474) { audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); set_fullscreen(); }
                    else if (rx >= 486 && rx <= 776) { audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); toggle_borderless(); }
                } else if (ry >= 154 && ry < 186) {
                    if (rx >= 184 && rx < 474) { audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); dragging_slider = 1; update_slider_by_id(1, mx); }
                    else if (rx >= 486 && rx <= 776) { audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); dragging_slider = 2; update_slider_by_id(2, mx); }
                } else if (ry >= 190 && ry < 222) {
                    if (rx >= 184 && rx < 474) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        settings.lighting_quality = (settings.lighting_quality > 0) ? 0 : 1;
                        save_config();
                    } else if (rx >= 486 && rx <= 776) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        settings.view_bobbing = !settings.view_bobbing;
                        save_config();
                    }
                } else if (ry >= 226 && ry < 258) {
                    if (rx >= 184 && rx < 474) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        settings.ui_scale = (std::clamp(settings.ui_scale, 0, 3) + 1) % 4;
                        apply_ui_scale();
                        save_config();
                    } else if (rx >= 486 && rx <= 776) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        settings.entity_shadows = (std::clamp(settings.entity_shadows, 0, 2) + 1) % 3;
                        save_config();
                    }
                } else if (ry >= 262 && ry < 294) {
                    if (rx >= 184 && rx < 474) { audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); dragging_slider = 12; update_slider_by_id(12, mx); }
                    else if (rx >= 486 && rx <= 776) { audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); dragging_slider = 13; update_slider_by_id(13, mx); }
                } else if (ry >= 298 && ry < 330) {
                    if (rx >= 184 && rx < 474) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        settings.dynamic_fov = !settings.dynamic_fov;
                        save_config();
                    } else if (rx >= 486 && rx <= 776) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        vsync_before_drag = settings.vsync;
                        dragging_slider = 14; update_slider_by_id(14, mx);
                    }
                } else if (ry >= 334 && ry < 366) {
                    // [8.1] Shaders is LOCKED; [8.2] Experimental Features opens submenu
                    if (rx >= 486 && rx <= 776) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        dragging_slider = 0; experimental = true;
                    }
                } else if (ry >= 370 && ry < 402) {
                    // [9.1] Game Elements opens submenu; [9.2] Animation is LOCKED
                    if (rx >= 184 && rx < 474) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        dragging_slider = 0; game_elements_open = true;
                    }
                } else if (ry >= 412 && ry < 448 && rx >= 184 && rx <= 776) {
                    audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                    save_config();
                    graphics = false; options_hub = true;
                }
            } else if (audio_open) {
                if (rx >= 184 && rx <= 776 && ry >= 140 && ry < 178) {
                    audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                    dragging_slider = 4; update_slider_by_id(4, mx);
                } else if (ry >= 188 && ry < 226) {
                    // [2.1] Music | [2.2] Weather is LOCKED
                    if (rx >= 184 && rx < 474) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        dragging_slider = 5; update_slider_by_id(5, mx);
                    }
                } else if (ry >= 236 && ry < 274) {
                    if (rx >= 184 && rx < 474) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        dragging_slider = 6; update_slider_by_id(6, mx);
                    } else if (rx >= 486 && rx <= 776) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        dragging_slider = 7; update_slider_by_id(7, mx);
                    }
                } else if (ry >= 284 && ry < 322) {
                    // [4.1] Entities is LOCKED | [4.2] Players
                    if (rx >= 486 && rx <= 776) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        dragging_slider = 8; update_slider_by_id(8, mx);
                    }
                } else if (ry >= 342 && ry < 382 && rx >= 184 && rx <= 776) {
                    audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                    dragging_slider = 0; save_config(); audio_open = false; options_hub = true;
                }
            } else if (controls_open) {
                if (ry >= 92 && ry < 128) {
                    if (rx >= 172 && rx < 484) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        dragging_slider = 3; update_slider_by_id(3, mx);
                    } else if (rx >= 496 && rx <= 788) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        settings.mouse_invert_y = !settings.mouse_invert_y;
                        save_config();
                    }
                } else if (ry >= 155 && ry < 395 && ((ry - 155) % 40) < 36) {
                    const std::size_t row = static_cast<std::size_t>((ry - 155) / 40);
                    if (controls_scroll + row < control_action_count) {
                        if (rx >= 434 && rx < 584) {
                            audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                            rebinding_action = static_cast<int>(controls_scroll + row);
                            rebinding_slot = 0;
                            rebinding_solo_mod = SDLK_UNKNOWN;
                        } else if (rx >= 592 && rx < 742) {
                            audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                            rebinding_action = static_cast<int>(controls_scroll + row);
                            rebinding_slot = 1;
                            rebinding_solo_mod = SDLK_UNKNOWN;
                        }
                    }
                } else if (rx >= 756 && rx <= 788) {
                    if (ry >= 155 && ry < 193 && controls_scroll > 0) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); --controls_scroll;
                    } else if (ry >= 357 && ry < 395 && controls_scroll + controls_visible_rows < control_action_count) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); ++controls_scroll;
                    }
                } else if (ry >= 428 && ry < 466) {
                    if (rx >= 172 && rx <= 468) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        settings.reset_controls(); save_config();
                        rebinding_action = -1; rebinding_solo_mod = SDLK_UNKNOWN;
                    } else if (rx >= 484 && rx <= 788) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        rebinding_action = -1; rebinding_solo_mod = SDLK_UNKNOWN;
                        controls_open = false; options_hub = true;
                    }
                }
            } else if (logging_open) {
                if (rx >= 230 && rx <= 730) {
                    if (ry >= 114 && ry < 152) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        settings.log_enabled = !settings.log_enabled;
                        sync_logging_settings();
                        save_config();
                    } else if (settings.log_enabled && ry >= 164 && ry < 374 && ((ry - 164) % 42) < 36) {
                        static constexpr std::array<std::uint32_t, 5> kBits{{
                            log_cat_system, log_cat_perf, log_cat_network, log_cat_world, log_cat_errors
                        }};
                        const std::size_t ci = static_cast<std::size_t>((ry - 164) / 42);
                        if (ci < kBits.size()) {
                            audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                            settings.log_categories ^= kBits[ci];
                            sync_logging_settings();
                            save_config();
                        }
                    } else if (ry >= 388 && ry < 428) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        sync_logging_settings();
                        save_config();
                        logging_open = false; options_hub = true;
                    }
                }
            } else if (lang_in_pause) {
                const auto langs = i18n.available_languages(asset_paths.assets_dir, asset_paths.resolve_pack_dir(settings.resource_pack));
                if (rx >= 232 && rx <= 690 && ry >= 124 && ry < 376 && ((ry - 124) % 42) < 38) {
                    const std::size_t r = static_cast<std::size_t>((ry - 124) / 42);
                    if (lang_scroll + r < langs.size()) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        settings.language = langs[lang_scroll + r].code;
                        reload_language_only();
                        save_config();
                    }
                } else if (rx >= 704 && rx <= 738) {
                    if (ry >= 124 && ry < 162 && lang_scroll > 0) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); --lang_scroll;
                    } else if (ry >= 336 && ry < 374 && lang_scroll + lang_visible_rows < langs.size()) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f); ++lang_scroll;
                    }
                } else if (rx >= 260 && rx <= 700 && ry >= 394 && ry < 434) {
                    audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                    lang_in_pause = false;
                    on_close_lang();
                }
            } else if (options_hub) {
                // [1.1] FOV slider | [1.2] Online (LOCKED)
                if (ry >= 134 && ry < 172 && rx >= 210 && rx < 474) {
                    audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                    dragging_slider = 10; update_slider_by_id(10, mx);
                } else if (ry >= 204 && ry < 242) {
                    // [3.1] Graphics | [3.2] Music & Sounds
                    if (rx >= 210 && rx < 474) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        options_hub = false; graphics = true;
                    } else if (rx >= 486 && rx <= 750) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        options_hub = false; audio_open = true;
                    }
                } else if (ry >= 250 && ry < 288) {
                    // [4.1] Language | [4.2] Controls
                    if (rx >= 210 && rx < 474) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        options_hub = false; lang_scroll = 0; lang_in_pause = true;
                    } else if (rx >= 486 && rx <= 750) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        options_hub = false; rebinding_action = -1; rebinding_solo_mod = SDLK_UNKNOWN; controls_scroll = 0; controls_open = true;
                    }
                } else if (ry >= 296 && ry < 334) {
                    // [5.1] Resource Packs is LOCKED | [5.2] Logging Settings
                    if (rx >= 486 && rx <= 750) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        options_hub = false; logging_open = true;
                    }
                } else if (ry >= 352 && ry < 392 && rx >= 210 && rx <= 750) {
                    // [6.1] Apply Settings
                    audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                    sync_logging_settings();
                    sync_audio_volumes();
                    apply_window_mode_and_size();
                    save_config();
                    options_hub = false;
                    on_close_hub();
                }
            }
            return true;
        }
        return false;
    };

    auto draw_unified_options = [&](int mx, int my) -> bool {
        if (game_elements_open) { draw_game_elements_panel(mx, my); return true; }
        if (experimental)  { draw_experimental_panel(mx, my); return true; }
        if (graphics)      { draw_video_panel(mx, my); return true; }
        if (audio_open)    { draw_audio_panel(mx, my); return true; }
        if (controls_open) { draw_controls_panel(mx, my); return true; }
        if (logging_open)  { draw_logging_panel(mx, my); return true; }
        if (lang_in_pause) { draw_language_panel(mx, my); return true; }
        if (options_hub)   { draw_options_hub_panel(mx, my); return true; }
        return false;
    };

    // Interactive front end. CLI --port and automated direct smoke runs retain direct launch.
    if((screenshot.empty() && !external) || menu_smoke || experimental_smoke || discover_smoke || social_menu_smoke || worlds_smoke) {
        enum class Menu { home, worlds, create_world, servers, options };
        Menu page = Menu::home;
        bool lang_opened_from_home = false;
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
        WorldGameMode new_world_mode = WorldGameMode::creative;
        bool gen_dropdown_open = false;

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
            new_world_mode = WorldGameMode::creative;
            gen_dropdown_open = false;
            editing_world_name = false;
            editing_world_seed = false;
            menu_message.clear();
            page = Menu::create_world;
        };
        auto launch_world_entry = [&](const WorldEntry& entry) {
            world_path = entry.path;
            active_world_title = entry.display_name;
            active_world_mode = entry.game_mode;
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
                    // generator dropdown [3.1] with locked CUSTOM rejection, mode toggle [3.2], and Islands creation!
                    if(menu_stage==0 && elapsed>100) {click(480,476);++menu_stage;} // Main -> Language
                    else if(menu_stage==1 && elapsed>190) {click(480,311);++menu_stage;} // Select Chinese (zh)
                    else if(menu_stage==2 && elapsed>280) {click(480,353);++menu_stage;} // Select Zoomer
                    else if(menu_stage==3 && elapsed>370) {click(480,185);++menu_stage;} // Select English
                    else if(menu_stage==4 && elapsed>460) {click(480,414);++menu_stage;} // Back to Main
                    else if(menu_stage==5 && elapsed>550) {click(480,240);++menu_stage;} // Main -> Worlds
                    else if(menu_stage==6 && elapsed>640) {click(535,426);++menu_stage;} // Worlds -> Create World
                    else if(menu_stage==7 && elapsed>730) {click(324,233);++menu_stage;} // [3.1] Open Generator dropdown
                    else if(menu_stage==8 && elapsed>820) {click(324,418);++menu_stage;} // Click locked CUSTOM item in dropdown (must remain Realistic!)
                    else if(menu_stage==9 && elapsed>910) {
                        if(new_world_preset != WorldGeneratorPreset::realistic || !gen_dropdown_open) {
                            std::cerr<<"Locked Custom preset was selectable!\n"; running=false;
                        } else {
                            click(324,382);++menu_stage; // Select Islands generator from dropdown
                        }
                    }
                    else if(menu_stage==10 && elapsed>1000) {click(636,233);++menu_stage;} // [3.2] Toggle Survival [ALPHA] (still runs Creative!)
                    else if(menu_stage==11 && elapsed>1090) {click(636,448);++menu_stage;} // [7.2] Done -> Create & Play (auto-generates random seed!)
                } else if(social_menu_smoke) {
                    if(menu_stage==0 && elapsed>150) {click(480,185);++menu_stage;}
                    else if(menu_stage==1 && elapsed>300) {
                        SDL_Event ev{};ev.type=SDL_TEXTINPUT;std::snprintf(ev.text.text,sizeof(ev.text.text),"%s","\xd0\x98\xd0\xb3\xd1\x80\xd0\xbe\xd0\xba");SDL_PushEvent(&ev);
                        SDL_Event key{};key.type=SDL_KEYDOWN;key.key.keysym.sym=SDLK_BACKSPACE;SDL_PushEvent(&key);
                        std::snprintf(ev.text.text,sizeof(ev.text.text),"%s","\xd0\xba");SDL_PushEvent(&ev);++menu_stage;
                    } else if(menu_stage==2 && elapsed>450) {SDL_Event key{};key.type=SDL_KEYDOWN;key.key.keysym.sym=SDLK_RETURN;SDL_PushEvent(&key);++menu_stage;}
                    else if(menu_stage==3 && elapsed>600) {click(480,240);++menu_stage;}
                } else if(experimental_smoke) {
                    if(menu_stage==0 && elapsed>120) {click(480,360);++menu_stage;}      // Home -> Options Hub
                    else if(menu_stage==1 && elapsed>240) {click(342,223);++menu_stage;} // Options Hub [3.1] -> Video
                    else if(menu_stage==2 && elapsed>360) {click(630,350);++menu_stage;} // Video [8.2] -> Experimental
                    else if(menu_stage==3 && elapsed>480) {click(480,188);++menu_stage;} // Toggle LOD X2
                    else if(menu_stage==4 && elapsed>600) {click(480,440);++menu_stage;} // Experimental -> Video
                    else if(menu_stage==5 && elapsed>720) {click(480,430);++menu_stage;} // Video [10.1] -> Options Hub
                    else if(menu_stage==6 && elapsed>840) {click(480,372);++menu_stage;} // Options Hub [6.1] -> Home
                    else if(menu_stage==7 && elapsed>960) {click(480,240);++menu_stage;} // Home -> Singleplayer
                } else if(menu_smoke) {
                    auto click_up=[&](int x,int y){
                        click(x,y);
                        SDL_Event up{};up.type=SDL_MOUSEBUTTONUP;up.button.button=SDL_BUTTON_LEFT;up.button.windowID=SDL_GetWindowID(win);
                        SDL_RenderLogicalToWindow(renderer,float(x),float(y),&up.button.x,&up.button.y);SDL_PushEvent(&up);
                    };
                    if(menu_stage==0 && elapsed>80)        {click(480,360);++menu_stage;}       // Home -> Options Hub
                    else if(menu_stage==1 && elapsed>130)  {click_up(468,153);++menu_stage;}    // Options Hub [1.1] FOV -> 110
                    else if(menu_stage==2 && elapsed>180)  {click(618,153);++menu_stage;}       // Options Hub [1.2] Online LOCKED (no-op)
                    else if(menu_stage==3 && elapsed>230)  {click(342,223);++menu_stage;}       // Options Hub [3.1] -> Video
                    else if(menu_stage==4 && elapsed>280)  {click(329,206);++menu_stage;}       // Video [4.1] Lighting -> Fast (0)
                    else if(menu_stage==5 && elapsed>330)  {click(631,206);++menu_stage;}       // Video [4.2] View Bobbing -> Off (0)
                    else if(menu_stage==6 && elapsed>380)  {click(631,242);++menu_stage;}       // Video [5.2] Entity Shadows -> Off (0)
                    else if(menu_stage==7 && elapsed>430)  {click(329,350);++menu_stage;}       // Video [8.1] Shaders LOCKED (no-op)
                    else if(menu_stage==8 && elapsed>480)  {click(329,386);++menu_stage;}       // Video [9.1] -> Game Elements
                    else if(menu_stage==9 && elapsed>530)  {click(329,193);click(329,147);++menu_stage;} // Game Elements: locked 3D Particles (no-op) + Cloud Mode (3 -> 0)
                    else if(menu_stage==10 && elapsed>580) {click(480,344);++menu_stage;}       // Game Elements -> Video
                    else if(menu_stage==11 && elapsed>630) {click(480,430);++menu_stage;}       // Video [10.1] -> Options Hub
                    else if(menu_stage==12 && elapsed>680) {click(618,223);++menu_stage;}       // Options Hub [3.2] -> Sounds
                    else if(menu_stage==13 && elapsed>730) {click_up(631,206);++menu_stage;}    // Sounds [2.2] Weather LOCKED (no-op)
                    else if(menu_stage==14 && elapsed>780) {click_up(550,302);++menu_stage;}    // Sounds [4.2] Players -> ~20%
                    else if(menu_stage==15 && elapsed>830) {click(480,362);++menu_stage;}       // Sounds [5.1] -> Options Hub
                    else if(menu_stage==16 && elapsed>880) {click(342,269);++menu_stage;}       // Options Hub [4.1] -> Language
                    else if(menu_stage==17 && elapsed>930) {click(460,311);++menu_stage;}       // Language -> select 'ru'
                    else if(menu_stage==18 && elapsed>980) {click(480,414);++menu_stage;}       // Language -> Back to Settings
                    else if(menu_stage==19 && elapsed>1030){click(618,269);++menu_stage;}       // Options Hub [4.2] -> Controls
                    else if(menu_stage==20 && elapsed>1080){click(642,110);++menu_stage;}       // Controls -> Mouse Invert Y -> On
                    else if(menu_stage==21 && elapsed>1130){click(667,173);++menu_stage;}       // Controls -> Alt slot for Forward
                    else if(menu_stage==22 && elapsed>1180){
                        SDL_Event kd{};kd.type=SDL_KEYDOWN;kd.key.keysym.sym=SDLK_UP;kd.key.keysym.mod=KMOD_LCTRL;SDL_PushEvent(&kd);
                        ++menu_stage;
                    }
                    else if(menu_stage==23 && elapsed>1230){click(636,447);++menu_stage;}       // Controls -> Done
                    else if(menu_stage==24 && elapsed>1280){click(342,315);++menu_stage;}       // Options Hub [5.1] Resource Packs LOCKED (no-op)
                    else if(menu_stage==25 && elapsed>1330){click(618,315);++menu_stage;}       // Options Hub [5.2] -> Logging Settings
                    else if(menu_stage==26 && elapsed>1380){click(480,224);++menu_stage;}       // Logging -> Toggle Perf category off
                    else if(menu_stage==27 && elapsed>1430){click(480,408);++menu_stage;}       // Logging -> Done
                    else if(menu_stage==28 && elapsed>1480){click(480,372);++menu_stage;}       // Options Hub [6.1] -> Apply Settings
                    else if(menu_stage==29 && elapsed>1530){click(480,240);++menu_stage;}       // Home -> Singleplayer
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
                if(e.type==SDL_WINDOWEVENT && e.window.event==SDL_WINDOWEVENT_SIZE_CHANGED) apply_ui_scale();
                if(e.type==SDL_MOUSEMOTION) { menu_mx=e.motion.x; menu_my=e.motion.y; }
                if(page==Menu::options && handle_unified_options_event(
                        e,
                        [&] { page = Menu::home; },
                        [&] {
                            if (lang_opened_from_home) {
                                lang_opened_from_home = false;
                                page = Menu::home;
                            } else {
                                options_hub = true;
                            }
                        })) {
                    continue;
                }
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
                        else if(page==Menu::create_world) {
                            if(gen_dropdown_open) gen_dropdown_open=false;
                            else {page=Menu::worlds;refresh_worlds();}
                        }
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
                        gen_dropdown_open=false;
                        std::string err;
                        if(auto created=create_new_world(worlds_dir,new_world_name,new_world_preset,err,new_world_seed,new_world_mode)) launch_world_entry(*created);
                        else menu_message=err;
                    }
                    else if(page==Menu::servers && key==SDLK_BACKSPACE && !address.empty()) address.pop_back();
                    else if(page==Menu::servers && key==SDLK_RETURN) select_address(address);
                }
                if(e.type==SDL_MOUSEBUTTONDOWN && e.button.button==SDL_BUTTON_LEFT) {
                    int x=e.button.x - ui_ox, y=e.button.y - ui_oy;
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
                            else if(y>=340 && y<380) {
                                finish_nickname();
                                lang_opened_from_home = false;
                                options_hub = true;
                                graphics = game_elements_open = experimental = audio_open = controls_open = lang_in_pause = logging_open = false;
                                dragging_slider = 0;
                                rebinding_action = -1;
                                page = Menu::options;
                            }
                            else if(y>=400 && y<440) running=false;
                            else if(y>=456 && y<496) {
                                finish_nickname();
                                lang_opened_from_home = true;
                                options_hub = graphics = game_elements_open = experimental = audio_open = controls_open = logging_open = false;
                                lang_scroll = 0;
                                lang_in_pause = true;
                                dragging_slider = 0;
                                rebinding_action = -1;
                                page = Menu::options;
                            }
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
                        // Priority 1: open generator dropdown [3.1] items (x in 176..472, y in 256..436, 5 rows * 36px)
                        if(gen_dropdown_open && x>=176 && x<=472 && y>=256 && y<436) {
                            finish_world_name();
                            const std::size_t idx = std::size_t((y - 256) / 36);
                            if(idx < all_generator_presets.size()) {
                                const auto chosen_preset = all_generator_presets[idx];
                                if(is_generator_preset_locked(chosen_preset)) {
                                    // CUSTOM generator stays locked!
                                    menu_message = i18n.str("gen.custom.desc");
                                } else {
                                    new_world_preset = chosen_preset;
                                    gen_dropdown_open = false;
                                    menu_message.clear();
                                }
                            }
                        } else if(x>=176 && x<=472 && y>=214 && y<252) {
                            // [3.1] Generator dropdown toggle button
                            finish_world_name();
                            gen_dropdown_open = !gen_dropdown_open;
                            menu_message.clear();
                        } else {
                            gen_dropdown_open = false;
                            if(x>=176 && x<=784 && y>=114 && y<150) {
                                // [1.1] World Name input
                                editing_world_seed = false;
                                if(!editing_world_name) { editing_world_name = true; SDL_StartTextInput(); }
                            } else if(x>=176 && x<=686 && y>=168 && y<204) {
                                // [2.1] World Seed input
                                editing_world_name = false;
                                if(!editing_world_seed) { editing_world_seed = true; SDL_StartTextInput(); }
                            } else if(x>=692 && x<=784 && y>=168 && y<204) {
                                // [2.1] Random Seed reroll button
                                finish_world_name();
                                new_world_seed = format_world_seed(generate_random_world_seed());
                            } else {
                                finish_world_name();
                                if(x>=488 && x<=784 && y>=214 && y<252) {
                                    // [3.2] Game Mode toggle: Creative <-> Survival [ALPHA] (runs Creative under the hood)
                                    new_world_mode = (new_world_mode == WorldGameMode::creative)
                                        ? WorldGameMode::survival_alpha
                                        : WorldGameMode::creative;
                                    menu_message.clear();
                                } else if(x>=176 && x<=784 && y>=262 && y<382) {
                                    // [4.1] World Difficulty, [5.1] World Rules, [6.1] More World Options -> LOCKED no-op
                                } else if(y>=428 && y<468) {
                                    if(x>=176 && x<=472) {
                                        // [7.1] Cancel
                                        refresh_worlds();
                                        page = Menu::worlds;
                                    } else if(x>=488 && x<=784) {
                                        // [7.2] Done -> Create & Play
                                        std::string err;
                                        if(auto created=create_new_world(worlds_dir,new_world_name,new_world_preset,err,new_world_seed,new_world_mode)) {
                                            launch_world_entry(*created);
                                        } else {
                                            menu_message = err;
                                        }
                                    }
                                }
                            }
                        }
                    } else if(page==Menu::servers && x>=220 && x<=740) {
                        if(y>=143 && y<183) address.clear();
                        else if(y>=195 && y<235) select_address(address);
                        else if(y>=260 && y<404) {auto i=std::size_t((y-260)/24);if(i<found.size()) select_address(found[i].ip+":"+std::to_string(found[i].port));}
                        else if(y>=430 && y<470) {page=Menu::home;SDL_StopTextInput();}
                    }
                }
            }

            const double menu_t = std::chrono::duration<double>(Clock::now() - menu_start).count();
            draw_menu_backdrop(renderer, menu_t);
            const std::string_view active_splash = pick_splash(settings.language, splash_idx);
            draw_voxgie_hero(renderer, std::max(4, ui_oy + ((page == Menu::home) ? 30 : 20)), menu_t, active_splash, page == Menu::home);
            const int rmx = menu_mx - ui_ox, rmy = menu_my - ui_oy;

            if(page==Menu::home) {
                ui_panel(renderer, ui_ox + 274, ui_oy + 122, 412, 386);
                text_centered(renderer, ui_ox + 284, 392, ui_oy + 136, i18n.str("menu.subtitle"), 2, {194, 232, 210, 255});
                hgrad_rect(renderer, ui_ox + 304, ui_oy + 158, 176, 1, {96, 185, 148, 0}, {126, 224, 178, 130});
                hgrad_rect(renderer, ui_ox + 480, ui_oy + 158, 176, 1, {126, 224, 178, 130}, {96, 185, 148, 0});

                const std::string nick_label = i18n.str("menu.nick") + " " +
                    (settings.nickname.empty() ? i18n.str("menu.nick_auto") : settings.nickname) +
                    (editing_nickname ? "_" : "");
                ui_button(renderer, ui_ox + 300, ui_oy + 170, 360, 40, nick_label, 2, UiBtnStyle::input,
                          pt_in_rect(rmx, rmy, 300, 170, 360, 40), editing_nickname);

                ui_button(renderer, ui_ox + 300, ui_oy + 220, 360, 40, i18n.str("menu.singleplayer"), 2, UiBtnStyle::primary,
                          pt_in_rect(rmx, rmy, 300, 220, 360, 40));
                ui_button(renderer, ui_ox + 300, ui_oy + 280, 360, 40, i18n.str("menu.servers"), 2, UiBtnStyle::secondary,
                          pt_in_rect(rmx, rmy, 300, 280, 360, 40));
                ui_button(renderer, ui_ox + 300, ui_oy + 340, 360, 40, i18n.str("menu.settings"), 2, UiBtnStyle::secondary,
                          pt_in_rect(rmx, rmy, 300, 340, 360, 40));
                ui_button(renderer, ui_ox + 300, ui_oy + 400, 360, 40, i18n.str("menu.quit"), 2, UiBtnStyle::danger,
                          pt_in_rect(rmx, rmy, 300, 400, 360, 40));
                ui_button(renderer, ui_ox + 300, ui_oy + 456, 360, 40, i18n.str("menu.language") + ": " + i18n.language_name(), 2, UiBtnStyle::accent,
                          pt_in_rect(rmx, rmy, 300, 456, 360, 40));
            } else if(page==Menu::worlds) {
                ui_panel(renderer, ui_ox + 140, ui_oy + 84, 730, 428);
                text_centered(renderer, ui_ox + 160, 640, ui_oy + 98, i18n.str("worlds.title") + " (" + std::to_string(saved_worlds.size()) + ")", 2, {226, 246, 232, 255});
                rect(renderer, ui_ox + 154, ui_oy + 122, 652, 272, {10, 22, 27, 235});
                rect_outline(renderer, ui_ox + 154, ui_oy + 122, 652, 272, {56, 98, 92, 185});
                if(saved_worlds.empty()) {
                    text_centered(renderer, ui_ox + 160, 640, ui_oy + 248, i18n.str("worlds.empty"), 2, {178, 212, 194, 255});
                } else {
                    for(std::size_t row=0; row<5 && world_scroll+row<saved_worlds.size(); ++row) {
                        const std::size_t idx = world_scroll + row;
                        const auto& w = saved_worlds[idx];
                        const bool sel = (idx == selected_world_idx);
                        const int ry = 128 + int(row) * 52;
                        const bool hov = pt_in_rect(rmx, rmy, 160, ry, 640, 46);
                        ui_button(renderer, ui_ox + 160, ui_oy + ry, 640, 46, "", 1, UiBtnStyle::secondary, hov, sel);
                        const Voxel icon_mat = (w.terrain_version == TerrainVersion::islands)   ? oak_leaves
                                             : (w.terrain_version == TerrainVersion::flat)      ? sandstone
                                             : (w.terrain_version == TerrainVersion::realistic) ? grass : stone;
                        draw_voxel_iso_icon(renderer, float(ui_ox + 184), float(ui_oy + ry + 25), 11.5f, material_atlas, icon_mat);
                        text_fit(renderer, ui_ox + 204, ui_oy + ry + 8, 410, w.display_name, 2, {242, 252, 245, 255});
                        const std::string mode_badge = i18n.str(w.game_mode == WorldGameMode::survival_alpha ? "create.mode_survival_alpha" : "create.mode_creative");
                        const std::string gen_badge = i18n.str(terrain_version_name_key(w.terrain_version));
                        const std::string seed_badge = (w.seed != 0)
                            ? ("  /  " + i18n.str("worlds.seed") + " " + format_world_seed(w.seed))
                            : "";
                        const std::string meta = mode_badge + "  /  " + gen_badge + seed_badge + "  /  " + i18n.str("worlds.chunks_edited") + " " + std::to_string(w.modified_chunks) + "  /  " + w.folder_id;
                        text_fit(renderer, ui_ox + 204, ui_oy + ry + 30, 584, meta, 1, {182, 224, 200, 255});
                    }
                    if(saved_worlds.size() > 5) {
                        ui_button(renderer, ui_ox + 812, ui_oy + 128, 44, 44, "^", 2, world_scroll > 0 ? UiBtnStyle::secondary : UiBtnStyle::locked,
                                  pt_in_rect(rmx, rmy, 812, 128, 44, 44));
                        ui_button(renderer, ui_ox + 812, ui_oy + 342, 44, 44, "V", 2, (world_scroll + 5 < saved_worlds.size()) ? UiBtnStyle::secondary : UiBtnStyle::locked,
                                  pt_in_rect(rmx, rmy, 812, 342, 44, 44));
                    }
                }
                ui_button(renderer, ui_ox + 160, ui_oy + 406, 235, 40, i18n.str("worlds.play"), 2, UiBtnStyle::primary,
                          pt_in_rect(rmx, rmy, 160, 406, 235, 40));
                ui_button(renderer, ui_ox + 410, ui_oy + 406, 255, 40, i18n.str("worlds.create"), 2, UiBtnStyle::secondary,
                          pt_in_rect(rmx, rmy, 410, 406, 255, 40));
                ui_button(renderer, ui_ox + 680, ui_oy + 406, 120, 40, i18n.str(delete_confirm ? "worlds.confirm_delete" : "worlds.delete"), 2,
                          saved_worlds.empty() ? UiBtnStyle::locked : UiBtnStyle::danger,
                          pt_in_rect(rmx, rmy, 680, 406, 120, 40), delete_confirm);
                ui_button(renderer, ui_ox + 300, ui_oy + 458, 360, 40, i18n.str("menu.back"), 2, UiBtnStyle::secondary,
                          pt_in_rect(rmx, rmy, 300, 458, 360, 40));
                if(!menu_message.empty()) text_centered(renderer, ui_ox + 160, 640, ui_oy + 502, menu_message, 1, {255, 195, 170, 255});
            } else if(page==Menu::create_world) {
                ui_panel(renderer, ui_ox + 150, ui_oy + 68, 660, 416);
                text_centered(renderer, ui_ox + 170, 620, ui_oy + 80, i18n.str("create.title"), 2, {226, 246, 232, 255});

                // [1.1] World Name
                text_fit(renderer, ui_ox + 176, ui_oy + 101, 608, i18n.str("create.name_label"), 1, {188, 224, 204, 255});
                ui_button(renderer, ui_ox + 176, ui_oy + 114, 608, 36, new_world_name + (editing_world_name ? "_" : ""), 2, UiBtnStyle::input,
                          !gen_dropdown_open && pt_in_rect(rmx, rmy, 176, 114, 608, 36), editing_world_name);

                // [2.1] World Seed + Random Reroll
                text_fit(renderer, ui_ox + 176, ui_oy + 155, 608, i18n.str("create.seed_label"), 1, {188, 224, 204, 255});
                ui_button(renderer, ui_ox + 176, ui_oy + 168, 510, 36, "", 2, UiBtnStyle::input,
                          !gen_dropdown_open && pt_in_rect(rmx, rmy, 176, 168, 510, 36), editing_world_seed);
                if(new_world_seed.empty() && !editing_world_seed) {
                    text_fit(renderer, ui_ox + 188, ui_oy + 182, 486, i18n.str("create.seed_random"), 1, {144, 186, 168, 255});
                } else {
                    text_fit(renderer, ui_ox + 188, ui_oy + 179, 486, new_world_seed + (editing_world_seed ? "_" : ""), 2, {236, 247, 240, 255});
                }
                ui_button(renderer, ui_ox + 692, ui_oy + 168, 92, 36, i18n.str("create.seed_reroll"), 1, UiBtnStyle::accent,
                          !gen_dropdown_open && pt_in_rect(rmx, rmy, 692, 168, 92, 36));

                // [3.1] World Generator (Dropdown) | [3.2] Mode (Creative / Survival [ALPHA])
                const std::string gen_btn_lbl = i18n.str("create.generator") + " " +
                    i18n.str(generator_name_key(new_world_preset)) + (gen_dropdown_open ? "  ^" : "  v");
                ui_button(renderer, ui_ox + 176, ui_oy + 214, 296, 38, gen_btn_lbl, 1, UiBtnStyle::secondary,
                          pt_in_rect(rmx, rmy, 176, 214, 296, 38), gen_dropdown_open);

                const std::string mode_btn_lbl = i18n.str("create.mode") + " " +
                    i18n.str(new_world_mode == WorldGameMode::survival_alpha ? "create.mode_survival_alpha" : "create.mode_creative");
                ui_button(renderer, ui_ox + 488, ui_oy + 214, 296, 38, mode_btn_lbl, 1,
                          new_world_mode == WorldGameMode::survival_alpha ? UiBtnStyle::accent : UiBtnStyle::secondary,
                          !gen_dropdown_open && pt_in_rect(rmx, rmy, 488, 214, 296, 38));

                auto draw_locked_full_row = [&](int ry, const std::string& row_title) {
                    ui_button(renderer, ui_ox + 176, ui_oy + ry, 608, 36, "", 1, UiBtnStyle::locked, false, false);
                    text_fit(renderer, ui_ox + 192, ui_oy + ry + 11, 430, row_title, 2, {154, 174, 180, 255});
                    rect(renderer, ui_ox + 636, ui_oy + ry + 6, 136, 24, {56, 48, 34, 245});
                    rect_outline(renderer, ui_ox + 636, ui_oy + ry + 6, 136, 24, {178, 152, 88, 235});
                    text_centered(renderer, ui_ox + 636, 136, ui_oy + ry + 14, i18n.str("gen.locked_badge"), 1, {244, 212, 128, 255});
                };

                // [4.1] World Difficulty (LOCKED)
                draw_locked_full_row(262, i18n.str("create.difficulty"));
                // [5.1] World Rules (LOCKED)
                draw_locked_full_row(304, i18n.str("create.rules"));
                // [6.1] More World Options (LOCKED)
                draw_locked_full_row(346, i18n.str("create.more_options"));

                // Selected generator summary strip
                rect(renderer, ui_ox + 176, ui_oy + 390, 608, 28, {12, 28, 34, 235});
                rect_outline(renderer, ui_ox + 176, ui_oy + 390, 608, 28, {64, 114, 104, 180});
                text_centered(renderer, ui_ox + 184, 592, ui_oy + 400, i18n.str(generator_desc_key(new_world_preset)), 1, {212, 240, 222, 255});

                // [7.1] Cancel | [7.2] Done
                ui_button(renderer, ui_ox + 176, ui_oy + 428, 296, 40, i18n.str("create.cancel"), 2, UiBtnStyle::secondary,
                          !gen_dropdown_open && pt_in_rect(rmx, rmy, 176, 428, 296, 40));
                ui_button(renderer, ui_ox + 488, ui_oy + 428, 296, 40, i18n.str("create.done"), 2, UiBtnStyle::primary,
                          !gen_dropdown_open && pt_in_rect(rmx, rmy, 488, 428, 296, 40));

                // Overlay dropdown list for [3.1] Generator (including locked CUSTOM item!)
                if(gen_dropdown_open) {
                    rect(renderer, ui_ox + 172, ui_oy + 253, 304, 186, {6, 14, 18, 252});
                    rect_outline(renderer, ui_ox + 172, ui_oy + 253, 304, 186, {132, 224, 182, 235});
                    for(std::size_t gi = 0; gi < all_generator_presets.size(); ++gi) {
                        const auto preset = all_generator_presets[gi];
                        const bool locked = is_generator_preset_locked(preset);
                        const bool active = (!locked && preset == new_world_preset);
                        const int dy = 256 + int(gi) * 36;
                        const bool hov = !locked && pt_in_rect(rmx, rmy, 176, dy, 296, 34);
                        ui_button(renderer, ui_ox + 176, ui_oy + dy, 296, 34, "", 1,
                                  locked ? UiBtnStyle::locked : UiBtnStyle::secondary, hov, active);
                        if(locked) {
                            text_fit(renderer, ui_ox + 188, ui_oy + dy + 11, 152, i18n.str(generator_name_key(preset)), 1, {154, 174, 180, 255});
                            rect(renderer, ui_ox + 344, ui_oy + dy + 6, 120, 22, {56, 48, 34, 245});
                            rect_outline(renderer, ui_ox + 344, ui_oy + dy + 6, 120, 22, {178, 152, 88, 235});
                            text_centered(renderer, ui_ox + 344, 120, ui_oy + dy + 13, i18n.str("gen.locked_badge"), 1, {244, 212, 128, 255});
                        } else {
                            text_fit(renderer, ui_ox + 188, ui_oy + dy + 6, 200, i18n.str(generator_name_key(preset)), 1, {242, 252, 245, 255});
                            text_fit(renderer, ui_ox + 188, ui_oy + dy + 19, 272, std::string(terrain_version_tag(preset_to_terrain_version(preset))), 1, {172, 218, 194, 240});
                        }
                    }
                }
                if(!menu_message.empty()) text_centered(renderer, ui_ox + 160, 640, ui_oy + 492, menu_message, 1, {255, 205, 155, 255});
            } else if(page==Menu::options) {
                draw_unified_options(menu_mx, menu_my);
            } else {
                ui_panel(renderer, ui_ox + 200, ui_oy + 96, 560, 404);
                text_fit(renderer, ui_ox + 220, ui_oy + 118, 520, i18n.str("servers.prompt"), 1, {188, 224, 204, 255});
                ui_button(renderer, ui_ox + 220, ui_oy + 143, 520, 40, address + "_", 2, UiBtnStyle::input,
                          pt_in_rect(rmx, rmy, 220, 143, 520, 40), true);
                ui_button(renderer, ui_ox + 220, ui_oy + 195, 520, 40, i18n.str("servers.connect"), 2, UiBtnStyle::primary,
                          pt_in_rect(rmx, rmy, 220, 195, 520, 40));
                text_fit(renderer, ui_ox + 220, ui_oy + 244, 520, i18n.str("servers.local_title"), 1, {188, 224, 204, 255});
                rect(renderer, ui_ox + 220, ui_oy + 258, 520, 154, {10, 22, 27, 225});
                rect_outline(renderer, ui_ox + 220, ui_oy + 258, 520, 154, {56, 98, 92, 175});
                for(std::size_t i=0; i<found.size() && i<6; ++i) {
                    const int sy = 260 + int(i) * 24;
                    if(pt_in_rect(rmx, rmy, 222, sy, 516, 22)) rect(renderer, ui_ox + 222, ui_oy + sy, 516, 22, {48, 94, 82, 185});
                    text_shadowed(renderer, ui_ox + 232, ui_oy + sy + 4, found[i].ip + ":" + std::to_string(found[i].port), 2, {236, 248, 240, 255});
                }
                if(found.empty()) text_fit(renderer, ui_ox + 234, ui_oy + 278, 492, i18n.str("servers.searching"), 1, {162, 196, 182, 255});
                ui_button(renderer, ui_ox + 220, ui_oy + 430, 520, 40, i18n.str("menu.back"), 2, UiBtnStyle::secondary,
                          pt_in_rect(rmx, rmy, 220, 430, 520, 40));
                if(!menu_message.empty()) text_fit(renderer, ui_ox + 220, ui_oy + 480, 520, menu_message, 1, {255, 190, 170, 255});
            }
            text_centered(renderer, 20, ui_w - 40, ui_h - 18,
                          session_log.active() ? i18n.str("hud.session_log_active")
                                               : session_logging ? i18n.str("hud.session_log_unavail") : i18n.str("hud.session_log_off"),
                          1, {168, 204, 192, 215});
            SDL_RenderPresent(renderer);SDL_Delay(16);
        }
        SDL_StopTextInput();if(scan!=invalid_socket) net_close(scan);
        options_hub = graphics = game_elements_open = experimental = audio_open = controls_open = lang_in_pause = logging_open = false;
        dragging_slider = 0;
        rebinding_action = -1;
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
                    if(w.folder_id == world_path.filename().string()) {
                        active_world_title = w.display_name;
                        active_world_mode = w.game_mode;
                        break;
                    }
                }
            }
            std::promise<ServerStart> ready; auto future=ready.get_future();
            const auto srv_wait_start = Clock::now();
            local_server=std::thread([&] {
                try {
                    run_server(0,world_path,[&]{return server_running.load();},&ready,&lan,local_transport,session_logging && settings.log_enabled);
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

    const bool survival_mode = !external && (active_world_mode == WorldGameMode::survival_alpha);
    SurvivalState surv_state{};
    SurvivalPanelMode surv_panel = SurvivalPanelMode::none;
    int surv_raw_scroll = 0;
    WorkbenchSession surv_wb{};
    Vec3 surv_open_container_anchor{};
    int surv_open_container_liters = 8;
    Vec3 surv_break_cell{0, -999999, 0};
    std::uint64_t surv_break_entity_id = 0;
    double surv_break_progress = 0.0;
    double surv_next_swing_sec = 0.0;
    double surv_last_swing_period = 0.35;
    std::string surv_toast_msg;
    double surv_toast_timer = 0.0;
    double surv_prev_airborne_vy = 0.0;
    Point surv_spawn_point{8.0, 40.0, 8.0};
    Point surv_saved_feet{};
    bool surv_loaded_pose = false;
    std::uint32_t surv_rng = 0x9E3779B9u;
    IsoHitSubcell surv_last_wb_hit{};
    double surv_autosave_accum = 0.0;
    auto push_surv_toast = [&](std::string msg, double sec = 2.8) {
        surv_toast_msg = std::move(msg);
        surv_toast_timer = sec;
    };
    auto save_survival_if_needed = [&]() {
        if (survival_mode && !world_path.empty()) {
            save_survival_state(world_path, surv_state, player.feet, yaw, pitch, true);
        }
    };
    if (survival_mode) {
        player.flying = false;
        brush_radius = 0;
        hotbar_slot = 0;
        double loaded_yaw = yaw, loaded_pitch = pitch;
        if (load_survival_state(world_path, surv_state, &surv_saved_feet, &loaded_yaw, &loaded_pitch, &surv_loaded_pose)) {
            if (surv_loaded_pose) {
                yaw = loaded_yaw;
                pitch = loaded_pitch;
            }
        }
    }

    if ((exercise || fly_smoke || brush_smoke || gl_smoke) && !survival_mode) {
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
            SDL_Event click{}; click.type=SDL_MOUSEBUTTONDOWN; click.button.button=SDL_BUTTON_LEFT; click.button.x=480; click.button.y=204; SDL_PushEvent(&click); sent_resume=true;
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
            else if(graphics_stage==2 && elapsed>750) { click(SDL_MOUSEBUTTONDOWN,362,300); ++graphics_stage; } // Pause [3.1] -> Settings
            else if(graphics_stage==3 && elapsed>1000) { click(SDL_MOUSEBUTTONDOWN,342,223); ++graphics_stage; } // Settings [3.1] -> Video
            else if(graphics_stage==4 && elapsed>1250) { press(SDLK_d); ++graphics_stage; }
            else if(graphics_stage==5 && elapsed>1500) { press(SDLK_r); ++graphics_stage; }
            else if(graphics_stage==6 && elapsed>1750) { press(SDLK_f); ++graphics_stage; }
            else if(graphics_stage==7 && elapsed>2050) { click(SDL_MOUSEBUTTONDOWN,468,170); ++graphics_stage; } // Chunk dist [3.1] max
            else if(graphics_stage==8 && elapsed>2250) { click(SDL_MOUSEBUTTONUP,468,170); ++graphics_stage; }
            else if(graphics_stage==9 && elapsed>2500) { press(SDLK_t); ++graphics_stage; } // Toggle VSync off
        }
        if(gl_smoke) {
            auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-started).count();
            auto press=[](SDL_Keycode key) { SDL_Event e{};e.type=SDL_KEYDOWN;e.key.keysym.sym=key;SDL_PushEvent(&e); };
            auto click=[&](float x,float y) { SDL_Event e{};e.type=SDL_MOUSEBUTTONDOWN;e.button.button=SDL_BUTTON_LEFT;e.button.windowID=SDL_GetWindowID(win);SDL_RenderLogicalToWindow(renderer,x,y,&e.button.x,&e.button.y);SDL_PushEvent(&e); };
            if(gl_stage==0 && elapsed>400) { press(SDLK_ESCAPE);++gl_stage; }
            else if(gl_stage==1 && elapsed>700) { click(362,300);++gl_stage; }  // Pause [3.1] -> Settings
            else if(gl_stage==2 && elapsed>1000) { click(342,223);++gl_stage; } // Settings [3.1] -> Video
            else if(gl_stage==3 && elapsed>1300) { press(SDLK_t);++gl_stage; }  // Toggle VSync
            else if(gl_stage==4 && elapsed>1600) { press(SDLK_f);++gl_stage; }  // Toggle Fullscreen
            else if(gl_stage==5 && elapsed>1900) { click(480,430);++gl_stage; } // Video [10.1] -> Done
            else if(gl_stage==6 && elapsed>2200) { click(480,372);++gl_stage; } // Settings [6.1] -> Apply
            else if(gl_stage==7 && elapsed>2500) { click(480,204);++gl_stage; } // Pause [1.1] -> Resume
        }
        if(experimental_smoke && !loading) {
            auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-started).count();
            auto press=[](SDL_Keycode key) { SDL_Event e{};e.type=SDL_KEYDOWN;e.key.keysym.sym=key;SDL_PushEvent(&e); };
            auto click=[&](float x,float y) { SDL_Event e{};e.type=SDL_MOUSEBUTTONDOWN;e.button.button=SDL_BUTTON_LEFT;e.button.windowID=SDL_GetWindowID(win);SDL_RenderLogicalToWindow(renderer,x,y,&e.button.x,&e.button.y);SDL_PushEvent(&e); };
            if(exp_stage==0 && elapsed>450) { press(SDLK_ESCAPE);++exp_stage; }
            else if(exp_stage==1 && elapsed>750) { click(362,300);++exp_stage; }  // Pause [3.1] -> Settings
            else if(exp_stage==2 && elapsed>1050) { click(342,223);++exp_stage; } // Settings [3.1] -> Video
            else if(exp_stage==3 && elapsed>1350) { click(630,350);++exp_stage; } // Video [8.2] -> Experimental
            else if(exp_stage==4 && elapsed>1650) { click(480,360);++exp_stage; } // Experimental -> Toggle NO_SHARP_CUBES
        }
        if (jump_smoke && jump_stage==0 && now-started>std::chrono::seconds(2)) {
            jump_start=player.feet.y; jump_peak=jump_start;
            SDL_Event e{}; e.type=SDL_KEYDOWN; e.key.keysym.sym=SDLK_SPACE; SDL_PushEvent(&e); ++jump_stage;
        }
        if(lan_smoke) {
            auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-started).count();
            auto click=[&](float x,float y){SDL_Event e{};e.type=SDL_MOUSEBUTTONDOWN;e.button.button=SDL_BUTTON_LEFT;e.button.windowID=SDL_GetWindowID(win);SDL_RenderLogicalToWindow(renderer,x,y,&e.button.x,&e.button.y);SDL_PushEvent(&e);};
            if(lan_stage==0 && elapsed>300) {SDL_Event e{};e.type=SDL_KEYDOWN;e.key.keysym.sym=SDLK_ESCAPE;SDL_PushEvent(&e);++lan_stage;}
            else if(lan_stage==1 && elapsed>600) {click(598,300);++lan_stage;}  // Pause [3.2] Open LAN (confirm)
            else if(lan_stage==2 && elapsed>900) {click(598,300);++lan_stage;}  // Pause [3.2] Confirm LAN
            else if(lan_stage==3 && elapsed>5000) {click(598,300);++lan_stage;} // Pause [3.2] Close LAN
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
            if(e.type==SDL_WINDOWEVENT) {
                if(e.window.event==SDL_WINDOWEVENT_SIZE_CHANGED) apply_ui_scale();
                if(e.window.event==SDL_WINDOWEVENT_FOCUS_LOST) {
                    show_players=false;
                    f3_held=false;
                    f3_toggled_debug_this_hold=false;
                }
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
            if(paused && graphics && !experimental && !game_elements_open && e.type==SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym==SDLK_n) {
                step_time_of_day();
                continue;
            }
            if(paused && rebinding_action < 0 && e.type==SDL_KEYDOWN && !e.key.repeat && matches_binding_event(ControlAction::debug_overlay, e)) {
                debug = !debug;
                if(e.key.keysym.sym == SDLK_F3) {
                    f3_held = true;
                    f3_toggled_debug_this_hold = true;
                }
                continue;
            }
            if(paused && handle_unified_options_event(e, [&]{}, [&]{ options_hub = true; })) {
                continue;
            }
            if (survival_mode && !paused &&
                (surv_panel != SurvivalPanelMode::none || surv_state.stats.dead)) {
                if (handle_survival_modal_event(
                        e, renderer, ui_w, ui_h, ui_ox, ui_oy, i18n,
                        surv_state, surv_panel, surv_raw_scroll, surv_wb, surv_last_wb_hit,
                        surv_open_container_anchor, surv_open_container_liters,
                        hotbar_slot, hotbar_label_timer,
                        push_surv_toast,
                        [&](WorldSoundEffect sfx, float vol, float p_scale) { audio_engine.play_ui(sfx, vol, p_scale); },
                        [&]() {
                            surv_state.stats.dead = false;
                            surv_state.stats.health = surv_state.stats.max_health;
                            surv_state.stats.stamina = surv_state.stats.max_stamina;
                            surv_state.stats.oxygen = surv_state.stats.max_oxygen;
                            player.feet = surv_spawn_point;
                            prev_feet = surv_spawn_point;
                            player.velocity_y = 0.0;
                            surv_prev_airborne_vy = 0.0;
                            surv_panel = SurvivalPanelMode::none;
                            SDL_SetRelativeMouseMode(SDL_TRUE);
                            save_survival_if_needed();
                        })) {
                    continue;
                }
            }
            if(catalog_open && !paused) {
                const int total_mats = std::max(int(max_material), int(runtime_max_material()));
                const int total_rows = std::max(7, (total_mats + 8) / 9);
                const int max_scroll_row = std::max(0, total_rows - 7);
                catalog_scroll_row = std::clamp(catalog_scroll_row, 0, max_scroll_row);
                if(e.type==SDL_MOUSEWHEEL && max_scroll_row > 0) {
                    const int dy = e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e.wheel.y : e.wheel.y;
                    catalog_scroll_row = std::clamp(catalog_scroll_row - dy, 0, max_scroll_row);
                } else if(e.type==SDL_KEYDOWN && !e.key.repeat) {
                    const auto key=e.key.keysym.sym;
                    if(key==SDLK_ESCAPE || matches_binding_event(ControlAction::inventory,e)) {
                        catalog_open=false;
                        audio_engine.play_ui(WorldSoundEffect::ui_catalog_close);
                        SDL_SetRelativeMouseMode(SDL_TRUE);
                    } else if(key==SDLK_UP && catalog_scroll_row > 0) {
                        --catalog_scroll_row;
                    } else if(key==SDLK_DOWN && catalog_scroll_row < max_scroll_row) {
                        ++catalog_scroll_row;
                    } else if(key==SDLK_PAGEUP && catalog_scroll_row > 0) {
                        catalog_scroll_row = std::max(0, catalog_scroll_row - 7);
                    } else if(key==SDLK_PAGEDOWN && catalog_scroll_row < max_scroll_row) {
                        catalog_scroll_row = std::min(max_scroll_row, catalog_scroll_row + 7);
                    } else if(key>=SDLK_1 && key<=SDLK_9) {
                        const int target_slot=int(key-SDLK_1);
                        int win_mx=0,win_my=0; SDL_GetMouseState(&win_mx,&win_my);
                        float lx=0.f,ly=0.f; SDL_RenderWindowToLogical(renderer,win_mx,win_my,&lx,&ly);
                        const int cx=int(lx) - ui_ox, cy=int(ly) - ui_oy;
                        if(cx>=246 && cx<714 && cy>=78 && cy<386) {
                            const int col=(cx-246)/52, row=(cy-78)/44;
                            const int idx=(catalog_scroll_row+row)*9+col;
                            if(col>=0 && col<9 && row>=0 && row<7 && ((cx-246)%52)<46 && ((cy-78)%44)<40 && idx>=0 && idx<total_mats) {
                                hotbar_slots[static_cast<std::size_t>(target_slot)]=static_cast<Voxel>(idx+1);
                                hotbar_slot=target_slot;
                                hotbar_label_timer=2.2;
                                save_config();
                                audio_engine.play_ui(WorldSoundEffect::ui_pick_block, 0.72f);
                            }
                        }
                    }
                } else if(e.type==SDL_MOUSEBUTTONDOWN && e.button.button==SDL_BUTTON_LEFT) {
                    const int cx=e.button.x - ui_ox, cy=e.button.y - ui_oy;
                    if(max_scroll_row > 0 && cx>=714 && cx<=734 && cy>=78 && cy<112) {
                        if(catalog_scroll_row > 0) { --catalog_scroll_row; audio_engine.play_ui(WorldSoundEffect::ui_click, 0.50f); }
                    } else if(max_scroll_row > 0 && cx>=714 && cx<=734 && cy>=348 && cy<382) {
                        if(catalog_scroll_row < max_scroll_row) { ++catalog_scroll_row; audio_engine.play_ui(WorldSoundEffect::ui_click, 0.50f); }
                    } else if(cx>=246 && cx<714 && cy>=78 && cy<386) {
                        const int col=(cx-246)/52, row=(cy-78)/44;
                        const int idx=(catalog_scroll_row+row)*9+col;
                        if(col>=0 && col<9 && row>=0 && row<7 && ((cx-246)%52)<46 && ((cy-78)%44)<40 && idx>=0 && idx<total_mats) {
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
                    if (survival_mode) {
                        surv_panel = SurvivalPanelMode::inventory;
                        audio_engine.play_ui(WorldSoundEffect::ui_catalog_open);
                        SDL_SetRelativeMouseMode(SDL_FALSE);
                    } else {
                        catalog_open=true;
                        audio_engine.play_ui(WorldSoundEffect::ui_catalog_open);
                        SDL_SetRelativeMouseMode(SDL_FALSE);
                    }
                    continue;
                }
                if (!paused && survival_mode && key == SDLK_f && !f3_combo_active && network.connected()) {
                    std::string status_f; bool er_f = false; std::shared_ptr<const EntitySnapshot> ents_f;
                    auto cache_f = network.snapshot(status_f, nullptr, nullptr, &ents_f, &er_f);
                    Vector eye_f{player.feet.x, player.feet.y + player.eye_offset_y, player.feet.z};
                    const auto& pick_f = same_entity_geometry(visual_entities, *ents_f) ? visual_entities : *ents_f;
                    auto hit_f = trace_scene(*cache_f, pick_f, eye_f, look(yaw, pitch), 36.0, true);
                    if (hit_f.voxel && hit_f.voxel != 255) {
                        if (hit_f.entity && !hit_f.entity->cells().empty()) {
                            const Vec3 lmin = hit_f.entity->local_min(), lmax = hit_f.entity->local_max();
                            const std::int64_t esx = lmax.x - lmin.x + 1;
                            const std::int64_t esy = lmax.y - lmin.y + 1;
                            const std::int64_t esz = lmax.z - lmin.z + 1;
                            if (esx <= 12 && esy <= 12 && esz <= 12 && hit_f.entity->cells().size() <= 256) {
                                VoxelObject picked_obj{};
                                picked_obj.subdiv = 1;
                                picked_obj.sx = static_cast<int>(esx);
                                picked_obj.sy = static_cast<int>(esy);
                                picked_obj.sz = static_cast<int>(esz);
                                for (const auto& [cell_pos, cell_mat] : hit_f.entity->cells()) {
                                    picked_obj.cells.push_back({
                                        static_cast<int>(cell_pos.x - lmin.x),
                                        static_cast<int>(cell_pos.y - lmin.y),
                                        static_cast<int>(cell_pos.z - lmin.z),
                                        cell_mat
                                    });
                                }
                                picked_obj.normalize();
                                const auto prof_p = analyze_voxel_object(picked_obj);
                                picked_obj.max_durability = prof_p.max_durability;
                                picked_obj.durability = prof_p.max_durability;
                                if (surv_state.total_carried_grams() + prof_p.total_grams > SurvivalState::max_carry_grams) {
                                    push_surv_toast(i18n.str("surv.hint.overweight"));
                                } else if (surv_state.give_item(make_voxel_object_item(std::move(picked_obj)))) {
                                    const Vec3 mid{(lmin.x + lmax.x) / 2, (lmin.y + lmax.y) / 2, (lmin.z + lmax.z) / 2};
                                    network.remove_entity(hit_f.entity->id(), hit_f.entity->revision(), mid, 16);
                                    audio_engine.play_ui(WorldSoundEffect::ui_pick_block, 0.78f, 1.06f);
                                } else {
                                    push_surv_toast(i18n.str("surv.hint.inv_full"));
                                }
                            } else {
                                push_surv_toast(i18n.str("surv.hint.too_large_pickup"));
                            }
                        } else {
                            auto samp_f = [&](Vec3 p) { return sample(*cache_f, p, false); };
                            const auto cnt = inspect_world_container(samp_f, hit_f.cell);
                            if (cnt.valid) {
                                surv_open_container_anchor = cnt.cavity_anchor;
                                surv_open_container_liters = cnt.cavity_liters;
                                surv_panel = SurvivalPanelMode::container;
                                audio_engine.play_ui(WorldSoundEffect::ui_catalog_open, 0.72f);
                                SDL_SetRelativeMouseMode(SDL_FALSE);
                            } else {
                                const auto ws = inspect_world_workstation(samp_f, hit_f.cell);
                                if (ws.valid) {
                                    surv_wb.ws = ws;
                                    if (surv_wb.working.empty()) {
                                        surv_wb.working.subdiv = 4;
                                        surv_wb.working.sx = ws.craft_sx;
                                        surv_wb.working.sy = ws.craft_sy;
                                        surv_wb.working.sz = ws.craft_sz;
                                    }
                                    surv_panel = SurvivalPanelMode::workbench;
                                    audio_engine.play_ui(WorldSoundEffect::ui_catalog_open, 0.72f);
                                    SDL_SetRelativeMouseMode(SDL_FALSE);
                                } else if (!ws.reason_key.empty()) {
                                    push_surv_toast(i18n.str(ws.reason_key));
                                }
                            }
                        }
                    }
                    continue;
                }
                if(key==SDLK_ESCAPE) {
                    if(dragging_slider) { dragging_slider=0; save_config(); }
                    rebinding_action=-1;
                    audio_engine.play_ui(WorldSoundEffect::ui_back, 0.55f);
                    catalog_open=false;
                    surv_panel=SurvivalPanelMode::none;
                    save_survival_if_needed();
                    paused=!paused;
                    SDL_SetRelativeMouseMode(paused?SDL_FALSE:SDL_TRUE);
                    continue;
                }
                if(paused) {
                    if(key==SDLK_q) {
                        save_survival_if_needed();
                        if(can_return_to_menu) return_to_menu=true;
                        else running=false;
                    }
                    continue;
                }
                if(key==SDLK_n && !survival_mode) { step_time_of_day(); continue; }
                if(key==SDLK_LEFTBRACKET && !survival_mode)  {
                    brush_radius=std::clamp(brush_radius-1,0,max_brush_radius);
                    audio_engine.play_ui(WorldSoundEffect::ui_brush_step, 0.60f, 1.16f - 0.032f * float(brush_radius));
                    continue;
                }
                if(key==SDLK_RIGHTBRACKET && !survival_mode) {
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
                if(!survival_mode && tap_now-last_jump_tap_sec<=0.34) {
                    player.flying=!player.flying;
                    player.velocity_y=0.0;
                    player.swimming=false;
                    jump_requested=false;
                    last_jump_tap_sec=-10.0;
                } else {
                    last_jump_tap_sec=tap_now;
                    if(!player.flying && (!survival_mode || surv_state.stats.stamina >= 4.0)) jump_requested=true;
                }
            }
            if(!paused && !catalog_open && e.type==SDL_MOUSEMOTION) {
                const double sens=0.0025*settings.mouse_sensitivity_scale();
                yaw+=double(e.motion.xrel)*sens;
                const double y_sign = settings.mouse_invert_y ? 1.0 : -1.0;
                pitch=std::clamp(pitch + y_sign*double(e.motion.yrel)*sens,-1.54,1.54);
            }
            if(paused && e.type==SDL_MOUSEBUTTONDOWN && e.button.button==SDL_BUTTON_LEFT) {
                const int rx = e.button.x - ui_ox, ry = e.button.y - ui_oy;
                // [1.1] Return to Game
                if (rx >= 250 && rx <= 710 && ry >= 184 && ry < 224) {
                    audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                    paused = false;
                    SDL_SetRelativeMouseMode(SDL_TRUE);
                }
                // [2.1] Achievements & [2.2] Statistics are LOCKED (ignored)
                // [3.1] Settings | [3.2] Open to LAN
                else if (ry >= 280 && ry < 320) {
                    if (rx >= 250 && rx < 474) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        options_hub = true;
                    } else if (rx >= 486 && rx <= 710 && !external) {
                        audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                        if (lan.status == 1 || lan.requested) { lan.requested = false; lan_confirm = false; }
                        else if (lan_confirm) { lan.requested = true; lan_confirm = false; }
                        else lan_confirm = true;
                    }
                }
                // [4.1] Save and Quit
                else if (rx >= 250 && rx <= 710 && ry >= 328 && ry < 368) {
                    audio_engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                    save_config();
                    save_survival_if_needed();
                    if (can_return_to_menu) return_to_menu = true;
                    else running = false;
                }
                continue;
            }
            if(!paused && !catalog_open && e.type==SDL_MOUSEWHEEL) {
                int dy=e.wheel.direction==SDL_MOUSEWHEEL_FLIPPED ? -e.wheel.y : e.wheel.y;
                if(!survival_mode && (SDL_GetModState() & KMOD_SHIFT)) {
                    const int prev_r = brush_radius;
                    brush_radius=std::clamp(brush_radius+dy,0,max_brush_radius);
                    if(brush_radius != prev_r) {
                        audio_engine.play_ui(WorldSoundEffect::ui_brush_step, 0.60f, 1.16f - 0.032f * float(brush_radius));
                    }
                } else if(dy!=0) {
                    hotbar_slot = ((hotbar_slot - (dy > 0 ? 1 : -1)) % 9 + 9) % 9;
                    hotbar_label_timer = 2.2;
                    audio_engine.play_ui(WorldSoundEffect::ui_hotbar_select, 0.50f, 0.94f + 0.016f * float(brush_radius));
                }
                continue;
            }
            if(!paused && !catalog_open && network.connected()) {
                const bool do_attack = matches_binding_event(ControlAction::attack_break, e);
                const bool do_place  = matches_binding_event(ControlAction::place_block, e);
                const bool do_pick   = matches_binding_event(ControlAction::pick_block, e);
                if(do_attack || do_place || do_pick) {
                    std::string status;bool entities_ready=false;std::shared_ptr<const EntitySnapshot> entities;auto cache=network.snapshot(status,nullptr,nullptr,&entities,&entities_ready);
                    Vector eye{player.feet.x,player.feet.y+player.eye_offset_y,player.feet.z};
                    const AudioVec3 ear_vec{eye.x, eye.y, eye.z};
                    const auto& picking=same_entity_geometry(visual_entities,*entities)?visual_entities:*entities;
                    const double reach_dist = survival_mode ? 36.0 : 50.0;
                    auto hit=trace_scene(*cache,picking,eye,look(yaw,pitch),reach_dist,true);
                    if (!survival_mode) {
                        if(do_attack || do_place) local_swing_until=std::chrono::duration<double>(now.time_since_epoch()).count()+0.30;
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
                    } else {
                        // SURVIVAL MODE: pick-block (from owned pool) and gram-accurate block / structure placement!
                        if (do_pick && hit.voxel && hit.voxel != 255) {
                            const Voxel picked = material_of(hit.voxel);
                            if (surv_state.raw_grams(picked) > 0) {
                                const int bound = surv_state.bind_material_to_hotbar(picked, hotbar_slot);
                                if (bound >= 0) hotbar_slot = bound;
                                hotbar_label_timer = 2.2;
                                audio_engine.play_ui(WorldSoundEffect::ui_pick_block, 0.72f);
                            }
                        } else if (do_place && hit.voxel && hit.voxel != 255 &&
                                   !(hit.entity && (hit.entity->rotation_pivot() || hit.entity->pose6d()))) {
                            auto& held = surv_state.hotbar[static_cast<std::size_t>(std::clamp(hotbar_slot, 0, 8))];
                            const Vec3 place{
                                hit.cell.x + static_cast<std::int64_t>(std::lround(hit.normal.x)),
                                hit.cell.y + static_cast<std::int64_t>(std::lround(hit.normal.y)),
                                hit.cell.z + static_cast<std::int64_t>(std::lround(hit.normal.z))
                            };
                            const auto pbox = make_player_block_box(player.feet.x, player.feet.y, player.feet.z);
                            if (held.kind == SurvivalSlotKind::material_feed && held.material != air) {
                                const Voxel active_mat = held.material;
                                const std::uint64_t need_g = survival_voxel_mass_grams(active_mat);
                                if (surv_state.raw_grams(active_mat) < need_g) {
                                    push_surv_toast(i18n.str("surv.hint.not_enough_grams"));
                                } else if (valid_voxel_position(place) && cache->get(address_of(place).chunk)) {
                                    const Voxel cur_p = sample(*cache, place, false);
                                    if ((cur_p == air || cur_p == water) &&
                                        !entity_solid(*entities, place) &&
                                        !entity_solid(picking, place) &&
                                        !pbox.contains(place)) {
                                        if (surv_state.consume_raw_grams(active_mat, need_g)) {
                                            local_swing_until = std::chrono::duration<double>(now.time_since_epoch()).count() + 0.25;
                                            audio_director.on_block_place(*cache, ear_vec, place, active_mat, 0);
                                            network.place(place, active_mat, 0);
                                        }
                                    }
                                }
                            } else if (held.kind == SurvivalSlotKind::voxel_object && !held.object.empty() && held.object.subdiv == 1) {
                                // Place physical 10cm voxel structure (furniture, crate, branch) into the world!
                                bool fits = true;
                                for (const auto& c : held.object.cells) {
                                    if (c.material == air) continue;
                                    const Vec3 wp{place.x + c.x, place.y + c.y, place.z + c.z};
                                    if (!valid_voxel_position(wp) || !cache->get(address_of(wp).chunk)) { fits = false; break; }
                                    const Voxel cv = sample(*cache, wp, false);
                                    if ((cv != air && cv != water) || entity_solid(*entities, wp) || pbox.contains(wp)) { fits = false; break; }
                                }
                                if (fits) {
                                    for (const auto& c : held.object.cells) {
                                        if (c.material == air) continue;
                                        const Vec3 wp{place.x + c.x, place.y + c.y, place.z + c.z};
                                        network.place(wp, c.material, 0);
                                    }
                                    local_swing_until = std::chrono::duration<double>(now.time_since_epoch()).count() + 0.28;
                                    audio_director.on_block_place(*cache, ear_vec, place, held.object.cells.front().material, 0);
                                    held.clear();
                                }
                            } else {
                                // Convenience: RMB with empty hand / tool on a flat workstation or hollow crate opens it too!
                                auto samp_r = [&](Vec3 p) { return sample(*cache, p, false); };
                                const auto cnt = inspect_world_container(samp_r, hit.cell);
                                if (cnt.valid) {
                                    surv_open_container_anchor = cnt.cavity_anchor;
                                    surv_open_container_liters = cnt.cavity_liters;
                                    surv_panel = SurvivalPanelMode::container;
                                    audio_engine.play_ui(WorldSoundEffect::ui_catalog_open, 0.72f);
                                    SDL_SetRelativeMouseMode(SDL_FALSE);
                                } else {
                                    const auto ws = inspect_world_workstation(samp_r, hit.cell);
                                    if (ws.valid) {
                                        surv_wb.ws = ws;
                                        if (surv_wb.working.empty()) {
                                            surv_wb.working.subdiv = 4;
                                            surv_wb.working.sx = ws.craft_sx;
                                            surv_wb.working.sy = ws.craft_sy;
                                            surv_wb.working.sz = ws.craft_sz;
                                        }
                                        surv_panel = SurvivalPanelMode::workbench;
                                        audio_engine.play_ui(WorldSoundEffect::ui_catalog_open, 0.72f);
                                        SDL_SetRelativeMouseMode(SDL_FALSE);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
        if (!running || return_to_menu) break;

        const double now_sec=std::chrono::duration<double>(now.time_since_epoch()).count();
        Point spawn;
        if (network.take_spawn(spawn)) {
            surv_spawn_point = spawn;
            const Point start_pt = (survival_mode && surv_loaded_pose) ? surv_saved_feet : spawn;
            player.feet=start_pt; prev_feet=start_pt; player.velocity_y=0; local_vx=local_vy=local_vz=0.0; local_body_yaw=yaw; have_spawn=true;
        }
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
        if (survival_mode) {
            player.flying = false;
            brush_radius = 0;
        }
        const bool surv_modal_blocking = survival_mode && (surv_panel != SurvivalPanelMode::none || surv_state.stats.dead);
        const double vy_before_step = player.velocity_y;
        bool surv_jump_taken = false;
        if(!paused && !loading && !chat_active && !catalog_open && !surv_modal_blocking && network.connected()) {
            const Uint8* keys=SDL_GetKeyboardState(nullptr);
            const Uint32 mouse_mask=SDL_GetMouseState(nullptr,nullptr);
            double fwd = double(is_binding_down(ControlAction::move_forward,keys,mouse_mask)) - double(is_binding_down(ControlAction::move_back,keys,mouse_mask));
            double str = double(is_binding_down(ControlAction::move_right,keys,mouse_mask))   - double(is_binding_down(ControlAction::move_left,keys,mouse_mask));
            const double len = std::hypot(fwd, str);
            if(len > 1.0) { fwd /= len; str /= len; }
            const double move_mult = survival_mode ? surv_state.encumbrance_speed_scale() : 1.0;
            PlayerMoveInput mv{};
            mv.wish_dir_x = (std::sin(yaw) * fwd + std::cos(yaw) * str) * move_mult;
            mv.wish_dir_z = (std::cos(yaw) * fwd - std::sin(yaw) * str) * move_mult;
            mv.jump_pressed = jump_requested && (!survival_mode || (surv_state.stats.stamina >= 4.0 && move_mult > 0.05));
            mv.jump_held  = is_binding_down(ControlAction::jump,keys,mouse_mask) && (!survival_mode || move_mult > 0.05);
            mv.sneak_held = is_binding_down(ControlAction::sneak,keys,mouse_mask);
            const bool can_sprint = !survival_mode || (surv_state.stats.stamina > 8.0 && surv_state.total_carried_grams() <= 75000);
            mv.sprint_held = can_sprint && is_binding_down(ControlAction::sprint,keys,mouse_mask) && (fwd > 0.1 || player.flying || player.swimming);
            step_player_movement(player, mv, dt, solid_query, water_query);
            if (survival_mode && mv.jump_pressed && player.velocity_y > vy_before_step + 10.0) {
                surv_jump_taken = true;
            }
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
        if(!paused && !loading && !chat_active && !catalog_open && !surv_modal_blocking && network.connected() && camera_mode!=2) {
            selected = trace_scene(cache, visual_entities, eye, look(yaw, pitch), survival_mode ? 36.0 : 50.0, true);
        }

        // --- Survival Mode Vitals, Fall Impact & Physics-Evaluated Progressive Harvesting ---
        if (survival_mode && !paused && !loading && dt > 0.0) {
            const double sim_dt = std::min(dt, 0.1);
            if (surv_toast_timer > 0.0) surv_toast_timer = std::max(0.0, surv_toast_timer - sim_dt);
            surv_autosave_accum += sim_dt;
            if (surv_autosave_accum >= 18.0) {
                surv_autosave_accum = 0.0;
                save_survival_if_needed();
            }

            if (!surv_state.stats.dead) {
                const Vec3 eye_cell{
                    static_cast<std::int64_t>(std::floor(eye.x)),
                    static_cast<std::int64_t>(std::floor(eye.y)),
                    static_cast<std::int64_t>(std::floor(eye.z))
                };
                const bool head_underwater = water_query(eye_cell);
                const double worst_vy = std::min(surv_prev_airborne_vy, vy_before_step);
                double impact_vox_per_sec = 0.0;
                if (local_grounded && worst_vy < -10.0) {
                    impact_vox_per_sec = -worst_vy;
                    surv_prev_airborne_vy = 0.0;
                } else if (local_grounded || player.swimming) {
                    surv_prev_airborne_vy = 0.0;
                } else {
                    surv_prev_airborne_vy = std::min(surv_prev_airborne_vy, player.velocity_y);
                }

                const double hp_before = surv_state.stats.health;
                const double horiz_speed = std::hypot(local_vx, local_vz);
                const bool moving_horiz = horiz_speed > 2.5;
                const bool sprinting_move = player.sprinting && horiz_speed > 12.0;
                step_survival_vitals(surv_state, sim_dt, head_underwater, sprinting_move, moving_horiz,
                                     player.sneaking, player.swimming, surv_jump_taken, impact_vox_per_sec);
                if (surv_state.stats.health + 1.0 < hp_before) {
                    audio_engine.play_ui(WorldSoundEffect::ui_brush_step, 0.85f, 0.72f);
                }
                if (surv_state.stats.dead) {
                    surv_panel = SurvivalPanelMode::none;
                    SDL_SetRelativeMouseMode(SDL_FALSE);
                }
            }

            // Progressive harvesting on held LMB!
            if (!surv_modal_blocking && !chat_active && network.connected()) {
                const Uint8* keys_h = SDL_GetKeyboardState(nullptr);
                const Uint32 mouse_h = SDL_GetMouseState(nullptr, nullptr);
                const bool attack_held = is_binding_down(ControlAction::attack_break, keys_h, mouse_h);
                const std::uint64_t cur_ent_id = selected.entity ? selected.entity->id() : 0;
                const bool has_valid_hit = (selected.voxel != 0 && selected.voxel != 255);
                if (!attack_held || !has_valid_hit || !(selected.cell == surv_break_cell) || cur_ent_id != surv_break_entity_id) {
                    if (!has_valid_hit || !(selected.cell == surv_break_cell) || cur_ent_id != surv_break_entity_id) {
                        surv_break_progress = 0.0;
                        surv_break_cell = selected.cell;
                        surv_break_entity_id = cur_ent_id;
                    } else if (!attack_held && surv_break_progress > 0.0) {
                        surv_break_progress = std::max(0.0, surv_break_progress - sim_dt * 0.45);
                    }
                }
                if (attack_held && now_sec >= surv_next_swing_sec) {
                    const AudioVec3 ear_vec{eye.x, eye.y, eye.z};
                    if (!has_valid_hit) {
                        surv_last_swing_period = 0.34;
                        surv_next_swing_sec = now_sec + 0.34;
                        local_swing_until = now_sec + 0.28;
                        audio_director.on_empty_swing();
                    } else {
                        const auto& held_slot_before = surv_state.hotbar[static_cast<std::size_t>(std::clamp(hotbar_slot, 0, 8))];
                        ToolPhysicsProfile sw_prof = bare_hand_profile();
                        if (held_slot_before.kind == SurvivalSlotKind::voxel_object && !held_slot_before.object.empty()) {
                            sw_prof = analyze_voxel_object(held_slot_before.object);
                        } else if (held_slot_before.kind == SurvivalSlotKind::material_feed && held_slot_before.material != air) {
                            sw_prof = raw_material_chunk_profile(held_slot_before.material, surv_state.raw_grams(held_slot_before.material));
                        }
                        const double swing_period = std::clamp(1.0 / std::max(0.55, sw_prof.swing_rate_hz), 0.22, 1.35);

                        bool has_wood_core_neighbor = false;
                        if (!selected.entity) {
                            constexpr std::array<Vec3, 6> kDirs = {{{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}}};
                            for (const auto& d : kDirs) {
                                const Voxel nv = sample(cache, {selected.cell.x + d.x, selected.cell.y + d.y, selected.cell.z + d.z}, false);
                                const auto cat = survival_material_category(nv);
                                if (cat == MaterialCategory::timber || cat == MaterialCategory::bark_fiber) {
                                    has_wood_core_neighbor = true;
                                    break;
                                }
                            }
                        }
                        const StrikeOutcome sres = evaluate_voxel_strike(surv_state, hotbar_slot, selected.voxel, has_wood_core_neighbor);
                        surv_last_swing_period = swing_period;
                        surv_next_swing_sec = now_sec + swing_period;
                        local_swing_until = now_sec + std::min(0.36, swing_period * 0.88);
                        if (!sres.can_damage) {
                            if (!sres.hint_key.empty()) push_surv_toast(i18n.str(sres.hint_key));
                            audio_engine.play_ui(WorldSoundEffect::ui_brush_step, 0.72f, 0.68f);
                        } else {
                            surv_break_progress += sres.progress_added;
                            if (sres.tool_wore_out) {
                                push_surv_toast(i18n.str("surv.hint.tool_broke"));
                            }
                            if (surv_break_progress < 1.0) {
                                audio_engine.play_ui(WorldSoundEffect::ui_pick_block, 0.55f, 0.82f + 0.22f * float(std::min(1.0, surv_break_progress)));
                            } else {
                                surv_break_progress = 0.0;
                                const Voxel hit_mat = material_of(selected.voxel);
                                const auto hp = survival_harvest_props(hit_mat);
                                if (sres.stripped_bark) {
                                    // Strip outer bark off living trunk without felling the tree!
                                    const Voxel inner_wood = survival_debarked_wood(hit_mat);
                                    audio_director.on_block_break(cache, ear_vec, nullptr, selected.cell, selected.local, hit_mat, 0);
                                    if (selected.entity) {
                                        network.remove_entity(selected.entity->id(), selected.entity->revision(), selected.local, 0);
                                    } else if (inner_wood != air) {
                                        network.place(selected.cell, inner_wood, 0);
                                    } else {
                                        network.remove(selected.cell, 0);
                                    }
                                    surv_state.add_raw_grams(hit_mat, 220);
                                    push_surv_toast(i18n.str("surv.hint.stripped_bark"), 2.2);
                                } else {
                                    // Full voxel break -> exact gram conservation + natural finds!
                                    auto award_broken_voxel = [&](Voxel broken_m) {
                                        const Voxel bm = material_of(broken_m);
                                        if (bm == air || bm == water) return;
                                        surv_rng = surv_rng * 1664525u + 1013904223u;
                                        if (bm == gravel) {
                                            // Sifting gravel naturally yields solid river stone / slate flint cobbles!
                                            const Voxel cobble = ((surv_rng % 3u) == 0u) ? static_cast<Voxel>(slate) : static_cast<Voxel>(stone);
                                            surv_state.add_raw_grams(gravel, 1100);
                                            surv_state.add_raw_grams(cobble, 600);
                                            push_surv_toast(i18n.str("surv.hint.found_stone"), 2.4);
                                        } else if (survival_material_category(bm) == MaterialCategory::foliage) {
                                            surv_state.add_raw_grams(bm, survival_voxel_mass_grams(bm));
                                            Voxel d_wood = air;
                                            bool already_has_branch = false;
                                            for (const auto& s : surv_state.hotbar) if (s.kind == SurvivalSlotKind::voxel_object && is_wooden_branch_candidate(s.object, d_wood)) already_has_branch = true;
                                            for (const auto& s : surv_state.backpack) if (s.kind == SurvivalSlotKind::voxel_object && is_wooden_branch_candidate(s.object, d_wood)) already_has_branch = true;
                                            if (!already_has_branch || (surv_rng % 100u) < 38u) {
                                                Voxel branch_wood = oak_wood, branch_bark = oak_bark;
                                                if (bm == spruce_leaves) { branch_wood = spruce_wood; branch_bark = spruce_bark; }
                                                else if (bm == pine_leaves) { branch_wood = pine_wood; branch_bark = pine_bark; }
                                                else if (bm == birch_leaves) { branch_wood = birch_wood; branch_bark = birch_bark; }
                                                else if (bm == willow_leaves) { branch_wood = willow_wood; branch_bark = willow_bark; }
                                                else if (bm == acacia_leaves) { branch_wood = acacia_wood; branch_bark = acacia_bark; }
                                                else if (bm == jungle_leaves) { branch_wood = jungle_wood; branch_bark = jungle_bark; }
                                                else if (bm == maple_leaves) { branch_wood = maple_wood; branch_bark = maple_bark; }
                                                else if (bm == cherry_leaves) { branch_wood = cherry_wood; branch_bark = cherry_bark; }
                                                else if (bm == redwood_leaves) { branch_wood = redwood_wood; branch_bark = redwood_bark; }
                                                if (surv_state.give_item(make_voxel_object_item(make_natural_branch_object(branch_wood, branch_bark)))) {
                                                    push_surv_toast(i18n.str("surv.hint.found_branch"), 2.6);
                                                }
                                            }
                                        } else {
                                            surv_state.add_raw_grams(bm, survival_voxel_mass_grams(bm));
                                        }
                                    };

                                    const int r_dig = (selected.entity == nullptr &&
                                                       (hp.category == MaterialCategory::loose_soil || hp.category == MaterialCategory::foliage))
                                                    ? std::min(1, sres.break_radius)
                                                    : 0;
                                    if (r_dig > 0) {
                                        for (int dz = -r_dig; dz <= r_dig; ++dz) {
                                            for (int dy = -r_dig; dy <= r_dig; ++dy) {
                                                for (int dx = -r_dig; dx <= r_dig; ++dx) {
                                                    if (dx * dx + dy * dy + dz * dz > r_dig * r_dig) continue;
                                                    const Vec3 p{selected.cell.x + dx, selected.cell.y + dy, selected.cell.z + dz};
                                                    const Voxel nv = sample(cache, p, false);
                                                    if (nv != air && nv != water && survival_harvest_props(nv).hardness <= hp.hardness + 0.6) {
                                                        award_broken_voxel(nv);
                                                        network.remove(p, 0);
                                                    }
                                                }
                                            }
                                        }
                                        audio_director.on_block_break(cache, ear_vec, nullptr, selected.cell, selected.local, hit_mat, r_dig);
                                    } else {
                                        award_broken_voxel(hit_mat);
                                        audio_director.on_block_break(cache, ear_vec, selected.entity, selected.cell, selected.local, hit_mat, 0);
                                        if (selected.entity) {
                                            network.remove_entity(selected.entity->id(), selected.entity->revision(), selected.local, 0);
                                        } else {
                                            network.remove(selected.cell, 0);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        const double lhspeed_cur = std::hypot(local_vx, local_vz);
        static double local_bob_weight = 0.0;
        static double dynamic_fov_offset = 0.0;
        if(!paused && !loading && dt>0) {
            const double sim_dt=std::min(dt,0.1);
            const double target_bob = (settings.view_bobbing && local_grounded && !player.flying && !player.swimming && lhspeed_cur > 1.2)
                ? std::clamp(lhspeed_cur / 44.0, 0.0, 1.25) : 0.0;
            local_bob_weight += (target_bob - local_bob_weight) * (1.0 - std::exp(-10.0 * sim_dt));

            double target_fov_add = 0.0;
            if (settings.dynamic_fov) {
                if (player.flying) {
                    target_fov_add = 5.5 + std::clamp(lhspeed_cur / 110.0, 0.0, 1.0) * 8.5;
                } else if (player.sprinting && lhspeed_cur > 18.0) {
                    target_fov_add = 9.5;
                } else if (player.sneaking) {
                    target_fov_add = -2.5;
                }
            }
            dynamic_fov_offset += (target_fov_add - dynamic_fov_offset) * (1.0 - std::exp(-9.0 * sim_dt));
        } else if (!settings.view_bobbing) {
            local_bob_weight = 0.0;
        }
        const double effective_fov_deg = std::clamp(double(settings.fov_degrees) + (settings.dynamic_fov ? dynamic_fov_offset : 0.0), 28.0, 122.0);
        const double eff_fov_y_slope = std::tan(effective_fov_deg * (3.14159265358979323846 / 360.0));

        const double local_swing_prog=(local_swing_until>now_sec)?(1.0-(local_swing_until-now_sec)/0.30):0.0;
        const AvatarPose self_pose=evaluate_avatar_kinematics(
            self_id,Point{player.feet.x,smooth_feet_y,player.feet.z},yaw,pitch,
            lhspeed_cur,local_vy,
            local_grounded,local_walk_phase,local_swing_prog,local_body_yaw,std::min(dt,0.1),true,
            player.sneaking,player.swimming,local_swim_blend
        );

        Vector render_eye=eye;
        double render_yaw=yaw, render_pitch=pitch;
        if(camera_mode==0 && settings.view_bobbing && local_bob_weight>0.005) {
            const double bob_v = -std::abs(std::cos(local_walk_phase)) * 0.36 * local_bob_weight;
            const double bob_h = std::sin(local_walk_phase) * 0.24 * local_bob_weight;
            render_eye.x += std::cos(yaw) * bob_h;
            render_eye.y += bob_v;
            render_eye.z -= std::sin(yaw) * bob_h;
        }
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
            gl_scene->set_cloud_mode(settings.cloud_mode);
            gl_scene->set_fov_degrees(effective_fov_deg);
            gl_scene->set_lighting_quality(settings.lighting_quality);
            gl_scene->set_no_sharp_cubes(settings.no_sharp_cubes);
            gl_scene->set_dynamic_leaves(settings.dynamic_leaves);
            gl_scene->set_fog_enabled(settings.fog_enabled);
            gl_scene->set_fancy_sky(settings.fancy_sky);
            gl_scene->set_star_density(settings.star_density);
            gl_scene->set_entity_shadow_mode(settings.entity_shadows);
            gl_scene->set_color_grading(settings.brightness_pct, settings.contrast_pct);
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

        // Live logical mouse coordinates for Pause/Settings/Catalog/Survival hover highlights
        int ui_mx = -1, ui_my = -1;
        if (paused || catalog_open || surv_modal_blocking) {
            int win_mx = 0, win_my = 0;
            SDL_GetMouseState(&win_mx, &win_my);
            float lx = 0.f, ly = 0.f;
            SDL_RenderWindowToLogical(renderer, win_mx, win_my, &lx, &ly);
            ui_mx = int(lx); ui_my = int(ly);
        }

        if(!loading) {
            if(settings.vignette) {
                draw_gameplay_vignette(renderer);
            }
            // --- 3D-Projected Floating Player Nameplates above Remote Avatars ---
            if(!others.empty() && !social_players.empty()) {
                const Vector cam_f=look(render_yaw,render_pitch);
                const Vector cam_r{std::cos(render_yaw),0.0,-std::sin(render_yaw)};
                const Vector cam_u{-std::sin(render_yaw)*std::sin(render_pitch),std::cos(render_pitch),-std::cos(render_yaw)*std::sin(render_pitch)};
                int out_dw = ui_w, out_dh = ui_h;
                SDL_GetRendererOutputSize(renderer, &out_dw, &out_dh);
                const double aspect = (out_dw > 0 && out_dh > 0) ? std::clamp(double(out_dw) / double(out_dh), 0.5, 4.5) : (double(ui_w) / double(ui_h));
                for(const auto& rp:others) {
                    auto sit=std::find_if(social_players.begin(),social_players.end(),[&](const SocialPlayer& sp){return sp.id==rp.id;});
                    const std::string nick=(sit!=social_players.end() && !sit->nickname.empty())?sit->nickname:("P"+std::to_string(rp.id));
                    const Vector tag_pos{rp.position.x,rp.position.y+19.8,rp.position.z};
                    const Vector rel{tag_pos.x-render_eye.x,tag_pos.y-render_eye.y,tag_pos.z-render_eye.z};
                    const double cz=rel.x*cam_f.x+rel.y*cam_f.y+rel.z*cam_f.z;
                    if(cz<=0.35 || cz>640.0)continue;
                    const double cx=rel.x*cam_r.x+rel.y*cam_r.y+rel.z*cam_r.z;
                    const double cy=rel.x*cam_u.x+rel.y*cam_u.y+rel.z*cam_u.z;
                    const double ndc_x=cx/(cz*aspect*eff_fov_y_slope);
                    const double ndc_y=cy/(cz*eff_fov_y_slope);
                    if(std::abs(ndc_x)>1.12 || std::abs(ndc_y)>1.12)continue;
                    const double dist3d=std::sqrt(rel.x*rel.x+rel.y*rel.y+rel.z*rel.z);
                    bool occluded=false;
                    if(dist3d>1.0) {
                        const Vector ray_d{rel.x/dist3d,rel.y/dist3d,rel.z/dist3d};
                        const auto los=trace_scene(cache,visual_entities,render_eye,ray_d,dist3d,true);
                        if(los.voxel && los.dist+1.8<dist3d)occluded=true;
                    }
                    if(occluded && dist3d>240.0)continue;
                    const int sx=static_cast<int>(std::lround((ndc_x*0.5+0.5)*double(ui_w)));
                    const int sy=static_cast<int>(std::lround((0.5-ndc_y*0.5)*double(ui_h)));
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
                rect(renderer, ui_w - 8 - ww, 8, ww, 20, {12, 24, 30, 195});
                rect_outline(renderer, ui_w - 8 - ww, 8, ww, 20, {245, 196, 102, 180});
                text_centered(renderer, ui_w - 8 - ww, ww, 14, warn_txt, 1, {255, 224, 162, 255});
            }

            // --- Clean Minimalist HUD: Compact Crosshair + 9-Slot Block Hotbar (+ Survival HUD/Hand/Modals) ---
            if (!paused) {
                const bool cyr_lang = is_cyrillic_lang(i18n.code());
                if (survival_mode && camera_mode == 0 && !surv_modal_blocking) {
                    const double swing_rem = std::max(0.0, surv_next_swing_sec - now_sec);
                    draw_first_person_survival_hand(renderer, ui_w, ui_h, material_atlas, surv_state,
                                                    hotbar_slot, local_walk_phase, swing_rem, surv_last_swing_period);
                }

                if (!catalog_open && !surv_modal_blocking) {
                    draw_hud_crosshair(renderer, has_target, selected.entity != nullptr);
                }

                if (survival_mode && !surv_modal_blocking) {
                    std::string world_prompt;
                    if (has_target) {
                        if (selected.entity && !selected.entity->cells().empty()) {
                            const Vec3 lmin = selected.entity->local_min(), lmax = selected.entity->local_max();
                            if ((lmax.x - lmin.x + 1) <= 12 && (lmax.y - lmin.y + 1) <= 12 && (lmax.z - lmin.z + 1) <= 12) {
                                world_prompt = i18n.str("surv.prompt.pickup");
                            }
                        } else if (!selected.entity && selected.normal.y > 0.5) {
                            auto samp_p = [&](Vec3 p) { return sample(cache, p, false); };
                            if (inspect_world_container(samp_p, selected.cell).valid) {
                                world_prompt = i18n.str("surv.prompt.container");
                            } else if (inspect_world_workstation(samp_p, selected.cell).valid) {
                                world_prompt = i18n.str("surv.prompt.workbench");
                            }
                        }
                    }
                    draw_survival_hud(renderer, ui_w, ui_h, i18n, surv_state, cyr_lang,
                                      surv_break_progress, has_target ? selected.voxel : static_cast<Voxel>(air),
                                      world_prompt, surv_toast_msg, surv_toast_timer);
                }

                // Centered 9-slot hotbar at bottom of screen
                constexpr int slot_w = 40, slot_step = 42;
                constexpr int bar_w = 9 * slot_step + 6;
                const int bar_x = (ui_w - bar_w) / 2;
                const int bar_y = ui_h - 54;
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
                    if (survival_mode) {
                        draw_survival_slot_contents(renderer, sx, sy, slot_w, 40, material_atlas,
                                                    surv_state.hotbar[std::size_t(si)], surv_state, sel, cyr_lang);
                    } else {
                        draw_voxel_iso_icon(renderer, float(sx + 20), float(sy + 23), sel ? 11.2f : 9.8f,
                                            material_atlas, hotbar_slots[std::size_t(si)]);
                    }
                    text_shadowed(renderer, sx + 3, sy + 3, kSlotDigits[std::size_t(si)], 1,
                                  sel ? SDL_Color{255, 238, 132, 255} : SDL_Color{146, 182, 172, 195});
                }

                // Subtle brush badge next to hotbar when sphere brush > R0 (or flight indicator)
                if (!survival_mode && (brush_radius > 0 || player.flying)) {
                    std::string badge;
                    if (brush_radius > 0) badge = "R" + std::to_string(brush_radius);
                    if (player.flying) badge += (badge.empty() ? "FLY" : " FLY");
                    const int bw = std::max(38, measure_ui_text_width(badge, 1) + 14);
                    rect(renderer, bar_x + bar_w + 6, bar_y + 13, bw, 20, {12, 26, 32, 200});
                    rect_outline(renderer, bar_x + bar_w + 6, bar_y + 13, bw, 20,
                                 player.flying ? SDL_Color{122, 218, 252, 195} : SDL_Color{116, 218, 168, 190});
                    text_centered(renderer, bar_x + bar_w + 6, bw, bar_y + 19, badge, 1, {222, 248, 236, 255});
                }

                // Fading active block / item name above hotbar on slot switch
                if (hotbar_label_timer > 0.01 && !catalog_open && !surv_modal_blocking) {
                    const std::string item_name = survival_mode
                        ? describe_survival_item_short(i18n, surv_state.hotbar[static_cast<std::size_t>(hotbar_slot)], surv_state, cyr_lang)
                        : i18n.block_name(hotbar_slots[static_cast<std::size_t>(hotbar_slot)]);
                    if (!item_name.empty()) {
                        const double a_f = std::clamp(hotbar_label_timer / 0.6, 0.0, 1.0);
                        const Uint8 a_u = static_cast<Uint8>(std::lround(245.0 * a_f));
                        const Uint8 bg_u = static_cast<Uint8>(std::lround(155.0 * a_f));
                        const int nw = measure_ui_text_width(item_name, 1) + 16;
                        rect(renderer, (ui_w - nw) / 2, bar_y - 22, nw, 17, {8, 18, 24, bg_u});
                        text_centered(renderer, (ui_w - nw) / 2, nw, bar_y - 17, item_name, 1, {242, 252, 246, a_u});
                    }
                }

                if (survival_mode && surv_modal_blocking) {
                    draw_survival_modal_panel(renderer, ui_w, ui_h, ui_ox, ui_oy, ui_mx, ui_my,
                                              i18n, material_atlas, surv_state, surv_panel, surv_raw_scroll,
                                              surv_wb, surv_last_wb_hit, surv_open_container_anchor,
                                              surv_open_container_liters, hotbar_slot, cyr_lang);
                }

                // Dynamic Creative Selection Catalog (9x7 scrollable grid supporting up to 4095 voxel IDs!)
                if (catalog_open) {
                    const int total_mats = std::max(int(max_material), int(runtime_max_material()));
                    const int total_rows = std::max(7, (total_mats + 8) / 9);
                    const int max_scroll_row = std::max(0, total_rows - 7);
                    catalog_scroll_row = std::clamp(catalog_scroll_row, 0, max_scroll_row);
                    vgrad_rect(renderer, 0, 0, ui_w, ui_h - 60, {4, 10, 15, 148}, {6, 16, 20, 176});
                    ui_panel(renderer, ui_ox + 220, ui_oy + 32, 520, 440);
                    const std::string cat_hdr = (max_scroll_row > 0)
                        ? (i18n.str("catalog.title") + " (" + std::to_string(total_mats) + ")")
                        : i18n.str("catalog.title");
                    text_centered(renderer, ui_ox + 240, 480, ui_oy + 46, cat_hdr, 2, {234, 248, 238, 255});
                    Voxel hovered_mat = air;
                    for (int vis_idx = 0; vis_idx < 63; ++vis_idx) {
                        const int col = vis_idx % 9, row = vis_idx / 9;
                        const int idx = (catalog_scroll_row + row) * 9 + col;
                        if (idx >= total_mats) continue;
                        const int cx = ui_ox + 246 + col * 52;
                        const int cy = ui_oy + 78 + row * 44;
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
                    if (max_scroll_row > 0) {
                        ui_button(renderer, ui_ox + 714, ui_oy + 78, 20, 34, "^", 1,
                                  catalog_scroll_row > 0 ? UiBtnStyle::secondary : UiBtnStyle::locked,
                                  pt_in_rect(ui_mx, ui_my, ui_ox + 714, ui_oy + 78, 20, 34));
                        ui_button(renderer, ui_ox + 714, ui_oy + 348, 20, 34, "V", 1,
                                  catalog_scroll_row < max_scroll_row ? UiBtnStyle::secondary : UiBtnStyle::locked,
                                  pt_in_rect(ui_mx, ui_my, ui_ox + 714, ui_oy + 348, 20, 34));
                        const int track_y = ui_oy + 116, track_h = 228;
                        rect(renderer, ui_ox + 721, track_y, 6, track_h, {12, 24, 30, 220});
                        const int thumb_h = std::max(20, track_h * 7 / total_rows);
                        const int thumb_y = track_y + (track_h - thumb_h) * catalog_scroll_row / max_scroll_row;
                        rect(renderer, ui_ox + 720, thumb_y, 8, thumb_h, {122, 224, 176, 235});
                    }
                    const std::string hover_lbl = (hovered_mat != air)
                        ? (i18n.block_name(hovered_mat) + "  (#" + std::to_string(unsigned(hovered_mat)) + ")")
                        : i18n.block_name(hotbar_slots[static_cast<std::size_t>(hotbar_slot)]);
                    text_centered(renderer, ui_ox + 240, 480, ui_oy + 398, hover_lbl, 2, {182, 244, 208, 255});
                    text_centered(renderer, ui_ox + 232, 496, ui_oy + 434, i18n.str("catalog.hint"), 1, {172, 208, 192, 240});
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

            const int chat_base_y = ui_h - 116;
            if(chat_alpha > 0.01 && !social_messages.empty()) {
                auto start=social_messages.size()>6?social_messages.size()-6:0;
                const int msg_rows = static_cast<int>(social_messages.size() - start);
                const int box_h = 14 + msg_rows * 14;
                ui_panel(renderer, 10, chat_base_y - box_h, 430, box_h,
                         {10, 22, 28, scale_chat_a(198)},
                         {7, 15, 20, scale_chat_a(212)},
                         {78, 152, 128, scale_chat_a(105)});
                for(std::size_t i=start;i<social_messages.size();++i) {
                    text_fit(renderer, 20, chat_base_y - box_h + 7 + int(i-start)*14, 410,
                             social_messages[i].nickname + ": " + social_messages[i].text, 1,
                             {232, 246, 236, scale_chat_a(255)});
                }
            }
            if(chat_alpha > 0.01 && !chat_notice.empty()) {
                text_shadowed(renderer, 18, chat_base_y + 22, chat_notice, 1, {255, 192, 168, scale_chat_a(255)});
            }
            if(chat_active) {
                ui_button(renderer, 10, chat_base_y + 6, 440, 28, "> " + chat_input + "_", 1, UiBtnStyle::input, false, true);
            }
            if(show_players) {
                ui_panel(renderer, ui_ox + 180, ui_oy + 56, 600, 382, {14, 30, 38, 238}, {9, 19, 26, 246}, {108, 204, 166, 155});
                text_fit(renderer, ui_ox + 202, ui_oy + 70, 556, i18n.str("hud.players_header") + " (" + std::to_string(social_players.size()) + ")", 2, {168, 242, 202, 255});
                hgrad_rect(renderer, ui_ox + 200, ui_oy + 94, 560, 1, {118, 216, 174, 155}, {118, 216, 174, 20});
                if(social_status!=1) text_fit(renderer, ui_ox + 202, ui_oy + 106, 556, social_status==0?i18n.str("hud.no_player_list"):i18n.str("hud.connecting"), 1, {255, 194, 172, 255});
                if(!social_notice.empty()) text_fit(renderer, ui_ox + 202, ui_oy + 418, 556, translate_status_label(i18n,social_notice), 1, {255, 194, 172, 255});
                for(std::size_t i=0;i<social_players.size() && i<32;++i) {
                    const auto& p=social_players[i];
                    const int px=ui_ox+200+int(i/16)*284, py=ui_oy+104+int(i%16)*19;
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
            const int max_dbg_col_w = std::max(220, ui_w / 2 - 14);
            auto draw_dbg_left=[&](int row, const std::string& line, SDL_Color col={232,240,236,255}) {
                if(line.empty()) return;
                const int ly = 6 + row * 12;
                const int lw = std::min(max_dbg_col_w + 6, measure_ui_text_width(line, 1) + 6);
                rect(renderer, 4, ly - 2, lw, 11, {12, 16, 20, 148});
                text_fit(renderer, 7, ly, max_dbg_col_w, line, 1, col);
            };
            auto draw_dbg_right=[&](int row, const std::string& line, SDL_Color col={232,240,236,255}) {
                if(line.empty()) return;
                const int ly = 6 + row * 12;
                const int tw = std::min(max_dbg_col_w, measure_ui_text_width(line, 1));
                rect(renderer, ui_w - 4 - tw - 6, ly - 2, tw + 6, 11, {12, 16, 20, 148});
                text_fit(renderer, ui_w - 7 - tw, ly, tw + 2, line, 1, col);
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
            draw_dbg_left(0, "VOXGIE 0.0.8 (" + std::to_string(int(std::lround(fps))) + " FPS, " + fmt1(frame_ms) + " MS, SCENE " + fmt1(render_ms) + " MS)", {172, 244, 204, 255});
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
            ui_panel(renderer, ui_ox + 200, ui_oy + 146, 560, 248);
            text_centered(renderer, ui_ox + 216, 528, ui_oy + 172, i18n.str("loading.title"), 4, {166, 244, 200, 255});
            text_centered(renderer, ui_ox + 216, 528, ui_oy + 234, i18n.str(have_spawn ? "loading.nearby_chunks" : "loading.connecting"), 2, {226, 244, 232, 255});
            text_centered(renderer, ui_ox + 216, 528, ui_oy + 272, i18n.str("loading.chunks") + " " + std::to_string(loading_count) + " / " + std::to_string(loading_total), 2, {194, 232, 210, 255});
            rect(renderer, ui_ox + 263, ui_oy + 308, 434, 20, {10, 20, 25, 245});
            rect_outline(renderer, ui_ox + 263, ui_oy + 308, 434, 20, {68, 118, 108, 215});
            if(loading_total > 0 && loading_count > 0) {
                const int bar_w = std::clamp(430 * loading_count / loading_total, 0, 430);
                hgrad_rect(renderer, ui_ox + 265, ui_oy + 310, bar_w, 16, {64, 158, 116, 255}, {144, 242, 188, 255});
            }
            text_centered(renderer, ui_ox + 216, 528, ui_oy + 352, i18n.str("loading.status") + " " + localized_status + "  /  " + i18n.str("loading.esc_cancel"), 1, {174, 208, 192, 255});
        }
        if(paused && !loading) {
            vgrad_rect(renderer, 0, 0, ui_w, ui_h, {4, 10, 15, 178}, {6, 16, 20, 206});
            if (!draw_unified_options(ui_mx, ui_my)) {
                const int ox = ui_ox, oy = ui_oy;
                ui_panel(renderer, ox + 220, oy + 110, 520, 308);
                text_centered(renderer, ox + 240, 480, oy + 124, "VOXGIE", 2, {126, 214, 172, 225});
                text_centered(renderer, ox + 240, 480, oy + 146, i18n.str("pause.title"), 2, {238, 250, 242, 255});
                hgrad_rect(renderer, ox + 280, oy + 172, 200, 1, {96, 188, 148, 0}, {132, 228, 182, 145});
                hgrad_rect(renderer, ox + 480, oy + 172, 200, 1, {132, 228, 182, 145}, {96, 188, 148, 0});

                // [1.1] Return to Game
                ui_button(renderer, ox + 250, oy + 184, 460, 40, i18n.str("pause.return_to_game"), 2, UiBtnStyle::primary,
                          pt_in_rect(ui_mx, ui_my, ox + 250, oy + 184, 460, 40));

                // [2.1] Achievements (LOCKED) | [2.2] Statistics (LOCKED)
                ui_button(renderer, ox + 250, oy + 232, 224, 40, i18n.str("pause.achievements"), 1, UiBtnStyle::locked, false, false);
                ui_button(renderer, ox + 486, oy + 232, 224, 40, i18n.str("pause.statistics"),   1, UiBtnStyle::locked, false, false);

                // [3.1] Settings | [3.2] Open to LAN
                ui_button(renderer, ox + 250, oy + 280, 224, 40, i18n.str("pause.settings_btn"), 2, UiBtnStyle::secondary,
                          pt_in_rect(ui_mx, ui_my, ox + 250, oy + 280, 224, 40));
                if (!external) {
                    const UiBtnStyle lan_style = (lan.status == 1) ? UiBtnStyle::accent
                                               : lan_confirm       ? UiBtnStyle::danger
                                                                   : UiBtnStyle::secondary;
                    ui_button(renderer, ox + 486, oy + 280, 224, 40,
                              i18n.str(lan.status == 1 ? "pause.close_lan" : lan_confirm ? "pause.confirm_lan" : "pause.open_lan"),
                              1, lan_style, pt_in_rect(ui_mx, ui_my, ox + 486, oy + 280, 224, 40), lan.status == 1);
                } else {
                    ui_button(renderer, ox + 486, oy + 280, 224, 40, i18n.str("pause.open_lan"), 1, UiBtnStyle::locked, false, false);
                }

                // [4.1] Save and Quit
                ui_button(renderer, ox + 250, oy + 328, 460, 40, i18n.str("pause.save_and_quit"), 2, UiBtnStyle::danger,
                          pt_in_rect(ui_mx, ui_my, ox + 250, oy + 328, 460, 40));

                if (!external) {
                    text_centered(renderer, ox + 240, 480, oy + 384,
                                  i18n.str(lan.status == -1 ? "pause.lan_busy" : lan.status == 1 ? "pause.lan_open_info" : "pause.lan_warn"),
                                  1, (lan.status == 1) ? SDL_Color{164, 232, 255, 255} : SDL_Color{255, 194, 170, 255});
                } else {
                    text_centered(renderer, ox + 240, 480, oy + 384, i18n.str("pause.esc_hint"), 1, {180, 212, 196, 255});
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
               (experimental_smoke && (!paused || !graphics || !experimental || exp_stage!=5 || !settings.lod_distant_x2 || !settings.no_sharp_cubes)) ||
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
        if (!settings.vsync && settings.fps_cap > 0) {
            const auto target_end = now + std::chrono::duration_cast<Clock::duration>(
                std::chrono::duration<double>(1.0 / double(settings.fps_cap)));
            const auto cur_t = Clock::now();
            if (cur_t < target_end) {
                const auto rem_ms = std::chrono::duration_cast<std::chrono::milliseconds>(target_end - cur_t).count();
                if (rem_ms > 1) SDL_Delay(static_cast<Uint32>(rem_ms - 1));
                while (Clock::now() < target_end) std::this_thread::yield();
            }
        } else {
            SDL_Delay(paused || loading ? 1 : 0);
        }
    }
    if (survival_mode) {
        if (!surv_wb.working.empty()) {
            disassemble_workbench_object_to_grams(surv_state, surv_wb.working);
        }
        save_survival_if_needed();
    }
    }
    server_running=false;
    if (local_server.joinable()) local_server.join();
    if (return_to_menu && running) {
        SDL_SetRelativeMouseMode(SDL_FALSE);
        SDL_StopTextInput();
        if (gl_scene) {
            gl_scene.reset();
            auto candidate=std::make_unique<GLScene>(win,512u*1024u*1024u,true,1024);
            if(candidate->init()) {
                candidate->configure_auto_vram_budgets(SDL_GetSystemRAM());
                candidate->reload_material_atlas(material_atlas);
                candidate->set_no_sharp_cubes(settings.no_sharp_cubes);
                candidate->set_dynamic_leaves(settings.dynamic_leaves);
                candidate->set_fog_enabled(settings.fog_enabled);
                candidate->set_fancy_sky(settings.fancy_sky);
                candidate->set_star_density(settings.star_density);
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
