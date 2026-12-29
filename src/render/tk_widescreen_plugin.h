/*
 * tk_widescreen_plugin.h — Thrill Kill (USA Full Uncensored, 1998-10-13) Live
 *                          Runtime Widescreen 3D, 2D/HUD/Transition & Wide
 *                          Media Compositor Plugin
 *
 * Original C99/C11 implementation for the Thrill Kill PC recompilation project.
 *
 * ============================================================================
 * VERIFIED [widescreen.cull] & [recompiler] CONFIG SNIPPET
 * (for game.toml / aot/overlays.json — USA Full Uncensored 1998-10-13 ONLY)
 * ============================================================================
 *
 * Target revision: tk-us-19981013-uncensored (disc probe tk-us-uncensored-slus00752)
 * Target GAME.EXE SHA-256 (0x80010000, payload 0x8F800, entry 0x800665E0):
 *   b1d9bf906292b817287bd0ff2d9f3d3a4767b61f3c50e2ba4a7598001e27af31
 * Target SLUS_007.52 SHA-256 (0x801A0000, payload 0x47000, entry 0x801B1F34):
 *   1cbbcbfe17dc682d4a62bf3063164cc9fb1c629d77e91d7256f3b5b45c77b4e7
 *
 * IMPORTANT OVERLAY SAFETY NOTE:
 *   psxrecomp's recompiler/src/code_generator.cpp::check_explicit_branch_site()
 *   returns early when config_.overlay_mode == true, and branch_keep_sites has
 *   no per-site expected instruction-word guard in overlay codegen or the
 *   dirty-RAM interpreter. Therefore this plugin performs an independent
 *   runtime preflight (tk_ws_preflight_verify_cull_sites) verifying all 3
 *   804-byte (0x324) renderer SHA-256s, all 12 (branch, delay_slot) SHA-256s,
 *   g_screen_width at 0x8009F7A8, and zero overlap with SLUS_007.52 or the
 *   0x800EEC90 overlay slot before enabling native-wide projection recovery.
 *
 * Paste into game.toml (and pass via --ws-config when building GAME.EXE AOT):
 *
 *   [widescreen]
 *   native_wide = true
 *   gte_game_mode = true
 *   auto_ui_squash = false
 *   hud_sprt_squash = false
 *
 *   [widescreen.cull]
 *   # Verified 12 X-rejection branches across Full Uncensored GAME.EXE's 3
 *   # preallocated-packet 804-byte triangle renderers (main loop + peeled tail
 *   # x Left/Right edge). Exhaustive across all 38 COP2 funcs & 12 overlays.
 *   # The 6 primary-loop branches carry live delay slots (0x00041400 / 0x01E4102A),
 *   # which psxrecomp branch_keep_sites executes on fallthrough.
 *   # NEVER modify g_screen_width (0x8009F7A8) in guest RAM: framing routine
 *   # 0x800312D4 reads it at 0x80031690 & 0x800316D8. Disjoint from SLUS_007.52
 *   # (0x801A0000..0x801E7000) and overlays (0x800EEC90..0x800F44C0, reserved to 0x800F4650).
 *   branch_keep_sites = [
 *     "0x80076A60", "0x80076A8C", "0x80076B94", "0x80076BBC",  # 0x80076954 POLY_G3  (804B)
 *     "0x80076D84", "0x80076DB0", "0x80076EB8", "0x80076EE0",  # 0x80076C78 POLY_FT3 (804B)
 *     "0x800785AC", "0x800785D8", "0x800786E0", "0x80078708",  # 0x800784A0 POLY_GT3 (804B)
 *   ]
 *
 *   [recompiler]
 *   # Static boot-EXE entry hooks (GAME.EXE hooks route via overlay hook guard):
 *   mod_function_entry_funcs = [
 *     "0x801B60D0",  # SLUS_007.52 PsyQ _ot_c (DMA2 OT kick, $a0 = ot_head)
 *     "0x801A1D00",  # SLUS_007.52 show_still ($a0 = file_id)
 *     "0x801AEAD8",  # SLUS_007.52 play_movie ($a0 = movie_idx)
 *   ]
 *
 *   # In aot/overlays.json for GAME.EXE (0x80010000..0x8009F800), also keep
 *   # these 3 function-entry hook sites routable:
 *   #   0x8007D148  GAME.EXE PsyQ _ot_c (DMA2 OT kick, $a0 = ot_head)
 *   #   0x80063820  GAME.EXE loading_banner (LOADING.PSX 0x143 / MATCH.PSX 0x146 loader)
 *   #   0x80020718  GAME.EXE draw_pause_menu ("GAME PAUSED" modal drawer)
 * ============================================================================
 */

#ifndef TK_WIDESCREEN_PLUGIN_H
#define TK_WIDESCREEN_PLUGIN_H

#include "tk_scene_id.h"
#include "tk_ws_layout.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Plugin & Package Identifiers ---- */

#define TK_WS_PACKAGE_ID                 "tk.enhancement.widescreen"
#define TK_WS_FEATURE_ID                 "widescreen"
#define TK_WS_PLUGIN_ID                  "tk.widescreen"
#define TK_WS_DEBUG_CMD_NAME             "tk_widescreen"

/* ---- Verified USA Full Uncensored (1998-10-13) Memory Map (Disjoint) ---- */

