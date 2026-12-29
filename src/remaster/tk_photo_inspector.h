/*
 * tk_photo_inspector.h — Thrill Kill Remaster (M3 / M6 / M8 / M9)
 *                        Paused Photo Mode & Developer-Only Frozen-Scene
 *                        Lighting & Seam Inspector
 *
 * Implements remaster.md:
 *   - M9 ("Extras after parity"):
 *       Player Paused Photo Mode (TkPhotoMode) operating strictly on a frozen
 *       immutable snapshot without modifying guest RAM, saves, unlocks, combat
 *       camera, or input queue. Provides live Original <-> Remaster split wipe
 *       (vertical, horizontal, side-by-side), HUD hide toggle, exposure &
 *       accessibility flash/contrast/inset guards, progressive high-SPP linear
 *       HDR reference accumulation (256 -> 512 -> 1024 -> 2048+ SPP with auto
 *       reset on wipe/exposure change and convergence metrics), and clean
 *       zero-dependency PNG + Radiance RGBE HDR captures under local ignored
 *       capture paths.
 *   - M3 ("Seam investigation order"), M6 ("Author lighting as data"), & M8:
 *       Developer-Only Frozen-Scene Lighting & Seam Inspector (TkDevInspector),
 *       STRICTLY gated by #if TK_DEV_INSPECTOR (compiled out in release builds):
 *         - Light placement & editing with full Undo / Redo stack and separated
 *           extracted-base / reviewed-arena / local-experiment layers.
 *         - Surface material picker (instance_id, face_id, material_id) +
 *           adjacent seam endpoint inspector & live material overrides.
 *         - Exposure lock (fixed EV100 ignoring auto-exposure changes).
 *         - Solo views: DIRECT_ONLY, INDIRECT_ONLY, SPECULAR_ONLY,
 *           VISIBILITY_ONLY, NORMALS, ALBEDO, ROUGHNESS, WIREFRAME, ID_MASK,
 *           RAW_NO_DENOISE.
 *         - M3 seam-isolation toggles: disable_filtering, disable_perspective,
 *           disable_position_correction, impossible_bg_color (plus optional
 *           flat_solid_color).
 *         - Frozen-copy free camera that NEVER mutates guest combat camera and
 *           NEVER leaks into player presets or saved settings.toml.
 *
 * Self-contained C++17 header with zero external library dependencies.
 */

#ifndef TK_REMASTER_PHOTO_INSPECTOR_H
#define TK_REMASTER_PHOTO_INSPECTOR_H

#include "tk_pathtrace.h"
#include "tk_raster_lighting.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

/* Compile-time gate for developer-only inspector (0 in release builds). */
#ifndef TK_DEV_INSPECTOR
#define TK_DEV_INSPECTOR 0
#endif

#if TK_DEV_INSPECTOR
#define TK_DEV_INSPECTOR_AVAILABLE 1
#endif

