#include "voxgie/audio.hpp"
#include "audio_dsp.hpp"
#include "audio_music.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace voxgie {

MaterialAcousticProps classify_voxel_acoustics(Voxel v) noexcept {
    switch (material_of(v)) {
        case grass:         return {AcousticMaterial::turf,          1.00f, 1.00f, 1.00f, false};
        case moss:          return {AcousticMaterial::turf,          0.88f, 1.15f, 0.82f, false};
        case dry_grass:     return {AcousticMaterial::turf,          1.09f, 0.92f, 1.06f, true};

        case dirt:          return {AcousticMaterial::soil,          1.00f, 1.00f, 1.00f, false};
        case podzol:        return {AcousticMaterial::soil,          1.06f, 0.95f, 1.10f, true};
        case peat:          return {AcousticMaterial::soil,          0.84f, 1.22f, 0.78f, false};
        case loam:          return {AcousticMaterial::soil,          0.93f, 1.08f, 0.92f, false};

        case sand:          return {AcousticMaterial::sand,          1.00f, 1.00f, 1.05f, false};
        case red_sand:      return {AcousticMaterial::sand,          0.96f, 1.03f, 1.04f, false};
        case gravel:        return {AcousticMaterial::gravel,        1.00f, 1.00f, 1.08f, false};

        case stone:         return {AcousticMaterial::stone,         1.00f, 1.00f, 1.00f, false};
        case limestone:     return {AcousticMaterial::stone,         1.08f, 0.94f, 1.06f, false};
        case sandstone:     return {AcousticMaterial::stone,         0.92f, 1.12f, 0.92f, false};
        case granite:       return {AcousticMaterial::stone,         1.13f, 0.88f, 1.12f, false};
        case basalt:        return {AcousticMaterial::stone,         0.85f, 0.96f, 0.94f, false};
        case tuff:          return {AcousticMaterial::stone,         0.89f, 1.16f, 0.88f, false};

        case slate:         return {AcousticMaterial::slate_ceramic, 0.96f, 0.92f, 1.08f, false};
        case terracotta:    return {AcousticMaterial::slate_ceramic, 1.08f, 0.88f, 1.12f, false};
        case obsidian:      return {AcousticMaterial::slate_ceramic, 1.18f, 0.84f, 1.18f, false};

        case clay:          return {AcousticMaterial::wet_mud,       0.94f, 1.08f, 0.88f, false};
        case silt:          return {AcousticMaterial::wet_mud,       1.08f, 1.00f, 0.95f, false};

        case oak_bark:      return {AcousticMaterial::wood_bark,     1.00f, 1.00f, 1.00f, false};
        case spruce_bark:   return {AcousticMaterial::wood_bark,     0.93f, 1.06f, 0.95f, true};
        case pine_bark:     return {AcousticMaterial::wood_bark,     0.91f, 1.08f, 0.96f, true};
        case birch_bark:    return {AcousticMaterial::wood_bark,     1.11f, 0.92f, 1.08f, false};
        case maple_bark:    return {AcousticMaterial::wood_bark,     1.05f, 0.95f, 1.04f, false};
        case willow_bark:   return {AcousticMaterial::wood_bark,     0.95f, 1.07f, 0.93f, false};
        case acacia_bark:   return {AcousticMaterial::wood_bark,     1.08f, 0.93f, 1.07f, false};
        case redwood_bark:  return {AcousticMaterial::wood_bark,     0.86f, 1.14f, 0.90f, true};
        case cherry_bark:   return {AcousticMaterial::wood_bark,     1.09f, 0.94f, 1.05f, false};
        case jungle_bark:   return {AcousticMaterial::wood_bark,     0.97f, 1.04f, 0.98f, false};
        case dead_bark:     return {AcousticMaterial::wood_bark,     1.14f, 0.86f, 1.12f, true};

        case oak_wood:      return {AcousticMaterial::wood_timber,   1.00f, 1.00f, 1.00f, false};
        case spruce_wood:   return {AcousticMaterial::wood_timber,   0.94f, 1.05f, 0.96f, true};
        case pine_wood:     return {AcousticMaterial::wood_timber,   0.92f, 1.06f, 0.96f, true};
        case birch_wood:    return {AcousticMaterial::wood_timber,   1.09f, 0.93f, 1.06f, false};
        case maple_wood:    return {AcousticMaterial::wood_timber,   1.06f, 0.92f, 1.05f, false};
        case willow_wood:   return {AcousticMaterial::wood_timber,   0.95f, 1.06f, 0.94f, false};
        case acacia_wood:   return {AcousticMaterial::wood_timber,   1.08f, 0.91f, 1.08f, false};
        case redwood_wood:  return {AcousticMaterial::wood_timber,   0.88f, 1.10f, 0.93f, true};
        case cherry_wood:   return {AcousticMaterial::wood_timber,   1.07f, 0.94f, 1.04f, false};
        case jungle_wood:   return {AcousticMaterial::wood_timber,   0.98f, 1.03f, 0.98f, false};
        case dead_wood:     return {AcousticMaterial::wood_timber,   1.13f, 0.85f, 1.10f, true};

        case oak_leaves:            return {AcousticMaterial::foliage, 1.00f, 1.00f, 1.00f, false};
        case birch_leaves:          return {AcousticMaterial::foliage, 1.08f, 0.96f, 1.06f, false};
        case maple_leaves:          return {AcousticMaterial::foliage, 0.96f, 1.02f, 0.98f, false};
        case spruce_leaves:         return {AcousticMaterial::foliage, 1.16f, 0.92f, 1.15f, true};
        case pine_leaves:           return {AcousticMaterial::foliage, 1.20f, 0.90f, 1.18f, true};
        case willow_leaves:         return {AcousticMaterial::foliage, 0.94f, 1.06f, 0.94f, false};
        case acacia_leaves:         return {AcousticMaterial::foliage, 1.06f, 0.96f, 1.04f, false};
        case redwood_leaves:        return {AcousticMaterial::foliage, 1.14f, 0.94f, 1.12f, true};
        case cherry_leaves:         return {AcousticMaterial::foliage, 1.10f, 0.98f, 1.02f, false};
        case jungle_leaves:         return {AcousticMaterial::foliage, 0.90f, 1.08f, 0.92f, false};
        case larch_leaves:          return {AcousticMaterial::foliage, 1.18f, 0.92f, 1.14f, true};
        case bush_leaves:           return {AcousticMaterial::foliage, 1.04f, 0.98f, 1.05f, true};
        case flowering_bush_leaves: return {AcousticMaterial::foliage, 1.07f, 0.99f, 1.03f, false};
        case berry_bush_leaves:     return {AcousticMaterial::foliage, 1.05f, 0.97f, 1.06f, true};

        case snow:          return {AcousticMaterial::snow,          1.00f, 1.00f, 1.05f, false};
        case ice:           return {AcousticMaterial::ice,           1.00f, 1.00f, 1.15f, false};

        case red_lamp:      return {AcousticMaterial::glass_lamp,    0.97f, 1.00f, 1.10f, false};
        case green_lamp:    return {AcousticMaterial::glass_lamp,    1.00f, 1.00f, 1.10f, false};
        case blue_lamp:     return {AcousticMaterial::glass_lamp,    1.04f, 1.00f, 1.12f, false};

        case water:         return {AcousticMaterial::water_liquid,  1.00f, 1.00f, 1.00f, false};
        default:            return {AcousticMaterial::stone,         1.00f, 1.00f, 1.00f, false};
    }
}

