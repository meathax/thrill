#ifndef TK_PROMPT_VRAM_PLUGIN_H
#define TK_PROMPT_VRAM_PLUGIN_H

#include "tk_prompt_glyphs.h"
#include "../render/tk_scene_id.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Thrill Kill (tk-us-19981013-uncensored / SLUS-00752) Hash-Guarded VRAM
 * Prompt Replacement
 *
 * Grounded in direct extraction & static RE of USA Full Uncensored disc
 * (5 .PSX stills, 8 .SPR/.DAT banks; STILLS/CONTROL.PSX does NOT exist on
 * this final disc — Controller Config diagram lives exclusively in OPTIONS.SPR[34]):
 *   - SLUS_007.52 LoadImage @ 0x801B4668 and PsyQ GPU vtable[8]
 *     _LoadImage_worker (_ld_c) @ 0x801B5B9C (FRONT .SPR/.DAT loader
 *     @ 0x801A3110 and composite uploader @ 0x801A36D4) upload:
 *       1) PSXDATA/FRONT/STILLS/WARNING.PSX (512x512 headerless ABGR1555:
 *          NTSC 512x480 CRC 0xD789FE3D, raw/PAL 512x512 CRC 0x84EFCB47)
 *          (Non-prompt stills PIRACY.PSX 0xB6C2569C / SWITCH.PSX 0x50FB8AD2
 *          and 320x128 LOADING.PSX / MATCH.PSX are refused untouched.)
 *       2) PSXDATA/FRONT/<bank>.SPR + <bank>.DAT TIM chunks (verified across all
 *          8 banks; CHARAC, GENERIC, KLUDGE, MAINMENU, TITLE contain 0 PS1 button prompts):
 *          - OPTIONS.SPR[55..62] 4bpp 16x14 button icons @ (922..950, 332)
 *          - GENERAL.SPR[15,16,26,27,31] & OPTIONS.SPR[96] 4bpp prompt banners
 *          - VS.SPR[11] 8bpp "PRESS X TO JOIN" sub-rect (53x106, CRC 0x4EFF7509)
 *            uploaded via boot_upload_dat_composite @ 0x801A36D4 (table 0x801CAE94)
 *            to 4 composite pod destinations: (558,91), (670,91), (558,315), (670,315)
 *            (plus raw .DAT header rect (708,384))
 *          - OPTIONS.SPR[34] 8bpp Controller Config diagram (11 disjoint buttons,
 *            Full Uncensored CRC 0x4F9169FE @ (768, 256, 96, 192))
 *
 * Safety contract:
 *   - NEVER patches VRAM unless upload rect (x,y,w,h), active scene policy,
 *     AND exact IEEE CRC-32 of the source VRAM pixels ALL match.
 *   - Multi-region sprites (e.g. OPTIONS.SPR[34]) verify the full upload CRC
 *     once before patching any disjoint sub-rect, and preserve neighboring
 *     pixels in shared boundary halfwords bit-for-bit.
 *   - Handles out-of-order CLUT uploads (e.g. GENERAL.DAT chunk 18 CLUT
 *     arriving after GENERAL[15] chunk 16 & GENERAL[16] chunk 17) by
 *     re-quantizing resident sprites cleanly once their CLUT lands in VRAM.
 *   - Caches clean original sub-rect pixels + CLUTs on verified match so live
 *     prompt style (Xbox/Auto/PS/Nintendo/Keyboard/High Contrast) or binding
 *     remaps recompose VRAM live on the next VBlank without a guest re-upload,
 *     and only while live VRAM still matches our last-patched (or original) CRC.
 *   - Writes only through gr_vram_*, which tell the HD textures, so SW, GL,
 *     and Vulkan renderers remain coherent.
 * ========================================================================= */

#define TK_PLUGIN_ID_PROMPT_VRAM       "thrillkill.prompt-vram"
#define TK_CMD_PROMPT_VRAM_STATUS      "tk_prompts"

/* SLUS_007.52 LoadImage & FRONT/.SPR loader addresses (tk-us-19981013-uncensored) */
#define TK_SLUS_LOADIMAGE_PC           0x801B4668u
#define TK_SLUS_LOADIMAGE_WORKER_PC    0x801B5B9Cu /* PsyQ GPU vtable[8] _LoadImage_worker (_ld_c) */
#define TK_SLUS_FRONT_SPR_LOADER_PC    0x801A3110u

/* Verified IEEE CRC-32 digests of visible 512x480 NTSC & 512x512 raw/PAL WARNING still
 * (Note: STILLS/CONTROL.PSX does not exist on tk-us-19981013-uncensored.) */
