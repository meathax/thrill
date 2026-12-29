/*
 * tk_scene_id.c — Thrill Kill (USA Full Uncensored, 1998-10-13) Scene
 *                 Inventory & Multi-Signal Scene Classifier
 */

#include "tk_scene_id.h"

#include <string.h>

/* Verified USA Full Uncensored (1998-10-13) executable SHA-256 prefixes. */
#define TK_DIGEST_BIOS      "openbios"
#define TK_DIGEST_BOOT_EXE  TK_SCENE_BOOT_EXE_SHA256_PFX
#define TK_DIGEST_MAIN_EXE  TK_SCENE_MAIN_EXE_SHA256_PFX

static const TkSceneInventoryEntry k_scene_inventory[TK_SCENE_COUNT] = {
    [TK_SCENE_UNKNOWN] = {
        .scene_id = TK_SCENE_UNKNOWN,
        .name = "UNKNOWN",
        .expected_image_id = TK_IMAGE_UNKNOWN,
        .program_digest_prefix = "",
        .state_evidence = "Unclassified or uninitialized state",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_NONE,
        .wide_strategy = TK_WIDE_STRATEGY_NATIVE_43_BIOS,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_NONE,
        .background_policy = "Hold prior validated scene or safe 4:3",
        .prompt_roles = "None",
        .fade_transition_behavior = "Retain last stable scene across blanking/seek",
        .asset_hint = ""
    },
    [TK_SCENE_BOOT_BIOS] = {
        .scene_id = TK_SCENE_BOOT_BIOS,
        .name = "BOOT_BIOS",
        .expected_image_id = TK_IMAGE_BIOS,
        .program_digest_prefix = TK_DIGEST_BIOS,
        .state_evidence = "OpenBIOS execution prior to SLUS_007.52 entry 0x801B1F34",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_2D_FRONT_UI,
        .wide_strategy = TK_WIDE_STRATEGY_NATIVE_43_BIOS,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_NONE,
        .background_policy = "Authentic 4:3 BIOS boot presentation",
        .prompt_roles = "None",
        .fade_transition_behavior = "Hands off cleanly to WARNING on SLUS_007.52 start",
        .asset_hint = "OpenBIOS"
    },
    [TK_SCENE_WARNING] = {
        .scene_id = TK_SCENE_WARNING,
        .name = "WARNING",
        .expected_image_id = TK_IMAGE_BOOT_SLUS_00752,
        .program_digest_prefix = TK_DIGEST_BOOT_EXE,
        .state_evidence = "SLUS_007.52 active + WARNING/PIRACY/SWITCH still upload + direct FB phase",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_DIRECT_FB_STILL,
        .wide_strategy = TK_WIDE_STRATEGY_INDUSTRIAL_FRAME_STILL,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 1u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_STILL_FRAME | TK_HUD_MASK_PROMPTS,
        .background_policy = "Undistorted 4:3 warning still + asylum-steel 16:9 side wings",
        .prompt_roles = "Explicit Square+Cross (X+A) chord confirmation",
        .fade_transition_behavior = "Full-width 16:9 fade into intro FMV or GAME.EXE handoff",
        .asset_hint = "PSXDATA/FRONT/STILLS/WARNING.PSX"
    },
    [TK_SCENE_FMV_PARADOX] = {
        .scene_id = TK_SCENE_FMV_PARADOX,
        .name = "FMV_PARADOX",
        .expected_image_id = TK_IMAGE_BOOT_SLUS_00752,
        .program_digest_prefix = TK_DIGEST_BOOT_EXE,
        .state_evidence = "MDEC stream active + PARADOX.STR (LBA 66482) or KRIS.STR intro (LBA 114638)",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_MDEC_STREAM,
        .wide_strategy = TK_WIDE_STRATEGY_INDUSTRIAL_FRAME_FMV,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 1u,
        .hud_groups_mask = TK_HUD_MASK_FMV_FRAME,
        .background_policy = "Undistorted 4:3 STR video + gunmetal cinema 16:9 side wings",
        .prompt_roles = "Original skip button",
        .fade_transition_behavior = "Full-width fade; keep 16:9 frame through skip or end",
        .asset_hint = "PSXDATA/FRONT/PARADOX.STR"
    },
    [TK_SCENE_FMV_VIRGIN] = {
        .scene_id = TK_SCENE_FMV_VIRGIN,
        .name = "FMV_VIRGIN",
        .expected_image_id = TK_IMAGE_BOOT_SLUS_00752,
        .program_digest_prefix = TK_DIGEST_BOOT_EXE,
        .state_evidence = "MDEC stream active + VIRGIN.STR (LBA 63972) hash/state",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_MDEC_STREAM,
        .wide_strategy = TK_WIDE_STRATEGY_INDUSTRIAL_FRAME_FMV,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 1u,
        .hud_groups_mask = TK_HUD_MASK_FMV_FRAME,
        .background_policy = "Undistorted 4:3 STR video + gunmetal cinema 16:9 side wings",
        .prompt_roles = "Original skip button",
        .fade_transition_behavior = "Full-width fade into TITLE",
        .asset_hint = "PSXDATA/FRONT/VIRGIN.STR"
    },
    [TK_SCENE_FMV_CREDITS] = {
        .scene_id = TK_SCENE_FMV_CREDITS,
        .name = "FMV_CREDITS",
        .expected_image_id = TK_IMAGE_BOOT_SLUS_00752,
        .program_digest_prefix = TK_DIGEST_BOOT_EXE,
        .state_evidence = "SLUS_007.52 play_movie(3) + MDEC stream active + CREDITS.STR (LBA 69258)",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_MDEC_STREAM,
        .wide_strategy = TK_WIDE_STRATEGY_INDUSTRIAL_FRAME_FMV,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 1u,
        .hud_groups_mask = TK_HUD_MASK_FMV_FRAME,
        .background_policy = "Undistorted 4:3 credits video + gunmetal cinema 16:9 side wings",
        .prompt_roles = "Original skip button",
        .fade_transition_behavior = "Full-width fade back to TITLE or MAIN_MENU",
        .asset_hint = "PSXDATA/FRONT/CREDITS.STR"
    },
    [TK_SCENE_FMV_ENDING] = {
        .scene_id = TK_SCENE_FMV_ENDING,
        .name = "FMV_ENDING",
        .expected_image_id = TK_IMAGE_BOOT_SLUS_00752,
        .program_digest_prefix = TK_DIGEST_BOOT_EXE,
        .state_evidence = "SLUS_007.52 play_movie(4..13) + MDEC stream + all 10 *_NTSC.STR character endings",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_MDEC_STREAM,
        .wide_strategy = TK_WIDE_STRATEGY_INDUSTRIAL_FRAME_FMV,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 1u,
        .hud_groups_mask = TK_HUD_MASK_FMV_FRAME,
        .background_policy = "Undistorted 4:3 ending video + gunmetal cinema 16:9 side wings",
        .prompt_roles = "Original skip button",
        .fade_transition_behavior = "Full-width fade into CREDITS or TITLE",
        .asset_hint = "PSXDATA/*/*_NTSC.STR"
    },
    [TK_SCENE_TITLE] = {
        .scene_id = TK_SCENE_TITLE,
        .name = "TITLE",
        .expected_image_id = TK_IMAGE_BOOT_SLUS_00752,
        .program_digest_prefix = TK_DIGEST_BOOT_EXE,
        .state_evidence = "SLUS_007.52 + TITLE.SPR front-end 2D UI + guest title flow state",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_2D_FRONT_UI,
        .wide_strategy = TK_WIDE_STRATEGY_RECOMPOSED_2D_UI,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_MENU_LIST | TK_HUD_MASK_PROMPTS,
        .background_policy = "Full-width 16:9 backdrop with centered undistorted title logo",
        .prompt_roles = "Press Start / Menu confirm glyph",
        .fade_transition_behavior = "Full-width fade to MAIN_MENU or ATTRACT_DEMO",
        .asset_hint = "PSXDATA/FRONT/TITLE.SPR"
    },
    [TK_SCENE_ATTRACT_DEMO] = {
        .scene_id = TK_SCENE_ATTRACT_DEMO,
        .name = "ATTRACT_DEMO",
        .expected_image_id = TK_IMAGE_MAIN_GAME_EXE,
        .program_digest_prefix = TK_DIGEST_MAIN_EXE,
        .state_evidence = "GAME.EXE 3D GTE arena + demo word 0x800BE6F4 == 1 or SLUS_007.52 attract handoff",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_3D_WITH_HUD,
        .wide_strategy = TK_WIDE_STRATEGY_NATIVE_3D_WORLD,
        .has_3d_world = 1u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_FIGHT_CORNERS | TK_HUD_MASK_TIMER_CALLOUT | TK_HUD_MASK_PROMPTS,
        .background_policy = "True 16:9 4/3 H-FOV reveal + centered PRESS START overlay",
        .prompt_roles = "Press Start to interrupt demo",
        .fade_transition_behavior = "Full-width fade to TITLE on input or timeout",
        .asset_hint = "GAME.EXE (attract)"
    },
    [TK_SCENE_MAIN_MENU] = {
        .scene_id = TK_SCENE_MAIN_MENU,
        .name = "MAIN_MENU",
        .expected_image_id = TK_IMAGE_BOOT_SLUS_00752,
        .program_digest_prefix = TK_DIGEST_BOOT_EXE,
        .state_evidence = "SLUS_007.52 + MAINMENU.SPR 2D UI + main menu flow state",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_2D_FRONT_UI,
        .wide_strategy = TK_WIDE_STRATEGY_RECOMPOSED_2D_UI,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_MENU_LIST | TK_HUD_MASK_PROMPTS,
        .background_policy = "Full-width expanded backdrop + centered menu panel & highlight",
        .prompt_roles = "Confirm (A), Back (B), Navigate",
        .fade_transition_behavior = "Full-width fade into submenus or MODE_SELECT",
        .asset_hint = "PSXDATA/FRONT/MAINMENU.SPR"
    },
    [TK_SCENE_MODE_SELECT] = {
        .scene_id = TK_SCENE_MODE_SELECT,
        .name = "MODE_SELECT",
        .expected_image_id = TK_IMAGE_BOOT_SLUS_00752,
        .program_digest_prefix = TK_DIGEST_BOOT_EXE,
        .state_evidence = "SLUS_007.52 + 2D UI + mode selection flow state",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_2D_FRONT_UI,
        .wide_strategy = TK_WIDE_STRATEGY_RECOMPOSED_2D_UI,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_MENU_LIST | TK_HUD_MASK_PROMPTS,
        .background_policy = "Full-width expanded backdrop + centered mode cards",
        .prompt_roles = "Confirm (A), Back (B), 1P-4P seat join",
        .fade_transition_behavior = "Full-width fade into CHAR_SELECT",
        .asset_hint = "PSXDATA/FRONT/MAINMENU.SPR"
    },
    [TK_SCENE_CHAR_SELECT] = {
        .scene_id = TK_SCENE_CHAR_SELECT,
        .name = "CHAR_SELECT",
        .expected_image_id = TK_IMAGE_BOOT_SLUS_00752,
        .program_digest_prefix = TK_DIGEST_BOOT_EXE,
        .state_evidence = "SLUS_007.52 + CHARAC.SPR/VS.SPR + char select flow state",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_2D_FRONT_UI,
        .wide_strategy = TK_WIDE_STRATEGY_RECOMPOSED_2D_UI,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_ROSTER_GRID | TK_HUD_MASK_PLAYER_PANELS | TK_HUD_MASK_PROMPTS,
        .background_policy = "Full-width backdrop, centered roster grid, edge-anchored P1-P4 panels",
        .prompt_roles = "Join, Select (A), Costume, Cancel (B), Ready",
        .fade_transition_behavior = "Coexists with fade-out/LOADING without popping to 4:3",
        .asset_hint = "PSXDATA/FRONT/CHARAC.SPR"
    },
    [TK_SCENE_ARENA_SELECT] = {
        .scene_id = TK_SCENE_ARENA_SELECT,
        .name = "ARENA_SELECT",
        .expected_image_id = TK_IMAGE_BOOT_SLUS_00752,
        .program_digest_prefix = TK_DIGEST_BOOT_EXE,
        .state_evidence = "SLUS_007.52 + 2D UI + arena selection flow state",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_2D_FRONT_UI,
        .wide_strategy = TK_WIDE_STRATEGY_RECOMPOSED_2D_UI,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_ROSTER_GRID | TK_HUD_MASK_MENU_LIST | TK_HUD_MASK_PROMPTS,
        .background_policy = "Full-width backdrop + centered arena preview & selector",
        .prompt_roles = "Select Arena (A), Back (B)",
        .fade_transition_behavior = "Coexists with fade-out into LOADING without 4:3 pop",
        .asset_hint = "PSXDATA/FRONT/VS.SPR"
    },
    [TK_SCENE_LOADING] = {
        .scene_id = TK_SCENE_LOADING,
        .name = "LOADING",
        .expected_image_id = TK_IMAGE_MAIN_GAME_EXE,
        .program_digest_prefix = TK_DIGEST_MAIN_EXE,
        .state_evidence = "LOADING.PSX still hash or loading flow state during CD read",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_DIRECT_FB_STILL,
        .wide_strategy = TK_WIDE_STRATEGY_INDUSTRIAL_FRAME_STILL,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 1u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_STILL_FRAME,
        .background_policy = "Undistorted 4:3 LOADING.PSX still + brushed-iron 16:9 side wings",
        .prompt_roles = "None (loading)",
        .fade_transition_behavior = "Retains 16:9 across zero-draw CD waits into FIGHT_3D",
        .asset_hint = "PSXDATA/FRONT/STILLS/LOADING.PSX"
    },
    [TK_SCENE_FIGHT_3D] = {
        .scene_id = TK_SCENE_FIGHT_3D,
        .name = "FIGHT_3D",
        .expected_image_id = TK_IMAGE_MAIN_GAME_EXE,
        .program_digest_prefix = TK_DIGEST_MAIN_EXE,
        .state_evidence = "GAME.EXE + GTE 3D world primitives + fight flow state",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_3D_WITH_HUD,
        .wide_strategy = TK_WIDE_STRATEGY_NATIVE_3D_WORLD,
        .has_3d_world = 1u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_FIGHT_CORNERS | TK_HUD_MASK_TIMER_CALLOUT,
        .background_policy = "True 16:9 4/3 H-FOV world reveal; 4-corner anchored HUD; centered timer",
        .prompt_roles = "Kill-ready / Pause prompts",
        .fade_transition_behavior = "Retains 16:9 beneath PAUSE_OVERLAY and across FINISHER/RESULTS",
        .asset_hint = "GAME.EXE + PSXDATA/ARENAS/*"
    },
    [TK_SCENE_FIGHT_FINISHER] = {
        .scene_id = TK_SCENE_FIGHT_FINISHER,
        .name = "FIGHT_FINISHER",
        .expected_image_id = TK_IMAGE_MAIN_GAME_EXE,
        .program_digest_prefix = TK_DIGEST_MAIN_EXE,
        .state_evidence = "GAME.EXE + active K*.BIN kill overlay + GTE 3D world",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_3D_WORLD,
        .wide_strategy = TK_WIDE_STRATEGY_NATIVE_3D_WORLD,
        .has_3d_world = 1u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_TIMER_CALLOUT,
        .background_policy = "True 16:9 4/3 H-FOV reveal during finisher camera cuts",
        .prompt_roles = "Victim selection / kill activation",
        .fade_transition_behavior = "Full-width flash/fade; retains 16:9 back to FIGHT_3D or RESULTS",
        .asset_hint = "PSXDATA/KILLS/*/K*.BIN"
    },
    [TK_SCENE_PRACTICE] = {
        .scene_id = TK_SCENE_PRACTICE,
        .name = "PRACTICE",
        .expected_image_id = TK_IMAGE_MAIN_GAME_EXE,
        .program_digest_prefix = TK_DIGEST_MAIN_EXE,
        .state_evidence = "GAME.EXE + PRACTICE.BIN overlay + GTE 3D world",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_3D_WITH_HUD,
        .wide_strategy = TK_WIDE_STRATEGY_NATIVE_3D_WORLD,
        .has_3d_world = 1u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_FIGHT_CORNERS | TK_HUD_MASK_TIMER_CALLOUT | TK_HUD_MASK_PROMPTS,
        .background_policy = "True 16:9 4/3 H-FOV reveal + edge-anchored practice HUD/move cues",
        .prompt_roles = "Move inputs, reset position, pause",
        .fade_transition_behavior = "Retains 16:9 beneath PAUSE_OVERLAY and on exit to menus",
        .asset_hint = "PSXDATA/PRACTICE.BIN"
    },
    [TK_SCENE_PAUSE_OVERLAY] = {
        .scene_id = TK_SCENE_PAUSE_OVERLAY,
        .name = "PAUSE_OVERLAY",
        .expected_image_id = TK_IMAGE_MAIN_GAME_EXE,
        .program_digest_prefix = TK_DIGEST_MAIN_EXE,
        .state_evidence = "Pause flag or modal overlay draw phase over active gameplay/practice",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_MODAL_OVERLAY,
        .wide_strategy = TK_WIDE_STRATEGY_MODAL_OVER_BASE,
        .has_3d_world = 0u,
        .is_overlay = 1u,
        .is_finite_still = 0u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_MODAL_PANEL | TK_HUD_MASK_PROMPTS,
        .background_policy = "Retains underlying 16:9 scene + full-width dim + centered modal panel",
        .prompt_roles = "Resume (Start/B), Confirm (A), Options, Quit",
        .fade_transition_behavior = "Coexists over FIGHT_3D/PRACTICE without popping base scene to 4:3",
        .asset_hint = "PSXDATA/FRONT/GENERIC.SPR"
    },
    [TK_SCENE_OPTIONS] = {
        .scene_id = TK_SCENE_OPTIONS,
        .name = "OPTIONS",
        .expected_image_id = TK_IMAGE_BOOT_SLUS_00752,
        .program_digest_prefix = TK_DIGEST_BOOT_EXE,
        .state_evidence = "SLUS_007.52 + OPTIONS.SPR 2D UI + options flow state",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_2D_FRONT_UI,
        .wide_strategy = TK_WIDE_STRATEGY_RECOMPOSED_2D_UI,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_MENU_LIST | TK_HUD_MASK_PROMPTS,
        .background_policy = "Full-width expanded backdrop + centered options table & sliders",
        .prompt_roles = "Adjust, Confirm (A), Back (B)",
        .fade_transition_behavior = "Full-width fade to/from MAIN_MENU or CONTROLS_DIAGRAM",
        .asset_hint = "PSXDATA/FRONT/OPTIONS.SPR"
    },
    [TK_SCENE_CONTROLS_DIAGRAM] = {
        .scene_id = TK_SCENE_CONTROLS_DIAGRAM,
        .name = "CONTROLS_DIAGRAM",
        .expected_image_id = TK_IMAGE_BOOT_SLUS_00752,
        .program_digest_prefix = TK_DIGEST_BOOT_EXE,
        .state_evidence = "SLUS_007.52 + GENERIC.SPR/OPTIONS.SPR controls diagram (SID 10..13,25)",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_2D_FRONT_UI,
        .wide_strategy = TK_WIDE_STRATEGY_RECOMPOSED_2D_UI,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_MENU_LIST | TK_HUD_MASK_PROMPTS,
        .background_policy = "Undistorted 4:3 controller diagram + outpainted generic_vault wings",
        .prompt_roles = "Controller diagram button callouts (Xbox replacement glyphs)",
        .fade_transition_behavior = "Full-width fade back to OPTIONS or PAUSE_OVERLAY",
        .asset_hint = "PSXDATA/FRONT/GENERIC.SPR"
    },
    [TK_SCENE_MEMCARD] = {
        .scene_id = TK_SCENE_MEMCARD,
        .name = "MEMCARD",
        .expected_image_id = TK_IMAGE_BOOT_SLUS_00752,
        .program_digest_prefix = TK_DIGEST_BOOT_EXE,
        .state_evidence = "SLUS_007.52 + 2D UI + memory card save/load flow state",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_2D_FRONT_UI,
        .wide_strategy = TK_WIDE_STRATEGY_RECOMPOSED_2D_UI,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_MENU_LIST | TK_HUD_MASK_MODAL_PANEL | TK_HUD_MASK_PROMPTS,
        .background_policy = "Full-width backdrop + centered card slot & confirmation panels",
        .prompt_roles = "Save/Load/Format confirm (A), Cancel (B)",
        .fade_transition_behavior = "Retains 16:9 across blocking SIO card writes",
        .asset_hint = "PSXDATA/FRONT/GENERIC.SPR"
    },
    [TK_SCENE_MATCH_RESULTS] = {
        .scene_id = TK_SCENE_MATCH_RESULTS,
        .name = "MATCH_RESULTS",
        .expected_image_id = TK_IMAGE_MAIN_GAME_EXE,
        .program_digest_prefix = TK_DIGEST_MAIN_EXE,
        .state_evidence = "GAME.EXE + results flow state",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_DIRECT_FB_STILL,
        .wide_strategy = TK_WIDE_STRATEGY_INDUSTRIAL_FRAME_STILL,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 1u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_STILL_FRAME | TK_HUD_MASK_MENU_LIST | TK_HUD_MASK_PROMPTS,
        .background_policy = "Undistorted 4:3 still + brushed-iron 16:9 side wings",
        .prompt_roles = "Rematch / Continue (A), Exit (B)",
        .fade_transition_behavior = "Full-width fade into next match, CONTINUE, or MAIN_MENU",
        .asset_hint = "GAME.EXE (results)"
    },
    [TK_SCENE_CONTINUE] = {
        .scene_id = TK_SCENE_CONTINUE,
        .name = "CONTINUE",
        .expected_image_id = TK_IMAGE_BOOT_SLUS_00752,
        .program_digest_prefix = TK_DIGEST_BOOT_EXE,
        .state_evidence = "SLUS_007.52 + 2D countdown UI + continue flow state",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_2D_FRONT_UI,
        .wide_strategy = TK_WIDE_STRATEGY_RECOMPOSED_2D_UI,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 0u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_TIMER_CALLOUT | TK_HUD_MASK_PROMPTS,
        .background_policy = "Full-width backdrop + centered continue countdown & prompt",
        .prompt_roles = "Continue (Start/A), Give up",
        .fade_transition_behavior = "Full-width fade into CHAR_SELECT, rematch, or GAME_OVER",
        .asset_hint = "PSXDATA/FRONT/GENERAL.SPR"
    },
    [TK_SCENE_GAME_OVER] = {
        .scene_id = TK_SCENE_GAME_OVER,
        .name = "GAME_OVER",
        .expected_image_id = TK_IMAGE_BOOT_SLUS_00752,
        .program_digest_prefix = TK_DIGEST_BOOT_EXE,
        .state_evidence = "SLUS_007.52 + game-over flow state (front-end SPR/still)",
        .default_ref_w = 320u,
        .default_ref_h = 240u,
        .default_draw_phase = TK_DRAW_PHASE_DIRECT_FB_STILL,
        .wide_strategy = TK_WIDE_STRATEGY_INDUSTRIAL_FRAME_STILL,
        .has_3d_world = 0u,
        .is_overlay = 0u,
        .is_finite_still = 1u,
        .is_fmv = 0u,
        .hud_groups_mask = TK_HUD_MASK_STILL_FRAME | TK_HUD_MASK_PROMPTS,
        .background_policy = "Undistorted 4:3 game-over frame + asylum-steel 16:9 wings",
        .prompt_roles = "Return to Title (A/Start)",
        .fade_transition_behavior = "Full-width fade back to TITLE or MAIN_MENU",
        .asset_hint = "PSXDATA/FRONT/GENERAL.SPR"
    }
};

