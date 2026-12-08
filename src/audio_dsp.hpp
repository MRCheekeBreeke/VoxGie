#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

namespace voxgie::dsp {

inline constexpr float kSampleRate = 48000.0f;
inline constexpr float kInvSampleRate = 1.0f / kSampleRate;
inline constexpr float kPi = std::numbers::pi_v<float>;
inline constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;

// High-quality SplitMix64 PRNG for stochastic physical & Foley micro-textures.
struct Rng {
    std::uint64_t state = 0x9E3779B97F4A7C15ULL;

    constexpr explicit Rng(std::uint64_t seed = 1) noexcept
        : state(seed ? seed : 0x9E3779B97F4A7C15ULL) {}

    std::uint64_t next_u64() noexcept {
        std::uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }

    float uniform01() noexcept {
        return static_cast<float>((next_u64() >> 40) * (1.0 / 16777216.0));
    }

    float bipolar() noexcept {
        return uniform01() * 2.0f - 1.0f;
    }

    float range(float lo, float hi) noexcept {
        return lo + (hi - lo) * uniform01();
    }

    float gaussian() noexcept {
        float s = 0.0f;
        for (int i = 0; i < 6; ++i) s += uniform01();
        return (s - 3.0f) * 1.41421356f;
    }

    // Power-law Gutenberg-Richter amplitude distribution for natural fractures & debris:
    // huge number of tiny micro-snaps, occasional medium chips, rare dominant cracks.
    float fracture_amp(float exponent = 1.85f) noexcept {
        const float u = std::clamp(uniform01(), 1e-4f, 0.9999f);
        return std::min(1.0f, std::pow(u, exponent));
    }
};

// Accurate 1/f Pink Noise (-3 dB/octave).
struct PinkNoise {
    float b0 = 0.0f, b1 = 0.0f, b2 = 0.0f, b3 = 0.0f, b4 = 0.0f, b5 = 0.0f, b6 = 0.0f;

    void reset() noexcept { b0 = b1 = b2 = b3 = b4 = b5 = b6 = 0.0f; }

    float tick(Rng& rng) noexcept {
        const float white = rng.bipolar();
        b0 = 0.99886f * b0 + white * 0.0555179f;
        b1 = 0.99332f * b1 + white * 0.0750759f;
        b2 = 0.96900f * b2 + white * 0.1538520f;
        b3 = 0.86650f * b3 + white * 0.3104856f;
        b4 = 0.55000f * b4 + white * 0.5329522f;
        b5 = -0.7616f * b5 - white * 0.0168980f;
        const float pink = b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362f;
        b6 = white * 0.115926f;
        return pink * 0.185f;
    }
};

// Brownian / Red Noise (-6 dB/octave) for deep air turbulence, ground rumble & water mass.
struct BrownNoise {
    float state = 0.0f;
    void reset() noexcept { state = 0.0f; }
    float tick(Rng& rng, float leak = 0.994f) noexcept {
        state = state * leak + rng.bipolar() * 0.065f;
        state = std::clamp(state, -1.2f, 1.2f);
        return state;
    }
};

// Sparse stochastic Velvet / Crackle impulse generator + Soft-Contact Micro-Friction Stream:
// Real granular/fibrous materials emit rounded 0.3..2.2 ms contact bursts (smoothed at ~3.4 kHz
// so there is ZERO "hissy/static microphone" harshness above 6 kHz!).
struct VelvetCrackle {
    int countdown = 0;
    float burst_env = 0.0f;
    float burst_decay = 0.85f;
    float z1 = 0.0f;

    float tick(Rng& rng, float density_hz, float power_exp = 1.6f, float grain_ms = 0.75f) noexcept {
        if (countdown <= 0) {
            const float safe_d = std::clamp(density_hz, 8.0f, 8000.0f);
            const float mean_step = kSampleRate / safe_d;
            countdown = std::max(1, static_cast<int>(mean_step * rng.range(0.22f, 1.78f)));
            burst_env = std::min(1.6f, burst_env + rng.fracture_amp(power_exp) * 2.3f);
            const float tau_samps = std::max(3.0f, grain_ms * 0.001f * kSampleRate * rng.range(0.65f, 1.45f));
            burst_decay = std::exp(-1.0f / tau_samps);
        } else {
            --countdown;
        }
        const float raw = burst_env * rng.bipolar();
        burst_env *= burst_decay;
        z1 += 0.36f * (raw - z1);
        return z1;
    }
};

struct OnePoleLP {
    float z1 = 0.0f;
    float a = 1.0f;

