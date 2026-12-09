#pragma once
#include "voxgie/world.hpp"
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace voxgie {

// Acoustic material families covering all 37 VoxGie voxel materials with
// per-block physical density/stiffness modifiers.
enum class AcousticMaterial : std::uint8_t {
    turf = 0,          // grass, moss
    soil,              // dirt, podzol, peat
    sand,              // dry quartz sand
    gravel,            // loose river gravel & pebbles
    stone,             // stone, limestone, sandstone, granite, basalt
    slate_ceramic,     // slate, terracotta
    wet_mud,           // clay, silt
    wood_bark,         // oak/spruce/pine/birch/maple bark (living trunks)
    wood_timber,       // oak/spruce/pine/birch/maple wood (dense timber)
    foliage,           // oak/birch/maple leaves & spruce/pine needles
    snow,              // crisp frost snow
    ice,               // dense glacial/lake ice
    glass_lamp,        // thick glass RGB lamps
    water_liquid,      // rivers, lakes, pools
    count
};

inline constexpr std::size_t acoustic_material_count =
    static_cast<std::size_t>(AcousticMaterial::count);

struct MaterialAcousticProps {
    AcousticMaterial family = AcousticMaterial::stone;
    float pitch_scale = 1.0f;      // per-block density/modulus shift (e.g. basalt vs sandstone, birch vs oak)
    float damping_scale = 1.0f;    // internal viscoelastic loss multiplier
    float brightness = 1.0f;       // high-frequency surface micro-roughness
    bool coniferous = false;       // pine/spruce needles vs broadleaf foliage
};

MaterialAcousticProps classify_voxel_acoustics(Voxel v) noexcept;

enum class MaterialSoundAction : std::uint8_t {
    footstep_walk = 0,
    footstep_sprint,
    footstep_sneak,
    jump_takeoff,
    land_light,
    land_heavy,
    dig_hit,
    block_break,
    block_place,
    debris_cascade,
    count
};

inline constexpr std::size_t material_sound_action_count =
    static_cast<std::size_t>(MaterialSoundAction::count);

enum class WorldSoundEffect : std::uint8_t {
    water_enter_small = 0,
    water_enter_medium,
    water_enter_heavy,
    water_exit,
    water_swim_surface,
    water_swim_underwater,
    water_submerge,
    water_emerge,
    water_flow_place,

    physics_tree_crack_fall,
    physics_rock_fracture,
    physics_ice_crack,
    physics_wood_impact,
    physics_rock_impact,
    physics_canopy_crush,
    physics_water_impact,
    physics_scrape_roll,
    physics_air_whoosh,
    physics_grain_slide,

    player_cloth_rustle,
    player_arm_swing,
    player_flight_toggle,

    ui_hover,
    ui_click,
    ui_back,
    ui_slider_tick,
    ui_hotbar_select,
    ui_catalog_open,
    ui_catalog_close,
    ui_pick_block,
    ui_brush_step,
    ui_chat_message,
    ui_world_enter,

    ambience_bird_call,
    ambience_woodpecker,
    ambience_cricket,
    ambience_cave_drip,
    count
};

inline constexpr std::size_t world_sound_effect_count =
    static_cast<std::size_t>(WorldSoundEffect::count);

enum class AmbienceLoop : std::uint8_t {
    wind_valley = 0,
    wind_ridge,
    forest_leaves,
    brook_water,
    cave_air,
    underwater,
    count
};

inline constexpr std::size_t ambience_loop_count =
    static_cast<std::size_t>(AmbienceLoop::count);

// Official debut soundtrack album — composed during the Pre-Alpha era of VoxGie.
inline constexpr const char* kSoundtrackAlbumTitle = "VoxGie - Volume 0: Pre-Alpha (Sketches Before the Horizon)";

enum class MusicTrack : std::uint8_t {
    pre_alpha_overture = 0, // 01. "Zero Point (Pre-Alpha Overture)"  — Main menu & dawn (Bb Lydian)
    wooden_hearth,          // 02. "Warmth of Timber & Rain"          — Main menu, cabin & rain (Db Major 3/4)
    morning_meadows,        // 03. "Morning Dew on Silent Hills"      — Sunlit meadows & hills (F Lydian 4/4)
    birch_breeze,           // 04. "Sunbeams Through Birch Leaves"    — Woodlands & groves (A Major 4/4)
    ripples_on_water,       // 05. "Ripples on Still Water"           — Rivers, lakes & shores (Eb Major 6/4)
    amber_sandstone,        // 06. "Amber Wind Over Sandstone"        — Canyons, dunes & warm wind (D Mixolydian 4/4)
    starlight_valley,       // 07. "Drifting Beneath Quiet Stars"     — Twilight & starry night I (E Major / C#m9 4/4)
    lunar_lanterns,         // 08. "Lanterns on Sleeping Water"       — Quiet moonlit night II (Ab Major / Fm9 3/4)
    crystal_caverns,        // 09. "Echoes in Deep Stone"             — Underground caverns I (A Dorian 6/8)
    ancient_depths,         // 10. "Glowworms in Basalt Vaults"       — Deep stone & basalt vaults II (C Dorian 4/4)
    snowfall_peaks,         // 11. "Where Clouds Touch the Pines"     — Snowy peaks & ridges I (G Major / Em 4/4)
    aurora_glacier,         // 12. "Aurora Over Frozen Pines"         — Glaciers, frost & high sky II (D Major / Bm 6/8)
    count
};

inline constexpr std::size_t music_track_count =
    static_cast<std::size_t>(MusicTrack::count);

const char* music_track_slug(MusicTrack track) noexcept;
const char* music_track_filename(MusicTrack track) noexcept; // e.g. "01_pre_alpha_overture.wav"
const char* music_track_title(MusicTrack track) noexcept;

enum class ReverbPreset : std::uint8_t {
    open_air = 0,
    forest,
    canyon_valley,
    stone_cavern,
    ice_cavern,
    underwater
};

struct AudioVec3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

struct AudioListenerState {
    AudioVec3 position{};
    AudioVec3 velocity{};
    AudioVec3 forward{0.0, 0.0, 1.0};
    AudioVec3 up{0.0, 1.0, 0.0};
    AudioVec3 right{1.0, 0.0, 0.0};
    bool underwater = false;
};

struct AudioEnvironmentState {
    float sky_openness = 1.0f;        // 0 = deep underground, 1 = open sky
    float cave_enclosure = 0.0f;      // 0 = open, 1 = enclosed stone/ice room
    float stone_wall_ratio = 0.0f;    // fraction of nearby solid surfaces that are stone/rock
    float ice_wall_ratio = 0.0f;      // fraction of nearby solid surfaces that are ice/snow
    float wood_foliage_ratio = 0.0f;  // nearby forest canopy / trunks density (0..1)
    float conifer_ratio = 0.0f;       // fraction of foliage that is spruce/pine needles
    float water_proximity = 0.0f;     // nearby river/lake surface presence (0..1)
    AudioVec3 foliage_dir{0.0, 0.3, 0.0}; // dominant direction of nearby leaves relative to listener
    AudioVec3 water_dir{0.0, -0.2, 0.0};  // dominant direction of nearby water relative to listener
    float altitude_m = 8.0f;          // player altitude in meters (voxel / 10)
    float wind_exposure = 0.35f;      // 0 = sheltered indoors/cave, 1 = exposed ridge/peak
    float day_factor = 1.0f;          // 0 = midnight, 1 = noon
    float temperature = 0.55f;        // 0 = freezing glacier/tundra, 1 = arid desert
    float humidity = 0.55f;           // 0 = bone-dry desert, 1 = lush wetland/forest
    float player_air_speed = 0.0f;    // voxel/s speed for aerodynamic wind rush in ears
    bool volcanic_depths = false;     // basalt_depths underground rumble
    bool in_main_menu = false;        // true on title/menu screens (plays menu music, mutes world ambience)
    ReverbPreset reverb = ReverbPreset::open_air;
};

struct AudioVolumeSettings {
    float master = 1.0f;    // 0..1
    float world = 1.0f;     // voxel break/place, water flow, 6-DOF debris physics
    float ambience = 0.85f; // wind, forest rustle, rivers, caves, birds/crickets
    float ui = 0.85f;       // tactile menu/HUD clicks
    float music = 0.85f;    // peaceful ambient soundtrack
    float players = 1.0f;   // player footsteps, jumps, landings, swimming & foley
};

struct SoundPlayParams {
    AudioVec3 position{};
    bool spatial = true;         // false = head-locked stereo (UI / self stereo)
    float gain = 1.0f;           // linear gain multiplier
    float pitch = 1.0f;          // playback rate multiplier (0.5 .. 2.0)
    float occlusion = 0.0f;      // 0 = clear line of sight, 1 = fully behind thick rock wall
    float ref_distance = 18.0f;  // distance in voxels where attenuation begins (~1.8 m)
    float max_distance = 650.0f; // audible cutoff in voxels (~65 m; larger for rockfalls/trees!)
    float reverb_send = 1.0f;    // multiplier on environmental reverb send
};

// Decoded mono/stereo 48 kHz float32 clip (synthesized or loaded from external WAV).
struct AudioClip {
    std::vector<float> samples; // mono (channels==1) or interleaved L/R (channels==2) at 48 kHz
    int channels = 1;
    float peak = 0.0f;
    float rms = 0.0f;

    std::size_t frame_count() const noexcept {
        return channels > 0 ? (samples.size() / static_cast<std::size_t>(channels)) : 0;
    }
};

// Self-contained RIFF/WAVE loader (supports 8/16/24/32-bit PCM & 32-bit IEEE float,
// arbitrary sample rate resampled via 4-point Hermite to 48000 Hz).
bool load_wav_file_48k(const std::filesystem::path& path, AudioClip& out) noexcept;

class AudioEngine {
public:
    static constexpr int kSampleRate = 48000;
    static constexpr std::size_t kMaxVoices = 64;

    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    // Loads the default .wav sound bank from assets_dir/sounds (materials/, effects/, ambience/)
    // and overlays any custom .wav overrides from pack_dir/sounds.
    void init(const std::filesystem::path& assets_dir = {},
              const std::filesystem::path& pack_dir = {});

    // Reloads custom .wav overrides from pack_dir/sounds when switching resource packs.
    void reload_overrides(const std::filesystem::path& assets_dir,
                          const std::filesystem::path& pack_dir);

    bool initialized() const noexcept;

    void set_volumes(const AudioVolumeSettings& volumes) noexcept;
    AudioVolumeSettings volumes() const noexcept;

    void set_paused(bool paused) noexcept;
    bool paused() const noexcept;

    void update_listener(const AudioListenerState& listener) noexcept;
    void update_environment(const AudioEnvironmentState& env) noexcept;

    // Trigger material-specific physical sound (automatically maps all 37 Voxel IDs
    // to their acoustic family + per-block density/stiffness pitch & brightness!).
    void play_voxel_action(Voxel material,
                           MaterialSoundAction action,
                           const SoundPlayParams& params);

    // Trigger material family sound directly.
    void play_material_action(AcousticMaterial family,
                              MaterialSoundAction action,
                              const SoundPlayParams& params);

    // Trigger special world / water / 6-DOF physics / UI sound.
    void play_effect(WorldSoundEffect effect,
                     const SoundPlayParams& params);

    // Convenience non-spatial UI trigger.
    void play_ui(WorldSoundEffect ui_effect, float gain = 1.0f, float pitch = 1.0f);

    // Music playback control & offline studio renderer (for tests & WAV soundtrack export).
    void trigger_music_track(MusicTrack track);
    bool is_music_playing() const noexcept;
    MusicTrack current_music_track() const noexcept;
    static AudioClip render_music_track_offline(MusicTrack track, float max_seconds = 0.0f);

    // Real-time lock-free stereo render callback (interleaved L, R float32 in [-1, 1]).
    // Safe to call from SDL_AudioCallback or unit tests with zero heap allocations.
    void mix_stereo(float* out_interleaved_lr, std::size_t frames) noexcept;

    // Diagnostic & test inspection helpers.
    std::size_t active_voice_count() const noexcept;
    std::size_t total_clips_generated() const noexcept;
    std::size_t music_tracks_in_bank() const noexcept;
    std::size_t external_wav_overrides_loaded() const noexcept;
    const AudioClip* inspect_material_clip(AcousticMaterial family,
                                           MaterialSoundAction action,
                                           std::size_t variation = 0) const noexcept;
    const AudioClip* inspect_effect_clip(WorldSoundEffect effect,
                                         std::size_t variation = 0) const noexcept;
    const AudioClip* inspect_ambience_loop(AmbienceLoop loop) const noexcept;
    std::filesystem::path inspect_music_track_path(MusicTrack track) const;
    bool has_music_pack_override(MusicTrack track) const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace voxgie