#define TK_WS_MAIN_LOAD_ADDR             0x80010000u
#define TK_WS_MAIN_PAYLOAD_SIZE          0x0008F800u
#define TK_WS_MAIN_END_ADDR              (TK_WS_MAIN_LOAD_ADDR + TK_WS_MAIN_PAYLOAD_SIZE)
#define TK_WS_MAIN_ENTRY_PC              0x800665E0u

#define TK_WS_OVERLAY_BASE_ADDR          0x800EEC90u
#define TK_WS_OVERLAY_MAX_END_ADDR       0x800F44C0u /* KAPE.BIN largest overlay (22,576B) */
#define TK_WS_OVERLAY_RESERVE_END_ADDR   0x800F4650u /* GAME.EXE low-mem cursor init @ 0x8001ED84 */

#define TK_WS_BOOT_LOAD_ADDR             0x801A0000u
#define TK_WS_BOOT_PAYLOAD_SIZE          0x00047000u
#define TK_WS_BOOT_END_ADDR              (TK_WS_BOOT_LOAD_ADDR + TK_WS_BOOT_PAYLOAD_SIZE)
#define TK_WS_BOOT_ENTRY_PC              0x801B1F34u

/* Verified GAME.EXE globals (USA Full Uncensored 1998-10-13; strictly READ-ONLY!). */
#define TK_WS_SCREEN_WIDTH_ADDR          0x8009F7A8u /* g_screen_width (0x96C(gp), NEVER mutate!) */
/* Camera framing (0x800312D4), the only reader. The one place this plugin writes
 * guest data: percentages, see tk_ws_camera_borders(). */
#define TK_WS_CAMERA_INNER_ADDR          0x80095948u /* 35 */
#define TK_WS_CAMERA_OUTER_ADDR          0x8009594Cu /* 50 */
#define TK_WS_CAMERA_GROW_FROM_ADDR      0x80095970u /* 2500: distance where the outer border starts to grow */
#define TK_WS_CAMERA_OUTER_FAR_ADDR      0x80095974u /* 98 */
#define TK_WS_CAMERA_GROW_ON_ADDR        0x80095978u /* 1 */
#define TK_WS_VBLANK_COUNTER_ADDR        0x8009F54Cu /* g_vblank_counter (2 VBlanks/tick = 30 Hz) */
#define TK_WS_MAIN_PAUSE_FLAG_A_ADDR     0x8009EECCu /* gp+144: 1 while paused/modal, 0 on resume */
#define TK_WS_MAIN_PAUSE_FLAG_B_ADDR     0x8009F714u /* mirror pause flag: 1 while paused, 0 on resume */
#define TK_WS_MAIN_PAUSE_PRESSED_ADDR   0x8009F734u /* buttons of the pause as pressed: 0x40 Cross */
#define TK_WS_MAIN_QUIT_CURSOR_ADDR     0x8009F7E0u /* CONFIRM QUIT: 0 NO, 1 YES */
#define TK_WS_MAIN_LOAD_TOTAL_ADDR       0x8009F294u /* loading progress total */
#define TK_WS_MAIN_LOAD_OT_A_ADDR        0x800D70E8u /* load_bar_tick OT head A (cur_db+112) */
#define TK_WS_MAIN_LOAD_OT_B_ADDR        0x800D7180u /* load_bar_tick OT head B (cur_db+112) */
#define TK_WS_HANDOFF_DEMO_ADDR          0x800BE6F4u /* 1 while the attract demo runs (its mode word says 1) */
#define TK_WS_HANDOFF_MODE_ADDR          0x800BE6F8u /* g_game_mode: 0=Arcade,1=VS,2=Team,3=Practice,4=best of N */
#define TK_WS_HANDOFF_SUB_FLAG_ADDR      0x800BE6FCu /* Handoff round/sub-stage flag (0x800BE6E8+0x14) */
#define TK_WS_MATCH_FLAG_ADDR            0x8009F850u /* Match banner selector flag (0x800A0000-0x7B0) */
#define TK_WS_FINISHER_ACTIVE_ADDR       0x8009F5F0u /* nonzero while a finisher plays */
#define TK_WS_KILL_P1_SLOT_ADDR          0x8009F634u /* g_active_killer_slot (0..3, -1 idle) */
#define TK_WS_KILL_P2_SLOT_ADDR          0x8009F640u /* Active kill secondary/victim slot */
#define TK_WS_ACTIVE_KILL_MOVE_ADDR      0x8009F8C4u /* g_active_kill_move_id */
#define TK_WS_KILL_LOADER_STATE_ADDR     0x8009FA00u /* g_kill_loader_state (0..6) */

/* Verified GAME.EXE 2D HUD Sprite Pool & Direct DrawPrim Text Addresses
 * (USA Full Uncensored 1998-10-13; $gp = 0x8009EE3C; strictly READ-ONLY!). */
