/*
 * tk_actor_damage.h — Thrill Kill Remaster (M9.2 / M9.3)
 *                     Character Auxiliary Damage UV Charts, Bone-Local Wound
 *                     Anchors, Posed Gravity Drip Advection & Finisher Cut-Caps
 *
 * Target disc: Thrill Kill (U) [SLUS-00752] Full Uncensored (1998-10-13)
 *              tk-us-19981013-uncensored
 *
 * Verified against real GAME.EXE (SHA-256 b1d9bf90...e27af31):
 *   - g_kill_overlay_fids[0..10] @ 0x800970EC (file offset 0x878EC):
 *       0=Tormentor/KTOR (0x024), 1=Oddball/KJES (0x03E),
 *       2=Dr. Faustus/KDOC (0x04D), 3=Belladonna/KDOM (0x05E),
 *       4=Marukka/KDMN (0x08C), 5=The Imp/KIMP (0x0BA),
 *       6=Cletus/KCAN (0x070), 7=Judas/KHAF (0x0AC),
 *       8=Violet/KCNT (0x07F), 9=Mammoth/KAPE (0x06D),
 *       10=Cain/KFIR (0x09B)
 *   - Shared overlay slot @ 0x800EEC90..0x800F44C0 (11 K*.BIN + PRACTICE.BIN)
 *
 * Invariants:
 *   1. Fixed 16 MiB atlas budget: strictly 4 active fighter slots x 1024x1024
 *      RGBA8 (R=pigment, G=wetness, B=wound_depth, A=age). A 5th simultaneous
 *      fighter allocation fails cleanly with TK_ADMG_ALLOC_BUDGET_EXHAUSTED.
 *   2. Zero UV overlap across all 16 limb sub-charts and 12 cut-cap interior
 *      charts per fighter, with explicit >= 4 px seam gutter (>= 8 px between
 *      usable charts). Left/Right PS1 mirrored limbs ALWAYS map to disjoint
 *      UV regions so a wound on a Left limb NEVER mirrors onto a Right limb.
 *   3. Wound anchors keyed by (actor_slot, spawn_generation, char_id, part_id,
 *      triangle_id, barycentrics[3]) lock to bone-local rest space and stay
 *      invariant through crouch, spin, inverted throw, off-screen travel, and
 *      costume swaps.
 *   4. Posed gravity drip advection transforms world gravity into each bone's
 *      local tangent space, writes back into stable rest-pose chart coords,
 *      crosses adjacent attached limb seams via the fighter's drip graph, and
 *      dries wetness faster than dark-red pigment while pinning wound_depth.
 *   5. Atomic finisher sever transition switches visible limb geometry,
 *      pre-fitted rest-pose boundary cut-caps (both stump & detached sides),
 *      damage anchor bindings, and BLAS/shadow/ray masks ONLY on confirmed
 *      finisher sever transitions — strictly rejecting temporary camera-facing
 *      limb hiding (zero hollow uncapped meshes, zero duplicated detached limbs).
 *   6. Overlay swaps invalidate prior overlay-owned finisher attachments while
 *      preserving surviving regular combat stains. BLOOD = OFF and round/rematch
 *      resets immediately clear 100% of all buffers with zero residue.
 */

#ifndef TK_ACTOR_DAMAGE_H
#define TK_ACTOR_DAMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Verified Disc, Budget & Layout Constants
 * ========================================================================= */

#define TK_ADMG_REVISION_KEY                "tk-us-19981013-uncensored"
#define TK_ADMG_FIGHTER_COUNT               11u
#define TK_ADMG_PART_COUNT                  16u
#define TK_ADMG_CUT_CAP_COUNT               12u
#define TK_ADMG_DRIP_EDGE_COUNT             34u

/* Hard 16 MiB 4-fighter auxiliary damage map budget (remaster.md M9.3.4). */
#define TK_ADMG_MAX_ACTIVE_FIGHTERS         4u
#define TK_ADMG_ATLAS_DIM                   1024u
#define TK_ADMG_TEXEL_BYTES                 4u
#define TK_ADMG_PER_FIGHTER_BYTES           (TK_ADMG_ATLAS_DIM * TK_ADMG_ATLAS_DIM * TK_ADMG_TEXEL_BYTES) /* 4 MiB */
#define TK_ADMG_TOTAL_BUDGET_BYTES          (TK_ADMG_MAX_ACTIVE_FIGHTERS * TK_ADMG_PER_FIGHTER_BYTES)     /* 16 MiB */
#define TK_ADMG_MIN_GUTTER_PX               4u
#define TK_ADMG_BODY_BAND_HEIGHT_PX         960u
#define TK_ADMG_CAP_BAND_Y_PX               960u
#define TK_ADMG_CAP_CELL_PX                 64u