    void set_cutoff(float hz, float sr = kSampleRate) noexcept {
        const float clamped = std::clamp(hz, 2.0f, sr * 0.48f);
        a = 1.0f - std::exp(-kTwoPi * clamped / sr);
    }

    float tick(float x) noexcept {
        z1 += a * (x - z1);
        return z1;
    }

    void reset(float v = 0.0f) noexcept { z1 = v; }
};

struct OnePoleHP {
    float x1 = 0.0f;
    float y1 = 0.0f;
    float r = 0.995f;

    void set_cutoff(float hz, float sr = kSampleRate) noexcept {
        const float clamped = std::clamp(hz, 5.0f, sr * 0.45f);
        r = std::exp(-kTwoPi * clamped / sr);
    }

    float tick(float x) noexcept {
        const float y = r * (y1 + x - x1);
        x1 = x;
        y1 = y;
        return y;
    }

    void reset() noexcept { x1 = y1 = 0.0f; }
};

// DC blocker (~18 Hz high-pass at 48 kHz).
struct DcBlocker {
    float x1 = 0.0f;
    float y1 = 0.0f;

    void reset() noexcept { x1 = y1 = 0.0f; }

    float tick(float x) noexcept {
        const float y = x - x1 + 0.9975f * y1;
        x1 = x;
        y1 = y;
        return y;
    }
};

// Transposed Direct Form II Biquad filter.
struct Biquad {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f;
    float a1 = 0.0f, a2 = 0.0f;
    float s1 = 0.0f, s2 = 0.0f;

    void reset() noexcept { s1 = s2 = 0.0f; }

    float tick(float x) noexcept {
        const float y = b0 * x + s1;
        s1 = b1 * x - a1 * y + s2;
        s2 = b2 * x - a2 * y;
        return y;
    }

    void set_lowpass(float freq_hz, float q = 0.7071f, float sr = kSampleRate) noexcept {
        const float f = std::clamp(freq_hz, 12.0f, sr * 0.475f);
        const float qq = std::max(0.15f, q);
        const float w0 = kTwoPi * f / sr;
        const float cw = std::cos(w0);
        const float sw = std::sin(w0);
        const float alpha = sw / (2.0f * qq);
        const float inv_a0 = 1.0f / (1.0f + alpha);
        b0 = ((1.0f - cw) * 0.5f) * inv_a0;
        b1 = (1.0f - cw) * inv_a0;
        b2 = b0;
        a1 = (-2.0f * cw) * inv_a0;
        a2 = (1.0f - alpha) * inv_a0;
    }

    void set_highpass(float freq_hz, float q = 0.7071f, float sr = kSampleRate) noexcept {
        const float f = std::clamp(freq_hz, 10.0f, sr * 0.475f);
        const float qq = std::max(0.15f, q);
        const float w0 = kTwoPi * f / sr;
        const float cw = std::cos(w0);
        const float sw = std::sin(w0);
        const float alpha = sw / (2.0f * qq);
        const float inv_a0 = 1.0f / (1.0f + alpha);
        b0 = ((1.0f + cw) * 0.5f) * inv_a0;
        b1 = -(1.0f + cw) * inv_a0;
        b2 = b0;
        a1 = (-2.0f * cw) * inv_a0;
        a2 = (1.0f - alpha) * inv_a0;
    }

    void set_bandpass(float freq_hz, float q = 1.2f, float sr = kSampleRate) noexcept {
        const float f = std::clamp(freq_hz, 15.0f, sr * 0.475f);
        const float qq = std::max(0.2f, q);
        const float w0 = kTwoPi * f / sr;
        const float cw = std::cos(w0);
        const float sw = std::sin(w0);
        const float alpha = sw / (2.0f * qq);
        const float inv_a0 = 1.0f / (1.0f + alpha);
        b0 = alpha * inv_a0;
        b1 = 0.0f;
        b2 = -alpha * inv_a0;
        a1 = (-2.0f * cw) * inv_a0;
        a2 = (1.0f - alpha) * inv_a0;
    }

