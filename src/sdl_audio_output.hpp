#pragma once
#include "voxgie/audio.hpp"
#include "voxgie/entity_interpolation.hpp"
#include "voxgie/entity_replica.hpp"
#include "voxgie/player.hpp"
#include "voxgie/player_interpolation.hpp"
#include "voxgie/world.hpp"

#include <SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace voxgie {

// Thin RAII wrapper over SDL2 Audio callback feeding voxgie::AudioEngine at 48 kHz float32 stereo.
// Gracefully degrades to silent no-op if a headless machine/CI runner has no audio hardware.
class SdlAudioOutput {
public:
    SdlAudioOutput() = default;
    ~SdlAudioOutput() { shutdown(); }

    SdlAudioOutput(const SdlAudioOutput&) = delete;
    SdlAudioOutput& operator=(const SdlAudioOutput&) = delete;

    bool start(AudioEngine* engine) noexcept {
        shutdown();
        if (!engine) return false;
        engine_ = engine;

        if ((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) == 0) {
            if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
                last_error_ = SDL_GetError() ? SDL_GetError() : "SDL_INIT_AUDIO failed";
                return false;
            }
            owns_subsystem_ = true;
        }

        SDL_AudioSpec desired{};
        desired.freq = AudioEngine::kSampleRate;
        desired.format = AUDIO_F32SYS;
        desired.channels = 2;
        desired.samples = 1024; // ~21.3 ms low-latency buffer at 48 kHz
        desired.callback = &SdlAudioOutput::sdl_callback;
        desired.userdata = this;

        SDL_AudioSpec obtained{};
        // Disallow format/channel/frequency mismatch so SDL2 transparently converts if OS device is 44.1/96 kHz!
        device_ = SDL_OpenAudioDevice(nullptr, 0, &desired, &obtained, SDL_AUDIO_ALLOW_SAMPLES_CHANGE);
        if (device_ == 0) {
            last_error_ = SDL_GetError() ? SDL_GetError() : "SDL_OpenAudioDevice failed";
            if (owns_subsystem_) {
                SDL_QuitSubSystem(SDL_INIT_AUDIO);
                owns_subsystem_ = false;
            }
            return false;
        }

        if (const char* drv = SDL_GetCurrentAudioDriver()) driver_name_ = drv;
        buffer_frames_ = obtained.samples;
        SDL_PauseAudioDevice(device_, 0);
        return true;
    }

    void shutdown() noexcept {
        if (device_ != 0) {
            SDL_CloseAudioDevice(device_);
            device_ = 0;
        }
        if (owns_subsystem_) {
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
            owns_subsystem_ = false;
        }
        engine_ = nullptr;
    }

    bool active() const noexcept { return device_ != 0; }
    const std::string& driver_name() const noexcept { return driver_name_; }
    const std::string& last_error() const noexcept { return last_error_; }
    std::uint32_t buffer_frames() const noexcept { return buffer_frames_; }

private:
    static void SDLCALL sdl_callback(void* userdata, Uint8* stream, int len) noexcept {
        auto* self = static_cast<SdlAudioOutput*>(userdata);
        if (!self || !self->engine_ || !stream || len <= 0) return;
        const std::size_t total_floats = static_cast<std::size_t>(len) / sizeof(float);
        const std::size_t frames = total_floats / 2;
        self->engine_->mix_stereo(reinterpret_cast<float*>(stream), frames);
    }

    AudioEngine* engine_ = nullptr;
    SDL_AudioDeviceID device_ = 0;
    bool owns_subsystem_ = false;
    std::uint32_t buffer_frames_ = 0;
    std::string driver_name_;
    std::string last_error_;
};

// Intelligent acoustic coordinator bridging gameplay, all 37 block materials,
// R0..R10 brush excavation, water hydrodynamics, 6-DOF rigid-body collapses/impacts,
// remote multiplayer avatars, voxel ray occlusion, and environmental biome/cave acoustics.
class WorldAudioDirector {
public:
    explicit WorldAudioDirector(AudioEngine* engine = nullptr) noexcept : engine_(engine) {}

    void set_engine(AudioEngine* engine) noexcept { engine_ = engine; }

    void reset_session() noexcept {
        initialized_player_ = false;
        welcomed_world_ = false;
        prev_grounded_ = true;
        prev_flying_ = false;
        prev_in_water_ = false;
        prev_underwater_ = false;
        peak_fall_speed_ = 0.0;
        prev_walk_cos_ = 1.0;
        step_cooldown_ = 0.0;
        swim_stroke_timer_ = 0.0;
        env_scan_timer_ = 99.0;
        grain_sound_cooldown_ = 0.0;
        tracked_entities_.clear();
        remote_states_.clear();
        entities_primed_ = false;
        world_age_sec_ = 0.0;
    }

    // Fast voxel line-of-sight occlusion query between a 3D sound source and the listener's ears.
    template <class CacheType>
    static float compute_voxel_occlusion(const CacheType& cache,
                                         AudioVec3 ear,
                                         AudioVec3 src) noexcept {
        const double dx = src.x - ear.x;
        const double dy = src.y - ear.y;
        const double dz = src.z - ear.z;
        const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (dist < 4.5) return 0.0f;

        const int steps = std::clamp(static_cast<int>(dist * 0.35), 4, 24);
        const double inv_steps = 1.0 / static_cast<double>(steps);
        float solid_acc = 0.0f;
        // Skip endpoints (step 1 .. steps-1) so surface impacts right on a wall face aren't self-occluded!
        for (int s = 1; s < steps; ++s) {
            const double t = static_cast<double>(s) * inv_steps;
            if (dist * (1.0 - t) < 1.8) break;
            const Vec3 cell{
                static_cast<std::int64_t>(std::floor(ear.x + dx * t)),
                static_cast<std::int64_t>(std::floor(ear.y + dy * t)),
                static_cast<std::int64_t>(std::floor(ear.z + dz * t))
            };
            if (!valid_voxel_position(cell)) continue;
            const auto a = address_of(cell);
            const auto* ch = cache.get(a.chunk);
            if (!ch || ch->empty) continue;
            const Voxel v = material_of(ch->blocks[index(a.x, a.y, a.z)]);
            if (v == air || v == water) continue;
            if (is_foliage(v)) {
                solid_acc += 0.04f;
            } else if (v >= red_lamp && v <= blue_lamp) {
                solid_acc += 0.14f;
            } else {
                solid_acc += 0.24f;
            }
            if (solid_acc >= 1.0f) return 1.0f;
        }
        return std::clamp(solid_acc, 0.0f, 1.0f);
    }

