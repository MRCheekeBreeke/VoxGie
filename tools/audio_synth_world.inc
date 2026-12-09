// Included inside src/audio.cpp — studio Foley hydrodynamic water synthesis, 6-DOF
// structural fracture & rock/timber collapse acoustics, noble tactile mechanical/wood UI,
// and organic real-time procedural woodland/night/cavern ambience (48 kHz stereo).

namespace {

AudioClip synthesize_effect_variation(WorldSoundEffect eff, std::uint64_t seed) {
    dsp::Rng rng(seed);

    auto make_clip = [](std::vector<float>&& s, float peak = 0.85f, float fi_ms = 0.35f, float fo_ms = 5.0f, float lp_hz = 16000.0f) {
        dsp::finalize_mono_clip(s, peak, fi_ms, fo_ms, lp_hz);
        AudioClip c;
        c.samples = std::move(s);
        c.channels = 1;
        return c;
    };

    switch (eff) {
        case WorldSoundEffect::water_enter_small:
        case WorldSoundEffect::water_enter_medium:
        case WorldSoundEffect::water_enter_heavy: {
            // Authentic studio-Foley 3-stage hydrodynamic plunge & splash (zero synthetic sine-bubble ringing!):
            //   1) Heavy fluid mass displacement & rising liquid crown sheet
            //   2) Deep submerged cavity collapse ("KRR-SHH / WOOOSH-SLOSH")
            //   3) Turbulent multi-wavelet surface wash & natural spray shower settling onto the lake!
            const bool heavy = (eff == WorldSoundEffect::water_enter_heavy);
            const bool med   = (eff == WorldSoundEffect::water_enter_medium);
            const float dur  = heavy ? 1.35f : (med ? 0.92f : 0.58f);
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);

            dsp::PinkNoise pink;
            dsp::BrownNoise brown;
            dsp::Biquad plunge_lp, crown_bp, wash_bp, spray_bp;
            plunge_lp.set_lowpass(heavy ? 175.0f : 220.0f, 0.84f);
            crown_bp.set_bandpass(heavy ? 360.0f : 520.0f, 1.35f);
            wash_bp.set_bandpass(rng.range(780.0f, 1280.0f), 0.95f);
            spray_bp.set_bandpass(rng.range(1850.0f, 3200.0f), 0.72f);

            const float cav_delay = heavy ? rng.range(0.052f, 0.082f) : (med ? rng.range(0.034f, 0.054f) : 0.020f);

            for (std::size_t i = 0; i < n; ++i) {
                const float t = static_cast<float>(i) * dsp::kInvSampleRate;
                if ((i & 31u) == 0u) {
                    const float sweep_f = (heavy ? 320.0f : 460.0f) + 340.0f * std::exp(-6.5f * t);
                    crown_bp.set_bandpass(sweep_f, 1.28f);
                }
                const float crown_env = std::sin(dsp::kPi * std::min(1.0f, t * 26.0f)) * std::exp(-6.8f * t);
                float cav_env = 0.0f;
                if (t >= cav_delay) {
                    const float tc = t - cav_delay;
                    cav_env = std::sin(dsp::kPi * std::min(1.0f, tc * 12.0f)) * std::exp(-(heavy ? 2.8f : 4.6f) * tc);
                }
                const float spray_env = std::sin(dsp::kPi * std::min(1.0f, t * 4.2f)) * std::exp(-(heavy ? 1.9f : 3.0f) * t);
                const float p = pink.tick(rng);
                const float b = brown.tick(rng);
                out[i] += plunge_lp.tick(b) * (crown_env * 0.42f + cav_env * (heavy ? 0.88f : (med ? 0.58f : 0.36f)))
                        + crown_bp.tick(p * 0.68f + b * 0.32f) * (crown_env * 0.66f + cav_env * 0.62f + spray_env * 0.24f)
                        + wash_bp.tick(p) * (crown_env * 0.46f + cav_env * 0.38f + spray_env * 0.34f)
                        + spray_bp.tick(p) * (crown_env * 0.36f + spray_env * (heavy ? 0.38f : 0.28f));
            }

            // Underlying turbulent fluid mass displacement
            dsp::render_turbulent_water_churn(
                out, 0.004f, heavy ? 0.46f : (med ? 0.32f : 0.20f),
                heavy ? 10 : (med ? 7 : 5),
                heavy ? 10 : (med ? 6 : 4),
                heavy ? 165.0f : 220.0f, heavy ? 640.0f : 780.0f,
                heavy ? 0.20f : (med ? 0.15f : 0.12f),
                heavy ? 0.32f : 0.24f, rng);

            // Stage 1: Initial surface-break splash foam bubbles
            dsp::render_liquid_bubble_stream(
                out, 0.004f, cav_delay + 0.05f,
                heavy ? 28 : (med ? 18 : 12),
                1.2f, 5.2f, 1.65f,
                heavy ? 0.115f : 0.092f, 0.18f, 0.46f, rng, 0.54f);

            // Stage 2: Deep cavity pinch-off (big resonant air pockets rising & glugging to the surface!)
            dsp::render_liquid_bubble_stream(
                out, cav_delay, heavy ? 0.34f : (med ? 0.22f : 0.14f),
                heavy ? 28 : (med ? 18 : 10),
                heavy ? 6.0f : 4.2f, heavy ? 18.0f : (med ? 13.0f : 9.2f), 1.38f,
                heavy ? 0.19f : (med ? 0.15f : 0.12f), 0.14f, 0.38f, rng, 0.58f);

            // Stage 3: Dense turbulent bubble churn & cascading droplet shower raining back onto the pool!
            dsp::render_liquid_bubble_stream(
                out, cav_delay + 0.02f, dur * 0.65f,
                heavy ? 105 : (med ? 68 : 42),
                1.3f, 5.4f, 1.72f,
                heavy ? 0.105f : (med ? 0.088f : 0.074f), 0.20f, 0.50f, rng, 0.60f);

            dsp::render_liquid_bubble_stream(
                out, cav_delay + 0.08f, dur - cav_delay - 0.10f,
                heavy ? 64 : (med ? 42 : 24),
                0.76f, 2.4f, 1.85f,
                heavy ? 0.082f : 0.068f, 0.24f, 0.54f, rng, 0.72f);

            return make_clip(std::move(out), heavy ? 0.92f : (med ? 0.84f : 0.74f), 0.6f, 12.0f, 14500.0f);
        }

        case WorldSoundEffect::water_exit: {
            // Rising out of water: heavy water sheet sheeting off body + diffused runoff bubbles & droplets!
            const float dur = 0.88f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            dsp::PinkNoise pink;
            dsp::BrownNoise brown;
            dsp::Biquad surge_lp, sheet_bp, pour_hi;
            surge_lp.set_lowpass(230.0f, 0.82f);
            sheet_bp.set_bandpass(rng.range(420.0f, 720.0f), 1.15f);
            pour_hi.set_bandpass(rng.range(1350.0f, 2450.0f), 0.78f);

            for (std::size_t i = 0; i < n; ++i) {
                const float t = static_cast<float>(i) * dsp::kInvSampleRate;
                if ((i & 31u) == 0u) {
                    sheet_bp.set_bandpass(680.0f - 240.0f * std::min(1.0f, t * 1.4f), 1.15f);
                }
                const float surge = std::sin(dsp::kPi * std::min(1.0f, t * 5.8f)) * std::exp(-3.2f * t);
                const float drain = std::sin(dsp::kPi * std::min(1.0f, t * 3.4f)) * std::exp(-2.0f * t);
                const float p = pink.tick(rng);
                out[i] += surge_lp.tick(brown.tick(rng)) * surge * 0.38f
                        + sheet_bp.tick(p) * (surge * 0.42f + drain * 0.28f)
                        + pour_hi.tick(p) * drain * 0.24f;
            }

            dsp::render_turbulent_water_churn(
                out, 0.01f, dur - 0.08f, 10, 14, 280.0f, 1200.0f, 0.13f, 0.22f, rng);
            // Initial lift-out slosh bubbles
            dsp::render_liquid_bubble_stream(
                out, 0.01f, 0.30f, 34, 2.0f, 7.2f, 1.60f, 0.115f, 0.18f, 0.46f, rng, 0.58f);
            // Cascading runoff droplets hitting the pool surface!
            dsp::render_liquid_bubble_stream(
                out, 0.06f, dur - 0.12f, 70, 0.78f, 3.2f, 1.85f, 0.085f, 0.24f, 0.56f, rng, 0.74f);

            return make_clip(std::move(out), 0.78f, 0.8f, 12.0f, 14500.0f);
        }

        case WorldSoundEffect::water_swim_surface:
        case WorldSoundEffect::water_swim_underwater: {
            // Smooth hydrodynamic arm pull & water displacement wake + organic entrained stroke bubbles:
            const bool uw = (eff == WorldSoundEffect::water_swim_underwater);
            const float dur = 0.62f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            dsp::BrownNoise brown;
            dsp::PinkNoise pink;
            dsp::Biquad mass_lp, wake_bp, fold_bp, sheet_bp;
            mass_lp.set_lowpass(uw ? 155.0f : 235.0f, 0.84f);
            sheet_bp.set_bandpass(1550.0f, 0.75f);

            for (std::size_t i = 0; i < n; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(n);
                const float pull_env = std::sin(dsp::kPi * std::min(1.0f, std::pow(u, 0.58f))) * std::exp(-2.15f * u);
                if ((i & 31u) == 0u) {
                    const float cf = uw ? (125.0f + 155.0f * pull_env)
                                        : (260.0f + 390.0f * pull_env);
                    wake_bp.set_bandpass(cf, 1.35f);
                    fold_bp.set_bandpass(cf * 2.05f, 1.05f);
                }
                const float b = brown.tick(rng);
                const float p = pink.tick(rng);
                out[i] += mass_lp.tick(b) * pull_env * (uw ? 0.60f : 0.36f)
                        + wake_bp.tick(p * 0.65f + b * 0.35f) * pull_env * (uw ? 0.48f : 0.46f)
                        + fold_bp.tick(p) * pull_env * (uw ? 0.18f : 0.28f)
                        + (uw ? 0.0f : sheet_bp.tick(p) * pull_env * 0.22f);
            }

            if (uw) {
                dsp::render_turbulent_water_churn(
                    out, 0.03f, 0.46f, 5, 2, 130.0f, 360.0f, 0.14f, 0.0f, rng);
                dsp::render_liquid_bubble_stream(
                    out, 0.025f, 0.44f, 28, 3.8f, 14.0f, 1.45f, 0.14f, 0.08f, 0.24f, rng, 0.56f);
            } else {
                dsp::render_turbulent_water_churn(
                    out, 0.02f, 0.50f, 7, 8, 240.0f, 940.0f, 0.13f, 0.20f, rng);
                dsp::render_liquid_bubble_stream(
                    out, 0.015f, 0.26f, 16, 3.8f, 10.0f, 1.50f, 0.12f, 0.16f, 0.38f, rng, 0.54f);
                dsp::render_liquid_bubble_stream(
                    out, 0.030f, 0.48f, 56, 0.92f, 4.2f, 1.80f, 0.090f, 0.20f, 0.50f, rng, 0.60f);
            }
            return make_clip(std::move(out), uw ? 0.72f : 0.78f, 3.0f, 14.0f, uw ? 1800.0f : 14500.0f);
        }

        case WorldSoundEffect::water_submerge:
        case WorldSoundEffect::water_emerge: {
            const bool sub = (eff == WorldSoundEffect::water_submerge);
            const float dur = 0.76f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            dsp::BrownNoise brown;
            dsp::PinkNoise pink;
            dsp::Biquad ear_lp, rush_bp;

            for (std::size_t i = 0; i < n; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(n);
                if ((i & 31u) == 0u) {
                    const float cf = sub ? (3200.0f * std::exp(-4.2f * u) + 150.0f)
                                         : (160.0f + 3400.0f * std::pow(u, 1.45f));
                    ear_lp.set_lowpass(cf, 0.85f);
                    rush_bp.set_bandpass(std::clamp(cf * 0.42f, 140.0f, 1200.0f), 1.35f);
                }
                const float env = std::sin(dsp::kPi * std::min(1.0f, std::pow(u, 0.55f))) * std::exp(-2.0f * u);
                const float p = pink.tick(rng);
                const float b = brown.tick(rng);
                out[i] += ear_lp.tick(p * 0.42f + b * 0.58f) * env * 0.42f
                        + rush_bp.tick(p * 0.65f + b * 0.35f) * env * 0.36f;
            }

            if (sub) {
                // Water engulfing the ears: warm deep gurgling bubble cloud
                dsp::render_turbulent_water_churn(
                    out, 0.015f, 0.54f, 6, 3, 150.0f, 480.0f, 0.14f, 0.06f, rng);
                dsp::render_liquid_bubble_stream(
                    out, 0.015f, 0.52f, 28, 2.8f, 13.5f, 1.45f, 0.17f, 0.12f, 0.36f, rng, 0.78f);
            } else {
                // Breaking the surface into fresh air + droplets trickling down!
                dsp::render_turbulent_water_churn(
                    out, 0.015f, 0.58f, 7, 10, 240.0f, 1100.0f, 0.14f, 0.22f, rng);
                dsp::render_liquid_bubble_stream(
                    out, 0.015f, 0.25f, 16, 2.6f, 8.5f, 1.55f, 0.16f, 0.20f, 0.48f, rng, 0.80f);
                dsp::render_liquid_bubble_stream(
                    out, 0.12f, 0.55f, 36, 0.85f, 3.2f, 1.85f, 0.105f, 0.24f, 0.56f, rng, 0.84f);
            }
            return make_clip(std::move(out), 0.78f, 2.5f, 14.0f, sub ? 4000.0f : 14800.0f);
        }

        case WorldSoundEffect::water_flow_place: {
            const float dur = 0.76f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            dsp::BrownNoise brown;
            dsp::PinkNoise pink;
            dsp::Biquad gush_lp, pour_bp, spread_bp;
            gush_lp.set_lowpass(230.0f, 0.84f);
            pour_bp.set_bandpass(rng.range(380.0f, 680.0f), 1.25f);
            spread_bp.set_bandpass(rng.range(1150.0f, 2100.0f), 0.85f);
            for (std::size_t i = 0; i < n; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(n);
                if ((i & 31u) == 0u) {
                    pour_bp.set_bandpass(620.0f - 220.0f * u, 1.25f);
                }
                const float env = std::sin(dsp::kPi * std::min(1.0f, u * 4.5f)) * std::exp(-2.4f * u);
                const float p = pink.tick(rng);
                out[i] += gush_lp.tick(brown.tick(rng)) * env * 0.34f
                        + pour_bp.tick(p) * env * 0.38f
                        + spread_bp.tick(p) * env * 0.22f;
            }
            dsp::render_turbulent_water_churn(
                out, 0.01f, 0.62f, 9, 12, 240.0f, 1140.0f, 0.15f, 0.20f, rng);
            dsp::render_liquid_bubble_stream(
                out, 0.01f, 0.58f, 44, 1.1f, 7.8f, 1.70f, 0.145f, 0.22f, 0.54f, rng, 0.80f);
            return make_clip(std::move(out), 0.80f, 0.8f, 12.0f, 14800.0f);
        }

        case WorldSoundEffect::physics_tree_crack_fall: {
            // Authentic forest timber felling:
            //   1) Strained heartwood stick-slip groaning creak (0..480 ms)
            //   2) Gun-shot cellulose hinge fiber snaps & longitudinal splinter tear (380..820 ms)
            //   3) Accelerating canopy air-rush & whipping branches (520..1350 ms)
            const float dur = 1.38f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            std::vector<float> trunk_exc(n, 0.0f);

            dsp::SolidBodyWaveguide trunk_wg;
            trunk_wg.configure(5.4f, 68.0f, 2400.0f, rng);
            dsp::ModalBank trunk_chest;
            const float f0 = rng.range(78.0f, 108.0f);
            trunk_chest.add_mode(f0, 0.075f, 0.65f);
            trunk_chest.add_mode(f0 * 1.62f, 0.052f, 0.48f);
            trunk_chest.add_mode(f0 * 2.48f, 0.036f, 0.34f);

            // Stage 1: Tension groan / stick-slip creak train
            float t_cur = 0.015f;
            float dt = 0.026f;
            while (t_cur < 0.46f) {
                const std::size_t idx = static_cast<std::size_t>(t_cur * dsp::kSampleRate);
                const float prog = t_cur / 0.46f;
                dsp::add_friedlander_shocklet(trunk_exc, idx, rng.range(0.35f, 1.10f),
                                              (0.18f + 0.52f * prog) * rng.range(0.6f, 1.25f), rng, 0.30f);
                t_cur += dt * rng.range(0.70f, 1.25f);
                dt = std::max(0.0045f, dt * 0.92f);
            }

            // Stage 2: Loud rifle-crack snapping fibers & tearing wood splinters!
            for (int snap = 0; snap < 18; ++snap) {
                const float ts = rng.range(0.36f, 0.78f);
                const std::size_t idx = static_cast<std::size_t>(ts * dsp::kSampleRate);
                const float amp = (snap < 4) ? rng.range(0.85f, 1.35f) : rng.range(0.28f, 0.75f);
                dsp::add_friedlander_shocklet(trunk_exc, idx, rng.range(0.14f, 0.65f), amp, rng, 0.45f);
                // Direct crisp air-crack of outer bark/sapwood splitting
                dsp::add_friedlander_shocklet(out, idx, rng.range(0.09f, 0.32f), amp * 0.55f, rng, 0.35f);
            }

            // Stage 3: Crisp wood-splinter tear crackle + accelerating canopy air-rush
            dsp::BrownNoise air_brown;
            dsp::VelvetCrackle tear_fibers;
            dsp::Biquad whoosh_bp, splinter_bp;
            splinter_bp.set_bandpass(rng.range(1800.0f, 3200.0f), 1.05f);
            for (std::size_t i = 0; i < n; ++i) {
                const float t = static_cast<float>(i) * dsp::kInvSampleRate;
                float y = trunk_wg.tick(trunk_exc[i]) * 0.90f + trunk_chest.tick(trunk_exc[i]) * 0.34f;
                if (t > 0.12f && t < 0.86f) {
                    const float tu = (t - 0.12f) / 0.74f;
                    const float t_env = std::sin(dsp::kPi * tu);
                    y += splinter_bp.tick(tear_fibers.tick(rng, 900.0f + 3800.0f * t_env, 1.5f, 0.6f)) * t_env * 0.75f;
                }
                if (t > 0.45f) {
                    const float u = (t - 0.45f) / (dur - 0.45f);
                    const float w_env = std::sin(dsp::kPi * std::pow(u, 1.35f));
                    if ((i & 31u) == 0u) whoosh_bp.set_bandpass(160.0f + 360.0f * u, 0.95f);
                    y += whoosh_bp.tick(air_brown.tick(rng)) * w_env * 0.38f;
                }
                out[i] += y;
            }
            synth_foliage_texture(out, static_cast<std::size_t>(0.48f * dsp::kSampleRate), 0.84f, 0.78f, true, rng);
            return make_clip(std::move(out), 0.93f);
        }

        case WorldSoundEffect::physics_rock_fracture: {
            // Heavy tectonic rock shear grind + dry cannon-like monolith split + spalling gravel
            const float dur = 1.12f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            std::vector<float> rock_exc(n, 0.0f);

            dsp::SolidBodyWaveguide monolith_wg;
            monolith_wg.configure(4.8f, 38.0f, 3100.0f, rng);

            for (int k = 0; k < 14; ++k) {
                const std::size_t idx = static_cast<std::size_t>(
                    std::pow(rng.uniform01(), 1.45f) * 0.36f * dsp::kSampleRate);
                const float amp = (k < 3) ? rng.range(0.90f, 1.45f) : rng.range(0.32f, 0.80f);
                dsp::add_friedlander_shocklet(rock_exc, idx, rng.range(0.22f, 0.95f), amp, rng, 0.45f);
            }

            dsp::BrownNoise tectonic;
            dsp::Biquad sub_lp;
            sub_lp.set_lowpass(118.0f, 0.95f);
            for (std::size_t i = 0; i < n; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(n);
                const float sub_env = std::sin(dsp::kPi * std::min(1.0f, u * 5.8f)) * std::exp(-4.2f * u);
                out[i] += monolith_wg.tick(rock_exc[i]) * 0.95f + sub_lp.tick(tectonic.tick(rng)) * sub_env * 0.30f;
            }
            synth_gravel_texture(out, 180, 0.82f, 1.05f, 1.8f, rng);
            for (int d = 0; d < 6; ++d) {
                add_physical_debris_piece(
                    out, static_cast<std::size_t>(rng.range(0.06f, 0.32f) * dsp::kSampleRate),
                    rng.range(0.24f, 0.48f), AcousticMaterial::stone, rng.range(0.8f, 1.6f), rng);
            }
            return make_clip(std::move(out), 0.93f);
        }

        case WorldSoundEffect::physics_ice_crack: {
            // Deep frozen lake / glacier fracture: sharp dry crystalline cleavage + sub-ice pressure thump
            // (ZERO sci-fi laser blasters!)
            const float dur = 1.02f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            std::vector<float> exc(n, 0.0f);

            dsp::SolidBodyWaveguide glacier_wg;
            glacier_wg.configure(3.4f, 48.0f, 5800.0f, rng);

            for (int k = 0; k < 12; ++k) {
                const std::size_t idx = static_cast<std::size_t>(
                    std::pow(rng.uniform01(), 1.3f) * 0.38f * dsp::kSampleRate);
                const float amp = (k < 3) ? rng.range(0.85f, 1.35f) : rng.range(0.25f, 0.72f);
                dsp::add_friedlander_shocklet(exc, idx, rng.range(0.08f, 0.42f), amp, rng, 0.48f);
                dsp::add_friedlander_shocklet(out, idx, rng.range(0.06f, 0.22f), amp * 0.45f, rng, 0.35f);
            }

            dsp::BrownNoise deep_ice;
            dsp::Biquad sub_lp;
            sub_lp.set_lowpass(95.0f, 1.05f);
            for (std::size_t i = 0; i < n; ++i) {
                const float t = static_cast<float>(i) * dsp::kInvSampleRate;
                const float sub = sub_lp.tick(deep_ice.tick(rng)) * std::exp(-8.5f * t) * 0.26f;
                out[i] += glacier_wg.tick(exc[i]) * 0.95f + sub;
            }
            for (int d = 0; d < 7; ++d) {
                add_physical_debris_piece(
                    out, static_cast<std::size_t>(rng.range(0.04f, 0.30f) * dsp::kSampleRate),
                    rng.range(0.20f, 0.42f), AcousticMaterial::ice, rng.range(0.6f, 1.3f), rng);
            }
            return make_clip(std::move(out), 0.92f);
        }

        case WorldSoundEffect::physics_wood_impact:
        case WorldSoundEffect::physics_rock_impact: {
            const bool is_wood = (eff == WorldSoundEffect::physics_wood_impact);
            const float dur = 1.05f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            std::vector<float> exc(n, 0.0f);

            dsp::SolidBodyWaveguide mass_wg;
            mass_wg.configure(is_wood ? 5.8f : 4.6f, is_wood ? 58.0f : 34.0f,
                              is_wood ? 2200.0f : 3200.0f, rng);

            // Primary heavy ground slam + secondary settle bounce 75..145 ms later!
            dsp::add_hertz_contact_pulse(exc, 80, is_wood ? 2.8f : 1.8f, 1.55f, 0.65f, rng);
            dsp::add_friedlander_shocklet(out, 80, is_wood ? 1.4f : 0.65f, 0.85f, rng, 0.45f);

            const std::size_t t2 = static_cast<std::size_t>(rng.range(0.075f, 0.145f) * dsp::kSampleRate);
            dsp::add_hertz_contact_pulse(exc, t2, is_wood ? 3.4f : 2.2f, 0.88f, 0.55f, rng);

            // Earth-shaking damped ground shockwave (36..115 Hz)
            dsp::BrownNoise seismic_brown;
            dsp::Biquad sub_lp;
            sub_lp.set_lowpass(96.0f, 1.0f);
            float ph = 0.0f;
            for (std::size_t i = 0; i < n; ++i) {
                const float t = static_cast<float>(i) * dsp::kInvSampleRate;
                ph += dsp::kTwoPi * (42.0f + 44.0f * std::exp(-28.0f * t)) * dsp::kInvSampleRate;
                const float thump = std::exp(-20.0f * t) * std::sin(ph) * 0.34f;
                const float rumble = sub_lp.tick(seismic_brown.tick(rng)) *
                                     std::sin(dsp::kPi * std::min(1.0f, t * 22.0f)) * std::exp(-6.5f * t) * 0.30f;
                out[i] += mass_wg.tick(exc[i]) * 0.95f + thump + rumble;
            }

            if (is_wood) {
                synth_turf_texture(out, 100, 0.52f, 0.88f, true, rng);
                for (int b = 0; b < 8; ++b) {
                    add_physical_debris_piece(
                        out, static_cast<std::size_t>(rng.range(0.03f, 0.30f) * dsp::kSampleRate),
                        rng.range(0.28f, 0.55f), AcousticMaterial::wood_bark, rng.range(0.6f, 1.4f), rng);
                }
            } else {
                synth_gravel_texture(out, 100, 0.58f, 1.05f, 1.6f, rng);
                for (int b = 0; b < 8; ++b) {
                    add_physical_debris_piece(
                        out, static_cast<std::size_t>(rng.range(0.03f, 0.32f) * dsp::kSampleRate),
                        rng.range(0.30f, 0.58f), AcousticMaterial::stone, rng.range(0.6f, 1.6f), rng);
                }
            }
            return make_clip(std::move(out), 0.95f);
        }

        case WorldSoundEffect::physics_canopy_crush: {
            const float dur = 0.95f;
            std::vector<float> out(static_cast<std::size_t>(dur * dsp::kSampleRate), 0.0f);
            synth_foliage_texture(out, 0, 0.88f, 1.15f, true, rng);
            for (int b = 0; b < 8; ++b) {
                add_physical_debris_piece(
                    out, static_cast<std::size_t>(rng.range(0.01f, 0.30f) * dsp::kSampleRate),
                    rng.range(0.24f, 0.50f), AcousticMaterial::wood_bark, rng.range(0.55f, 1.15f), rng);
            }
            return make_clip(std::move(out), 0.88f);
        }

        case WorldSoundEffect::physics_water_impact: {
            return synthesize_effect_variation(WorldSoundEffect::water_enter_heavy, seed ^ 0x517CC1B727220A95ULL);
        }

        case WorldSoundEffect::physics_scrape_roll: {
            // Angular boulder tumbling & grinding across rock/gravel (irregular facet impacts, ZERO sine LFO!)
            const float dur = 0.72f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            std::vector<float> exc(n, 0.0f);

            dsp::SolidBodyWaveguide boulder_wg;
            boulder_wg.configure(4.2f, 26.0f, 2400.0f, rng);

            // Irregular facet thuds as angular rock rolls
            float t_hit = 0.015f;
            float step = rng.range(0.065f, 0.095f);
            while (t_hit < dur - 0.10f) {
                const std::size_t idx = static_cast<std::size_t>(t_hit * dsp::kSampleRate);
                const float fade = 1.0f - 0.65f * (t_hit / dur);
                dsp::add_hertz_contact_pulse(exc, idx, rng.range(1.6f, 2.8f), fade * rng.range(0.55f, 1.05f), 0.65f, rng);
                t_hit += step * rng.range(0.75f, 1.30f);
                step *= 1.12f;
            }

            dsp::BrownNoise grind_brown;
            dsp::Biquad grind_lp;
            grind_lp.set_bandpass(rng.range(135.0f, 225.0f), 1.1f);
            for (std::size_t i = 0; i < n; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(n);
                const float env = std::sin(dsp::kPi * u);
                out[i] += boulder_wg.tick(exc[i]) * 0.85f + grind_lp.tick(grind_brown.tick(rng)) * env * 0.68f;
            }
            synth_gravel_texture(out, 0, dur * 0.90f, 0.62f, 1.1f, rng);
            return make_clip(std::move(out), 0.82f, 4.0f, 14.0f);
        }

        case WorldSoundEffect::physics_air_whoosh: {
            // Deep aerodynamic bluff-body wake rush (low-frequency air displacement, not synth whistle!)
            const float dur = 0.54f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            dsp::BrownNoise brown;
            dsp::PinkNoise pink;
            dsp::Biquad wake_lp, shear_bp;
            for (std::size_t i = 0; i < n; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(n);
                const float env = std::pow(std::sin(dsp::kPi * u), 1.8f);
                if ((i & 31u) == 0u) {
                    const float doppler = 1.25f - 0.55f * u;
                    wake_lp.set_lowpass((135.0f + 190.0f * env) * doppler, 0.85f);
                    shear_bp.set_bandpass((280.0f + 380.0f * env) * doppler, 0.95f);
                }
                out[i] += (wake_lp.tick(brown.tick(rng)) * 0.85f + shear_bp.tick(pink.tick(rng)) * 0.42f) * env;
            }
            return make_clip(std::move(out), 0.72f, 6.0f, 14.0f);
        }

        case WorldSoundEffect::physics_grain_slide: {
            const float dur = 0.80f;
            std::vector<float> out(static_cast<std::size_t>(dur * dsp::kSampleRate), 0.0f);
            synth_sand_texture(out, 0, 0.74f, 0.85f, rng);
            synth_gravel_texture(out, 320, 0.68f, 0.62f, 0.95f, rng);
            return make_clip(std::move(out), 0.80f, 3.0f, 14.0f);
        }

        case WorldSoundEffect::player_cloth_rustle: {
            const float dur = 0.20f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            dsp::PinkNoise pink;
            dsp::BrownNoise brown;
            dsp::Biquad f1, f2;
            f1.set_bandpass(rng.range(380.0f, 680.0f), 0.75f);
            f2.set_bandpass(rng.range(1450.0f, 2450.0f), 0.72f);
            for (std::size_t i = 0; i < n; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(n);
                const float env = std::sin(dsp::kPi * std::pow(u, 0.70f)) * std::exp(-2.8f * u);
                const float p = pink.tick(rng);
                out[i] += (f1.tick(brown.tick(rng) * 0.45f + p * 0.55f) * 0.72f + f2.tick(p) * 0.32f) * env;
            }
            return make_clip(std::move(out), 0.30f, 2.0f, 6.0f, 12000.0f);
        }

        case WorldSoundEffect::player_arm_swing: {
            const float dur = 0.18f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            dsp::BrownNoise brown;
            dsp::PinkNoise pink;
            dsp::Biquad cuff_bp;
            for (std::size_t i = 0; i < n; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(n);
                const float env = std::sin(dsp::kPi * std::pow(u, 0.62f)) * std::exp(-3.0f * u);
                if ((i & 15u) == 0u) cuff_bp.set_bandpass(210.0f + 420.0f * env, 1.05f);
                out[i] += cuff_bp.tick(brown.tick(rng) * 0.65f + pink.tick(rng) * 0.35f) * env;
            }
            return make_clip(std::move(out), 0.42f, 1.5f, 5.0f);
        }

        case WorldSoundEffect::player_flight_toggle: {
            const float dur = 0.34f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            dsp::BrownNoise brown;
            dsp::PinkNoise pink;
            dsp::Biquad gust_lp;
            for (std::size_t i = 0; i < n; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(n);
                const float env = std::sin(dsp::kPi * std::pow(u, 0.52f)) * std::exp(-2.8f * u);
                if ((i & 31u) == 0u) gust_lp.set_lowpass(180.0f + 420.0f * (1.0f - 0.5f * u), 0.90f);
                out[i] += gust_lp.tick(brown.tick(rng) * 0.7f + pink.tick(rng) * 0.3f) * env;
            }
            return make_clip(std::move(out), 0.56f, 2.0f, 8.0f);
        }

        // --- Noble, Dry, Tactile Mechanical & Matte Walnut UI Foley (ZERO toy melodies!) ---
        case WorldSoundEffect::ui_hover: {
            const float dur = 0.036f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f), exc(n, 0.0f);
            dsp::SolidBodyWaveguide key_wg;
            key_wg.configure(0.95f, 11.0f, 2600.0f, rng);
            dsp::add_hertz_contact_pulse(exc, 16, 0.55f, 1.0f, 0.12f, rng);
            for (std::size_t i = 0; i < n; ++i) out[i] = key_wg.tick(exc[i]);
            return make_clip(std::move(out), 0.24f, 0.25f, 2.0f);
        }