    void set_peaking(float freq_hz, float q, float gain_db, float sr = kSampleRate) noexcept {
        const float f = std::clamp(freq_hz, 20.0f, sr * 0.475f);
        const float qq = std::max(0.2f, q);
        const float A = std::pow(10.0f, gain_db / 40.0f);
        const float w0 = kTwoPi * f / sr;
        const float cw = std::cos(w0);
        const float sw = std::sin(w0);
        const float alpha = sw / (2.0f * qq);
        const float inv_a0 = 1.0f / (1.0f + alpha / A);
        b0 = (1.0f + alpha * A) * inv_a0;
        b1 = (-2.0f * cw) * inv_a0;
        b2 = (1.0f - alpha * A) * inv_a0;
        a1 = b1;
        a2 = (1.0f - alpha / A) * inv_a0;
    }
};

// Unconditionally stable complex-phasor damped modal resonator bank.
// Used ONLY with physically realistic viscoelastic damping (never cartoonish long sine rings!).
struct ModalBank {
    static constexpr std::size_t kMaxModes = 16;
    std::size_t count = 0;
    std::array<float, kMaxModes> c_re{};
    std::array<float, kMaxModes> c_im{};
    std::array<float, kMaxModes> gain{};
    std::array<float, kMaxModes> z_re{};
    std::array<float, kMaxModes> z_im{};

    void clear() noexcept {
        count = 0;
        z_re.fill(0.0f);
        z_im.fill(0.0f);
    }

    void reset_state() noexcept {
        z_re.fill(0.0f);
        z_im.fill(0.0f);
    }

    void add_mode(float freq_hz, float t60_sec, float amp, float sr = kSampleRate) noexcept {
        if (count >= kMaxModes || freq_hz < 18.0f || freq_hz >= sr * 0.47f || amp <= 0.0f) return;
        const float tau = std::max(0.0008f, t60_sec);
        const float r = std::exp(-6.9077553f / (tau * sr));
        const float w = kTwoPi * freq_hz / sr;
        const float norm = amp * std::sqrt(std::clamp(1.0f - r, 0.00025f, 0.35f)) * 2.0f;
        c_re[count] = r * std::cos(w);
        c_im[count] = r * std::sin(w);
        gain[count] = norm;
        z_re[count] = 0.0f;
        z_im[count] = 0.0f;
        ++count;
    }

    float tick(float excitation) noexcept {
        float sum = 0.0f;
        for (std::size_t i = 0; i < count; ++i) {
            const float re = c_re[i] * z_re[i] - c_im[i] * z_im[i] + gain[i] * excitation;
            const float im = c_re[i] * z_im[i] + c_im[i] * z_re[i];
            z_re[i] = re;
            z_im[i] = im;
            sum += im;
        }
        return sum;
    }
};

// 3D Solid-Body Internal Waveguide Diffuser (4x4 Hadamard micro-FDN).
// Gives wood planks, tree trunks, boulders, cobbles, boots, and thick glass real dense 3D physical
// mass and internal boundary reflections (0.25 ms .. 7.5 ms) instead of hollow "xylophone" sine tones!
struct SolidBodyWaveguide {
    static constexpr std::size_t kCap = 512;
    std::array<std::array<float, kCap>, 4> buf{};
    std::array<std::size_t, 4> len = {19, 37, 67, 113};
    std::array<std::size_t, 4> wp{};
    std::array<OnePoleLP, 4> damp{};
    float feedback = 0.55f;

    void configure(float size_ms, float t60_ms, float damp_hz, Rng& rng, float sr = kSampleRate) noexcept {
        static constexpr std::array<float, 4> kRatios = {0.41f, 0.67f, 0.93f, 1.31f};
        const float base_samps = std::clamp(size_ms * 0.001f * sr, 6.0f, 360.0f);
        float mean_samps = 0.0f;
        for (std::size_t i = 0; i < 4; ++i) {
            const std::size_t d = std::clamp<std::size_t>(
                static_cast<std::size_t>(base_samps * kRatios[i] * rng.range(0.92f, 1.08f)),
                4, kCap - 2);
            len[i] = d;
            wp[i] = 0;
            buf[i].fill(0.0f);
            damp[i].reset();
            damp[i].set_cutoff(damp_hz * rng.range(0.88f, 1.12f), sr);
            mean_samps += static_cast<float>(d);
        }
        mean_samps *= 0.25f;
        const float safe_t60 = std::max(1.5f, t60_ms) * 0.001f * sr;
        feedback = std::clamp(std::pow(10.0f, -3.0f * mean_samps / safe_t60), 0.05f, 0.89f);
    }

