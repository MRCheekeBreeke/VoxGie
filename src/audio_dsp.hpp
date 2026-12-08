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

// Smooth organic pink-brown friction stream (ZERO Geiger-counter static crackle!):
// Replaces discontinuous impulse bursts with continuous 1/f pink micro-friction gently
// contoured by slow natural contact-pressure variation, eliminating all static/radio crackle.
struct VelvetCrackle {
    PinkNoise pink;
    float tilt_z = 0.0f;
    float env_z = 0.0f;

    float tick(Rng& rng, float density_hz, float /*power_exp*/ = 1.6f, float /*grain_ms*/ = 0.55f) noexcept {
        // Higher density_hz gently opens top-end air (from 3.0 kHz up to 12.5 kHz), smoothly & continuously
        const float cutoff = std::clamp(2600.0f + density_hz * 1.6f, 2800.0f, 12500.0f);
        const float a = std::exp(-kTwoPi * cutoff * kInvSampleRate);
        env_z = 0.9979f * env_z + 0.0021f * (rng.bipolar() * 1.4f);
        const float mod = std::clamp(0.88f + 0.24f * env_z, 0.68f, 1.16f);
        const float x = pink.tick(rng);
        tilt_z = (1.0f - a) * x + a * tilt_z;
        return tilt_z * mod * 1.35f;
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
    OnePoleLP direct_lp{};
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
        direct_lp.reset();
        direct_lp.set_cutoff(std::clamp(damp_hz * 1.45f, 2200.0f, 11000.0f), sr);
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
        return (r[0] - r[1] + r[2] - r[3]) * 0.65f + direct_lp.tick(x) * 0.22f;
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
        // Smooth 3-sample onset ramp prevents digital needle/vinyl click artifacts!
        const float onset = (k == 0) ? 0.22f : ((k == 1) ? 0.62f : ((k == 2) ? 0.90f : 1.0f));
        const float w = onset * (1.0f - u) * std::exp(-u);
        out[start_sample + k] += amp * w;
        if (ground_refl != 0.0f && start_sample + k + refl_delay < out.size()) {
            out[start_sample + k + refl_delay] -= amp * ground_refl * w * 0.65f;
        }
    }
}

// Nonlinear Hertzian solid contact force pulse with smooth micro-contour (no noise crackle).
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
    rough_lp.set_cutoff(1400.0f, sr);
    const float inv_dur = kPi / static_cast<float>(dur);
    for (std::size_t i = start_sample; i < end; ++i) {
        const float phase = static_cast<float>(i - start_sample) * inv_dur;
        const float s = std::sin(phase);
        const float hertz = s * std::sqrt(std::max(0.0f, s));
        const float micro = rough_lp.tick(rng.bipolar());
        force_buf[i] += amplitude * hertz * (1.0f + roughness * 0.22f * micro);
    }
}