#define TK_ADMG_MAX_WOUNDS_PER_ACTOR        256u
#define TK_ADMG_MAX_ACTIVE_DRIPS_PER_ACTOR  128u
#define TK_ADMG_MAX_DETACHED_LIMBS          32u
#define TK_ADMG_MAX_RING_VERTS              16u
#define TK_ADMG_SHA256_HEX_LEN              65u

/* Verified Oct-1998 GAME.EXE addresses & offsets. */
#define TK_ADMG_GAME_EXE_LOAD_VA            0x80010000u
#define TK_ADMG_GAME_EXE_HEADER_BYTES       0x00000800u
#define TK_ADMG_G_KILL_OVERLAY_FIDS_VA      0x800970ECu
#define TK_ADMG_G_KILL_OVERLAY_FIDS_OFFSET  (TK_ADMG_GAME_EXE_HEADER_BYTES + (TK_ADMG_G_KILL_OVERLAY_FIDS_VA - TK_ADMG_GAME_EXE_LOAD_VA))
#define TK_ADMG_G_OBJECTS_VA                0x800DB3E0u
#define TK_ADMG_G_OBJECT_STRIDE             0x278u
#define TK_ADMG_G_OBJECT_CHAR_ID_OFS        0x15Cu
#define TK_ADMG_G_OBJECT_LIMB_HIDE_OFS      0x68u
#define TK_ADMG_OVERLAY_BASE_VA             0x800EEC90u
#define TK_ADMG_OVERLAY_KAPE_MAX_BYTES      22576u
#define TK_ADMG_OVERLAY_END_MAX_VA          0x800F44C0u
#define TK_ADMG_KDOM_HOOK_CALLSITE_VA       0x8005939Cu
#define TK_ADMG_KDOM_HOOK_ENTRY_VA          0x800EED84u
#define TK_ADMG_PRACTICE_INIT_VA            0x800EF634u
#define TK_ADMG_PRACTICE_BYTES              13800u
#define TK_ADMG_PRACTICE_FID                0x008
#define TK_ADMG_PRACTICE_WORD0              0x0000000Fu
#define TK_ADMG_PRACTICE_SHA256             "229237f56a80e775c34e6a0b428726e90766b5b50a04443a0ecbcd08bfed3446"

/* Verified OPTIONS.SPR zero-based blood indices. */
#define TK_ADMG_OPTIONS_SPR_BLOOD           99u
#define TK_ADMG_OPTIONS_SPR_ON              101u
#define TK_ADMG_OPTIONS_SPR_OFF             102u

/* Ray-tracing BLAS/TLAS visibility mask bits (aligned with tk_vk_rt.h). */
#define TK_ADMG_RAY_MASK_NONE               0x00u
#define TK_ADMG_RAY_MASK_PRIMARY            0x01u
#define TK_ADMG_RAY_MASK_SHADOW             0x02u
#define TK_ADMG_RAY_MASK_REFLECTION         0x04u
#define TK_ADMG_RAY_MASK_GI                 0x08u
#define TK_ADMG_RAY_MASK_ALL_VISIBLE        0x0Fu

#define TK_ADMG_ALL_PARTS_MASK              0xFFFFu

/* =========================================================================
 * Enumerations
 * ========================================================================= */

