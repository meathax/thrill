#ifndef TK_RASTER_LIGHTING_H
#define TK_RASTER_LIGHTING_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace tk::remaster {

/* =========================================================================
 * Canonical Revision & Shared Overlay Constants (Oct 1998 SLUS-00752)
 * ========================================================================= */

inline constexpr const char *kCanonicalRevisionKey = "tk-us-19981013-uncensored";
inline constexpr const char *kCanonicalDiscProbeKey = "tk-us-uncensored-slus00752";
inline constexpr uint32_t kSharedOverlayLoadBase = 0x800EEC90u;
inline constexpr uint32_t kMaxFinisherEndExclusive = 0x800F44C0u; /* KAPE.BIN */
inline constexpr uint32_t kExpectedArenaPackCount = 11u;
inline constexpr uint32_t kExpectedMaterialProfileCount = 9u;
inline constexpr uint32_t kExpectedFinisherOverlayCount = 11u;

/* =========================================================================
 * Minimal Deterministic Math Primitives
 * ========================================================================= */

struct TkVec2 {
    float x = 0.0f;
    float y = 0.0f;
};

struct TkVec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    TkVec3 operator+(const TkVec3 &o) const { return {x + o.x, y + o.y, z + o.z}; }
    TkVec3 operator-(const TkVec3 &o) const { return {x - o.x, y - o.y, z - o.z}; }
    TkVec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    TkVec3 operator*(const TkVec3 &o) const { return {x * o.x, y * o.y, z * o.z}; }
};

struct TkVec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

/* Column-major 4x4 matrix matching GLSL mat4. */
struct TkMat4 {
    float m[16] = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };

    float &at(int col, int row) { return m[col * 4 + row]; }
    float at(int col, int row) const { return m[col * 4 + row]; }
};

float vec3_dot(const TkVec3 &a, const TkVec3 &b);
TkVec3 vec3_cross(const TkVec3 &a, const TkVec3 &b);
float vec3_length(const TkVec3 &v);
TkVec3 vec3_normalize(const TkVec3 &v);
float rgb_luma(const TkVec3 &rgb);
TkMat4 mat4_mul(const TkMat4 &a, const TkMat4 &b);
TkVec4 mat4_mul_vec4(const TkMat4 &m, const TkVec4 &v);

/* =========================================================================
 * Data-Driven Arena Lighting Pack Schema
 * ========================================================================= */

enum class TkEmitterType : uint32_t {
    AreaRect = 0,
    AreaStrip = 1,
    Spot = 2,
    Point = 3,
    Directional = 4
};

enum TkLayerMask : uint32_t {
    TK_LAYER_NONE     = 0u,
    TK_LAYER_ARENA    = 1u << 0,
    TK_LAYER_FIGHTERS = 1u << 1,
    TK_LAYER_BLOOD    = 1u << 2,
    TK_LAYER_PROPS    = 1u << 3
};

struct TkTimeSignal {
    std::string mode = "steady"; /* steady, flicker, pulse, ember */
    float frequency_hz = 0.0f;
    float amplitude = 0.0f;
    uint32_t seed = 0u;
};

struct TkEmitterDesc {
    std::string id;
    TkEmitterType type = TkEmitterType::Point;
    TkVec3 position;
    TkVec3 direction{0.0f, -1.0f, 0.0f};
    TkVec3 up{0.0f, 0.0f, 1.0f};
    std::string bone_attachment;
    TkVec2 extent{1.0f, 1.0f};
    TkVec3 color_rgb{1.0f, 1.0f, 1.0f};
    float intensity = 1.0f;
    float falloff_radius = 10.0f;
    float falloff_exponent = 2.0f;
    float inner_cone_deg = 45.0f;
    float outer_cone_deg = 75.0f;
    uint32_t affected_layers = TK_LAYER_ARENA | TK_LAYER_FIGHTERS | TK_LAYER_BLOOD | TK_LAYER_PROPS;
    bool casts_shadows = false;
    uint32_t shadow_priority = 0u;
    uint32_t shadow_resolution = 0u;
    float shadow_bias_normal = 0.015f;
    float shadow_bias_slope = 1.25f;
    bool alpha_aware_caster = false;
    TkTimeSignal time_signal;
};

