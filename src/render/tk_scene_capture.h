/*
 * tk_scene_capture.h — Thrill Kill Remaster M1
 *                      World Scene Capture, Immutable 6-Slot Ring & Bounded OT Walker
 *
 * Targets the verified October 1998 Full Uncensored disc:
 *   Thrill Kill (U) [SLUS-00752] · 1998-10-13 14:57:08 · tk-us-19981013-uncensored
 *
 * Invariants:
 *   1. ZERO live guest RAM pointers exist inside any sealed TkCaptureFrame or
 *      its sub-records. Render-thread readers acquire immutable pinned slots
 *      from the 6-slot capture ring with zero locks during rendering.
 *   2. Preserves BOTH views of the scene:
 *        - Submitted view (ordered_draws[] + faces[] where was_submitted==true)
 *          reproducing the exact original OT draw stream.
 *        - Complete pre-cull world view (faces[] including was_submitted==false)
 *          supplying off-camera shadows, GI bounce, reflections, and wide edges.
 *   3. Strictly separates camera frustum culling from intentionally hidden limbs
 *      (+0x68 / +0x2B8) and hidden/deleted/skipped objects (+0x04 / +0x02 / +0x25E):
 *      an intentionally removed limb or deleted object ALWAYS receives
 *      TK_PASS_NONE and is NEVER resurrected as a shadow caster.
 *   4. Stable face identity (mesh_key, limb, batch, source_face, vertex_keys[3])
 *      is stored independently of OT traversal order (ot_order) so sorted OT
 *      reversals or culling changes NEVER mis-pair geometry.
 *   5. Strict pointer, alignment, signed-format, count*stride overflow, and
 *      last-referenced-word validation (accounting for G3/FT3/GT3 vertex triplet
 *      spanning +4 bytes past the nominal record stride).
 *   6. Bounded OT traversal with O(1) visited-address cycle detection and clean
 *      overflow rejection-as-a-unit (never publishing half-captured frames).
 */

#ifndef TK_SCENE_CAPTURE_H
#define TK_SCENE_CAPTURE_H

#include "tk_impact_events.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Verified October 1998 GAME.EXE & SLUS_007.52 Hook & Memory Constants
 * (Static & disassembly verified against tk-us-19981013-uncensored)
 * ========================================================================= */

#define TK_OCT98_REVISION_KEY             "tk-us-19981013-uncensored"
#define TK_OCT98_DISC_PROBE_KEY           "tk-us-uncensored-slus00752"
#define TK_OCT98_PS1_RAM_SIZE             0x00200000u

/* Resident executable geometry */
#define TK_OCT98_BOOT_LOAD_ADDR           0x801A0000u
#define TK_OCT98_BOOT_ENTRY_PC            0x801B1F34u
#define TK_OCT98_BOOT_TEXT_SIZE           0x00047000u
#define TK_OCT98_GAME_LOAD_ADDR           0x80010000u
#define TK_OCT98_GAME_ENTRY_PC            0x800665E0u
#define TK_OCT98_GAME_TEXT_SIZE           0x0008F800u

/* Camera setup (0x8006AC10) */
#define TK_OCT98_FN_CAMERA_SETUP          0x8006AC10u
#define TK_OCT98_ADDR_CAMERA_OBJ          0x800CFD00u /* +0x08 pos, +0x0E rot, +0x14 scale */
#define TK_OCT98_ADDR_CAMERA_VIEW_MTX     0x800A1C30u /* 32-byte PS1 MATRIX */
#define TK_OCT98_ADDR_BONE_CAMERA_MTX     0x800BE6C8u /* 32-byte PS1 MATRIX used by 0x80079604 */
#define TK_OCT98_ADDR_GEOM_SCREEN_H       0x8009F358u /* Projection H */
#define TK_OCT98_ADDR_RES_MODE_IDX        0x8009F35Cu /* 0=320, 1=384, 2=512, 3=640 */
#define TK_OCT98_ADDR_SCREEN_WIDTH        0x8009F7A8u /* Guest horizontal width */
#define TK_OCT98_ADDR_ASPECT_SCALE_TABLE  0x800977F4u /* int32[4] Q12: 4096,4915,6553,8192 */
#define TK_OCT98_SCALE_Q12_0              4096
#define TK_OCT98_SCALE_Q12_1              4915
#define TK_OCT98_SCALE_Q12_2              6553
#define TK_OCT98_SCALE_Q12_3              8192

