/*
 * tk_blood_gore.h — Thrill Kill Remaster (M9)
 * GPU-Driven Blood, Persistent Sparse Surface Flow, Non-Overlapping Actor
 * Damage UV Charts, Finisher Choreography (11 K*.BIN + PRACTICE.BIN),
 * Integrated Wet Light Response, and Bounded Stage Atmosphere.
 *
 * Target disc: Thrill Kill (U) [SLUS-00752] Full Uncensored (1998-10-13)
 *              tk-us-19981013-uncensored
 *
 * Design invariants:
 *   1. Consumes committed TkImpactEvents strictly once at exact sampled guest
 *      timestamps (never triggered by whiffs, blocks, unverified contacts, or
 *      repeated host presents).
 *   2. Guest BLOOD = OFF immediately stops emission and clears 100% of added
 *      airborne spray, ribbons, fragments, floor/wall stains, trails, actor
 *      wounds, cut caps, and wet reflection contributions.
 *   3. Fixed 1/120 s simulation stepping on the authoritative guest timeline;
 *      freezes on hit-stop and pause; interpolates existing particle/ribbon/
 *      fragment poses for high-FPS/uncapped frames without advancing faster or
 *      duplicating drops.
 *   4. Camera cuts clear temporal image history ONLY while preserving 100% of
 *      physical stains and actor wounds; round/rematch/Practice resets cleanly
 *      recycle all pools with zero residue.
 *   5. Hard-enforced relevance-budgeted pools with per-fighter + finisher
 *      reservation and ordered graceful degradation:
 *        16,384 airborne drops (strictly excluded from TLAS)
 *           256 tapering mesh ribbons
 *            64 large rigid fragments
 *         4 x 1024^2 RGBA8 actor damage maps (16 MiB total)
 *   6. Sparse tile-based floor/wall stain atlas clipped by receiver ID, normal
 *      angle, and face group; active-tile thin-film advection conserves volume,
 *      biases along grout/bars, pins thin edges, spawns ledge drips, transfers
 *      bounded boot/hand prints, and dries gloss before dark-red pigment.
 *   7. Per-actor disjoint auxiliary damage UV charts + bone-local wound anchors
 *      eliminate mirrored or sliding wounds across crouches, throws, spins,
 *      off-screen travel, and costume swaps.
 *   8. Finisher choreography keyed to (overlay_hash, overlay_gen, killer,
 *      victim, beat_id) across all 11 K*.BIN overlays and PRACTICE.BIN at
 *      0x800EEC90; switches severed caps/anchors/masks atomically on confirmed
 *      beats only (never inferred from a camera-hidden limb).
 *   9. Integrated thickness-dependent dark-red absorption + wet rim + roughness
 *      drop feeds raster, RT, and PT shaders without glowing under Sewer green.
 *  10. Bounded per-arena volumetric atmosphere with depth-aware bilateral
 *      upsampling and zero silhouette/HUD bleed; lens dirt, chromatic
 *      aberration, gameplay DoF, motion blur, and lens splatter strictly OFF
 *      by default.
 */

#ifndef TK_BLOOD_GORE_H
#define TK_BLOOD_GORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Hard Remaster M9 Pool & Memory Budgets
 * ========================================================================= */

#define TK_BLOOD_SIM_HZ                      120u
#define TK_BLOOD_SIM_DT_SEC                  (1.0f / 120.0f)

#define TK_BLOOD_MAX_DROPS                   16384u
#define TK_BLOOD_MAX_RIBBONS                 256u
#define TK_BLOOD_RIBBON_NODES                12u
#define TK_BLOOD_MAX_FRAGMENTS               64u
#define TK_BLOOD_MAX_IMPACT_PULSES           64u

#define TK_BLOOD_MAX_ACTOR_SLOTS             4u
#define TK_BLOOD_ACTOR_MAP_DIM               1024u
#define TK_BLOOD_ACTOR_MAP_BYTES             (TK_BLOOD_ACTOR_MAP_DIM * TK_BLOOD_ACTOR_MAP_DIM * 4u)
#define TK_BLOOD_TOTAL_ACTOR_MAP_BYTES       (TK_BLOOD_MAX_ACTOR_SLOTS * TK_BLOOD_ACTOR_MAP_BYTES) /* 16 MiB */

#define TK_BLOOD_ACTOR_PART_COUNT            16u
#define TK_BLOOD_PART_CHART_COLS             4u
#define TK_BLOOD_PART_CHART_ROWS             4u
#define TK_BLOOD_PART_CHART_CELL_PX          (TK_BLOOD_ACTOR_MAP_DIM / TK_BLOOD_PART_CHART_COLS) /* 256 px */
#define TK_BLOOD_PART_CHART_GUTTER_PX        4u

