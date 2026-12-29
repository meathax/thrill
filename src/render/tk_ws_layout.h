/*
 * tk_ws_layout.h — Thrill Kill Authoritative 16:9 Widescreen Coordinate Math,
 *                  Bounded PS1 Ordering Table Walker, Primitive Placement Engine,
 *                  Industrial Media Framing, and Unified Hit-Test Transforms
 *
 * Original C11 implementation for the Thrill Kill PC recompilation project.
 */

#ifndef TK_WS_LAYOUT_H
#define TK_WS_LAYOUT_H

#include "tk_scene_id.h"
#include "../ui/tk_settings.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* PS1 main RAM bounds and DMA linked-list constants. */
#define TK_PS1_RAM_SIZE          0x00200000u /* 2 MiB: [0x000000, 0x200000) */
#define TK_PS1_KSEG0_BASE        0x80000000u
#define TK_PS1_KSEG1_BASE        0xA0000000u
#define TK_OT_TERMINATOR         0x00FFFFFFu

/* Default bounded traversal caps for tk_ot_walk. */
#define TK_OT_DEFAULT_MAX_NODES     16384u
#define TK_OT_DEFAULT_MAX_PACKETS    8192u
#define TK_OT_DEFAULT_MAX_COMMANDS  16384u

/* Exact 16:9 over 4:3 reveal ratio = (16/9) / (4/3) = 4/3. */
#define TK_WS_REVEAL_FACTOR      (4.0 / 3.0)
#define TK_WS_MAX_HUD_INSET_NORM 0.125 /* 1/8 of 16:9 width = full wing width */

typedef struct TkWsRectI {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
} TkWsRectI;

typedef struct TkWsRectF {
    double x;
    double y;
    double w;
    double h;
} TkWsRectF;

typedef struct TkWsPointF {
    double x;
    double y;
} TkWsPointF;

/*
 * Authoritative 4:3-inside-16:9 viewport geometry for an output pixel surface
 * (out_w x out_h) and guest 4:3 reference framebuffer (ref_w x ref_h).
 * Guarantees zero stretching on 16:9, 4:3, 16:10, and 21:9 ultrawide displays.
 */
typedef struct TkWsViewport {
    uint32_t out_w;
    uint32_t out_h;
    uint32_t ref_w;
    uint32_t ref_h;
    double dpi_scale;
    bool widescreen_enabled;
    double hud_inset_norm;

    /* Complete 16:9 composition canvas (or 4:3 when widescreen_enabled=false). */
    TkWsRectI canvas;
    TkWsRectF canvas_f;

    /* Centered 4:3 safe field inside canvas (e.g. 1440x1080 @ x=240..1680 on 1080p). */
    TkWsRectI safe_43;
    TkWsRectF safe_43_f;

    /* Left/right 16:9 side reveal wings inside canvas (width 0 when 4:3). */
    TkWsRectI wing_left;
    TkWsRectI wing_right;

    /* Outer letterbox/pillarbox regions outside canvas on non-16:9 displays. */
    TkWsRectI outer_pillar_left;
    TkWsRectI outer_pillar_right;
    TkWsRectI outer_letter_top;
    TkWsRectI outer_letter_bottom;

    /* Exact pixel aspect, horizontal reveal, and scale factors. */
    double guest_par;           /* (4/3) / (ref_w / ref_h); 1.0 for 320x240 */
    double reveal_factor;       /* 4/3 when 16:9, 1.0 when 4:3 */
    double wide_ref_w;          /* ref_w * reveal_factor (e.g. 426.6667 for 320) */
    double reveal_ref_per_side; /* ref_w / 6.0 when 16:9, 0.0 when 4:3 */
    double scale_x;             /* safe_43_f.w / ref_w */
    double scale_y;             /* safe_43_f.h / ref_h */

    /* Resolved HUD safe inset and horizontal corner anchor shift in output px. */
    int32_t hud_inset_x_px;
    int32_t hud_inset_y_px;
    int32_t hud_shift_x_px;     /* Rigid shift from safe_43 edge toward HUD safe band edge */

    /* Extended ultrawide / Fit & HUD safe-band geometry (remaster.md M4). */
    TkAspectMode   aspect_mode;    /* Requested aspect mode (4:3 / 16:9 / 21:9 / 32:9 / Fit) */
    TkHudSafeWidth hud_safe_width; /* Requested HUD safe band policy (default 16:9 centered) */
    double         canvas_aspect;  /* Effective canvas aspect ratio (canvas_f.w / canvas_f.h) */
    TkWsRectI      safe_169;       /* Centered 16:9 band inside canvas (clamped to canvas) */
    TkWsRectF      safe_169_f;
    TkWsRectI      hud_safe_band;  /* Centered fight HUD safe band inside canvas */
    TkWsRectF      hud_safe_band_f;
} TkWsViewport;