    float tick(float x) noexcept {
        std::array<float, 4> r{};
        for (std::size_t i = 0; i < 4; ++i) {
            r[i] = damp[i].tick(buf[i][wp[i]]);
        }
        // Orthogonal 4x4 Hadamard reflection matrix (0.5 * H_4)
        const float s0 = r[0] + r[1];
        const float s1 = r[0] - r[1];
        const float s2 = r[2] + r[3];
        const float s3 = r[2] - r[3];
        const std::array<float, 4> h = {
            0.5f * (s0 + s2),
            0.5f * (s1 + s3),
            0.5f * (s0 - s2),
            0.5f * (s1 - s3)
        };
        for (std::size_t i = 0; i < 4; ++i) {
            const float inj = (i & 1u) ? -x * 0.5f : x * 0.5f;
            buf[i][wp[i]] = h[i] * feedback + inj;
            if (++wp[i] >= len[i]) wp[i] = 0;
        }
        return (r[0] - r[1] + r[2] - r[3]) * 0.65f;
    }
};

// Broadband Friedlander Acoustic Micro-Shocklet:
//   p(t) = A * (1 - t/tau) * exp(-t/tau)  (+ optional ground reflection bounce!)
// Physically models the non-tonal broadband pressure wave emitted when a grass stem snaps,
// a sand grain slips, two pebbles click, wood cellulose tears, or a rock crystal cleaves.
// ZERO sine-wave ringing!
inline void add_friedlander_shocklet(std::vector<float>& out,
                                     std::size_t start_sample,
                                     float tau_ms,
                                     float amplitude,
                                     Rng& rng,
                                     float ground_refl = 0.35f,
                                     float sr = kSampleRate) noexcept {
    if (start_sample >= out.size() || std::abs(amplitude) < 1e-5f) return;
    const float tau_samps = std::clamp(tau_ms * 0.001f * sr, 1.4f, 180.0f);
    const std::size_t len = std::min<std::size_t>(
        out.size() - start_sample,
        static_cast<std::size_t>(std::ceil(tau_samps * 6.5f)) + 2);
    const float inv_tau = 1.0f / tau_samps;
    const float pol = (rng.next_u64() & 1ULL) ? 1.0f : -1.0f;
    const float amp = amplitude * pol;
    const std::size_t refl_delay = static_cast<std::size_t>(rng.range(4.0f, 22.0f));

    for (std::size_t k = 0; k < len; ++k) {
        const float u = static_cast<float>(k) * inv_tau;
        // Smooth 1-sample onset ramp to prevent Nyquist aliasing on ultra-fast 0.04 ms cracks
        const float onset = (k == 0) ? 0.45f : 1.0f;
        const float w = onset * (1.0f - u) * std::exp(-u);
        out[start_sample + k] += amp * w;
        if (ground_refl != 0.0f && start_sample + k + refl_delay < out.size()) {
            out[start_sample + k + refl_delay] -= amp * ground_refl * w * 0.72f;
        }
    }
}

// Nonlinear Hertzian solid contact force pulse with broadband micro-asperities.
inline void add_hertz_contact_pulse(std::vector<float>& force_buf,
                                    std::size_t start_sample,
                                    float contact_ms,
                                    float amplitude,
                                    float roughness,
                                    Rng& rng,
                                    float sr = kSampleRate) {
    if (start_sample >= force_buf.size() || amplitude <= 0.0f) return;
    const std::size_t dur = std::max<std::size_t>(
        4, static_cast<std::size_t>(std::lround(contact_ms * 0.001f * sr)));
    const std::size_t end = std::min(force_buf.size(), start_sample + dur);
    OnePoleLP rough_lp;
    rough_lp.set_cutoff(std::clamp(4200.0f / std::max(0.25f, contact_ms), 800.0f, 16000.0f), sr);
    const float inv_dur = kPi / static_cast<float>(dur);
    for (std::size_t i = start_sample; i < end; ++i) {
        const float phase = static_cast<float>(i - start_sample) * inv_dur;
        const float s = std::sin(phase);
        const float hertz = s * std::sqrt(std::max(0.0f, s));
        const float micro = rough_lp.tick(rng.bipolar());
        force_buf[i] += amplitude * hertz * (1.0f + roughness * micro);
    }
}

// Realistic Studio Footwear Thud & Subtle Leather/Fabric Foley:
// Anchors footsteps with a tight, controlled rubber/leather boot sole thud that NEVER
// overwhelms the surface texture (soft sand/snow/foliage get gentle low-end; hard wood/stone get crisp tap).
inline void add_footwear_foley_base(std::vector<float>& out,
                                    std::size_t heel_idx,
                                    std::size_t toe_idx,
                                    float weight_gain,
                                    float surface_hardness,
                                    bool right_foot,
                                    Rng& rng) {
    if (heel_idx >= out.size() || weight_gain <= 0.0f) return;

    const float foot_asym = right_foot ? 1.04f : 0.96f;
    const float f_sole = (74.0f + 68.0f * surface_hardness) * foot_asym * rng.range(0.95f, 1.05f);
    const float decay_sole = 115.0f + 55.0f * (1.0f - surface_hardness); // tight 10..16 ms thud!
    const float sole_amp = weight_gain * (0.075f + 0.095f * surface_hardness);
    const std::size_t sole_len = std::min<std::size_t>(out.size() - heel_idx, 1200);
    float ph = 0.0f;
    for (std::size_t k = 0; k < sole_len; ++k) {
        const float t = static_cast<float>(k) * kInvSampleRate;
        const float f_inst = f_sole * (1.0f + 0.50f * std::exp(-240.0f * t));
        ph += kTwoPi * f_inst * kInvSampleRate;
        const float env = std::min(1.0f, t * 1100.0f) * std::exp(-decay_sole * t);
        out[heel_idx + k] += sole_amp * env * std::sin(ph);
    }
    // Crisp sole-tread contact transient on hard surfaces (stone, wood, ice, slate, glass)
    if (surface_hardness > 0.45f) {
        const float snap_amp = weight_gain * (surface_hardness - 0.35f) * 0.48f;
        add_friedlander_shocklet(out, heel_idx, rng.range(0.12f, 0.30f), snap_amp, rng, 0.45f);
        if (toe_idx < out.size()) {
            add_friedlander_shocklet(out, toe_idx, rng.range(0.16f, 0.36f), snap_amp * 0.62f, rng, 0.40f);
        }
    }

    // Subtle leather boot flex & heavy canvas/denim trouser rustle
    VelvetCrackle cloth_weave;
    Biquad cloth_bp;
    cloth_bp.set_bandpass(rng.range(1250.0f, 2100.0f) * foot_asym, 1.10f);
    const std::size_t rustle_len = std::min<std::size_t>(
        out.size() - heel_idx, static_cast<std::size_t>(0.115f * kSampleRate));
    for (std::size_t k = 0; k < rustle_len; ++k) {
        const float u = static_cast<float>(k) / static_cast<float>(rustle_len);
        const float env = std::sin(kPi * std::pow(u, 0.7f)) * std::exp(-2.6f * u);
        out[heel_idx + k] += weight_gain * 0.045f * env * cloth_bp.tick(cloth_weave.tick(rng, 1800.0f, 1.6f, 0.5f));
    }
}

// Realistic Turbulent Hydrodynamic Bubble & Film-Snap Oscillator:
// Unlike cartoon high-Q sine chirps ("bloop-weeep!"), real bubbles in turbulent splashes
// begin with a broadband film-pinch snap, have heavy radiation/turbulent damping (Q = 3.5 .. 9.5),
// and exhibit only a modest natural pitch rise (3% .. 12%)!
inline void render_minnaert_bubble(std::vector<float>& mix,
                                   std::size_t start_sample,
                                   float radius_mm,
                                   float amplitude,
                                   float chirp_amount,
                                   Rng& rng,
                                   float q_override = 0.0f,
                                   float sr = kSampleRate) {
    if (start_sample >= mix.size() || amplitude <= 0.0f) return;
    const float r_mm = std::clamp(radius_mm, 0.30f, 22.0f);
    const float f0 = std::clamp(3260.0f / r_mm, 145.0f, 11000.0f);

    // Broadband water-film pinch-off snap at bubble birth!
    add_friedlander_shocklet(mix, start_sample, std::clamp(0.08f + 0.04f * r_mm, 0.08f, 0.65f),
                             amplitude * 0.42f, rng, -0.30f, sr);

    // Realistic turbulent-water Q (~4..9 in splashes, ~13..18 only for isolated calm cave drips)
    const float q_bubble = (q_override > 0.5f)
        ? q_override
        : std::clamp(8.5f - 0.22f * r_mm + rng.range(-1.2f, 1.5f), 3.2f, 10.5f);
    const float decay_rate = kPi * f0 / q_bubble;
    const float dur_sec = std::clamp(4.6f / decay_rate, 0.004f, 0.11f);
    const std::size_t dur = static_cast<std::size_t>(dur_sec * sr);
    const std::size_t end = std::min(mix.size(), start_sample + dur);
    const std::size_t attack = std::max<std::size_t>(4, static_cast<std::size_t>(0.00045f * sr));
    const float realistic_chirp = std::clamp(chirp_amount * 0.18f, 0.02f, 0.14f);

    float phase = rng.range(0.0f, kTwoPi);
    for (std::size_t i = start_sample; i < end; ++i) {
        const std::size_t k = i - start_sample;
        const float t = static_cast<float>(k) / sr;
        const float att = (k < attack)
            ? (0.5f - 0.5f * std::cos(kPi * static_cast<float>(k) / static_cast<float>(attack)))
            : 1.0f;
        const float env = att * std::exp(-decay_rate * t);
        if (env < 1e-4f) break;
        const float norm_t = t / dur_sec;
        const float inst_f = std::min(sr * 0.44f, f0 * (1.0f + realistic_chirp * norm_t));
        phase += kTwoPi * inst_f / sr;
        if (phase > kTwoPi) phase -= kTwoPi;
        mix[i] += amplitude * env * std::sin(phase) * 0.78f;
    }
}

// Gentle asymmetric analog-style soft saturator (adds subtle natural compression on hard peaks).
inline float soft_saturate(float x) noexcept {
    const float ax = std::abs(x);
    if (ax <= 0.62f) return x;
    const float sign = (x >= 0.0f) ? 1.0f : -1.0f;
    const float over = (ax - 0.62f) / 0.38f;
    return sign * (0.62f + 0.38f * (over / (1.0f + over + 0.40f * over * over)));
}

inline void finalize_mono_clip(std::vector<float>& samples,
                               float target_peak,
                               float fade_in_ms = 0.30f,
                               float fade_out_ms = 4.5f,
                               float studio_mic_lp_hz = 5000.0f,
                               float sr = kSampleRate) {
    if (samples.empty()) return;
    DcBlocker dc;
    Biquad mic_lp;
    mic_lp.set_lowpass(std::clamp(studio_mic_lp_hz, 1200.0f, 16000.0f), 0.707f, sr);
    for (float& s : samples) {
        s = mic_lp.tick(dc.tick(s));
    }

    float max_abs = 0.0f;
    for (float s : samples) max_abs = std::max(max_abs, std::abs(s));

    // Trim trailing near-silence so exported .wav files stay crisp and compact on disk
    if (max_abs > 1e-6f) {
        const float thresh = max_abs * 0.0012f; // -58 dB relative to peak
        std::size_t last_sig = samples.size() - 1;
        while (last_sig > static_cast<std::size_t>(0.035f * sr) &&
               std::abs(samples[last_sig]) < thresh) {
            --last_sig;
        }
        const std::size_t keep = std::min(
            samples.size(), last_sig + static_cast<std::size_t>(0.014f * sr));
        samples.resize(keep);
    }

    const std::size_t fi = std::min<std::size_t>(
        samples.size() / 4, static_cast<std::size_t>(fade_in_ms * 0.001f * sr));
    for (std::size_t i = 0; i < fi; ++i) {
        const float w = 0.5f - 0.5f * std::cos(kPi * static_cast<float>(i) / static_cast<float>(fi));
        samples[i] *= w;
    }
    const std::size_t fo = std::min<std::size_t>(
        samples.size() / 2, static_cast<std::size_t>(fade_out_ms * 0.001f * sr));
    for (std::size_t i = 0; i < fo; ++i) {
        const float w = 0.5f - 0.5f * std::cos(kPi * static_cast<float>(i) / static_cast<float>(fo));
        samples[samples.size() - 1 - i] *= w;
    }

    max_abs = 0.0f;
    for (float s : samples) max_abs = std::max(max_abs, std::abs(s));
    if (max_abs > 1e-6f && target_peak > 0.0f) {
        const float g = target_peak / max_abs;
        for (float& s : samples) s = soft_saturate(s * g);
    }
}

template <std::size_t Capacity>
struct DelayLine {
    std::array<float, Capacity> buf{};
    std::size_t write_pos = 0;

