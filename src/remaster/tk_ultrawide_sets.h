/*
 * tk_ultrawide_sets.h — Thrill Kill Remaster (M4)
 * Clean-Room Data-Driven Ultrawide Open-Set Continuation, Edge-Guard,
 * Shot-Width Constraint, Vertical-FOV-Invariant Projection, and
 * 16:9-Centered HUD Safe Band Engine.
 *
 * Implements remaster.md Section "M4 · Widescreen without changing the
 * camera's decisions" (#1–#5 and Exit):
 *   - Covers all 10 playable arenas + Practice (11 stages total) for the
 *     verified Oct 1998 Full Uncensored disc (tk-us-19981013-uncensored).
 *   - Keyed by (arena_id, shot_class: fight_start | max_zoom_out |
 *     corner_crowd | rotated_cam | kill_closeup).
 *   - Resolves authored, strictly NON_PLAYABLE architectural continuation
 *     volumes (walls, grates, tile extensions, dark recesses, floor aprons,
 *     ceiling soffits) participating in visibility, shadow blocking, GI,
 *     and reflections with ZERO gameplay collision or AI perception changes,
 *     ZERO invented exits, ZERO mirrored fighters, and ZERO exposed voids.
 *   - Enforces per-(arena, shot_class) max_reviewed_aspect (4:3, 16:9,
 *     21:9, 32:9): any unreviewed or over-wide shot automatically constrains
 *     composition to its last reviewed width and increments
 *     incomplete_coverage_fallbacks.
 *   - Preserves vertical FOV identically across 4:3, 16:10, 16:9,
 *     2560x1080, 3440x1440, 5120x1440, and Fit via:
 *       tan(hFOV / 2) = tan(vFOV / 2) * effective_aspect
 *     leaving guest width 0x8009F7A8 and camera decisions untouched.
 *   - Computes centered 16:9 HUD safe band bounds on 21:9 / 32:9 / wide Fit
 *     displays while extending borders, flames, clears, and fades to the
 *     full effective composition canvas.
 *
 * Self-contained C++17 (zero external dependencies).
 */

#ifndef TK_ULTRAWIDE_SETS_H
#define TK_ULTRAWIDE_SETS_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace tk::remaster {

/* =========================================================================
 * Canonical Revision, Schema & Guest Invariant Constants
 * ========================================================================= */

inline constexpr uint32_t kUltrawideSetsSchemaVersion = 1u;
inline constexpr const char *kUltrawidePackType = "ultrawide_open_set_continuations";
inline constexpr const char *kUltrawideRevisionKey = "tk-us-19981013-uncensored";
inline constexpr const char *kUltrawideDiscProbeKey = "tk-us-uncensored-slus00752";
inline constexpr const char *kUltrawideRequiredDiscFp =
    "26c072b61ea27ed27bc2ddfea7d9f9f7a901a37b072914d72a60249460d22222";
inline constexpr const char *kUltrawideRuntimeTocFp =
    "26c072b61ea27ed27bc2ddfea7d9f9f7a901a37b072914d72a60249460d22222";
inline constexpr const char *kUltrawideDefaultJsonPath =
    "profiles/tk-us-19981013-uncensored/remaster/ultrawide_sets.json";

inline constexpr uint32_t kUltrawideArenaCount = 11u;
inline constexpr uint32_t kUltrawideShotClassCount = 5u;

/* Guest framing width global in Oct 1998 GAME.EXE (remaster.md M4 #2).
 * MUST remain completely untouched by ultrawide composition. */
inline constexpr uint32_t kGuestScreenWidthAddr = 0x8009F7A8u;
inline constexpr double kMaxHudInsetNorm = 0.125;

/* =========================================================================
 * Enumerations & Strict Non-Playable Pass / Collision Masks
 * ========================================================================= */