/* Compute authoritative viewport geometry (backwards-compatible 4:3 / 16:9 API).
 * Returns false on invalid zero dims. */
bool tk_ws_viewport_compute(uint32_t out_w,
                            uint32_t out_h,
                            uint32_t ref_w,
                            uint32_t ref_h,
                            double dpi_scale,
                            bool widescreen_enabled,
                            double hud_inset_norm,
                            TkWsViewport *out);

/* Compute authoritative viewport geometry for any TkAspectMode (4:3, 16:9, 21:9,
 * 32:9, Fit) and configurable HUD safe band width (16:9 centered on ultrawide by
 * default), preserving vertical FOV on wide panels and fitting full 4:3 on
 * narrower panels. Returns false on invalid zero dims. */
bool tk_ws_viewport_compute_for_aspect(uint32_t out_w,
                                       uint32_t out_h,
                                       uint32_t ref_w,
                                       uint32_t ref_h,
                                       double dpi_scale,
                                       TkAspectMode target_aspect_mode,
                                       TkHudSafeWidth hud_safe_width,
                                       double hud_inset_norm,
                                       TkWsViewport *out);

/* Exact horizontal FOV widening: tan(new/2) = tan(old/2) * reveal_factor. */
double tk_ws_widen_hfov_rad(double old_hfov_rad, double reveal_factor);

/* Exact M4 vertical-FOV-preserving horizontal FOV: tan(hFOV/2) = tan(vFOV/2) * aspect_ratio. */
double tk_ws_hfov_from_vfov_rad(double vfov_rad, double aspect_ratio);

/* The fight camera zooms out once a fighter is further from the middle than
 * `outer` percent of half the picture, holds down to `inner`, and zooms in below
 * that. `outer` grows to `outer_far` as the camera backs off. The game's numbers
 * assume a 4:3 picture; a wider one has more half-width for the same view. */
typedef struct TkWsCameraBorders {
    int32_t inner;
    int32_t outer;
    int32_t outer_far;
} TkWsCameraBorders;
TkWsCameraBorders tk_ws_camera_borders(int32_t picture_w, int32_t reveal_per_side);

/* Verify physical circle aspect preservation (returns out_dx / out_dy; == 1.0). */
double tk_ws_circle_aspect_ratio(const TkWsViewport *vp, double guest_radius_y);

/* -------------------------------------------------------------------------
 * Bounded PS1 Ordering Table (OT) Walker & GP0 Packet Decoder
 * ------------------------------------------------------------------------- */

typedef enum TkOtStopReason {
    TK_OT_STOP_TERMINATOR = 0,  /* Reached 0x00FFFFFF normally */
    TK_OT_STOP_CYCLE,           /* Re-encountered an already visited node */
    TK_OT_STOP_OUT_OF_BOUNDS,   /* Address outside [0x000000, 0x200000) */
    TK_OT_STOP_MISALIGNED,      /* Node address not 4-byte aligned */
    TK_OT_STOP_PAYLOAD_OOB,     /* Packet payload overflows 2 MiB RAM */
    TK_OT_STOP_NODE_LIMIT,      /* Visited-node cap reached */
    TK_OT_STOP_PACKET_LIMIT,    /* Non-empty packet cap reached */
    TK_OT_STOP_COMMAND_LIMIT,   /* Decoded GP0 command cap reached */
    TK_OT_STOP_EARLY_CALLBACK,  /* Caller callback returned false */
    TK_OT_STOP_INVALID_ARGS     /* NULL RAM or zero RAM size */
} TkOtStopReason;