// Realistic Studio Footwear Thud & Subtle Leather/Fabric Foley:
// Full-bodied low-end boot sole impact + smooth, crackle-free fabric movement.
inline void add_footwear_foley_base(std::vector<float>& out,
                                    std::size_t heel_idx,
                                    std::size_t toe_idx,
                                    float weight_gain,
                                    float surface_hardness,
                                    bool right_foot,
                                    Rng& rng) {
    if (heel_idx >= out.size() || weight_gain <= 0.0f) return;

    const float foot_asym = right_foot ? 1.04f : 0.96f;
    const float f_sole = (68.0f + 62.0f * surface_hardness) * foot_asym * rng.range(0.95f, 1.05f);
    const float decay_sole = 98.0f + 48.0f * (1.0f - surface_hardness);
    const float sole_amp = weight_gain * (0.13f + 0.12f * surface_hardness);
    const std::size_t sole_len = std::min<std::size_t>(out.size() - heel_idx, 1400);
    float ph = 0.0f;
    for (std::size_t k = 0; k < sole_len; ++k) {
        const float t = static_cast<float>(k) * kInvSampleRate;
        const float f_inst = f_sole * (1.0f + 0.45f * std::exp(-220.0f * t));
        ph += kTwoPi * f_inst * kInvSampleRate;
        const float env = std::min(1.0f, t * 900.0f) * std::exp(-decay_sole * t);
        out[heel_idx + k] += sole_amp * env * std::sin(ph);
    }
    if (surface_hardness > 0.45f) {
        const float snap_amp = weight_gain * (surface_hardness - 0.35f) * 0.42f;
        add_friedlander_shocklet(out, heel_idx, rng.range(0.14f, 0.32f), snap_amp, rng, 0.42f);
        if (toe_idx < out.size()) {
            add_friedlander_shocklet(out, toe_idx, rng.range(0.18f, 0.38f), snap_amp * 0.58f, rng, 0.38f);
        }
    }

    // Smooth broadband denim/canvas trouser rustle (pure PinkNoise, zero crackle!)
    PinkNoise cloth_pink;
    Biquad cloth_bp;
    cloth_bp.set_bandpass(rng.range(900.0f, 1650.0f) * foot_asym, 0.75f);
    const std::size_t rustle_len = std::min<std::size_t>(
        out.size() - heel_idx, static_cast<std::size_t>(0.110f * kSampleRate));
    for (std::size_t k = 0; k < rustle_len; ++k) {
        const float u = static_cast<float>(k) / static_cast<float>(rustle_len);
        const float env = std::sin(kPi * std::pow(u, 0.72f)) * std::exp(-2.6f * u);
        out[heel_idx + k] += weight_gain * 0.032f * env * cloth_bp.tick(cloth_pink.tick(rng));
    }
}

// Authentic Minnaert-Devin-Van den Doel Acoustic Water Bubble Oscillator with Hydrodynamic DSP Conditioning:
// Air cavities entrained in liquid resonate at f0 = 3.26 / R_m with natural liquid radiation/thermal/viscous
// damping, a soft hydrodynamic cavity pinch-off transient (band-limited pink water film), subtle turbulent
// wall-shape FM/AM breathing, and viscous fluid low-pass smoothing — delivering lush, organic liquid bubbles
// with ZERO dry synthetic sine-wave ringing!
inline void render_minnaert_bubble(std::vector<float>& mix,
                                   std::size_t start_sample,
                                   float radius_mm,
                                   float amplitude,
                                   float chirp_amount,
                                   Rng& rng,
                                   float q_override = 0.0f,
                                   float sr = kSampleRate) {
    if (start_sample >= mix.size() || amplitude <= 0.0f) return;
    const float r_mm = std::clamp(radius_mm, 0.32f, 24.0f);
    const float f0 = std::clamp(3260.0f / r_mm, 135.0f, 9200.0f);

    // Realistic turbulent-water radiation damping by default; honors explicit calm-pool Q overrides (e.g. cave drips)
    const float q_bubble = (q_override > 0.5f)
        ? std::clamp(q_override, 6.5f, 36.0f)
        : std::clamp(19.0f - 0.42f * r_mm + rng.range(-1.8f, 2.0f), 7.5f, 20.5f);
    const bool calm_droplet = (q_bubble > 24.5f);
    const float decay_rate = kPi * f0 / q_bubble;
    const float dur_sec = std::clamp(5.4f / decay_rate, 0.008f, 0.22f);
    const std::size_t dur = static_cast<std::size_t>(dur_sec * sr);
    const std::size_t end = std::min(mix.size(), start_sample + dur);
    const std::size_t attack = std::max<std::size_t>(16, static_cast<std::size_t>(0.00125f * sr));
    const float chirp = std::clamp(chirp_amount, -0.06f, 0.72f);

    // Strasberg ellipsoidal liquid-wall breathing + organic turbulence micro-drift
    const float wobble_depth = std::clamp(0.06f + (r_mm > 3.2f ? (r_mm - 3.2f) * 0.024f : 0.0f), 0.05f, 0.28f);
    const float wobble_hz = f0 * rng.range(0.11f, 0.17f);
    float phase = rng.range(0.0f, kTwoPi);
    float w_phase = rng.range(0.0f, kTwoPi);

    PinkNoise film_pink;
    Biquad pinch_bp;
    pinch_bp.set_bandpass(std::clamp(f0 * 1.18f, 180.0f, 5400.0f), 1.65f);
    OnePoleLP turb_fm_lp, fluid_lp;
    turb_fm_lp.set_cutoff(std::clamp(f0 * 0.22f, 35.0f, 260.0f), sr);
    fluid_lp.set_cutoff(std::clamp(f0 * 2.65f + 650.0f, 950.0f, 9600.0f), sr);
    const float pinch_tau = std::clamp(0.0022f + 0.00035f * r_mm, 0.0020f, 0.0068f);

    for (std::size_t i = start_sample; i < end; ++i) {
        const std::size_t k = i - start_sample;
        const float t = static_cast<float>(k) / sr;
        const float att = (k < attack)
            ? (0.5f - 0.5f * std::cos(kPi * static_cast<float>(k) / static_cast<float>(attack)))
            : 1.0f;
        // Two-stage radiation + viscous envelope eliminates lingering pure-tone tails in turbulent streams
        const float visc_k = calm_droplet ? 0.06f : 0.28f;
        const float env = att * std::exp(-decay_rate * t * (1.0f + visc_k * (t / dur_sec)));
        if (k >= attack && env < 1e-4f) break;

        const float norm_t = t / dur_sec;
        const float turb_fm = turb_fm_lp.tick(rng.bipolar()) * (calm_droplet ? 0.012f : 0.045f);
        const float inst_f = std::min(sr * 0.42f,
            f0 * (1.0f + chirp * norm_t * std::sqrt(norm_t) + turb_fm));
        phase += kTwoPi * inst_f / sr;
        if (phase > kTwoPi) phase -= kTwoPi;
        w_phase += kTwoPi * wobble_hz / sr;
        if (w_phase > kTwoPi) w_phase -= kTwoPi;

        const float shape_mod = 1.0f + (calm_droplet ? wobble_depth * 0.35f : wobble_depth) * std::sin(w_phase);
        const float body_osc = std::sin(phase + 0.14f * wobble_depth * std::cos(w_phase))
                             + (0.085f * std::exp(-2.2f * norm_t)) * std::sin(2.0f * phase);
        // Hydrodynamic cavity pinch-off & surface film release blends bubble into real water
        const float pinch_env = att * std::exp(-t / pinch_tau);
        const float pinch_gain = calm_droplet ? 0.08f : 1.0f;
        const float wet_pinch = pinch_bp.tick(film_pink.tick(rng)) * (0.42f * pinch_env + 0.11f * env) * pinch_gain;
        const float s = fluid_lp.tick(env * shape_mod * body_osc + wet_pinch);
        mix[i] += amplitude * s;
    }
}

