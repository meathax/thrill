/*
 * tk_presentation_provider.h — Thrill Kill (1998-10-13 USA Full Uncensored,
 *                              tk-us-19981013-uncensored) Live Runtime
 *                              Motion & Uncapped Presentation Provider
 *
 * Implements the host-side source-geometry presentation provider integrating
 * Thrill Kill's GAME.EXE 3D/2D render stream with psxrecomp's presentation GPU
 * API (presentation_gpu.h, presentation_scene.h, presentation_draw.h,
 * presentation_wide.h) and tk_motion_interp.h.
 *
 * Invariants:
 *   1. Guest CPU, RAM, GTE, GPU VRAM, input, RNG, timers, CD, audio, and MDEC
 *      are NEVER modified or re-executed by presentation sampling.
 *   2. Snapshots are completely value-copied and immutable once sealed: ZERO
 *      live guest RAM pointers exist inside snapshot buffers.
 *   3. Cadence detection measures actual intervals across VBlanks, controller
 *      polls, camera/mesh updates, display flips, and unique world images to
 *      distinguish 60 Hz vs 30 Hz vs hit-stop vs slow-mo finishers vs menu
 *      stills vs STR/MDEC video.
 *   4. _set_native_display_rate(1) is enabled ONLY when native 3D draws are
 *      verified fresh; _set_wide_display_rate(1) is enabled ONLY when a
 *      complete wide snapshot (PsxPresentationWideLayout + wide primitives)
 *      is captured.
 *   5. Discrete 2D/HUD/UI/movie packets are strictly separated from 3D world
 *      geometry and NEVER interpolate or ghost.
 *   6. Any discontinuity (scene cut, camera jump, teleport, overlay swap,
 *      hit-stop, MDEC active, topology mismatch, lost GL context) cleanly
 *      snaps to the newest complete native snapshot and increments exact
 *      reason-specific counters.
 */

#ifndef TK_PRESENTATION_PROVIDER_H
#define TK_PRESENTATION_PROVIDER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "presentation_draw.h"
#include "presentation_gpu.h"
#include "presentation_scene.h"
#include "presentation_wide.h"
#include "tk_motion_interp.h"

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Verified GAME.EXE (USA Full Uncensored 1998-10-13, tk-us-19981013-uncensored)
 * runtime hook & state addresses
 * (Directly disassembled & verified against work/uncensored-probe/inputs/GAME.EXE:
 *  load 0x80010000, entry 0x800665E0, payload 0x8F800, $gp 0x8009EE3C)
 * ========================================================================= */

#define TK_PRES_PLUGIN_ID                 "tk.presentation.motion"
#define TK_PRES_PACKAGE_ID                "tk.enhancement.motion"
#define TK_PRES_FEATURE_ID                "motion-interpolation"
#define TK_PRES_TELEMETRY_CMD             "tk_presentation_telemetry"
#define TK_PRES_REVISION_TAG              "tk-us-19981013-uncensored"

#define TK_GAME_EXE_LOAD_ADDR             0x80010000u
#define TK_GAME_EXE_ENTRY_PC              0x800665E0u
#define TK_GAME_EXE_PAYLOAD_SIZE          0x0008F800u
#define TK_GAME_EXE_GP                    0x8009EE3Cu
#define TK_GAME_EXE_SHA256                "b1d9bf906292b817287bd0ff2d9f3d3a4767b61f3c50e2ba4a7598001e27af31"