typedef struct TkOtWalkLimits {
    uint32_t max_nodes;
    uint32_t max_packets;
    uint32_t max_commands;
} TkOtWalkLimits;

typedef struct TkGp0Prim {
    uint32_t packet_addr; /* Physical RAM address of the OT P_TAG word */
    uint32_t cmd_addr;    /* Physical RAM address of this GP0 command word */
    uint32_t ot_node_index;
    uint8_t opcode;
    uint8_t word_count;
    uint8_t is_poly;
    uint8_t is_rect;
    uint8_t is_line;
    uint8_t is_textured;
    uint8_t is_semi_transparent;
    uint8_t is_gouraud;
    uint8_t is_quad;
    int32_t min_x;
    int32_t max_x;
    int32_t min_y;
    int32_t max_y;
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
    uint32_t color_rgb;
    int32_t draw_offset_x;
    int32_t draw_offset_y;
    uint32_t words[16];
} TkGp0Prim;

typedef struct TkOtWalkResult {
    TkOtStopReason stop_reason;
    uint32_t nodes_visited;
    uint32_t packets_visited;
    uint32_t commands_emitted;
    uint32_t invalid_commands;
    uint32_t last_addr;
    uint32_t fault_addr;
} TkOtWalkResult;

typedef bool (*TkOtCmdCallback)(const TkGp0Prim *prim, void *user);

/* Return fixed GP0 command word count, -1 for terminated polyline, 0 unknown. */
int tk_gp0_command_words(uint8_t opcode);

/* Validate and map physical / KSEG0 / KSEG1 address into [0, min(ram_size, 2 MiB)). */
bool tk_ram_addr_to_phys(uint32_t guest_addr, size_t ram_size, uint32_t *out_phys);

/* Walk a PS1 DMA2 ordering table safely with alignment, bounds, cycle & cap checks. */
TkOtWalkResult tk_ot_walk(const uint8_t *ram,
                          size_t ram_size,
                          uint32_t head_addr,
                          const TkOtWalkLimits *limits,
                          TkOtCmdCallback cb,
                          void *user);

/* -------------------------------------------------------------------------
 * Unified 2D Transform (Visual Placement + Cursor Hit-Testing)
 * ------------------------------------------------------------------------- */

typedef struct TkWsTransform2D {
    double scale_x;
    double scale_y;
    double offset_x;
    double offset_y;
    double dpi_scale;
} TkWsTransform2D;

/* -------------------------------------------------------------------------
 * Primitive Group Classification & 16:9 Placement Engine
 * ------------------------------------------------------------------------- */

typedef enum TkPrimGroup {
    TK_PRIM_GROUP_UNKNOWN = 0,
    TK_PRIM_GROUP_FULLSCREEN_FADE,
    TK_PRIM_GROUP_FULLWIDTH_BG,
    TK_PRIM_GROUP_WORLD_3D,
    TK_PRIM_GROUP_HUD_P1_TL,
    TK_PRIM_GROUP_HUD_P2_TR,
    TK_PRIM_GROUP_HUD_P3_BL,
    TK_PRIM_GROUP_HUD_P4_BR,
    TK_PRIM_GROUP_HUD_CENTER,
    TK_PRIM_GROUP_ROSTER_GRID,
    TK_PRIM_GROUP_SELECT_PLAYER_LEFT,
    TK_PRIM_GROUP_SELECT_PLAYER_RIGHT,
    TK_PRIM_GROUP_MENU_PANEL_CENTER,
    TK_PRIM_GROUP_DECORATIVE_BORDER
} TkPrimGroup;