    void reset() noexcept {
        buf.fill(0.0f);
        write_pos = 0;
    }

    void push(float x) noexcept {
        buf[write_pos] = x;
        write_pos = (write_pos + 1) % Capacity;
    }

    float read_linear(float delay_samples) const noexcept {
        const float clamped = std::clamp(delay_samples, 0.0f, static_cast<float>(Capacity - 3));
        const float rp = static_cast<float>(write_pos) - 1.0f - clamped;
        float wrapped = rp;
        while (wrapped < 0.0f) wrapped += static_cast<float>(Capacity);
        const std::size_t i0 = static_cast<std::size_t>(wrapped) % Capacity;
        const std::size_t i1 = (i0 + 1) % Capacity;
        const float frac = wrapped - std::floor(wrapped);
        return buf[i0] + frac * (buf[i1] - buf[i0]);
    }
};

template <std::size_t MaxLen>
struct AllpassDiffuser {
    std::array<float, MaxLen> buf{};
    std::size_t len = MaxLen / 2;
    std::size_t pos = 0;
    float g = 0.62f;

    void configure(std::size_t delay_samples, float feedback) noexcept {
        len = std::clamp<std::size_t>(delay_samples, 4, MaxLen - 1);
        g = std::clamp(feedback, -0.85f, 0.85f);
    }

