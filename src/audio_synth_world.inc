// Included inside src/audio.cpp — hydrodynamic water synthesis, 6-DOF structural
// collapse & impact acoustics, tactile mechanical/wooden UI sounds, and real-time
// non-looping procedural biome/weather/cave ambience.

namespace {

AudioClip synthesize_effect_variation(WorldSoundEffect eff, std::uint64_t seed) {
    dsp::Rng rng(seed);

    auto make_clip = [](std::vector<float>&& s, float peak = 0.85f, float fi_ms = 0.4f, float fo_ms = 4.0f) {
        dsp::finalize_mono_clip(s, peak, fi_ms, fo_ms);
        AudioClip c;
        c.samples = std::move(s);
        c.channels = 1;
        return c;
    };

    switch (eff) {
        case WorldSoundEffect::water_enter_small:
        case WorldSoundEffect::water_enter_medium:
        case WorldSoundEffect::water_enter_heavy: {
            const bool heavy = (eff == WorldSoundEffect::water_enter_heavy);
            const bool med   = (eff == WorldSoundEffect::water_enter_medium);
            const float dur  = heavy ? 1.15f : (med ? 0.78f : 0.50f);
            std::vector<float> out(static_cast<std::size_t>(dur * dsp::kSampleRate), 0.0f);

            dsp::PinkNoise pink;
            dsp::Biquad slap_bp, spray_hp, cav_lp;
            slap_bp.set_bandpass(heavy ? 780.0f : 1150.0f, 0.85f);
            spray_hp.set_bandpass(2850.0f, 0.95f);
            cav_lp.set_lowpass(heavy ? 115.0f : 165.0f, 1.15f);

            const float cav_delay = heavy ? rng.range(0.055f, 0.085f) : rng.range(0.025f, 0.045f);
            for (std::size_t i = 0; i < out.size(); ++i) {
                const float t = static_cast<float>(i) * dsp::kInvSampleRate;
                // Surface tension slap + upward spray plume
                const float slap_env = std::sin(dsp::kPi * std::min(1.0f, t * 45.0f)) * std::exp(-12.0f * t);
                const float spray_env = std::sin(dsp::kPi * std::min(1.0f, t * 7.5f)) *
                                        std::exp(-(heavy ? 2.8f : 4.8f) * t);
                // Hydrodynamic air-cavity pinch-off thump
                float cav_env = 0.0f;
                if (t >= cav_delay) {
                    const float tc = t - cav_delay;
                    cav_env = std::sin(dsp::kPi * std::min(1.0f, tc * 32.0f)) * std::exp(-14.0f * tc);
                }
                const float p = pink.tick(rng);
                out[i] += slap_bp.tick(p) * slap_env * 0.75f
                        + spray_hp.tick(rng.bipolar()) * spray_env * (heavy ? 0.42f : 0.28f)
                        + cav_lp.tick(rng.bipolar()) * cav_env * (heavy ? 1.35f : (med ? 0.85f : 0.42f));
            }

            // Primary cavity pinch-off large Minnaert bubbles (deep resonant "bloop/glug")
            const int big_bubbles = heavy ? 12 : (med ? 7 : 3);
            for (int b = 0; b < big_bubbles; ++b) {
                const std::size_t pos = static_cast<std::size_t>(
                    (cav_delay + rng.range(0.0f, heavy ? 0.22f : 0.10f)) * dsp::kSampleRate);
                const float r_mm = heavy ? rng.range(5.5f, 17.5f) : rng.range(3.2f, 10.5f);
                dsp::render_minnaert_bubble(
                    out, pos, r_mm, rng.range(0.18f, 0.40f), rng.range(0.28f, 0.62f), rng);
            }
            // Secondary rising bubble cloud & falling droplet shower!
            const int fine_bubbles = heavy ? 46 : (med ? 28 : 16);
            for (int b = 0; b < fine_bubbles; ++b) {
                const float u = std::pow(rng.uniform01(), 1.15f);
                const std::size_t pos = static_cast<std::size_t>((0.04f + u * (dur - 0.14f)) * dsp::kSampleRate);
                const float r_mm = rng.range(0.55f, 4.4f);
                dsp::render_minnaert_bubble(
                    out, pos, r_mm, rng.range(0.05f, 0.18f) * (1.0f - 0.5f * u), rng.range(0.25f, 0.75f), rng);
            }
            return make_clip(std::move(out), heavy ? 0.94f : (med ? 0.86f : 0.76f));
        }

        case WorldSoundEffect::water_exit: {
            const float dur = 0.72f;
            std::vector<float> out(static_cast<std::size_t>(dur * dsp::kSampleRate), 0.0f);
            dsp::PinkNoise pink;
            dsp::Biquad rush_bp;
            rush_bp.set_bandpass(rng.range(920.0f, 1480.0f), 1.1f);
            for (std::size_t i = 0; i < out.size(); ++i) {
                const float t = static_cast<float>(i) * dsp::kInvSampleRate;
                const float env = std::sin(dsp::kPi * std::min(1.0f, t * 10.0f)) * std::exp(-4.6f * t);
                out[i] += rush_bp.tick(pink.tick(rng)) * env * 0.52f;
            }
            // Dripping water streams trickling back onto surface
            for (int d = 0; d < 28; ++d) {
                const float u = rng.uniform01();
                const std::size_t pos = static_cast<std::size_t>((0.05f + u * 0.58f) * dsp::kSampleRate);
                dsp::render_minnaert_bubble(
                    out, pos, rng.range(0.55f, 3.2f), rng.range(0.06f, 0.20f) * (1.0f - 0.45f * u),
                    rng.range(0.35f, 0.82f), rng);
            }
            return make_clip(std::move(out), 0.78f);
        }

        case WorldSoundEffect::water_swim_surface:
        case WorldSoundEffect::water_swim_underwater: {
            const bool uw = (eff == WorldSoundEffect::water_swim_underwater);
            const float dur = 0.52f;
            std::vector<float> out(static_cast<std::size_t>(dur * dsp::kSampleRate), 0.0f);
            dsp::PinkNoise pink;
            dsp::Biquad sweep_bp;
            for (std::size_t i = 0; i < out.size(); ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(out.size());
                const float stroke_env = std::sin(dsp::kPi * std::pow(u, 0.72f)) * std::exp(-2.2f * u);
                if ((i & 31u) == 0) {
                    const float cf = uw ? (140.0f + 220.0f * stroke_env)
                                        : (260.0f + 580.0f * stroke_env);
                    sweep_bp.set_bandpass(cf, uw ? 1.5f : 1.15f);
                }
                out[i] += sweep_bp.tick(pink.tick(rng)) * stroke_env * 0.72f;
            }
            const int nb = uw ? 9 : 16;
            for (int b = 0; b < nb; ++b) {
                const std::size_t pos = static_cast<std::size_t>(rng.range(0.04f, 0.36f) * dsp::kSampleRate);
                const float r_mm = uw ? rng.range(2.4f, 9.5f) : rng.range(0.8f, 5.2f);
                dsp::render_minnaert_bubble(
                    out, pos, r_mm, rng.range(0.07f, 0.22f), rng.range(0.20f, 0.58f), rng);
            }
            return make_clip(std::move(out), uw ? 0.72f : 0.78f, 2.0f, 8.0f);
        }

        case WorldSoundEffect::water_submerge:
        case WorldSoundEffect::water_emerge: {
            const bool sub = (eff == WorldSoundEffect::water_submerge);
            const float dur = 0.64f;
            std::vector<float> out(static_cast<std::size_t>(dur * dsp::kSampleRate), 0.0f);
            dsp::PinkNoise pink;
            dsp::Biquad lp;
            for (std::size_t i = 0; i < out.size(); ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(out.size());
                if ((i & 31u) == 0) {
                    const float cf = sub ? (3400.0f * std::exp(-3.2f * u) + 180.0f)
                                         : (200.0f + 3200.0f * u * u);
                    lp.set_lowpass(cf, 0.9f);
                }
                const float env = std::sin(dsp::kPi * std::pow(u, 0.65f)) * std::exp(-2.0f * u);
                out[i] += lp.tick(pink.tick(rng)) * env * 0.65f;
            }
            for (int b = 0; b < 18; ++b) {
                const std::size_t pos = static_cast<std::size_t>(rng.range(0.02f, 0.48f) * dsp::kSampleRate);
                const float r_mm = sub ? rng.range(1.8f, 11.0f) : rng.range(0.6f, 4.2f);
                dsp::render_minnaert_bubble(out, pos, r_mm, rng.range(0.08f, 0.24f), 0.42f, rng);
            }
            return make_clip(std::move(out), 0.80f, 1.5f, 8.0f);
        }

        case WorldSoundEffect::water_flow_place: {
            const float dur = 0.68f;
            std::vector<float> out(static_cast<std::size_t>(dur * dsp::kSampleRate), 0.0f);
            dsp::PinkNoise pink;
            dsp::Biquad bp;
            bp.set_bandpass(rng.range(640.0f, 1080.0f), 1.0f);
            for (std::size_t i = 0; i < out.size(); ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(out.size());
                const float env = std::sin(dsp::kPi * std::min(1.0f, u * 5.0f)) * std::exp(-2.8f * u);
                out[i] += bp.tick(pink.tick(rng)) * env * 0.55f;
            }
            for (int b = 0; b < 24; ++b) {
                const std::size_t pos = static_cast<std::size_t>(rng.range(0.01f, 0.54f) * dsp::kSampleRate);
                dsp::render_minnaert_bubble(
                    out, pos, rng.range(0.75f, 7.8f), rng.range(0.08f, 0.26f), rng.range(0.25f, 0.68f), rng);
            }
            return make_clip(std::move(out), 0.82f);
        }

        case WorldSoundEffect::physics_tree_crack_fall: {
            // Authentic felling timber creak & snapping cellulose fibers!
            const float dur = 1.25f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            std::vector<float> force(n, 0.0f);

            const auto rec = get_material_recipe(AcousticMaterial::wood_timber);
            dsp::ModalBank trunk_modes;
            populate_material_modes(trunk_modes, rec, AcousticMaterial::wood_timber, rng.range(0.58f, 0.74f), rng);

            // Stage 1 (0..420 ms): Tension creak — accelerating stick-slip wood fiber pops
            float t_cur = 0.012f;
            float dt_step = rng.range(0.032f, 0.048f);
            for (int snap = 0; snap < 26 && t_cur < 0.44f; ++snap) {
                const std::size_t idx = static_cast<std::size_t>(t_cur * dsp::kSampleRate);
                const float grow = 0.25f + 0.75f * (t_cur / 0.44f);
                dsp::add_hertz_contact_pulse(
                    force, idx, rng.range(0.55f, 1.45f),
                    grow * rng.range(0.32f, 0.85f), 0.65f, rng);
                t_cur += dt_step * rng.range(0.72f, 1.18f);
                dt_step = std::max(0.0065f, dt_step * 0.91f);
            }

            // Stage 2 (420..680 ms): Major hinge tear-out crack!
            for (int tear = 0; tear < 9; ++tear) {
                const std::size_t idx = static_cast<std::size_t>(
                    rng.range(0.40f, 0.62f) * dsp::kSampleRate);
                dsp::add_hertz_contact_pulse(
                    force, idx, rng.range(0.8f, 2.2f), rng.range(0.85f, 1.55f), 0.75f, rng);
            }

            for (std::size_t i = 0; i < n; ++i) {
                out[i] += trunk_modes.tick(force[i]) * 0.92f;
            }
            // High-frequency splintering bark & trembling canopy leaves
            add_surface_granular_layer(
                out, static_cast<std::size_t>(0.18f * dsp::kSampleRate),
                0.55f, 0.65f, AcousticMaterial::wood_bark,
                get_material_recipe(AcousticMaterial::wood_bark), 1.2f, rng);
            add_surface_granular_layer(
                out, static_cast<std::size_t>(0.35f * dsp::kSampleRate),
                0.78f, 0.52f, AcousticMaterial::foliage,
                get_material_recipe(AcousticMaterial::foliage), 1.0f, rng);
            return make_clip(std::move(out), 0.92f);
        }

        case WorldSoundEffect::physics_rock_fracture: {
            const float dur = 1.05f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            std::vector<float> force(n, 0.0f);

            const auto rec = get_material_recipe(AcousticMaterial::stone);
            dsp::ModalBank rock_modes;
            populate_material_modes(rock_modes, rec, AcousticMaterial::stone, rng.range(0.48f, 0.66f), rng);

            for (int k = 0; k < 11; ++k) {
                const std::size_t idx = static_cast<std::size_t>(
                    std::pow(rng.uniform01(), 1.5f) * 0.34f * dsp::kSampleRate);
                dsp::add_hertz_contact_pulse(force, idx, rng.range(0.6f, 1.9f), rng.range(0.55f, 1.45f), 0.7f, rng);
            }
            dsp::PinkNoise pink;
            dsp::Biquad sub_lp;
            sub_lp.set_lowpass(105.0f, 1.1f);
            for (std::size_t i = 0; i < n; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(n);
                const float sub_env = std::sin(dsp::kPi * std::min(1.0f, u * 6.0f)) * std::exp(-3.8f * u);
                out[i] += rock_modes.tick(force[i]) * 0.85f + sub_lp.tick(pink.tick(rng)) * sub_env * 0.75f;
            }
            add_surface_granular_layer(out, 200, 0.65f, 0.72f, AcousticMaterial::gravel,
                                       get_material_recipe(AcousticMaterial::gravel), 1.25f, rng);
            return make_clip(std::move(out), 0.92f);
        }

        case WorldSoundEffect::physics_ice_crack: {
            const float dur = 0.95f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            std::vector<float> force(n, 0.0f);
            const auto rec = get_material_recipe(AcousticMaterial::ice);
            dsp::ModalBank ice_modes;
            populate_material_modes(ice_modes, rec, AcousticMaterial::ice, rng.range(0.55f, 0.78f), rng);
            for (int k = 0; k < 7; ++k) {
                const std::size_t idx = static_cast<std::size_t>(rng.range(0.005f, 0.28f) * dsp::kSampleRate);
                dsp::add_hertz_contact_pulse(force, idx, 0.65f, rng.range(0.6f, 1.35f), 0.6f, rng);
                add_ice_lamb_fracture_chirp(out, idx, rng.range(0.14f, 0.28f), rng.range(0.35f, 0.62f), rng);
            }
            for (std::size_t i = 0; i < n; ++i) out[i] += ice_modes.tick(force[i]) * 0.85f;
            return make_clip(std::move(out), 0.92f);
        }

        case WorldSoundEffect::physics_wood_impact:
        case WorldSoundEffect::physics_rock_impact: {
            const bool is_wood = (eff == WorldSoundEffect::physics_wood_impact);
            const float dur = 0.96f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            std::vector<float> force(n, 0.0f);

            const AcousticMaterial fam = is_wood ? AcousticMaterial::wood_timber : AcousticMaterial::stone;
            const auto rec = get_material_recipe(fam);
            dsp::ModalBank heavy_modes;
            populate_material_modes(heavy_modes, rec, fam, rng.range(0.45f, 0.65f), rng);

            dsp::add_hertz_contact_pulse(force, 96, is_wood ? 2.6f : 1.6f, 1.65f, 0.65f, rng);
            // Secondary settle thud 45..110 ms later
            const std::size_t t2 = static_cast<std::size_t>(rng.range(0.045f, 0.110f) * dsp::kSampleRate);
            dsp::add_hertz_contact_pulse(force, t2, is_wood ? 3.1f : 2.1f, 0.95f, 0.58f, rng);

            // Deep ground seismic shockwave (38..85 Hz)
            dsp::PinkNoise pink;
            dsp::Biquad sub_lp;
            sub_lp.set_lowpass(88.0f, 1.25f);
            for (std::size_t i = 0; i < n; ++i) {
                const float t = static_cast<float>(i) * dsp::kInvSampleRate;
                const float seismic = std::exp(-12.5f * t) * std::sin(dsp::kTwoPi * (44.0f + 36.0f * std::exp(-20.0f * t)) * t);
                const float rumble_env = std::sin(dsp::kPi * std::min(1.0f, t * 18.0f)) * std::exp(-5.2f * t);
                out[i] += heavy_modes.tick(force[i]) * 0.88f
                        + seismic * 0.58f
                        + sub_lp.tick(pink.tick(rng)) * rumble_env * 0.62f;
            }
            add_surface_granular_layer(
                out, 96, 0.42f, 0.72f,
                is_wood ? AcousticMaterial::wood_bark : AcousticMaterial::gravel,
                get_material_recipe(is_wood ? AcousticMaterial::wood_bark : AcousticMaterial::gravel),
                1.2f, rng);
            for (int sh = 0; sh < 5; ++sh) {
                add_bouncing_fragment(
                    out, static_cast<std::size_t>(rng.range(0.04f, 0.18f) * dsp::kSampleRate),
                    rng.range(0.20f, 0.42f), fam, rec, rng);
            }
            return make_clip(std::move(out), 0.95f);
        }

        case WorldSoundEffect::physics_canopy_crush: {
            const float dur = 0.88f;
            std::vector<float> out(static_cast<std::size_t>(dur * dsp::kSampleRate), 0.0f);
            add_surface_granular_layer(
                out, 0, 0.78f, 1.15f, AcousticMaterial::foliage,
                get_material_recipe(AcousticMaterial::foliage), 1.4f, rng);
            // Snapping branches inside the foliage crush
            const auto wrec = get_material_recipe(AcousticMaterial::wood_bark);
            for (int b = 0; b < 7; ++b) {
                add_bouncing_fragment(
                    out, static_cast<std::size_t>(rng.range(0.01f, 0.25f) * dsp::kSampleRate),
                    rng.range(0.25f, 0.52f), AcousticMaterial::wood_bark, wrec, rng);
            }
            return make_clip(std::move(out), 0.88f);
        }

        case WorldSoundEffect::physics_water_impact: {
            return synthesize_effect_variation(WorldSoundEffect::water_enter_heavy, seed ^ 0x517CC1B727220A95ULL);
        }

        case WorldSoundEffect::physics_scrape_roll: {
            const float dur = 0.62f;
            std::vector<float> out(static_cast<std::size_t>(dur * dsp::kSampleRate), 0.0f);
            dsp::PinkNoise pink;
            dsp::Biquad low_grind;
            low_grind.set_bandpass(rng.range(115.0f, 195.0f), 1.4f);
            for (std::size_t i = 0; i < out.size(); ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(out.size());
                const float env = std::sin(dsp::kPi * u) * (0.7f + 0.3f * std::sin(u * 38.0f));
                out[i] += low_grind.tick(pink.tick(rng)) * env * 0.75f;
            }
            add_surface_granular_layer(
                out, 0, dur * 0.92f, 0.68f, AcousticMaterial::gravel,
                get_material_recipe(AcousticMaterial::gravel), 0.9f, rng);
            return make_clip(std::move(out), 0.80f, 4.0f, 12.0f);
        }

        case WorldSoundEffect::physics_air_whoosh: {
            const float dur = 0.56f;
            std::vector<float> out(static_cast<std::size_t>(dur * dsp::kSampleRate), 0.0f);
            dsp::PinkNoise pink;
            dsp::Biquad vortex_bp;
            for (std::size_t i = 0; i < out.size(); ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(out.size());
                const float env = std::pow(std::sin(dsp::kPi * u), 1.6f);
                if ((i & 31u) == 0) {
                    // Doppler-like aerodynamic vortex sweep as heavy mass rushes past
                    const float cf = 150.0f + 460.0f * env * (1.2f - 0.5f * u);
                    vortex_bp.set_bandpass(cf, 1.35f);
                }
                out[i] += vortex_bp.tick(pink.tick(rng)) * env;
            }
            return make_clip(std::move(out), 0.74f, 6.0f, 12.0f);
        }

        case WorldSoundEffect::physics_grain_slide: {
            const float dur = 0.74f;
            std::vector<float> out(static_cast<std::size_t>(dur * dsp::kSampleRate), 0.0f);
            add_surface_granular_layer(
                out, 0, 0.68f, 0.85f, AcousticMaterial::sand,
                get_material_recipe(AcousticMaterial::sand), 1.0f, rng);
            add_surface_granular_layer(
                out, 240, 0.64f, 0.75f, AcousticMaterial::gravel,
                get_material_recipe(AcousticMaterial::gravel), 0.85f, rng);
            return make_clip(std::move(out), 0.80f, 3.0f, 12.0f);
        }

        case WorldSoundEffect::player_cloth_rustle: {
            const float dur = 0.22f;
            std::vector<float> out(static_cast<std::size_t>(dur * dsp::kSampleRate), 0.0f);
            dsp::PinkNoise pink;
            dsp::Biquad fabric1, fabric2;
            fabric1.set_bandpass(rng.range(950.0f, 1450.0f), 1.2f);
            fabric2.set_bandpass(rng.range(3100.0f, 4600.0f), 1.5f);
            for (std::size_t i = 0; i < out.size(); ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(out.size());
                const float env = std::sin(dsp::kPi * std::pow(u, 0.75f)) * std::exp(-2.4f * u);
                const float p = pink.tick(rng);
                out[i] += (fabric1.tick(p) * 0.65f + fabric2.tick(rng.bipolar()) * 0.28f) * env;
            }
            return make_clip(std::move(out), 0.42f, 2.0f, 6.0f);
        }

        case WorldSoundEffect::player_arm_swing: {
            const float dur = 0.19f;
            std::vector<float> out(static_cast<std::size_t>(dur * dsp::kSampleRate), 0.0f);
            dsp::PinkNoise pink;
            dsp::Biquad swish_bp;
            for (std::size_t i = 0; i < out.size(); ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(out.size());
                const float env = std::sin(dsp::kPi * std::pow(u, 0.65f)) * std::exp(-2.8f * u);
                if ((i & 15u) == 0) swish_bp.set_bandpass(280.0f + 620.0f * env, 1.3f);
                out[i] += swish_bp.tick(pink.tick(rng)) * env;
            }
            return make_clip(std::move(out), 0.46f, 1.5f, 5.0f);
        }

        case WorldSoundEffect::player_flight_toggle: {
            const float dur = 0.36f;
            std::vector<float> out(static_cast<std::size_t>(dur * dsp::kSampleRate), 0.0f);
            dsp::PinkNoise pink;
            dsp::Biquad gust_bp;
            for (std::size_t i = 0; i < out.size(); ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(out.size());
                const float env = std::sin(dsp::kPi * std::pow(u, 0.55f)) * std::exp(-2.6f * u);
                if ((i & 31u) == 0) gust_bp.set_bandpass(220.0f + 540.0f * (1.0f - 0.5f * u), 1.25f);
                out[i] += gust_bp.tick(pink.tick(rng)) * env;
            }
            return make_clip(std::move(out), 0.62f, 2.0f, 8.0f);
        }

        // --- Tactile Rosewood / Mechanical Switch / Acoustic Marimba UI Sounds (zero 8-bit beeps!) ---
        case WorldSoundEffect::ui_hover: {
            const float dur = 0.045f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f), force(n, 0.0f);
            dsp::ModalBank wood;
            wood.add_mode(640.0f, 0.022f, 0.70f);
            wood.add_mode(1420.0f, 0.015f, 0.55f);
            wood.add_mode(2680.0f, 0.009f, 0.30f);
            dsp::add_hertz_contact_pulse(force, 24, 0.65f, 1.0f, 0.15f, rng);
            for (std::size_t i = 0; i < n; ++i) out[i] = wood.tick(force[i]);
            return make_clip(std::move(out), 0.30f, 0.3f, 2.0f);
        }

        case WorldSoundEffect::ui_click:
        case WorldSoundEffect::ui_back: {
            const bool back = (eff == WorldSoundEffect::ui_back);
            const float dur = 0.095f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f), force(n, 0.0f);
            dsp::ModalBank body;
            const float p = back ? 0.78f : 1.0f;
            body.add_mode(195.0f * p, 0.042f, 0.65f);
            body.add_mode(485.0f * p, 0.036f, 0.90f);
            body.add_mode(1120.0f * p, 0.024f, 0.62f);
            body.add_mode(2340.0f * p, 0.014f, 0.38f);
            // Tactile mechanical key actuation + damped bottom-out 11 ms later
            dsp::add_hertz_contact_pulse(force, 24, 0.55f, 0.85f, 0.20f, rng);
            dsp::add_hertz_contact_pulse(force, 540, 0.95f, 1.00f, 0.15f, rng);
            for (std::size_t i = 0; i < n; ++i) out[i] = body.tick(force[i]);
            return make_clip(std::move(out), 0.62f, 0.3f, 3.0f);
        }