#define TK_GAME_ADDR_OVERLAY_BASE         0x800EEC90u /* Overlay RAM base (literal @ 0x8006669C; 11 kills + PRACTICE) */
#define TK_GAME_ADDR_SCREEN_WIDTH         0x8009F7A8u /* g_screen_width (gp+0x96C; 320/384/512/640) */
#define TK_GAME_ADDR_VBLANK_COUNTER       0x8009F54Cu /* g_vblank_counter (gp+0x710; inc in VSyncCb, >=2 = 30Hz) */
#define TK_GAME_ADDR_FB_INDEX             0x8009F550u /* g_db_idx (gp+0x714; double-buffer selector 0 or 1) */
#define TK_GAME_ADDR_GEOM_SCREEN_H        0x8009F358u /* g_geom_screen_h (gp+0x51C; projection H, combat 450 / default 350) */
#define TK_GAME_ADDR_RES_MODE_IDX         0x8009F35Cu /* g_res_mode_idx (gp+0x520; 0=320,1=384,2=512,3=640) */
#define TK_GAME_ADDR_ASPECT_SCALE_TABLE   0x800977F4u /* s32[4] Q12 X scales [4096,4915,6553,8192] */
#define TK_GAME_ADDR_CAMERA_VIEW_MTX      0x800A1C30u /* g_camera_view_mtx (32 B, row 0 aspect-scaled) */
#define TK_GAME_ADDR_CAMERA_OBJ           0x800CFD00u /* g_camera_obj (+0x08 pos, +0x0E rot, +0x14 scale) */
#define TK_GAME_ADDR_CAMERA_MATRIX        0x800BE6C8u /* Active bone-compose camera MATRIX (32 B, copied from 0x800A1C30) */
#define TK_GAME_ADDR_G_OBJECTS            0x800DB3E0u /* G_Objects[], stride 0x278 ([0]=Arena,[1..4]=P1..P4,[5..]=Props) */
#define TK_GAME_ADDR_G_OBJECTS_COUNT      0x8009F768u /* g_num_objects (gp+0x92C; dynamic upper bound >= 5) */
#define TK_GAME_G_OBJECTS_MIN_COUNT       6u
#define TK_GAME_G_OBJECTS_MAX_COUNT       48u         /* Bounded safely before limb skip table 0x800E2DF0 */
#define TK_GAME_G_OBJECT_STRIDE           0x278u      /* 632-byte G_Object stride in Full Uncensored GAME.EXE */
#define TK_GAME_G_OBJECT_OFF_MODEL_ID     0x02u       /* s16 model_id */
#define TK_GAME_G_OBJECT_OFF_HIDDEN       0x04u       /* u8 hidden flag */
#define TK_GAME_G_OBJECT_OFF_POS          0x08u       /* s16[3] world pos (x,y,z) */
#define TK_GAME_G_OBJECT_OFF_ROT          0x0Eu       /* s16[3] Euler rot (rx,ry,rz in 0..4095) */
#define TK_GAME_G_OBJECT_OFF_SCALE        0x14u       /* s16[3] Q12 scale (sx,sy,sz) */
#define TK_GAME_G_OBJECT_OFF_LIMB_MASK    0x68u       /* u32 limb_hide_mask */
#define TK_GAME_G_OBJECT_OFF_CHAR_ID      0x15Cu      /* s16 character_id (0..10; shifted +8 vs Aug Beta) */
#define TK_GAME_G_OBJECT_OFF_SKIP         0x25Eu      /* u8 skip_draw flag (shifted +8 vs Aug Beta) */
#define TK_GAME_ADDR_G_MODELS             0x800A6ED8u /* G_Models[], stride 0x2BC (+0x04 num_subobjs, +0x2B8 mask) */
#define TK_GAME_G_MODEL_STRIDE            0x2BCu
#define TK_GAME_G_MODEL_OFF_SUBOBJS       0x04u
#define TK_GAME_G_MODEL_OFF_MASK          0x2B8u
#define TK_GAME_ADDR_BONE_WORLD_MATRICES  0x800BDB38u /* Per-limb world MATRIX[] (0x20 stride) */
#define TK_GAME_ADDR_BONE_VIEW_MATRICES   0x800C2788u /* Per-limb screen/view MATRIX[] (0x20 stride) */
#define TK_GAME_ADDR_LIMB_SKIP_TABLE      0x800E2DF0u /* Per-limb / arena subobject skip table */
#define TK_GAME_ADDR_OT_DESC_TABLE        0x800C2760u /* 2 x 20-byte OT descriptors */
#define TK_GAME_ADDR_DISPENV_TABLE        0x800DB1B0u /* 2 x 20-byte DISPENV */
#define TK_GAME_ADDR_DRAWENV_TABLE        0x800DADF0u /* 2 x 92-byte DRAWENV */
#define TK_GAME_ADDR_GAME_MODE            0x800BE6F8u /* g_game_mode (0=Arc,1=VS,2=Team,3=Prac,4=best of N) */
#define TK_GAME_ADDR_ACTIVE_KILLER_SLOT   0x8009F634u /* g_active_killer_slot (gp+0x7F8; 0..3, or -1 inactive) */
#define TK_GAME_ADDR_ACTIVE_KILL_MOVE_ID  0x8009F8C4u /* g_active_kill_move_id (gp+0xA88) */
#define TK_GAME_ADDR_KILL_LOADER_STATE    0x8009FA00u /* g_kill_loader_state (gp+0xBC4; 0..6) */