#define TK_STILL_WARNING_VRAM_X        0
#define TK_STILL_WARNING_VRAM_Y        0
#define TK_STILL_WARNING_VRAM_W        512
#define TK_STILL_WARNING_VRAM_H        480
#define TK_STILL_WARNING_CRC32         0xD789FE3Du
#define TK_STILL_WARNING_RAW512_CRC32  0x84EFCB47u

/* Verified non-prompt 512x512 stills on tk-us-19981013-uncensored (must NEVER be patched) */
#define TK_STILL_PIRACY_CRC32          0xB6C2569Cu
#define TK_STILL_PIRACY_RAW512_CRC32   0xB763DFD2u
#define TK_STILL_SWITCH_CRC32          0x50FB8AD2u
#define TK_STILL_SWITCH_RAW512_CRC32   0x3B34A48Fu

/* Verified OPTIONS.SPR/.DAT 4bpp 16x14 (4x14 halfwords) button icon CRC-32s */
#define TK_OPT_SPR_L2_CRC32            0x3F83C09Cu
#define TK_OPT_SPR_R2_CRC32            0xCD8E64DBu
#define TK_OPT_SPR_L1_CRC32            0xE4AAE89Fu
#define TK_OPT_SPR_R1_CRC32            0x16A74CD8u
#define TK_OPT_SPR_TRIANGLE_CRC32      0x4432215Au
#define TK_OPT_SPR_CIRCLE_CRC32        0x9447F261u
#define TK_OPT_SPR_CROSS_CRC32         0x7866E3E4u
#define TK_OPT_SPR_SQUARE_CRC32        0x7653B460u

/* Verified GENERAL.SPR, OPTIONS.SPR & VS.SPR banner / diagram upload CRC-32s */
#define TK_GEN_SPR_BACK_CRC32          0x52115AE7u
#define TK_GEN_SPR_CONFIRM_CRC32       0x9F066402u
#define TK_GEN_SPR_CONTINUE_CRC32      0x02770C06u
#define TK_GEN_SPR_JOIN_CRC32          0x48F89A01u
#define TK_GEN_SPR_START_GAME_CRC32    0x40AD4E9Du
#define TK_OPT_SPR_EDIT_CRC32          0x39C24CCBu
#define TK_VS_SPR_PRESS_JOIN_CRC32     0x4EFF7509u
#define TK_OPT_SPR_DIAGRAM_CRC32       0x4F9169FEu

#define TK_VRAM_PROMPT_MAX_SPRITE_RULES 64u
#define TK_VRAM_PROMPT_MAX_CALLOUTS     16u
#define TK_VRAM_SCENE_MASK_ANY          0xFFFFFFFFu
#define TK_VRAM_SCENE_BIT(scene_id)     (1u << (unsigned)(scene_id))

typedef enum TkVramPromptPatchStatus {
    TK_VRAM_PATCH_NONE                  = 0,
    TK_VRAM_PATCH_APPLIED               = 1,
    TK_VRAM_PATCH_REFUSED_RECT          = 2,
    TK_VRAM_PATCH_REFUSED_SCENE         = 3,
    TK_VRAM_PATCH_REFUSED_HASH_MISMATCH = 4,
    TK_VRAM_PATCH_REFUSED_DISABLED      = 5
} TkVramPromptPatchStatus;

typedef enum TkVramSpriteFormat {
    TK_VRAM_FMT_4BPP_CLUT    = 0, /* 4 pixels per 16-bit VRAM halfword, 16-entry CLUT  */
    TK_VRAM_FMT_8BPP_CLUT    = 1, /* 2 pixels per 16-bit VRAM halfword, 256-entry CLUT */
    TK_VRAM_FMT_16BPP_DIRECT = 2  /* 1 pixel  per 16-bit VRAM halfword (ABGR1555)      */
} TkVramSpriteFormat;