struct TkFogVolumeDesc {
    std::string id;
    TkVec3 bounds_min;
    TkVec3 bounds_max;
    float density = 0.0f;
    TkVec3 scattering_rgb{0.5f, 0.5f, 0.5f};
    float extinction = 0.0f;
    float anisotropy_g = 0.3f;
    float height_falloff = 1.0f;
    std::string source_emitter_id;
};

struct TkExposureConfig {
    bool locked = true;
    float ev100 = 0.0f;
    float min_ev = -1.5f;
    float max_ev = 1.0f;
    float reference_irradiance = 1.0f;
    float bloom_threshold = 1.5f;
    float bloom_intensity = 0.1f;
    float bloom_clamp_max = 0.3f;
    float hdr_paper_white_nits = 203.0f;
    float hdr_peak_nits = 600.0f;
};

struct TkColourGradeConfig {
    TkVec3 lift{0.0f, 0.0f, 0.0f};
    TkVec3 gamma{1.0f, 1.0f, 1.0f};
    TkVec3 gain{1.0f, 1.0f, 1.0f};
    float saturation = 1.0f;
    float contrast = 1.0f;
    bool preserve_stage_vs_blood_red = true;
};

struct TkProbeGridConfig {
    TkVec3 origin{-12.0f, -1.0f, -12.0f};
    TkVec3 cell_size{3.0f, 2.0f, 3.0f};
    uint32_t counts[3] = {9u, 4u, 9u};
    float indirect_scale = 0.4f;
    float wall_leak_bias = 0.2f;
    TkVec3 pt_color_target_rgb{0.25f, 0.25f, 0.25f};
    float sky_contribution = 0.0f;
};

struct TkRejectionGuards {
    float max_skin_green_shift = 0.16f;
    float min_floor_roughness = 0.24f;
    float max_bloom_luma = 0.35f;
    float max_ambient_lift = 0.06f;
    float min_hud_contrast_ratio = 4.5f;
    float preserve_baked_darks_threshold = 0.08f;
    std::vector<std::string> rules;
};

struct TkArenaLightingPack {
    uint32_t schema_version = 0u;
    std::string revision_key;
    std::string disc_probe_key;
    std::string arena_id;
    std::string display_name;
    uint32_t pilot_rank = 0u;
    std::string status;
    TkExposureConfig exposure;
    TkColourGradeConfig colour_grade;
    TkProbeGridConfig probe_grid;
    std::vector<TkEmitterDesc> emitters;
    std::vector<TkFogVolumeDesc> fog_volumes;
    TkRejectionGuards rejection_guards;
    /* Path-tracing baked-shadow lift / albedo floor calibration (backward-compatible defaults). */
    float pt_albedo_floor = 0.04f;
    float pt_baked_shadow_lift = 0.0f;
    uint64_t generation = 0u;
    uint64_t content_hash = 0u;
};

/* =========================================================================
 * Material Surface Profiles Schema
 * ========================================================================= */

struct TkSurfaceProfile {
    std::string id;
    std::string display_name;
    float roughness_base = 0.55f;
    float roughness_min = 0.25f;
    float roughness_max = 0.90f;
    float metallic = 0.0f;
    float specular_f0 = 0.04f;
    TkVec3 specular_f0_rgb{0.04f, 0.04f, 0.04f};
    float normal_relief_scale = 0.0f;
    bool protect_painted_detail = true;
    bool alpha_cutout_aware = false;
    bool displacement_enabled = false;
    float displacement_max_height = 0.0f;
    float displacement_min_height = 0.0f;
    float displacement_fade_start = 0.0f;
    float displacement_fade_end = 0.0f;
    bool displacement_fade_zero_at_joints = true;
    float irradiance_ratio_min = 0.20f;
    float irradiance_ratio_max = 1.60f;
    float baked_highlight_suppress_luma = 0.70f;
    float baked_dark_protect_luma = 0.07f;
    std::string albedo_recovery_mode = "calibrated_ratio";
    float wet_roughness_floor = 0.18f;
    float wet_darken_factor = 0.70f;
    TkVec3 wet_absorption_rgb{0.7f, 0.7f, 0.7f};
    float clearcoat_weight = 0.2f;
    float pt_baked_shadow_lift_scale = 1.0f;
};