#define TK_WS_SPRITE_PKT_BASE_ADDR       0x800C3998u /* 530-entry double-buffered POLY_FT4 pool */
#define TK_WS_SPRITE_PKT_BASE_PHYS       0x000C3998u
#define TK_WS_SPRITE_PKT_STRIDE          88u         /* 40B DB0 + 40B DB1 + 8B metadata */
#define TK_WS_SPRITE_PKT_DB1_OFF         40u         /* DB1 P_TAG offset within 88B entry */
#define TK_WS_SPRITE_PKT_COUNT           530u
#define TK_WS_SPRITE_ID_BASE_ADDR        0x8009F768u /* uint16_t gp+2348: sprite_id base offset */
#define TK_WS_HUD_PANEL_X_ADDR           0x800C1F78u /* int32_t[4] live panel X per slot (-240..+120) */
#define TK_WS_HUD_PANEL_BASE_ADDR        0x8009F068u /* uint32_t gp+556: 16 player panel sprites */
#define TK_WS_HUD_ROUND_WIN_BASE_ADDR    0x8009F440u /* uint32_t gp+1540: 4 round-win sprites */
#define TK_WS_HUD_BOTTOM_LEFT_BASE_ADDR  0x8009F448u /* uint32_t gp+1548: 2 bottom-left sprites */
#define TK_WS_HUD_COMBO_BASE_ADDR        0x8009F540u /* uint32_t gp+1796: 12 combo ("3 HIT") sprites */
#define TK_WS_HUD_KILL_SLOT_ADDR         0x8009F780u /* uint32_t gp+2372: active killer slot (0..3) */
#define TK_WS_HUD_KILL_BADGE_ADDR        0x8009F808u /* uint32_t gp+2508: 1 "KILL!" badge sprite */
#define TK_WS_MAIN_DRAW_STR_LG_ADDR      0x80067CF4u /* GAME.EXE draw_str_lg (DrawPrim text) */
#define TK_WS_MAIN_DRAW_STR_67FE4_ADDR   0x80067FE4u /* GAME.EXE draw_str_67fe4 (DrawPrim text/icons) */
#define TK_WS_MAIN_DRAW_STR_DELEGATE_RA  0x8006803Cu /* 0x80067FE4 -> jal 0x80067CF4 return PC */
#define TK_WS_PRACTICE_PROMPT_RA_LO      0x800EF848u /* PRACTICE.BIN bottom-left move prompt/icons */
#define TK_WS_PRACTICE_PROMPT_RA_HI      0x800F00ECu
#define TK_WS_PRACTICE_STATS_RA_LO       0x800F00F0u /* PRACTICE.BIN top-right HITS/DAMAGE/TOTAL */
#define TK_WS_PRACTICE_STATS_RA_HI       0x800F03F0u

/* Verified SLUS_007.52 globals (USA Full Uncensored 1998-10-13; strictly READ-ONLY!). */
#define TK_WS_BOOT_MOVIE_TABLE_ADDR      0x801D3444u /* 14-entry movie descriptor pointer array */
#define TK_WS_BOOT_MOVIE_COUNT           14u         /* 4 front-end + 10 character endings */
#define TK_WS_BOOT_WIPE_MODE_ADDR        0x801E6D18u /* $gp+0x28: 0=menu wipe, 1=blackout scanline wipe */
#define TK_WS_BOOT_BG_BANK_ADDR          0x801E6D28u /* g_front_bg_bank (0x38(gp): 1=TITLE,2=VS,3=GENERIC) */
#define TK_WS_BOOT_FIRE_WIPE_Y_ADDR      0x801E6D44u /* $gp+0x54: int32_t g_fire_wipe_y (480/600 -> -160 by -12/f) */
#define TK_WS_BOOT_SCREEN_ID_ADDR        0x801E6D5Cu /* g_front_screen_id (0x6C(gp), 0..34) */
#define TK_WS_BOOT_LAUNCH_GAME_ADDR      0x801E6D68u /* g_front_launch_game (0x78(gp), nonzero on handoff) */
#define TK_WS_BOOT_MOVIE_IDX_ADDR        0x801E6DD4u /* g_selected_movie_idx (0xE4(gp): 3=CREDITS,4..13=END) */
#define TK_WS_BOOT_DISP_W_ADDR           0x801E6DDCu /* $gp+0xEC: front-end display width (512) */
#define TK_WS_BOOT_RETURNED_FLAG_ADDR    0x801E6F68u /* g_returned_from_game (0=cold, 1=post-match) */
#define TK_WS_BOOT_DISP_H_ADDR           0x801E6FB0u /* $gp+0x2C0: front-end display height (480) */
#define TK_WS_BOOT_SCREEN_PTR_ADDR       0x801E6FC4u /* g_front_screen_ptr (0x2D4(gp)) */
#define TK_WS_BOOT_PRACTICE_SLOT_ADDR    0x801E6FECu /* g_practice_player_slot (0x2FC(gp): 0..3 = P1..P4) */
#define TK_WS_BOOT_LOAD_DB_ADDR          0x801E700Cu /* g_slus_load_cur_db (0x31C(gp): cur_db+112 = load OT) */
#define TK_WS_BOOT_Y_CROP_ADDR           0x801E7034u /* $gp+0x344: front-end Y crop margin (16) */

/* Verified SLUS_007.52 15-frame 8bpp fire sprite atlas (GENERAL.SPR -> VRAM). */
#define TK_WS_BOOT_FIRE_CLUT_WORD        0x7830u     /* GetClut(768, 480) = (480 << 6) | (768 >> 4) */
#define TK_WS_BOOT_FIRE_ATLAS_W          512u        /* 4x4 grid of 128x44 8bpp cells */
#define TK_WS_BOOT_FIRE_ATLAS_H          176u        /* VRAM (768..1023, 0..175), CLUT @ (768, 480) */
#define TK_WS_BOOT_FIRE_ATLAS_BYTES      (TK_WS_BOOT_FIRE_ATLAS_W * TK_WS_BOOT_FIRE_ATLAS_H * 4u)