enum class ShotClass : uint32_t {
    FightStart  = 0u, /* "fight_start"  */
    MaxZoomOut  = 1u, /* "max_zoom_out" */
    CornerCrowd = 2u, /* "corner_crowd" */
    RotatedCam  = 3u, /* "rotated_cam"  */
    KillCloseup = 4u, /* "kill_closeup" */
    Count       = 5u
};

/* Explicit reviewed composition width tiers per (arena_id, shot_class). */
enum class AspectTier : uint32_t {
    Aspect4x3  = 0u, /* "4:3"  (4/3  = 1.3333...) */
    Aspect16x9 = 1u, /* "16:9" (16/9 = 1.7777...) */
    Aspect21x9 = 2u, /* "21:9" (21:9-class: 2520x1080 .. 3840x1600, nominal 64/27) */
    Aspect32x9 = 3u  /* "32:9" (32/9 = 3.5555...) */
};

/* Player-selected display aspect request (mirrors TkAspectMode). */
enum class DisplayAspectRequest : uint32_t {
    Aspect4x3  = 0u,
    Aspect16x9 = 1u,
    Aspect21x9 = 2u,
    Aspect32x9 = 3u,
    Fit        = 4u
};

/* Fight HUD safe-band policy (mirrors TkHudSafeWidth; defaults to 16:9 centered). */
enum class HudSafeBandPolicy : uint32_t {
    Safe16x9   = 0u,
    Safe4x3    = 1u,
    Safe21x9   = 2u,
    FullCanvas = 3u
};

/* Authored continuation geometry families (remaster.md M4 #4). */
enum class ContinuationKind : uint32_t {
    WallContinuation = 0u, /* "wall_continuation" */
    GrateExtension   = 1u, /* "grate_extension"   */
    TileExtension    = 2u, /* "tile_extension"    */
    DarkRecess       = 3u, /* "dark_recess"       */
    FloorApron       = 4u, /* "floor_apron"       */
    CeilingSoffit    = 5u, /* "ceiling_soffit"    */
    PerimeterBaffle  = 6u  /* "perimeter_baffle"  */
};

/* Spatial attachment edge of a continuation volume relative to the playable set. */
enum class ContinuationSide : uint32_t {
    Left        = 0u,
    Right       = 1u,
    RearLeft    = 2u,
    RearRight   = 3u,
    RearCenter  = 4u,
    FrontLeft   = 5u,
    FrontRight  = 6u,
    FrontCenter = 7u,
    FloorWing   = 8u,
    Overhead    = 9u
};

/* Collision role tag: continuation sets are STRICTLY NON_PLAYABLE. */
enum class CollisionRole : uint32_t {
    NonPlayable = 0u /* "NON_PLAYABLE" — only permitted role for continuation geometry */
};

/* Pass participation bitmask for continuation meshes & occluders. */
enum ContinuationPassFlags : uint32_t {
    kUwPassNone              = 0u,
    kUwPassPrimaryVisibility = 1u << 0u, /* Rendered in primary/wide camera pass */
    kUwPassWideVisibility    = 1u << 1u, /* Rendered in widened side wings */
    kUwPassShadowBlocking    = 1u << 2u, /* Casts shadows & seals off-set light leaks */
    kUwPassGiBounce          = 1u << 3u, /* Participates in RT/PT/probe GI bounce */
    kUwPassReflection        = 1u << 4u, /* Visible in glossy/wet/metal reflections */

    /* Strictly forbidden gameplay bits: validator rejects any volume setting these. */
    kUwPassGameplayCollision = 1u << 16u,
    kUwPassAiPerception      = 1u << 17u,

    kUwPassForbiddenGameplayMask = kUwPassGameplayCollision | kUwPassAiPerception,
    kUwPassRequiredOpticalMask   = kUwPassPrimaryVisibility | kUwPassWideVisibility |
                                   kUwPassShadowBlocking | kUwPassGiBounce,
    kUwPassDefaultContinuation   = kUwPassPrimaryVisibility | kUwPassWideVisibility |
                                   kUwPassShadowBlocking | kUwPassGiBounce |
                                   kUwPassReflection
};

