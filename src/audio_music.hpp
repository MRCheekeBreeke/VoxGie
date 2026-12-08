#pragma once
#include "audio_dsp.hpp"
#include "voxgie/audio.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace voxgie::music {

enum class Instrument : std::uint8_t {
    felt_piano = 0,
    warm_pad   = 1,
    celesta    = 2,
    harp_harm  = 3
};

struct ScoreNote {
    float beat = 0.0f;       // start position in quarter-note beats
    float dur_beats = 1.0f;  // gate duration in beats
    std::uint8_t midi = 60;  // MIDI pitch (60 = C4 = 261.63 Hz)
    float velocity = 0.55f;  // 0.05 .. 1.0
    Instrument inst = Instrument::felt_piano;
    float pan = 0.0f;        // -1..+1 (0 = natural keyboard/ensemble stereo)
};

struct PedalChange {
    float beat = 0.0f;
    bool down = true;
};

struct TempoPoint {
    float beat = 0.0f;
    float bpm = 64.0f;
};

struct ScorePiece {
    MusicTrack id = MusicTrack::morning_meadows;
    const char* slug = "morning_meadows";
    const char* title = "Morning Dew on Silent Hills";
    float base_bpm = 64.0f;
    float total_beats = 128.0f;
    float tail_seconds = 6.0f;
    float hall_wet = 0.34f;
    std::vector<ScoreNote> notes;
    std::vector<PedalChange> pedals;
    std::vector<TempoPoint> tempo_map;
};

// Railsback-stretched concert pitch conversion (warm lows, luminous highs)
inline float midi_to_hz(float midi_note) noexcept {
    const float semitones = midi_note - 69.0f;
    const float stretch_cents = 0.085f * semitones + 0.00045f * semitones * semitones * (semitones >= 0.0f ? 1.0f : -1.0f);
    return 440.0f * std::pow(2.0f, (semitones + stretch_cents * 0.01f) / 12.0f);
}

// ============================================================================
// 1. Intimate Felt Piano Polyphonic Voice (Weinreich dual-stage string decay,
//    authentic steel-string inharmonicity, unison string-pair chorus, felt hammer)
// ============================================================================
struct FeltPianoVoice {
    static constexpr std::size_t kPartials = 10;

    bool active = false;
    bool key_down = false;
    std::uint8_t midi = 60;
    float age_sec = 0.0f;
    float attack_sec = 0.004f;
    float vel = 0.5f;
    float pan_l = 0.707f;
    float pan_r = 0.707f;
    float damper_env = 1.0f;

    // Complex phasors for k=1..kPartials
    std::array<float, kPartials> z_re{};
    std::array<float, kPartials> z_im{};
    std::array<float, kPartials> step_re{};
    std::array<float, kPartials> step_im{};
    std::array<float, kPartials> env_fast{};
    std::array<float, kPartials> env_slow{};
    std::array<float, kPartials> dec_fast{};
    std::array<float, kPartials> dec_slow{};
    std::array<float, kPartials> beat_phase{};
    std::array<float, kPartials> beat_inc32{};
    std::array<float, kPartials> chorus_gain{};
    std::size_t num_partials = 0;
    std::uint32_t sample_counter = 0;

    // Subtle wooden hammer-felt thud on key strike
    float thump_env = 0.0f;
    float thump_phase = 0.0f;
    float thump_inc = 0.0f;