namespace tk::remaster {

/* =========================================================================
 * Compile-Time Status & Strict Player-Preset / settings.toml Leak Guards
 * (Always compiled in — both release and developer builds enforce isolation)
 * ========================================================================= */

inline constexpr bool kDevInspectorCompiledIn = (TK_DEV_INSPECTOR != 0);
inline constexpr const char *kDefaultIgnoredCapturesRoot = "captures";
inline constexpr uint32_t kPhotoDefaultMinSpp = TK_PT_PROGRESSIVE_BASE_SPP; /* 256 */

/* Runtime query mirroring TK_DEV_INSPECTOR compile flag. */
bool dev_inspector_compiled_in() noexcept;

/* Returns true ONLY for the two valid player presentation tokens ("original",
 * "remaster", trimmed ASCII case-insensitive). Rejects all dev views, seam
 * toggles, free-camera tokens, and 3rd player presets. */
bool is_valid_player_presentation_token(const char *token) noexcept;

/* Returns true if token is a developer-only diagnostic view, seam toggle,
 * free-camera mode, or rejected 3rd preset that MUST NEVER enter player
 * presets, hotkeys, or settings.toml. */
bool is_forbidden_player_preset_token(const char *token) noexcept;

/* Scans a serialized settings.toml buffer and verifies that zero developer
 * sections, keys, solo views, seam toggles, free-camera flags, or invalid
 * presentation values leaked into player configuration. */
bool verify_settings_toml_clean(const char *toml_text,
                                size_t length,
                                std::string *out_violation = nullptr);

/* Validates that a capture output directory resolves cleanly inside an
 * ignored local path (captures/, work/, private/, out/) with zero '..'
 * traversal and never targets tracked repository source/profile directories. */
bool is_safe_ignored_capture_dir(const std::string &dir_path) noexcept;

/* Deterministic 64-bit FNV-1a checksum helper for guest immutability proofs. */
uint64_t compute_immutability_hash(const void *data, size_t byte_len) noexcept;

/* =========================================================================
 * Guest State Read-Only Observation & Zero-Mutation Verification Contract
 * ========================================================================= */

/* Strictly read-only view over live guest subsystems. Neither TkPhotoMode nor
 * TkDevInspector ever stores mutable pointers to guest state; they hash this
 * view on enter and verify exact byte-for-byte identity on exit. */
struct TkGuestStateView {
    const void *guest_ram        = nullptr;
    size_t      guest_ram_bytes  = 0u;
    const void *save_memcard     = nullptr;
    size_t      save_bytes       = 0u;
    const void *unlocks_state    = nullptr;
    size_t      unlocks_bytes    = 0u;
    const void *combat_camera    = nullptr;
    size_t      combat_cam_bytes = 0u;
    const void *input_queue      = nullptr;
    size_t      input_queue_bytes = 0u;
};

struct TkGuestImmutabilityReceipt {
    bool     valid             = false;
    uint64_t guest_ram_hash    = 0u;
    uint64_t saves_hash        = 0u;
    uint64_t unlocks_hash      = 0u;
    uint64_t combat_cam_hash   = 0u;
    uint64_t input_queue_hash  = 0u;
};

struct TkGuestImmutabilityReport {
    bool all_untouched         = true;
    bool guest_ram_untouched   = true;
    bool saves_untouched       = true;
    bool unlocks_untouched     = true;
    bool combat_cam_untouched  = true;
    bool input_queue_untouched = true;
};

TkGuestImmutabilityReceipt capture_guest_immutability_receipt(const TkGuestStateView &view) noexcept;
TkGuestImmutabilityReport  verify_guest_immutability(const TkGuestImmutabilityReceipt &before,
                                                     const TkGuestStateView &after) noexcept;

/* =========================================================================
 * Accessibility & Grading Guards Preserved in Paused Photo Mode
 * ========================================================================= */

struct TkPhotoAccessibilityGuards {
    bool  reduce_flashes            = false;
    bool  high_contrast             = false;
    float hud_inset_pct             = 0.0f;  /* [0.0 .. 10.0]% preserved */
    float max_flash_luma            = 0.85f; /* Display-linear ceiling when reduce_flashes is on */
    float max_flash_exposure_boost  = 0.50f; /* Max +EV above arena default when reduce_flashes is on */
    float min_hud_contrast_ratio    = 4.5f;  /* Enforced when high_contrast is on */
};

/* =========================================================================
 * Frozen Immutable Scene Snapshot (ZERO Live Guest Pointers)
 * ========================================================================= */

/* Optional per-triangle metadata supporting exact M3 seam diagnostics. */
struct TkFrozenTriangleMeta {
    float    uv[3][2]       = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}};
    uint64_t vertex_keys[3] = {0u, 0u, 0u}; /* Shared position identity for seam endpoint checks */
    uint32_t limb_id        = 0u;
    uint32_t texture_id     = 0u;           /* 0 = untextured (uses material albedo) */
    bool     has_valid_pgxp_w = true;
};

/* Optional small linear texture attached to the frozen snapshot for M3 filter/UV checks. */
struct TkFrozenTexture {
    uint32_t width  = 0u;
    uint32_t height = 0u;
    std::vector<std::array<float, 3>> texels_linear; /* Row-major width * height */
};