/* =========================================================================
 * Lightweight Geometry & Rect Types
 * ========================================================================= */

struct UwVec3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

struct UwRectI {
    int32_t x = 0;
    int32_t y = 0;
    int32_t w = 0;
    int32_t h = 0;
};

struct UwRectF {
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;
};

/* =========================================================================
 * Continuation Volume, Triangulated Mesh, Occluder & Arena Set Records
 * ========================================================================= */

struct ContinuationVolume {
    std::string id;
    ContinuationKind kind = ContinuationKind::WallContinuation;
    ContinuationSide side = ContinuationSide::Left;
    std::string surface_profile = "wet_stone";

    UwVec3 bounds_min{};
    UwVec3 bounds_max{};

    UwVec3 albedo_rgb{0.12, 0.12, 0.12};
    float roughness = 0.72f;
    float metallic = 0.0f;
    bool alpha_cutout = false;
    bool double_sided = true;

    uint32_t pass_flags = kUwPassDefaultContinuation;
    CollisionRole collision_role = CollisionRole::NonPlayable;

    /* Explicit M4 #4 safety contracts (enforced at load AND resolve time). */
    bool non_playable = true;
    bool alters_gameplay_collision = false;
    bool alters_ai_perception = false;
    bool invented_exit = false;
    bool mirrors_fighters = false;

    std::string architectural_note;
};

struct ContinuationVertex {
    float pos[3] = {0.0f, 0.0f, 0.0f};
    float normal[3] = {0.0f, 1.0f, 0.0f};
    float uv[2] = {0.0f, 0.0f};
};

struct ContinuationMesh {
    std::string volume_id;
    ContinuationKind kind = ContinuationKind::WallContinuation;
    std::string surface_profile;
    uint32_t pass_flags = kUwPassDefaultContinuation;
    CollisionRole collision_role = CollisionRole::NonPlayable;
    bool non_playable = true;
    bool alters_gameplay_collision = false;
    bool alters_ai_perception = false;
    UwVec3 bounds_min{};
    UwVec3 bounds_max{};
    UwVec3 albedo_rgb{0.12, 0.12, 0.12};
    float roughness = 0.72f;
    float metallic = 0.0f;
    bool alpha_cutout = false;
    std::vector<ContinuationVertex> vertices;
    std::vector<uint32_t> indices;
};

struct ContinuationOccluder {
    std::string volume_id;
    ContinuationKind kind = ContinuationKind::WallContinuation;
    UwVec3 bounds_min{};
    UwVec3 bounds_max{};
    uint32_t pass_flags = kUwPassDefaultContinuation;
    CollisionRole collision_role = CollisionRole::NonPlayable;
    bool alpha_cutout = false;
    bool blocks_visibility = true;
    bool blocks_shadows = true;
    bool blocks_gi_leaks = true;
    bool non_playable = true;
    bool alters_gameplay_collision = false;
    bool alters_ai_perception = false;
};

struct ShotCameraPreset {
    UwVec3 eye{0.0, 2.4, 8.2};
    UwVec3 target{0.0, 1.2, 0.0};
    UwVec3 up{0.0, 1.0, 0.0};
    double vfov_deg = 45.0;
};

struct ShotContinuationSpec {
    ShotClass shot_class = ShotClass::FightStart;
    AspectTier max_reviewed_aspect = AspectTier::Aspect4x3;
    bool reviewed = false;
    std::string review_status = "unreviewed";
    ShotCameraPreset reference_camera{};
    std::vector<std::string> volume_ids;
    std::vector<ContinuationVolume> inline_volumes;
};

struct ArenaUltrawideSet {
    std::string arena_id;
    std::string display_name;
    uint32_t pilot_rank = 0u; /* 1 = Sewer of Styx, 2 = Dante's Cage, 0 = other */
    std::string architectural_style;

    /* Playable combat ring bounds (continuation volumes MUST NOT intrude). */
    UwVec3 playable_bounds_min{-5.5, 0.0, -5.5};
    UwVec3 playable_bounds_max{5.5, 5.4, 5.5};