/* Verified PsyQ / Game Function-Entry Hook PCs (USA Full Uncensored 1998-10-13). */
#define TK_WS_BOOT_OT_SUBMIT_ADDR        0x801B60D0u /* SLUS_007.52 _ot_c (DMA2 OT kick) */
#define TK_WS_BOOT_SHOW_STILL_ADDR       0x801A1D00u /* SLUS_007.52 show_still(fid, ...) */
#define TK_WS_BOOT_PLAY_MOVIE_ADDR       0x801AEAD8u /* SLUS_007.52 play_movie(idx, ...) */
#define TK_WS_BOOT_LOAD_BANNER_ADDR      0x801ADB08u /* SLUS_007.52 loading_banner(show, banner) */
#define TK_WS_MAIN_OT_SUBMIT_ADDR        0x8007D148u /* GAME.EXE _ot_c (DMA2 OT kick) */
#define TK_WS_MAIN_LOAD_BANNER_ADDR      0x80063820u /* GAME.EXE loading_banner(show, banner) entry */
#define TK_WS_MAIN_DRAW_PAUSE_ADDR       0x80020718u /* GAME.EXE draw_pause_menu ("GAME PAUSED") */
#define TK_WS_MAIN_PAUSE_ENTER_ADDR      0x80020CB4u /* GAME.EXE game_pause_menu_enter */

/* Verified 3D Triangle Frustum-Cull Renderer Constants (GAME.EXE, 804 bytes each). */
#define TK_WS_RENDER_POLY_G3_ADDR        0x80076954u
#define TK_WS_RENDER_POLY_FT3_ADDR       0x80076C78u
#define TK_WS_RENDER_POLY_GT3_ADDR       0x800784A0u
#define TK_WS_RENDER_SPAN_BYTES          804u
#define TK_WS_CULL_ROUTINE_COUNT         3u
#define TK_WS_CULL_BRANCHES_PER_ROUTINE  4u
#define TK_WS_CULL_BRANCH_COUNT          12u

/* Procedural 16:9 Side-Art Wing Texture Dimensions (per side, mirrored right). */
#define TK_WS_WING_TEX_W                 256u
#define TK_WS_WING_TEX_H                 512u

/* ============================================================================
 * 1. Independent Runtime Preflight Verifier (3D Native-Wide Cull Sites)
 * ============================================================================ */

typedef enum TkWsPreflightStatus {
    TK_WS_PREFLIGHT_OK = 0,
    TK_WS_PREFLIGHT_ERR_INVALID_ARGS,
    TK_WS_PREFLIGHT_ERR_OOB,
    TK_WS_PREFLIGHT_ERR_ADDRESS_OVERLAP,
    TK_WS_PREFLIGHT_ERR_ROUTINE_HASH_MISMATCH,
    TK_WS_PREFLIGHT_ERR_BRANCH_HASH_MISMATCH,
    TK_WS_PREFLIGHT_ERR_BRANCH_OPCODE_INVALID,
    TK_WS_PREFLIGHT_ERR_BRANCH_TARGET_MISMATCH,
    TK_WS_PREFLIGHT_ERR_WIDTH_LOAD_MISMATCH,
    TK_WS_PREFLIGHT_ERR_WIDTH_VALUE_INVALID,
    TK_WS_PREFLIGHT_ERR_EXE_HEADER_INVALID
} TkWsPreflightStatus;

typedef struct TkWsCullBranchSpec {
    uint32_t pc;
    uint32_t taken_target;
    uint32_t expected_branch_word;
    uint32_t expected_delay_word;
    uint8_t  expected_sha256[32];
    const char *role;
} TkWsCullBranchSpec;

typedef struct TkWsCullRoutineSpec {
    uint32_t entry;
    uint32_t span_bytes;
    uint32_t width_addr;
    uint8_t  expected_span_sha256[32];
    const char *prim_name;
    TkWsCullBranchSpec branches[TK_WS_CULL_BRANCHES_PER_ROUTINE];
} TkWsCullRoutineSpec;

typedef struct TkWsPreflightReport {
    TkWsPreflightStatus status;
    bool passed;
    bool overlap_clean;
    bool screen_width_load_ok;
    bool screen_width_value_ok;
    uint32_t observed_screen_width;
    uint32_t routines_verified;
    uint32_t branches_verified;
    uint32_t failing_routine_addr;
    uint32_t failing_branch_pc;
    uint8_t expected_sha256[32];
    uint8_t actual_sha256[32];
    char message[256];
} TkWsPreflightReport;

/* Standalone FIPS 180-4 SHA-256 helper (zero external dependencies). */
void tk_ws_sha256(const uint8_t *data, size_t len, uint8_t out_digest[32]);
void tk_ws_sha256_hex(const uint8_t digest[32], char out_hex[65]);

/* Accessor for the immutable verified 3-routine / 12-branch specification table. */
const TkWsCullRoutineSpec *tk_ws_cull_routine_specs(size_t *out_count);

/*
 * Verify statically and arithmetically that all 3 renderer spans and all 12
 * branch PCs reside strictly inside GAME.EXE [0x80010000, 0x8009F800) and have
 * ZERO physical-address overlap with SLUS_007.52 [0x801A0000, 0x801E7000) or
 * the shared overlay region [0x800EEC90, 0x800F4650).
 */
bool tk_ws_preflight_check_overlap(char *err_buf, size_t err_cap);