/* Per-fighter and finisher pool reservations (sum == exact hard caps). */
#define TK_BLOOD_RESERVE_DROPS_PER_FIGHTER   2048u /* 4 * 2048 = 8192 */
#define TK_BLOOD_RESERVE_DROPS_FINISHER      4096u /* + 4096 = 12288; 4096 shared */
#define TK_BLOOD_RESERVE_RIBBONS_PER_FIGHTER 32u   /* 4 * 32 = 128 */
#define TK_BLOOD_RESERVE_RIBBONS_FINISHER    64u   /* + 64 = 192; 64 shared */
#define TK_BLOOD_RESERVE_FRAGS_PER_FIGHTER   8u    /* 4 * 8 = 32 */
#define TK_BLOOD_RESERVE_FRAGS_FINISHER      24u   /* + 24 = 56; 8 shared */

/* Sparse floor/wall stain atlas parameters. */
#define TK_BLOOD_MAX_STAIN_TILES             512u
#define TK_BLOOD_TILE_DIM                    16u
#define TK_BLOOD_TILE_CELLS                  (TK_BLOOD_TILE_DIM * TK_BLOOD_TILE_DIM)
#define TK_BLOOD_TILE_TEXEL_SIZE_M           0.04f /* 4 cm per thin-film cell -> 64 cm tile */

/* Verified OPTIONS sprite indices (tk-us-19981013-uncensored, remaster.md M9.1). */
#define TK_OPTIONS_SPRITE_BLOOD              99u
#define TK_OPTIONS_SPRITE_ON                 101u
#define TK_OPTIONS_SPRITE_OFF                102u

/* Verified shared overlay destination at 0x800EEC90 (11 K*.BIN + PRACTICE.BIN). */
#define TK_BLOOD_OVERLAY_BASE_ADDR           0x800EEC90u
#define TK_BLOOD_OVERLAY_MAX_END_ADDR        0x800F44C0u /* KAPE.BIN end exclusive */
#define TK_BLOOD_OVERLAY_CATALOG_COUNT       12u         /* 11 kill files + PRACTICE.BIN */
#define TK_BLOOD_SHA256_HEX_LEN              65u

/* Checkpoint capacity. */
#define TK_BLOOD_CHECKPOINT_MAX_EVENTS       1024u
#define TK_BLOOD_CHECKPOINT_MAGIC            0x544B4239u /* 'TKB9' */
#define TK_BLOOD_CHECKPOINT_VERSION          1u

/* Bounded stage atmosphere volume limit. */
#define TK_ATMO_MAX_VOLUMES                  16u

/* =========================================================================
 * Core Enumerations
 * ========================================================================= */

typedef enum TkBloodImpactPhase {
    TK_BLOOD_IMPACT_PHASE_UNKNOWN              = 0,
    TK_BLOOD_IMPACT_PHASE_WHIFF                = 1,
    TK_BLOOD_IMPACT_PHASE_BLOCKED              = 2,
    TK_BLOOD_IMPACT_PHASE_CONFIRMED_HURT       = 3,
    TK_BLOOD_IMPACT_PHASE_CONFIRMED_FINISHER   = 4,
    TK_BLOOD_IMPACT_PHASE_CONFIRMED_FALL_POOL  = 5,
    TK_BLOOD_IMPACT_PHASE_CONFIRMED_STEP       = 6
} TkBloodImpactPhase;

typedef enum TkBloodImpactProfile {
    TK_BLOOD_IMPACT_PROFILE_TANGENTIAL_FAN     = 0,
    TK_BLOOD_IMPACT_PROFILE_COMPACT_HEAVY      = 1,
    TK_BLOOD_IMPACT_PROFILE_THIN_DRAG_STREAK   = 2,
    TK_BLOOD_IMPACT_PROFILE_FINISHER_GUSH      = 3,
    TK_BLOOD_IMPACT_PROFILE_BOOT_TRANSFER      = 4
} TkBloodImpactProfile;

typedef enum TkEventSubmitResult {
    TK_EVENT_ACCEPTED                    = 0,
    TK_EVENT_REJECTED_BLOOD_OFF          = 1,
    TK_EVENT_REJECTED_INELIGIBLE         = 2, /* whiff, blocked, unproven -> keep native if unknown */
    TK_EVENT_REJECTED_DUPLICATE          = 3,
    TK_EVENT_REJECTED_STALE_EPOCH        = 4,
    TK_EVENT_REJECTED_INVALID_ARG        = 5
} TkEventSubmitResult;

typedef enum TkBloodResetReason {
    TK_BLOOD_RESET_ROUND_START           = 0,
    TK_BLOOD_RESET_REMATCH               = 1,
    TK_BLOOD_RESET_PRACTICE_RESET        = 2,
    TK_BLOOD_RESET_ARENA_CHANGE          = 3,
    TK_BLOOD_RESET_MODE_EXIT             = 4,
    TK_BLOOD_RESET_CHECKPOINT_INVALID    = 5
} TkBloodResetReason;

