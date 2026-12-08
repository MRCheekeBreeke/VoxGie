#include "voxgie/audio.hpp"
#include "audio_dsp.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

namespace voxgie {

MaterialAcousticProps classify_voxel_acoustics(Voxel v) noexcept {
    switch (material_of(v)) {
        case grass:         return {AcousticMaterial::turf,          1.00f, 1.00f, 1.00f, false};
        case moss:          return {AcousticMaterial::turf,          0.88f, 1.15f, 0.82f, false};

        case dirt:          return {AcousticMaterial::soil,          1.00f, 1.00f, 1.00f, false};
        case podzol:        return {AcousticMaterial::soil,          1.06f, 0.95f, 1.10f, true};
        case peat:          return {AcousticMaterial::soil,          0.84f, 1.22f, 0.78f, false};

        case sand:          return {AcousticMaterial::sand,          1.00f, 1.00f, 1.05f, false};
        case gravel:        return {AcousticMaterial::gravel,        1.00f, 1.00f, 1.08f, false};

        case stone:         return {AcousticMaterial::stone,         1.00f, 1.00f, 1.00f, false};
        case limestone:     return {AcousticMaterial::stone,         1.08f, 0.94f, 1.06f, false};
        case sandstone:     return {AcousticMaterial::stone,         0.92f, 1.12f, 0.92f, false};
        case granite:       return {AcousticMaterial::stone,         1.13f, 0.88f, 1.12f, false};
        case basalt:        return {AcousticMaterial::stone,         0.85f, 0.96f, 0.94f, false};

        case slate:         return {AcousticMaterial::slate_ceramic, 0.96f, 0.92f, 1.08f, false};
        case terracotta:    return {AcousticMaterial::slate_ceramic, 1.08f, 0.88f, 1.12f, false};

        case clay:          return {AcousticMaterial::wet_mud,       0.94f, 1.08f, 0.88f, false};
        case silt:          return {AcousticMaterial::wet_mud,       1.08f, 1.00f, 0.95f, false};

        case oak_bark:      return {AcousticMaterial::wood_bark,     1.00f, 1.00f, 1.00f, false};
        case spruce_bark:   return {AcousticMaterial::wood_bark,     0.93f, 1.06f, 0.95f, true};
        case pine_bark:     return {AcousticMaterial::wood_bark,     0.91f, 1.08f, 0.96f, true};
        case birch_bark:    return {AcousticMaterial::wood_bark,     1.11f, 0.92f, 1.08f, false};
        case maple_bark:    return {AcousticMaterial::wood_bark,     1.05f, 0.95f, 1.04f, false};

        case oak_wood:      return {AcousticMaterial::wood_timber,   1.00f, 1.00f, 1.00f, false};
        case spruce_wood:   return {AcousticMaterial::wood_timber,   0.94f, 1.05f, 0.96f, true};
        case pine_wood:     return {AcousticMaterial::wood_timber,   0.92f, 1.06f, 0.96f, true};
        case birch_wood:    return {AcousticMaterial::wood_timber,   1.09f, 0.93f, 1.06f, false};
        case maple_wood:    return {AcousticMaterial::wood_timber,   1.06f, 0.92f, 1.05f, false};

        case oak_leaves:    return {AcousticMaterial::foliage,       1.00f, 1.00f, 1.00f, false};
        case birch_leaves:  return {AcousticMaterial::foliage,       1.08f, 0.96f, 1.06f, false};
        case maple_leaves:  return {AcousticMaterial::foliage,       0.96f, 1.02f, 0.98f, false};
        case spruce_leaves: return {AcousticMaterial::foliage,       1.16f, 0.92f, 1.15f, true};
        case pine_leaves:   return {AcousticMaterial::foliage,       1.20f, 0.90f, 1.18f, true};

        case snow:          return {AcousticMaterial::snow,          1.00f, 1.00f, 1.05f, false};
        case ice:           return {AcousticMaterial::ice,           1.00f, 1.00f, 1.15f, false};

        case red_lamp:      return {AcousticMaterial::glass_lamp,    0.97f, 1.00f, 1.10f, false};
        case green_lamp:    return {AcousticMaterial::glass_lamp,    1.00f, 1.00f, 1.10f, false};
        case blue_lamp:     return {AcousticMaterial::glass_lamp,    1.04f, 1.00f, 1.12f, false};

        case water:         return {AcousticMaterial::water_liquid,  1.00f, 1.00f, 1.00f, false};
        default:            return {AcousticMaterial::stone,         1.00f, 1.00f, 1.00f, false};
    }
}

namespace {

void compute_clip_metrics(AudioClip& clip) noexcept {
    float peak = 0.0f;
    double sum_sq = 0.0;
    for (float s : clip.samples) {
        const float a = std::abs(s);
        if (a > peak) peak = a;
        sum_sq += static_cast<double>(s) * static_cast<double>(s);
    }
    clip.peak = peak;
    clip.rms = clip.samples.empty()
        ? 0.0f
        : static_cast<float>(std::sqrt(sum_sq / static_cast<double>(clip.samples.size())));
}

std::uint16_t read_le16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(p[0] | (std::uint16_t(p[1]) << 8));
}

std::uint32_t read_le32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

// 4-point 3rd-order Hermite resampling interpolation
float hermite4(float frac, float ym1, float y0, float y1, float y2) noexcept {
    const float c0 = y0;
    const float c1 = 0.5f * (y1 - ym1);
    const float c2 = ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
    const float c3 = 0.5f * (y2 - ym1) + 1.5f * (y0 - y1);
    return ((c3 * frac + c2) * frac + c1) * frac + c0;
}

} // namespace