/* Actor draw (0x8006A9A4) -> Mesh master (0x800787C4) */
#define TK_OCT98_FN_ACTOR_DRAW            0x8006A9A4u
#define TK_OCT98_FN_MESH_MASTER           0x800787C4u
#define TK_OCT98_ADDR_G_OBJECTS           0x800DB3E0u
#define TK_OCT98_G_OBJECT_STRIDE          0x278u
#define TK_OCT98_OBJ_OFS_ID               0x00u       /* int16 */
#define TK_OCT98_OBJ_OFS_MODEL_ID         0x02u       /* int16 (-1 = deleted/inactive) */
#define TK_OCT98_OBJ_OFS_HIDDEN           0x04u       /* uint8 (1 = intentionally hidden) */
#define TK_OCT98_OBJ_OFS_POS              0x08u       /* int16[3] */
#define TK_OCT98_OBJ_OFS_ROT              0x0Eu       /* int16[3] */
#define TK_OCT98_OBJ_OFS_SCALE            0x14u       /* int16[3] */
#define TK_OCT98_OBJ_OFS_Z_BIAS           0x1Eu       /* int16 */
#define TK_OCT98_OBJ_OFS_MASK             0x68u       /* uint32 limb hide bitmask */
#define TK_OCT98_OBJ_OFS_CHARACTER        0x15Cu      /* int16 character ID */
#define TK_OCT98_OBJ_OFS_SKIP             0x25Eu      /* uint8/int16 skip flag */
#define TK_OCT98_ADDR_OBJECT_BOUND        0x8009F768u /* Dynamic object bound (NO 6-object cap) */

#define TK_OCT98_ADDR_G_MODELS            0x800A6ED8u
#define TK_OCT98_G_MODEL_STRIDE           0x2BCu
#define TK_OCT98_MODEL_OFS_SUBOBJ_PTR     0x00u       /* uint32 pointer to 16-byte subobj table */
#define TK_OCT98_MODEL_OFS_SUBOBJ_COUNT   0x04u       /* uint32 limb/subobject count */
#define TK_OCT98_MODEL_OFS_MASK           0x2B8u      /* uint32 limb hide bitmask copy */

/* Limb matrices (0x80079604) & Arena skip table */
#define TK_OCT98_FN_LIMB_MATRICES         0x80079604u
#define TK_OCT98_ADDR_LIMB_WORLD_MTX      0x800BDB38u /* Stride 0x20 PS1 MATRIX[] */
#define TK_OCT98_ADDR_LIMB_VIEW_MTX       0x800C2788u /* Stride 0x20 PS1 MATRIX[] */
#define TK_OCT98_LIMB_MTX_STRIDE          0x20u
#define TK_OCT98_ADDR_LIMB_SKIP_TABLE     0x800E2DF0u /* uint8[] arena-only (model 0) skip table */
#define TK_OCT98_ADDR_OT_DESC_TABLE       0x800C2760u /* 2 x 20-byte OT descriptors */

/* Triangle emitters (G3 / FT3 / GT3) & double-buffer selector */
#define TK_OCT98_FN_TRI_G3                0x80076954u
#define TK_OCT98_STRIDE_G3                0x44u
#define TK_OCT98_PKT0_OFS_G3              0x04u
#define TK_OCT98_PKT1_OFS_G3              0x20u
#define TK_OCT98_PKT_BYTES_G3             0x1Cu       /* 7 words (tag + 6 GP0 words) */
#define TK_OCT98_VPTR_OFS_G3              0x3Cu       /* 3 x uint32 vertex ptrs (+0x3C,+0x40,+0x44) */

#define TK_OCT98_FN_TRI_FT3               0x80076C78u
#define TK_OCT98_STRIDE_FT3               0x4Cu
#define TK_OCT98_PKT0_OFS_FT3             0x04u
#define TK_OCT98_PKT1_OFS_FT3             0x24u
#define TK_OCT98_PKT_BYTES_FT3            0x20u       /* 8 words (tag + 7 GP0 words) */
#define TK_OCT98_VPTR_OFS_FT3             0x44u       /* 3 x uint32 vertex ptrs (+0x44,+0x48,+0x4C) */

#define TK_OCT98_FN_TRI_GT3               0x800784A0u
#define TK_OCT98_STRIDE_GT3               0x5Cu
#define TK_OCT98_PKT0_OFS_GT3             0x04u
#define TK_OCT98_PKT1_OFS_GT3             0x2Cu
#define TK_OCT98_PKT_BYTES_GT3            0x28u       /* 10 words (tag + 9 GP0 words) */
#define TK_OCT98_VPTR_OFS_GT3             0x54u       /* 3 x uint32 vertex ptrs (+0x54,+0x58,+0x5C) */

/* Notice: in all 3 emitters, v2_ptr sits at (vptr_ofs + 8) == stride, spanning
 * 4 bytes into the next record header. Last referenced byte is base + count*stride + 4. */
#define TK_OCT98_TRI_BOUNDARY_OVERHANG    4u
#define TK_OCT98_ADDR_BUFFER_SEL          0x8009F550u /* Double-buffer selector (0 or non-zero) */