typedef enum TkHudElemKind {
    TK_HUD_ELEM_GENERIC = 0,
    TK_HUD_ELEM_PORTRAIT,
    TK_HUD_ELEM_BAR_BASE,
    TK_HUD_ELEM_BAR_FILL,
    TK_HUD_ELEM_BAR_FLASH,
    TK_HUD_ELEM_ELIM_MARKER,
    TK_HUD_ELEM_PLAYER_TAG,
    TK_HUD_ELEM_TIMER,
    TK_HUD_ELEM_CALLOUT,
    TK_HUD_ELEM_CURSOR,
    TK_HUD_ELEM_PROMPT_GLYPH
} TkHudElemKind;

typedef enum TkWsPlaceAction {
    TK_WS_ACTION_PASSTHROUGH_43 = 0,
    TK_WS_ACTION_CENTER_SAFE,
    TK_WS_ACTION_ANCHOR_LEFT,
    TK_WS_ACTION_ANCHOR_RIGHT,
    TK_WS_ACTION_ANCHOR_CORNER,
    TK_WS_ACTION_EXPAND_FULLWIDTH,
    TK_WS_ACTION_BAR_FILL_RATIO,
    TK_WS_ACTION_WORLD_WIDE
} TkWsPlaceAction;

typedef enum TkBarFillDir {
    TK_BAR_FILL_AUTO = 0,
    TK_BAR_FILL_LTR = 1, /* Anchored on left endpoint (e.g. P1/P3) */
    TK_BAR_FILL_RTL = 2  /* Anchored on right endpoint (e.g. P2/P4) */
} TkBarFillDir;

typedef struct TkBarAnchorContext {
    bool active;
    TkWsRectI guest_base_rect;
    TkWsRectI placed_base_rect;
    TkBarFillDir dir;
} TkBarAnchorContext;

typedef struct TkPrimHint {
    TkHudElemKind elem_kind;
    int8_t player_slot;   /* -1 = auto, 0=P1(TL), 1=P2(TR), 2=P3(BL), 3=P4(BR) */
    bool is_world_3d;
    bool is_overlay_layer; /* Primitive belongs to pause/modal overlay layer */
    TkBarAnchorContext bar_ctx;
} TkPrimHint;

typedef struct TkWsPrimPlacement {
    TkPrimGroup group;
    TkHudElemKind elem_kind;
    TkWsPlaceAction action;
    int8_t player_slot;
    TkWsRectI out_rect;
    TkWsRectF out_rect_f;
    TkWsTransform2D transform;
    double bar_ratio;
    bool preserves_aspect;
    bool spans_full_canvas;
    bool uses_widescreen;
} TkWsPrimPlacement;

/*
 * Rebuild a health/kill bar fill or flash rect strictly from the original
 * guest fill ratio against the placed bar base rect so 0.0, 1/N, (N-1)/N,
 * and 1.0 match the base endpoints pixel-perfectly.
 */
TkWsRectI tk_ws_rebuild_bar_fill(const TkWsRectI *guest_base,
                                 const TkWsRectI *guest_fill,
                                 const TkWsRectI *placed_base,
                                 TkBarFillDir dir,
                                 double *out_ratio);

/* Classify and place a single primitive for 16:9 or 4:3 rendering. */
TkWsPrimPlacement tk_ws_place_prim(const TkWsViewport *vp,
                                   const TkSceneClassification *scene,
                                   const TkGp0Prim *prim,
                                   const TkPrimHint *hint);

/* Convert vp->hud_shift_x_px into native guest horizontal pixels (e.g. 512x240),
 * clamped to [0, max_native_reveal] (pass < 0 for unclamped). Returns 0 at 4:3,
 * when hud_safe_width == TK_HUD_SAFE_4_3, or when hud_inset consumes the wing. */
int32_t tk_ws_native_hud_shift_x(const TkWsViewport *vp, int32_t max_native_reveal);