typedef enum TkDropKind {
    TK_DROP_KIND_CORE_BEAD               = 0,
    TK_DROP_KIND_STRETCHED_DROP          = 1,
    TK_DROP_KIND_SATELLITE_SPECK         = 2,
    TK_DROP_KIND_FINE_MIST               = 3,
    TK_DROP_KIND_LEDGE_DRIP              = 4
} TkDropKind;

typedef enum TkSurfaceKind {
    TK_SURFACE_FLOOR_TILE                = 0,
    TK_SURFACE_WALL_MASONRY              = 1,
    TK_SURFACE_GRATE_BAR                 = 2,
    TK_SURFACE_PERFORATED_GRATE          = 3, /* thin bars + open gaps that drops pass through */
    TK_SURFACE_STEEL                     = 4,
    TK_SURFACE_FABRIC                    = 5,
    TK_SURFACE_WATER_DRAIN               = 6
} TkSurfaceKind;

typedef enum TkActorPartId {
    TK_PART_HEAD                         = 0,
    TK_PART_TORSO_FRONT                  = 1,
    TK_PART_TORSO_BACK                   = 2,
    TK_PART_PELVIS                       = 3,
    TK_PART_L_UPPER_ARM                  = 4,
    TK_PART_L_FOREARM                    = 5,
    TK_PART_L_HAND                       = 6,
    TK_PART_R_UPPER_ARM                  = 7,
    TK_PART_R_FOREARM                    = 8,
    TK_PART_R_HAND                       = 9,
    TK_PART_L_THIGH                      = 10,
    TK_PART_L_SHIN                       = 11,
    TK_PART_L_FOOT                       = 12,
    TK_PART_R_THIGH                      = 13,
    TK_PART_R_SHIN                       = 14,
    TK_PART_R_FOOT                       = 15
} TkActorPartId;

typedef enum TkBloodPressureLevel {
    TK_PRESSURE_NOMINAL                  = 0,
    TK_PRESSURE_REDUCE_MIST              = 1,
    TK_PRESSURE_REDUCE_SATELLITES        = 2,
    TK_PRESSURE_REDUCE_OLD_GLOSS         = 3,
    TK_PRESSURE_REDUCE_OFFSCREEN_DETAIL  = 4
} TkBloodPressureLevel;

typedef enum TkKillOverlayId {
    TK_KILL_OVL_NONE                     = 0,
    TK_KILL_OVL_PRACTICE                 = 1,
    TK_KILL_OVL_KTOR                     = 2,
    TK_KILL_OVL_KJES                     = 3,
    TK_KILL_OVL_KDOM                     = 4,
    TK_KILL_OVL_KDOC                     = 5,
    TK_KILL_OVL_KAPE                     = 6,
    TK_KILL_OVL_KIMP                     = 7,
    TK_KILL_OVL_KCNT                     = 8,
    TK_KILL_OVL_KCAN                     = 9,
    TK_KILL_OVL_KDMN                     = 10,
    TK_KILL_OVL_KHAF                     = 11,
    TK_KILL_OVL_KFIR                     = 12
} TkKillOverlayId;

typedef enum TkFinisherTriggerResult {
    TK_FINISHER_TRIGGERED                = 0,
    TK_FINISHER_IGNORED_BLOOD_OFF        = 1,
    TK_FINISHER_IGNORED_UNOBSERVED       = 2,
    TK_FINISHER_IGNORED_OWNERSHIP_MISMATCH = 3,
    TK_FINISHER_IGNORED_PRACTICE_OVERLAY = 4,
    TK_FINISHER_IGNORED_DUPLICATE_BEAT   = 5,
    TK_FINISHER_IGNORED_INVALID_ARG      = 6
} TkFinisherTriggerResult;

typedef enum TkArenaId {
    TK_ARENA_SEWER_OF_STYX               = 0,
    TK_ARENA_DANTES_CAGE                 = 1,
    TK_ARENA_HOMICIDE_AVENUE             = 2,
    TK_ARENA_THE_LAVATORY                = 3,
    TK_ARENA_SACRIFICIAL_RUINS           = 4,
    TK_ARENA_CHAMBER_OF_ANGUISH          = 5,
    TK_ARENA_SINNERS_CELL                = 6,
    TK_ARENA_SLAUGHTERHOUSE              = 7,
    TK_ARENA_THE_CREMATORIUM             = 8,
    TK_ARENA_INSANE_ASYLUM               = 9,
    TK_ARENA_PRACTICE                    = 10,
    TK_ARENA_COUNT                       = 11
} TkArenaId;

typedef enum TkAtmosphereVolumeKind {
    TK_ATMO_VOL_DRAIN_MIST               = 0,
    TK_ATMO_VOL_VENT_SHAFT               = 1,
    TK_ATMO_VOL_FIRE_EMBERS              = 2,
    TK_ATMO_VOL_HEAT_HAZE                = 3,
    TK_ATMO_VOL_DUST_MOTES               = 4
} TkAtmosphereVolumeKind;

