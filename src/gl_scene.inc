// OpenGL 2.1 compatibility backend. Included here to share Cache/Hit without
// exposing client-side networking types to the engine.
#include "gl_shaders.hpp"
#include "voxgie/lod.hpp"
#ifndef GL_DEPTH_COMPONENT24
#define GL_DEPTH_COMPONENT24 0x81A6
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0 0x84C0
#endif
#ifndef GL_TEXTURE1
#define GL_TEXTURE1 0x84C1
#endif
#ifndef GL_TEXTURE2
#define GL_TEXTURE2 0x84C2
#endif
// CPU submission timings only; asynchronous GPU execution is not measured.
struct GLSceneTiming {
    double prepare_ms=0,prune_ms=0,terrain_draw_ms=0;
    std::size_t mesh_entries=0,terrain_draws=0;
    double lod_prepare_ms=0,lod_draw_ms=0;
    std::size_t lod_mesh_entries=0,lod_draws=0,lod_gpu_bytes=0;
};
class GLScene {
    // Positions stay full precision for large/rotated entity geometry. Colour,
    // axis normals, and packed 4+4+4-bit RGB block light compress VBOs to 24 B/vertex!
    struct Vertex {
        float x=0,y=0,z=0;
        std::uint8_t r=0,g=0,b=0,a=0;
        std::int8_t nx=0,ny=0,nz=0,pad=0;
        std::int16_t lx=0,ly=0;
        Vertex() noexcept = default;
        static std::uint8_t color(float v) noexcept {return static_cast<std::uint8_t>(std::lround(std::clamp(v,0.f,1.f)*255.f));}
        static std::int8_t normal(float v) noexcept {return static_cast<std::int8_t>(std::lround(std::clamp(v,-1.f,1.f)*127.f));}
        static std::int16_t nibble(float v) noexcept {return static_cast<std::int16_t>(std::lround(std::clamp(v,0.f,1.f)*15.f));}
        Vertex(float x_,float y_,float z_,float r_,float g_,float b_,float a_,float nx_,float ny_,float nz_,float lr_=0,float lg_=0,float lb_=0) noexcept
            :x(x_),y(y_),z(z_),
             r(color(r_)),g(color(g_)),b(color(b_)),a(color(a_)),
             nx(normal(nx_)),ny(normal(ny_)),nz(normal(nz_)),
             lx(static_cast<std::int16_t>(nibble(lr_)+nibble(lg_)*16)),
             ly(nibble(lb_)) {}
        static Vertex voxel(float x_,float y_,float z_,float r_,float g_,float b_,Voxel mat,float nx_,float ny_,float nz_,float lr_=0,float lg_=0,float lb_=0) noexcept {
            Vertex v;
            v.x=x_; v.y=y_; v.z=z_;
            v.r=color(r_); v.g=color(g_); v.b=color(b_);
            const std::uint16_t m12=static_cast<std::uint16_t>(material_of(mat)&0x0FFFu);
            v.a=static_cast<std::uint8_t>(m12&0xFFu);
            v.nx=normal(nx_); v.ny=normal(ny_); v.nz=normal(nz_);
            v.lx=static_cast<std::int16_t>(nibble(lr_)+nibble(lg_)*16);
            v.ly=static_cast<std::int16_t>(nibble(lb_)|static_cast<std::int16_t>((m12>>8)<<4));
            return v;
        }
        std::uint16_t material_id() const noexcept {
            const std::uint16_t hi=static_cast<std::uint16_t>((static_cast<std::uint16_t>(ly)>>4)&0x0Fu);
            return static_cast<std::uint16_t>(static_cast<std::uint16_t>(a)|(hi<<8));
        }
    };
    static_assert(sizeof(Vertex)==24);
    static constexpr std::int64_t arena_sector_span=16384; // 2^14 voxels (divisible by 64): <2e-3 float ULP across 16.4 km sector!
    struct ArenaPage {
        GLuint buffer=0;
        Vec3 sector{};
        double anchor_x=0,anchor_y=0,anchor_z=0;
        MeshArena arena{};
        std::size_t live_allocs=0;
    };
    struct ArenaSlice {
        std::uint32_t page_id=0; // 1-based index into native_pages_ / lod_pages_ (0 = unallocated)
        int first=0;
        int count=0;
        explicit operator bool() const noexcept {return page_id!=0;}
    };
    struct NativeDrawMeta {
        int first=0;
        int water_count=0;
    };
    struct PageDrawBatch {
        std::vector<GLint> firsts;
        std::vector<GLsizei> counts;
        void clear() noexcept {firsts.clear();counts.clear();}
        void push(GLint f,GLsizei c) {firsts.push_back(f);counts.push_back(c);}
        bool empty() const noexcept {return firsts.empty();}
    };
    struct Mesh { std::uint32_t page_id=0; int first=0; int count=0; std::array<std::uint64_t,36> signature{}; std::uint64_t checked_epoch=0; bool rejected=false; std::uint64_t memory_generation=0,priority_generation=0; std::size_t required_bytes=0,draw_index=no_drawable_mesh; };
    using LodSignature = typename LodMeshWorker<Vertex>::Signature;
    struct LodDrawable {
        LodCell cell{};
        std::uint32_t page_id=0;
        int first=0;
        int count=0;
        int water_count=0;
        double wx0=0,wy0=0,wz0=0;
        double scale=2.0;
        float lod_scale_f=2.0f;
    };
    struct WaterDrawCmd {
        std::uint32_t page_id=0;
        int first=0,count=0;
        int lod_level=0; // 0 = native, 1..7 = LOD level
    };
    struct LodMesh { std::uint32_t page_id=0; int first=0; int count=0; LodSignature signature{}; bool ready=false; bool rejected=false; std::uint64_t memory_generation=0; std::size_t required_bytes=0,draw_index=no_drawable_mesh; };
#define GL_BASE_LIST(X) \
    X(glGetIntegerv) X(glGetString) X(glGetError) X(glPushAttrib) X(glPopAttrib) X(glPushClientAttrib) X(glPopClientAttrib) \
    X(glMatrixMode) X(glPushMatrix) X(glPopMatrix) X(glLoadIdentity) X(glLoadMatrixd) X(glTranslated) X(glRotated) X(glFrustum) X(glOrtho) X(glViewport) \
    X(glClear) X(glClearColor) X(glColorMask) X(glEnable) X(glDisable) X(glFrontFace) X(glCullFace) X(glDepthFunc) X(glDepthMask) X(glBlendFunc) \
    X(glFogf) X(glFogi) X(glFogfv) X(glPolygonOffset) X(glEnableClientState) X(glDisableClientState) X(glVertexPointer) X(glColorPointer) X(glNormalPointer) X(glTexCoordPointer) X(glDrawArrays) \
    X(glGenTextures) X(glDeleteTextures) X(glBindTexture) X(glTexParameteri) X(glTexImage2D) X(glCopyTexSubImage2D) X(glPixelStorei) X(glDrawBuffer) X(glReadBuffer)
#define DECLARE_GL(name) decltype(&::name) name##_ = nullptr;
    GL_BASE_LIST(DECLARE_GL)
#undef DECLARE_GL
    PFNGLGENBUFFERSPROC gen_=nullptr;
    PFNGLBINDBUFFERPROC bind_=nullptr;
    PFNGLBUFFERDATAPROC data_=nullptr;
    PFNGLBUFFERSUBDATAPROC sub_data_=nullptr;
    PFNGLDELETEBUFFERSPROC del_=nullptr;
    using MultiDrawArraysProc = void (APIENTRYP)(GLenum, const GLint*, const GLsizei*, GLsizei);
    MultiDrawArraysProc multi_draw_=nullptr;
    PFNGLUSEPROGRAMPROC use_=nullptr;
    PFNGLCREATESHADERPROC create_shader_=nullptr;
    PFNGLSHADERSOURCEPROC shader_source_=nullptr;
    PFNGLCOMPILESHADERPROC compile_shader_=nullptr;
    PFNGLGETSHADERIVPROC get_shader_=nullptr;
    PFNGLGETSHADERINFOLOGPROC shader_log_=nullptr;
    PFNGLDELETESHADERPROC delete_shader_=nullptr;
    PFNGLCREATEPROGRAMPROC create_program_=nullptr;
    PFNGLATTACHSHADERPROC attach_shader_=nullptr;
    PFNGLLINKPROGRAMPROC link_program_=nullptr;
    PFNGLGETPROGRAMIVPROC get_program_=nullptr;
    PFNGLGETPROGRAMINFOLOGPROC program_log_=nullptr;
    PFNGLDELETEPROGRAMPROC delete_program_=nullptr;
    PFNGLGETUNIFORMLOCATIONPROC uniform_location_=nullptr;
    PFNGLUNIFORM1IPROC uniform1i_=nullptr;
    PFNGLUNIFORM1FPROC uniform1f_=nullptr;
    PFNGLUNIFORM3FPROC uniform3f_=nullptr;
    PFNGLUNIFORM4FPROC uniform4f_=nullptr;
    PFNGLUNIFORMMATRIX3FVPROC uniform_mat3_=nullptr;
    PFNGLUNIFORMMATRIX4FVPROC uniform_mat4_=nullptr;
    PFNGLACTIVETEXTUREPROC active_texture_=nullptr;
    PFNGLCLIENTACTIVETEXTUREARBPROC client_active_texture_=nullptr;
    using GenFboProc    = void (APIENTRYP)(GLsizei, GLuint*);
    using DelFboProc    = void (APIENTRYP)(GLsizei, const GLuint*);
    using BindFboProc   = void (APIENTRYP)(GLenum, GLuint);
    using FboTex2DProc  = void (APIENTRYP)(GLenum, GLenum, GLenum, GLuint, GLint);
    using CheckFboProc  = GLenum (APIENTRYP)(GLenum);
    GenFboProc   gen_fbo_=nullptr;
    DelFboProc   del_fbo_=nullptr;
    BindFboProc  bind_fbo_=nullptr;
    FboTex2DProc fbo_tex2d_=nullptr;
    CheckFboProc check_fbo_=nullptr;
    static constexpr int shadow_map_size=2048;
    bool shadow_enabled_=false;
    GLuint shadow_fbo_=0, shadow_texture_=0, shadow_program_=0;
    GLint shadow_chunk_offset_=-1;
    std::uint64_t shadow_scene_serial_=1, shadow_cached_serial_=0;
    double shadow_cached_cx_=1.0e30, shadow_cached_cy_=1.0e30, shadow_cached_cz_=1.0e30;
    Vector shadow_cached_sun_dir_{0.0,-1.0,0.0}, shadow_cached_sun_r_{1.0,0.0,0.0}, shadow_cached_sun_u_{0.0,0.0,1.0};
    std::uint64_t shadow_cached_dyn_digest_=0;
    bool shadow_cache_valid_=false;
    GLuint program_=0, cloud_program_=0, cloud_upsample_program_=0;
    GLuint material_texture_=0, biome_texture_=0, cloud_noise_texture_=0, scene_depth_texture_=0, cloud_color_texture_=0, stream_buffer_=0;
    GLuint cloud_fbo_=0;
    int scene_depth_w_=0, scene_depth_h_=0;
    int cloud_fbo_w_=0, cloud_fbo_h_=0;
    bool scene_depth_ready_=false;
    bool cloud_fbo_ready_=false;
    GLint phase_=-1, max_distance_=-1, atlas_location_=-1, atlas_params_loc_=-1, chunk_offset_=-1, pitch_trig_=-1;
    int atlas_w_=128, atlas_h_=texture_size*texture_layers, atlas_max_id_=texture_layers;
    GLint pixel_world_scale_=-1, unified_fog_=-1, lod_scale_=-1;
    GLint biome_map_loc_=-1, biome_tint_strength_=-1, biome_uv_transform_=-1;
    GLint sky_fog_color_=-1, sun_light_color_=-1, ambient_floor_=-1;
    GLint fullbright_mode_=-1, cave_enclosure_=-1;
    GLint eye_rel_origin_=-1, sun_world_dir_=-1, water_time_=-1;
    GLint smooth_lighting_loc_=-1, no_sharp_cubes_loc_=-1, color_grade_loc_=-1;
    GLint fog_enabled_loc_=-1, dynamic_leaves_loc_=-1, leaf_wind_params_loc_=-1;
    GLint view_to_world_rot_=-1, sun_shadow_mvp_=-1, shadow_map_loc_=-1, has_shadow_map_=-1, shadow_texel_=-1;
    GLint num_point_lights_=-1;
    std::array<GLint,8> point_light_pos_{-1,-1,-1,-1,-1,-1,-1,-1};
    std::array<GLint,8> point_light_col_{-1,-1,-1,-1,-1,-1,-1,-1};
    std::string gpu_renderer_str_, gpu_version_str_;
    GLint cloud_mode_loc_=-1, cloud_layer_loc_=-1, cloud_eye_rel_=-1, cloud_anchor_loc_=-1, cloud_morph_loc_=-1;
    GLint cloud_vox_eye_loc_=-1, cloud_vox_anchor_loc_=-1;
    GLint cloud_slab_=-1, cloud_opacity_=-1, cloud_sun_dir_=-1, cloud_noise_tex_loc_=-1;
    GLint cloud_scene_depth_tex_loc_=-1, cloud_has_scene_depth_loc_=-1, cloud_premult_loc_=-1;
    GLint cloud_viewport_loc_=-1, cloud_proj_params_loc_=-1, cloud_forward_loc_=-1;
    GLint cloud_lit_color_=-1, cloud_shade_color_=-1, cloud_fog_color_=-1;
    GLint cloud_up_low_tex_loc_=-1, cloud_up_depth_tex_loc_=-1, cloud_up_texel_loc_=-1, cloud_up_has_depth_loc_=-1;
    int cloud_mode_=3;
    double fov_y_slope_=0.65;
    int lighting_quality_=1;
    bool no_sharp_cubes_=false;
    bool dynamic_leaves_=true;
    bool fog_enabled_=true;
    bool fancy_sky_=true;
    int star_density_=2;
    bool pending_mode_rebuild_=false;
    int entity_shadow_mode_=2;
    float brightness_gain_=1.0f;
    float contrast_gain_=1.0f;
    struct CachedLampWorld { double wx=0,wy=0,wz=0; float r=0,g=0,b=0,rad=52.0f; };
    std::array<CachedLampWorld,16> cached_lamp_world_{};
    int cached_lamp_count_=0;
    Vec3 cached_lamp_chunk_{std::numeric_limits<std::int64_t>::min(),0,0};
    std::uint64_t cached_lamp_serial_=0;
    Vec3 cached_cave_voxel_{std::numeric_limits<std::int64_t>::min(),0,0};
    std::uint64_t cached_cave_serial_=0;
    double cached_target_cave_enclosure_=0.0;
    static constexpr int biome_tex_size=256;
    static constexpr std::int64_t biome_tex_step=512;
    bool biome_map_valid_=false;
    std::int64_t biome_origin_x_=0, biome_origin_z_=0;
    TerrainVersion biome_map_version_=TerrainVersion::legacy;
    std::uint64_t biome_map_seed_=0;
    std::vector<std::uint32_t> biome_pixels_;
    SDL_Window* window_;
    std::unique_ptr<TerrainMeshWorker<Vertex>> worker_;
    std::unique_ptr<EntityMeshWorker<Vertex>> entity_worker_;
    std::unique_ptr<LodMeshWorker<Vertex>> lod_worker_;
    std::unordered_map<Vec3,Mesh,Vec3Hash> meshes_;
    DrawableMeshList<std::uint32_t> draw_meshes_;
    std::vector<NativeDrawMeta> native_draw_meta_;
    std::vector<ArenaPage> native_pages_;
    std::vector<ArenaPage> lod_pages_;
    std::vector<Vertex> upload_scratch_;
    std::vector<PageDrawBatch> native_page_batches_;
    std::array<std::vector<PageDrawBatch>,max_lod_level+1> lod_page_batches_{};
    std::vector<WaterDrawCmd> frame_water_draws_;
    std::unordered_map<LodCell,LodMesh,LodCellHash> lod_meshes_;
    std::vector<LodDrawable> lod_draw_meshes_;
    LodLayout lod_layout_{};
    Vec3 lod_anchor_{};
    int lod_prev_native_=-1, lod_prev_total_=-1;
    Vec3 order_centre_{};
    bool order_centre_valid_=false;
    TerrainVersion lod_version_=TerrainVersion::biomes;
    std::uint64_t lod_seed_=0;
    std::shared_ptr<const LodEditSnapshot> lod_edits_prev_;
    std::array<std::vector<LodTarget>,max_lod_level+1> lod_level_targets_{};
    std::array<std::size_t,max_lod_level+1> lod_ring_cursors_{};
    std::array<std::size_t,max_lod_level+1> lod_frustum_cursors_{};
    Vector lod_last_frustum_fwd_{};
    bool lod_frustum_fwd_valid_=false;
    std::size_t lod_total_targets_=0;
    std::vector<LodCell> retiring_lod_cells_;
    std::size_t lod_cursor_=0, lod_frontier_idx_=0, lod_gpu_bytes_=0, lod_rejected_count_=0;
    std::uint64_t lod_memory_generation_=0, lod_checked_mem_gen_=0, lod_mesh_builds_=0;
    bool lod_scan_complete_=false;
    std::size_t lod_base_budget_=384u*1024u*1024u;
    std::size_t lod_budget_=384u*1024u*1024u;
    std::size_t detected_vram_mb_=0;
    std::unordered_set<Vec3,Vec3Hash> held_lod1_cells_;
    std::unordered_set<Vec3,Vec3Hash> held_lod2_cells_;
    std::unordered_set<LodCell,LodCellHash> suppressed_lod_cells_;
    std::unordered_set<LodCell,LodCellHash> active_retiring_set_;
    Clock::time_point lod_last_anchor_shift_time_{};
    bool fullbright_=false;
    bool fp_empty_hand_=false;
    double fp_hand_swing_=0.0;
    double smooth_cave_enclosure_=0.0;
    std::vector<LodTarget> lod_b0_fallback_targets_;
    bool lod_b0_all_native_ready_=false;
    ChunkVisibilityCuller vis_culler_;
    std::uint64_t vis_cache_serial_=1;
    Clock::time_point last_vis_serial_bump_{};
    Vec3 last_eye_chunk_{0,0,0};
    void bump_shadow_if_near(Vec3 c) noexcept {
        if(std::abs(c.x-last_eye_chunk_.x)<=20 &&
           std::abs(c.y-last_eye_chunk_.y)<=20 &&
           std::abs(c.z-last_eye_chunk_.z)<=20) {
            ++shadow_scene_serial_;
        }
    }
    // Background planner for distant clipmap ring target lists so chunk-crossing shifts spend 0.000 ms on the render thread!
    class LodTargetPlanner {
    public:
        struct Job {
            std::uint64_t generation=0;
            LodLayout desired{};
            LodLayout prev{};
            bool rebuild_every_level=false;
            std::array<bool,max_lod_level+1> prev_empty{};
            TerrainVersion version=TerrainVersion::biomes;
            std::shared_ptr<const LodEditSnapshot> edits;
            std::uint64_t seed=0;
        };
        struct Output {
            std::uint64_t generation=0;
            LodLayout layout{};
            std::array<bool,max_lod_level+1> rebuilt{};
            std::array<std::vector<LodTarget>,max_lod_level+1> levels{};
        };
    private:
        std::mutex mutex_;
        std::condition_variable cv_;
        bool has_job_=false;
        bool has_output_=false;
        bool stopping_=false;
        std::uint64_t active_generation_=1;
        Job job_{};
        Output output_{};
        std::thread thread_;
        void run() {
            for(;;) {
                Job cur;
                {
                    std::unique_lock lock(mutex_);
                    cv_.wait(lock,[&]{return stopping_ || has_job_;});
                    if(stopping_)return;
                    cur=std::move(job_);
                    has_job_=false;
                }
                Output out;
                out.generation=cur.generation;
                out.layout=cur.desired;
                for(int lvl=1;lvl<=cur.desired.max_level;++lvl) {
                    const bool ring_changed=cur.rebuild_every_level ||
                        !(cur.desired.boxes[lvl]==cur.prev.boxes[lvl]) ||
                        !(cur.desired.boxes[lvl-1]==cur.prev.boxes[lvl-1]) ||
                        cur.prev_empty[lvl];
                    if(ring_changed) {
                        out.rebuilt[lvl]=true;
                        out.levels[lvl]=build_lod_level_targets(cur.desired,lvl,cur.version,cur.edits.get(),cur.seed);
                    }
                }
                {
                    std::lock_guard lock(mutex_);
                    if(stopping_ || out.generation!=active_generation_)continue;
                    output_=std::move(out);
                    has_output_=true;
                }
            }
        }
        void ensure_thread_locked() {
            if(!thread_.joinable() && !stopping_) {
                thread_=std::thread(&LodTargetPlanner::run,this);
            }
        }
    public:
        ~LodTargetPlanner() { stop(); }
        void stop() {
            {
                std::lock_guard lock(mutex_);
                stopping_=true;
                has_job_=false;
                has_output_=false;
            }
            cv_.notify_all();
            if(thread_.joinable())thread_.join();
        }
        void invalidate() {
            std::lock_guard lock(mutex_);
            ++active_generation_;
            has_job_=false;
            has_output_=false;
        }
        void request(Job j) {
            {
                std::lock_guard lock(mutex_);
                ensure_thread_locked();
                j.generation=active_generation_;
                job_=std::move(j);
                has_job_=true;
                has_output_=false;
            }
            cv_.notify_one();
        }
        bool pop(Output& out) {
            std::lock_guard lock(mutex_);
            if(!has_output_ || output_.generation!=active_generation_)return false;
            out=std::move(output_);
            has_output_=false;
            return true;
        }
    };
    LodTargetPlanner lod_planner_;
    LodLayout lod_planned_layout_{};
    bool lod_plan_inflight_=false;
    bool fog_dist_initialized_=false;
    double smooth_fog_dist_=0.0;
    Clock::time_point prev_render_time_{};
    std::vector<MeshEvictionCandidate> eviction_candidates_;
    std::vector<GLuint> doomed_buffers_;
    std::vector<Vec3> lost_coords_;
    std::vector<Vec3> changed_chunks_;
    std::vector<Vec3> changed_sky_;
    std::deque<Vec3> dirty_native_queue_;
    std::unordered_set<Vec3,Vec3Hash> dirty_native_set_;
    std::int64_t prev_clipmap_y_=std::numeric_limits<std::int64_t>::max();
    std::uint64_t prev_optimistic_edit_epoch_=0;
    struct EntityGpu {std::uint64_t revision=0;Vec3 anchor{};GLuint buffer=0;int count=0;bool rejected=false;std::uint64_t memory_generation=0;};
    std::unordered_map<std::uint64_t,EntityGpu> entity_meshes_;
    void erase_entity(decltype(entity_meshes_)::iterator it) {
        if(it->second.buffer) {del_(1,&it->second.buffer);gpu_bytes_-=std::size_t(it->second.count)*sizeof(Vertex);++memory_generation_;++shadow_scene_serial_;}
        if(it->second.rejected)--rejected_entities_;
        entity_meshes_.erase(it);
    }
    std::shared_ptr<const ChunkOrderView> order_;
    std::shared_ptr<const Cache> previous_cache_;
    std::size_t cursor_=0, gpu_bytes_=0;
    std::uint64_t cache_epoch_=0,signature_checks_=0,memory_generation_=0,mesh_builds_=0,priority_generation_=0;
    Vector priority_eye_{};bool farthest_valid_=false;double farthest_distance_=0;Vec3 priority_chunk_{std::numeric_limits<std::int64_t>::min(),0,0};
    std::size_t rejected_meshes_=0;
    std::size_t rejected_entities_=0;
    std::size_t budget_=256u*1024u*1024u;
    static constexpr std::array<Vec3,6> neighbors={Vec3{-1,0,0},Vec3{1,0,0},Vec3{0,-1,0},Vec3{0,1,0},Vec3{0,0,-1},Vec3{0,0,1}};
    static Vec3 add(Vec3 a, Vec3 b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
    static std::int64_t floor_div_lod(std::int64_t n,std::int64_t d) noexcept {
        const auto q=n/d,r=n%d;return q-(r<0?1:0);
    }
    static std::vector<std::uint32_t> build_mip_atlas(const std::uint32_t* src_pixels = nullptr,
                                                       int layer_count = texture_layers,
                                                       const MaterialAtlas* mat_map = nullptr,
                                                       int* out_w = nullptr,
                                                       int* out_h = nullptr,
                                                       int* out_max_id = nullptr) {
        if(!src_pixels) src_pixels = material_pixels.data();
        const int max_id = mat_map
            ? std::clamp<int>(static_cast<int>(mat_map->max_registered_id()), texture_layers, static_cast<int>(max_voxel_id_limit))
            : std::max(texture_layers, layer_count);
        constexpr int kRowsPerCol = 64;
        const int cols = std::max(1, (max_id + kRowsPerCol - 1) / kRowsPerCol);
        const int rows = (cols > 1) ? kRowsPerCol : max_id;
        const int atlas_w = cols * 128;
        const int atlas_h = rows * texture_size;
        if(out_w) *out_w = atlas_w;
        if(out_h) *out_h = atlas_h;
        if(out_max_id) *out_max_id = max_id;
        const int src_layers = mat_map ? std::max(1, static_cast<int>(mat_map->layer_count())) : std::max(1, layer_count);
        std::vector<std::uint32_t> atlas(std::size_t(atlas_w)*std::size_t(atlas_h),0u);
        for(int id=1;id<=max_id;++id) {
            const int slot=id-1;
            const int col=slot/kRowsPerCol;
            const int row=slot%kRowsPerCol;
            const int x_col=col*128;
            const int y0=row*texture_size;
            const int src_layer = mat_map
                ? std::clamp(static_cast<int>(mat_map->layer_for_material(static_cast<Voxel>(id))), 0, src_layers - 1)
                : std::clamp(slot, 0, src_layers - 1);
            const std::size_t src_base=std::size_t(src_layer)*texture_size*texture_size;
            for(int y=0;y<texture_size;++y) {
                for(int x=0;x<texture_size;++x) {
                    atlas[std::size_t(y0+y)*atlas_w+std::size_t(x_col+x)]=src_pixels[src_base+std::size_t(y)*texture_size+std::size_t(x)];
                }
            }
            for(int m=1;m<=6;++m) {
                const int prev_size=texture_size>>(m-1),cur_size=texture_size>>m;
                const int prev_x=x_col+(128-2*prev_size),cur_x=x_col+(128-2*cur_size);
                for(int y=0;y<cur_size;++y) {
                    for(int x=0;x<cur_size;++x) {
                        const std::uint32_t p00=atlas[std::size_t(y0+2*y)*atlas_w+std::size_t(prev_x+2*x)];
                        const std::uint32_t p10=atlas[std::size_t(y0+2*y)*atlas_w+std::size_t(prev_x+2*x+1)];
                        const std::uint32_t p01=atlas[std::size_t(y0+2*y+1)*atlas_w+std::size_t(prev_x+2*x)];
                        const std::uint32_t p11=atlas[std::size_t(y0+2*y+1)*atlas_w+std::size_t(prev_x+2*x+1)];
                        std::uint32_t packed=0;
                        for(int c=0;c<4;++c) {
                            const int shift=c*8;
                            const std::uint32_t avg=((p00>>shift&255u)+(p10>>shift&255u)+(p01>>shift&255u)+(p11>>shift&255u)+2u)>>2;
                            packed|=avg<<shift;
                        }
                        atlas[std::size_t(y0+y)*atlas_w+std::size_t(cur_x+x)]=packed;
                    }
                }
            }
        }
        return atlas;
    }
    void ensure_biome_map(double eye_x,double eye_z,TerrainVersion version,std::uint64_t world_seed=0) {
        if(!biome_texture_)return;
        const std::int64_t cx=floor_div_lod(static_cast<std::int64_t>(std::floor(eye_x)),4096)*4096;
        const std::int64_t cz=floor_div_lod(static_cast<std::int64_t>(std::floor(eye_z)),4096)*4096;
        if(biome_map_valid_ && biome_map_version_==version && biome_map_seed_==world_seed &&
           std::abs(cx-biome_origin_x_)<=8192 && std::abs(cz-biome_origin_z_)<=8192) {
            return;
        }
        biome_origin_x_=cx;
        biome_origin_z_=cz;
        biome_map_version_=version;
        biome_map_seed_=world_seed;
        biome_map_valid_=true;
        biome_pixels_.resize(std::size_t(biome_tex_size)*std::size_t(biome_tex_size));
        const std::int64_t half_span=(std::int64_t(biome_tex_size)*biome_tex_step)/2;
        const std::int64_t x0=cx-half_span, z0=cz-half_span;
        constexpr int sub_stride=8;
        constexpr int grid_n=biome_tex_size/sub_stride+1; // 33x33 coarse samples -> 60x fewer evaluations, zero region-crossing spike!
        std::array<std::array<float,3>,std::size_t(grid_n*grid_n)> raw_coarse{};
        for(int gz=0;gz<grid_n;++gz) {
            const std::int64_t wz=z0+std::int64_t(gz*sub_stride)*biome_tex_step+biome_tex_step/2;
            for(int gx=0;gx<grid_n;++gx) {
                const std::int64_t wx=x0+std::int64_t(gx*sub_stride)*biome_tex_step+biome_tex_step/2;
                raw_coarse[std::size_t(gz*grid_n+gx)]=biome_grass_tint(version,wx,wz,world_seed);
            }
        }
        // Separable 3x3 binomial smoothing across biome boundaries so grass/foliage tints blend silkily:
        std::array<std::array<float,3>,std::size_t(grid_n*grid_n)> tmp_x{}, coarse{};
        for(int gz=0;gz<grid_n;++gz) {
            for(int gx=0;gx<grid_n;++gx) {
                const auto& l=raw_coarse[std::size_t(gz*grid_n+std::max(0,gx-1))];
                const auto& c=raw_coarse[std::size_t(gz*grid_n+gx)];
                const auto& r=raw_coarse[std::size_t(gz*grid_n+std::min(grid_n-1,gx+1))];
                tmp_x[std::size_t(gz*grid_n+gx)]={0.25f*(l[0]+2.0f*c[0]+r[0]),0.25f*(l[1]+2.0f*c[1]+r[1]),0.25f*(l[2]+2.0f*c[2]+r[2])};
            }
        }
        for(int gz=0;gz<grid_n;++gz) {
            const int zm=std::max(0,gz-1), zp=std::min(grid_n-1,gz+1);
            for(int gx=0;gx<grid_n;++gx) {
                const auto& u=tmp_x[std::size_t(zm*grid_n+gx)];
                const auto& c=tmp_x[std::size_t(gz*grid_n+gx)];
                const auto& d=tmp_x[std::size_t(zp*grid_n+gx)];
                coarse[std::size_t(gz*grid_n+gx)]={0.25f*(u[0]+2.0f*c[0]+d[0]),0.25f*(u[1]+2.0f*c[1]+d[1]),0.25f*(u[2]+2.0f*c[2]+d[2])};
            }
        }
        for(int iz=0;iz<biome_tex_size;++iz) {
            const int gz=iz/sub_stride;
            const float fz=float(iz-gz*sub_stride)*(1.0f/float(sub_stride));
            for(int ix=0;ix<biome_tex_size;++ix) {
                const int gx=ix/sub_stride;
                const float fx=float(ix-gx*sub_stride)*(1.0f/float(sub_stride));
                const auto& c00=coarse[std::size_t(gz*grid_n+gx)];
                const auto& c10=coarse[std::size_t(gz*grid_n+(gx+1))];
                const auto& c01=coarse[std::size_t((gz+1)*grid_n+gx)];
                const auto& c11=coarse[std::size_t((gz+1)*grid_n+(gx+1))];
                const float t0=(c00[0]+(c10[0]-c00[0])*fx)*(1.0f-fz)+(c01[0]+(c11[0]-c01[0])*fx)*fz;
                const float t1=(c00[1]+(c10[1]-c00[1])*fx)*(1.0f-fz)+(c01[1]+(c11[1]-c01[1])*fx)*fz;
                const float t2=(c00[2]+(c10[2]-c00[2])*fx)*(1.0f-fz)+(c01[2]+(c11[2]-c01[2])*fx)*fz;
                const auto r=static_cast<std::uint32_t>(std::lround(std::clamp(t0*0.5f,0.0f,1.0f)*255.0f));
                const auto g=static_cast<std::uint32_t>(std::lround(std::clamp(t1*0.5f,0.0f,1.0f)*255.0f));
                const auto b=static_cast<std::uint32_t>(std::lround(std::clamp(t2*0.5f,0.0f,1.0f)*255.0f));
                biome_pixels_[std::size_t(iz)*biome_tex_size+std::size_t(ix)]=r|(g<<8)|(b<<16)|0xff000000u;
            }
        }
        active_texture_(GL_TEXTURE1);
        glBindTexture_(GL_TEXTURE_2D,biome_texture_);
        upload_rgba_tex2d(biome_tex_size,biome_tex_size,biome_pixels_.data());
        active_texture_(GL_TEXTURE0);
    }
    void clear_gl_errors() noexcept {
        if(!glGetError_)return;
        for(int i=0;i<32 && glGetError_()!=GL_NO_ERROR;++i) {}
    }
    void upload_rgba_tex2d(GLsizei w,GLsizei h,const void* pixels) {
        GLint prev_row_len=0, prev_align=4;
        if(glGetIntegerv_ && glPixelStorei_) {
            glGetIntegerv_(GL_UNPACK_ROW_LENGTH,&prev_row_len);
            glGetIntegerv_(GL_UNPACK_ALIGNMENT,&prev_align);
            glPixelStorei_(GL_UNPACK_ROW_LENGTH,0);
            glPixelStorei_(GL_UNPACK_ALIGNMENT,4);
        }
        glTexImage2D_(GL_TEXTURE_2D,0,GL_RGBA,w,h,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
        if(glPixelStorei_) {
            glPixelStorei_(GL_UNPACK_ROW_LENGTH,prev_row_len);
            glPixelStorei_(GL_UNPACK_ALIGNMENT,prev_align);
        }
    }
    GLuint upload_static_vbo(std::size_t bytes,const void* src) noexcept {
        if(bytes==0 || !src || !gen_ || !bind_ || !data_)return 0;
        clear_gl_errors();
        GLuint buffer=0;
        gen_(1,&buffer);
        if(!buffer)return 0;
        bind_(GL_ARRAY_BUFFER,buffer);
        data_(GL_ARRAY_BUFFER,static_cast<GLsizeiptr>(bytes),src,GL_STATIC_DRAW);
        if(glGetError_ && glGetError_()==GL_OUT_OF_MEMORY) {
            bind_(GL_ARRAY_BUFFER,0);
            if(del_)del_(1,&buffer);
            clear_gl_errors();
            return 0;
        }
        return buffer;
    }
    std::array<std::uint64_t,36> signature(const Cache& cache,Vec3 c) {++signature_checks_;return cache.mesh_signature(c);}
    void flush_doomed_buffers() {
        if(!doomed_buffers_.empty()) {
            if(del_)del_(static_cast<GLsizei>(doomed_buffers_.size()),doomed_buffers_.data());
            doomed_buffers_.clear();
        }
    }
    ArenaSlice alloc_in_pool(std::vector<ArenaPage>& pages,std::size_t pool_budget,std::int64_t wx0,std::int64_t wy0,std::int64_t wz0,const std::vector<Vertex>& vertices) {
        if(vertices.empty() || !gen_ || !bind_ || !data_ || !sub_data_)return {};
        const std::size_t vcount=vertices.size();
        const Vec3 sec{
            floor_div_lod(wx0,arena_sector_span),
            floor_div_lod(wy0,arena_sector_span),
            floor_div_lod(wz0,arena_sector_span)
        };
        const std::int64_t ax=sec.x*arena_sector_span;
        const std::int64_t ay=sec.y*arena_sector_span;
        const std::int64_t az=sec.z*arena_sector_span;

        std::size_t chosen=pages.size();
        std::size_t vfirst=0;
        std::size_t free_slot=pages.size();
        for(std::size_t i=0;i<pages.size();++i) {
            auto& p=pages[i];
            if(!p.buffer) {
                if(free_slot==pages.size())free_slot=i;
                continue;
            }
            if(p.sector==sec) {
                if(auto off=p.arena.allocate(vcount)) {
                    chosen=i;
                    vfirst=*off;
                    break;
                }
            }
        }
        if(chosen==pages.size()) {
            // Re-purpose an existing empty warm page of the same capacity before calling glGenBuffers:
            for(std::size_t i=0;i<pages.size();++i) {
                auto& p=pages[i];
                if(p.buffer && p.live_allocs==0 && p.arena.capacity()>=vcount) {
                    p.sector=sec;
                    p.anchor_x=double(ax);
                    p.anchor_y=double(ay);
                    p.anchor_z=double(az);
                    p.arena.clear();
                    auto off=p.arena.allocate(vcount);
                    chosen=i;
                    vfirst=*off;
                    break;
                }
            }
        }
        if(chosen==pages.size()) {
            constexpr std::size_t max_page_verts=393216u; // 9 MB per arena page (~1800 chunks in 1 VBO!)
            const std::size_t budget_verts=(pool_budget+sizeof(Vertex)-1u)/sizeof(Vertex)+256u;
            std::size_t cap_verts=std::max<std::size_t>(vcount,std::min<std::size_t>(max_page_verts,budget_verts));
            auto create_page_vbo=[&](std::size_t cap)->GLuint {
                clear_gl_errors();
                GLuint buf=0;
                gen_(1,&buf);
                if(!buf)return 0;
                bind_(GL_ARRAY_BUFFER,buf);
                data_(GL_ARRAY_BUFFER,static_cast<GLsizeiptr>(cap*sizeof(Vertex)),nullptr,GL_DYNAMIC_DRAW);
                if(glGetError_ && glGetError_()==GL_OUT_OF_MEMORY) {
                    bind_(GL_ARRAY_BUFFER,0);
                    if(del_)del_(1,&buf);
                    clear_gl_errors();
                    return 0;
                }
                return buf;
            };
            GLuint buf=create_page_vbo(cap_verts);
            if(!buf && cap_verts>vcount) {
                cap_verts=vcount;
                buf=create_page_vbo(cap_verts);
            }
            if(!buf)return {};
            if(free_slot==pages.size()) {
                chosen=pages.size();
                pages.push_back(ArenaPage{});
            } else {
                chosen=free_slot;
            }
            auto& p=pages[chosen];
            p.buffer=buf;
            p.sector=sec;
            p.anchor_x=double(ax);
            p.anchor_y=double(ay);
            p.anchor_z=double(az);
            p.arena.reset(cap_verts);
            p.live_allocs=0;
            vfirst=*p.arena.allocate(vcount);
        }

        const float dx=float(wx0-ax);
        const float dy=float(wy0-ay);
        const float dz=float(wz0-az);
        const Vertex* src_ptr=vertices.data();
        if(dx!=0.0f || dy!=0.0f || dz!=0.0f) {
            upload_scratch_.resize(vcount);
            Vertex* dst=upload_scratch_.data();
            for(std::size_t i=0;i<vcount;++i) {
                Vertex v=src_ptr[i];
                v.x+=dx;
                v.y+=dy;
                v.z+=dz;
                dst[i]=v;
            }
            src_ptr=dst;
        }
        auto& page=pages[chosen];
        bind_(GL_ARRAY_BUFFER,page.buffer);
        sub_data_(GL_ARRAY_BUFFER,static_cast<GLintptr>(vfirst*sizeof(Vertex)),static_cast<GLsizeiptr>(vcount*sizeof(Vertex)),src_ptr);
        ++page.live_allocs;
        return ArenaSlice{static_cast<std::uint32_t>(chosen+1u),static_cast<int>(vfirst),static_cast<int>(vcount)};
    }
    void release_from_pool(std::vector<ArenaPage>& pages,std::uint32_t page_id,int first,int count) {
        if(!page_id || page_id>pages.size() || count<=0)return;
        const std::size_t idx=std::size_t(page_id-1u);
        auto& p=pages[idx];
        p.arena.release(static_cast<std::size_t>(first),static_cast<std::size_t>(count));
        if(p.live_allocs>0)--p.live_allocs;
        if(p.live_allocs==0 && p.buffer) {
            p.arena.clear();
            // Keep one warm page in the pool to avoid VBO churn; release extra empty pages!
            std::size_t live_pages=0;
            for(const auto& q:pages)if(q.buffer)++live_pages;
            if(live_pages>1) {
                doomed_buffers_.push_back(p.buffer);
                p.buffer=0;
                p.arena.reset(0);
            }
        }
    }
    void release_all_pool_pages(std::vector<ArenaPage>& pages) {
        for(auto& p:pages) {
            if(p.buffer) {
                doomed_buffers_.push_back(p.buffer);
                p.buffer=0;
            }
            p.live_allocs=0;
            p.arena.reset(0);
        }
        pages.clear();
    }
    void erase_defer_delete(typename std::unordered_map<Vec3,Mesh,Vec3Hash>::iterator it) {
        if(it->second.page_id) {
            release_from_pool(native_pages_,it->second.page_id,it->second.first,it->second.count);
            gpu_bytes_-=std::size_t(it->second.count)*sizeof(Vertex);++memory_generation_;bump_shadow_if_near(it->first);
            const std::size_t di=it->second.draw_index;
            if(di<native_draw_meta_.size()) {
                native_draw_meta_[di]=native_draw_meta_.back();
                native_draw_meta_.pop_back();
            }
            draw_meshes_.erase(di,meshes_);
        }
        if(it->second.rejected)--rejected_meshes_;
        if(farthest_valid_ && priority_distance(it->first)>=farthest_distance_)farthest_valid_=false;
        meshes_.erase(it);
    }
    void erase(typename std::unordered_map<Vec3,Mesh,Vec3Hash>::iterator it) {
        doomed_buffers_.reserve(doomed_buffers_.size()+1);
        erase_defer_delete(it);
        flush_doomed_buffers();
    }
    void erase_lod_defer_delete(typename std::unordered_map<LodCell,LodMesh,LodCellHash>::iterator it) {
        if(it->second.page_id) {
            release_from_pool(lod_pages_,it->second.page_id,it->second.first,it->second.count);
            lod_gpu_bytes_-=std::size_t(it->second.count)*sizeof(Vertex);
            ++lod_memory_generation_;
            const std::size_t idx=it->second.draw_index;
            if(idx<lod_draw_meshes_.size()) {
                const std::size_t last=lod_draw_meshes_.size()-1;
                if(idx!=last) {
                    lod_draw_meshes_[idx]=lod_draw_meshes_[last];
                    auto moved=lod_meshes_.find(lod_draw_meshes_[idx].cell);
                    if(moved!=lod_meshes_.end())moved->second.draw_index=idx;
                }
                lod_draw_meshes_.pop_back();
            }
        }
        if(it->second.rejected && lod_rejected_count_>0)--lod_rejected_count_;
        lod_meshes_.erase(it);
    }
    void clear_all_lod() {
        if(!lod_meshes_.empty() || !lod_pages_.empty()) {
            doomed_buffers_.reserve(doomed_buffers_.size()+lod_pages_.size());
            release_all_pool_pages(lod_pages_);
            flush_doomed_buffers();
            lod_draw_meshes_.clear();
            lod_meshes_.clear();
            lod_gpu_bytes_=0;
            lod_rejected_count_=0;
            ++lod_memory_generation_;
        }
        for(auto& lt:lod_level_targets_)lt.clear();
        lod_ring_cursors_.fill(0);
        lod_frustum_cursors_.fill(0);
        lod_frustum_fwd_valid_=false;
        lod_total_targets_=0;
        retiring_lod_cells_.clear();
        lod_cursor_=0;
        lod_frontier_idx_=0;
        lod_scan_complete_=false;
        lod_layout_={};
        lod_anchor_={};
        lod_prev_native_=-1;
        lod_prev_total_=-1;
        lod_edits_prev_.reset();
        held_lod1_cells_.clear();
        held_lod2_cells_.clear();
        suppressed_lod_cells_.clear();
        lod_b0_fallback_targets_.clear();
        lod_b0_all_native_ready_=false;
        lod_planner_.invalidate();
        lod_planned_layout_={};
        lod_plan_inflight_=false;
        if(lod_worker_)lod_worker_->discard_stale(lod_layout_,lod_version_,nullptr,lod_seed_,no_sharp_cubes_);
    }
    double lod_priority_distance(const LodCell& cell) const noexcept {
        const double s=double(std::int64_t{1}<<cell.level);
        const double x=(double(cell.coord.x)+0.5)*16.0*s-priority_eye_.x;
        const double y=(double(cell.coord.y)+0.5)*16.0*s-priority_eye_.y;
        const double z=(double(cell.coord.z)+0.5)*16.0*s-priority_eye_.z;
        return x*x+y*y+z*z;
    }
    void evict_lod_farther(const LodCell& target,std::size_t bytes) {
        if(bytes<=lod_budget_-lod_gpu_bytes_)return;
        const double target_d2=lod_priority_distance(target);
        struct Cand {LodCell cell;double d2;std::size_t bytes;};
        std::vector<Cand> cands;
        cands.reserve(lod_draw_meshes_.size());
        std::size_t reclaimable=0;
        for(const auto& m:lod_draw_meshes_) {
            // Never evict an out-of-layout retiring parent VBO or active B0 fallback VBO while replacement children are meshing!
            if(!lod_layout_.contains_lod_cell(m.cell))continue;
            const double d2=lod_priority_distance(m.cell);
            if(d2>target_d2 && m.count>0) {
                const std::size_t b=std::size_t(m.count)*sizeof(Vertex);
                cands.push_back({m.cell,d2,b});
                reclaimable+=b;
            }
        }
        const std::size_t needed=bytes-(lod_budget_-lod_gpu_bytes_);
        if(reclaimable<needed)return;
        std::sort(cands.begin(),cands.end(),[](const Cand& a,const Cand& b){return a.d2>b.d2;});
        std::size_t freed=0;
        doomed_buffers_.reserve(doomed_buffers_.size()+cands.size());
        for(const auto& c:cands) {
            if(freed>=needed)break;
            auto it=lod_meshes_.find(c.cell);
            if(it==lod_meshes_.end())continue;
            const auto sig=it->second.signature;
            erase_lod_defer_delete(it);
            lod_meshes_.emplace(c.cell,LodMesh{0,0,0,sig,false,true,lod_memory_generation_,c.bytes,no_drawable_mesh});
            ++lod_rejected_count_;
            lod_scan_complete_=false;
            freed+=c.bytes;
        }
        flush_doomed_buffers();
    }
    static int count_trailing_water_vertices(const std::vector<Vertex>& vertices) noexcept {
        int w=0;
        const int total=static_cast<int>(vertices.size());
        while(w+6<=total && vertices[std::size_t(total-w-1)].material_id()==water) {
            w+=6;
        }
        return w;
    }
    static LodDrawable make_lod_drawable(const LodCell& cell,std::uint32_t page_id,int first,int count,int water_count) noexcept {
        const std::int64_t s=std::int64_t{1}<<cell.level;
        const std::int64_t wx0=cell.coord.x*16*s;
        const std::int64_t wy0=cell.coord.y*16*s;
        const std::int64_t wz0=cell.coord.z*16*s;
        return LodDrawable{
            cell,page_id,first,count,water_count,
            double(wx0),double(wy0),double(wz0),
            double(s),float(s)
        };
    }
    void install_lod_mesh(const LodCell& cell,const LodSignature& sig,const std::vector<Vertex>& vertices) {
        auto it=lod_meshes_.find(cell);
        if(it!=lod_meshes_.end()) {
            doomed_buffers_.reserve(doomed_buffers_.size()+1);
            erase_lod_defer_delete(it);
            flush_doomed_buffers();
        }
        if(vertices.empty()) {
            lod_meshes_.emplace(cell,LodMesh{0,0,0,sig,true,false,0,0,no_drawable_mesh});
            return;
        }
        const std::size_t bytes=vertices.size()*sizeof(Vertex);
        if(bytes>lod_budget_) {
            lod_meshes_.emplace(cell,LodMesh{0,0,0,sig,false,true,lod_memory_generation_,bytes,no_drawable_mesh});
            ++lod_rejected_count_;
            return;
        }
        evict_lod_farther(cell,bytes);
        if(bytes>lod_budget_-lod_gpu_bytes_) {
            lod_meshes_.emplace(cell,LodMesh{0,0,0,sig,false,true,lod_memory_generation_,bytes,no_drawable_mesh});
            ++lod_rejected_count_;
            return;
        }
        const std::int64_t s=std::int64_t{1}<<cell.level;
        const auto slice=alloc_in_pool(lod_pages_,lod_budget_,cell.coord.x*16*s,cell.coord.y*16*s,cell.coord.z*16*s,vertices);
        if(!slice) {
            lod_meshes_.emplace(cell,LodMesh{0,0,0,sig,false,true,lod_memory_generation_,bytes,no_drawable_mesh});
            ++lod_rejected_count_;
            return;
        }
        const int wcount=count_trailing_water_vertices(vertices);
        const std::size_t draw_idx=lod_draw_meshes_.size();
        lod_draw_meshes_.push_back(make_lod_drawable(cell,slice.page_id,slice.first,slice.count,wcount));
        try {
            lod_meshes_.emplace(cell,LodMesh{slice.page_id,slice.first,slice.count,sig,true,false,0,0,draw_idx});
        } catch(...) {
            lod_draw_meshes_.pop_back();
            release_from_pool(lod_pages_,slice.page_id,slice.first,slice.count);
            flush_doomed_buffers();
            throw;
        }
        lod_gpu_bytes_+=bytes;
    }
    const LodTarget& lod_target_at(std::size_t flat_idx) const noexcept {
        for(int lvl=1;lvl<=lod_layout_.max_level;++lvl) {
            const auto n=lod_level_targets_[lvl].size();
            if(flat_idx<n)return lod_level_targets_[lvl][flat_idx];
            flat_idx-=n;
        }
        return lod_level_targets_[1][0];
    }
    bool is_lod_cell_ready(const LodCell& cell,TerrainVersion version,const LodEditSnapshot* edits,std::uint64_t world_seed=0) const noexcept {
        if(!lod_layout_.contains_lod_cell(cell))return false;
        auto it=lod_meshes_.find(cell);
        if(it!=lod_meshes_.end())return it->second.ready;
        const std::int64_t s=std::int64_t{1}<<cell.level;
        const std::int64_t cell_world=16*s;
        const std::int64_t wx0=cell.coord.x*cell_world;
        const std::int64_t wz0=cell.coord.z*cell_world;
        if(wx0>=coordinate_limit || wx0+cell_world<=-coordinate_limit ||
           wz0>=coordinate_limit || wz0+cell_world<=-coordinate_limit) {
            return true;
        }
        if(cell.level==lod_layout_.max_level) {
            const double cx_world=double(lod_layout_.centre.x)*16.0+8.0;
            const double cy_world=double(lod_layout_.centre.y)*16.0+8.0;
            const double cz_world=double(lod_layout_.centre.z)*16.0+8.0;
            const double wx=(double(cell.coord.x)+0.5)*double(cell_world)-cx_world;
            const double wy=(double(cell.coord.y)+0.5)*double(cell_world)-cy_world;
            const double wz=(double(cell.coord.z)+0.5)*double(cell_world)-cz_world;
            const double max_r=double(lod_layout_.total_radius*16)+double(cell_world)*1.75;
            if(wx*wx+wy*wy+wz*wz>max_r*max_r)return true;
        }
        std::int64_t band_ly0=0, band_ly1=-1;
        lod_column_vertical_bounds(version,cell.level,cell.coord.x,cell.coord.z,band_ly0,band_ly1,world_seed);
        if(cell.level==1 && (version==TerrainVersion::realistic || version==TerrainVersion::biomes) &&
           cell.coord.y<=band_ly1 && (lod_layout_.border_mask(1,cell.coord)&0x003Fu)!=0u) {
            const std::int64_t cave_floor_wy=(version==TerrainVersion::realistic)?realistic_stone_floor:-144;
            const std::int64_t cap_ly0=std::max(floor_div_lod(cave_floor_wy,32),(lod_layout_.boxes[0].y0/2)-1);
            if(cap_ly0<=band_ly1) band_ly0=std::min(band_ly0,cap_ly0);
        }
        if((cell.coord.y<band_ly0 || cell.coord.y>band_ly1) && (!edits || edits->region_signature(cell)==0)) {
            return true;
        }
        return false;
    }
    double priority_distance(Vec3 c) const {
        double x=c.x*16.0+8-priority_eye_.x,y=c.y*16.0+8-priority_eye_.y,z=c.z*16.0+8-priority_eye_.z;
        return x*x+y*y+z*z;
    }
    bool may_fit(Vec3 target,std::size_t bytes) {
        if(bytes>budget_)return false;
        if(bytes<=budget_-gpu_bytes_)return true;
        if(!farthest_valid_) {
            farthest_distance_=0;for(const auto& m:draw_meshes_.items())farthest_distance_=std::max(farthest_distance_,priority_distance(m.coord));
            farthest_valid_=true;
        }
        return priority_distance(target)<farthest_distance_;
    }
    void evict_farther(Vec3 target,std::size_t bytes) {
        if(bytes<=budget_-gpu_bytes_)return;
        const double target_d2=priority_distance(target);
        eviction_candidates_.clear();
        for(const auto& mesh:draw_meshes_.items()) {
            const double d2=priority_distance(mesh.coord);
            if(d2>target_d2 && mesh.count>0)eviction_candidates_.push_back({mesh.coord,d2,std::size_t(mesh.count)*sizeof(Vertex)});
        }
        auto plan=mesh_eviction_plan(eviction_candidates_,target_d2,bytes-(budget_-gpu_bytes_));
        if(plan.empty())return;
        doomed_buffers_.reserve(doomed_buffers_.size()+plan.size());
        for(auto coord:plan) {
            auto it=meshes_.find(coord);if(it==meshes_.end())continue;
            auto sig=it->second.signature;auto req=std::size_t(it->second.count)*sizeof(Vertex);
            erase_defer_delete(it);
            meshes_.emplace(coord,Mesh{0,0,0,sig,0,true,memory_generation_,priority_generation_,req});++rejected_meshes_;
        }
        flush_doomed_buffers();
    }
    static void quad(std::vector<Vertex>& vertices,const MeshQuad& q,RgbLight light,float sunlight=1,float seam_ok=1.0f) {
        constexpr std::array<int,6> standard={0,1,2,0,2,3}, flipped={1,2,3,1,3,0};
        const auto& triangles=q.ambient[0]+q.ambient[2]>q.ambient[1]+q.ambient[3] ? flipped : standard;
        for(int i : triangles) {
            auto p=q.corners[i]; vertices.push_back(Vertex::voxel(float(p.x),float(p.y),float(p.z),ambient_factor(q.ambient[i]),sunlight,seam_ok,q.material,float(q.axis==0?q.direction:0),float(q.axis==1?q.direction:0),float(q.axis==2?q.direction:0),light.r/15.0f,light.g/15.0f,light.b/15.0f));
        }
    }
    static void smooth_quad(std::vector<Vertex>& vertices,const SmoothQuad& q,RgbLight light,float sunlight=1.0f,float seam_ok=1.0f) {
        constexpr std::array<int,6> standard={0,1,2,0,2,3}, flipped={1,2,3,1,3,0};
        const float d02=q.verts[0].nx*q.verts[2].nx+q.verts[0].ny*q.verts[2].ny+q.verts[0].nz*q.verts[2].nz;
        const float d13=q.verts[1].nx*q.verts[3].nx+q.verts[1].ny*q.verts[3].ny+q.verts[1].nz*q.verts[3].nz;
        const bool use_flip=(std::fabs(d02-d13)>0.02f)?(d13>d02):((q.verts[0].ao+q.verts[2].ao)<(q.verts[1].ao+q.verts[3].ao));
        const auto& triangles=use_flip?flipped:standard;
        const float lr=light.r/15.0f,lg=light.g/15.0f,lb=light.b/15.0f;
        for(int i:triangles) {
            const auto& sv=q.verts[i];
            vertices.push_back(Vertex::voxel(sv.x,sv.y,sv.z,sv.ao,sunlight,seam_ok,q.material,sv.nx,sv.ny,sv.nz,lr,lg,lb));
        }
    }
    static std::vector<Vertex> encode_mesh(const std::vector<MeshQuad>& faces) {
        std::vector<Vertex> vertices;vertices.reserve(faces.size()*6);
        bool any_water=false;
        for(const auto& face:faces) {
            if(face.material==water) {any_water=true;continue;}
            auto key=face.light_key;
            const float seam_ok=(key&lod_seam_skirt_flag)?0.0f:1.0f;
            quad(vertices,face,RgbLight{std::uint8_t((key>>4)&15),std::uint8_t((key>>8)&15),std::uint8_t((key>>12)&15)},float(key&15)/15.0f,seam_ok);
        }
        if(any_water) {
            for(const auto& face:faces) {
                if(face.material!=water)continue;
                auto key=face.light_key;
                const float seam_ok=(key&lod_seam_skirt_flag)?0.0f:1.0f;
                quad(vertices,face,RgbLight{std::uint8_t((key>>4)&15),std::uint8_t((key>>8)&15),std::uint8_t((key>>12)&15)},float(key&15)/15.0f,seam_ok);
            }
        }
        return vertices;
    }
    static std::vector<Vertex> encode_smooth_mesh(const std::vector<SmoothQuad>& faces) {
        std::vector<Vertex> vertices;vertices.reserve(faces.size()*6);
        bool any_water=false;
        for(const auto& face:faces) {
            if(face.material==water) {any_water=true;continue;}
            auto key=face.light_key;
            const float seam_ok=(key&lod_seam_skirt_flag)?0.0f:1.0f;
            smooth_quad(vertices,face,RgbLight{std::uint8_t((key>>4)&15),std::uint8_t((key>>8)&15),std::uint8_t((key>>12)&15)},float(key&15)/15.0f,seam_ok);
        }
        if(any_water) {
            for(const auto& face:faces) {
                if(face.material!=water)continue;
                auto key=face.light_key;
                const float seam_ok=(key&lod_seam_skirt_flag)?0.0f:1.0f;
                smooth_quad(vertices,face,RgbLight{std::uint8_t((key>>4)&15),std::uint8_t((key>>8)&15),std::uint8_t((key>>12)&15)},float(key&15)/15.0f,seam_ok);
            }
        }
        return vertices;
    }
    static std::vector<Vertex> encode_entity(const EntityMesh& mesh) {
        std::vector<Vertex> vertices;vertices.reserve(mesh.quads.size()*6);
        for(const auto& q:mesh.quads)quad(vertices,q,{});
        return vertices;
    }
    static std::vector<Vertex> encode_smooth_entity(const SmoothEntityMesh& mesh) {
        std::vector<Vertex> vertices;vertices.reserve(mesh.quads.size()*6);
        for(const auto& q:mesh.quads)smooth_quad(vertices,q,{});
        return vertices;
    }
    void install_entity(std::uint64_t id,std::uint64_t revision,Vec3 anchor,const std::vector<Vertex>& vertices) {
        auto it=entity_meshes_.find(id);if(it!=entity_meshes_.end())erase_entity(it);
        const auto bytes=vertices.size()*sizeof(Vertex);EntityGpu gpu{revision,anchor,0,0};
        if(bytes<=budget_-gpu_bytes_) {
            if(bytes) {
                gpu.buffer=upload_static_vbo(bytes,vertices.data());
                if(gpu.buffer) {
                    gpu.count=static_cast<int>(vertices.size());gpu_bytes_+=bytes;++shadow_scene_serial_;
                } else {gpu.rejected=true;}
            }
        } else gpu.rejected=true;
        if(gpu.rejected) {gpu.memory_generation=memory_generation_;++rejected_entities_;}
        entity_meshes_.emplace(id,gpu);
    }
    void install_mesh(Vec3 c,const std::array<std::uint64_t,36>& sig,const std::vector<Vertex>& vertices) {
        auto it=meshes_.find(c);if(it!=meshes_.end())erase(it);
        if(vertices.empty()) { meshes_.emplace(c,Mesh{0,0,0,sig,cache_epoch_}); return; }
        std::size_t bytes=vertices.size()*sizeof(Vertex);
        evict_farther(c,bytes);
        if(bytes>budget_-gpu_bytes_) {meshes_.emplace(c,Mesh{0,0,0,sig,cache_epoch_,true,memory_generation_,priority_generation_,bytes});++rejected_meshes_;return;}
        const auto slice=alloc_in_pool(native_pages_,budget_,c.x*16,c.y*16,c.z*16,vertices);
        if(!slice) {meshes_.emplace(c,Mesh{0,0,0,sig,cache_epoch_,true,memory_generation_,priority_generation_,bytes});++rejected_meshes_;return;}
        const int count_w=count_trailing_water_vertices(vertices);
        const auto draw_index=draw_meshes_.insert(c,slice.page_id,slice.count);
        native_draw_meta_.push_back({slice.first,count_w});
        try {meshes_.emplace(c,Mesh{slice.page_id,slice.first,slice.count,sig,cache_epoch_,false,0,0,0,draw_index});}
        catch(...) {native_draw_meta_.pop_back();draw_meshes_.pop_back();release_from_pool(native_pages_,slice.page_id,slice.first,slice.count);flush_doomed_buffers();throw;}
        gpu_bytes_+=bytes;farthest_valid_=false;bump_shadow_if_near(c);
    }
    bool update_one(const Cache& cache,Vec3 c) {
        auto current=cache.get(c);auto it=meshes_.find(c);
        if(!current || current->empty) {if(it!=meshes_.end())erase(it);return false;}
        auto sig=signature(cache,c);
        if(it!=meshes_.end() && it->second.signature==sig && (!it->second.rejected || (it->second.memory_generation==memory_generation_ && it->second.priority_generation==priority_generation_))) {it->second.checked_epoch=cache_epoch_;return false;}
        ++mesh_builds_;
        if(no_sharp_cubes_) {
            auto faces=build_terrain_mesh_smooth(cache,c);
            install_mesh(c,sig,encode_smooth_mesh(faces));
        } else {
            auto faces=build_terrain_mesh(cache,c);
            install_mesh(c,sig,encode_mesh(faces));
        }
        return true;
    }
    void bind_scene_vertex_layout(GLuint buffer) {
        bind_(GL_ARRAY_BUFFER,buffer);
        glVertexPointer_(3,GL_FLOAT,sizeof(Vertex),reinterpret_cast<const void*>(offsetof(Vertex,x)));
        glColorPointer_(4,GL_UNSIGNED_BYTE,sizeof(Vertex),reinterpret_cast<const void*>(offsetof(Vertex,r)));
        glNormalPointer_(GL_BYTE,sizeof(Vertex),reinterpret_cast<const void*>(offsetof(Vertex,nx)));
        glTexCoordPointer_(2,GL_SHORT,sizeof(Vertex),reinterpret_cast<const void*>(offsetof(Vertex,lx)));
    }
    void submit_batch_draws(const PageDrawBatch& batch) {
        const std::size_t n=batch.firsts.size();
        if(!n)return;
        if(n==1) {
            glDrawArrays_(GL_TRIANGLES,batch.firsts[0],batch.counts[0]);
        } else if(multi_draw_) {
            multi_draw_(GL_TRIANGLES,batch.firsts.data(),batch.counts.data(),static_cast<GLsizei>(n));
        } else {
            for(std::size_t i=0;i<n;++i) {
                glDrawArrays_(GL_TRIANGLES,batch.firsts[i],batch.counts[i]);
            }
        }
    }
    void draw_vertices_range(GLuint buffer,int first,int count) {
        if(!buffer || count<=0)return;
        bind_scene_vertex_layout(buffer);
        glDrawArrays_(GL_TRIANGLES,first,count);
    }
    void draw_vertices(GLuint buffer,int count) {
        draw_vertices_range(buffer,0,count);
    }
    void temp_draw(const std::vector<Vertex>& vertices) {
        if(vertices.empty()) return;
        if(!stream_buffer_)gen_(1,&stream_buffer_);
        if(!stream_buffer_)return;
        bind_(GL_ARRAY_BUFFER,stream_buffer_);
        data_(GL_ARRAY_BUFFER,static_cast<GLsizeiptr>(vertices.size()*sizeof(Vertex)),vertices.data(),GL_STREAM_DRAW);
        draw_vertices(stream_buffer_,static_cast<int>(vertices.size()));
    }
public:
    explicit GLScene(SDL_Window* window,std::size_t budget=256u*1024u*1024u,bool async_mesh=false,
                     std::size_t async_queue_limit=TerrainMeshWorker<Vertex>::default_limit)
        : window_(window),
          worker_(async_mesh?std::make_unique<TerrainMeshWorker<Vertex>>(
              encode_mesh,
              TerrainMeshWorker<Vertex>::recommended_threads(),
              async_queue_limit,
              encode_smooth_mesh):nullptr),
          entity_worker_(async_mesh?std::make_unique<EntityMeshWorker<Vertex>>(encode_entity,encode_smooth_entity):nullptr),
          lod_worker_(async_mesh?std::make_unique<LodMeshWorker<Vertex>>(encode_mesh,0,encode_smooth_mesh):nullptr),
          budget_(budget) {}
    bool init() {
#define LOAD_GL(name) name##_ = reinterpret_cast<decltype(name##_)>(SDL_GL_GetProcAddress(#name)); if(!name##_) return false;
        GL_BASE_LIST(LOAD_GL)
#undef LOAD_GL
        gen_=reinterpret_cast<PFNGLGENBUFFERSPROC>(SDL_GL_GetProcAddress("glGenBuffers"));
        bind_=reinterpret_cast<PFNGLBINDBUFFERPROC>(SDL_GL_GetProcAddress("glBindBuffer"));
        data_=reinterpret_cast<PFNGLBUFFERDATAPROC>(SDL_GL_GetProcAddress("glBufferData"));
        sub_data_=reinterpret_cast<PFNGLBUFFERSUBDATAPROC>(SDL_GL_GetProcAddress("glBufferSubData"));
        del_=reinterpret_cast<PFNGLDELETEBUFFERSPROC>(SDL_GL_GetProcAddress("glDeleteBuffers"));
        use_=reinterpret_cast<PFNGLUSEPROGRAMPROC>(SDL_GL_GetProcAddress("glUseProgram"));
        void* md=SDL_GL_GetProcAddress("glMultiDrawArrays");
        if(!md)md=SDL_GL_GetProcAddress("glMultiDrawArraysEXT");
        multi_draw_=reinterpret_cast<MultiDrawArraysProc>(md);
        if(!gen_ || !bind_ || !data_ || !sub_data_ || !del_ || !use_) return false;
#define GL_PROC(field,type,name) field=reinterpret_cast<type>(SDL_GL_GetProcAddress(name));if(!field) return false;
        GL_PROC(create_shader_,PFNGLCREATESHADERPROC,"glCreateShader") GL_PROC(shader_source_,PFNGLSHADERSOURCEPROC,"glShaderSource")
        GL_PROC(compile_shader_,PFNGLCOMPILESHADERPROC,"glCompileShader") GL_PROC(get_shader_,PFNGLGETSHADERIVPROC,"glGetShaderiv")
        GL_PROC(shader_log_,PFNGLGETSHADERINFOLOGPROC,"glGetShaderInfoLog") GL_PROC(delete_shader_,PFNGLDELETESHADERPROC,"glDeleteShader")
        GL_PROC(create_program_,PFNGLCREATEPROGRAMPROC,"glCreateProgram") GL_PROC(attach_shader_,PFNGLATTACHSHADERPROC,"glAttachShader")
        GL_PROC(link_program_,PFNGLLINKPROGRAMPROC,"glLinkProgram") GL_PROC(get_program_,PFNGLGETPROGRAMIVPROC,"glGetProgramiv")
        GL_PROC(program_log_,PFNGLGETPROGRAMINFOLOGPROC,"glGetProgramInfoLog") GL_PROC(delete_program_,PFNGLDELETEPROGRAMPROC,"glDeleteProgram")
        GL_PROC(uniform_location_,PFNGLGETUNIFORMLOCATIONPROC,"glGetUniformLocation") GL_PROC(uniform1i_,PFNGLUNIFORM1IPROC,"glUniform1i")
        GL_PROC(uniform1f_,PFNGLUNIFORM1FPROC,"glUniform1f") GL_PROC(uniform3f_,PFNGLUNIFORM3FPROC,"glUniform3f") GL_PROC(uniform4f_,PFNGLUNIFORM4FPROC,"glUniform4f")
        GL_PROC(uniform_mat3_,PFNGLUNIFORMMATRIX3FVPROC,"glUniformMatrix3fv") GL_PROC(uniform_mat4_,PFNGLUNIFORMMATRIX4FVPROC,"glUniformMatrix4fv")
        GL_PROC(active_texture_,PFNGLACTIVETEXTUREPROC,"glActiveTexture")
        GL_PROC(client_active_texture_,PFNGLCLIENTACTIVETEXTUREARBPROC,"glClientActiveTexture")
#undef GL_PROC
        if(glGetString_) {
            if(const auto* r=glGetString_(GL_RENDERER)) gpu_renderer_str_=reinterpret_cast<const char*>(r);
            if(const auto* v=glGetString_(GL_VERSION))  gpu_version_str_=reinterpret_cast<const char*>(v);
        }
        if(glGetIntegerv_ && glGetError_) {
            clear_gl_errors();
            GLint nv_total_kb=0;
            glGetIntegerv_(0x9048,&nv_total_kb); // GL_GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX
            if(glGetError_()==GL_NO_ERROR && nv_total_kb>=131072) {
                detected_vram_mb_=static_cast<std::size_t>(nv_total_kb)/1024u;
            } else {
                clear_gl_errors();
                GLint ati_mem[4]={0,0,0,0};
                glGetIntegerv_(0x87FB,ati_mem); // GL_VBO_FREE_MEMORY_ATI (AMD Radeon / RX series)
                if(glGetError_()==GL_NO_ERROR && ati_mem[0]>=131072) {
                    detected_vram_mb_=static_cast<std::size_t>(ati_mem[0])/1024u;
                } else {
                    clear_gl_errors();
                    glGetIntegerv_(0x87FC,ati_mem); // GL_TEXTURE_FREE_MEMORY_ATI
                    if(glGetError_()==GL_NO_ERROR && ati_mem[0]>=131072) {
                        detected_vram_mb_=static_cast<std::size_t>(ati_mem[0])/1024u;
                    }
                }
            }
            clear_gl_errors();
        }
        auto load_fbo_proc=[](const char* core_name,const char* ext_name)->void* {
            void* p=SDL_GL_GetProcAddress(core_name);
            return p?p:SDL_GL_GetProcAddress(ext_name);
        };
        gen_fbo_=reinterpret_cast<GenFboProc>(load_fbo_proc("glGenFramebuffers","glGenFramebuffersEXT"));
        del_fbo_=reinterpret_cast<DelFboProc>(load_fbo_proc("glDeleteFramebuffers","glDeleteFramebuffersEXT"));
        bind_fbo_=reinterpret_cast<BindFboProc>(load_fbo_proc("glBindFramebuffer","glBindFramebufferEXT"));
        fbo_tex2d_=reinterpret_cast<FboTex2DProc>(load_fbo_proc("glFramebufferTexture2D","glFramebufferTexture2DEXT"));
        check_fbo_=reinterpret_cast<CheckFboProc>(load_fbo_proc("glCheckFramebufferStatus","glCheckFramebufferStatusEXT"));
        GLint depth=0; glGetIntegerv_(GL_DEPTH_BITS,&depth); if(depth<16) return false;
        auto shader=[&](GLenum type,const char* source)->GLuint {
            GLuint id=create_shader_(type);if(!id) return 0; shader_source_(id,1,&source,nullptr);compile_shader_(id);
            GLint ok=0;get_shader_(id,GL_COMPILE_STATUS,&ok);if(!ok) {char log[2048]{};shader_log_(id,sizeof(log),nullptr,log);std::cerr<<"OpenGL shader: "<<log<<'\n';delete_shader_(id);return 0;} return id;
        };
        GLuint vs=shader(GL_VERTEX_SHADER,gl_scene_vert),fs=shader(GL_FRAGMENT_SHADER,gl_scene_frag);
        if(!vs || !fs) {if(vs) delete_shader_(vs);if(fs) delete_shader_(fs);return false;}
        program_=create_program_();if(program_) {attach_shader_(program_,vs);attach_shader_(program_,fs);link_program_(program_);}
        delete_shader_(vs);delete_shader_(fs);
        GLint linked=0;if(program_) get_program_(program_,GL_LINK_STATUS,&linked);
        if(!linked) {char log[2048]{};if(program_)program_log_(program_,sizeof(log),nullptr,log);std::cerr<<"OpenGL shader link: "<<log<<'\n';return false;}
        phase_=uniform_location_(program_,"phase");
        max_distance_=uniform_location_(program_,"max_distance");
        atlas_location_=uniform_location_(program_,"atlas");
        atlas_params_loc_=uniform_location_(program_,"atlas_params");
        chunk_offset_=uniform_location_(program_,"chunk_offset");
        pitch_trig_=uniform_location_(program_,"pitch_trig");
        pixel_world_scale_=uniform_location_(program_,"pixel_world_scale");
        unified_fog_=uniform_location_(program_,"unified_fog");
        lod_scale_=uniform_location_(program_,"lod_scale");
        biome_map_loc_=uniform_location_(program_,"biome_map");
        biome_tint_strength_=uniform_location_(program_,"biome_tint_strength");
        biome_uv_transform_=uniform_location_(program_,"biome_uv_transform");
        sky_fog_color_=uniform_location_(program_,"sky_fog_color");
        sun_light_color_=uniform_location_(program_,"sun_light_color");
        ambient_floor_=uniform_location_(program_,"ambient_floor");
        eye_rel_origin_=uniform_location_(program_,"eye_rel_origin");
        fullbright_mode_=uniform_location_(program_,"fullbright_mode");
        cave_enclosure_=uniform_location_(program_,"cave_enclosure");
        sun_world_dir_=uniform_location_(program_,"sun_world_dir");
        water_time_=uniform_location_(program_,"water_time");
        smooth_lighting_loc_=uniform_location_(program_,"smooth_lighting");
        no_sharp_cubes_loc_=uniform_location_(program_,"no_sharp_cubes");
        color_grade_loc_=uniform_location_(program_,"color_grade");
        fog_enabled_loc_=uniform_location_(program_,"fog_enabled");
        dynamic_leaves_loc_=uniform_location_(program_,"dynamic_leaves");
        leaf_wind_params_loc_=uniform_location_(program_,"leaf_wind_params");
        view_to_world_rot_=uniform_location_(program_,"view_to_world_rot");
        sun_shadow_mvp_=uniform_location_(program_,"sun_shadow_mvp");
        shadow_map_loc_=uniform_location_(program_,"shadow_map");
        has_shadow_map_=uniform_location_(program_,"has_shadow_map");
        shadow_texel_=uniform_location_(program_,"shadow_texel");
        num_point_lights_=uniform_location_(program_,"num_point_lights");
        for(int li=0;li<8;++li) {
            const std::string p_name="point_light_pos["+std::to_string(li)+"]";
            const std::string c_name="point_light_col["+std::to_string(li)+"]";
            point_light_pos_[std::size_t(li)]=uniform_location_(program_,p_name.c_str());
            point_light_col_[std::size_t(li)]=uniform_location_(program_,c_name.c_str());
        }

        GLuint cvs=shader(GL_VERTEX_SHADER,gl_cloud_vert),cfs=shader(GL_FRAGMENT_SHADER,gl_cloud_frag);
        if(!cvs || !cfs) {if(cvs) delete_shader_(cvs);if(cfs) delete_shader_(cfs);return false;}
        cloud_program_=create_program_();if(cloud_program_) {attach_shader_(cloud_program_,cvs);attach_shader_(cloud_program_,cfs);link_program_(cloud_program_);}
        delete_shader_(cvs);delete_shader_(cfs);
        GLint clinked=0;if(cloud_program_) get_program_(cloud_program_,GL_LINK_STATUS,&clinked);
        if(!clinked) {char log[2048]{};if(cloud_program_)program_log_(cloud_program_,sizeof(log),nullptr,log);std::cerr<<"OpenGL cloud shader link: "<<log<<'\n';return false;}
        cloud_mode_loc_=uniform_location_(cloud_program_,"cloud_mode");
        cloud_layer_loc_=uniform_location_(cloud_program_,"cloud_layer");
        cloud_eye_rel_=uniform_location_(cloud_program_,"cloud_eye_rel");
        cloud_anchor_loc_=uniform_location_(cloud_program_,"cloud_anchor");
        cloud_morph_loc_=uniform_location_(cloud_program_,"cloud_morph");
        cloud_vox_eye_loc_=uniform_location_(cloud_program_,"cloud_vox_eye");
        cloud_vox_anchor_loc_=uniform_location_(cloud_program_,"cloud_vox_anchor");
        cloud_slab_=uniform_location_(cloud_program_,"cloud_slab");
        cloud_sun_dir_=uniform_location_(cloud_program_,"cloud_sun_dir");
        cloud_opacity_=uniform_location_(cloud_program_,"cloud_opacity");
        cloud_lit_color_=uniform_location_(cloud_program_,"cloud_lit_color");
        cloud_shade_color_=uniform_location_(cloud_program_,"cloud_shade_color");
        cloud_fog_color_=uniform_location_(cloud_program_,"cloud_fog_color");
        cloud_noise_tex_loc_=uniform_location_(cloud_program_,"cloud_noise_tex");
        cloud_scene_depth_tex_loc_=uniform_location_(cloud_program_,"cloud_scene_depth_tex");
        cloud_has_scene_depth_loc_=uniform_location_(cloud_program_,"cloud_has_scene_depth");
        cloud_premult_loc_=uniform_location_(cloud_program_,"cloud_premult");
        cloud_viewport_loc_=uniform_location_(cloud_program_,"cloud_viewport");
        cloud_proj_params_loc_=uniform_location_(cloud_program_,"cloud_proj_params");
        cloud_forward_loc_=uniform_location_(cloud_program_,"cloud_forward");

        if(gen_fbo_ && del_fbo_ && bind_fbo_ && fbo_tex2d_ && check_fbo_) {
            GLuint uvs=shader(GL_VERTEX_SHADER,gl_cloud_upsample_vert), ufs=shader(GL_FRAGMENT_SHADER,gl_cloud_upsample_frag);
            if(uvs && ufs) {
                cloud_upsample_program_=create_program_();
                if(cloud_upsample_program_) { attach_shader_(cloud_upsample_program_,uvs); attach_shader_(cloud_upsample_program_,ufs); link_program_(cloud_upsample_program_); }
            }
            if(uvs) delete_shader_(uvs);
            if(ufs) delete_shader_(ufs);
            GLint ulinked=0;
            if(cloud_upsample_program_) get_program_(cloud_upsample_program_,GL_LINK_STATUS,&ulinked);
            if(ulinked) {
                cloud_up_low_tex_loc_=uniform_location_(cloud_upsample_program_,"cloud_low_tex");
                cloud_up_depth_tex_loc_=uniform_location_(cloud_upsample_program_,"cloud_scene_depth_tex");
                cloud_up_texel_loc_=uniform_location_(cloud_upsample_program_,"low_texel_size");
                cloud_up_has_depth_loc_=uniform_location_(cloud_upsample_program_,"has_scene_depth");
            } else if(cloud_upsample_program_) {
                delete_program_(cloud_upsample_program_);
                cloud_upsample_program_=0;
            }
            clear_gl_errors();
        }

        gen_(1,&stream_buffer_);
        if(!stream_buffer_) return false;
        bind_(GL_ARRAY_BUFFER,0);

        glGenTextures_(1,&material_texture_);if(!material_texture_) return false;
        active_texture_(GL_TEXTURE0);glBindTexture_(GL_TEXTURE_2D,material_texture_);
        glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        const auto mip_atlas=build_mip_atlas(nullptr,texture_layers,nullptr,&atlas_w_,&atlas_h_,&atlas_max_id_);
        upload_rgba_tex2d(atlas_w_,atlas_h_,mip_atlas.data());

        glGenTextures_(1,&biome_texture_);if(!biome_texture_) return false;
        glBindTexture_(GL_TEXTURE_2D,biome_texture_);
        glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        const std::uint32_t neutral_biome=0x808080ffu;
        upload_rgba_tex2d(1,1,&neutral_biome);

        glGenTextures_(1,&cloud_noise_texture_);if(!cloud_noise_texture_) return false;
        glBindTexture_(GL_TEXTURE_2D,cloud_noise_texture_);
        glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_REPEAT);glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_REPEAT);
        {
            auto hash_cell=[](int cx,int cy,std::uint64_t salt) noexcept -> std::uint64_t {
                std::uint64_t h=static_cast<std::uint64_t>(cx)*0x9e3779b97f4a7c15ULL
                               ^static_cast<std::uint64_t>(cy)*0xbf58476d1ce4e5b9ULL
                               ^salt;
                h=(h^(h>>30))*0xbf58476d1ce4e5b9ULL;
                h=(h^(h>>27))*0x94d049bb133111ebULL;
                return h^(h>>31);
            };
            // Seamless periodic 2D inverted Worley cellular distance on a [0,1)^2 torus with N x N cells:
            auto tileable_inv_worley=[&](float u,float v,int cells,std::uint64_t salt) noexcept -> float {
                const float gx=u*float(cells);
                const float gy=v*float(cells);
                const int ix=static_cast<int>(std::floor(gx));
                const int iy=static_cast<int>(std::floor(gy));
                float min_d2=8.0f;
                for(int dy=-1;dy<=1;++dy) {
                    for(int dx=-1;dx<=1;++dx) {
                        const int wc_x=((ix+dx)%cells+cells)%cells;
                        const int wc_y=((iy+dy)%cells+cells)%cells;
                        const std::uint64_t hc=hash_cell(wc_x,wc_y,salt);
                        const float jx=float(hc&0xFFFFu)*(1.0f/65536.0f);
                        const float jy=float((hc>>16)&0xFFFFu)*(1.0f/65536.0f);
                        const float px=float(ix+dx)+jx-gx;
                        const float py=float(iy+dy)+jy-gy;
                        min_d2=std::min(min_d2,px*px+py*py);
                    }
                }
                const float d=std::min(std::sqrt(min_d2)*0.92f,1.0f);
                return (1.0f-d)*(1.0f-d*0.35f);
            };

            std::vector<std::uint8_t> r_base(256*256);
            std::vector<std::uint8_t> w_base(256*256);
            for(int y=0;y<256;++y) {
                const float v=(float(y)+0.5f)*(1.0f/256.0f);
                for(int x=0;x<256;++x) {
                    const float u=(float(x)+0.5f)*(1.0f/256.0f);
                    const std::uint64_t h=hash_cell(x,y,0x243f6a8885a308d3ULL);
                    r_base[std::size_t(y*256+x)]=static_cast<std::uint8_t>(h&0xFFu);

                    // 3-octave seamless Worley cauliflower FBM (8x8 + 16x16 + 32x32 periodic cells):
                    const float w0=tileable_inv_worley(u,v,8, 0x517cc1b727220a95ULL);
                    const float w1=tileable_inv_worley(u,v,16,0x94d049bb133111ebULL);
                    const float w2=tileable_inv_worley(u,v,32,0x3c6ef372fe94f82aULL);
                    const float wf=std::clamp(w0*0.56f+w1*0.29f+w2*0.15f,0.0f,1.0f);
                    w_base[std::size_t(y*256+x)]=static_cast<std::uint8_t>(std::lround(wf*255.0f));
                }
            }
            std::vector<std::uint32_t> noise_rgba(256*256);
            for(int y=0;y<256;++y) {
                for(int x=0;x<256;++x) {
                    const std::size_t idx0=std::size_t(y*256+x);
                    const std::size_t idx1=std::size_t(((y+17)&255)*256+((x+37)&255));
                    const std::uint32_t r=r_base[idx0];
                    const std::uint32_t g=r_base[idx1];
                    const std::uint32_t b=w_base[idx0];
                    const std::uint32_t a=w_base[idx1];
                    noise_rgba[idx0]=r|(g<<8)|(b<<16)|(a<<24);
                }
            }
            upload_rgba_tex2d(256,256,noise_rgba.data());
        }

        if(glCopyTexSubImage2D_) {
            glGenTextures_(1,&scene_depth_texture_);
            if(scene_depth_texture_) {
                glBindTexture_(GL_TEXTURE_2D,scene_depth_texture_);
                glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
                glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
                glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
                glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
                clear_gl_errors();
            }
        }

        // Optional real-time directional solar shadow map FBO (2048x2048 depth texture)
        if(gen_fbo_ && del_fbo_ && bind_fbo_ && fbo_tex2d_ && check_fbo_) {
            GLuint svs=shader(GL_VERTEX_SHADER,gl_shadow_vert), sfs=shader(GL_FRAGMENT_SHADER,gl_shadow_frag);
            if(svs && sfs) {
                shadow_program_=create_program_();
                if(shadow_program_) { attach_shader_(shadow_program_,svs); attach_shader_(shadow_program_,sfs); link_program_(shadow_program_); }
            }
            if(svs) delete_shader_(svs);
            if(sfs) delete_shader_(sfs);
            GLint slinked=0;
            if(shadow_program_) get_program_(shadow_program_,GL_LINK_STATUS,&slinked);
            if(slinked) {
                shadow_chunk_offset_=uniform_location_(shadow_program_,"shadow_chunk_offset");
                GLint prev_fbo=0;
                glGetIntegerv_(0x8CA6,&prev_fbo); // GL_FRAMEBUFFER_BINDING
                clear_gl_errors();
                glGenTextures_(1,&shadow_texture_);
                if(shadow_texture_) {
                    glBindTexture_(GL_TEXTURE_2D,shadow_texture_);
                    glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
                    glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
                    glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
                    glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
                    glTexImage2D_(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT24,shadow_map_size,shadow_map_size,0,GL_DEPTH_COMPONENT,GL_UNSIGNED_INT,nullptr);
                    if(glGetError_()!=GL_NO_ERROR) {
                        clear_gl_errors();
                        glTexImage2D_(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT,shadow_map_size,shadow_map_size,0,GL_DEPTH_COMPONENT,GL_UNSIGNED_SHORT,nullptr);
                    }
                    if(glGetError_()==GL_NO_ERROR) {
                        gen_fbo_(1,&shadow_fbo_);
                    }
                }
                GLenum st=0;
                if(shadow_fbo_ && shadow_texture_) {
                    bind_fbo_(0x8D40,shadow_fbo_); // GL_FRAMEBUFFER
                    fbo_tex2d_(0x8D40,0x8D00,GL_TEXTURE_2D,shadow_texture_,0); // GL_DEPTH_ATTACHMENT
                    glDrawBuffer_(GL_NONE);
                    glReadBuffer_(GL_NONE);
                    st=check_fbo_(0x8D40);
                    bind_fbo_(0x8D40,static_cast<GLuint>(prev_fbo));
                }
                clear_gl_errors();
                if(st==0x8CD5) { // GL_FRAMEBUFFER_COMPLETE
                    shadow_enabled_=true;
                } else {
                    if(shadow_fbo_) { del_fbo_(1,&shadow_fbo_); shadow_fbo_=0; }
                    if(shadow_texture_) { glDeleteTextures_(1,&shadow_texture_); shadow_texture_=0; }
                }
            }
        }

        glBindTexture_(GL_TEXTURE_2D,0);
        return glGetError_()==GL_NO_ERROR;
    }
    ~GLScene() {
        lod_planner_.stop();
        worker_.reset();entity_worker_.reset();lod_worker_.reset();
        if(del_) {
            doomed_buffers_.reserve(doomed_buffers_.size()+native_pages_.size()+lod_pages_.size()+entity_meshes_.size()+1);
            release_all_pool_pages(native_pages_);
            release_all_pool_pages(lod_pages_);
            for(auto& [_,mesh]:entity_meshes_) if(mesh.buffer) doomed_buffers_.push_back(mesh.buffer);
            if(stream_buffer_)doomed_buffers_.push_back(stream_buffer_);
            flush_doomed_buffers();
        }
        if(shadow_fbo_ && del_fbo_) del_fbo_(1,&shadow_fbo_);
        if(cloud_fbo_ && del_fbo_) del_fbo_(1,&cloud_fbo_);
        if(shadow_texture_ && glDeleteTextures_) glDeleteTextures_(1,&shadow_texture_);
        if(cloud_color_texture_ && glDeleteTextures_) glDeleteTextures_(1,&cloud_color_texture_);
        if(scene_depth_texture_ && glDeleteTextures_) glDeleteTextures_(1,&scene_depth_texture_);
        if(material_texture_ && glDeleteTextures_) glDeleteTextures_(1,&material_texture_);
        if(biome_texture_ && glDeleteTextures_) glDeleteTextures_(1,&biome_texture_);
        if(cloud_noise_texture_ && glDeleteTextures_) glDeleteTextures_(1,&cloud_noise_texture_);
        if(shadow_program_ && delete_program_) delete_program_(shadow_program_);
        if(cloud_upsample_program_ && delete_program_) delete_program_(cloud_upsample_program_);
        if(program_ && delete_program_) delete_program_(program_);
        if(cloud_program_ && delete_program_) delete_program_(cloud_program_);
    }
    void reload_material_pixels(const std::uint32_t* src_pixels, int layer_count = texture_layers) {
        if(!material_texture_ || !glBindTexture_ || !glTexImage2D_ || !active_texture_) return;
        const auto mip_atlas = build_mip_atlas(src_pixels, layer_count, nullptr, &atlas_w_, &atlas_h_, &atlas_max_id_);
        GLint prev_active = GL_TEXTURE0, prev_tex0 = 0;
        if(glGetIntegerv_) glGetIntegerv_(GL_ACTIVE_TEXTURE, &prev_active);
        active_texture_(GL_TEXTURE0);
        if(glGetIntegerv_) glGetIntegerv_(GL_TEXTURE_BINDING_2D, &prev_tex0);
        glBindTexture_(GL_TEXTURE_2D, material_texture_);
        upload_rgba_tex2d(atlas_w_, atlas_h_, mip_atlas.data());
        glBindTexture_(GL_TEXTURE_2D, static_cast<GLuint>(prev_tex0));
        active_texture_(static_cast<GLenum>(prev_active));
    }
    void reload_material_atlas(const MaterialAtlas& mat_atlas) {
        if(!material_texture_ || !glBindTexture_ || !glTexImage2D_ || !active_texture_) return;
        const auto mip_atlas = build_mip_atlas(mat_atlas.packed_pixels().data(),
                                               static_cast<int>(mat_atlas.layer_count()),
                                               &mat_atlas, &atlas_w_, &atlas_h_, &atlas_max_id_);
        GLint prev_active = GL_TEXTURE0, prev_tex0 = 0;
        if(glGetIntegerv_) glGetIntegerv_(GL_ACTIVE_TEXTURE, &prev_active);
        active_texture_(GL_TEXTURE0);
        if(glGetIntegerv_) glGetIntegerv_(GL_TEXTURE_BINDING_2D, &prev_tex0);
        glBindTexture_(GL_TEXTURE_2D, material_texture_);
        upload_rgba_tex2d(atlas_w_, atlas_h_, mip_atlas.data());
        glBindTexture_(GL_TEXTURE_2D, static_cast<GLuint>(prev_tex0));
        active_texture_(static_cast<GLenum>(prev_active));
    }
    void set_cloud_mode(int mode) noexcept { cloud_mode_ = std::clamp(mode, 0, 3); }
    int cloud_mode() const noexcept { return cloud_mode_; }
    void set_fov_degrees(double deg) noexcept {
        const double clamped = std::clamp(deg, 25.0, 125.0);
        fov_y_slope_ = std::tan(clamped * (3.14159265358979323846 / 360.0));
    }
    double fov_y_slope() const noexcept { return fov_y_slope_; }
    void set_lighting_quality(int q) noexcept { lighting_quality_ = std::clamp(q, 0, 1); }
    int lighting_quality() const noexcept { return lighting_quality_; }
    void set_no_sharp_cubes(bool on) {
        if(no_sharp_cubes_ == on) return;
        no_sharp_cubes_ = on;
        if(!meshes_.empty() || !lod_meshes_.empty() || !entity_meshes_.empty()) {
            pending_mode_rebuild_ = true;
        }
        shadow_cache_valid_ = false;
        if(worker_) worker_->set_smooth_mode(on);
        if(entity_worker_) entity_worker_->set_smooth_mode(on);
        if(lod_worker_) lod_worker_->discard_stale(LodLayout{},lod_version_,nullptr,lod_seed_,on);
    }
    bool no_sharp_cubes() const noexcept { return no_sharp_cubes_; }
    void set_dynamic_leaves(bool on) noexcept { dynamic_leaves_ = on; }
    bool dynamic_leaves() const noexcept { return dynamic_leaves_; }
    void set_fog_enabled(bool on) noexcept { fog_enabled_ = on; }
    bool fog_enabled() const noexcept { return fog_enabled_; }
    void set_fancy_sky(bool on) noexcept { fancy_sky_ = on; }
    bool fancy_sky() const noexcept { return fancy_sky_; }
    void set_star_density(int d) noexcept { star_density_ = std::clamp(d, 0, 3); }
    int star_density() const noexcept { return star_density_; }
    void set_entity_shadow_mode(int m) noexcept { entity_shadow_mode_ = std::clamp(m, 0, 2); }
    int entity_shadow_mode() const noexcept { return entity_shadow_mode_; }
    void set_color_grading(int brightness_pct, int contrast_pct) noexcept {
        brightness_gain_ = float(std::clamp(brightness_pct, 50, 150)) * 0.01f;
        contrast_gain_ = float(std::clamp(contrast_pct, 50, 150)) * 0.01f;
    }
    std::size_t native_worker_threads() const noexcept { return worker_ ? worker_->worker_count() : 0; }
    std::size_t lod_worker_threads() const noexcept { return lod_worker_ ? lod_worker_->worker_count() : 0; }
    std::size_t mesh_count() const { return meshes_.size(); }
    std::size_t drawable_mesh_count() const { return draw_meshes_.size(); }
    std::size_t lod_mesh_count() const { return lod_meshes_.size(); }
    std::size_t lod_drawable_count() const { return lod_draw_meshes_.size(); }
    std::size_t lod_gpu_bytes() const { return lod_gpu_bytes_; }
    std::size_t lod_budget_bytes() const noexcept { return lod_budget_; }
    int active_lod_levels() const { return lod_layout_.enabled ? lod_layout_.max_level : 0; }
    std::uint64_t lod_mesh_builds() const { return lod_mesh_builds_; }
    double current_fog_distance() const noexcept { return smooth_fog_dist_; }
    bool has_chunk_geometry(Vec3 c) const {auto it=meshes_.find(c);return it!=meshes_.end() && it->second.page_id!=0;}
    std::uint64_t signature_checks() const {return signature_checks_;}
    bool budget_hit() const { return rejected_meshes_>0 || rejected_entities_>0; }
    std::uint64_t mesh_builds() const {return mesh_builds_;}
    std::size_t gpu_bytes() const {return gpu_bytes_;}
    std::size_t budget_bytes() const noexcept {return budget_;}
    std::size_t detected_vram_mb() const noexcept {return detected_vram_mb_;}
    void configure_auto_vram_budgets(int system_ram_mb) noexcept {
        constexpr std::size_t mb = 1024ULL * 1024ULL;
        std::size_t native_mb = 512;
        std::size_t lod_mb = 512;
        if (detected_vram_mb_ >= 6144) {
            native_mb = 2048;
            lod_mb = 2048;
        } else if (detected_vram_mb_ >= 3400 || (detected_vram_mb_ == 0 && system_ram_mb >= 14000)) {
            native_mb = 1536;
            lod_mb = 1536;
        } else if (detected_vram_mb_ >= 1700 || (detected_vram_mb_ == 0 && system_ram_mb >= 11000)) {
            native_mb = 1024;
            lod_mb = 1024;
        }
        budget_ = native_mb * mb;
        lod_base_budget_ = lod_mb * mb;
        lod_budget_ = lod_mb * mb;
    }
    const std::string& gpu_renderer() const noexcept {return gpu_renderer_str_;}
    const std::string& gpu_version() const noexcept {return gpu_version_str_;}
    void set_fullbright(bool on) noexcept {fullbright_=on;}
    bool fullbright() const noexcept {return fullbright_;}
    void set_fp_empty_hand(bool on, double swing_progress = 0.0) noexcept {
        fp_empty_hand_ = on;
        fp_hand_swing_ = std::clamp(swing_progress, 0.0, 1.0);
    }
    bool entity_budget_hit() const {return rejected_entities_>0;}
    template<class P> requires std::same_as<P, Point>
    void render(const std::shared_ptr<const Cache>& cache_snapshot, const EntitySnapshot& entities,const std::vector<P>& player_points,Vector eye,double yaw,double pitch,double maxdist, Hit selected,int brush, const std::shared_ptr<const ChunkOrderView>& order, GLSceneTiming* timing=nullptr, int native_chunks=0, int total_chunks=0, TerrainVersion terrain_version=TerrainVersion::biomes, const std::shared_ptr<const LodEditSnapshot>& lod_edits=nullptr, std::optional<Vec3> stream_centre=std::nullopt, double day_phase=0.25, double cloud_time=0.0, std::uint64_t world_seed=0, std::optional<std::uint64_t> optimistic_edit_epoch=std::nullopt, const AvatarPose* shadow_self=nullptr) {
        std::vector<AvatarPose> poses;poses.reserve(player_points.size());
        for(const auto& pt:player_points)poses.push_back(AvatarPose::from_point(pt));
        render(cache_snapshot,entities,poses,eye,yaw,pitch,maxdist,selected,brush,order,timing,native_chunks,total_chunks,terrain_version,lod_edits,stream_centre,day_phase,cloud_time,world_seed,optimistic_edit_epoch,shadow_self);
    }
    void render(const std::shared_ptr<const Cache>& cache_snapshot, const EntitySnapshot& entities,const std::vector<AvatarPose>& players,Vector eye,double yaw,double pitch,double maxdist, Hit selected,int brush, const std::shared_ptr<const ChunkOrderView>& order, GLSceneTiming* timing=nullptr, int native_chunks=0, int total_chunks=0, TerrainVersion terrain_version=TerrainVersion::biomes, const std::shared_ptr<const LodEditSnapshot>& lod_edits=nullptr, std::optional<Vec3> stream_centre=std::nullopt, double day_phase=0.25, double cloud_time=0.0, std::uint64_t world_seed=0, std::optional<std::uint64_t> optimistic_edit_epoch=std::nullopt, const AvatarPose* shadow_self=nullptr) {
        if(timing)*timing={};
        const auto frame_now=Clock::now();
        double frame_dt=0.016;
        if(prev_render_time_!=Clock::time_point{}) {
            frame_dt=std::clamp(std::chrono::duration<double>(frame_now-prev_render_time_).count(),0.0,0.1);
        }
        prev_render_time_=frame_now;

        const Cache& cache=*cache_snapshot;
        Cache::FastReader fast_cache(cache);
        priority_eye_=eye;farthest_valid_=false;Vec3 eye_chunk{std::int64_t(std::floor(eye.x/16)),std::int64_t(std::floor(eye.y/16)),std::int64_t(std::floor(eye.z/16))};
        last_eye_chunk_=eye_chunk;
        if(!(eye_chunk==priority_chunk_)) {priority_chunk_=eye_chunk;++priority_generation_;}
        const Vec3 clipmap_centre=stream_centre.value_or(eye_chunk);
        const bool lod_requested=(native_chunks>0 && total_chunks>native_chunks);
        // SDL's renderer state is restored exactly so its HUD can be queued afterward.
        // Save state BEFORE any VBO generation/binding during mesh preparation.
        glPushAttrib_(GL_ALL_ATTRIB_BITS); glPushClientAttrib_(GL_CLIENT_ALL_ATTRIB_BITS);
        GLint old_program=0; glGetIntegerv_(GL_CURRENT_PROGRAM,&old_program); use_(0);
        GLint old_matrix=0; glGetIntegerv_(GL_MATRIX_MODE,&old_matrix);

        if(pending_mode_rebuild_) {
            pending_mode_rebuild_=false;
            doomed_buffers_.reserve(doomed_buffers_.size()+native_pages_.size()+entity_meshes_.size()+4);
            release_all_pool_pages(native_pages_);
            for(auto& [_,em]:entity_meshes_) {
                if(em.buffer) doomed_buffers_.push_back(em.buffer);
            }
            entity_meshes_.clear();
            rejected_entities_=0;
            draw_meshes_=DrawableMeshList<std::uint32_t>{};
            native_draw_meta_.clear();
            meshes_.clear();
            gpu_bytes_=0;
            rejected_meshes_=0;
            farthest_valid_=false;
            dirty_native_queue_.clear();
            dirty_native_set_.clear();
            cursor_=0;
            ++cache_epoch_;
            ++memory_generation_;
            ++shadow_scene_serial_;
            shadow_cache_valid_=false;
            flush_doomed_buffers();
            clear_all_lod();
        }

        auto phase_start=timing?Clock::now():Clock::time_point{};
        // At the end of the previous render, every mesh entry corresponds to
        // a non-empty chunk in previous_cache_. Remove stale meshes up front
        // (incrementally along a single-writer lineage when bounded, or via a
        // full sweep otherwise) so pruned VBO bytes are reclaimed before
        // installing new worker results and all remaining entries stay valid.
        const auto prev_snap=previous_cache_;
        if(previous_cache_!=cache_snapshot) {
            const bool pure_streaming = previous_cache_ && cache.retains_mesh_chunks(*previous_cache_);
            const bool opt_edited = optimistic_edit_epoch.has_value() && (*optimistic_edit_epoch != prev_optimistic_edit_epoch_);
            if(!pure_streaming || opt_edited || last_vis_serial_bump_==Clock::time_point{} ||
               frame_now-last_vis_serial_bump_>=std::chrono::milliseconds(90)) {
                ++vis_cache_serial_;
                last_vis_serial_bump_=frame_now;
            }
            if(!pure_streaming) {
                lod_b0_all_native_ready_=false;
                if(previous_cache_) {
                    // Pass full ring limit (32768) instead of meshes_.size() so pruned subterranean stone chunks
                    // never overflow the delta check and never trigger a blocking worker_->discard_stale sweep!
                    if(cache.lost_mesh_chunks_since(*previous_cache_,lost_coords_)) {
                        doomed_buffers_.reserve(doomed_buffers_.size()+std::min(lost_coords_.size(),draw_meshes_.size()));
                        for(Vec3 c:lost_coords_) {
                            auto it=meshes_.find(c);
                            if(it!=meshes_.end()) {
                                auto chunk=fast_cache.get(c);
                                if(!chunk || chunk->empty)erase_defer_delete(it);
                            }
                        }
                    } else {
                        if(worker_)worker_->discard_stale(cache);
                        doomed_buffers_.reserve(doomed_buffers_.size()+draw_meshes_.size());
                        for(auto it=meshes_.begin();it!=meshes_.end();) {
                            auto c=it->first;auto chunk=fast_cache.get(c);
                            if(!chunk || chunk->empty) {auto doomed=it++;erase_defer_delete(doomed);}
                            else ++it;
                        }
                    }
                    flush_doomed_buffers();
                } else if(worker_) {
                    worker_->discard_stale(cache);
                }
            }

            const bool y_jump=(prev_clipmap_y_==std::numeric_limits<std::int64_t>::max() ||
                               std::fabs(double(clipmap_centre.y)-double(prev_clipmap_y_))>2.0);
            prev_clipmap_y_=clipmap_centre.y;
            if(native_chunks>0 && previous_cache_ && !y_jump &&
               cache.changes_since(*previous_cache_,changed_chunks_,changed_sky_,16384,2048)) {
                if(cache_epoch_==0)cache_epoch_=1;
                bool queue_overflow=false;
                auto enqueue_dirty=[&](Vec3 q,bool front_prio=false) {
                    if(queue_overflow)return;
                    if(dirty_native_set_.insert(q).second) {
                        if(dirty_native_queue_.size()>=32768) {
                            queue_overflow=true;
                        } else if(front_prio) {
                            dirty_native_queue_.push_front(q);
                        } else {
                            dirty_native_queue_.push_back(q);
                        }
                    }
                };
                for(Vec3 cc:changed_chunks_) {
                    const auto* cur_cc=fast_cache.get(cc);
                    const bool cc_present=(cur_cc && !cur_cc->empty);
                    const bool cc_vis=cc_present && (!vis_culler_.active() || vis_culler_.is_visible(cc));
                    for(int dy=-1;dy<=1;++dy)
                        for(int dz=-1;dz<=1;++dz)
                            for(int dx=-1;dx<=1;++dx) {
                                const Vec3 q{cc.x+dx,cc.y+dy,cc.z+dz};
                                auto it=meshes_.find(q);
                                if(it!=meshes_.end()) {
                                    it->second.checked_epoch=0;
                                    enqueue_dirty(q,cc_vis);
                                } else if(dx==0 && dy==0 && dz==0 && cc_present) {
                                    enqueue_dirty(cc,cc_vis);
                                }
                            }
                }
                if(!changed_sky_.empty() && !queue_overflow) {
                    if(meshes_.size()<=512) {
                        for(Vec3 sc:changed_sky_) {
                            for(auto& [mc,m]:meshes_) {
                                if(std::abs(mc.x-sc.x)<=1 && std::abs(mc.z-sc.z)<=1) {
                                    m.checked_epoch=0;
                                    enqueue_dirty(mc,true);
                                }
                            }
                        }
                    } else {
                        const std::int64_t ry=std::max<std::int64_t>(native_chunks+3,18);
                        for(Vec3 sc:changed_sky_) {
                            for(int dz=-1;dz<=1;++dz)
                                for(int dx=-1;dx<=1;++dx)
                                    for(std::int64_t cy=clipmap_centre.y-ry;cy<=clipmap_centre.y+ry;++cy) {
                                        const Vec3 q{sc.x+dx,cy,sc.z+dz};
                                        auto it=meshes_.find(q);
                                        if(it!=meshes_.end()) {
                                            it->second.checked_epoch=0;
                                            enqueue_dirty(q,true);
                                        }
                                    }
                        }
                    }
                }
                if(queue_overflow) {
                    ++cache_epoch_;
                    dirty_native_queue_.clear();
                    dirty_native_set_.clear();
                }
            } else {
                ++cache_epoch_;
                dirty_native_queue_.clear();
                dirty_native_set_.clear();
            }
            previous_cache_=cache_snapshot;
        }
        if(timing) {auto now=Clock::now();timing->prune_ms=std::chrono::duration<double,std::milli>(now-phase_start).count();phase_start=now;}
        if(order_!=order) {
            const Vec3 new_c = (order && !order->empty()) ? (*order)[0] : Vec3{};
            const double step_m = order_centre_valid_
                ? (std::fabs(double(new_c.x)-double(order_centre_.x)) +
                   std::fabs(double(new_c.y)-double(order_centre_.y)) +
                   std::fabs(double(new_c.z)-double(order_centre_.z)))
                : 100.0;
            order_=order;
            order_centre_=new_c;
            order_centre_valid_=(order && !order->empty());
            if(!order_ || step_m>6.0 || cursor_>=order_->size()) cursor_=0;
        }
        static const ChunkOrderView empty_order;
        const auto& ordered=order_ ? *order_ : empty_order;
        // Zero-latency synchronous remesh for player-edited chunks within reach (eye_chunk +/- 2):
        // Gated on optimistic_edit_epoch when available so walking/flying spends 0.000 ms here!
        bool check_sync_edits=(native_chunks>0 && worker_ && prev_snap && prev_snap!=cache_snapshot);
        if(optimistic_edit_epoch.has_value()) {
            check_sync_edits=check_sync_edits && (*optimistic_edit_epoch!=prev_optimistic_edit_epoch_);
            prev_optimistic_edit_epoch_=*optimistic_edit_epoch;
        }
        if(check_sync_edits) {
            int instant_rebuilt=0;
            std::array<Vec3,64> seam_neighbors{};
            std::size_t seam_count=0;
            for(int dy=-2;dy<=2 && instant_rebuilt<10;++dy) {
                for(int dz=-2;dz<=2 && instant_rebuilt<10;++dz) {
                    for(int dx=-2;dx<=2 && instant_rebuilt<10;++dx) {
                        const Vec3 pos{eye_chunk.x+dx,eye_chunk.y+dy,eye_chunk.z+dz};
                        const auto* prev_ch=prev_snap->get(pos);
                        if(!prev_ch) continue; // Newly streamed chunk from fog -> keep off-thread!
                        const auto* cur_ch=cache.get(pos);
                        const bool cur_empty=(!cur_ch || cur_ch->empty);
                        if(cur_empty==prev_ch->empty && (cur_empty || cur_ch->identity==prev_ch->identity)) continue;
                        update_one(cache,pos);
                        ++instant_rebuilt;
                        for(const auto& d:neighbors) {
                            const Vec3 nb=add(pos,d);
                            bool dup=false;
                            for(std::size_t si=0;si<seam_count;++si) if(seam_neighbors[si]==nb) {dup=true;break;}
                            if(!dup && seam_count<seam_neighbors.size()) seam_neighbors[seam_count++]=nb;
                        }
                    }
                }
            }
            for(std::size_t si=0;si<seam_count && instant_rebuilt<16;++si) {
                const Vec3 nb=seam_neighbors[si];
                if(meshes_.find(nb)!=meshes_.end()) {
                    if(update_one(cache,nb)) ++instant_rebuilt;
                }
            }
        }
        if(native_chunks>0) {
            const int cull_r=std::clamp(native_chunks+2,4,ChunkVisibilityCuller::max_supported_radius);
            vis_culler_.update(eye_chunk,eye.x,eye.y,eye.z,cull_r,vis_cache_serial_,
                               [&](Vec3 c) noexcept { return fast_cache.get(c); });
        }
        // Bounded VBO upload + decoupled worker submission per frame so worker threads never starve!
        auto start=Clock::now(); int built=0,installed=0;
        const int max_native_builds=(native_chunks>0 && worker_)?static_cast<int>(std::min<std::size_t>(768,worker_->worker_count()*72)):8;
        if(worker_) {
            TerrainMeshWorker<Vertex>::Result result;
            while(installed<768 && Clock::now()-start<std::chrono::milliseconds(6) && worker_->pop(result)) {
                if(result.smooth!=no_sharp_cubes_) continue;
                if(result.error) {
                    try { std::rethrow_exception(result.error); }
                    catch(const std::bad_alloc&) {
                        auto it=meshes_.find(result.coord);if(it!=meshes_.end())erase(it);
                        meshes_.emplace(result.coord,Mesh{0,0,0,result.signature,cache_epoch_,true,memory_generation_,priority_generation_,64u*1024u});
                        ++rejected_meshes_;
                        continue;
                    }
                }
                auto chunk=fast_cache.get(result.coord);
                if(!chunk || chunk->empty) continue;
                const auto cur_sig=signature(cache,result.coord);
                if(cur_sig==result.signature) {
                    install_mesh(result.coord,result.signature,result.vertices);
                    ++installed;
                } else if(chunk->identity==result.signature[13] && meshes_.find(result.coord)==meshes_.end()) {
                    // Progressive first-frame appearance: draw newly arrived chunk immediately
                    // instead of leaving a hole while neighbors stream in, then refine seam AO!
                    install_mesh(result.coord,result.signature,result.vertices);
                    if(auto mit=meshes_.find(result.coord); mit!=meshes_.end()) mit->second.checked_epoch=0;
                    ++installed;
                }
            }
        }
        const auto submit_start=Clock::now();
        const auto submit_budget=worker_?std::chrono::milliseconds(3):std::chrono::milliseconds(4);
        TerrainScanCapacity capacity(worker_.get());
        ScanClockBudget scan_budget;
        // Classify fully-opaque stone/earth chunks in 1 pass over their 6 neighbors:
        // 0 = has a real visible face against air/water/foliage -> must mesh!
        // 1 = enclosed on all 6 sides by opaque solid chunks -> empty 0-vertex mesh!
        // 2 = surrounded ONLY by opaque solid chunks and in-flight unloaded neighbors inside the streaming box
        //     -> defer until the neighbor arrives so worker threads never waste 70% CPU meshing transient underground walls!
        auto classify_opaque_uniform=[&](Vec3 c,const CachedChunk* cur) noexcept -> int {
            if(native_chunks<=0 || !cur || !cur->is_fully_opaque_solid())return 0;
            static constexpr std::array<Vec3,6> dirs={
                Vec3{-1,0,0},Vec3{1,0,0},Vec3{0,-1,0},Vec3{0,1,0},Vec3{0,0,-1},Vec3{0,0,1}
            };
            bool any_missing=false;
            bool missing_outside_stream=false;
            for(const auto& d:dirs) {
                const Vec3 nb{c.x+d.x,c.y+d.y,c.z+d.z};
                auto n=fast_cache.get(nb);
                if(!n) {
                    any_missing=true;
                    if(!worker_ || !valid_chunk_position(nb) ||
                       std::abs(nb.x-clipmap_centre.x)>native_chunks ||
                       std::abs(nb.y-clipmap_centre.y)>native_chunks ||
                       std::abs(nb.z-clipmap_centre.z)>native_chunks) {
                        missing_outside_stream=true;
                    }
                    continue;
                }
                if(!n->is_fully_opaque_solid())return 0;
            }
            if(!any_missing)return 1;
            if(!missing_outside_stream || lod_requested)return 2;
            return 0;
        };
        auto request=[&](Vec3 c) {
            scan_budget.note_heavy_step();
            if(!worker_)return update_one(cache,c);
            auto sig=signature(cache,c);if(capacity.submit(c,sig,cache_snapshot)) {++mesh_builds_;return true;}return false;
        };
        auto consider=[&](Vec3 pos) {
            auto current=fast_cache.get(pos);const bool nonempty=current && !current->empty;
            auto it=find_candidate_mesh(meshes_,pos,nonempty,true);
            if(!nonempty) {if(it!=meshes_.end()) {scan_budget.note_heavy_step();erase(it);}return;}
            const int solid_cls=classify_opaque_uniform(pos,current);
            if(it==meshes_.end()) {
                if(solid_cls==1) {
                    scan_budget.note_heavy_step();
                    install_mesh(pos,signature(cache,pos),{});
                    return;
                }
                if(solid_cls==2) {
                    return;
                }
                built+=request(pos);
                return;
            }
            if(it->second.rejected && (it->second.memory_generation!=memory_generation_ || it->second.priority_generation!=priority_generation_)) {
                scan_budget.note_heavy_step();
                if(it->second.signature!=signature(cache,pos) || may_fit(pos,it->second.required_bytes))built+=request(pos);
                else {it->second.memory_generation=memory_generation_;it->second.priority_generation=priority_generation_;it->second.checked_epoch=cache_epoch_;}
                return;
            }
            if(it->second.checked_epoch==cache_epoch_)return;
            scan_budget.note_heavy_step();
            const auto sig=signature(cache,pos);
            if(it->second.signature!=sig) {
                if(solid_cls==1) {
                    install_mesh(pos,sig,{});
                } else if(solid_cls==2) {
                    erase(it);
                } else {
                    built+=request(pos);
                }
            } else {
                it->second.checked_epoch=cache_epoch_;
            }
        };
        for(std::size_t i=0;i<std::min<std::size_t>(729,ordered.size()) && built<max_native_builds && !capacity.full();++i) {
            if(built && Clock::now()-submit_start>=submit_budget)break;
            consider(ordered[i]);
        }
        while(!dirty_native_queue_.empty() && built<max_native_builds && !capacity.full()) {
            if(built && (dirty_native_queue_.size()&31u)==0 && Clock::now()-submit_start>=submit_budget)break;
            const Vec3 dc=dirty_native_queue_.front();
            dirty_native_queue_.pop_front();
            dirty_native_set_.erase(dc);
            consider(dc);
            if(capacity.full()) {
                auto mit=meshes_.find(dc);
                if(mit==meshes_.end() || mit->second.checked_epoch!=cache_epoch_) {
                    if(dirty_native_set_.insert(dc).second)dirty_native_queue_.push_front(dc);
                }
                break;
            }
        }
        std::size_t scanned=0;
        while(!ordered.empty() && scanned<8192 && built<max_native_builds && !capacity.full() &&
              scan_budget.allow_step([&]{return Clock::now()-submit_start>=submit_budget;})) {
            if(cursor_>=ordered.size())cursor_=0;
            consider(ordered[cursor_++]);++scanned;
        }
        if(timing) {auto now=Clock::now();timing->prepare_ms=std::chrono::duration<double,std::milli>(now-phase_start).count();timing->mesh_entries=meshes_.size();phase_start=now;}

        // Distant clipmap LOD preparation & seamless parent/child transition state.
        held_lod1_cells_.clear();
        held_lod2_cells_.clear();
        suppressed_lod_cells_.clear();
        active_retiring_set_.clear();
        if(!lod_requested) {
            // Keep existing LOD VBOs alive briefly while smooth_fog_dist_ glides inward,
            // then release them once fully hidden behind the fog horizon.
            if((!lod_meshes_.empty() || lod_layout_.enabled) &&
               (!lod_worker_ || !fog_dist_initialized_ || smooth_fog_dist_<=maxdist+4.0)) {
                clear_all_lod();
            }
        } else {
            const std::size_t distance_lod_budget =
                (total_chunks > 1024) ? (768ULL * 1024ULL * 1024ULL) :
                ((total_chunks > 512) ? (512ULL * 1024ULL * 1024ULL) :
                                        (384ULL * 1024ULL * 1024ULL));
            const std::size_t desired_lod_budget = std::max(lod_base_budget_, distance_lod_budget);
            if(desired_lod_budget != lod_budget_) {
                const bool grew = (desired_lod_budget > lod_budget_);
                lod_budget_ = desired_lod_budget;
                if(grew && lod_rejected_count_ > 0) {
                    ++lod_memory_generation_;
                    lod_scan_complete_ = false;
                }
            }
            bool force_all_lod_levels=false;
            if(terrain_version!=lod_version_ || world_seed!=lod_seed_) {
                lod_version_=terrain_version;
                lod_seed_=world_seed;
                clear_all_lod();
                fog_dist_initialized_=false;
                smooth_fog_dist_=0.0;
                force_all_lod_levels=true;
            }
            const Vec3 target_anchor = (!lod_layout_.enabled ||
                lod_prev_native_!=native_chunks ||
                lod_prev_total_!=total_chunks ||
                std::fabs(double(clipmap_centre.x)-double(lod_anchor_.x))>=2.0 ||
                std::fabs(double(clipmap_centre.y)-double(lod_anchor_.y))>=2.0 ||
                std::fabs(double(clipmap_centre.z)-double(lod_anchor_.z))>=2.0)
                ? clipmap_centre : lod_anchor_;
            const bool anchor_shifted = !lod_layout_.enabled || !(target_anchor==lod_anchor_) ||
                lod_prev_native_!=native_chunks || lod_prev_total_!=total_chunks;
            const LodLayout desired_layout=anchor_shifted
                ? LodLayout::compute(target_anchor,native_chunks,total_chunks)
                : lod_layout_;
            bool lod_edits_changed=false;
            if(lod_edits!=lod_edits_prev_) {
                const auto& nb0=desired_layout.boxes[0];
                auto touches_lod=[&](Vec3 c) noexcept {
                    return c.x<nb0.x0+1 || c.x>=nb0.x1-1 ||
                           c.y<nb0.y0+1 || c.y>=nb0.y1-1 ||
                           c.z<nb0.z0+1 || c.z>=nb0.z1-1;
                };
                auto distant_edit_digest=[&](const LodEditSnapshot* snap) noexcept -> std::uint64_t {
                    if(!snap || snap->empty()) return 0;
                    std::uint64_t h=0;
                    for(const auto& e:snap->entries()) {
                        if(touches_lod(e.coord)) {
                            std::uint64_t k=static_cast<std::uint64_t>(e.coord.x)*0x9e3779b97f4a7c15ULL;
                            k^=static_cast<std::uint64_t>(e.coord.y)*0xbf58476d1ce4e5b9ULL;
                            k^=static_cast<std::uint64_t>(e.coord.z)*0x94d049bb133111ebULL;
                            k^=e.revision*0xd6e8feb86659fd93ULL;
                            k^=k>>31;
                            h+=k;
                        }
                    }
                    return h;
                };
                lod_edits_changed=(distant_edit_digest(lod_edits.get())!=distant_edit_digest(lod_edits_prev_.get()));
                lod_edits_prev_=lod_edits;
            }
            auto apply_new_lod_layout=[&](const LodLayout& applied_layout) {
                lod_anchor_=applied_layout.centre;
                lod_prev_native_=native_chunks;
                lod_prev_total_=total_chunks;
                lod_last_anchor_shift_time_=frame_now;
                lod_layout_=applied_layout;
                for(int lvl=lod_layout_.max_level+1;lvl<=max_lod_level;++lvl){lod_level_targets_[lvl].clear();lod_ring_cursors_[lvl]=0;lod_frustum_cursors_[lvl]=0;}
                std::size_t total_targets=0;
                for(int lvl=1;lvl<=lod_layout_.max_level;++lvl) total_targets+=lod_level_targets_[lvl].size();
                lod_total_targets_=total_targets;
                lod_cursor_=0;
                lod_frontier_idx_=0;
                lod_scan_complete_=false;
                retiring_lod_cells_.clear();
                for(const auto& [cell,_]:lod_meshes_) {
                    if(!lod_layout_.contains_lod_cell(cell))retiring_lod_cells_.push_back(cell);
                }
                if(lod_worker_)lod_worker_->discard_stale(lod_layout_,terrain_version,lod_edits.get(),world_seed,no_sharp_cubes_);
            };
            // Harvest completed background ring target plan (0.001 ms swap on the render thread!):
            LodTargetPlanner::Output planned_out;
            if(lod_plan_inflight_ && lod_planner_.pop(planned_out)) {
                lod_plan_inflight_=false;
                for(int lvl=1;lvl<=planned_out.layout.max_level;++lvl) {
                    if(planned_out.rebuilt[lvl]) {
                        lod_level_targets_[lvl]=std::move(planned_out.levels[lvl]);
                        lod_ring_cursors_[lvl]=0;
                        lod_frustum_cursors_[lvl]=0;
                    }
                }
                apply_new_lod_layout(planned_out.layout);
            }
            const bool still_changed=(desired_layout.enabled!=lod_layout_.enabled ||
                                      desired_layout.max_level!=lod_layout_.max_level ||
                                      desired_layout.total_radius!=lod_layout_.total_radius ||
                                      desired_layout.boxes!=lod_layout_.boxes);
            if(still_changed || lod_edits_changed) {
                const LodLayout prev_layout=lod_layout_;
                const bool rebuild_every_level =
                    force_all_lod_levels ||
                    lod_edits_changed ||
                    !prev_layout.enabled ||
                    prev_layout.max_level!=desired_layout.max_level ||
                    prev_layout.total_radius!=desired_layout.total_radius;
                if(!rebuild_every_level && lod_worker_) {
                    // Asynchronous chunk-crossing ring update: zero frame spike while walking/flying!
                    const bool already_queued=lod_plan_inflight_ &&
                        lod_planned_layout_.enabled==desired_layout.enabled &&
                        lod_planned_layout_.max_level==desired_layout.max_level &&
                        lod_planned_layout_.total_radius==desired_layout.total_radius &&
                        lod_planned_layout_.boxes==desired_layout.boxes;
                    if(!already_queued) {
                        LodTargetPlanner::Job job;
                        job.desired=desired_layout;
                        job.prev=prev_layout;
                        job.rebuild_every_level=false;
                        for(int lvl=1;lvl<=max_lod_level;++lvl) job.prev_empty[lvl]=lod_level_targets_[lvl].empty();
                        job.version=terrain_version;
                        job.edits=lod_edits;
                        job.seed=world_seed;
                        lod_planned_layout_=desired_layout;
                        lod_plan_inflight_=true;
                        lod_planner_.request(std::move(job));
                    }
                } else if(lod_worker_ && desired_layout.max_level>=5 && !force_all_lod_levels) {
                    // Cold-start / setting-change fast path: build near L1..L3 rings immediately (~3 ms) so
                    // foreground terrain meshes on frame 1, while LodTargetPlanner builds L4..L7 asynchronously!
                    lod_planner_.invalidate();
                    const int sync_max=std::min(3,desired_layout.max_level);
                    for(int lvl=1;lvl<=sync_max;++lvl) {
                        const bool ring_changed = rebuild_every_level ||
                            !(desired_layout.boxes[lvl]==prev_layout.boxes[lvl]) ||
                            !(desired_layout.boxes[lvl-1]==prev_layout.boxes[lvl-1]) ||
                            lod_level_targets_[lvl].empty();
                        if(ring_changed) {
                            lod_level_targets_[lvl]=build_lod_level_targets(desired_layout,lvl,terrain_version,lod_edits.get(),world_seed);
                            lod_ring_cursors_[lvl]=0;
                            lod_frustum_cursors_[lvl]=0;
                        }
                    }
                    for(int lvl=sync_max+1;lvl<=desired_layout.max_level;++lvl) {
                        lod_level_targets_[lvl].clear();
                        lod_ring_cursors_[lvl]=0;
                        lod_frustum_cursors_[lvl]=0;
                    }
                    apply_new_lod_layout(desired_layout);
                    LodTargetPlanner::Job job;
                    job.desired=desired_layout;
                    job.prev=desired_layout;
                    job.rebuild_every_level=false;
                    for(int lvl=1;lvl<=max_lod_level;++lvl) {
                        job.prev_empty[lvl]=(lvl>sync_max && lvl<=desired_layout.max_level);
                    }
                    job.version=terrain_version;
                    job.edits=lod_edits;
                    job.seed=world_seed;
                    lod_planned_layout_=desired_layout;
                    lod_plan_inflight_=true;
                    lod_planner_.request(std::move(job));
                } else {
                    lod_planner_.invalidate();
                    lod_plan_inflight_=false;
                    for(int lvl=1;lvl<=desired_layout.max_level;++lvl) {
                        const bool ring_changed = rebuild_every_level ||
                            !(desired_layout.boxes[lvl]==prev_layout.boxes[lvl]) ||
                            !(desired_layout.boxes[lvl-1]==prev_layout.boxes[lvl-1]) ||
                            lod_level_targets_[lvl].empty();
                        if(ring_changed) {
                            lod_level_targets_[lvl]=build_lod_level_targets(desired_layout,lvl,terrain_version,lod_edits.get(),world_seed);
                            lod_ring_cursors_[lvl]=0;
                            lod_frustum_cursors_[lvl]=0;
                        }
                    }
                    apply_new_lod_layout(desired_layout);
                }
            } else if(lod_rejected_count_>0 && lod_memory_generation_!=lod_checked_mem_gen_) {
                lod_scan_complete_=false;
            }

            auto lod_start=Clock::now();
            int lod_installed=0;
            if(lod_worker_ && (!lod_scan_complete_ || !lod_worker_->idle())) {
                typename LodMeshWorker<Vertex>::Result result;
                while(lod_installed<1024 && Clock::now()-lod_start<std::chrono::milliseconds(6) && lod_worker_->pop(result)) {
                    if(result.signature.smooth_geometry!=no_sharp_cubes_) continue;
                    if(result.error) {
                        try { std::rethrow_exception(result.error); }
                        catch(const std::bad_alloc&) {
                            if(lod_layout_.contains_lod_cell(result.cell)) {
                                auto it=lod_meshes_.find(result.cell);
                                if(it!=lod_meshes_.end()) { erase_lod_defer_delete(it); flush_doomed_buffers(); }
                                lod_meshes_.emplace(result.cell,LodMesh{0,0,0,result.signature,false,true,lod_memory_generation_,64u*1024u,no_drawable_mesh});
                                ++lod_rejected_count_;
                            }
                            continue;
                        }
                    }
                    if(!lod_layout_.contains_lod_cell(result.cell))continue;
                    const std::uint16_t bmask=lod_layout_.border_mask(result.cell.level,result.cell.coord);
                    const std::uint64_t esig=lod_edits?lod_edits->region_signature(result.cell):0;
                    if(result.signature==LodSignature{terrain_version,bmask,esig,world_seed,no_sharp_cubes_}) {
                        install_lod_mesh(result.cell,result.signature,result.vertices);
                        ++lod_installed;
                    }
                }
            }

            // Reconcile ONLY the small set of out-of-ring retiring LOD cells (0 in steady state)
            // and promote any blocking replacement parent/child cells to the front of LodMeshWorker!
            if(!retiring_lod_cells_.empty()) {
                auto submit_lod_urgent=[&](const LodCell& target_cell) {
                    if(!lod_worker_ || !lod_layout_.contains_lod_cell(target_cell))return;
                    const std::uint16_t bmask=lod_layout_.border_mask(target_cell.level,target_cell.coord);
                    const std::uint64_t esig=lod_edits?lod_edits->region_signature(target_cell):0;
                    const LodSignature sig{terrain_version,bmask,esig,world_seed,no_sharp_cubes_};
                    auto mit=lod_meshes_.find(target_cell);
                    if(mit!=lod_meshes_.end() && mit->second.signature==sig &&
                       (!mit->second.rejected || mit->second.memory_generation==lod_memory_generation_)) {
                        return;
                    }
                    if(lod_worker_->submit(target_cell,sig,lod_edits,nullptr,true))++lod_mesh_builds_;
                };
                std::size_t write_idx=0;
                for(std::size_t i=0;i<retiring_lod_cells_.size();++i) {
                    const LodCell cell=retiring_lod_cells_[i];
                    auto it=lod_meshes_.find(cell);
                    if(it==lod_meshes_.end() || lod_layout_.contains_lod_cell(cell))continue;
                    if(!it->second.page_id) {erase_lod_defer_delete(it);continue;}
                    const std::int64_t g=std::int64_t{1}<<cell.level;
                    const Vec3 probe{cell.coord.x*g,cell.coord.y*g,cell.coord.z*g};
                    const int new_level=lod_layout_.level_for_chunk(probe);
                    if(new_level<0) {erase_lod_defer_delete(it);continue;}
                    if(new_level>cell.level) {
                        const std::int64_t pg=std::int64_t{1}<<new_level;
                        const LodCell parent{new_level,{floor_div_lod(probe.x,pg),floor_div_lod(probe.y,pg),floor_div_lod(probe.z,pg)}};
                        if(is_lod_cell_ready(parent,terrain_version,lod_edits.get(),world_seed)) {erase_lod_defer_delete(it);continue;}
                        submit_lod_urgent(parent);
                        active_retiring_set_.insert(cell);
                        retiring_lod_cells_[write_idx++]=cell;continue;
                    }
                    if(new_level==0) {
                        if(cell.level>2) {erase_lod_defer_delete(it);continue;}
                        const int span=(1<<cell.level);
                        // Never allow any coarse LOD block to linger near the player's camera or hang past a brief handoff window!
                        const double min_wx=double(probe.x*16), max_wx=double((probe.x+span)*16);
                        const double min_wy=double(probe.y*16), max_wy=double((probe.y+span)*16);
                        const double min_wz=double(probe.z*16), max_wz=double((probe.z+span)*16);
                        const double near_dx=(eye.x<min_wx)?(min_wx-eye.x):((eye.x>max_wx)?(eye.x-max_wx):0.0);
                        const double near_dy=(eye.y<min_wy)?(min_wy-eye.y):((eye.y>max_wy)?(eye.y-max_wy):0.0);
                        const double near_dz=(eye.z<min_wz)?(min_wz-eye.z):((eye.z>max_wz)?(eye.z-max_wz):0.0);
                        const double near_d2=near_dx*near_dx+near_dy*near_dy+near_dz*near_dz;
                        const double since_shift=(lod_last_anchor_shift_time_!=Clock::time_point{})
                            ? std::chrono::duration<double>(frame_now-lod_last_anchor_shift_time_).count()
                            : 10.0;
                        if(near_d2<=18.0*18.0 || since_shift>16.0) {
                            erase_lod_defer_delete(it);
                            continue;
                        }
                        bool all_native_ready=true;
                        for(int dy=0;dy<span;++dy)
                            for(int dz=0;dz<span;++dz)
                                for(int dx=0;dx<span;++dx) {
                                    const Vec3 nc{probe.x+dx,probe.y+dy,probe.z+dz};
                                    auto ch=fast_cache.get(nc);
                                    if(!ch) {
                                        all_native_ready=false;
                                        continue;
                                    }
                                    if(ch->empty)continue;
                                    if(classify_opaque_uniform(nc,ch)!=0)continue;
                                    auto mit=meshes_.find(nc);
                                    if(mit==meshes_.end() || mit->second.rejected) {
                                        all_native_ready=false;
                                        if(mit==meshes_.end() && dirty_native_queue_.size()<32768 && dirty_native_set_.insert(nc).second) {
                                            dirty_native_queue_.push_front(nc);
                                        }
                                    }
                                }
                        if(all_native_ready) {erase_lod_defer_delete(it);continue;}
                        if(cell.level==1)held_lod1_cells_.insert(cell.coord);
                        else held_lod2_cells_.insert(cell.coord);
                        active_retiring_set_.insert(cell);
                        retiring_lod_cells_[write_idx++]=cell;continue;
                    }
                    const int shift=cell.level-new_level;
                    if(shift>3) {erase_lod_defer_delete(it);continue;}
                    const int sub=1<<shift;
                    bool all_children_ready=true;
                    for(int dy=0;dy<sub;++dy)
                        for(int dz=0;dz<sub;++dz)
                            for(int dx=0;dx<sub;++dx) {
                                const LodCell child{new_level,{cell.coord.x*sub+dx,cell.coord.y*sub+dy,cell.coord.z*sub+dz}};
                                if(!is_lod_cell_ready(child,terrain_version,lod_edits.get(),world_seed)) {
                                    all_children_ready=false;
                                    submit_lod_urgent(child);
                                }
                            }
                    if(all_children_ready) {erase_lod_defer_delete(it);continue;}
                    for(int dy=0;dy<sub;++dy)
                        for(int dz=0;dz<sub;++dz)
                            for(int dx=0;dx<sub;++dx)
                                suppressed_lod_cells_.insert(LodCell{new_level,{cell.coord.x*sub+dx,cell.coord.y*sub+dy,cell.coord.z*sub+dz}});
                    active_retiring_set_.insert(cell);
                    retiring_lod_cells_[write_idx++]=cell;
                }
                retiring_lod_cells_.resize(write_idx);
                flush_doomed_buffers();
            } else if(!lod_meshes_.empty()) {
                // Defensive sweep: evict any orphan LOD cell outside active clipmap shells!
                for(auto it=lod_meshes_.begin();it!=lod_meshes_.end();) {
                    if(!lod_layout_.contains_lod_cell(it->first) && !lod_layout_.contains_b0_fallback_cell(it->first)) {
                        auto doomed=it++;
                        erase_lod_defer_delete(doomed);
                    } else {
                        ++it;
                    }
                }
                flush_doomed_buffers();
            }

            if(!lod_scan_complete_) {
                TerrainScanCapacity lod_capacity(lod_worker_.get());
                int lod_built=0;
                auto consider_lod=[&](const LodTarget& target) {
                    const std::uint64_t esig=lod_edits?lod_edits->region_signature(target.cell):0;
                    const LodSignature sig{terrain_version,target.border_mask,esig,world_seed,no_sharp_cubes_};
                    auto it=lod_meshes_.find(target.cell);
                    if(it!=lod_meshes_.end() && it->second.signature==sig &&
                       (!it->second.rejected || it->second.memory_generation==lod_memory_generation_)) {
                        return;
                    }
                    if(lod_worker_) {
                        if(lod_capacity.submit(target.cell,sig,lod_edits)) {++lod_mesh_builds_;++lod_built;}
                    } else {
                        ++lod_mesh_builds_;++lod_built;
                        if(no_sharp_cubes_) {
                            auto faces=build_lod_mesh_smooth(terrain_version,target.cell.level,target.cell.coord,target.border_mask,lod_edits.get(),world_seed);
                            install_lod_mesh(target.cell,sig,encode_smooth_mesh(faces));
                        } else {
                            auto faces=build_lod_mesh(terrain_version,target.cell.level,target.cell.coord,target.border_mask,lod_edits.get(),world_seed);
                            install_lod_mesh(target.cell,sig,encode_mesh(faces));
                        }
                    }
                };
                const int max_lod_builds=lod_worker_?1024:32;
                // Phase 1: Camera-frustum priority pass! Stream visible 3D octree surface cells directly in front
                // of the player's gaze first (across all rings 1..max_level) before meshing off-screen backsides!
                if(lod_worker_) {
                    const Vector cam_fwd=look(yaw,pitch);
                    const Vector cam_right{std::cos(yaw),0,-std::sin(yaw)};
                    const Vector cam_up{-std::sin(yaw)*std::sin(pitch),std::cos(pitch),-std::cos(yaw)*std::sin(pitch)};
                    const double fwd_dot=cam_fwd.x*lod_last_frustum_fwd_.x+cam_fwd.y*lod_last_frustum_fwd_.y+cam_fwd.z*lod_last_frustum_fwd_.z;
                    if(!lod_frustum_fwd_valid_ || fwd_dot<0.978) {
                        lod_frustum_cursors_.fill(0);
                        lod_last_frustum_fwd_=cam_fwd;
                        lod_frustum_fwd_valid_=true;
                    }
                    const ChunkFrustum prio_frustum(std::max(maxdist*1.08+256.0,1024.0),960.0/540.0,fov_y_slope_);
                    auto cell_in_frustum=[&](const LodCell& cell) noexcept {
                        const double sc=double(std::int64_t{1}<<cell.level);
                        const double ox=(double(cell.coord.x)+0.5)*16.0*sc-eye.x;
                        const double oy=(double(cell.coord.y)+0.5)*16.0*sc-eye.y;
                        const double oz=(double(cell.coord.z)+0.5)*16.0*sc-eye.z;
                        const double vz=ox*cam_fwd.x+oy*cam_fwd.y+oz*cam_fwd.z;
                        const double vx=ox*cam_right.x+oy*cam_right.y+oz*cam_right.z;
                        const double vy=ox*cam_up.x+oy*cam_up.y+oz*cam_up.z;
                        return prio_frustum.visible_scaled(vx,vy,vz,sc);
                    };
                    std::size_t frustum_probed=0;
                    for(int pass=0;pass<96 && frustum_probed<8192 && lod_built<max_lod_builds && !lod_capacity.full();++pass) {
                        if((pass&7)==0 && Clock::now()-lod_start>=std::chrono::milliseconds(3))break;
                        bool any_vis=false;
                        for(int lvl=1;lvl<=lod_layout_.max_level && lod_built<max_lod_builds && !lod_capacity.full();++lvl) {
                            const auto& ring=lod_level_targets_[lvl];
                            const int quota=(lvl==1)?8:((lvl==2)?6:4);
                            int sent_lvl=0;
                            while(lod_frustum_cursors_[lvl]<ring.size() && sent_lvl<quota && frustum_probed<8192 && !lod_capacity.full()) {
                                const auto& tgt=ring[lod_frustum_cursors_[lvl]++];
                                ++frustum_probed;
                                any_vis=true;
                                if(!tgt.subterranean && cell_in_frustum(tgt.cell)) {
                                    const int prev_built=lod_built;
                                    consider_lod(tgt);
                                    if(lod_built>prev_built)++sent_lvl;
                                    if(lod_built>=max_lod_builds)break;
                                }
                            }
                        }
                        if(!any_vis)break;
                    }
                }
                // Phase 2: Interleave omnidirectional 360° surface fill across all 3D LOD shells.
                for(int pass=0;pass<64 && lod_built<max_lod_builds && !lod_capacity.full();++pass) {
                    if(!lod_worker_ && lod_built && Clock::now()-lod_start>=std::chrono::milliseconds(8))break;
                    if(lod_worker_ && (pass&7)==0 && Clock::now()-lod_start>=std::chrono::milliseconds(2))break;
                    bool any_ring=false;
                    for(int lvl=1;lvl<=lod_layout_.max_level && lod_built<max_lod_builds && !lod_capacity.full();++lvl) {
                        const auto& ring=lod_level_targets_[lvl];
                        if(ring.empty())continue;
                        const int quota=(lvl==1)?4:((lvl==2)?3:2);
                        int sent_q=0;
                        while(lod_ring_cursors_[lvl]<ring.size() && sent_q<quota && lod_built<max_lod_builds && !lod_capacity.full()) {
                            const auto& tgt=ring[lod_ring_cursors_[lvl]++];
                            any_ring=true;
                            if(!tgt.subterranean) {
                                consider_lod(tgt);
                                ++sent_q;
                            }
                        }
                    }
                    if(!any_ring)break;
                }
                std::size_t lod_scanned=0;
                const std::size_t start_cursor=lod_cursor_;
                bool wrapped_full=(lod_total_targets_==0);
                while(lod_total_targets_>0 && lod_scanned<4096 && lod_built<max_lod_builds && !lod_capacity.full()) {
                    if(!lod_worker_ && lod_built && Clock::now()-lod_start>=std::chrono::milliseconds(8))break;
                    if(lod_worker_ && (lod_scanned&127u)==0 && Clock::now()-lod_start>=std::chrono::milliseconds(2))break;
                    if(lod_cursor_>=lod_total_targets_)lod_cursor_=0;
                    consider_lod(lod_target_at(lod_cursor_++));
                    ++lod_scanned;
                    if(lod_scanned>=lod_total_targets_ && (lod_cursor_==start_cursor || lod_total_targets_<=2048)) {
                        wrapped_full=true;
                        break;
                    }
                }
                if(wrapped_full && lod_built==0 && !lod_capacity.full() && (!lod_worker_ || lod_worker_->idle())) {
                    lod_scan_complete_=true;
                    lod_checked_mem_gen_=lod_memory_generation_;
                }
            }

            while(lod_frontier_idx_<lod_total_targets_) {
                const auto& ft=lod_target_at(lod_frontier_idx_);
                if(!ft.subterranean && !is_lod_cell_ready(ft.cell,terrain_version,lod_edits.get(),world_seed)) break;
                ++lod_frontier_idx_;
            }

            if(timing) {
                auto now=Clock::now();
                timing->lod_prepare_ms=std::chrono::duration<double,std::milli>(now-phase_start).count();
                timing->lod_mesh_entries=lod_meshes_.size();
                timing->lod_gpu_bytes=lod_gpu_bytes_;
                phase_start=now;
            }
        }

        // Compute continuous fog horizon distance.
        // Crucially, clipmap ring transitions during player movement temporarily introduce
        // unready trailing/child cells (already covered by held LOD 0 or retiring parent VBOs),
        // which must NEVER pull smooth_fog_dist_ inward or cause fog pulsing while moving.
        // smooth_fog_dist_ only moves inward if the user explicitly reduced maxdist.
        double fog_maxdist=maxdist;
        if(native_chunks>0 && lod_worker_) {
            const double native_world=double(native_chunks*chunk_edge);
            double frontier_dist=maxdist;
            if(lod_requested && lod_frontier_idx_<lod_total_targets_) {
                frontier_dist=std::clamp(double(lod_target_at(lod_frontier_idx_).approx_horiz_dist),native_world,maxdist);
            }
            if(!fog_dist_initialized_) {
                smooth_fog_dist_=frontier_dist;
                fog_dist_initialized_=true;
            } else {
                const double target_dist=std::min(maxdist,std::max(smooth_fog_dist_,frontier_dist));
                const double rate=(target_dist<smooth_fog_dist_)?8.0:14.0;
                const double alpha=1.0-std::exp(-frame_dt*rate);
                smooth_fog_dist_+=(target_dist-smooth_fog_dist_)*alpha;
                if(std::abs(target_dist-smooth_fog_dist_)<0.5)smooth_fog_dist_=target_dist;
            }
            fog_maxdist=std::max(native_world*0.5,smooth_fog_dist_);
        } else {
            smooth_fog_dist_=maxdist;
            fog_dist_initialized_=true;
        }
        const double render_maxdist=std::max(maxdist,fog_maxdist);
        const bool use_unified_fog=(native_chunks>0);

        // Day/night atmosphere & sun/moon orbit evaluated once per frame on CPU,
        // shaded per-fragment on GPU with zero chunk remeshing.
        const double wrapped_phase=day_phase-std::floor(day_phase);
        const double sun_angle=wrapped_phase*6.28318530717958647692;
        const double sun_cos=std::cos(sun_angle), sun_sin=std::sin(sun_angle);
        Vector sun_dir{sun_cos,sun_sin,0.18*sun_cos};
        const double sun_len=std::sqrt(sun_dir.x*sun_dir.x+sun_dir.y*sun_dir.y+sun_dir.z*sun_dir.z);
        if(sun_len>1e-9) {sun_dir.x/=sun_len;sun_dir.y/=sun_len;sun_dir.z/=sun_len;}
        const double sun_elev=sun_dir.y;
        auto sstep=[](double e0,double e1,double v) noexcept {
            const double t=std::clamp((v-e0)/(e1-e0),0.0,1.0);
            return t*t*(3.0-2.0*t);
        };
        const double day_f=sstep(-0.16,0.24,sun_elev);
        const double night_f=1.0-day_f;
        const double tw_arg=sun_elev/0.19;
        const double twilight_f=(std::abs(sun_elev)>0.65)?0.0:std::exp(-tw_arg*tw_arg*2.2);

        float sky_r=float(0.045+(0.59-0.045)*day_f);
        float sky_g=float(0.075+(0.72-0.075)*day_f);
        float sky_b=float(0.145+(0.80-0.145)*day_f);
        const float tw_sky=float(twilight_f*0.44);
        sky_r+=(0.86f-sky_r)*tw_sky;
        sky_g+=(0.49f-sky_g)*tw_sky;
        sky_b+=(0.34f-sky_b)*tw_sky;

        float amb_floor=float(0.035+(0.08-0.035)*day_f);
        float sun_lr=float(0.10+(0.92-0.10)*day_f);
        float sun_lg=float(0.14+(0.92-0.14)*day_f);
        float sun_lb=float(0.23+(0.92-0.23)*day_f);
        const float tw_light=float(twilight_f*0.55);
        sun_lr+=(0.96f-sun_lr)*tw_light;
        sun_lg+=(0.58f-sun_lg)*tw_light;
        sun_lb+=(0.36f-sun_lb)*tw_light;

        const std::int64_t eye_ix=static_cast<std::int64_t>(std::floor(eye.x));
        const std::int64_t eye_iy=static_cast<std::int64_t>(std::floor(eye.y));
        const std::int64_t eye_iz=static_cast<std::int64_t>(std::floor(eye.z));
        const bool eye_underwater=(sample(cache,Vec3{eye_ix,eye_iy,eye_iz},false)==water);

        // Subterranean cave enclosure & natural dark adaptation:
        // Eliminates blue sky clear/fog glow inside caves (including cathedral halls >42 voxels tall!)
        // while smoothly adapting ambient vision! Cached across unchanged eye voxel + chunk snapshot.
        double target_cave_enclosure=0.0;
        if(use_unified_fog && !eye_underwater) {
            const Vec3 cur_eye_vox{eye_ix,eye_iy,eye_iz};
            if(cur_eye_vox==cached_cave_voxel_ && vis_cache_serial_==cached_cave_serial_) {
                target_cave_enclosure=cached_target_cave_enclosure_;
            } else {
                int rock_roof_hits=0;
                for(int dy=1;dy<=96;dy+=(dy<32?1:4)) {
                    const Voxel rv=material_of(sample(cache,Vec3{eye_ix,eye_iy+dy,eye_iz},false));
                    if(rv!=air && rv!=water && !is_foliage(rv)) {
                        ++rock_roof_hits;
                        if(rock_roof_hits>=3)break;
                    }
                }
                if(rock_roof_hits<2 && (terrain_version==TerrainVersion::realistic || terrain_version==TerrainVersion::biomes)) {
                    const auto ecol=sample_earth_column_fast(terrain_version,eye_ix,eye_iz,world_seed);
                    if(eye_iy<std::int64_t(ecol.ground_y)-10) {
                        rock_roof_hits=3;
                    }
                }
                if(rock_roof_hits>=2) {
                    auto probe_local_skylight=[&](std::int64_t px,std::int64_t py,std::int64_t pz)->double {
                        const Vec3 wp{px,py,pz};
                        if(!valid_voxel_position(wp))return 1.0;
                        const auto addr=address_of(wp);
                        const auto* ch=cache.get(addr.chunk);
                        if(!ch)return 0.0;
                        const auto sky=cache.sky_chunk(addr.chunk);
                        if(!sky)return 0.0;
                        return double(sky->at(wp))/15.0;
                    };
                    double max_sky=probe_local_skylight(eye_ix,eye_iy,eye_iz);
                    double sum_sky=max_sky;
                    static constexpr std::array<std::pair<int,int>,8> offsets={{
                        {5,0},{-5,0},{0,5},{0,-5},{10,0},{-10,0},{0,10},{0,-10}
                    }};
                    for(const auto& [ox,oz]:offsets) {
                        const double s_val=probe_local_skylight(eye_ix+ox,eye_iy,eye_iz+oz);
                        max_sky=std::max(max_sky,s_val);
                        sum_sky+=s_val;
                    }
                    const double avg_sky=sum_sky/9.0;
                    const double sky_metric=std::max(avg_sky*1.35,max_sky*0.75);
                    target_cave_enclosure=std::clamp(1.0-sstep(0.02,0.42,sky_metric),0.0,1.0);
                }
                cached_cave_voxel_=cur_eye_vox;
                cached_cave_serial_=vis_cache_serial_;
                cached_target_cave_enclosure_=target_cave_enclosure;
            }
        }
        {
            const double adapt_rate=(target_cave_enclosure>smooth_cave_enclosure_)?2.2:3.4;
            const double adapt_alpha=1.0-std::exp(-frame_dt*adapt_rate);
            smooth_cave_enclosure_+=(target_cave_enclosure-smooth_cave_enclosure_)*adapt_alpha;
            smooth_cave_enclosure_=std::clamp(smooth_cave_enclosure_,0.0,1.0);
        }
        const float raw_cave_f=float(smooth_cave_enclosure_);
        const float cave_f=fullbright_ ? 0.0f : raw_cave_f;
        if(raw_cave_f>0.001f) {
            if(fullbright_) {
                // In fullbright subterranean inspection, keep 100% wall brightness while replacing bright blue
                // daytime sky fog with neutral deep-slate cavern atmosphere so vast cave halls read cleanly:
                constexpr float fb_cave_r=0.085f, fb_cave_g=0.095f, fb_cave_b=0.125f;
                const float fb_mix=raw_cave_f*0.88f;
                sky_r=sky_r+(fb_cave_r-sky_r)*fb_mix;
                sky_g=sky_g+(fb_cave_g-sky_g)*fb_mix;
                sky_b=sky_b+(fb_cave_b-sky_b)*fb_mix;
            } else {
                constexpr float cave_bg_r=0.007f, cave_bg_g=0.008f, cave_bg_b=0.011f;
                sky_r=sky_r+(cave_bg_r-sky_r)*raw_cave_f;
                sky_g=sky_g+(cave_bg_g-sky_g)*raw_cave_f;
                sky_b=sky_b+(cave_bg_b-sky_b)*raw_cave_f;
                amb_floor=amb_floor+(0.022f-amb_floor)*raw_cave_f;
            }
        }
        if(fullbright_) {
            amb_floor=1.0f;
        }
        if(eye_underwater && !fullbright_) {
            const float uw_scale=float(0.24+0.76*day_f);
            sky_r=0.09f*uw_scale;
            sky_g=0.40f*uw_scale;
            sky_b=0.56f*uw_scale;
            fog_maxdist=std::min(fog_maxdist,420.0);
        }
        const bool has_color_grade=(std::abs(brightness_gain_-1.0f)+std::abs(contrast_gain_-1.0f))>0.002f;
        auto grade_channel=[&](float c) noexcept -> float {
            if(!has_color_grade) return c;
            return std::clamp((c*brightness_gain_-0.5f)*contrast_gain_+0.5f,0.0f,1.0f);
        };
        const float disp_sky_r=grade_channel(sky_r);
        const float disp_sky_g=grade_channel(sky_g);
        const float disp_sky_b=grade_channel(sky_b);

        const bool enable_biome_tint=(use_unified_fog && (terrain_version==TerrainVersion::biomes || terrain_version==TerrainVersion::realistic || terrain_version==TerrainVersion::islands) && biome_texture_!=0);
        if(enable_biome_tint)ensure_biome_map(eye.x,eye.z,terrain_version,world_seed);

        Vector forward=look(yaw,pitch),right{std::cos(yaw),0,-std::sin(yaw)};
        Vector up{-std::sin(yaw)*std::sin(pitch),std::cos(pitch),-std::cos(yaw)*std::sin(pitch)};
        auto dot=[](Vector a,Vector b){return a.x*b.x+a.y*b.y+a.z*b.z;};
        const double x_origin=std::floor(eye.x/16.0)*16.0, y_origin=std::floor(eye.y/16.0)*16.0, z_origin=std::floor(eye.z/16.0)*16.0;
        Vector rebased_eye{eye.x-x_origin,eye.y-y_origin,eye.z-z_origin};

        // Prepare entity VBOs up front so both the solar shadow map pass and main pass draw them cleanly.
        std::unordered_map<std::uint64_t,std::uint64_t> entity_revisions;
        entity_revisions.reserve(entities.size());for(const auto& e:entities)entity_revisions[e->id()]=e->revision();
        for(auto it=entity_meshes_.begin();it!=entity_meshes_.end();) {
            auto found=entity_revisions.find(it->first);
            if(found==entity_revisions.end() || (!entity_worker_ && found->second!=it->second.revision)) {auto old=it++;erase_entity(old);} else ++it;
        }
        if(entity_worker_) {
            entity_worker_->discard_stale(entity_revisions);
            auto entity_start=Clock::now();EntityMeshWorker<Vertex>::Result result;
            while(Clock::now()-entity_start<std::chrono::milliseconds(4) && entity_worker_->pop(result)) {
                if(result.smooth!=no_sharp_cubes_) continue;
                if(result.error) {
                    try { std::rethrow_exception(result.error); }
                    catch(const std::bad_alloc&) {
                        auto found=entity_revisions.find(result.id);
                        if(found!=entity_revisions.end()) {
                            auto it=entity_meshes_.find(result.id);if(it!=entity_meshes_.end())erase_entity(it);
                            EntityGpu gpu{result.revision,result.anchor,0,0,true,memory_generation_};
                            ++rejected_entities_;
                            entity_meshes_.emplace(result.id,gpu);
                        }
                        continue;
                    }
                }
                auto found=entity_revisions.find(result.id);
                if(found!=entity_revisions.end() && found->second==result.revision)install_entity(result.id,result.revision,result.anchor,result.vertices);
            }
        }
        int submitted_entities=0;
        bool sync_built_entity=false;
        for(const auto& e:entities) {
            auto it=entity_meshes_.find(e->id());
            if(it!=entity_meshes_.end() && it->second.rejected && it->second.memory_generation!=memory_generation_ && !sync_built_entity) {
                erase_entity(it);it=entity_meshes_.end();
            }
            const bool needs_build=(it==entity_meshes_.end() || it->second.revision!=e->revision());
            if(needs_build) {
                if(entity_worker_) {
                    if(submitted_entities<8 && entity_worker_->submit(e))++submitted_entities;
                } else if(!sync_built_entity) {
                    sync_built_entity=true;
                    if(no_sharp_cubes_) {
                        auto smesh=mesh_entity_smooth(*e);
                        install_entity(e->id(),e->revision(),smesh.anchor,encode_smooth_entity(smesh));
                    } else {
                        auto mesh=mesh_entity_merged(*e);
                        install_entity(e->id(),e->revision(),mesh.anchor,encode_entity(mesh));
                    }
                }
            }
        }

        // Pass 0: Real-time directional solar shadow map (world-texel snapped orthographic sun cascade).
        const bool cast_sun_shadows=(use_unified_fog && shadow_enabled_ && shadow_fbo_!=0 && shadow_texture_!=0 && shadow_program_!=0 &&
                                     uniform_mat3_!=nullptr && uniform_mat4_!=nullptr && sun_dir.y>0.03);
        GLfloat shadow_mvp_mat[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        const GLfloat view_to_world_mat[9]={
            float(right.x),   float(right.y),   float(right.z),
            float(up.x),      float(up.y),      float(up.z),
            float(-forward.x),float(-forward.y),float(-forward.z)
        };
        std::vector<Vertex> extra;
        if(cast_sun_shadows) {
            constexpr double shadow_half_xy=160.0;
            constexpr double shadow_half_z =320.0;
            constexpr double texel_world   =(2.0*shadow_half_xy)/double(shadow_map_size);
            Vector up_ref=(std::abs(sun_dir.y)>0.92)?Vector{0.0,0.0,1.0}:Vector{0.0,1.0,0.0};
            Vector sun_r{
                up_ref.y*sun_dir.z-up_ref.z*sun_dir.y,
                up_ref.z*sun_dir.x-up_ref.x*sun_dir.z,
                up_ref.x*sun_dir.y-up_ref.y*sun_dir.x
            };
            const double sr_len=std::sqrt(sun_r.x*sun_r.x+sun_r.y*sun_r.y+sun_r.z*sun_r.z);
            if(sr_len>1e-9) {sun_r.x/=sr_len;sun_r.y/=sr_len;sun_r.z/=sr_len;}
            const Vector sun_u{
                sun_dir.y*sun_r.z-sun_dir.z*sun_r.y,
                sun_dir.z*sun_r.x-sun_dir.x*sun_r.z,
                sun_dir.x*sun_r.y-sun_dir.y*sun_r.x
            };
            std::uint64_t dyn_digest=0x9e3779b97f4a7c15ULL;
            auto mix_u64=[&](std::uint64_t v) noexcept {
                dyn_digest^=v+0x9e3779b97f4a7c15ULL+(dyn_digest<<6)+(dyn_digest>>2);
            };
            if(entity_shadow_mode_==2) {
                mix_u64(entities.size());
                for(const auto& e:entities) {
                    mix_u64(e->id());
                    mix_u64(e->revision());
                    if(const auto& p6=e->pose6d()) {
                        mix_u64(static_cast<std::uint64_t>(std::llround(p6->com_pos.x*16.0)));
                        mix_u64(static_cast<std::uint64_t>(std::llround(p6->com_pos.y*16.0)));
                        mix_u64(static_cast<std::uint64_t>(std::llround(p6->com_pos.z*16.0)));
                        mix_u64(static_cast<std::uint64_t>(std::llround(p6->orient.x*512.0)));
                        mix_u64(static_cast<std::uint64_t>(std::llround(p6->orient.y*512.0)));
                        mix_u64(static_cast<std::uint64_t>(std::llround(p6->orient.z*512.0)));
                    } else {
                        mix_u64(static_cast<std::uint64_t>(std::llround(e->offset_y()*32.0)));
                        mix_u64(static_cast<std::uint64_t>(std::llround(e->rotation_angle()*256.0)));
                    }
                }
                auto mix_pose=[&](const AvatarPose& pl) noexcept {
                    mix_u64(static_cast<std::uint64_t>(std::llround(pl.position.x*12.0)));
                    mix_u64(static_cast<std::uint64_t>(std::llround(pl.position.y*12.0)));
                    mix_u64(static_cast<std::uint64_t>(std::llround(pl.position.z*12.0)));
                    mix_u64(static_cast<std::uint64_t>(std::llround(pl.body_yaw*64.0)));
                    mix_u64(static_cast<std::uint64_t>(std::llround(pl.right_leg_pitch*32.0)));
                    mix_u64(static_cast<std::uint64_t>(std::llround(pl.right_arm_pitch*32.0)));
                };
                mix_u64(players.size()+(shadow_self?1u:0u));
                for(const auto& pl:players) mix_pose(pl);
                if(shadow_self) mix_pose(*shadow_self);
            }

            const bool sun_dir_close=shadow_cache_valid_ && (dot(sun_dir,shadow_cached_sun_dir_)>=0.9999984);
            const Vector eff_sun_dir=sun_dir_close?shadow_cached_sun_dir_:sun_dir;
            const Vector eff_sun_r  =sun_dir_close?shadow_cached_sun_r_  :sun_r;
            const Vector eff_sun_u  =sun_dir_close?shadow_cached_sun_u_  :sun_u;

            const Vector w_origin{x_origin,y_origin,z_origin};
            const double cx_abs=std::floor(dot(eff_sun_r,eye)/texel_world)*texel_world;
            const double cy_abs=std::floor(dot(eff_sun_u,eye)/texel_world)*texel_world;
            const double cz_abs=std::floor(dot(eff_sun_dir,eye)/texel_world)*texel_world;
            const bool reuse_shadow=sun_dir_close &&
                shadow_cached_serial_==shadow_scene_serial_ &&
                shadow_cached_dyn_digest_==dyn_digest &&
                std::abs(cx_abs-shadow_cached_cx_)<1.0e-4 &&
                std::abs(cy_abs-shadow_cached_cy_)<1.0e-4 &&
                std::abs(cz_abs-shadow_cached_cz_)<1.0e-4;

            const Vector use_sun_dir=reuse_shadow?eff_sun_dir:sun_dir;
            const Vector use_sun_r  =reuse_shadow?eff_sun_r  :sun_r;
            const Vector use_sun_u  =reuse_shadow?eff_sun_u  :sun_u;
            const double final_cx=reuse_shadow?cx_abs:(std::floor(dot(use_sun_r,eye)/texel_world)*texel_world);
            const double final_cy=reuse_shadow?cy_abs:(std::floor(dot(use_sun_u,eye)/texel_world)*texel_world);
            const double final_cz=reuse_shadow?cz_abs:(std::floor(dot(use_sun_dir,eye)/texel_world)*texel_world);

            const double tx=dot(use_sun_r,w_origin)-final_cx;
            const double ty=dot(use_sun_u,w_origin)-final_cy;
            const double tz=dot(use_sun_dir,w_origin)-final_cz;
            const GLdouble sun_view[16]={
                use_sun_r.x, use_sun_u.x, use_sun_dir.x, 0.0,
                use_sun_r.y, use_sun_u.y, use_sun_dir.y, 0.0,
                use_sun_r.z, use_sun_u.z, use_sun_dir.z, 0.0,
                tx,          ty,          tz,            1.0
            };
            const float inv2R=float(0.5/shadow_half_xy);
            const float inv2Z=float(-0.5/shadow_half_z);
            shadow_mvp_mat[0] =float(use_sun_r.x)*inv2R;   shadow_mvp_mat[1] =float(use_sun_u.x)*inv2R;   shadow_mvp_mat[2] =float(use_sun_dir.x)*inv2Z; shadow_mvp_mat[3] =0.0f;
            shadow_mvp_mat[4] =float(use_sun_r.y)*inv2R;   shadow_mvp_mat[5] =float(use_sun_u.y)*inv2R;   shadow_mvp_mat[6] =float(use_sun_dir.y)*inv2Z; shadow_mvp_mat[7] =0.0f;
            shadow_mvp_mat[8] =float(use_sun_r.z)*inv2R;   shadow_mvp_mat[9] =float(use_sun_u.z)*inv2R;   shadow_mvp_mat[10]=float(use_sun_dir.z)*inv2Z; shadow_mvp_mat[11]=0.0f;
            shadow_mvp_mat[12]=float(tx)*inv2R+0.5f;       shadow_mvp_mat[13]=float(ty)*inv2R+0.5f;       shadow_mvp_mat[14]=float(tz)*inv2Z+0.5f;       shadow_mvp_mat[15]=1.0f;

            if(!reuse_shadow) {
            shadow_cached_sun_dir_=use_sun_dir;
            shadow_cached_sun_r_  =use_sun_r;
            shadow_cached_sun_u_  =use_sun_u;
            shadow_cached_cx_=final_cx;
            shadow_cached_cy_=final_cy;
            shadow_cached_cz_=final_cz;
            shadow_cached_serial_=shadow_scene_serial_;
            shadow_cached_dyn_digest_=dyn_digest;
            shadow_cache_valid_=true;

            GLint prev_fbo=0;
            glGetIntegerv_(0x8CA6,&prev_fbo);
            bind_fbo_(0x8D40,shadow_fbo_);
            glViewport_(0,0,shadow_map_size,shadow_map_size);
            glDisable_(GL_SCISSOR_TEST);
            glDisable_(GL_BLEND);
            glDisable_(GL_FOG);
            glDisable_(GL_CULL_FACE);
            glEnable_(GL_DEPTH_TEST);
            glDepthMask_(GL_TRUE);
            glDepthFunc_(GL_LEQUAL);
            glColorMask_(GL_FALSE,GL_FALSE,GL_FALSE,GL_FALSE);
            glClear_(GL_DEPTH_BUFFER_BIT);
            glEnable_(GL_POLYGON_OFFSET_FILL);
            glPolygonOffset_(1.8f,3.5f);

            glMatrixMode_(GL_PROJECTION); glPushMatrix_(); glLoadIdentity_();
            glOrtho_(-shadow_half_xy,shadow_half_xy,-shadow_half_xy,shadow_half_xy,-shadow_half_z,shadow_half_z);
            glMatrixMode_(GL_MODELVIEW); glPushMatrix_(); glLoadMatrixd_(sun_view);

            client_active_texture_(GL_TEXTURE0);
            glEnableClientState_(GL_VERTEX_ARRAY);
            glDisableClientState_(GL_COLOR_ARRAY);
            glDisableClientState_(GL_NORMAL_ARRAY);
            glDisableClientState_(GL_TEXTURE_COORD_ARRAY);
            use_(shadow_program_);

            const auto& sh_items=draw_meshes_.items();
            const double cull_xy=shadow_half_xy+16.0;
            const double cull_z =shadow_half_z +16.0;
            native_page_batches_.resize(native_pages_.size());
            for(auto& b:native_page_batches_)b.clear();
            for(std::size_t di=0;di<sh_items.size();++di) {
                const auto& m=sh_items[di];
                if(!m.buffer || m.buffer>native_pages_.size()) continue;
                const auto meta=(di<native_draw_meta_.size())?native_draw_meta_[di]:NativeDrawMeta{};
                const int ocount=m.count-meta.water_count;
                if(ocount<=0) continue;
                const Vec3 c=m.coord;
                if(native_chunks>0 && worker_ && !vis_culler_.is_visible(c)) continue;
                const Vector p_rel{double(c.x*16)+8.0-x_origin,double(c.y*16)+8.0-y_origin,double(c.z*16)+8.0-z_origin};
                if(std::abs(dot(use_sun_r,p_rel)+tx)>cull_xy) continue;
                if(std::abs(dot(use_sun_u,p_rel)+ty)>cull_xy) continue;
                if(std::abs(dot(use_sun_dir,p_rel)+tz)>cull_z) continue;
                native_page_batches_[m.buffer-1u].push(meta.first,ocount);
            }
            for(std::size_t pi=0;pi<native_pages_.size();++pi) {
                const auto& batch=native_page_batches_[pi];
                const auto& page=native_pages_[pi];
                if(batch.empty() || !page.buffer) continue;
                if(shadow_chunk_offset_>=0) {
                    uniform3f_(shadow_chunk_offset_,float(page.anchor_x-x_origin),float(page.anchor_y-y_origin),float(page.anchor_z-z_origin));
                }
                bind_(GL_ARRAY_BUFFER,page.buffer);
                glVertexPointer_(3,GL_FLOAT,sizeof(Vertex),reinterpret_cast<const void*>(offsetof(Vertex,x)));
                submit_batch_draws(batch);
            }
            if(shadow_chunk_offset_>=0) uniform3f_(shadow_chunk_offset_,0.0f,0.0f,0.0f);

            // Dynamic 6-DOF & hinged entities cast real-time moving shadows onto terrain and trees in Fancy mode!
            if(entity_shadow_mode_==2) {
            for(const auto& e:entities) {
                auto it=entity_meshes_.find(e->id());
                if(it==entity_meshes_.end() || !it->second.buffer || it->second.count<=0) continue;
                const auto& m=it->second;
                const auto o=e->origin();
                const auto x=o.x+m.anchor.x,y=o.y+m.anchor.y,z=o.z+m.anchor.z;
                glPushMatrix_();
                if(const auto& p6=e->pose6d()) {
                    glTranslated_(p6->com_pos.x-x_origin,p6->com_pos.y-y_origin,p6->com_pos.z-z_origin);
                    Quatd q=p6->orient.normalized();
                    if(q.w<0.0)q={-q.w,-q.x,-q.y,-q.z};
                    const double s=std::sqrt(q.x*q.x+q.y*q.y+q.z*q.z);
                    if(s>1e-9) {
                        constexpr double rad_to_deg=360.0/3.14159265358979323846;
                        glRotated_(std::atan2(s,q.w)*rad_to_deg,q.x/s,q.y/s,q.z/s);
                    }
                    glTranslated_(double(m.anchor.x)-p6->local_com.x,double(m.anchor.y)-p6->local_com.y,double(m.anchor.z)-p6->local_com.z);
                } else if(auto pivot=e->rotation_pivot()) {
                    glTranslated_(double(o.x+pivot->pivot.x)-x_origin,double(o.y+pivot->pivot.y)-y_origin+e->offset_y(),double(o.z+pivot->pivot.z)-z_origin);
                    constexpr double degrees=180.0/3.14159265358979323846;
                    if(pivot->axis==0)glRotated_(e->rotation_angle()*degrees,0,0,1);
                    else glRotated_(-e->rotation_angle()*degrees,1,0,0);
                    glTranslated_(double(m.anchor.x-pivot->pivot.x),double(m.anchor.y-pivot->pivot.y),double(m.anchor.z-pivot->pivot.z));
                } else {
                    glTranslated_(double(x)-x_origin,double(y)-y_origin+e->offset_y(),double(z)-z_origin);
                }
                bind_(GL_ARRAY_BUFFER,m.buffer);
                glVertexPointer_(3,GL_FLOAT,sizeof(Vertex),reinterpret_cast<const void*>(offsetof(Vertex,x)));
                glDrawArrays_(GL_TRIANGLES,0,m.count);
                glPopMatrix_();
            }

            // Player avatars (including first-person local player shadow!) cast articulated shadows on the ground!
            if(!players.empty() || shadow_self!=nullptr) {
                const auto avatar_model=active_player_voxel_model();
                const std::size_t total_pl=players.size()+(shadow_self?1u:0u);
                extra.clear();
                extra.reserve(total_pl*avatar_model->quads.size()*6u);
                auto append_shadow_avatar=[&](const AvatarPose& pl) {
                    for(const auto& src_q:avatar_model->quads) {
                        const auto q=PlayerVoxelModel::transform_quad(src_q,pl,x_origin,y_origin,z_origin);
                        for(int vi:{0,1,2,0,2,3}) {
                            extra.push_back({q.p[vi][0],q.p[vi][1],q.p[vi][2],1,1,1,1,0,0,0});
                        }
                    }
                };
                for(const auto& pl:players) append_shadow_avatar(pl);
                if(shadow_self) append_shadow_avatar(*shadow_self);
                if(!extra.empty()) {
                    if(!stream_buffer_) gen_(1,&stream_buffer_);
                    if(stream_buffer_) {
                        bind_(GL_ARRAY_BUFFER,stream_buffer_);
                        data_(GL_ARRAY_BUFFER,static_cast<GLsizeiptr>(extra.size()*sizeof(Vertex)),extra.data(),GL_STREAM_DRAW);
                        glVertexPointer_(3,GL_FLOAT,sizeof(Vertex),reinterpret_cast<const void*>(offsetof(Vertex,x)));
                        glDrawArrays_(GL_TRIANGLES,0,static_cast<GLsizei>(extra.size()));
                    }
                    extra.clear();
                }
            }
            }

            bind_(GL_ARRAY_BUFFER,0);
            use_(0);
            glDisable_(GL_POLYGON_OFFSET_FILL);
            glColorMask_(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
            glMatrixMode_(GL_MODELVIEW); glPopMatrix_();
            glMatrixMode_(GL_PROJECTION); glPopMatrix_();
            bind_fbo_(0x8D40,static_cast<GLuint>(prev_fbo));
            }
        }

        int w=0,h=0; SDL_GL_GetDrawableSize(window_,&w,&h);
        int vw=std::max(1,w), vh=std::max(1,h);
        const double aspect=(w>0 && h>0)?std::clamp(double(vw)/double(vh),0.5,4.5):(960.0/540.0);
        glMatrixMode_(GL_PROJECTION); glPushMatrix_(); glLoadIdentity_();
        const double n=render_maxdist>32768.0?0.85:(render_maxdist>2048.0?0.5:0.2);
        const double f=std::max(render_maxdist*1.45+512.0,use_unified_fog?240000.0:256.0);
        glFrustum_(-aspect*fov_y_slope_*n,aspect*fov_y_slope_*n,-fov_y_slope_*n,fov_y_slope_*n,n,f);
        GLdouble view[]={right.x,up.x,-forward.x,0,right.y,up.y,-forward.y,0,right.z,up.z,-forward.z,0,-dot(right,rebased_eye),-dot(up,rebased_eye),dot(forward,rebased_eye),1};
        glMatrixMode_(GL_MODELVIEW); glPushMatrix_(); glLoadMatrixd_(view);
        glViewport_(0,0,vw,vh);
        glDisable_(GL_SCISSOR_TEST); glDisable_(GL_TEXTURE_2D);
        glDisable_(GL_BLEND); glDisable_(GL_CULL_FACE); glDisable_(GL_LIGHTING); glDisable_(GL_ALPHA_TEST); glEnable_(GL_DEPTH_TEST);
        const bool effective_fog_on = fog_enabled_ || eye_underwater;
        glDepthMask_(GL_TRUE); glDepthFunc_(GL_LEQUAL); glClearColor_(disp_sky_r,disp_sky_g,disp_sky_b,1); glClear_(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
        if(effective_fog_on) {
            glEnable_(GL_FOG); glFogi_(GL_FOG_MODE,GL_LINEAR); GLfloat fog[]={disp_sky_r,disp_sky_g,disp_sky_b,1}; glFogfv_(GL_FOG_COLOR,fog);
            glFogf_(GL_FOG_START,float(fog_maxdist*(use_unified_fog?0.78:0.50)));
            glFogf_(GL_FOG_END,float(fog_maxdist*(use_unified_fog?0.99:1.00)));
        } else {
            glDisable_(GL_FOG);
        }
        // The +Z-forward camera reflects the view basis, so outward terrain
        // winding appears clockwise in the OpenGL framebuffer.
        glEnable_(GL_CULL_FACE);glCullFace_(GL_BACK);glFrontFace_(GL_CW);
        client_active_texture_(GL_TEXTURE0);
        glEnableClientState_(GL_VERTEX_ARRAY); glEnableClientState_(GL_COLOR_ARRAY);glEnableClientState_(GL_NORMAL_ARRAY);glEnableClientState_(GL_TEXTURE_COORD_ARRAY);
        active_texture_(GL_TEXTURE2);glBindTexture_(GL_TEXTURE_2D,cast_sun_shadows?shadow_texture_:biome_texture_);
        active_texture_(GL_TEXTURE1);glBindTexture_(GL_TEXTURE_2D,biome_texture_);
        active_texture_(GL_TEXTURE0);glBindTexture_(GL_TEXTURE_2D,material_texture_);use_(program_);
        uniform1i_(atlas_location_,0);uniform1f_(max_distance_,float(fog_maxdist));
        if(atlas_params_loc_>=0)uniform3f_(atlas_params_loc_,float(atlas_w_),float(atlas_h_),float(atlas_max_id_));
        if(biome_map_loc_>=0)uniform1i_(biome_map_loc_,1);
        if(biome_tint_strength_>=0)uniform1f_(biome_tint_strength_,enable_biome_tint?1.0f:0.0f);
        const double biome_span=double(biome_tex_size)*double(biome_tex_step);
        const double biome_x0=double(biome_origin_x_)-biome_span*0.5;
        const double biome_z0=double(biome_origin_z_)-biome_span*0.5;
        const float biome_scale_f=float(1.0/biome_span);
        if(biome_uv_transform_>=0) {
            if(enable_biome_tint)uniform3f_(biome_uv_transform_,float((x_origin-biome_x0)/biome_span),float((z_origin-biome_z0)/biome_span),biome_scale_f);
            else uniform3f_(biome_uv_transform_,0.5f,0.5f,0.0f);
        }
        if(sky_fog_color_>=0)uniform3f_(sky_fog_color_,sky_r,sky_g,sky_b);
        if(sun_light_color_>=0)uniform3f_(sun_light_color_,sun_lr,sun_lg,sun_lb);
        if(ambient_floor_>=0)uniform1f_(ambient_floor_,amb_floor);
        if(fullbright_mode_>=0)uniform1f_(fullbright_mode_,fullbright_?1.0f:0.0f);
        if(cave_enclosure_>=0)uniform1f_(cave_enclosure_,cave_f);
        if(eye_rel_origin_>=0)uniform3f_(eye_rel_origin_,float(rebased_eye.x),float(rebased_eye.y),float(rebased_eye.z));
        if(sun_world_dir_>=0)uniform3f_(sun_world_dir_,float(sun_dir.x),float(sun_dir.y),float(sun_dir.z));
        if(water_time_>=0)uniform1f_(water_time_,float(std::fmod(cloud_time,10000.0)));
        if(smooth_lighting_loc_>=0)uniform1f_(smooth_lighting_loc_,lighting_quality_>0?1.0f:0.0f);
        if(no_sharp_cubes_loc_>=0)uniform1f_(no_sharp_cubes_loc_,no_sharp_cubes_?1.0f:0.0f);
        if(color_grade_loc_>=0)uniform3f_(color_grade_loc_,brightness_gain_,contrast_gain_,0.0f);
        if(fog_enabled_loc_>=0)uniform1f_(fog_enabled_loc_,effective_fog_on?1.0f:0.0f);
        if(dynamic_leaves_loc_>=0)uniform1f_(dynamic_leaves_loc_,dynamic_leaves_?1.0f:0.0f);
        if(leaf_wind_params_loc_>=0 && uniform4f_) {
            constexpr double kWindPeriod = 200.0 * 3.14159265358979323846;
            auto wrap_wind=[&](double v) noexcept -> float {
                double m=std::fmod(v,kWindPeriod);
                if(m<0.0)m+=kWindPeriod;
                return float(m);
            };
            uniform4f_(leaf_wind_params_loc_,float(std::fmod(cloud_time,10000.0)),
                       wrap_wind(x_origin),wrap_wind(y_origin),wrap_wind(z_origin));
        }
        if(pitch_trig_>=0)uniform3f_(pitch_trig_,float(std::sin(pitch)),float(std::cos(pitch)),0.0f);
        if(pixel_world_scale_>=0)uniform1f_(pixel_world_scale_,float(float(fov_y_slope_*2.0)/double(std::max(vh,1))));
        if(unified_fog_>=0)uniform1f_(unified_fog_,use_unified_fog?1.0f:0.0f);
        if(lod_scale_>=0)uniform1f_(lod_scale_,0.0f);
        if(view_to_world_rot_>=0 && uniform_mat3_)uniform_mat3_(view_to_world_rot_,1,GL_FALSE,view_to_world_mat);
        if(sun_shadow_mvp_>=0 && uniform_mat4_)uniform_mat4_(sun_shadow_mvp_,1,GL_FALSE,shadow_mvp_mat);
        if(shadow_map_loc_>=0)uniform1i_(shadow_map_loc_,2);
        if(has_shadow_map_>=0)uniform1f_(has_shadow_map_,cast_sun_shadows?1.0f:0.0f);
        if(shadow_texel_>=0)uniform1f_(shadow_texel_,1.0f/float(shadow_map_size));
        if(num_point_lights_>=0) {
            struct NearLamp { float rx,ry,rz,r,g,b,rad,d2; };
            std::array<NearLamp,8> near_lamps{};
            int n_lamps=0;
            if(!fullbright_ && cache_snapshot) {
                const Vec3 ec=address_of({static_cast<std::int64_t>(std::floor(eye.x)),
                                          static_cast<std::int64_t>(std::floor(eye.y)),
                                          static_cast<std::int64_t>(std::floor(eye.z))}).chunk;
                if(!(ec==cached_lamp_chunk_) || vis_cache_serial_!=cached_lamp_serial_) {
                    cached_lamp_chunk_=ec;
                    cached_lamp_serial_=vis_cache_serial_;
                    cached_lamp_count_=0;
                    std::array<double,16> c_d2{};
                    const double cx0=double(ec.x*16)+8.0, cy0=double(ec.y*16)+8.0, cz0=double(ec.z*16)+8.0;
                    for(int dy=-3;dy<=3;++dy)for(int dz=-5;dz<=5;++dz)for(int dx=-5;dx<=5;++dx) {
                        const Vec3 cc{ec.x+dx,ec.y+dy,ec.z+dz};
                        const auto* ch=cache_snapshot->get(cc);
                        if(!ch || ch->lamps.empty())continue;
                        const double bx=double(cc.x*16), by=double(cc.y*16), bz=double(cc.z*16);
                        for(const auto& [lidx,lv]:ch->lamps) {
                            const double wx=bx+double(lidx&15u)+0.5;
                            const double wz=bz+double((lidx>>4)&15u)+0.5;
                            const double wy=by+double((lidx>>8)&15u)+0.5;
                            const double ddx=wx-cx0, ddy=wy-cy0, ddz=wz-cz0;
                            const double d2=ddx*ddx+ddy*ddy+ddz*ddz;
                            if(d2>276.0*276.0)continue;
                            const Voxel mv=material_of(lv);
                            const float lr=(mv==red_lamp)?1.0f:0.0f;
                            const float lg=(mv==green_lamp)?1.0f:0.0f;
                            const float lb=(mv==blue_lamp)?1.0f:0.0f;
                            bool merged=false;
                            for(int k=0;k<cached_lamp_count_;++k) {
                                const double mx=wx-cached_lamp_world_[std::size_t(k)].wx;
                                const double my=wy-cached_lamp_world_[std::size_t(k)].wy;
                                const double mz=wz-cached_lamp_world_[std::size_t(k)].wz;
                                if(mx*mx+my*my+mz*mz<10.5) {
                                    cached_lamp_world_[std::size_t(k)].r=std::min(1.65f,cached_lamp_world_[std::size_t(k)].r+lr*0.35f);
                                    cached_lamp_world_[std::size_t(k)].g=std::min(1.65f,cached_lamp_world_[std::size_t(k)].g+lg*0.35f);
                                    cached_lamp_world_[std::size_t(k)].b=std::min(1.65f,cached_lamp_world_[std::size_t(k)].b+lb*0.35f);
                                    cached_lamp_world_[std::size_t(k)].rad=std::min(68.0f,cached_lamp_world_[std::size_t(k)].rad+4.0f);
                                    merged=true;break;
                                }
                            }
                            if(merged)continue;
                            const CachedLampWorld cand{wx,wy,wz,lr,lg,lb,52.0f};
                            if(cached_lamp_count_<16) {
                                c_d2[std::size_t(cached_lamp_count_)]=d2;
                                cached_lamp_world_[std::size_t(cached_lamp_count_++)]=cand;
                            } else {
                                int worst=0;
                                for(int k=1;k<16;++k)if(c_d2[std::size_t(k)]>c_d2[std::size_t(worst)])worst=k;
                                if(d2<c_d2[std::size_t(worst)]) {
                                    c_d2[std::size_t(worst)]=d2;
                                    cached_lamp_world_[std::size_t(worst)]=cand;
                                }
                            }
                        }
                    }
                }
                for(int i=0;i<cached_lamp_count_;++i) {
                    const auto& cl=cached_lamp_world_[std::size_t(i)];
                    const float lx=float(cl.wx-eye.x), ly=float(cl.wy-eye.y), lz=float(cl.wz-eye.z);
                    const float d2=lx*lx+ly*ly+lz*lz;
                    if(d2>260.0f*260.0f)continue;
                    const NearLamp cand{lx,ly,lz,cl.r,cl.g,cl.b,cl.rad,d2};
                    if(n_lamps<8) {
                        near_lamps[std::size_t(n_lamps++)]=cand;
                    } else {
                        int worst=0;
                        for(int k=1;k<8;++k)if(near_lamps[std::size_t(k)].d2>near_lamps[std::size_t(worst)].d2)worst=k;
                        if(d2<near_lamps[std::size_t(worst)].d2)near_lamps[std::size_t(worst)]=cand;
                    }
                }
            }
            uniform1i_(num_point_lights_,n_lamps);
            for(int li=0;li<n_lamps;++li) {
                const auto& nl=near_lamps[std::size_t(li)];
                if(point_light_pos_[std::size_t(li)]>=0)uniform4f_(point_light_pos_[std::size_t(li)],nl.rx,nl.ry,nl.rz,nl.rad);
                if(point_light_col_[std::size_t(li)]>=0)uniform3f_(point_light_col_[std::size_t(li)],nl.r,nl.g,nl.b);
            }
        }

        if(timing)phase_start=Clock::now();
        frame_water_draws_.clear();
        const double frustum_far=use_unified_fog?(render_maxdist*1.06+256.0):render_maxdist;
        const ChunkFrustum frustum(frustum_far,aspect,fov_y_slope_);
        const bool can_fog_cull=effective_fog_on && use_unified_fog && (eye.y<7500.0);
        const double fog_cull_base=fog_maxdist*0.995;
        const double native_fog_r2=(fog_cull_base+14.0)*(fog_cull_base+14.0);
        const bool check_held1=!held_lod1_cells_.empty();
        const bool check_held2=!held_lod2_cells_.empty();
        float last_px=-1.0f,last_py=-1.0f,last_pz=-1.0f;
        auto set_phase=[&](float px,float py,float pz) {
            if(px!=last_px || py!=last_py || pz!=last_pz) {
                uniform3f_(phase_,px,py,pz);
                last_px=px;last_py=py;last_pz=pz;
            }
        };
        const auto& native_items=draw_meshes_.items();
        native_page_batches_.resize(native_pages_.size());
        for(auto& b:native_page_batches_)b.clear();
        for(std::size_t di=0;di<native_items.size();++di) {
            const auto& m=native_items[di];
            if(!m.buffer || m.buffer>native_pages_.size())continue;
            const Vec3 c=m.coord;
            if(native_chunks>0 && worker_ && !vis_culler_.is_visible(c))continue;
            Vector offset{c.x*16.0+8-eye.x,c.y*16.0+8-eye.y,c.z*16.0+8-eye.z};
            if(can_fog_cull && (offset.x*offset.x+offset.y*offset.y+offset.z*offset.z)>native_fog_r2 && (c.y*16+16)<7500)continue;
            double z=dot(offset,forward),x=dot(offset,right),y=dot(offset,up);
            if(!frustum.visible(x,y,z))continue;
            if(lod_layout_.enabled) {
                if(lod_layout_.boxes[0].contains_chunk(c)) {
                    if(check_held1 && held_lod1_cells_.contains(Vec3{floor_div_lod(c.x,2),floor_div_lod(c.y,2),floor_div_lod(c.z,2)}))continue;
                    if(check_held2 && held_lod2_cells_.contains(Vec3{floor_div_lod(c.x,4),floor_div_lod(c.y,4),floor_div_lod(c.z,4)}))continue;
                } else {
                    const int cov_level=lod_layout_.level_for_chunk(c);
                    if(cov_level<1)continue;
                    const std::int64_t g=std::int64_t{1}<<cov_level;
                    const LodCell cov_cell{cov_level,{floor_div_lod(c.x,g),floor_div_lod(c.y,g),floor_div_lod(c.z,g)}};
                    if(is_lod_cell_ready(cov_cell,terrain_version,lod_edits.get(),world_seed))continue;
                }
            }
            const auto meta=(di<native_draw_meta_.size())?native_draw_meta_[di]:NativeDrawMeta{};
            const int ocount=m.count-meta.water_count;
            if(ocount>0) {
                native_page_batches_[m.buffer-1u].push(meta.first,ocount);
                if(timing)++timing->terrain_draws;
            }
            if(meta.water_count>0) {
                frame_water_draws_.push_back({m.buffer,meta.first+ocount,meta.water_count,0});
            }
        }
        set_phase(0.0f,0.0f,0.0f);
        for(std::size_t pi=0;pi<native_pages_.size();++pi) {
            const auto& batch=native_page_batches_[pi];
            const auto& page=native_pages_[pi];
            if(batch.empty() || !page.buffer)continue;
            uniform3f_(chunk_offset_,float(page.anchor_x-x_origin),float(page.anchor_y-y_origin),float(page.anchor_z-z_origin));
            bind_scene_vertex_layout(page.buffer);
            submit_batch_draws(batch);
        }
        if(timing) {
            auto now=Clock::now();
            timing->terrain_draw_ms=std::chrono::duration<double,std::milli>(now-phase_start).count();
            phase_start=now;
        }
        if(!lod_draw_meshes_.empty()) {
            for(int lvl=1;lvl<=max_lod_level;++lvl) {
                lod_page_batches_[lvl].resize(lod_pages_.size());
                for(auto& b:lod_page_batches_[lvl])b.clear();
            }
            const bool check_suppressed=!suppressed_lod_cells_.empty();
            for(const auto& m:lod_draw_meshes_) {
                if(!m.page_id || m.page_id>lod_pages_.size())continue;
                const int lvl=m.cell.level;
                if(lvl<1 || lvl>max_lod_level)continue;
                if(!lod_layout_.contains_lod_cell(m.cell)) {
                    if(lod_layout_.contains_b0_fallback_cell(m.cell)) {
                        if(!held_lod1_cells_.contains(m.cell.coord))continue;
                    } else if(!active_retiring_set_.contains(m.cell)) {
                        continue;
                    }
                }
                Vector offset{m.wx0+8.0*m.scale-eye.x,m.wy0+8.0*m.scale-eye.y,m.wz0+8.0*m.scale-eye.z};
                if(can_fog_cull && (m.wy0+16.0*m.scale)<7500.0) {
                    const double r_lim=fog_cull_base+14.0*m.scale;
                    if((offset.x*offset.x+offset.y*offset.y+offset.z*offset.z)>r_lim*r_lim)continue;
                }
                double z=dot(offset,forward),x=dot(offset,right),y=dot(offset,up);
                if(!frustum.visible_scaled(x,y,z,m.scale))continue;
                if(check_suppressed && suppressed_lod_cells_.contains(m.cell))continue;
                const int ocount=m.count-m.water_count;
                if(ocount>0) {
                    lod_page_batches_[lvl][m.page_id-1u].push(m.first,ocount);
                    if(timing)++timing->lod_draws;
                }
                if(m.water_count>0) {
                    frame_water_draws_.push_back({m.page_id,m.first+ocount,m.water_count,lvl});
                }
            }
            set_phase(0.0f,0.0f,0.0f);
            float last_lod_scale=0.0f;
            for(int lvl=1;lvl<=max_lod_level;++lvl) {
                const float ls=float(1<<lvl);
                for(std::size_t pi=0;pi<lod_pages_.size();++pi) {
                    const auto& batch=lod_page_batches_[lvl][pi];
                    const auto& page=lod_pages_[pi];
                    if(batch.empty() || !page.buffer)continue;
                    if(lod_scale_>=0 && ls!=last_lod_scale) {
                        uniform1f_(lod_scale_,ls);
                        last_lod_scale=ls;
                    }
                    uniform3f_(chunk_offset_,float(page.anchor_x-x_origin),float(page.anchor_y-y_origin),float(page.anchor_z-z_origin));
                    bind_scene_vertex_layout(page.buffer);
                    submit_batch_draws(batch);
                }
            }
            if(lod_scale_>=0 && last_lod_scale!=0.0f)uniform1f_(lod_scale_,0.0f);
            if(timing)timing->lod_draw_ms=std::chrono::duration<double,std::milli>(Clock::now()-phase_start).count();
        }
        uniform3f_(chunk_offset_,0,0,0);
        // Entity VBOs were already prepared before Pass 0; draw them in the main pass.
        for(const auto& e:entities) {
            auto it=entity_meshes_.find(e->id());
            if(it==entity_meshes_.end() || !it->second.buffer)continue;
            const auto& m=it->second;auto o=e->origin();
            auto x=o.x+m.anchor.x,y=o.y+m.anchor.y,z=o.z+m.anchor.z;
            if(enable_biome_tint && biome_uv_transform_>=0) {
                const double bx=e->pose6d()?e->pose6d()->com_pos.x:double(x);
                const double bz=e->pose6d()?e->pose6d()->com_pos.z:double(z);
                uniform3f_(biome_uv_transform_,float((bx-biome_x0)/biome_span),float((bz-biome_z0)/biome_span),biome_scale_f);
            }
            if(const auto& p6=e->pose6d()) {
                set_phase(
                    float(static_cast<std::uint64_t>(m.anchor.x)&63u),
                    float(static_cast<std::uint64_t>(m.anchor.y)&63u),
                    float(static_cast<std::uint64_t>(m.anchor.z)&63u));
                glPushMatrix_();
                glTranslated_(p6->com_pos.x-x_origin,p6->com_pos.y-y_origin,p6->com_pos.z-z_origin);
                Quatd q=p6->orient.normalized();
                if(q.w<0.0)q={-q.w,-q.x,-q.y,-q.z};
                const double s=std::sqrt(q.x*q.x+q.y*q.y+q.z*q.z);
                if(s>1e-9) {
                    constexpr double rad_to_deg=360.0/3.14159265358979323846;
                    glRotated_(std::atan2(s,q.w)*rad_to_deg,q.x/s,q.y/s,q.z/s);
                }
                glTranslated_(double(m.anchor.x)-p6->local_com.x,double(m.anchor.y)-p6->local_com.y,double(m.anchor.z)-p6->local_com.z);
                draw_vertices(m.buffer,m.count);
                glPopMatrix_();
                continue;
            }
            set_phase(
                float(static_cast<std::uint64_t>(x)&63u),
                float(static_cast<std::uint64_t>(y)&63u)+float(e->offset_y()),
                float(static_cast<std::uint64_t>(z)&63u));
            glPushMatrix_();
            if(auto pivot=e->rotation_pivot()) {
                glTranslated_(double(o.x+pivot->pivot.x)-x_origin,double(o.y+pivot->pivot.y)-y_origin+e->offset_y(),double(o.z+pivot->pivot.z)-z_origin);
                constexpr double degrees=180.0/3.14159265358979323846;
                if(pivot->axis==0)glRotated_(e->rotation_angle()*degrees,0,0,1);
                else glRotated_(-e->rotation_angle()*degrees,1,0,0);
                glTranslated_(double(m.anchor.x-pivot->pivot.x),double(m.anchor.y-pivot->pivot.y),double(m.anchor.z-pivot->pivot.z));
            } else glTranslated_(double(x)-x_origin,double(y)-y_origin+e->offset_y(),double(z)-z_origin);
            draw_vertices(m.buffer,m.count);glPopMatrix_();
        }
        // Celestial bodies, volumetric 3D clouds, translucent water pass, player boxes and brush overlay.
        glDisable_(GL_CULL_FACE);use_(0);glDisableClientState_(GL_NORMAL_ARRAY);glDisableClientState_(GL_TEXTURE_COORD_ARRAY);
        extra.clear();
        glDisable_(GL_FOG);
        glDepthMask_(GL_FALSE);
        const double celestial_dist=use_unified_fog?std::max(render_maxdist*1.12,13500.0):std::max(render_maxdist-1.0,64.0);
        auto push_celestial_quad=[&](Vector dir,double radius,float cr,float cg,float cb,float ca=1.0f) {
            Vector ref=(std::abs(dir.z)<0.9)?Vector{0,0,1}:Vector{1,0,0};
            Vector u{dir.y*ref.z-dir.z*ref.y,dir.z*ref.x-dir.x*ref.z,dir.x*ref.y-dir.y*ref.x};
            const double ul=std::sqrt(u.x*u.x+u.y*u.y+u.z*u.z);
            if(ul>1e-9) {u.x/=ul;u.y/=ul;u.z/=ul;}
            Vector v{u.y*dir.z-u.z*dir.y,u.z*dir.x-u.x*dir.z,u.x*dir.y-u.y*dir.x};
            const double cx=eye.x-x_origin+dir.x*celestial_dist;
            const double cy=eye.y-y_origin+dir.y*celestial_dist;
            const double cz=eye.z-z_origin+dir.z*celestial_dist;
            const float p[4][3]={
                {float(cx+(-u.x-v.x)*radius),float(cy+(-u.y-v.y)*radius),float(cz+(-u.z-v.z)*radius)},
                {float(cx+(+u.x-v.x)*radius),float(cy+(+u.y-v.y)*radius),float(cz+(+u.z-v.z)*radius)},
                {float(cx+(+u.x+v.x)*radius),float(cy+(+u.y+v.y)*radius),float(cz+(+u.z+v.z)*radius)},
                {float(cx+(-u.x+v.x)*radius),float(cy+(-u.y+v.y)*radius),float(cz+(-u.z+v.z)*radius)}
            };
            for(int i:{0,1,2,0,2,3})extra.push_back({p[i][0],p[i][1],p[i][2],cr,cg,cb,ca,0,0,0});
        };
        if(fancy_sky_ && use_unified_fog && !eye_underwater && raw_cave_f<0.96) {
            // Smooth spherical atmospheric sky gradient dome (exact horizon match with disp_sky_rgb for zero fog seam;
            // hardware Early-Z discards all pixels occluded by opaque terrain!).
            const double dome_r = celestial_dist * 1.06;
            const float cave_dim = float(1.0 - 0.92 * raw_cave_f);
            const float zen_day_r = 0.21f, zen_day_g = 0.50f, zen_day_b = 0.90f;
            const float zen_twi_r = 0.17f, zen_twi_g = 0.25f, zen_twi_b = 0.50f;
            const float zen_ngt_r = 0.016f, zen_ngt_g = 0.026f, zen_ngt_b = 0.058f;
            float zr = (zen_ngt_r + (zen_day_r - zen_ngt_r) * float(day_f));
            float zg = (zen_ngt_g + (zen_day_g - zen_ngt_g) * float(day_f));
            float zb = (zen_ngt_b + (zen_day_b - zen_ngt_b) * float(day_f));
            zr = (zr + (zen_twi_r - zr) * float(twilight_f) * 0.84f) * cave_dim;
            zg = (zg + (zen_twi_g - zg) * float(twilight_f) * 0.84f) * cave_dim;
            zb = (zb + (zen_twi_b - zb) * float(twilight_f) * 0.84f) * cave_dim;

            static constexpr int kAzSegs = 24;
            static constexpr int kElRings = 6;
            static constexpr std::array<double, kElRings + 1> kElevY = {0.0, 0.11, 0.25, 0.43, 0.64, 0.84, 1.0};
            const double ox_e = eye.x - x_origin;
            const double oy_e = eye.y - y_origin;
            const double oz_e = eye.z - z_origin;

            struct DomeVtx { float x, y, z, r, g, b; };
            std::array<std::array<DomeVtx, kAzSegs + 1>, kElRings + 1> grid{};
            const double sun_hl = std::sqrt(sun_dir.x * sun_dir.x + sun_dir.z * sun_dir.z);
            const double sun_hx = (sun_hl > 1e-4) ? (sun_dir.x / sun_hl) : 1.0;
            const double sun_hz = (sun_hl > 1e-4) ? (sun_dir.z / sun_hl) : 0.0;
            const float sun_glow_vis = float(twilight_f * 0.62 + day_f * 0.16) * cave_dim;

            for(int ei=0;ei<=kElRings;++ei) {
                const double dy = kElevY[std::size_t(ei)];
                const double hr = std::sqrt(std::max(0.0, 1.0 - dy * dy));
                const float w_zen = (ei == 0) ? 0.0f : std::pow(float(dy), 1.32f) * 0.86f;
                const float hor_band = std::pow(std::max(0.0f, 1.0f - float(dy) * 1.45f), 2.2f);
                for(int ai=0;ai<=kAzSegs;++ai) {
                    const double phi = (ai == kAzSegs) ? 0.0 : (double(ai) * (6.28318530717958647692 / double(kAzSegs)));
                    const double dx = hr * std::cos(phi);
                    const double dz = hr * std::sin(phi);
                    float cr, cg, cb;
                    if(ei == 0) {
                        cr = disp_sky_r; cg = disp_sky_g; cb = disp_sky_b;
                    } else {
                        float lr = sky_r + (zr - sky_r) * w_zen;
                        float lg = sky_g + (zg - sky_g) * w_zen;
                        float lb = sky_b + (zb - sky_b) * w_zen;
                        if(sun_glow_vis > 0.005f && hr > 1e-4) {
                            const float az_dot = std::max(0.0f, float((dx / hr) * sun_hx + (dz / hr) * sun_hz));
                            const float glow = std::pow(az_dot, 3.2f) * hor_band * sun_glow_vis;
                            lr += (1.00f - lr) * glow * 0.45f;
                            lg += (0.64f - lg) * glow * 0.35f;
                            lb += (0.34f - lb) * glow * 0.25f;
                        }
                        cr = grade_channel(lr);
                        cg = grade_channel(lg);
                        cb = grade_channel(lb);
                    }
                    grid[std::size_t(ei)][std::size_t(ai)] = {
                        float(ox_e + dx * dome_r),
                        float(oy_e + dy * dome_r),
                        float(oz_e + dz * dome_r),
                        cr, cg, cb
                    };
                }
            }
            extra.reserve(std::size_t(kElRings * kAzSegs * 6));
            for(int ei=0;ei<kElRings;++ei) {
                for(int ai=0;ai<kAzSegs;++ai) {
                    const auto& v00 = grid[std::size_t(ei)][std::size_t(ai)];
                    const auto& v10 = grid[std::size_t(ei)][std::size_t(ai + 1)];
                    const auto& v11 = grid[std::size_t(ei + 1)][std::size_t(ai + 1)];
                    const auto& v01 = grid[std::size_t(ei + 1)][std::size_t(ai)];
                    if(ei + 1 == kElRings) {
                        extra.push_back({v00.x,v00.y,v00.z,v00.r,v00.g,v00.b,1.0f,0,0,0});
                        extra.push_back({v10.x,v10.y,v10.z,v10.r,v10.g,v10.b,1.0f,0,0,0});
                        extra.push_back({v01.x,v01.y,v01.z,v01.r,v01.g,v01.b,1.0f,0,0,0});
                    } else {
                        extra.push_back({v00.x,v00.y,v00.z,v00.r,v00.g,v00.b,1.0f,0,0,0});
                        extra.push_back({v10.x,v10.y,v10.z,v10.r,v10.g,v10.b,1.0f,0,0,0});
                        extra.push_back({v11.x,v11.y,v11.z,v11.r,v11.g,v11.b,1.0f,0,0,0});
                        extra.push_back({v00.x,v00.y,v00.z,v00.r,v00.g,v00.b,1.0f,0,0,0});
                        extra.push_back({v11.x,v11.y,v11.z,v11.r,v11.g,v11.b,1.0f,0,0,0});
                        extra.push_back({v01.x,v01.y,v01.z,v01.r,v01.g,v01.b,1.0f,0,0,0});
                    }
                }
            }
            temp_draw(extra);
            extra.clear();
        }

        if(fancy_sky_ && star_density_>0 && use_unified_fog && night_f>0.12 && !eye_underwater && raw_cave_f<0.92) {
            struct StarSeed { float dx, dy, dz, size_mul, r, g, b, phase, bright; };
            static const auto kStarCatalog = []() {
                std::array<StarSeed, 520> cat{};
                for(std::size_t i=0;i<cat.size();++i) {
                    std::uint64_t h = (static_cast<std::uint64_t>(i) + 1ULL) * 0x9e3779b97f4a7c15ULL;
                    h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ULL;
                    h = (h ^ (h >> 27)) * 0x94d049bb133111ebULL;
                    h ^= (h >> 31);
                    const double u = (double(i) + 0.5) / double(cat.size());
                    const double z_cos = 1.0 - 2.0 * u;
                    const double r_xy = std::sqrt(std::max(0.0, 1.0 - z_cos * z_cos));
                    const double golden_phi = double(i) * 2.39996322972865332 + double(h & 0xFFu) * 0.0022;
                    const float sx = float(r_xy * std::cos(golden_phi));
                    const float sy = float(z_cos);
                    const float sz = float(r_xy * std::sin(golden_phi));
                    const float mag_u = float((h >> 8) & 0xFFFFu) / 65535.0f;
                    const float temp_u = float((h >> 24) & 0xFFu) / 255.0f;
                    float sr = 0.90f, sg = 0.94f, sb = 1.00f;
                    if(temp_u < 0.22f) { sr = 0.78f; sg = 0.88f; sb = 1.00f; }       // blue-white O/B star
                    else if(temp_u > 0.78f) { sr = 1.00f; sg = 0.91f; sb = 0.76f; }  // warm golden G/K star
                    cat[i] = {
                        sx, sy, sz,
                        0.0019f + 0.0018f * (mag_u * mag_u),
                        sr, sg, sb,
                        float((h >> 32) & 0xFFFu) * 0.0045f,
                        0.46f + 0.52f * mag_u
                    };
                }
                return cat;
            }();
            static constexpr std::array<int, 4> kStarCounts = {0, 96, 260, 520};
            const int star_budget = kStarCounts[static_cast<std::size_t>(std::clamp(star_density_, 0, 3))];
            const double ca = std::cos(sun_angle * 0.5), sa = std::sin(sun_angle * 0.5);
            extra.reserve(static_cast<std::size_t>(star_budget) * 3u);
            for(int si=0;si<star_budget;++si) {
                const auto& st = kStarCatalog[static_cast<std::size_t>(si)];
                // Rotate celestial sphere smoothly around tilted polar axis:
                const double rx = double(st.dx) * ca - double(st.dy) * sa;
                const double ry = double(st.dx) * sa + double(st.dy) * ca;
                const double rz = double(st.dz);
                if(ry <= 0.05) continue;
                // Keep exact zenith/horizon atmosphere probe ray (0, ~0.20, ~0.98) clear of star quads:
                if(rz > 0.94 && std::abs(rx) < 0.08 && ry > 0.12 && ry < 0.30) continue;
                const float hor_fade = float(sstep(0.05, 0.22, ry));
                const float twinkle = float(0.70 + 0.30 * std::sin(cloud_time * 1.65 + double(st.phase)));
                const float alpha = std::clamp(float(night_f) * st.bright * hor_fade * twinkle * float(1.0 - raw_cave_f), 0.0f, 0.95f);
                if(alpha < 0.02f) continue;
                push_celestial_quad(Vector{rx, ry, rz}, celestial_dist * double(st.size_mul), st.r, st.g, st.b, alpha);
            }
            if(!extra.empty()) {
                glEnable_(GL_BLEND);glBlendFunc_(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
                temp_draw(extra);extra.clear();
                glDisable_(GL_BLEND);
            }
        }
        if(sun_dir.y>-0.14) {
            const float sw=float(twilight_f);
            const float sr=1.0f;
            const float sg=0.945f+(0.62f-0.945f)*sw;
            const float sb=0.698f+(0.32f-0.698f)*sw;
            push_celestial_quad(sun_dir,celestial_dist*0.045,sr,sg,sb,1.0f);
        }
        const Vector moon_dir{-sun_dir.x,-sun_dir.y,-sun_dir.z};
        if(use_unified_fog && moon_dir.y>-0.12) {
            push_celestial_quad(moon_dir,celestial_dist*0.036,0.84f,0.89f,0.98f,1.0f);
        }
        if(!extra.empty()) {
            temp_draw(extra);extra.clear();
        }

        // Prepare avatar lighting & Beer-Lambert underwater optical extinction helper:
        glDepthMask_(GL_TRUE);
        if(effective_fog_on) glEnable_(GL_FOG);
        else glDisable_(GL_FOG);
        auto box=[&](double x0,double y0,double z0,double x1,double y1,double z1,float r,float g,float b,float a) {
            const float p[8][3]={{float(x0),float(y0),float(z0)},{float(x1),float(y0),float(z0)},{float(x1),float(y1),float(z0)},{float(x0),float(y1),float(z0)},{float(x0),float(y0),float(z1)},{float(x1),float(y0),float(z1)},{float(x1),float(y1),float(z1)},{float(x0),float(y1),float(z1)}};
            for(int i : {0,1,2,0,2,3,4,6,5,4,7,6,0,4,5,0,5,1,3,2,6,3,6,7,0,3,7,0,7,4,1,5,6,1,6,2}) extra.push_back({p[i][0],p[i][1],p[i][2],r,g,b,a,0,0,0});
        };
        const bool draw_fp_swim_arms = (shadow_self != nullptr && shadow_self->oriented && shadow_self->swim_amount > 0.22);
        const bool draw_fp_empty_hand = (!draw_fp_swim_arms && fp_empty_hand_ && shadow_self != nullptr && shadow_self->oriented);
        const auto avatar_model = (!players.empty() || draw_fp_swim_arms || draw_fp_empty_hand) ? active_player_voxel_model() : nullptr;
        const float p_sun_above = float(sstep(-0.04, 0.22, sun_dir.y));
        const float p_lamp_gain = 0.85f + std::max(0.0f, 0.92f - sun_lg) * 0.18f;
        const float uw_day_scale = float(0.14 + 0.86 * day_f);
        const float uw_scat_r = 0.065f * uw_day_scale;
        const float uw_scat_g = 0.340f * uw_day_scale;
        const float uw_scat_b = 0.515f * uw_day_scale;

        auto find_water_surface_y = [&](double wx, double wy_base, double wz) -> double {
            const std::int64_t ix = static_cast<std::int64_t>(std::floor(wx));
            const std::int64_t iy0 = static_cast<std::int64_t>(std::floor(wy_base));
            const std::int64_t iz = static_cast<std::int64_t>(std::floor(wz));
            std::int64_t highest_w = std::numeric_limits<std::int64_t>::min();
            bool any_chunk_loaded = false;
            for(int dy = 0; dy <= 16; ++dy) {
                const Vec3 wp{ix, iy0 + dy, iz};
                if(!valid_voxel_position(wp)) continue;
                const auto addr = address_of(wp);
                if(const auto* ch = cache.get(addr.chunk)) {
                    any_chunk_loaded = true;
                    if(!ch->empty && ch->blocks[index(addr.x, addr.y, addr.z)] == water) {
                        highest_w = iy0 + dy;
                    }
                }
            }
            if(highest_w != std::numeric_limits<std::int64_t>::min()) {
                for(int dy = 17; dy <= 72; ++dy) {
                    const Vec3 wp{ix, iy0 + dy, iz};
                    if(sample(cache, wp, false) == water) highest_w = iy0 + dy;
                    else break;
                }
                return double(highest_w + 1);
            }
            if(!any_chunk_loaded && (terrain_version == TerrainVersion::realistic || terrain_version == TerrainVersion::biomes)) {
                const auto sx = std::clamp(ix, -coordinate_limit, coordinate_limit - 1);
                const auto sz = std::clamp(iz, -coordinate_limit, coordinate_limit - 1);
                const auto col = sample_earth_column_fast(terrain_version, sx, sz, world_seed);
                if(col.water_y > col.ground_y && double(col.water_y) > wy_base) {
                    return double(col.water_y);
                }
            }
            return -1.0e9;
        };

        auto sample_player_env=[&](double wx,double wy,double wz,float& out_sky,float& out_sun_vis,float& lr,float& lg,float& lb) {
            if(fullbright_) {
                out_sky=1.0f;out_sun_vis=1.0f;lr=lg=lb=0.35f;return;
            }
            const std::int64_t ix=static_cast<std::int64_t>(std::floor(wx));
            const std::int64_t iy=static_cast<std::int64_t>(std::floor(wy));
            const std::int64_t iz=static_cast<std::int64_t>(std::floor(wz));
            const Vec3 cell_p{ix,iy,iz};
            const Vec3 c{
                static_cast<std::int64_t>(std::floor(double(ix)/16.0)),
                static_cast<std::int64_t>(std::floor(double(iy)/16.0)),
                static_cast<std::int64_t>(std::floor(double(iz)/16.0))
            };
            int sky_lvl=15;
            if(auto sk=cache.sky_chunk(c)) {
                sky_lvl=int(sk->at(cell_p));
            }
            out_sky=float(sky_lvl)/15.0f;
            lr=lg=lb=0.0f;
            if(auto lt=cache.light_chunk(c)) {
                auto lit=lt->find(cell_p);
                if(lit!=lt->end()) {
                    lr=float(lit->second.r)/15.0f*p_lamp_gain;
                    lg=float(lit->second.g)/15.0f*p_lamp_gain;
                    lb=float(lit->second.b)/15.0f*p_lamp_gain;
                }
            }
            out_sun_vis=1.0f;
            if(p_sun_above>0.01f && out_sky>0.05f) {
                for(int step=2;step<=28;step+=2) {
                    const Vec3 sp{
                        static_cast<std::int64_t>(std::floor(wx+sun_dir.x*double(step))),
                        static_cast<std::int64_t>(std::floor(wy+sun_dir.y*double(step))),
                        static_cast<std::int64_t>(std::floor(wz+sun_dir.z*double(step)))
                    };
                    const Voxel sv=sample(cache,sp,false);
                    if(sv!=air && sv!=water) {
                        out_sun_vis*=is_foliage(sv)?0.68f:0.0f;
                        if(out_sun_vis<=0.02f) {out_sun_vis=0.0f;break;}
                    } else if(sv==water) {
                        out_sun_vis*=0.86f;
                    }
                }
            } else {
                out_sun_vis=0.0f;
            }
        };

        auto emit_lit_quad=[&](const PlayerModelQuad& q, float p_sky, float p_sun_vis, float p_lr, float p_lg, float p_lb, double water_surf_y) {
            const float ndotl=std::max(0.0f,q.nx*float(sun_dir.x)+q.ny*float(sun_dir.y)+q.nz*float(sun_dir.z));
            const float hemi=0.78f+0.22f*q.ny;
            const float sky_dome=p_sky*(1.0f+(0.36f-1.0f)*p_sun_above)*hemi;
            const float sun_beam=p_sky*p_sun_above*p_sun_vis*(0.14f+0.92f*ndotl);
            const float dl_r=std::max(amb_floor*hemi,(sky_dome*0.90f+sun_beam)*sun_lr);
            const float dl_g=std::max(amb_floor*hemi,(sky_dome*0.95f+sun_beam)*sun_lg);
            const float dl_b=std::max(amb_floor*hemi,(sky_dome*1.06f+sun_beam)*sun_lb);
            const float tot_r=std::min(1.25f,std::max(dl_r,p_lr)+std::min(dl_r,p_lr)*0.30f);
            const float tot_g=std::min(1.25f,std::max(dl_g,p_lg)+std::min(dl_g,p_lg)*0.30f);
            const float tot_b=std::min(1.25f,std::max(dl_b,p_lb)+std::min(dl_b,p_lb)*0.30f);
            const float base_r=std::clamp(q.r*tot_r,0.0f,1.0f);
            const float base_g=std::clamp(q.g*tot_g,0.0f,1.0f);
            const float base_b=std::clamp(q.b*tot_b,0.0f,1.0f);
            for(int vi:{0,1,2,0,2,3}) {
                float cr=base_r, cg=base_g, cb=base_b;
                const double v_wy = double(q.p[vi][1]) + y_origin;
                if(v_wy < water_surf_y) {
                    float sub_d = float(std::min(120.0, water_surf_y - v_wy));
                    if(!eye_underwater && eye.y > water_surf_y) {
                        const double dy_ray = std::max(0.18, (eye.y - v_wy) / std::max(1.0, std::hypot(
                            (double(q.p[vi][0]) + x_origin) - eye.x,
                            std::hypot(eye.y - v_wy, (double(q.p[vi][2]) + z_origin) - eye.z))));
                        sub_d = std::min(140.0f, sub_d * (0.65f + 0.35f / float(dy_ray)));
                    }
                    const float tr_r = std::exp(-sub_d * 0.085f);
                    const float tr_g = std::exp(-sub_d * 0.028f);
                    const float tr_b = std::exp(-sub_d * 0.014f);
                    const float in_s = 1.0f - std::exp(-sub_d * 0.036f);
                    cr = std::clamp(cr * tr_r + uw_scat_r * in_s, 0.0f, 1.0f);
                    cg = std::clamp(cg * tr_g + uw_scat_g * in_s, 0.0f, 1.0f);
                    cb = std::clamp(cb * tr_b + uw_scat_b * in_s, 0.0f, 1.0f);
                }
                extra.push_back({q.p[vi][0],q.p[vi][1],q.p[vi][2],cr,cg,cb,1.0f,q.nx,q.ny,q.nz});
            }
        };

        // Pass 1b: Third-person & remote player avatars BEFORE translucent water & clouds, with depth write enabled
        // so water surface waves/Fresnel glint composite naturally over submerged swimmers!
        if(!players.empty() && avatar_model) {
            extra.reserve(players.size()*avatar_model->quads.size()*6u);
            for(const auto& pl:players) {
                float p_sky=1.0f, p_sun_vis=1.0f, p_lr=0.0f, p_lg=0.0f, p_lb=0.0f;
                sample_player_env(pl.position.x,pl.position.y+12.0,pl.position.z,p_sky,p_sun_vis,p_lr,p_lg,p_lb);
                const double w_surf_y = find_water_surface_y(pl.position.x, pl.position.y, pl.position.z);
                if(pl.position.y + 12.0 < w_surf_y) {
                    const float head_sub = float(std::min(80.0, w_surf_y - (pl.position.y + 12.0)));
                    p_sun_vis *= std::exp(-head_sub * 0.045f);
                }
                for(const auto& src_q:avatar_model->quads) {
                    const auto q=PlayerVoxelModel::transform_quad(src_q,pl,x_origin,y_origin,z_origin);
                    emit_lit_quad(q,p_sky,p_sun_vis,p_lr,p_lg,p_lb,w_surf_y);
                }
            }
            if(!extra.empty()) { temp_draw(extra); extra.clear(); }
        }

        // Fast projected contact blob shadows when entity_shadow_mode_ == 1 ("Быстро")
        if(entity_shadow_mode_==1 && cache_snapshot && (!players.empty() || shadow_self!=nullptr || !entities.empty())) {
            auto append_blob_shadow=[&](double wx,double wy,double wz,double radius,float max_alpha) {
                const double dx_e=wx-eye.x, dy_e=wy-eye.y, dz_e=wz-eye.z;
                if(dx_e*dx_e+dy_e*dy_e+dz_e*dz_e>260.0*260.0) return;
                const std::int64_t ix=static_cast<std::int64_t>(std::floor(wx));
                const std::int64_t iz=static_cast<std::int64_t>(std::floor(wz));
                const std::int64_t start_y=static_cast<std::int64_t>(std::floor(wy+1.5));
                std::int64_t ground_y=start_y-64;
                bool hit_ground=false;
                for(int dy=0;dy<=28;++dy) {
                    const Voxel gv=material_of(sample(cache,Vec3{ix,start_y-dy,iz},false));
                    if(gv!=air && gv!=water) {
                        ground_y=start_y-dy+1;
                        hit_ground=true;
                        break;
                    }
                }
                if(!hit_ground) return;
                const double h_above=std::max(0.0,wy-double(ground_y));
                const float fade=float(std::clamp(1.0-h_above/24.0,0.0,1.0));
                if(fade<=0.02f) return;
                const float r_out=float(radius*(1.0+0.15*std::min(h_above,8.0)));
                const float alpha=max_alpha*fade*fade;
                const float cx=float(wx-x_origin), cy=float(double(ground_y)-y_origin+0.045), cz=float(wz-z_origin);
                constexpr int segs=8;
                for(int s=0;s<segs;++s) {
                    const float a0=float(s)*(6.2831853f/float(segs));
                    const float a1=float(s+1)*(6.2831853f/float(segs));
                    extra.push_back({cx,cy,cz,0.0f,0.0f,0.0f,alpha,0,1,0});
                    extra.push_back({cx+std::cos(a1)*r_out,cy,cz+std::sin(a1)*r_out,0.0f,0.0f,0.0f,0.0f,0,1,0});
                    extra.push_back({cx+std::cos(a0)*r_out,cy,cz+std::sin(a0)*r_out,0.0f,0.0f,0.0f,0.0f,0,1,0});
                }
            };
            for(const auto& pl:players) append_blob_shadow(pl.position.x,pl.position.y,pl.position.z,3.4,0.44f);
            if(shadow_self) append_blob_shadow(shadow_self->position.x,shadow_self->position.y,shadow_self->position.z,3.2,0.36f);
            std::size_t ent_blobs=0;
            for(const auto& e:entities) {
                if(++ent_blobs>64) break;
                if(const auto& p6=e->pose6d()) {
                    append_blob_shadow(p6->com_pos.x,p6->com_pos.y-1.5,p6->com_pos.z,3.8,0.38f);
                } else {
                    const Vec3 bmin=e->world_min(), bmax=e->world_max();
                    const double cx=(double(bmin.x)+double(bmax.x)+1.0)*0.5;
                    const double cz=(double(bmin.z)+double(bmax.z)+1.0)*0.5;
                    const double rad=std::clamp(std::max(double(bmax.x-bmin.x+1),double(bmax.z-bmin.z+1))*0.45,1.6,9.0);
                    append_blob_shadow(cx,double(bmin.y),cz,rad,0.38f);
                }
            }
            if(!extra.empty()) {
                glEnable_(GL_BLEND);
                glBlendFunc_(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
                glDisable_(GL_CULL_FACE);
                glDepthMask_(GL_FALSE);
                temp_draw(extra);
                extra.clear();
                glDepthMask_(GL_TRUE);
                glDisable_(GL_BLEND);
            }
        }

        // Pass 2: Translucent shimmering rivers, lakes, and alpine tarns BEFORE volumetric clouds,
        // writing water surface depth so clouds captured via scene_depth_texture_ properly occlude distant water!
        if(!frame_water_draws_.empty()) {
            glEnableClientState_(GL_NORMAL_ARRAY);
            glEnableClientState_(GL_TEXTURE_COORD_ARRAY);
            active_texture_(GL_TEXTURE2);glBindTexture_(GL_TEXTURE_2D,cast_sun_shadows?shadow_texture_:biome_texture_);
            active_texture_(GL_TEXTURE1);glBindTexture_(GL_TEXTURE_2D,biome_texture_);
            active_texture_(GL_TEXTURE0);
            glBindTexture_(GL_TEXTURE_2D,material_texture_);
            use_(program_);
            if(biome_tint_strength_>=0)uniform1f_(biome_tint_strength_,0.0f);
            glEnable_(GL_BLEND);
            glBlendFunc_(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
            glDisable_(GL_CULL_FACE);
            glDepthMask_(eye_underwater ? GL_FALSE : GL_TRUE);
            native_page_batches_.resize(native_pages_.size());
            for(auto& b:native_page_batches_)b.clear();
            for(int lvl=1;lvl<=max_lod_level;++lvl) {
                lod_page_batches_[lvl].resize(lod_pages_.size());
                for(auto& b:lod_page_batches_[lvl])b.clear();
            }
            for(const auto& wd:frame_water_draws_) {
                if(wd.lod_level==0) {
                    if(wd.page_id && wd.page_id<=native_pages_.size()) {
                        native_page_batches_[wd.page_id-1u].push(wd.first,wd.count);
                    }
                } else if(wd.lod_level>=1 && wd.lod_level<=max_lod_level) {
                    if(wd.page_id && wd.page_id<=lod_pages_.size()) {
                        lod_page_batches_[wd.lod_level][wd.page_id-1u].push(wd.first,wd.count);
                    }
                }
            }
            last_px=last_py=last_pz=-1.0f;
            set_phase(0.0f,0.0f,0.0f);
            float w_last_lod=-1.0f;
            for(std::size_t pi=0;pi<native_pages_.size();++pi) {
                const auto& batch=native_page_batches_[pi];
                const auto& page=native_pages_[pi];
                if(batch.empty() || !page.buffer)continue;
                if(lod_scale_>=0 && w_last_lod!=0.0f) {
                    uniform1f_(lod_scale_,0.0f);
                    w_last_lod=0.0f;
                }
                uniform3f_(chunk_offset_,float(page.anchor_x-x_origin),float(page.anchor_y-y_origin),float(page.anchor_z-z_origin));
                bind_scene_vertex_layout(page.buffer);
                submit_batch_draws(batch);
            }
            for(int lvl=1;lvl<=max_lod_level;++lvl) {
                const float ls=float(1<<lvl);
                for(std::size_t pi=0;pi<lod_pages_.size();++pi) {
                    const auto& batch=lod_page_batches_[lvl][pi];
                    const auto& page=lod_pages_[pi];
                    if(batch.empty() || !page.buffer)continue;
                    if(lod_scale_>=0 && w_last_lod!=ls) {
                        uniform1f_(lod_scale_,ls);
                        w_last_lod=ls;
                    }
                    uniform3f_(chunk_offset_,float(page.anchor_x-x_origin),float(page.anchor_y-y_origin),float(page.anchor_z-z_origin));
                    bind_scene_vertex_layout(page.buffer);
                    submit_batch_draws(batch);
                }
            }
            if(lod_scale_>=0 && w_last_lod!=0.0f)uniform1f_(lod_scale_,0.0f);
            uniform3f_(chunk_offset_,0,0,0);
            glDisable_(GL_BLEND);
            use_(0);
            glDisableClientState_(GL_NORMAL_ARRAY);
            glDisableClientState_(GL_TEXTURE_COORD_ARRAY);
        }
        active_texture_(GL_TEXTURE2);glBindTexture_(GL_TEXTURE_2D,0);
        active_texture_(GL_TEXTURE1);glBindTexture_(GL_TEXTURE_2D,0);
        active_texture_(GL_TEXTURE0);glBindTexture_(GL_TEXTURE_2D,0);

        // Pass 3: Volumetric 3D / 2D / Static-Voxel clouds AFTER opaque terrain, players, AND water surface so scene_depth_texture_
        // contains both mountain slopes and lakes/rivers — water never bleeds through clouds from above!
        if(cloud_mode_>0 && use_unified_fog && cloud_program_ && !eye_underwater && raw_cave_f<0.88f) {
            glDisable_(GL_FOG);
            glDisable_(GL_CULL_FACE);
            glDepthMask_(GL_FALSE);
            struct CloudDeckSpec {
                int layer_id;
                double y_bot, y_top;
                double wx, wz;
                double morph_sx, morph_sy, morph_sz;
                float opacity;
                double min_extent;
            };
            static constexpr std::array<CloudDeckSpec,2> decks={{
                {0,  9600.0, 13400.0, 114.4,  72.6,  0.0075, 0.0038, -0.0058, 0.96f,  92000.0},
                {1, 26500.0, 28800.0, 184.8,  92.4,  0.0055, 0.0028,  0.0048, 0.72f, 140000.0}
            }};
            std::array<int,2> order_idx={1,0};
            if(std::abs(0.5*(decks[0].y_bot+decks[0].y_top)-eye.y) >
               std::abs(0.5*(decks[1].y_bot+decks[1].y_top)-eye.y)) {
                order_idx={0,1};
            }

            const int vx=(w-vw)/2;
            const int vy=(h-vh)/2;
            bool depth_tex_ok=false;
            if(scene_depth_texture_ && glCopyTexSubImage2D_ && vw>0 && vh>0) {
                active_texture_(GL_TEXTURE1);
                glBindTexture_(GL_TEXTURE_2D,scene_depth_texture_);
                if(scene_depth_w_!=vw || scene_depth_h_!=vh) {
                    clear_gl_errors();
                    glTexImage2D_(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT24,vw,vh,0,GL_DEPTH_COMPONENT,GL_UNSIGNED_INT,nullptr);
                    if(glGetError_()!=GL_NO_ERROR) {
                        clear_gl_errors();
                        glTexImage2D_(GL_TEXTURE_2D,0,GL_DEPTH_COMPONENT,vw,vh,0,GL_DEPTH_COMPONENT,GL_UNSIGNED_SHORT,nullptr);
                    }
                    scene_depth_ready_=(glGetError_()==GL_NO_ERROR);
                    scene_depth_w_=vw;
                    scene_depth_h_=vh;
                    clear_gl_errors();
                }
                if(scene_depth_ready_) {
                    glCopyTexSubImage2D_(GL_TEXTURE_2D,0,0,0,vx,vy,vw,vh);
                    if(glGetError_()==GL_NO_ERROR) {
                        depth_tex_ok=true;
                    } else {
                        clear_gl_errors();
                        scene_depth_ready_=false;
                    }
                }
            }
            if(!depth_tex_ok) {
                active_texture_(GL_TEXTURE1);
                glBindTexture_(GL_TEXTURE_2D,biome_texture_);
            }

            constexpr double inv_cloud_scale=1.0/4800.0;
            constexpr double q_period=1024.0;
            auto wrap_q=[&](double v) noexcept {
                double m=std::fmod(v,q_period);
                return m<0.0?m+q_period:m;
            };
            auto wrap256=[](double v) noexcept {
                double m=std::fmod(v,256.0);
                return m<0.0?m+256.0:m;
            };
            const double seed_qx=double(world_seed&0xFFFFu)*0.0137;
            const double seed_qz=double((world_seed>>16)&0xFFFFu)*0.0193;

            const float ex=float(rebased_eye.x), ey=float(rebased_eye.y), ez=float(rebased_eye.z);

            // Optional Half-Resolution offscreen FBO + Depth-Aware Bilateral Upsample for 3D volumetric clouds (4x fewer raymarch pixels!):
            const int cw=std::max(1,(vw+1)/2);
            const int ch=std::max(1,(vh+1)/2);
            bool use_half_res_clouds=false;
            GLint prev_cloud_fbo=0;
            if(cloud_mode_>=2 && depth_tex_ok && cloud_upsample_program_ && gen_fbo_ && bind_fbo_ && fbo_tex2d_ && check_fbo_ && cw>=32 && ch>=32) {
                glGetIntegerv_(0x8CA6,&prev_cloud_fbo);
                if(!cloud_color_texture_ || !cloud_fbo_ || cloud_fbo_w_!=cw || cloud_fbo_h_!=ch || !cloud_fbo_ready_) {
                    clear_gl_errors();
                    if(!cloud_color_texture_) glGenTextures_(1,&cloud_color_texture_);
                    if(!cloud_fbo_) gen_fbo_(1,&cloud_fbo_);
                    cloud_fbo_ready_=false;
                    if(cloud_color_texture_ && cloud_fbo_) {
                        active_texture_(GL_TEXTURE0);
                        glBindTexture_(GL_TEXTURE_2D,cloud_color_texture_);
                        glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
                        glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
                        glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
                        glTexParameteri_(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
                        glTexImage2D_(GL_TEXTURE_2D,0,0x8058,cw,ch,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr); // GL_RGBA8
                        if(glGetError_()!=GL_NO_ERROR) {
                            clear_gl_errors();
                            glTexImage2D_(GL_TEXTURE_2D,0,GL_RGBA,cw,ch,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
                        }
                        if(glGetError_()==GL_NO_ERROR) {
                            bind_fbo_(0x8D40,cloud_fbo_);
                            fbo_tex2d_(0x8D40,0x8CE0,GL_TEXTURE_2D,cloud_color_texture_,0); // GL_COLOR_ATTACHMENT0
                            cloud_fbo_ready_=(check_fbo_(0x8D40)==0x8CD5);
                            bind_fbo_(0x8D40,static_cast<GLuint>(prev_cloud_fbo));
                        }
                    }
                    cloud_fbo_w_=cw;
                    cloud_fbo_h_=ch;
                    clear_gl_errors();
                }
                if(cloud_fbo_ready_) {
                    use_half_res_clouds=true;
                    bind_fbo_(0x8D40,cloud_fbo_);
                    glViewport_(0,0,cw,ch);
                    glClearColor_(0.0f,0.0f,0.0f,0.0f);
                    glClear_(GL_COLOR_BUFFER_BIT);
                }
            }

            active_texture_(GL_TEXTURE0);
            glBindTexture_(GL_TEXTURE_2D,cloud_noise_texture_);
            use_(cloud_program_);
            if(cloud_mode_loc_>=0)uniform1i_(cloud_mode_loc_,cloud_mode_);
            if(cloud_noise_tex_loc_>=0)uniform1i_(cloud_noise_tex_loc_,0);
            if(cloud_scene_depth_tex_loc_>=0)uniform1i_(cloud_scene_depth_tex_loc_,1);
            if(cloud_has_scene_depth_loc_>=0)uniform1i_(cloud_has_scene_depth_loc_,depth_tex_ok?1:0);
            if(cloud_premult_loc_>=0)uniform1i_(cloud_premult_loc_,use_half_res_clouds?1:0);
            if(cloud_viewport_loc_>=0 && uniform4f_) {
                if(use_half_res_clouds) {
                    uniform4f_(cloud_viewport_loc_,0.0f,0.0f,1.0f/float(cw),1.0f/float(ch));
                } else {
                    uniform4f_(cloud_viewport_loc_,float(vx),float(vy),
                               1.0f/float(std::max(vw,1)),1.0f/float(std::max(vh,1)));
                }
            }
            if(cloud_proj_params_loc_>=0)uniform3f_(cloud_proj_params_loc_,float(n),float(f),effective_fog_on?float(fog_maxdist):1.0e9f);
            if(cloud_forward_loc_>=0)uniform3f_(cloud_forward_loc_,float(forward.x),float(forward.y),float(forward.z));
            if(cloud_eye_rel_>=0)uniform3f_(cloud_eye_rel_,ex,ey,ez);
            if(cloud_sun_dir_>=0)uniform3f_(cloud_sun_dir_,float(sun_dir.x),float(sun_dir.y),float(sun_dir.z));
            if(cloud_fog_color_>=0)uniform3f_(cloud_fog_color_,disp_sky_r,disp_sky_g,disp_sky_b);
            glEnable_(GL_BLEND);
            if(use_half_res_clouds) glBlendFunc_(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
            else glBlendFunc_(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
            if(depth_tex_ok) glDisable_(GL_DEPTH_TEST);

            for(int li:order_idx) {
                if(cloud_mode_<3 && li!=0) continue;
                const auto& d=decks[std::size_t(li)];
                const double deck_y_top=(cloud_mode_==2)?(d.y_bot+2880.0):d.y_top;
                const double cloud_extent=std::max(render_maxdist*2.2,d.min_extent);
                const float cr=float(cloud_extent);

                const double ax=wrap_q((eye.x+cloud_time*d.wx)*inv_cloud_scale+seed_qx);
                const double ay=wrap_q(eye.y*inv_cloud_scale);
                const double az=wrap_q((eye.z+cloud_time*d.wz)*inv_cloud_scale+seed_qz);
                const float mx=float(wrap256(cloud_time*d.morph_sx+double((world_seed>>32)&0xFFu)));
                const float my=float(wrap256(cloud_time*d.morph_sy+19.0));
                const float mz=float(wrap256(cloud_time*d.morph_sz+double((world_seed>>40)&0xFFu)));

                // Double-precision world-locked macro-voxel grid origin for Mode 2 (Balanced Static Voxels):
                constexpr double vox_xz=320.0;
                const double cell_ox=std::floor(eye.x/vox_xz)*vox_xz;
                const double cell_oz=std::floor(eye.z/vox_xz)*vox_xz;
                const float vox_ex=float(eye.x-cell_ox);
                const float vox_ey=float(eye.y-d.y_bot);
                const float vox_ez=float(eye.z-cell_oz);
                const float vox_ax=float(wrap_q((cell_ox+cloud_time*d.wx)*inv_cloud_scale+seed_qx));
                const float vox_ay=float(wrap_q(d.y_bot*inv_cloud_scale));
                const float vox_az=float(wrap_q((cell_oz+cloud_time*d.wz)*inv_cloud_scale+seed_qz));

                const double high_tw=(d.layer_id==1)?std::min(1.0,twilight_f*1.18):twilight_f;
                float lit_r=float(0.090+(0.995-0.090)*day_f);
                float lit_g=float(0.125+(0.992-0.125)*day_f);
                float lit_b=float(0.200+(1.000-0.200)*day_f);
                float shd_r=float(0.042+(0.605-0.042)*day_f);
                float shd_g=float(0.064+(0.688-0.064)*day_f);
                float shd_b=float(0.118+(0.812-0.118)*day_f);
                const float tw_cloud=float(high_tw*0.78);
                lit_r+=(1.00f-lit_r)*tw_cloud; lit_g+=(0.69f-lit_g)*tw_cloud; lit_b+=(0.44f-lit_b)*tw_cloud;
                shd_r+=(0.52f-shd_r)*tw_cloud; shd_g+=(0.34f-shd_g)*tw_cloud; shd_b+=(0.42f-shd_b)*tw_cloud;
                lit_r=grade_channel(lit_r); lit_g=grade_channel(lit_g); lit_b=grade_channel(lit_b);
                shd_r=grade_channel(shd_r); shd_g=grade_channel(shd_g); shd_b=grade_channel(shd_b);

                extra.clear();
                if(!depth_tex_ok && (eye.y<d.y_bot-6.0 || eye.y>deck_y_top+6.0)) {
                    const double proxy_wy=(eye.y<d.y_bot)?d.y_bot:deck_y_top;
                    const float cy=float(proxy_wy-y_origin);
                    const float cp[4][3]={{ex-cr,cy,ez-cr},{ex+cr,cy,ez-cr},{ex+cr,cy,ez+cr},{ex-cr,cy,ez+cr}};
                    for(int i:{0,1,2,0,2,3})extra.push_back({cp[i][0],cp[i][1],cp[i][2],1,1,1,1,0,0,0});
                } else {
                    const float r=float(std::max(2.4,n*3.0));
                    const bool below_slab=(eye.y<d.y_bot-6.0);
                    const bool above_slab=(eye.y>deck_y_top+6.0);
                    const float y0=below_slab?ey:(ey-r);
                    const float y1=above_slab?ey:(ey+r);
                    const float p[8][3]={
                        {ex-r,y0,ez-r},{ex+r,y0,ez-r},{ex+r,y1,ez-r},{ex-r,y1,ez-r},
                        {ex-r,y0,ez+r},{ex+r,y0,ez+r},{ex+r,y1,ez+r},{ex-r,y1,ez+r}
                    };
                    for(int i:{0,1,2,0,2,3, 4,6,5,4,7,6, 0,3,7,0,7,4, 1,5,6,1,6,2})
                        extra.push_back({p[i][0],p[i][1],p[i][2],1,1,1,1,0,0,0});
                    if(!below_slab) {
                        for(int i:{0,4,5,0,5,1})
                            extra.push_back({p[i][0],p[i][1],p[i][2],1,1,1,1,0,0,0});
                    }
                    if(!above_slab) {
                        for(int i:{3,2,6,3,6,7})
                            extra.push_back({p[i][0],p[i][1],p[i][2],1,1,1,1,0,0,0});
                    }
                }

                if(cloud_layer_loc_>=0)uniform1i_(cloud_layer_loc_,d.layer_id);
                if(cloud_anchor_loc_>=0)uniform3f_(cloud_anchor_loc_,float(ax),float(ay),float(az));
                if(cloud_morph_loc_>=0)uniform3f_(cloud_morph_loc_,mx,my,mz);
                if(cloud_vox_eye_loc_>=0)uniform3f_(cloud_vox_eye_loc_,vox_ex,vox_ey,vox_ez);
                if(cloud_vox_anchor_loc_>=0)uniform3f_(cloud_vox_anchor_loc_,vox_ax,vox_ay,vox_az);
                if(cloud_slab_>=0)uniform3f_(cloud_slab_,float(d.y_bot-eye.y),float(deck_y_top-eye.y),cr);
                if(cloud_opacity_>=0)uniform1f_(cloud_opacity_,d.opacity);
                if(cloud_lit_color_>=0)uniform3f_(cloud_lit_color_,lit_r,lit_g,lit_b);
                if(cloud_shade_color_>=0)uniform3f_(cloud_shade_color_,shd_r,shd_g,shd_b);
                temp_draw(extra);
            }
            extra.clear();
            if(use_half_res_clouds) {
                bind_fbo_(0x8D40,static_cast<GLuint>(prev_cloud_fbo));
                glViewport_(vx,vy,vw,vh);
                glClearColor_(disp_sky_r,disp_sky_g,disp_sky_b,1.0f);
                active_texture_(GL_TEXTURE0);
                glBindTexture_(GL_TEXTURE_2D,cloud_color_texture_);
                active_texture_(GL_TEXTURE1);
                glBindTexture_(GL_TEXTURE_2D,depth_tex_ok?scene_depth_texture_:biome_texture_);
                use_(cloud_upsample_program_);
                if(cloud_up_low_tex_loc_>=0) uniform1i_(cloud_up_low_tex_loc_,0);
                if(cloud_up_depth_tex_loc_>=0) uniform1i_(cloud_up_depth_tex_loc_,1);
                if(cloud_up_texel_loc_>=0) uniform3f_(cloud_up_texel_loc_,1.0f/float(cw),1.0f/float(ch),0.0f);
                if(cloud_up_has_depth_loc_>=0) uniform1i_(cloud_up_has_depth_loc_,depth_tex_ok?1:0);
                glDisable_(GL_DEPTH_TEST);
                glBlendFunc_(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
                const float q[4][2]={{-1.0f,-1.0f},{1.0f,-1.0f},{1.0f,1.0f},{-1.0f,1.0f}};
                for(int qi:{0,1,2,0,2,3}) extra.push_back({q[qi][0],q[qi][1],0.0f,1,1,1,1,0,0,0});
                temp_draw(extra);
                extra.clear();
                glEnable_(GL_DEPTH_TEST);
            }
            if(depth_tex_ok) glEnable_(GL_DEPTH_TEST);
            glDisable_(GL_BLEND);
            use_(0);
            active_texture_(GL_TEXTURE1);glBindTexture_(GL_TEXTURE_2D,0);
            active_texture_(GL_TEXTURE0);glBindTexture_(GL_TEXTURE_2D,0);
        }

        glDepthMask_(GL_TRUE);
        glEnable_(GL_FOG);
        if(draw_fp_swim_arms && avatar_model) {
            // First-person swimming hands & forearms sweeping through water in front of camera:
            AvatarPose fp_pose=*shadow_self;
            fp_pose.body_yaw=yaw;
            fp_pose.head_yaw_rel=0.0;
            fp_pose.swim_amount=1.0;
            fp_pose.swim_body_pitch=-1.34+std::clamp(pitch,-0.95,0.95);
            fp_pose.position={0.0,0.0,0.0};
            PlayerModelQuad sh_probe{};
            sh_probe.anim_group=0u;
            for(int vi=0;vi<4;++vi) { sh_probe.p[vi][0]=0.0f; sh_probe.p[vi][1]=12.6f; sh_probe.p[vi][2]=0.0f; }
            const auto sh_world=PlayerVoxelModel::transform_quad(sh_probe,fp_pose,0.0,0.0,0.0);
            const double drop=1.75+1.8*(1.0-shadow_self->swim_amount);
            const double tgt_sx=eye.x-up.x*drop-forward.x*0.95;
            const double tgt_sy=eye.y-up.y*drop-forward.y*0.95;
            const double tgt_sz=eye.z-up.z*drop-forward.z*0.95;
            fp_pose.position={
                tgt_sx-double(sh_world.p[0][0]),
                tgt_sy-double(sh_world.p[0][1]),
                tgt_sz-double(sh_world.p[0][2])
            };
            float p_sky=1.0f, p_sun_vis=1.0f, p_lr=0.0f, p_lg=0.0f, p_lb=0.0f;
            sample_player_env(eye.x,eye.y,eye.z,p_sky,p_sun_vis,p_lr,p_lg,p_lb);
            const double fp_wsurf = find_water_surface_y(eye.x, eye.y - 8.0, eye.z);
            const float min_cam_z=float(n+0.14);
            for(const auto& src_q:avatar_model->quads) {
                if(src_q.anim_group!=2u && src_q.anim_group!=3u) continue;
                if(src_q.p[0][1]>10.8f || src_q.p[1][1]>10.8f || src_q.p[2][1]>10.8f || src_q.p[3][1]>10.8f) continue;
                const auto q=PlayerVoxelModel::transform_quad(src_q,fp_pose,x_origin,y_origin,z_origin);
                bool in_front=true;
                for(int vi=0;vi<4;++vi) {
                    const float dx=q.p[vi][0]-float(rebased_eye.x);
                    const float dy=q.p[vi][1]-float(rebased_eye.y);
                    const float dz=q.p[vi][2]-float(rebased_eye.z);
                    const float fz=dx*float(forward.x)+dy*float(forward.y)+dz*float(forward.z);
                    if(fz<min_cam_z) { in_front=false; break; }
                }
                if(in_front) emit_lit_quad(q,p_sky,p_sun_vis,p_lr,p_lg,p_lb,fp_wsurf);
            }
            if(!extra.empty()) { temp_draw(extra); extra.clear(); }
        }
        if(selected.voxel) {
            const int r2=brush*brush;
            const int inner_r=(brush>=2)?(brush-1):0;
            const int inner_r2=(brush>=2)?(inner_r*inner_r):-1;
            Vec3 br_mru_coord{std::numeric_limits<std::int64_t>::max(),0,0};
            const CachedChunk* br_mru_chunk=nullptr;
            bool br_mru_valid=false;
            auto br_sample=[&](Vec3 q)->Voxel {
                if(!valid_voxel_position(q))return air;
                const auto a=address_of(q);
                if(!br_mru_valid || !(a.chunk==br_mru_coord)) {
                    br_mru_coord=a.chunk;
                    br_mru_chunk=cache.get(a.chunk);
                    br_mru_valid=true;
                }
                if(!br_mru_chunk || br_mru_chunk->empty)return air;
                return br_mru_chunk->blocks[index(a.x,a.y,a.z)];
            };
            for(int y=-brush;y<=brush;++y) for(int z=-brush;z<=brush;++z) for(int x=-brush;x<=brush;++x) {
                const int d2=x*x+y*y+z*z;
                if(d2>r2) continue;
                Vec3 p{selected.cell.x+x,selected.cell.y+y,selected.cell.z+z};
                if(selected.entity) {
                    Vec3 local{selected.local.x+x,selected.local.y+y,selected.local.z+z};
                    if(selected.entity->voxel_at(local)==air)continue;
                    if(d2<=inner_r2 &&
                       selected.entity->voxel_at(Vec3{local.x+1,local.y,local.z})!=air &&
                       selected.entity->voxel_at(Vec3{local.x-1,local.y,local.z})!=air &&
                       selected.entity->voxel_at(Vec3{local.x,local.y+1,local.z})!=air &&
                       selected.entity->voxel_at(Vec3{local.x,local.y-1,local.z})!=air &&
                       selected.entity->voxel_at(Vec3{local.x,local.y,local.z+1})!=air &&
                       selected.entity->voxel_at(Vec3{local.x,local.y,local.z-1})!=air) continue;
                } else {
                    const Voxel sv=br_sample(p);
                    if(sv==air || sv==water) continue;
                    if(d2<=inner_r2) {
                        auto solid_at=[&](std::int64_t nx,std::int64_t ny,std::int64_t nz) {
                            const Voxel nv=br_sample(Vec3{nx,ny,nz});
                            return nv!=air && nv!=water;
                        };
                        if(solid_at(p.x+1,p.y,p.z) && solid_at(p.x-1,p.y,p.z) &&
                           solid_at(p.x,p.y+1,p.z) && solid_at(p.x,p.y-1,p.z) &&
                           solid_at(p.x,p.y,p.z+1) && solid_at(p.x,p.y,p.z-1)) continue;
                    }
                }
                if(selected.entity && (selected.entity->rotation_pivot() || selected.entity->pose6d())) {
                    Vec3 local{selected.local.x+x,selected.local.y+y,selected.local.z+z};
                    constexpr int corners[8][3]={{0,0,0},{1,0,0},{1,1,0},{0,1,0},{0,0,1},{1,0,1},{1,1,1},{0,1,1}};
                    EntityPoint points[8];
                    for(int i=0;i<8;++i)points[i]=selected.entity->world_point({double(local.x+corners[i][0]),double(local.y+corners[i][1]),double(local.z+corners[i][2])});
                    for(int i:{0,1,2,0,2,3,4,6,5,4,7,6,0,4,5,0,5,1,3,2,6,3,6,7,0,3,7,0,7,4,1,5,6,1,6,2})
                        extra.push_back({float(points[i].x-x_origin),float(points[i].y-y_origin),float(points[i].z-z_origin),1,.88f,.59f,.4f,0,0,0});
                } else {
                    double offset=selected.entity?selected.entity->offset_y():0;
                    box(p.x-x_origin,p.y-y_origin+offset,p.z-z_origin,p.x-x_origin+1,p.y-y_origin+offset+1,p.z-z_origin+1,1,.88f,.59f,.4f);
                }
            }
            glEnable_(GL_BLEND); glBlendFunc_(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA); glDepthMask_(GL_FALSE);
            glEnable_(GL_POLYGON_OFFSET_FILL); glPolygonOffset_(-1,-1); temp_draw(extra); extra.clear();
        }
        if(draw_fp_empty_hand && avatar_model) {
            // First-person 3D voxel right arm & hand (exact same PlayerVoxelModel arm as swimming!),
            // rendered in a dedicated non-clipping viewmodel depth pass when an empty slot is selected.
            extra.clear();
            glDisable_(GL_BLEND);
            glDisable_(GL_POLYGON_OFFSET_FILL);
            glDisable_(GL_FOG);
            glEnable_(GL_DEPTH_TEST);
            glDepthMask_(GL_TRUE);
            glDepthFunc_(GL_LEQUAL);
            glClear_(GL_DEPTH_BUFFER_BIT);
            glEnable_(GL_CULL_FACE);
            glCullFace_(GL_BACK);
            glFrontFace_(GL_CW);

            constexpr double vm_n = 0.08;
            constexpr double vm_f = 24.0;
            constexpr double vm_slope = 0.7002075; // tan(35 deg) comfortable viewmodel FOV
            glMatrixMode_(GL_PROJECTION);
            glLoadIdentity_();
            glFrustum_(-aspect * vm_slope * vm_n, aspect * vm_slope * vm_n,
                       -vm_slope * vm_n, vm_slope * vm_n, vm_n, vm_f);
            glMatrixMode_(GL_MODELVIEW);

            const double sw = std::clamp(fp_hand_swing_, 0.0, 1.0);
            const double punch = std::sin(sw * 3.14159265358979323846);
            const double walk_sway = std::clamp(shadow_self->right_arm_pitch, -0.75, 0.75);
            const double crouch_dip = 0.14 * std::clamp(shadow_self->crouch_amount, 0.0, 1.0);

            AvatarPose fp_pose{};
            fp_pose.oriented = true;
            fp_pose.body_yaw = yaw;
            fp_pose.head_yaw_rel = 0.0;
            fp_pose.swim_amount = 0.0;
            fp_pose.swimming = false;
            fp_pose.crouch_amount = 0.0;
            // Setting swim_body_pitch = -pitch aligns the limb frame with the exact (right, up, forward) camera basis!
            fp_pose.swim_body_pitch = (std::abs(pitch) > 2e-5) ? -pitch : -2e-5;
            fp_pose.right_arm_pitch = 1.82 - 0.28 * punch + 0.12 * walk_sway;
            fp_pose.right_arm_roll  = -0.44 - 0.22 * punch;
            fp_pose.position = {0.0, 0.0, 0.0};

            PlayerModelQuad hand_tip_probe{};
            hand_tip_probe.anim_group = 2u;
            for(int vi = 0; vi < 4; ++vi) {
                hand_tip_probe.p[vi][0] = -2.25f;
                hand_tip_probe.p[vi][1] = 6.75f;
                hand_tip_probe.p[vi][2] = 0.0f;
            }
            const auto tip_world = PlayerVoxelModel::transform_quad(hand_tip_probe, fp_pose, 0.0, 0.0, 0.0);

            const double hand_r =  2.42 - 0.72 * punch + 0.08 * walk_sway;
            const double hand_u = -1.28 + 0.30 * punch - 0.10 * std::abs(walk_sway) - crouch_dip;
            const double hand_f =  4.35 + 0.95 * punch - 0.12 * walk_sway;
            const double tgt_hx = eye.x + right.x * hand_r + up.x * hand_u + forward.x * hand_f;
            const double tgt_hy = eye.y + right.y * hand_r + up.y * hand_u + forward.y * hand_f;
            const double tgt_hz = eye.z + right.z * hand_r + up.z * hand_u + forward.z * hand_f;
            fp_pose.position = {
                tgt_hx - double(tip_world.p[0][0]),
                tgt_hy - double(tip_world.p[0][1]),
                tgt_hz - double(tip_world.p[0][2])
            };

            float p_sky = 1.0f, p_sun_vis = 1.0f, p_lr = 0.0f, p_lg = 0.0f, p_lb = 0.0f;
            sample_player_env(eye.x, eye.y, eye.z, p_sky, p_sun_vis, p_lr, p_lg, p_lb);
            const double fp_wsurf = find_water_surface_y(eye.x, eye.y - 8.0, eye.z);
            for(const auto& src_q : avatar_model->quads) {
                if(src_q.anim_group != 2u) continue;
                if(src_q.p[0][1] > 11.4f || src_q.p[1][1] > 11.4f || src_q.p[2][1] > 11.4f || src_q.p[3][1] > 11.4f) continue;
                const auto q = PlayerVoxelModel::transform_quad(src_q, fp_pose, x_origin, y_origin, z_origin);
                bool in_front = true;
                for(int vi = 0; vi < 4; ++vi) {
                    const float dx = q.p[vi][0] - float(rebased_eye.x);
                    const float dy = q.p[vi][1] - float(rebased_eye.y);
                    const float dz = q.p[vi][2] - float(rebased_eye.z);
                    const float fz = dx * float(forward.x) + dy * float(forward.y) + dz * float(forward.z);
                    if(fz < float(vm_n + 0.02)) { in_front = false; break; }
                }
                if(in_front) emit_lit_quad(q, p_sky, p_sun_vis, p_lr, p_lg, p_lb, fp_wsurf);
            }
            if(!extra.empty()) { temp_draw(extra); extra.clear(); }
        }
        bind_(GL_ARRAY_BUFFER,0);
        glMatrixMode_(GL_MODELVIEW); glPopMatrix_(); glMatrixMode_(GL_PROJECTION); glPopMatrix_(); glMatrixMode_(old_matrix);
        use_(old_program); glPopClientAttrib_(); glPopAttrib_();
    }
#undef GL_BASE_LIST
};