/*
 * Independent runtime preflight over a live 2 MiB PS1 RAM image:
 *   1. Confirms zero overlap with SLUS_007.52 and 0x800EEC90 overlays.
 *   2. Verifies SHA-256 of all 3 804-byte renderer routines (0x80076954,
 *      0x80076C78, 0x800784A0) against the USA Full Uncensored GAME.EXE.
 *   3. Verifies exact g_screen_width (0x8009F7A8) load & shift instructions
 *      at +0x1C/+0x20/+0x30 of each renderer.
 *   4. Verifies SHA-256, conditional branch opcode (beq/bne), and decoded
 *      taken_target for all 12 branch-plus-delay-slot pairs.
 *   5. When check_live_width_value is true, validates *(u32*)0x8009F7A8 is a
 *      valid PS1 screen width (0 pre-init, or 256/320/368/512/640).
 */
bool tk_ws_preflight_verify_cull_sites(const uint8_t *ps1_ram,
                                       size_t ram_size,
                                       bool check_live_width_value,
                                       TkWsPreflightReport *out_report);

/*
 * Convenience loader + preflight verifier for a raw PS-X EXE file buffer
 * (e.g., work/uncensored-probe/inputs/GAME.EXE): validates header load/size/entry,
 * maps payload into a 2 MiB PS1 RAM image, and runs full preflight.
 */
bool tk_ws_preflight_verify_psx_exe_buffer(const uint8_t *exe_bytes,
                                           size_t exe_size,
                                           TkWsPreflightReport *out_report);

/* ============================================================================
 * 2. 2D / HUD / Transition Mode-2 GPU Tag Planner (Read-Only OT Prepass)
 * ============================================================================ */

typedef enum TkWsGpuTagKind {
    TK_WS_GPU_TAG_NONE = 0,
    TK_WS_GPU_TAG_HUD_ANCHOR,       /* psx_mod_anchor_hud_primitive(prim, edge) */
    TK_WS_GPU_TAG_HUD_ANCHOR_DELTA, /* psx_mod_anchor_hud_primitive_delta(prim, delta_x) */
    TK_WS_GPU_TAG_BACKGROUND,       /* gpu_ws_tag_background_prim(prim) */
    TK_WS_GPU_TAG_REPEAT_RECT,      /* psx_mod_tag_widescreen_repeat_rect(prim, period) */
    TK_WS_GPU_TAG_WIDE_FADE_STRIP,  /* psx_mod_tag_wide_fade_strip(prim) */
    TK_WS_GPU_TAG_SCREEN_MASK_QUAD, /* psx_mod_tag_screen_mask_quad(prim) */
    TK_WS_GPU_TAG_REVEAL_EDGE_QUAD  /* psx_mod_tag_reveal_edge_quad(prim, edges) */
} TkWsGpuTagKind;

typedef struct TkWsTagAction {
    uint32_t prim_tag_addr; /* KSEG0 address immediately before GP0 command word */
    TkWsGpuTagKind kind;
    int32_t param;          /* edge (-1/0/+1), period (1..4096), or reveal edges (1..3) */
    TkPrimGroup group;
    TkHudElemKind elem_kind;
    int8_t player_slot;
    double bar_ratio;
} TkWsTagAction;

typedef struct TkWsOtPassSummary {
    TkOtStopReason stop_reason;
    uint32_t nodes_visited;
    uint32_t packets_visited;
    uint32_t commands_emitted;
    uint32_t poly_3d_count;
    uint32_t quad_world_count;
    uint32_t hud_left_tagged;
    uint32_t hud_center_tagged;
    uint32_t hud_right_tagged;
    uint32_t bg_tagged;
    uint32_t repeat_rect_tagged;
    uint32_t fade_strip_tagged;
    uint32_t screen_mask_tagged;
    uint32_t reveal_edge_tagged;
    uint32_t bar_fills_verified;
    bool has_fullscreen_fade;
    bool has_modal_overlay_prims;
} TkWsOtPassSummary;

/*
 * Pass 1 scene-independent read-only OT observation walk:
 * counts 3-vertex triangles (poly_3d_count) unconditionally, detects fullscreen
 * fades, and records node/packet/command counts BEFORE scene classification so
 * MAIN_MENU -> FIGHT_3D transitions never deadlock at ot_3d=0.
 */
bool tk_ws_observe_ot_summary(const uint8_t *ram,
                              size_t ram_size,
                              uint32_t ot_head_addr,
                              int32_t initial_draw_off_x,
                              int32_t initial_draw_off_y,
                              uint32_t ref_w,
                              uint32_t ref_h,
                              TkWsOtPassSummary *out_summary);

/*
 * Walks a PS1 ordering table read-only via tk_ot_walk(), classifies primitives
 * with tk_ws_place_prim(), protects health/kill bar fill ratios, and emits
 * exact Mode 2 psxrecomp GPU tag actions without mutating guest RAM.
 *
 * draw_offset_x/y supply the active GPU DRAWENV origin when not overridden
 * inside the OT by GP0(0xE5).
 */
bool tk_ws_plan_ot_tags(const uint8_t *ram,
                        size_t ram_size,
                        uint32_t ot_head_addr,
                        int32_t initial_draw_off_x,
                        int32_t initial_draw_off_y,
                        const TkSceneClassification *scene,
                        const TkWsViewport *vp,
                        TkWsTagAction *out_actions,
                        size_t max_actions,
                        size_t *out_action_count,
                        TkWsOtPassSummary *out_summary);

/* ============================================================================
 * 3. Procedural 16:9 Industrial Side-Art Compositor (4:3 Stills & STR Movies)
 * ============================================================================ */