/* Surface/pixel mask flags shared with tk_atmosphere.comp. */
#define TK_ATMO_MASK_FIGHTER_SILHOUETTE      (1u << 0)
#define TK_ATMO_MASK_HUD                     (1u << 1)
#define TK_ATMO_MASK_WET_BLOOD               (1u << 2)

/* =========================================================================
 * Committed Combat Impact Event Contract (remaster.md M9.1)
 * ========================================================================= */

#ifndef TK_BLOOD_IMPACT_EVENT_DEFINED
#define TK_BLOOD_IMPACT_EVENT_DEFINED
typedef struct TkBloodImpactEvent {
    uint64_t        match_epoch;
    uint64_t        guest_tick;
    uint64_t        guest_time_ns;       /* exact sampled guest timeline timestamp */
    uint32_t        sequence;            /* distinguishes simultaneous / multi-hit contacts */
    uint32_t        attacker_slot;       /* 0..3 or 0xFFFFFFFF for environment */
    uint32_t        attacker_spawn_gen;
    uint32_t        victim_slot;         /* 0..3 */
    uint32_t        victim_spawn_gen;
    uint32_t        move_id;
    TkBloodImpactPhase   confirmed_phase;
    uint32_t        surface_part;        /* TkActorPartId or arena receiver_id */
    uint32_t        triangle_index;
    float           barycentrics[3];
    float           position[3];
    float           normal[3];
    float           relative_velocity[3];
    float           severity;            /* normalized [0..2], >1 for heavy/finisher */
    TkBloodImpactProfile profile;
    uint64_t        seed;                /* 0 -> auto-derived deterministically from event key */
    uint64_t        event_id;            /* 0 -> auto-derived deterministically from event key */
    bool            eligibility_proven;  /* false -> retain native PS1 effect */
    bool            is_finisher;
    uint32_t        overlay_gen;
    uint32_t        finisher_beat_id;
} TkBloodImpactEvent;
#endif

/* =========================================================================
 * Geometry, Transforms, Actors, Finishers & Fluid Structs
 * ========================================================================= */

typedef struct TkTransform3D {
    float position[3];
    float rotation_quat[4]; /* [w, x, y, z] unit quaternion */
    float scale[3];
} TkTransform3D;

typedef struct TkCollisionTriangle {
    float         v0[3];
    float         v1[3];
    float         v2[3];
    uint32_t      receiver_id;
    uint32_t      face_group_id;
    TkSurfaceKind surface_kind;
    float         grout_spacing_u;  /* meters between grout grooves along U (0 = none) */
    float         grout_spacing_v;  /* meters between grout grooves along V (0 = none) */
    float         grate_bar_pitch;  /* meters between grate bar centers (PERFORATED_GRATE) */
    float         grate_bar_width;  /* solid bar width in meters (< pitch -> open gaps!) */
    uint32_t      ledge_mask;       /* bit0=-U, bit1=+U, bit2=-V, bit3=+V open ledge edges */
    bool          two_sided;
} TkCollisionTriangle;

typedef struct TkLimbProxy {
    uint32_t actor_slot;
    uint32_t spawn_gen;
    uint32_t part_id;
    float    p_a[3];
    float    p_b[3];
    float    radius;
} TkLimbProxy;

typedef struct TkPartUvRect {
    uint32_t part_id;
    uint32_t px_x;
    uint32_t px_y;
    uint32_t px_w;
    uint32_t px_h;
    float    u_min;
    float    v_min;
    float    u_max;
    float    v_max;
} TkPartUvRect;

typedef struct TkActorDamageTexel {
    float pigment;  /* R: dark-red absorbed pigment [0..1] */
    float wetness;  /* G: glossy wetness [0..1] (dries before pigment) */
    float depth;    /* B: wound depth / cut edge [0..1] */
    float age;      /* A: normalized soak/age [0..1] */
} TkActorDamageTexel;

typedef struct TkWoundAnchor {
    uint32_t actor_slot;
    uint32_t spawn_gen;
    uint32_t part_id;
    uint32_t triangle_index;
    float    barycentrics[3];
    float    bone_local_pos[3];
    float    bone_local_normal[3];
    float    aux_uv[2];
    float    radius;
    float    pigment;
    float    wetness;
    float    depth;
    float    age_sec;
    uint64_t source_event_id;
} TkWoundAnchor;

typedef struct TkKillOverlaySpec {
    TkKillOverlayId overlay_id;
    const char     *name;
    const char     *disc_path;
    uint32_t        load_addr;
    uint32_t        byte_size;
    uint32_t        end_addr_exclusive;
    uint32_t        header_magic_word;
    uint32_t        verified_entry_pc;
    const char     *sha256_hex;
    bool            is_finisher_overlay;
} TkKillOverlaySpec;

typedef struct TkFinisherKey {
    char     overlay_hash[TK_BLOOD_SHA256_HEX_LEN];
    uint32_t overlay_gen;
    uint32_t killer_slot;
    uint32_t victim_slot;
    uint32_t beat_id;
} TkFinisherKey;

