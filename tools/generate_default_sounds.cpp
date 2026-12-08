// Offline developer asset generator for VoxGie's default 48 kHz WAV sound bank (`assets/sounds/`).
//
// Runtime builds of VoxGie do NOT run procedural synthesis in-game — `AudioEngine` loads standard
// `.wav` files directly from `assets/sounds/` and overlays any user resource pack `.wav` files
// from `resourcepacks/<pack>/sounds/`. Run this standalone tool only when regenerating defaults.

#include "voxgie/audio.hpp"
#include "../src/audio_dsp.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace voxgie {
#include "audio_synth_materials.inc"
#include "audio_synth_world.inc"
} // namespace voxgie

using namespace voxgie;

namespace {

const char* material_family_slug(AcousticMaterial m) noexcept {
    switch (m) {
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

const char* material_action_slug(MaterialSoundAction a) noexcept {
    switch (a) {
        case MaterialSoundAction::footstep_walk:   return "walk";
        case MaterialSoundAction::footstep_sprint: return "sprint";
        case MaterialSoundAction::footstep_sneak:  return "sneak";
        case MaterialSoundAction::jump_takeoff:    return "jump";
        case MaterialSoundAction::land_light:      return "land_light";
        case MaterialSoundAction::land_heavy:      return "land_heavy";
        case MaterialSoundAction::dig_hit:         return "dig";
        case MaterialSoundAction::block_break:     return "break";
        case MaterialSoundAction::block_place:     return "place";
        case MaterialSoundAction::debris_cascade:  return "debris";
        default:                                   return "dig";
    }
}

const char* world_effect_slug(WorldSoundEffect e) noexcept {
    switch (e) {
        case WorldSoundEffect::water_enter_small:       return "water_enter_small";
        case WorldSoundEffect::water_enter_medium:      return "water_enter_medium";
        case WorldSoundEffect::water_enter_heavy:       return "water_enter_heavy";
        case WorldSoundEffect::water_exit:              return "water_exit";
        case WorldSoundEffect::water_swim_surface:      return "water_swim_surface";
        case WorldSoundEffect::water_swim_underwater:   return "water_swim_underwater";
        case WorldSoundEffect::water_submerge:          return "water_submerge";
        case WorldSoundEffect::water_emerge:            return "water_emerge";
        case WorldSoundEffect::water_flow_place:        return "water_flow_place";
        case WorldSoundEffect::physics_tree_crack_fall: return "physics_tree_crack_fall";
        case WorldSoundEffect::physics_rock_fracture:   return "physics_rock_fracture";
        case WorldSoundEffect::physics_ice_crack:       return "physics_ice_crack";
        case WorldSoundEffect::physics_wood_impact:     return "physics_wood_impact";
        case WorldSoundEffect::physics_rock_impact:     return "physics_rock_impact";
        case WorldSoundEffect::physics_canopy_crush:    return "physics_canopy_crush";
        case WorldSoundEffect::physics_water_impact:    return "physics_water_impact";
        case WorldSoundEffect::physics_scrape_roll:     return "physics_scrape_roll";
        case WorldSoundEffect::physics_air_whoosh:      return "physics_air_whoosh";
        case WorldSoundEffect::physics_grain_slide:     return "physics_grain_slide";
        case WorldSoundEffect::player_cloth_rustle:     return "player_cloth_rustle";
        case WorldSoundEffect::player_arm_swing:        return "player_arm_swing";
        case WorldSoundEffect::player_flight_toggle:    return "player_flight_toggle";
        case WorldSoundEffect::ui_hover:                return "ui_hover";
        case WorldSoundEffect::ui_click:                return "ui_click";
        case WorldSoundEffect::ui_back:                 return "ui_back";
        case WorldSoundEffect::ui_slider_tick:          return "ui_slider_tick";
        case WorldSoundEffect::ui_hotbar_select:        return "ui_hotbar_select";
        case WorldSoundEffect::ui_catalog_open:         return "ui_catalog_open";
        case WorldSoundEffect::ui_catalog_close:        return "ui_catalog_close";
        case WorldSoundEffect::ui_pick_block:           return "ui_pick_block";
        case WorldSoundEffect::ui_brush_step:           return "ui_brush_step";
        case WorldSoundEffect::ui_chat_message:         return "ui_chat_message";
        case WorldSoundEffect::ui_world_enter:          return "ui_world_enter";
        case WorldSoundEffect::ambience_bird_call:      return "ambience_bird_call";
        case WorldSoundEffect::ambience_woodpecker:     return "ambience_woodpecker";
        case WorldSoundEffect::ambience_cricket:        return "ambience_cricket";
        case WorldSoundEffect::ambience_cave_drip:      return "ambience_cave_drip";
        default:                                        return "ui_click";
    }
}

const char* ambience_loop_slug(AmbienceLoop l) noexcept {
    switch (l) {
        case AmbienceLoop::wind_valley:   return "wind_valley";
        case AmbienceLoop::wind_ridge:    return "wind_ridge";
        case AmbienceLoop::forest_leaves: return "forest_leaves";
        case AmbienceLoop::brook_water:   return "brook_water";
        case AmbienceLoop::cave_air:      return "cave_air";
        case AmbienceLoop::underwater:    return "underwater";
        default:                          return "wind_valley";
    }
}

std::size_t default_variations_for_material_action(MaterialSoundAction act) noexcept {
    switch (act) {
        case MaterialSoundAction::footstep_walk:   return 4; // 2 left + 2 right parity boots
        case MaterialSoundAction::footstep_sprint: return 2;
        case MaterialSoundAction::footstep_sneak:  return 2;
        case MaterialSoundAction::dig_hit:         return 3;
        case MaterialSoundAction::block_break:     return 3;
        case MaterialSoundAction::block_place:     return 2;
        default:                                   return 2;
    }
}

std::size_t default_variations_for_effect(WorldSoundEffect eff) noexcept {
    switch (eff) {
        case WorldSoundEffect::ambience_bird_call: return 4;
        case WorldSoundEffect::ambience_cave_drip: return 4;
        case WorldSoundEffect::ambience_cricket:   return 3;
        case WorldSoundEffect::ambience_woodpecker:return 2;
        case WorldSoundEffect::ui_hover:
        case WorldSoundEffect::ui_click:
        case WorldSoundEffect::ui_back:
        case WorldSoundEffect::ui_slider_tick:
        case WorldSoundEffect::ui_hotbar_select:
        case WorldSoundEffect::ui_catalog_open:
        case WorldSoundEffect::ui_catalog_close:
        case WorldSoundEffect::ui_pick_block:
        case WorldSoundEffect::ui_brush_step:
        case WorldSoundEffect::ui_chat_message:
        case WorldSoundEffect::ui_world_enter:
        case WorldSoundEffect::player_flight_toggle:
            return 1;
        default:
            return 2;
    }
}

void write_wav_pcm16(const std::filesystem::path& path,
                     const std::vector<float>& samples,
                     int channels,
                     std::uint32_t sample_rate = 48000u) {
    std::vector<std::int16_t> pcm(samples.size());
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const float s = std::clamp(samples[i], -1.0f, 1.0f);
        pcm[i] = static_cast<std::int16_t>(std::lrintf(s * 32767.0f));
    }

    std::ofstream f(path, std::ios::binary);
    const std::uint32_t data_bytes = static_cast<std::uint32_t>(pcm.size() * sizeof(std::int16_t));
    const std::uint32_t riff_size = 36u + data_bytes;
    const std::uint32_t fmt_size = 16u;
    const std::uint16_t audio_fmt = 1u;
    const std::uint16_t ch = static_cast<std::uint16_t>(channels);
    const std::uint32_t byte_rate = sample_rate * ch * 2u;
    const std::uint16_t block_align = ch * 2u;
    const std::uint16_t bits = 16u;

    f.write("RIFF", 4);
    f.write(reinterpret_cast<const char*>(&riff_size), 4);
    f.write("WAVE", 4);
    f.write("fmt ", 4);
    f.write(reinterpret_cast<const char*>(&fmt_size), 4);
    f.write(reinterpret_cast<const char*>(&audio_fmt), 2);
    f.write(reinterpret_cast<const char*>(&ch), 2);
    f.write(reinterpret_cast<const char*>(&sample_rate), 4);
    f.write(reinterpret_cast<const char*>(&byte_rate), 4);
    f.write(reinterpret_cast<const char*>(&block_align), 2);
    f.write(reinterpret_cast<const char*>(&bits), 2);
    f.write("data", 4);
    f.write(reinterpret_cast<const char*>(&data_bytes), 4);
    f.write(reinterpret_cast<const char*>(pcm.data()), data_bytes);
}

// Synthesizes a warm, zero-hiss, seamlessly looping 4.5s stereo WAV clip using circular equal-power overlap!
AudioClip synthesize_seamless_ambience_loop(AmbienceLoop loop, std::uint64_t seed) {
    dsp::Rng rng(seed);
    constexpr std::size_t loop_frames = 48000 * 9 / 2; // 4.50 s loop
    constexpr std::size_t xfade_frames = 48000;        // 1.00 s seamless overlap-add
    constexpr std::size_t warm_frames = 24000;         // 0.50 s filter settle
    const std::size_t total_frames = warm_frames + loop_frames + xfade_frames;

    dsp::BrownNoise br_l, br_r;
    dsp::PinkNoise pn_l, pn_r;
    dsp::Biquad f1_l, f1_r, f2_l, f2_r;
    dsp::OnePoleLP air_lp_l, air_lp_r;
    dsp::OnePoleLP mod_l, mod_r;
    mod_l.set_cutoff(1.1f);
    mod_r.set_cutoff(1.1f);

    float target_peak = 0.42f;
    switch (loop) {
        case AmbienceLoop::wind_valley:
            f1_l.set_lowpass(185.0f, 0.80f); f1_r.set_lowpass(185.0f, 0.80f);
            air_lp_l.set_cutoff(2200.0f); air_lp_r.set_cutoff(2200.0f);
            target_peak = 0.44f;
            break;
        case AmbienceLoop::wind_ridge:
            f1_l.set_bandpass(420.0f, 0.90f); f1_r.set_bandpass(435.0f, 0.90f);
            air_lp_l.set_cutoff(4200.0f); air_lp_r.set_cutoff(4200.0f);
            target_peak = 0.36f;
            break;
        case AmbienceLoop::forest_leaves:
            f1_l.set_bandpass(950.0f, 0.68f);  f1_r.set_bandpass(1020.0f, 0.68f);
            f2_l.set_bandpass(3200.0f, 0.65f); f2_r.set_bandpass(3400.0f, 0.65f);
            air_lp_l.set_cutoff(9500.0f); air_lp_r.set_cutoff(9500.0f);
            target_peak = 0.34f;
            break;
        case AmbienceLoop::brook_water:
            f1_l.set_bandpass(340.0f, 0.82f);  f1_r.set_bandpass(360.0f, 0.82f);
            f2_l.set_bandpass(1450.0f, 0.72f); f2_r.set_bandpass(1540.0f, 0.72f);
            air_lp_l.set_cutoff(9000.0f); air_lp_r.set_cutoff(9000.0f);
            mod_l.set_cutoff(4.2f); mod_r.set_cutoff(4.2f);
            target_peak = 0.38f;
            break;
        case AmbienceLoop::cave_air:
            f1_l.set_lowpass(115.0f, 0.85f); f1_r.set_lowpass(118.0f, 0.85f);
            air_lp_l.set_cutoff(900.0f); air_lp_r.set_cutoff(900.0f);
            target_peak = 0.34f;
            break;
        case AmbienceLoop::underwater:
        default:
            f1_l.set_lowpass(150.0f, 0.90f); f1_r.set_lowpass(155.0f, 0.90f);
            f2_l.set_bandpass(280.0f, 0.90f); f2_r.set_bandpass(295.0f, 0.90f);
            air_lp_l.set_cutoff(850.0f); air_lp_r.set_cutoff(850.0f);
            target_peak = 0.42f;
            break;
    }

    std::vector<float> raw((loop_frames + xfade_frames) * 2, 0.0f);
    dsp::DcBlocker dc_l, dc_r;

    for (std::size_t i = 0; i < total_frames; ++i) {
        const float bl = br_l.tick(rng), br = br_r.tick(rng);
        const float pl = pn_l.tick(rng), pr = pn_r.tick(rng);
        const float ml = std::clamp(0.84f + 0.34f * mod_l.tick(rng.bipolar() * 1.6f), 0.55f, 1.25f);
        const float mr = std::clamp(0.84f + 0.34f * mod_r.tick(rng.bipolar() * 1.6f), 0.55f, 1.25f);

        float sl = 0.0f, sr = 0.0f;
        switch (loop) {
            case AmbienceLoop::wind_valley:
                sl = f1_l.tick(bl) * ml;
                sr = f1_r.tick(br) * mr;
                break;
            case AmbienceLoop::wind_ridge:
                sl = f1_l.tick(pl * 0.65f + bl * 0.35f) * ml;
                sr = f1_r.tick(pr * 0.65f + br * 0.35f) * mr;
                break;
            case AmbienceLoop::forest_leaves: {
                // Smooth, open wind-in-canopy swish (pure Pink+Brown air, ZERO static crackle!)
                sl = (bl * 0.14f + f1_l.tick(pl) * 0.68f + f2_l.tick(pl) * 0.40f) * ml;
                sr = (br * 0.14f + f1_r.tick(pr) * 0.68f + f2_r.tick(pr) * 0.40f) * mr;
                break;
            }
            case AmbienceLoop::brook_water: {
                if ((i & 63u) == 0u) {
                    f1_l.set_bandpass(235.0f + 145.0f * ml, 0.92f);
                    f1_r.set_bandpass(250.0f + 145.0f * mr, 0.92f);
                    f2_l.set_bandpass(780.0f + 420.0f * ml, 0.82f);
                    f2_r.set_bandpass(820.0f + 420.0f * mr, 0.82f);
                }
                // Warm continuous laminar stream body over river stones
                sl = f1_l.tick(bl * 0.58f + pl * 0.42f) * 0.48f + f2_l.tick(pl) * 0.28f * ml;
                sr = f1_r.tick(br * 0.58f + pr * 0.42f) * 0.48f + f2_r.tick(pr) * 0.28f * mr;
                break;
            }
            case AmbienceLoop::cave_air:
                sl = f1_l.tick(bl) * ml;
                sr = f1_r.tick(br * 0.85f + bl * 0.15f) * mr;
                break;
            case AmbienceLoop::underwater:
            default:
                sl = f1_l.tick(bl) * 0.75f + f2_l.tick(pl) * 0.32f * ml;
                sr = f1_r.tick(br) * 0.75f + f2_r.tick(pr) * 0.32f * mr;
                break;
        }

        sl = air_lp_l.tick(dc_l.tick(sl));
        sr = air_lp_r.tick(dc_r.tick(sr));
        if (i >= warm_frames) {
            const std::size_t k = i - warm_frames;
            raw[k * 2]     = sl;
            raw[k * 2 + 1] = sr;
        }
    }

    // Equal-power circular crossfade: fold tail [loop_frames .. loop_frames + xfade_frames)
    // smoothly into head [0 .. xfade_frames) so frame loop_frames-1 -> frame 0 is C1-continuous!
    std::vector<float> looped(loop_frames * 2, 0.0f);
    for (std::size_t i = 0; i < loop_frames; ++i) {
        if (i < xfade_frames) {
            const float u = static_cast<float>(i) / static_cast<float>(xfade_frames);
            const float ga = std::sin(u * dsp::kPi * 0.5f);
            const float gb = std::cos(u * dsp::kPi * 0.5f);
            const std::size_t ti = loop_frames + i;
            looped[i * 2]     = raw[i * 2]     * ga + raw[ti * 2]     * gb;
            looped[i * 2 + 1] = raw[i * 2 + 1] * ga + raw[ti * 2 + 1] * gb;
        } else {
            looped[i * 2]     = raw[i * 2];
            looped[i * 2 + 1] = raw[i * 2 + 1];
        }
    }

    // Layer organic river eddies + hydrodynamically conditioned babbling-brook bubbles modulo loop_frames!
    if (loop == AmbienceLoop::brook_water) {
        // Warm cobble-bed water eddies
        for (int w = 0; w < 55; ++w) {
            const auto start_f = static_cast<std::size_t>(rng.uniform01() * static_cast<float>(loop_frames));
            const float dur = rng.range(0.085f, 0.26f);
            const float f0 = rng.range(210.0f, 780.0f);
            const float f1 = std::clamp(f0 * rng.range(0.68f, 1.45f), 190.0f, 1300.0f);
            const float amp = rng.range(0.042f, 0.095f);
            const float pan = rng.range(-0.85f, 0.85f);
            dsp::render_looped_stereo_wavelet(looped, loop_frames, start_f, dur, f0, f1, amp, pan, rng);
        }
        // Authentic babbling-brook Minnaert bubbles (hydrodynamically damped & diffused, zero dry sine ringing!)
        for (int b = 0; b < 220; ++b) {
            const auto start_f = static_cast<std::size_t>(rng.uniform01() * static_cast<float>(loop_frames));
            const float r_mm = 0.90f + 5.8f * std::pow(rng.uniform01(), 1.80f);
            const float amp = (0.042f + 0.070f * std::sqrt(r_mm / 6.70f)) * rng.range(0.55f, 1.22f);
            const float chirp = (rng.uniform01() < 0.30f) ? rng.range(0.05f, 0.16f) : rng.range(0.20f, 0.48f);
            const float pan = rng.range(-0.82f, 0.82f);
            dsp::render_looped_stereo_bubble(looped, loop_frames, start_f, r_mm, amp, chirp, pan, rng);
        }
    } else if (loop == AmbienceLoop::underwater) {
        for (int w = 0; w < 22; ++w) {
            const auto start_f = static_cast<std::size_t>(rng.uniform01() * static_cast<float>(loop_frames));
            const float dur = rng.range(0.24f, 0.68f);
            const float f0 = rng.range(120.0f, 290.0f);
            const float f1 = rng.range(115.0f, 310.0f);
            dsp::render_looped_stereo_wavelet(looped, loop_frames, start_f, dur, f0, f1,
                                              rng.range(0.045f, 0.095f), rng.range(-0.75f, 0.75f), rng);
        }
        for (int b = 0; b < 24; ++b) {
            const auto start_f = static_cast<std::size_t>(rng.uniform01() * static_cast<float>(loop_frames));
            const float r_mm = rng.range(4.5f, 12.5f);
            dsp::render_looped_stereo_bubble(looped, loop_frames, start_f, r_mm,
                                             rng.range(0.032f, 0.072f), rng.range(0.06f, 0.20f),
                                             rng.range(-0.75f, 0.75f), rng);
        }
    }

    float max_abs = 0.0f;
    for (float s : looped) max_abs = std::max(max_abs, std::abs(s));
    if (max_abs > 1e-6f) {
        const float g = target_peak / max_abs;
        for (float& s : looped) s = dsp::soft_saturate(s * g);
    }

    AudioClip clip;
    clip.samples = std::move(looped);
    clip.channels = 2;
    return clip;
}

} // namespace

int main(int argc, char** argv) {
    const std::filesystem::path out_root = (argc >= 2)
        ? std::filesystem::path(argv[1])
        : (std::filesystem::path("assets") / "sounds");

    std::filesystem::create_directories(out_root / "materials");
    std::filesystem::create_directories(out_root / "effects");
    std::filesystem::create_directories(out_root / "ambience");

    std::size_t file_count = 0;

    for (std::size_t m = 0; m < acoustic_material_count; ++m) {
        const auto fam = static_cast<AcousticMaterial>(m);
        const std::string m_slug = material_family_slug(fam);
        for (std::size_t a = 0; a < material_sound_action_count; ++a) {
            const auto act = static_cast<MaterialSoundAction>(a);
            const std::string a_slug = material_action_slug(act);
            const std::size_t n_var = default_variations_for_material_action(act);
            for (std::size_t v = 0; v < n_var; ++v) {
                const std::uint64_t raw_seed =
                    0x9E3779B97F4A7C15ULL ^
                    (std::uint64_t(m + 1) * 0xBF58476D1CE4E5B9ULL) ^
                    (std::uint64_t(a + 1) * 0x94D049BB133111EBULL) ^
                    (std::uint64_t(v + 1) * 0xD6E8FEB86659FD93ULL);
                const std::uint64_t seed = (raw_seed & ~(1ULL << 7)) | ((std::uint64_t(v) & 1ULL) << 7);
                const auto clip = synthesize_material_variation(fam, act, seed);
                const auto path = out_root / "materials" /
                    (m_slug + "_" + a_slug + "_" + std::to_string(v + 1) + ".wav");
                write_wav_pcm16(path, clip.samples, clip.channels);
                ++file_count;
            }
        }
    }

    for (std::size_t e = 0; e < world_sound_effect_count; ++e) {
        const auto eff = static_cast<WorldSoundEffect>(e);
        const std::string e_slug = world_effect_slug(eff);
        const std::size_t n_var = default_variations_for_effect(eff);
        for (std::size_t v = 0; v < n_var; ++v) {
            const std::uint64_t seed =
                0x243F6A8885A308D3ULL ^
                (std::uint64_t(e + 1) * 0xBF58476D1CE4E5B9ULL) ^
                (std::uint64_t(v + 1) * 0x94D049BB133111EBULL);
            const auto clip = synthesize_effect_variation(eff, seed);
            const auto path = out_root / "effects" /
                (e_slug + "_" + std::to_string(v + 1) + ".wav");
            write_wav_pcm16(path, clip.samples, clip.channels);
            ++file_count;
        }
    }

    for (std::size_t l = 0; l < ambience_loop_count; ++l) {
        const auto loop = static_cast<AmbienceLoop>(l);
        const auto clip = synthesize_seamless_ambience_loop(
            loop, 0x6A09E667F3BCC908ULL ^ (std::uint64_t(l + 1) * 0xBF58476D1CE4E5B9ULL));
        const auto path = out_root / "ambience" / (std::string(ambience_loop_slug(loop)) + ".wav");
        write_wav_pcm16(path, clip.samples, clip.channels);
        ++file_count;
    }

    std::printf("Generated %zu default 48 kHz PCM16 .wav files in %s\n",
                file_count, out_root.string().c_str());
    return 0;
}