/* Optional frozen G-buffer surface record per pixel. */
struct TkFrozenSurfacePixel {
    uint64_t instance_id     = 0u;
    uint32_t face_id         = 0u;
    uint32_t material_id     = 0u;
    uint32_t limb_id         = 0u;
    uint64_t vertex_keys[3]  = {0u, 0u, 0u};
    TkPtVec3 world_pos       = {0.0f, 0.0f, 0.0f};
    TkPtVec3 geom_normal     = {0.0f, 1.0f, 0.0f};
    TkPtVec3 shading_normal  = {0.0f, 1.0f, 0.0f};
    TkPtVec3 albedo_filtered = {0.5f, 0.5f, 0.5f};
    TkPtVec3 albedo_nearest  = {0.5f, 0.5f, 0.5f};
    float    roughness       = 0.5f;
    float    metallic        = 0.0f;
    float    linear_depth    = 0.0f;
    float    uv_persp[2]     = {0.0f, 0.0f};
    float    uv_affine[2]    = {0.0f, 0.0f};
    bool     has_valid_pgxp_w = true;
    bool     covered         = false;
};

/* Complete immutable value snapshot captured when pausing into Photo Mode
 * or entering the Developer Frozen-Scene Inspector. */
struct TkFrozenSceneSnapshot {
    /* Provenance & revision isolation */
    std::string revision_key    = kCanonicalRevisionKey;
    std::string arena_id        = "sewer_of_styx";
    uint64_t    snapshot_epoch  = 1u;
    uint64_t    buffer_serial   = 1u;
    uint64_t    guest_tick      = 0u;
    uint64_t    pose_hash       = 0u;
    uint64_t    particle_hash   = 0u;

    /* Output dimensions */
    uint32_t    width           = 0u;
    uint32_t    height          = 0u;

    /* Immutable frozen combat camera */
    TkPtCamera  combat_camera   = {};

    /* Immutable world geometry & materials */
    std::vector<TkPtTriangle>         triangles;
    std::vector<TkPtMaterial>         materials;
    std::vector<TkFrozenTriangleMeta> triangle_meta; /* Optional: 0 or triangles.size() */
    std::unordered_map<uint32_t, TkFrozenTexture> textures;
    bool        sealed_room     = true;
    bool        allow_sky_env   = false;
    TkPtVec3    env_radiance    = {0.0f, 0.0f, 0.0f};

    /* Immutable arena lighting pack & material profiles */
    TkArenaLightingPack      lighting_pack;
    TkMaterialProfileLibrary material_profiles;

    /* Immutable Original presentation & HUD/bloom layers (size == width * height, optional) */
    std::vector<std::array<float, 3>> original_srgb;
    std::vector<std::array<float, 4>> ui_linear_rgba;
    std::vector<TkPtVec3>             bloom_hdr;
    std::vector<TkFrozenSurfacePixel> surface_pixels;

    /* Immutable grading, HDR display caps, and accessibility guards */
    TkArenaGradePreset         arena_grade = {};
    TkHdrDisplayCaps           display_caps = {};
    TkHdrRequest               hdr_request  = {};
    TkPhotoAccessibilityGuards accessibility;

    bool is_valid() const noexcept;
};

/* =========================================================================
 * Part 1: Player Paused Photo Mode (TkPhotoMode)
 * ========================================================================= */

enum class TkPhotoWipeMode : uint32_t {
    Off             = 0, /* Full Remaster */
    VerticalSplit   = 1, /* Left = Original (< wipe_pos), Right = Remaster (>= wipe_pos) */
    HorizontalSplit = 2, /* Top = Original (< wipe_pos), Bottom = Remaster (>= wipe_pos) */
    SideBySide      = 3  /* Left pane = Original, Right pane = Remaster (matched framing) */
};

enum TkPhotoResetReasonBits : uint32_t {
    TK_PHOTO_RESET_NONE       = 0u,
    TK_PHOTO_RESET_ENTER      = 1u << 0,
    TK_PHOTO_RESET_WIPE_MODE  = 1u << 1,
    TK_PHOTO_RESET_WIPE_POS   = 1u << 2,
    TK_PHOTO_RESET_EXPOSURE   = 1u << 3,
    TK_PHOTO_RESET_SNAPSHOT   = 1u << 4,
    TK_PHOTO_RESET_MANUAL     = 1u << 5
};