    template <class CacheType>
    static Voxel sample_voxel_safe(const CacheType& cache, Vec3 cell) noexcept {
        if (!valid_voxel_position(cell)) return air;
        const auto a = address_of(cell);
        const auto* ch = cache.get(a.chunk);
        if (!ch || ch->empty) return air;
        return material_of(ch->blocks[index(a.x, a.y, a.z)]);
    }

    template <class CacheType>
    static Voxel find_support_material(const CacheType& cache,
                                       const std::vector<const EntityReplica*>& nearby_entities,
                                       Point feet) noexcept {
        static constexpr std::array<std::pair<double, double>, 5> offsets = {{
            {0.0, 0.0}, {2.2, 0.0}, {-2.2, 0.0}, {0.0, 2.2}, {0.0, -2.2}
        }};
        for (const auto& [ox, oz] : offsets) {
            const Vec3 under{
                static_cast<std::int64_t>(std::floor(feet.x + ox)),
                static_cast<std::int64_t>(std::floor(feet.y - 0.18)),
                static_cast<std::int64_t>(std::floor(feet.z + oz))
            };
            const Voxel v = sample_voxel_safe(cache, under);
            if (v != air && v != water) return v;
            for (const EntityReplica* ent : nearby_entities) {
                if (ent && ent->intersects_cell(under)) {
                    if (!ent->cells().empty()) return material_of(ent->cells().begin()->second);
                    return stone;
                }
            }
        }
        return grass;
    }

    template <class CacheType>
    void on_block_break(const CacheType& cache,
                        AudioVec3 ear,
                        const EntityReplica* hit_entity,
                        Vec3 hit_cell,
                        Vec3 hit_local,
                        Voxel center_voxel,
                        int brush_radius) {
        if (!engine_ || !engine_->initialized()) return;
        const AudioVec3 src{
            static_cast<double>(hit_cell.x) + 0.5,
            static_cast<double>(hit_cell.y) + 0.5,
            static_cast<double>(hit_cell.z) + 0.5
        };
        const float occ = compute_voxel_occlusion(cache, ear, src) * 0.5f;

        SoundPlayParams p{};
        p.position = src;
        p.spatial = true;
        p.occlusion = occ;
        p.ref_distance = 22.0f + float(brush_radius) * 6.0f;
        p.max_distance = 520.0f + float(brush_radius) * 45.0f;
        p.gain = std::clamp(0.88f + 0.045f * float(brush_radius), 0.85f, 1.32f);
        p.pitch = std::clamp(1.02f - 0.028f * float(brush_radius), 0.72f, 1.08f);
        engine_->play_voxel_action(material_of(center_voxel), MaterialSoundAction::block_break, p);

        // For sphere brushes R >= 1, sample secondary materials inside the sphere (e.g. leaves + bark + soil)
        // and trigger a physical debris cascade for R >= 2!
        if (brush_radius >= 1) {
            const AcousticMaterial primary_fam = classify_voxel_acoustics(center_voxel).family;
            AcousticMaterial secondary_fam = primary_fam;
            Voxel secondary_vox = air;
            static constexpr std::array<Vec3, 6> dirs = {{
                {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}
            }};
            for (const Vec3& d : dirs) {
                const Vec3 probe{
                    hit_cell.x + d.x * std::max(1, brush_radius / 2),
                    hit_cell.y + d.y * std::max(1, brush_radius / 2),
                    hit_cell.z + d.z * std::max(1, brush_radius / 2)
                };
                Voxel pv = air;
                if (hit_entity) {
                    const Vec3 lp{
                        hit_local.x + d.x * std::max(1, brush_radius / 2),
                        hit_local.y + d.y * std::max(1, brush_radius / 2),
                        hit_local.z + d.z * std::max(1, brush_radius / 2)
                    };
                    pv = material_of(hit_entity->voxel_at(lp));
                } else {
                    pv = sample_voxel_safe(cache, probe);
                }
                if (pv != air && pv != water) {
                    const auto fam = classify_voxel_acoustics(pv).family;
                    if (fam != primary_fam) {
                        secondary_fam = fam;
                        secondary_vox = pv;
                        break;
                    }
                }
            }
            if (secondary_vox != air) {
                SoundPlayParams sp = p;
                sp.gain *= 0.68f;
                engine_->play_voxel_action(secondary_vox, MaterialSoundAction::block_break, sp);
            }
            if (brush_radius >= 2) {
                SoundPlayParams dp = p;
                dp.gain = std::clamp(0.45f + 0.085f * float(brush_radius), 0.50f, 1.25f);
                dp.pitch = std::clamp(1.05f - 0.035f * float(brush_radius), 0.65f, 1.0f);
                dp.max_distance = 900.0f;
                engine_->play_voxel_action(center_voxel, MaterialSoundAction::debris_cascade, dp);
            }
        }
    }

    template <class CacheType>
    void on_block_place(const CacheType& cache,
                        AudioVec3 ear,
                        Vec3 place_cell,
                        Voxel placed_material,
                        int brush_radius) {
        if (!engine_ || !engine_->initialized()) return;
        const AudioVec3 src{
            static_cast<double>(place_cell.x) + 0.5,
            static_cast<double>(place_cell.y) + 0.5,
            static_cast<double>(place_cell.z) + 0.5
        };
        SoundPlayParams p{};
        p.position = src;
        p.spatial = true;
        p.occlusion = compute_voxel_occlusion(cache, ear, src) * 0.45f;
        p.ref_distance = 20.0f + float(brush_radius) * 5.0f;
        p.max_distance = 440.0f + float(brush_radius) * 35.0f;
        p.gain = std::clamp(0.84f + 0.04f * float(brush_radius), 0.82f, 1.24f);
        p.pitch = std::clamp(1.02f - 0.025f * float(brush_radius), 0.74f, 1.06f);

        if (material_of(placed_material) == water) {
            engine_->play_effect(WorldSoundEffect::water_flow_place, p);
        } else {
            engine_->play_voxel_action(placed_material, MaterialSoundAction::block_place, p);
        }
    }