bool load_wav_file_48k(const std::filesystem::path& path, AudioClip& out) noexcept {
    try {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in) return false;
        const auto sz_pos = in.tellg();
        if (sz_pos < 44 || sz_pos > 32 * 1024 * 1024) return false;
        const std::size_t file_size = static_cast<std::size_t>(sz_pos);
        std::vector<std::uint8_t> bytes(file_size);
        in.seekg(0, std::ios::beg);
        if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(file_size))) {
            return false;
        }

        if (std::memcmp(bytes.data(), "RIFF", 4) != 0 ||
            std::memcmp(bytes.data() + 8, "WAVE", 4) != 0) {
            return false;
        }

        std::uint16_t format_tag = 0;
        std::uint16_t num_channels = 0;
        std::uint32_t sample_rate = 0;
        std::uint16_t bits_per_sample = 0;
        const std::uint8_t* data_ptr = nullptr;
        std::size_t data_bytes = 0;

        std::size_t off = 12;
        while (off + 8 <= file_size) {
            const std::uint8_t* hdr = bytes.data() + off;
            const std::uint32_t chunk_sz = read_le32(hdr + 4);
            off += 8;
            if (off + chunk_sz > file_size) break;

            if (std::memcmp(hdr, "fmt ", 4) == 0 && chunk_sz >= 16) {
                format_tag = read_le16(bytes.data() + off);
                num_channels = read_le16(bytes.data() + off + 2);
                sample_rate = read_le32(bytes.data() + off + 4);
                bits_per_sample = read_le16(bytes.data() + off + 14);
                if (format_tag == 0xFFFEu && chunk_sz >= 40) {
                    format_tag = read_le16(bytes.data() + off + 24);
                }
            } else if (std::memcmp(hdr, "data", 4) == 0) {
                data_ptr = bytes.data() + off;
                data_bytes = chunk_sz;
            }
            off += chunk_sz + (chunk_sz & 1u);
        }

        if (!data_ptr || data_bytes == 0 || num_channels == 0 || num_channels > 8 ||
            sample_rate < 4000 || sample_rate > 192000) {
            return false;
        }
        const bool is_pcm = (format_tag == 1) &&
            (bits_per_sample == 8 || bits_per_sample == 16 || bits_per_sample == 24 || bits_per_sample == 32);
        const bool is_f32 = (format_tag == 3) && (bits_per_sample == 32);
        if (!is_pcm && !is_f32) return false;

        const std::size_t bytes_per_sample = bits_per_sample / 8u;
        const std::size_t frame_stride = bytes_per_sample * num_channels;
        const std::size_t src_frames = data_bytes / frame_stride;
        if (src_frames < 4) return false;

        // Decode to mono float32 (spatialization happens in 3D engine; stereo UI clips stay clean)
        std::vector<float> mono(src_frames, 0.0f);
        const float ch_norm = 1.0f / static_cast<float>(num_channels);
        for (std::size_t f = 0; f < src_frames; ++f) {
            float sum = 0.0f;
            for (std::uint16_t c = 0; c < num_channels; ++c) {
                const std::uint8_t* sp = data_ptr + f * frame_stride + c * bytes_per_sample;
                float v = 0.0f;
                if (is_f32) {
                    std::memcpy(&v, sp, sizeof(float));
                } else if (bits_per_sample == 8) {
                    v = (static_cast<int>(sp[0]) - 128) * (1.0f / 128.0f);
                } else if (bits_per_sample == 16) {
                    const auto s16 = static_cast<std::int16_t>(read_le16(sp));
                    v = static_cast<float>(s16) * (1.0f / 32768.0f);
                } else if (bits_per_sample == 24) {
                    std::int32_t s24 = static_cast<std::int32_t>(sp[0]) |
                                       (static_cast<std::int32_t>(sp[1]) << 8) |
                                       (static_cast<std::int32_t>(sp[2]) << 16);
                    if (s24 & 0x800000) s24 |= ~0xFFFFFF;
                    v = static_cast<float>(s24) * (1.0f / 8388608.0f);
                } else if (bits_per_sample == 32) {
                    const auto s32 = static_cast<std::int32_t>(read_le32(sp));
                    v = static_cast<float>(static_cast<double>(s32) * (1.0 / 2147483648.0));
                }
                if (!std::isfinite(v)) v = 0.0f;
                sum += std::clamp(v, -1.0f, 1.0f);
            }
            mono[f] = sum * ch_norm;
        }

        AudioClip decoded;
        decoded.channels = 1;
        if (sample_rate == static_cast<std::uint32_t>(AudioEngine::kSampleRate)) {
            decoded.samples = std::move(mono);
        } else {
            const double ratio = static_cast<double>(sample_rate) / static_cast<double>(AudioEngine::kSampleRate);
            const std::size_t dst_frames = std::max<std::size_t>(
                4, static_cast<std::size_t>(std::llround(static_cast<double>(src_frames) / ratio)));
            decoded.samples.resize(dst_frames);
            auto at_clamped = [&](long long idx) noexcept -> float {
                if (idx < 0) return mono.front();
                if (static_cast<std::size_t>(idx) >= mono.size()) return mono.back();
                return mono[static_cast<std::size_t>(idx)];
            };
            for (std::size_t d = 0; d < dst_frames; ++d) {
                const double src_pos = static_cast<double>(d) * ratio;
                const auto i0 = static_cast<long long>(std::floor(src_pos));
                const float frac = static_cast<float>(src_pos - static_cast<double>(i0));
                decoded.samples[d] = std::clamp(
                    hermite4(frac, at_clamped(i0 - 1), at_clamped(i0), at_clamped(i0 + 1), at_clamped(i0 + 2)),
                    -1.0f, 1.0f);
            }
        }
        compute_clip_metrics(decoded);
        out = std::move(decoded);
        return true;
    } catch (...) {
        return false;
    }
}

#include "audio_synth_materials.inc"
#include "audio_synth_world.inc"