        case WorldSoundEffect::ui_click:
        case WorldSoundEffect::ui_back: {
            const bool back = (eff == WorldSoundEffect::ui_back);
            const float dur = 0.078f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f), exc(n, 0.0f);
            dsp::SolidBodyWaveguide housing;
            housing.configure(back ? 2.6f : 1.9f, 18.0f, back ? 2200.0f : 3100.0f, rng);
            // Tactile mechanical switch actuation + damped walnut housing bottom-out 9 ms later
            dsp::add_friedlander_shocklet(exc, 18, back ? 0.34f : 0.22f, 0.72f, rng, 0.30f);
            dsp::add_hertz_contact_pulse(exc, 440, back ? 1.15f : 0.85f, 1.0f, 0.15f, rng);
            for (std::size_t i = 0; i < n; ++i) out[i] = housing.tick(exc[i]);
            return make_clip(std::move(out), 0.56f, 0.25f, 3.0f);
        }

        case WorldSoundEffect::ui_slider_tick:
        case WorldSoundEffect::ui_hotbar_select:
        case WorldSoundEffect::ui_brush_step: {
            const float sz = (eff == WorldSoundEffect::ui_slider_tick) ? 1.15f
                           : (eff == WorldSoundEffect::ui_brush_step)  ? 1.45f : 1.75f;
            const float dur = 0.055f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f), exc(n, 0.0f);
            // Precision camera lens aperture detent click in solid damped body
            dsp::SolidBodyWaveguide detent;
            detent.configure(sz, 13.0f, 3600.0f, rng);
            dsp::add_friedlander_shocklet(exc, 16, 0.20f, 0.85f, rng, 0.28f);
            dsp::add_hertz_contact_pulse(exc, 110, 0.58f, 0.65f, 0.12f, rng);
            for (std::size_t i = 0; i < n; ++i) out[i] = detent.tick(exc[i]);
            return make_clip(std::move(out), 0.44f, 0.25f, 2.5f);
        }

        case WorldSoundEffect::ui_catalog_open:
        case WorldSoundEffect::ui_catalog_close: {
            const bool open = (eff == WorldSoundEffect::ui_catalog_open);
            const float dur = 0.19f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f), exc(n, 0.0f);
            // Heavy leather-bound field pack / wooden sample case clasp & canvas slide
            dsp::SolidBodyWaveguide case_wg;
            case_wg.configure(open ? 2.4f : 3.2f, 24.0f, open ? 2800.0f : 2100.0f, rng);
            dsp::add_hertz_contact_pulse(exc, 40, 1.0f, 0.78f, 0.22f, rng);
            dsp::add_hertz_contact_pulse(exc, open ? 1550 : 1850, 0.75f, 0.92f, 0.18f, rng);

            dsp::PinkNoise pink;
            dsp::VelvetCrackle leather_grain;
            dsp::Biquad leather_bp;
            leather_bp.set_bandpass(open ? 1150.0f : 820.0f, 1.05f);
            for (std::size_t i = 0; i < n; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(n);
                const float slide = std::sin(dsp::kPi * std::min(1.0f, u * 2.1f)) * std::exp(-3.2f * u);
                const float lg = leather_grain.tick(rng, 1800.0f, 1.6f);
                out[i] = case_wg.tick(exc[i]) + leather_bp.tick(pink.tick(rng) * 0.7f + lg * 0.3f) * slide * 0.34f;
            }
            return make_clip(std::move(out), 0.54f, 0.4f, 4.0f);
        }

        case WorldSoundEffect::ui_pick_block: {
            // Crisp solid stone/hardwood specimen tap
            const float dur = 0.088f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f), exc(n, 0.0f);
            dsp::SolidBodyWaveguide block_wg;
            block_wg.configure(1.65f, 22.0f, 3400.0f, rng);
            dsp::add_hertz_contact_pulse(exc, 20, 0.62f, 0.95f, 0.18f, rng);
            dsp::add_hertz_contact_pulse(exc, 920, 0.48f, 0.45f, 0.14f, rng);
            for (std::size_t i = 0; i < n; ++i) out[i] = block_wg.tick(exc[i]);
            return make_clip(std::move(out), 0.48f, 0.3f, 3.0f);
        }

        case WorldSoundEffect::ui_chat_message: {
            // Subtle, warm muted wooden double-knock notification
            const float dur = 0.18f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f), exc(n, 0.0f);
            dsp::SolidBodyWaveguide knock_wg;
            knock_wg.configure(2.2f, 28.0f, 2500.0f, rng);
            dsp::add_hertz_contact_pulse(exc, 32, 0.95f, 0.75f, 0.12f, rng);
            dsp::add_hertz_contact_pulse(exc, 2400, 0.80f, 0.95f, 0.12f, rng);
            for (std::size_t i = 0; i < n; ++i) out[i] = knock_wg.tick(exc[i]);
            return make_clip(std::move(out), 0.44f, 0.4f, 5.0f);
        }

        case WorldSoundEffect::ambience_bird_call: {
            const int notes = 3 + static_cast<int>(rng.next_u64() % 3ULL);
            const float base_f = rng.range(2150.0f, 3450.0f);
            static constexpr std::array<float, 6> kIntervals = {1.0f, 1.125f, 1.20f, 0.89f, 1.25f, 0.94f};
            std::vector<float> out(static_cast<std::size_t>(0.78f * dsp::kSampleRate), 0.0f);
            std::size_t cursor = 120;
            float phase = 0.0f;
            for (int k = 0; k < notes; ++k) {
                const float ndur = rng.range(0.060f, 0.120f);
                const float gdur = rng.range(0.032f, 0.072f);
                const float f_st = base_f * kIntervals[static_cast<std::size_t>(k) % kIntervals.size()] * rng.range(0.97f, 1.03f);
                const float f_en = f_st * rng.range(0.88f, 1.14f);
                const std::size_t ns = static_cast<std::size_t>(ndur * dsp::kSampleRate);
                for (std::size_t i = 0; i < ns && (cursor + i) < out.size(); ++i) {
                    const float u = static_cast<float>(i) / static_cast<float>(ns);
                    const float env = std::sin(dsp::kPi * std::pow(u, 0.78f)) * std::exp(-1.1f * u);
                    const float f = f_st + (f_en - f_st) * (u * u * (3.0f - 2.0f * u));
                    phase += dsp::kTwoPi * f * dsp::kInvSampleRate;
                    if (phase > dsp::kTwoPi) phase -= dsp::kTwoPi;
                    out[cursor + i] += (std::sin(phase) * 0.90f + std::sin(phase * 2.0f) * 0.10f) * env;
                }
                cursor += ns + static_cast<std::size_t>(gdur * dsp::kSampleRate);
            }
            return make_clip(std::move(out), 0.58f, 1.0f, 8.0f, 12000.0f);
        }

        case WorldSoundEffect::ambience_woodpecker: {
            const int taps = 8 + static_cast<int>(rng.next_u64() % 5ULL);
            const float interval = rng.range(0.048f, 0.058f);
            const float dur = static_cast<float>(taps) * interval + 0.16f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f), exc(n, 0.0f);
            dsp::SolidBodyWaveguide trunk_wg;
            trunk_wg.configure(3.3f, 22.0f, 3400.0f, rng);
            float t_acc = 0.005f;
            for (int k = 0; k < taps; ++k) {
                const std::size_t idx = static_cast<std::size_t>(t_acc * dsp::kSampleRate);
                const float env = std::sin(dsp::kPi * (static_cast<float>(k + 1) / static_cast<float>(taps + 1)));
                dsp::add_hertz_contact_pulse(exc, idx, 0.72f, 0.65f + 0.35f * env, 0.14f, rng);
                t_acc += interval * rng.range(0.95f, 1.05f);
            }
            for (std::size_t i = 0; i < n; ++i) out[i] = trunk_wg.tick(exc[i]);
            return make_clip(std::move(out), 0.62f, 0.5f, 6.0f, 12000.0f);
        }

        case WorldSoundEffect::ambience_cricket: {
            const int syls = 3 + static_cast<int>(rng.next_u64() % 3ULL);
            constexpr float syl_p = 0.036f;
            const float dur = static_cast<float>(syls) * syl_p + 0.04f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            const float carrier = rng.range(4150.0f, 4650.0f);
            float phase = 0.0f;
            for (std::size_t i = 0; i < n; ++i) {
                const float t = static_cast<float>(i) * dsp::kInvSampleRate;
                const float total = static_cast<float>(syls) * syl_p;
                if (t < total) {
                    const float bout = std::sin(dsp::kPi * (t / total));
                    const float loc = std::fmod(t, syl_p) / syl_p;
                    if (loc < 0.54f) {
                        const float env = std::sin(dsp::kPi * (loc / 0.54f)) * bout;
                        phase += dsp::kTwoPi * carrier * dsp::kInvSampleRate;
                        if (phase > dsp::kTwoPi) phase -= dsp::kTwoPi;
                        out[i] = std::sin(phase) * env;
                    }
                }
            }
            return make_clip(std::move(out), 0.50f, 0.8f, 5.0f, 12000.0f);
        }

        case WorldSoundEffect::ambience_cave_drip: {
            // Pure crystalline stalactite water droplet falling into a calm underground pool:
            // Classic upward-chirping Minnaert bubble ("ploop!"), ZERO dry/wooden contact clicks!
            const float dur = 0.24f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);

            const float r_main = rng.range(1.65f, 3.95f); // f0 ~ 825 .. 1975 Hz
            const float chirp_main = rng.range(0.46f, 0.80f);
            const float q_main = rng.range(26.0f, 34.0f);
            dsp::render_minnaert_bubble(out, 28, r_main, 0.82f, chirp_main, rng, q_main);

            // Optional delicate Worthington jet satellite droplet 52..88 ms later
            if (rng.uniform01() < 0.55f) {
                const auto sat_pos = static_cast<std::size_t>(rng.range(0.052f, 0.088f) * dsp::kSampleRate);
                dsp::render_minnaert_bubble(out, sat_pos, r_main * rng.range(0.52f, 0.76f),
                                            rng.range(0.16f, 0.28f), rng.range(0.35f, 0.62f), rng, 26.0f);
            }
            return make_clip(std::move(out), 0.70f, 0.6f, 8.0f, 14000.0f);
        }

        case WorldSoundEffect::ui_world_enter:
        default: {
            // Grounded, tactile leather-and-walnut latch + gentle open-air breeze (zero ringing!)
            const float dur = 0.72f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f), exc(n, 0.0f);
            dsp::SolidBodyWaveguide chest_wg;
            chest_wg.configure(2.8f, 28.0f, 2600.0f, rng);
            dsp::add_hertz_contact_pulse(exc, 80, 1.35f, 0.92f, 0.20f, rng);
            dsp::add_hertz_contact_pulse(exc, 2100, 0.95f, 0.58f, 0.16f, rng);

            dsp::PinkNoise air_pink;
            dsp::Biquad breeze_bp;
            breeze_bp.set_bandpass(520.0f, 0.85f);
            for (std::size_t i = 0; i < n; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(n);
                const float b_env = std::sin(dsp::kPi * std::min(1.0f, std::pow(u, 0.58f))) * std::exp(-3.0f * u);
                out[i] = chest_wg.tick(exc[i]) * 0.80f + breeze_bp.tick(air_pink.tick(rng)) * b_env * 0.28f;
            }
            return make_clip(std::move(out), 0.50f, 1.5f, 18.0f, 3200.0f);
        }
    }
}