/* Verified 804-byte (0x324) Oct-1998 widescreen preflight span & branch sites */
#define TK_OCT98_TRI_SPAN_BYTES           0x324u      /* 804 bytes */
#define TK_OCT98_G3_BR_MAIN_L             0x80076A60u
#define TK_OCT98_G3_BR_MAIN_R             0x80076A8Cu
#define TK_OCT98_G3_BR_TAIL_L             0x80076B94u
#define TK_OCT98_G3_BR_TAIL_R             0x80076BBCu
#define TK_OCT98_FT3_BR_MAIN_L            0x80076D84u
#define TK_OCT98_FT3_BR_MAIN_R            0x80076DB0u
#define TK_OCT98_FT3_BR_TAIL_L            0x80076EB8u
#define TK_OCT98_FT3_BR_TAIL_R            0x80076EE0u
#define TK_OCT98_GT3_BR_MAIN_L            0x800785ACu
#define TK_OCT98_GT3_BR_MAIN_R            0x800785D8u
#define TK_OCT98_GT3_BR_TAIL_L            0x800786E0u
#define TK_OCT98_GT3_BR_TAIL_R            0x80078708u

/* Present, DrawOTag & DMA2 kick boundaries */
#define TK_OCT98_FN_PRESENT               0x80069A90u
#define TK_OCT98_CALL_DRAW_OTAG           0x80069D18u
#define TK_OCT98_FN_DRAW_OTAG             0x8007BA28u
#define TK_OCT98_ADDR_VBLANK_COUNT        0x8009F54Cu
#define TK_OCT98_FN_DMA2_KICK_MAIN        0x8007D148u
#define TK_OCT98_FN_DMA2_KICK_BOOT        0x801B60D0u

/* =========================================================================
 * Bounded Capture Capacities & Ring Constants
 * ========================================================================= */

#define TK_CAPTURE_RING_SLOTS             6u
#define TK_CAP_MAX_LIMBS_PER_INSTANCE     64u
#define TK_CAP_DEFAULT_MAX_OBJECTS        512u
#define TK_CAP_DEFAULT_MAX_FACES          32768u
#define TK_CAP_DEFAULT_MAX_2D             4096u
#define TK_CAP_DEFAULT_MAX_ORDERED_DRAWS  36864u
#define TK_CAP_DEFAULT_MAX_MATERIALS      32768u
#define TK_CAP_DEFAULT_MAX_POSES          8192u
#define TK_CAP_DEFAULT_MAX_EVENTS         1024u
#define TK_CAP_OT_TERMINATOR              0x00FFFFFFu
#define TK_CAP_OT_UNSUBMITTED             0xFFFFFFFFu

/* =========================================================================
 * Enums: Primitives, Pass Masks, Visibility Reasons, Materials & Draws
 * ========================================================================= */

typedef enum TkCapturePrimType {
    TK_CAP_PRIM_G3  = 0, /* 0x80076954, stride 0x44 */
    TK_CAP_PRIM_FT3 = 1, /* 0x80076C78, stride 0x4C */
    TK_CAP_PRIM_GT3 = 2  /* 0x800784A0, stride 0x5C */
} TkCapturePrimType;

/* Pass participation bitmask (remaster.md M1: visibility, shadow, reflection,
 * blood collision, GI, wide, cutout, deforming). */
enum TkCapturePassMask {
    TK_PASS_NONE               = 0u,
    TK_PASS_PRIMARY_VISIBILITY = 1u << 0,
    TK_PASS_WIDE_VISIBILITY    = 1u << 1,
    TK_PASS_SHADOW_CASTER      = 1u << 2,
    TK_PASS_REFLECTION         = 1u << 3,
    TK_PASS_GI_BOUNCE          = 1u << 4,
    TK_PASS_BLOOD_COLLISION    = 1u << 5,
    TK_PASS_CUTOUT_ALPHA       = 1u << 6,
    TK_PASS_DEFORMING          = 1u << 7,
    TK_PASS_OFF_CAMERA_CASTER  = (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 5),
    TK_PASS_ALL_WORLD          = (1u << 0) | (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 5)
};

/* Explicitly distinguishes camera-culled off-camera casters from intentionally
 * hidden limbs or deleted/skipped objects (which must NEVER cast shadows!). */
typedef enum TkCaptureVisibilityReason {
    TK_VIS_ACTIVE_VISIBLE         = 0,
    TK_VIS_CAMERA_CULLED_OFFSCREEN = 1, /* Active in world; keeps shadow/reflection/GI/wide */
    TK_VIS_HIDDEN_BY_LIMB_MASK    = 2,  /* Bit set in +0x68 / +0x2B8 -> TK_PASS_NONE */
    TK_VIS_HIDDEN_BY_OBJECT       = 3,  /* Object +0x04 == 1 -> TK_PASS_NONE */
    TK_VIS_DELETED_OBJECT         = 4,  /* Object +0x02 model_id < 0 -> TK_PASS_NONE */
    TK_VIS_SKIPPED_OBJECT         = 5,  /* Object +0x25E != 0 -> TK_PASS_NONE */
    TK_VIS_ARENA_SKIP_TABLE       = 6   /* Arena model 0 skip table 0x800E2DF0[limb] != 0 */
} TkCaptureVisibilityReason;