    void on_empty_swing() {
        if (!engine_ || !engine_->initialized()) return;
        SoundPlayParams p{};
        p.spatial = false;
        p.gain = 0.36f;
        p.reverb_send = 0.25f;
        engine_->play_effect(WorldSoundEffect::player_arm_swing, p);
    }

    template <class CacheType>
    void step_frame(double dt,
                    bool loading,
                    bool paused,
                    const CacheType& cache,
                    const Player& player,
                    double local_vx,
                    double local_vy,
                    double local_vz,
                    bool local_grounded,
                    double local_walk_phase,
                    AudioVec3 render_eye,
                    AudioVec3 cam_fwd,
                    AudioVec3 cam_up,
                    AudioVec3 cam_right,
                    const std::vector<const EntityReplica*>& nearby_entities,
                    const std::vector<std::shared_ptr<const EntityReplica>>& visual_entities,
                    const std::vector<AvatarPose>& remote_players,
                    TerrainVersion terrain_version,
                    std::uint64_t world_seed,
                    double day_phase) {
        if (!engine_ || !engine_->initialized()) return;
        engine_->set_paused(paused || loading);
        if (loading) return;

        if (!welcomed_world_) {
            welcomed_world_ = true;
            engine_->play_ui(WorldSoundEffect::ui_world_enter, 0.62f, 1.0f);
        }
        if (paused) return;

        const double clamped_dt = std::clamp(dt, 0.0, 0.1);
        world_age_sec_ += clamped_dt;
        if (grain_sound_cooldown_ > 0.0) grain_sound_cooldown_ = std::max(0.0, grain_sound_cooldown_ - clamped_dt);

        const Vec3 eye_cell{
            static_cast<std::int64_t>(std::floor(render_eye.x)),
            static_cast<std::int64_t>(std::floor(render_eye.y)),
            static_cast<std::int64_t>(std::floor(render_eye.z))
        };
        const bool underwater = (sample_voxel_safe(cache, eye_cell) == water);
        const Vec3 waist_cell{
            static_cast<std::int64_t>(std::floor(player.feet.x)),
            static_cast<std::int64_t>(std::floor(player.feet.y + 4.0)),
            static_cast<std::int64_t>(std::floor(player.feet.z))
        };
        const bool in_water = player.swimming || (sample_voxel_safe(cache, waist_cell) == water);

        AudioListenerState listener{};
        listener.position = render_eye;
        listener.velocity = {local_vx, local_vy, local_vz};
        listener.forward = cam_fwd;
        listener.up = cam_up;
        listener.right = cam_right;
        listener.underwater = underwater;
        engine_->update_listener(listener);

        step_local_player(
            clamped_dt, cache, player, local_vx, local_vy, local_vz,
            local_grounded, in_water, underwater, local_walk_phase, cam_right, nearby_entities);

        step_entities(clamped_dt, cache, render_eye, visual_entities);
        step_remote_players(clamped_dt, cache, render_eye, remote_players);

        env_scan_timer_ += clamped_dt;
        if (env_scan_timer_ >= 0.12) {
            env_scan_timer_ = 0.0;
            scan_environment(
                cache, render_eye, std::sqrt(local_vx * local_vx + local_vy * local_vy + local_vz * local_vz),
                underwater, terrain_version, world_seed, day_phase);
        }
    }

private:
    struct TrackedEntity {
        AudioVec3 com{};
        AudioVec3 vel{};
        bool has_vel = false;
        double impact_cooldown = 0.0;
        double roll_cooldown = 0.0;
        double whoosh_cooldown = 0.0;
        std::size_t cell_count = 0;
        int wood_cells = 0;
        int leaf_cells = 0;
        int ice_cells = 0;
        Voxel primary_voxel = stone;
    };

    struct TrackedRemotePlayer {
        double prev_leg_diff = 0.0;
        int prev_leg_vel_sign = 0;
        double step_cooldown = 0.0;
        bool prev_swimming = false;
        bool prev_swinging = false;
    };