        case WorldSoundEffect::ui_slider_tick:
        case WorldSoundEffect::ui_hotbar_select:
        case WorldSoundEffect::ui_brush_step: {
            const float p = (eff == WorldSoundEffect::ui_brush_step) ? 1.18f
                          : (eff == WorldSoundEffect::ui_slider_tick) ? 1.32f : 0.95f;
            const float dur = 0.068f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f), force(n, 0.0f);
            dsp::ModalBank detent;
            // Precision camera-aperture mechanical detent + warm hardwood housing
            detent.add_mode(310.0f * p, 0.028f, 0.75f);
            detent.add_mode(840.0f * p, 0.020f, 0.85f);
            detent.add_mode(1960.0f * p, 0.012f, 0.52f);
            detent.add_mode(3850.0f * p, 0.007f, 0.28f);
            dsp::add_hertz_contact_pulse(force, 20, 0.48f, 1.0f, 0.18f, rng);
            for (std::size_t i = 0; i < n; ++i) out[i] = detent.tick(force[i]);
            return make_clip(std::move(out), 0.48f, 0.3f, 2.5f);
        }

        case WorldSoundEffect::ui_catalog_open:
        case WorldSoundEffect::ui_catalog_close: {
            const bool open = (eff == WorldSoundEffect::ui_catalog_open);
            const float dur = 0.18f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f), force(n, 0.0f);
            // Wooden drafting case / satchel latch + soft leather slide
            dsp::ModalBank box;
            const float f0 = open ? 260.0f : 210.0f;
            const float f1 = open ? 390.0f : 295.0f;
            box.add_mode(f0, 0.065f, 0.80f);
            box.add_mode(f0 * 2.42f, 0.042f, 0.60f);
            dsp::add_hertz_contact_pulse(force, 48, 1.1f, 0.75f, 0.25f, rng);

            dsp::ModalBank latch;
            latch.add_mode(f1, 0.075f, 0.85f);
            latch.add_mode(f1 * 2.68f, 0.045f, 0.55f);
            std::vector<float> force2(n, 0.0f);
            dsp::add_hertz_contact_pulse(force2, 1650, 0.85f, 0.90f, 0.20f, rng);

            dsp::PinkNoise pink;
            dsp::Biquad leather_bp;
            leather_bp.set_bandpass(open ? 1250.0f : 920.0f, 1.3f);
            for (std::size_t i = 0; i < n; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(n);
                const float slide_env = std::sin(dsp::kPi * std::min(1.0f, u * 2.2f)) * std::exp(-3.5f * u);
                out[i] = box.tick(force[i]) + latch.tick(force2[i]) + leather_bp.tick(pink.tick(rng)) * slide_env * 0.28f;
            }
            return make_clip(std::move(out), 0.58f, 0.5f, 4.0f);
        }

        case WorldSoundEffect::ui_pick_block: {
            const float dur = 0.13f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f), force(n, 0.0f);
            dsp::ModalBank marimba;
            // Warm rosewood marimba bar (1 : 3.98 : 9.25 tuned arch-cut bar ratios!)
            marimba.add_mode(440.0f, 0.095f, 0.90f);
            marimba.add_mode(440.0f * 3.98f, 0.048f, 0.45f);
            marimba.add_mode(440.0f * 9.25f, 0.018f, 0.18f);
            dsp::add_hertz_contact_pulse(force, 24, 1.35f, 1.0f, 0.12f, rng);
            for (std::size_t i = 0; i < n; ++i) out[i] = marimba.tick(force[i]);
            return make_clip(std::move(out), 0.54f, 0.4f, 4.0f);
        }

        case WorldSoundEffect::ui_chat_message: {
            const float dur = 0.34f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f), f1(n, 0.0f), f2(n, 0.0f);
            dsp::ModalBank bar1, bar2;
            bar1.add_mode(523.25f, 0.22f, 0.85f);
            bar1.add_mode(523.25f * 3.99f, 0.08f, 0.32f);
            bar2.add_mode(659.25f, 0.25f, 0.85f);
            bar2.add_mode(659.25f * 3.99f, 0.09f, 0.32f);
            dsp::add_hertz_contact_pulse(f1, 48, 1.6f, 0.85f, 0.08f, rng);
            dsp::add_hertz_contact_pulse(f2, 2600, 1.6f, 0.95f, 0.08f, rng);
            for (std::size_t i = 0; i < n; ++i) out[i] = bar1.tick(f1[i]) + bar2.tick(f2[i]);
            return make_clip(std::move(out), 0.48f, 0.5f, 8.0f);
        }

        case WorldSoundEffect::ui_world_enter:
        default: {
            // Warm, organic acoustic plucked-harp / wooden resonance chord welcoming the player into the world
            const float dur = 1.45f;
            const std::size_t n = static_cast<std::size_t>(dur * dsp::kSampleRate);
            std::vector<float> out(n, 0.0f);
            static constexpr std::array<float, 4> notes = {220.0f, 329.63f, 440.0f, 659.25f}; // A3 - E4 - A4 - E5
            for (std::size_t ni = 0; ni < notes.size(); ++ni) {
                std::vector<float> f(n, 0.0f);
                dsp::ModalBank str_modes;
                const float f0 = notes[ni];
                // Stiff acoustic guitar/harp string partials with soundboard body coupling (f_k = k*f0*sqrt(1 + B*k^2))
                const float B = 0.00035f;
                for (int k = 1; k <= 9; ++k) {
                    const float fk = f0 * float(k) * std::sqrt(1.0f + B * float(k * k));
                    if (fk > 14000.0f) break;
                    const float t60 = 1.15f / std::pow(float(k), 0.85f);
                    str_modes.add_mode(fk, t60, 0.85f / std::pow(float(k), 0.78f));
                }
                const std::size_t onset = static_cast<std::size_t>((0.01f + float(ni) * 0.075f) * dsp::kSampleRate);
                dsp::add_hertz_contact_pulse(f, onset, 2.2f, 0.65f, 0.10f, rng);
                for (std::size_t i = onset; i < n; ++i) out[i] += str_modes.tick(f[i]) * 0.45f;
            }
            return make_clip(std::move(out), 0.56f, 1.0f, 25.0f);
        }
    }
}

