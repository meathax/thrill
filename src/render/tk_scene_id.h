/*
 * tk_scene_id.h — Thrill Kill (USA Full Uncensored, 1998-10-13) Scene
 *                 Inventory & Multi-Signal Scene Classifier
 *
 * Original C11 implementation for the Thrill Kill PC recompilation project.
 * Identifies every screen and coexisting transition/overlay layer using
 * multiple independent signals (active image, overlay, guest flow state,
 * display mode, draw phase, GTE 3D activity, MDEC stream, still/stream hash,
 * and primitive count) so wide presentation never flickers to 4:3.
 */

#ifndef TK_SCENE_ID_H
#define TK_SCENE_ID_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Verified USA Full Uncensored (1998-10-13) revision & executable digests. */
#define TK_SCENE_REVISION_KEY          "tk-us-19981013-uncensored"
#define TK_SCENE_DISC_PROBE_KEY        "tk-us-uncensored-slus00752"
#define TK_SCENE_BOOT_EXE_SHA256       "1cbbcbfe17dc682d4a62bf3063164cc9fb1c629d77e91d7256f3b5b45c77b4e7"
#define TK_SCENE_BOOT_EXE_SHA256_PFX   "1cbbcbfe17dc682d"
#define TK_SCENE_MAIN_EXE_SHA256       "b1d9bf906292b817287bd0ff2d9f3d3a4767b61f3c50e2ba4a7598001e27af31"
#define TK_SCENE_MAIN_EXE_SHA256_PFX   "b1d9bf906292b817"
#define TK_SCENE_BUILTIN_STILL_COUNT   5u
#define TK_SCENE_BUILTIN_STR_COUNT     14u

/* Complete scene inventory covering every Thrill Kill screen. */
typedef enum TkSceneId {
    TK_SCENE_UNKNOWN = 0,
    TK_SCENE_BOOT_BIOS,
    TK_SCENE_WARNING,
    TK_SCENE_FMV_PARADOX,
    TK_SCENE_FMV_VIRGIN,
    TK_SCENE_FMV_CREDITS,
    TK_SCENE_FMV_ENDING,
    TK_SCENE_TITLE,
    TK_SCENE_ATTRACT_DEMO,
    TK_SCENE_MAIN_MENU,
    TK_SCENE_MODE_SELECT,
    TK_SCENE_CHAR_SELECT,
    TK_SCENE_ARENA_SELECT,
    TK_SCENE_LOADING,
    TK_SCENE_FIGHT_3D,
    TK_SCENE_FIGHT_FINISHER,
    TK_SCENE_PRACTICE,
    TK_SCENE_PAUSE_OVERLAY,
    TK_SCENE_OPTIONS,
    TK_SCENE_CONTROLS_DIAGRAM,
    TK_SCENE_MEMCARD,
    TK_SCENE_MATCH_RESULTS,
    TK_SCENE_CONTINUE,
    TK_SCENE_GAME_OVER,
    TK_SCENE_COUNT
} TkSceneId;

/* Active executable image identity (USA Full Uncensored 1998-10-13 profile). */
typedef enum TkProgramImageId {
    TK_IMAGE_UNKNOWN = 0,
    TK_IMAGE_BIOS = 1,
    TK_IMAGE_BOOT_SLUS_00752 = 2, /* SLUS_007.52 @ 0x801A0000, entry 0x801B1F34 */
    TK_IMAGE_MAIN_GAME_EXE = 3    /* GAME.EXE    @ 0x80010000, entry 0x800665E0 */
} TkProgramImageId;

/* Active dynamic overlay loaded into the shared overlay region. */
typedef enum TkOverlayId {
    TK_OVERLAY_NONE = 0,
    TK_OVERLAY_PRACTICE = 1,      /* PSXDATA/PRACTICE.BIN */
    TK_OVERLAY_KILL_APE = 2,      /* PSXDATA/KILLS/APE/KAPE.BIN */
    TK_OVERLAY_KILL_CANIBAL = 3,  /* PSXDATA/KILLS/CANIBAL/KCAN.BIN */
    TK_OVERLAY_KILL_CONTORT = 4,  /* PSXDATA/KILLS/CONTORT/KCNT.BIN */
    TK_OVERLAY_KILL_DEMON = 5,    /* PSXDATA/KILLS/DEMON/KDMN.BIN */
    TK_OVERLAY_KILL_DOCTOR = 6,   /* PSXDATA/KILLS/DOCTOR/KDOC.BIN */
    TK_OVERLAY_KILL_DOMINA = 7,   /* PSXDATA/KILLS/DOMINA/KDOM.BIN */
    TK_OVERLAY_KILL_FIRE = 8,     /* PSXDATA/KILLS/FIRE/KFIR.BIN */
    TK_OVERLAY_KILL_HAFFHAFF = 9, /* PSXDATA/KILLS/HAFFHAFF/KHAF.BIN */
    TK_OVERLAY_KILL_IMP = 10,     /* PSXDATA/KILLS/IMP/KIMP.BIN */
    TK_OVERLAY_KILL_JESTER = 11,  /* PSXDATA/KILLS/JESTER/KJES.BIN */
    TK_OVERLAY_KILL_TORTURE = 12, /* PSXDATA/KILLS/TORTURE/KTOR.BIN */
    TK_OVERLAY_KILL_GENERIC = 13  /* Verified finisher overlay */
} TkOverlayId;