    void trigger(std::uint8_t note, float velocity, float pan_offset, dsp::Rng& rng, float sr) noexcept {
        active = true;
        key_down = true;
        midi = note;
        vel = std::clamp(velocity, 0.05f, 1.0f);
        age_sec = 0.0f;
        damper_env = 1.0f;
        attack_sec = 0.0062f - 0.0036f * vel; // 6.2 ms on pp -> 2.6 ms on f

        // Natural pianist perspective stereo spread + optional offset
        const float key_pan = std::clamp((static_cast<float>(note) - 62.0f) * 0.011f + pan_offset, -0.65f, 0.65f);
        const float ang = (key_pan + 1.0f) * (dsp::kPi * 0.25f);
        pan_l = std::cos(ang);
        pan_r = std::sin(ang);

        const float f0 = midi_to_hz(static_cast<float>(note) + rng.range(-0.025f, 0.025f));
        // Physical piano string inharmonicity B(f0)
        const float low_term = std::pow(110.0f / std::max(45.0f, f0), 1.35f);
        const float hi_term  = std::pow(std::max(260.0f, f0) / 1000.0f, 1.75f);
        const float B = 0.00010f + 0.00024f * low_term + 0.00032f * hi_term;

        // Soft felt hammer brightness slope: silky warm on pp, clear singing cantabile on mf
        const float tilt = 1.62f + 1.48f * std::pow(1.0f - vel, 1.15f);
        const float base_gain = (0.145f + 0.255f * std::pow(vel, 1.18f)) *
                                std::clamp(std::pow(240.0f / std::max(75.0f, f0), 0.14f), 0.72f, 1.22f);

        // Two-stage string decay (Weinreich prompt sound vs long singing aftersound)
        const float sustain_scale = std::clamp(5.4f * std::pow(220.0f / std::max(55.0f, f0), 0.56f), 1.35f, 9.5f);
        const float max_partial_hz = std::min(sr * 0.44f, 9800.0f);

        num_partials = 0;
        float norm_sum = 0.0f;
        std::array<float, kPartials> raw_w{};
        for (std::size_t k = 0; k < kPartials; ++k) {
            const float kf = static_cast<float>(k + 1);
            const float fk = kf * f0 * std::sqrt(1.0f + B * kf * kf);
            if (fk >= max_partial_hz) break;

            // Hammer strike point at ~1/7.6 of string length suppresses harsh 7th/8th partials!
            const float strike_pos = std::abs(std::sin(dsp::kPi * kf / 7.65f));
            const float w = (0.28f + 0.72f * strike_pos) / std::pow(kf, tilt);
            raw_w[k] = w;
            norm_sum += w;
            ++num_partials;
        }
        const float inv_norm = (norm_sum > 1e-6f) ? (base_gain / norm_sum) : 0.0f;

        for (std::size_t k = 0; k < num_partials; ++k) {
            const float kf = static_cast<float>(k + 1);
            const float fk = kf * f0 * std::sqrt(1.0f + B * kf * kf);
            const float ph0 = rng.range(0.0f, dsp::kTwoPi);
            z_re[k] = std::cos(ph0);
            z_im[k] = std::sin(ph0);
            const float w = dsp::kTwoPi * fk / sr;
            step_re[k] = std::cos(w);
            step_im[k] = std::sin(w);

            const float pk_amp = raw_w[k] * inv_norm;
            env_fast[k] = pk_amp * 0.40f;
            env_slow[k] = pk_amp * 0.60f;

            const float tau_slow = sustain_scale / (1.0f + 0.30f * (kf - 1.0f));
            const float tau_fast = std::max(0.07f, tau_slow * 0.21f);
            dec_fast[k] = std::exp(-1.0f / (tau_fast * sr));
            dec_slow[k] = std::exp(-1.0f / (tau_slow * sr));

            // Gentle bicord/tricord unison string chorus beating (~0.18..1.1 Hz), updated at 1.5 kHz control rate
            beat_phase[k] = rng.range(0.0f, dsp::kTwoPi);
            const float beat_hz = (note < 43 ? 0.12f : 0.26f) * kf * rng.range(0.75f, 1.25f);
            beat_inc32[k] = dsp::kTwoPi * std::min(beat_hz, 2.4f) * (32.0f / sr);
            chorus_gain[k] = 0.86f + 0.14f * std::cos(beat_phase[k]);
        }
        sample_counter = 0;

        // Warm wooden action / felt hammer cushion thud
        thump_env = base_gain * (0.045f + 0.035f * vel);
        thump_phase = 0.0f;
        thump_inc = dsp::kTwoPi * std::clamp(92.0f + 0.65f * f0, 95.0f, 260.0f) / sr;
    }

    void tick(bool pedal_down, float inv_sr, float& out_l, float& out_r) noexcept {
        if (!active) return;
        age_sec += inv_sr;

        if (!key_down && !pedal_down) {
            // Soft felt damper resting back onto the string (~195 ms smooth release)
            damper_env *= (1.0f - 5.2f * inv_sr);
            if (damper_env < 0.0004f) {
                active = false;
                return;
            }
        }

        float att = 1.0f;
        if (age_sec < attack_sec) {
            const float u = age_sec / attack_sec;
            att = 0.5f - 0.5f * std::cos(dsp::kPi * u);
        }

        const std::uint32_t sc = sample_counter++;
        if ((sc & 31u) == 0u) {
            for (std::size_t k = 0; k < num_partials; ++k) {
                beat_phase[k] += beat_inc32[k];
                if (beat_phase[k] > dsp::kTwoPi) beat_phase[k] -= dsp::kTwoPi;
                chorus_gain[k] = 0.86f + 0.14f * std::cos(beat_phase[k]);
            }
        }

        float sum = 0.0f;
        float energy_check = 0.0f;
        float* __restrict zre = z_re.data();
        float* __restrict zim = z_im.data();
        const float* __restrict sre = step_re.data();
        const float* __restrict sim = step_im.data();
        float* __restrict ef = env_fast.data();
        float* __restrict es = env_slow.data();
        const float* __restrict df = dec_fast.data();
        const float* __restrict ds = dec_slow.data();
        const float* __restrict cg = chorus_gain.data();

        for (std::size_t k = 0; k < num_partials; ++k) {
            const float re = zre[k];
            const float im = zim[k];
            const float nre = re * sre[k] - im * sim[k];
            const float nim = re * sim[k] + im * sre[k];
            zre[k] = nre;
            zim[k] = nim;

            const float f_env = ef[k] * df[k];
            const float s_env = es[k] * ds[k];
            ef[k] = f_env;
            es[k] = s_env;

            const float e = (f_env + s_env) * cg[k];
            energy_check += e;
            sum += nim * e;
        }

        if (thump_env > 1e-5f) {
            thump_phase += thump_inc;
            sum += std::sin(thump_phase) * thump_env;
            thump_env *= (1.0f - 135.0f * inv_sr);
        }

        // Periodic renormalization against float drift on long 8s sustains
        if ((sc & 4095u) == 4095u) {
            for (std::size_t k = 0; k < num_partials; ++k) {
                const float mag2 = z_re[k] * z_re[k] + z_im[k] * z_im[k];
                if (mag2 > 0.25f) {
                    const float inv_m = 1.0f / std::sqrt(mag2);
                    z_re[k] *= inv_m;
                    z_im[k] *= inv_m;
                }
            }
        }

        const float y = sum * att * damper_env;
        out_l += y * pan_l;
        out_r += y * pan_r;

        if (energy_check * damper_env < 0.00018f && age_sec > 0.08f) {
            active = false;
        }
    }
};