/*
 * Known disc stills (5 .PSX) and STR movies (14 .STR) verified directly from
 * the USA Full Uncensored (1998-10-13, tk-us-19981013-uncensored) ISO-9660 TOC
 * and SLUS_007.52 CdlLOC table @ 0x801C9F68 / movie table @ 0x801D3444.
 */
typedef struct TkBuiltInAsset {
    const char *short_name;
    const char *full_path;
    uint64_t short_hash;
    uint64_t full_hash;
    TkSceneId scene_id;
} TkBuiltInAsset;

static const TkBuiltInAsset k_builtin_assets[] = {
    /* 5 .PSX stills (fids 0x142..0x146) — precomputed FNV-1a hashes (case/slash normalized) */
    { "SWITCH.PSX",   "PSXDATA/FRONT/STILLS/SWITCH.PSX",   0xED0208F600BC244CULL, 0xA974ADC7496FDCD2ULL, TK_SCENE_WARNING },
    { "LOADING.PSX",  "PSXDATA/FRONT/STILLS/LOADING.PSX",  0x18EEEA6C0DF2521AULL, 0x2A11B8DA6707B50CULL, TK_SCENE_LOADING },
    { "PIRACY.PSX",   "PSXDATA/FRONT/STILLS/PIRACY.PSX",   0xB7E8D2DA4814DD56ULL, 0xC79B2B40A3658150ULL, TK_SCENE_WARNING },
    { "WARNING.PSX",  "PSXDATA/FRONT/STILLS/WARNING.PSX",  0x4E52350D53374572ULL, 0xCFAF95886EC0E684ULL, TK_SCENE_WARNING },
    { "MATCH.PSX",    "PSXDATA/FRONT/STILLS/MATCH.PSX",    0xD655D070CB3D58BBULL, 0xC9A7E518CD688145ULL, TK_SCENE_LOADING },

    /* 4 front-end .STR streams (VIRGIN, PARADOX, CREDITS, KRIS intro) */
    { "VIRGIN.STR",   "PSXDATA/FRONT/VIRGIN.STR",          0x2895F17B84D450CDULL, 0x07EE44DC3F0D9131ULL, TK_SCENE_FMV_VIRGIN },
    { "PARADOX.STR",  "PSXDATA/FRONT/PARADOX.STR",         0xA1797B798897408BULL, 0xFAFF2E5299108E1FULL, TK_SCENE_FMV_PARADOX },
    { "KRIS.STR",     "PSXDATA/FRONT/KRIS.STR",            0x610009D3A6E2C51DULL, 0x74DC0A5AF684D939ULL, TK_SCENE_FMV_PARADOX },
    { "CREDITS.STR",  "PSXDATA/FRONT/CREDITS.STR",         0xC25FA002D0F7743CULL, 0xDAB464773BC10448ULL, TK_SCENE_FMV_CREDITS },

    /* All 10 character ending .STR streams (movie table indices 4..13) */
    { "TOR_NTSC.STR", "PSXDATA/TORTURE/TOR_NTSC.STR",      0xDE9DB5F0CD96D5F6ULL, 0x91C18AA10A129C0AULL, TK_SCENE_FMV_ENDING },
    { "ODD_NTSC.STR", "PSXDATA/JESTER/ODD_NTSC.STR",       0xA582D23E5DF51E02ULL, 0x4CC0F9848FC9FA4AULL, TK_SCENE_FMV_ENDING },
    { "DOC_NTSC.STR", "PSXDATA/DOCTOR/DOC_NTSC.STR",       0x618A75C90AF4B08BULL, 0xA4329DF1E67BC445ULL, TK_SCENE_FMV_ENDING },
    { "DOM_NTSC.STR", "PSXDATA/DOMINA/DOM_NTSC.STR",       0x81210BFBFB667781ULL, 0x6F43261B2B1F8DA0ULL, TK_SCENE_FMV_ENDING },
    { "APE_NTSC.STR", "PSXDATA/APE/APE_NTSC.STR",          0x38DB4A8B5D51E709ULL, 0xE7618A85E104E010ULL, TK_SCENE_FMV_ENDING },
    { "CAN_NTSC.STR", "PSXDATA/CANIBAL/CAN_NTSC.STR",      0x25298DDD0A241A3BULL, 0xC122334B842F2C32ULL, TK_SCENE_FMV_ENDING },
    { "EVE_NTSC.STR", "PSXDATA/CONTORT/EVE_NTSC.STR",      0xEDC68481610F3BFBULL, 0x0F7A8CEF5007B10FULL, TK_SCENE_FMV_ENDING },
    { "FIR_NTSC.STR", "PSXDATA/FIRE/FIR_NTSC.STR",         0x3D8A33E63F4B658AULL, 0xC03FDF03CF7E5EA1ULL, TK_SCENE_FMV_ENDING },
    { "HAF_NTSC.STR", "PSXDATA/HAFF/HAF_NTSC.STR",         0x1BDEBD362E825310ULL, 0xD66C07ADB52AF9FAULL, TK_SCENE_FMV_ENDING },
    { "IMP_NTSC.STR", "PSXDATA/IMP/IMP_NTSC.STR",          0x8E9950EC68872FA7ULL, 0xCB4E9DC5EFB44A0CULL, TK_SCENE_FMV_ENDING }
};