    void reset() noexcept {
        buf.fill(0.0f);
        pos = 0;
    }

    float tick(float x) noexcept {
        const float d = buf[pos];
        const float v = x - g * d;
        buf[pos] = v;
        if (++pos >= len) pos = 0;
        return d + g * v;
    }
};

// Studio-grade Early-Reflections + Modulated 8-line FDN Stereo Environmental Reverb.
// Early reflection taps (5..24 ms) establish natural room/forest/cavern walls, while slow LFO
// delay modulation inside the 8-line Householder FDN eliminates any metallic ringing!
class FdnStereoReverb {
public:
    FdnStereoReverb() noexcept {
        diff_l0_.configure(137, 0.60f);
        diff_l1_.configure(313, 0.54f);
        diff_r0_.configure(163, 0.60f);
        diff_r1_.configure(353, 0.54f);
        set_preset_target(0.26f, 3800.0f, 0.72f, 0.045f);
        cur_feedback_ = target_feedback_;
        cur_wet_ = target_wet_;
        for (auto& lp : damp_lp_) lp.set_cutoff(3800.0f);
        er_lp_l_.set_cutoff(4200.0f);
        er_lp_r_.set_cutoff(4200.0f);
        hp_in_l_.set_highpass(115.0f, 0.707f);
        hp_in_r_.set_highpass(115.0f, 0.707f);
    }

