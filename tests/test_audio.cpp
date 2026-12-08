#include "voxgie/audio.hpp"
#include "voxgie/settings.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numeric>
#include <vector>

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << ": " << #cond << "\n"; \
        return 1; \
    } \
} while (0)

namespace {

void write_le16(std::ofstream& out, std::uint16_t v) {
    const char b[2] = {static_cast<char>(v & 0xFFu), static_cast<char>((v >> 8) & 0xFFu)};
    out.write(b, 2);
}

void write_le32(std::ofstream& out, std::uint32_t v) {
    const char b[4] = {
        static_cast<char>(v & 0xFFu),
        static_cast<char>((v >> 8) & 0xFFu),
        static_cast<char>((v >> 16) & 0xFFu),
        static_cast<char>((v >> 24) & 0xFFu)
    };
    out.write(b, 4);
}

bool write_test_wav_16bit_mono(const std::filesystem::path& p,
                               std::uint32_t sample_rate,
                               const std::vector<std::int16_t>& pcm) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    const std::uint32_t data_bytes = static_cast<std::uint32_t>(pcm.size() * 2u);
    out.write("RIFF", 4);
    write_le32(out, 36u + data_bytes);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    write_le32(out, 16u);
    write_le16(out, 1u); // PCM
    write_le16(out, 1u); // mono
    write_le32(out, sample_rate);
    write_le32(out, sample_rate * 2u);
    write_le16(out, 2u);
    write_le16(out, 16u);
    out.write("data", 4);
    write_le32(out, data_bytes);
    for (std::int16_t s : pcm) write_le16(out, static_cast<std::uint16_t>(s));
    return bool(out);
}

double high_freq_ratio(const std::vector<float>& s) {
    if (s.size() < 4) return 0.0;
    double diff_sum = 0.0, abs_sum = 1e-12;
    for (std::size_t i = 1; i < s.size(); ++i) {
        diff_sum += std::abs(static_cast<double>(s[i]) - static_cast<double>(s[i - 1]));
        abs_sum  += std::abs(static_cast<double>(s[i]));
    }
    return diff_sum / abs_sum;
}

} // namespace