    /* Original 4:3 PS1 open-set visual walls (before ultrawide continuation). */
    UwVec3 original_set_min{-5.5, 0.0, -5.5};
    UwVec3 original_set_max{5.5, 5.4, 2.8};
    bool original_has_front_wall = false;

    std::vector<ContinuationVolume> volumes;
    std::array<ShotContinuationSpec, static_cast<size_t>(ShotClass::Count)> shots{};
    std::array<bool, static_cast<size_t>(ShotClass::Count)> has_shot{};
};

/* =========================================================================
 * Composition Request, HUD Safe Band, Resolution & Void Audit Records
 * ========================================================================= */

struct CompositionRequest {
    std::string arena_id;
    ShotClass shot_class = ShotClass::FightStart;
    uint32_t out_width = 1920u;
    uint32_t out_height = 1080u;
    uint32_t guest_ref_width = 512u;  /* Oct 1998 modes: 512x240, 640x240, 320x240 */
    uint32_t guest_ref_height = 240u;
    DisplayAspectRequest aspect_request = DisplayAspectRequest::Aspect16x9;
    HudSafeBandPolicy hud_policy = HudSafeBandPolicy::Safe16x9;
    double hud_inset_norm = 0.0;
    double vfov_rad = 0.7853981633974483; /* 45 degrees */
    bool remaster_enabled = true;
};

struct HudSafeBandResult {
    UwRectI safe_169_band{};      /* Centered 16:9 band inside effective canvas */
    UwRectF safe_169_band_f{};
    UwRectI hud_safe_band{};      /* Active HUD safe band honoring hud_policy */
    UwRectF hud_safe_band_f{};
    UwRectI top_meter_row{};      /* 4-player top name+meter row inside hud_safe_band */
    std::array<UwRectI, 4> player_meter_slots{}; /* P1..P4 in strict left-to-right order */
    UwRectI full_canvas_fx_bounds{}; /* Borders, flames, clears, fades -> full canvas */
    bool centered_169_active = false;
    double center_offset_error_px = 0.0;
};

struct ResolvedUltrawideComposition {
    bool valid = false;
    std::string arena_id;
    ShotClass shot_class = ShotClass::FightStart;
    bool arena_found = false;
    bool shot_reviewed = false;
    AspectTier max_reviewed_aspect = AspectTier::Aspect4x3;

    /* Aspect ratio & shot-width constraint outcome (remaster.md M4 #4). */
    double drawable_aspect = 4.0 / 3.0;
    double requested_aspect = 4.0 / 3.0;
    double effective_aspect = 4.0 / 3.0;
    bool clamped_to_reviewed_width = false;
    std::string clamp_reason;
    uint64_t incomplete_coverage_fallback_seq = 0u;

    /* Vertical-FOV-invariant projection math (remaster.md M4 #2). */
    double vfov_rad = 0.0;
    double hfov_43_rad = 0.0;
    double hfov_effective_rad = 0.0;
    double reveal_factor = 1.0;
    double guest_par = 1.0;
    double central_43_scale_x = 1.0;
    double central_43_scale_y = 1.0;
    double circle_aspect_ratio = 1.0;
    bool guest_width_untouched = true;

    /* Output pixel geometry. */
    UwRectI drawable_rect{};
    UwRectI effective_canvas{};
    UwRectF effective_canvas_f{};
    UwRectI safe_43_rect{};
    UwRectI wing_left{};
    UwRectI wing_right{};
    UwRectI constraint_pillar_left{};
    UwRectI constraint_pillar_right{};
    UwRectI outer_letter_top{};
    UwRectI outer_letter_bottom{};

    /* Centered 16:9 HUD safe band (remaster.md M4 #5). */
    HudSafeBandResult hud{};

    /* Resolved non-playable continuation geometry & occluders. */
    std::vector<ContinuationVolume> active_volumes;
    std::vector<ContinuationMesh> meshes;
    std::vector<ContinuationOccluder> occluders;