    template <class CacheType>
    void step_local_player(double dt,
                           const CacheType& cache,
                           const Player& player,
                           double vx,
                           double vy,
                           double vz,
                           bool grounded,
                           bool in_water,
                           bool underwater,
                           double walk_phase,
                           AudioVec3 right_vec,
                           const std::vector<const EntityReplica*>& nearby_entities) {
        const double hspeed = std::hypot(vx, vz);
        const double speed3d = std::sqrt(vx * vx + vy * vy + vz * vz);
        const AudioVec3 foot_pos{player.feet.x, player.feet.y + 0.5, player.feet.z};

        if (!initialized_player_) {
            initialized_player_ = true;
            prev_grounded_ = grounded;
            prev_flying_ = player.flying;
            prev_in_water_ = in_water;
            prev_underwater_ = underwater;
            prev_walk_cos_ = std::cos(walk_phase);
            step_cooldown_ = 0.0;
            return;
        }

        // 1) Creative flight toggle gust
        if (player.flying != prev_flying_) {
            prev_flying_ = player.flying;
            engine_->play_ui(WorldSoundEffect::player_flight_toggle, 0.55f, player.flying ? 1.06f : 0.90f);
        }

        // 2) Ear submerge / emerge transition
        if (underwater != prev_underwater_) {
            prev_underwater_ = underwater;
            SoundPlayParams p{};
            p.spatial = false;
            p.gain = 0.78f;
            engine_->play_effect(
                underwater ? WorldSoundEffect::water_submerge : WorldSoundEffect::water_emerge, p);
        }

        // 3) Body water entry / exit splashes
        if (in_water != prev_in_water_) {
            prev_in_water_ = in_water;
            SoundPlayParams p{};
            p.position = foot_pos;
            p.spatial = true;
            if (in_water) {
                const WorldSoundEffect splash =
                    (speed3d > 95.0 || peak_fall_speed_ > 85.0) ? WorldSoundEffect::water_enter_heavy :
                    (speed3d > 42.0 || peak_fall_speed_ > 38.0) ? WorldSoundEffect::water_enter_medium :
                                                                  WorldSoundEffect::water_enter_small;
                p.gain = std::clamp(static_cast<float>(0.55 + speed3d / 180.0), 0.55f, 1.15f);
                engine_->play_effect(splash, p);
                peak_fall_speed_ = 0.0;
            } else {
                p.gain = 0.72f;
                engine_->play_effect(WorldSoundEffect::water_exit, p);
            }
        }

        // 4) Track free-fall velocity & trigger jump / landing impacts!
        if (!grounded && !in_water && !player.flying) {
            if (-vy > peak_fall_speed_) peak_fall_speed_ = -vy;
        }
        if (prev_grounded_ && !grounded && !in_water && !player.flying && vy > 22.0) {
            // Jump takeoff!
            const Voxel mat = find_support_material(cache, nearby_entities, {player.feet.x, player.feet.y - 0.6, player.feet.z});
            SoundPlayParams p{};
            p.position = foot_pos;
            p.spatial = true;
            p.gain = 0.78f;
            engine_->play_voxel_action(mat, MaterialSoundAction::jump_takeoff, p);

            SoundPlayParams cloth{};
            cloth.spatial = false;
            cloth.gain = 0.28f;
            engine_->play_effect(WorldSoundEffect::player_cloth_rustle, cloth);
        } else if (!prev_grounded_ && grounded && !in_water) {
            // Ground landing!
            const double impact_v = std::max(peak_fall_speed_, -vy);
            if (impact_v > 18.0) {
                const Voxel mat = find_support_material(cache, nearby_entities, player.feet);
                const bool heavy = (impact_v > 92.0);
                SoundPlayParams p{};
                p.position = foot_pos;
                p.spatial = true;
                p.gain = std::clamp(static_cast<float>(0.48 + impact_v / 165.0), 0.48f, 1.22f);
                engine_->play_voxel_action(
                    mat, heavy ? MaterialSoundAction::land_heavy : MaterialSoundAction::land_light, p);
                if (heavy) {
                    SoundPlayParams cloth{};
                    cloth.spatial = false;
                    cloth.gain = 0.45f;
                    engine_->play_effect(WorldSoundEffect::player_cloth_rustle, cloth);
                }
            }
            peak_fall_speed_ = 0.0;
        }
        if (grounded || player.flying) peak_fall_speed_ = 0.0;
        prev_grounded_ = grounded;

        // 5) Swimming strokes in water
        if (in_water && (hspeed > 2.5 || std::abs(vy) > 4.0)) {
            swim_stroke_timer_ -= dt * (player.sprinting ? 1.55 : 1.05);
            if (swim_stroke_timer_ <= 0.0) {
                swim_stroke_timer_ = 0.52;
                SoundPlayParams p{};
                p.position = {player.feet.x, player.feet.y + 10.0, player.feet.z};
                p.spatial = true;
                p.gain = std::clamp(static_cast<float>(0.42 + hspeed / 95.0), 0.42f, 0.88f);
                engine_->play_effect(
                    underwater ? WorldSoundEffect::water_swim_underwater : WorldSoundEffect::water_swim_surface, p);
            }
        } else {
            swim_stroke_timer_ = std::min(swim_stroke_timer_, 0.12);
        }

        // 6) Biomechanical phase-locked left/right footsteps on exact ground material!
        //    Right leg swings forward as +sin(walk_phase) and plants its boot at walk_phase = pi/2
        //    (cos crosses + -> -); left boot plants at walk_phase = 3*pi/2 (cos crosses - -> +).
        if (step_cooldown_ > 0.0) step_cooldown_ = std::max(0.0, step_cooldown_ - dt);
        const double cur_walk_cos = std::cos(walk_phase);
        const double cur_walk_sin = std::sin(walk_phase);
        const int footstrike = detect_avatar_footstrike(prev_walk_cos_, cur_walk_cos, cur_walk_sin);
        prev_walk_cos_ = cur_walk_cos;

        if (grounded && !in_water && hspeed > 2.2 && footstrike != 0 && step_cooldown_ <= 0.0) {
            step_cooldown_ = 0.24;
            const double side = (footstrike > 0) ? 1.8 : -1.8; // +1.8 right boot, -1.8 left boot (~18 cm)
            const AudioVec3 boot_pos{
                player.feet.x + right_vec.x * side,
                player.feet.y + 0.2,
                player.feet.z + right_vec.z * side
            };
            const Voxel mat = find_support_material(cache, nearby_entities, player.feet);
            const MaterialSoundAction act =
                player.sneaking  ? MaterialSoundAction::footstep_sneak :
                player.sprinting ? MaterialSoundAction::footstep_sprint :
                                   MaterialSoundAction::footstep_walk;

            SoundPlayParams p{};
            p.position = boot_pos;
            p.spatial = true;
            p.gain = player.sneaking  ? 0.36f :
                     player.sprinting ? 0.78f :
                     std::clamp(static_cast<float>(0.46 + hspeed / 95.0), 0.46f, 0.70f);
            engine_->play_voxel_action(mat, act, p);

            // Shallow puddle splash if walking across a flooded bank (ankle-deep water)
            const Vec3 ankle{
                static_cast<std::int64_t>(std::floor(player.feet.x)),
                static_cast<std::int64_t>(std::floor(player.feet.y + 0.4)),
                static_cast<std::int64_t>(std::floor(player.feet.z))
            };
            if (sample_voxel_safe(cache, ankle) == water) {
                SoundPlayParams wp = p;
                wp.gain *= 0.55f;
                engine_->play_voxel_action(water, act, wp);
            }

            if (player.sprinting) {
                SoundPlayParams cloth{};
                cloth.spatial = false;
                cloth.gain = 0.14f;
                engine_->play_effect(WorldSoundEffect::player_cloth_rustle, cloth);
            }
        }
    }