struct TkMaterialProfileLibrary {
    uint32_t schema_version = 0u;
    std::string revision_key;
    std::string fallback_policy;
    std::vector<TkSurfaceProfile> profiles;
    std::unordered_map<std::string, size_t> index_by_id;

    const TkSurfaceProfile *find(const std::string &id) const;
};

/* =========================================================================
 * Finisher Beat Profiles Schema (All 11 K*.BIN Overlays at 0x800EEC90)
 * ========================================================================= */

struct TkFinisherBeat {
    std::string beat_id;
    std::string attachment_actor;
    std::string bone_anchor;
    TkVec3 local_offset;
    std::string attachment_space;
    uint32_t start_tick = 0u;
    uint32_t end_tick = 0u;
    uint32_t cadence_hz = 30u;
    TkVec3 release_velocity;
    std::string burst_shape;
    uint32_t peak_tick_offset = 0u;
    float decay_tau_ticks = 10.0f;
    uint32_t ribbon_count = 0u;
    uint32_t droplet_count = 0u;
    uint32_t fragment_count = 0u;
    float spread_deg = 30.0f;
    std::string damage_region;
    std::string aux_uv_channel;
    float wound_depth = 0.5f;
    bool requires_cut_cap = false;
    std::string hidden_part_guard;
    std::string surface_material_profile;
    float pool_radius = 0.8f;
    bool drip_advect_enabled = true;
    float wet_glint_boost = 1.0f;
    float min_camera_distance = 1.5f;
    float close_up_density_scale = 0.6f;
    float max_screen_occlusion_ratio = 0.25f;
    bool suppress_lens_splatter = true;
    std::string cleanup_trigger;
    bool preserve_surviving_actor_stains = true;
    bool invalidate_finisher_attachments = true;
};

struct TkFinisherOverlayProfile {
    std::string overlay_id;
    std::string killer_folder;
    std::string killer_name;
    std::string disc_path;
    uint32_t lba = 0u;
    uint32_t file_bytes = 0u;
    uint32_t load_base = 0u;
    uint32_t end_exclusive = 0u;
    std::string file_sha256;
    uint32_t code_offset = 4u;
    uint32_t code_size = 0u;
    std::string code_sha256;
    uint32_t header_word = 0u;
    std::string observation_status;
    std::vector<TkFinisherBeat> beats;
};

struct TkFinisherBeatLibrary {
    uint32_t schema_version = 0u;
    std::string revision_key;
    uint32_t shared_overlay_base = 0u;
    uint32_t shared_region_max_end_exclusive = 0u;
    std::string practice_disc_path;
    uint32_t practice_file_bytes = 0u;
    uint32_t practice_end_exclusive = 0u;
    std::string practice_file_sha256;
    std::vector<TkFinisherOverlayProfile> overlays;
    std::unordered_map<std::string, size_t> index_by_id;

    const TkFinisherOverlayProfile *find(const std::string &overlay_id) const;
};

/* =========================================================================
 * Pack Loader, Hot-Reload & Exact Original Fallback Manager
 * ========================================================================= */

struct TkPackFallbackState {
    bool fallback_to_original_art = true;
    bool use_original_texture_and_palette = true;
    std::string reason = "no_pack_loaded";
};

class TkRemasterPackManager {
public:
    bool load_arena_pack(const std::string &json_path, std::string *err_out = nullptr);
    bool load_material_profiles(const std::string &json_path, std::string *err_out = nullptr);
    bool load_finisher_beats(const std::string &json_path, std::string *err_out = nullptr);

    /* Checks file content hash / timestamp and reloads arena pack if changed.
     * On invalid edit, cleanly restores original texture/palette fallback! */
    bool hot_reload_arena_if_changed(bool *reloaded_out = nullptr, std::string *err_out = nullptr);

    const TkArenaLightingPack &arena_pack() const { return arena_pack_; }
    const TkMaterialProfileLibrary &materials() const { return materials_; }
    const TkFinisherBeatLibrary &finishers() const { return finishers_; }
    const TkPackFallbackState &fallback_state() const { return fallback_; }