const char* music_track_slug(MusicTrack track) noexcept {
    switch (track) {
        case MusicTrack::pre_alpha_overture: return "pre_alpha_overture";
        case MusicTrack::wooden_hearth:      return "wooden_hearth";
        case MusicTrack::morning_meadows:    return "morning_meadows";
        case MusicTrack::birch_breeze:       return "birch_breeze";
        case MusicTrack::ripples_on_water:   return "ripples_on_water";
        case MusicTrack::amber_sandstone:    return "amber_sandstone";
        case MusicTrack::starlight_valley:   return "starlight_valley";
        case MusicTrack::lunar_lanterns:     return "lunar_lanterns";
        case MusicTrack::crystal_caverns:    return "crystal_caverns";
        case MusicTrack::ancient_depths:     return "ancient_depths";
        case MusicTrack::snowfall_peaks:     return "snowfall_peaks";
        case MusicTrack::aurora_glacier:     return "aurora_glacier";
        default:                             return "pre_alpha_overture";
    }
}

const char* music_track_filename(MusicTrack track) noexcept {
    switch (track) {
        case MusicTrack::pre_alpha_overture: return "01_pre_alpha_overture.wav";
        case MusicTrack::wooden_hearth:      return "02_wooden_hearth.wav";
        case MusicTrack::morning_meadows:    return "03_morning_meadows.wav";
        case MusicTrack::birch_breeze:       return "04_birch_breeze.wav";
        case MusicTrack::ripples_on_water:   return "05_ripples_on_water.wav";
        case MusicTrack::amber_sandstone:    return "06_amber_sandstone.wav";
        case MusicTrack::starlight_valley:   return "07_starlight_valley.wav";
        case MusicTrack::lunar_lanterns:     return "08_lunar_lanterns.wav";
        case MusicTrack::crystal_caverns:    return "09_crystal_caverns.wav";
        case MusicTrack::ancient_depths:     return "10_ancient_depths.wav";
        case MusicTrack::snowfall_peaks:     return "11_snowfall_peaks.wav";
        case MusicTrack::aurora_glacier:     return "12_aurora_glacier.wav";
        default:                             return "01_pre_alpha_overture.wav";
    }
}