/* High-level GPU drawing phase observed for the current frame. */
typedef enum TkDrawPhase {
    TK_DRAW_PHASE_NONE = 0,            /* No draw packets (CD seek / static hold) */
    TK_DRAW_PHASE_DIRECT_FB_STILL = 1, /* Direct VRAM / framebuffer still image */
    TK_DRAW_PHASE_MDEC_STREAM = 2,     /* 24-bit or 15-bit MDEC STR video */
    TK_DRAW_PHASE_2D_FRONT_UI = 3,     /* 2D menu / front-end sprites */
    TK_DRAW_PHASE_3D_WORLD = 4,        /* 3D arena world polygons only */
    TK_DRAW_PHASE_3D_WITH_HUD = 5,     /* 3D arena world + 2D HUD overlay */
    TK_DRAW_PHASE_MODAL_OVERLAY = 6,   /* Modal pause / dialog drawn over base */
    TK_DRAW_PHASE_TRANSITION_FADE = 7  /* Screen fade-out / fade-in pass */
} TkDrawPhase;

/* Widescreen presentation strategy assigned to each scene. */
typedef enum TkWideStrategy {
    TK_WIDE_STRATEGY_NATIVE_43_BIOS = 0,       /* Authentic 4:3 BIOS boot */
    TK_WIDE_STRATEGY_NATIVE_3D_WORLD = 1,      /* True 4/3 H-FOV reveal + edge HUD */
    TK_WIDE_STRATEGY_RECOMPOSED_2D_UI = 2,     /* Full-width bg + centered/anchored UI */
    TK_WIDE_STRATEGY_INDUSTRIAL_FRAME_STILL = 3, /* Undistorted 4:3 still + industrial side wings */
    TK_WIDE_STRATEGY_INDUSTRIAL_FRAME_FMV = 4, /* Undistorted 4:3 STR + industrial cinema wings */
    TK_WIDE_STRATEGY_MODAL_OVER_BASE = 5       /* Overlay inheriting underlying 16:9 base */
} TkWideStrategy;

/*
 * Normalized guest flow state tokens packed into guest_state_word:
 *   bits  0..15: TkGuestFlowCode (base flow state from same-build bridge)
 *   bits 16..31: orthogonal overlay/transition flags (TK_GUEST_FLAG_*)
 */
typedef enum TkGuestFlowCode {
    TK_GUEST_STATE_UNKNOWN = 0,
    TK_GUEST_STATE_BOOT_BIOS = 1,
    TK_GUEST_STATE_WARNING = 2,
    TK_GUEST_STATE_FMV_PARADOX = 3,
    TK_GUEST_STATE_FMV_VIRGIN = 4,
    TK_GUEST_STATE_FMV_CREDITS = 5,
    TK_GUEST_STATE_FMV_ENDING = 6,
    TK_GUEST_STATE_TITLE = 7,
    TK_GUEST_STATE_ATTRACT_DEMO = 8,
    TK_GUEST_STATE_MAIN_MENU = 9,
    TK_GUEST_STATE_MODE_SELECT = 10,
    TK_GUEST_STATE_CHAR_SELECT = 11,
    TK_GUEST_STATE_ARENA_SELECT = 12,
    TK_GUEST_STATE_LOADING = 13,
    TK_GUEST_STATE_FIGHT_3D = 14,
    TK_GUEST_STATE_FIGHT_FINISHER = 15,
    TK_GUEST_STATE_PRACTICE = 16,
    TK_GUEST_STATE_PAUSE_OVERLAY = 17,
    TK_GUEST_STATE_OPTIONS = 18,
    TK_GUEST_STATE_CONTROLS_DIAGRAM = 19,
    TK_GUEST_STATE_MEMCARD = 20,
    TK_GUEST_STATE_MATCH_RESULTS = 21,
    TK_GUEST_STATE_CONTINUE = 22,
    TK_GUEST_STATE_GAME_OVER = 23
} TkGuestFlowCode;

#define TK_GUEST_STATE_CODE_MASK       0x0000FFFFu
#define TK_GUEST_FLAG_PAUSED           (1u << 16)
#define TK_GUEST_FLAG_FADING_OUT       (1u << 17)
#define TK_GUEST_FLAG_FADING_IN        (1u << 18)
#define TK_GUEST_FLAG_LOADING_PENDING  (1u << 19)
#define TK_GUEST_FLAG_ATTRACT_MODE     (1u << 20)
#define TK_GUEST_FLAG_FINISHER_ACTIVE  (1u << 21)
#define TK_GUEST_FLAG_PRACTICE_MODE    (1u << 22)
#define TK_GUEST_FLAG_MODAL_DIALOG     (1u << 23)

