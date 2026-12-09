// Offline developer asset generator for VoxGie's debut Original Soundtrack album:
//   "VoxGie - Volume 0: Pre-Alpha (Sketches Before the Horizon)"
//
// Renders all 12 full-length orchestral/chamber pieces into `assets/music/01..12_*.wav`
// so resource-pack creators can inspect, listen to, and replace any track via
// `resourcepacks/<pack>/music/<slug>.wav` (or `<NN>_<slug>.wav`).

#include "voxgie/audio.hpp"
#include "../src/audio_dsp.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace voxgie;

namespace {

float hermite4_interp(float frac, float ym1, float y0, float y1, float y2) noexcept {
    const float c0 = y0;
    const float c1 = 0.5f * (y1 - ym1);
    const float c2 = ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
    const float c3 = 0.5f * (y2 - ym1) + 1.5f * (y0 - y1);
    return ((c3 * frac + c2) * frac + c1) * frac + c0;
}

bool write_mastered_stereo_wav16(const std::filesystem::path& path,
                                 const AudioClip& src_48k,
                                 std::uint32_t dst_rate,
                                 std::uint64_t dither_seed,
                                 double& out_duration_sec,
                                 double& out_peak,
                                 double& out_rms,
                                 double& out_hiss_ratio) {
    const std::size_t src_frames = src_48k.frame_count();
    if (src_frames < 64 || src_48k.channels != 2) return false;

    std::vector<float> work = src_48k.samples;

    // 1. Gentle album mastering: normalize peak to -2.2 dBFS (0.776f) and apply
    //    a smooth 2.4-second cosine tail fade-out to guaranteed zero.
    float max_abs = 0.0f;
    for (float s : work) max_abs = std::max(max_abs, std::abs(s));
    const float norm_gain = (max_abs > 1e-5f) ? (0.776f / max_abs) : 1.0f;

    const std::size_t tail_fade = std::min<std::size_t>(src_frames / 5, 48000u * 12u / 5u);
    for (std::size_t f = 0; f < src_frames; ++f) {
        float env = norm_gain;
        if (f + tail_fade >= src_frames) {
            const std::size_t rem = src_frames - 1 - f;
            const float u = static_cast<float>(rem) / static_cast<float>(std::max<std::size_t>(1, tail_fade));
            env *= 0.5f - 0.5f * std::cos(dsp::kPi * u);
        }
        work[f * 2]     = std::clamp(work[f * 2]     * env, -0.98f, 0.98f);
        work[f * 2 + 1] = std::clamp(work[f * 2 + 1] * env, -0.98f, 0.98f);
    }

    // Measure 48 kHz studio master metrics
    double pk = 0.0, sq = 0.0, d2_sq = 0.0;
    for (std::size_t i = 0; i < work.size(); ++i) {
        const double v = work[i];
        pk = std::max(pk, std::abs(v));
        sq += v * v;
        if (i >= 4) {
            const double d2 = work[i] - 2.0 * work[i - 2] + work[i - 4];
            d2_sq += d2 * d2;
        }
    }
    out_duration_sec = static_cast<double>(src_frames) / 48000.0;
    out_peak = pk;
    out_rms = std::sqrt(sq / static_cast<double>(work.size()));
    out_hiss_ratio = (d2_sq / 16.0) / std::max(1e-12, sq);

    // 2. Anti-aliased downsample if dst_rate < 48000 Hz (4th-order Butterworth cascade!)
    std::vector<float> dst_float;
    if (dst_rate == 48000u) {
        dst_float = std::move(work);
    } else {
        const float cutoff_hz = std::min(20000.0f, static_cast<float>(dst_rate) * 0.462f);
        dsp::Biquad lp1_l, lp2_l, lp1_r, lp2_r;
        lp1_l.set_lowpass(cutoff_hz, 0.541196f, 48000.0f);
        lp2_l.set_lowpass(cutoff_hz, 1.306563f, 48000.0f);
        lp1_r.set_lowpass(cutoff_hz, 0.541196f, 48000.0f);
        lp2_r.set_lowpass(cutoff_hz, 1.306563f, 48000.0f);

        for (std::size_t f = 0; f < src_frames; ++f) {
            work[f * 2]     = lp2_l.tick(lp1_l.tick(work[f * 2]));
            work[f * 2 + 1] = lp2_r.tick(lp1_r.tick(work[f * 2 + 1]));
        }

        const double step = 48000.0 / static_cast<double>(dst_rate);
        const auto dst_frames = static_cast<std::size_t>(std::floor(static_cast<double>(src_frames - 1) / step));
        dst_float.resize(dst_frames * 2);

        auto at_ch = [&](long long idx, int c) noexcept -> float {
            const long long cl = std::clamp<long long>(idx, 0, static_cast<long long>(src_frames) - 1);
            return work[static_cast<std::size_t>(cl) * 2 + static_cast<std::size_t>(c)];
        };

        for (std::size_t d = 0; d < dst_frames; ++d) {
            const double pos = static_cast<double>(d) * step;
            const auto i0 = static_cast<long long>(pos);
            const float frac = static_cast<float>(pos - static_cast<double>(i0));
            for (int c = 0; c < 2; ++c) {
                dst_float[d * 2 + static_cast<std::size_t>(c)] = std::clamp(
                    hermite4_interp(frac, at_ch(i0 - 1, c), at_ch(i0, c), at_ch(i0 + 1, c), at_ch(i0 + 2, c)),
                    -0.999f, 0.999f);
            }
        }
    }

    // 3. TPDF dithering into 16-bit signed stereo PCM
    dsp::Rng rng(dither_seed);
    std::vector<std::int16_t> pcm(dst_float.size());
    for (std::size_t i = 0; i < dst_float.size(); ++i) {
        const float tpdf = (rng.uniform01() - rng.uniform01()) * (1.0f / 32768.0f);
        const float v = std::clamp(dst_float[i] + tpdf, -1.0f, 1.0f);
        pcm[i] = static_cast<std::int16_t>(std::lrintf(v * 32767.0f));
    }

    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    const auto data_bytes = static_cast<std::uint32_t>(pcm.size() * sizeof(std::int16_t));
    const std::uint32_t riff_size = 36u + data_bytes;
    const std::uint32_t fmt_size = 16u;
    const std::uint16_t audio_fmt = 1u;
    const std::uint16_t ch = 2u;
    const std::uint32_t byte_rate = dst_rate * ch * 2u;
    const std::uint16_t block_align = ch * 2u;
    const std::uint16_t bits = 16u;

    f.write("RIFF", 4);
    f.write(reinterpret_cast<const char*>(&riff_size), 4);
    f.write("WAVE", 4);
    f.write("fmt ", 4);
    f.write(reinterpret_cast<const char*>(&fmt_size), 4);
    f.write(reinterpret_cast<const char*>(&audio_fmt), 2);
    f.write(reinterpret_cast<const char*>(&ch), 2);
    f.write(reinterpret_cast<const char*>(&dst_rate), 4);
    f.write(reinterpret_cast<const char*>(&byte_rate), 4);
    f.write(reinterpret_cast<const char*>(&block_align), 2);
    f.write(reinterpret_cast<const char*>(&bits), 2);
    f.write("data", 4);
    f.write(reinterpret_cast<const char*>(&data_bytes), 4);
    f.write(reinterpret_cast<const char*>(pcm.data()), data_bytes);
    return static_cast<bool>(f);
}

} // namespace