    void reset() noexcept {
        for (auto& line : lines_) line.fill(0.0f);
        write_idx_.fill(0);
        er_line_l_.reset();
        er_line_r_.reset();
        for (auto& lp : damp_lp_) lp.reset();
        er_lp_l_.reset(); er_lp_r_.reset();
        diff_l0_.reset(); diff_l1_.reset();
        diff_r0_.reset(); diff_r1_.reset();
        hp_in_l_.reset(); hp_in_r_.reset();
    }

    void set_preset_target(float rt60_sec, float wall_damp_hz, float room_scale, float wet_level) noexcept {
        room_scale_ = std::clamp(room_scale, 0.45f, 1.35f);
        for (std::size_t i = 0; i < 8; ++i) {
            const float d = std::clamp(base_delays_[i] * room_scale_, 260.0f, static_cast<float>(kMaxLine - 16));
            line_len_[i] = d;
        }
        const float mean_delay_sec = (2250.0f * room_scale_) * kInvSampleRate;
        const float safe_rt60 = std::clamp(rt60_sec, 0.12f, 4.2f);
        target_feedback_ = std::clamp(std::pow(10.0f, -3.0f * mean_delay_sec / safe_rt60), 0.10f, 0.93f);
        target_wet_ = std::clamp(wet_level, 0.0f, 0.62f);
        const float damp = std::clamp(wall_damp_hz, 450.0f, 12000.0f);
        for (auto& lp : damp_lp_) lp.set_cutoff(damp);
        er_lp_l_.set_cutoff(std::min(14000.0f, damp * 1.35f));
        er_lp_r_.set_cutoff(std::min(14000.0f, damp * 1.35f));
    }