/* Bitmask of HUD / UI element families expected on a screen. */
enum {
    TK_HUD_MASK_NONE          = 0u,
    TK_HUD_MASK_FIGHT_CORNERS = 1u << 0,
    TK_HUD_MASK_TIMER_CALLOUT = 1u << 1,
    TK_HUD_MASK_ROSTER_GRID   = 1u << 2,
    TK_HUD_MASK_PLAYER_PANELS = 1u << 3,
    TK_HUD_MASK_MENU_LIST     = 1u << 4,
    TK_HUD_MASK_MODAL_PANEL   = 1u << 5,
    TK_HUD_MASK_STILL_FRAME   = 1u << 6,
    TK_HUD_MASK_FMV_FRAME     = 1u << 7,
    TK_HUD_MASK_PROMPTS       = 1u << 8
};

/* Authoritative per-screen inventory row (Section 08 contract). */
typedef struct TkSceneInventoryEntry {
    TkSceneId scene_id;
    const char *name;
    TkProgramImageId expected_image_id;
    const char *program_digest_prefix;
    const char *state_evidence;
    uint32_t default_ref_w;
    uint32_t default_ref_h;
    TkDrawPhase default_draw_phase;
    TkWideStrategy wide_strategy;
    uint8_t has_3d_world;
    uint8_t is_overlay;
    uint8_t is_finite_still;
    uint8_t is_fmv;
    uint32_t hud_groups_mask;
    const char *background_policy;
    const char *prompt_roles;
    const char *fade_transition_behavior;
    const char *asset_hint;
} TkSceneInventoryEntry;

/* Multi-signal frame observation fed into the scene classifier. */
typedef struct TkSceneSignals {
    TkProgramImageId active_image_id;
    TkOverlayId overlay_id;
    uint32_t guest_state_word;
    uint32_t display_mode_w;
    uint32_t display_mode_h;
    TkDrawPhase draw_phase;
    bool has_3d_gte_prims;
    bool has_mdec_stream;
    uint64_t active_still_hash;
    uint32_t prim_count;
} TkSceneSignals;

/* Confidence tier of a scene classification decision. */
typedef enum TkSceneConfidence {
    TK_CONFIDENCE_NONE = 0,
    TK_CONFIDENCE_LOW = 1,
    TK_CONFIDENCE_MEDIUM = 2,
    TK_CONFIDENCE_HIGH = 3,
    TK_CONFIDENCE_RETAINED = 4 /* Cleanly held across no-draw/fade transition */
} TkSceneConfidence;

/* Classifier output for a frame, including dual-layer transition state. */
typedef struct TkSceneClassification {
    TkSceneId primary_scene;
    TkSceneId transition_overlay_scene;
    TkSceneConfidence confidence;
    uint8_t confidence_score;       /* 0..100 */
    uint8_t signal_agreement_count; /* Number of independent agreeing signals */
    bool wide_active;               /* True if 16:9 composition remains active */
    bool transition_active;         /* True during fade or overlay coexistence */
    TkWideStrategy effective_strategy;
} TkSceneClassification;

#define TK_SCENE_CUSTOM_HASH_MAX 32u

typedef struct TkStillHashBinding {
    uint64_t hash;
    TkSceneId scene_id;
} TkStillHashBinding;

/* Stateful scene classifier tracking stable base scene and transition layers. */
typedef struct TkSceneClassifier {
    TkSceneId stable_primary;
    TkSceneId active_overlay;
    TkWideStrategy stable_strategy;
    bool stable_wide_active;
    uint32_t retained_frames;
    uint32_t display_w;
    uint32_t display_h;
    TkProgramImageId last_image_id;
    size_t custom_hash_count;
    TkStillHashBinding custom_hashes[TK_SCENE_CUSTOM_HASH_MAX];
} TkSceneClassifier;

/* Inventory queries. */
const TkSceneInventoryEntry *tk_scene_inventory_get(TkSceneId id);
const TkSceneInventoryEntry *tk_scene_inventory_table(size_t *out_count);
const char *tk_scene_name(TkSceneId id);
bool tk_scene_is_valid(TkSceneId id);
bool tk_scene_is_kill_overlay(TkOverlayId overlay_id);

/* Deterministic FNV-1a 64-bit hash for normalized disc asset / still names. */
uint64_t tk_still_hash_name(const char *asset_name);

/* Resolve a built-in or registered still/stream hash to its scene ID. */
TkSceneId tk_scene_from_still_hash(const TkSceneClassifier *ctx, uint64_t hash);

/* Classifier lifecycle & runtime hash registration. */
void tk_scene_classifier_init(TkSceneClassifier *ctx);
void tk_scene_classifier_reset(TkSceneClassifier *ctx);
bool tk_scene_classifier_register_still_hash(TkSceneClassifier *ctx,
                                             uint64_t hash,
                                             TkSceneId scene_id);

/*
 * Multi-signal scene classifier.
 * If ctx != NULL, tracks stable primary scenes and coexisting transition /
 * pause overlay layers without flickering to 4:3.
 * If ctx == NULL, performs a pure single-frame stateless classification.
 */
TkSceneClassification tk_scene_classify(TkSceneClassifier *ctx,
                                        const TkSceneSignals *signals);

#ifdef __cplusplus
}
#endif

#endif /* TK_SCENE_ID_H */