template<std::size_t MaxDelay>
struct LiquidAllpass {
    std::array<float, MaxDelay> buf{};
    std::size_t delay = 32;
    std::size_t idx = 0;
    float g = 0.45f;
    void configure(std::size_t d, float gain) noexcept {
        delay = std::clamp<std::size_t>(d, 1, MaxDelay - 1);
        g = std::clamp(gain, -0.75f, 0.75f);
        idx = 0;
    }
    float tick(float x) noexcept {
        const float d = buf[idx];
        const float w = x + g * d;
        buf[idx] = w;
        idx = (idx + 1) % delay;
        return d - g * w;
    }
};

// Stochastic Liquid Bubble Population (Van den Doel 2005) with Multi-Path Fluid Diffusion:
// Renders an ensemble of power-law-distributed rising bubbles into a dedicated liquid sub-bus and
// passes it through dual hydrodynamic allpass diffusers + warm water-body coupling so individual
// bubbles fuse into rich, unmistakable, non-synthetic liquid movement!
inline void render_liquid_bubble_stream(std::vector<float>& mix,
                                        float t_start_sec,
                                        float t_span_sec,
                                        int bubble_count,
                                        float r_min_mm,
                                        float r_max_mm,
                                        float radius_skew,
                                        float base_amp,
                                        float chirp_min,
                                        float chirp_max,
                                        Rng& rng,
                                        float q_scale = 1.0f,
                                        float sr = kSampleRate) {
    if (mix.empty() || bubble_count <= 0 || t_span_sec <= 0.002f) return;
    const float lo_r = std::max(0.38f, std::min(r_min_mm, r_max_mm));
    const float hi_r = std::max(lo_r + 0.05f, std::max(r_min_mm, r_max_mm));

    const std::size_t i0 = std::min<std::size_t>(
        mix.size(), static_cast<std::size_t>(std::max(0.0f, t_start_sec) * sr));
    if (i0 >= mix.size()) return;
    const std::size_t tail_pad = static_cast<std::size_t>(0.22f * sr);
    const std::size_t span_n = std::min<std::size_t>(
        mix.size() - i0, static_cast<std::size_t>(t_span_sec * sr) + tail_pad);
    if (span_n < 16) return;

    std::vector<float> sub(span_n, 0.0f);
    for (int b = 0; b < bubble_count; ++b) {
        const float u_t = std::pow(rng.uniform01(), 1.32f);
        const auto pos = static_cast<std::size_t>(u_t * t_span_sec * sr);
        if (pos >= span_n) continue;

        const float u_r = std::pow(rng.uniform01(), std::max(0.4f, radius_skew));
        const float r_mm = lo_r + (hi_r - lo_r) * u_r;

        const float size_gain = 0.48f + 0.52f * std::sqrt((r_mm - lo_r) / (hi_r - lo_r));
        const float env_t = std::sin(kPi * std::min(1.0f, 0.12f + 0.88f * u_t)) * (1.0f - 0.52f * u_t);
        const float amp = base_amp * size_gain * (0.45f + 0.55f * env_t) * rng.range(0.55f, 1.25f);

        const float surf_prob = rng.uniform01();
        const float chirp = (surf_prob < 0.28f)
            ? rng.range(0.03f, std::max(0.06f, chirp_min))
            : rng.range(chirp_min, chirp_max * 0.86f);
        const float q_base = std::clamp(20.0f - 0.45f * r_mm, 8.5f, 21.0f) * q_scale;
        render_minnaert_bubble(sub, pos, r_mm, amp, chirp, rng, q_base, sr);
    }

    // Acoustic fluid-surface multi-path diffusion & gentle meniscus warmth
    LiquidAllpass<64> ap1;
    LiquidAllpass<128> ap2;
    ap1.configure(static_cast<std::size_t>(rng.range(19.0f, 43.0f)), 0.48f);
    ap2.configure(static_cast<std::size_t>(rng.range(53.0f, 103.0f)), 0.42f);
    OnePoleLP meniscus_lp;
    const float mean_f = 3260.0f / std::max(0.6f, 0.5f * (lo_r + hi_r));
    meniscus_lp.set_cutoff(std::clamp(mean_f * 2.8f + 900.0f, 1600.0f, 9800.0f), sr);
    Biquad body_warmth;
    body_warmth.set_bandpass(std::clamp(mean_f * 0.72f, 180.0f, 1400.0f), 1.15f);

    for (std::size_t k = 0; k < span_n; ++k) {
        const float dry = sub[k];
        const float diff = ap2.tick(ap1.tick(dry));
        const float wet = meniscus_lp.tick(dry * 0.58f + diff * 0.46f) + body_warmth.tick(diff) * 0.18f;
        mix[i0 + k] += wet;
    }
}