// ============================================================================
// 2. Warm Analog / Bowed Cello-Strings Pad Voice (lush stereo chorus & 24dB warm filter)
// ============================================================================
struct WarmPadVoice {
    bool active = false;
    bool gate = false;
    std::uint8_t midi = 48;
    float env = 0.0f;
    float target_gain = 0.0f;
    float att_rate = 0.8f;
    float rel_rate = 0.6f;
    std::array<float, 4> ph{};
    std::array<float, 4> inc{};
    float lfo_ph = 0.0f;
    float lfo_inc = 0.0f;
    dsp::OnePoleLP lp1_l{}, lp2_l{}, lp1_r{}, lp2_r{};

    void trigger(std::uint8_t note, float velocity, dsp::Rng& rng, float sr) noexcept {
        active = true;
        gate = true;
        midi = note;
        env = 0.0f;
        const float v = std::clamp(velocity, 0.05f, 1.0f);
        const float f0 = midi_to_hz(static_cast<float>(note));
        target_gain = (0.048f + 0.085f * v) * std::clamp(std::pow(180.0f / std::max(55.0f, f0), 0.16f), 0.72f, 1.25f);
        att_rate = 1.0f / (rng.range(1.15f, 1.85f) * sr);
        rel_rate = 1.0f / (rng.range(1.75f, 2.55f) * sr);

        static constexpr std::array<float, 4> kDetuneCents = {-9.5f, -3.1f, +3.3f, +9.8f};
        for (std::size_t i = 0; i < 4; ++i) {
            ph[i] = rng.range(0.0f, dsp::kTwoPi);
            const float df = f0 * std::pow(2.0f, (kDetuneCents[i] + rng.range(-0.6f, 0.6f)) / 1200.0f);
            inc[i] = dsp::kTwoPi * df / sr;
        }
        lfo_ph = rng.range(0.0f, dsp::kTwoPi);
        lfo_inc = dsp::kTwoPi * rng.range(0.22f, 0.42f) / sr;

        const float cutoff = std::clamp(f0 * (2.6f + 2.4f * v), 260.0f, 1450.0f);
        lp1_l.reset(); lp2_l.reset(); lp1_r.reset(); lp2_r.reset();
        lp1_l.set_cutoff(cutoff, sr); lp2_l.set_cutoff(cutoff * 0.85f, sr);
        lp1_r.set_cutoff(cutoff, sr); lp2_r.set_cutoff(cutoff * 0.85f, sr);
    }

    static float warm_wave(float p) noexcept {
        // Exact Chebyshev harmonic synthesis from 1 sin/cos pair instead of 4 transcendental calls!
        const float s1 = std::sin(p);
        const float c1 = std::cos(p);
        const float s2 = 2.0f * s1 * c1;
        const float c2 = 2.0f * c1 * c1 - 1.0f;
        const float s3 = s1 * (2.0f * c2 + 1.0f);
        const float s4 = 2.0f * s2 * c2;
        return s1 * 0.62f + s2 * 0.26f + s3 * 0.13f + s4 * 0.06f;
    }

    void tick(float& out_l, float& out_r) noexcept {
        if (!active) return;
        if (gate) {
            env += att_rate * (1.0f - env * 0.88f);
            if (env > 1.0f) env = 1.0f;
        } else {
            env -= rel_rate * (env + 0.02f);
            if (env <= 0.0003f) {
                active = false;
                return;
            }
        }

        lfo_ph += lfo_inc;
        if (lfo_ph > dsp::kTwoPi) lfo_ph -= dsp::kTwoPi;
        const float drift = 1.0f + 0.0012f * std::sin(lfo_ph);

        for (std::size_t i = 0; i < 4; ++i) {
            ph[i] += inc[i] * drift;
            if (ph[i] > dsp::kTwoPi) ph[i] -= dsp::kTwoPi;
        }

        const float raw_l = warm_wave(ph[0]) * 0.62f + warm_wave(ph[2]) * 0.38f;
        const float raw_r = warm_wave(ph[3]) * 0.62f + warm_wave(ph[1]) * 0.38f;
        const float g = env * env * target_gain;
        out_l += lp2_l.tick(lp1_l.tick(raw_l)) * g;
        out_r += lp2_r.tick(lp1_r.tick(raw_r)) * g;
    }
};