namespace {

constexpr std::size_t variations_for_material_action(MaterialSoundAction act) noexcept {
    switch (act) {
        case MaterialSoundAction::footstep_walk:   return 8;
        case MaterialSoundAction::footstep_sprint: return 6;
        case MaterialSoundAction::footstep_sneak:  return 6;
        case MaterialSoundAction::jump_takeoff:    return 4;
        case MaterialSoundAction::land_light:      return 4;
        case MaterialSoundAction::land_heavy:      return 4;
        case MaterialSoundAction::dig_hit:         return 6;
        case MaterialSoundAction::block_break:     return 5;
        case MaterialSoundAction::block_place:     return 5;
        case MaterialSoundAction::debris_cascade:  return 4;
        default:                                   return 4;
    }
}

constexpr std::size_t variations_for_effect(WorldSoundEffect eff) noexcept {
    switch (eff) {
        case WorldSoundEffect::water_enter_small:
        case WorldSoundEffect::water_enter_medium:
        case WorldSoundEffect::water_enter_heavy:
        case WorldSoundEffect::water_swim_surface:
            return 4;
        case WorldSoundEffect::water_exit:
        case WorldSoundEffect::water_swim_underwater:
        case WorldSoundEffect::water_submerge:
        case WorldSoundEffect::water_emerge:
        case WorldSoundEffect::water_flow_place:
        case WorldSoundEffect::physics_tree_crack_fall:
        case WorldSoundEffect::physics_rock_fracture:
        case WorldSoundEffect::physics_ice_crack:
        case WorldSoundEffect::physics_wood_impact:
        case WorldSoundEffect::physics_rock_impact:
        case WorldSoundEffect::physics_canopy_crush:
        case WorldSoundEffect::physics_water_impact:
        case WorldSoundEffect::physics_scrape_roll:
        case WorldSoundEffect::physics_air_whoosh:
        case WorldSoundEffect::physics_grain_slide:
        case WorldSoundEffect::player_cloth_rustle:
        case WorldSoundEffect::player_arm_swing:
            return 3;
        default:
            return 2;
    }
}

const char* material_family_slug(AcousticMaterial fam) noexcept {
    switch (fam) {
        case AcousticMaterial::turf:          return "turf";
        case AcousticMaterial::soil:          return "soil";
        case AcousticMaterial::sand:          return "sand";
        case AcousticMaterial::gravel:        return "gravel";
        case AcousticMaterial::stone:         return "stone";
        case AcousticMaterial::slate_ceramic: return "slate";
        case AcousticMaterial::wet_mud:       return "mud";
        case AcousticMaterial::wood_bark:     return "bark";
        case AcousticMaterial::wood_timber:   return "wood";
        case AcousticMaterial::foliage:       return "foliage";
        case AcousticMaterial::snow:          return "snow";
        case AcousticMaterial::ice:           return "ice";
        case AcousticMaterial::glass_lamp:    return "glass";
        case AcousticMaterial::water_liquid:  return "water";
        default:                              return "stone";
    }
}

const char* material_action_slug(MaterialSoundAction act) noexcept {
    switch (act) {
        case MaterialSoundAction::footstep_walk:   return "step";
        case MaterialSoundAction::footstep_sprint: return "sprint";
        case MaterialSoundAction::footstep_sneak:  return "sneak";
        case MaterialSoundAction::jump_takeoff:    return "jump";
        case MaterialSoundAction::land_light:      return "land";
        case MaterialSoundAction::land_heavy:      return "land_heavy";
        case MaterialSoundAction::dig_hit:         return "hit";
        case MaterialSoundAction::block_break:     return "break";
        case MaterialSoundAction::block_place:     return "place";
        case MaterialSoundAction::debris_cascade:  return "debris";
        default:                                   return "step";
    }
}

const char* world_effect_slug(WorldSoundEffect eff) noexcept {
    switch (eff) {
        case WorldSoundEffect::water_enter_small:     return "water_enter_small";
        case WorldSoundEffect::water_enter_medium:    return "water_enter_medium";
        case WorldSoundEffect::water_enter_heavy:     return "water_enter_heavy";
        case WorldSoundEffect::water_exit:            return "water_exit";
        case WorldSoundEffect::water_swim_surface:    return "water_swim_surface";
        case WorldSoundEffect::water_swim_underwater: return "water_swim_underwater";
        case WorldSoundEffect::water_submerge:        return "water_submerge";
        case WorldSoundEffect::water_emerge:          return "water_emerge";
        case WorldSoundEffect::water_flow_place:      return "water_flow";
        case WorldSoundEffect::physics_tree_crack_fall: return "tree_crack_fall";
        case WorldSoundEffect::physics_rock_fracture: return "rock_fracture";
        case WorldSoundEffect::physics_ice_crack:     return "ice_crack";
        case WorldSoundEffect::physics_wood_impact:   return "wood_impact";
        case WorldSoundEffect::physics_rock_impact:   return "rock_impact";
        case WorldSoundEffect::physics_canopy_crush:  return "canopy_crush";
        case WorldSoundEffect::physics_water_impact:  return "water_impact";
        case WorldSoundEffect::physics_scrape_roll:   return "scrape_roll";
        case WorldSoundEffect::physics_air_whoosh:    return "air_whoosh";
        case WorldSoundEffect::physics_grain_slide:   return "grain_slide";
        case WorldSoundEffect::player_cloth_rustle:   return "cloth_rustle";
        case WorldSoundEffect::player_arm_swing:      return "arm_swing";
        case WorldSoundEffect::player_flight_toggle:  return "flight_toggle";
        case WorldSoundEffect::ui_hover:              return "ui_hover";
        case WorldSoundEffect::ui_click:              return "ui_click";
        case WorldSoundEffect::ui_back:               return "ui_back";
        case WorldSoundEffect::ui_slider_tick:        return "ui_slider_tick";
        case WorldSoundEffect::ui_hotbar_select:      return "ui_hotbar_select";
        case WorldSoundEffect::ui_catalog_open:       return "ui_catalog_open";
        case WorldSoundEffect::ui_catalog_close:      return "ui_catalog_close";
        case WorldSoundEffect::ui_pick_block:         return "ui_pick_block";
        case WorldSoundEffect::ui_brush_step:         return "ui_brush_step";
        case WorldSoundEffect::ui_chat_message:       return "ui_chat_message";
        case WorldSoundEffect::ui_world_enter:        return "ui_world_enter";
        default:                                      return "effect";
    }
}

struct SoundBank {
    std::array<std::array<std::vector<AudioClip>, material_sound_action_count>, acoustic_material_count> material_clips{};
    std::array<std::vector<AudioClip>, world_sound_effect_count> effect_clips{};
    std::size_t total_clips = 0;
    std::size_t wav_overrides = 0;
};

enum class VoiceCategory : std::uint8_t {
    world = 0,
    ui = 1
};

struct QueuedVoiceCmd {
    const AudioClip* clip = nullptr;
    SoundPlayParams params{};
    VoiceCategory category = VoiceCategory::world;
    float brightness = 1.0f;
};

struct ActiveVoice {
    bool active = false;
    const AudioClip* clip = nullptr;
    double cursor = 0.0;
    double rate = 1.0;
    VoiceCategory category = VoiceCategory::world;
    SoundPlayParams params{};
    float brightness = 1.0f;

    // Smoothed spatial DSP state per voice (zero zipper noise when turning camera!)
    float cur_gain_l = 0.0f;
    float cur_gain_r = 0.0f;
    float cur_rev_send = 0.0f;
    float cur_itd_l = 0.0f;
    float cur_itd_r = 0.0f;
    bool gains_initialized = false;

    dsp::OnePoleLP air_occ_lp_{};
    dsp::OnePoleLP head_shadow_l_{};
    dsp::OnePoleLP head_shadow_r_{};
    dsp::DelayLine<96> itd_delay_{};

    void reset_dsp() noexcept {
        gains_initialized = false;
        air_occ_lp_.reset();
        head_shadow_l_.reset();
        head_shadow_r_.reset();
        itd_delay_.reset();
    }
};

} // namespace