    bool is_remaster_lighting_active() const {
        return !fallback_.fallback_to_original_art && arena_loaded_ && materials_loaded_;
    }

private:
    void activate_original_fallback(const std::string &reason);

    std::string arena_path_;
    uint64_t arena_generation_ = 0u;
    bool arena_loaded_ = false;
    bool materials_loaded_ = false;
    bool finishers_loaded_ = false;

    TkArenaLightingPack arena_pack_;
    TkMaterialProfileLibrary materials_;
    TkFinisherBeatLibrary finishers_;
    TkPackFallbackState fallback_;
};

/* =========================================================================
 * Texel-Snapped Per-Light Shadow Atlas Allocator
 * ========================================================================= */

struct TkShadowTileAllocation {
    std::string emitter_id;
    uint32_t emitter_index = 0u;
    uint32_t atlas_x = 0u;
    uint32_t atlas_y = 0u;
    uint32_t tile_size = 0u;
    uint32_t guard_band_texels = 4u;
    uint32_t usable_resolution = 0u;
    float uv_min[2] = {0.0f, 0.0f};       /* Guard-band inset UV min */
    float uv_max[2] = {0.0f, 0.0f};       /* Guard-band inset UV max */
    float world_units_per_texel = 0.0f;
    float scene_normal_bias = 0.0f;
    float scene_slope_bias = 0.0f;
    float ortho_half_extent = 0.0f;
    float depth_near = 0.1f;
    float depth_far = 30.0f;
    bool alpha_aware_caster = false;
    TkMat4 light_view;
    TkMat4 light_proj;
    TkMat4 light_view_proj;
};

class TkShadowAtlasAllocator {
public:
    explicit TkShadowAtlasAllocator(uint32_t atlas_size = 4096u, uint32_t guard_band_texels = 4u);

    /* Allocates shelf-packed tiles prioritized by fight-area hero priority,
     * computing texel-snapped light matrices around fight_focus_world. */
    std::vector<TkShadowTileAllocation> allocate_for_pack(
        const TkArenaLightingPack &pack,
        const TkVec3 &fight_focus_world,
        float fight_area_radius = 8.0f) const;

    /* Standalone texel-snapped matrix builder for unit testing & live updates. */
    static TkShadowTileAllocation build_texel_snapped_projection(
        const TkEmitterDesc &emitter,
        uint32_t emitter_index,
        uint32_t atlas_x,
        uint32_t atlas_y,
        uint32_t tile_size,
        uint32_t atlas_size,
        uint32_t guard_band_texels,
        const TkVec3 &fight_focus_world,
        float fight_area_radius);

    uint32_t atlas_size() const { return atlas_size_; }
    uint32_t guard_band_texels() const { return guard_band_texels_; }

private:
    uint32_t atlas_size_ = 4096u;
    uint32_t guard_band_texels_ = 4u;
};

/* =========================================================================
 * PCSS Blocker Search & Penumbra Evaluator (CPU Mirror of Compute Shader)
 * ========================================================================= */

struct TkShadowDepthMap {
    uint32_t width = 0u;
    uint32_t height = 0u;
    std::vector<float> depth;   /* Linear [0, 1] depth, 1.0 = no blocker */
    std::vector<float> opacity; /* Alpha cutout [0, 1], 1.0 = opaque caster */

    void resize(uint32_t w, uint32_t h, float clear_depth = 1.0f, float clear_opacity = 0.0f);
    void sample_nearest(float u, float v, float *out_depth, float *out_opacity) const;
};

struct TkPcssResult {
    float visibility = 1.0f;
    float avg_blocker_depth = 1.0f;
    float penumbra_texels = 0.0f;
    uint32_t blocker_count = 0u;
};

class TkPcssEvaluator {
public:
    static TkPcssResult evaluate(
        const TkShadowDepthMap &map,
        float receiver_u,
        float receiver_v,
        float receiver_depth,
        float light_world_size,
        float world_units_per_texel,
        float depth_span_world,
        float light_distance_world,
        float bias_depth,
        bool alpha_aware_caster,
        uint32_t guard_band_texels,
        uint32_t sample_count = 16u);
};