/* Exact GAME.EXE char_id 0..10 order matching g_kill_overlay_fids @ 0x800970EC. */
typedef enum TkAdmgCharId {
    TK_ADMG_CHAR_TORMENTOR   = 0,  /* KTOR, FID 0x024, word0 0x04 */
    TK_ADMG_CHAR_ODDBALL     = 1,  /* KJES, FID 0x03E, word0 0x05 */
    TK_ADMG_CHAR_DR_FAUSTUS  = 2,  /* KDOC, FID 0x04D, word0 0x07 */
    TK_ADMG_CHAR_BELLADONNA  = 3,  /* KDOM, FID 0x05E, word0 0x06 */
    TK_ADMG_CHAR_MARUKKA     = 4,  /* KDMN, FID 0x08C, word0 0x0C */
    TK_ADMG_CHAR_THE_IMP     = 5,  /* KIMP, FID 0x0BA, word0 0x09 */
    TK_ADMG_CHAR_CLETUS      = 6,  /* KCAN, FID 0x070, word0 0x0B */
    TK_ADMG_CHAR_JUDAS       = 7,  /* KHAF, FID 0x0AC, word0 0x0D */
    TK_ADMG_CHAR_VIOLET      = 8,  /* KCNT, FID 0x07F, word0 0x0A */
    TK_ADMG_CHAR_MAMMOTH     = 9,  /* KAPE, FID 0x06D, word0 0x08 */
    TK_ADMG_CHAR_CAIN        = 10  /* KFIR, FID 0x09B, word0 0x0E */
} TkAdmgCharId;

/* Canonical 16-part fighter decomposition (matches TkActorPartId 0..15). */
typedef enum TkAdmgPartId {
    TK_ADMG_PART_HEAD        = 0,
    TK_ADMG_PART_TORSO_FRONT = 1,
    TK_ADMG_PART_TORSO_BACK  = 2,
    TK_ADMG_PART_PELVIS      = 3,
    TK_ADMG_PART_L_UPPER_ARM = 4,
    TK_ADMG_PART_L_FOREARM   = 5,
    TK_ADMG_PART_L_HAND      = 6,
    TK_ADMG_PART_R_UPPER_ARM = 7,
    TK_ADMG_PART_R_FOREARM   = 8,
    TK_ADMG_PART_R_HAND      = 9,
    TK_ADMG_PART_L_THIGH     = 10,
    TK_ADMG_PART_L_SHIN      = 11,
    TK_ADMG_PART_L_FOOT      = 12,
    TK_ADMG_PART_R_THIGH     = 13,
    TK_ADMG_PART_R_SHIN      = 14,
    TK_ADMG_PART_R_FOOT      = 15
} TkAdmgPartId;

typedef enum TkAdmgChartEdge {
    TK_ADMG_EDGE_TOP    = 0, /* v_local == 0 (proximal / upward) */
    TK_ADMG_EDGE_BOTTOM = 1, /* v_local == 1 (distal / downward) */
    TK_ADMG_EDGE_LEFT   = 2, /* u_local == 0 */
    TK_ADMG_EDGE_RIGHT  = 3  /* u_local == 1 */
} TkAdmgChartEdge;

typedef enum TkAdmgCutCapId {
    TK_ADMG_CAP_NECK_COLLAR       = 0,
    TK_ADMG_CAP_HEAD_CROWN_CRUSH  = 1,
    TK_ADMG_CAP_WAIST_BISECT      = 2,
    TK_ADMG_CAP_CHEST_CAVITY      = 3,
    TK_ADMG_CAP_L_SHOULDER_SOCKET = 4,
    TK_ADMG_CAP_R_SHOULDER_SOCKET = 5,
    TK_ADMG_CAP_L_ELBOW_JOINT     = 6,
    TK_ADMG_CAP_R_ELBOW_JOINT     = 7,
    TK_ADMG_CAP_L_WRIST_JOINT     = 8,
    TK_ADMG_CAP_R_WRIST_JOINT     = 9,
    TK_ADMG_CAP_L_HIP_SOCKET      = 10,
    TK_ADMG_CAP_R_HIP_SOCKET      = 11
} TkAdmgCutCapId;

typedef enum TkAdmgLimbHideReason {
    TK_ADMG_HIDE_NONE                     = 0,
    TK_ADMG_HIDE_CAMERA_OCCLUSION         = 1, /* Temporary camera-facing hide -> NEVER sever! */
    TK_ADMG_HIDE_CONFIRMED_FINISHER_SEVER = 2  /* Verified finisher sever transition */
} TkAdmgLimbHideReason;

typedef enum TkAdmgAllocStatus {
    TK_ADMG_ALLOC_OK                      = 0,
    TK_ADMG_ALLOC_PRESERVED_COSTUME_SWAP  = 1,
    TK_ADMG_ALLOC_RECYCLED_NEW_GENERATION = 2,
    TK_ADMG_ALLOC_BUDGET_EXHAUSTED        = 3, /* Hard 4-fighter / 16 MiB cap reached */
    TK_ADMG_ALLOC_INVALID_ARG             = 4
} TkAdmgAllocStatus;

