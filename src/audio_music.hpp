#pragma once
#include "audio_dsp.hpp"
#include "voxgie/audio.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace voxgie::music {

enum class Instrument : std::uint8_t {
    felt_piano      = 0, // Intimate una-corda felt grand piano
    warm_pad        = 1, // Analog / bowed string ensemble pad
    celesta         = 2, // Crystalline celesta bell
    harp_harm       = 3, // Concert harp harmonics
    acoustic_guitar = 4, // Warm fingerstyle nylon/acoustic guitar with spruce body resonance
    wooden_flute    = 5, // Breath-infused alto wooden flute with delayed expressive vibrato
    solo_cello      = 6, // Singing chamber solo cello (arco cantabile + wood body formants)
    vibraphone      = 7, // Motor-tremolo jazz/ambient vibraphone (cord mallets + stereo fans)
    marimba         = 8, // Warm rosewood marimba / kalimba
    vintage_rhodes  = 9  // Suitcase Rhodes electric piano with gentle stereo auto-pan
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
    MusicTrack id = MusicTrack::pre_alpha_overture;
    const char* slug = "pre_alpha_overture";
    const char* title = "Zero Point (Pre-Alpha Overture)";
    float base_bpm = 62.0f;
    float total_beats = 112.0f;
    float tail_seconds = 5.0f;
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
        attack_sec = 0.0062f - 0.0036f * vel;

        const float key_pan = std::clamp((static_cast<float>(note) - 62.0f) * 0.011f + pan_offset, -0.65f, 0.65f);
        const float ang = (key_pan + 1.0f) * (dsp::kPi * 0.25f);
        pan_l = std::cos(ang);
        pan_r = std::sin(ang);

        const float f0 = midi_to_hz(static_cast<float>(note) + rng.range(-0.025f, 0.025f));
        const float low_term = std::pow(110.0f / std::max(45.0f, f0), 1.35f);
        const float hi_term  = std::pow(std::max(260.0f, f0) / 1000.0f, 1.75f);
        const float B = 0.00010f + 0.00024f * low_term + 0.00032f * hi_term;

        const float tilt = 1.62f + 1.48f * std::pow(1.0f - vel, 1.15f);
        const float base_gain = (0.145f + 0.255f * std::pow(vel, 1.18f)) *
                                std::clamp(std::pow(240.0f / std::max(75.0f, f0), 0.14f), 0.72f, 1.22f);

        const float sustain_scale = std::clamp(5.4f * std::pow(220.0f / std::max(55.0f, f0), 0.56f), 1.35f, 9.5f);
        const float max_partial_hz = std::min(sr * 0.44f, 9800.0f);

        num_partials = 0;
        float norm_sum = 0.0f;
        std::array<float, kPartials> raw_w{};
        for (std::size_t k = 0; k < kPartials; ++k) {
            const float kf = static_cast<float>(k + 1);
            const float fk = kf * f0 * std::sqrt(1.0f + B * kf * kf);
            if (fk >= max_partial_hz) break;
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

            beat_phase[k] = rng.range(0.0f, dsp::kTwoPi);
            const float beat_hz = (note < 43 ? 0.12f : 0.26f) * kf * rng.range(0.75f, 1.25f);
            beat_inc32[k] = dsp::kTwoPi * std::min(beat_hz, 2.4f) * (32.0f / sr);
            chorus_gain[k] = 0.86f + 0.14f * std::cos(beat_phase[k]);
        }
        sample_counter = 0;