// Seamless wrap-around stereo bubble renderer for looping brook / underwater streams (zero seam click,
// hydrodynamically damped & diffused so stream bubbles sound lush and organic!).
inline void render_looped_stereo_bubble(std::vector<float>& stereo_lr,
                                        std::size_t total_frames,
                                        std::size_t start_frame,
                                        float radius_mm,
                                        float amp,
                                        float chirp_amount,
                                        float pan,
                                        Rng& rng,
                                        float sr = kSampleRate) {
    if (total_frames == 0 || stereo_lr.size() < total_frames * 2 || amp <= 0.0f) return;
    const float r_mm = std::clamp(radius_mm, 0.48f, 14.0f);
    const float f0 = std::clamp(3260.0f / r_mm, 220.0f, 6400.0f);
    const float q_bubble = std::clamp(17.5f - 0.42f * r_mm + rng.range(-1.6f, 1.8f), 7.5f, 19.0f);
    const float decay_rate = kPi * f0 / q_bubble;
    const float dur_sec = std::clamp(4.8f / decay_rate, 0.008f, 0.15f);
    const std::size_t dur = static_cast<std::size_t>(dur_sec * sr);
    const std::size_t attack = std::max<std::size_t>(16, static_cast<std::size_t>(0.0012f * sr));
    const float ang = (std::clamp(pan, -0.92f, 0.92f) + 1.0f) * (kPi * 0.25f);
    const float gl = std::cos(ang) * amp;
    const float gr = std::sin(ang) * amp;
    const std::size_t itd_r = static_cast<std::size_t>(std::max(0.0f, -pan) * 11.0f);
    const std::size_t itd_l = static_cast<std::size_t>(std::max(0.0f,  pan) * 11.0f);

    PinkNoise film_pink;
    Biquad pinch_bp;
    pinch_bp.set_bandpass(std::clamp(f0 * 1.15f, 220.0f, 4800.0f), 1.6f);
    OnePoleLP fluid_lp, turb_lp;
    fluid_lp.set_cutoff(std::clamp(f0 * 2.5f + 600.0f, 1100.0f, 8800.0f), sr);
    turb_lp.set_cutoff(120.0f, sr);

    float phase = rng.range(0.0f, kTwoPi);
    const float chirp = std::clamp(chirp_amount * 0.85f, 0.0f, 0.58f);
    for (std::size_t k = 0; k < dur; ++k) {
        const float t = static_cast<float>(k) / sr;
        const float att = (k < attack)
            ? (0.5f - 0.5f * std::cos(kPi * static_cast<float>(k) / static_cast<float>(attack)))
            : 1.0f;
        const float env = att * std::exp(-decay_rate * t * (1.0f + 0.25f * (t / dur_sec)));
        if (k >= attack && env < 1e-4f) break;
        const float norm_t = t / dur_sec;
        const float inst_f = std::min(sr * 0.42f,
            f0 * (1.0f + chirp * norm_t * std::sqrt(norm_t) + turb_lp.tick(rng.bipolar()) * 0.04f));
        phase += kTwoPi * inst_f / sr;
        if (phase > kTwoPi) phase -= kTwoPi;
        const float pinch = pinch_bp.tick(film_pink.tick(rng)) * (0.36f * att * std::exp(-t * 360.0f) + 0.10f * env);
        const float s = fluid_lp.tick(env * (std::sin(phase) + 0.07f * std::sin(2.0f * phase)) + pinch);
        const std::size_t idx_l = ((start_frame + k + itd_l) % total_frames) * 2;
        const std::size_t idx_r = ((start_frame + k + itd_r) % total_frames) * 2 + 1;
        stereo_lr[idx_l] += s * gl;
        stereo_lr[idx_r] += s * gr;
    }
}