typedef enum TkAdmgSeverStatus {
    TK_ADMG_SEVER_APPLIED                 = 0,
    TK_ADMG_SEVER_REJECT_BLOOD_OFF        = 1,
    TK_ADMG_SEVER_REJECT_CAMERA_HIDE      = 2,
    TK_ADMG_SEVER_REJECT_UNCONFIRMED      = 3,
    TK_ADMG_SEVER_REJECT_OVERLAY_MISMATCH = 4,
    TK_ADMG_SEVER_REJECT_PRACTICE_ACTIVE  = 5,
    TK_ADMG_SEVER_REJECT_ALREADY_SEVERED  = 6,
    TK_ADMG_SEVER_REJECT_INVALID_ARG      = 7
} TkAdmgSeverStatus;

typedef enum TkAdmgResetReason {
    TK_ADMG_RESET_ROUND        = 0,
    TK_ADMG_RESET_REMATCH      = 1,
    TK_ADMG_RESET_PRACTICE     = 2,
    TK_ADMG_RESET_BLOOD_OFF    = 3,
    TK_ADMG_RESET_ARENA_CHANGE = 4
} TkAdmgResetReason;

/* =========================================================================
 * Core Data Contracts (Value-Only, Zero Guest RAM Pointers)
 * ========================================================================= */

typedef struct TkAdmgFighterSpec {
    uint32_t    char_id;                  /* 0..10 exact GAME.EXE index */
    const char *name;
    const char *overlay_id;               /* KTOR..KFIR */
    const char *killer_folder;
    const char *disc_path;
    int16_t     cd_file_id;               /* exact g_kill_overlay_fids[char_id] */
    uint32_t    overlay_lba;
    uint32_t    overlay_bytes;
    uint32_t    overlay_load_va;          /* 0x800EEC90 */
    uint32_t    overlay_end_va_exclusive; /* 0x800EEC90 + overlay_bytes */
    uint32_t    overlay_header_word0;     /* 0x04..0x0E */
    uint32_t    per_frame_entry_va;
    const char *overlay_sha256_hex;
    float       body_scale[3];
} TkAdmgFighterSpec;

typedef struct TkAdmgChartRect {
    uint32_t part_id;
    uint32_t outer_x;
    uint32_t outer_y;
    uint32_t outer_w;
    uint32_t outer_h;
    uint32_t gutter_px;
    uint32_t px_x;
    uint32_t px_y;
    uint32_t px_w;
    uint32_t px_h;
    float    u_min;
    float    v_min;
    float    u_max;
    float    v_max;
} TkAdmgChartRect;

typedef struct TkAdmgDripEdge {
    uint32_t        from_part;
    TkAdmgChartEdge from_edge;
    uint32_t        to_part;
    TkAdmgChartEdge to_edge;
    bool            flip_along_edge;
    float           transfer_scale;
    const char     *seam_name;
} TkAdmgDripEdge;

typedef struct TkAdmgCutCapDef {
    uint32_t        cap_id;
    const char     *name;
    uint32_t        stump_part_id;
    uint32_t        detached_root_part_id;
    uint32_t        detached_part_mask;
    float           rest_center[3];
    float           stump_normal[3];
    float           detached_normal[3];
    float           tangent[3];
    float           radius_a;
    float           radius_b;
    float           recess_depth;
    uint32_t        ring_vertex_count;
    float           torn_edge_skirt_width;
    const char     *interior_material;
    TkAdmgChartRect cap_uv_rect;
} TkAdmgCutCapDef;

typedef struct TkAdmgPose3D {
    float position[3];
    float rotation_quat[4]; /* [w, x, y, z] unit quaternion */
    float scale[3];
} TkAdmgPose3D;

typedef struct TkAdmgWoundKey {
    uint32_t actor_slot;
    uint32_t spawn_generation;
    uint32_t char_id;
    uint32_t part_id;
    uint32_t triangle_id;
    float    barycentrics[3];
} TkAdmgWoundKey;

typedef struct TkAdmgRestTriangle {
    float v0[3];
    float v1[3];
    float v2[3];
    float n0[3];
    float n1[3];
    float n2[3];
    float t0[3]; /* optional; if zero, derived deterministically from edges */
    float t1[3];
    float t2[3];
} TkAdmgRestTriangle;