        thump_env = base_gain * (0.045f + 0.035f * vel);
        thump_phase = 0.0f;
        thump_inc = dsp::kTwoPi * std::clamp(92.0f + 0.65f * f0, 95.0f, 260.0f) / sr;
    }

    void tick(bool pedal_down, float inv_sr, float& out_l, float& out_r) noexcept {
        if (!active) return;
        age_sec += inv_sr;

        if (!key_down && !pedal_down) {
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
// 2. Warm Analog / Bowed Cello-Strings Pad Voice (lush stereo chorus & 24dB filter)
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
// 3. Warm Fingerstyle Acoustic / Nylon Guitar Voice (Helmholtz air + spruce top
//    resonances + rounded flesh-pad pluck harmonics)
// ============================================================================
struct AcousticGuitarVoice {
    static constexpr std::size_t kPartials = 8;

    bool active = false;
    std::uint8_t midi = 52;
    float age_sec = 0.0f;
    float pan_l = 0.707f;
    float pan_r = 0.707f;
    std::size_t num_p = 0;
    std::array<float, kPartials> z_re{};
    std::array<float, kPartials> z_im{};
    std::array<float, kPartials> s_re{};
    std::array<float, kPartials> s_im{};
    std::array<float, kPartials> env{};
    std::array<float, kPartials> dec{};
    float body_env1 = 0.0f, body_ph1 = 0.0f, body_inc1 = 0.0f;
    float body_env2 = 0.0f, body_ph2 = 0.0f, body_inc2 = 0.0f;

    void trigger(std::uint8_t note, float velocity, float pan_offset, dsp::Rng& rng, float sr) noexcept {
        active = true;
        midi = note;
        age_sec = 0.0f;
        const float v = std::clamp(velocity, 0.05f, 1.0f);
        const float f0 = midi_to_hz(static_cast<float>(note) + rng.range(-0.02f, 0.02f));
        const float pan = std::clamp(pan_offset + (static_cast<float>(note) - 58.0f) * 0.008f + rng.range(-0.10f, 0.10f), -0.68f, 0.68f);
        const float ang = (pan + 1.0f) * (dsp::kPi * 0.25f);
        pan_l = std::cos(ang);
        pan_r = std::sin(ang);

        const float base_g = (0.115f + 0.195f * std::pow(v, 1.12f)) *
                             std::clamp(std::pow(200.0f / std::max(70.0f, f0), 0.15f), 0.72f, 1.20f);
        const float sustain = std::clamp(2.85f * std::pow(196.0f / std::max(70.0f, f0), 0.48f), 1.15f, 4.4f);
        const float tilt = 1.42f + 1.05f * (1.0f - v);

        num_p = 0;
        float wsum = 0.0f;
        std::array<float, kPartials> rw{};
        for (std::size_t k = 0; k < kPartials; ++k) {
            const float kf = static_cast<float>(k + 1);
            const float fk = kf * f0 * std::sqrt(1.0f + 0.000045f * kf * kf);
            if (fk >= std::min(sr * 0.42f, 7500.0f)) break;
            // Flesh finger pluck around 0.19 of string length -> warm hollow woody sweetness!
            const float pluck_pos = std::abs(std::sin(dsp::kPi * kf * 0.192f));
            const float w = (0.24f + 0.76f * pluck_pos) / std::pow(kf, tilt);
            rw[k] = w;
            wsum += w;
            ++num_p;
        }
        const float scale = (wsum > 1e-6f) ? (base_g / wsum) : 0.0f;
        for (std::size_t k = 0; k < num_p; ++k) {
            const float kf = static_cast<float>(k + 1);
            const float fk = kf * f0 * std::sqrt(1.0f + 0.000045f * kf * kf);
            const float ph0 = rng.range(0.0f, dsp::kTwoPi);
            z_re[k] = std::cos(ph0);
            z_im[k] = std::sin(ph0);
            const float w = dsp::kTwoPi * fk / sr;
            s_re[k] = std::cos(w);
            s_im[k] = std::sin(w);
            env[k] = rw[k] * scale;
            const float tau = sustain / (1.0f + 0.62f * (kf - 1.0f));
            dec[k] = std::exp(-1.0f / (std::max(0.035f, tau) * sr));
        }

        // Rosewood/spruce acoustic body resonances (Helmholtz ~104 Hz + top plate ~218 Hz)
        body_env1 = base_g * 0.075f;
        body_env2 = base_g * 0.055f;
        body_ph1 = 0.0f;
        body_ph2 = 0.0f;
        body_inc1 = dsp::kTwoPi * 104.0f / sr;
        body_inc2 = dsp::kTwoPi * 218.0f / sr;
    }

    void tick(float inv_sr, float& out_l, float& out_r) noexcept {
        if (!active) return;
        age_sec += inv_sr;
        const float att = (age_sec < 0.0028f) ? (0.5f - 0.5f * std::cos(dsp::kPi * (age_sec / 0.0028f))) : 1.0f;

        float sum = 0.0f;
        float e_tot = 0.0f;
        for (std::size_t k = 0; k < num_p; ++k) {
            const float re = z_re[k], im = z_im[k];
            z_re[k] = re * s_re[k] - im * s_im[k];
            z_im[k] = re * s_im[k] + im * s_re[k];
            env[k] *= dec[k];
            e_tot += env[k];
            sum += z_im[k] * env[k];
        }

        if (body_env1 > 1e-5f) {
            body_ph1 += body_inc1;
            body_ph2 += body_inc2;
            sum += std::sin(body_ph1) * body_env1 + std::sin(body_ph2) * body_env2;
            body_env1 *= (1.0f - 42.0f * inv_sr);
            body_env2 *= (1.0f - 68.0f * inv_sr);
        }

        const float y = sum * att;
        out_l += y * pan_l;
        out_r += y * pan_r;
        if (e_tot < 0.00018f && age_sec > 0.05f) active = false;
    }
};

// ============================================================================
// 4. Singing Solo Chamber Cello (SoloCelloVoice — arco cantabile with genuine
//    wood body formants at 245 / 540 / 1160 Hz & delayed left-hand vibrato)
// ============================================================================
struct SoloCelloVoice {
    bool active = false;
    bool gate = false;
    std::uint8_t midi = 48;
    float age_sec = 0.0f;
    float env = 0.0f;
    float target_gain = 0.0f;
    float att_rate = 0.0f;
    float rel_rate = 0.0f;
    float pan_l = 0.707f, pan_r = 0.707f;
    float ph_a = 0.0f, ph_b = 0.0f;
    float inc_a = 0.0f, inc_b = 0.0f;
    float vib_ph = 0.0f, vib_inc = 0.0f;
    dsp::Biquad f_chest_{}, f_sing_{};
    dsp::OnePoleLP bow_silk_{};

    void trigger(std::uint8_t note, float velocity, float pan_offset, dsp::Rng& rng, float sr) noexcept {
        active = true;
        gate = true;
        midi = note;
        age_sec = 0.0f;
        env = 0.0f;
        const float v = std::clamp(velocity, 0.05f, 1.0f);
        const float f0 = midi_to_hz(static_cast<float>(note) + rng.range(-0.03f, 0.03f));
        const float pan = std::clamp(pan_offset + rng.range(-0.18f, 0.18f), -0.65f, 0.65f);
        const float ang = (pan + 1.0f) * (dsp::kPi * 0.25f);
        pan_l = std::cos(ang);
        pan_r = std::sin(ang);

        target_gain = (0.068f + 0.115f * v) * std::clamp(std::pow(165.0f / std::max(55.0f, f0), 0.16f), 0.70f, 1.24f);
        att_rate = 1.0f / (rng.range(0.14f, 0.24f) * sr);
        rel_rate = 1.0f / (rng.range(0.32f, 0.48f) * sr);

        ph_a = rng.range(0.0f, dsp::kTwoPi);
        ph_b = rng.range(0.0f, dsp::kTwoPi);
        inc_a = dsp::kTwoPi * f0 / sr;
        inc_b = dsp::kTwoPi * (f0 * 1.0014f) / sr;
        vib_ph = rng.range(0.0f, dsp::kTwoPi);
        vib_inc = dsp::kTwoPi * rng.range(4.85f, 5.35f) / sr;

        // Stradivari-like wooden cello body resonance peaks + silky bow lowpass (zero scratch!)
        f_chest_.reset();
        f_sing_.reset();
        bow_silk_.reset();
        f_chest_.set_peaking(248.0f, 1.15f, 4.2f, sr);
        f_sing_.set_peaking(620.0f, 1.35f, 3.4f, sr);
        bow_silk_.set_cutoff(std::clamp(f0 * (4.2f + 2.5f * v), 650.0f, 2400.0f), sr);
    }

    static float bowed_wave(float p) noexcept {
        const float s1 = std::sin(p);
        const float c1 = std::cos(p);
        const float s2 = 2.0f * s1 * c1;
        const float c2 = 2.0f * c1 * c1 - 1.0f;
        const float s3 = s1 * (2.0f * c2 + 1.0f);
        const float s4 = 2.0f * s2 * c2;
        const float s5 = s1 * (4.0f * c2 * c2 - 1.0f) - s3;
        return s1 * 0.56f + s2 * 0.28f + s3 * 0.17f + s4 * 0.09f + s5 * 0.045f;
    }

    void tick(float inv_sr, float& out_l, float& out_r) noexcept {
        if (!active) return;
        age_sec += inv_sr;
        if (gate) {
            env += att_rate * (1.0f - env * 0.90f);
            if (env > 1.0f) env = 1.0f;
        } else {
            env -= rel_rate * (env + 0.015f);
            if (env <= 0.0003f) { active = false; return; }
        }

        // Delayed expressive left-hand vibrato blooming after 0.25s
        const float vib_bloom = std::clamp((age_sec - 0.22f) * 2.2f, 0.0f, 1.0f);
        vib_ph += vib_inc;
        if (vib_ph > dsp::kTwoPi) vib_ph -= dsp::kTwoPi;
        const float vib_s = std::sin(vib_ph);
        const float fm = 1.0f + 0.0062f * vib_bloom * vib_s;

        ph_a += inc_a * fm; if (ph_a > dsp::kTwoPi) ph_a -= dsp::kTwoPi;
        ph_b += inc_b * fm; if (ph_b > dsp::kTwoPi) ph_b -= dsp::kTwoPi;

        const float raw = bowed_wave(ph_a) * 0.65f + bowed_wave(ph_b) * 0.35f;
        const float shaped = bow_silk_.tick(f_sing_.tick(f_chest_.tick(raw)));
        const float expr = (1.0f + 0.05f * vib_bloom * vib_s) * env * target_gain;
        const float y = shaped * expr;
        out_l += y * pan_l;
        out_r += y * pan_r;
    }
};

// ============================================================================
// 5. Breath-Infused Alto Wooden Flute Voice (hollow woody 1st+3rd harmonics +
//    velvet embouchure breath bloom + delayed singer-like vibrato)
// ============================================================================
struct WoodenFluteVoice {
    bool active = false;
    bool gate = false;
    std::uint8_t midi = 69;
    float age_sec = 0.0f;
    float env = 0.0f;
    float target_gain = 0.0f;
    float att_rate = 0.0f;
    float rel_rate = 0.0f;
    float pan_l = 0.707f, pan_r = 0.707f;
    float ph = 0.0f, inc = 0.0f;
    float vib_ph = 0.0f, vib_inc = 0.0f;
    dsp::Biquad breath_bp_{};
    std::uint32_t breath_lfsr = 0x13579BDFu;

    void trigger(std::uint8_t note, float velocity, float pan_offset, dsp::Rng& rng, float sr) noexcept {
        active = true;
        gate = true;
        midi = note;
        age_sec = 0.0f;
        env = 0.0f;
        const float v = std::clamp(velocity, 0.05f, 1.0f);
        const float f0 = midi_to_hz(static_cast<float>(note) + rng.range(-0.02f, 0.02f));
        const float pan = std::clamp(pan_offset + rng.range(-0.15f, 0.15f), -0.60f, 0.60f);
        const float ang = (pan + 1.0f) * (dsp::kPi * 0.25f);
        pan_l = std::cos(ang);
        pan_r = std::sin(ang);

        target_gain = (0.062f + 0.105f * v) * std::clamp(std::pow(440.0f / std::max(180.0f, f0), 0.18f), 0.68f, 1.15f);
        att_rate = 1.0f / (rng.range(0.065f, 0.115f) * sr);
        rel_rate = 1.0f / (rng.range(0.16f, 0.26f) * sr);
        ph = rng.range(0.0f, dsp::kTwoPi);
        inc = dsp::kTwoPi * f0 / sr;
        vib_ph = rng.range(0.0f, dsp::kTwoPi);
        vib_inc = dsp::kTwoPi * rng.range(4.45f, 4.95f) / sr;
        breath_bp_.reset();
        breath_bp_.set_bandpass(std::clamp(f0 * 1.5f, 520.0f, 1450.0f), 2.2f, sr);
        breath_lfsr = static_cast<std::uint32_t>(rng.next_u64() | 1ULL);
    }

    void tick(float inv_sr, float& out_l, float& out_r) noexcept {
        if (!active) return;
        age_sec += inv_sr;
        if (gate) {
            env += att_rate * (1.0f - env * 0.90f);
            if (env > 1.0f) env = 1.0f;
        } else {
            env -= rel_rate * (env + 0.02f);
            if (env <= 0.0003f) { active = false; return; }
        }

        const float vib_bloom = std::clamp((age_sec - 0.28f) * 2.4f, 0.0f, 1.0f);
        vib_ph += vib_inc;
        if (vib_ph > dsp::kTwoPi) vib_ph -= dsp::kTwoPi;
        const float vs = std::sin(vib_ph);
        ph += inc * (1.0f + 0.0046f * vib_bloom * vs);
        if (ph > dsp::kTwoPi) ph -= dsp::kTwoPi;

        const float s1 = std::sin(ph);
        const float c1 = std::cos(ph);
        const float s2 = 2.0f * s1 * c1;
        const float c2 = 2.0f * c1 * c1 - 1.0f;
        const float s3 = s1 * (2.0f * c2 + 1.0f);

        // Subtle warm embouchure air on initial chiff (strictly band-limited <1.5 kHz, zero hiss!)
        breath_lfsr ^= breath_lfsr << 13;
        breath_lfsr ^= breath_lfsr >> 17;
        breath_lfsr ^= breath_lfsr << 5;
        const float wn = static_cast<float>(static_cast<std::int32_t>(breath_lfsr)) * (1.0f / 2147483648.0f);
        const float chiff_env = std::exp(-age_sec * 11.0f) * 0.045f + 0.010f;
        const float air = breath_bp_.tick(wn) * chiff_env;

        // Wooden bore: pure fundamental + soft octave + hollow woody twelfth (3rd harmonic)
        const float tone = s1 * 0.74f + s2 * 0.16f + s3 * 0.22f + air;
        const float y = tone * env * target_gain * (1.0f + 0.06f * vib_bloom * vs);
        out_l += y * pan_l;
        out_r += y * pan_r;
    }
};

// ============================================================================
// 6. Celesta, Harp Harmonics, Vibraphone, Rosewood Marimba & Suitcase Rhodes!
// ============================================================================
struct BellMalletVoice {
    bool active = false;
    Instrument mode = Instrument::celesta;
    float age_sec = 0.0f;
    float pan_l = 0.707f;
    float pan_r = 0.707f;
    float z1_re = 1.0f, z1_im = 0.0f, s1_re = 1.0f, s1_im = 0.0f;
    float z2_re = 1.0f, z2_im = 0.0f, s2_re = 1.0f, s2_im = 0.0f;
    float z3_re = 1.0f, z3_im = 0.0f, s3_re = 1.0f, s3_im = 0.0f;
    float env1 = 0.0f, dec1 = 0.9995f;
    float env2 = 0.0f, dec2 = 0.9990f;
    float env3 = 0.0f, dec3 = 0.9970f;
    float trem_ph = 0.0f, trem_inc = 0.0f, trem_depth = 0.0f;

    void trigger(std::uint8_t note, float velocity, Instrument inst_mode, float pan_offset, dsp::Rng& rng, float sr) noexcept {
        active = true;
        mode = inst_mode;
        age_sec = 0.0f;
        const float v = std::clamp(velocity, 0.05f, 1.0f);
        const float f0 = midi_to_hz(static_cast<float>(note) + rng.range(-0.02f, 0.02f));
        const float pan = std::clamp(pan_offset + rng.range(-0.20f, 0.20f), -0.75f, 0.75f);
        const float ang = (pan + 1.0f) * (dsp::kPi * 0.25f);
        pan_l = std::cos(ang);
        pan_r = std::sin(ang);

        const float base_g = (0.080f + 0.150f * std::pow(v, 1.15f)) *
                             std::clamp(std::pow(400.0f / std::max(95.0f, f0), 0.18f), 0.65f, 1.18f);

        auto set_osc = [&](float freq, float& zr, float& zi, float& sr_c, float& si_c) {
            const float p0 = rng.range(0.0f, dsp::kTwoPi);
            zr = std::cos(p0); zi = std::sin(p0);
            if (freq > 20.0f && freq < sr * 0.43f) {
                const float w = dsp::kTwoPi * freq / sr;
                sr_c = std::cos(w); si_c = std::sin(w);
            } else {
                sr_c = 1.0f; si_c = 0.0f; zr = 0.0f; zi = 0.0f;
            }
        };

        set_osc(f0, z1_re, z1_im, s1_re, s1_im);
        trem_ph = rng.range(0.0f, dsp::kTwoPi);
        trem_inc = 0.0f;
        trem_depth = 0.0f;

        if (inst_mode == Instrument::harp_harm) {
            set_osc(f0 * 2.0f, z2_re, z2_im, s2_re, s2_im);
            set_osc(f0 * 3.0f, z3_re, z3_im, s3_re, s3_im);
            env1 = base_g * 0.78f; env2 = base_g * 0.24f; env3 = base_g * 0.10f;
            dec1 = std::exp(-1.0f / (2.45f * sr));
            dec2 = std::exp(-1.0f / (0.85f * sr));
            dec3 = std::exp(-1.0f / (0.32f * sr));
        } else if (inst_mode == Instrument::vibraphone) {
            // Arch-tuned aluminum bar (1 : 4.00) + rotating resonator fans stereo tremolo!
            set_osc(f0 * 4.00f, z2_re, z2_im, s2_re, s2_im);
            set_osc(f0 * 2.00f, z3_re, z3_im, s3_re, s3_im);
            env1 = base_g * 0.86f; env2 = base_g * 0.22f * v; env3 = base_g * 0.08f;
            dec1 = std::exp(-1.0f / (3.65f * sr));
            dec2 = std::exp(-1.0f / (0.68f * sr));
            dec3 = std::exp(-1.0f / (1.35f * sr));
            trem_inc = dsp::kTwoPi * 3.35f / sr;
            trem_depth = 0.24f;
        } else if (inst_mode == Instrument::marimba) {
            // Warm rosewood bar (1 : 3.96) + soft yarn mallet warmth
            set_osc(f0 * 3.96f, z2_re, z2_im, s2_re, s2_im);
            set_osc(f0 * 2.00f, z3_re, z3_im, s3_re, s3_im);
            env1 = base_g * 0.92f; env2 = base_g * 0.28f * v; env3 = base_g * 0.10f;
            dec1 = std::exp(-1.0f / (0.92f * sr));
            dec2 = std::exp(-1.0f / (0.16f * sr));
            dec3 = std::exp(-1.0f / (0.35f * sr));
        } else if (inst_mode == Instrument::vintage_rhodes) {
            // Asymmetric tine pickup bark (2nd + 3rd harmonic) + suitcase stereo auto-pan!
            set_osc(f0 * 2.00f, z2_re, z2_im, s2_re, s2_im);
            set_osc(f0 * 3.00f, z3_re, z3_im, s3_re, s3_im);
            env1 = base_g * 0.84f;
            env2 = base_g * (0.18f + 0.24f * v * v);
            env3 = base_g * (0.06f + 0.14f * v * v);
            dec1 = std::exp(-1.0f / (3.40f * sr));
            dec2 = std::exp(-1.0f / (0.62f * sr));
            dec3 = std::exp(-1.0f / (0.24f * sr));
            trem_inc = dsp::kTwoPi * 2.15f / sr;
            trem_depth = 0.28f;
        } else {
            // Celesta (inharmonic 5.38x bell shimmer)
            set_osc(f0 * 2.00f, z2_re, z2_im, s2_re, s2_im);
            set_osc(f0 * 5.38f, z3_re, z3_im, s3_re, s3_im);
            env1 = base_g * 0.82f; env2 = base_g * 0.14f; env3 = base_g * 0.17f * v;
            dec1 = std::exp(-1.0f / (2.75f * sr));
            dec2 = std::exp(-1.0f / (0.95f * sr));
            dec3 = std::exp(-1.0f / (0.075f * sr));
        }
    }

    void tick(float inv_sr, float& out_l, float& out_r) noexcept {
        if (!active) return;
        age_sec += inv_sr;
        const float att = (age_sec < 0.0032f) ? (0.5f - 0.5f * std::cos(dsp::kPi * (age_sec / 0.0032f))) : 1.0f;

        const float r1 = z1_re * s1_re - z1_im * s1_im, i1 = z1_re * s1_im + z1_im * s1_re; z1_re = r1; z1_im = i1;
        const float r2 = z2_re * s2_re - z2_im * s2_im, i2 = z2_re * s2_im + z2_im * s2_re; z2_re = r2; z2_im = i2;
        const float r3 = z3_re * s3_re - z3_im * s3_im, i3 = z3_re * s3_im + z3_im * s3_re; z3_re = r3; z3_im = i3;

        env1 *= dec1;
        env2 *= dec2;
        env3 *= dec3;

        const float y = (i1 * env1 + i2 * env2 + i3 * env3) * att;
        if (trem_depth > 0.0f) {
            trem_ph += trem_inc;
            if (trem_ph > dsp::kTwoPi) trem_ph -= dsp::kTwoPi;
            const float m = std::sin(trem_ph) * trem_depth;
            out_l += y * pan_l * (1.0f + m);
            out_r += y * pan_r * (1.0f - m);
        } else {
            out_l += y * pan_l;
            out_r += y * pan_r;
        }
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
        ap_r1_.configure(static_cast<std::size_t>(239.0f * scale), 0.62f);
        ap_r2_.configure(static_cast<std::size_t>(521.0f * scale), 0.56f);

        base_delay_[0] = 2897.0f * scale;
        base_delay_[1] = 3571.0f * scale;
        base_delay_[2] = 4231.0f * scale;
        base_delay_[3] = 4993.0f * scale;

        for (std::size_t i = 0; i < 4; ++i) {
            tank_[i].reset();
            damp_[i].reset();
            damp_[i].set_cutoff(2650.0f, sr);
            dc_[i].reset();
        }
        predelay_l_.reset();
        predelay_r_.reset();
        lfo_a_ = 0.0f;
        lfo_b_ = 1.57f;
        lfo_inc_a_ = dsp::kTwoPi * 0.31f / sr;
        lfo_inc_b_ = dsp::kTwoPi * 0.43f / sr;

        const float mean_d = 0.25f * (base_delay_[0] + base_delay_[1] + base_delay_[2] + base_delay_[3]);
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

        const std::array<float, 4> inp = {dl, dr, -dr * 0.7f, dl * 0.7f};
        for (std::size_t i = 0; i < 4; ++i) {
            tank_[i].push(dc_[i].tick(inp[i] + h[i] * feedback_));
        }

        wet_l = (r[0] + r[2] * 0.85f) * 0.45f;
        wet_r = (r[1] + r[3] * 0.85f) * 0.45f;
    }

private:
    float sr_ = dsp::kSampleRate;
    std::size_t predelay_samps_ = 1120;
    dsp::DelayLine<2048> predelay_l_{}, predelay_r_{};
    dsp::AllpassDiffuser<1024> ap_l1_{}, ap_l2_{}, ap_r1_{}, ap_r2_{};
    std::array<dsp::DelayLine<8192>, 4> tank_{};
    std::array<dsp::OnePoleLP, 4> damp_{};
    std::array<dsp::DcBlocker, 4> dc_{};
    std::array<float, 4> base_delay_{};
    float feedback_ = 0.88f;
    float lfo_a_ = 0.0f, lfo_b_ = 1.57f;
    float lfo_inc_a_ = 0.0f, lfo_inc_b_ = 0.0f;
};

// ============================================================================
// Low-RAM Chunked WAV Streamer (streams `assets/music/*.wav` & resourcepack
// overrides directly from disk in 2048-frame chunks, resampling any rate to 48k!)
// ============================================================================
class WavMusicStreamer {
public:
    static constexpr std::size_t kWindowFrames = 2048;

    bool open(const std::filesystem::path& path) noexcept {
        close();
        if (path.empty()) return false;
        try {
            file_.open(path, std::ios::binary);
            if (!file_) return false;
            file_.seekg(0, std::ios::end);
            const auto end_pos = file_.tellg();
            if (end_pos < 44) { close(); return false; }
            const auto file_size = static_cast<std::uint64_t>(end_pos);
            file_.seekg(0, std::ios::beg);

            std::uint8_t riff[12]{};
            if (!file_.read(reinterpret_cast<char*>(riff), 12)) { close(); return false; }
            if (std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(riff + 8, "WAVE", 4) != 0) {
                close();
                return false;
            }

            std::uint16_t fmt_tag = 0;
            std::uint16_t channels = 0;
            std::uint32_t sr = 0;
            std::uint16_t bits = 0;
            std::uint64_t data_offset = 0;
            std::uint64_t data_bytes = 0;

            std::uint64_t off = 12;
            while (off + 8 <= file_size) {
                file_.seekg(static_cast<std::streamoff>(off), std::ios::beg);
                std::uint8_t chdr[8]{};
                if (!file_.read(reinterpret_cast<char*>(chdr), 8)) break;
                const std::uint32_t csz = read_u32(chdr + 4);
                off += 8;
                if (off + csz > file_size) break;

                if (std::memcmp(chdr, "fmt ", 4) == 0 && csz >= 16) {
                    std::uint8_t fbuf[40]{};
                    const std::size_t to_read = std::min<std::size_t>(csz, sizeof(fbuf));
                    if (!file_.read(reinterpret_cast<char*>(fbuf), static_cast<std::streamsize>(to_read))) break;
                    fmt_tag = read_u16(fbuf + 0);
                    channels = read_u16(fbuf + 2);
                    sr = read_u32(fbuf + 4);
                    bits = read_u16(fbuf + 14);
                    if (fmt_tag == 0xFFFEu && to_read >= 26) {
                        fmt_tag = read_u16(fbuf + 24);
                    }
                } else if (std::memcmp(chdr, "data", 4) == 0) {
                    data_offset = off;
                    data_bytes = csz;
                    break;
                }
                off += csz + (csz & 1u);
            }

            const bool ok_pcm = (fmt_tag == 1) && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
            const bool ok_f32 = (fmt_tag == 3) && (bits == 32);
            if (data_offset == 0 || data_bytes == 0 || (!ok_pcm && !ok_f32) ||
                channels == 0 || channels > 8 || sr < 4000 || sr > 192000) {
                close();
                return false;
            }

            is_float_ = ok_f32;
            channels_ = channels;
            bits_ = bits;
            sample_rate_ = sr;
            bytes_per_sample_ = bits / 8u;
            frame_stride_ = bytes_per_sample_ * channels_;
            total_frames_ = static_cast<std::size_t>(data_bytes / frame_stride_);
            if (total_frames_ < 8) { close(); return false; }

            data_start_ = data_offset;
            src_cursor_ = 0.0;
            win_start_frame_ = 0;
            win_valid_frames_ = 0;
            load_window(0);
            open_ = (win_valid_frames_ > 0);
            return open_;
        } catch (...) {
            close();
            return false;
        }
    }

    void close() noexcept {
        open_ = false;
        if (file_.is_open()) file_.close();
        win_valid_frames_ = 0;
        total_frames_ = 0;
    }

    bool is_open() const noexcept { return open_; }

    // Returns false when end-of-track is reached.
    bool next_stereo_frame(float target_sr, float& out_l, float& out_r) noexcept {
        if (!open_) { out_l = out_r = 0.0f; return false; }
        const auto i0 = static_cast<long long>(std::floor(src_cursor_));
        if (i0 + 1 >= static_cast<long long>(total_frames_)) {
            close();
            out_l = out_r = 0.0f;
            return false;
        }

        // Slide decoded window when approaching right edge
        if (i0 < static_cast<long long>(win_start_frame_) + 1 ||
            i0 + 3 >= static_cast<long long>(win_start_frame_ + win_valid_frames_)) {
            const std::size_t new_start = (i0 > 2) ? static_cast<std::size_t>(i0 - 2) : 0;
            load_window(new_start);
            if (win_valid_frames_ == 0) { close(); out_l = out_r = 0.0f; return false; }
        }

        const float frac = static_cast<float>(src_cursor_ - static_cast<double>(i0));
        out_l = hermite(frac, sample_at(i0 - 1, 0), sample_at(i0, 0), sample_at(i0 + 1, 0), sample_at(i0 + 2, 0));
        out_r = hermite(frac, sample_at(i0 - 1, 1), sample_at(i0, 1), sample_at(i0 + 1, 1), sample_at(i0 + 2, 1));
        src_cursor_ += static_cast<double>(sample_rate_) / static_cast<double>(target_sr);
        return true;
    }

private:
    static std::uint16_t read_u16(const std::uint8_t* p) noexcept {
        return static_cast<std::uint16_t>(p[0] | (std::uint16_t(p[1]) << 8));
    }
    static std::uint32_t read_u32(const std::uint8_t* p) noexcept {
        return static_cast<std::uint32_t>(p[0]) |
               (static_cast<std::uint32_t>(p[1]) << 8) |
               (static_cast<std::uint32_t>(p[2]) << 16) |
               (static_cast<std::uint32_t>(p[3]) << 24);
    }
    static float hermite(float f, float ym1, float y0, float y1, float y2) noexcept {
        const float c0 = y0;
        const float c1 = 0.5f * (y1 - ym1);
        const float c2 = ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
        const float c3 = 0.5f * (y2 - ym1) + 1.5f * (y0 - y1);
        return std::clamp(((c3 * f + c2) * f + c1) * f + c0, -1.0f, 1.0f);
    }

    float decode_one(const std::uint8_t* sp) const noexcept {
        float v = 0.0f;
        if (is_float_) {
            std::memcpy(&v, sp, sizeof(float));
        } else if (bits_ == 8) {
            v = (static_cast<int>(sp[0]) - 128) * (1.0f / 128.0f);
        } else if (bits_ == 16) {
            v = static_cast<float>(static_cast<std::int16_t>(read_u16(sp))) * (1.0f / 32768.0f);
        } else if (bits_ == 24) {
            std::int32_t s24 = static_cast<std::int32_t>(sp[0]) |
                               (static_cast<std::int32_t>(sp[1]) << 8) |
                               (static_cast<std::int32_t>(sp[2]) << 16);
            if (s24 & 0x800000) s24 |= ~0xFFFFFF;
            v = static_cast<float>(s24) * (1.0f / 8388608.0f);
        } else if (bits_ == 32) {
            v = static_cast<float>(static_cast<double>(static_cast<std::int32_t>(read_u32(sp))) * (1.0 / 2147483648.0));
        }
        return std::isfinite(v) ? std::clamp(v, -1.0f, 1.0f) : 0.0f;
    }

    void load_window(std::size_t start_frame) noexcept {
        if (start_frame >= total_frames_) { win_valid_frames_ = 0; return; }
        const std::size_t count = std::min<std::size_t>(kWindowFrames, total_frames_ - start_frame);
        const std::size_t need_bytes = count * frame_stride_;
        if (raw_buf_.size() < need_bytes) {
            try { raw_buf_.resize(need_bytes); } catch (...) { win_valid_frames_ = 0; return; }
        }
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(data_start_ + static_cast<std::uint64_t>(start_frame) * frame_stride_), std::ios::beg);
        file_.read(reinterpret_cast<char*>(raw_buf_.data()), static_cast<std::streamsize>(need_bytes));
        const auto got_bytes = static_cast<std::size_t>(std::max<std::streamsize>(0, file_.gcount()));
        const std::size_t got_frames = got_bytes / frame_stride_;
        for (std::size_t f = 0; f < got_frames; ++f) {
            const std::uint8_t* fp = raw_buf_.data() + f * frame_stride_;
            const float l = decode_one(fp);
            const float r = (channels_ >= 2) ? decode_one(fp + bytes_per_sample_) : l;
            win_lr_[f * 2]     = l;
            win_lr_[f * 2 + 1] = r;
        }
        win_start_frame_ = start_frame;
        win_valid_frames_ = got_frames;
    }

    float sample_at(long long frame_idx, int ch) const noexcept {
        if (win_valid_frames_ == 0) return 0.0f;
        const long long rel = std::clamp<long long>(
            frame_idx - static_cast<long long>(win_start_frame_),
            0, static_cast<long long>(win_valid_frames_) - 1);
        return win_lr_[static_cast<std::size_t>(rel) * 2 + static_cast<std::size_t>(ch)];
    }

    std::ifstream file_;
    std::vector<std::uint8_t> raw_buf_ = std::vector<std::uint8_t>(kWindowFrames * 8, 0);
    std::array<float, kWindowFrames * 2> win_lr_{};
    bool open_ = false;
    bool is_float_ = false;
    std::uint16_t channels_ = 2;
    std::uint16_t bits_ = 16;
    std::uint32_t sample_rate_ = 48000;
    std::size_t bytes_per_sample_ = 2;
    std::size_t frame_stride_ = 4;
    std::uint64_t data_start_ = 0;
    std::size_t total_frames_ = 0;
    std::size_t win_start_frame_ = 0;
    std::size_t win_valid_frames_ = 0;
    double src_cursor_ = 0.0;
};

// Forward declaration of the 12-track "Volume 0: Pre-Alpha" album scores
inline std::array<ScorePiece, music_track_count> build_voxgie_soundtrack();

// ============================================================================
// Real-Time Streaming Music Director & Multi-Instrument Chamber Synthesizer
// ============================================================================
class MusicDirector {
public:
    MusicDirector() {
        init(dsp::kSampleRate);
    }

    void init(float sr = dsp::kSampleRate) {
        sr_ = sr;
        inv_sr_ = 1.0f / sr;
        scores_ = build_voxgie_soundtrack();
        hall_.init(sr);
        body_warmth_l_.set_peaking(165.0f, 0.65f, 2.2f, sr);
        body_warmth_r_.set_peaking(165.0f, 0.65f, 2.2f, sr);
        velvet_presence_l_.set_peaking(3800.0f, 0.70f, -2.4f, sr);
        velvet_presence_r_.set_peaking(3800.0f, 0.70f, -2.4f, sr);
        rng_.state = 0x564F584749455041ULL;
        recent_history_.fill(255u);
        reset_playback();
        cooldown_sec_ = 3.2f;
    }

    void reset_playback() noexcept {
        playing_ = false;
        stopping_ = false;
        using_wav_stream_ = false;
        wav_streamer_.close();
        cur_beat_ = 0.0f;
        note_idx_ = 0;
        pedal_idx_ = 0;
        pedal_down_ = false;
        active_gates_count_ = 0;
        tail_elapsed_ = 0.0f;
        fade_gain_ = 0.0f;
        for (auto& v : pianos_) v.active = false;
        for (auto& v : pads_) v.active = false;
        for (auto& v : guitars_) v.active = false;
        for (auto& v : cellos_) v.active = false;
        for (auto& v : flutes_) v.active = false;
        for (auto& v : bells_) v.active = false;
        hall_.reset();
    }

    void start_track(MusicTrack track,
                     const std::array<std::filesystem::path, music_track_count>* wav_paths = nullptr,
                     bool immediate = false) noexcept {
        const auto idx = static_cast<std::size_t>(track);
        if (idx >= music_track_count) return;
        reset_playback();
        current_track_ = track;
        push_history(track);
        playing_ = true;
        stopping_ = false;
        fade_gain_ = immediate ? 1.0f : 0.001f;

        if (wav_paths != nullptr && !(*wav_paths)[idx].empty()) {
            if (wav_streamer_.open((*wav_paths)[idx])) {
                using_wav_stream_ = true;
            }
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
        auto pick_from = [&](const MusicTrack* pool, std::size_t count) noexcept -> MusicTrack {
            // Try up to 8 draws avoiding recently played tracks for rich variety!
            for (int attempt = 0; attempt < 8; ++attempt) {
                const MusicTrack cand = pool[static_cast<std::size_t>(rng_.next_u64() % count)];
                const std::size_t depth = (attempt < 5) ? std::min<std::size_t>(count - 1, 3) : 1;
                if (!was_recent(cand, depth)) return cand;
            }
            return pool[static_cast<std::size_t>(rng_.next_u64() % count)];
        };

        // 1) Main Menu: Pre-Alpha Overture, Wooden Hearth, Morning Meadows
        if (env.in_main_menu) {
            static constexpr std::array<MusicTrack, 3> kMenuPool = {
                MusicTrack::pre_alpha_overture,
                MusicTrack::wooden_hearth,
                MusicTrack::morning_meadows
            };
            return pick_from(kMenuPool.data(), kMenuPool.size());
        }

        // 2) Underground Caverns & Basalt Vaults (2 distinct variations!)
        if ((env.sky_openness < 0.26f && env.cave_enclosure > 0.42f) || env.volcanic_depths) {
            static constexpr std::array<MusicTrack, 2> kCavePool = {
                MusicTrack::crystal_caverns,
                MusicTrack::ancient_depths
            };
            return pick_from(kCavePool.data(), kCavePool.size());
        }

        // 3) Snowy Peaks, Glaciers & High Sky Islands (3 variations!)
        if (env.temperature < 0.32f || env.ice_wall_ratio > 0.28f || env.altitude_m > 34.0f) {
            static constexpr std::array<MusicTrack, 3> kAlpinePool = {
                MusicTrack::snowfall_peaks,
                MusicTrack::aurora_glacier,
                MusicTrack::pre_alpha_overture
            };
            return pick_from(kAlpinePool.data(), kAlpinePool.size());
        }

        // 4) Twilight & Starlit Night (3 nocturnal variations!)
        if (env.day_factor < 0.34f) {
            static constexpr std::array<MusicTrack, 3> kNightPool = {
                MusicTrack::starlight_valley,
                MusicTrack::lunar_lanterns,
                MusicTrack::pre_alpha_overture
            };
            return pick_from(kNightPool.data(), kNightPool.size());
        }

        // 5) Sun-Baked Canyons, Dunes & Warm Sandstone Winds
        if (env.temperature > 0.66f && env.humidity < 0.40f) {
            static constexpr std::array<MusicTrack, 3> kCanyonPool = {
                MusicTrack::amber_sandstone,
                MusicTrack::pre_alpha_overture,
                MusicTrack::morning_meadows
            };
            return pick_from(kCanyonPool.data(), kCanyonPool.size());
        }

        // 6) Rivers, Lakes & Waterside Building
        if (env.water_proximity > 0.28f) {
            static constexpr std::array<MusicTrack, 3> kWaterPool = {
                MusicTrack::ripples_on_water,
                MusicTrack::wooden_hearth,
                MusicTrack::birch_breeze
            };
            return pick_from(kWaterPool.data(), kWaterPool.size());
        }

        // 7) Woodlands & Birch/Oak Groves
        if (env.wood_foliage_ratio > 0.24f) {
            static constexpr std::array<MusicTrack, 3> kForestPool = {
                MusicTrack::birch_breeze,
                MusicTrack::morning_meadows,
                MusicTrack::wooden_hearth
            };
            return pick_from(kForestPool.data(), kForestPool.size());
        }

        // 8) Open Sunlit Overworld Meadows & Valleys (5 rich variations!)
        static constexpr std::array<MusicTrack, 5> kDayPool = {
            MusicTrack::morning_meadows,
            MusicTrack::birch_breeze,
            MusicTrack::wooden_hearth,
            MusicTrack::pre_alpha_overture,
            MusicTrack::ripples_on_water
        };
        return pick_from(kDayPool.data(), kDayPool.size());
    }

    void render_block(const AudioEnvironmentState& env,
                      const std::array<std::filesystem::path, music_track_count>* wav_paths,
                      float music_volume,
                      bool game_paused,
                      float* add_l,
                      float* add_r,
                      std::size_t frames,
                      bool auto_schedule = true) noexcept {
        if (frames == 0) return;

        if (!playing_ && auto_schedule && music_volume > 0.002f) {
            cooldown_sec_ -= static_cast<float>(frames) * inv_sr_;
            if (cooldown_sec_ <= 0.0f) {
                const MusicTrack next = choose_contextual_track(env);
                start_track(next, wav_paths, false);
            }
        }

        if (playing_ && auto_schedule && was_in_menu_ != env.in_main_menu) {
            stopping_ = true;
            cooldown_sec_ = env.in_main_menu ? 2.5f : 8.0f;
        }
        was_in_menu_ = env.in_main_menu;

        if (!playing_ || music_volume <= 0.0005f) return;

        const std::size_t track_idx = static_cast<std::size_t>(current_track_);
        const ScorePiece& piece = scores_[track_idx];
        const float pause_duck = (game_paused && !env.in_main_menu) ? 0.65f : 1.0f;
        const float target_fade = stopping_ ? 0.0f : pause_duck;
        const float fade_rate = stopping_ ? (0.45f * inv_sr_) : (0.65f * inv_sr_);

        if (using_wav_stream_) {
            for (std::size_t i = 0; i < frames; ++i) {
                fade_gain_ += fade_rate * (target_fade - fade_gain_);
                float l = 0.0f, r = 0.0f;
                if (!wav_streamer_.next_stereo_frame(sr_, l, r) || (stopping_ && fade_gain_ < 0.001f)) {
                    reset_playback();
                    cooldown_sec_ = env.in_main_menu ? rng_.range(5.0f, 10.0f) : rng_.range(34.0f, 68.0f);
                    break;
                }
                const float g = fade_gain_ * music_volume;
                add_l[i] += l * g;
                add_r[i] += r * g;
            }
            return;
        }

        // Built-in studio multi-instrument score synthesizer
        for (std::size_t i = 0; i < frames; ++i) {
            fade_gain_ += fade_rate * (target_fade - fade_gain_);
            if (stopping_ && fade_gain_ < 0.0008f) {
                reset_playback();
                cooldown_sec_ = env.in_main_menu ? rng_.range(5.0f, 10.0f) : rng_.range(34.0f, 68.0f);
                return;
            }

            const float bpm = current_bpm(piece, cur_beat_);
            const float beats_per_sample = (bpm / 60.0f) * inv_sr_;

            if (cur_beat_ <= piece.total_beats) {
                while (pedal_idx_ < piece.pedals.size() && piece.pedals[pedal_idx_].beat <= cur_beat_) {
                    pedal_down_ = piece.pedals[pedal_idx_].down;
                    ++pedal_idx_;
                }

                for (std::size_t g = 0; g < active_gates_count_;) {
                    if (cur_beat_ >= active_gates_[g].end_beat) {
                        release_gate(active_gates_[g]);
                        active_gates_[g] = active_gates_[--active_gates_count_];
                    } else {
                        ++g;
                    }
                }

                while (note_idx_ < piece.notes.size() && piece.notes[note_idx_].beat <= cur_beat_) {
                    trigger_score_note(piece.notes[note_idx_]);
                    ++note_idx_;
                }

                cur_beat_ += beats_per_sample;
            } else {
                pedal_down_ = false;
                for (std::size_t g = 0; g < active_gates_count_; ++g) {
                    release_gate(active_gates_[g]);
                }
                active_gates_count_ = 0;
                tail_elapsed_ += inv_sr_;
                if (tail_elapsed_ >= piece.tail_seconds) {
                    reset_playback();
                    cooldown_sec_ = env.in_main_menu ? rng_.range(5.0f, 10.0f) : rng_.range(36.0f, 72.0f);
                    return;
                }
            }

            float pno_l = 0.0f, pno_r = 0.0f;
            for (auto& v : pianos_)  if (v.active) v.tick(pedal_down_, inv_sr_, pno_l, pno_r);
            for (auto& v : guitars_) if (v.active) v.tick(inv_sr_, pno_l, pno_r);
            pno_l = velvet_presence_l_.tick(body_warmth_l_.tick(pno_l));
            pno_r = velvet_presence_r_.tick(body_warmth_r_.tick(pno_r));

            float sus_l = 0.0f, sus_r = 0.0f;
            for (auto& v : pads_)   if (v.active) v.tick(sus_l, sus_r);
            for (auto& v : cellos_) if (v.active) v.tick(inv_sr_, sus_l, sus_r);
            for (auto& v : flutes_) if (v.active) v.tick(inv_sr_, sus_l, sus_r);

            float bell_l = 0.0f, bell_r = 0.0f;
            for (auto& v : bells_)  if (v.active) v.tick(inv_sr_, bell_l, bell_r);

            const float dry_l = pno_l + sus_l * 0.88f + bell_l * 0.84f;
            const float dry_r = pno_r + sus_r * 0.88f + bell_r * 0.84f;
            const float rev_in_l = pno_l * 0.85f + sus_l * 1.15f + bell_l * 1.18f;
            const float rev_in_r = pno_r * 0.85f + sus_r * 1.15f + bell_l * 1.18f;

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

    void push_history(MusicTrack t) noexcept {
        for (std::size_t i = recent_history_.size() - 1; i > 0; --i) {
            recent_history_[i] = recent_history_[i - 1];
        }
        recent_history_[0] = static_cast<std::uint8_t>(t);
    }

    bool was_recent(MusicTrack t, std::size_t depth) const noexcept {
        const auto code = static_cast<std::uint8_t>(t);
        const std::size_t lim = std::min(depth, recent_history_.size());
        for (std::size_t i = 0; i < lim; ++i) {
            if (recent_history_[i] == code) return true;
        }
        return false;
    }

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
            if (pianos_[g.slot].active && pianos_[g.slot].midi == g.midi) pianos_[g.slot].key_down = false;
        } else if (g.inst == Instrument::warm_pad && g.slot < pads_.size()) {
            if (pads_[g.slot].active && pads_[g.slot].midi == g.midi) pads_[g.slot].gate = false;
        } else if (g.inst == Instrument::solo_cello && g.slot < cellos_.size()) {
            if (cellos_[g.slot].active && cellos_[g.slot].midi == g.midi) cellos_[g.slot].gate = false;
        } else if (g.inst == Instrument::wooden_flute && g.slot < flutes_.size()) {
            if (flutes_[g.slot].active && flutes_[g.slot].midi == g.midi) flutes_[g.slot].gate = false;
        }
    }

    void trigger_score_note(const ScoreNote& n) noexcept {
        const float v = std::clamp(n.velocity * rng_.range(0.975f, 1.025f), 0.05f, 1.0f);

        if (n.inst == Instrument::felt_piano) {
            std::size_t slot = 0;
            bool found = false;
            for (std::size_t k = 0; k < pianos_.size(); ++k) {
                if (pianos_[k].active && pianos_[k].midi == n.midi) { slot = k; found = true; break; }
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
            }
            pads_[slot].trigger(n.midi, v, rng_, sr_);
            push_gate({Instrument::warm_pad, slot, n.midi, n.beat + n.dur_beats});
        } else if (n.inst == Instrument::acoustic_guitar) {
            std::size_t slot = 0;
            float oldest = -1.0f;
            for (std::size_t k = 0; k < guitars_.size(); ++k) {
                if (!guitars_[k].active || guitars_[k].midi == n.midi) { slot = k; break; }
                if (guitars_[k].age_sec > oldest) { oldest = guitars_[k].age_sec; slot = k; }
            }
            guitars_[slot].trigger(n.midi, v, n.pan, rng_, sr_);
        } else if (n.inst == Instrument::solo_cello) {
            std::size_t slot = 0;
            bool found = false;
            for (std::size_t k = 0; k < cellos_.size(); ++k) {
                if (!cellos_[k].active) { slot = k; found = true; break; }
            }
            if (!found) {
                float oldest = -1.0f;
                for (std::size_t k = 0; k < cellos_.size(); ++k) {
                    if (cellos_[k].age_sec > oldest) { oldest = cellos_[k].age_sec; slot = k; }
                }
            }
            cellos_[slot].trigger(n.midi, v, n.pan, rng_, sr_);
            push_gate({Instrument::solo_cello, slot, n.midi, n.beat + n.dur_beats});
        } else if (n.inst == Instrument::wooden_flute) {
            std::size_t slot = 0;
            bool found = false;
            for (std::size_t k = 0; k < flutes_.size(); ++k) {
                if (!flutes_[k].active) { slot = k; found = true; break; }
            }
            if (!found) {
                float oldest = -1.0f;
                for (std::size_t k = 0; k < flutes_.size(); ++k) {
                    if (flutes_[k].age_sec > oldest) { oldest = flutes_[k].age_sec; slot = k; }
                }
            }
            flutes_[slot].trigger(n.midi, v, n.pan, rng_, sr_);
            push_gate({Instrument::wooden_flute, slot, n.midi, n.beat + n.dur_beats});
        } else {
            std::size_t slot = 0;
            float oldest = -1.0f;
            for (std::size_t k = 0; k < bells_.size(); ++k) {
                if (!bells_[k].active) { slot = k; break; }
                if (bells_[k].age_sec > oldest) { oldest = bells_[k].age_sec; slot = k; }
            }
            bells_[slot].trigger(n.midi, v, n.inst, n.pan, rng_, sr_);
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

    std::array<FeltPianoVoice, 24> pianos_{};
    std::array<WarmPadVoice, 10> pads_{};
    std::array<AcousticGuitarVoice, 12> guitars_{};
    std::array<SoloCelloVoice, 4> cellos_{};
    std::array<WoodenFluteVoice, 3> flutes_{};
    std::array<BellMalletVoice, 16> bells_{};
    std::array<ActiveGate, 72> active_gates_{};
    std::size_t active_gates_count_ = 0;

    MusicConcertHall hall_{};
    dsp::Biquad body_warmth_l_{}, body_warmth_r_{};
    dsp::Biquad velvet_presence_l_{}, velvet_presence_r_{};

    WavMusicStreamer wav_streamer_{};
    bool playing_ = false;
    bool stopping_ = false;
    bool using_wav_stream_ = false;
    bool was_in_menu_ = false;
    MusicTrack current_track_ = MusicTrack::pre_alpha_overture;
    std::array<std::uint8_t, 4> recent_history_{255u, 255u, 255u, 255u};
    float cur_beat_ = 0.0f;
    std::size_t note_idx_ = 0;
    std::size_t pedal_idx_ = 0;
    bool pedal_down_ = false;
    float tail_elapsed_ = 0.0f;
    float cooldown_sec_ = 3.2f;
    float fade_gain_ = 0.0f;
};

} // namespace voxgie::music

#include "audio_music_scores.inc"