/* Describes one hash-guarded FRONT/<bank>.SPR TIM prompt icon or sub-rect in VRAM. */
typedef struct TkVramSpritePromptRule {
    const char        *name;
    int                vram_x;             /* Full sprite upload VRAM halfword X */
    int                vram_y;             /* Full sprite upload VRAM row Y      */
    int                vram_w;             /* Full sprite width in halfwords     */
    int                vram_h;             /* Full sprite height in rows         */
    TkVramSpriteFormat format;
    int                clut_x;             /* CLUT VRAM X (4bpp/8bpp only)       */
    int                clut_y;             /* CLUT VRAM Y (4bpp/8bpp only)       */
    bool               dedicated_clut;     /* true => safe to recolor 4bpp CLUT entries 2..15 */
    uint32_t           expected_crc32;     /* IEEE CRC-32 of full uploaded halfwords */
    uint16_t           psx_bit;            /* Logical PS1 button bit/mask (TK_PSX_*) */
    uint32_t           prompt_flags;       /* TK_PROMPT_FLAG_* */
    uint32_t           allowed_scenes;     /* Bitmask of TK_VRAM_SCENE_BIT(...) */
    int                sub_x;              /* Target pixel X inside sprite (0 = full sprite) */
    int                sub_y;              /* Target pixel Y inside sprite (0 = full sprite) */
    int                sub_w;              /* Target pixel W inside sprite (0 = full sprite) */
    int                sub_h;              /* Target pixel H inside sprite (0 = full sprite) */
    uint8_t            transparent_idx;    /* Background/clear CLUT index (15=banners, 1=OPT icons, 0=8bpp) */
    bool               preserve_border_bg; /* true => inpaint opaque sub-rect from local border */
} TkVramSpritePromptRule;

/* Describes one button callout region inside a direct-color 16-bit still. */
typedef struct TkVramStillCallout {
    const char         *label;
    int                 x;
    int                 y;
    int                 w;
    int                 h;
    int                 glyph_px;
    int                 spacing_px;
    uint16_t            psx_mask;
    TkPromptCombineMode combine;
    uint32_t            prompt_flags;
    TkBgReconMode       bg_mode;
    int                 elliptical_mask;
    int                 feather_px;
} TkVramStillCallout;

typedef struct TkPromptVramStats {
    bool                    initialized;
    bool                    enabled;
    bool                    overrides_installed;
    TkSceneId               active_scene;
    TkPromptStylePref       style_pref;
    TkPromptAtlasSet             effective_set;
    TkPromptAtlasSet             player_set[4];     /* for the windows of the versus page */
    uint64_t                uploads_inspected;
    uint64_t                warning_patches;
    uint64_t                sprite_patches;
    uint64_t                clut_deferred_refreshes;
    uint64_t                live_refreshes;
    uint64_t                refused_hash_mismatch;
    uint64_t                refused_scene_mismatch;
    uint64_t                refused_rect_mismatch;
    uint64_t                refused_stale_live_vram;
    TkVramPromptPatchStatus last_status;
    uint32_t                last_upload_crc32;
    char                    last_warning_text[64];
} TkPromptVramStats;

/* Lifecycle & hook installation */
bool tk_prompt_vram_init(void);
void tk_prompt_vram_reset(void);
bool tk_prompt_vram_install_overrides(void);

/* Configuration (live-updates resident VRAM prompts on next VBlank or refresh) */
void tk_prompt_vram_set_active_scene(TkSceneId scene);
TkSceneId tk_prompt_vram_get_active_scene(void);
void tk_prompt_vram_set_style(TkPromptStylePref pref);
TkPromptStylePref tk_prompt_vram_get_style(void);
void tk_prompt_vram_set_seat_bindings(const TkPromptSeatBindings *bindings);
/* Player 0..3 of the versus page: PRESS (A) TO JOIN in his window shows his button. Until this is
 * called for a player his window follows the seat above, as every other sprite does. */
void tk_prompt_vram_set_player_bindings(int player, const TkPromptSeatBindings *bindings);
void tk_prompt_vram_set_high_contrast(bool enabled);

/* Optional custom sprite rule registration (e.g., additional FRONT/<bank>.SPR or tests) */
bool tk_prompt_vram_register_sprite_rule(const TkVramSpritePromptRule *rule);
size_t tk_prompt_vram_sprite_rule_count(void);

/* Override expected still CRC (primarily for synthetic unit-test fixtures; pass 0 to restore real disc CRC) */
void tk_prompt_vram_set_test_still_crc(TkSceneId still_scene, uint32_t override_crc32);

/* Core VRAM upload completion hook (matches text_xlate_vram_upload signature & contract) */
TkVramPromptPatchStatus tk_prompt_vram_on_upload(int x, int y, int w, int h);

/* Our own way back from PLEASE SWITCH THE POWER OFF: its button and BACK under the words. Called every
 * frame while that picture is up; draws only when something changed. */
void tk_prompt_vram_show_back(void);

/* Re-apply all currently resident verified VRAM slots after style/binding change */
uint32_t tk_prompt_vram_refresh_live(void);

/* VBlank lifecycle hook */
void tk_prompt_vram_on_vblank(void);

/* Diagnostics & status */
void tk_prompt_vram_get_stats(TkPromptVramStats *out);
bool tk_prompt_vram_format_status_json(char *buf, size_t buf_cap, size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* TK_PROMPT_VRAM_PLUGIN_H */