enum TkMaterialDrawFlags {
    TK_MAT_FLAG_NONE             = 0u,
    TK_MAT_FLAG_TEXTURED         = 1u << 0,
    TK_MAT_FLAG_RAW_TEXTURE      = 1u << 1,
    TK_MAT_FLAG_GOURAUD          = 1u << 2,
    TK_MAT_FLAG_SEMI_TRANSPARENT = 1u << 3,
    TK_MAT_FLAG_DITHER           = 1u << 4,
    TK_MAT_FLAG_MASK_SET         = 1u << 5,
    TK_MAT_FLAG_MASK_CHECK       = 1u << 6
};

typedef enum TkTextureRole {
    TK_TEX_ROLE_UNKNOWN      = 0,
    TK_TEX_ROLE_WORLD_OPAQUE = 1,
    TK_TEX_ROLE_WORLD_CUTOUT = 2,
    TK_TEX_ROLE_FIGHTER_SKIN = 3,
    TK_TEX_ROLE_FIGHTER_CLOTH = 4,
    TK_TEX_ROLE_FIGHTER_METAL = 5,
    TK_TEX_ROLE_ARENA_TILE   = 6,
    TK_TEX_ROLE_ARENA_GRATE  = 7,
    TK_TEX_ROLE_EFFECT_BLOOD = 8,
    TK_TEX_ROLE_EFFECT_SPARK = 9,
    TK_TEX_ROLE_SHADOW_BLOB  = 10,
    TK_TEX_ROLE_HUD_UI       = 11,
    TK_TEX_ROLE_FADE_COVER   = 12
} TkTextureRole;

typedef enum TkSurfaceProfile {
    TK_SURFACE_DEFAULT        = 0,
    TK_SURFACE_MATTE_FABRIC   = 1,
    TK_SURFACE_SKIN           = 2,
    TK_SURFACE_WET_STONE      = 3,
    TK_SURFACE_GLAZED_TILE    = 4,
    TK_SURFACE_IRON_METAL     = 5,
    TK_SURFACE_LEATHER        = 6,
    TK_SURFACE_CHAIN          = 7,
    TK_SURFACE_EXISTING_STAIN = 8,
    TK_SURFACE_FRESH_BLOOD    = 9
} TkSurfaceProfile;

typedef enum TkDrawClass {
    TK_DRAW_CLASS_WORLD_FACE      = 0,
    TK_DRAW_CLASS_NON_MESH_EFFECT = 1,
    TK_DRAW_CLASS_BILLBOARD       = 2,
    TK_DRAW_CLASS_BACKGROUND      = 3,
    TK_DRAW_CLASS_STOCK_SHADOW    = 4,
    TK_DRAW_CLASS_STOCK_BLOOD     = 5,
    TK_DRAW_CLASS_FEEDBACK        = 6,
    TK_DRAW_CLASS_HUD             = 7,
    TK_DRAW_CLASS_FADE            = 8,
    TK_DRAW_CLASS_LEGACY_UNMAPPED = 9
} TkDrawClass;

typedef enum TkCaptureRefuseReason {
    TK_CAP_REFUSE_NONE             = 0,
    TK_CAP_REFUSE_INVALID_ARGS     = 1,
    TK_CAP_REFUSE_BOUNDS_ERROR     = 2,
    TK_CAP_REFUSE_ALIGNMENT_ERROR  = 3,
    TK_CAP_REFUSE_OVERFLOW_ARITH   = 4,
    TK_CAP_REFUSE_OT_CYCLE         = 5,
    TK_CAP_REFUSE_OT_BOUNDS        = 6,
    TK_CAP_REFUSE_POOL_OBJECTS     = 7,
    TK_CAP_REFUSE_POOL_FACES       = 8,
    TK_CAP_REFUSE_POOL_2D          = 9,
    TK_CAP_REFUSE_POOL_DRAWS       = 10,
    TK_CAP_REFUSE_POOL_MATERIALS   = 11,
    TK_CAP_REFUSE_POOL_POSES       = 12,
    TK_CAP_REFUSE_POOL_EVENTS      = 13,
    TK_CAP_REFUSE_BAD_CAMERA       = 14
} TkCaptureRefuseReason;

typedef enum TkOtWalkStatus {
    TK_OT_WALK_OK             = 0,
    TK_OT_WALK_INVALID_ARGS   = 1,
    TK_OT_WALK_MISALIGNED     = 2,
    TK_OT_WALK_OUT_OF_BOUNDS  = 3,
    TK_OT_WALK_PAYLOAD_OOB    = 4,
    TK_OT_WALK_CYCLE          = 5,
    TK_OT_WALK_NODE_LIMIT     = 6,
    TK_OT_WALK_PACKET_LIMIT   = 7,
    TK_OT_WALK_COMMAND_LIMIT  = 8,
    TK_OT_WALK_POOL_OVERFLOW  = 9
} TkOtWalkStatus;

/* =========================================================================
 * Immutable Snapshot Value Records (ZERO Live Guest RAM Pointers!)
 * ========================================================================= */