typedef struct TkWsWingLayout {
    bool active;
    TkWsFrameStyle style;
    TkWsRectI canvas_16_9;
    TkWsRectI picture_4_3;
    TkWsRectI left_wing;
    TkWsRectI right_wing;
} TkWsWingLayout;

/*
 * Compute exact zero-overlap left/right wing quads matching gpu_gl_renderer.c's
 * letterbox_pin_43() (4:3) centered inside the drawable's 16:9 composition rect.
 * Returns active=false in 4:3 mode or when the drawable has no side wing area.
 */
bool tk_ws_compute_wing_layout(int drawable_w,
                               int drawable_h,
                               bool widescreen_enabled,
                               TkSceneId scene_id,
                               TkWsWingLayout *out);

/*
 * Deterministically generate an original period-appropriate industrial
 * cut-metal / oxblood RGBA8 wing texture (TK_WS_WING_TEX_W x TK_WS_WING_TEX_H,
 * matching assets/branding/ThrillKill.svg & src/ui/tk_theme.h) for the left
 * wing (right wing samples horizontally mirrored so the inner steel bevel
 * frames the 4:3 picture symmetrically with zero blur and zero stretch).
 */
bool tk_ws_generate_wing_rgba(TkWsFrameStyle style,
                              uint8_t *out_rgba,
                              size_t out_bytes);

/*
 * Shared read-only OT observer callback invoked on every _ot_c DMA2 submission
 * BEFORE any aspect-specific early return (runs identically in 4:3 Original
 * and 16:9 / 21:9 / 32:9 / Fit modes so M1 scene capture & HUD/prompt observers
 * always receive authoritative OT summaries and scene classification).
 */
typedef void (*TkWsOtObserverFn)(TkProgramImageId image_id,
                                 uint32_t ot_head_addr,
                                 const TkWsOtPassSummary *summary,
                                 const TkSceneClassification *scene,
                                 void *user);

void tk_ws_set_ot_observer(TkWsOtObserverFn cb, void *user);

/*
 * Run a bounded read-only OT observation & tag-planning pass, invoking any
 * registered shared OT observer BEFORE any aspect-specific tag-emission bypass.
 * Emits 0 actions when widescreen_enabled == false or scene->wide_active == false.
 */
bool tk_ws_observe_ot(TkProgramImageId image_id,
                      const uint8_t *ram,
                      size_t ram_size,
                      uint32_t ot_head_addr,
                      int32_t initial_draw_off_x,
                      int32_t initial_draw_off_y,
                      const TkSceneClassification *scene,
                      const TkWsViewport *vp,
                      TkWsTagAction *out_actions,
                      size_t max_actions,
                      size_t *out_action_count,
                      TkWsOtPassSummary *out_summary);

/* ============================================================================
 * 4. Runtime Aspect Selection & Live Diagnostic Queries
 * ============================================================================ */

typedef enum TkWsAspectSelection {
    TK_WS_ASPECT_FAITHFUL_4_3 = 0,
    TK_WS_ASPECT_WIDE_16_9 = 1,
    TK_WS_ASPECT_WIDE_21_9 = 2,
    TK_WS_ASPECT_ADAPTIVE_FIT = 3,
    TK_WS_ASPECT_WIDE_32_9 = 4
} TkWsAspectSelection;

/* Parse committed mod/settings option string ("4:3", "faithful", "16:9", "21:9", "32:9", "fit"). */
TkWsAspectSelection tk_ws_parse_aspect_option(const char *opt_str);
const char *tk_ws_aspect_option_name(TkWsAspectSelection sel);
TkWsAspectSelection tk_ws_aspect_from_settings_mode(TkAspectMode mode);
TkAspectMode tk_ws_aspect_to_settings_mode(TkWsAspectSelection sel);

/* Live runtime configuration setters/getters (wired by tk_title_glue from PC SETTINGS). */
void tk_ws_set_aspect_selection(TkWsAspectSelection sel);
TkWsAspectSelection tk_ws_get_aspect_selection(void);
bool tk_ws_picture_is_wide(void);      /* anything but the console's 4:3 */
void tk_ws_set_hud_inset_norm(double hud_inset_norm);
double tk_ws_get_hud_inset_norm(void);
void tk_ws_set_hud_safe_width(TkHudSafeWidth safe_width);
TkHudSafeWidth tk_ws_get_hud_safe_width(void);
void tk_ws_set_faithful_mode(bool faithful);
/* Which presentation is live: Remaster lights the sides of films and stills, Original keeps them black. */
void tk_ws_set_remaster(bool on);
/* The texture pack draws the front end's pages: the art beside them is as fine. Otherwise it has the pages' own texels. */
void tk_ws_set_hd_pages(bool on);

/* Retrieve latest live runtime preflight report & active scene classification. */
TkSceneClassification tk_ws_get_last_scene_classification(void);

/* ============================================================================
 * 5. Complete 35-Screen SLUS_007.52 Map, Wing Policy & Outpainted Atlas Loader
 * ============================================================================ */

/* Present-pass outer wing policy values mirroring PsxModWingMode (mod_plugins.h). */
typedef enum TkWsWingPolicyMode {
    TK_WS_WING_MODE_NONE          = 0, /* Stock 4:3 / native-wide 3D / pause */
    TK_WS_WING_MODE_PURE_BLACK    = 1, /* #000000 matte (stills, FMV, BIOS, SID 6) */
    TK_WS_WING_MODE_SEAMLESS_EDGE = 2, /* C1 safe-margin anisotropic diffusion fallback */
    TK_WS_WING_MODE_TEXTURE       = 3  /* Outpainted RGBA8 packed wing atlas */
} TkWsWingPolicyMode;