bool tk_scene_is_valid(TkSceneId id) {
    return (unsigned)id < (unsigned)TK_SCENE_COUNT;
}

const TkSceneInventoryEntry *tk_scene_inventory_get(TkSceneId id) {
    if (!tk_scene_is_valid(id))
        return &k_scene_inventory[TK_SCENE_UNKNOWN];
    return &k_scene_inventory[id];
}

const TkSceneInventoryEntry *tk_scene_inventory_table(size_t *out_count) {
    if (out_count)
        *out_count = (size_t)TK_SCENE_COUNT;
    return k_scene_inventory;
}

const char *tk_scene_name(TkSceneId id) {
    return tk_scene_inventory_get(id)->name;
}

bool tk_scene_is_kill_overlay(TkOverlayId overlay_id) {
    return overlay_id >= TK_OVERLAY_KILL_APE &&
           overlay_id <= TK_OVERLAY_KILL_GENERIC;
}

uint64_t tk_still_hash_name(const char *asset_name) {
    uint64_t h = 14695981039346656037ULL;
    if (!asset_name || !asset_name[0])
        return 0ULL;
    for (const unsigned char *p = (const unsigned char *)asset_name; *p; ++p) {
        unsigned char c = *p;
        if (c == '\\')
            c = '/';
        if (c >= 'a' && c <= 'z')
            c = (unsigned char)(c - ('a' - 'A'));
        h ^= (uint64_t)c;
        h *= 1099511628211ULL;
    }
    return h;
}