typedef struct TkCaptureRect {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
} TkCaptureRect;

typedef struct TkCapturePose {
    double position[3];
    double rotation[4]; /* Unit quaternion [w, x, y, z] */
    double scale[3];
    double linear3x3[9]; /* Exact row-major linear transform (unquantized float64) */
    bool   valid;
} TkCapturePose;

typedef struct TkCaptureCamera {
    TkCapturePose world_to_view;
    TkCapturePose camera_to_world;
    double        raw_linear[9];
    double        raw_translation[3];
    double        view_linear_residual[9];
    int16_t       raw_obj_pos[3];
    int16_t       raw_obj_rot[3];
    int16_t       raw_obj_scale[3];
    bool          valid;
} TkCaptureCamera;

typedef struct TkCaptureLens {
    double   geom_screen_h;    /* 0x8009F358 */
    int32_t  aspect_scale_q12; /* 0x800977F4[res_mode_idx] */
    uint32_t res_mode_idx;     /* 0x8009F35C (0..3) */
    double   focal_x;
    double   focal_y;
    double   center_x;
    double   center_y;
    double   near_z;
    double   far_z;
    double   draw_ofs_x;
    double   draw_ofs_y;
    int32_t  guest_screen_w;   /* 0x8009F7A8 */
    int32_t  guest_screen_h;
} TkCaptureLens;

typedef struct TkCaptureMaterial {
    uint64_t         material_key;
    uint64_t         image_version;
    uint64_t         palette_version;
    uint16_t         tpage;
    uint16_t         clut_x;
    uint16_t         clut_y;
    uint32_t         window;         /* GP0(E2h) lower 20 bits */
    uint16_t         uv_domain[4];   /* [u_min, v_min, u_max, v_max] in 0..255 */
    uint32_t         draw_flags;     /* Bitmask of TkMaterialDrawFlags */
    int16_t          blend;          /* -1 opaque, or PS1 ABR mode 0..3 */
    uint8_t          mask;           /* GP0(E6h) bits: bit0=set, bit1=check */
    TkTextureRole    texture_role;
    TkSurfaceProfile surface_profile;
    uint64_t         replacement_generation;
} TkCaptureMaterial;

typedef struct TkCaptureInstance {
    uint32_t                  slot;             /* Dynamic slot in G_Objects (no 6-obj cap) */
    uint64_t                  spawn_generation; /* Monotonic slot lifetime generation */
    uint64_t                  model_digest;     /* Model + character + subobj digest */
    int32_t                   model_id;
    int16_t                   character_id;
    uint32_t                  part;             /* Root/primary part index (UINT32_MAX = whole actor) */
    uint64_t                  topology_version; /* Limb count + visibility + mesh fingerprint */
    uint32_t                  limb_count;
    uint32_t                  pose_offset;      /* Offset into frame->local_poses / world_poses */
    uint32_t                  pose_count;
    /* Sealed host-owned immutable slices (point into parent TkCaptureFrame slot,
     * NEVER into guest RAM!). */
    const TkCapturePose      *local_pose;
    const TkCapturePose      *world_pose;
    TkCapturePose             root_local_pose;
    TkCapturePose             root_world_pose;
    uint64_t                  visible_parts;       /* Active non-hidden limb bitmask */
    uint64_t                  hidden_parts;        /* Intentionally hidden (+0x68/+0x2B8) bitmask */
    uint64_t                  submitted_parts;     /* Limbs with >=1 OT-submitted face */
    uint64_t                  camera_culled_parts; /* Active visible limbs with 0 submitted faces */
    uint32_t                  pass_masks;          /* Aggregate TkCapturePassMask */
    uint32_t                  limb_pass_masks[TK_CAP_MAX_LIMBS_PER_INSTANCE];
    TkCaptureVisibilityReason visibility_reason;
    TkCaptureVisibilityReason limb_visibility[TK_CAP_MAX_LIMBS_PER_INSTANCE];
} TkCaptureInstance;

typedef struct TkCaptureFace {
    /* Stable semantic identity — NEVER paired by OT ordinal! */
    uint64_t          mesh_key;
    uint32_t          limb;
    uint32_t          batch;
    uint32_t          source_face;
    uint64_t          vertex_keys[3];
    uint64_t          stable_face_key;

    uint32_t          instance_index;
    TkCapturePrimType prim_type;
    double            local_positions[3][3];
    float             uv_texels[3][2];
    uint32_t          colours[3]; /* RGBA8888 (R in low byte) */
    uint64_t          material_key;
    uint32_t          material_index;
    uint32_t          pass_masks;

    /* Per-frame OT submission correlation (separate from stable identity). */
    uint32_t          packet_ref_this_frame; /* 24-bit phys addr of active packet slot */
    uint32_t          ot_order;              /* Monotonic OT ordinal or TK_CAP_OT_UNSUBMITTED */
    uint32_t          ot_bucket;
    bool              was_submitted;
    uint8_t           gp0_opcode;
    int16_t           screen_xy[3][2];
} TkCaptureFace;