typedef struct TkAdmgWoundRequest {
    TkAdmgWoundKey     key;
    bool               has_rest_triangle;
    TkAdmgRestTriangle rest_tri;
    float              world_hit_pos[3];
    float              world_hit_normal[3];
    float              radius_uv;       /* normalized [0.004..0.06] in full 1024 atlas UV */
    float              pigment;         /* [0..1] */
    float              wetness;         /* [0..1] */
    float              wound_depth;     /* [0..1] */
    uint64_t           cosmetic_seed;
    uint64_t           source_event_id;
    bool               overlay_owned;   /* false=surviving regular stain; true=finisher attachment */
} TkAdmgWoundRequest;

typedef struct TkAdmgWoundAnchor {
    TkAdmgWoundKey key;
    float          bone_local_pos[3];
    float          bone_local_normal[3];
    float          bone_local_tangent[3];
    float          local_chart_uv[2]; /* [0..1]^2 within part's padded sub-chart */
    float          aux_uv[2];         /* [0..1]^2 within fighter's 1024x1024 atlas */
    float          radius_uv;
    float          pigment;
    float          wetness;
    float          wound_depth;
    float          age_sec;
    uint64_t       source_event_id;
    uint64_t       overlay_gen;
    bool           overlay_owned;
    uint32_t       detached_limb_id;  /* 0 = attached to actor; >0 = bound to detached limb */
} TkAdmgWoundAnchor;

typedef struct TkAdmgTexel {
    float pigment;     /* R: dark-red pigment [0..1] */
    float wetness;     /* G: glossy wet film [0..1] (dries before pigment) */
    float wound_depth; /* B: laceration / wound depth [0..1] */
    float age;         /* A: normalized stain age [0..1] */
} TkAdmgTexel;

typedef struct TkAdmgSeverRequest {
    uint32_t             victim_actor_slot;
    uint32_t             victim_spawn_generation;
    uint32_t             killer_char_id;
    uint32_t             cap_id;
    uint64_t             overlay_gen;
    char                 overlay_sha256_hex[TK_ADMG_SHA256_HEX_LEN];
    TkAdmgLimbHideReason hide_reason;
    bool                 confirmed_finisher_event;
    TkAdmgPose3D         detached_initial_pose;
    float                detached_linear_vel[3];
    float                detached_angular_vel[3];
    uint64_t             finisher_beat_hash;
} TkAdmgSeverRequest;

typedef struct TkAdmgActorMasks {
    uint32_t actor_slot;
    uint32_t spawn_generation;
    uint32_t char_id;
    uint32_t attached_part_mask;    /* bit i=1 iff part i is physically attached */
    uint32_t visible_geometry_mask; /* attached_part_mask & ~camera_hidden_mask */
    uint32_t camera_hidden_mask;    /* camera-facing hides ONLY (NEVER causes cut caps!) */
    uint32_t active_cut_cap_mask;   /* bit c=1 iff confirmed sever cut cap c is active */
    uint32_t blas_part_mask;        /* matches attached_part_mask (no phantom casters!) */
    uint32_t blas_cut_cap_mask;     /* matches active_cut_cap_mask */
    uint32_t shadow_cast_mask;      /* matches attached_part_mask */
    uint32_t ray_receive_mask;      /* matches attached_part_mask */
    uint8_t  part_ray_masks[TK_ADMG_PART_COUNT];
    uint64_t topology_epoch;        /* bumps atomically with sever transitions */
    uint64_t blas_generation;       /* bumps atomically with sever transitions */
    bool     blas_rebuild_required;
    uint32_t active_detached_count;
} TkAdmgActorMasks;

typedef struct TkAdmgDetachedLimb {
    uint32_t     detached_id;
    uint32_t     source_actor_slot;
    uint32_t     source_spawn_generation;
    uint32_t     source_char_id;
    uint32_t     cap_id;
    uint32_t     root_part_id;
    uint32_t     part_mask;
    uint64_t     overlay_gen;
    TkAdmgPose3D pose;
    float        linear_vel[3];
    float        angular_vel[3];
    bool         has_matching_cap;
    uint32_t     transferred_wound_count;
    uint8_t      blas_ray_mask;
    bool         active;
} TkAdmgDetachedLimb;