    /* Enforced M4 #4 safety invariants across every resolved volume. */
    bool all_non_playable = true;
    bool zero_gameplay_collision_mutation = true;
    bool zero_ai_perception_mutation = true;
    bool zero_invented_exits = true;
    bool zero_mirrored_fighters = true;
};

struct VoidExposureReport {
    uint32_t grid_cols = 0u;
    uint32_t grid_rows = 0u;
    uint32_t total_rays = 0u;
    uint32_t wing_rays = 0u;
    uint32_t hit_playable_set_rays = 0u;
    uint32_t hit_continuation_rays = 0u;
    uint32_t exposed_void_rays = 0u;
    uint32_t wing_void_rays = 0u;
    double void_fraction = 0.0;
    bool void_free = false;
    bool continuation_intrudes_playable_zone = false;
};

struct CoverageSummary {
    uint32_t total_arenas = 0u;
    uint32_t total_shot_slots = 0u;
    uint32_t reviewed_32_9 = 0u;
    uint32_t reviewed_21_9 = 0u;
    uint32_t reviewed_16_9 = 0u;
    uint32_t reviewed_4_3 = 0u;
    uint32_t unreviewed = 0u;
    uint64_t incomplete_coverage_fallbacks = 0u;
};

/* =========================================================================
 * Enum / String Helpers & Exact M4 Math Utilities
 * ========================================================================= */

const char *shot_class_to_string(ShotClass shot) noexcept;
bool parse_shot_class(const std::string &token, ShotClass &out) noexcept;

const char *aspect_tier_to_string(AspectTier tier) noexcept;
bool parse_aspect_tier(const std::string &token, AspectTier &out) noexcept;
double aspect_tier_nominal_ratio(AspectTier tier) noexcept;
double aspect_tier_max_permitted_ratio(AspectTier tier) noexcept;
bool aspect_exceeds_tier(double aspect_ratio, AspectTier max_tier) noexcept;

const char *display_aspect_request_to_string(DisplayAspectRequest req) noexcept;

const char *continuation_kind_to_string(ContinuationKind kind) noexcept;
bool parse_continuation_kind(const std::string &token, ContinuationKind &out) noexcept;

const char *continuation_side_to_string(ContinuationSide side) noexcept;
bool parse_continuation_side(const std::string &token, ContinuationSide &out) noexcept;

const char *collision_role_to_string(CollisionRole role) noexcept;
bool parse_collision_role(const std::string &token, CollisionRole &out) noexcept;

/* Exact M4 #2 horizontal FOV preserving vertical FOV:
 *   tan(hFOV / 2) = tan(vFOV / 2) * effective_aspect */
double compute_hfov_rad(double vfov_rad, double effective_aspect) noexcept;

/* Inverse check: recovers vertical FOV from (hFOV, effective_aspect). */
double compute_vfov_from_hfov_rad(double hfov_rad, double effective_aspect) noexcept;

/* Derives vertical FOV from PS1 guest framebuffer height and GTE projection H. */
double compute_vfov_from_ps1_geom_h(uint32_t guest_ref_height, double geom_h) noexcept;

/* Computes centered 16:9 HUD safe band, 4-player top meter row, and full-canvas FX bounds. */
HudSafeBandResult compute_hud_safe_band(const UwRectI &effective_canvas,
                                        HudSafeBandPolicy policy,
                                        double hud_inset_norm) noexcept;

/* Projects a world-space point using the exact vFOV-invariant ultrawide frustum
 * into effective_canvas pixel coordinates (returns false if behind camera). */
bool project_world_point_px(const ShotCameraPreset &cam,
                            double vfov_rad,
                            double effective_aspect,
                            const UwRectI &effective_canvas,
                            const UwVec3 &world_pt,
                            double &out_px,
                            double &out_py,
                            double &out_ndc_x,
                            double &out_ndc_y) noexcept;