typedef struct TkOrderedDraw {
    uint32_t    ot_order;
    uint32_t    ot_node_index;
    uint32_t    packet_ref;
    uint32_t    cmd_offset;
    TkDrawClass draw_class;
    uint32_t    face_index;     /* Index into frame->faces[], or UINT32_MAX */
    uint32_t    material_index; /* Index into frame->materials[], or UINT32_MAX */
    uint8_t     gp0_opcode;
    uint8_t     word_count;
    uint8_t     vertex_count;
    uint8_t     is_semi_transparent;
    int16_t     screen_xy[4][2];
    float       uv[4][2];
    uint32_t    rgba[4];
    uint16_t    tpage;
    uint16_t    clut_x;
    uint16_t    clut_y;
    uint32_t    tex_window;
    int16_t     clip[4];
    int16_t     draw_ofs[2];
    uint8_t     mask_bits;
} TkOrderedDraw;

/* Immutable sealed snapshot frame view handed to render-thread consumers. */
typedef struct TkCaptureFrame {
    uint32_t                  revision;
    uint64_t                  scene_epoch;
    uint64_t                  cut_epoch;
    uint64_t                  buffer_serial;
    uint64_t                  guest_tick;
    uint64_t                  display_time_ns;
    uint32_t                  vblank_count;
    uint32_t                  active_buffer_idx;
    uint32_t                  game_mode;
    int32_t                   active_killer_slot;
    int32_t                   active_victim_slot;
    uint32_t                  kill_loader_state;
    TkOverlayOwnership        overlay;
    TkCaptureCamera           camera;
    TkCaptureLens             lens;
    TkCaptureRect             visible_rect;
    TkCaptureRect             draw_clip;
    bool                      sealed;
    bool                      refused;
    TkCaptureRefuseReason     refuse_reason;

    const TkOrderedDraw      *ordered_draws;
    uint32_t                  ordered_draw_count;
    const TkCaptureInstance  *instances;
    uint32_t                  instance_count;
    const TkCapturePose      *local_poses;
    uint32_t                  local_pose_count;
    const TkCapturePose      *world_poses;
    uint32_t                  world_pose_count;
    const TkCaptureFace      *faces;
    uint32_t                  face_count;
    const TkCaptureMaterial  *materials;
    uint32_t                  material_count;
    const TkImpactEvent      *events;
    uint32_t                  event_count;
    uint32_t                  discrete_2d_count;
    uint32_t                  submitted_face_count;
    uint32_t                  culled_caster_face_count;
} TkCaptureFrame;

/* =========================================================================
 * Pool Instrumentation, OT Limits & Stable Face-Pairing Types
 * ========================================================================= */

typedef struct TkCapturePoolLimits {
    uint32_t max_objects;
    uint32_t max_faces;
    uint32_t max_2d;
    uint32_t max_ordered_draws;
    uint32_t max_materials;
    uint32_t max_poses;
    uint32_t max_events;
} TkCapturePoolLimits;

typedef struct TkCapturePoolStats {
    uint32_t max_objects;
    uint32_t max_faces;
    uint32_t max_2d;
    uint32_t max_ordered_draws;
    uint32_t max_materials;
    uint32_t max_poses;
    uint32_t max_events;

    uint32_t peak_objects;
    uint32_t peak_faces;
    uint32_t peak_2d;
    uint32_t peak_ordered_draws;
    uint32_t peak_materials;
    uint32_t peak_poses;
    uint32_t peak_events;

    uint64_t frames_begun;
    uint64_t frames_sealed;
    uint64_t frames_refused;
    uint64_t overflow_rejections;
    uint64_t bounds_rejections;
    uint64_t alignment_rejections;
    uint64_t cycle_rejections;
    uint64_t tri_batches_ingested;
    uint64_t tri_batches_rejected;
} TkCapturePoolStats;

typedef struct TkCaptureOtLimits {
    uint32_t max_nodes;
    uint32_t max_packets;
    uint32_t max_commands;
} TkCaptureOtLimits;

typedef struct TkCaptureOtStats {
    TkOtWalkStatus status;
    uint32_t       nodes_visited;
    uint32_t       packets_visited;
    uint32_t       commands_decoded;
    uint32_t       faces_correlated;
    uint32_t       non_mesh_draws;
    uint32_t       discrete_2d_draws;
    uint32_t       fault_addr;
    uint32_t       stock_shadow_draws;
} TkCaptureOtStats;

typedef struct TkCaptureFrameBegin {
    uint64_t      guest_tick;
    uint64_t      display_time_ns;
    uint32_t      vblank_count;
    uint32_t      active_buffer_idx;
    TkCaptureRect visible_rect;
    TkCaptureRect draw_clip;
    bool          scene_cut;
    uint32_t      game_mode;
    int32_t       active_killer_slot;
    int32_t       active_victim_slot;
    uint32_t      kill_loader_state;
} TkCaptureFrameBegin;