// ============================================================================
// 3. Celesta / Vintage Rhodes Tine Bell & 4. Warm Harp Harmonics Voice
// ============================================================================
struct BellHarpVoice {
    bool active = false;
    bool is_harp = false;
    float age_sec = 0.0f;
    float pan_l = 0.707f;
    float pan_r = 0.707f;
    float env1 = 0.0f, dec1 = 0.9995f;
    float env2 = 0.0f, dec2 = 0.9990f;
    float env_tine = 0.0f, dec_tine = 0.997f;
    float ph1 = 0.0f, inc1 = 0.0f;
    float ph2 = 0.0f, inc2 = 0.0f;
    float ph_tine = 0.0f, inc_tine = 0.0f;

    void trigger(std::uint8_t note, float velocity, bool harp_mode, float pan_offset, dsp::Rng& rng, float sr) noexcept {
        active = true;
        is_harp = harp_mode;
        age_sec = 0.0f;
        const float v = std::clamp(velocity, 0.05f, 1.0f);
        const float f0 = midi_to_hz(static_cast<float>(note) + rng.range(-0.02f, 0.02f));
        const float pan = std::clamp(pan_offset + rng.range(-0.22f, 0.22f), -0.75f, 0.75f);
        const float ang = (pan + 1.0f) * (dsp::kPi * 0.25f);
        pan_l = std::cos(ang);
        pan_r = std::sin(ang);

        const float base_g = (0.075f + 0.145f * std::pow(v, 1.15f)) *
                             std::clamp(std::pow(440.0f / std::max(110.0f, f0), 0.18f), 0.65f, 1.15f);
        ph1 = rng.range(0.0f, dsp::kTwoPi);
        ph2 = rng.range(0.0f, dsp::kTwoPi);
        ph_tine = rng.range(0.0f, dsp::kTwoPi);
        inc1 = dsp::kTwoPi * f0 / sr;
        inc2 = dsp::kTwoPi * std::min(sr * 0.42f, f0 * 2.0f) / sr;

        if (harp_mode) {
            // Warm plucked acoustic nylon/harp harmonic
            inc_tine = dsp::kTwoPi * std::min(sr * 0.42f, f0 * 3.0f) / sr;
            env1 = base_g * 0.78f;
            env2 = base_g * 0.24f;
            env_tine = base_g * 0.11f;
            dec1 = std::exp(-1.0f / (2.4f * sr));
            dec2 = std::exp(-1.0f / (0.85f * sr));
            dec_tine = std::exp(-1.0f / (0.32f * sr));
        } else {
            // Crystalline celesta / Rhodes tine bell (inharmonic 5.38x strike shimmer)
            const float f_tine = f0 * 5.38f;
            inc_tine = (f_tine < sr * 0.42f) ? (dsp::kTwoPi * f_tine / sr) : 0.0f;
            env1 = base_g * 0.82f;
            env2 = base_g * 0.14f;
            env_tine = (inc_tine > 0.0f) ? (base_g * 0.18f * v) : 0.0f;
            dec1 = std::exp(-1.0f / (2.75f * sr));
            dec2 = std::exp(-1.0f / (0.95f * sr));
            dec_tine = std::exp(-1.0f / (0.075f * sr));
        }
    }

    void tick(float inv_sr, float& out_l, float& out_r) noexcept {
        if (!active) return;
        age_sec += inv_sr;
        const float att = (age_sec < 0.0035f) ? (0.5f - 0.5f * std::cos(dsp::kPi * (age_sec / 0.0035f))) : 1.0f;
        ph1 += inc1; if (ph1 > dsp::kTwoPi) ph1 -= dsp::kTwoPi;
        ph2 += inc2; if (ph2 > dsp::kTwoPi) ph2 -= dsp::kTwoPi;
        ph_tine += inc_tine; if (ph_tine > dsp::kTwoPi) ph_tine -= dsp::kTwoPi;

        env1 *= dec1;
        env2 *= dec2;
        env_tine *= dec_tine;

        const float y = (std::sin(ph1) * env1 + std::sin(ph2) * env2 + std::sin(ph_tine) * env_tine) * att;
        out_l += y * pan_l;
        out_r += y * pan_r;
        if (env1 < 0.00018f && age_sec > 0.05f) active = false;
    }
};

// ============================================================================
// Lush Modulated Concert Hall Reverb (dedicated album-grade space for music!)
// ============================================================================
class MusicConcertHall {
public:
    void init(float sr = dsp::kSampleRate) noexcept {
        sr_ = sr;
        const float scale = sr / 48000.0f;
        predelay_samps_ = std::clamp<std::size_t>(static_cast<std::size_t>(1120.0f * scale), 64, 2000);
        ap_l1_.configure(static_cast<std::size_t>(211.0f * scale), 0.62f);
        ap_l2_.configure(static_cast<std::size_t>(479.0f * scale), 0.56f);
        ap_r1_.configure(static_cast<std::size_t>(257.0f * scale), 0.62f);
        ap_r2_.configure(static_cast<std::size_t>(521.0f * scale), 0.56f);

        static constexpr std::array<float, 4> kBaseDelays = {1993.0f, 2557.0f, 3253.0f, 3917.0f};
        for (std::size_t i = 0; i < 4; ++i) {
            base_delay_[i] = std::clamp(kBaseDelays[i] * scale, 256.0f, 4020.0f);
            damp_[i].reset();
            damp_[i].set_cutoff(2750.0f, sr);
            dc_[i].reset();
            tank_[i].reset();
        }
        predelay_l_.reset();
        predelay_r_.reset();
        lfo_a_ = 0.0f;
        lfo_b_ = 1.3f;
        lfo_inc_a_ = dsp::kTwoPi * 0.29f / sr;
        lfo_inc_b_ = dsp::kTwoPi * 0.43f / sr;

        // ~4.6 s lush decay
        const float mean_d = 2930.0f * scale;
        feedback_ = std::clamp(std::pow(10.0f, -3.0f * mean_d / (4.6f * sr)), 0.70f, 0.945f);
    }