TkSceneId tk_scene_from_still_hash(const TkSceneClassifier *ctx, uint64_t hash) {
    if (hash == 0ULL)
        return TK_SCENE_UNKNOWN;

    if (ctx) {
        for (size_t i = 0; i < ctx->custom_hash_count; ++i) {
            if (ctx->custom_hashes[i].hash == hash)
                return ctx->custom_hashes[i].scene_id;
        }
    }

    for (size_t i = 0; i < sizeof(k_builtin_assets) / sizeof(k_builtin_assets[0]); ++i) {
        if (k_builtin_assets[i].short_hash == hash ||
            k_builtin_assets[i].full_hash == hash) {
            return k_builtin_assets[i].scene_id;
        }
    }
    return TK_SCENE_UNKNOWN;
}

void tk_scene_classifier_init(TkSceneClassifier *ctx) {
    if (!ctx)
        return;
    memset(ctx, 0, sizeof(*ctx));
    ctx->stable_primary = TK_SCENE_UNKNOWN;
    ctx->active_overlay = TK_SCENE_UNKNOWN;
    ctx->stable_strategy = TK_WIDE_STRATEGY_NATIVE_43_BIOS;
}

void tk_scene_classifier_reset(TkSceneClassifier *ctx) {
    if (!ctx)
        return;
    /* Preserve registered runtime still hashes across game resets. */
    size_t saved_count = ctx->custom_hash_count;
    TkStillHashBinding saved[TK_SCENE_CUSTOM_HASH_MAX];
    if (saved_count > TK_SCENE_CUSTOM_HASH_MAX)
        saved_count = TK_SCENE_CUSTOM_HASH_MAX;
    if (saved_count > 0u)
        memcpy(saved, ctx->custom_hashes, saved_count * sizeof(saved[0]));

    tk_scene_classifier_init(ctx);
    ctx->custom_hash_count = saved_count;
    if (saved_count > 0u)
        memcpy(ctx->custom_hashes, saved, saved_count * sizeof(saved[0]));
}

