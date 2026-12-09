#include "voxgie/audio.hpp"
#include "voxgie/player_model.hpp"
#include "voxgie/settings.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numeric>
#include <atomic>
#include <thread>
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

// Second-difference Nyquist hiss energy ratio: catches harsh >8 kHz microphone hiss / crackle
double nyquist_hiss_energy_ratio(const std::vector<float>& s, int channels = 1) {
    const std::size_t ch = static_cast<std::size_t>(std::max(1, channels));
    if (s.size() < 4 * ch) return 0.0;
    double d2_sq = 0.0, sig_sq = 1e-12;
    for (std::size_t i = 2 * ch; i < s.size(); ++i) {
        const double d2 = 0.25 * (static_cast<double>(s[i]) - 2.0 * static_cast<double>(s[i - ch]) + static_cast<double>(s[i - 2 * ch]));
        d2_sq  += d2 * d2;
        sig_sq += static_cast<double>(s[i]) * static_cast<double>(s[i]);
    }
    return d2_sq / sig_sq;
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

    // 2. Load the disk-backed 48 kHz WAV sound bank (`assets/sounds/`) and verify every clip & loop!
    AudioEngine engine;
    engine.init(assets_dir, {});
    CHECK(engine.initialized());
    CHECK(engine.total_clips_generated() >= 400);
    CHECK(engine.external_wav_overrides_loaded() == 0);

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

            // Distinct variations must not be identical bit-clones!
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

    for (std::size_t l = 0; l < ambience_loop_count; ++l) {
        const auto* lp = engine.inspect_ambience_loop(static_cast<AmbienceLoop>(l));
        CHECK(lp != nullptr);
        CHECK(lp->channels == 2);
        const std::size_t nf = lp->frame_count();
        CHECK(nf >= static_cast<std::size_t>(AudioEngine::kSampleRate * 2));
        // Seamless loop wraparound: no click discontinuity between last frame and frame 0!
        const float seam_l = std::abs(lp->samples[(nf - 1) * 2]     - lp->samples[0]);
        const float seam_r = std::abs(lp->samples[(nf - 1) * 2 + 1] - lp->samples[1]);
        CHECK(seam_l < 0.08f && seam_r < 0.08f);
    }

    // 3. Verify warm, hiss-free studio timbre & physical material contrast
    const auto* glass_hit = engine.inspect_material_clip(AcousticMaterial::glass_lamp, MaterialSoundAction::dig_hit, 0);
    const auto* ice_hit   = engine.inspect_material_clip(AcousticMaterial::ice,        MaterialSoundAction::dig_hit, 0);
    const auto* mud_hit   = engine.inspect_material_clip(AcousticMaterial::wet_mud,    MaterialSoundAction::dig_hit, 0);
    const auto* soil_hit  = engine.inspect_material_clip(AcousticMaterial::soil,       MaterialSoundAction::dig_hit, 0);
    CHECK(high_freq_ratio(glass_hit->samples) > high_freq_ratio(mud_hit->samples) * 1.25);
    CHECK(high_freq_ratio(ice_hit->samples)   > high_freq_ratio(soil_hit->samples) * 1.15);

    for (std::size_t m = 0; m < acoustic_material_count; ++m) {
        const auto* w3 = engine.inspect_material_clip(static_cast<AcousticMaterial>(m), MaterialSoundAction::footstep_walk, 3);
        CHECK(w3 != nullptr);
        CHECK(w3->peak > w3->rms * 3.2f); // crisp Foley transient crest, never flat synthetic noise
        CHECK(nyquist_hiss_energy_ratio(w3->samples) < 0.015); // clean studio top-end, zero mic hiss!
    }

    const auto* tree_fall = engine.inspect_effect_clip(WorldSoundEffect::physics_tree_crack_fall, 0);
    const auto* ui_tick   = engine.inspect_effect_clip(WorldSoundEffect::ui_slider_tick, 0);
    CHECK(tree_fall->samples.size() > static_cast<std::size_t>(AudioEngine::kSampleRate * 0.8));
    CHECK(ui_tick->samples.size()   < static_cast<std::size_t>(AudioEngine::kSampleRate * 0.12));

    // 4. Verify biomechanical footstep cadence & exact foot-strike synchronization!
    {
        // Walk speed 38 vox/s -> ~5.70 rad/s -> ~0.55 s per step (~109 steps/min)
        const double walk_cad = avatar_walk_cadence(38.0, false);
        const double sprint_cad = avatar_walk_cadence(64.0, false);
        const double sneak_cad = avatar_walk_cadence(14.5, false);
        CHECK(walk_cad > 5.0 && walk_cad < 6.4);
        CHECK(sprint_cad > 7.4 && sprint_cad < 8.8);
        CHECK(sneak_cad > 3.0 && sneak_cad < 4.0);

        double phase = 0.0;
        double prev_cos = std::cos(phase);
        const double dt = 1.0 / 120.0;
        int strikes = 0;
        int expected_side = +1; // right foot strikes first at pi/2, then left at 3*pi/2
        const int total_steps_sim = static_cast<int>(std::round((10.0 * 6.283185307179586 / walk_cad) / dt));
        for (int i = 0; i < total_steps_sim; ++i) {
            phase = std::fmod(phase + dt * walk_cad, 6.283185307179586);
            const double cur_cos = std::cos(phase);
            const double cur_sin = std::sin(phase);
            const int s = detect_avatar_footstrike(prev_cos, cur_cos, cur_sin);
            prev_cos = cur_cos;
            if (s != 0) {
                CHECK(s == expected_side);
                expected_side = -expected_side;
                ++strikes;
            }
        }
        // Exactly 2 footsteps per 2*pi cycle -> 20 footsteps across 10 full gait cycles!
        CHECK(strikes == 20);

        // Stopping & relaxing phase back to neutral must NEVER emit phantom footsteps!
        phase = 0.42;
        prev_cos = std::cos(phase);
        for (int i = 0; i < 60; ++i) {
            phase -= std::sin(phase) * std::clamp(dt * 9.0, 0.0, 0.8);
            const double cur_cos = std::cos(phase);
            CHECK(detect_avatar_footstrike(prev_cos, cur_cos, std::sin(phase)) == 0);
            prev_cos = cur_cos;
        }
    }

    // 5. Verify 3D binaural localization (ITD + Head Shadow + Panning), distance attenuation, and voxel occlusion!
    AudioVolumeSettings vols{1.0f, 1.0f, 0.0f, 1.0f, 0.0f}; // mute ambience & music to isolate 3D point-source behavior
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
    p_right.position = {45.0, 0.0, 4.0};
    p_right.reverb_send = 0.0f;
    CHECK(render_energy(p_right, l_right, r_right, hf_open) == 0);
    CHECK(r_right > l_right * 1.85);

    double l_left = 0, r_left = 0, hf_left = 0;
    SoundPlayParams p_left{};
    p_left.position = {-45.0, 0.0, 4.0};
    p_left.reverb_send = 0.0f;
    CHECK(render_energy(p_left, l_left, r_left, hf_left) == 0);
    CHECK(l_left > r_left * 1.85);

    double l_near = 0, r_near = 0, hf_near = 0;
    double l_far = 0, r_far = 0, hf_far = 0;
    SoundPlayParams p_near{}; p_near.position = {0.0, 0.0, 12.0};  p_near.reverb_send = 0.0f;
    SoundPlayParams p_far{};  p_far.position  = {0.0, 0.0, 260.0}; p_far.reverb_send = 0.0f;
    CHECK(render_energy(p_near, l_near, l_near, hf_near) == 0);
    CHECK(render_energy(p_near, l_near, r_near, hf_near) == 0);
    CHECK(render_energy(p_far,  l_far,  r_far,  hf_far) == 0);
    CHECK((l_near + r_near) > (l_far + r_far) * 3.0);

    double l_occ = 0, r_occ = 0, hf_occ = 0;
    SoundPlayParams p_occ = p_near;
    p_occ.occlusion = 1.0f;
    CHECK(render_energy(p_occ, l_occ, r_occ, hf_occ) == 0);
    CHECK((l_occ + r_occ) < (l_near + r_near) * 0.65);
    CHECK(hf_occ < hf_near * 0.65);

    // 6. Verify WAV-loop biome & cave ambience mixer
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
    engine.mix_stereo(amb_buf.data(), 24000);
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
    CHECK(stereo_diff > 1.0);

    // 7. Verify 24 kHz -> 48 kHz Hermite WAV loader & resourcepack sound override (both primary & alias slugs!)
    {
        const auto tmp_dir = std::filesystem::temp_directory_path() / "voxgie_audio_wav_test";
        std::error_code ec;
        std::filesystem::remove_all(tmp_dir, ec);
        std::filesystem::create_directories(tmp_dir / "sounds" / "materials");
        std::filesystem::create_directories(tmp_dir / "sounds" / "ambience");
        std::filesystem::create_directories(tmp_dir / "music");

        std::vector<std::int16_t> tone(2400, 0); // 0.1 s at 24 kHz -> must resample to 4800 frames at 48 kHz!
        for (std::size_t i = 0; i < tone.size(); ++i) {
            const double env = std::sin(3.14159265358979323846 * double(i) / double(tone.size()));
            tone[i] = static_cast<std::int16_t>(std::lround(18000.0 * env * std::sin(2.0 * 3.14159265358979323846 * 440.0 * double(i) / 24000.0)));
        }
        const auto wav_hit    = tmp_dir / "sounds" / "materials" / "stone_hit.wav";
        const auto wav_walk   = tmp_dir / "sounds" / "materials" / "turf_walk_1.wav";
        const auto wav_amb    = tmp_dir / "sounds" / "ambience"  / "wind_valley.wav";
        const auto wav_music1 = tmp_dir / "music" / "morning_meadows.wav";
        const auto wav_music2 = tmp_dir / "music" / "04_birch_breeze.wav";
        CHECK(write_test_wav_16bit_mono(wav_hit,    24000, tone));
        CHECK(write_test_wav_16bit_mono(wav_walk,   24000, tone));
        CHECK(write_test_wav_16bit_mono(wav_amb,    24000, tone));
        CHECK(write_test_wav_16bit_mono(wav_music1, 24000, tone));
        CHECK(write_test_wav_16bit_mono(wav_music2, 24000, tone));

        AudioClip loaded;
        CHECK(load_wav_file_48k(wav_hit, loaded));
        CHECK(loaded.samples.size() == 4800);
        CHECK(loaded.peak > 0.45f && loaded.peak < 0.65f);

        engine.reload_overrides(assets_dir, tmp_dir);
        CHECK(engine.external_wav_overrides_loaded() == 5);
        const auto* ov_hit  = engine.inspect_material_clip(AcousticMaterial::stone, MaterialSoundAction::dig_hit, 0);
        const auto* ov_walk = engine.inspect_material_clip(AcousticMaterial::turf,  MaterialSoundAction::footstep_walk, 0);
        const auto* ov_amb  = engine.inspect_ambience_loop(AmbienceLoop::wind_valley);
        CHECK(ov_hit  != nullptr && ov_hit->samples.size()  == 4800);
        CHECK(ov_walk != nullptr && ov_walk->samples.size() == 4800);
        CHECK(ov_amb  != nullptr && ov_amb->frame_count()   == 4800 && ov_amb->channels == 2);
        CHECK(engine.has_music_pack_override(MusicTrack::morning_meadows));
        CHECK(engine.has_music_pack_override(MusicTrack::birch_breeze));
        CHECK(!engine.has_music_pack_override(MusicTrack::pre_alpha_overture));
        CHECK(engine.inspect_music_track_path(MusicTrack::morning_meadows) == wav_music1);
        CHECK(engine.inspect_music_track_path(MusicTrack::birch_breeze) == wav_music2);

        engine.reload_overrides(assets_dir, {});
        CHECK(!engine.has_music_pack_override(MusicTrack::morning_meadows));
        std::filesystem::remove_all(tmp_dir, ec);
    }

    // 8. Verify Minnaert liquid cave drip & realistic water hydrodynamics
    {
        const auto* drip = engine.inspect_effect_clip(WorldSoundEffect::ambience_cave_drip, 0);
        CHECK(drip != nullptr);
        // Must have sustained liquid bubble ring (not a dry 1-ms click!)
        double tail_sq = 0.0;
        const std::size_t n_drip = drip->samples.size();
        for (std::size_t i = 240; i < std::min<std::size_t>(n_drip, 2800); ++i) {
            tail_sq += double(drip->samples[i]) * double(drip->samples[i]);
        }
        CHECK(std::sqrt(tail_sq / 2560.0) > 0.04);
        CHECK(nyquist_hiss_energy_ratio(drip->samples) < 0.005); // pure pitched droplet, zero clicky hiss!

        const auto* splash = engine.inspect_effect_clip(WorldSoundEffect::water_enter_heavy, 0);
        CHECK(splash != nullptr && splash->samples.size() > static_cast<std::size_t>(AudioEngine::kSampleRate));
        CHECK(nyquist_hiss_energy_ratio(splash->samples) < 0.006);
        const auto* swim = engine.inspect_effect_clip(WorldSoundEffect::water_swim_surface, 0);
        CHECK(swim != nullptr && swim->rms > 0.03f && swim->peak > 0.25f);
        CHECK(nyquist_hiss_energy_ratio(swim->samples) < 0.006);
    }

    // 9. Verify the 12-track "Volume 0: Pre-Alpha" OST album in `assets/music/` & multi-instrument synth!
    {
        CHECK(music_track_count == 12);
        CHECK(std::string(kSoundtrackAlbumTitle).find("Pre-Alpha") != std::string::npos);
        CHECK(engine.music_tracks_in_bank() == music_track_count);

        for (std::size_t t = 0; t < music_track_count; ++t) {
            const auto trk = static_cast<MusicTrack>(t);
            CHECK(music_track_slug(trk) != nullptr && std::strlen(music_track_slug(trk)) > 3);
            CHECK(music_track_filename(trk) != nullptr && std::strlen(music_track_filename(trk)) > 7);
            CHECK(music_track_title(trk) != nullptr && std::strlen(music_track_title(trk)) > 5);

            const auto disk_path = engine.inspect_music_track_path(trk);
            CHECK(!disk_path.empty());
            CHECK(std::filesystem::exists(disk_path));
            CHECK(disk_path.filename() == music_track_filename(trk));

            const AudioClip excerpt = AudioEngine::render_music_track_offline(trk, 9.0f);
            CHECK(excerpt.channels == 2);
            CHECK(excerpt.frame_count() == static_cast<std::size_t>(AudioEngine::kSampleRate * 9));
            CHECK(excerpt.peak > 0.05f && excerpt.peak <= 0.98f);
            CHECK(excerpt.rms > 0.005f && excerpt.rms < 0.45f);
            CHECK(nyquist_hiss_energy_ratio(excerpt.samples, 2) < 0.004); // warm chamber ensemble, zero hiss!

            double stereo_spread = 0.0;
            for (std::size_t i = 0; i < excerpt.frame_count(); ++i) {
                const float l = excerpt.samples[i * 2];
                const float r = excerpt.samples[i * 2 + 1];
                CHECK(std::isfinite(l) && std::isfinite(r));
                stereo_spread += std::abs(double(l) - double(r));
            }
            CHECK(stereo_spread > 15.0); // rich concert-hall stereo width
        }

        // Verify live chunked WAV streaming from `assets/music/` on the engine music bus
        AudioVolumeSettings mvols{1.0f, 0.0f, 0.0f, 0.0f, 0.90f};
        engine.set_volumes(mvols);
        engine.trigger_music_track(MusicTrack::pre_alpha_overture);
        std::vector<float> mus_buf(24000 * 2, 0.0f);
        double mus_sq = 0.0;
        for (int b = 0; b < 6; ++b) {
            engine.mix_stereo(mus_buf.data(), 24000);
            for (float v : mus_buf) mus_sq += double(v) * double(v);
        }
        CHECK(engine.is_music_playing());
        CHECK(engine.current_music_track() == MusicTrack::pre_alpha_overture);
        CHECK(std::sqrt(mus_sq / double(6 * 24000 * 2)) > 0.003);
    }

    // 10. Verify audio volume settings persistence (including music and players sliders)
    //     and independent VoiceCategory::player vs VoiceCategory::world bus routing!
    {
        auto mix_rms = [&](bool as_player) {
            std::vector<float> flush_buf(48000 * 2, 0.0f);
            for (int k = 0; k < 3; ++k) engine.mix_stereo(flush_buf.data(), 48000);
            SoundPlayParams sp{};
            sp.spatial = false;
            sp.gain = 0.85f;
            engine.play_voxel_action(granite,
                                     as_player ? MaterialSoundAction::footstep_walk : MaterialSoundAction::dig_hit,
                                     sp);
            std::vector<float> buf(6000 * 2, 0.0f);
            engine.mix_stereo(buf.data(), 6000);
            double sq = 0.0;
            for (float v : buf) sq += double(v) * double(v);
            return std::sqrt(sq / double(buf.size()));
        };

        AudioVolumeSettings v_world_only{1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f}; // world=1, players=0
        engine.set_volumes(v_world_only);
        CHECK(mix_rms(false) > 0.01);
        CHECK(mix_rms(true) < 1e-6);

        AudioVolumeSettings v_players_only{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f}; // world=0, players=1
        engine.set_volumes(v_players_only);
        CHECK(mix_rms(false) < 1e-6);
        CHECK(mix_rms(true) > 0.01);

        const auto cfg_path = std::filesystem::temp_directory_path() / "voxgie_audio_settings_test.cfg";
        GraphicsSettings s;
        s.audio_master_pct = 77;
        s.audio_music_pct = 93;
        s.audio_world_pct = 110;
        s.audio_ambience_pct = 62;
        s.audio_players_pct = 48;
        s.audio_ui_pct = 45;
        std::string err;
        CHECK(save_settings(cfg_path, s, err));
        const GraphicsSettings loaded = load_settings(cfg_path);
        CHECK(loaded.audio_master_pct == 77);
        CHECK(loaded.audio_music_pct == 93);
        CHECK(loaded.audio_world_pct == 110);
        CHECK(loaded.audio_ambience_pct == 62);
        CHECK(loaded.audio_players_pct == 48);
        CHECK(loaded.audio_ui_pct == 45);
        std::error_code ec;
        std::filesystem::remove(cfg_path, ec);
    }

    // Concurrent SoundBank hot-swap stress test (verifies language/resource reload never races with SDL audio thread!)
    {
        AudioVolumeSettings full_vols{1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
        engine.set_volumes(full_vols);
        AudioEnvironmentState env{};
        env.in_main_menu = true;
        engine.update_environment(env);
        std::atomic<bool> keep_mixing{true};
        std::atomic<bool> mix_ok{true};
        std::thread mixer([&] {
            std::vector<float> pcm(512 * 2, 0.0f);
            SoundPlayParams sp{};
            sp.spatial = false;
            sp.gain = 0.6f;
            while (keep_mixing.load(std::memory_order_relaxed)) {
                engine.play_ui(WorldSoundEffect::ui_click, 0.55f);
                engine.play_voxel_action(granite, MaterialSoundAction::footstep_walk, sp);
                engine.mix_stereo(pcm.data(), 512);
                for (float s : pcm) {
                    if (!std::isfinite(s) || std::abs(s) > 4.0f) mix_ok.store(false, std::memory_order_relaxed);
                }
            }
        });
        for (int iter = 0; iter < 8; ++iter) {
            engine.play_ui(WorldSoundEffect::ui_click, 0.65f);
            engine.reload_overrides(assets_dir, {});
        }
        keep_mixing.store(false, std::memory_order_relaxed);
        mixer.join();
        CHECK(mix_ok.load());
    }

    std::cout << "AUDIO ENGINE OK: " << engine.total_clips_generated()
              << " 48kHz WAV clips/loops + " << music_track_count << " score tracks verified\n";
    return 0;
}