struct TkPhotoConvergenceMetrics {
    uint32_t accum_spp               = 0u;
    uint32_t last_checkpoint_spp     = 0u;  /* 0, 256, 512, 1024, 2048, ... */
    uint32_t next_checkpoint_spp     = kPhotoDefaultMinSpp;
    uint32_t checkpoints_reached     = 0u;
    double   convergence_delta       = 1.0; /* Relative luminance delta vs prior doubling checkpoint */
    double   mean_pixel_variance     = 0.0; /* Estimator variance (scales ~ 1/SPP) */
    double   target_convergence_tol  = 0.01;
    bool     converged               = false;
    uint32_t reset_count             = 0u;
    uint32_t last_reset_reason       = TK_PHOTO_RESET_NONE;
    uint64_t total_primary_rays      = 0u;
    uint64_t total_visibility_rays   = 0u;
    uint64_t total_continuation_rays = 0u;
    double   mean_hdr_luminance      = 0.0;
};

struct TkPhotoComposeStats {
    uint32_t width                      = 0u;
    uint32_t height                     = 0u;
    uint32_t original_wipe_pixels       = 0u;
    uint32_t remaster_pixels            = 0u;
    uint32_t divider_pixels             = 0u;
    uint32_t hud_composited_pixels      = 0u;
    uint32_t flash_guard_clamped_pixels = 0u;
    uint32_t high_contrast_boost_pixels = 0u;
    float    effective_exposure_ev      = 0.0f;
    float    preserved_hud_inset_pct    = 0.0f;
    bool     hud_hidden                 = false;
    bool     flash_guard_active         = false;
};

struct TkPhotoComposedFrame {
    uint32_t                          width  = 0u;
    uint32_t                          height = 0u;
    std::vector<TkPtVec3>             linear_hdr_rgb; /* Linear HDR output (with wipe applied) */
    std::vector<TkTonemapOutputPixel> tonemapped;     /* Display-linear & encoded pixels */
    std::vector<uint8_t>              rgba8_srgb;     /* width * height * 4 for PNG export */
    TkHdrNegotiatedOutput             hdr_output = {};
    TkPhotoComposeStats               stats;
};

struct TkPhotoCaptureRequest {
    std::string captures_root_dir = kDefaultIgnoredCapturesRoot;
    std::string filename_stem; /* Optional; auto-generated with revision/arena/tick/spp if empty */
    bool        save_png          = true;
    bool        save_hdr          = true;
    bool        include_divider   = false; /* Clean captures hide divider line by default */
};

struct TkPhotoCaptureResult {
    bool        ok                = false;
    std::string error_message;
    std::string png_path;
    std::string hdr_path;
    size_t      png_bytes_written = 0u;
    size_t      hdr_bytes_written = 0u;
    uint32_t    captured_spp      = 0u;
    double      convergence_delta = 1.0;
};

/* Clean, zero-dependency image writers exposed for reuse and unit verification. */
bool write_png_rgba8(const std::string &file_path,
                     uint32_t width,
                     uint32_t height,
                     const uint8_t *rgba8,
                     const std::string &metadata_comment = std::string(),
                     size_t *out_bytes_written = nullptr,
                     std::string *out_error = nullptr);

bool write_radiance_hdr(const std::string &file_path,
                        uint32_t width,
                        uint32_t height,
                        const TkPtVec3 *linear_rgb,
                        float exposure_scale = 1.0f,
                        const std::string &metadata_comment = std::string(),
                        size_t *out_bytes_written = nullptr,
                        std::string *out_error = nullptr);

class TkPhotoMode {
public:
    TkPhotoMode() = default;
    ~TkPhotoMode();

    TkPhotoMode(const TkPhotoMode &) = delete;
    TkPhotoMode &operator=(const TkPhotoMode &) = delete;

    /* Enter paused Photo Mode on a deep-copied immutable frozen snapshot.
     * Never modifies guest RAM, saves, unlocks, combat camera, or input queue. */
    bool enter(const TkFrozenSceneSnapshot &snapshot,
               uint32_t max_bounces = TK_PT_DEFAULT_PROGRESSIVE_BOUNCES,
               double target_convergence_tol = 0.01,
               const TkGuestStateView *guest_verify = nullptr);

    /* Exit Photo Mode cleanly, releasing accumulation buffers and verifying
     * zero guest-state mutation if guest_verify is provided. */
    bool exit(const TkGuestStateView *guest_verify = nullptr,
              TkGuestImmutabilityReport *out_report = nullptr);

    bool is_active() const noexcept { return active_; }
    bool is_guest_paused() const noexcept { return active_; }
    bool suppress_guest_input_queue() const noexcept { return active_; }