// Natural Hydrodynamic Wavelet / Water-Sheet Slosh Burst (zero synthetic sine-bubble ringing!):
// Models a folding tongue of real liquid: a sweeping formant cavity resonance (180..950 Hz) + secondary
// liquid fold harmonic + silky surface spray sheet, driven by organic Pink/Brown turbulence.
inline void render_water_wavelet_slosh(std::vector<float>& mix,
                                       std::size_t start_sample,
                                       float dur_sec,
                                       float f_start_hz,
                                       float f_end_hz,
                                       float amplitude,
                                       float spray_amount,
                                       Rng& rng,
                                       float q_formant = 2.1f,
                                       float sr = kSampleRate) {
    if (start_sample >= mix.size() || amplitude <= 0.0f || dur_sec <= 0.008f) return;
    const std::size_t len = std::min<std::size_t>(
        mix.size() - start_sample, static_cast<std::size_t>(dur_sec * sr));
    if (len < 16) return;

    PinkNoise pink;
    BrownNoise brown;
    Biquad body_lp, cavity_bp1, cavity_bp2, spray_bp;
    const float f0 = std::clamp(f_start_hz, 110.0f, 2400.0f);
    const float f1 = std::clamp(f_end_hz,   110.0f, 2800.0f);
    const float q1 = std::clamp(q_formant, 1.15f, 3.4f);
    const float fold_ratio = rng.range(1.85f, 2.45f);
    body_lp.set_lowpass(std::clamp(std::min(f0, f1) * 0.68f, 95.0f, 280.0f), 0.78f);
    cavity_bp1.set_bandpass(f0, q1);
    cavity_bp2.set_bandpass(std::min(4600.0f, f0 * fold_ratio), q1 * 0.82f);
    spray_bp.set_bandpass(rng.range(1750.0f, 3600.0f), 0.82f);

    for (std::size_t k = 0; k < len; ++k) {
        const float u = static_cast<float>(k) / static_cast<float>(len);
        if ((k & 31u) == 0u) {
            const float cur_f = f0 + (f1 - f0) * std::pow(u, 0.78f);
            cavity_bp1.set_bandpass(cur_f, q1);
            cavity_bp2.set_bandpass(std::min(4800.0f, cur_f * fold_ratio), q1 * 0.82f);
        }
        const float env = std::sin(kPi * std::min(1.0f, std::pow(u, 0.54f))) * std::exp(-2.35f * u);
        const float spray_env = std::sin(kPi * std::min(1.0f, std::pow(u, 0.42f))) * std::exp(-3.4f * u);
        const float p = pink.tick(rng);
        const float b = brown.tick(rng);
        const float wet_src = p * 0.74f + b * 0.26f;
        const float sample = body_lp.tick(b) * env * 0.34f
                           + cavity_bp1.tick(wet_src) * env * 0.92f
                           + cavity_bp2.tick(p) * env * 0.52f
                           + spray_bp.tick(p) * spray_env * spray_amount;
        mix[start_sample + k] += amplitude * sample;
    }
}