struct AudioEngine::Impl {
    std::shared_ptr<SoundBank> base_bank_;   // Pure synthesized procedural bank (immutable once built)
    std::shared_ptr<const SoundBank> active_bank_; // Base bank + optional resourcepack .wav overrides
    mutable std::mutex bank_mutex_;

    std::atomic<bool> initialized_{false};
    std::atomic<bool> paused_{false};

    // Lock-protected command transfer from game thread to audio callback thread (zero allocations!)
    mutable std::mutex cmd_mutex_;
    std::array<QueuedVoiceCmd, 256> cmd_queue_{};
    std::size_t cmd_count_ = 0;

    AudioVolumeSettings volumes_{};
    AudioListenerState listener_{};
    AudioEnvironmentState env_{};

    // Anti-machine-gun non-repeating variation history (game thread)
    dsp::Rng trigger_rng_{0x70FC1EAA98765432ULL};
    std::array<std::array<std::uint8_t, material_sound_action_count>, acoustic_material_count> last_mat_var_{};
    std::array<std::uint8_t, world_sound_effect_count> last_eff_var_{};

    // Audio render thread state (touched ONLY inside mix_stereo!)
    std::array<ActiveVoice, AudioEngine::kMaxVoices> voices_{};
    std::shared_ptr<const SoundBank> render_bank_keepalive_;
    RealtimeAmbienceSynth ambience_synth_{};
    dsp::FdnStereoReverb fdn_reverb_{};
    dsp::Biquad underwater_lp_l_{}, underwater_lp_r_{};
    float underwater_mix_ = 0.0f;
    dsp::DcBlocker master_dc_l_{}, master_dc_r_{};
    float limiter_env_ = 0.0f;
    std::atomic<std::size_t> active_voices_stat_{0};

    Impl() {
        underwater_lp_l_.set_lowpass(470.0f, 0.92f);
        underwater_lp_r_.set_lowpass(470.0f, 0.92f);
    }

    void build_procedural_bank() {
        auto bank = std::make_shared<SoundBank>();

        struct SynthJob {
            bool is_material = true;
            std::size_t a = 0;
            std::size_t b = 0;
            std::size_t v = 0;
            std::uint64_t seed = 0;
        };
        std::vector<SynthJob> jobs;
        jobs.reserve(640);

        for (std::size_t m = 0; m < acoustic_material_count; ++m) {
            for (std::size_t act = 0; act < material_sound_action_count; ++act) {
                const auto n_var = variations_for_material_action(static_cast<MaterialSoundAction>(act));
                bank->material_clips[m][act].resize(n_var);
                for (std::size_t v = 0; v < n_var; ++v) {
                    const std::uint64_t raw_seed =
                        0x9E3779B97F4A7C15ULL ^
                        (std::uint64_t(m + 1) * 0xBF58476D1CE4E5B9ULL) ^
                        (std::uint64_t(act + 1) * 0x94D049BB133111EBULL) ^
                        (std::uint64_t(v + 1) * 0xD6E8FEB86659FD93ULL);
                    // Encode deterministic left/right foot parity into bit 7 for natural gait alternation
                    const std::uint64_t seed = (raw_seed & ~(1ULL << 7)) | ((std::uint64_t(v) & 1ULL) << 7);
                    jobs.push_back({true, m, act, v, seed});
                }
            }
        }

        for (std::size_t e = 0; e < world_sound_effect_count; ++e) {
            const auto n_var = variations_for_effect(static_cast<WorldSoundEffect>(e));
            bank->effect_clips[e].resize(n_var);
            for (std::size_t v = 0; v < n_var; ++v) {
                const std::uint64_t seed =
                    0x243F6A8885A308D3ULL ^
                    (std::uint64_t(e + 1) * 0xBF58476D1CE4E5B9ULL) ^
                    (std::uint64_t(v + 1) * 0x94D049BB133111EBULL);
                jobs.push_back({false, e, 0, v, seed});
            }
        }

        const unsigned hw = std::max(1u, std::min(8u, std::thread::hardware_concurrency()));
        std::atomic<std::size_t> next_job{0};
        auto worker_fn = [&]() {
            for (;;) {
                const std::size_t idx = next_job.fetch_add(1, std::memory_order_relaxed);
                if (idx >= jobs.size()) break;
                const auto& job = jobs[idx];
                if (job.is_material) {
                    auto clip = synthesize_material_variation(
                        static_cast<AcousticMaterial>(job.a),
                        static_cast<MaterialSoundAction>(job.b),
                        job.seed);
                    compute_clip_metrics(clip);
                    bank->material_clips[job.a][job.b][job.v] = std::move(clip);
                } else {
                    auto clip = synthesize_effect_variation(
                        static_cast<WorldSoundEffect>(job.a),
                        job.seed);
                    compute_clip_metrics(clip);
                    bank->effect_clips[job.a][job.v] = std::move(clip);
                }
            }
        };

        std::vector<std::thread> pool;
        pool.reserve(hw > 1 ? hw - 1 : 0);
        for (unsigned t = 1; t < hw; ++t) pool.emplace_back(worker_fn);
        worker_fn();
        for (auto& th : pool) th.join();

        bank->total_clips = jobs.size();
        base_bank_ = std::move(bank);
    }