int main(int argc, char** argv) {
    const std::filesystem::path out_dir = (argc >= 2)
        ? std::filesystem::path(argv[1])
        : (std::filesystem::path("assets") / "music");
    const std::uint32_t sample_rate = (argc >= 3)
        ? static_cast<std::uint32_t>(std::clamp(std::atoi(argv[2]), 12000, 48000))
        : 14400u;

    std::filesystem::create_directories(out_dir);

    struct TrackStats {
        double dur_sec = 0.0;
        double peak = 0.0;
        double rms = 0.0;
        double hiss = 0.0;
        std::uintmax_t bytes = 0;
        bool ok = false;
    };
    std::array<TrackStats, music_track_count> stats{};

    std::vector<std::thread> workers;
    workers.reserve(music_track_count);
    for (std::size_t t = 0; t < music_track_count; ++t) {
        workers.emplace_back([&, t]() {
            const auto trk = static_cast<MusicTrack>(t);
            const AudioClip clip = AudioEngine::render_music_track_offline(trk, 0.0f);
            const auto out_path = out_dir / music_track_filename(trk);
            TrackStats st{};
            st.ok = write_mastered_stereo_wav16(
                out_path, clip, sample_rate,
                0x564F584749453030ULL ^ (std::uint64_t(t + 1) * 0x9E3779B97F4A7C15ULL),
                st.dur_sec, st.peak, st.rms, st.hiss);
            std::error_code ec;
            st.bytes = std::filesystem::file_size(out_path, ec);
            stats[t] = st;
        });
    }
    for (auto& w : workers) w.join();

    double total_sec = 0.0;
    std::uintmax_t total_bytes = 0;
    std::printf("Album: %s\n", kSoundtrackAlbumTitle);
    std::printf("Output: %s (%u Hz 16-bit Stereo PCM)\n", out_dir.string().c_str(), sample_rate);
    for (std::size_t t = 0; t < music_track_count; ++t) {
        const auto trk = static_cast<MusicTrack>(t);
        const auto& st = stats[t];
        if (!st.ok) {
            std::fprintf(stderr, "FAILED to render track %zu (%s)\n", t + 1, music_track_slug(trk));
            return 1;
        }
        total_sec += st.dur_sec;
        total_bytes += st.bytes;
        std::printf("  [%02zu] %-28s | %-34s | %5.1f s | peak %.3f | rms %.4f | hiss %.6f | %.2f MB\n",
                    t + 1,
                    music_track_filename(trk),
                    music_track_title(trk),
                    st.dur_sec, st.peak, st.rms, st.hiss,
                    static_cast<double>(st.bytes) / (1024.0 * 1024.0));
    }
    std::printf("Total: %zu tracks, %.1f min (%.1f s), %.2f MB\n",
                music_track_count, total_sec / 60.0, total_sec,
                static_cast<double>(total_bytes) / (1024.0 * 1024.0));
    return 0;
}