// Organic, Zero-Hiss Real-Time Procedural Woodland, Night & Cavern Ambience Synthesizer:
//   - Natural breathing air currents (Brownian low-end swells with quiet lulls — NO radio hiss!)
//   - Gust-coupled granular tree-canopy leaf rustling (VelvetCrackle + spatial allpass canopy)
//   - Multi-rivulet babbling brook over stones (modulated water formants + gentle low-Q ripples)
//   - Multi-syllable distant forest songbird phrases + occasional distant woodpecker drumming
//   - Spatial stereo chorus of warm night crickets
//   - Quiet, atmospheric karst cavern with realistic stone/pool water drips & rare pebble ticks
class RealtimeAmbienceSynth {
public:
    RealtimeAmbienceSynth() noexcept : rng_(0xA7B1E4CE5EED1234ULL) {
        wind_swell_l_.set_lowpass(145.0f, 0.75f);
        wind_swell_r_.set_lowpass(152.0f, 0.75f);
        ridge_air_l_.set_bandpass(480.0f, 1.8f);
        ridge_air_r_.set_bandpass(530.0f, 1.8f);

        leaf_body_l_.set_bandpass(1850.0f, 0.95f);
        leaf_body_r_.set_bandpass(2050.0f, 0.95f);
        leaf_crisp_l_.set_bandpass(4300.0f, 1.05f);
        leaf_crisp_r_.set_bandpass(4700.0f, 1.05f);
        canopy_ap_l_.configure(47, 0.46f);
        canopy_ap_r_.configure(61, 0.46f);

        brook_f1_l_.set_bandpass(460.0f, 1.6f);
        brook_f1_r_.set_bandpass(520.0f, 1.6f);
        brook_f2_l_.set_bandpass(1080.0f, 1.5f);
        brook_f2_r_.set_bandpass(1220.0f, 1.5f);

        cave_air_lp_.set_lowpass(72.0f, 0.95f);
        flight_lp_l_.set_lowpass(310.0f, 0.85f);
        flight_lp_r_.set_lowpass(330.0f, 0.85f);

        bird_air_lp_.set_cutoff(3600.0f);
        cricket_air_lp_l_.set_cutoff(5200.0f);
        cricket_air_lp_r_.set_cutoff(5200.0f);
        pecker_wg_.configure(2.9f, 22.0f, 2300.0f, rng_);

        gust_macro_lp_.set_cutoff(0.14f);
        gust_l_lp_.set_cutoff(0.55f);
        gust_r_lp_.set_cutoff(0.52f);
        brook_mod_l_.set_cutoff(3.8f);
        brook_mod_r_.set_cutoff(4.2f);
    }