    template <class CacheType>
    void step_entities(double dt,
                       const CacheType& cache,
                       AudioVec3 ear,
                       const std::vector<std::shared_ptr<const EntityReplica>>& entities) {
        if (dt <= 1e-5) return;

        // Prime already-existing entities during the first 0.35 s after world entry so static saved
        // bodies don't fire fracture sounds on spawn.
        const bool allow_spawn_fracture = entities_primed_ && (world_age_sec_ > 0.35);

        std::unordered_map<std::uint64_t, TrackedEntity> next_map;
        next_map.reserve(entities.size());

        for (const auto& e : entities) {
            if (!e) continue;
            const Vec3 wmin = e->world_min();
            const Vec3 wmax = e->world_max();
            AudioVec3 com{
                0.5 * static_cast<double>(wmin.x + wmax.x + 1),
                0.5 * static_cast<double>(wmin.y + wmax.y + 1),
                0.5 * static_cast<double>(wmin.z + wmax.z + 1)
            };
            if (const auto& p6 = e->pose6d()) {
                com = {p6->com_pos.x, p6->com_pos.y, p6->com_pos.z};
            }

            const double dx = com.x - ear.x, dy = com.y - ear.y, dz = com.z - ear.z;
            const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (dist > 1400.0) continue; // > 140 m away

            auto prev_it = tracked_entities_.find(e->id());
            if (prev_it == tracked_entities_.end()) {
                TrackedEntity te{};
                te.com = com;
                te.cell_count = e->cells().size();
                int step_stride = std::max(1, static_cast<int>(te.cell_count / 96));
                int idx = 0;
                for (const auto& [lc, vox] : e->cells()) {
                    if ((idx++ % step_stride) != 0) continue;
                    const Voxel m = material_of(vox);
                    if (idx == 1) te.primary_voxel = m;
                    const auto props = classify_voxel_acoustics(m);
                    if (props.family == AcousticMaterial::wood_bark || props.family == AcousticMaterial::wood_timber) {
                        te.wood_cells += step_stride;
                    } else if (props.family == AcousticMaterial::foliage) {
                        te.leaf_cells += step_stride;
                    } else if (props.family == AcousticMaterial::ice) {
                        te.ice_cells += step_stride;
                    }
                }

                // Newly detached dynamic structure or falling grain!
                if (allow_spawn_fracture) {
                    const float occ = compute_voxel_occlusion(cache, ear, com);
                    if (te.cell_count <= 3) {
                        if (grain_sound_cooldown_ <= 0.0 && dist < 380.0) {
                            grain_sound_cooldown_ = 0.085;
                            SoundPlayParams p{};
                            p.position = com;
                            p.occlusion = occ;
                            p.ref_distance = 16.0f;
                            p.max_distance = 380.0f;
                            p.gain = 0.48f;
                            engine_->play_effect(WorldSoundEffect::physics_grain_slide, p);
                        }
                    } else {
                        SoundPlayParams p{};
                        p.position = com;
                        p.occlusion = occ * 0.7f;
                        p.ref_distance = 38.0f;
                        p.max_distance = 1250.0f;
                        const float mass_scale = std::clamp(
                            std::log2(static_cast<float>(te.cell_count) + 2.0f) / 7.5f, 0.55f, 1.35f);
                        p.gain = mass_scale;
                        p.pitch = std::clamp(1.22f - 0.35f * mass_scale, 0.68f, 1.15f);

                        if (te.wood_cells >= 4 && (te.leaf_cells >= 3 || te.wood_cells * 2 >= int(te.cell_count))) {
                            engine_->play_effect(WorldSoundEffect::physics_tree_crack_fall, p);
                        } else if (te.ice_cells * 3 >= int(te.cell_count)) {
                            engine_->play_effect(WorldSoundEffect::physics_ice_crack, p);
                        } else if (te.cell_count >= 6) {
                            engine_->play_effect(WorldSoundEffect::physics_rock_fracture, p);
                        }
                    }
                }
                next_map.emplace(e->id(), te);
                continue;
            }

            TrackedEntity te = prev_it->second;
            te.impact_cooldown = std::max(0.0, te.impact_cooldown - dt);
            te.roll_cooldown   = std::max(0.0, te.roll_cooldown - dt);
            te.whoosh_cooldown = std::max(0.0, te.whoosh_cooldown - dt);

            const AudioVec3 new_vel{
                (com.x - te.com.x) / dt,
                (com.y - te.com.y) / dt,
                (com.z - te.com.z) / dt
            };
            const double speed = std::sqrt(new_vel.x * new_vel.x + new_vel.y * new_vel.y + new_vel.z * new_vel.z);

            if (te.has_vel) {
                const double dvx = new_vel.x - te.vel.x;
                const double dvy = new_vel.y - te.vel.y;
                const double dvz = new_vel.z - te.vel.z;
                const double delta_v = std::sqrt(dvx * dvx + dvy * dvy + dvz * dvz);
                const double prev_speed = std::sqrt(
                    te.vel.x * te.vel.x + te.vel.y * te.vel.y + te.vel.z * te.vel.z);

                // Detect physical collision impulse (sudden deceleration / bounce)!
                if (te.impact_cooldown <= 0.0 && prev_speed > 12.0 && delta_v > 24.0 &&
                    (new_vel.y > te.vel.y + 14.0 || speed < prev_speed * 0.72)) {
                    te.impact_cooldown = 0.14;
                    const AudioVec3 contact_pos{com.x, static_cast<double>(wmin.y) + 0.5, com.z};
                    const float occ = compute_voxel_occlusion(cache, ear, contact_pos) * 0.75f;
                    const Vec3 probe_water{
                        static_cast<std::int64_t>(std::floor(com.x)),
                        wmin.y,
                        static_cast<std::int64_t>(std::floor(com.z))
                    };
                    const bool hit_water = (sample_voxel_safe(cache, probe_water) == water);

                    if (te.cell_count <= 3) {
                        if (grain_sound_cooldown_ <= 0.0 && dist < 340.0) {
                            grain_sound_cooldown_ = 0.055;
                            SoundPlayParams gp{};
                            gp.position = contact_pos;
                            gp.occlusion = occ;
                            gp.ref_distance = 14.0f;
                            gp.max_distance = 340.0f;
                            gp.gain = std::clamp(static_cast<float>(delta_v / 140.0), 0.22f, 0.65f);
                            if (hit_water) {
                                engine_->play_effect(WorldSoundEffect::water_enter_small, gp);
                            } else {
                                engine_->play_voxel_action(te.primary_voxel, MaterialSoundAction::dig_hit, gp);
                            }
                        }
                    } else {
                        const float mass_f = std::clamp(
                            std::log2(static_cast<float>(te.cell_count) + 2.0f) / 7.5f, 0.50f, 1.35f);
                        const float imp_f = std::clamp(static_cast<float>(delta_v / 120.0), 0.35f, 1.30f);

                        SoundPlayParams ip{};
                        ip.position = contact_pos;
                        ip.occlusion = occ;
                        ip.ref_distance = 36.0f + 22.0f * mass_f;
                        ip.max_distance = 1350.0f;
                        ip.gain = std::clamp(mass_f * imp_f * 1.15f, 0.35f, 1.45f);
                        ip.pitch = std::clamp(1.24f - 0.38f * mass_f, 0.62f, 1.15f);

                        if (hit_water) {
                            engine_->play_effect(WorldSoundEffect::physics_water_impact, ip);
                        } else if (te.wood_cells >= 4) {
                            engine_->play_effect(WorldSoundEffect::physics_wood_impact, ip);
                            if (te.leaf_cells >= 8) {
                                SoundPlayParams cp = ip;
                                cp.gain *= 0.85f;
                                cp.pitch = 1.0f;
                                engine_->play_effect(WorldSoundEffect::physics_canopy_crush, cp);
                            }
                        } else {
                            engine_->play_effect(WorldSoundEffect::physics_rock_impact, ip);
                        }
                    }
                }

                // Rolling / scraping boulder or log along terrain
                if (te.cell_count >= 5 && te.roll_cooldown <= 0.0 && speed > 14.0 &&
                    std::abs(new_vel.y) < 18.0 && dist < 480.0) {
                    const Vec3 under{
                        static_cast<std::int64_t>(std::floor(com.x)),
                        wmin.y - 1,
                        static_cast<std::int64_t>(std::floor(com.z))
                    };
                    const Voxel uv = sample_voxel_safe(cache, under);
                    if (uv != air && uv != water) {
                        te.roll_cooldown = 0.38;
                        SoundPlayParams rp{};
                        rp.position = {com.x, static_cast<double>(wmin.y), com.z};
                        rp.occlusion = compute_voxel_occlusion(cache, ear, rp.position);
                        rp.ref_distance = 24.0f;
                        rp.max_distance = 480.0f;
                        rp.gain = std::clamp(static_cast<float>(speed / 95.0), 0.25f, 0.78f);
                        engine_->play_effect(WorldSoundEffect::physics_scrape_roll, rp);
                    }
                }

                // Aerodynamic air whoosh when a heavy falling mass rushes past the player!
                if (te.cell_count >= 12 && te.whoosh_cooldown <= 0.0 && speed > 85.0 && dist < 130.0) {
                    te.whoosh_cooldown = 0.55;
                    SoundPlayParams wp{};
                    wp.position = com;
                    wp.ref_distance = 22.0f;
                    wp.max_distance = 220.0f;
                    wp.gain = std::clamp(static_cast<float>(speed / 180.0), 0.35f, 0.85f);
                    engine_->play_effect(WorldSoundEffect::physics_air_whoosh, wp);
                }
            }

            te.com = com;
            te.vel = new_vel;
            te.has_vel = true;
            next_map.emplace(e->id(), te);
        }

        tracked_entities_ = std::move(next_map);
        entities_primed_ = true;
    }