    void reset() noexcept {
        init(sr_);
    }

    void tick(float in_l, float in_r, float& wet_l, float& wet_r) noexcept {
        predelay_l_.push(in_l);
        predelay_r_.push(in_r);
        const float dl = ap_l2_.tick(ap_l1_.tick(predelay_l_.read_linear(static_cast<float>(predelay_samps_))));
        const float dr = ap_r2_.tick(ap_r1_.tick(predelay_r_.read_linear(static_cast<float>(predelay_samps_))));

        lfo_a_ += lfo_inc_a_; if (lfo_a_ > dsp::kTwoPi) lfo_a_ -= dsp::kTwoPi;
        lfo_b_ += lfo_inc_b_; if (lfo_b_ > dsp::kTwoPi) lfo_b_ -= dsp::kTwoPi;
        const float ma = std::sin(lfo_a_) * 11.0f;
        const float mb = std::sin(lfo_b_) * 11.0f;

        std::array<float, 4> r{};
        r[0] = damp_[0].tick(tank_[0].read_linear(base_delay_[0] + ma));
        r[1] = damp_[1].tick(tank_[1].read_linear(base_delay_[1] - mb));
        r[2] = damp_[2].tick(tank_[2].read_linear(base_delay_[2] - ma));
        r[3] = damp_[3].tick(tank_[3].read_linear(base_delay_[3] + mb));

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

        tank_[0].push(dc_[0].tick(h[0] * feedback_ + dl * 0.45f));
        tank_[1].push(dc_[1].tick(h[1] * feedback_ + dr * 0.45f));
        tank_[2].push(dc_[2].tick(h[2] * feedback_ - dl * 0.45f));
        tank_[3].push(dc_[3].tick(h[3] * feedback_ - dr * 0.45f));

        wet_l = (r[0] + r[2]) * 0.58f;
        wet_r = (r[1] + r[3]) * 0.58f;
    }

private:
    float sr_ = dsp::kSampleRate;
    std::size_t predelay_samps_ = 1120;
    dsp::DelayLine<2048> predelay_l_{}, predelay_r_{};
    dsp::AllpassDiffuser<1024> ap_l1_{}, ap_l2_{}, ap_r1_{}, ap_r2_{};
    std::array<dsp::DelayLine<4096>, 4> tank_{};
    std::array<float, 4> base_delay_{};
    std::array<dsp::OnePoleLP, 4> damp_{};
    std::array<dsp::DcBlocker, 4> dc_{};
    float feedback_ = 0.89f;
    float lfo_a_ = 0.0f, lfo_b_ = 1.3f;
    float lfo_inc_a_ = 0.0f, lfo_inc_b_ = 0.0f;
};

// Score catalog declaration (implemented in audio_music_scores.inc)
inline std::array<ScorePiece, music_track_count> build_voxgie_soundtrack();

// ============================================================================
// Real-Time Streaming Music Sequencer & Context-Aware Soundtrack Director
// (Supports both the 5 built-in composed scores AND custom WAVs in music/)
// ============================================================================
class MusicDirector {
public:
    MusicDirector() : rng_(0x7F4A7C159E3779B9ULL) {
        init(dsp::kSampleRate);
    }

    void init(float sr = dsp::kSampleRate) {
        sr_ = sr;
        inv_sr_ = 1.0f / sr;
        scores_ = build_voxgie_soundtrack();
        hall_.init(sr);
        body_warmth_l_.set_peaking(165.0f, 0.75f, 2.4f, sr);
        body_warmth_r_.set_peaking(165.0f, 0.75f, 2.4f, sr);
        velvet_presence_l_.set_peaking(2650.0f, 0.90f, -1.8f, sr);
        velvet_presence_r_.set_peaking(2650.0f, 0.90f, -1.8f, sr);
        reset_playback();
        // Gently welcome the player fairly soon after launch (~4 s in menu, ~12 s in world)
        cooldown_sec_ = 3.5f;
    }

    void reset_playback() noexcept {
        playing_ = false;
        stopping_ = false;
        using_wav_override_ = false;
        wav_cursor_ = 0.0;
        cur_beat_ = 0.0f;
        tail_elapsed_ = 0.0f;
        note_idx_ = 0;
        pedal_idx_ = 0;
        pedal_down_ = false;
        fade_gain_ = 0.0f;
        for (auto& v : pianos_) v.active = false;
        for (auto& v : pads_) v.active = false;
        for (auto& v : bells_) v.active = false;
        hall_.reset();
    }