    void tick(const AudioEnvironmentState& env,
              const AudioListenerState& listener,
              float gain_scale,
              float& out_l,
              float& out_r,
              float& reverb_send_l,
              float& reverb_send_r) noexcept {
        if (gain_scale <= 0.0005f) {
            out_l = out_r = reverb_send_l = reverb_send_r = 0.0f;
            return;
        }

        if ((ctrl_counter_++ & 63u) == 0u) {
            // Natural wind gusts with calm quiet lulls between breezes!
            const float raw_macro = gust_macro_lp_.tick(rng_.bipolar() * 2.6f);
            gust_macro_ = std::clamp(0.26f + 0.78f * std::max(0.0f, raw_macro + 0.25f), 0.04f, 1.25f);
            gust_l_ = std::clamp(0.45f + 0.65f * gust_l_lp_.tick(rng_.bipolar() * 2.2f), 0.08f, 1.35f);
            gust_r_ = std::clamp(0.45f + 0.65f * gust_r_lp_.tick(rng_.bipolar() * 2.2f), 0.08f, 1.35f);

            const float alt_norm = std::clamp((env.altitude_m - 12.0f) / 140.0f, 0.0f, 1.0f);
            sm_wind_  += 0.025f * (env.wind_exposure * env.sky_openness * (0.25f + 0.75f * alt_norm) - sm_wind_);
            sm_ridge_ += 0.025f * (env.wind_exposure * env.sky_openness * alt_norm * alt_norm - sm_ridge_);
            sm_leaf_  += 0.025f * (env.wood_foliage_ratio * env.sky_openness - sm_leaf_);
            sm_water_ += 0.025f * (env.water_proximity - sm_water_);
            sm_cave_  += 0.025f * (env.cave_enclosure * (1.0f - env.sky_openness) - sm_cave_);
            sm_speed_ += 0.050f * (std::clamp((env.player_air_speed - 55.0f) / 220.0f, 0.0f, 1.0f) - sm_speed_);

            // Slowly babbling brook formant modulation (water lapping irregularly over pebbles)
            const float bm_l = std::clamp(0.5f + 0.5f * brook_mod_l_.tick(rng_.bipolar() * 2.4f), 0.1f, 1.2f);
            const float bm_r = std::clamp(0.5f + 0.5f * brook_mod_r_.tick(rng_.bipolar() * 2.4f), 0.1f, 1.2f);
            brook_f1_l_.set_bandpass(360.0f + 260.0f * bm_l, 1.65f);
            brook_f1_r_.set_bandpass(410.0f + 280.0f * bm_r, 1.65f);
            brook_f2_l_.set_bandpass(880.0f + 480.0f * bm_r, 1.55f);
            brook_f2_r_.set_bandpass(960.0f + 520.0f * bm_l, 1.55f);

            auto compute_pan = [&](const AudioVec3& dir, float& wl, float& wr) noexcept {
                const double dot_r = dir.x * listener.right.x + dir.y * listener.right.y + dir.z * listener.right.z;
                const float pan = std::clamp(static_cast<float>(dot_r) * 0.65f, -0.75f, 0.75f);
                const float angle = (pan + 1.0f) * (dsp::kPi * 0.25f);
                wl = std::cos(angle);
                wr = std::sin(angle);
            };
            compute_pan(env.foliage_dir, leaf_pan_l_, leaf_pan_r_);
            compute_pan(env.water_dir, water_pan_l_, water_pan_r_);

            schedule_micro_events(env);
        }

        const float br_l = brown_l_.tick(rng_);
        const float br_r = brown_r_.tick(rng_);
        const float pn_l = pink_l_.tick(rng_);
        const float pn_r = pink_r_.tick(rng_);

        float l = 0.0f;
        float r = 0.0f;
        float rev_l = 0.0f;
        float rev_r = 0.0f;

        // 1) Gentle low-frequency valley air movement (deep, warm, zero high-frequency hiss!)
        if (sm_wind_ > 0.002f && !listener.underwater) {
            const float gl = sm_wind_ * gust_macro_ * gust_l_;
            const float gr = sm_wind_ * gust_macro_ * gust_r_;
            l += wind_swell_l_.tick(br_l) * gl * 0.24f;
            r += wind_swell_r_.tick(br_r) * gr * 0.24f;
            if (sm_ridge_ > 0.01f) {
                l += ridge_air_l_.tick(pn_l) * (0.055f * sm_ridge_ * gust_l_);
                r += ridge_air_r_.tick(pn_r) * (0.055f * sm_ridge_ * gust_r_);
            }
        }

        // 2) Free-fall / high-speed flight air rush
        if (sm_speed_ > 0.003f && !listener.underwater) {
            const float w = sm_speed_ * sm_speed_ * 0.28f;
            l += flight_lp_l_.tick(br_l * 0.7f + pn_l * 0.3f) * w;
            r += flight_lp_r_.tick(br_r * 0.7f + pn_r * 0.3f) * w;
        }

        // 3) Gust-driven granular tree-canopy leaf flutter (comes alive on breezes, quiet in lulls!)
        if (sm_leaf_ > 0.003f && !listener.underwater) {
            const float breeze = (0.18f + 0.82f * std::pow(gust_macro_, 1.25f)) * sm_leaf_;
            const float cr_l = leaf_crackle_l_.tick(rng_, 550.0f + 4200.0f * breeze, 1.65f, 0.60f);
            const float cr_r = leaf_crackle_r_.tick(rng_, 550.0f + 4200.0f * breeze, 1.65f, 0.60f);
            const float rl = canopy_ap_l_.tick(leaf_body_l_.tick(cr_l * 0.75f + pn_l * 0.22f) * 0.58f +
                                               leaf_crisp_l_.tick(cr_l) * 0.46f);
            const float rr = canopy_ap_r_.tick(leaf_body_r_.tick(cr_r * 0.75f + pn_r * 0.22f) * 0.58f +
                                               leaf_crisp_r_.tick(cr_r) * 0.46f);
            l += rl * breeze * leaf_pan_l_ * 0.25f;
            r += rr * breeze * leaf_pan_r_ * 0.25f;
        }

        // 4) Babbling brook / shore water lapping (granular ripples + modulated water formants)
        if (sm_water_ > 0.003f) {
            const float rip_l = brook_crackle_l_.tick(rng_, 420.0f + 1250.0f * sm_water_, 1.6f, 0.58f);
            const float rip_r = brook_crackle_r_.tick(rng_, 420.0f + 1250.0f * sm_water_, 1.6f, 0.58f);
            const float wl = (brook_f1_l_.tick(br_l * 0.45f + rip_l * 0.55f) * 0.68f +
                              brook_f2_l_.tick(rip_l * 0.80f + pn_l * 0.20f) * 0.48f) * sm_water_ * water_pan_l_ * 0.17f;
            const float wr = (brook_f1_r_.tick(br_r * 0.45f + rip_r * 0.55f) * 0.68f +
                              brook_f2_r_.tick(rip_r * 0.80f + pn_r * 0.20f) * 0.48f) * sm_water_ * water_pan_r_ * 0.17f;
            l += wl;
            r += wr;
        }

        // 5) Subtle underground cavern air draft / deep underwater hydrostatic stillness
        if (listener.underwater) {
            const float uw = cave_air_lp_.tick(br_l + br_r) * 0.14f;
            l += uw;
            r += uw;
        } else if (sm_cave_ > 0.02f) {
            const float draft = cave_air_lp_.tick(br_l) * sm_cave_ * (env.volcanic_depths ? 0.15f : 0.045f);
            l += draft;
            r += draft * 0.92f;
        }

        // 6) Active wildlife & cavern physical micro-events
        tick_micro_events(l, r, rev_l, rev_r, listener.underwater);

        out_l = l * gain_scale;
        out_r = r * gain_scale;
        reverb_send_l = rev_l * gain_scale;
        reverb_send_r = rev_r * gain_scale;
    }

private:
    struct ActiveWaterDrip {
        bool active = false;
        bool on_wet_rock = false; // wet rock tap vs small pool plink
        float elapsed = 0.0f;
        float phase = 0.0f;
        float f0 = 950.0f;
        float chirp = 0.09f;
        float env = 0.0f;
        float decay = 0.9990f;
        float slap_amp = 0.0f;
        float gain_l = 0.0f;
        float gain_r = 0.0f;
        float rev_send = 0.0f;
    };