    void tick(float send_l, float send_r, float& out_l, float& out_r) noexcept {
        cur_feedback_ += 0.0005f * (target_feedback_ - cur_feedback_);
        cur_wet_ += 0.0005f * (target_wet_ - cur_wet_);
        if (cur_wet_ < 0.0004f && std::abs(send_l) < 1e-6f && std::abs(send_r) < 1e-6f) {
            out_l = out_r = 0.0f;
            return;
        }

        const float in_l = hp_in_l_.tick(send_l);
        const float in_r = hp_in_r_.tick(send_r);

        // 1) Natural stereo 6-tap Early Reflections (5 ms .. 25 ms)
        er_line_l_.push(in_l);
        er_line_r_.push(in_r);
        const float s = room_scale_;
        const float erl = er_lp_l_.tick(
            0.42f * er_line_l_.read_linear(263.0f * s) -
            0.31f * er_line_r_.read_linear(449.0f * s) +
            0.24f * er_line_l_.read_linear(739.0f * s) +
            0.18f * er_line_r_.read_linear(1091.0f * s));
        const float err = er_lp_r_.tick(
            0.42f * er_line_r_.read_linear(293.0f * s) -
            0.31f * er_line_l_.read_linear(487.0f * s) +
            0.24f * er_line_r_.read_linear(797.0f * s) +
            0.18f * er_line_l_.read_linear(1153.0f * s));

        // 2) Diffused late FDN with subtle LFO delay modulation (destroys metallic comb artifacts!)
        const float dl = diff_l1_.tick(diff_l0_.tick(in_l + erl * 0.35f));
        const float dr = diff_r1_.tick(diff_r0_.tick(in_r + err * 0.35f));

        lfo_phase_ += 0.72f * kTwoPi * kInvSampleRate;
        if (lfo_phase_ > kTwoPi) lfo_phase_ -= kTwoPi;

        std::array<float, 8> rd{};
        float sum = 0.0f;
        for (std::size_t i = 0; i < 8; ++i) {
            const float mod = 3.4f * std::sin(lfo_phase_ + static_cast<float>(i) * 0.785398f);
            const float delay_f = line_len_[i] + mod;
            float rp_f = static_cast<float>(write_idx_[i]) - delay_f;
            while (rp_f < 0.0f) rp_f += static_cast<float>(kMaxLine);
            const std::size_t i0 = static_cast<std::size_t>(rp_f) % kMaxLine;
            const std::size_t i1 = (i0 + 1) % kMaxLine;
            const float frac = rp_f - std::floor(rp_f);
            const float raw = lines_[i][i0] + frac * (lines_[i][i1] - lines_[i][i0]);
            const float v = damp_lp_[i].tick(raw);
            rd[i] = v;
            sum += v;
        }

        const float householder = 0.25f * sum;
        for (std::size_t i = 0; i < 8; ++i) {
            const float inj = (i & 1u) ? dr : dl;
            const float sign_inj = (i & 2u) ? -0.34f : 0.34f;
            const std::size_t wp = write_idx_[i];
            lines_[i][wp] = (rd[i] - householder) * cur_feedback_ + inj * sign_inj;
            write_idx_[i] = (wp + 1 >= kMaxLine) ? 0 : (wp + 1);
        }

        const float late_l = (rd[0] + rd[2] - rd[4] + rd[6]) * 0.38f;
        const float late_r = (rd[1] - rd[3] + rd[5] + rd[7]) * 0.38f;
        out_l = (erl * 0.36f + late_l) * cur_wet_;
        out_r = (err * 0.36f + late_r) * cur_wet_;
    }

private:
    static constexpr std::size_t kMaxLine = 5600;
    static constexpr std::array<float, 8> base_delays_ = {
        1187.0f, 1453.0f, 1789.0f, 2137.0f, 2477.0f, 2861.0f, 3259.0f, 3767.0f
    };
    std::array<std::array<float, kMaxLine>, 8> lines_{};
    std::array<float, 8> line_len_ = {1187.f, 1453.f, 1789.f, 2137.f, 2477.f, 2861.f, 3259.f, 3767.f};
    std::array<std::size_t, 8> write_idx_{};
    DelayLine<2048> er_line_l_{}, er_line_r_{};
    OnePoleLP er_lp_l_{}, er_lp_r_{};
    std::array<OnePoleLP, 8> damp_lp_{};
    AllpassDiffuser<256> diff_l0_{}, diff_r0_{};
    AllpassDiffuser<512> diff_l1_{}, diff_r1_{};
    Biquad hp_in_l_{}, hp_in_r_{};
    float room_scale_ = 0.72f;
    float lfo_phase_ = 0.0f;
    float target_feedback_ = 0.45f;
    float cur_feedback_ = 0.45f;
    float target_wet_ = 0.045f;
    float cur_wet_ = 0.045f;
};

} // namespace voxgie::dsp