    void apply_wav_overrides(const std::filesystem::path& assets_dir,
                             const std::filesystem::path& pack_dir) {
        if (!base_bank_) return;
        auto merged = std::make_shared<SoundBank>(*base_bank_);
        merged->wav_overrides = 0;

        auto scan_root = [&](const std::filesystem::path& root) {
            if (root.empty()) return;
            const std::filesystem::path snd_dir = root / "sounds";
            std::error_code ec;
            if (!std::filesystem::exists(snd_dir, ec)) return;

            for (std::size_t m = 0; m < acoustic_material_count; ++m) {
                const std::string m_slug = material_family_slug(static_cast<AcousticMaterial>(m));
                for (std::size_t act = 0; act < material_sound_action_count; ++act) {
                    const std::string a_slug = material_action_slug(static_cast<MaterialSoundAction>(act));
                    auto& vec = merged->material_clips[m][act];
                    std::vector<AudioClip> custom;
                    // Support sounds/materials/<family>_<action>.wav or _1.wav .. _8.wav
                    const auto single = snd_dir / "materials" / (m_slug + "_" + a_slug + ".wav");
                    AudioClip loaded;
                    if (std::filesystem::exists(single, ec) && load_wav_file_48k(single, loaded)) {
                        custom.push_back(std::move(loaded));
                    }
                    for (int k = 1; k <= 8; ++k) {
                        const auto numbered = snd_dir / "materials" /
                            (m_slug + "_" + a_slug + "_" + std::to_string(k) + ".wav");
                        AudioClip lk;
                        if (std::filesystem::exists(numbered, ec) && load_wav_file_48k(numbered, lk)) {
                            custom.push_back(std::move(lk));
                        }
                    }
                    if (!custom.empty()) {
                        merged->wav_overrides += custom.size();
                        vec = std::move(custom);
                    }
                }
            }

            for (std::size_t e = 0; e < world_sound_effect_count; ++e) {
                const std::string e_slug = world_effect_slug(static_cast<WorldSoundEffect>(e));
                auto& vec = merged->effect_clips[e];
                std::vector<AudioClip> custom;
                const auto single = snd_dir / "effects" / (e_slug + ".wav");
                AudioClip loaded;
                if (std::filesystem::exists(single, ec) && load_wav_file_48k(single, loaded)) {
                    custom.push_back(std::move(loaded));
                }
                for (int k = 1; k <= 8; ++k) {
                    const auto numbered = snd_dir / "effects" /
                        (e_slug + "_" + std::to_string(k) + ".wav");
                    AudioClip lk;
                    if (std::filesystem::exists(numbered, ec) && load_wav_file_48k(numbered, lk)) {
                        custom.push_back(std::move(lk));
                    }
                }
                if (!custom.empty()) {
                    merged->wav_overrides += custom.size();
                    vec = std::move(custom);
                }
            }
        };

        scan_root(assets_dir);
        scan_root(pack_dir);

        std::size_t count = 0;
        for (const auto& fam : merged->material_clips) {
            for (const auto& act : fam) count += act.size();
        }
        for (const auto& eff : merged->effect_clips) count += eff.size();
        merged->total_clips = count;

        std::lock_guard lock(bank_mutex_);
        active_bank_ = std::move(merged);
    }

    void enqueue_clip(const AudioClip* clip,
                      const SoundPlayParams& params,
                      VoiceCategory cat,
                      float brightness) {
        if (!clip || clip->samples.empty() || params.gain <= 0.0002f) return;
        std::lock_guard lock(cmd_mutex_);
        if (cmd_count_ < cmd_queue_.size()) {
            cmd_queue_[cmd_count_++] = QueuedVoiceCmd{clip, params, cat, brightness};
        }
    }
};

AudioEngine::AudioEngine() : impl_(std::make_unique<Impl>()) {}
AudioEngine::~AudioEngine() = default;

void AudioEngine::init(const std::filesystem::path& assets_dir,
                       const std::filesystem::path& pack_dir) {
    if (!impl_->base_bank_) {
        impl_->build_procedural_bank();
    }
    impl_->apply_wav_overrides(assets_dir, pack_dir);
    impl_->initialized_.store(true, std::memory_order_release);
}

void AudioEngine::reload_overrides(const std::filesystem::path& assets_dir,
                                   const std::filesystem::path& pack_dir) {
    if (!impl_->base_bank_) return;
    impl_->apply_wav_overrides(assets_dir, pack_dir);
}

bool AudioEngine::initialized() const noexcept {
    return impl_->initialized_.load(std::memory_order_acquire);
}

void AudioEngine::set_volumes(const AudioVolumeSettings& volumes) noexcept {
    std::lock_guard lock(impl_->cmd_mutex_);
    impl_->volumes_.master   = std::clamp(volumes.master,   0.0f, 1.5f);
    impl_->volumes_.world    = std::clamp(volumes.world,    0.0f, 1.5f);
    impl_->volumes_.ambience = std::clamp(volumes.ambience, 0.0f, 1.5f);
    impl_->volumes_.ui       = std::clamp(volumes.ui,       0.0f, 1.5f);
}

AudioVolumeSettings AudioEngine::volumes() const noexcept {
    std::lock_guard lock(impl_->cmd_mutex_);
    return impl_->volumes_;
}

void AudioEngine::set_paused(bool paused) noexcept {
    impl_->paused_.store(paused, std::memory_order_release);
}

bool AudioEngine::paused() const noexcept {
    return impl_->paused_.load(std::memory_order_acquire);
}

void AudioEngine::update_listener(const AudioListenerState& listener) noexcept {
    std::lock_guard lock(impl_->cmd_mutex_);
    impl_->listener_ = listener;
}

void AudioEngine::update_environment(const AudioEnvironmentState& env) noexcept {
    std::lock_guard lock(impl_->cmd_mutex_);
    impl_->env_ = env;
}

void AudioEngine::play_voxel_action(Voxel material,
                                    MaterialSoundAction action,
                                    const SoundPlayParams& params) {
    const MaterialAcousticProps props = classify_voxel_acoustics(material);
    SoundPlayParams adjusted = params;
    adjusted.pitch = std::clamp(params.pitch * props.pitch_scale, 0.45f, 2.25f);
    play_material_action(props.family, action, adjusted);
}

void AudioEngine::play_material_action(AcousticMaterial family,
                                       MaterialSoundAction action,
                                       const SoundPlayParams& params) {
    if (!initialized()) return;
    std::shared_ptr<const SoundBank> bank;
    {
        std::lock_guard lock(impl_->bank_mutex_);
        bank = impl_->active_bank_;
    }
    if (!bank) return;

    const auto m_idx = static_cast<std::size_t>(family);
    const auto a_idx = static_cast<std::size_t>(action);
    if (m_idx >= acoustic_material_count || a_idx >= material_sound_action_count) return;
    const auto& vars = bank->material_clips[m_idx][a_idx];
    if (vars.empty()) return;

    std::size_t pick = 0;
    float micro_pitch = 1.0f;
    float micro_gain = 1.0f;
    {
        std::lock_guard lock(impl_->cmd_mutex_);
        if (vars.size() > 1) {
            const std::size_t prev = impl_->last_mat_var_[m_idx][a_idx] % vars.size();
            const bool is_gait = (action == MaterialSoundAction::footstep_walk ||
                                  action == MaterialSoundAction::footstep_sprint ||
                                  action == MaterialSoundAction::footstep_sneak);
            if (is_gait && vars.size() >= 4 && (vars.size() % 2 == 0)) {
                // Alternate left/right foot parity (even <-> odd) while varying among that foot's clips!
                const std::size_t half = vars.size() / 2;
                const std::size_t next_parity = 1u - (prev & 1u);
                const std::size_t k = static_cast<std::size_t>(impl_->trigger_rng_.next_u64() % half);
                pick = k * 2 + next_parity;
            } else {
                const std::size_t step = 1 + static_cast<std::size_t>(impl_->trigger_rng_.next_u64() % (vars.size() - 1));
                pick = (prev + step) % vars.size();
            }
            impl_->last_mat_var_[m_idx][a_idx] = static_cast<std::uint8_t>(pick);
        }
        micro_pitch = impl_->trigger_rng_.range(0.965f, 1.035f);
        micro_gain  = impl_->trigger_rng_.range(0.92f, 1.06f);
    }

    SoundPlayParams p = params;
    p.pitch = std::clamp(p.pitch * micro_pitch, 0.45f, 2.25f);
    p.gain  = std::clamp(p.gain * micro_gain, 0.0f, 3.0f);
    impl_->enqueue_clip(&vars[pick], p, VoiceCategory::world, 1.0f);
}