    // Multi-syllable distant woodland bird phrase (3..6 articulated notes!)
    struct ActiveBirdPhrase {
        bool active = false;
        int note_idx = 0;
        int total_notes = 4;
        float note_t = 0.0f;
        float note_dur = 0.08f;
        float gap_dur = 0.045f;
        float base_f = 2600.0f;
        float cur_f_start = 2600.0f;
        float cur_f_end = 2900.0f;
        float phase = 0.0f;
        float gain_l = 0.0f;
        float gain_r = 0.0f;
    };

    // Distant forest woodpecker drumming on a hollow trunk
    struct ActiveWoodpecker {
        bool active = false;
        int taps_left = 0;
        float timer = 0.0f;
        float interval = 0.052f;
        float gain_l = 0.0f;
        float gain_r = 0.0f;
    };

    struct CricketVoice {
        bool active = false;
        float t = 0.0f;
        float carrier_hz = 4250.0f;
        float phase = 0.0f;
        int syllables = 4;
        float gain_l = 0.0f;
        float gain_r = 0.0f;
    };

    void start_next_bird_syllable() noexcept {
        phrase_.note_t = 0.0f;
        phrase_.note_dur = rng_.range(0.055f, 0.125f);
        phrase_.gap_dur = rng_.range(0.030f, 0.075f);
        // Musical woodland intervals (finch / thrush / titmouse motifs)
        static constexpr std::array<float, 6> kIntervals = {1.0f, 1.125f, 1.20f, 0.89f, 1.26f, 0.94f};
        const float mul = kIntervals[static_cast<std::size_t>(phrase_.note_idx) % kIntervals.size()];
        phrase_.cur_f_start = phrase_.base_f * mul * rng_.range(0.97f, 1.03f);
        phrase_.cur_f_end   = phrase_.cur_f_start * rng_.range(0.86f, 1.16f);
    }