// Multi-scale Turbulent Water Churn & Natural Droplet Patter:
// Combines overlapping sweeping liquid slosh wavelets with heavily damped, noise-infused wet droplets
// (Q ~ 3.6..6.2 instead of synthetic Q ~ 30 sine chirps) so water sounds unmistakably real and organic!
inline void render_turbulent_water_churn(std::vector<float>& mix,
                                         float t_start_sec,
                                         float t_span_sec,
                                         int wavelet_count,
                                         int droplet_count,
                                         float f_lo_hz,
                                         float f_hi_hz,
                                         float base_amp,
                                         float spray_amount,
                                         Rng& rng,
                                         float sr = kSampleRate) {
    if (mix.empty() || t_span_sec <= 0.005f || base_amp <= 0.0f) return;
    const float lo_f = std::max(115.0f, std::min(f_lo_hz, f_hi_hz));
    const float hi_f = std::max(lo_f + 40.0f, std::max(f_lo_hz, f_hi_hz));

    for (int w = 0; w < wavelet_count; ++w) {
        const float u_t = std::pow(rng.uniform01(), 1.25f);
        const float t0 = t_start_sec + u_t * t_span_sec * 0.82f;
        const auto idx = static_cast<std::size_t>(std::max(0.0f, t0) * sr);
        if (idx >= mix.size()) continue;
        const float dur = rng.range(0.042f, 0.145f) * (1.0f - 0.30f * u_t);
        const float fa = lo_f + (hi_f - lo_f) * std::pow(rng.uniform01(), 1.15f);
        const float sweep = (rng.uniform01() < 0.58f) ? rng.range(1.28f, 1.85f) : rng.range(0.56f, 0.82f);
        const float fb = std::clamp(fa * sweep, lo_f * 0.78f, hi_f * 1.45f);
        const float fade = (1.0f - 0.55f * u_t) * rng.range(0.65f, 1.25f);
        render_water_wavelet_slosh(mix, idx, dur, fa, fb, base_amp * fade,
                                   spray_amount * rng.range(0.65f, 1.25f), rng,
                                   rng.range(1.65f, 2.75f), sr);
    }

    // Short, heavily damped wet surface droplets (no cartoon sine-wave "bloop"!)
    PinkNoise drop_pink;
    for (int d = 0; d < droplet_count; ++d) {
        const float u_t = std::pow(rng.uniform01(), 1.10f);
        const float t0 = t_start_sec + u_t * t_span_sec;
        const auto idx = static_cast<std::size_t>(std::max(0.0f, t0) * sr);
        if (idx >= mix.size()) continue;

        const float f0 = rng.range(320.0f, 2100.0f);
        const float q_wet = rng.range(3.6f, 6.4f); // Fast radiation damping on turbulent water!
        const float decay = kPi * f0 / q_wet;
        const float dur_d = std::clamp(4.2f / decay, 0.005f, 0.028f);
        const std::size_t len = std::min<std::size_t>(
            mix.size() - idx, static_cast<std::size_t>(dur_d * sr));
        if (len < 8) continue;

        Biquad pat_bp;
        pat_bp.set_bandpass(f0 * 1.15f, 1.8f);
        const float amp = base_amp * 0.24f * (1.0f - 0.45f * u_t) * rng.range(0.55f, 1.25f);
        const float chirp = rng.range(0.03f, 0.11f);
        const std::size_t att_n = std::max<std::size_t>(8, static_cast<std::size_t>(0.0007f * sr));
        float ph = rng.range(0.0f, kTwoPi);
        for (std::size_t k = 0; k < len; ++k) {
            const float t = static_cast<float>(k) / sr;
            const float att = (k < att_n)
                ? (0.5f - 0.5f * std::cos(kPi * static_cast<float>(k) / static_cast<float>(att_n)))
                : 1.0f;
            const float env = att * std::exp(-decay * t);
            const float inst_f = f0 * (1.0f + chirp * (t / dur_d));
            ph += kTwoPi * inst_f / sr;
            if (ph > kTwoPi) ph -= kTwoPi;
            const float splash_tex = pat_bp.tick(drop_pink.tick(rng)) * 1.35f + 0.38f * std::sin(ph);
            mix[idx + k] += amp * env * splash_tex;
        }
    }
}