void AudioEngine::play_effect(WorldSoundEffect effect,
                              const SoundPlayParams& params) {
    if (!initialized()) return;
    std::shared_ptr<const SoundBank> bank;
    {
        std::lock_guard lock(impl_->bank_mutex_);
        bank = impl_->active_bank_;
    }
    if (!bank) return;

    const auto e_idx = static_cast<std::size_t>(effect);
    if (e_idx >= world_sound_effect_count) return;
    const auto& vars = bank->effect_clips[e_idx];
    if (vars.empty()) return;

    const bool is_ui = (effect >= WorldSoundEffect::ui_hover);
    std::size_t pick = 0;
    float micro_pitch = 1.0f;
    {
        std::lock_guard lock(impl_->cmd_mutex_);
        if (vars.size() > 1) {
            const std::size_t prev = impl_->last_eff_var_[e_idx] % vars.size();
            const std::size_t step = 1 + static_cast<std::size_t>(impl_->trigger_rng_.next_u64() % (vars.size() - 1));
            pick = (prev + step) % vars.size();
            impl_->last_eff_var_[e_idx] = static_cast<std::uint8_t>(pick);
        }
        micro_pitch = is_ui ? impl_->trigger_rng_.range(0.985f, 1.015f)
                            : impl_->trigger_rng_.range(0.95f, 1.05f);
    }

    SoundPlayParams p = params;
    p.pitch = std::clamp(p.pitch * micro_pitch, 0.45f, 2.25f);
    impl_->enqueue_clip(&vars[pick], p, is_ui ? VoiceCategory::ui : VoiceCategory::world, 1.0f);
}

void AudioEngine::play_ui(WorldSoundEffect ui_effect, float gain, float pitch) {
    SoundPlayParams p{};
    p.spatial = false;
    p.gain = gain;
    p.pitch = pitch;
    p.reverb_send = 0.0f;
    play_effect(ui_effect, p);
}