    void schedule_micro_events(const AudioEnvironmentState& env) noexcept {
        constexpr float dt = 64.0f * dsp::kInvSampleRate;

        // A) Cavern stalactite droplets & gentle brook ripples
        if (!drip_.active) {
            const float brook_rate = sm_water_ * 2.4f;
            const float cave_rate  = sm_cave_ * (1.0f - env.ice_wall_ratio * 0.65f) * 0.85f;
            const float total = brook_rate + cave_rate;
            if (total > 0.01f && rng_.uniform01() < total * dt) {
                const bool is_cave = (rng_.uniform01() * total < cave_rate);
                drip_.active = true;
                drip_.on_wet_rock = is_cave && (rng_.uniform01() < 0.35f);
                drip_.elapsed = 0.0f;
                drip_.phase = rng_.range(0.0f, dsp::kTwoPi);
                const float r_mm = is_cave ? rng_.range(1.8f, 4.4f) : rng_.range(1.2f, 3.8f);
                drip_.f0 = 3260.0f / r_mm;
                drip_.chirp = is_cave ? rng_.range(0.08f, 0.16f) : rng_.range(0.05f, 0.10f);
                drip_.env = is_cave ? rng_.range(0.055f, 0.115f) : rng_.range(0.018f, 0.042f);
                // Realistic damping: wet rock tap dies in ~12 ms; calm pool drip rings ~45 ms (not 200 ms!)
                drip_.decay = drip_.on_wet_rock ? 0.9965f : (is_cave ? 0.9988f : 0.9980f);
                drip_.slap_amp = drip_.env * (drip_.on_wet_rock ? 1.35f : 0.65f);
                const float pan = is_cave ? rng_.range(-0.85f, 0.85f) : rng_.range(-0.50f, 0.50f);
                const float ang = (pan + 1.0f) * (dsp::kPi * 0.25f);
                drip_.gain_l = std::cos(ang) * (is_cave ? 1.0f : water_pan_l_);
                drip_.gain_r = std::sin(ang) * (is_cave ? 1.0f : water_pan_r_);
                drip_.rev_send = is_cave ? 1.65f : 0.32f;
            }
        }

        // B) Distant multi-syllable woodland bird phrases + occasional distant woodpecker!
        if (env.sky_openness > 0.55f && env.day_factor > 0.35f &&
            env.temperature > 0.22f && env.temperature < 0.88f) {
            if (!phrase_.active) {
                const float b_rate = (0.14f + 0.55f * sm_leaf_) * env.day_factor;
                if (rng_.uniform01() < b_rate * dt) {
                    phrase_.active = true;
                    phrase_.note_idx = 0;
                    phrase_.total_notes = 3 + static_cast<int>(rng_.next_u64() % 4ULL);
                    phrase_.base_f = rng_.range(2150.0f, 3450.0f);
                    phrase_.phase = 0.0f;
                    const float pan = rng_.range(-0.85f, 0.85f);
                    const float dist_amp = rng_.range(0.026f, 0.058f);
                    const float ang = (pan + 1.0f) * (dsp::kPi * 0.25f);
                    phrase_.gain_l = std::cos(ang) * dist_amp;
                    phrase_.gain_r = std::sin(ang) * dist_amp;
                    start_next_bird_syllable();
                }
            }
            if (!pecker_.active && sm_leaf_ > 0.45f && rng_.uniform01() < 0.14f * dt) {
                pecker_.active = true;
                pecker_.taps_left = 7 + static_cast<int>(rng_.next_u64() % 6ULL);
                pecker_.interval = rng_.range(0.046f, 0.058f);
                pecker_.timer = 0.0f;
                const float pan = rng_.range(-0.85f, 0.85f);
                const float amp = rng_.range(0.045f, 0.085f);
                const float ang = (pan + 1.0f) * (dsp::kPi * 0.25f);
                pecker_.gain_l = std::cos(ang) * amp;
                pecker_.gain_r = std::sin(ang) * amp;
            }
        }

        // C) Spatial pair of warm night field crickets (left & right meadow)
        if (env.sky_openness > 0.55f && env.day_factor < 0.45f &&
            env.temperature > 0.36f && env.humidity > 0.25f) {
            const float night_f = std::max(0.0f, 1.0f - env.day_factor * 2.0f);
            for (int ci = 0; ci < 2; ++ci) {
                auto& cr = crickets_[ci];
                if (!cr.active && rng_.uniform01() < night_f * 1.65f * dt) {
                    cr.active = true;
                    cr.t = 0.0f;
                    cr.carrier_hz = 3850.0f + 850.0f * env.temperature + (ci == 0 ? -110.0f : 125.0f) + rng_.range(-65.0f, 65.0f);
                    cr.phase = 0.0f;
                    cr.syllables = 3 + static_cast<int>(rng_.next_u64() % 3ULL);
                    const float pan = (ci == 0) ? rng_.range(-0.85f, -0.20f) : rng_.range(0.20f, 0.85f);
                    const float amp = rng_.range(0.020f, 0.045f);
                    const float ang = (pan + 1.0f) * (dsp::kPi * 0.25f);
                    cr.gain_l = std::cos(ang) * amp;
                    cr.gain_r = std::sin(ang) * amp;
                }
            }
        }
    }