    void start_track(MusicTrack track,
                     const std::array<AudioClip, music_track_count>& wav_overrides,
                     bool immediate = false) noexcept {
        const auto idx = static_cast<std::size_t>(track);
        if (idx >= music_track_count) return;
        reset_playback();
        current_track_ = track;
        last_track_ = track;
        playing_ = true;
        stopping_ = false;
        fade_gain_ = immediate ? 1.0f : 0.001f;

        if (!wav_overrides[idx].samples.empty()) {
            using_wav_override_ = true;
            wav_cursor_ = 0.0;
        } else {
            using_wav_override_ = false;
        }
    }

    void request_stop(bool immediate = false) noexcept {
        if (immediate) {
            reset_playback();
            cooldown_sec_ = 35.0f;
        } else if (playing_) {
            stopping_ = true;
        }
    }

    bool is_playing() const noexcept { return playing_; }
    MusicTrack active_track() const noexcept { return current_track_; }

    MusicTrack choose_contextual_track(const AudioEnvironmentState& env) noexcept {
        if (env.in_main_menu) {
            const MusicTrack pick = (menu_toggle_++ & 1u)
                ? MusicTrack::morning_meadows
                : MusicTrack::wooden_hearth;
            return pick;
        }
        // Deep underground / stone or ice caverns -> Crystal Caverns
        if (env.sky_openness < 0.25f && env.cave_enclosure > 0.45f) {
            return MusicTrack::crystal_caverns;
        }
        // Cold alpine / snowy peaks / high altitude -> Snowfall Peaks
        if (env.temperature < 0.30f || env.ice_wall_ratio > 0.30f || env.altitude_m > 34.0f) {
            if (last_track_ != MusicTrack::snowfall_peaks || rng_.uniform01() < 0.65f) {
                return MusicTrack::snowfall_peaks;
            }
        }
        // Quiet twilight & starry night -> Starlight Valley
        if (env.day_factor < 0.32f) {
            if (last_track_ != MusicTrack::starlight_valley) {
                return MusicTrack::starlight_valley;
            }
            return MusicTrack::wooden_hearth;
        }
        // Sunny daytime overworld -> alternate Morning Meadows & Wooden Hearth (& occasional Snowfall Peaks)
        std::array<MusicTrack, 3> pool = {
            MusicTrack::morning_meadows,
            MusicTrack::wooden_hearth,
            MusicTrack::snowfall_peaks
        };
        for (int tries = 0; tries < 5; ++tries) {
            const std::size_t k = static_cast<std::size_t>(rng_.next_u64() % (tries < 3 ? 2ULL : 3ULL));
            if (pool[k] != last_track_) return pool[k];
        }
        return (last_track_ == MusicTrack::morning_meadows)
            ? MusicTrack::wooden_hearth
            : MusicTrack::morning_meadows;
    }