// Continuous, zero-loop real-time environmental ambience synthesizer running at 48 kHz stereo:
//   - Multi-band valley & alpine wind with stereo gust eddies + flight air-rush
//   - Spatially localized broadleaf & pine-needle canopy rustling driven by wind gusts
//   - Spatially localized river/lake stream murmur with stochastic Minnaert micro-bubbles
//   - Underground cavern acoustics with realistic resonant stalactite water droplets,
//     glacial ice creaks, and deep volcanic basalt rumble
//   - Subtle syrinx-modeled woodland birds (daytime) & biophysical cricket stridulation (warm dusk/night)
class RealtimeAmbienceSynth {
public:
    RealtimeAmbienceSynth() noexcept : rng_(0xA7B1E4CE5EED1234ULL) {
        wind_low_l_.set_lowpass(190.0f, 0.85f);
        wind_low_r_.set_lowpass(190.0f, 0.85f);
        wind_mid_l_.set_bandpass(460.0f, 1.6f);
        wind_mid_r_.set_bandpass(510.0f, 1.6f);
        ridge_whistle_l_.set_bandpass(980.0f, 4.2f);
        ridge_whistle_r_.set_bandpass(1120.0f, 4.2f);

        leaf_bp_l_.set_bandpass(3100.0f, 1.15f);
        leaf_bp_r_.set_bandpass(3450.0f, 1.15f);
        needle_bp_l_.set_bandpass(5200.0f, 1.65f);
        needle_bp_r_.set_bandpass(5650.0f, 1.65f);

        stream_bp_l_.set_bandpass(740.0f, 0.90f);
        stream_bp_r_.set_bandpass(860.0f, 0.90f);
        cave_hum_lp_.set_lowpass(82.0f, 1.2f);
        flight_rush_bp_l_.set_bandpass(380.0f, 1.0f);
        flight_rush_bp_r_.set_bandpass(420.0f, 1.0f);

        gust_l_lp_.set_cutoff(0.45f);
        gust_r_lp_.set_cutoff(0.42f);
        gust_slow_lp_.set_cutoff(0.11f);
        env_smooth_.set_cutoff(1.8f);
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

        // Update slow atmospheric turbulence modulators every 64 samples (~750 Hz control rate)
        if ((ctrl_counter_++ & 63u) == 0u) {
            gust_macro_ = std::clamp(0.48f + 0.52f * gust_slow_lp_.tick(rng_.bipolar() * 2.4f), 0.08f, 1.25f);
            gust_l_ = std::clamp(0.55f + 0.45f * gust_l_lp_.tick(rng_.bipolar() * 2.2f), 0.10f, 1.35f);
            gust_r_ = std::clamp(0.55f + 0.45f * gust_r_lp_.tick(rng_.bipolar() * 2.2f), 0.10f, 1.35f);

            const float alt_norm = std::clamp((env.altitude_m - 12.0f) / 140.0f, 0.0f, 1.0f);
            sm_wind_   += 0.03f * (env.wind_exposure * env.sky_openness * (0.28f + 0.72f * alt_norm) - sm_wind_);
            sm_ridge_  += 0.03f * (env.wind_exposure * env.sky_openness * alt_norm * alt_norm - sm_ridge_);
            sm_leaf_   += 0.03f * (env.wood_foliage_ratio * env.sky_openness - sm_leaf_);
            sm_conif_  += 0.03f * (env.conifer_ratio - sm_conif_);
            sm_water_  += 0.03f * (env.water_proximity - sm_water_);
            sm_cave_   += 0.03f * (env.cave_enclosure * (1.0f - env.sky_openness) - sm_cave_);
            sm_speed_  += 0.05f * (std::clamp((env.player_air_speed - 55.0f) / 220.0f, 0.0f, 1.0f) - sm_speed_);

            // Slowly modulate wind formant center frequencies with gust velocity!
            const float gust_vel = gust_macro_ * (0.7f + 0.6f * alt_norm);
            wind_mid_l_.set_bandpass(320.0f + 340.0f * gust_vel, 1.55f);
            wind_mid_r_.set_bandpass(360.0f + 360.0f * gust_vel, 1.55f);
            ridge_whistle_l_.set_bandpass(780.0f + 520.0f * gust_l_, 4.6f);
            ridge_whistle_r_.set_bandpass(860.0f + 540.0f * gust_r_, 4.6f);

            // Compute stereo balance for localized foliage & water relative to listener.right
            auto compute_pan = [&](const AudioVec3& dir, float& wl, float& wr) noexcept {
                const double dot_r = dir.x * listener.right.x + dir.y * listener.right.y + dir.z * listener.right.z;
                const float pan = std::clamp(static_cast<float>(dot_r) * 0.65f, -0.75f, 0.75f);
                const float angle = (pan + 1.0f) * (dsp::kPi * 0.25f);
                wl = std::cos(angle);
                wr = std::sin(angle);
            };
            compute_pan(env.foliage_dir, leaf_pan_l_, leaf_pan_r_);
            compute_pan(env.water_dir, water_pan_l_, water_pan_r_);

            // Schedule stochastic wildlife / cave micro-events (droplets, distant birds, crickets)
            schedule_micro_events(env);
        }

        const float pn_l = pink_l_.tick(rng_);
        const float pn_r = pink_r_.tick(rng_);

        float l = 0.0f;
        float r = 0.0f;
        float rev_l = 0.0f;
        float rev_r = 0.0f;

        // 1) Valley & High-Altitude Mountain Wind
        if (sm_wind_ > 0.002f && !listener.underwater) {
            const float gl = sm_wind_ * gust_macro_ * gust_l_;
            const float gr = sm_wind_ * gust_macro_ * gust_r_;
            l += (wind_low_l_.tick(pn_l) * 0.085f + wind_mid_l_.tick(pn_l) * 0.052f) * gl;
            r += (wind_low_r_.tick(pn_r) * 0.085f + wind_mid_r_.tick(pn_r) * 0.052f) * gr;
            if (sm_ridge_ > 0.005f) {
                l += ridge_whistle_l_.tick(pn_l) * (0.028f * sm_ridge_ * gust_l_);
                r += ridge_whistle_r_.tick(pn_r) * (0.028f * sm_ridge_ * gust_r_);
            }
        }

        // 2) Aerodynamic wind rush past player's ears during high-speed flight / free-fall
        if (sm_speed_ > 0.003f && !listener.underwater) {
            const float w = sm_speed_ * sm_speed_ * 0.14f;
            l += flight_rush_bp_l_.tick(pn_l) * w;
            r += flight_rush_bp_r_.tick(pn_r) * w;
        }

        // 3) Localized 3D Forest Canopy Rustling (broadleaf vs pine/spruce needles!)
        if (sm_leaf_ > 0.003f && !listener.underwater) {
            const float breeze = (0.28f + 0.72f * gust_macro_) * sm_leaf_;
            const float broad = 1.0f - sm_conif_;
            const float rustle_l = leaf_bp_l_.tick(pn_l) * broad + needle_bp_l_.tick(pn_l) * sm_conif_ * 0.78f;
            const float rustle_r = leaf_bp_r_.tick(pn_r) * broad + needle_bp_r_.tick(pn_r) * sm_conif_ * 0.78f;
            l += rustle_l * breeze * leaf_pan_l_ * 0.085f;
            r += rustle_r * breeze * leaf_pan_r_ * 0.085f;
        }

        // 4) Localized 3D River / Shore Stream Murmur
        if (sm_water_ > 0.003f) {
            const float lap_l = 0.65f + 0.35f * gust_l_;
            const float lap_r = 0.65f + 0.35f * gust_r_;
            const float wl = stream_bp_l_.tick(pn_l) * sm_water_ * water_pan_l_ * lap_l * 0.055f;
            const float wr = stream_bp_r_.tick(pn_r) * sm_water_ * water_pan_r_ * lap_r * 0.055f;
            l += wl;
            r += wr;
        }

        // 5) Deep Underground Cavern Air / Volcanic Rumble / Underwater Hydrostatic Pressure
        if (listener.underwater) {
            const float uw_hum = cave_hum_lp_.tick(pn_l + pn_r) * 0.075f;
            l += uw_hum;
            r += uw_hum;
        } else if (sm_cave_ > 0.02f) {
            const float depth_gain = env.volcanic_depths ? 0.095f : 0.032f;
            const float hum = cave_hum_lp_.tick(pn_l) * sm_cave_ * depth_gain;
            l += hum;
            r += hum * 0.94f;
        }

        // 6) Render active real-time physical micro-events (stalactite water drops, syrinx birds, crickets!)
        tick_micro_events(l, r, rev_l, rev_r, listener.underwater);

        out_l = l * gain_scale;
        out_r = r * gain_scale;
        reverb_send_l = rev_l * gain_scale;
        reverb_send_r = rev_r * gain_scale;
    }

private:
    struct ActiveBubbleDrop {
        bool active = false;
        float phase = 0.0f;
        float f0 = 900.0f;
        float chirp = 0.45f;
        float env = 0.0f;
        float decay = 0.9992f;
        float elapsed = 0.0f;
        float gain_l = 0.0f;
        float gain_r = 0.0f;
        float rev_send = 0.0f;
    };