#define TK_GAME_ADDR_VSYNC_CALLBACK       0x8006A0A0u /* game_vsync_callback (inc g_vblank_counter @ 0x8009F54C) */
#define TK_GAME_ADDR_JOYDRV_POLL_COMBAT   0x80066068u /* game_joydrv_poll_combat (controller poll) */
#define TK_GAME_ADDR_FRAME_BEGIN          0x80069608u /* game_frame_begin (flips g_db_idx @ 0x8009F550, ClearOTagR) */
#define TK_GAME_ADDR_FLIP_FRAME           0x80069A90u /* game_frame_present (30Hz wait, DrawSync, Flip, DrawOTag @ 0x80069D18) */
#define TK_GAME_ADDR_CAMERA_SETUP_PROJ    0x8006AC10u /* game_camera_setup_proj (builds 0x800A1C30 & 0x800BE6C8) */
#define TK_GAME_ADDR_DRAW_PRIM            0x8007B9CCu /* DrawPrim: text, sent past the ordering table */
#define TK_GAME_ADDR_DRAW_OTAG            0x8007BA28u /* DrawOTag submission boundary */
#define TK_GAME_ADDR_DRAW_ACTOR           0x8006A9A4u /* game_render_object (sole caller of 0x800787C4) */
#define TK_GAME_ADDR_MESH_RENDER_MASTER   0x800787C4u /* render_mesh_master */
#define TK_GAME_ADDR_BUILD_BONE_MATRIX    0x80079604u /* build_bone_matrix */
#define TK_GAME_ADDR_TRI_POLY_G3          0x80076954u /* 804-byte (0x324) POLY_G3 emitter */
#define TK_GAME_ADDR_TRI_POLY_FT3         0x80076C78u /* 804-byte (0x324) POLY_FT3 emitter */
#define TK_GAME_ADDR_TRI_POLY_GT3         0x800784A0u /* 804-byte (0x324) POLY_GT3 emitter */
#define TK_GAME_ADDR_SET_VIDEO_MODE       0x8006B28Cu /* game_init_screen_mode(w, h) */

#define TK_OVERLAY_ID_KILL_MIN            0x04u       /* KTOR.BIN */
#define TK_OVERLAY_ID_KILL_MAX            0x0Eu       /* KFIR.BIN */
#define TK_OVERLAY_ID_PRACTICE            0x0Fu       /* PRACTICE.BIN */

/* =========================================================================
 * Bounded capacity constants (zero dynamic allocation in hot path)
 * ========================================================================= */

#define TK_PRES_SNAPSHOT_SLOTS            6u
#define TK_PRES_MAX_OBJECTS               512u
#define TK_PRES_MAX_PRIMS_3D              16384u
#define TK_PRES_MAX_DISCRETE_2D           4096u
#define TK_PRES_MAX_TRIANGLES             32768u
#define TK_PRES_MAX_MATERIALS             32768u
#define TK_PRES_METRIC_WINDOW             256u
#define TK_PRES_UNCAPPED_SENTINEL_FPS     PSX_PRESENTATION_FPS_UNCAPPED
#define TK_PRES_UNCAPPED_INTERVAL_NS      PSX_PRESENTATION_INTERVAL_UNCAPPED
#define TK_PRES_UNCAPPED_FALLBACK_FPS     360

/* =========================================================================
 * Cadence Measurement & Classification
 * ========================================================================= */