typedef struct TkAdmgRingEval {
    uint32_t vertex_count;
    float    stump_ring_world[TK_ADMG_MAX_RING_VERTS][3];
    float    detached_ring_world[TK_ADMG_MAX_RING_VERTS][3];
    float    stump_normal_world[3];
    float    detached_normal_world[3];
    float    max_seam_gap_m;
} TkAdmgRingEval;

typedef struct TkAdmgOverlayState {
    bool     loaded;
    bool     is_practice;
    int32_t  char_id; /* 0..10 for K*.BIN; -1 for PRACTICE/NONE */
    uint64_t overlay_gen;
    uint32_t load_va;
    uint32_t byte_size;
    uint32_t end_va_exclusive;
    char     sha256_hex[TK_ADMG_SHA256_HEX_LEN];
} TkAdmgOverlayState;

typedef struct TkAdmgBudgetStats {
    size_t   allocated_atlas_bytes; /* fixed 16,777,216 B (16 MiB) */
    uint32_t active_chart_slots;    /* 0..4 */
    uint32_t max_chart_slots;       /* 4 */
    uint64_t budget_rejections;
    uint64_t total_wounds_stamped;
    uint32_t active_wounds;
    uint32_t active_drips;
    uint64_t seam_crossings;
    uint64_t confirmed_severs_applied;
    uint64_t camera_hide_sever_rejections;
    uint64_t overlay_swaps;
    uint64_t overlay_attachments_invalidated;
    uint64_t surviving_stains_preserved_on_overlay_swap;
    uint64_t blood_off_clears;
    uint64_t round_resets;
    uint64_t camera_cuts_preserved;
} TkAdmgBudgetStats;

typedef struct TkAdmgContext TkAdmgContext;

/* =========================================================================
 * Static Registry, GAME.EXE Verification & JSON Registry Validator
 * ========================================================================= */

const TkAdmgFighterSpec *tk_actor_damage_get_fighter_spec(uint32_t char_id);
const TkAdmgFighterSpec *tk_actor_damage_find_fighter_by_fid(int16_t cd_file_id);
const TkAdmgFighterSpec *tk_actor_damage_find_fighter_by_overlay_hash(const char *sha256_hex);

/* Directly verifies g_kill_overlay_fids[0..10] @ 0x800970EC inside real GAME.EXE bytes. */
bool tk_actor_damage_verify_game_exe_fids(const uint8_t *game_exe_bytes,
                                          size_t byte_len,
                                          uint32_t *out_first_mismatch_char_id);

bool   tk_actor_damage_get_part_chart(uint32_t char_id, uint32_t part_id, TkAdmgChartRect *out_rect);
bool   tk_actor_damage_get_cut_cap_def(uint32_t char_id, uint32_t cap_id, TkAdmgCutCapDef *out_cap);
bool   tk_actor_damage_validate_chart_layout(uint32_t char_id);

/* Validates profiles/tk-us-19981013-uncensored/remaster/actor_damage_charts.json on disk. */
bool tk_actor_damage_verify_json_registry_file(const char *json_path,
                                               char *out_err,
                                               size_t out_err_cap);

/* =========================================================================
 * Context Lifecycle, Blood Gate, Overlay Ownership & Reset
 * ========================================================================= */

TkAdmgContext *tk_actor_damage_create(void);
void           tk_actor_damage_destroy(TkAdmgContext *ctx);

void tk_actor_damage_set_blood_enabled(TkAdmgContext *ctx, bool enabled);
bool tk_actor_damage_is_blood_enabled(const TkAdmgContext *ctx);

void tk_actor_damage_on_camera_cut(TkAdmgContext *ctx, uint64_t new_cut_epoch);
void tk_actor_damage_reset_round(TkAdmgContext *ctx,
                                 uint64_t new_match_epoch,
                                 TkAdmgResetReason reason);

/* Track shared 0x800EEC90 overlay ownership transitions (11 K*.BIN + PRACTICE.BIN).
 * Invalidates prior overlay-owned finisher attachments on ownership change while
 * preserving surviving regular combat stains on active fighters. */
bool tk_actor_damage_on_overlay_load(TkAdmgContext *ctx,
                                     const char *sha256_hex,
                                     uint32_t load_va,
                                     uint32_t byte_size,
                                     bool clear_on_practice,
                                     TkAdmgOverlayState *out_state);

/* =========================================================================
 * Deterministic 16 MiB (4x1024^2) UV Chart Allocator & Posed Bones
 * ========================================================================= */