    struct ActiveBirdNote {
        bool active = false;
        float t = 0.0f;
        float dur = 0.14f;
        float f_start = 2400.0f;
        float f_end = 3100.0f;
        float fm_rate = 28.0f;
        float fm_depth = 0.04f;
        float phase1 = 0.0f;
        float phase2 = 0.0f;
        float gain_l = 0.0f;
        float gain_r = 0.0f;
    };

    struct ActiveCricketBout {
        bool active = false;
        float t = 0.0f;
        float carrier_hz = 4350.0f;
        float phase = 0.0f;
        int syllables_total = 4;
        float gain_l = 0.0f;
        float gain_r = 0.0f;
    };

    void schedule_micro_events(const AudioEnvironmentState& env) noexcept {
        // Called at 750 Hz (dt = 64 / 48000 = 0.001333 s)
        constexpr float dt = 64.0f * dsp::kInvSampleRate;

        // A) Stream micro-bubbles & cave stalactite droplets!
        if (!drop_.active) {
            const float stream_rate = sm_water_ * 4.5f; // gentle babbling brook bubbles
            const float cave_drip_rate = sm_cave_ * (1.0f - env.ice_wall_ratio * 0.6f) * 0.42f;
            const float rate = stream_rate + cave_drip_rate;
            if (rate > 0.01f && rng_.uniform01() < rate * dt) {
                const bool is_cave_drip = (rng_.uniform01() * rate < cave_drip_rate);
                drop_.active = true;
                drop_.phase = rng_.range(0.0f, dsp::kTwoPi);
                const float r_mm = is_cave_drip ? rng_.range(1.6f, 4.2f) : rng_.range(0.8f, 3.8f);
                drop_.f0 = 3260.0f / r_mm;
                drop_.chirp = is_cave_drip ? rng_.range(0.45f, 0.85f) : rng_.range(0.20f, 0.55f);
                drop_.env = is_cave_drip ? rng_.range(0.045f, 0.095f) : rng_.range(0.012f, 0.034f);
                drop_.decay = is_cave_drip ? 0.99935f : 0.9989f;
                drop_.elapsed = 0.0f;
                const float pan = is_cave_drip ? rng_.range(-0.85f, 0.85f) : rng_.range(-0.55f, 0.55f);
                const float ang = (pan + 1.0f) * (dsp::kPi * 0.25f);
                drop_.gain_l = std::cos(ang) * (is_cave_drip ? 1.0f : water_pan_l_);
                drop_.gain_r = std::sin(ang) * (is_cave_drip ? 1.0f : water_pan_r_);
                drop_.rev_send = is_cave_drip ? 1.35f : 0.25f;
            }
        }

        // B) Distant woodland / meadow syrinx songbird notes during pleasant daytime
        if (!bird_.active && env.sky_openness > 0.55f && env.day_factor > 0.35f &&
            env.temperature > 0.22f && env.temperature < 0.88f) {
            const float bird_rate = (0.08f + 0.55f * sm_leaf_) * env.day_factor;
            if (rng_.uniform01() < bird_rate * dt) {
                bird_.active = true;
                bird_.t = 0.0f;
                bird_.dur = rng_.range(0.09f, 0.22f);
                bird_.f_start = rng_.range(2150.0f, 3850.0f);
                bird_.f_end = bird_.f_start * rng_.range(0.76f, 1.32f);
                bird_.fm_rate = rng_.range(18.0f, 52.0f);
                bird_.fm_depth = rng_.range(0.015f, 0.065f);
                bird_.phase1 = 0.0f;
                bird_.phase2 = 0.0f;
                const float pan = rng_.range(-0.85f, 0.85f);
                const float dist_amp = rng_.range(0.010f, 0.028f);
                const float ang = (pan + 1.0f) * (dsp::kPi * 0.25f);
                bird_.gain_l = std::cos(ang) * dist_amp;
                bird_.gain_r = std::sin(ang) * dist_amp;
            }
        }

        // C) Warm dusk/night meadow & forest cricket stridulation (4.1..4.8 kHz wing-file syllables!)
        if (!cricket_.active && env.sky_openness > 0.55f && env.day_factor < 0.45f &&
            env.temperature > 0.36f && env.humidity > 0.25f) {
            const float night_f = 1.0f - env.day_factor * 2.0f;
            const float c_rate = std::max(0.0f, night_f) * 1.35f;
            if (rng_.uniform01() < c_rate * dt) {
                cricket_.active = true;
                cricket_.t = 0.0f;
                cricket_.carrier_hz = 3950.0f + 950.0f * env.temperature + rng_.range(-140.0f, 140.0f);
                cricket_.phase = 0.0f;
                cricket_.syllables_total = 3 + static_cast<int>(rng_.next_u64() % 3u);
                const float pan = rng_.range(-0.90f, 0.90f);
                const float amp = rng_.range(0.007f, 0.019f);
                const float ang = (pan + 1.0f) * (dsp::kPi * 0.25f);
                cricket_.gain_l = std::cos(ang) * amp;
                cricket_.gain_r = std::sin(ang) * amp;
            }
        }
    }