int main(int argc, char** argv) {
    using namespace voxgie;

    const std::filesystem::path repo_root = (argc >= 2)
        ? std::filesystem::path(argv[1])
        : std::filesystem::current_path();
    const auto assets_dir = repo_root / "assets";

    // 1. Verify acoustic classification of all 37 block materials (1..37)
    for (Voxel v = 1; v <= max_material; ++v) {
        const auto props = classify_voxel_acoustics(v);
        CHECK(static_cast<std::size_t>(props.family) < acoustic_material_count);
        CHECK(props.pitch_scale >= 0.7f && props.pitch_scale <= 1.35f);
    }
    CHECK(classify_voxel_acoustics(granite).pitch_scale > classify_voxel_acoustics(basalt).pitch_scale);
    CHECK(classify_voxel_acoustics(birch_wood).pitch_scale > classify_voxel_acoustics(pine_wood).pitch_scale);
    CHECK(classify_voxel_acoustics(pine_leaves).coniferous);
    CHECK(!classify_voxel_acoustics(oak_leaves).coniferous);

    // 2. Build full 48 kHz procedural physical sound bank (>600 clips) and verify studio signal quality
    AudioEngine engine;
    engine.init(assets_dir, {});
    CHECK(engine.initialized());
    CHECK(engine.total_clips_generated() >= 600);

    for (std::size_t m = 0; m < acoustic_material_count; ++m) {
        for (std::size_t a = 0; a < material_sound_action_count; ++a) {
            const auto* c0 = engine.inspect_material_clip(
                static_cast<AcousticMaterial>(m), static_cast<MaterialSoundAction>(a), 0);
            const auto* c1 = engine.inspect_material_clip(
                static_cast<AcousticMaterial>(m), static_cast<MaterialSoundAction>(a), 1);
            CHECK(c0 != nullptr && c1 != nullptr);
            CHECK(c0->samples.size() >= 1200);
            CHECK(c0->peak > 0.08f && c0->peak <= 1.0f);
            CHECK(c0->rms > 0.002f && c0->rms < 0.75f);

            double mean = 0.0;
            for (float v : c0->samples) {
                CHECK(std::isfinite(v));
                CHECK(std::abs(v) <= 1.0001f);
                mean += v;
            }
            mean /= static_cast<double>(c0->samples.size());
            CHECK(std::abs(mean) < 0.025); // DC-blocked
            CHECK(std::abs(c0->samples.front()) < 0.05f); // click-free fade-in
            CHECK(std::abs(c0->samples.back())  < 0.02f); // click-free fade-out

            // Distinct physical variations must not be identical bit-clones!
            bool differs = (c0->samples.size() != c1->samples.size());
            for (std::size_t i = 0; !differs && i < c0->samples.size(); ++i) {
                if (std::abs(c0->samples[i] - c1->samples[i]) > 1e-4f) differs = true;
            }
            CHECK(differs);
        }
    }

    for (std::size_t e = 0; e < world_sound_effect_count; ++e) {
        const auto* c0 = engine.inspect_effect_clip(static_cast<WorldSoundEffect>(e), 0);
        CHECK(c0 != nullptr);
        CHECK(!c0->samples.empty());
        CHECK(c0->peak > 0.05f && c0->peak <= 1.0f);
        for (float v : c0->samples) CHECK(std::isfinite(v));
    }

    // 3. Verify spectral & durational physical realism across materials and world events
    const auto* glass_hit = engine.inspect_material_clip(AcousticMaterial::glass_lamp, MaterialSoundAction::dig_hit, 0);
    const auto* ice_hit   = engine.inspect_material_clip(AcousticMaterial::ice,        MaterialSoundAction::dig_hit, 0);
    const auto* mud_hit   = engine.inspect_material_clip(AcousticMaterial::wet_mud,    MaterialSoundAction::dig_hit, 0);
    const auto* soil_hit  = engine.inspect_material_clip(AcousticMaterial::soil,       MaterialSoundAction::dig_hit, 0);
    CHECK(high_freq_ratio(glass_hit->samples) > high_freq_ratio(mud_hit->samples) * 1.35);
    CHECK(high_freq_ratio(ice_hit->samples)   > high_freq_ratio(soil_hit->samples) * 1.25);

    // Verify 8 distinct left/right Foley walk variations per material and rich transient crest factor!
    for (std::size_t m = 0; m < acoustic_material_count; ++m) {
        const auto* w7 = engine.inspect_material_clip(static_cast<AcousticMaterial>(m), MaterialSoundAction::footstep_walk, 7);
        CHECK(w7 != nullptr);
        CHECK(w7->peak > w7->rms * 3.5f); // crisp Foley transient crest (>10.8 dB), never flat synthetic noise
    }

    const auto* tree_fall = engine.inspect_effect_clip(WorldSoundEffect::physics_tree_crack_fall, 0);
    const auto* ui_tick   = engine.inspect_effect_clip(WorldSoundEffect::ui_slider_tick, 0);
    CHECK(tree_fall->samples.size() > static_cast<std::size_t>(AudioEngine::kSampleRate * 0.9));
    CHECK(ui_tick->samples.size()   < static_cast<std::size_t>(AudioEngine::kSampleRate * 0.12));

    // 4. Verify 3D binaural localization (ITD + Head Shadow + Panning), distance attenuation, and voxel occlusion!
    AudioVolumeSettings vols{1.0f, 1.0f, 0.0f, 1.0f}; // mute ambience to isolate 3D point-source behavior
    engine.set_volumes(vols);

    AudioListenerState listener{};
    listener.position = {0.0, 0.0, 0.0};
    listener.forward  = {0.0, 0.0, 1.0};
    listener.up       = {0.0, 1.0, 0.0};
    listener.right    = {1.0, 0.0, 0.0};
    engine.update_listener(listener);

    AudioEnvironmentState dry_env{};
    dry_env.reverb = ReverbPreset::open_air;
    engine.update_environment(dry_env);

    auto render_energy = [&](SoundPlayParams p, double& out_l, double& out_r, double& out_hf) -> int {
        // Drain any active voices first
        std::vector<float> flush_buf(48000 * 2, 0.0f);
        for (int k = 0; k < 4; ++k) engine.mix_stereo(flush_buf.data(), 48000);

        engine.play_voxel_action(granite, MaterialSoundAction::dig_hit, p);
        std::vector<float> stereo(12000 * 2, 0.0f);
        engine.mix_stereo(stereo.data(), 12000);
        double el = 0.0, er = 0.0, diff = 0.0, mag = 1e-12;
        for (std::size_t i = 0; i < 12000; ++i) {
            const double l = stereo[i * 2];
            const double r = stereo[i * 2 + 1];
            CHECK(std::isfinite(l) && std::isfinite(r));
            CHECK(std::abs(l) <= 1.0 && std::abs(r) <= 1.0);
            el += l * l;
            er += r * r;
            if (i > 0) {
                diff += std::abs(l - stereo[(i - 1) * 2]) + std::abs(r - stereo[(i - 1) * 2 + 1]);
                mag  += std::abs(l) + std::abs(r);
            }
        }
        out_l = std::sqrt(el / 12000.0);
        out_r = std::sqrt(er / 12000.0);
        out_hf = diff / mag;
        return 0;
    };

    double l_right = 0, r_right = 0, hf_open = 0;
    SoundPlayParams p_right{};
    p_right.position = {45.0, 0.0, 4.0}; // Hard right of listener
    p_right.reverb_send = 0.0f;
    CHECK(render_energy(p_right, l_right, r_right, hf_open) == 0);
    CHECK(r_right > l_right * 1.85);

    double l_left = 0, r_left = 0, hf_left = 0;
    SoundPlayParams p_left{};
    p_left.position = {-45.0, 0.0, 4.0}; // Hard left of listener
    p_left.reverb_send = 0.0f;
    CHECK(render_energy(p_left, l_left, r_left, hf_left) == 0);
    CHECK(l_left > r_left * 1.85);

    // Distance rolloff check
    double l_near = 0, r_near = 0, hf_near = 0;
    double l_far = 0, r_far = 0, hf_far = 0;
    SoundPlayParams p_near{}; p_near.position = {0.0, 0.0, 12.0};  p_near.reverb_send = 0.0f;
    SoundPlayParams p_far{};  p_far.position  = {0.0, 0.0, 260.0}; p_far.reverb_send = 0.0f;
    CHECK(render_energy(p_near, l_near, r_near, hf_near) == 0);
    CHECK(render_energy(p_far,  l_far,  r_far,  hf_far) == 0);
    CHECK((l_near + r_near) > (l_far + r_far) * 3.0);

    // Solid wall occlusion low-pass & attenuation check
    double l_occ = 0, r_occ = 0, hf_occ = 0;
    SoundPlayParams p_occ = p_near;
    p_occ.occlusion = 1.0f;
    CHECK(render_energy(p_occ, l_occ, r_occ, hf_occ) == 0);
    CHECK((l_occ + r_occ) < (l_near + r_near) * 0.65);
    CHECK(hf_occ < hf_near * 0.65);

    // 5. Verify continuous realtime biome & cave ambience generator (forest stream + cave droplets)
    vols.ambience = 1.0f;
    vols.world = 0.0f;
    engine.set_volumes(vols);
    AudioEnvironmentState forest_env{};
    forest_env.sky_openness = 0.9f;
    forest_env.wind_exposure = 0.7f;
    forest_env.wood_foliage_ratio = 0.8f;
    forest_env.water_proximity = 0.75f;
    forest_env.day_factor = 1.0f;
    forest_env.temperature = 0.6f;
    forest_env.humidity = 0.6f;
    forest_env.reverb = ReverbPreset::forest;
    engine.update_environment(forest_env);

    std::vector<float> amb_buf(24000 * 2, 0.0f);
    engine.mix_stereo(amb_buf.data(), 24000); // 0.5 s warmup + mix
    engine.mix_stereo(amb_buf.data(), 24000);
    double amb_sq = 0.0, stereo_diff = 0.0;
    for (std::size_t i = 0; i < 24000; ++i) {
        const float l = amb_buf[i * 2], r = amb_buf[i * 2 + 1];
        CHECK(std::isfinite(l) && std::isfinite(r));
        amb_sq += double(l) * double(l) + double(r) * double(r);
        stereo_diff += std::abs(double(l) - double(r));
    }
    const double amb_rms = std::sqrt(amb_sq / 48000.0);
    CHECK(amb_rms > 0.001 && amb_rms < 0.45);
    CHECK(stereo_diff > 1.0); // True decorrelated 3D stereo ambience!

    // 6. Verify 24 kHz -> 48 kHz Hermite WAV loader & resourcepack sound override
    {
        const auto tmp_dir = std::filesystem::temp_directory_path() / "voxgie_audio_wav_test";
        std::error_code ec;
        std::filesystem::remove_all(tmp_dir, ec);
        std::filesystem::create_directories(tmp_dir / "sounds" / "materials");

        std::vector<std::int16_t> tone(2400, 0); // 0.1 s at 24 kHz -> must resample to 4800 frames at 48 kHz!
        for (std::size_t i = 0; i < tone.size(); ++i) {
            const double env = std::sin(3.14159265358979323846 * double(i) / double(tone.size()));
            tone[i] = static_cast<std::int16_t>(std::lround(18000.0 * env * std::sin(2.0 * 3.14159265358979323846 * 440.0 * double(i) / 24000.0)));
        }
        const auto wav_path = tmp_dir / "sounds" / "materials" / "stone_hit.wav";
        CHECK(write_test_wav_16bit_mono(wav_path, 24000, tone));

        AudioClip loaded;
        CHECK(load_wav_file_48k(wav_path, loaded));
        CHECK(loaded.samples.size() == 4800);
        CHECK(loaded.peak > 0.45f && loaded.peak < 0.65f);

        engine.reload_overrides(assets_dir, tmp_dir);
        CHECK(engine.external_wav_overrides_loaded() == 1);
        const auto* overridden = engine.inspect_material_clip(AcousticMaterial::stone, MaterialSoundAction::dig_hit, 0);
        CHECK(overridden != nullptr && overridden->samples.size() == 4800);

        std::filesystem::remove_all(tmp_dir, ec);
    }

    // 7. Verify audio volume settings persistence
    {
        const auto cfg_path = std::filesystem::temp_directory_path() / "voxgie_audio_settings_test.cfg";
        GraphicsSettings s;
        s.audio_master_pct = 77;
        s.audio_world_pct = 110;
        s.audio_ambience_pct = 62;
        s.audio_ui_pct = 45;
        std::string err;
        CHECK(save_settings(cfg_path, s, err));
        const GraphicsSettings loaded = load_settings(cfg_path);
        CHECK(loaded.audio_master_pct == 77);
        CHECK(loaded.audio_world_pct == 110);
        CHECK(loaded.audio_ambience_pct == 62);
        CHECK(loaded.audio_ui_pct == 45);
        std::error_code ec;
        std::filesystem::remove(cfg_path, ec);
    }

    std::cout << "AUDIO ENGINE OK: " << engine.total_clips_generated()
              << " 48kHz physical clips verified\n";
    return 0;
}