    void tick_micro_events(float& l, float& r, float& rev_l, float& rev_r, bool underwater) noexcept {
        // 1) Realistic water droplet (initial broadband surface tap + damped bubble plink)
        if (drip_.active) {
            drip_.elapsed += dsp::kInvSampleRate;
            drip_.env *= drip_.decay;
            if (drip_.env < 1e-5f || drip_.elapsed > 0.11f) {
                drip_.active = false;
            } else {
                // Micro-slap of droplet hitting wet limestone or pool surface in first 1.2 ms
                float slap = 0.0f;
                if (drip_.elapsed < 0.0014f) {
                    const float u = drip_.elapsed / 0.0014f;
                    slap = drip_.slap_amp * (1.0f - u) * std::exp(-2.5f * u) * rng_.bipolar();
                }
                const float f = std::min(12000.0f, drip_.f0 * (1.0f + drip_.chirp * (drip_.elapsed / 0.06f)));
                drip_.phase += dsp::kTwoPi * f * dsp::kInvSampleRate;
                if (drip_.phase > dsp::kTwoPi) drip_.phase -= dsp::kTwoPi;
                const float s = slap + (drip_.on_wet_rock ? 0.25f : 0.85f) * std::sin(drip_.phase) * drip_.env;
                const float dl = s * drip_.gain_l;
                const float dr = s * drip_.gain_r;
                l += dl;
                r += dr;
                rev_l += dl * drip_.rev_send;
                rev_r += dr * drip_.rev_send;
            }
        }

        // 2) Distant multi-syllable woodland bird phrase (air-filtered & sent to forest reverb!)
        if (phrase_.active && !underwater) {
            phrase_.note_t += dsp::kInvSampleRate;
            if (phrase_.note_t < phrase_.note_dur) {
                const float u = phrase_.note_t / phrase_.note_dur;
                const float env = std::sin(dsp::kPi * std::pow(u, 0.78f)) * std::exp(-1.1f * u);
                const float f = phrase_.cur_f_start + (phrase_.cur_f_end - phrase_.cur_f_start) * (u * u * (3.0f - 2.0f * u));
                phrase_.phase += dsp::kTwoPi * f * dsp::kInvSampleRate;
                if (phrase_.phase > dsp::kTwoPi) phrase_.phase -= dsp::kTwoPi;
                // Soft breathy syrinx tone attenuated by 25 m of forest air
                const float raw = (std::sin(phrase_.phase) * 0.84f + rng_.bipolar() * 0.06f) * env;
                const float s = bird_air_lp_.tick(raw);
                const float bl = s * phrase_.gain_l;
                const float br = s * phrase_.gain_r;
                l += bl * 0.65f;
                r += br * 0.65f;
                rev_l += bl * 1.25f;
                rev_r += br * 1.25f;
            } else if (phrase_.note_t >= phrase_.note_dur + phrase_.gap_dur) {
                ++phrase_.note_idx;
                if (phrase_.note_idx >= phrase_.total_notes) {
                    phrase_.active = false;
                } else {
                    start_next_bird_syllable();
                }
            }
        }

        // 3) Distant woodpecker drumming on hollow forest trunk
        if (pecker_.active && !underwater) {
            float exc = 0.0f;
            pecker_.timer -= dsp::kInvSampleRate;
            if (pecker_.timer <= 0.0f && pecker_.taps_left > 0) {
                exc = 1.0f;
                --pecker_.taps_left;
                pecker_.timer = pecker_.interval * rng_.range(0.94f, 1.06f);
            }
            const float y = pecker_wg_.tick(exc);
            l += y * pecker_.gain_l * 0.65f;
            r += y * pecker_.gain_r * 0.65f;
            rev_l += y * pecker_.gain_l * 1.35f;
            rev_r += y * pecker_.gain_r * 1.35f;
            if (pecker_.taps_left == 0 && pecker_.timer < -0.12f) {
                pecker_.active = false;
            }
        }

        // 4) Spatial night crickets
        if (!underwater) {
            for (int ci = 0; ci < 2; ++ci) {
                auto& cr = crickets_[ci];
                if (!cr.active) continue;
                cr.t += dsp::kInvSampleRate;
                constexpr float syl_period = 0.035f;
                const float total_dur = static_cast<float>(cr.syllables) * syl_period;
                if (cr.t >= total_dur) {
                    cr.active = false;
                } else {
                    const float bout_env = std::sin(dsp::kPi * (cr.t / total_dur));
                    const float local = std::fmod(cr.t, syl_period) / syl_period;
                    if (local < 0.54f) {
                        const float u = local / 0.54f;
                        const float env = std::sin(dsp::kPi * u) * bout_env;
                        cr.phase += dsp::kTwoPi * cr.carrier_hz * dsp::kInvSampleRate;
                        if (cr.phase > dsp::kTwoPi) cr.phase -= dsp::kTwoPi;
                        const float raw = std::sin(cr.phase) * env;
                        const float s = (ci == 0) ? cricket_air_lp_l_.tick(raw) : cricket_air_lp_r_.tick(raw);
                        l += s * cr.gain_l;
                        r += s * cr.gain_r;
                        rev_l += s * cr.gain_l * 0.35f;
                        rev_r += s * cr.gain_r * 0.35f;
                    }
                }
            }
        }
    }