    void tick_micro_events(float& l, float& r, float& rev_l, float& rev_r, bool underwater) noexcept {
        if (drop_.active) {
            drop_.elapsed += dsp::kInvSampleRate;
            drop_.env *= drop_.decay;
            if (drop_.env < 1e-5f || drop_.elapsed > 0.22f) {
                drop_.active = false;
            } else {
                const float f = std::min(16000.0f, drop_.f0 * (1.0f + drop_.chirp * drop_.elapsed * 8.0f));
                drop_.phase += dsp::kTwoPi * f * dsp::kInvSampleRate;
                if (drop_.phase > dsp::kTwoPi) drop_.phase -= dsp::kTwoPi;
                const float s = std::sin(drop_.phase) * drop_.env;
                const float dl = s * drop_.gain_l;
                const float dr = s * drop_.gain_r;
                l += dl;
                r += dr;
                rev_l += dl * drop_.rev_send;
                rev_r += dr * drop_.rev_send;
            }
        }

        if (bird_.active && !underwater) {
            bird_.t += dsp::kInvSampleRate;
            if (bird_.t >= bird_.dur) {
                bird_.active = false;
            } else {
                const float u = bird_.t / bird_.dur;
                // Dual-bronchus avian syrinx physical model: smooth pressure envelope + subtle second bronchus detune
                const float env = std::pow(std::sin(dsp::kPi * u), 1.4f);
                const float glide = bird_.f_start + (bird_.f_end - bird_.f_start) * (u * u * (3.0f - 2.0f * u));
                const float vib = 1.0f + bird_.fm_depth * std::sin(dsp::kTwoPi * bird_.fm_rate * bird_.t);
                const float f1 = glide * vib;
                const float f2 = f1 * 1.006f;
                bird_.phase1 += dsp::kTwoPi * f1 * dsp::kInvSampleRate;
                bird_.phase2 += dsp::kTwoPi * f2 * dsp::kInvSampleRate;
                if (bird_.phase1 > dsp::kTwoPi) bird_.phase1 -= dsp::kTwoPi;
                if (bird_.phase2 > dsp::kTwoPi) bird_.phase2 -= dsp::kTwoPi;
                const float s = (0.72f * std::sin(bird_.phase1) + 0.18f * std::sin(2.0f * bird_.phase1) +
                                 0.10f * std::sin(bird_.phase2)) * env;
                const float bl = s * bird_.gain_l;
                const float br = s * bird_.gain_r;
                l += bl;
                r += br;
                rev_l += bl * 0.85f;
                rev_r += br * 0.85f;
            }
        }

        if (cricket_.active && !underwater) {
            cricket_.t += dsp::kInvSampleRate;
            constexpr float syl_period = 0.034f; // ~29 Hz wing-closing rate
            const float total_dur = static_cast<float>(cricket_.syllables_total) * syl_period;
            if (cricket_.t >= total_dur) {
                cricket_.active = false;
            } else {
                const float local = std::fmod(cricket_.t, syl_period) / syl_period;
                // Wing scraper open during second half of cycle
                if (local < 0.58f) {
                    const float u = local / 0.58f;
                    const float env = std::sin(dsp::kPi * u);
                    cricket_.phase += dsp::kTwoPi * cricket_.carrier_hz * dsp::kInvSampleRate;
                    if (cricket_.phase > dsp::kTwoPi) cricket_.phase -= dsp::kTwoPi;
                    const float s = (0.82f * std::sin(cricket_.phase) + 0.18f * std::sin(2.0f * cricket_.phase)) * env;
                    l += s * cricket_.gain_l;
                    r += s * cricket_.gain_r;
                }
            }
        }
    }