void AudioEngine::mix_stereo(float* out_interleaved_lr, std::size_t frames) noexcept {
    if (!out_interleaved_lr || frames == 0) return;
    std::fill(out_interleaved_lr, out_interleaved_lr + frames * 2, 0.0f);
    if (!initialized()) return;

    // Keep bank alive across the callback without blocking if resource pack reloads
    {
        std::unique_lock lock(impl_->bank_mutex_, std::try_to_lock);
        if (lock.owns_lock() && impl_->active_bank_) {
            impl_->render_bank_keepalive_ = impl_->active_bank_;
        }
    }
    if (!impl_->render_bank_keepalive_) return;

    AudioVolumeSettings vols{};
    AudioListenerState listener{};
    AudioEnvironmentState env{};
    std::array<QueuedVoiceCmd, 64> local_cmds{};
    std::size_t n_cmds = 0;
    {
        std::lock_guard lock(impl_->cmd_mutex_);
        vols = impl_->volumes_;
        listener = impl_->listener_;
        env = impl_->env_;
        n_cmds = std::min(impl_->cmd_count_, local_cmds.size());
        for (std::size_t i = 0; i < n_cmds; ++i) local_cmds[i] = impl_->cmd_queue_[i];
        if (n_cmds < impl_->cmd_count_) {
            const std::size_t rem = impl_->cmd_count_ - n_cmds;
            for (std::size_t i = 0; i < rem; ++i) impl_->cmd_queue_[i] = impl_->cmd_queue_[n_cmds + i];
            impl_->cmd_count_ = rem;
        } else {
            impl_->cmd_count_ = 0;
        }
    }

    // Spawn queued voices (steal quietest/oldest non-UI voice if all 64 slots are busy)
    for (std::size_t ci = 0; ci < n_cmds; ++ci) {
        const auto& cmd = local_cmds[ci];
        if (!cmd.clip || cmd.clip->samples.empty()) continue;
        ActiveVoice* slot = nullptr;
        for (auto& v : impl_->voices_) {
            if (!v.active) { slot = &v; break; }
        }
        if (!slot) {
            float lowest_score = 1e9f;
            for (auto& v : impl_->voices_) {
                const float rem_frac = 1.0f - static_cast<float>(v.cursor / std::max<std::size_t>(1, v.clip->frame_count()));
                const float score = (v.cur_gain_l + v.cur_gain_r) * rem_frac + (v.category == VoiceCategory::ui ? 10.0f : 0.0f);
                if (score < lowest_score) {
                    lowest_score = score;
                    slot = &v;
                }
            }
        }
        if (slot) {
            slot->active = true;
            slot->clip = cmd.clip;
            slot->cursor = 0.0;
            slot->rate = std::clamp(static_cast<double>(cmd.params.pitch), 0.4, 2.5);
            slot->category = cmd.category;
            slot->params = cmd.params;
            slot->brightness = cmd.brightness;
            slot->reset_dsp();
        }
    }

    const bool is_paused = impl_->paused_.load(std::memory_order_acquire);

    // Update FDN stereo environmental reverb parameters from surrounding voxel geometry
    switch (env.reverb) {
        case ReverbPreset::open_air:
            impl_->fdn_reverb_.set_preset_target(0.22f, 4400.0f, 0.68f, 0.024f + 0.05f * env.cave_enclosure);
            break;
        case ReverbPreset::forest:
            impl_->fdn_reverb_.set_preset_target(0.54f, 3000.0f, 0.84f, 0.11f);
            break;
        case ReverbPreset::canyon_valley:
            impl_->fdn_reverb_.set_preset_target(1.20f, 3400.0f, 1.20f, 0.16f);
            break;
        case ReverbPreset::stone_cavern:
            impl_->fdn_reverb_.set_preset_target(1.75f, 2500.0f, 1.12f, 0.32f);
            break;
        case ReverbPreset::ice_cavern:
            impl_->fdn_reverb_.set_preset_target(2.15f, 6800.0f, 1.15f, 0.36f);
            break;
        case ReverbPreset::underwater:
            impl_->fdn_reverb_.set_preset_target(0.85f, 580.0f, 0.90f, 0.24f);
            break;
    }

    // Process in sub-blocks of 64 frames (~1.33 ms) so spatial angles, ITD, head-shadow,
    // distance attenuation, and occlusion update smoothly at 750 Hz!
    std::size_t offset = 0;
    while (offset < frames) {
        const std::size_t block = std::min<std::size_t>(64, frames - offset);
        const float inv_block = 1.0f / static_cast<float>(block);

        std::array<float, 64> world_bus_l{}, world_bus_r{};
        std::array<float, 64> rev_send_l{}, rev_send_r{};
        std::array<float, 64> ui_bus_l{}, ui_bus_r{};

        // 1) Continuous procedural world ambience (muted smoothly while paused)
        const float amb_gain = is_paused ? 0.0f : vols.ambience;
        if (amb_gain > 0.0005f) {
            for (std::size_t i = 0; i < block; ++i) {
                float al = 0.0f, ar = 0.0f, rl = 0.0f, rr = 0.0f;
                impl_->ambience_synth_.tick(env, listener, amb_gain, al, ar, rl, rr);
                world_bus_l[i] += al;
                world_bus_r[i] += ar;
                rev_send_l[i]  += rl;
                rev_send_r[i]  += rr;
            }
        }

        // 2) Active polyphonic 3D & UI voices
        for (auto& v : impl_->voices_) {
            if (!v.active || !v.clip) continue;
            if (is_paused && v.category == VoiceCategory::world) continue;

            const std::size_t total_frames = v.clip->frame_count();
            if (v.cursor >= static_cast<double>(total_frames - 1)) {
                v.active = false;
                continue;
            }

            float target_gl = 0.0f;
            float target_gr = 0.0f;
            float target_rev = 0.0f;
            float target_itd_l = 0.0f;
            float target_itd_r = 0.0f;

            if (!v.params.spatial || v.category == VoiceCategory::ui) {
                const float g = v.params.gain * (v.category == VoiceCategory::ui ? vols.ui : vols.world) * 0.7071f;
                target_gl = g;
                target_gr = g;
                target_rev = g * 0.06f * v.params.reverb_send;
                v.air_occ_lp_.set_cutoff(20000.0f);
                v.head_shadow_l_.set_cutoff(20000.0f);
                v.head_shadow_r_.set_cutoff(20000.0f);
            } else {
                const double dx = v.params.position.x - listener.position.x;
                const double dy = v.params.position.y - listener.position.y;
                const double dz = v.params.position.z - listener.position.z;
                const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);

                if (dist >= static_cast<double>(v.params.max_distance)) {
                    v.cursor += v.rate * static_cast<double>(block);
                    if (v.cursor >= static_cast<double>(total_frames - 1)) v.active = false;
                    continue;
                }

                // Inverse-distance rolloff with smooth near-field core & gentle end-taper
                const float ref_d = std::max(2.0f, v.params.ref_distance);
                const float max_d = std::max(ref_d + 10.0f, v.params.max_distance);
                const float d_f = static_cast<float>(dist);
                float dist_att = ref_d / (ref_d + std::max(0.0f, d_f - ref_d) * 0.88f);
                const float edge_fade = std::clamp((max_d - d_f) / (max_d * 0.22f), 0.0f, 1.0f);
                dist_att *= edge_fade;

                // Azimuth & near-field binaural width blend (footsteps directly under feet
                // stay naturally centered instead of hard-snapping ear-to-ear!)
                float azimuth = 0.0f; // -1 = full left, +1 = full right
                if (dist > 0.25) {
                    const double inv_d = 1.0 / dist;
                    const double ux = dx * inv_d, uy = dy * inv_d, uz = dz * inv_d;
                    const double dot_r = ux * listener.right.x + uy * listener.right.y + uz * listener.right.z;
                    const float near_width = std::clamp(static_cast<float>(dist) / 14.0f, 0.18f, 1.0f);
                    azimuth = std::clamp(static_cast<float>(dot_r) * near_width, -1.0f, 1.0f);
                }

                // Equal-power stereo + natural ILD (Interaural Level Difference)
                const float pan_ang = (azimuth * 0.86f + 1.0f) * (dsp::kPi * 0.25f);
                const float occ = std::clamp(v.params.occlusion, 0.0f, 1.0f);
                const float direct_occ = 1.0f - 0.68f * occ;
                const float base_g = v.params.gain * vols.world * dist_att * direct_occ;
                target_gl = base_g * std::cos(pan_ang);
                target_gr = base_g * std::sin(pan_ang);

                // Reverb send decays slower than direct sound with distance -> realistic depth perception!
                const float rev_dist = std::sqrt(dist_att) * edge_fade;
                target_rev = v.params.gain * vols.world * rev_dist * (1.0f - 0.35f * occ) * 0.32f * v.params.reverb_send;

                // Binaural ITD (Interaural Time Difference: up to 27 samples = 0.56 ms at 48 kHz!)
                constexpr float kMaxItdSamples = 27.0f;
                if (azimuth >= 0.0f) {
                    target_itd_r = 0.0f;
                    target_itd_l = azimuth * kMaxItdSamples;
                } else {
                    target_itd_l = 0.0f;
                    target_itd_r = (-azimuth) * kMaxItdSamples;
                }

                // Air high-frequency absorption + solid voxel wall occlusion LPF (exponential octave roll-off!)
                const float dist_norm = std::clamp(d_f / 600.0f, 0.0f, 1.0f);
                const float air_hz = 19500.0f * std::exp(-2.15f * dist_norm);
                const float occ_hz = air_hz * std::exp(-3.65f * occ);
                v.air_occ_lp_.set_cutoff(std::clamp(occ_hz, 320.0f, 20000.0f));

                // HRTF head-shadow low-pass on the contralateral (shadowed) ear!
                const float shadow_l = std::max(0.0f, azimuth);  // source on right -> left ear shadowed
                const float shadow_r = std::max(0.0f, -azimuth); // source on left -> right ear shadowed
                v.head_shadow_l_.set_cutoff(20000.0f - 17200.0f * shadow_l * 0.85f);
                v.head_shadow_r_.set_cutoff(20000.0f - 17200.0f * shadow_r * 0.85f);
            }

            if (!v.gains_initialized) {
                v.cur_gain_l = target_gl;
                v.cur_gain_r = target_gr;
                v.cur_rev_send = target_rev;
                v.cur_itd_l = target_itd_l;
                v.cur_itd_r = target_itd_r;
                v.gains_initialized = true;
            }

            const float d_gl = (target_gl - v.cur_gain_l) * inv_block;
            const float d_gr = (target_gr - v.cur_gain_r) * inv_block;
            const float d_rv = (target_rev - v.cur_rev_send) * inv_block;
            const float d_il = (target_itd_l - v.cur_itd_l) * inv_block;
            const float d_ir = (target_itd_r - v.cur_itd_r) * inv_block;

            const float* smp = v.clip->samples.data();
            const int ch = v.clip->channels;

            for (std::size_t i = 0; i < block; ++i) {
                const auto idx0 = static_cast<std::size_t>(v.cursor);
                if (idx0 + 1 >= total_frames) {
                    v.active = false;
                    break;
                }
                const float frac = static_cast<float>(v.cursor - static_cast<double>(idx0));
                float raw = 0.0f;
                if (ch == 1) {
                    raw = smp[idx0] + frac * (smp[idx0 + 1] - smp[idx0]);
                } else {
                    const float l0 = smp[idx0 * 2], r0 = smp[idx0 * 2 + 1];
                    const float l1 = smp[(idx0 + 1) * 2], r1 = smp[(idx0 + 1) * 2 + 1];
                    raw = 0.5f * ((l0 + frac * (l1 - l0)) + (r0 + frac * (r1 - r0)));
                }
                v.cursor += v.rate;

                v.cur_gain_l += d_gl;
                v.cur_gain_r += d_gr;
                v.cur_rev_send += d_rv;
                v.cur_itd_l += d_il;
                v.cur_itd_r += d_ir;

                const float filtered = v.air_occ_lp_.tick(raw);
                v.itd_delay_.push(filtered);

                const float ear_l = v.head_shadow_l_.tick(v.itd_delay_.read_linear(v.cur_itd_l)) * v.cur_gain_l;
                const float ear_r = v.head_shadow_r_.tick(v.itd_delay_.read_linear(v.cur_itd_r)) * v.cur_gain_r;

                if (v.category == VoiceCategory::ui) {
                    ui_bus_l[i] += ear_l;
                    ui_bus_r[i] += ear_r;
                } else {
                    world_bus_l[i] += ear_l;
                    world_bus_r[i] += ear_r;
                    rev_send_l[i]  += filtered * v.cur_rev_send;
                    rev_send_r[i]  += filtered * v.cur_rev_send;
                }
            }
        }

        // 3) Environmental FDN Stereo Reverb + Underwater Ear Immersion + Master Soft-Knee Limiter
        const float target_uw = listener.underwater ? 1.0f : 0.0f;
        for (std::size_t i = 0; i < block; ++i) {
            float rvl = 0.0f, rvr = 0.0f;
            if (!is_paused) {
                impl_->fdn_reverb_.tick(rev_send_l[i], rev_send_r[i], rvl, rvr);
            }

            float wl = world_bus_l[i] + rvl;
            float wr = world_bus_r[i] + rvr;

            // Smooth underwater ear immersion crossfade
            impl_->underwater_mix_ += 0.0025f * (target_uw - impl_->underwater_mix_);
            if (impl_->underwater_mix_ > 0.001f) {
                const float uw_l = impl_->underwater_lp_l_.tick(wl) * 0.88f;
                const float uw_r = impl_->underwater_lp_r_.tick(wr) * 0.88f;
                wl = wl + (uw_l - wl) * impl_->underwater_mix_;
                wr = wr + (uw_r - wr) * impl_->underwater_mix_;
            } else {
                // Keep filter state warm without cost
                impl_->underwater_lp_l_.reset();
                impl_->underwater_lp_r_.reset();
            }

            float mix_l = impl_->master_dc_l_.tick((wl + ui_bus_l[i]) * vols.master);
            float mix_r = impl_->master_dc_r_.tick((wr + ui_bus_r[i]) * vols.master);

            // Transparent envelope peak limiter (threshold 0.82, instant 0.3 ms attack, smooth 95 ms release)
            const float peak = std::max(std::abs(mix_l), std::abs(mix_r));
            const float coeff = (peak > impl_->limiter_env_) ? 0.065f : 0.00022f;
            impl_->limiter_env_ += coeff * (peak - impl_->limiter_env_);
            if (impl_->limiter_env_ > 0.82f) {
                const float gr = 0.82f / (impl_->limiter_env_ + 1e-6f);
                mix_l *= gr;
                mix_r *= gr;
            }

            out_interleaved_lr[(offset + i) * 2]     = dsp::soft_saturate(mix_l);
            out_interleaved_lr[(offset + i) * 2 + 1] = dsp::soft_saturate(mix_r);
        }

        offset += block;
    }

    std::size_t live = 0;
    for (const auto& v : impl_->voices_) if (v.active) ++live;
    impl_->active_voices_stat_.store(live, std::memory_order_relaxed);
}