typedef enum TkPresCadenceKind {
    TK_PRES_CADENCE_UNKNOWN           = 0,
    TK_PRES_CADENCE_NATIVE_60HZ       = 1, /* Fresh unique 3D world every 1 VBlank */
    TK_PRES_CADENCE_NATIVE_30HZ       = 2, /* Fresh unique 3D world every 2 VBlanks */
    TK_PRES_CADENCE_HIT_STOP          = 3, /* Intentional combat freeze hold */
    TK_PRES_CADENCE_SLOWMO_FINISHER   = 4, /* Kill overlay or >=3 VBlanks/world step */
    TK_PRES_CADENCE_MENU_STILL        = 5, /* 2D menu / warning / still / loading */
    TK_PRES_CADENCE_MDEC_MOVIE        = 6, /* STR / MDEC video cadence */
    TK_PRES_CADENCE_VARIABLE_SLOWDOWN = 7  /* Transient heavy-scene slowdown */
} TkPresCadenceKind;

typedef struct TkPresCadenceStats {
    TkPresCadenceKind kind;
    double            vblank_hz;
    double            controller_poll_hz;
    double            camera_update_hz;
    double            mesh_update_hz;
    double            flip_hz;
    double            unique_world_hz;
    uint32_t          median_world_vblank_gap;
    uint32_t          consecutive_fresh_1vbl;
    uint32_t          consecutive_identical_world;
    uint32_t          active_overlay_id;
    bool              native_draws_fresh;
    bool              mdec_active;
    bool              has_3d_world;
} TkPresCadenceStats;

/* =========================================================================
 * Discontinuity Classification & Diagnostic Counters
 * ========================================================================= */

typedef enum TkPresDiscontinuityReason {
    TK_PRES_DISC_NONE                = 0,
    TK_PRES_DISC_MISSING_PAIR        = 1,
    TK_PRES_DISC_SCENE_CUT           = 2,
    TK_PRES_DISC_CAMERA_JUMP         = 3,
    TK_PRES_DISC_OBJECT_TELEPORT     = 4,
    TK_PRES_DISC_OVERLAY_SWAP        = 5,
    TK_PRES_DISC_HIT_STOP            = 6,
    TK_PRES_DISC_MDEC_ACTIVE         = 7,
    TK_PRES_DISC_TOPOLOGY_MISMATCH   = 8,
    TK_PRES_DISC_LIFETIME_MISMATCH   = 9,
    TK_PRES_DISC_DISPLAY_MODE_CHANGE = 10,
    TK_PRES_DISC_PROJECTION_CHANGE   = 11,
    TK_PRES_DISC_LOST_GL_CONTEXT     = 12,
    TK_PRES_DISC_OVERFLOW_OR_REFUSED = 13
} TkPresDiscontinuityReason;

typedef struct TkPresDiscontinuityCounts {
    uint64_t missing_pair;
    uint64_t scene_cut;
    uint64_t camera_jump;
    uint64_t object_teleport;
    uint64_t overlay_swap;
    uint64_t hit_stop;
    uint64_t mdec_active;
    uint64_t topology_mismatch;
    uint64_t lifetime_mismatch;
    uint64_t display_mode_change;
    uint64_t projection_change;
    uint64_t lost_gl_context;
    uint64_t overflow_or_refused;
} TkPresDiscontinuityCounts;

/* =========================================================================
 * Value-Only Immutable Scene Capture Records (ZERO Guest RAM Pointers)
 * ========================================================================= */

enum TkPresObjectFlags {
    TK_PRES_OBJ_NONE        = 0u,
    TK_PRES_OBJ_RIGID       = 1u << 0,
    TK_PRES_OBJ_SKELETAL    = 1u << 1,
    TK_PRES_OBJ_ARENA       = 1u << 2,
    TK_PRES_OBJ_CUT         = 1u << 3,
    TK_PRES_OBJ_NATIVE_ONLY = 1u << 4,
    TK_PRES_OBJ_TELEPORT    = 1u << 5
};