    dsp::Rng rng_;
    dsp::PinkNoise pink_l_{}, pink_r_{};
    dsp::Biquad wind_low_l_{}, wind_low_r_{};
    dsp::Biquad wind_mid_l_{}, wind_mid_r_{};
    dsp::Biquad ridge_whistle_l_{}, ridge_whistle_r_{};
    dsp::Biquad leaf_bp_l_{}, leaf_bp_r_{};
    dsp::Biquad needle_bp_l_{}, needle_bp_r_{};
    dsp::Biquad stream_bp_l_{}, stream_bp_r_{};
    dsp::Biquad cave_hum_lp_{};
    dsp::Biquad flight_rush_bp_l_{}, flight_rush_bp_r_{};
    dsp::OnePoleLP gust_l_lp_{}, gust_r_lp_{}, gust_slow_lp_{}, env_smooth_{};

    std::uint32_t ctrl_counter_ = 0;
    float gust_macro_ = 0.5f;
    float gust_l_ = 0.5f;
    float gust_r_ = 0.5f;
    float sm_wind_ = 0.0f;
    float sm_ridge_ = 0.0f;
    float sm_leaf_ = 0.0f;
    float sm_conif_ = 0.0f;
    float sm_water_ = 0.0f;
    float sm_cave_ = 0.0f;
    float sm_speed_ = 0.0f;
    float leaf_pan_l_ = 0.707f, leaf_pan_r_ = 0.707f;
    float water_pan_l_ = 0.707f, water_pan_r_ = 0.707f;

    ActiveBubbleDrop drop_{};
    ActiveBirdNote bird_{};
    ActiveCricketBout cricket_{};
};

} // namespace