bool tk_scene_classifier_register_still_hash(TkSceneClassifier *ctx,
                                             uint64_t hash,
                                             TkSceneId scene_id) {
    if (!ctx || hash == 0ULL || !tk_scene_is_valid(scene_id) ||
        scene_id == TK_SCENE_UNKNOWN) {
        return false;
    }
    for (size_t i = 0; i < ctx->custom_hash_count; ++i) {
        if (ctx->custom_hashes[i].hash == hash) {
            ctx->custom_hashes[i].scene_id = scene_id;
            return true;
        }
    }
    if (ctx->custom_hash_count >= TK_SCENE_CUSTOM_HASH_MAX)
        return false;
    ctx->custom_hashes[ctx->custom_hash_count].hash = hash;
    ctx->custom_hashes[ctx->custom_hash_count].scene_id = scene_id;
    ctx->custom_hash_count++;
    return true;
}

static TkSceneId scene_from_flow_code(uint32_t code) {
    switch ((TkGuestFlowCode)code) {
        case TK_GUEST_STATE_BOOT_BIOS:        return TK_SCENE_BOOT_BIOS;
        case TK_GUEST_STATE_WARNING:          return TK_SCENE_WARNING;
        case TK_GUEST_STATE_FMV_PARADOX:      return TK_SCENE_FMV_PARADOX;
        case TK_GUEST_STATE_FMV_VIRGIN:       return TK_SCENE_FMV_VIRGIN;
        case TK_GUEST_STATE_FMV_CREDITS:      return TK_SCENE_FMV_CREDITS;
        case TK_GUEST_STATE_FMV_ENDING:       return TK_SCENE_FMV_ENDING;
        case TK_GUEST_STATE_TITLE:            return TK_SCENE_TITLE;
        case TK_GUEST_STATE_ATTRACT_DEMO:     return TK_SCENE_ATTRACT_DEMO;
        case TK_GUEST_STATE_MAIN_MENU:        return TK_SCENE_MAIN_MENU;
        case TK_GUEST_STATE_MODE_SELECT:      return TK_SCENE_MODE_SELECT;
        case TK_GUEST_STATE_CHAR_SELECT:      return TK_SCENE_CHAR_SELECT;
        case TK_GUEST_STATE_ARENA_SELECT:     return TK_SCENE_ARENA_SELECT;
        case TK_GUEST_STATE_LOADING:          return TK_SCENE_LOADING;
        case TK_GUEST_STATE_FIGHT_3D:         return TK_SCENE_FIGHT_3D;
        case TK_GUEST_STATE_FIGHT_FINISHER:   return TK_SCENE_FIGHT_FINISHER;
        case TK_GUEST_STATE_PRACTICE:         return TK_SCENE_PRACTICE;
        case TK_GUEST_STATE_PAUSE_OVERLAY:    return TK_SCENE_PAUSE_OVERLAY;
        case TK_GUEST_STATE_OPTIONS:          return TK_SCENE_OPTIONS;
        case TK_GUEST_STATE_CONTROLS_DIAGRAM: return TK_SCENE_CONTROLS_DIAGRAM;
        case TK_GUEST_STATE_MEMCARD:          return TK_SCENE_MEMCARD;
        case TK_GUEST_STATE_MATCH_RESULTS:    return TK_SCENE_MATCH_RESULTS;
        case TK_GUEST_STATE_CONTINUE:         return TK_SCENE_CONTINUE;
        case TK_GUEST_STATE_GAME_OVER:        return TK_SCENE_GAME_OVER;
        default:                              return TK_SCENE_UNKNOWN;
    }
}

static bool display_mode_valid(uint32_t w, uint32_t h) {
    return w >= 256u && w <= 640u && h >= 224u && h <= 480u;
}