/* Checks whether a continuation AABB intrudes into the playable combat interior. */
bool aabb_intrudes_playable_interior(const UwVec3 &vol_min,
                                     const UwVec3 &vol_max,
                                     const UwVec3 &play_min,
                                     const UwVec3 &play_max,
                                     double eps = 1e-4) noexcept;

/* Validates every M4 #4 architectural & non-playable safety rule on a single volume. */
bool validate_continuation_volume(const ContinuationVolume &vol,
                                  const UwVec3 &playable_min,
                                  const UwVec3 &playable_max,
                                  std::string *err_out = nullptr);

/* Builds a 24-vertex / 36-index watertight box mesh with world-space UVs. */
ContinuationMesh build_volume_mesh(const ContinuationVolume &vol);

/* Builds a visibility / shadow / GI occluder descriptor (strictly NON_PLAYABLE). */
ContinuationOccluder build_volume_occluder(const ContinuationVolume &vol);

/* =========================================================================
 * UltrawideSetRegistry — Loader, Resolver, Constraint Engine & Void Auditor
 * ========================================================================= */

class UltrawideSetRegistry {
public:
    /* Initializes with compiled clean-room defaults for all 11 stages. */
    UltrawideSetRegistry();

    /* Resets catalog to built-in compiled defaults (all 10 arenas + Practice). */
    void load_builtin_defaults();

    /* Parses & strictly validates ultrawide_sets.json from disk.
     * Atomic: on failure, existing valid catalog remains untouched. */
    bool load_from_json_file(const std::string &path, std::string *err_out = nullptr);

    /* Parses & strictly validates ultrawide_sets.json from an in-memory string. */
    bool load_from_json_string(const std::string &json_text, std::string *err_out = nullptr);

    bool loaded_from_json() const noexcept { return loaded_from_json_; }
    uint64_t content_hash() const noexcept { return content_hash_; }
    size_t arena_count() const noexcept { return arenas_.size(); }
    std::vector<std::string> arena_ids() const;

    const ArenaUltrawideSet *find_arena(const std::string &arena_id) const;
    const ShotContinuationSpec *find_shot(const std::string &arena_id, ShotClass shot) const;

    /* Resolves effective aspect (clamping unreviewed/over-wide shots to their
     * last reviewed width and incrementing incomplete_coverage_fallbacks),
     * computes vFOV-invariant hFOV, 16:9-centered HUD safe band, and builds
     * all non-playable continuation meshes & occluders. */
    ResolvedUltrawideComposition resolve(const CompositionRequest &req);

    /* Traces a dense 3D camera frustum ray grid across the effective composition
     * width against the original PS1 open set + optional continuation occluders
     * to prove zero void exposure (alpha_cutout grates do NOT mask voids). */
    VoidExposureReport verify_void_exposure(const ResolvedUltrawideComposition &comp,
                                            const ShotCameraPreset &camera,
                                            bool include_continuations = true,
                                            uint32_t grid_cols = 33u,
                                            uint32_t grid_rows = 17u) const;

    /* Verifies camera eye is outside all continuation volumes and has an
     * unobstructed line-of-sight to camera.target. */
    bool verify_camera_unobstructed(const ResolvedUltrawideComposition &comp,
                                    const ShotCameraPreset &camera) const;

    uint64_t incomplete_coverage_fallbacks() const noexcept {
        return incomplete_coverage_fallbacks_;
    }
    uint64_t incomplete_coverage_fallbacks_for(const std::string &arena_id,
                                               ShotClass shot) const;
    void reset_fallback_counters() noexcept;
    CoverageSummary coverage_summary() const;

private:
    std::vector<ArenaUltrawideSet> arenas_;
    std::unordered_map<std::string, size_t> index_by_arena_;
    bool loaded_from_json_ = false;
    uint64_t content_hash_ = 0u;

    uint64_t incomplete_coverage_fallbacks_ = 0u;
    std::unordered_map<std::string, uint64_t> fallbacks_by_key_;
};

} /* namespace tk::remaster */

#endif /* TK_ULTRAWIDE_SETS_H */