    void render_block(const AudioEnvironmentState& env,
                      const std::array<AudioClip, music_track_count>& wav_overrides,
                      float music_volume,
                      bool game_paused,
                      float* add_l,
                      float* add_r,
                      std::size_t frames,
                      bool auto_schedule = true) noexcept {
        if (frames == 0) return;

        // Gentle breathing pause between pieces (Minecraft-like unhurried contemplation!)
        if (!playing_ && auto_schedule && music_volume > 0.002f) {
            cooldown_sec_ -= static_cast<float>(frames) * inv_sr_;
            if (cooldown_sec_ <= 0.0f) {
                const MusicTrack next = choose_contextual_track(env);
                start_track(next, wav_overrides, false);
            }
        }

        // Smooth context crossfade if entering/leaving main menu
        if (playing_ && auto_schedule && was_in_menu_ != env.in_main_menu) {
            stopping_ = true;
            cooldown_sec_ = env.in_main_menu ? 2.5f : 8.0f;
        }
        was_in_menu_ = env.in_main_menu;

        if (!playing_ || music_volume <= 0.0005f) return;

        const std::size_t track_idx = static_cast<std::size_t>(current_track_);
        const ScorePiece& piece = scores_[track_idx];
        const float pause_duck = (game_paused && !env.in_main_menu) ? 0.45f : 1.0f;
        const float target_fade = stopping_ ? 0.0f : pause_duck;
        const float fade_rate = stopping_ ? (0.45f * inv_sr_) : (0.65f * inv_sr_);

        if (using_wav_override_) {
            const AudioClip& clip = wav_overrides[track_idx];
            const std::size_t nf = clip.frame_count();
            for (std::size_t i = 0; i < frames; ++i) {
                fade_gain_ += fade_rate * (target_fade - fade_gain_);
                const auto idx0 = static_cast<std::size_t>(wav_cursor_);
                if (idx0 + 1 >= nf || (stopping_ && fade_gain_ < 0.001f)) {
                    playing_ = false;
                    stopping_ = false;
                    cooldown_sec_ = env.in_main_menu ? rng_.range(6.0f, 12.0f) : rng_.range(38.0f, 78.0f);
                    break;
                }
                const float frac = static_cast<float>(wav_cursor_ - static_cast<double>(idx0));
                float l = 0.0f, r = 0.0f;
                if (clip.channels == 2) {
                    l = clip.samples[idx0 * 2]     + frac * (clip.samples[(idx0 + 1) * 2]     - clip.samples[idx0 * 2]);
                    r = clip.samples[idx0 * 2 + 1] + frac * (clip.samples[(idx0 + 1) * 2 + 1] - clip.samples[idx0 * 2 + 1]);
                } else {
                    l = r = clip.samples[idx0] + frac * (clip.samples[idx0 + 1] - clip.samples[idx0]);
                }
                wav_cursor_ += 48000.0 / static_cast<double>(sr_);
                const float g = fade_gain_ * music_volume;
                add_l[i] += l * g;
                add_r[i] += r * g;
            }
            return;
        }

        // Streaming note-by-note performance of the composed score!
        for (std::size_t i = 0; i < frames; ++i) {
            fade_gain_ += fade_rate * (target_fade - fade_gain_);
            if (stopping_ && fade_gain_ < 0.0008f) {
                reset_playback();
                cooldown_sec_ = env.in_main_menu ? rng_.range(6.0f, 12.0f) : rng_.range(38.0f, 78.0f);
                return;
            }

            const float bpm = current_bpm(piece, cur_beat_);
            const float beats_per_sample = (bpm / 60.0f) * inv_sr_;

            if (cur_beat_ <= piece.total_beats) {
                // 1) Process sustain pedal events
                while (pedal_idx_ < piece.pedals.size() && piece.pedals[pedal_idx_].beat <= cur_beat_) {
                    pedal_down_ = piece.pedals[pedal_idx_].down;
                    ++pedal_idx_;
                }

                // 2) Release gates whose duration has elapsed
                for (std::size_t g = 0; g < active_gates_count_;) {
                    if (cur_beat_ >= active_gates_[g].end_beat) {
                        release_gate(active_gates_[g]);
                        active_gates_[g] = active_gates_[--active_gates_count_];
                    } else {
                        ++g;
                    }
                }

                // 3) Trigger notes reaching their beat timestamp
                while (note_idx_ < piece.notes.size() && piece.notes[note_idx_].beat <= cur_beat_) {
                    trigger_score_note(piece.notes[note_idx_]);
                    ++note_idx_;
                }

                cur_beat_ += beats_per_sample;
            } else {
                // Score finished -> let piano strings & concert hall reverb decay naturally!
                pedal_down_ = false;
                for (std::size_t g = 0; g < active_gates_count_; ++g) {
                    release_gate(active_gates_[g]);
                }
                active_gates_count_ = 0;
                tail_elapsed_ += inv_sr_;
                if (tail_elapsed_ >= piece.tail_seconds) {
                    reset_playback();
                    cooldown_sec_ = env.in_main_menu ? rng_.range(6.0f, 12.0f) : rng_.range(42.0f, 84.0f);
                    return;
                }
            }

            // Synthesize dry instrument buses
            float pno_l = 0.0f, pno_r = 0.0f;
            for (auto& v : pianos_) {
                if (v.active) v.tick(pedal_down_, inv_sr_, pno_l, pno_r);
            }
            pno_l = velvet_presence_l_.tick(body_warmth_l_.tick(pno_l));
            pno_r = velvet_presence_r_.tick(body_warmth_r_.tick(pno_r));

            float pad_l = 0.0f, pad_r = 0.0f;
            for (auto& v : pads_) {
                if (v.active) v.tick(pad_l, pad_r);
            }

            float bell_l = 0.0f, bell_r = 0.0f;
            for (auto& v : bells_) {
                if (v.active) v.tick(inv_sr_, bell_l, bell_r);
            }

            const float dry_l = pno_l + pad_l * 0.85f + bell_l * 0.82f;
            const float dry_r = pno_r + pad_r * 0.85f + bell_r * 0.82f;
            const float rev_in_l = pno_l * 0.85f + pad_l * 1.15f + bell_l * 1.20f;
            const float rev_in_r = pno_r * 0.85f + pad_r * 1.15f + bell_r * 1.20f;

            float wet_l = 0.0f, wet_r = 0.0f;
            hall_.tick(rev_in_l, rev_in_r, wet_l, wet_r);

            const float g = fade_gain_ * music_volume;
            add_l[i] += (dry_l + wet_l * piece.hall_wet) * g;
            add_r[i] += (dry_r + wet_r * piece.hall_wet) * g;
        }
    }

    const ScorePiece& inspect_score(MusicTrack t) const noexcept {
        const auto idx = std::min<std::size_t>(static_cast<std::size_t>(t), music_track_count - 1);
        return scores_[idx];
    }

private:
    struct ActiveGate {
        Instrument inst = Instrument::felt_piano;
        std::size_t slot = 0;
        std::uint8_t midi = 60;
        float end_beat = 0.0f;
    };