/* Compute the exact native-pixel horizontal shift for a GAME.EXE top-row player
 * HUD panel (or attached combo / KILL! badge) from its live base X in 0x800C1F78
 * (range [-240, +120]) and active outward shift S = native_hud_shift >= 0:
 *   1P Practice (-240):             -S
 *   2P / Team   (-240, +120):       -S, +S
 *   3P          (-240, -60, +120):  -S,  0, +S
 *   4P          (-240,-120,0,+120): -S, -S/3, +S/3, +S (uniform spacing!) */
int32_t tk_ws_player_panel_delta_x(int32_t panel_base_x, int32_t native_hud_shift);

/* -------------------------------------------------------------------------
 * 16:9 Industrial Side-Wing Composition for Finite 4:3 Stills & STR Movies
 * ------------------------------------------------------------------------- */

typedef enum TkWsFrameStyle {
    TK_FRAME_STYLE_NONE = 0,
    TK_FRAME_STYLE_ASYLUM_STEEL,    /* WARNING.PSX, GAMEOVER.PSX */
    TK_FRAME_STYLE_BRUSHED_IRON,    /* LOADING.PSX, MATCH.PSX (the next match) */
    TK_FRAME_STYLE_SCHEMATIC_PLATE, /* CONTROL.PSX */
    TK_FRAME_STYLE_CINEMA_STEEL     /* STR / MDEC movies */
} TkWsFrameStyle;

typedef struct TkWsFramedComposition {
    TkSceneId scene_id;
    TkWsFrameStyle style;
    TkWsRectI center_picture;
    TkWsRectI left_wing;
    TkWsRectI right_wing;
    TkWsRectI left_seam_bevel;
    TkWsRectI right_seam_bevel;
    TkWsRectI left_top_rail;
    TkWsRectI left_bottom_rail;
    TkWsRectI right_top_rail;
    TkWsRectI right_bottom_rail;
    uint32_t wing_bg_rgba;
    uint32_t bevel_rgba;
    uint32_t accent_rgba;
    uint32_t src_w;
    uint32_t src_h;
    bool preserves_full_source;
    bool uses_blur_fill;
    bool uses_stretch;
    bool uses_raw_black_pillarbox;
} TkWsFramedComposition;

/* Compute period-appropriate industrial 16:9 framing for finite stills & FMVs. */
bool tk_ws_compose_framed_media(const TkWsViewport *vp,
                                TkSceneId scene_id,
                                uint32_t src_w,
                                uint32_t src_h,
                                TkWsFramedComposition *out);

/* -------------------------------------------------------------------------
 * Unified Transform & Hit-Test API (Visual Placement == Cursor Hit-Test)
 * ------------------------------------------------------------------------- */

TkWsTransform2D tk_ws_build_group_transform(const TkWsViewport *vp,
                                            TkPrimGroup group,
                                            TkWsPlaceAction action);
TkWsPointF tk_ws_guest_to_physical(const TkWsTransform2D *tx, double gx, double gy);
TkWsPointF tk_ws_physical_to_guest(const TkWsTransform2D *tx, double px, double py);
TkWsPointF tk_ws_guest_to_logical(const TkWsTransform2D *tx, double gx, double gy);
TkWsPointF tk_ws_logical_to_guest(const TkWsTransform2D *tx, double lx, double ly);
TkWsRectF tk_ws_transform_rect_physical(const TkWsTransform2D *tx,
                                        const TkWsRectF *guest_rect);
TkWsRectF tk_ws_transform_rect_logical(const TkWsTransform2D *tx,
                                       const TkWsRectF *guest_rect);
TkWsRectI tk_ws_rect_round_px(const TkWsRectF *r);
bool tk_ws_hit_test_physical(const TkWsTransform2D *tx,
                             const TkWsRectF *guest_rect,
                             double px,
                             double py);
bool tk_ws_hit_test_logical(const TkWsTransform2D *tx,
                            const TkWsRectF *guest_rect,
                            double lx,
                            double ly);

#ifdef __cplusplus
}
#endif

#endif /* TK_WS_LAYOUT_H */