std::size_t AudioEngine::active_voice_count() const noexcept {
    return impl_->active_voices_stat_.load(std::memory_order_relaxed);
}

std::size_t AudioEngine::total_clips_generated() const noexcept {
    std::lock_guard lock(impl_->bank_mutex_);
    return impl_->active_bank_ ? impl_->active_bank_->total_clips : 0;
}

std::size_t AudioEngine::external_wav_overrides_loaded() const noexcept {
    std::lock_guard lock(impl_->bank_mutex_);
    return impl_->active_bank_ ? impl_->active_bank_->wav_overrides : 0;
}

const AudioClip* AudioEngine::inspect_material_clip(AcousticMaterial family,
                                                    MaterialSoundAction action,
                                                    std::size_t variation) const noexcept {
    std::lock_guard lock(impl_->bank_mutex_);
    if (!impl_->active_bank_) return nullptr;
    const auto m = static_cast<std::size_t>(family);
    const auto a = static_cast<std::size_t>(action);
    if (m >= acoustic_material_count || a >= material_sound_action_count) return nullptr;
    const auto& vec = impl_->active_bank_->material_clips[m][a];
    if (vec.empty()) return nullptr;
    return &vec[variation % vec.size()];
}

const AudioClip* AudioEngine::inspect_effect_clip(WorldSoundEffect effect,
                                                  std::size_t variation) const noexcept {
    std::lock_guard lock(impl_->bank_mutex_);
    if (!impl_->active_bank_) return nullptr;
    const auto e = static_cast<std::size_t>(effect);
    if (e >= world_sound_effect_count) return nullptr;
    const auto& vec = impl_->active_bank_->effect_clips[e];
    if (vec.empty()) return nullptr;
    return &vec[variation % vec.size()];
}

} // namespace voxgie