    /* Live Original <-> Remaster split wipe controls (auto-resets SPP on change). */
    bool set_wipe_mode(TkPhotoWipeMode mode);
    bool set_wipe_pos(float pos_0_to_1);
    bool toggle_side_by_side();
    bool set_show_wipe_divider(bool show);

    TkPhotoWipeMode wipe_mode() const noexcept { return wipe_mode_; }
    float           wipe_pos() const noexcept { return wipe_pos_; }
    bool            show_wipe_divider() const noexcept { return show_wipe_divider_; }

    /* HUD hide toggle (does not disturb guest VRAM or progressive radiance). */
    bool set_hide_hud(bool hide);
    bool toggle_hide_hud();
    bool hide_hud() const noexcept { return hide_hud_; }

    /* Exposure control (auto-resets SPP on change; respects reduce_flashes guard). */
    bool  set_exposure_ev(float ev100);
    bool  reset_exposure();
    float requested_exposure_ev() const noexcept { return requested_exposure_ev_; }
    float effective_exposure_ev() const noexcept;

    /* Accessibility guards preserved verbatim from frozen snapshot. */
    const TkPhotoAccessibilityGuards &accessibility_guards() const noexcept {
        return snapshot_.accessibility;
    }

    /* Progressive linear HDR reference accumulation (256 -> 512 -> 1024 -> 2048+ SPP). */
    bool accumulate_samples(uint32_t batch_spp,
                            TkPhotoConvergenceMetrics *out_metrics = nullptr);

    bool accumulate_to_spp(uint32_t target_spp,
                           uint32_t batch_size = 64u,
                           TkPhotoConvergenceMetrics *out_metrics = nullptr);

    TkPhotoConvergenceMetrics convergence_metrics() const noexcept;

    /* Compose current accumulated HDR frame with wipe, grade, flash guard & HUD. */
    bool compose_display_frame(TkPhotoComposedFrame *out_frame,
                               bool override_hide_divider = false) const;

    /* Save clean PNG and/or linear Radiance HDR capture to local ignored folder. */
    TkPhotoCaptureResult save_capture(const TkPhotoCaptureRequest &req) const;

    /* Read-only access to the frozen immutable snapshot & receipt. */
    const TkFrozenSceneSnapshot      &frozen_snapshot() const noexcept { return snapshot_; }
    const TkGuestImmutabilityReceipt &guest_receipt() const noexcept { return guest_receipt_; }
    const std::vector<TkPtPixelOutput> &resolved_hdr_pixels() const noexcept {
        return resolved_pixels_;
    }

private:
    void reset_progressive_accumulation(uint32_t reason_bits);
    TkPtSceneSignature build_scene_signature() const noexcept;
    TkPtScene          build_pt_scene_view() const noexcept;

    bool                         active_                = false;
    TkFrozenSceneSnapshot        snapshot_;
    TkGuestImmutabilityReceipt   guest_receipt_;
    TkHdrNegotiatedOutput        hdr_output_            = {};

    TkPhotoWipeMode              wipe_mode_             = TkPhotoWipeMode::Off;
    TkPhotoWipeMode              prev_non_sbs_wipe_     = TkPhotoWipeMode::VerticalSplit;
    float                        wipe_pos_              = 0.5f;
    bool                         show_wipe_divider_     = true;
    bool                         hide_hud_              = false;
    float                        requested_exposure_ev_ = 0.0f;

    TkPtProgressiveRef           progressive_           = {};
    bool                         progressive_init_      = false;
    uint32_t                     max_bounces_           = TK_PT_DEFAULT_PROGRESSIVE_BOUNCES;
    double                       target_tol_            = 0.01;
    uint32_t                     checkpoints_reached_   = 0u;
    uint32_t                     photo_reset_count_     = 0u;
    uint32_t                     last_reset_reason_     = TK_PHOTO_RESET_NONE;
    uint64_t                     total_primary_rays_    = 0u;
    uint64_t                     total_visibility_rays_ = 0u;
    uint64_t                     total_cont_rays_       = 0u;
    std::vector<TkPtPixelOutput> resolved_pixels_;
};

/* =========================================================================
 * Part 2: Developer-Only Frozen-Scene Lighting & Seam Inspector
 *         STRICTLY GATED BY #if TK_DEV_INSPECTOR (Compiled out in release!)
 * ========================================================================= */