/* =========================================================================
 * Visibility-Weighted Static Directional Irradiance Probes
 * ========================================================================= */

struct TkWallOccluder {
    TkVec3 bounds_min;
    TkVec3 bounds_max;
};

struct TkDirectionalProbe {
    TkVec3 position;
    TkVec3 face_irradiance[6]; /* +X, -X, +Y, -Y, +Z, -Z linear RGB */
    bool valid = true;
};

class TkIrradianceProbeVolume {
public:
    void rebake(const TkArenaLightingPack &pack, const std::vector<TkWallOccluder> &walls);

    bool needs_rebake(uint64_t pack_generation) const {
        return !baked_ || baked_generation_ != pack_generation;
    }
    uint64_t baked_generation() const { return baked_generation_; }
    size_t probe_count() const { return probes_.size(); }

    /* Visibility + normal-facing weighted sampling (rejects thin-wall leaks!). */
    TkVec3 sample_visibility_weighted(
        const TkVec3 &world_pos,
        const TkVec3 &world_normal,
        const std::vector<TkWallOccluder> &walls) const;

    /* Unweighted trilinear reference (exposed for regression comparison). */
    TkVec3 sample_naive_trilinear(
        const TkVec3 &world_pos,
        const TkVec3 &world_normal) const;

    static bool segment_intersects_aabb(
        const TkVec3 &a,
        const TkVec3 &b,
        const TkWallOccluder &box);

    const std::vector<TkDirectionalProbe> &probes() const { return probes_; }

private:
    static TkVec3 eval_ambient_cube(const TkDirectionalProbe &p, const TkVec3 &n);
    size_t probe_index(uint32_t ix, uint32_t iy, uint32_t iz) const;

    TkProbeGridConfig config_;
    std::vector<TkDirectionalProbe> probes_;
    uint64_t baked_generation_ = 0u;
    bool baked_ = false;
};

/* =========================================================================
 * Stock Ground Shadow-Patch Replacement Gate (Zero Doubled Darkness!)
 * ========================================================================= */

struct TkStockGroundPatch {
    uint32_t actor_slot = 0u;
    uint64_t actor_generation = 0u;
    uint32_t draw_order = 0u;
    TkVec3 patch_center;
    float patch_radius = 0.6f;
};

struct TkValidatedContactShadow {
    uint32_t actor_slot = 0u;
    uint64_t actor_generation = 0u;
    float coverage = 0.0f;           /* [0, 1] validated footprint overlap */
    float contact_clearance = 0.0f;  /* World height of lowest foot above receiver */
    bool shadow_tile_valid = false;
    bool discontinuity_reset = false;
};

enum class TkShadowGateReason : uint32_t {
    OriginalMode = 0,
    FallbackActive = 1,
    ValidatedContactReplaced = 2,
    NoMatchingContact = 3,
    GenerationMismatch = 4,
    LowCoverage = 5,
    InvalidShadowTile = 6,
    DiscontinuityReset = 7,
    PathTracingActive = 8
};

struct TkGroundShadowDecision {
    bool render_stock_patch = true;
    bool render_new_contact_shadow = false;
    TkShadowGateReason reason = TkShadowGateReason::OriginalMode;
};

class TkGroundShadowGate {
public:
    explicit TkGroundShadowGate(float min_coverage_threshold = 0.65f)
        : min_coverage_threshold_(min_coverage_threshold) {}

    TkGroundShadowDecision evaluate(
        const TkStockGroundPatch &patch,
        const TkValidatedContactShadow *contact,
        bool remaster_lighting_active,
        bool fallback_active,
        bool path_tracing_active = false) const;

private:
    float min_coverage_threshold_ = 0.65f;
};

/* =========================================================================
 * Developer-Only Frozen-Scene Lighting Inspector & Solo Modes
 * ========================================================================= */

enum class TkInspectSoloMode : uint32_t {
    None = 0,
    DirectOnly = 1,
    IndirectOnly = 2,
    SpecularOnly = 3,
    VisibilityOnly = 4,
    MaterialOnly = 5,
    PaintedBaseOnly = 6
};