/* Canonical outpainted menu wing atlas families (OP1 backdrop_catalog.json). */
typedef enum TkWsBackdropId {
    TK_WS_BACKDROP_NONE = 0,
    TK_WS_BACKDROP_TITLE_MAIN = 1,                  /* "title_main" */
    TK_WS_BACKDROP_GENERIC_VAULT = 2,               /* "generic_vault" */
    TK_WS_BACKDROP_CHAR_SELECT_4BAY = 3,            /* "char_select_4bay" */
    TK_WS_BACKDROP_CHAR_SELECT_PRACTICE_TL_BR = 4,  /* "char_select_practice_tl_br" */
    TK_WS_BACKDROP_CHAR_SELECT_PRACTICE_TR_BL = 5,  /* "char_select_practice_tr_bl" */
    TK_WS_BACKDROP_COUNT
} TkWsBackdropId;

/* Map all 35 SLUS_007.52 g_front_screen_id values (0..34) to TkGuestFlowCode. */
uint32_t tk_ws_flow_code_for_slus_screen_id(uint32_t screen_id,
                                            uint32_t selected_movie_idx,
                                            uint32_t *out_extra_flags);

/* What runs while GAME.EXE draws its arena: the overlay in memory, the mode word and the demo's own word. */
uint32_t tk_ws_flow_code_for_fight(TkOverlayId overlay,
                                   uint32_t game_mode,
                                   uint32_t demo_runs,
                                   uint32_t *out_extra_flags);

/* Select LOADING.PSX (0x143) vs MATCH.PSX (0x146) vs 0 (suppressed) matching
 * both SLUS_007.52 0x801ADB08 and GAME.EXE 0x80063820 (a1 <= 0 => LOADING.PSX!). */
uint32_t tk_ws_select_loading_banner_fid(uint32_t a0_show,
                                         int32_t a1_banner,
                                         uint32_t handoff_mode,
                                         int32_t sub_flag,
                                         uint32_t match_flag);

const char *tk_ws_backdrop_id_name(TkWsBackdropId id);
const char *tk_ws_wing_mode_name(int mode);

/* Resolve exact OP1 menu backdrop family for any SLUS_007.52 screen / scene. */
TkWsBackdropId tk_ws_resolve_menu_backdrop(TkSceneId scene_id,
                                           bool has_slus_sid,
                                           uint32_t slus_sid,
                                           uint32_t slus_bg_bank,
                                           uint32_t slus_practice_slot);

/* Resolve authoritative present-pass wing mode for a classified scene. */
TkWsWingPolicyMode tk_ws_resolve_wing_mode(bool wide_on,
                                           const TkSceneClassification *cls,
                                           bool has_slus_sid,
                                           uint32_t slus_sid,
                                           bool has_loaded_wing_texture);

/* Search standard locations for <backdrop_id>_wings.png in priority order:
 *   1. $TK_DATA_DIR/assets/widescreen_menus/<id>_wings.png
 *   2. <exe_dir>/assets/widescreen_menus/<id>_wings.png
 *   3. <exe_dir>/../assets/widescreen_menus/<id>_wings.png
 *   4. assets/widescreen_menus/<id>_wings.png
 *   5. work/widescreen-outpaint/packed/<id>_wings.png */
bool tk_ws_find_wing_png_path(const char *backdrop_id,
                              char *out_path,
                              size_t out_cap);

/* Parse [video] aspect_ratio = "..." from game.toml text / file (V2 Bug E). */
bool tk_ws_parse_game_toml_aspect_text(const char *toml_text,
                                       TkWsAspectSelection *out_sel);
bool tk_ws_read_game_toml_aspect(const char *toml_path,
                                 TkWsAspectSelection *out_sel);

/* ============================================================================
 * 6. Live SLUS_007.52 Fire Atlas Decoder, OT Fire Capture & Wing Wipe Machine
 * ============================================================================ */

/* Mirrors PsxModWingFxLayer (mod_plugins.h) without requiring mod_plugins.h
 * in standalone unit tests (-DTK_WIDESCREEN_PLUGIN_STANDALONE). */
typedef struct TkWsSlusFireLayer {
    int   active;     /* 0 = inactive, 1 = active */
    float y0;         /* Top Y in normalized [0..1] display coords (unclamped; may be <0 or >1) */
    float y1;         /* Bottom Y in normalized [0..1] display coords (unclamped) */
    int   frame_idx;  /* 0..14 cell index in 4x4 fire atlas (col = idx & 3, row = idx >> 2) */
    int   v_flip;     /* 0 = upright rising flame (Fire[0..1]), 1 = inverted trailing (Fire[2..3]) */
    int   h_flip;     /* 0 = seam edge at cell u=0, 1 = seam edge at cell u=1 */
    float period;     /* Single tile width in 4:3 picture-width units (e.g. 256/512 = 0.5f) */
    float r, g, b;    /* PS1 RGB modulation in [0..2.0] (PS1 0x80 == 1.0f) */
} TkWsSlusFireLayer;