typedef struct TkFinisherBeatDesc {
    TkKillOverlayId overlay_id;
    uint32_t        beat_id;
    uint32_t        attach_part_id;
    uint32_t        sever_part_mask;      /* bitmask of TkActorPartId severed atomically */
    uint32_t        cut_cap_mask;         /* bitmask of pre-fitted cut cap meshes enabled */
    uint32_t        visible_frame_start;
    uint32_t        visible_frame_end;
    float           release_speed;
    float           burst_severity;
    uint32_t        fragment_count;
    float           camera_safe_density;  /* [0.1..1.0] close-up density limiter */
    bool            observed_verified;    /* false -> tagged unobserved, keep native */
} TkFinisherBeatDesc;

typedef struct TkActorFinisherMasks {
    uint32_t actor_slot;
    uint32_t spawn_gen;
    uint32_t visible_part_mask;    /* bit i = 1 iff part i is attached & visible */
    uint32_t cut_cap_mask;         /* bit i = 1 iff matching cut cap is active */
    uint32_t shadow_cast_mask;     /* matches visible_part_mask (no phantom casters!) */
    uint32_t ray_receive_mask;     /* matches visible_part_mask */
    uint32_t camera_hidden_mask;   /* camera-culled limbs (NEVER triggers cut_cap!) */
    bool     blas_rebuild_pending; /* true on exact atomic sever transition tick */
    uint32_t last_transition_beat;
    uint64_t last_transition_step;
} TkActorFinisherMasks;

typedef struct TkStainTileSummary {
    uint32_t      receiver_id;
    uint32_t      face_group_id;
    int32_t       tile_coord_x;
    int32_t       tile_coord_y;
    TkSurfaceKind surface_kind;
    float         origin[3];
    float         normal[3];
    float         total_mobile_volume;
    float         total_dried_volume;
    float         peak_pigment;
    float         mean_wetness;
    float         mean_roughness;
    float         center_of_mass_v; /* tangent-V COM in tile meters (proves downhill flow) */
    uint32_t      stained_cells;
    bool          is_active_wet;
} TkStainTileSummary;

typedef struct TkThinFilmSample {
    float thickness;
    float dried_mass;
    float pigment;
    float wetness_gloss;
    float roughness;
    float vx;
    float vy;
    float age_sec;
    bool  hit_valid;
} TkThinFilmSample;

typedef struct TkFluidMassAccounting {
    double total_deposited_volume;
    double tile_mobile_volume;
    double tile_dried_volume;
    double ledge_dripped_volume;
    double limb_transferred_volume;
    double accounted_volume;
    double relative_conservation_error;
} TkFluidMassAccounting;

typedef struct TkInterpolatedDrop {
    float      position[3];
    float      velocity[3];
    float      radius;
    float      stretch;
    float      spin_angle;
    TkDropKind kind;
    uint32_t   owner_slot;
    uint64_t   seed;
    bool       tlas_eligible; /* ALWAYS false for airborne drops & mist */
} TkInterpolatedDrop;

typedef struct TkInterpolatedRibbon {
    float    head_pos[3];
    float    tail_pos[3];
    float    head_radius;
    float    tail_radius;
    float    tension_ratio;
    float    age_sec;
    uint32_t node_count;
    uint32_t owner_slot;
    uint64_t seed;
} TkInterpolatedRibbon;

typedef struct TkInterpolatedFragment {
    float    position[3];
    float    rotation_quat[4];
    float    velocity[3];
    float    radius;
    uint32_t source_actor_slot;
    uint32_t source_part_id;
    bool     sleeping;
    bool     casts_contact_shadow;
    bool     tlas_eligible; /* large rigid fragments only */
} TkInterpolatedFragment;

typedef struct TkImpactPulseSnapshot {
    uint64_t        event_id;
    uint64_t        seed;
    TkBloodImpactProfile profile;
    float           position[3];
    float           normal[3];
    float           tangent[3];
    float           fan_angle_rad;
    float           core_opacity;
    float           sheet_length;
    float           age_sec;
    bool            active;
} TkImpactPulseSnapshot;

typedef struct TkBloodConfig {
    bool     guest_blood_enabled;
    bool     reduced_flashes;
    bool     lens_splatter_enabled; /* strictly false by default (M9.1) */
    uint32_t max_drops;             /* clamped to <= TK_BLOOD_MAX_DROPS */
    uint32_t max_ribbons;           /* clamped to <= TK_BLOOD_MAX_RIBBONS */
    uint32_t max_fragments;         /* clamped to <= TK_BLOOD_MAX_FRAGMENTS */
    float    gloss_dry_tau_sec;     /* default 5.5 s (gloss dries fast) */
    float    pigment_fade_tau_sec;  /* default 600.0 s (dark-red pigment persists) */
} TkBloodConfig;