    dsp::Rng rng_;
    dsp::BrownNoise brown_l_{}, brown_r_{};
    dsp::PinkNoise pink_l_{}, pink_r_{};
    dsp::VelvetCrackle leaf_crackle_l_{}, leaf_crackle_r_{};
    dsp::VelvetCrackle brook_crackle_l_{}, brook_crackle_r_{};
    dsp::Biquad wind_swell_l_{}, wind_swell_r_{};
    dsp::Biquad ridge_air_l_{}, ridge_air_r_{};
    dsp::Biquad leaf_body_l_{}, leaf_body_r_{};
    dsp::Biquad leaf_crisp_l_{}, leaf_crisp_r_{};
    dsp::AllpassDiffuser<128> canopy_ap_l_{}, canopy_ap_r_{};
    dsp::Biquad brook_f1_l_{}, brook_f1_r_{};
    dsp::Biquad brook_f2_l_{}, brook_f2_r_{};
    dsp::Biquad cave_air_lp_{};
    dsp::Biquad flight_lp_l_{}, flight_lp_r_{};
    dsp::OnePoleLP bird_air_lp_{}, cricket_air_lp_l_{}, cricket_air_lp_r_{};
    dsp::SolidBodyWaveguide pecker_wg_{};
    dsp::OnePoleLP gust_macro_lp_{}, gust_l_lp_{}, gust_r_lp_{};
    dsp::OnePoleLP brook_mod_l_{}, brook_mod_r_{};

    std::uint32_t ctrl_counter_ = 0;
    float gust_macro_ = 0.4f;
    float gust_l_ = 0.5f;
    float gust_r_ = 0.5f;
    float sm_wind_ = 0.0f;
    float sm_ridge_ = 0.0f;
    float sm_leaf_ = 0.0f;
    float sm_water_ = 0.0f;
    float sm_cave_ = 0.0f;
    float sm_speed_ = 0.0f;
    float leaf_pan_l_ = 0.707f, leaf_pan_r_ = 0.707f;
    float water_pan_l_ = 0.707f, water_pan_r_ = 0.707f;

    ActiveWaterDrip drip_{};
    ActiveBirdPhrase phrase_{};
    ActiveWoodpecker pecker_{};
    std::array<CricketVoice, 2> crickets_{};
};

} // namespace