#if TK_DEV_INSPECTOR

enum class TkDevSoloView : uint32_t {
    None           = 0,
    DirectOnly     = 1,
    IndirectOnly   = 2,
    SpecularOnly   = 3,
    VisibilityOnly = 4,
    Normals        = 5,
    Albedo         = 6,
    Roughness      = 7,
    Wireframe      = 8,
    IdMask         = 9,
    RawNoDenoise   = 10
};

const char *dev_solo_view_token(TkDevSoloView view) noexcept;

enum class TkDevIdMaskChannel : uint32_t {
    Combined   = 0, /* Distinct colour per (instance_id, face_id, material_id) */
    InstanceId = 1,
    FaceId     = 2,
    MaterialId = 3
};

/* M3 Seam Investigation Order toggles (remaster.md line 199). */
struct TkDevSeamToggles {
    bool     disable_filtering           = false; /* Nearest-only sampling (expose palette/gutter/mip bleed) */
    bool     disable_perspective         = false; /* Affine UV interpolation (expose affine swimming) */
    bool     disable_position_correction = false; /* Integer pixel vertex snap (expose PS1 wobble/cracks) */
    bool     impossible_bg_color         = false; /* Vivid impossible magenta BG (expose cracks/open limb gaps) */
    bool     flat_solid_color            = false; /* Solid grey surface (distinguish geometry crack vs bad texel) */
    TkPtVec3 impossible_bg_rgb           = {1.0f, 0.0f, 1.0f};
};

/* Developer-only material override (never mutates extracted base). */
struct TkDevMaterialOverride {
    bool     override_albedo    = false;
    TkPtVec3 albedo             = {0.5f, 0.5f, 0.5f};
    bool     override_roughness = false;
    float    roughness          = 0.5f;
    bool     override_metallic  = false;
    float    metallic           = 0.0f;
    bool     override_wetness   = false;
    float    blood_wetness      = 0.0f;
    bool     override_emission  = false;
    TkPtVec3 emission           = {0.0f, 0.0f, 0.0f};
};

/* Surface material pick result at (pixel_x, pixel_y). */
struct TkDevSurfacePick {
    bool     hit                  = false;
    uint32_t pixel_x              = 0u;
    uint32_t pixel_y              = 0u;
    uint64_t instance_id          = 0u;
    uint32_t face_id              = 0u;
    uint32_t material_id          = 0u;
    uint32_t limb_id              = 0u;
    uint64_t vertex_keys[3]       = {0u, 0u, 0u};
    TkPtVec3 world_pos            = {0.0f, 0.0f, 0.0f};
    TkPtVec3 geom_normal          = {0.0f, 0.0f, 0.0f};
    TkPtVec3 shading_normal       = {0.0f, 0.0f, 0.0f};
    TkPtVec3 effective_albedo     = {0.0f, 0.0f, 0.0f};
    float    effective_roughness  = 0.0f;
    float    effective_metallic   = 0.0f;
    float    linear_depth         = 0.0f;
    bool     has_material_override = false;
    bool     has_valid_pgxp_w     = true;
};

/* Adjacent-pixel M3 seam comparison diagnostic (shared endpoints / crack check). */
struct TkDevSeamEdgeComparison {
    TkDevSurfacePick pixel_a;
    TkDevSurfacePick pixel_b;
    bool             uncovered_crack_detected  = false;
    bool             different_faces           = false;
    bool             different_instances       = false;
    uint32_t         shared_vertex_key_count   = 0u;
    bool             missing_pgxp_w_provenance = false;
    std::string      diagnosis;
};

/* Developer-only diagnostic render output. */
struct TkDevRenderOutput {
    uint32_t              width                         = 0u;
    uint32_t              height                        = 0u;
    TkDevSoloView         solo_view                     = TkDevSoloView::None;
    TkDevSeamToggles      seam_toggles                  = {};
    bool                  free_camera_used              = false;
    bool                  denoiser_bypassed             = false;
    bool                  active_filter_is_nearest      = false;
    bool                  perspective_correction_active = true;
    bool                  position_correction_active    = true;
    float                 effective_exposure_ev         = 0.0f;
    uint32_t              uncovered_pixel_count         = 0u;
    uint32_t              wireframe_edge_pixel_count    = 0u;
    uint64_t              scene_generation              = 0u;
    std::vector<TkPtVec3> linear_rgb;  /* width * height */
    std::vector<uint8_t>  rgba8_srgb;  /* width * height * 4 */
};