typedef struct TkBloodStats {
    uint64_t             match_epoch;
    uint64_t             cut_epoch;
    uint64_t             sim_step;
    float                interp_alpha;
    bool                 guest_blood_enabled;
    bool                 frozen;
    bool                 temporal_history_reset_pending;
    TkBloodPressureLevel pressure_level;

    uint32_t             active_drops;
    uint32_t             peak_drops;
    uint32_t             active_ribbons;
    uint32_t             peak_ribbons;
    uint32_t             active_fragments;
    uint32_t             peak_fragments;
    uint32_t             active_impact_pulses;

    uint32_t             total_stain_tiles;
    uint32_t             active_wet_tiles;
    uint32_t             total_actor_wounds;
    uint32_t             tlas_droplet_count; /* invariant: ALWAYS 0 */

    uint64_t             committed_events_accepted;
    uint64_t             events_consumed;
    uint64_t             events_rejected_ineligible;
    uint64_t             events_rejected_duplicate;
    uint64_t             events_rejected_blood_off;
    uint64_t             events_kept_native;
    uint64_t             ribbons_broken_by_tension;
    uint64_t             ledge_drips_spawned;
    uint64_t             grate_openings_passed;
    uint64_t             wall_bleed_rejections;
    uint64_t             boot_transfers_picked_up;
    uint64_t             boot_prints_stamped;
    uint64_t             pool_drop_degradations;
    uint64_t             pool_ribbon_degradations;
    uint64_t             pool_fragment_degradations;
    size_t               fixed_pool_bytes_allocated;
    size_t               actor_damage_map_bytes; /* invariant: 16 MiB */
} TkBloodStats;

typedef struct TkBloodCheckpoint {
    uint32_t      magic;
    uint32_t      version;
    uint64_t      match_epoch;
    uint64_t      sim_step;
    uint64_t      last_guest_time_ns;
    bool          guest_blood_enabled;
    uint32_t      event_count;
    TkBloodImpactEvent events[TK_BLOOD_CHECKPOINT_MAX_EVENTS];
    uint64_t      checksum;
} TkBloodCheckpoint;

/* =========================================================================
 * Integrated Wet Light Response (Raster, RT, PT shared model)
 * ========================================================================= */

typedef struct TkWetMaterialInput {
    float base_albedo[3];
    float base_roughness;
    float base_metallic;
    float blood_thickness;     /* mm-scale liquid thickness */
    float blood_pigment;       /* [0..1] absorbed dark-red pigment */
    float blood_wetness_gloss; /* [0..1] surface gloss factor (dries before pigment) */
    float view_dir[3];         /* normalized vector toward camera */
    float surface_normal[3];   /* normalized shading normal */
    float incident_light[3];   /* linear RGB irradiance (e.g. Sewer green) */
    bool  guest_blood_enabled;
} TkWetMaterialInput;

typedef struct TkWetMaterialOutput {
    float albedo[3];
    float roughness;
    float f0;                  /* dielectric Fresnel F0 (~0.028 for blood film) */
    float wet_rim_factor;      /* grazing Fresnel glint intensity */
    float absorption_rgb[3];   /* Beer-Lambert transmittance [0..1] */
    float diffuse_lit_rgb[3];  /* resulting diffuse radiance under incident_light */
    float specular_rim_rgb[3]; /* narrow wet highlight catching incident_light */
    float emissive_rgb[3];     /* strictly {0, 0, 0}: blood NEVER self-glows */
} TkWetMaterialOutput;

/* =========================================================================
 * Bounded Stage Atmosphere & Depth-Aware Upsampling (remaster.md M9.4)
 * ========================================================================= */

typedef struct TkAtmosphereVolume {
    TkAtmosphereVolumeKind kind;
    float                  aabb_min[3];
    float                  aabb_max[3];
    float                  scattering_rgb[3];
    float                  extinction_density;
    float                  anisotropy_g;       /* Henyey-Greenstein phase g in [-0.9, 0.9] */
    float                  ember_emission_rgb[3];
    float                  heat_distortion_strength;
    float                  velocity[3];
    bool                   enabled;
} TkAtmosphereVolume;

typedef struct TkAtmospherePostFlags {
    bool lens_dirt_enabled;            /* STRICTLY false by default */
    bool chromatic_aberration_enabled; /* STRICTLY false by default */
    bool gameplay_dof_enabled;         /* STRICTLY false by default */
    bool motion_blur_enabled;          /* STRICTLY false by default */
    bool lens_splatter_enabled;        /* STRICTLY false by default */
} TkAtmospherePostFlags;

typedef struct TkAtmosphereState {
    TkArenaId             arena_id;
    uint32_t              volume_count;
    TkAtmosphereVolume    volumes[TK_ATMO_MAX_VOLUMES];
    TkAtmospherePostFlags post_flags;
    float                 sim_time_sec;
    float                 bilateral_depth_sigma;
    float                 max_scatter_distance_m;
    uint64_t              cut_epoch;
    bool                  temporal_history_valid;
    uint32_t              reduced_res_divisor; /* 2 = half-res, 4 = quarter-res */
} TkAtmosphereState;