const char* music_track_title(MusicTrack track) noexcept {
    switch (track) {
        case MusicTrack::pre_alpha_overture: return "Zero Point (Pre-Alpha Overture)";
        case MusicTrack::wooden_hearth:      return "Warmth of Timber & Rain";
        case MusicTrack::morning_meadows:    return "Morning Dew on Silent Hills";
        case MusicTrack::birch_breeze:       return "Sunbeams Through Birch Leaves";
        case MusicTrack::ripples_on_water:   return "Ripples on Still Water";
        case MusicTrack::amber_sandstone:    return "Amber Wind Over Sandstone";
        case MusicTrack::starlight_valley:   return "Drifting Beneath Quiet Stars";
        case MusicTrack::lunar_lanterns:     return "Lanterns on Sleeping Water";
        case MusicTrack::crystal_caverns:    return "Echoes in Deep Stone";
        case MusicTrack::ancient_depths:     return "Glowworms in Basalt Vaults";
        case MusicTrack::snowfall_peaks:     return "Where Clouds Touch the Pines";
        case MusicTrack::aurora_glacier:     return "Aurora Over Frozen Pines";
        default:                             return "Zero Point (Pre-Alpha Overture)";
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

float hermite4(float frac, float ym1, float y0, float y1, float y2) noexcept {
    const float c0 = y0;
    const float c1 = 0.5f * (y1 - ym1);
    const float c2 = ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
    const float c3 = 0.5f * (y2 - ym1) + 1.5f * (y0 - y1);
    return ((c3 * frac + c2) * frac + c1) * frac + c0;
}

bool load_wav_file_48k_ex(const std::filesystem::path& path,
                          AudioClip& out,
                          bool preserve_stereo,
                          bool circular_wrap = false) noexcept {
    try {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in) return false;
        const auto sz_pos = in.tellg();
        if (sz_pos < 44 || sz_pos > 96 * 1024 * 1024) return false;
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

        auto decode_sample = [&](const std::uint8_t* sp) noexcept -> float {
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
            return std::clamp(v, -1.0f, 1.0f);
        };

        const int out_ch = preserve_stereo ? 2 : 1;
        std::vector<float> src_buf(src_frames * static_cast<std::size_t>(out_ch), 0.0f);

        if (out_ch == 1) {
            const float ch_norm = 1.0f / static_cast<float>(num_channels);
            for (std::size_t f = 0; f < src_frames; ++f) {
                float sum = 0.0f;
                for (std::uint16_t c = 0; c < num_channels; ++c) {
                    sum += decode_sample(data_ptr + f * frame_stride + c * bytes_per_sample);
                }
                src_buf[f] = sum * ch_norm;
            }
        } else {
            for (std::size_t f = 0; f < src_frames; ++f) {
                const float l = decode_sample(data_ptr + f * frame_stride);
                const float r = (num_channels >= 2)
                    ? decode_sample(data_ptr + f * frame_stride + bytes_per_sample)
                    : l;
                src_buf[f * 2]     = l;
                src_buf[f * 2 + 1] = r;
            }
        }

        AudioClip decoded;
        decoded.channels = out_ch;
        if (sample_rate == static_cast<std::uint32_t>(AudioEngine::kSampleRate)) {
            decoded.samples = std::move(src_buf);
        } else {
            const double ratio = static_cast<double>(sample_rate) / static_cast<double>(AudioEngine::kSampleRate);
            const std::size_t dst_frames = std::max<std::size_t>(
                4, static_cast<std::size_t>(std::llround(static_cast<double>(src_frames) / ratio)));
            decoded.samples.resize(dst_frames * static_cast<std::size_t>(out_ch));
            for (int c = 0; c < out_ch; ++c) {
                auto at_ch = [&](long long idx) noexcept -> float {
                    if (circular_wrap) {
                        // Circular wrap for seamless ambience loops!
                        long long wrapped = idx % static_cast<long long>(src_frames);
                        if (wrapped < 0) wrapped += static_cast<long long>(src_frames);
                        return src_buf[static_cast<std::size_t>(wrapped) * static_cast<std::size_t>(out_ch) + static_cast<std::size_t>(c)];
                    }
                    if (idx < 0) return src_buf[static_cast<std::size_t>(c)];
                    if (static_cast<std::size_t>(idx) >= src_frames) {
                        return src_buf[(src_frames - 1) * static_cast<std::size_t>(out_ch) + static_cast<std::size_t>(c)];
                    }
                    return src_buf[static_cast<std::size_t>(idx) * static_cast<std::size_t>(out_ch) + static_cast<std::size_t>(c)];
                };
                for (std::size_t d = 0; d < dst_frames; ++d) {
                    const double src_pos = static_cast<double>(d) * ratio;
                    const auto i0 = static_cast<long long>(std::floor(src_pos));
                    const float frac = static_cast<float>(src_pos - static_cast<double>(i0));
                    decoded.samples[d * static_cast<std::size_t>(out_ch) + static_cast<std::size_t>(c)] = std::clamp(
                        hermite4(frac, at_ch(i0 - 1), at_ch(i0), at_ch(i0 + 1), at_ch(i0 + 2)),
                        -1.0f, 1.0f);
                }
            }
        }
        compute_clip_metrics(decoded);
        out = std::move(decoded);
        return true;
    } catch (...) {
        return false;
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
        default:                                   return "walk";
    }
}

const char* material_action_legacy_alias(MaterialSoundAction act) noexcept {
    switch (act) {
        case MaterialSoundAction::footstep_walk: return "step";
        case MaterialSoundAction::land_light:    return "land";
        case MaterialSoundAction::dig_hit:       return "hit";
        default:                                 return nullptr;
    }
}

const char* world_effect_slug(WorldSoundEffect eff) noexcept {
    switch (eff) {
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

const char* world_effect_legacy_alias(WorldSoundEffect eff) noexcept {
    switch (eff) {
        case WorldSoundEffect::water_flow_place:        return "water_flow";
        case WorldSoundEffect::physics_tree_crack_fall: return "tree_crack_fall";
        case WorldSoundEffect::physics_rock_fracture:   return "rock_fracture";
        case WorldSoundEffect::physics_ice_crack:       return "ice_crack";
        case WorldSoundEffect::physics_wood_impact:     return "wood_impact";
        case WorldSoundEffect::physics_rock_impact:     return "rock_impact";
        case WorldSoundEffect::physics_canopy_crush:    return "canopy_crush";
        case WorldSoundEffect::physics_water_impact:    return "water_impact";
        case WorldSoundEffect::physics_scrape_roll:     return "scrape_roll";
        case WorldSoundEffect::physics_air_whoosh:      return "air_whoosh";
        case WorldSoundEffect::physics_grain_slide:     return "grain_slide";
        case WorldSoundEffect::player_cloth_rustle:     return "cloth_rustle";
        case WorldSoundEffect::player_arm_swing:        return "arm_swing";
        case WorldSoundEffect::player_flight_toggle:    return "flight_toggle";
        default:                                        return nullptr;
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

struct SoundBank {
    std::array<std::array<std::vector<AudioClip>, material_sound_action_count>, acoustic_material_count> material_clips{};
    std::array<std::vector<AudioClip>, world_sound_effect_count> effect_clips{};
    std::array<AudioClip, ambience_loop_count> ambience_loops{};
    std::array<std::filesystem::path, music_track_count> music_paths{};
    std::array<bool, music_track_count> music_overridden_by_pack{};
    std::size_t total_clips = 0;
    std::size_t music_tracks_resolved = 0;
    std::size_t wav_overrides = 0;
};

enum class VoiceCategory : std::uint8_t {
    world = 0,
    ui = 1,
    ambience_event = 2,
    player = 3
};

struct QueuedVoiceCmd {
    const AudioClip* clip = nullptr;
    std::shared_ptr<const SoundBank> bank_owner;
    SoundPlayParams params{};
    VoiceCategory category = VoiceCategory::world;
    float brightness = 1.0f;
};

struct ActiveVoice {
    bool active = false;
    const AudioClip* clip = nullptr;
    std::shared_ptr<const SoundBank> bank_owner;
    double cursor = 0.0;
    double rate = 1.0;
    VoiceCategory category = VoiceCategory::world;
    SoundPlayParams params{};
    float brightness = 1.0f;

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

// Pure WAV-driven environmental mixer: streams the 6 seamless `.wav` loops from `SoundBank`
// (fully replaceable by resource packs!) with smooth wind-gust breathing, 3D canopy/brook panning,
// and triggers `.wav` wildlife/cave-drip clips on the render bus.
class WavAmbiencePlayer {
public:
    WavAmbiencePlayer() : rng_(0xA3B195354A39B70DULL) {
        gust_macro_lp_.set_cutoff(0.18f);
        gust_l_lp_.set_cutoff(0.55f);
        gust_r_lp_.set_cutoff(0.55f);
    }

    struct SpawnedMicroClip {
        const AudioClip* clip = nullptr;
        float gain_l = 0.0f;
        float gain_r = 0.0f;
        float rev_send = 0.0f;
        double rate = 1.0;
    };

    void tick(const SoundBank& bank,
              const AudioEnvironmentState& env,
              const AudioListenerState& listener,
              float gain_scale,
              float& out_l,
              float& out_r,
              float& rev_l,
              float& rev_r) noexcept {
        if ((ctrl_counter_++ & 63u) == 0u) {
            gust_macro_ = std::clamp(0.45f + 0.72f * gust_macro_lp_.tick(rng_.bipolar() * 2.2f), 0.08f, 1.35f);
            gust_l_ = std::clamp(0.76f + 0.48f * gust_l_lp_.tick(rng_.bipolar() * 1.8f), 0.25f, 1.35f);
            gust_r_ = std::clamp(0.76f + 0.48f * gust_r_lp_.tick(rng_.bipolar() * 1.8f), 0.25f, 1.35f);

            const float target_wind = env.sky_openness * env.wind_exposure * (listener.underwater ? 0.0f : 1.0f);
            const float target_ridge = target_wind * std::clamp((env.altitude_m - 16.0f) / 36.0f, 0.0f, 1.0f);
            const float target_leaf = env.wood_foliage_ratio * (0.20f + 0.80f * env.wind_exposure) * env.sky_openness;
            const float target_water = env.water_proximity * (listener.underwater ? 0.15f : 1.0f);
            const float target_cave = env.cave_enclosure * (1.0f - env.sky_openness * 0.85f);
            const float target_speed = std::clamp((env.player_air_speed - 48.0f) / 150.0f, 0.0f, 1.0f);

            constexpr float s = 0.025f;
            sm_wind_  += s * (target_wind - sm_wind_);
            sm_ridge_ += s * (target_ridge - sm_ridge_);
            sm_leaf_  += s * (target_leaf - sm_leaf_);
            sm_water_ += s * (target_water - sm_water_);
            sm_cave_  += s * (target_cave - sm_cave_);
            sm_speed_ += 0.06f * (target_speed - sm_speed_);

            auto calc_pan = [&](const AudioVec3& dir, float& pl, float& pr) {
                const double dot_r = dir.x * listener.right.x + dir.y * listener.right.y + dir.z * listener.right.z;
                const float az = std::clamp(static_cast<float>(dot_r) * 0.65f, -0.75f, 0.75f);
                const float ang = (az + 1.0f) * (dsp::kPi * 0.25f);
                pl = std::cos(ang);
                pr = std::sin(ang);
            };
            calc_pan(env.foliage_dir, leaf_pan_l_, leaf_pan_r_);
            calc_pan(env.water_dir, water_pan_l_, water_pan_r_);

            schedule_wildlife_events(bank, env, listener.underwater);
        }

        float l = 0.0f, r = 0.0f, rl = 0.0f, rr = 0.0f;

        auto sample_loop = [&](AmbienceLoop id, double rate, float gl, float gr) {
            if (gl <= 0.0004f && gr <= 0.0004f) return;
            const auto idx = static_cast<std::size_t>(id);
            const AudioClip& clip = bank.ambience_loops[idx];
            const std::size_t nf = clip.frame_count();
            if (nf < 4 || clip.channels < 1) return;

            double& cur = loop_cursors_[idx];
            if (cur >= static_cast<double>(nf) || cur < 0.0) cur = 0.0;
            const auto i0 = static_cast<std::size_t>(cur);
            const std::size_t i1 = (i0 + 1 < nf) ? (i0 + 1) : 0;
            const float frac = static_cast<float>(cur - static_cast<double>(i0));
            cur += rate;
            if (cur >= static_cast<double>(nf)) cur -= static_cast<double>(nf);

            if (clip.channels >= 2) {
                const float sl = clip.samples[i0 * 2]     + frac * (clip.samples[i1 * 2]     - clip.samples[i0 * 2]);
                const float sr = clip.samples[i0 * 2 + 1] + frac * (clip.samples[i1 * 2 + 1] - clip.samples[i0 * 2 + 1]);
                l += sl * gl;
                r += sr * gr;
            } else {
                const float sm = clip.samples[i0] + frac * (clip.samples[i1] - clip.samples[i0]);
                l += sm * gl;
                r += sm * gr;
            }
        };

        if (listener.underwater) {
            sample_loop(AmbienceLoop::underwater, 1.0, 0.22f, 0.22f);
        } else {
            const float wind_g = sm_wind_ * gust_macro_ * 0.16f + sm_speed_ * sm_speed_ * 0.24f;
            sample_loop(AmbienceLoop::wind_valley, 0.96 + 0.10 * gust_macro_, wind_g * gust_l_, wind_g * gust_r_);
            sample_loop(AmbienceLoop::wind_ridge, 0.98 + 0.08 * gust_macro_, sm_ridge_ * 0.12f * gust_l_, sm_ridge_ * 0.12f * gust_r_);

            const float breeze = (0.20f + 0.80f * gust_macro_) * sm_leaf_ * 0.20f;
            sample_loop(AmbienceLoop::forest_leaves, 1.0, breeze * leaf_pan_l_, breeze * leaf_pan_r_);

            const float brook_g = sm_water_ * 0.18f;
            sample_loop(AmbienceLoop::brook_water, 1.0, brook_g * water_pan_l_, brook_g * water_pan_r_);

            const float cave_g = sm_cave_ * (env.volcanic_depths ? 0.22f : 0.09f);
            sample_loop(AmbienceLoop::cave_air, env.volcanic_depths ? 0.78 : 1.0, cave_g, cave_g * 0.95f);
        }

        // Render active discrete wildlife / cave-drip WAV micro-voices
        for (auto& mv : micro_voices_) {
            if (!mv.active || !mv.clip) continue;
            const std::size_t nf = mv.clip->frame_count();
            const auto i0 = static_cast<std::size_t>(mv.cursor);
            if (i0 + 1 >= nf) {
                mv.active = false;
                continue;
            }
            const float frac = static_cast<float>(mv.cursor - static_cast<double>(i0));
            float s = 0.0f;
            if (mv.clip->channels == 1) {
                s = mv.clip->samples[i0] + frac * (mv.clip->samples[i0 + 1] - mv.clip->samples[i0]);
            } else {
                const float l0 = mv.clip->samples[i0 * 2], r0 = mv.clip->samples[i0 * 2 + 1];
                const float l1 = mv.clip->samples[(i0 + 1) * 2], r1 = mv.clip->samples[(i0 + 1) * 2 + 1];
                s = 0.5f * ((l0 + frac * (l1 - l0)) + (r0 + frac * (r1 - r0)));
            }
            mv.cursor += mv.rate;
            const float ml = s * mv.gain_l;
            const float mr = s * mv.gain_r;
            l  += ml;
            r  += mr;
            rl += ml * mv.rev_send;
            rr += mr * mv.rev_send;
        }

        out_l = l * gain_scale;
        out_r = r * gain_scale;
        rev_l = rl * gain_scale;
        rev_r = rr * gain_scale;
    }

    void on_bank_swapped(const SoundBank& new_bank) noexcept {
        for (auto& mv : micro_voices_) {
            mv.active = false;
            mv.clip = nullptr;
        }
        for (std::size_t li = 0; li < ambience_loop_count; ++li) {
            const std::size_t n = new_bank.ambience_loops[li].frame_count();
            if (n == 0 || loop_cursors_[li] >= static_cast<double>(n)) {
                loop_cursors_[li] = 0.0;
            }
        }
    }

private:
    struct MicroVoice {
        bool active = false;
        const AudioClip* clip = nullptr;
        double cursor = 0.0;
        double rate = 1.0;
        float gain_l = 0.0f;
        float gain_r = 0.0f;
        float rev_send = 0.0f;
    };

    void spawn_micro(const std::vector<AudioClip>& pool, float amp, float pan, float rev_send, float pitch_min, float pitch_max) noexcept {
        if (pool.empty()) return;
        for (auto& mv : micro_voices_) {
            if (!mv.active) {
                mv.active = true;
                mv.clip = &pool[static_cast<std::size_t>(rng_.next_u64() % pool.size())];
                mv.cursor = 0.0;
                mv.rate = static_cast<double>(rng_.range(pitch_min, pitch_max));
                const float ang = (std::clamp(pan, -1.0f, 1.0f) + 1.0f) * (dsp::kPi * 0.25f);
                mv.gain_l = std::cos(ang) * amp;
                mv.gain_r = std::sin(ang) * amp;
                mv.rev_send = rev_send;
                return;
            }
        }
    }

    void schedule_wildlife_events(const SoundBank& bank, const AudioEnvironmentState& env, bool underwater) noexcept {
        if (underwater) return;
        constexpr float dt = 64.0f * dsp::kInvSampleRate;
        if (bird_cooldown_ > 0.0f) bird_cooldown_ -= dt;
        if (cricket_cooldown_ > 0.0f) cricket_cooldown_ -= dt;
        if (drip_cooldown_ > 0.0f) drip_cooldown_ -= dt;

        // Cave stalactite drips & subtle brook plinks
        const float cave_rate = sm_cave_ * (1.0f - env.ice_wall_ratio * 0.65f) * 0.75f;
        if (drip_cooldown_ <= 0.0f && cave_rate > 0.02f && rng_.uniform01() < cave_rate * dt) {
            drip_cooldown_ = rng_.range(0.45f, 1.35f);
            spawn_micro(bank.effect_clips[static_cast<std::size_t>(WorldSoundEffect::ambience_cave_drip)],
                        rng_.range(0.08f, 0.16f), rng_.range(-0.85f, 0.85f), 1.55f, 0.86f, 1.18f);
        }

        // Daytime woodland birds & occasional woodpecker
        if (env.sky_openness > 0.55f && env.day_factor > 0.35f &&
            env.temperature > 0.22f && env.temperature < 0.88f && bird_cooldown_ <= 0.0f) {
            const float b_rate = (0.12f + 0.45f * sm_leaf_) * env.day_factor;
            if (rng_.uniform01() < b_rate * dt) {
                bird_cooldown_ = rng_.range(1.6f, 4.2f);
                spawn_micro(bank.effect_clips[static_cast<std::size_t>(WorldSoundEffect::ambience_bird_call)],
                            rng_.range(0.045f, 0.095f), rng_.range(-0.85f, 0.85f), 1.15f, 0.90f, 1.12f);
            } else if (sm_leaf_ > 0.45f && rng_.uniform01() < 0.10f * dt) {
                bird_cooldown_ = rng_.range(3.5f, 7.5f);
                spawn_micro(bank.effect_clips[static_cast<std::size_t>(WorldSoundEffect::ambience_woodpecker)],
                            rng_.range(0.055f, 0.105f), rng_.range(-0.85f, 0.85f), 1.25f, 0.92f, 1.08f);
            }
        }

        // Warm night meadow crickets
        if (env.sky_openness > 0.55f && env.day_factor < 0.45f &&
            env.temperature > 0.36f && env.humidity > 0.25f && cricket_cooldown_ <= 0.0f) {
            const float night_f = std::max(0.0f, 1.0f - env.day_factor * 2.0f);
            if (rng_.uniform01() < night_f * 2.2f * dt) {
                cricket_cooldown_ = rng_.range(0.22f, 0.65f);
                const float pan = (rng_.next_u64() & 1ULL) ? rng_.range(-0.85f, -0.20f) : rng_.range(0.20f, 0.85f);
                spawn_micro(bank.effect_clips[static_cast<std::size_t>(WorldSoundEffect::ambience_cricket)],
                            rng_.range(0.035f, 0.075f), pan, 0.35f, 0.95f, 1.06f);
            }
        }
    }

    dsp::Rng rng_;
    dsp::OnePoleLP gust_macro_lp_{}, gust_l_lp_{}, gust_r_lp_{};
    std::array<double, ambience_loop_count> loop_cursors_{};
    std::array<MicroVoice, 6> micro_voices_{};
    std::uint32_t ctrl_counter_ = 0;
    float gust_macro_ = 0.5f, gust_l_ = 0.7f, gust_r_ = 0.7f;
    float sm_wind_ = 0.0f, sm_ridge_ = 0.0f, sm_leaf_ = 0.0f, sm_water_ = 0.0f, sm_cave_ = 0.0f, sm_speed_ = 0.0f;
    float leaf_pan_l_ = 0.707f, leaf_pan_r_ = 0.707f;
    float water_pan_l_ = 0.707f, water_pan_r_ = 0.707f;
    float bird_cooldown_ = 0.0f, cricket_cooldown_ = 0.0f, drip_cooldown_ = 0.0f;
};

std::filesystem::path resolve_default_assets_dir(const std::filesystem::path& assets_dir) {
    std::error_code ec;
    if (!assets_dir.empty() && std::filesystem::exists(assets_dir / "sounds", ec)) {
        return assets_dir;
    }
    for (const char* cand : {"assets", "../assets", "../../assets"}) {
        std::filesystem::path p(cand);
        if (std::filesystem::exists(p / "sounds", ec)) return p;
    }
    return assets_dir;
}

bool probe_wav_header_valid(const std::filesystem::path& path) noexcept {
    try {
        music::WavMusicStreamer probe;
        return probe.open(path);
    } catch (...) {
        return false;
    }
}

void scan_sound_directory_into_bank(const std::filesystem::path& root,
                                    SoundBank& bank,
                                    bool count_as_override) {
    if (root.empty()) return;
    const std::filesystem::path snd_dir = root / "sounds";
    std::error_code ec;

    auto try_load_series = [&](const std::filesystem::path& sub,
                               const std::string& primary_stem,
                               const char* legacy_stem,
                               std::vector<AudioClip>& dest) {
        std::vector<AudioClip> custom;
        auto scan_stem = [&](const std::string& stem) {
            const auto single = sub / (stem + ".wav");
            AudioClip loaded;
            if (std::filesystem::exists(single, ec) && load_wav_file_48k_ex(single, loaded, false, false)) {
                custom.push_back(std::move(loaded));
            }
            for (int k = 1; k <= 8; ++k) {
                const auto numbered = sub / (stem + "_" + std::to_string(k) + ".wav");
                AudioClip lk;
                if (std::filesystem::exists(numbered, ec) && load_wav_file_48k_ex(numbered, lk, false, false)) {
                    custom.push_back(std::move(lk));
                }
            }
        };
        scan_stem(primary_stem);
        if (custom.empty() && legacy_stem != nullptr) {
            scan_stem(legacy_stem);
        }
        if (!custom.empty()) {
            if (count_as_override) bank.wav_overrides += custom.size();
            dest = std::move(custom);
        }
    };

    if (std::filesystem::exists(snd_dir, ec)) {
        const auto mat_dir = snd_dir / "materials";
        if (std::filesystem::exists(mat_dir, ec)) {
            for (std::size_t m = 0; m < acoustic_material_count; ++m) {
                const std::string m_slug = material_family_slug(static_cast<AcousticMaterial>(m));
                for (std::size_t act = 0; act < material_sound_action_count; ++act) {
                    const auto action_enum = static_cast<MaterialSoundAction>(act);
                    const std::string primary = m_slug + "_" + material_action_slug(action_enum);
                    const char* alias_act = material_action_legacy_alias(action_enum);
                    const std::string legacy = alias_act ? (m_slug + "_" + alias_act) : std::string{};
                    try_load_series(mat_dir, primary, alias_act ? legacy.c_str() : nullptr, bank.material_clips[m][act]);
                }
            }
        }

        const auto eff_dir = snd_dir / "effects";
        if (std::filesystem::exists(eff_dir, ec)) {
            for (std::size_t e = 0; e < world_sound_effect_count; ++e) {
                const auto eff_enum = static_cast<WorldSoundEffect>(e);
                try_load_series(eff_dir, world_effect_slug(eff_enum), world_effect_legacy_alias(eff_enum), bank.effect_clips[e]);
            }
        }

        const auto amb_dir = snd_dir / "ambience";
        if (std::filesystem::exists(amb_dir, ec)) {
            for (std::size_t l = 0; l < ambience_loop_count; ++l) {
                const auto loop_enum = static_cast<AmbienceLoop>(l);
                const auto p = amb_dir / (std::string(ambience_loop_slug(loop_enum)) + ".wav");
                AudioClip loaded;
                if (std::filesystem::exists(p, ec) && load_wav_file_48k_ex(p, loaded, true, true)) {
                    if (count_as_override) ++bank.wav_overrides;
                    bank.ambience_loops[l] = std::move(loaded);
                }
            }
        }
    }

    // Streamed stereo music tracks in <root>/music/ or <root>/sounds/music/:
    // Accepts both album-numbered `<NN>_<slug>.wav` (e.g. `03_morning_meadows.wav` in `assets/music/`)
    // and clean `<slug>.wav` (e.g. `morning_meadows.wav` in resource packs!).
    for (const auto& mus_dir : {root / "music", snd_dir / "music"}) {
        if (!std::filesystem::exists(mus_dir, ec)) continue;
        for (std::size_t t = 0; t < music_track_count; ++t) {
            const auto trk = static_cast<MusicTrack>(t);
            const std::array<std::filesystem::path, 2> candidates = {
                mus_dir / (std::string(music_track_slug(trk)) + ".wav"),
                mus_dir / music_track_filename(trk)
            };
            for (const auto& cand : candidates) {
                if (std::filesystem::exists(cand, ec) && probe_wav_header_valid(cand)) {
                    if (count_as_override && !bank.music_overridden_by_pack[t]) {
                        ++bank.wav_overrides;
                        bank.music_overridden_by_pack[t] = true;
                    }
                    bank.music_paths[t] = cand;
                    break;
                }
            }
        }
    }
}

void recompute_bank_totals(SoundBank& bank) noexcept {
    std::size_t count = 0;
    for (const auto& fam : bank.material_clips) {
        for (const auto& act : fam) count += act.size();
    }
    for (const auto& eff : bank.effect_clips) count += eff.size();
    for (const auto& lp : bank.ambience_loops) {
        if (!lp.samples.empty()) ++count;
    }
    std::size_t mus_count = 0;
    for (const auto& mp : bank.music_paths) {
        if (!mp.empty()) ++mus_count;
    }
    bank.music_tracks_resolved = mus_count;
    bank.total_clips = count;
}

} // namespace

bool load_wav_file_48k(const std::filesystem::path& path, AudioClip& out) noexcept {
    return load_wav_file_48k_ex(path, out, false, false);
}

struct AudioEngine::Impl {
    std::filesystem::path cached_assets_dir_;
    std::shared_ptr<SoundBank> base_bank_;
    std::shared_ptr<const SoundBank> active_bank_;
    mutable std::mutex bank_mutex_;

    std::atomic<bool> initialized_{false};
    std::atomic<bool> paused_{false};

    mutable std::mutex cmd_mutex_;
    std::array<QueuedVoiceCmd, 256> cmd_queue_{};
    std::size_t cmd_count_ = 0;

    AudioVolumeSettings volumes_{};
    AudioListenerState listener_{};
    AudioEnvironmentState env_{};

    dsp::Rng trigger_rng_{0x70FC1EAA98765432ULL};
    std::array<std::array<std::uint8_t, material_sound_action_count>, acoustic_material_count> last_mat_var_{};
    std::array<std::uint8_t, world_sound_effect_count> last_eff_var_{};

    std::array<ActiveVoice, AudioEngine::kMaxVoices> voices_{};
    std::shared_ptr<const SoundBank> render_bank_keepalive_;
    WavAmbiencePlayer ambience_player_{};
    std::unique_ptr<music::MusicDirector> music_director_ = std::make_unique<music::MusicDirector>();
    std::atomic<int> pending_music_track_{-1};
    std::atomic<bool> music_playing_stat_{false};
    std::atomic<std::uint8_t> current_music_track_stat_{0};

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

    void load_base_and_pack(const std::filesystem::path& assets_dir,
                            const std::filesystem::path& pack_dir) {
        const auto resolved_assets = resolve_default_assets_dir(assets_dir);
        if (!base_bank_ || resolved_assets != cached_assets_dir_) {
            auto base = std::make_shared<SoundBank>();
            scan_sound_directory_into_bank(resolved_assets, *base, false);
            recompute_bank_totals(*base);
            cached_assets_dir_ = resolved_assets;
            base_bank_ = std::move(base);
        }

        auto merged = std::make_shared<SoundBank>(*base_bank_);
        merged->wav_overrides = 0;
        merged->music_overridden_by_pack.fill(false);
        if (!pack_dir.empty()) {
            scan_sound_directory_into_bank(pack_dir, *merged, true);
        }
        recompute_bank_totals(*merged);

        std::lock_guard lock(bank_mutex_);
        active_bank_ = std::move(merged);
    }

    void enqueue_clip(const AudioClip* clip,
                      std::shared_ptr<const SoundBank> bank_owner,
                      const SoundPlayParams& params,
                      VoiceCategory cat,
                      float brightness) {
        if (!clip || clip->samples.empty() || params.gain <= 0.0002f) return;
        std::lock_guard lock(cmd_mutex_);
        if (cmd_count_ < cmd_queue_.size()) {
            cmd_queue_[cmd_count_++] = QueuedVoiceCmd{clip, std::move(bank_owner), params, cat, brightness};
        }
    }
};

AudioEngine::AudioEngine() : impl_(std::make_unique<Impl>()) {}
AudioEngine::~AudioEngine() = default;

void AudioEngine::init(const std::filesystem::path& assets_dir,
                       const std::filesystem::path& pack_dir) {
    impl_->load_base_and_pack(assets_dir, pack_dir);
    impl_->initialized_.store(true, std::memory_order_release);
}

void AudioEngine::reload_overrides(const std::filesystem::path& assets_dir,
                                   const std::filesystem::path& pack_dir) {
    impl_->load_base_and_pack(assets_dir, pack_dir);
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
    impl_->volumes_.music    = std::clamp(volumes.music,    0.0f, 1.5f);
    impl_->volumes_.players  = std::clamp(volumes.players,  0.0f, 1.5f);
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
        micro_pitch = impl_->trigger_rng_.range(0.962f, 1.038f);
        micro_gain  = impl_->trigger_rng_.range(0.92f, 1.06f);
    }

    SoundPlayParams p = params;
    p.pitch = std::clamp(p.pitch * micro_pitch, 0.45f, 2.25f);
    p.gain  = std::clamp(p.gain * micro_gain, 0.0f, 3.0f);
    const bool is_player_action = (action == MaterialSoundAction::footstep_walk ||
                                   action == MaterialSoundAction::footstep_sprint ||
                                   action == MaterialSoundAction::footstep_sneak ||
                                   action == MaterialSoundAction::jump_takeoff ||
                                   action == MaterialSoundAction::land_light ||
                                   action == MaterialSoundAction::land_heavy);
    const AudioClip* chosen_clip = &vars[pick];
    impl_->enqueue_clip(chosen_clip, std::move(bank), p, is_player_action ? VoiceCategory::player : VoiceCategory::world, 1.0f);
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

    const bool is_ui = (effect >= WorldSoundEffect::ui_hover && effect <= WorldSoundEffect::ui_world_enter);
    const bool is_amb = (effect >= WorldSoundEffect::ambience_bird_call && effect <= WorldSoundEffect::ambience_cave_drip);
    const bool is_player_fx = (effect >= WorldSoundEffect::player_cloth_rustle && effect <= WorldSoundEffect::player_flight_toggle) ||
                              (effect >= WorldSoundEffect::water_enter_small && effect <= WorldSoundEffect::water_emerge);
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
    const VoiceCategory cat = is_ui        ? VoiceCategory::ui
                            : is_amb       ? VoiceCategory::ambience_event
                            : is_player_fx ? VoiceCategory::player
                                           : VoiceCategory::world;
    const AudioClip* chosen_clip = &vars[pick];
    impl_->enqueue_clip(chosen_clip, std::move(bank), p, cat, 1.0f);
}

void AudioEngine::play_ui(WorldSoundEffect ui_effect, float gain, float pitch) {
    SoundPlayParams p{};
    p.spatial = false;
    p.gain = gain;
    p.pitch = pitch;
    p.reverb_send = 0.0f;
    play_effect(ui_effect, p);
}

void AudioEngine::trigger_music_track(MusicTrack track) {
    if (static_cast<std::size_t>(track) >= music_track_count) return;
    impl_->pending_music_track_.store(static_cast<int>(track), std::memory_order_release);
}

bool AudioEngine::is_music_playing() const noexcept {
    return impl_->music_playing_stat_.load(std::memory_order_relaxed);
}

MusicTrack AudioEngine::current_music_track() const noexcept {
    return static_cast<MusicTrack>(impl_->current_music_track_stat_.load(std::memory_order_relaxed));
}

AudioClip AudioEngine::render_music_track_offline(MusicTrack track, float max_seconds) {
    AudioClip out;
    out.channels = 2;
    if (static_cast<std::size_t>(track) >= music_track_count) return out;

    std::array<std::filesystem::path, music_track_count> empty_paths{};
    auto director = std::make_unique<music::MusicDirector>();
    director->start_track(track, &empty_paths, true);

    AudioEnvironmentState env{};
    const std::size_t hard_cap_frames = (max_seconds > 0.0f)
        ? static_cast<std::size_t>(std::ceil(max_seconds * static_cast<float>(kSampleRate)))
        : static_cast<std::size_t>(kSampleRate) * 240u;

    out.samples.reserve(std::min<std::size_t>(hard_cap_frames, static_cast<std::size_t>(kSampleRate) * 180u) * 2u);

    dsp::DcBlocker dc_l{}, dc_r{};
    std::array<float, 512> blk_l{}, blk_r{};
    std::size_t rendered = 0;
    while (director->is_playing() && rendered < hard_cap_frames) {
        const std::size_t chunk = std::min<std::size_t>(512, hard_cap_frames - rendered);
        std::fill(blk_l.begin(), blk_l.begin() + chunk, 0.0f);
        std::fill(blk_r.begin(), blk_r.begin() + chunk, 0.0f);
        director->render_block(env, &empty_paths, 1.0f, false, blk_l.data(), blk_r.data(), chunk, false);
        for (std::size_t i = 0; i < chunk; ++i) {
            out.samples.push_back(dsp::soft_saturate(dc_l.tick(blk_l[i])));
            out.samples.push_back(dsp::soft_saturate(dc_r.tick(blk_r[i])));
        }
        rendered += chunk;
    }

    // Smooth click-free fade-out when truncated by max_seconds
    if (max_seconds > 0.0f && out.frame_count() > 2400) {
        const std::size_t nf = out.frame_count();
        const std::size_t fade = std::min<std::size_t>(nf / 4, static_cast<std::size_t>(kSampleRate * 2));
        for (std::size_t i = 0; i < fade; ++i) {
            const float g = 0.5f - 0.5f * std::cos(dsp::kPi * static_cast<float>(i) / static_cast<float>(fade));
            const std::size_t f = nf - 1 - i;
            out.samples[f * 2]     *= g;
            out.samples[f * 2 + 1] *= g;
        }
    }

    compute_clip_metrics(out);
    return out;
}

void AudioEngine::mix_stereo(float* out_interleaved_lr, std::size_t frames) noexcept {
    if (!out_interleaved_lr || frames == 0) return;
    std::fill(out_interleaved_lr, out_interleaved_lr + frames * 2, 0.0f);
    if (!initialized()) return;

    {
        std::unique_lock lock(impl_->bank_mutex_, std::try_to_lock);
        if (lock.owns_lock() && impl_->active_bank_ && impl_->render_bank_keepalive_ != impl_->active_bank_) {
            impl_->render_bank_keepalive_ = impl_->active_bank_;
            impl_->ambience_player_.on_bank_swapped(*impl_->render_bank_keepalive_);
        }
    }
    if (!impl_->render_bank_keepalive_) return;
    const SoundBank& bank = *impl_->render_bank_keepalive_;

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
        for (std::size_t i = 0; i < n_cmds; ++i) local_cmds[i] = std::move(impl_->cmd_queue_[i]);
        if (n_cmds < impl_->cmd_count_) {
            const std::size_t rem = impl_->cmd_count_ - n_cmds;
            for (std::size_t i = 0; i < rem; ++i) impl_->cmd_queue_[i] = std::move(impl_->cmd_queue_[n_cmds + i]);
            for (std::size_t i = rem; i < impl_->cmd_count_; ++i) impl_->cmd_queue_[i] = {};
            impl_->cmd_count_ = rem;
        } else {
            for (std::size_t i = 0; i < n_cmds; ++i) impl_->cmd_queue_[i] = {};
            impl_->cmd_count_ = 0;
        }
    }

    for (std::size_t ci = 0; ci < n_cmds; ++ci) {
        auto& cmd = local_cmds[ci];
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
            slot->bank_owner = std::move(cmd.bank_owner);
            slot->cursor = 0.0;
            slot->rate = std::clamp(static_cast<double>(cmd.params.pitch), 0.4, 2.5);
            slot->category = cmd.category;
            slot->params = cmd.params;
            slot->brightness = cmd.brightness;
            slot->reset_dsp();
        }
    }

    const bool is_paused = impl_->paused_.load(std::memory_order_acquire);

    const int req_trk = impl_->pending_music_track_.exchange(-1, std::memory_order_acq_rel);
    if (req_trk >= 0 && static_cast<std::size_t>(req_trk) < music_track_count && impl_->music_director_) {
        impl_->music_director_->start_track(static_cast<MusicTrack>(req_trk), &bank.music_paths, false);
    }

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
            impl_->fdn_reverb_.set_preset_target(2.15f, 6200.0f, 1.15f, 0.36f);
            break;
        case ReverbPreset::underwater:
            impl_->fdn_reverb_.set_preset_target(0.85f, 580.0f, 0.90f, 0.24f);
            break;
    }

    std::size_t offset = 0;
    while (offset < frames) {
        const std::size_t block = std::min<std::size_t>(64, frames - offset);
        const float inv_block = 1.0f / static_cast<float>(block);

        std::array<float, 64> world_bus_l{}, world_bus_r{};
        std::array<float, 64> rev_send_l{}, rev_send_r{};
        std::array<float, 64> ui_bus_l{}, ui_bus_r{};
        std::array<float, 64> music_bus_l{}, music_bus_r{};

        const float amb_gain = (is_paused || env.in_main_menu) ? 0.0f : vols.ambience;
        if (amb_gain > 0.0005f) {
            for (std::size_t i = 0; i < block; ++i) {
                float al = 0.0f, ar = 0.0f, rl = 0.0f, rr = 0.0f;
                impl_->ambience_player_.tick(bank, env, listener, amb_gain, al, ar, rl, rr);
                world_bus_l[i] += al;
                world_bus_r[i] += ar;
                rev_send_l[i]  += rl;
                rev_send_r[i]  += rr;
            }
        }

        if (impl_->music_director_) {
            impl_->music_director_->render_block(
                env, &bank.music_paths, vols.music, is_paused,
                music_bus_l.data(), music_bus_r.data(), block, true);
        }

        for (auto& v : impl_->voices_) {
            if (!v.active || !v.clip) continue;
            if (is_paused && v.category != VoiceCategory::ui) continue;

            const std::size_t total_frames = v.clip->frame_count();
            if (total_frames < 2 || v.cursor >= static_cast<double>(total_frames - 1)) {
                v.active = false;
                v.clip = nullptr;
                v.bank_owner.reset();
                continue;
            }

            float target_gl = 0.0f;
            float target_gr = 0.0f;
            float target_rev = 0.0f;
            float target_itd_l = 0.0f;
            float target_itd_r = 0.0f;

            const float cat_vol = (v.category == VoiceCategory::ui)             ? vols.ui
                                : (v.category == VoiceCategory::ambience_event) ? vols.ambience
                                : (v.category == VoiceCategory::player)         ? vols.players
                                                                                : vols.world;
            if (!v.params.spatial || v.category == VoiceCategory::ui) {
                const float g = v.params.gain * cat_vol * 0.7071f;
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

                const float ref_d = std::max(2.0f, v.params.ref_distance);
                const float max_d = std::max(ref_d + 10.0f, v.params.max_distance);
                const float d_f = static_cast<float>(dist);
                float dist_att = ref_d / (ref_d + std::max(0.0f, d_f - ref_d) * 0.88f);
                const float edge_fade = std::clamp((max_d - d_f) / (max_d * 0.22f), 0.0f, 1.0f);
                dist_att *= edge_fade;

                float azimuth = 0.0f;
                if (dist > 0.25) {
                    const double inv_d = 1.0 / dist;
                    const double ux = dx * inv_d, uy = dy * inv_d, uz = dz * inv_d;
                    const double dot_r = ux * listener.right.x + uy * listener.right.y + uz * listener.right.z;
                    const float near_width = std::clamp(static_cast<float>(dist) / 14.0f, 0.18f, 1.0f);
                    azimuth = std::clamp(static_cast<float>(dot_r) * near_width, -1.0f, 1.0f);
                }

                const float pan_ang = (azimuth * 0.86f + 1.0f) * (dsp::kPi * 0.25f);
                const float occ = std::clamp(v.params.occlusion, 0.0f, 1.0f);
                const float direct_occ = 1.0f - 0.68f * occ;
                const float base_g = v.params.gain * cat_vol * dist_att * direct_occ;
                target_gl = base_g * std::cos(pan_ang);
                target_gr = base_g * std::sin(pan_ang);

                const float rev_dist = std::sqrt(dist_att) * edge_fade;
                target_rev = v.params.gain * cat_vol * rev_dist * (1.0f - 0.35f * occ) * 0.32f * v.params.reverb_send;

                constexpr float kMaxItdSamples = 27.0f;
                if (azimuth >= 0.0f) {
                    target_itd_r = 0.0f;
                    target_itd_l = azimuth * kMaxItdSamples;
                } else {
                    target_itd_l = 0.0f;
                    target_itd_r = (-azimuth) * kMaxItdSamples;
                }

                const float dist_norm = std::clamp(d_f / 600.0f, 0.0f, 1.0f);
                const float air_hz = 19500.0f * std::exp(-2.15f * dist_norm);
                const float occ_hz = air_hz * std::exp(-3.65f * occ);
                v.air_occ_lp_.set_cutoff(std::clamp(occ_hz, 320.0f, 20000.0f));

                const float shadow_l = std::max(0.0f, azimuth);
                const float shadow_r = std::max(0.0f, -azimuth);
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
                    v.clip = nullptr;
                    v.bank_owner.reset();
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

        const float target_uw = listener.underwater ? 1.0f : 0.0f;
        for (std::size_t i = 0; i < block; ++i) {
            float rvl = 0.0f, rvr = 0.0f;
            if (!is_paused) {
                impl_->fdn_reverb_.tick(rev_send_l[i], rev_send_r[i], rvl, rvr);
            }

            float wl = world_bus_l[i] + rvl;
            float wr = world_bus_r[i] + rvr;

            impl_->underwater_mix_ += 0.0025f * (target_uw - impl_->underwater_mix_);
            if (impl_->underwater_mix_ > 0.001f) {
                const float uw_l = impl_->underwater_lp_l_.tick(wl) * 0.88f;
                const float uw_r = impl_->underwater_lp_r_.tick(wr) * 0.88f;
                wl = wl + (uw_l - wl) * impl_->underwater_mix_;
                wr = wr + (uw_r - wr) * impl_->underwater_mix_;
            } else {
                impl_->underwater_lp_l_.reset();
                impl_->underwater_lp_r_.reset();
            }

            float mix_l = impl_->master_dc_l_.tick((wl + ui_bus_l[i] + music_bus_l[i]) * vols.master);
            float mix_r = impl_->master_dc_r_.tick((wr + ui_bus_r[i] + music_bus_r[i]) * vols.master);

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
    if (impl_->music_director_) {
        impl_->music_playing_stat_.store(impl_->music_director_->is_playing(), std::memory_order_relaxed);
        impl_->current_music_track_stat_.store(
            static_cast<std::uint8_t>(impl_->music_director_->active_track()), std::memory_order_relaxed);
    }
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

const AudioClip* AudioEngine::inspect_ambience_loop(AmbienceLoop loop) const noexcept {
    std::lock_guard lock(impl_->bank_mutex_);
    if (!impl_->active_bank_) return nullptr;
    const auto l = static_cast<std::size_t>(loop);
    if (l >= ambience_loop_count) return nullptr;
    const auto& clip = impl_->active_bank_->ambience_loops[l];
    return clip.samples.empty() ? nullptr : &clip;
}

std::size_t AudioEngine::music_tracks_in_bank() const noexcept {
    std::lock_guard lock(impl_->bank_mutex_);
    return impl_->active_bank_ ? impl_->active_bank_->music_tracks_resolved : 0;
}

std::filesystem::path AudioEngine::inspect_music_track_path(MusicTrack track) const {
    std::lock_guard lock(impl_->bank_mutex_);
    if (!impl_->active_bank_) return {};
    const auto t = static_cast<std::size_t>(track);
    if (t >= music_track_count) return {};
    return impl_->active_bank_->music_paths[t];
}

bool AudioEngine::has_music_pack_override(MusicTrack track) const noexcept {
    std::lock_guard lock(impl_->bank_mutex_);
    if (!impl_->active_bank_) return false;
    const auto t = static_cast<std::size_t>(track);
    if (t >= music_track_count) return false;
    return impl_->active_bank_->music_overridden_by_pack[t];
}

} // namespace voxgie
