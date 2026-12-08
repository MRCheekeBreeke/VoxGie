// Included inside src/audio.cpp — studio Foley & wave-domain micro-transient physical
// synthesis for all 14 acoustic material families across 10 gameplay actions (48 kHz).
//
// Design principle: ZERO sine-wave pebble/grass "xylophone" chirps and ZERO smooth
// white-noise sweeps. Every material uses its own true physical contact/fracture mechanism:
// broadband Friedlander shocklets, Velvet/Hawkes crackle cascades, 3D Hadamard solid-body
// waveguides, damped orthotropic modes, shear dilatancy, and real boot-sole Foley mechanics.

namespace {

// Helper: synthesize realistic tumbling/bouncing solid debris chip (rock chunk, wood splinter,
// slate tile shard, ice cube, or glass shard) using a 3D SolidBodyWaveguide + broadband impacts.
void add_physical_debris_piece(std::vector<float>& out,
                               std::size_t start_idx,
                               float amplitude,
                               AcousticMaterial fam,
                               float size_scale, // 0.5 = tiny chip, 1.0 = medium chunk, 1.8 = heavy cobble
                               dsp::Rng& rng) {
    if (start_idx >= out.size() || amplitude <= 0.002f) return;

    float wg_ms = 1.4f * size_scale;
    float t60_ms = 14.0f * size_scale;
    float damp_hz = 4200.0f;
    float restitution = 0.45f;
    float contact_ms = 0.45f * size_scale;

    switch (fam) {
        case AcousticMaterial::stone:
            wg_ms = 1.6f * size_scale; t60_ms = 13.0f * size_scale; damp_hz = 3800.0f; restitution = 0.50f; contact_ms = 0.38f; break;
        case AcousticMaterial::gravel:
            wg_ms = 1.1f * size_scale; t60_ms = 8.5f * size_scale;  damp_hz = 4400.0f; restitution = 0.44f; contact_ms = 0.34f; break;
        case AcousticMaterial::slate_ceramic:
            wg_ms = 1.5f * size_scale; t60_ms = 22.0f * size_scale; damp_hz = 5400.0f; restitution = 0.56f; contact_ms = 0.32f; break;
        case AcousticMaterial::wood_timber:
        case AcousticMaterial::wood_bark:
            wg_ms = 2.4f * size_scale; t60_ms = 24.0f * size_scale; damp_hz = 2700.0f; restitution = 0.42f; contact_ms = 0.65f; break;
        case AcousticMaterial::ice:
            wg_ms = 1.3f * size_scale; t60_ms = 20.0f * size_scale; damp_hz = 6800.0f; restitution = 0.55f; contact_ms = 0.28f; break;
        case AcousticMaterial::glass_lamp:
            wg_ms = 0.95f * size_scale; t60_ms = 34.0f * size_scale; damp_hz = 9600.0f; restitution = 0.64f; contact_ms = 0.20f; break;
        default:
            wg_ms = 1.8f * size_scale; t60_ms = 9.0f * size_scale;  damp_hz = 1900.0f; restitution = 0.28f; contact_ms = 1.10f; break;
    }

    dsp::SolidBodyWaveguide body;
    body.configure(wg_ms, t60_ms, damp_hz, rng);

    // Optional ultra-short inharmonic crystal/shard modes ONLY for real glass/slate/ice shards
    dsp::ModalBank shard_modes;
    bool use_modes = false;
    if (fam == AcousticMaterial::glass_lamp) {
        use_modes = true;
        const float f0 = rng.range(2400.0f, 5800.0f) / std::max(0.55f, size_scale);
        shard_modes.add_mode(f0, 0.032f * size_scale, 0.55f);
        shard_modes.add_mode(f0 * rng.range(1.47f, 1.83f), 0.021f * size_scale, 0.38f);
        shard_modes.add_mode(std::min(16500.0f, f0 * rng.range(2.35f, 3.10f)), 0.014f * size_scale, 0.24f);
    } else if (fam == AcousticMaterial::ice || fam == AcousticMaterial::slate_ceramic) {
        use_modes = true;
        const float f0 = rng.range(1350.0f, 3200.0f) / std::max(0.6f, size_scale);
        shard_modes.add_mode(f0, 0.018f * size_scale, 0.38f);
        shard_modes.add_mode(f0 * rng.range(1.52f, 2.05f), 0.011f * size_scale, 0.24f);
    }

    const std::size_t max_rem = out.size() - start_idx;
    const std::size_t render_len = std::min<std::size_t>(
        max_rem, static_cast<std::size_t>(0.42f * dsp::kSampleRate));
    std::vector<float> exc(render_len, 0.0f);

    float dt = rng.range(0.032f, 0.095f) * std::sqrt(size_scale);
    float b_amp = amplitude;
    std::size_t off = 0;
    const int max_bounces = (restitution > 0.52f) ? 5 : 3;
    for (int b = 0; b < max_bounces; ++b) {
        if (off >= render_len || b_amp < 0.006f) break;
        dsp::add_friedlander_shocklet(exc, off, contact_ms * rng.range(0.75f, 1.25f), b_amp, rng, 0.35f);
        off += static_cast<std::size_t>(dt * dsp::kSampleRate);
        dt *= restitution * rng.range(0.80f, 1.08f);
        b_amp *= restitution * rng.range(0.68f, 0.90f);
    }

    dsp::OnePoleHP hp;
    hp.set_cutoff(fam == AcousticMaterial::glass_lamp ? 650.0f : 165.0f);
    const std::size_t active_end = std::min<std::size_t>(
        render_len, off + static_cast<std::size_t>(0.09f * dsp::kSampleRate));
    for (std::size_t i = 0; i < active_end; ++i) {
        float y = body.tick(exc[i]);
        if (use_modes) y = y * 0.68f + shard_modes.tick(exc[i]) * 0.42f;
        out[start_idx + i] += hp.tick(y);
    }
}

// 1) TURF (grass, moss): warm full-range meadow sod thud + smooth broadband grass swish (zero radio EQ, zero crackle!)
void synth_turf_texture(std::vector<float>& out,
                        std::size_t start_idx,
                        float dur_sec,
                        float amp,
                        bool tearing_roots,
                        dsp::Rng& rng) {
    if (start_idx >= out.size() || dur_sec <= 0.005f) return;
    const std::size_t len = std::min<std::size_t>(
        out.size() - start_idx, static_cast<std::size_t>(dur_sec * dsp::kSampleRate));

    dsp::BrownNoise earth_brown;
    dsp::PinkNoise pink;
    dsp::Biquad sod_lp, warm_body_bp, blade_air_bp;
    sod_lp.set_lowpass(210.0f, 0.72f);
    warm_body_bp.set_bandpass(rng.range(340.0f, 520.0f), 0.62f);
    blade_air_bp.set_bandpass(rng.range(2600.0f, 4400.0f), 0.65f);
    dsp::OnePoleLP full_lp;
    full_lp.set_cutoff(7500.0f);

    for (std::size_t i = 0; i < len; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(len);
        const float env = std::pow(std::sin(dsp::kPi * std::min(1.0f, std::pow(u, 0.68f))), 1.2f) *
                          std::exp(-2.1f * u);
        const float sod = sod_lp.tick(earth_brown.tick(rng)) * std::exp(-7.5f * u) * 0.42f;
        const float p = pink.tick(rng);
        // Full-range natural pink swish + warm chest + airy grass blades (NO narrow 1-2 kHz radio peak!)
        const float rustle = full_lp.tick(p) * 0.36f +
                             warm_body_bp.tick(p) * 0.42f +
                             blade_air_bp.tick(p) * 0.28f;
        out[start_idx + i] += amp * (sod + env * rustle);
    }

    if (tearing_roots) {
        dsp::SolidBodyWaveguide root_wg;
        root_wg.configure(2.1f, 9.5f, 2800.0f, rng);
        std::vector<float> exc(len, 0.0f);
        for (int s = 0; s < 7; ++s) {
            const std::size_t pos = static_cast<std::size_t>(
                std::pow(rng.uniform01(), 1.1f) * static_cast<float>(len * 3 / 4));
            dsp::add_hertz_contact_pulse(exc, pos, rng.range(0.45f, 1.10f),
                                         amp * rng.range(0.16f, 0.34f), 0.10f, rng);
        }
        for (std::size_t i = 0; i < len; ++i) out[start_idx + i] += root_wg.tick(exc[i]) * 0.55f;
    }
}

// 2) SOIL (dirt, podzol, peat): full-bodied earthy thump + smooth crumbly soil (zero static crackle!)
void synth_soil_texture(std::vector<float>& out,
                        std::size_t start_idx,
                        float dur_sec,
                        float amp,
                        dsp::Rng& rng) {
    if (start_idx >= out.size() || dur_sec <= 0.005f) return;
    const std::size_t len = std::min<std::size_t>(
        out.size() - start_idx, static_cast<std::size_t>(dur_sec * dsp::kSampleRate));

    dsp::SolidBodyWaveguide clod_body;
    clod_body.configure(2.6f, 9.0f, 2400.0f, rng);
    dsp::PinkNoise pink;
    dsp::BrownNoise earth;
    dsp::Biquad low_lp, earth_mid_bp;
    low_lp.set_lowpass(220.0f, 0.72f);
    earth_mid_bp.set_bandpass(rng.range(320.0f, 540.0f), 0.65f);
    dsp::OnePoleLP grit_lp;
    grit_lp.set_cutoff(5800.0f);

    std::vector<float> clod_exc(len, 0.0f);
    for (int c = 0; c < 5; ++c) {
        const std::size_t pos = static_cast<std::size_t>(
            std::pow(rng.uniform01(), 1.35f) * static_cast<float>(len * 3 / 5));
        dsp::add_hertz_contact_pulse(clod_exc, pos, rng.range(0.55f, 1.35f),
                                     amp * rng.range(0.18f, 0.38f), 0.12f, rng);
    }

    for (std::size_t i = 0; i < len; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(len);
        const float env = std::sin(dsp::kPi * std::min(1.0f, std::pow(u, 0.58f))) * std::exp(-2.6f * u);
        const float p = pink.tick(rng);
        const float thud = low_lp.tick(earth.tick(rng)) * std::exp(-8.0f * u) * 0.44f;
        const float body = earth_mid_bp.tick(p) * 0.44f + grit_lp.tick(p) * 0.30f;
        out[start_idx + i] += amp * (thud + env * body) + clod_body.tick(clod_exc[i]) * 0.68f;
    }
}

// 3) SAND (quartz sand): smooth full-bodied sand sink & soft broadband grain slide
void synth_sand_texture(std::vector<float>& out,
                        std::size_t start_idx,
                        float dur_sec,
                        float amp,
                        dsp::Rng& rng) {
    if (start_idx >= out.size() || dur_sec <= 0.005f) return;
    const std::size_t len = std::min<std::size_t>(
        out.size() - start_idx, static_cast<std::size_t>(dur_sec * dsp::kSampleRate));

    dsp::PinkNoise pink;
    dsp::BrownNoise sand_pack;
    dsp::Biquad body_bp, air_bp, pack_lp;
    pack_lp.set_lowpass(220.0f, 0.75f);
    dsp::OnePoleLP sand_lp;
    sand_lp.set_cutoff(8500.0f);

    const float f_start_lo = rng.range(520.0f, 760.0f);
    const float f_end_lo   = rng.range(310.0f, 440.0f);
    const float f_start_hi = rng.range(2600.0f, 3800.0f);
    const float f_end_hi   = rng.range(1500.0f, 2200.0f);

    for (std::size_t i = 0; i < len; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(len);
        const float sink_env = std::sin(dsp::kPi * std::min(1.0f, u * 1.9f)) * std::exp(-2.0f * u);
        const float trickle_env = std::sin(dsp::kPi * u) * std::exp(-1.5f * u) * 0.18f;

        if ((i & 31u) == 0u) {
            const float c1 = f_end_lo + (f_start_lo - f_end_lo) * std::exp(-2.6f * u);
            const float c2 = f_end_hi + (f_start_hi - f_end_hi) * std::exp(-2.2f * u);
            body_bp.set_bandpass(c1, 0.65f);
            air_bp.set_bandpass(c2, 0.65f);
        }

        const float p = pink.tick(rng);
        const float slide = sand_lp.tick(p) * 0.34f + body_bp.tick(p) * 0.46f + air_bp.tick(p) * 0.28f;
        const float cushion = pack_lp.tick(sand_pack.tick(rng)) * sink_env * 0.36f;
        out[start_idx + i] += amp * (cushion + (sink_env + trickle_env) * slide);
    }
}

// 4) GRAVEL (loose river cobbles & crushed stone): smooth Hertzian stone tumbles, zero static crackle!
void synth_gravel_texture(std::vector<float>& out,
                          std::size_t start_idx,
                          float dur_sec,
                          float amp,
                          float intensity,
                          dsp::Rng& rng) {
    if (start_idx >= out.size() || dur_sec <= 0.005f) return;
    const std::size_t len = std::min<std::size_t>(
        out.size() - start_idx, static_cast<std::size_t>(dur_sec * dsp::kSampleRate));

    dsp::SolidBodyWaveguide cobble_wg, pebble_wg, chip_wg;
    cobble_wg.configure(2.5f, 12.0f, 3000.0f, rng);
    pebble_wg.configure(1.45f, 8.2f, 4600.0f, rng);
    chip_wg.configure(0.85f, 5.5f, 6800.0f, rng);

    std::vector<float> ex_c(len, 0.0f), ex_p(len, 0.0f), ex_s(len, 0.0f);
    const int n_stones = static_cast<int>(std::clamp(14.0f * intensity * (dur_sec / 0.14f), 8.0f, 48.0f));
    for (int k = 0; k < n_stones; ++k) {
        const bool second_cluster = (rng.uniform01() > 0.56f);
        const float u_base = second_cluster ? rng.range(0.24f, 0.78f) : std::pow(rng.uniform01(), 1.5f) * 0.36f;
        const std::size_t pos = std::min<std::size_t>(
            len - 4, static_cast<std::size_t>(u_base * static_cast<float>(len)));
        const float stone_amp = amp * (0.32f + 0.68f * rng.fracture_amp(1.45f)) * (1.0f - 0.35f * u_base);
        const int bucket = static_cast<int>(rng.next_u64() % 3ULL);
        // Smooth Hertzian pebble impacts (NO needle-spike shocklets that sound like static pops!)
        if (bucket == 0) {
            dsp::add_hertz_contact_pulse(ex_c, pos, rng.range(0.65f, 1.30f), stone_amp, 0.10f, rng);
        } else if (bucket == 1) {
            dsp::add_hertz_contact_pulse(ex_p, pos, rng.range(0.35f, 0.75f), stone_amp * 0.88f, 0.10f, rng);
        } else {
            dsp::add_hertz_contact_pulse(ex_s, pos, rng.range(0.14f, 0.32f), stone_amp * 0.80f, 0.12f, rng);
        }
    }

    dsp::PinkNoise pink;
    dsp::BrownNoise low_bed;
    dsp::Biquad bed_lp, grit_air_bp;
    bed_lp.set_lowpass(240.0f, 0.75f);
    grit_air_bp.set_bandpass(rng.range(2600.0f, 4400.0f), 0.70f);

    for (std::size_t i = 0; i < len; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(len);
        const float grind_env = std::sin(dsp::kPi * std::min(1.0f, u * 1.8f)) * std::exp(-2.6f * u);
        const float p = pink.tick(rng);
        const float bed = (bed_lp.tick(low_bed.tick(rng)) * 0.18f + p * 0.18f + grit_air_bp.tick(p) * 0.22f) * grind_env * amp;
        const float stones = cobble_wg.tick(ex_c[i]) * 0.85f +
                             pebble_wg.tick(ex_p[i]) * 0.78f +
                             chip_wg.tick(ex_s[i]) * 0.56f;
        out[start_idx + i] += stones + bed;
    }
}

// 5) SNOW (natural frost snowpack): deep soft snow-cushion thud + gentle porous compression
void synth_snow_texture(std::vector<float>& out,
                        std::size_t start_idx,
                        float dur_sec,
                        float amp,
                        dsp::Rng& rng) {
    if (start_idx >= out.size() || dur_sec <= 0.005f) return;
    const std::size_t len = std::min<std::size_t>(
        out.size() - start_idx, static_cast<std::size_t>(dur_sec * dsp::kSampleRate));

    dsp::PinkNoise pink;
    dsp::BrownNoise pack_thud;
    dsp::Biquad body_bp, crisp_bp, pack_lp;
    pack_lp.set_lowpass(210.0f, 0.78f);

    const float f1_base = rng.range(420.0f, 640.0f);
    const float f2_base = rng.range(1650.0f, 2450.0f);

    for (std::size_t i = 0; i < len; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(len);
        const float env = std::sin(dsp::kPi * std::min(1.0f, std::pow(u, 0.52f))) * std::exp(-2.3f * u);

        if ((i & 31u) == 0u) {
            const float densify = 1.0f + 0.18f * (1.0f - std::exp(-4.0f * u));
            body_bp.set_bandpass(f1_base * densify, 0.85f);
            crisp_bp.set_bandpass(f2_base * densify, 0.82f);
        }

        const float p = pink.tick(rng);
        const float creak = body_bp.tick(p) * 0.62f + crisp_bp.tick(p) * 0.36f + p * 0.18f;
        const float thud = pack_lp.tick(pack_thud.tick(rng)) * std::exp(-7.5f * u) * 0.42f;
        out[start_idx + i] += amp * (env * creak + thud);
    }
}

// 6) WET MUD / CLAY (clay, silt): rich wet slap + smooth suction peel (zero radio resonance!)
void synth_wet_mud_texture(std::vector<float>& out,
                           std::size_t start_idx,
                           float dur_sec,
                           float amp,
                           dsp::Rng& rng) {
    if (start_idx >= out.size() || dur_sec <= 0.005f) return;
    const std::size_t len = std::min<std::size_t>(
        out.size() - start_idx, static_cast<std::size_t>(dur_sec * dsp::kSampleRate));

    dsp::PinkNoise pink;
    dsp::BrownNoise brown;
    dsp::Biquad slap_lp, mid_bp, peel_bp;
    slap_lp.set_lowpass(240.0f, 0.80f);
    mid_bp.set_bandpass(420.0f, 0.68f);

    for (std::size_t i = 0; i < len; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(len);
        const float slap_env = std::sin(dsp::kPi * std::min(1.0f, u * 4.2f)) * std::exp(-6.0f * u);
        const float peel_u = std::clamp((u - 0.24f) / 0.76f, 0.0f, 1.0f);
        const float peel_env = (u > 0.24f)
            ? (std::sin(dsp::kPi * std::pow(peel_u, 0.75f)) * std::exp(-2.4f * peel_u))
            : 0.0f;

        if ((i & 31u) == 0u) {
            peel_bp.set_bandpass(620.0f + 1250.0f * peel_u, 0.85f);
        }
        const float p = pink.tick(rng);
        const float wet = slap_lp.tick(brown.tick(rng) * 0.5f + p * 0.5f) * slap_env * 0.78f +
                          mid_bp.tick(p) * (slap_env * 0.55f + peel_env * 0.45f) +
                          peel_bp.tick(p) * peel_env * 0.48f;
        out[start_idx + i] += amp * wet;
    }

    const int n_bub = 4;
    for (int b = 0; b < n_bub; ++b) {
        const std::size_t pos = start_idx + static_cast<std::size_t>(
            rng.range(0.20f, 0.75f) * static_cast<float>(len));
        dsp::render_minnaert_bubble(out, pos, rng.range(1.4f, 4.2f), amp * rng.range(0.08f, 0.16f),
                                    0.06f, rng, 3.4f);
    }
}

// 7) FOLIAGE (broadleaf leaves & conifer needles): open natural leaf swish + soft twig flex
void synth_foliage_texture(std::vector<float>& out,
                           std::size_t start_idx,
                           float dur_sec,
                           float amp,
                           bool heavy_branch,
                           dsp::Rng& rng) {
    if (start_idx >= out.size() || dur_sec <= 0.005f) return;
    const std::size_t len = std::min<std::size_t>(
        out.size() - start_idx, static_cast<std::size_t>(dur_sec * dsp::kSampleRate));

    dsp::PinkNoise pink;
    dsp::BrownNoise branch_thud;
    dsp::Biquad low_lp, warm_bp, air_bp;
    low_lp.set_lowpass(240.0f, 0.72f);
    warm_bp.set_bandpass(rng.range(380.0f, 620.0f), 0.65f);
    air_bp.set_bandpass(rng.range(2800.0f, 4800.0f), 0.65f);
    dsp::AllpassDiffuser<128> canopy_scatter;
    canopy_scatter.configure(static_cast<std::size_t>(rng.range(29.0f, 73.0f)), 0.40f);

    for (std::size_t i = 0; i < len; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(len);
        const float env = std::sin(dsp::kPi * std::min(1.0f, std::pow(u, 0.55f))) * std::exp(-2.1f * u);
        const float p = pink.tick(rng);
        const float raw = low_lp.tick(branch_thud.tick(rng)) * 0.28f +
                          warm_bp.tick(p) * 0.48f +
                          p * 0.30f +
                          air_bp.tick(p) * 0.32f;
        out[start_idx + i] += amp * env * canopy_scatter.tick(raw);
    }

    const int twigs = heavy_branch ? 7 : 2;
    dsp::SolidBodyWaveguide twig_wg;
    twig_wg.configure(1.6f, 10.5f, 3400.0f, rng);
    std::vector<float> twig_exc(len, 0.0f);
    for (int t = 0; t < twigs; ++t) {
        const std::size_t pos = static_cast<std::size_t>(
            std::pow(rng.uniform01(), 1.2f) * static_cast<float>(len * 3 / 4));
        dsp::add_hertz_contact_pulse(twig_exc, pos, rng.range(0.35f, 0.80f),
                                     amp * rng.range(0.16f, 0.34f), 0.10f, rng);
    }
    for (std::size_t i = 0; i < len; ++i) {
        out[start_idx + i] += twig_wg.tick(twig_exc[i]) * 0.60f;
    }
}

AudioClip synthesize_material_variation(AcousticMaterial fam,
                                        MaterialSoundAction action,
                                        std::uint64_t seed) {
    dsp::Rng rng(seed);
    const bool right_foot = ((seed >> 7) & 1ULL) != 0ULL;

    // Hydrodynamic wading & liquid interaction for water_liquid:
    // Combines warm sweeping fluid slosh with diffused Van den Doel bubble ensembles (zero dry sine ringing!)
    if (fam == AcousticMaterial::water_liquid) {
        const bool big = (action == MaterialSoundAction::block_break ||
                          action == MaterialSoundAction::land_heavy ||
                          action == MaterialSoundAction::debris_cascade);
        const bool gentle = (action == MaterialSoundAction::footstep_sneak);
        const float dur = big ? 0.78f : (gentle ? 0.44f : 0.56f);
        std::vector<float> buf(static_cast<std::size_t>(dur * dsp::kSampleRate), 0.0f);

        dsp::PinkNoise pink;
        dsp::BrownNoise brown;
        dsp::Biquad swell_lp, slosh_bp, sheet_bp;
        swell_lp.set_lowpass(225.0f, 0.82f);
        const float f_base = rng.range(320.0f, 580.0f);
        slosh_bp.set_bandpass(f_base, 1.24f);
        sheet_bp.set_bandpass(rng.range(1350.0f, 2500.0f), 0.75f);

        for (std::size_t i = 0; i < buf.size(); ++i) {
            const float t = static_cast<float>(i) * dsp::kInvSampleRate;
            if ((i & 31u) == 0u) {
                slosh_bp.set_bandpass(f_base + 240.0f * std::exp(-7.5f * t), 1.24f);
            }
            const float slap  = std::sin(dsp::kPi * std::min(1.0f, t * 25.0f)) * std::exp(-7.5f * t);
            const float wake  = std::sin(dsp::kPi * std::min(1.0f, t * 8.0f)) * std::exp(-3.4f * t);
            const float p = pink.tick(rng);
            const float b = brown.tick(rng);
            buf[i] += swell_lp.tick(b) * (slap * (big ? 0.40f : 0.28f) + wake * 0.18f)
                    + slosh_bp.tick(p * 0.70f + b * 0.30f) * (slap * 0.48f + wake * 0.32f)
                    + sheet_bp.tick(p) * (slap * (gentle ? 0.14f : 0.28f) + wake * 0.18f);
        }

        // Underlying turbulent water sheet coupling
        dsp::render_turbulent_water_churn(
            buf, 0.008f, dur * 0.80f,
            gentle ? 5 : (big ? 12 : 8),
            gentle ? 6 : (big ? 16 : 10),
            gentle ? 240.0f : 210.0f, big ? 1240.0f : 1020.0f,
            gentle ? 0.11f : (big ? 0.18f : 0.14f),
            gentle ? 0.14f : 0.24f, rng);

        // 1) Deep entrained air pockets ("glug / blub") — diffused hydrodynamic bubble cavities
        dsp::render_liquid_bubble_stream(
            buf, 0.008f, big ? 0.26f : 0.15f,
            gentle ? 6 : (big ? 18 : 11),
            4.5f, big ? 13.0f : 9.5f, 1.45f,
            big ? 0.16f : 0.12f, 0.14f, 0.36f, rng, 0.56f);

        // 2) Dense mid-band sloshing & splashing bubble foam ("plish-plosh")
        dsp::render_liquid_bubble_stream(
            buf, 0.012f, dur * 0.68f,
            gentle ? 28 : (big ? 82 : 50),
            1.4f, 5.0f, 1.75f,
            big ? 0.11f : 0.095f, 0.20f, 0.50f, rng, 0.60f);

        // 3) Trailing droplets falling back onto the water surface
        dsp::render_liquid_bubble_stream(
            buf, 0.060f, dur * 0.82f,
            gentle ? 14 : (big ? 40 : 25),
            0.78f, 2.3f, 1.85f,
            0.075f, 0.22f, 0.52f, rng, 0.72f);

        dsp::finalize_mono_clip(buf, gentle ? 0.56f : (big ? 0.88f : 0.78f), 0.80f, 10.0f, 14500.0f);
        AudioClip clip;
        clip.samples = std::move(buf);
        clip.channels = 1;
        return clip;
    }

    float duration_sec = 0.30f;
    float target_peak = 0.80f;
    switch (action) {
        case MaterialSoundAction::footstep_sneak:  duration_sec = 0.25f; target_peak = 0.50f; break;
        case MaterialSoundAction::footstep_walk:   duration_sec = 0.31f; target_peak = 0.74f; break;
        case MaterialSoundAction::footstep_sprint: duration_sec = 0.35f; target_peak = 0.86f; break;
        case MaterialSoundAction::jump_takeoff:    duration_sec = 0.30f; target_peak = 0.78f; break;
        case MaterialSoundAction::land_light:      duration_sec = 0.38f; target_peak = 0.82f; break;
        case MaterialSoundAction::land_heavy:      duration_sec = 0.62f; target_peak = 0.93f; break;
        case MaterialSoundAction::dig_hit:         duration_sec = 0.38f; target_peak = 0.85f; break;
        case MaterialSoundAction::block_break:     duration_sec = 0.82f; target_peak = 0.94f; break;
        case MaterialSoundAction::block_place:     duration_sec = 0.34f; target_peak = 0.82f; break;
        case MaterialSoundAction::debris_cascade:  duration_sec = 1.15f; target_peak = 0.90f; break;
        default: break;
    }

    const std::size_t n_samples = static_cast<std::size_t>(duration_sec * dsp::kSampleRate);
    std::vector<float> out(n_samples, 0.0f);

    // Physical hardness [0..1] governs boot-sole transient snap vs soft ground cushion
    float hardness = 0.5f;
    switch (fam) {
        case AcousticMaterial::turf:          hardness = 0.22f; break;
        case AcousticMaterial::soil:          hardness = 0.34f; break;
        case AcousticMaterial::sand:          hardness = 0.18f; break;
        case AcousticMaterial::gravel:        hardness = 0.58f; break;
        case AcousticMaterial::stone:         hardness = 0.88f; break;
        case AcousticMaterial::slate_ceramic: hardness = 0.92f; break;
        case AcousticMaterial::wet_mud:       hardness = 0.16f; break;
        case AcousticMaterial::wood_bark:     hardness = 0.62f; break;
        case AcousticMaterial::wood_timber:   hardness = 0.74f; break;
        case AcousticMaterial::foliage:       hardness = 0.15f; break;
        case AcousticMaterial::snow:          hardness = 0.20f; break;
        case AcousticMaterial::ice:           hardness = 0.93f; break;
        case AcousticMaterial::glass_lamp:    hardness = 0.96f; break;
        default: break;
    }

    // Helper lambda to layer surface granular/porous material response over an event window
    auto add_material_surface = [&](std::size_t t_start, float dur, float gain, float intensity, bool fracture_mode) {
        switch (fam) {
            case AcousticMaterial::turf:
                synth_turf_texture(out, t_start, dur, gain, fracture_mode, rng);
                break;
            case AcousticMaterial::soil:
                synth_soil_texture(out, t_start, dur, gain, rng);
                break;
            case AcousticMaterial::sand:
                synth_sand_texture(out, t_start, dur, gain, rng);
                break;
            case AcousticMaterial::gravel:
                synth_gravel_texture(out, t_start, dur, gain, intensity, rng);
                break;
            case AcousticMaterial::snow:
                synth_snow_texture(out, t_start, dur, gain, rng);
                break;
            case AcousticMaterial::wet_mud:
                synth_wet_mud_texture(out, t_start, dur, gain, rng);
                break;
            case AcousticMaterial::foliage:
                synth_foliage_texture(out, t_start, dur, gain, fracture_mode, rng);
                break;
            case AcousticMaterial::stone:
            case AcousticMaterial::slate_ceramic: {
                // Full-bodied rock slab + smooth mineral scuff (zero vinyl/static clicks on steps!)
                dsp::SolidBodyWaveguide slab_wg;
                const bool is_slate = (fam == AcousticMaterial::slate_ceramic);
                slab_wg.configure(is_slate ? 2.1f : 2.9f,
                                  fracture_mode ? (is_slate ? 30.0f : 22.0f) : (is_slate ? 16.0f : 12.0f),
                                  is_slate ? 6400.0f : 5000.0f, rng);
                dsp::ModalBank slab_modes;
                const float f_slab = is_slate ? rng.range(310.0f, 440.0f) : rng.range(220.0f, 330.0f);
                slab_modes.add_mode(f_slab, 0.016f, 0.34f);
                slab_modes.add_mode(f_slab * 1.68f, 0.012f, 0.24f);

                const std::size_t slen = std::min<std::size_t>(
                    out.size() - std::min(out.size(), t_start),
                    static_cast<std::size_t>(dur * dsp::kSampleRate));
                std::vector<float> exc(slen, 0.0f);
                dsp::add_hertz_contact_pulse(exc, 0, is_slate ? 0.44f : 0.56f, gain * 0.86f, 0.24f, rng);

                if (fracture_mode) {
                    for (int g = 0; g < 16; ++g) {
                        const std::size_t gp = static_cast<std::size_t>(
                            std::pow(rng.uniform01(), 1.4f) * static_cast<float>(slen * 3 / 4));
                        dsp::add_hertz_contact_pulse(exc, gp, rng.range(0.22f, 0.52f),
                                                     gain * rng.range(0.18f, 0.42f), 0.15f, rng);
                    }
                }

                dsp::VelvetCrackle rock_grit;
                dsp::Biquad grit_bp;
                grit_bp.set_bandpass(rng.range(2200.0f, 3800.0f), 0.78f);
                for (std::size_t i = 0; i < slen; ++i) {
                    const float u = static_cast<float>(i) / static_cast<float>(slen);
                    const float sc_env = std::sin(dsp::kPi * std::min(1.0f, u * 2.6f)) * std::exp(-3.4f * u);
                    const float scuff = grit_bp.tick(rock_grit.tick(rng, 2400.0f + 4000.0f * sc_env)) *
                                        sc_env * 0.24f * gain;
                    out[t_start + i] += slab_wg.tick(exc[i]) * 0.78f + slab_modes.tick(exc[i]) * 0.32f + scuff;
                }
                break;
            }
            case AcousticMaterial::wood_timber:
            case AcousticMaterial::wood_bark: {
                const bool bark = (fam == AcousticMaterial::wood_bark);
                dsp::SolidBodyWaveguide plank_wg;
                plank_wg.configure(bark ? 3.2f : 2.6f,
                                   bark ? 22.0f : 34.0f,
                                   bark ? 4800.0f : 5600.0f, rng);
                dsp::ModalBank wood_modes;
                const float f0 = (bark ? rng.range(135.0f, 185.0f) : rng.range(165.0f, 235.0f)) *
                                 (right_foot ? 1.03f : 0.97f);
                wood_modes.add_mode(f0, bark ? 0.022f : 0.032f, 0.34f);
                wood_modes.add_mode(f0 * rng.range(1.62f, 1.88f), bark ? 0.016f : 0.024f, 0.28f);
                wood_modes.add_mode(f0 * rng.range(2.60f, 3.10f), 0.012f, 0.20f);

                const std::size_t wlen = std::min<std::size_t>(
                    out.size() - std::min(out.size(), t_start),
                    static_cast<std::size_t>(dur * dsp::kSampleRate));
                std::vector<float> exc(wlen, 0.0f);
                dsp::add_hertz_contact_pulse(exc, 0, bark ? 0.72f : 0.52f, gain * 0.88f, 0.22f, rng);

                if (fracture_mode) {
                    for (int f = 0; f < 18; ++f) {
                        const std::size_t fp = static_cast<std::size_t>(
                            std::pow(rng.uniform01(), 1.05f) * static_cast<float>(wlen * 3 / 4));
                        dsp::add_hertz_contact_pulse(exc, fp, rng.range(0.24f, 0.65f),
                                                     gain * rng.range(0.22f, 0.52f), 0.16f, rng);
                    }
                }

                dsp::VelvetCrackle splinter_crackle;
                dsp::Biquad splinter_bp;
                splinter_bp.set_bandpass(bark ? rng.range(2100.0f, 3400.0f) : rng.range(2400.0f, 4000.0f), 0.75f);

                for (std::size_t i = 0; i < wlen; ++i) {
                    const float u = static_cast<float>(i) / static_cast<float>(wlen);
                    const float sp_env = std::sin(dsp::kPi * std::min(1.0f, u * 2.8f)) * std::exp(-3.4f * u);
                    const float crisp = splinter_bp.tick(splinter_crackle.tick(rng, 2600.0f)) *
                                        sp_env * (fracture_mode ? 0.45f : (bark ? 0.28f : 0.22f)) * gain;
                    out[t_start + i] += plank_wg.tick(exc[i]) * 0.78f + wood_modes.tick(exc[i]) * 0.30f + crisp;
                }
                break;
            }
            case AcousticMaterial::ice: {
                // Clean solid glacial/lake ice: firm solid tap & smooth crystalline glide
                dsp::SolidBodyWaveguide ice_wg;
                ice_wg.configure(1.85f, fracture_mode ? 28.0f : 17.0f, 6800.0f, rng);
                dsp::ModalBank ice_modes;
                const float f_ice = rng.range(280.0f, 420.0f);
                ice_modes.add_mode(f_ice, 0.018f, 0.32f);
                ice_modes.add_mode(f_ice * 1.92f, 0.013f, 0.22f);

                const std::size_t ilen = std::min<std::size_t>(
                    out.size() - std::min(out.size(), t_start),
                    static_cast<std::size_t>(dur * dsp::kSampleRate));
                std::vector<float> exc(ilen, 0.0f);
                dsp::add_hertz_contact_pulse(exc, 0, 0.38f, gain * 0.88f, 0.22f, rng);

                if (fracture_mode) {
                    for (int c = 0; c < 14; ++c) {
                        const std::size_t cp = static_cast<std::size_t>(
                            std::pow(rng.uniform01(), 1.25f) * static_cast<float>(ilen * 3 / 4));
                        dsp::add_hertz_contact_pulse(exc, cp, rng.range(0.18f, 0.42f),
                                                     gain * rng.range(0.20f, 0.48f), 0.14f, rng);
                    }
                }

                dsp::VelvetCrackle frost_crackle;
                dsp::Biquad frost_bp, sheen_bp;
                frost_bp.set_bandpass(rng.range(2600.0f, 4200.0f), 0.75f);
                sheen_bp.set_bandpass(rng.range(4800.0f, 7200.0f), 0.72f);
                for (std::size_t i = 0; i < ilen; ++i) {
                    const float u = static_cast<float>(i) / static_cast<float>(ilen);
                    const float scrape_env = std::sin(dsp::kPi * std::min(1.0f, u * 2.6f)) * std::exp(-3.2f * u);
                    const float cr = frost_crackle.tick(rng, 5200.0f);
                    const float frost = (frost_bp.tick(cr) * 0.30f + sheen_bp.tick(cr) * 0.32f) * scrape_env * gain;
                    out[t_start + i] += ice_wg.tick(exc[i]) * 0.76f + ice_modes.tick(exc[i]) * 0.24f + frost;
                }
                break;
            }
            case AcousticMaterial::glass_lamp: {
                // Thick structural glass block: tight solid tap on step/place, crisp shatter on break!
                dsp::SolidBodyWaveguide glass_wg;
                glass_wg.configure(1.35f, fracture_mode ? 42.0f : 24.0f, 8800.0f, rng);
                dsp::ModalBank glass_modes;
                const float f0 = rng.range(920.0f, 1340.0f);
                glass_modes.add_mode(f0, fracture_mode ? 0.055f : 0.032f, 0.44f);
                glass_modes.add_mode(f0 * 1.74f, fracture_mode ? 0.038f : 0.022f, 0.32f);
                glass_modes.add_mode(f0 * 2.89f, 0.018f, 0.22f);

                const std::size_t glen = std::min<std::size_t>(
                    out.size() - std::min(out.size(), t_start),
                    static_cast<std::size_t>(dur * dsp::kSampleRate));
                std::vector<float> exc(glen, 0.0f);
                dsp::add_hertz_contact_pulse(exc, 0, 0.36f, gain * 0.90f, 0.45f, rng);
                if (fracture_mode) {
                    for (int c = 0; c < 18; ++c) {
                        const std::size_t cp = static_cast<std::size_t>(
                            std::pow(rng.uniform01(), 1.4f) * static_cast<float>(glen / 2));
                        dsp::add_friedlander_shocklet(exc, cp, rng.range(0.05f, 0.18f),
                                                      gain * rng.range(0.25f, 0.65f), rng, 0.35f);
                    }
                }
                for (std::size_t i = 0; i < glen; ++i) {
                    out[t_start + i] += glass_wg.tick(exc[i]) * 0.72f + glass_modes.tick(exc[i]) * 0.38f;
                }
                break;
            }
            default: break;
        }
    };

    if (action == MaterialSoundAction::footstep_walk ||
        action == MaterialSoundAction::footstep_sprint ||
        action == MaterialSoundAction::footstep_sneak) {
        const bool sprint = (action == MaterialSoundAction::footstep_sprint);
        const bool sneak  = (action == MaterialSoundAction::footstep_sneak);
        const float w_gain = sprint ? 1.22f : (sneak ? 0.48f : 0.88f);

        const std::size_t t_heel = static_cast<std::size_t>(rng.range(0.0015f, 0.0040f) * dsp::kSampleRate);
        const float roll_sec = sprint ? rng.range(0.024f, 0.040f)
                             : sneak  ? rng.range(0.052f, 0.082f)
                                      : rng.range(0.036f, 0.060f);
        const std::size_t t_toe = t_heel + static_cast<std::size_t>(roll_sec * dsp::kSampleRate);

        // 1) Authentic footwear heel/sole thud + subtle leather/trouser foley
        dsp::add_footwear_foley_base(out, t_heel, t_toe, w_gain, hardness, right_foot, rng);

        // 2) Heel strike + weight roll + toe push-off on the specific ground material
        const float heel_dur = sprint ? rng.range(0.065f, 0.095f) : rng.range(0.075f, 0.115f);
        const float toe_dur  = sprint ? rng.range(0.075f, 0.115f) : rng.range(0.065f, 0.105f);
        add_material_surface(t_heel, heel_dur, w_gain * 0.88f, sprint ? 1.15f : 0.75f, false);
        add_material_surface(t_toe,  toe_dur,  w_gain * 0.62f, sprint ? 1.25f : 0.65f, false);

        // Sprint kicks loose 1..3 realistic small pebbles/twigs/ice chips
        if (sprint && (fam == AcousticMaterial::gravel || fam == AcousticMaterial::stone ||
                       fam == AcousticMaterial::ice || fam == AcousticMaterial::wood_bark)) {
            add_physical_debris_piece(
                out, t_toe + static_cast<std::size_t>(0.028f * dsp::kSampleRate),
                0.26f, fam, rng.range(0.45f, 0.75f), rng);
        }
    } else if (action == MaterialSoundAction::jump_takeoff) {
        const std::size_t t0 = static_cast<std::size_t>(0.002f * dsp::kSampleRate);
        const std::size_t t1 = static_cast<std::size_t>(rng.range(0.020f, 0.036f) * dsp::kSampleRate);
        dsp::add_footwear_foley_base(out, t0, t1, 1.05f, hardness, right_foot, rng);
        add_material_surface(t0, 0.065f, 0.72f, 0.85f, false);
        add_material_surface(t1, 0.110f, 1.02f, 1.15f, false);
    } else if (action == MaterialSoundAction::land_light || action == MaterialSoundAction::land_heavy) {
        const bool heavy = (action == MaterialSoundAction::land_heavy);
        const float g = heavy ? 1.38f : 0.94f;
        const std::size_t b1 = static_cast<std::size_t>(0.002f * dsp::kSampleRate);
        const std::size_t b2 = static_cast<std::size_t>(rng.range(0.018f, 0.042f) * dsp::kSampleRate);
        dsp::add_footwear_foley_base(out, b1, b1 + 700, g, hardness, false, rng);
        dsp::add_footwear_foley_base(out, b2, b2 + 800, g * 0.88f, hardness, true, rng);
        add_material_surface(b1, heavy ? 0.16f : 0.11f, g * 0.95f, heavy ? 1.35f : 0.90f, heavy);
        add_material_surface(b2, heavy ? 0.20f : 0.12f, g * 0.82f, heavy ? 1.20f : 0.80f, false);

        if (heavy) {
            // Short damped ground-compression punch (decays in 35 ms — punchy weight, zero boom!)
            dsp::BrownNoise earth;
            dsp::Biquad punch_lp;
            punch_lp.set_lowpass(105.0f, 0.95f);
            for (std::size_t i = 0; i < std::min<std::size_t>(n_samples, 4800); ++i) {
                const float t = static_cast<float>(i) * dsp::kInvSampleRate;
                out[i] += punch_lp.tick(earth.tick(rng)) * std::exp(-34.0f * t) * 0.75f;
            }
            for (int d = 0; d < 3; ++d) {
                add_physical_debris_piece(
                    out, b2 + static_cast<std::size_t>(rng.range(0.02f, 0.09f) * dsp::kSampleRate),
                    0.28f, fam, rng.range(0.5f, 0.9f), rng);
            }
        }
    } else if (action == MaterialSoundAction::dig_hit) {
        // Tool/hand strike: crisp mineral/crystal snap on hard blocks, damped thud on soft soils!
        const std::size_t t0 = static_cast<std::size_t>(0.0015f * dsp::kSampleRate);
        if (hardness > 0.50f) {
            dsp::add_friedlander_shocklet(out, t0, std::clamp(0.55f - 0.42f * hardness, 0.08f, 0.45f),
                                          0.62f, rng, 0.40f);
        } else {
            // Soft shovel/hand thud into earth, turf, sand, mud, or snow
            float ph = 0.0f;
            for (std::size_t k = 0; k < 1400 && (t0 + k) < n_samples; ++k) {
                const float t = static_cast<float>(k) * dsp::kInvSampleRate;
                ph += dsp::kTwoPi * (92.0f + 55.0f * std::exp(-180.0f * t)) * dsp::kInvSampleRate;
                out[t0 + k] += 0.32f * std::exp(-95.0f * t) * std::sin(ph);
            }
        }
        add_material_surface(t0, rng.range(0.105f, 0.155f), 1.18f, 1.20f, true);
        if (hardness > 0.45f) {
            const int chips = (fam == AcousticMaterial::glass_lamp || fam == AcousticMaterial::ice) ? 2 : 1;
            for (int c = 0; c < chips; ++c) {
                add_physical_debris_piece(
                    out, t0 + static_cast<std::size_t>(rng.range(0.022f, 0.068f) * dsp::kSampleRate),
                    0.30f, fam, rng.range(0.45f, 0.80f), rng);
            }
        }
    } else if (action == MaterialSoundAction::block_break) {
        // Authentic multi-stage structural fracture:
        //   1) Pre-split tension crackle (0..22 ms)
        //   2) Core structural cleavage / burst (22..45 ms)
        //   3) Cascading tumbling chunks, splinters, clods, or glass shards!
        const std::size_t t_core = static_cast<std::size_t>(rng.range(0.018f, 0.032f) * dsp::kSampleRate);
        for (int p = 0; p < 5; ++p) {
            const std::size_t tp = static_cast<std::size_t>(
                (0.0015f + (static_cast<float>(p) / 5.0f) * 0.018f) * dsp::kSampleRate);
            dsp::add_friedlander_shocklet(out, tp, rng.range(0.12f, 0.42f), 0.22f + 0.07f * float(p), rng, 0.35f);
        }

        // Heavy core split impact
        dsp::add_friedlander_shocklet(out, t_core, std::clamp(1.4f - 1.0f * hardness, 0.18f, 1.4f),
                                      0.95f, rng, 0.45f);
        add_material_surface(0, rng.range(0.28f, 0.42f), 1.25f, 1.45f, true);

        // Low-mid structural mass collapse punch (omitted for brittle glass/ice so shards sparkle cleanly!)
        if (fam != AcousticMaterial::glass_lamp && fam != AcousticMaterial::ice) {
            dsp::BrownNoise mass_brown;
            dsp::Biquad mass_lp;
            mass_lp.set_lowpass(165.0f, 0.85f);
            for (std::size_t i = t_core; i < std::min<std::size_t>(n_samples, t_core + 7200); ++i) {
                const float t = static_cast<float>(i - t_core) * dsp::kInvSampleRate;
                out[i] += mass_lp.tick(mass_brown.tick(rng)) * std::exp(-22.0f * t) * 0.24f;
            }
        }

        // Cascading physical fragments
        const int n_pieces = (fam == AcousticMaterial::glass_lamp) ? 18
                           : (fam == AcousticMaterial::ice || fam == AcousticMaterial::slate_ceramic) ? 11
                           : (fam == AcousticMaterial::sand || fam == AcousticMaterial::snow) ? 3 : 8;
        for (int sh = 0; sh < n_pieces; ++sh) {
            const float u = std::pow(rng.uniform01(), 1.35f);
            const std::size_t sh_pos = t_core + static_cast<std::size_t>(u * 0.24f * dsp::kSampleRate);
            const float sz = (sh < 2) ? rng.range(1.05f, 1.55f) : rng.range(0.38f, 0.95f);
            add_physical_debris_piece(out, sh_pos, rng.range(0.20f, 0.46f), fam, sz, rng);
        }
    } else if (action == MaterialSoundAction::block_place) {
        // Crisp, solid, tactile masonry/carpentry placement:
        // brief air-displacement puff -> firm damped seating thud -> micro-settle lock!
        const std::size_t t_seat = static_cast<std::size_t>(rng.range(0.010f, 0.018f) * dsp::kSampleRate);
        const std::size_t t_lock = t_seat + static_cast<std::size_t>(rng.range(0.016f, 0.030f) * dsp::kSampleRate);

        dsp::PinkNoise air_pink;
        dsp::Biquad air_bp;
        air_bp.set_bandpass(rng.range(380.0f, 680.0f), 1.1f);
        for (std::size_t i = 0; i < std::min<std::size_t>(n_samples, t_seat + 360); ++i) {
            const float u = static_cast<float>(i) / static_cast<float>(t_seat + 360);
            out[i] += 0.16f * std::sin(dsp::kPi * u) * air_bp.tick(air_pink.tick(rng));
        }

        // Solid seating thump
        const float f_thud = 72.0f + 52.0f * hardness;
        float ph = 0.0f;
        for (std::size_t k = 0; k < 2200 && (t_seat + k) < n_samples; ++k) {
            const float t = static_cast<float>(k) * dsp::kInvSampleRate;
            ph += dsp::kTwoPi * (f_thud * (1.0f + 0.45f * std::exp(-180.0f * t))) * dsp::kInvSampleRate;
            out[t_seat + k] += 0.48f * std::exp(-72.0f * t) * std::sin(ph);
        }
        dsp::add_friedlander_shocklet(out, t_seat, std::clamp(1.1f - 0.8f * hardness, 0.18f, 1.1f),
                                      0.55f, rng, 0.40f);
        add_material_surface(t_seat, 0.095f, 0.92f, 0.85f, false);
        add_material_surface(t_lock, 0.060f, 0.42f, 0.55f, false);
    } else if (action == MaterialSoundAction::debris_cascade) {
        // Heavy R2..R10 brush excavation / rockslide avalanche!
        dsp::BrownNoise earth_rumble;
        dsp::Biquad rumble_lp;
        rumble_lp.set_lowpass(128.0f, 0.88f);
        for (std::size_t i = 0; i < n_samples; ++i) {
            const float u = static_cast<float>(i) / static_cast<float>(n_samples);
            const float env = std::sin(dsp::kPi * std::min(1.0f, u * 4.8f)) * std::exp(-2.8f * u);
            out[i] += 0.68f * env * rumble_lp.tick(earth_rumble.tick(rng));
        }
        add_material_surface(0, duration_sec * 0.88f, 1.15f, 1.55f, true);
        for (int k = 0; k < 16; ++k) {
            const std::size_t pos = static_cast<std::size_t>(
                std::pow(rng.uniform01(), 1.25f) * duration_sec * 0.68f * dsp::kSampleRate);
            add_physical_debris_piece(out, pos, rng.range(0.22f, 0.52f), fam, rng.range(0.65f, 1.75f), rng);
        }
    }

    // Open full-bandwidth studio air ceiling (NO 3..4 kHz radio filter!)
    float studio_mic_lp = 15500.0f;
    switch (fam) {
        case AcousticMaterial::wet_mud:       studio_mic_lp = 12500.0f; break;
        case AcousticMaterial::soil:          studio_mic_lp = 13500.0f; break;
        case AcousticMaterial::turf:          studio_mic_lp = 14500.0f; break;
        case AcousticMaterial::snow:          studio_mic_lp = 14500.0f; break;
        case AcousticMaterial::sand:          studio_mic_lp = 14500.0f; break;
        case AcousticMaterial::foliage:       studio_mic_lp = 15000.0f; break;
        case AcousticMaterial::wood_bark:     studio_mic_lp = 15000.0f; break;
        case AcousticMaterial::wood_timber:   studio_mic_lp = 15500.0f; break;
        case AcousticMaterial::gravel:        studio_mic_lp = 16000.0f; break;
        case AcousticMaterial::stone:         studio_mic_lp = 16500.0f; break;
        case AcousticMaterial::slate_ceramic: studio_mic_lp = 17000.0f; break;
        case AcousticMaterial::ice:           studio_mic_lp = 17500.0f; break;
        case AcousticMaterial::glass_lamp:    studio_mic_lp = 18500.0f; break;
        default: break;
    }

    dsp::finalize_mono_clip(out, target_peak, 0.35f, 5.0f, studio_mic_lp);
    AudioClip clip;
    clip.samples = std::move(out);
    clip.channels = 1;
    return clip;
}

} // namespace