class TkDevInspector {
public:
    static constexpr bool   kDeveloperOnly = true;
    static constexpr size_t kMaxUndoDepth  = 128u;

    TkDevInspector() = default;
    ~TkDevInspector() = default;

    TkDevInspector(const TkDevInspector &) = delete;
    TkDevInspector &operator=(const TkDevInspector &) = delete;

    /* Enter a frozen developer session on a deep copy of snapshot.
     * Optionally supply a reviewed arena override pack (separated from extracted base). */
    bool begin_frozen_session(const TkFrozenSceneSnapshot &snapshot,
                              const TkArenaLightingPack *reviewed_override = nullptr,
                              const TkGuestStateView *guest_verify = nullptr);

    /* Exit frozen session cleanly and verify zero guest/combat-camera mutation. */
    bool end_frozen_session(const TkGuestStateView *guest_verify = nullptr,
                            TkGuestImmutabilityReport *out_report = nullptr);

    bool is_active() const noexcept { return active_; }

    /* ---- Frozen-Copy Free Camera (NEVER mutates guest combat camera!) ---- */
    bool set_free_camera_enabled(bool enabled);
    bool is_free_camera_enabled() const noexcept { return free_camera_enabled_; }

    bool set_free_camera_pose(const TkPtVec3 &position,
                              float yaw_rad,
                              float pitch_rad,
                              float vfov_radians = 0.0f);
    bool move_free_camera_local(float forward_delta, float right_delta, float up_delta);
    bool reset_free_camera_to_combat();

    TkPtCamera        active_camera() const noexcept;
    const TkPtCamera &frozen_combat_camera() const noexcept { return snapshot_.combat_camera; }

    /* ---- Light Placement & Editing (All Push Full Undo/Redo State) ---- */
    bool add_emitter(const TkEmitterDesc &emitter);
    bool remove_emitter(const std::string &emitter_id);
    bool select_emitter(const std::string &emitter_id);
    const std::string &selected_emitter_id() const noexcept { return selected_emitter_id_; }

    bool move_emitter(const std::string &emitter_id, const TkVec3 &new_position);
    bool set_emitter_direction(const std::string &emitter_id, const TkVec3 &new_direction);
    bool set_emitter_color(const std::string &emitter_id, const TkVec3 &new_color_rgb);
    bool set_emitter_intensity(const std::string &emitter_id, float new_intensity);
    bool set_emitter_extent(const std::string &emitter_id, const TkVec2 &new_extent);
    bool set_emitter_falloff(const std::string &emitter_id, float radius, float exponent);
    bool set_emitter_shape(const std::string &emitter_id, TkEmitterType shape);
    bool set_emitter_bone_attachment(const std::string &emitter_id, const std::string &bone_name);
    bool set_emitter_affected_layers(const std::string &emitter_id, uint32_t layer_mask);
    bool set_emitter_casts_shadows(const std::string &emitter_id, bool casts_shadows);
    bool set_emitter_time_signal(const std::string &emitter_id, const TkTimeSignal &signal);

    /* Fog & colour grade overrides in local experiment layer. */
    bool upsert_fog_volume(const TkFogVolumeDesc &fog);
    bool set_colour_grade(const TkColourGradeConfig &grade);

    /* ---- Exposure Lock (Undoable) ---- */
    bool  set_exposure_lock(bool locked);
    bool  set_exposure_ev(float ev100);
    bool  is_exposure_locked() const noexcept { return working_pack_.exposure.locked; }
    float locked_exposure_ev() const noexcept { return working_pack_.exposure.ev100; }
    float resolve_effective_exposure(float proposed_auto_ev) const noexcept;

    /* ---- Surface Material Picker & Live Material Overrides ---- */
    TkDevSurfacePick pick_surface(uint32_t pixel_x, uint32_t pixel_y) const;
    TkDevSeamEdgeComparison compare_adjacent_pixels(uint32_t x0, uint32_t y0,
                                                    uint32_t x1, uint32_t y1) const;