static bool scene_supports_widescreen(TkSceneId id) {
    const TkSceneInventoryEntry *entry = tk_scene_inventory_get(id);
    if (id == TK_SCENE_UNKNOWN || id == TK_SCENE_BOOT_BIOS)
        return false;
    return entry->wide_strategy != TK_WIDE_STRATEGY_NATIVE_43_BIOS;
}

typedef struct TkCandidateScore {
    int score;
    uint8_t agreements;
} TkCandidateScore;

static TkCandidateScore score_candidate(const TkSceneClassifier *ctx,
                                        const TkSceneSignals *s,
                                        TkSceneId cand,
                                        TkSceneId flow_scene,
                                        TkSceneId hash_scene) {
    TkCandidateScore out = { 0, 0u };
    const TkSceneInventoryEntry *inv = tk_scene_inventory_get(cand);
    uint32_t flags = s->guest_state_word & ~TK_GUEST_STATE_CODE_MASK;

    /* Pause overlay is tracked in transition_overlay_scene, not primary. */
    if (cand == TK_SCENE_UNKNOWN || cand == TK_SCENE_PAUSE_OVERLAY)
        return out;

    /* 1. Active program image agreement. */
    if (s->active_image_id != TK_IMAGE_UNKNOWN) {
        if (cand == TK_SCENE_BOOT_BIOS) {
            if (s->active_image_id == TK_IMAGE_BIOS) {
                out.score += 55;
                out.agreements++;
            } else {
                out.score -= 60;
            }
        } else if (s->active_image_id == TK_IMAGE_BIOS) {
            out.score -= 60;
        } else if (s->active_image_id == inv->expected_image_id) {
            out.score += 20;
            out.agreements++;
        } else if (cand == TK_SCENE_LOADING ||
                   cand == TK_SCENE_MATCH_RESULTS ||
                   cand == TK_SCENE_FMV_PARADOX ||
                   cand == TK_SCENE_FMV_VIRGIN ||
                   cand == TK_SCENE_FMV_CREDITS ||
                   cand == TK_SCENE_FMV_ENDING ||
                   cand == TK_SCENE_ATTRACT_DEMO ||
                   cand == TK_SCENE_GAME_OVER) {
            /* Boot/main handoff can overlap loading/match banners, FMVs, attract demo, and game over. */
            out.score += 10;
            out.agreements++;
        } else {
            out.score -= 25;
        }
    }

    /* 2. Dynamic overlay identity (PRACTICE.BIN or K*.BIN finishers). */
    if (s->overlay_id == TK_OVERLAY_PRACTICE) {
        if (cand == TK_SCENE_PRACTICE) {
            out.score += 45;
            out.agreements++;
        } else if (cand == TK_SCENE_FIGHT_3D || cand == TK_SCENE_FIGHT_FINISHER) {
            out.score -= 20;
        }
    } else if (tk_scene_is_kill_overlay(s->overlay_id)) {
        if (cand == TK_SCENE_FIGHT_FINISHER) {
            out.score += 45;
            out.agreements++;
        } else if (cand == TK_SCENE_FIGHT_3D) {
            out.score -= 15;
        }
    }

    /* 3. Guest flow state token & orthogonal mode flags. */
    if (flow_scene == cand) {
        out.score += 45;
        out.agreements++;
    } else if (flow_scene != TK_SCENE_UNKNOWN &&
               flow_scene != TK_SCENE_PAUSE_OVERLAY) {
        /* Explicit disagreeing guest flow state strongly suppresses others,
         * unless an overlay/flag refines FIGHT_3D into FINISHER/PRACTICE/ATTRACT. */
        bool valid_refinement =
            (flow_scene == TK_SCENE_FIGHT_3D &&
             ((cand == TK_SCENE_FIGHT_FINISHER &&
               (tk_scene_is_kill_overlay(s->overlay_id) ||
                (flags & TK_GUEST_FLAG_FINISHER_ACTIVE) != 0u)) ||
              (cand == TK_SCENE_PRACTICE &&
               (s->overlay_id == TK_OVERLAY_PRACTICE ||
                (flags & TK_GUEST_FLAG_PRACTICE_MODE) != 0u)) ||
              (cand == TK_SCENE_ATTRACT_DEMO &&
               (flags & TK_GUEST_FLAG_ATTRACT_MODE) != 0u)));
        if (!valid_refinement)
            out.score -= 30;
    }

    if (cand == TK_SCENE_ATTRACT_DEMO && (flags & TK_GUEST_FLAG_ATTRACT_MODE) != 0u) {
        out.score += 45;
        out.agreements++;
    } else if (cand == TK_SCENE_FIGHT_3D && (flags & TK_GUEST_FLAG_ATTRACT_MODE) != 0u) {
        out.score -= 20;
    }
    if (cand == TK_SCENE_FIGHT_FINISHER && (flags & TK_GUEST_FLAG_FINISHER_ACTIVE) != 0u) {
        out.score += 45;
        out.agreements++;
    } else if (cand == TK_SCENE_FIGHT_3D && (flags & TK_GUEST_FLAG_FINISHER_ACTIVE) != 0u) {
        out.score -= 20;
    }
    if (cand == TK_SCENE_PRACTICE && (flags & TK_GUEST_FLAG_PRACTICE_MODE) != 0u) {
        out.score += 45;
        out.agreements++;
    } else if (cand == TK_SCENE_FIGHT_3D && (flags & TK_GUEST_FLAG_PRACTICE_MODE) != 0u) {
        out.score -= 20;
    }

    /* 4. Active still / STR stream hash. */
    if (hash_scene != TK_SCENE_UNKNOWN) {
        if (hash_scene == cand) {
            out.score += 45;
            out.agreements++;
        } else {
            /* If another still hash is active during a fade-out transition from
             * a menu, do not zero out the fading menu immediately. */
            bool is_pending_load_on_fade =
                (hash_scene == TK_SCENE_LOADING &&
                 (flags & (TK_GUEST_FLAG_FADING_OUT | TK_GUEST_FLAG_LOADING_PENDING)) != 0u);
            if (!is_pending_load_on_fade)
                out.score -= 25;
        }
    }

    /* 5. MDEC stream activity. */
    if (s->has_mdec_stream) {
        if (inv->is_fmv) {
            out.score += 35;
            out.agreements++;
        } else {
            out.score -= 45;
        }
    } else if (inv->is_fmv && s->draw_phase != TK_DRAW_PHASE_TRANSITION_FADE &&
               s->draw_phase != TK_DRAW_PHASE_NONE &&
               !(flow_scene == cand && (flags & TK_GUEST_FLAG_LOADING_PENDING) != 0u)) {
        out.score -= 30;
    }

    /* 6. GTE 3D geometry & GPU draw phase corroboration. */
    if (s->has_3d_gte_prims) {
        if (inv->has_3d_world) {
            if (s->prim_count >= 12u) {
                out.score += 20;
                out.agreements++;
            } else {
                /* Single stray GTE primitive is weak evidence by itself. */
                out.score += 8;
            }
        } else if (cand != TK_SCENE_BOOT_BIOS) {
            out.score -= 20;
        }
    } else if (inv->has_3d_world &&
               s->draw_phase != TK_DRAW_PHASE_MODAL_OVERLAY &&
               s->draw_phase != TK_DRAW_PHASE_TRANSITION_FADE &&
               s->draw_phase != TK_DRAW_PHASE_NONE) {
        out.score -= 20;
    }

    if (s->draw_phase != TK_DRAW_PHASE_NONE &&
        s->draw_phase != TK_DRAW_PHASE_TRANSITION_FADE &&
        s->draw_phase != TK_DRAW_PHASE_MODAL_OVERLAY) {
        if (s->draw_phase == inv->default_draw_phase) {
            out.score += 15;
            out.agreements++;
        } else if (inv->has_3d_world &&
                   (s->draw_phase == TK_DRAW_PHASE_3D_WORLD ||
                    s->draw_phase == TK_DRAW_PHASE_3D_WITH_HUD)) {
            out.score += 12;
            out.agreements++;
        } else if (inv->is_finite_still &&
                   s->draw_phase == TK_DRAW_PHASE_2D_FRONT_UI &&
                   (cand == TK_SCENE_MATCH_RESULTS || cand == TK_SCENE_WARNING ||
                    (cand == TK_SCENE_LOADING &&
                     (s->prim_count <= 8u || flow_scene == TK_SCENE_LOADING)))) {
            /* Results/warning stills may overlay 2D prompts; LOADING.PSX draws a
             * 5-node OT progress bar and SID 6 runs the pre-match fire wipe. */
            out.score += 10;
            out.agreements++;
        } else if (cand == TK_SCENE_CONTROLS_DIAGRAM &&
                   s->draw_phase == TK_DRAW_PHASE_DIRECT_FB_STILL) {
            /* Compatibility for direct-FB still controls diagram queries. */
            out.score += 10;
            out.agreements++;
        } else if (inv->is_fmv && flow_scene == cand &&
                   s->draw_phase == TK_DRAW_PHASE_2D_FRONT_UI &&
                   (flags & TK_GUEST_FLAG_LOADING_PENDING) != 0u) {
            /* SID 21 / SID 34 FMV launch handoff frame prior to MDEC start. */
            out.score += 8;
            out.agreements++;
        } else {
            out.score -= 10;
        }
    }

    /* 7. Valid PS1 display mode sanity bonus (only when other signals agree). */
    if (display_mode_valid(s->display_mode_w, s->display_mode_h) && out.agreements > 0u) {
        out.score += 5;
    }

    (void)ctx;
    if (out.score < 0)
        out.score = 0;
    /* Keep unclamped positive raw score for accurate tie-breaking; caller clamps to 100. */
    return out;
}