typedef struct TkCaptureFacePair {
    uint32_t prev_face_index;
    uint32_t curr_face_index;
    uint64_t mesh_key;
    uint32_t limb;
    uint32_t batch;
    uint32_t source_face;
    bool     prev_submitted;
    bool     curr_submitted;
} TkCaptureFacePair;

typedef struct TkCapturePairStats {
    uint32_t paired_count;
    uint32_t unmatched_prev;
    uint32_t unmatched_curr;
    uint32_t rejected_vertex_mismatch;
    uint32_t rejected_topology_mismatch;
    uint32_t rejected_spawn_mismatch;
    uint32_t rejected_hidden;
} TkCapturePairStats;

/* Opaque double-buffered 6-slot immutable capture ring & reader handle. */
typedef struct TkSceneCaptureRing TkSceneCaptureRing;
typedef uint64_t TkCaptureSlotHandle;
#define TK_CAPTURE_INVALID_HANDLE 0u

/* =========================================================================
 * Validation, Math & Ring Lifecycle API
 * ========================================================================= */

void tk_capture_pool_limits_default(TkCapturePoolLimits *out_limits);
void tk_capture_ot_limits_default(TkCaptureOtLimits *out_limits);

/* Strict PS1 RAM pointer, alignment & span validation (rejects KSEG2, >2 MiB,
 * misalignment, and uint64 overflow). */
bool tk_capture_validate_ram_span(uint32_t guest_va,
                                  size_t byte_len,
                                  uint32_t align,
                                  size_t ram_size,
                                  uint32_t *out_phys);

/* Strict G3/FT3/GT3 emitter block validation: checks alignment, signed count > 0,
 * count*stride overflow, AND the +4 byte vertex-triplet overhang word! */
bool tk_capture_validate_tri_block(TkCapturePrimType prim_type,
                                   uint32_t block_va,
                                   int32_t face_count,
                                   size_t ram_size,
                                   uint32_t *out_phys,
                                   size_t *out_last_byte_exclusive);

/* Decompose PS1 Q12 3x3 rotation matrix + translation into TkCapturePose. */
bool tk_capture_pose_from_ps1_matrix(const int16_t r_q12[9],
                                     const int32_t t[3],
                                     TkCapturePose *out_pose);

/* Decompose Oct-1998 camera matrix (0x800A1C30) with Q12 row-0 aspect un-scaling. */
bool tk_capture_decompose_camera_oct98(const int16_t r_q12[9],
                                       const int32_t t[3],
                                       int32_t aspect_scale_q12,
                                       double geom_screen_h,
                                       double center_x,
                                       double center_y,
                                       double near_z,
                                       TkCaptureCamera *out_camera,
                                       TkCaptureLens *out_lens);

/* Create / destroy the 6-slot immutable capture ring. */
TkSceneCaptureRing *tk_capture_ring_create(const TkCapturePoolLimits *limits);
void                tk_capture_ring_destroy(TkSceneCaptureRing *ring);
void                tk_capture_ring_reset(TkSceneCaptureRing *ring, bool bump_cut_epoch);

/* Producer (emulation thread) frame capture API. */
bool tk_capture_ring_begin_frame(TkSceneCaptureRing *ring,
                                 const TkCaptureFrameBegin *begin_info);

/* Read verified Oct-1998 camera state directly from PS1 RAM:
 *   0x800CFD00 (camera obj), 0x800A1C30 (view matrix), 0x8009F358 (H),
 *   0x8009F35C (res_mode), 0x800977F4 (Q12 scale table), 0x8009F7A8 (width). */
bool tk_capture_read_camera_oct98(TkSceneCaptureRing *ring,
                                  const uint8_t *ram,
                                  size_t ram_size,
                                  double draw_ofs_x,
                                  double draw_ofs_y,
                                  double near_z);

/* Read dynamic G_Objects[] (0x800DB3E0, stride 0x278, bound 0x8009F768 — NO 6-object
 * limit!) and G_Models[] (0x800A6ED8, stride 0x2BC, mask +0x2B8) from PS1 RAM.
 * Distinguishes active objects/limbs from hidden (+0x04 / +0x68 / +0x2B8),
 * deleted (model_id < 0), and skipped (+0x25E). */
bool tk_capture_read_actors_oct98(TkSceneCaptureRing *ring,
                                  const uint8_t *ram,
                                  size_t ram_size,
                                  uint32_t *out_instances_added);

/* Copy per-limb world (0x800BDB38) and view (0x800C2788) matrices (stride 0x20)
 * and arena skip table (0x800E2DF0, model 0 only) for a captured instance. */
bool tk_capture_read_limb_matrices_oct98(TkSceneCaptureRing *ring,
                                         uint32_t instance_index,
                                         const uint8_t *ram,
                                         size_t ram_size,
                                         uint32_t limb_count);