typedef struct TkWsSlusFireSnapshot {
    bool has_any_fire;      /* Any visible on-screen Fire[0..3] GP0(0x2E) quad observed in OT */
    bool has_lower_fire;    /* Visible trailing inverted Fire[2..3] (unambiguous active wipe) */
    bool has_wipe_clip;     /* OT[0] GP0(0xE3) DR_AREA top_y > 0 observed */
    int32_t wipe_clip_y;    /* GP0(0xE3) y0 from OT[0], or -1 if none */
    TkWsSlusFireLayer left_upper;
    TkWsSlusFireLayer left_lower;
    TkWsSlusFireLayer right_upper;
    TkWsSlusFireLayer right_lower;
} TkWsSlusFireSnapshot;

typedef struct TkWsWingTransitionState {
    TkWsBackdropId settled_backdrop;   /* Last fully-revealed steady backdrop (NONE when black/still/FMV/3D) */
    TkWsBackdropId wipe_prev_backdrop; /* Latched outgoing backdrop when a vertical fire wipe starts */
    bool wipe_active;                  /* True while a SLUS_007.52 vertical fire wipe is in progress */
    bool prev_had_idle_fire;           /* True if outgoing screen had active idle fire (Main Menu SID 0) */
    uint32_t wipe_ot_frames;           /* Fresh wipe OTs elapsed (for single-buffered VRAM burn accumulation) */
    uint32_t settle_hold_ots;          /* Non-wipe fresh OTs waiting before settling a backdrop change */
} TkWsWingTransitionState;

typedef struct TkWsWingTransitionResult {
    TkWsWingPolicyMode effective_mode; /* Present-pass wing mode to publish */
    TkWsBackdropId cur_backdrop;       /* Incoming/current wing backdrop (NONE for blackout) */
    TkWsBackdropId prev_backdrop;      /* Outgoing wing backdrop shown above wipe_y */
    bool fx_active;                    /* True if dynamic FX/wipe state should be published */
    int   wipe_active;                 /* 1 during vertical screen wipe */
    int   wipe_accum_frames;           /* Past Fire[0..1] wipe draws accumulated above wipe_y (0..32) */
    float wipe_y;                      /* Normalized [0..1] vertical split coordinate */
    int   prev_is_black;               /* 1 if outgoing region above wipe_y is pure #000000 */
    int   cur_is_black;                /* 1 if incoming region below wipe_y is pure #000000 */
    int   fire_mirror;                 /* 1 = ping-pong mirror u=0->1->0 from 4:3 seam */
    float luma_lock_max_y;             /* Max normalized Y for seam luma lock (<=0 locks fade=1.0) */
    TkWsSlusFireLayer left_layers[2];  /* [0] = upper rising, [1] = lower trailing */
    TkWsSlusFireLayer right_layers[2]; /* [0] = upper rising, [1] = lower trailing */
} TkWsWingTransitionResult;

/* Decode SLUS_007.52's 15-frame 8bpp fire atlas from 1024x512 16-bit PS1 VRAM
 * (VRAM (768..1023, 0..175), CLUT at (768, 480)) into a 512x176 RGBA8 4x4 grid.
 * Alpha encodes PS1 blend mode: 0 = transparent (0x0000), 128 = STP=1 additive,
 * 255 = STP=0 opaque. Cell 15 (col=3, row=3) is zero-filled transparent.
 * Returns true iff at least one non-zero flame pixel was decoded. */
bool tk_ws_decode_slus_fire_atlas_from_vram(const uint16_t *vram_1024x512,
                                            uint8_t *out_rgba,
                                            size_t out_bytes,
                                            uint64_t *out_hash);

/* Turns that atlas, in place, into the one for the sides: the flames keep the
 * height of the 4:3 picture's edge there. The columns at the join are unchanged. */
void tk_ws_raise_side_flames(uint8_t *rgba);

/* Read-only OT walk extracting live SLUS_007.52 Fire[0..3] GP0(0x2E) strips
 * and OT[0] GP0(0xE3) DR_AREA vertical wipe clip lines. Ignores parked
 * off-screen fire quads (max_y <= 0 || min_y >= disp_h). */
bool tk_ws_observe_slus_fire_ot(const uint8_t *ram,
                                size_t ram_size,
                                uint32_t ot_head_addr,
                                int32_t initial_draw_off_x,
                                int32_t initial_draw_off_y,
                                uint32_t disp_w,
                                uint32_t disp_h,
                                TkWsSlusFireSnapshot *out_snap);

/* Submit the main-menu footer after the stationary additive fire. */
bool tk_ws_order_menu_prompts(uint8_t *ram, size_t ram_size, uint32_t ot_head);

void tk_ws_wing_transition_reset(TkWsWingTransitionState *st);

/* Deterministic outgoing/incoming wing backdrop & fire-wipe state machine. */
void tk_ws_wing_transition_update(TkWsWingTransitionState *st,
                                  bool wide_on,
                                  bool slus_active,
                                  const TkSceneClassification *cls,
                                  bool has_slus_sid,
                                  uint32_t slus_sid,
                                  TkWsBackdropId resolved_cur_backdrop,
                                  bool cur_tex_loaded,
                                  bool prev_tex_loaded,
                                  uint32_t wipe_mode,
                                  int32_t fire_wipe_y,
                                  uint32_t disp_h,
                                  const TkWsSlusFireSnapshot *fire_snap,
                                  TkWsWingTransitionResult *out_res);

#ifdef __cplusplus
}
#endif

#endif /* TK_WIDESCREEN_PLUGIN_H */