    static float current_bpm(const ScorePiece& p, float beat) noexcept {
        if (p.tempo_map.empty()) return p.base_bpm;
        if (beat <= p.tempo_map.front().beat) return p.tempo_map.front().bpm;
        for (std::size_t i = 1; i < p.tempo_map.size(); ++i) {
            if (beat <= p.tempo_map[i].beat) {
                const float span = std::max(0.01f, p.tempo_map[i].beat - p.tempo_map[i - 1].beat);
                const float u = (beat - p.tempo_map[i - 1].beat) / span;
                return p.tempo_map[i - 1].bpm + u * (p.tempo_map[i].bpm - p.tempo_map[i - 1].bpm);
            }
        }
        return p.tempo_map.back().bpm;
    }

    void release_gate(const ActiveGate& g) noexcept {
        if (g.inst == Instrument::felt_piano && g.slot < pianos_.size()) {
            if (pianos_[g.slot].active && pianos_[g.slot].midi == g.midi) {
                pianos_[g.slot].key_down = false;
            }
        } else if (g.inst == Instrument::warm_pad && g.slot < pads_.size()) {
            if (pads_[g.slot].active && pads_[g.slot].midi == g.midi) {
                pads_[g.slot].gate = false;
            }
        }
    }

    void trigger_score_note(const ScoreNote& n) noexcept {
        // Subtle human velocity breathing (+-2.5%)
        const float v = std::clamp(n.velocity * rng_.range(0.975f, 1.025f), 0.05f, 1.0f);

        if (n.inst == Instrument::felt_piano) {
            std::size_t slot = 0;
            // Re-strike same string if already vibrating, otherwise find free or quietest voice
            bool found = false;
            for (std::size_t k = 0; k < pianos_.size(); ++k) {
                if (pianos_[k].active && pianos_[k].midi == n.midi) {
                    slot = k; found = true; break;
                }
            }
            if (!found) {
                for (std::size_t k = 0; k < pianos_.size(); ++k) {
                    if (!pianos_[k].active) { slot = k; found = true; break; }
                }
            }
            if (!found) {
                float oldest = -1.0f;
                for (std::size_t k = 0; k < pianos_.size(); ++k) {
                    if (pianos_[k].age_sec > oldest) { oldest = pianos_[k].age_sec; slot = k; }
                }
            }
            pianos_[slot].trigger(n.midi, v, n.pan, rng_, sr_);
            push_gate({Instrument::felt_piano, slot, n.midi, n.beat + n.dur_beats});
        } else if (n.inst == Instrument::warm_pad) {
            std::size_t slot = 0;
            bool found = false;
            for (std::size_t k = 0; k < pads_.size(); ++k) {
                if (!pads_[k].active) { slot = k; found = true; break; }
            }
            if (!found) {
                float min_e = 999.0f;
                for (std::size_t k = 0; k < pads_.size(); ++k) {
                    if (!pads_[k].gate && pads_[k].env < min_e) { min_e = pads_[k].env; slot = k; found = true; }
                }
                if (!found) slot = 0;
            }
            pads_[slot].trigger(n.midi, v, rng_, sr_);
            push_gate({Instrument::warm_pad, slot, n.midi, n.beat + n.dur_beats});
        } else {
            std::size_t slot = 0;
            float oldest = -1.0f;
            for (std::size_t k = 0; k < bells_.size(); ++k) {
                if (!bells_[k].active) { slot = k; oldest = 99999.0f; break; }
                if (bells_[k].age_sec > oldest) { oldest = bells_[k].age_sec; slot = k; }
            }
            bells_[slot].trigger(n.midi, v, n.inst == Instrument::harp_harm, n.pan, rng_, sr_);
        }
    }

    void push_gate(const ActiveGate& g) noexcept {
        if (active_gates_count_ < active_gates_.size()) {
            active_gates_[active_gates_count_++] = g;
        }
    }

    float sr_ = dsp::kSampleRate;
    float inv_sr_ = dsp::kInvSampleRate;
    dsp::Rng rng_;
    std::array<ScorePiece, music_track_count> scores_{};

    std::array<FeltPianoVoice, 28> pianos_{};
    std::array<WarmPadVoice, 12> pads_{};
    std::array<BellHarpVoice, 14> bells_{};
    std::array<ActiveGate, 64> active_gates_{};
    std::size_t active_gates_count_ = 0;

    MusicConcertHall hall_{};
    dsp::Biquad body_warmth_l_{}, body_warmth_r_{};
    dsp::Biquad velvet_presence_l_{}, velvet_presence_r_{};

    bool playing_ = false;
    bool stopping_ = false;
    bool using_wav_override_ = false;
    bool was_in_menu_ = false;
    std::uint32_t menu_toggle_ = 0;
    MusicTrack current_track_ = MusicTrack::morning_meadows;
    MusicTrack last_track_ = MusicTrack::count;

    double wav_cursor_ = 0.0;
    float cur_beat_ = 0.0f;
    float tail_elapsed_ = 0.0f;
    std::size_t note_idx_ = 0;
    std::size_t pedal_idx_ = 0;
    bool pedal_down_ = false;
    float fade_gain_ = 0.0f;
    float cooldown_sec_ = 4.0f;
};

} // namespace voxgie::music

#include "audio_music_scores.inc"