// Seamless wrap-around stereo liquid riffle/wavelet for natural babbling brooks & rivers (zero seam click!).
inline void render_looped_stereo_wavelet(std::vector<float>& stereo_lr,
                                         std::size_t total_frames,
                                         std::size_t start_frame,
                                         float dur_sec,
                                         float f_start_hz,
                                         float f_end_hz,
                                         float amp,
                                         float pan,
                                         Rng& rng,
                                         float sr = kSampleRate) {
    if (total_frames == 0 || stereo_lr.size() < total_frames * 2 || amp <= 0.0f) return;
    const std::size_t len = std::clamp<std::size_t>(
        static_cast<std::size_t>(dur_sec * sr), 32, total_frames / 2);
    PinkNoise pink;
    BrownNoise brown;
    Biquad bp1, bp2;
    const float q = rng.range(1.75f, 2.95f);
    const float fold = rng.range(1.85f, 2.35f);
    bp1.set_bandpass(f_start_hz, q);
    bp2.set_bandpass(std::min(4400.0f, f_start_hz * fold), q * 0.8f);

    const float ang = (std::clamp(pan, -0.92f, 0.92f) + 1.0f) * (kPi * 0.25f);
    const float gl = std::cos(ang) * amp;
    const float gr = std::sin(ang) * amp;

    for (std::size_t k = 0; k < len; ++k) {
        const float u = static_cast<float>(k) / static_cast<float>(len);
        if ((k & 31u) == 0u) {
            const float cf = f_start_hz + (f_end_hz - f_start_hz) * u;
            bp1.set_bandpass(cf, q);
            bp2.set_bandpass(std::min(4600.0f, cf * fold), q * 0.8f);
        }
        const float env = 0.5f - 0.5f * std::cos(kTwoPi * u);
        const float p = pink.tick(rng);
        const float b = brown.tick(rng);
        const float s = (bp1.tick(p * 0.72f + b * 0.28f) * 0.88f + bp2.tick(p) * 0.45f) * env;
        const std::size_t idx = ((start_frame + k) % total_frames) * 2;
        stereo_lr[idx]     += s * gl;
        stereo_lr[idx + 1] += s * gr;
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
                               float studio_mic_lp_hz = 16500.0f,
                               float sr = kSampleRate) {
    if (samples.empty()) return;
    DcBlocker dc;
    OnePoleLP air_smooth;
    air_smooth.set_cutoff(std::clamp(studio_mic_lp_hz, 1600.0f, 19000.0f), sr);
    for (float& s : samples) {
        s = air_smooth.tick(dc.tick(s));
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