    bool set_material_override(uint32_t material_id, const TkDevMaterialOverride &override_desc);
    bool clear_material_override(uint32_t material_id);
    const TkDevMaterialOverride *find_material_override(uint32_t material_id) const noexcept;

    /* ---- Full Undo / Redo Stack ---- */
    bool        can_undo() const noexcept { return !undo_stack_.empty(); }
    bool        can_redo() const noexcept { return !redo_stack_.empty(); }
    size_t      undo_depth() const noexcept { return undo_stack_.size(); }
    size_t      redo_depth() const noexcept { return redo_stack_.size(); }
    std::string peek_undo_label() const;
    std::string peek_redo_label() const;
    bool        undo();
    bool        redo();

    /* ---- Solo Views & M3 Seam-Isolation Toggles ---- */
    bool          set_solo_view(TkDevSoloView view);
    TkDevSoloView solo_view() const noexcept { return solo_view_; }

    bool               set_id_mask_channel(TkDevIdMaskChannel ch);
    TkDevIdMaskChannel id_mask_channel() const noexcept { return id_mask_channel_; }

    bool                    set_seam_toggles(const TkDevSeamToggles &toggles);
    bool                    set_disable_filtering(bool disable);
    bool                    set_disable_perspective(bool disable);
    bool                    set_disable_position_correction(bool disable);
    bool                    set_impossible_bg_color(bool enable);
    bool                    set_flat_solid_color(bool enable);
    const TkDevSeamToggles &seam_toggles() const noexcept { return seam_toggles_; }

    /* ---- Diagnostic Frame Render (Solo Views + M3 Seam Toggles + Live Lighting) ---- */
    bool render_diagnostic_frame(TkDevRenderOutput *out_frame, uint32_t spp = 4u) const;

    /* ---- Separated Layers & Live Diffs ---- */
    const TkArenaLightingPack &extracted_base_pack() const noexcept { return extracted_base_pack_; }
    const TkArenaLightingPack &reviewed_override_pack() const noexcept { return reviewed_override_pack_; }
    const TkArenaLightingPack &working_experiment_pack() const noexcept { return working_pack_; }
    uint64_t                   scene_generation() const noexcept { return scene_generation_; }

    std::vector<TkInspectorDiffEntry> compute_diff_vs_base() const;
    std::vector<TkInspectorDiffEntry> compute_diff_vs_reviewed() const;

    /* Strict isolation guard: verifies that exporting local developer state
     * NEVER targets settings.toml or any player config path. */
    bool export_local_experiment_summary(const std::string &output_path,
                                         std::string *out_error = nullptr) const;

private:
    struct UndoSnapshot {
        std::string                                        label;
        TkArenaLightingPack                                pack;
        std::unordered_map<uint32_t, TkDevMaterialOverride> material_overrides;
        std::string                                        selected_emitter_id;
    };

    void           push_undo_state(const std::string &label);
    TkEmitterDesc *find_emitter_mut(const std::string &emitter_id);
    void           build_effective_scene(std::vector<TkPtTriangle> &out_tris,
                                         std::vector<TkPtMaterial> &out_mats) const;

    bool                        active_              = false;
    TkFrozenSceneSnapshot       snapshot_;
    TkGuestImmutabilityReceipt  guest_receipt_;

    /* Three separated lighting layers (remaster.md M6) */
    TkArenaLightingPack         extracted_base_pack_;
    TkArenaLightingPack         reviewed_override_pack_;
    TkArenaLightingPack         working_pack_;

    std::unordered_map<uint32_t, TkDevMaterialOverride> material_overrides_;
    std::string                 selected_emitter_id_;

    std::vector<UndoSnapshot>   undo_stack_;
    std::vector<UndoSnapshot>   redo_stack_;

    /* Frozen-copy free camera (independent of immutable combat_camera) */
    bool                        free_camera_enabled_ = false;
    TkPtCamera                  free_camera_         = {};

    TkDevSoloView               solo_view_           = TkDevSoloView::None;
    TkDevIdMaskChannel          id_mask_channel_     = TkDevIdMaskChannel::Combined;
    TkDevSeamToggles            seam_toggles_        = {};
    uint64_t                    scene_generation_    = 1u;
};

#endif /* TK_DEV_INSPECTOR */

} // namespace tk::remaster

#endif /* TK_REMASTER_PHOTO_INSPECTOR_H */