TkAdmgAllocStatus tk_actor_damage_allocate_actor(TkAdmgContext *ctx,
                                                 uint32_t actor_slot,
                                                 uint32_t spawn_generation,
                                                 uint32_t char_id,
                                                 uint32_t costume_id,
                                                 uint32_t *out_chart_slot);
bool tk_actor_damage_release_actor(TkAdmgContext *ctx, uint32_t actor_slot);

bool tk_actor_damage_set_bone_pose(TkAdmgContext *ctx,
                                   uint32_t actor_slot,
                                   uint32_t spawn_generation,
                                   uint32_t part_id,
                                   const TkAdmgPose3D *world_pose);

/* =========================================================================
 * Wound Stamping, Bone-Local Evaluation, Texel Sampling & Drip Advection
 * ========================================================================= */

bool tk_actor_damage_stamp_wound(TkAdmgContext *ctx,
                                 const TkAdmgWoundRequest *req,
                                 TkAdmgWoundAnchor *out_anchor);

bool tk_actor_damage_eval_wound_world(const TkAdmgContext *ctx,
                                      const TkAdmgWoundAnchor *anchor,
                                      float out_world_pos[3],
                                      float out_world_normal[3],
                                      float out_world_tangent[3]);

size_t tk_actor_damage_get_actor_wounds(const TkAdmgContext *ctx,
                                        uint32_t actor_slot,
                                        TkAdmgWoundAnchor *out_wounds,
                                        size_t max_wounds);

/* Advect wet blood drips across posed limb tangent planes & adjacent limb seams,
 * writing back into stable rest-pose 1024x1024 RGBA8 charts and drying wetness
 * faster than dark-red pigment. */
void tk_actor_damage_advect_drips(TkAdmgContext *ctx,
                                  float dt_sec,
                                  const float gravity_world[3]);

bool tk_actor_damage_sample_texel(const TkAdmgContext *ctx,
                                  uint32_t actor_slot,
                                  float aux_u,
                                  float aux_v,
                                  TkAdmgTexel *out_texel);

bool tk_actor_damage_part_stats(const TkAdmgContext *ctx,
                                uint32_t actor_slot,
                                uint32_t part_id,
                                uint32_t *out_nonzero_px,
                                float *out_peak_pigment,
                                float *out_peak_wetness,
                                float *out_mean_age);

const uint8_t *tk_actor_damage_get_atlas_rgba8(const TkAdmgContext *ctx,
                                               uint32_t actor_slot,
                                               uint32_t *out_width,
                                               uint32_t *out_height);

/* =========================================================================
 * Camera-Hide Guard & Atomic Confirmed Finisher Sever / Cut-Cap Evaluation
 * ========================================================================= */

bool tk_actor_damage_report_camera_limb_hide(TkAdmgContext *ctx,
                                             uint32_t actor_slot,
                                             uint32_t spawn_generation,
                                             uint32_t part_id,
                                             bool camera_hidden);

TkAdmgSeverStatus tk_actor_damage_apply_confirmed_sever(TkAdmgContext *ctx,
                                                        const TkAdmgSeverRequest *req,
                                                        TkAdmgDetachedLimb *out_detached);

bool tk_actor_damage_update_detached_pose(TkAdmgContext *ctx,
                                          uint32_t detached_id,
                                          const TkAdmgPose3D *world_pose);

bool tk_actor_damage_get_actor_masks(const TkAdmgContext *ctx,
                                     uint32_t actor_slot,
                                     TkAdmgActorMasks *out_masks);

bool tk_actor_damage_acknowledge_blas_rebuild(TkAdmgContext *ctx,
                                              uint32_t actor_slot);

size_t tk_actor_damage_get_detached_limbs(const TkAdmgContext *ctx,
                                          TkAdmgDetachedLimb *out_limbs,
                                          size_t max_limbs);

bool tk_actor_damage_eval_cut_cap_world_ring(const TkAdmgContext *ctx,
                                             uint32_t actor_slot,
                                             uint32_t cap_id,
                                             uint32_t detached_id,
                                             TkAdmgRingEval *out_eval);

void tk_actor_damage_get_stats(const TkAdmgContext *ctx,
                               TkAdmgBudgetStats *out_stats);

#ifdef __cplusplus
}
#endif

#endif /* TK_ACTOR_DAMAGE_H */