    template <class CacheType>
    void step_remote_players(double dt,
                             const CacheType& cache,
                             AudioVec3 ear,
                             const std::vector<AvatarPose>& others) {
        std::unordered_map<std::uint64_t, TrackedRemotePlayer> next_rem;
        next_rem.reserve(others.size());

        for (const auto& pl : others) {
            const AudioVec3 pos{pl.position.x, pl.position.y + 0.5, pl.position.z};
            const double dx = pos.x - ear.x, dy = pos.y - ear.y, dz = pos.z - ear.z;
            const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (dist > 600.0) continue;

            TrackedRemotePlayer st{};
            const double leg_diff = pl.right_leg_pitch - pl.left_leg_pitch;
            const double leg_amp = std::max(std::abs(pl.right_leg_pitch), std::abs(pl.left_leg_pitch));
            const bool crouching = (pl.crouch_amount > 0.45);
            const bool swinging = (pl.right_arm_pitch + pl.left_arm_pitch < -1.15);

            auto it = remote_states_.find(pl.id);
            if (it != remote_states_.end()) {
                st = it->second;
                if (st.step_cooldown > 0.0) st.step_cooldown = std::max(0.0, st.step_cooldown - dt);
                const float occ = compute_voxel_occlusion(cache, ear, pos);

                const double delta_leg = leg_diff - st.prev_leg_diff;
                int vel_sign = st.prev_leg_vel_sign;
                if (delta_leg > 0.004) vel_sign = +1;
                else if (delta_leg < -0.004) vel_sign = -1;

                // Trigger remote footstep right at peak stride extension (foot plant!)
                const bool right_plant = (st.prev_leg_vel_sign > 0 && vel_sign < 0 && leg_diff >  0.22);
                const bool left_plant  = (st.prev_leg_vel_sign < 0 && vel_sign > 0 && leg_diff < -0.22);

                if (pl.swimming && !st.prev_swimming) {
                    SoundPlayParams p{};
                    p.position = pos;
                    p.occlusion = occ;
                    p.gain = 0.75f;
                    engine_->play_effect(WorldSoundEffect::water_enter_medium, p);
                } else if (!pl.swimming && (right_plant || left_plant) && st.step_cooldown <= 0.0) {
                    st.step_cooldown = 0.26;
                    const Voxel mat = find_support_material(cache, {}, pl.position);
                    if (mat != air && mat != water) {
                        SoundPlayParams p{};
                        p.position = pos;
                        p.occlusion = occ;
                        p.gain = crouching ? 0.34f : std::clamp(static_cast<float>(leg_amp * 0.74), 0.36f, 0.76f);
                        const MaterialSoundAction act =
                            crouching        ? MaterialSoundAction::footstep_sneak :
                            (leg_amp > 0.62) ? MaterialSoundAction::footstep_sprint :
                                               MaterialSoundAction::footstep_walk;
                        engine_->play_voxel_action(mat, act, p);
                    }
                }

                if (swinging && !st.prev_swinging) {
                    SoundPlayParams p{};
                    p.position = {pl.position.x, pl.position.y + 13.0, pl.position.z};
                    p.occlusion = occ;
                    p.gain = 0.45f;
                    engine_->play_effect(WorldSoundEffect::player_arm_swing, p);
                }
                st.prev_leg_vel_sign = vel_sign;
            }

            st.prev_leg_diff = leg_diff;
            st.prev_swimming = pl.swimming;
            st.prev_swinging = swinging;
            next_rem.emplace(pl.id, st);
        }

        remote_states_ = std::move(next_rem);
    }