TkSceneClassification tk_scene_classify(TkSceneClassifier *ctx,
                                        const TkSceneSignals *signals) {
    TkSceneClassification res;
    memset(&res, 0, sizeof(res));
    res.primary_scene = TK_SCENE_UNKNOWN;
    res.transition_overlay_scene = TK_SCENE_UNKNOWN;
    res.confidence = TK_CONFIDENCE_NONE;
    res.effective_strategy = TK_WIDE_STRATEGY_NATIVE_43_BIOS;

    if (!signals)
        return res;

    const uint32_t flow_code = signals->guest_state_word & TK_GUEST_STATE_CODE_MASK;
    const uint32_t flags = signals->guest_state_word & ~TK_GUEST_STATE_CODE_MASK;
    const TkSceneId flow_scene = scene_from_flow_code(flow_code);
    const TkSceneId hash_scene = tk_scene_from_still_hash(ctx, signals->active_still_hash);
    const bool image_changed =
        (ctx != NULL &&
         ctx->last_image_id != TK_IMAGE_UNKNOWN &&
         signals->active_image_id != TK_IMAGE_UNKNOWN &&
         signals->active_image_id != ctx->last_image_id);

    const bool is_pause_signal =
        ((flags & TK_GUEST_FLAG_PAUSED) != 0u) ||
        (flow_scene == TK_SCENE_PAUSE_OVERLAY) ||
        (signals->draw_phase == TK_DRAW_PHASE_MODAL_OVERLAY &&
         ctx != NULL && ctx->stable_primary != TK_SCENE_UNKNOWN &&
         (tk_scene_inventory_get(ctx->stable_primary)->has_3d_world ||
          tk_scene_inventory_get(ctx->stable_primary)->is_fmv));

    const bool is_fade_signal =
        ((flags & (TK_GUEST_FLAG_FADING_OUT | TK_GUEST_FLAG_FADING_IN)) != 0u) ||
        (signals->draw_phase == TK_DRAW_PHASE_TRANSITION_FADE);

    const bool is_loading_transition =
        ((flags & TK_GUEST_FLAG_LOADING_PENDING) != 0u) ||
        (is_fade_signal && hash_scene == TK_SCENE_LOADING);

    /*
     * Case 1: Pause overlay coexisting over an active base scene (e.g. Fight + Pause).
     * Even if the paused guest stops emitting 3D GTE primitives, retain the
     * underlying primary scene and keep 16:9 presentation active without flicker.
     * Do NOT retain across an EXE swap (GAME.EXE <-> SLUS_007.52).
     */
    if (is_pause_signal && !image_changed && ctx != NULL &&
        ctx->stable_primary != TK_SCENE_UNKNOWN &&
        ctx->stable_primary != TK_SCENE_BOOT_BIOS) {
        /* If signals still explicitly identify a different valid 3D base scene
         * (e.g. practice), allow updating base; otherwise retain stable_primary. */
        TkSceneId base = ctx->stable_primary;
        if (flow_scene == TK_SCENE_PRACTICE || signals->overlay_id == TK_OVERLAY_PRACTICE)
            base = TK_SCENE_PRACTICE;
        else if (flow_scene == TK_SCENE_FIGHT_FINISHER ||
                 tk_scene_is_kill_overlay(signals->overlay_id))
            base = TK_SCENE_FIGHT_FINISHER;
        else if (flow_scene == TK_SCENE_FIGHT_3D)
            base = TK_SCENE_FIGHT_3D;

        res.primary_scene = base;
        res.transition_overlay_scene = TK_SCENE_PAUSE_OVERLAY;
        res.confidence = TK_CONFIDENCE_HIGH;
        res.confidence_score = 92u;
        res.signal_agreement_count = 3u;
        res.wide_active = scene_supports_widescreen(base);
        res.transition_active = true;
        res.effective_strategy = tk_scene_inventory_get(base)->wide_strategy;

        ctx->stable_primary = base;
        ctx->active_overlay = TK_SCENE_PAUSE_OVERLAY;
        ctx->stable_strategy = res.effective_strategy;
        ctx->stable_wide_active = res.wide_active;
        ctx->retained_frames = 0u;
        if (signals->active_image_id != TK_IMAGE_UNKNOWN)
            ctx->last_image_id = signals->active_image_id;
        return res;
    }

    /*
     * Case 2: No-draw hold frame / CD seek / pure fade frame with an established
     * prior scene. Retain the stable scene cleanly so there is zero 4:3 pop.
     * Require hash_scene == UNKNOWN on fade holds (except pending LOADING during
     * fade-out from a different menu) so real stills (WARNING/LOADING/MATCH) are
     * never swallowed, and skip blind retention across EXE swaps.
     */
    const bool is_nodraw_hold =
        (signals->draw_phase == TK_DRAW_PHASE_NONE && signals->prim_count == 0u &&
         !signals->has_3d_gte_prims && !signals->has_mdec_stream &&
         hash_scene == TK_SCENE_UNKNOWN &&
         (flow_scene == TK_SCENE_UNKNOWN ||
          (ctx != NULL && flow_scene == ctx->stable_primary)));

    const bool fade_hash_allows_hold =
        (hash_scene == TK_SCENE_UNKNOWN) ||
        (hash_scene == TK_SCENE_LOADING &&
         (flags & TK_GUEST_FLAG_FADING_OUT) != 0u &&
         ctx != NULL && flow_scene == ctx->stable_primary &&
         ctx->stable_primary != TK_SCENE_LOADING);

    const bool is_pure_fade_hold =
        (is_fade_signal && signals->prim_count <= 2u &&
         !signals->has_3d_gte_prims && !signals->has_mdec_stream &&
         fade_hash_allows_hold &&
         (flow_scene == TK_SCENE_UNKNOWN ||
          (ctx != NULL && flow_scene == ctx->stable_primary)));

    if (ctx != NULL && ctx->stable_primary != TK_SCENE_UNKNOWN &&
        !image_changed && (is_nodraw_hold || is_pure_fade_hold)) {
        res.primary_scene = ctx->stable_primary;
        res.transition_overlay_scene = is_loading_transition ? TK_SCENE_LOADING
                                                             : TK_SCENE_UNKNOWN;
        res.confidence = TK_CONFIDENCE_RETAINED;
        res.confidence_score = 80u;
        res.signal_agreement_count = 2u;
        res.wide_active = ctx->stable_wide_active;
        res.transition_active = is_fade_signal || is_loading_transition || is_nodraw_hold;
        res.effective_strategy = ctx->stable_strategy;

        ctx->active_overlay = res.transition_overlay_scene;
        if (ctx->retained_frames < UINT32_MAX)
            ctx->retained_frames++;
        return res;
    }

    /*
     * Case 3: Score all candidate primary scenes using multi-signal agreement.
     */
    TkSceneId best_scene = TK_SCENE_UNKNOWN;
    int best_score = 0;
    uint8_t best_agreements = 0u;

    for (int i = 1; i < (int)TK_SCENE_COUNT; ++i) {
        TkSceneId cand = (TkSceneId)i;
        if (cand == TK_SCENE_PAUSE_OVERLAY)
            continue;
        TkCandidateScore sc = score_candidate(ctx, signals, cand, flow_scene, hash_scene);
        if (sc.score > best_score ||
            (sc.score == best_score && sc.agreements > best_agreements)) {
            best_score = sc.score;
            best_agreements = sc.agreements;
            best_scene = cand;
        }
    }

    const uint8_t clamped_score = (best_score > 100) ? 100u : (uint8_t)best_score;

    /*
     * Enforce Section 08 multi-signal rule:
     * A single weak signal (< 2 agreeing signals or score < 50) cannot claim
     * authoritative scene identity. If a stable scene already exists in ctx,
     * retain it safely instead of flickering to UNKNOWN / 4:3.
     */
    const bool strong_match = (best_scene != TK_SCENE_UNKNOWN &&
                               best_score >= 50 && best_agreements >= 2u);

    if (!strong_match) {
        if (ctx == NULL && is_pause_signal &&
            signals->active_image_id == TK_IMAGE_MAIN_GAME_EXE &&
            signals->draw_phase == TK_DRAW_PHASE_MODAL_OVERLAY &&
            ((flags & TK_GUEST_FLAG_PAUSED) != 0u ||
             flow_scene == TK_SCENE_PAUSE_OVERLAY)) {
            TkSceneId base = TK_SCENE_FIGHT_3D;
            if (signals->overlay_id == TK_OVERLAY_PRACTICE)
                base = TK_SCENE_PRACTICE;
            else if (tk_scene_is_kill_overlay(signals->overlay_id))
                base = TK_SCENE_FIGHT_FINISHER;
            res.primary_scene = base;
            res.transition_overlay_scene = TK_SCENE_PAUSE_OVERLAY;
            res.confidence = TK_CONFIDENCE_MEDIUM;
            res.confidence_score = 80u;
            res.signal_agreement_count = 3u;
            res.wide_active = scene_supports_widescreen(base);
            res.transition_active = true;
            res.effective_strategy = tk_scene_inventory_get(base)->wide_strategy;
            return res;
        }

        if (ctx != NULL && ctx->stable_primary != TK_SCENE_UNKNOWN) {
            res.primary_scene = ctx->stable_primary;
            res.transition_overlay_scene = is_loading_transition ? TK_SCENE_LOADING
                                                                 : TK_SCENE_UNKNOWN;
            res.confidence = TK_CONFIDENCE_RETAINED;
            res.confidence_score = 70u;
            res.signal_agreement_count = best_agreements;
            res.wide_active = ctx->stable_wide_active;
            res.transition_active = is_fade_signal || is_loading_transition;
            res.effective_strategy = ctx->stable_strategy;
            ctx->active_overlay = res.transition_overlay_scene;
            if (ctx->retained_frames < UINT32_MAX)
                ctx->retained_frames++;
            return res;
        }

        res.primary_scene = (best_score > 0) ? best_scene : TK_SCENE_UNKNOWN;
        res.confidence = (best_score > 0) ? TK_CONFIDENCE_LOW : TK_CONFIDENCE_NONE;
        res.confidence_score = clamped_score;
        res.signal_agreement_count = best_agreements;
        res.wide_active = false;
        res.transition_active = is_fade_signal;
        res.effective_strategy = TK_WIDE_STRATEGY_NATIVE_43_BIOS;
        return res;
    }

    /* Determine confidence tier. */
    TkSceneConfidence conf = (best_score >= 80 && best_agreements >= 3u)
                                 ? TK_CONFIDENCE_HIGH
                                 : TK_CONFIDENCE_MEDIUM;

    /* Determine coexisting overlay/transition layer. */
    TkSceneId overlay_scene = TK_SCENE_UNKNOWN;
    if (is_pause_signal) {
        overlay_scene = TK_SCENE_PAUSE_OVERLAY;
    } else if (is_loading_transition && best_scene != TK_SCENE_LOADING) {
        overlay_scene = TK_SCENE_LOADING;
    }

    res.primary_scene = best_scene;
    res.transition_overlay_scene = overlay_scene;
    res.confidence = conf;
    res.confidence_score = clamped_score;
    res.signal_agreement_count = best_agreements;
    res.wide_active = scene_supports_widescreen(best_scene);
    res.transition_active = (overlay_scene != TK_SCENE_UNKNOWN) || is_fade_signal;
    res.effective_strategy = tk_scene_inventory_get(best_scene)->wide_strategy;

    /* Update stateful classifier history. */
    if (ctx != NULL) {
        ctx->stable_primary = best_scene;
        ctx->active_overlay = overlay_scene;
        ctx->stable_strategy = res.effective_strategy;
        ctx->stable_wide_active = res.wide_active;
        ctx->retained_frames = 0u;
        if (display_mode_valid(signals->display_mode_w, signals->display_mode_h)) {
            ctx->display_w = signals->display_mode_w;
            ctx->display_h = signals->display_mode_h;
        }
        if (signals->active_image_id != TK_IMAGE_UNKNOWN)
            ctx->last_image_id = signals->active_image_id;
    }

    return res;
}