/* Ingest a pre-cull G3 (0x80076954) / FT3 (0x80076C78) / GT3 (0x800784A0)
 * triangle batch directly from PS1 RAM, reading buffer selector 0x8009F550.
 * Strictly validates bounds, alignment, overflow, overhang word, and all 3
 * vertex pointers per face. Skips emitting shadow/world faces for intentionally
 * hidden limbs; preserves camera-culled limbs as off-camera casters. */
bool tk_capture_ingest_tri_batch_oct98(TkSceneCaptureRing *ring,
                                       TkCapturePrimType prim_type,
                                       uint32_t instance_index,
                                       uint32_t limb_index,
                                       uint32_t batch_index,
                                       const uint8_t *ram,
                                       size_t ram_size,
                                       uint32_t block_va,
                                       int32_t face_count,
                                       uint32_t vertex_base_va,
                                       uint64_t image_version,
                                       uint64_t palette_version,
                                       uint32_t tex_window,
                                       uint32_t draw_e1,
                                       uint8_t mask_bits,
                                       TkTextureRole texture_role,
                                       TkSurfaceProfile surface_profile,
                                       uint64_t replacement_generation,
                                       uint32_t *out_faces_added);

/* Walk the final PS1 Ordering Table at Present (0x80069A90 -> DrawOTag 0x8007BA28),
 * correlate submitted packets to pre-cull TkCaptureFace entries via packet_ref,
 * classify non-mesh 2D/HUD/effect/fade/blood/shadow packets independently, and
 * finalize camera-culled off-camera caster vs submitted pass masks. */
bool tk_capture_walk_ot_and_correlate(TkSceneCaptureRing *ring,
                                      const uint8_t *ram,
                                      size_t ram_size,
                                      uint32_t ot_head_va,
                                      const TkCaptureOtLimits *limits,
                                      TkCaptureOtStats *out_stats);

/* Attach immutable value copies of committed impact events and current overlay
 * ownership from TkImpactLedger into the in-progress frame. */
bool tk_capture_attach_impact_ledger(TkSceneCaptureRing *ring,
                                     const TkImpactLedger *ledger,
                                     bool current_tick_only);

/* Seal and atomically publish the frame into the 6-slot ring.
 * If the frame was poisoned/refused (overflow, corrupt pointer, OT cycle),
 * returns false and leaves the previously published valid frame intact! */
bool tk_capture_ring_end_frame(TkSceneCaptureRing *ring, uint64_t *out_buffer_serial);

/* Render-thread consumer API (ZERO locks during read; slot stays pinned &
 * immutable until tk_capture_ring_release). */
bool tk_capture_ring_acquire_latest(TkSceneCaptureRing *ring,
                                    TkCaptureSlotHandle *out_handle,
                                    TkCaptureFrame *out_frame);

bool tk_capture_ring_acquire_pair(TkSceneCaptureRing *ring,
                                  TkCaptureSlotHandle *out_prev_handle,
                                  TkCaptureFrame *out_prev_frame,
                                  TkCaptureSlotHandle *out_curr_handle,
                                  TkCaptureFrame *out_curr_frame);

void tk_capture_ring_release(TkSceneCaptureRing *ring, TkCaptureSlotHandle handle);

/* Pool & validation instrumentation telemetry. */
void tk_capture_ring_get_stats(const TkSceneCaptureRing *ring, TkCapturePoolStats *out_stats);

/* Stable cross-frame face correspondence helper: pairs faces STRICTLY by
 * (mesh_key, limb, batch, source_face) + vertex_keys[3] + topology + spawn_gen
 * — NEVER by OT order or packet address! */
uint32_t tk_capture_pair_faces(const TkCaptureFrame *prev_frame,
                               const TkCaptureFrame *curr_frame,
                               TkCaptureFacePair *out_pairs,
                               uint32_t max_pairs,
                               TkCapturePairStats *out_stats);

/* Returns true if an ordered draw is a stock PS1 blob/static shadow draw
 * (TK_DRAW_CLASS_STOCK_SHADOW, including 0x2E dark semi-transparent floor quads)
 * or references a captured material tagged TK_TEX_ROLE_SHADOW_BLOB. */
bool tk_capture_is_blob_or_static_shadow_draw(const TkOrderedDraw *draw,
                                              const TkCaptureMaterial *mat);

/* Filter captured ordered draws for the active rendering mode:
 *   - suppress_blob_static_shadows == true (Path Tracing active): strips all
 *     stock blob/static shadow draws and reports the removed count.
 *   - suppress_blob_static_shadows == false (Original / Raster fallback):
 *     preserves every draw verbatim and sets *out_suppressed_count = 0. */
uint32_t tk_capture_filter_ordered_draws_for_path_tracing(
    const TkOrderedDraw *in_draws,
    uint32_t in_count,
    const TkCaptureMaterial *mats,
    uint32_t mat_count,
    bool suppress_blob_static_shadows,
    TkOrderedDraw *out_draws,
    uint32_t out_cap,
    uint32_t *out_suppressed_count);

#ifdef __cplusplus
}
#endif

#endif /* TK_SCENE_CAPTURE_H */
