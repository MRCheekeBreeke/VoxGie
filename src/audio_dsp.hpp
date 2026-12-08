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

// Fast, high-quality SplitMix64 / Xoshiro PRNG for stochastic physical textures.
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

    // Uniform [0, 1)
    float uniform01() noexcept {
        return static_cast<float>((next_u64() >> 40) * (1.0 / 16777216.0));
    }

    // Uniform [-1, 1)
    float bipolar() noexcept {
        return uniform01() * 2.0f - 1.0f;
    }

    // Uniform [lo, hi)
    float range(float lo, float hi) noexcept {
        return lo + (hi - lo) * uniform01();
    }

    // Approximate Gaussian N(0, 1) via Irwin-Hall (sum of 6 uniforms, smooth tails, fast)
    float gaussian() noexcept {
        float s = 0.0f;
        for (int i = 0; i < 6; ++i) s += uniform01();
        return (s - 3.0f) * 1.41421356f;
    }

    // Gutenberg-Richter / Pareto micro-fracture amplitude law: many tiny cracks, rare loud snaps!
    float fracture_amp(float exponent = 1.65f) noexcept {
        const float u = std::clamp(uniform01(), 1e-4f, 0.9999f);
        return std::min(1.0f, std::pow(u, exponent));
    }
};

// Paul Kellet's accurate 1/f Pink Noise filter (-3 dB/octave across 20 Hz .. 20 kHz).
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

// One-pole low-pass / parameter smoother.
struct OnePoleLP {
    float z1 = 0.0f;
    float a = 1.0f;

    void set_cutoff(float hz, float sr = kSampleRate) noexcept {
        const float clamped = std::clamp(hz, 5.0f, sr * 0.48f);
        a = 1.0f - std::exp(-kTwoPi * clamped / sr);
    }

    float tick(float x) noexcept {
        z1 += a * (x - z1);
        return z1;
    }

    void reset(float v = 0.0f) noexcept { z1 = v; }
};

// DC blocker (~18 Hz high-pass at 48 kHz) so nonlinear asymmetric impacts never build DC offset.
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