    template <class CacheType>
    void scan_environment(const CacheType& cache,
                          AudioVec3 ear,
                          double air_speed,
                          bool underwater,
                          TerrainVersion terrain_version,
                          std::uint64_t world_seed,
                          double day_phase) {
        AudioEnvironmentState env{};
        env.altitude_m = static_cast<float>(ear.y * 0.1);
        env.player_air_speed = static_cast<float>(air_speed);

        const double wrapped = day_phase - std::floor(day_phase);
        const double sun_sin = std::sin(wrapped * 6.28318530717958647692);
        env.day_factor = std::clamp(static_cast<float>((sun_sin + 0.16) / 0.42), 0.0f, 1.0f);

        const std::int64_t ix = static_cast<std::int64_t>(std::floor(ear.x));
        const std::int64_t iy = static_cast<std::int64_t>(std::floor(ear.y));
        const std::int64_t iz = static_cast<std::int64_t>(std::floor(ear.z));

        // 1) Sky openness from skylight column + overhead ray
        int sky_lvl = 15;
        const Vec3 ear_chunk = address_of({ix, iy, iz}).chunk;
        if (auto sk = cache.sky_chunk(ear_chunk)) {
            sky_lvl = static_cast<int>(sk->at({ix, iy, iz}));
        }
        int overhead_blocked = 0;
        for (int dy = 2; dy <= 26; dy += 4) {
            const Voxel v = sample_voxel_safe(cache, {ix, iy + dy, iz});
            if (v != air && v != water && !is_foliage(v)) ++overhead_blocked;
        }
        env.sky_openness = std::clamp(
            (static_cast<float>(sky_lvl) / 15.0f) * (1.0f - 0.14f * float(overhead_blocked)),
            0.0f, 1.0f);

        // 2) Radial 14-ray enclosure & wall material probe (up to 24 voxels = 2.4 m .. 18 m)
        static constexpr std::array<Vec3, 14> dirs = {{
            {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1},
            {1, 0, 1}, {1, 0, -1}, {-1, 0, 1}, {-1, 0, -1},
            {0, 1, 0}, {0, -1, 0},
            {1, 1, 0}, {-1, 1, 0}, {0, 1, 1}, {0, 1, -1}
        }};
        int closed_rays = 0;
        int canyon_walls = 0;
        int stone_hits = 0, ice_hits = 0, solid_hits = 0;
        for (const auto& d : dirs) {
            for (int dist = 4; dist <= 56; dist += 7) {
                const Voxel v = sample_voxel_safe(cache, {ix + d.x * dist, iy + d.y * dist, iz + d.z * dist});
                if (v != air && v != water && !is_foliage(v)) {
                    ++solid_hits;
                    if (dist <= 28) ++closed_rays;
                    else ++canyon_walls;
                    const auto fam = classify_voxel_acoustics(v).family;
                    if (fam == AcousticMaterial::stone || fam == AcousticMaterial::slate_ceramic) ++stone_hits;
                    else if (fam == AcousticMaterial::ice || fam == AcousticMaterial::snow) ++ice_hits;
                    break;
                }
            }
        }
        env.cave_enclosure = std::clamp(static_cast<float>(closed_rays) / 12.0f, 0.0f, 1.0f);
        if (solid_hits > 0) {
            env.stone_wall_ratio = static_cast<float>(stone_hits) / static_cast<float>(solid_hits);
            env.ice_wall_ratio   = static_cast<float>(ice_hits)   / static_cast<float>(solid_hits);
        }

        // 3) Nearby foliage canopy & river/lake water scan (sparse 5x3x5 grid around listener)
        //    with voxel line-of-sight occlusion so exterior rivers/trees muffle behind closed stone walls!
        float leaf_hits = 0.0f, conifer_hits = 0.0f, water_hits = 0.0f;
        AudioVec3 leaf_acc{}, water_acc{};
        for (int dy = -12; dy <= 16; dy += 7) {
            for (int dz = -24; dz <= 24; dz += 12) {
                for (int dx = -24; dx <= 24; dx += 12) {
                    if (dx == 0 && dy == 0 && dz == 0) continue;
                    const Voxel v = sample_voxel_safe(cache, {ix + dx, iy + dy, iz + dz});
                    if (v != water && !is_foliage(v)) continue;
                    const AudioVec3 sample_pos{double(ix + dx) + 0.5, double(iy + dy) + 0.5, double(iz + dz) + 0.5};
                    const float occ = compute_voxel_occlusion(cache, ear, sample_pos);
                    const float trans = std::clamp(1.0f - 0.88f * occ, 0.08f, 1.0f);
                    if (v == water) {
                        water_hits += trans;
                        const double inv = double(trans) / std::sqrt(double(dx * dx + dy * dy + dz * dz));
                        water_acc.x += dx * inv; water_acc.y += dy * inv; water_acc.z += dz * inv;
                    } else {
                        leaf_hits += trans;
                        if (v == spruce_leaves || v == pine_leaves || v == redwood_leaves || v == larch_leaves) conifer_hits += trans;
                        const double inv = double(trans) / std::sqrt(double(dx * dx + dy * dy + dz * dz));
                        leaf_acc.x += dx * inv; leaf_acc.y += dy * inv; leaf_acc.z += dz * inv;
                    }
                }
            }
        }
        env.wood_foliage_ratio = std::clamp(leaf_hits / 14.0f, 0.0f, 1.0f);
        env.conifer_ratio = (leaf_hits > 0.01f) ? (conifer_hits / leaf_hits) : 0.0f;
        env.water_proximity = std::clamp(water_hits / 12.0f, 0.0f, 1.0f);

        const double ll = std::sqrt(leaf_acc.x * leaf_acc.x + leaf_acc.y * leaf_acc.y + leaf_acc.z * leaf_acc.z);
        if (ll > 1e-4) env.foliage_dir = {leaf_acc.x / ll, leaf_acc.y / ll, leaf_acc.z / ll};
        const double wl = std::sqrt(water_acc.x * water_acc.x + water_acc.y * water_acc.y + water_acc.z * water_acc.z);
        if (wl > 1e-4) env.water_dir = {water_acc.x / wl, water_acc.y / wl, water_acc.z / wl};

        // 4) Biome climate & underground realm parameters
        const Biome b3 = biome_at_3d(terrain_version, world_seed, {ix, iy, iz});
        switch (b3) {
            case Biome::tundra:
            case Biome::alpine:
            case Biome::glacier:
            case Biome::ice_caverns:
                env.temperature = 0.08f; env.humidity = 0.35f; break;
            case Biome::cloud_troposphere:
                env.temperature = 0.14f; env.humidity = 0.45f; break;
            case Biome::stratosphere:
                env.temperature = 0.02f; env.humidity = 0.05f; break;
            case Biome::taiga:
            case Biome::larch_taiga:
            case Biome::dead_forest:
                env.temperature = 0.28f; env.humidity = 0.55f; break;
            case Biome::desert:
            case Biome::red_desert:
            case Biome::badlands:
            case Biome::volcanic_wastes:
                env.temperature = 0.92f; env.humidity = 0.08f; break;
            case Biome::savanna:
            case Biome::shrubland:
                env.temperature = 0.80f; env.humidity = 0.28f; break;
            case Biome::tropical_rainforest:
                env.temperature = 0.86f; env.humidity = 0.95f; break;
            case Biome::oasis:
                env.temperature = 0.84f; env.humidity = 0.72f; break;
            case Biome::wetland:
            case Biome::willow_fen:
            case Biome::lush_caverns:
            case Biome::flooded_aquifers:
                env.temperature = 0.62f; env.humidity = 0.92f; break;
            case Biome::dripstone_caverns:
                env.temperature = 0.50f; env.humidity = 0.80f; break;
            case Biome::obsidian_abyss:
                env.temperature = 0.96f; env.humidity = 0.06f; break;
            case Biome::forest:
            case Biome::birch_grove:
            case Biome::redwood_forest:
            case Biome::cherry_blossom_grove:
            case Biome::autumn_woodland:
                env.temperature = 0.56f; env.humidity = 0.68f; break;
            default:
                env.temperature = 0.55f; env.humidity = 0.50f; break;
        }
        if (b3 == Biome::basalt_depths || b3 == Biome::obsidian_abyss || b3 == Biome::volcanic_wastes) env.volcanic_depths = true;
        if (b3 == Biome::ice_caverns || b3 == Biome::glacier) {
            env.ice_wall_ratio = std::max(env.ice_wall_ratio, 0.8f);
        }

        env.wind_exposure = std::clamp(
            env.sky_openness * (1.0f - 0.55f * env.cave_enclosure) * (1.0f - 0.25f * env.wood_foliage_ratio),
            0.0f, 1.0f);
        if (is_atmospheric_biome(b3)) {
            env.wind_exposure = std::max(env.wind_exposure, b3 == Biome::stratosphere ? 0.88f : 0.72f);
        }

        // 5) Select physical environmental reverb space
        if (underwater) {
            env.reverb = ReverbPreset::underwater;
        } else if (env.sky_openness < 0.32f && env.cave_enclosure > 0.35f) {
            env.reverb = (env.ice_wall_ratio > 0.35f) ? ReverbPreset::ice_cavern : ReverbPreset::stone_cavern;
        } else if (env.wood_foliage_ratio > 0.28f) {
            env.reverb = ReverbPreset::forest;
        } else if (canyon_walls >= 4 && env.stone_wall_ratio > 0.4f) {
            env.reverb = ReverbPreset::canyon_valley;
        } else {
            env.reverb = ReverbPreset::open_air;
        }

        engine_->update_environment(env);
    }

    AudioEngine* engine_ = nullptr;
    bool initialized_player_ = false;
    bool welcomed_world_ = false;
    bool prev_grounded_ = true;
    bool prev_flying_ = false;
    bool prev_in_water_ = false;
    bool prev_underwater_ = false;
    double peak_fall_speed_ = 0.0;
    double prev_walk_cos_ = 1.0;
    double step_cooldown_ = 0.0;
    double swim_stroke_timer_ = 0.0;
    double env_scan_timer_ = 99.0;
    double grain_sound_cooldown_ = 0.0;
    double world_age_sec_ = 0.0;
    bool entities_primed_ = false;
    std::unordered_map<std::uint64_t, TrackedEntity> tracked_entities_;
    std::unordered_map<std::uint64_t, TrackedRemotePlayer> remote_states_;
};

} // namespace voxgie