typedef struct TkPresFrameBeginInfo {
    uint64_t                  guest_vblank;
    uint64_t                  capture_time_ns;
    uint32_t                  scene_id;
    uint32_t                  active_image_id;
    uint32_t                  overlay_id;          /* Read from 0x800EEC90 */
    int32_t                   display_x;
    int32_t                   display_y;
    int32_t                   display_w;
    int32_t                   display_h;
    int32_t                   screen_w_guest;      /* Read from 0x8009F7A8 */
    int32_t                   draw_clip[4];        /* Inclusive native VRAM clip */
    int32_t                   draw_ofs_x;
    int32_t                   draw_ofs_y;
    uint32_t                  draw_e1;
    uint32_t                  draw_e2;
    bool                      clear_bg;
    uint32_t                  bg_rgb;
    bool                      mdec_active;
    bool                      hit_stop_hint;
    bool                      wide_complete;       /* True iff full wide layout + prims */
    PsxPresentationWideLayout wide_layout;
} TkPresFrameBeginInfo;

typedef struct TkPresObjectDesc {
    uint64_t            object_id;     /* Semantic identity (actor/mesh/bone), never a ptr */
    uint64_t            lifetime_gen;  /* Incremented on actor/slot recycle */
    uint64_t            topology_hash; /* Primitive/vertex topology fingerprint */
    int32_t             actor_index;   /* 0x800787C4 caller actor/mesh index */
    int32_t             bone_index;    /* Bone index or -1 */
    PsxPresentationPose world_pose;    /* Decomposed position + unit quat + scale */
    uint32_t            flags;         /* Bitmask of TkPresObjectFlags */
} TkPresObjectDesc;

/* Ordered 3D triangle (vertex_count == 3) or quad (vertex_count == 4). */
typedef struct TkPresPrim3D {
    uint32_t                     object_index;   /* Returned by tk_presentation_provider_add_object */
    uint32_t                     draw_order;     /* Monotonic OT / submission order */
    uint16_t                     otz;            /* PS1 OTZ bucket (0..2047) */
    uint8_t                      vertex_count;   /* 3 (tri) or 4 (quad) */
    uint8_t                      gp0_opcode;     /* GP0 polygon opcode (0x20..0x3F) */
    double                       local_pos[4][3];/* Object-local 3D positions */
    float                        uv[4][2];       /* Texture coordinates */
    uint32_t                     rgba[4];        /* R in low byte, then G, B, A */
    uint16_t                     texpage;        /* GP0 texpage bits */
    uint16_t                     clut_x;         /* VRAM CLUT X (0..1023) */
    uint16_t                     clut_y;         /* VRAM CLUT Y (0..511) */
    uint32_t                     clut_version;   /* Immutable CLUT generation/hash */
    uint32_t                     texture_window; /* GP0(E2h) lower 20 bits */
    int16_t                      semi_mode;      /* -1 opaque, or PS1 mode 0..3 */
    uint32_t                     material_flags; /* PSX_PRESENTATION_* flags */
    uint8_t                      affine_uv;      /* 1 = PS1 affine UV, 0 = perspective */
    int16_t                      clip[4];        /* Inclusive native VRAM clip */
    uint16_t                     uv_limits[4];   /* [umin, vmin, umax, vmax] in 0..255 */
    PsxPresentationWidePrimitive wide_prim;      /* Captured wide placement metadata */
} TkPresPrim3D;

/* Discrete-only 2D/HUD/UI/movie packet: NEVER interpolated or ghosted. */
typedef enum TkPresDiscrete2DKind {
    TK_PRES_2D_HUD         = 0,
    TK_PRES_2D_UI          = 1,
    TK_PRES_2D_TEXT        = 2,
    TK_PRES_2D_FADE_COVER  = 3,
    TK_PRES_2D_MOVIE_FRAME = 4,
    TK_PRES_2D_EFFECT      = 5
} TkPresDiscrete2DKind;

typedef struct TkPresDiscrete2D {
    TkPresDiscrete2DKind         kind;
    uint32_t                     draw_order;
    uint16_t                     otz;
    uint8_t                      vertex_count;   /* 2 (line), 3 (tri), or 4 (quad/sprite) */
    uint8_t                      gp0_opcode;
    double                       screen_x[4];    /* Native draw-area pixel X */
    double                       screen_y[4];    /* Native draw-area pixel Y */
    float                        uv[4][2];
    uint32_t                     rgba[4];
    uint16_t                     texpage;
    uint16_t                     clut_x;
    uint16_t                     clut_y;
    uint32_t                     clut_version;
    uint32_t                     texture_window;
    int16_t                      semi_mode;      /* -1 opaque, or PS1 mode 0..3 */
    uint32_t                     material_flags; /* PSX_PRESENTATION_* flags */
    int16_t                      clip[4];
    uint16_t                     uv_limits[4];
    PsxPresentationWidePrimitive wide_prim;
} TkPresDiscrete2D;