struct TkShadingInput {
    TkVec3 painted_base_rgb;
    TkVec3 world_normal{0.0f, 1.0f, 0.0f};
    TkVec3 view_dir{0.0f, 0.5f, 0.866f};
    TkVec3 light_dir{0.0f, 1.0f, 0.0f};
    TkVec3 direct_irradiance_rgb;
    TkVec3 indirect_probe_rgb;
    float shadow_visibility = 1.0f;
    float roughness_override = -1.0f; /* <0 uses profile.roughness_base */
    float wetness = 0.0f;
    bool is_floor_surface = false;
    bool path_tracing_active = false;
};

struct TkShadingOutput {
    TkVec3 final_linear_rgb;
    TkVec3 direct_component;
    TkVec3 indirect_component;
    TkVec3 specular_component;
    float effective_irradiance_ratio = 1.0f;
    float effective_roughness = 0.5f;
    bool original_passthrough = false;
};

/* Hue-preserving baked-shadow lift & albedo ceiling calibration for Path Tracing mode.
 * Returns painted_linear_rgb untouched when !path_tracing_active. */
TkVec3 tk_calibrate_pt_albedo(
    const TkVec3 &painted_linear_rgb,
    const TkSurfaceProfile &profile,
    const TkArenaLightingPack &pack,
    bool path_tracing_active);

class TkMaterialShadingEvaluator {
public:
    static TkShadingOutput evaluate(
        const TkShadingInput &in,
        const TkSurfaceProfile &profile,
        const TkArenaLightingPack &pack,
        bool fallback_to_original_art,
        TkInspectSoloMode solo_mode = TkInspectSoloMode::None);
};

struct TkInspectorDiffEntry {
    std::string target;
    std::string property;
    std::string baseline_value;
    std::string current_value;
};

class TkLightInspector {
public:
    static constexpr bool kDeveloperOnly = true;
    static constexpr size_t kMaxUndoDepth = 128u;

    void begin_frozen_session(const TkArenaLightingPack &baseline_pack);
    bool is_active() const { return active_; }

    bool select_emitter(const std::string &emitter_id);
    const std::string &selected_emitter_id() const { return selected_emitter_id_; }

    bool move_selected(const TkVec3 &new_position);
    bool set_selected_direction(const TkVec3 &new_direction);
    bool set_selected_color(const TkVec3 &new_color_rgb);
    bool set_selected_intensity(float new_intensity);
    bool set_selected_extent(const TkVec2 &new_extent);
    bool set_selected_casts_shadows(bool casts_shadows);

    bool set_exposure_lock(bool locked);
    bool set_exposure_ev(float ev100);
    float resolve_effective_exposure(float proposed_auto_ev) const;

    void set_solo_mode(TkInspectSoloMode mode) { solo_mode_ = mode; }
    TkInspectSoloMode solo_mode() const { return solo_mode_; }

    bool can_undo() const { return !undo_stack_.empty(); }
    bool can_redo() const { return !redo_stack_.empty(); }
    size_t undo_depth() const { return undo_stack_.size(); }
    size_t redo_depth() const { return redo_stack_.size(); }
    bool undo();
    bool redo();

    std::vector<TkInspectorDiffEntry> compute_live_diff() const;

    const TkArenaLightingPack &baseline_pack() const { return baseline_; }
    const TkArenaLightingPack &working_pack() const { return working_; }

private:
    TkEmitterDesc *find_selected_mut();
    void push_undo_snapshot();

    bool active_ = false;
    std::string selected_emitter_id_;
    TkInspectSoloMode solo_mode_ = TkInspectSoloMode::None;
    TkArenaLightingPack baseline_;
    TkArenaLightingPack working_;
    std::vector<TkArenaLightingPack> undo_stack_;
    std::vector<TkArenaLightingPack> redo_stack_;
};

/* =========================================================================
 * GPU Buffer Structures Matching src/render/shaders/tk_pcss_lighting.comp
 * (std430 16-byte aligned)
 * ========================================================================= */