typedef struct TkAtmosphereSample {
    float scatter_rgb[3];
    float transmittance;
    float heat_distortion_strength;
    bool  intersected_any_volume;
} TkAtmosphereSample;

typedef struct TkAtmosphereLowResTap {
    float    scatter_rgb[3];
    float    transmittance;
    float    depth;
    float    heat_offset_uv[2];
    uint32_t mask; /* TK_ATMO_MASK_* */
    float    bilinear_weight;
} TkAtmosphereLowResTap;

/* =========================================================================
 * GPU Compute Shader ABI Structs (exact std140/std430 parity with GLSL 460)
 * ========================================================================= */

typedef struct TkGpuBloodSimParams {
    float    dt;
    float    gravity_y;
    float    drag_coeff;
    float    pin_thickness;
    uint32_t sim_step;
    uint32_t guest_blood_enabled;
    uint32_t max_drops;
    uint32_t max_ribbons;
    uint32_t max_fragments;
    uint32_t tri_count;
    uint32_t limb_count;
    uint32_t pressure_level;
    uint32_t pass_mode;
    uint32_t _pad0;
    uint32_t _pad1;
    uint32_t _pad2;
} TkGpuBloodSimParams;

typedef struct TkGpuBloodFlowParams {
    float    dt;
    float    gravity_y;
    float    gloss_dry_tau;
    float    pigment_fade_tau;
    float    pin_thickness;
    float    ledge_drip_threshold;
    float    grout_bias_strength;
    float    texel_size_m;
    uint32_t tile_count;
    uint32_t hit_count;
    uint32_t actor_wound_count;
    uint32_t guest_blood_enabled;
    uint32_t pass_mode;
    uint32_t sim_step;
    uint32_t _pad0;
    uint32_t _pad1;
} TkGpuBloodFlowParams;

/* =========================================================================
 * Opaque Context & Public API
 * ========================================================================= */

typedef struct TkBloodGoreContext TkBloodGoreContext;

void tk_blood_default_config(TkBloodConfig *cfg);
TkBloodGoreContext *tk_blood_create(const TkBloodConfig *cfg);
void tk_blood_destroy(TkBloodGoreContext *ctx);

/* Strict sync, BLOOD=OFF, freeze, camera cuts, round resets, checkpoints. */
void tk_blood_set_guest_blood_enabled(TkBloodGoreContext *ctx, bool enabled);
bool tk_blood_is_guest_blood_enabled(const TkBloodGoreContext *ctx);
void tk_blood_set_frozen(TkBloodGoreContext *ctx, bool hit_stop, bool paused);

uint64_t tk_blood_derive_event_id(const TkBloodImpactEvent *ev);
uint64_t tk_blood_derive_event_seed(const TkBloodImpactEvent *ev);
TkEventSubmitResult tk_blood_submit_impact(TkBloodGoreContext *ctx, const TkBloodImpactEvent *ev);
void tk_blood_advance_to_guest_time(TkBloodGoreContext *ctx, uint64_t sampled_guest_time_ns);
void tk_blood_notify_camera_cut(TkBloodGoreContext *ctx, uint64_t new_cut_epoch);
void tk_blood_reset_round(TkBloodGoreContext *ctx, uint64_t new_match_epoch, TkBloodResetReason reason);

bool tk_blood_export_checkpoint(const TkBloodGoreContext *ctx, TkBloodCheckpoint *out_cp);
bool tk_blood_restore_checkpoint(TkBloodGoreContext *ctx, const TkBloodCheckpoint *cp);

/* Arena collision mesh (including perforated grates) & moving limb proxies. */
void tk_blood_clear_collision_geometry(TkBloodGoreContext *ctx);
bool tk_blood_add_collision_triangle(TkBloodGoreContext *ctx, const TkCollisionTriangle *tri);
bool tk_blood_set_limb_proxy(TkBloodGoreContext *ctx, const TkLimbProxy *proxy);
bool tk_blood_notify_limb_contact(TkBloodGoreContext *ctx,
                                  uint32_t actor_slot,
                                  uint32_t spawn_gen,
                                  uint32_t part_id,
                                  const float world_pos[3],
                                  const float world_vel[3],
                                  float contact_radius,
                                  bool is_foot);

/* Per-actor registration, posed bones, disjoint auxiliary UV charts & wounds. */
bool tk_blood_register_actor(TkBloodGoreContext *ctx,
                             uint32_t actor_slot,
                             uint32_t spawn_gen,
                             uint64_t model_digest,
                             uint32_t costume_id);
bool tk_blood_update_actor_bone_pose(TkBloodGoreContext *ctx,
                                     uint32_t actor_slot,
                                     uint32_t spawn_gen,
                                     uint32_t part_id,
                                     const TkTransform3D *world_pose);
bool tk_blood_report_limb_visibility(TkBloodGoreContext *ctx,
                                     uint32_t actor_slot,
                                     uint32_t spawn_gen,
                                     uint32_t part_id,
                                     bool camera_hidden);