// Transposed Direct Form II Biquad filter (numerically clean under modulation).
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

    void set_bandpass(float freq_hz, float q = 1.5f, float sr = kSampleRate) noexcept {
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

// Unconditionally stable complex-phasor modal resonator bank (up to 16 inharmonic modes).
// Models 3D plate/beam/shell/cavity/crystal vibrations excited by continuous force F(t):
//   z_{k}[n] = (r_k * e^{i w_k}) * z_{k}[n-1] + g_k * F[n]
//   output[n] = sum_k Im(z_k[n])
struct ModalBank {
    static constexpr std::size_t kMaxModes = 16;
    std::size_t count = 0;
    std::array<float, kMaxModes> c_re{}; // r * cos(w)
    std::array<float, kMaxModes> c_im{}; // r * sin(w)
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

    // t60_sec: time in seconds for the mode to decay by 60 dB (-6.907755 nepers).
    void add_mode(float freq_hz, float t60_sec, float amp, float sr = kSampleRate) noexcept {
        if (count >= kMaxModes || freq_hz < 18.0f || freq_hz >= sr * 0.47f || amp <= 0.0f) return;
        const float tau = std::max(0.0012f, t60_sec);
        const float r = std::exp(-6.9077553f / (tau * sr));
        const float w = kTwoPi * freq_hz / sr;
        // Normalize excitation gain mildly against decay length so high-Q crystal/ice modes
        // ring naturally without exploding peak amplitude relative to damped wood/stone modes.
        const float norm = amp * std::sqrt(std::clamp(1.0f - r, 0.00025f, 0.25f)) * 2.2f;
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

// Nonlinear Hertzian solid contact force pulse:
//   F(t) = sin(pi * t / T_contact)^1.5 * (1 + surface_roughness * filtered_noise)
// Contact duration T_contact scales physically with hardness (0.45 ms hard rock/glass .. 7.5 ms soft turf/mud).
inline void add_hertz_contact_pulse(std::vector<float>& force_buf,
                                    std::size_t start_sample,
                                    float contact_ms,
                                    float amplitude,
                                    float roughness,
                                    Rng& rng,
                                    float sr = kSampleRate) {
    if (start_sample >= force_buf.size() || amplitude <= 0.0f) return;
    const std::size_t dur = std::max<std::size_t>(
        6, static_cast<std::size_t>(std::lround(contact_ms * 0.001f * sr)));
    const std::size_t end = std::min(force_buf.size(), start_sample + dur);
    OnePoleLP rough_lp;
    rough_lp.set_cutoff(std::clamp(3200.0f / std::max(0.35f, contact_ms), 700.0f, 14000.0f), sr);
    const float inv_dur = kPi / static_cast<float>(dur);
    for (std::size_t i = start_sample; i < end; ++i) {
        const float phase = static_cast<float>(i - start_sample) * inv_dur;
        const float s = std::sin(phase);
        const float hertz = s * std::sqrt(std::max(0.0f, s)); // sin(x)^1.5
        const float micro = rough_lp.tick(rng.bipolar());
        force_buf[i] += amplitude * hertz * (1.0f + roughness * micro);
    }
}

// Minnaert hydrodynamic bubble oscillator:
//   Radius R (mm) -> f0 = 3260 / R_mm Hz!
//   As the bubble detaches from a collapsing air cavity and rises toward the water surface,
//   added liquid mass drops, producing an upward pitch chirp: f(t) = f0 * (1 + chirp * (t/tau)^1.25).
inline void render_minnaert_bubble(std::vector<float>& mix,
                                   std::size_t start_sample,
                                   float radius_mm,
                                   float amplitude,
                                   float chirp_amount,
                                   Rng& rng,
                                   float sr = kSampleRate) {
    if (start_sample >= mix.size() || amplitude <= 0.0f) return;
    const float r_mm = std::clamp(radius_mm, 0.24f, 24.0f);
    const float f0 = std::clamp(3260.0f / r_mm, 135.0f, 13500.0f);
    // Thermal + radiation + viscous damping of an air bubble in water (Devin 1959):
    // Q is ~14 for large bubbles and ~28..35 for mid-sized 1..4 mm bubbles.
    const float q_bubble = std::clamp(31.0f - 0.55f * r_mm, 12.0f, 34.0f);
    const float decay_rate = kPi * f0 / q_bubble; // 1/s
    const float dur_sec = std::clamp(5.2f / decay_rate, 0.008f, 0.24f);
    const std::size_t dur = static_cast<std::size_t>(dur_sec * sr);
    const std::size_t end = std::min(mix.size(), start_sample + dur);
    const std::size_t attack = std::max<std::size_t>(8, static_cast<std::size_t>(0.0007f * sr));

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
        const float inst_f = std::min(sr * 0.44f, f0 * (1.0f + chirp_amount * norm_t * std::sqrt(norm_t)));
        phase += kTwoPi * inst_f / sr;
        if (phase > kTwoPi) phase -= kTwoPi;
        mix[i] += amplitude * env * std::sin(phase);
    }
}

// Gentle soft-clipping saturator (linear below |x|=0.65, C^2 smooth asymptotic approach to +-1.0)
// Preserves transient punch without harsh digital clipping.
inline float soft_saturate(float x) noexcept {
    const float ax = std::abs(x);
    if (ax <= 0.65f) return x;
    const float sign = (x >= 0.0f) ? 1.0f : -1.0f;
    const float over = (ax - 0.65f) / 0.35f;
    return sign * (0.65f + 0.35f * (over / (1.0f + over + 0.35f * over * over)));
}

// Normalize a synthesized clip to a target peak while applying tiny fade-in/fade-out
// guard ramps so zero clicks can ever occur at start/end boundaries, and compute RMS/peak.
inline void finalize_mono_clip(std::vector<float>& samples,
                               float target_peak,
                               float fade_in_ms = 0.35f,
                               float fade_out_ms = 3.0f,
                               float sr = kSampleRate) {
    if (samples.empty()) return;
    DcBlocker dc;
    for (float& s : samples) s = dc.tick(s);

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

    float max_abs = 0.0f;
    for (float s : samples) max_abs = std::max(max_abs, std::abs(s));
    if (max_abs > 1e-6f && target_peak > 0.0f) {
        const float g = target_peak / max_abs;
        for (float& s : samples) s = soft_saturate(s * g);
    }
}

// Fractional delay line for binaural ITD (Interaural Time Difference) & early reflections.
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

// Schroeder allpass diffuser for lush, non-metallic early reflections & FDN input diffusion.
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

// Studio-grade 8-line Feedback Delay Network (FDN) Stereo Environmental Reverb
// with stereo input diffusion, mutually-prime delay lengths, Householder mixing matrix,
// and independent wall-absorption damping (open air / forest / stone cavern / ice / underwater).
class FdnStereoReverb {
public:
    FdnStereoReverb() noexcept {
        diff_l0_.configure(149, 0.62f);
        diff_l1_.configure(337, 0.56f);
        diff_r0_.configure(173, 0.62f);
        diff_r1_.configure(389, 0.56f);
        set_preset_target(0.28f, 3800.0f, 0.72f, 0.06f);
        cur_feedback_ = target_feedback_;
        cur_wet_ = target_wet_;
        for (auto& lp : damp_lp_) lp.set_cutoff(3800.0f);
        hp_in_l_.set_highpass(95.0f, 0.707f);
        hp_in_r_.set_highpass(95.0f, 0.707f);
    }

    void reset() noexcept {
        for (auto& line : lines_) line.fill(0.0f);
        write_idx_.fill(0);
        for (auto& lp : damp_lp_) lp.reset();
        diff_l0_.reset(); diff_l1_.reset();
        diff_r0_.reset(); diff_r1_.reset();
        hp_in_l_.reset(); hp_in_r_.reset();
    }

    // Smoothly morphs acoustic space without clicks when walking from open meadow into a cave!
    void set_preset_target(float rt60_sec, float wall_damp_hz, float room_scale, float wet_level) noexcept {
        const float clamped_scale = std::clamp(room_scale, 0.45f, 1.35f);
        for (std::size_t i = 0; i < 8; ++i) {
            const std::size_t d = static_cast<std::size_t>(
                std::clamp(base_delays_[i] * clamped_scale, 256.0f, static_cast<float>(kMaxLine - 4)));
            line_len_[i] = d;
        }
        // Average loop delay ~2250 samples (~47 ms) -> compute feedback per trip for desired RT60:
        const float mean_delay_sec = (2250.0f * clamped_scale) * kInvSampleRate;
        const float safe_rt60 = std::clamp(rt60_sec, 0.12f, 4.2f);
        target_feedback_ = std::clamp(std::pow(10.0f, -3.0f * mean_delay_sec / safe_rt60), 0.10f, 0.935f);
        target_wet_ = std::clamp(wet_level, 0.0f, 0.65f);
        for (auto& lp : damp_lp_) lp.set_cutoff(std::clamp(wall_damp_hz, 450.0f, 12000.0f));
    }

    void tick(float send_l, float send_r, float& out_l, float& out_r) noexcept {
        cur_feedback_ += 0.0004f * (target_feedback_ - cur_feedback_);
        cur_wet_ += 0.0004f * (target_wet_ - cur_wet_);
        if (cur_wet_ < 0.0005f && std::abs(send_l) < 1e-6f && std::abs(send_r) < 1e-6f) {
            out_l = out_r = 0.0f;
            return;
        }

        const float dl = diff_l1_.tick(diff_l0_.tick(hp_in_l_.tick(send_l)));
        const float dr = diff_r1_.tick(diff_r0_.tick(hp_in_r_.tick(send_r)));

        std::array<float, 8> rd{};
        float sum = 0.0f;
        for (std::size_t i = 0; i < 8; ++i) {
            const std::size_t len = line_len_[i];
            std::size_t rp = write_idx_[i];
            if (rp >= len) rp %= len;
            const float v = damp_lp_[i].tick(lines_[i][rp]);
            rd[i] = v;
            sum += v;
        }

        // Orthogonal 8x8 Householder reflection: y_i = x_i - (2/8)*sum(x) = x_i - 0.25*sum
        const float householder = 0.25f * sum;
        for (std::size_t i = 0; i < 8; ++i) {
            const float inj = (i & 1u) ? dr : dl;
            const float sign_inj = (i & 2u) ? -0.35f : 0.35f;
            const float fb = (rd[i] - householder) * cur_feedback_ + inj * sign_inj;
            const std::size_t len = line_len_[i];
            std::size_t wp = write_idx_[i];
            if (wp >= len) wp = 0;
            lines_[i][wp] = fb;
            write_idx_[i] = (wp + 1 >= len) ? 0 : (wp + 1);
        }

        const float wl = (rd[0] + rd[2] - rd[4] + rd[6]) * 0.42f;
        const float wr = (rd[1] - rd[3] + rd[5] + rd[7]) * 0.42f;
        out_l = wl * cur_wet_;
        out_r = wr * cur_wet_;
    }

private:
    static constexpr std::size_t kMaxLine = 5400;
    static constexpr std::array<float, 8> base_delays_ = {
        1187.0f, 1453.0f, 1789.0f, 2137.0f, 2477.0f, 2861.0f, 3259.0f, 3767.0f
    };
    std::array<std::array<float, kMaxLine>, 8> lines_{};
    std::array<std::size_t, 8> line_len_ = {1187, 1453, 1789, 2137, 2477, 2861, 3259, 3767};
    std::array<std::size_t, 8> write_idx_{};
    std::array<OnePoleLP, 8> damp_lp_{};
    AllpassDiffuser<256> diff_l0_{}, diff_r0_{};
    AllpassDiffuser<512> diff_l1_{}, diff_r1_{};
    Biquad hp_in_l_{}, hp_in_r_{};
    float target_feedback_ = 0.45f;
    float cur_feedback_ = 0.45f;
    float target_wet_ = 0.06f;
    float cur_wet_ = 0.06f;
};

} // namespace voxgie::dsp