struct alignas(16) TkGpuLight {
    float light_view_proj[16];
    float position_radius[4];       /* xyz = pos, w = falloff_radius */
    float direction_exponent[4];    /* xyz = dir, w = falloff_exponent */
    float color_intensity[4];       /* rgb = linear color, w = intensity */
    float atlas_rect_uv[4];         /* xy = uv_min, zw = uv_max (guard-band inset) */
    float extent_cones[4];          /* x = extent_w, y = extent_h, z = cos_inner, w = cos_outer */
    float shadow_params[4];         /* x = normal_bias, y = slope_bias, z = depth_span, w = texel_world_size */
    uint32_t flags[4];              /* x = type, y = casts_shadows, z = alpha_aware, w = layer_mask */
};
static_assert(sizeof(TkGpuLight) % 16 == 0, "TkGpuLight must be 16-byte aligned");

struct alignas(16) TkGpuSurfaceProfile {
    float pbr_params[4];            /* x = rough_base, y = rough_min, z = rough_max, w = metallic */
    float f0_relief[4];             /* xyz = specular_f0_rgb, w = normal_relief_scale */
    float ratio_bounds[4];          /* x = min_ratio, y = max_ratio, z = baked_hi_luma, w = baked_dark_luma */
    float wet_params[4];            /* x = wet_rough_floor, y = wet_darken, z = clearcoat, w = protect_flag */
};
static_assert(sizeof(TkGpuSurfaceProfile) % 16 == 0, "TkGpuSurfaceProfile must be 16-byte aligned");

struct alignas(16) TkGpuIrradianceProbe {
    float pos_valid[4];             /* xyz = world pos, w = 1.0 if valid else 0.0 */
    float face_pos_x[4];            /* rgb = +X irradiance, w = 0 */
    float face_neg_x[4];            /* rgb = -X irradiance, w = 0 */
    float face_pos_y[4];            /* rgb = +Y irradiance, w = 0 */
    float face_neg_y[4];            /* rgb = -Y irradiance, w = 0 */
    float face_pos_z[4];            /* rgb = +Z irradiance, w = 0 */
    float face_neg_z[4];            /* rgb = -Z irradiance, w = 0 */
};
static_assert(sizeof(TkGpuIrradianceProbe) % 16 == 0, "TkGpuIrradianceProbe must be 16-byte aligned");

struct alignas(16) TkGpuFogVolume {
    float bounds_min_density[4];    /* xyz = min, w = density */
    float bounds_max_ext[4];        /* xyz = max, w = extinction */
    float scatter_aniso[4];         /* rgb = scattering_rgb, w = anisotropy_g */
    float height_pad[4];            /* x = height_falloff, yzw = reserved */
};
static_assert(sizeof(TkGpuFogVolume) % 16 == 0, "TkGpuFogVolume must be 16-byte aligned");

struct alignas(16) TkGpuPcssPushConstants {
    uint32_t viewport_w;
    uint32_t viewport_h;
    uint32_t light_count;
    uint32_t fog_count;
    float camera_pos_ev[4];         /* xyz = camera world pos, w = exposure_ev */
    float probe_origin_scale[4];    /* xyz = grid origin, w = indirect_scale */
    float probe_cell_bias[4];       /* xyz = cell size, w = wall_leak_bias */
    uint32_t probe_counts_mode[4];  /* xyz = nx,ny,nz, w = solo_mode */
    float guard_params[4];          /* x = ref_irradiance, y = max_skin_green_shift, z = min_floor_rough, w = fallback_flag */
};
static_assert(sizeof(TkGpuPcssPushConstants) == 96 && sizeof(TkGpuPcssPushConstants) <= 128,
              "Push constants must be 96 bytes and fit within 128-byte Vulkan minimum");

void pack_gpu_buffers(
    const TkArenaLightingPack &pack,
    const TkMaterialProfileLibrary &materials,
    const std::vector<TkShadowTileAllocation> &tiles,
    const TkIrradianceProbeVolume &probes,
    std::vector<TkGpuLight> *out_lights,
    std::vector<TkGpuSurfaceProfile> *out_profiles,
    std::vector<TkGpuIrradianceProbe> *out_probes,
    std::vector<TkGpuFogVolume> *out_fogs);

} // namespace tk::remaster

#endif /* TK_RASTER_LIGHTING_H */
