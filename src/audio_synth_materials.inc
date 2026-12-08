// Included inside src/audio.cpp — physical acoustic synthesis of all 14 material families
// across 10 interaction actions (multi-variation 48 kHz 32-bit float studio bank).

namespace {

struct MaterialModalRecipe {
    float contact_ms;          // Hertzian impact contact time (hard rock ~0.6 ms .. soft turf ~5.5 ms)
    float body_low_hz;         // Primary structural/ground bass resonance
    float mode_base_hz;        // Fundamental plate/beam/crystal modal cluster frequency
    float inharmonicity;       // Modal spread factor (Euler-Bernoulli / Kirchhoff plate)
    float mode_t60;            // Base 60 dB decay time of lowest mode
    float hf_damping_exp;      // Viscoelastic frequency-dependent damping exponent
    float modal_mix;           // Weight of modal resonance body
    float grain_mix;           // Weight of stochastic micro-fracture / friction grains
    float grain_low_hz;        // Bandpass/formant lower region for surface particles
    float grain_high_hz;       // Bandpass/formant upper region for surface particles
    float grain_q;             // Particle resonance Q
    float grain_density;       // Micro-impacts per second during shear/fracture
    float restitution;         // Bouncing fragment coefficient of restitution (0.35 .. 0.74)
};

MaterialModalRecipe get_material_recipe(AcousticMaterial fam) noexcept {
    switch (fam) {
        case AcousticMaterial::turf:
            return {4.8f, 68.0f, 138.0f, 1.52f, 0.055f, 1.15f, 0.52f, 0.75f, 1900.0f, 6800.0f, 1.3f, 2400.0f, 0.32f};
        case AcousticMaterial::soil:
            return {4.2f, 64.0f, 126.0f, 1.48f, 0.050f, 1.20f, 0.56f, 0.68f, 520.0f, 3200.0f, 1.1f, 1900.0f, 0.34f};
        case AcousticMaterial::sand:
            return {5.4f, 78.0f, 165.0f, 1.42f, 0.042f, 1.35f, 0.36f, 0.92f, 2100.0f, 8400.0f, 1.4f, 4600.0f, 0.25f};
        case AcousticMaterial::gravel:
            return {1.4f, 88.0f, 420.0f, 1.66f, 0.048f, 0.95f, 0.58f, 0.95f, 950.0f, 5400.0f, 3.2f, 1150.0f, 0.52f};
        case AcousticMaterial::stone:
            return {0.72f, 84.0f, 310.0f, 1.71f, 0.075f, 0.88f, 0.82f, 0.52f, 1100.0f, 5600.0f, 2.4f, 1300.0f, 0.60f};
        case AcousticMaterial::slate_ceramic:
            return {0.62f, 96.0f, 490.0f, 1.78f, 0.135f, 0.78f, 0.90f, 0.56f, 1450.0f, 6600.0f, 3.8f, 1250.0f, 0.66f};
        case AcousticMaterial::wet_mud:
            return {5.8f, 58.0f, 118.0f, 1.40f, 0.062f, 1.25f, 0.54f, 0.78f, 380.0f, 2600.0f, 2.6f, 950.0f, 0.22f};
        case AcousticMaterial::wood_bark:
            return {1.55f, 76.0f, 185.0f, 1.63f, 0.105f, 0.92f, 0.84f, 0.58f, 780.0f, 4200.0f, 2.2f, 1100.0f, 0.48f};
        case AcousticMaterial::wood_timber:
            return {1.15f, 86.0f, 235.0f, 1.68f, 0.145f, 0.84f, 0.92f, 0.44f, 850.0f, 4600.0f, 2.5f, 980.0f, 0.54f};
        case AcousticMaterial::foliage:
            return {3.8f, 72.0f, 210.0f, 1.54f, 0.045f, 1.18f, 0.28f, 0.98f, 1650.0f, 7800.0f, 1.6f, 3200.0f, 0.30f};
        case AcousticMaterial::snow:
            return {4.4f, 74.0f, 260.0f, 1.58f, 0.048f, 1.10f, 0.38f, 0.96f, 1120.0f, 4100.0f, 4.4f, 3600.0f, 0.26f};
        case AcousticMaterial::ice:
            return {0.58f, 92.0f, 540.0f, 1.81f, 0.240f, 0.68f, 0.95f, 0.68f, 1800.0f, 7900.0f, 5.2f, 1500.0f, 0.68f};
        case AcousticMaterial::glass_lamp:
            return {0.46f, 135.0f, 820.0f, 1.86f, 0.340f, 0.58f, 0.98f, 0.62f, 2400.0f, 9800.0f, 7.5f, 1400.0f, 0.74f};
        case AcousticMaterial::water_liquid:
        default:
            return {3.2f, 65.0f, 220.0f, 1.50f, 0.080f, 1.00f, 0.45f, 0.80f, 450.0f, 4200.0f, 2.0f, 1800.0f, 0.30f};
    }
}

// Populate realistic 3D orthotropic/plate/cavity modes with deterministic micro-irregularity
// so every synthesized variation sounds like a distinct physical specimen!
void populate_material_modes(dsp::ModalBank& bank,
                             const MaterialModalRecipe& rec,
                             AcousticMaterial fam,
                             float size_pitch,
                             dsp::Rng& rng) {
    bank.clear();
    // Sub-bass & low structural foundation modes (ground coupling / trunk cavity)
    bank.add_mode(rec.body_low_hz * rng.range(0.94f, 1.06f), rec.mode_t60 * 1.15f, 0.92f);
    bank.add_mode(rec.body_low_hz * rng.range(1.62f, 1.86f), rec.mode_t60 * 0.92f, 0.64f);

    // Irrational Kirchhoff plate / Euler-Bernoulli beam modal ratios (never harmonic 1,2,3,4!)
    static constexpr std::array<float, 12> kPlateRatios = {
        1.000f, 1.378f, 1.893f, 2.417f, 2.986f, 3.671f,
        4.392f, 5.218f, 6.185f, 7.340f, 8.690f, 10.24f
    };
    static constexpr std::array<float, 12> kWoodBeamRatios = {
        1.000f, 1.514f, 2.182f, 2.756f, 3.541f, 4.410f,
        5.404f, 6.520f, 7.810f, 9.150f, 10.70f, 12.40f
    };
    const auto& ratios = (fam == AcousticMaterial::wood_bark || fam == AcousticMaterial::wood_timber)
        ? kWoodBeamRatios
        : kPlateRatios;

    const float f_base = rec.mode_base_hz * size_pitch * rng.range(0.93f, 1.08f);
    for (std::size_t m = 0; m < ratios.size(); ++m) {
        const float stretched = std::pow(ratios[m], 0.85f + 0.15f * (rec.inharmonicity - 1.4f));
        const float freq = f_base * stretched * rng.range(0.972f, 1.028f);
        if (freq > 18500.0f) break;
        const float rel_f = std::max(1.0f, freq / f_base);
        const float t60 = rec.mode_t60 / std::pow(rel_f, rec.hf_damping_exp);
        const float amp = (1.0f / std::pow(static_cast<float>(m + 1), 0.58f)) * rng.range(0.72f, 1.22f);
        bank.add_mode(freq, t60, amp);
    }
}

// Synthesize stochastic granular friction / micro-fracture texture for surface interaction
// (quartz sand shear, snow stick-slip crystal squeak, gravel pebble clatter, foliage rustle,
// wet mud suction bubbles, wood splinter snaps, ice Lamb-wave micro-cracks).
void add_surface_granular_layer(std::vector<float>& out,
                                std::size_t start_idx,
                                float duration_sec,
                                float amplitude,
                                AcousticMaterial fam,
                                const MaterialModalRecipe& rec,
                                float intensity,
                                dsp::Rng& rng) {
    if (start_idx >= out.size() || duration_sec <= 0.002f || amplitude <= 0.0f) return;
    const std::size_t len = std::min<std::size_t>(
        out.size() - start_idx,
        static_cast<std::size_t>(duration_sec * dsp::kSampleRate));
    if (len < 16) return;

    // 1) Continuous turbulent shear / friction bed (sand, foliage, turf grass blades, snow compression)
    dsp::PinkNoise pink;
    dsp::Biquad bp1, bp2;
    bp1.set_bandpass(rec.grain_low_hz * rng.range(0.9f, 1.12f), rec.grain_q);
    bp2.set_bandpass(rec.grain_high_hz * rng.range(0.88f, 1.12f), rec.grain_q * 0.85f);

    // Snow crystal squeak formant resonators (~1180 Hz & ~3050 Hz stick-slip ice-needle modes!)
    dsp::Biquad snow_sq1, snow_sq2;
    if (fam == AcousticMaterial::snow) {
        snow_sq1.set_bandpass(rng.range(1060.0f, 1340.0f), 6.2f);
        snow_sq2.set_bandpass(rng.range(2650.0f, 3550.0f), 5.0f);
    }

    const float shear_weight =
        (fam == AcousticMaterial::sand || fam == AcousticMaterial::foliage || fam == AcousticMaterial::turf)
            ? 0.58f
            : (fam == AcousticMaterial::snow ? 0.42f : 0.24f);

    for (std::size_t i = 0; i < len; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(len);
        // Asymmetric natural shear envelope: quick pressure buildup, organic decay
        const float env = std::sin(dsp::kPi * std::pow(u, 0.62f)) * std::exp(-2.1f * u);
        const float n = pink.tick(rng);
        float s = (bp1.tick(n) * 0.65f + bp2.tick(rng.bipolar()) * 0.35f) * shear_weight;
        if (fam == AcousticMaterial::snow) {
            // Stick-slip bursts modulated at ~55..110 Hz as sole compresses snowpack
            const float slip_mod = 0.5f + 0.5f * std::sin(u * dsp::kTwoPi * rng.range(4.5f, 9.5f));
            const float crisp = rng.bipolar() * slip_mod;
            s += (snow_sq1.tick(crisp) * 0.85f + snow_sq2.tick(crisp) * 0.65f);
        }
        out[start_idx + i] += amplitude * env * s;
    }

    // 2) Discrete micro-particle collisions (pebbles, splinters, twigs, crystal facets, mud bubbles!)
    const float expected_events = std::clamp(
        rec.grain_density * duration_sec * (0.45f + 0.55f * intensity), 6.0f, 420.0f);
    const std::size_t num_grains = static_cast<std::size_t>(expected_events);

    if (fam == AcousticMaterial::wet_mud || fam == AcousticMaterial::water_liquid) {
        // Viscous clay/silt suction & trapped air bubbles!
        const std::size_t bubbles = std::clamp<std::size_t>(num_grains / 6, 5, 28);
        for (std::size_t b = 0; b < bubbles; ++b) {
            const float u = std::pow(rng.uniform01(), 1.25f);
            const std::size_t pos = start_idx + static_cast<std::size_t>(u * static_cast<float>(len));
            const float r_mm = (fam == AcousticMaterial::wet_mud)
                ? rng.range(0.7f, 3.6f)
                : rng.range(0.6f, 6.5f);
            const float b_amp = amplitude * (0.14f + 0.26f * rng.fracture_amp(1.4f));
            dsp::render_minnaert_bubble(out, pos, r_mm, b_amp, rng.range(0.18f, 0.55f), rng);
        }
    }

    for (std::size_t g = 0; g < num_grains; ++g) {
        const float u = std::pow(rng.uniform01(), 1.35f); // Denser at initial impact, tapering naturally
        const std::size_t pos = start_idx + static_cast<std::size_t>(u * static_cast<float>(len - 8));
        const float g_amp = amplitude * rng.fracture_amp(1.75f) * (1.0f - 0.55f * u) * 0.36f;
        if (g_amp < 1e-4f) continue;

        // Each grain/pebble/twig is a tiny damped 2-mode micro-resonator!
        const float f1 = rng.range(rec.grain_low_hz, rec.grain_high_hz);
        const float f2 = std::min(19000.0f, f1 * rng.range(1.42f, 2.35f));
        const float q = rec.grain_q * rng.range(0.8f, 1.45f);
        const float decay = dsp::kPi * f1 / std::max(1.2f, q * 2.2f);
        const std::size_t g_len = std::min<std::size_t>(
            out.size() - pos,
            std::clamp<std::size_t>(static_cast<std::size_t>((4.2f / decay) * dsp::kSampleRate), 12, 960));
        float ph1 = rng.range(0.0f, dsp::kTwoPi);
        float ph2 = rng.range(0.0f, dsp::kTwoPi);
        const float w1 = dsp::kTwoPi * f1 * dsp::kInvSampleRate;
        const float w2 = dsp::kTwoPi * f2 * dsp::kInvSampleRate;
        for (std::size_t k = 0; k < g_len; ++k) {
            const float t = static_cast<float>(k) * dsp::kInvSampleRate;
            const float att = (k < 6) ? (static_cast<float>(k) / 6.0f) : 1.0f;
            const float e = att * std::exp(-decay * t);
            ph1 += w1;
            ph2 += w2;
            out[pos + k] += g_amp * e * (0.72f * std::sin(ph1) + 0.28f * std::sin(ph2));
        }
    }
}

// Dispersive Lamb-wave ice fracture chirp (in solid ice sheets, high frequencies propagate
// faster than low frequencies, creating the unmistakable organic "pew/zing-crack" of real lake ice!).
void add_ice_lamb_fracture_chirp(std::vector<float>& out,
                                 std::size_t start_idx,
                                 float duration_sec,
                                 float amplitude,
                                 dsp::Rng& rng) {
    if (start_idx >= out.size() || amplitude <= 0.0f) return;
    const std::size_t len = std::min<std::size_t>(
        out.size() - start_idx,
        static_cast<std::size_t>(duration_sec * dsp::kSampleRate));
    const float f_hi = rng.range(3400.0f, 5600.0f);
    const float f_lo = rng.range(185.0f, 340.0f);
    float phase = rng.range(0.0f, dsp::kTwoPi);
    for (std::size_t i = 0; i < len; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(std::max<std::size_t>(1, len));
        const float env = std::sin(dsp::kPi * std::min(1.0f, u * 8.0f)) * std::exp(-4.2f * u);
        const float f = f_lo + (f_hi - f_lo) * std::exp(-5.8f * u);
        phase += dsp::kTwoPi * f * dsp::kInvSampleRate;
        out[start_idx + i] += amplitude * env * (0.75f * std::sin(phase) + 0.25f * std::sin(phase * 2.13f));
    }
}

// Synthesize a single bouncing fragment / splinter / glass shard / rock chip with physical
// restitution bounce timing (t_{k+1} = t_k + dt_0 * e^k)!
void add_bouncing_fragment(std::vector<float>& out,
                           std::size_t first_hit_idx,
                           float amplitude,
                           AcousticMaterial fam,
                           const MaterialModalRecipe& rec,
                           dsp::Rng& rng) {
    if (first_hit_idx >= out.size() || amplitude <= 0.0f) return;
    dsp::ModalBank shard_modes;
    populate_material_modes(shard_modes, rec, fam, rng.range(1.65f, 3.10f), rng);

    std::vector<float> force(out.size() - first_hit_idx, 0.0f);
    float dt_sec = rng.range(0.042f, 0.115f);
    float bounce_amp = amplitude;
    std::size_t cur_off = 0;
    const int bounces = (rec.restitution > 0.55f) ? 5 : 3;
    for (int b = 0; b < bounces; ++b) {
        if (cur_off >= force.size() || bounce_amp < 0.008f) break;
        dsp::add_hertz_contact_pulse(
            force, cur_off, std::max(0.35f, rec.contact_ms * 0.55f),
            bounce_amp, 0.45f, rng);
        cur_off += static_cast<std::size_t>(dt_sec * dsp::kSampleRate);
        dt_sec *= rec.restitution * rng.range(0.86f, 1.05f);
        bounce_amp *= rec.restitution * rng.range(0.75f, 0.94f);
    }

    const std::size_t render_len = std::min<std::size_t>(
        force.size(), cur_off + static_cast<std::size_t>(0.22f * dsp::kSampleRate));
    for (std::size_t i = 0; i < render_len; ++i) {
        out[first_hit_idx + i] += shard_modes.tick(force[i]) * rec.modal_mix * 0.55f;
    }
}

AudioClip synthesize_material_variation(AcousticMaterial fam,
                                        MaterialSoundAction action,
                                        std::uint64_t seed) {
    dsp::Rng rng(seed);
    const MaterialModalRecipe rec = get_material_recipe(fam);

    // Special pure-hydrodynamic path for water_liquid material actions!
    if (fam == AcousticMaterial::water_liquid) {
        const float dur = (action == MaterialSoundAction::block_break || action == MaterialSoundAction::land_heavy)
            ? 0.72f : 0.44f;
        std::vector<float> buf(static_cast<std::size_t>(dur * dsp::kSampleRate), 0.0f);
        dsp::PinkNoise pink;
        dsp::Biquad splash_bp, thump_lp;
        splash_bp.set_bandpass(rng.range(680.0f, 1350.0f), 0.9f);
        thump_lp.set_lowpass(145.0f, 0.85f);
        for (std::size_t i = 0; i < buf.size(); ++i) {
            const float t = static_cast<float>(i) * dsp::kInvSampleRate;
            const float env = std::sin(dsp::kPi * std::min(1.0f, t * 28.0f)) * std::exp(-6.5f * t);
            const float thump = thump_lp.tick(rng.bipolar()) * std::exp(-18.0f * t) * 0.85f;
            buf[i] += env * splash_bp.tick(pink.tick(rng)) * 0.65f + thump;
        }
        const int nb = (action == MaterialSoundAction::footstep_sneak) ? 8 : 22;
        for (int b = 0; b < nb; ++b) {
            const std::size_t pos = static_cast<std::size_t>(
                std::pow(rng.uniform01(), 1.4f) * static_cast<float>(buf.size() * 3 / 4));
            dsp::render_minnaert_bubble(
                buf, pos, rng.range(0.65f, 7.5f), rng.range(0.08f, 0.28f), rng.range(0.22f, 0.65f), rng);
        }
        dsp::finalize_mono_clip(buf, 0.84f);
        AudioClip clip;
        clip.samples = std::move(buf);
        clip.channels = 1;
        return clip;
    }

    float duration_sec = 0.30f;
    float target_peak = 0.82f;
    switch (action) {
        case MaterialSoundAction::footstep_sneak:  duration_sec = 0.24f; target_peak = 0.56f; break;
        case MaterialSoundAction::footstep_walk:   duration_sec = 0.30f; target_peak = 0.78f; break;
        case MaterialSoundAction::footstep_sprint: duration_sec = 0.34f; target_peak = 0.88f; break;
        case MaterialSoundAction::jump_takeoff:    duration_sec = 0.30f; target_peak = 0.82f; break;
        case MaterialSoundAction::land_light:      duration_sec = 0.36f; target_peak = 0.84f; break;
        case MaterialSoundAction::land_heavy:      duration_sec = 0.58f; target_peak = 0.94f; break;
        case MaterialSoundAction::dig_hit:         duration_sec = 0.36f; target_peak = 0.86f; break;
        case MaterialSoundAction::block_break:     duration_sec = 0.76f; target_peak = 0.94f; break;
        case MaterialSoundAction::block_place:     duration_sec = 0.34f; target_peak = 0.84f; break;
        case MaterialSoundAction::debris_cascade:  duration_sec = 1.05f; target_peak = 0.90f; break;
        default: break;
    }
    if (fam == AcousticMaterial::glass_lamp || fam == AcousticMaterial::ice) {
        duration_sec += 0.16f; // Let natural crystal/glass modal tail ring out cleanly!
    }

    const std::size_t n_samples = static_cast<std::size_t>(duration_sec * dsp::kSampleRate);
    std::vector<float> out(n_samples, 0.0f);
    std::vector<float> modal_force(n_samples, 0.0f);

    dsp::ModalBank primary_modes;
    const float pitch_mod =
        (action == MaterialSoundAction::block_place) ? 0.82f :
        (action == MaterialSoundAction::land_heavy)  ? 0.78f :
        (action == MaterialSoundAction::dig_hit)     ? 1.12f : 1.00f;
    populate_material_modes(primary_modes, rec, fam, pitch_mod, rng);

    if (action == MaterialSoundAction::footstep_walk ||
        action == MaterialSoundAction::footstep_sprint ||
        action == MaterialSoundAction::footstep_sneak) {
        // Biomechanical two-phase footfall: Heel Strike -> Weight Roll -> Toe Shear!
        const bool sprint = (action == MaterialSoundAction::footstep_sprint);
        const bool sneak  = (action == MaterialSoundAction::footstep_sneak);
        const float force_scale = sprint ? 1.25f : (sneak ? 0.52f : 0.92f);
        const float heel_ms = rec.contact_ms * (sprint ? 0.82f : (sneak ? 1.45f : 1.05f));

        // Phase 1: Heel impact at t = 1..3 ms
        const std::size_t t_heel = static_cast<std::size_t>(rng.range(0.001f, 0.003f) * dsp::kSampleRate);
        dsp::add_hertz_contact_pulse(modal_force, t_heel, heel_ms, force_scale, 0.38f, rng);

        // Phase 2: Sole roll & forefoot push-off at t = 24..58 ms
        const float roll_delay = sprint ? rng.range(0.018f, 0.032f)
                               : sneak  ? rng.range(0.042f, 0.068f)
                                        : rng.range(0.026f, 0.048f);
        const std::size_t t_toe = static_cast<std::size_t>(roll_delay * dsp::kSampleRate);
        dsp::add_hertz_contact_pulse(modal_force, t_toe, heel_ms * 1.25f, force_scale * 0.62f, 0.52f, rng);

        // Surface granular shear across heel-to-toe contact window
        const float shear_dur = sprint ? rng.range(0.095f, 0.145f)
                              : sneak  ? rng.range(0.110f, 0.165f)
                                       : rng.range(0.085f, 0.135f);
        add_surface_granular_layer(
            out, t_heel, shear_dur, rec.grain_mix * force_scale, fam, rec, sprint ? 1.0f : 0.6f, rng);

        // Sprint kicks up 1..2 tiny loose pebbles/twigs behind the boot!
        if (sprint && (fam == AcousticMaterial::gravel || fam == AcousticMaterial::stone ||
                       fam == AcousticMaterial::foliage || fam == AcousticMaterial::soil)) {
            add_bouncing_fragment(
                out, t_toe + static_cast<std::size_t>(0.035f * dsp::kSampleRate),
                0.28f, fam, rec, rng);
        }
    } else if (action == MaterialSoundAction::jump_takeoff) {
        // Quick forefoot compression + brisk push-off scuff
        const std::size_t t0 = static_cast<std::size_t>(0.002f * dsp::kSampleRate);
        const std::size_t t1 = static_cast<std::size_t>(rng.range(0.018f, 0.030f) * dsp::kSampleRate);
        dsp::add_hertz_contact_pulse(modal_force, t0, rec.contact_ms * 1.1f, 0.75f, 0.35f, rng);
        dsp::add_hertz_contact_pulse(modal_force, t1, rec.contact_ms * 0.85f, 1.05f, 0.55f, rng);
        add_surface_granular_layer(out, t0, rng.range(0.09f, 0.14f), rec.grain_mix * 0.95f, fam, rec, 0.85f, rng);
    } else if (action == MaterialSoundAction::land_light || action == MaterialSoundAction::land_heavy) {
        // Two-boot staggered landing impact (left boot + right boot 14..34 ms apart!) + deep ground thud!
        const bool heavy = (action == MaterialSoundAction::land_heavy);
        const float f_amp = heavy ? 1.45f : 0.95f;
        const std::size_t boot1 = static_cast<std::size_t>(0.002f * dsp::kSampleRate);
        const std::size_t boot2 = static_cast<std::size_t>(rng.range(0.014f, 0.034f) * dsp::kSampleRate);
        dsp::add_hertz_contact_pulse(modal_force, boot1, rec.contact_ms * 0.90f, f_amp, 0.48f, rng);
        dsp::add_hertz_contact_pulse(modal_force, boot2, rec.contact_ms * 1.05f, f_amp * 0.86f, 0.52f, rng);
        add_surface_granular_layer(
            out, boot1, heavy ? 0.24f : 0.14f, rec.grain_mix * f_amp, fam, rec, heavy ? 1.2f : 0.75f, rng);

        if (heavy) {
            // Sub-bass seismic ground compression + scattered debris on hard landing!
            for (std::size_t i = 0; i < std::min<std::size_t>(n_samples, 9600); ++i) {
                const float t = static_cast<float>(i) * dsp::kInvSampleRate;
                const float sub_f = 58.0f + 42.0f * std::exp(-28.0f * t);
                out[i] += 0.42f * std::exp(-16.0f * t) * std::sin(dsp::kTwoPi * sub_f * t);
            }
            for (int d = 0; d < 3; ++d) {
                add_bouncing_fragment(
                    out, boot2 + static_cast<std::size_t>(rng.range(0.02f, 0.09f) * dsp::kSampleRate),
                    0.32f, fam, rec, rng);
            }
        }
    } else if (action == MaterialSoundAction::dig_hit) {
        // Crisp tool/hand strike + surface spall chip!
        const std::size_t t0 = static_cast<std::size_t>(0.0015f * dsp::kSampleRate);
        dsp::add_hertz_contact_pulse(modal_force, t0, std::max(0.42f, rec.contact_ms * 0.68f), 1.25f, 0.58f, rng);
        add_surface_granular_layer(out, t0, rng.range(0.055f, 0.095f), rec.grain_mix * 0.82f, fam, rec, 0.85f, rng);
        if (fam == AcousticMaterial::ice) {
            add_ice_lamb_fracture_chirp(out, t0 + 120, 0.11f, 0.30f, rng);
        }
        add_bouncing_fragment(
            out, t0 + static_cast<std::size_t>(rng.range(0.025f, 0.065f) * dsp::kSampleRate),
            0.26f, fam, rec, rng);
    } else if (action == MaterialSoundAction::block_break) {
        // Three-stage physical fracture:
        //   1) Pre-crack tension micro-snaps (0..28 ms)
        //   2) Catastrophic structural core split (28..52 ms)
        //   3) Cascading bouncing fragments / splinters / shards / clods (50..650 ms)!
        const std::size_t pre_snaps = 5;
        for (std::size_t s = 0; s < pre_snaps; ++s) {
            const float frac = static_cast<float>(s) / static_cast<float>(pre_snaps);
            const std::size_t ts = static_cast<std::size_t>((0.002f + frac * 0.024f) * dsp::kSampleRate);
            dsp::add_hertz_contact_pulse(
                modal_force, ts, std::max(0.38f, rec.contact_ms * 0.5f),
                0.22f + 0.35f * frac, 0.65f, rng);
        }
        const std::size_t t_main = static_cast<std::size_t>(rng.range(0.024f, 0.036f) * dsp::kSampleRate);
        dsp::add_hertz_contact_pulse(modal_force, t_main, rec.contact_ms * 0.85f, 1.48f, 0.72f, rng);
        dsp::add_hertz_contact_pulse(
            modal_force, t_main + static_cast<std::size_t>(rng.range(0.012f, 0.026f) * dsp::kSampleRate),
            rec.contact_ms * 1.15f, 0.92f, 0.62f, rng);

        add_surface_granular_layer(out, 0, rng.range(0.24f, 0.38f), rec.grain_mix * 1.15f, fam, rec, 1.25f, rng);

        if (fam == AcousticMaterial::ice) {
            add_ice_lamb_fracture_chirp(out, t_main, 0.18f, 0.48f, rng);
        }

        const int num_shards = (fam == AcousticMaterial::glass_lamp || fam == AcousticMaterial::ice ||
                                fam == AcousticMaterial::slate_ceramic || fam == AcousticMaterial::gravel)
            ? 8 : 5;
        for (int sh = 0; sh < num_shards; ++sh) {
            const std::size_t sh_start = t_main + static_cast<std::size_t>(
                rng.range(0.018f, 0.165f) * dsp::kSampleRate);
            add_bouncing_fragment(out, sh_start, rng.range(0.22f, 0.48f), fam, rec, rng);
        }
    } else if (action == MaterialSoundAction::block_place) {
        // Satisfying tactile seating: brief air-gap squeeze + damped solid seating thump + edge lock!
        const std::size_t t_air = static_cast<std::size_t>(0.001f * dsp::kSampleRate);
        const std::size_t t_seat = static_cast<std::size_t>(rng.range(0.012f, 0.022f) * dsp::kSampleRate);
        const std::size_t t_lock = t_seat + static_cast<std::size_t>(rng.range(0.014f, 0.028f) * dsp::kSampleRate);

        // Air squeeze puff before contact
        dsp::PinkNoise air_pink;
        dsp::Biquad air_bp;
        air_bp.set_bandpass(rng.range(520.0f, 920.0f), 1.4f);
        for (std::size_t i = t_air; i < std::min(n_samples, t_seat + 480); ++i) {
            const float u = static_cast<float>(i - t_air) / static_cast<float>(std::max<std::size_t>(1, t_seat + 480 - t_air));
            out[i] += 0.22f * std::sin(dsp::kPi * u) * air_bp.tick(air_pink.tick(rng));
        }

        dsp::add_hertz_contact_pulse(modal_force, t_seat, rec.contact_ms * 1.18f, 1.22f, 0.35f, rng);
        dsp::add_hertz_contact_pulse(modal_force, t_lock, rec.contact_ms * 0.72f, 0.48f, 0.30f, rng);
        add_surface_granular_layer(out, t_seat, rng.range(0.055f, 0.095f), rec.grain_mix * 0.58f, fam, rec, 0.65f, rng);
    } else if (action == MaterialSoundAction::debris_cascade) {
        // Large R2..R10 brush excavation / avalanche tail: seismic rumble + 14 cascading impacts!
        dsp::PinkNoise rumble_pink;
        dsp::Biquad rumble_lp;
        rumble_lp.set_lowpass(135.0f, 0.9f);
        for (std::size_t i = 0; i < n_samples; ++i) {
            const float u = static_cast<float>(i) / static_cast<float>(n_samples);
            const float env = std::sin(dsp::kPi * std::min(1.0f, u * 4.5f)) * std::exp(-3.1f * u);
            out[i] += 0.55f * env * rumble_lp.tick(rumble_pink.tick(rng));
        }
        add_surface_granular_layer(out, 0, duration_sec * 0.85f, rec.grain_mix * 1.1f, fam, rec, 1.3f, rng);
        for (int k = 0; k < 12; ++k) {
            const std::size_t t_hit = static_cast<std::size_t>(
                std::pow(rng.uniform01(), 1.3f) * duration_sec * 0.62f * dsp::kSampleRate);
            dsp::add_hertz_contact_pulse(
                modal_force, t_hit, rec.contact_ms * rng.range(0.8f, 1.4f),
                rng.range(0.28f, 0.72f), 0.55f, rng);
            if ((k & 1) == 0) {
                add_bouncing_fragment(out, t_hit + 400, rng.range(0.18f, 0.36f), fam, rec, rng);
            }
        }
    }

    // Render the excited 3D modal resonator bank into the output buffer
    for (std::size_t i = 0; i < n_samples; ++i) {
        out[i] += primary_modes.tick(modal_force[i]) * rec.modal_mix;
    }

    dsp::finalize_mono_clip(out, target_peak);
    AudioClip clip;
    clip.samples = std::move(out);
    clip.channels = 1;
    return clip;
}

} // namespace