/* =========================================================================
 * Provider Configuration, Alpha Sampling & Build Result
 * ========================================================================= */

typedef struct TkPresProviderConfig {
    TkMotionPolicy policy;
    int            target_fps;                 /* Used for TK_POLICY_FIXED_CAP (1..1000) */
    bool           vsync_requested;            /* Always forced off in TK_POLICY_UNCAPPED */
    double         camera_jump_dist;           /* World units (default 512.0) */
    double         camera_jump_rad;            /* Radians (default 0.348 = 20 deg) */
    double         object_teleport_dist;       /* World units (default 768.0) */
    bool           allow_small_zoom_blend;     /* Mirrors psx_presentation_scene_set_zoom */
    uint64_t       uncapped_native_reserve_ns; /* Headroom before next native VBlank */
    bool           discrete_hold_older_before_t1; /* Zero-order hold 2D on older until alpha==1 */
} TkPresProviderConfig;

/* Optional external alpha sampler hook (e.g. wired from tk_motion_interp).
 * Must return nonzero and write finite alpha in [0, 1] when valid. */
typedef int (*TkPresAlphaSamplerFn)(void *user,
                                    uint64_t prev_ns,
                                    uint64_t curr_ns,
                                    uint64_t now_ns,
                                    double *out_alpha);

typedef struct TkPresBuildResult {
    bool                      ok;
    bool                      interpolated;
    bool                      snapped_to_newest;
    bool                      wide_applied;
    TkPresDiscontinuityReason discontinuity;
    double                    effective_alpha;
    uint32_t                  triangle_count;
    uint32_t                  material_count;
    uint32_t                  interpolated_objects;
    uint32_t                  snapped_objects;
    uint32_t                  discrete_2d_prims;
    PsxPresentationCamera     sampled_camera;
    int                       output_crop[4];
} TkPresBuildResult;

typedef struct TkPresTelemetry {
    double                    native_hz;
    double                    present_hz;
    uint64_t                  unique_samples;
    uint64_t                  repeated_samples;
    uint64_t                  dropped_samples;
    TkPresDiscontinuityCounts discontinuity_counts;
    double                    p50_ms;
    double                    p95_ms;
    double                    p99_ms;
    double                    added_latency_ms;
    double                    added_latency_p95_ms;
    double                    prepare_p50_ms;
    double                    prepare_p95_ms;
    double                    prepare_p99_ms;
    TkPresCadenceStats        cadence;
    TkMotionPolicy            motion_policy;
    int                       effective_target_fps;
    bool                      runtime_uncapped_native;
    bool                      native_display_rate_active;
    bool                      wide_display_rate_active;
    uint64_t                  scene_epoch;
    uint32_t                  active_overlay_id;
    uint32_t                  overlay_generation;
    uint32_t                  game_mode;
    int32_t                   active_killer_slot;
    uint32_t                  active_kill_move_id;
    uint32_t                  kill_loader_state;
    double                    last_alpha;
    uint32_t                  last_triangle_count;
    uint32_t                  last_discrete_2d_count;
    const char               *revision;
    PsxPresentationUncappedStats runtime_uncapped_stats;
} TkPresTelemetry;

/* =========================================================================
 * Pure Math, Uncapped Slot & Camera Decomposition Helpers
 * ========================================================================= */

void tk_presentation_config_default(TkPresProviderConfig *cfg);

/* Decompose a world-to-view 3x3 linear matrix + translation (e.g. GAME.EXE
 * 0x800BE6C8) into camera-to-world position + shortest-arc unit quaternion,
 * retaining any Q12 roundoff/lens residual in camera->view_linear so alpha=0/1
 * endpoints match native projection exactly. */