bool tk_blood_get_part_uv_rect(uint32_t part_id, TkPartUvRect *out_rect);
bool tk_blood_project_bone_local_to_aux_uv(uint32_t part_id,
                                           const float bone_local_pos[3],
                                           const float bone_local_normal[3],
                                           float out_uv[2]);
bool tk_blood_sample_actor_damage_map(const TkBloodGoreContext *ctx,
                                      uint32_t actor_slot,
                                      float u,
                                      float v,
                                      TkActorDamageTexel *out_texel);
size_t tk_blood_get_actor_wounds(const TkBloodGoreContext *ctx,
                                 uint32_t actor_slot,
                                 TkWoundAnchor *out_wounds,
                                 size_t max_wounds);
bool tk_blood_eval_wound_world_pose(const TkBloodGoreContext *ctx,
                                    const TkWoundAnchor *wound,
                                    float out_world_pos[3],
                                    float out_world_normal[3]);
const uint8_t *tk_blood_get_actor_damage_rgba8(const TkBloodGoreContext *ctx,
                                               uint32_t actor_slot,
                                               uint32_t *out_width,
                                               uint32_t *out_height);

/* Finisher choreography controller (11 K*.BIN + PRACTICE.BIN @ 0x800EEC90). */
const TkKillOverlaySpec *tk_blood_get_overlay_catalog(size_t *out_count);
const TkKillOverlaySpec *tk_blood_find_overlay_by_hash(const char *sha256_hex);
bool tk_blood_notify_overlay_load(TkBloodGoreContext *ctx,
                                  const char *sha256_hex,
                                  uint32_t load_addr,
                                  uint32_t byte_size,
                                  uint32_t *out_overlay_gen);
bool tk_blood_register_finisher_beat(TkBloodGoreContext *ctx,
                                     const TkFinisherBeatDesc *beat);
TkFinisherTriggerResult tk_blood_trigger_finisher_beat(TkBloodGoreContext *ctx,
                                                       const TkFinisherKey *key,
                                                       uint64_t guest_time_ns,
                                                       const float world_pos[3],
                                                       const float world_dir[3]);
bool tk_blood_get_actor_finisher_masks(const TkBloodGoreContext *ctx,
                                       uint32_t actor_slot,
                                       TkActorFinisherMasks *out_masks);

/* Stain atlas, fluid conservation, interpolated pose readouts & GPU params. */
size_t tk_blood_get_stain_tile_count(const TkBloodGoreContext *ctx);
bool tk_blood_get_stain_tile_summary(const TkBloodGoreContext *ctx,
                                     size_t index,
                                     TkStainTileSummary *out_summary);
bool tk_blood_sample_surface_stain(const TkBloodGoreContext *ctx,
                                   uint32_t receiver_id,
                                   uint32_t face_group_id,
                                   const float world_pos[3],
                                   const float query_normal[3],
                                   TkThinFilmSample *out_sample);
void tk_blood_compute_mass_budget(const TkBloodGoreContext *ctx,
                                  TkFluidMassAccounting *out_mass);

size_t tk_blood_get_interpolated_drops(const TkBloodGoreContext *ctx,
                                       TkInterpolatedDrop *out_drops,
                                       size_t max_drops);
size_t tk_blood_get_impact_pulses(const TkBloodGoreContext *ctx,
                                  TkImpactPulseSnapshot *out_pulses,
                                  size_t max_pulses);

void tk_blood_get_stats(const TkBloodGoreContext *ctx, TkBloodStats *out_stats);
void tk_blood_build_gpu_sim_params(const TkBloodGoreContext *ctx, TkGpuBloodSimParams *out_params);
void tk_blood_build_gpu_flow_params(const TkBloodGoreContext *ctx, TkGpuBloodFlowParams *out_params);

/* Integrated Wet Light Response (Raster, RT, PT). */
void tk_blood_eval_wet_material(const TkWetMaterialInput *in, TkWetMaterialOutput *out);

/* Bounded Per-Arena Volumetric Atmosphere & Depth-Aware Upsampling. */
void tk_atmosphere_init_arena_preset(TkAtmosphereState *state, TkArenaId arena_id);
void tk_atmosphere_step(TkAtmosphereState *state, float dt_sec, bool frozen);
void tk_atmosphere_notify_camera_cut(TkAtmosphereState *state, uint64_t new_cut_epoch);
void tk_atmosphere_eval_ray(const TkAtmosphereState *state,
                            const float ray_origin[3],
                            const float ray_dir[3],
                            float scene_depth,
                            TkAtmosphereSample *out_sample);
void tk_atmosphere_bilateral_upsample_pixel(const TkAtmosphereState *state,
                                            const TkAtmosphereLowResTap taps[4],
                                            float full_depth,
                                            uint32_t full_mask,
                                            const float scene_rgb[3],
                                            float out_rgb[3],
                                            float out_distortion_uv[2]);

#ifdef __cplusplus
}
#endif

#endif /* TK_BLOOD_GORE_H */