int tk_presentation_decompose_camera_matrix(const double view_linear[9],
                                            const double view_translation[3],
                                            double focal_x,
                                            double focal_y,
                                            double center_x,
                                            double center_y,
                                            double near_z,
                                            PsxPresentationCamera *out_camera);

int tk_presentation_decompose_gte_camera(const int16_t r_q12[9],
                                         const int32_t t[3],
                                         double focal_x,
                                         double focal_y,
                                         double center_x,
                                         double center_y,
                                         double near_z,
                                         PsxPresentationCamera *out_camera);

/* Thrill Kill aspect-aware camera decomposition: game_camera_setup_proj
 * (0x8006AC10) premultiplies row 0 of g_camera_view_mtx (0x800A1C30) by
 * g_aspect_scale_table[mode] (0x800977F4: 4096=320, 4915=384, 6553=512, 8192=640).
 * This un-scales row 0 into focal_x = h * (aspect_x_q12 / 4096.0) before
 * polar decomposition so the extracted quaternion is pure, shear-free SO(3). */
int tk_presentation_decompose_tk_camera(const int16_t r_q12[9],
                                        const int32_t t[3],
                                        int32_t aspect_x_q12,
                                        double geom_screen_h,
                                        double center_x,
                                        double center_y,
                                        double near_z,
                                        PsxPresentationCamera *out_camera);

const char *tk_presentation_cadence_name(TkPresCadenceKind kind);

/* =========================================================================
 * Provider Lifecycle, Capture & Presentation Entry Points
 * ========================================================================= */

int  tk_presentation_provider_activate(const TkPresProviderConfig *cfg);
void tk_presentation_provider_deactivate(void);
void tk_presentation_provider_reset(TkPresDiscontinuityReason reason);
void tk_presentation_provider_set_config(const TkPresProviderConfig *cfg);
/* The GPU list DMA is about to start (after HUD placement): seals the frame. */
void tk_presentation_provider_on_list_kick(uint32_t head);
void tk_presentation_provider_set_render_flags(bool perspective_uv, bool allow_dither);
void tk_presentation_provider_notify_context_lost(void);

void tk_presentation_set_alpha_sampler(TkPresAlphaSamplerFn fn, void *user);

/* Cadence & state observation hooks (emulation thread). */
void tk_presentation_provider_note_vblank(uint64_t guest_vblank, uint64_t host_now_ns);
void tk_presentation_provider_note_controller_poll(uint64_t guest_vblank,
                                                   uint64_t host_now_ns,
                                                   uint32_t pad_mask);
void tk_presentation_provider_note_overlay(uint32_t overlay_id);

/* Immutable double-buffered scene capture (emulation thread). */
int  tk_presentation_provider_begin_frame(const TkPresFrameBeginInfo *info);
int  tk_presentation_provider_set_camera(const PsxPresentationCamera *cam,
                                         const double raw_linear[9],
                                         const double raw_translation[3]);
int  tk_presentation_provider_add_object(const TkPresObjectDesc *desc,
                                         uint32_t *out_object_index);
int  tk_presentation_provider_add_prim_3d(const TkPresPrim3D *prim);
int  tk_presentation_provider_add_discrete_2d(const TkPresDiscrete2D *pkt);
int  tk_presentation_provider_end_frame(uint64_t host_now_ns);

/* Presentation callbacks (GL/VK owner thread; also directly testable). */
int      tk_presentation_provider_present_boundary(int display_x,
                                                   int display_y,
                                                   int width,
                                                   int height,
                                                   int repeated,
                                                   int output_crop[4]);
uint64_t tk_presentation_provider_prepare_sample(double pair_alpha,
                                                 TkPresBuildResult *out_result);

/* Inspect the most recently built triangle/material stream (owner/test thread). */
const PsxPresentationTriangle *tk_presentation_provider_last_triangles(uint32_t *out_count);
const PsxPresentationMaterial *tk_presentation_provider_last_materials(uint32_t *out_count);

/* Thread-safe telemetry snapshot & JSON formatting (Section 09 & 11). */
void tk_presentation_get_telemetry(TkPresTelemetry *out);
int  tk_presentation_telemetry_json(char *out, size_t capacity);

#ifdef __cplusplus
}
#endif

#endif /* TK_PRESENTATION_PROVIDER_H */
