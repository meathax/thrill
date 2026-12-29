#include "tk_prompt_vram_plugin.h"
#include "../title/tk_pc_save.h"
#include "../title/tk_match_profile.h"

#include "cpu_state.h"
#include "crc32.h"
#include "func_override.h"
#include "gpu.h"
#include "gpu_hd_textures.h"
#include "gpu_render.h"
#include "mod_plugins.h"
#include "psx_memory.h"
#include "text_xlate.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif

#ifdef _WIN32
static INIT_ONCE g_pv_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_pv_cs;
static BOOL CALLBACK pv_init_cs_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    InitializeCriticalSection(&g_pv_cs);
    return TRUE;
}
static void pv_lock(void) {
    InitOnceExecuteOnce(&g_pv_lock_once, pv_init_cs_cb, NULL, NULL);
    EnterCriticalSection(&g_pv_cs);
}
static void pv_unlock(void) {
    LeaveCriticalSection(&g_pv_cs);
}
#else
static pthread_once_t g_pv_lock_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_pv_mtx;
static void pv_init_mtx_cb(void) {
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_pv_mtx, &attr);
    pthread_mutexattr_destroy(&attr);
}
static void pv_lock(void) {
    pthread_once(&g_pv_lock_once, pv_init_mtx_cb);
    pthread_mutex_lock(&g_pv_mtx);
}
static void pv_unlock(void) {
    pthread_mutex_unlock(&g_pv_mtx);
}
#endif

/* The front end's pages are 512x480 texels shown 4:3: a texel is a quarter wider than high. */
#define TK_MENU_TEXEL_ASPECT 1.25f

/* =========================================================================
 * Verified SLUS_007.52 LoadImage (0x801B4668) & PsyQ GPU vtable[8]
 * _LoadImage_worker / _ld_c (0x801B5B9C) guard words
 * ========================================================================= */
static const uint32_t k_guard_slus_loadimage[4] = {
    0x27BDFFE0u, 0xAFB00010u, 0x00808021u, 0xAFB10014u
};

static const uint32_t k_guard_slus_loadimage_worker[4] = {
    0x27BDFFD0u, 0xAFB10014u, 0x00808821u, 0xAFB20018u
};

/* =========================================================================
 * Verified real-disc callout recipes for WARNING.PSX (tk-us-19981013-uncensored)
 * Coordinates are in NTSC 512x480 space; PAL/raw 512x512 automatically applies
 * a +16 row offset. (STILLS/CONTROL.PSX does not exist on this final disc.)
 * ========================================================================= */

static const TkVramStillCallout k_warning_callouts[2] = {
    {
        /* Simultaneous chord: Cross (61,393) + Square (96,393), mask (59,391,54,19) */
        "WARNING_ACCEPT_CHORD",
        59, 391, 54, 19,
        17, 2,
        TK_PSX_MASK_WARNING_CHORD,
        TK_PROMPT_COMBINE_CHORD,
        TK_PROMPT_FLAG_RAW_SIO_BITS,
        TK_BG_RECON_SOLID,
        0, 0
    },
    {
        /* Decline Circle: (96,421,15,15), 2px padded mask (94,419,19,19) */
        "WARNING_DECLINE",
        94, 419, 19, 19,
        17, 1,
        TK_PSX_BIT_CIRCLE,
        TK_PROMPT_COMBINE_SINGLE,
        TK_PROMPT_FLAG_RAW_SIO_BITS,
        TK_BG_RECON_SOLID,
        0, 0
    }
};

/* =========================================================================
 * Verified FRONT/<bank>.SPR rules directly from Full Uncensored disc/game.cue
 * (all 8 banks audited; CHARAC, GENERIC, KLUDGE, MAINMENU, TITLE have 0 PS1
 * button prompt glyphs):
 *   - 8  OPTIONS.SPR[55..62] 4bpp 16x14 button icons @ (922..950, 332)
 *   - 5  GENERAL.SPR[15,16,26,27,31] 4bpp transparent prompt banner sub-rects
 *   - 1  OPTIONS.SPR[96] 4bpp "X EDIT" transparent banner sub-rect @ (1003,365)
 *   - 5  VS.SPR[11] 8bpp "PRESS X TO JOIN" sub-rects: 4 live composite pods
 *        @ (558,91), (670,91), (558,315), (670,315) + raw header rect (708,384)
 *   - 11 OPTIONS.SPR[34] 8bpp Controller Config diagram callouts (disjoint halfwords,
 *        Full Uncensored CRC 0x4F9169FE @ (768,256,96,192))
 * ========================================================================= */
static const TkVramSpritePromptRule k_builtin_sprite_rules[30] = {
    /* OPTIONS.SPR[55..62]: full 4bpp 16x14 button icons (idx 1 = opaque dark bg) */
    { "OPTIONS.SPR[55]:L2",         922, 332,  4,  14, TK_VRAM_FMT_4BPP_CLUT, 816, 493, false, TK_OPT_SPR_L2_CRC32,         TK_PSX_BIT_L2,        TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY,   0,   0,  16, 14, 1u, false },
    { "OPTIONS.SPR[56]:R2",         926, 332,  4,  14, TK_VRAM_FMT_4BPP_CLUT, 816, 493, false, TK_OPT_SPR_R2_CRC32,         TK_PSX_BIT_R2,        TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY,   0,   0,  16, 14, 1u, false },
    { "OPTIONS.SPR[57]:L1",         930, 332,  4,  14, TK_VRAM_FMT_4BPP_CLUT, 816, 493, false, TK_OPT_SPR_L1_CRC32,         TK_PSX_BIT_L1,        TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY,   0,   0,  16, 14, 1u, false },
    { "OPTIONS.SPR[58]:R1",         934, 332,  4,  14, TK_VRAM_FMT_4BPP_CLUT, 816, 493, false, TK_OPT_SPR_R1_CRC32,         TK_PSX_BIT_R1,        TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY,   0,   0,  16, 14, 1u, false },
    { "OPTIONS.SPR[59]:TRIANGLE",   938, 332,  4,  14, TK_VRAM_FMT_4BPP_CLUT, 832, 493, true,  TK_OPT_SPR_TRIANGLE_CRC32,   TK_PSX_BIT_TRIANGLE,  TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY,   0,   0,  16, 14, 1u, false },
    { "OPTIONS.SPR[60]:CIRCLE",     942, 332,  4,  14, TK_VRAM_FMT_4BPP_CLUT, 848, 493, true,  TK_OPT_SPR_CIRCLE_CRC32,     TK_PSX_BIT_CIRCLE,    TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY,   0,   0,  16, 14, 1u, false },
    { "OPTIONS.SPR[61]:CROSS",      946, 332,  4,  14, TK_VRAM_FMT_4BPP_CLUT, 864, 493, true,  TK_OPT_SPR_CROSS_CRC32,      TK_PSX_BIT_CROSS,     TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY,   0,   0,  16, 14, 1u, false },
    { "OPTIONS.SPR[62]:SQUARE",     950, 332,  4,  14, TK_VRAM_FMT_4BPP_CLUT, 880, 493, true,  TK_OPT_SPR_SQUARE_CRC32,     TK_PSX_BIT_SQUARE,    TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY,   0,   0,  16, 14, 1u, false },

    /* GENERAL.SPR & OPTIONS.SPR[96]: 4bpp transparent prompt banners (pal[0]=0xFFFF white, idx 15=transparent/bg).
     * Every slot ends four texels before its word: that is where the button ends (tk_place_glyph). */
    { "GENERAL.SPR[15]:BACK",       878, 196, 18,  12, TK_VRAM_FMT_4BPP_CLUT, 800, 481, false, TK_GEN_SPR_BACK_CRC32,       TK_PSX_BIT_CIRCLE,    TK_PROMPT_FLAG_RAW_SIO_BITS,      TK_VRAM_SCENE_MASK_ANY,   1,   0,  21, 12, 15u, false },
    { "GENERAL.SPR[16]:CONFIRM",    936, 198, 23,  12, TK_VRAM_FMT_4BPP_CLUT, 800, 481, false, TK_GEN_SPR_CONFIRM_CRC32,    TK_PSX_BIT_CROSS,     TK_PROMPT_FLAG_RAW_SIO_BITS,      TK_VRAM_SCENE_MASK_ANY,   1,   0,  14, 12, 15u, false },
    { "GENERAL.SPR[26]:CONTINUE",   928, 242, 25,  12, TK_VRAM_FMT_4BPP_CLUT, 800, 481, false, TK_GEN_SPR_CONTINUE_CRC32,   TK_PSX_BIT_CROSS,     TK_PROMPT_FLAG_RAW_SIO_BITS,      TK_VRAM_SCENE_MASK_ANY,   1,   0,  14, 12, 15u, false },
    { "GENERAL.SPR[27]:JOIN",       818, 176, 14,  12, TK_VRAM_FMT_4BPP_CLUT, 816, 481, false, TK_GEN_SPR_JOIN_CRC32,       TK_PSX_BIT_CROSS,     TK_PROMPT_FLAG_RAW_SIO_BITS,      TK_VRAM_SCENE_MASK_ANY,   0,   0,  16, 12, 15u, false },
    { "GENERAL.SPR[31]:START_GAME", 867, 226, 27,  12, TK_VRAM_FMT_4BPP_CLUT, 800, 481, false, TK_GEN_SPR_START_GAME_CRC32, TK_PSX_BIT_CROSS,     TK_PROMPT_FLAG_RAW_SIO_BITS,      TK_VRAM_SCENE_MASK_ANY,   0,   0,  14, 12, 15u, false },
    { "OPTIONS.SPR[96]:EDIT",      1003, 365, 14,  12, TK_VRAM_FMT_4BPP_CLUT, 928, 493, false, TK_OPT_SPR_EDIT_CRC32,       TK_PSX_BIT_CROSS,     TK_PROMPT_FLAG_RAW_SIO_BITS,      TK_VRAM_SCENE_MASK_ANY,   1,   0,  14, 12, 15u, false },

    /* VS.SPR[11]: 8bpp "PRESS X TO JOIN" — 4 live composite pods from boot_upload_dat_composite
     * @ 0x801A36D4 (table 0x801CAE94), plus raw .DAT header rect (708,384) */
    { "VS.SPR[11]:PRESS_JOIN_P1",   558,  91, 53, 106, TK_VRAM_FMT_8BPP_CLUT, 768, 511, false, TK_VS_SPR_PRESS_JOIN_CRC32,  TK_PSX_BIT_CROSS,     TK_PROMPT_FLAG_RAW_SIO_BITS,      TK_VRAM_SCENE_MASK_ANY,  48,  46,  13, 14, 0u, true  },
    { "VS.SPR[11]:PRESS_JOIN_P2",   670,  91, 53, 106, TK_VRAM_FMT_8BPP_CLUT, 768, 511, false, TK_VS_SPR_PRESS_JOIN_CRC32,  TK_PSX_BIT_CROSS,     TK_PROMPT_FLAG_RAW_SIO_BITS,      TK_VRAM_SCENE_MASK_ANY,  48,  46,  13, 14, 0u, true  },
    { "VS.SPR[11]:PRESS_JOIN_P3",   558, 315, 53, 106, TK_VRAM_FMT_8BPP_CLUT, 768, 511, false, TK_VS_SPR_PRESS_JOIN_CRC32,  TK_PSX_BIT_CROSS,     TK_PROMPT_FLAG_RAW_SIO_BITS,      TK_VRAM_SCENE_MASK_ANY,  48,  46,  13, 14, 0u, true  },
    { "VS.SPR[11]:PRESS_JOIN_P4",   670, 315, 53, 106, TK_VRAM_FMT_8BPP_CLUT, 768, 511, false, TK_VS_SPR_PRESS_JOIN_CRC32,  TK_PSX_BIT_CROSS,     TK_PROMPT_FLAG_RAW_SIO_BITS,      TK_VRAM_SCENE_MASK_ANY,  48,  46,  13, 14, 0u, true  },
    { "VS.SPR[11]:PRESS_JOIN_RAW",  708, 384, 53, 106, TK_VRAM_FMT_8BPP_CLUT, 768, 511, false, TK_VS_SPR_PRESS_JOIN_CRC32,  TK_PSX_BIT_CROSS,     TK_PROMPT_FLAG_RAW_SIO_BITS,      TK_VRAM_SCENE_MASK_ANY,  48,  46,  13, 14, 0u, true  },

    /* OPTIONS.SPR[34]: 8bpp 192x192 Controller Config diagram (11 halfword-disjoint sub-rects: its drawn buttons) */
    { "OPTIONS.SPR[34]:TRIANGLE",   768, 256, 96, 192, TK_VRAM_FMT_8BPP_CLUT, 768, 492, false, TK_OPT_SPR_DIAGRAM_CRC32,    TK_PSX_BIT_TRIANGLE,  TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY, 138, 103,  16, 16, 0u, true  },
    { "OPTIONS.SPR[34]:SQUARE",     768, 256, 96, 192, TK_VRAM_FMT_8BPP_CLUT, 768, 492, false, TK_OPT_SPR_DIAGRAM_CRC32,    TK_PSX_BIT_SQUARE,    TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY, 122, 117,  16, 16, 0u, true  },
    { "OPTIONS.SPR[34]:CIRCLE",     768, 256, 96, 192, TK_VRAM_FMT_8BPP_CLUT, 768, 492, false, TK_OPT_SPR_DIAGRAM_CRC32,    TK_PSX_BIT_CIRCLE,    TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY, 154, 117,  16, 16, 0u, true  },
    { "OPTIONS.SPR[34]:CROSS",      768, 256, 96, 192, TK_VRAM_FMT_8BPP_CLUT, 768, 492, false, TK_OPT_SPR_DIAGRAM_CRC32,    TK_PSX_BIT_CROSS,     TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY, 138, 131,  16, 16, 0u, true  },
    { "OPTIONS.SPR[34]:L2",         768, 256, 96, 192, TK_VRAM_FMT_8BPP_CLUT, 768, 492, false, TK_OPT_SPR_DIAGRAM_CRC32,    TK_PSX_BIT_L2,        TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY,  32,  32,  22, 13, 0u, true  },
    { "OPTIONS.SPR[34]:L1",         768, 256, 96, 192, TK_VRAM_FMT_8BPP_CLUT, 768, 492, false, TK_OPT_SPR_DIAGRAM_CRC32,    TK_PSX_BIT_L1,        TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY,  32,  52,  22, 13, 0u, true  },
    { "OPTIONS.SPR[34]:R2",         768, 256, 96, 192, TK_VRAM_FMT_8BPP_CLUT, 768, 492, false, TK_OPT_SPR_DIAGRAM_CRC32,    TK_PSX_BIT_R2,        TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY, 136,  32,  22, 13, 0u, true  },
    { "OPTIONS.SPR[34]:R1",         768, 256, 96, 192, TK_VRAM_FMT_8BPP_CLUT, 768, 492, false, TK_OPT_SPR_DIAGRAM_CRC32,    TK_PSX_BIT_R1,        TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY, 136,  52,  22, 13, 0u, true  },
    { "OPTIONS.SPR[34]:DPAD",       768, 256, 96, 192, TK_VRAM_FMT_8BPP_CLUT, 768, 492, false, TK_OPT_SPR_DIAGRAM_CRC32,    TK_PSX_MASK_DPAD_ALL, TK_PROMPT_FLAG_COMPACT_COMPOUNDS, TK_VRAM_SCENE_MASK_ANY,  26, 108,  36, 34, 0u, true  },
    { "OPTIONS.SPR[34]:SELECT",     768, 256, 96, 192, TK_VRAM_FMT_8BPP_CLUT, 768, 492, false, TK_OPT_SPR_DIAGRAM_CRC32,    TK_PSX_BIT_SELECT,    TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY,  76, 131,  14, 10, 0u, true  },
    { "OPTIONS.SPR[34]:START",      768, 256, 96, 192, TK_VRAM_FMT_8BPP_CLUT, 768, 492, false, TK_OPT_SPR_DIAGRAM_CRC32,    TK_PSX_BIT_START,     TK_PROMPT_FLAG_NONE,              TK_VRAM_SCENE_MASK_ANY,  98, 131,  14, 10, 0u, true  }
};

/* =========================================================================
 * Residency caches for live binding / prompt-style updates
 * ========================================================================= */

#define TK_CALLOUT_MAX_BACKUP_PIXELS (64 * 56) /* 3584 halfwords (fits 48x48 D-pad + 2px pad) */
#define TK_SPRITE_MAX_BACKUP_WORDS   1024u     /* fits sub-rects up to 64x32 8bpp */
#define TK_SPRITE_MAX_SUB_DIM        64

typedef struct TkStillCalloutBackup {
    int      x, y, w, h;
    uint16_t orig_pixels[TK_CALLOUT_MAX_BACKUP_PIXELS];
    uint32_t last_patched_crc;
} TkStillCalloutBackup;

typedef struct TkStillResidency {
    bool                 resident;
    int                  y_offset; /* 0 for NTSC 512x480, +16 for PAL/raw 512x512 */
    uint32_t             orig_full_crc;
    size_t               callout_count;
    TkStillCalloutBackup callouts[TK_VRAM_PROMPT_MAX_CALLOUTS];
} TkStillResidency;

typedef struct TkSpriteSlotState {
    TkVramSpritePromptRule rule;
    char                   name_copy[64];
    bool                   resident;
    /* Aligned VRAM halfword rect covering the rule's target sub-rect */
    int                    sub_vram_x;
    int                    sub_vram_y;
    int                    sub_vram_w;
    int                    sub_vram_h;
    int                    eff_sub_x;
    int                    eff_sub_y;
    int                    eff_sub_w;
    int                    eff_sub_h;
    uint16_t               orig_sub_words[TK_SPRITE_MAX_BACKUP_WORDS];
    uint32_t               orig_sub_crc;
    uint16_t               orig_clut16[16];
    bool                   has_orig_clut16;
    uint16_t               last_patched_clut16[16];
    bool                   has_patched_clut16;
    uint32_t               last_patched_crc;
    uint32_t               hd_palette;          /* the key of its picture in the HD pack */
    bool                   hd_missing;          /* it was not there, or not yet decoded */
} TkSpriteSlotState;

#define TK_SAVE_LABEL_SLOT_COUNT     2u
#define TK_SAVE_LABEL_VRAM_W         33   /* 132 px @ 4bpp */
#define TK_SAVE_LABEL_VRAM_H         13   /* 13 px tall    */
#define TK_SAVE_LABEL_WORDS          (TK_SAVE_LABEL_VRAM_W * TK_SAVE_LABEL_VRAM_H)
#define TK_SAVE_LABEL_CRC32          0x5CD29907u /* Verified OPTIONS.SPR[4] & KLUDGE.SPR[18] "MEMORY CARD" */

typedef struct TkSaveLabelSlot {
    int      vram_x;
    int      vram_y;
    bool     resident;
    bool     patched_active;
    uint16_t orig_words[TK_SAVE_LABEL_WORDS];
    uint32_t orig_crc;
    uint32_t last_patched_crc;
} TkSaveLabelSlot;

typedef struct TkPromptVramState {
    bool                 initialized;
    bool                 enabled;
    bool                 overrides_installed;
    bool                 dirty_reapply;
    unsigned             hd_wait;               /* VBlanks left to take up a picture that is decoded late */
    bool                 high_contrast_override;

    TkSceneId            active_scene;
    TkPromptStylePref    style_pref;
    TkPromptSeatBindings seat;
    TkPromptSeatBindings player[4];             /* for the four windows of the versus page */
    bool                 has_player[4];
    TkGuestControlMap    guest_map;
    TkPromptAtlas        atlas;

    /* Optional test-only still CRC override (0 = use real disc WARNING.PSX CRC) */
    uint32_t             warning_crc_override;

    TkStillResidency     warning_res;
    int                  back_glyph;            /* on the picture after the warning; 0 = not drawn, else id + 1 */

    size_t               sprite_rule_count;
    TkSpriteSlotState    sprites[TK_VRAM_PROMPT_MAX_SPRITE_RULES];

    /* CRC-guarded "MEMORY CARD" -> "SAVE / LOAD" metallic label slots
     * (kept outside sprites[] so tk_prompt_vram_sprite_rule_count() stays 30). */
    TkSaveLabelSlot      save_labels[TK_SAVE_LABEL_SLOT_COUNT];

    TkPromptVramStats    stats;
} TkPromptVramState;

static TkPromptVramState g_pv;

/* =========================================================================
 * Low-level VRAM CRC-32, pixel conversion & CLUT quantization helpers
 * ========================================================================= */

static uint32_t tk_words_crc32(const uint16_t *words, size_t count) {
    if (!words || count == 0u) {
        return 0u;
    }
    uint32_t crc = 0xFFFFFFFFu;
    uint8_t buf[512];
    size_t pos = 0u;
    while (pos < count) {
        size_t chunk = count - pos;
        if (chunk > 256u) {
            chunk = 256u;
        }
        for (size_t i = 0u; i < chunk; ++i) {
            buf[i * 2u + 0u] = (uint8_t)(words[pos + i] & 0xFFu);
            buf[i * 2u + 1u] = (uint8_t)((words[pos + i] >> 8) & 0xFFu);
        }
        crc = crc32_update(crc, buf, chunk * 2u);
        pos += chunk;
    }
    return crc ^ 0xFFFFFFFFu;
}

static uint32_t tk_vram_rect_crc32(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) {
        return 0u;
    }
    uint32_t crc = 0xFFFFFFFFu;
    uint8_t row_bytes[2048]; /* max 1024 halfwords per row */
    const int clamped_w = (w > 1024) ? 1024 : w;
    const int clamped_h = (h > 512) ? 512 : h;
    for (int row = 0; row < clamped_h; ++row) {
        const int vy = (y + row) & 511;
        for (int col = 0; col < clamped_w; ++col) {
            const uint16_t word = gr_vram_read((x + col) & 1023, vy);
            row_bytes[col * 2 + 0] = (uint8_t)(word & 0xFFu);
            row_bytes[col * 2 + 1] = (uint8_t)((word >> 8) & 0xFFu);
        }
        crc = crc32_update(crc, row_bytes, (size_t)clamped_w * 2u);
    }
    return crc ^ 0xFFFFFFFFu;
}

static uint16_t tk_rgb_to_abgr1555(uint8_t r, uint8_t g, uint8_t b, int stp) {
    const uint16_t r5 = (uint16_t)((r + 4u) >> 3);
    const uint16_t g5 = (uint16_t)((g + 4u) >> 3);
    const uint16_t b5 = (uint16_t)((b + 4u) >> 3);
    const uint16_t c_r = (r5 > 31u) ? 31u : r5;
    const uint16_t c_g = (g5 > 31u) ? 31u : g5;
    const uint16_t c_b = (b5 > 31u) ? 31u : b5;
    return (uint16_t)(c_r | (c_g << 5) | (c_b << 10) | (stp ? 0x8000u : 0u));
}

static void tk_abgr1555_to_rgb(uint16_t px, uint8_t *r, uint8_t *g, uint8_t *b) {
    *r = (uint8_t)(((px & 0x1Fu) * 255u) / 31u);
    *g = (uint8_t)((((px >> 5) & 0x1Fu) * 255u) / 31u);
    *b = (uint8_t)((((px >> 10) & 0x1Fu) * 255u) / 31u);
}

static TkPromptStylePref tk_effective_style_pref(void) {
    if (g_pv.high_contrast_override && g_pv.style_pref != TK_PROMPT_STYLE_KEYBOARD) {
        return TK_PROMPT_STYLE_HIGH_CONTRAST;
    }
    return g_pv.style_pref;
}

static bool tk_scene_allows(uint32_t allowed_mask) {
    if (allowed_mask == TK_VRAM_SCENE_MASK_ANY) {
        return true;
    }
    if (g_pv.active_scene == TK_SCENE_UNKNOWN) {
        return true;
    }
    if ((unsigned)g_pv.active_scene >= 32u) {
        return false;
    }
    return (allowed_mask & TK_VRAM_SCENE_BIT(g_pv.active_scene)) != 0u;
}

static void tk_vram_copy_out(int x, int y, int w, int h, uint16_t *dst) {
    for (int row = 0; row < h; ++row) {
        for (int col = 0; col < w; ++col) {
            dst[(size_t)row * (size_t)w + (size_t)col] =
                gr_vram_read((x + col) & 1023, (y + row) & 511);
        }
    }
}

static void tk_vram_copy_in(int x, int y, int w, int h, const uint16_t *src) {
    for (int row = 0; row < h; ++row) {
        for (int col = 0; col < w; ++col) {
            gr_vram_write((x + col) & 1023, (y + row) & 511,
                          src[(size_t)row * (size_t)w + (size_t)col]);
        }
    }
    /* Each write queues its own note for the HD textures, which belong to the render thread: never touch them from
     * here. The read waits for those notes, so a picture registered next is not dropped by a late one. */
    (void)gr_vram_read(x & 1023, y & 511);
}

static uint8_t tk_nearest_clut_index(const uint16_t *clut,
                                     int clut_len,
                                     int min_idx,
                                     int skip_idx,
                                     bool skip_transparent_zero,
                                     uint8_t r, uint8_t g, uint8_t b) {
    uint8_t fallback = (uint8_t)((min_idx >= 0 && min_idx < clut_len) ? min_idx : 0);
    if ((int)fallback == skip_idx && clut_len > 1) {
        fallback = (uint8_t)((min_idx + 1 < clut_len) ? (min_idx + 1) : 0);
    }
    uint8_t best = fallback;
    int best_dist = 0x7FFFFFFF;
    for (int i = min_idx; i < clut_len; ++i) {
        if (i == skip_idx) {
            continue;
        }
        if (skip_transparent_zero && clut[i] == 0x0000u) {
            continue;
        }
        uint8_t cr = 0u, cg = 0u, cb = 0u;
        tk_abgr1555_to_rgb(clut[i], &cr, &cg, &cb);
        const int dr = (int)r - (int)cr;
        const int dg = (int)g - (int)cg;
        const int db = (int)b - (int)cb;
        const int dist = dr * dr + dg * dg + db * db;
        if (dist < best_dist) {
            best_dist = dist;
            best = (uint8_t)i;
        }
    }
    return best;
}

/* Compute aligned VRAM halfword bounds for a sprite rule's sub-rect. */
static bool tk_sprite_compute_sub_bounds(const TkVramSpritePromptRule *r,
                                         int *out_sub_x, int *out_sub_y,
                                         int *out_sub_w, int *out_sub_h,
                                         int *out_vx, int *out_vy,
                                         int *out_vw, int *out_vh) {
    if (!r || r->vram_w <= 0 || r->vram_h <= 0) {
        return false;
    }
    const int px_per_word = (r->format == TK_VRAM_FMT_4BPP_CLUT) ? 4
                          : (r->format == TK_VRAM_FMT_8BPP_CLUT) ? 2 : 1;
    const int full_px_w = r->vram_w * px_per_word;
    const int full_px_h = r->vram_h;

    int sx = (r->sub_w > 0 && r->sub_h > 0) ? r->sub_x : 0;
    int sy = (r->sub_w > 0 && r->sub_h > 0) ? r->sub_y : 0;
    int sw = (r->sub_w > 0 && r->sub_h > 0) ? r->sub_w : full_px_w;
    int sh = (r->sub_w > 0 && r->sub_h > 0) ? r->sub_h : full_px_h;

    if (sx < 0) { sw += sx; sx = 0; }
    if (sy < 0) { sh += sy; sy = 0; }
    if (sx + sw > full_px_w) { sw = full_px_w - sx; }
    if (sy + sh > full_px_h) { sh = full_px_h - sy; }
    if (sw <= 0 || sh <= 0 || sw > TK_SPRITE_MAX_SUB_DIM || sh > TK_SPRITE_MAX_SUB_DIM) {
        return false;
    }

    const int word_x0 = sx / px_per_word;
    const int word_x1 = (sx + sw + px_per_word - 1) / px_per_word;
    const int vw = word_x1 - word_x0;
    const int vh = sh;
    if (vw <= 0 || vh <= 0 || (size_t)vw * (size_t)vh > TK_SPRITE_MAX_BACKUP_WORDS) {
        return false;
    }

    if (out_sub_x) *out_sub_x = sx;
    if (out_sub_y) *out_sub_y = sy;
    if (out_sub_w) *out_sub_w = sw;
    if (out_sub_h) *out_sub_h = sh;
    if (out_vx) *out_vx = r->vram_x + word_x0;
    if (out_vy) *out_vy = r->vram_y + sy;
    if (out_vw) *out_vw = vw;
    if (out_vh) *out_vh = vh;
    return true;
}

typedef struct TkGlyphPlace { int x, y, w, h; } TkGlyphPlace;

/* Where the cell of a glyph goes in a slot of w x h pixels that are shown `aspect` times as wide as high:
 * in the middle, as high as the slot. In a footer the button itself takes the full height, without the
 * margin of its cell, and ends where the slot ends, so that every word is equally far from its button. */
static TkGlyphPlace tk_place_glyph(TkPromptGlyphId gid, int x, int y, int w, int h, float aspect, bool footer) {
    float box[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
    if (footer && !tk_prompt_glyph_box(&g_pv.atlas, gid, box)) footer = false;
    float wide = tk_prompt_glyph_aspect(gid);                           /* shown, in heights of the cell */
    const float left = box[0] * wide, right = (1.0f - box[2]) * wide;
    float high = (float)h / (box[3] - box[1]);
    const float room = (float)w * aspect / high + left + right;
    if (wide > room) wide = room > 1.0f ? room : 1.0f;                  /* a long name moves together first */
    if (wide > room) high = (float)w * aspect / (wide - left - right);
    const float cell_w = high * wide / aspect;
    const float at_x = footer ? (float)w - high * (wide - right) / aspect : 0.5f * ((float)w - cell_w);
    const float at_y = 0.5f * ((float)h - (box[1] + box[3]) * high);
    TkGlyphPlace p;
    p.w = (int)(cell_w + 0.5f);
    p.h = (int)(high + 0.5f);
    p.x = x + (int)floorf(at_x + 0.5f);
    p.y = y + (int)floorf(at_y + 0.5f);
    return p;
}

/* =========================================================================
 * Direct-color 16-bit Still Patching (WARNING.PSX)
 * ========================================================================= */

/* The same prompts for the HD picture, which has room for larger ones: VRAM rectangles that cover the
 * patched ones, `button` rows high, ending at the same column and level with the words beside them. */
#define TK_STILL_HD_SCALE  6
#define TK_STILL_HD_BUTTON 22
static const struct { int x, y, w, h; } k_warning_hd[2] = { { 30, 389, 84, 25 }, { 30, 416, 84, 26 } };

/* How wide the visible button is, in pixels, when it is `high` pixels high. */
static float tk_button_width(TkPromptGlyphId gid, float high) {
    float box[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
    (void)tk_prompt_glyph_box(&g_pv.atlas, gid, box);
    return high * (box[2] - box[0]) * tk_prompt_glyph_aspect(gid) / (box[3] - box[1]) / TK_MENU_TEXEL_ASPECT;
}

static void tk_grey_box(TkRgbaSurface *s, float cx, float cy, float w, float h) {
    for (int y = (int)(cy - h * 0.5f + 0.5f); y < (int)(cy + h * 0.5f + 0.5f); ++y) {
        for (int x = (int)(cx - w * 0.5f + 0.5f); x < (int)(cx + w * 0.5f + 0.5f); ++x) {
            if (x >= 0 && y >= 0 && x < s->width && y < s->height)
                memset(s->pixels + (size_t)y * (size_t)s->stride_bytes + (size_t)x * 4u, 181, 3u);   /* the grey of the words */
        }
    }
}

/* Without an HD pack nothing is taken and the 1998 size stays. */
static void tk_show_still_hd(const TkPromptResolved *run, int x, int y, int w, int h) {
    enum { S = TK_STILL_HD_SCALE };
    uint16_t words[84 * 26];
    uint8_t *rgba = (uint8_t *)calloc((size_t)(w * h), S * S * 4u);
    if (!rgba || (size_t)(w * h) > sizeof(words) / sizeof(words[0])) { free(rgba); return; }
    for (size_t i = 3u; i < (size_t)(w * h) * S * S * 4u; i += 4u) rgba[i] = 255u;
    TkRgbaSurface s = { rgba, w * S, h * S, w * S * 4 };

    float high = (float)(TK_STILL_HD_BUTTON * S), total = 0.0f;
    const float gap = 0.18f, plus = 0.44f;                                     /* in heights of a button */
    for (int pass = 0; pass < 2; ++pass) {
        total = 0.0f;
        for (size_t i = 0u; i < run->token_count; ++i) {
            const TkPromptToken *k = &run->tokens[i];
            total += (i ? gap * high / TK_MENU_TEXEL_ASPECT : 0.0f) +
                     (k->kind == TK_PROMPT_TOKEN_CHORD_PLUS ? plus * high / TK_MENU_TEXEL_ASPECT : tk_button_width(k->glyph, high));
        }
        if (total <= (float)s.width) break;
        high *= (float)s.width / total;                                         /* two keys with long names */
    }
    TkPromptBlitParams bp = tk_prompt_blit_params_default();
    bp.texel_aspect = TK_MENU_TEXEL_ASPECT;
    const float cy = (float)s.height * 0.5f;
    float right = (float)s.width;
    for (size_t i = run->token_count; i-- > 0u;) {
        const TkPromptToken *k = &run->tokens[i];
        const bool sign = k->kind == TK_PROMPT_TOKEN_CHORD_PLUS;
        const float wide = sign ? plus * high / TK_MENU_TEXEL_ASPECT : tk_button_width(k->glyph, high);
        if (sign) {
            const float thick = high * 0.11f;
            tk_grey_box(&s, right - wide * 0.5f, cy, wide, thick);
            tk_grey_box(&s, right - wide * 0.5f, cy, thick / TK_MENU_TEXEL_ASPECT, plus * high);
        } else {
            const int bw = (int)(wide + 0.999f), bh = (int)(high + 0.5f);
            const TkGlyphPlace at = tk_place_glyph(k->glyph, (int)(right + 0.5f) - bw, (int)(cy - high * 0.5f + 0.5f), bw, bh, TK_MENU_TEXEL_ASPECT, true);
            (void)tk_prompt_blit_glyph_rgba(&g_pv.atlas, k->glyph, &s, at.x, at.y, at.w, at.h, &bp);
        }
        right -= wide + gap * high / TK_MENU_TEXEL_ASPECT;
    }
    tk_vram_copy_out(x, y, w, h, words);                                        /* also waits for what was written there before */
    if (gpu_hd_textures_set_dynamic_rect(x, y, w, h, rgba, (uint32_t)s.width, (uint32_t)s.height, 1))
        gr_vram_transfer_in(x, y, w, h, words);                                 /* the same words again: now with their picture */
    free(rgba);
}

enum { TK_BACK_X = 192, TK_BACK_Y = 396, TK_BACK_W = 128, TK_BACK_H = 26 };

static void tk_draw_back(TkRgbaSurface *s, TkPromptGlyphId gid, int scale) {
    static const char k_word[] = "BACK";
    const float high = 22.0f * (float)scale, cap = 13.0f * (float)scale, cy = (float)s->height * 0.5f;
    const float button = tk_button_width(gid, high), word = tk_prompt_word_aspect(k_word) * cap / TK_MENU_TEXEL_ASPECT;
    const float gap = 7.0f * (float)scale, left = 0.5f * ((float)s->width - button - gap - word);
    TkPromptBlitParams bp = tk_prompt_blit_params_default();
    bp.texel_aspect = TK_MENU_TEXEL_ASPECT;
    const TkGlyphPlace at = tk_place_glyph(gid, (int)(left + 0.5f), (int)(cy - high * 0.5f + 0.5f), (int)(button + 0.999f), (int)(high + 0.5f),
                                           TK_MENU_TEXEL_ASPECT, true);
    (void)tk_prompt_blit_glyph_rgba(&g_pv.atlas, gid, s, at.x, at.y, at.w, at.h, &bp);
    bp.tint_r = 185u;                                                           /* the grey of the words above */
    bp.tint_g = 192u;
    bp.tint_b = 208u;
    (void)tk_prompt_blit_word_rgba(&g_pv.atlas, k_word, s, (int)(left + button + gap + 0.5f), (int)(cy - cap * 0.5f + 0.5f),
                                   (int)(word + 0.999f), (int)(cap + 0.5f), &bp);
}

void tk_prompt_vram_show_back(void) {
    enum { S = TK_STILL_HD_SCALE, N = TK_BACK_W * TK_BACK_H };
    pv_lock();
    if (!g_pv.initialized) (void)tk_prompt_vram_init();
    TkPromptResolved run;
    if (!g_pv.enabled || !tk_prompt_resolve_mask(TK_PSX_BIT_CIRCLE, TK_PROMPT_COMBINE_SINGLE, &g_pv.seat, &g_pv.guest_map, tk_effective_style_pref(),
                                                 TK_PROMPT_FLAG_RAW_SIO_BITS, &run) ||
        run.token_count == 0u || (int)run.tokens[0].glyph + 1 == g_pv.back_glyph) {
        pv_unlock();
        return;
    }
    const TkPromptGlyphId gid = run.tokens[0].glyph;
    uint8_t *rgba = (uint8_t *)malloc((size_t)N * S * S * 4u);
    if (rgba) {
        uint16_t words[N];
        for (int scale = 1; scale <= S; scale += S - 1) {                       /* what the 1998 look shows, then the large one */
            TkRgbaSurface s = { rgba, TK_BACK_W * scale, TK_BACK_H * scale, TK_BACK_W * scale * 4 };
            memset(rgba, 0, (size_t)(N * scale * scale) * 4u);
            for (int i = 0; i < N * scale * scale; ++i) rgba[i * 4 + 3] = 255u;
            tk_draw_back(&s, gid, scale);
            if (scale == 1) {
                for (int i = 0; i < N; ++i) words[i] = tk_rgb_to_abgr1555(rgba[i * 4], rgba[i * 4 + 1], rgba[i * 4 + 2], 0);
                tk_vram_copy_in(TK_BACK_X, TK_BACK_Y, TK_BACK_W, TK_BACK_H, words);
            } else if (gpu_hd_textures_set_dynamic_rect(TK_BACK_X, TK_BACK_Y, TK_BACK_W, TK_BACK_H, rgba, (uint32_t)s.width, (uint32_t)s.height, 1)) {
                gr_vram_transfer_in(TK_BACK_X, TK_BACK_Y, TK_BACK_W, TK_BACK_H, words);     /* the same words again: now with their picture */
            }
        }
        g_pv.back_glyph = (int)gid + 1;
    }
    free(rgba);
    pv_unlock();
}

static bool tk_patch_still_callouts(TkStillResidency *res,
                                    const TkVramStillCallout *callouts,
                                    size_t callout_count,
                                    int y_offset,
                                    bool capture_backup,
                                    char *out_primary_text,
                                    size_t out_primary_cap) {
    if (!res || !callouts || callout_count == 0u ||
        callout_count > TK_VRAM_PROMPT_MAX_CALLOUTS) {
        return false;
    }

    const TkPromptStylePref pref = tk_effective_style_pref();
    TkPromptBlitParams bp = tk_prompt_blit_params_default();
    bp.psx_stp_mode = 0; /* Still bitmaps keep bit 15 = 0 */
    bp.texel_aspect = TK_MENU_TEXEL_ASPECT;

    /* If refreshing live without a fresh upload, verify every callout rect still
     * matches our last-patched CRC so we never overwrite an unrelated screen! */
    if (!capture_backup) {
        for (size_t i = 0u; i < callout_count; ++i) {
            const TkStillCalloutBackup *bk = &res->callouts[i];
            const uint32_t live_crc = tk_vram_rect_crc32(bk->x, bk->y, bk->w, bk->h);
            if (live_crc != bk->last_patched_crc) {
                res->resident = false;
                g_pv.stats.refused_stale_live_vram++;
                return false;
            }
        }
    }

    /* Use a padded local scratch surface around each callout (+2px border on all
     * sides) so border-bilinear / inpaint-ring background reconstruction can
     * sample clean surrounding pixels from the still! */
    bool shown[TK_VRAM_PROMPT_MAX_CALLOUTS] = { false };
    TkPromptResolved runs[TK_VRAM_PROMPT_MAX_CALLOUTS];
    for (size_t i = 0u; i < callout_count; ++i) {
        const TkVramStillCallout *c = &callouts[i];
        const int cy = c->y + y_offset;
        const int pad = 2;
        const int sx = (c->x >= pad) ? (c->x - pad) : 0;
        const int sy = (cy >= pad) ? (cy - pad) : 0;
        const int sw = c->w + (c->x - sx) + pad;
        const int sh = c->h + (cy - sy) + pad;
        if (sw <= 0 || sh <= 0 || sw * sh > (int)TK_CALLOUT_MAX_BACKUP_PIXELS) {
            continue;
        }

        TkStillCalloutBackup *bk = &res->callouts[i];
        uint16_t scratch[TK_CALLOUT_MAX_BACKUP_PIXELS];

        if (capture_backup) {
            bk->x = sx;
            bk->y = sy;
            bk->w = sw;
            bk->h = sh;
            tk_vram_copy_out(sx, sy, sw, sh, bk->orig_pixels);
        }
        memcpy(scratch, bk->orig_pixels, (size_t)(sw * sh) * sizeof(uint16_t));

        TkPromptResolved resolved;
        bool has_resolved = tk_prompt_resolve_mask(c->psx_mask, c->combine,
                                                   &g_pv.seat, &g_pv.guest_map,
                                                   pref, c->prompt_flags, &resolved);
        if (!has_resolved) {
            /* Fall back to the alternate input source (pad <-> keyboard), keeping explicit style. */
            const bool was_keys = (resolved.resolved_set == TK_PROMPT_SET_KEYBOARD);
            TkPromptSeatBindings other = g_pv.seat;
            if (other.active_device == TK_INPUT_DEVICE_KEYBOARD) other.active_device = TK_INPUT_DEVICE_XBOX;
            const TkPromptStylePref fb_pref = was_keys
                ? (pref == TK_PROMPT_STYLE_KEYBOARD ? TK_PROMPT_STYLE_AUTO : pref)
                : TK_PROMPT_STYLE_KEYBOARD;
            has_resolved = tk_prompt_resolve_mask(c->psx_mask, c->combine,
                                                  &other, &g_pv.guest_map,
                                                  fb_pref, c->prompt_flags, &resolved);
        }
        if (!has_resolved) {
            /* Still unbound: restore clean original pixels and keep CRC synced so residency survives. */
            tk_vram_copy_in(sx, sy, sw, sh, bk->orig_pixels);
            bk->last_patched_crc = tk_vram_rect_crc32(sx, sy, sw, sh);
            continue;
        }
        if (out_primary_text && out_primary_cap > 0u && i == 0u) {
            (void)snprintf(out_primary_text, out_primary_cap, "%s", resolved.accessible_text);
        }

        TkPsx1555Surface surf;
        surf.pixels = scratch;
        surf.width = sw;
        surf.height = sh;
        surf.stride_pixels = sw;

        TkBgReconParams recon;
        memset(&recon, 0, sizeof(recon));
        recon.mode = c->bg_mode;
        recon.x = c->x - sx;
        recon.y = cy - sy;
        recon.w = c->w;
        recon.h = c->h;
        recon.feather_px = c->feather_px;
        recon.elliptical_mask = c->elliptical_mask;
        recon.strength = 1.0f;
        recon.solid_rgba[0] = 0u;
        recon.solid_rgba[1] = 0u;
        recon.solid_rgba[2] = 0u;
        recon.solid_rgba[3] = 255u;

        (void)tk_prompt_compose_run_psx1555(&g_pv.atlas, &resolved, &surf,
                                            c->x - sx, cy - sy, c->w, c->h,
                                            c->glyph_px, c->spacing_px,
                                            &bp, &recon);

        tk_vram_copy_in(sx, sy, sw, sh, scratch);
        bk->last_patched_crc = tk_vram_rect_crc32(sx, sy, sw, sh);
        shown[i] = true;
        runs[i] = resolved;
    }
    for (size_t i = 0u; i < callout_count && i < 2u && callouts == k_warning_callouts; ++i) {
        if (shown[i]) tk_show_still_hd(&runs[i], k_warning_hd[i].x, k_warning_hd[i].y + y_offset, k_warning_hd[i].w, k_warning_hd[i].h);
    }

    res->y_offset = y_offset;
    res->callout_count = callout_count;
    res->resident = true;
    return true;
}

/* =========================================================================
 * 4bpp / 8bpp / 16bpp FRONT/<bank>.SPR TIM Icon & Sub-Rect Patching
 * ========================================================================= */

/* PRESS (button) TO JOIN: the drawn picture leaves more room between its words than the 1998 one, and the
 * button takes the middle of it. Rows of bright lettering above and below the slot bound the room. */
static void tk_room_between_words(const TkRgbaSurface *s, int *y, int *h, int most) {
    const int x0 = s->width / 5, x1 = s->width - x0;
    int edge[2] = { *y, *y + *h };
    for (int side = 0; side < 2; ++side) {
        for (int row = side ? *y + *h : *y - 1; row >= 0 && row < s->height; row += side ? 1 : -1) {
            const uint8_t *p = s->pixels + (size_t)row * (size_t)s->stride_bytes;
            int lit = 0;
            for (int x = x0; x < x1; ++x) lit += p[x * 4 + 1] > 96u;
            if (lit * 16 > x1 - x0) break;
            edge[side] = side ? row + 1 : row;
        }
    }
    if (edge[0] == 0 || edge[1] == s->height) return;                   /* no words there */
    int high = (edge[1] - edge[0]) * 3 / 5;
    if (high > most) high = most;
    if (high < *h) return;
    *y = (edge[0] + edge[1] - high) / 2;
    *h = high;
}

/* Keep the 4x label texels exact but give the round button an 8x grid.
 * Only the short footer strips need this, once per upload or remap. */
static void tk_expand_prompt_banner(uint8_t **rgba, uint32_t *width, uint32_t *height) {
    const uint32_t w = *width, h = *height;
    if (h != 48 || w > 512) return;
    uint8_t *out = (uint8_t *)malloc((size_t)w * h * 16);
    if (!out) return;
    for (uint32_t y = 0; y < h; ++y) {
        uint8_t *row = out + y * w * 16;
        for (uint32_t x = 0; x < w; ++x) {
            const uint8_t *pixel = *rgba + (y * w + x) * 4;
            memcpy(row + x * 8, pixel, 4);
            memcpy(row + x * 8 + 4, pixel, 4);
        }
        memcpy(row + w * 8, row, w * 8);
    }
    free(*rgba);
    *rgba = out;
    *width = w * 2;
    *height = h * 2;
}

/* What a player presses for a sprite's button: the four windows of PRESS (A) TO JOIN belong to one player each,
 * all others speak to the first. A button that has no key is shown on the pad, and the other way round. */
static bool tk_resolve_for_sprite(const TkVramSpritePromptRule *r, uint16_t bit, TkPromptStylePref pref,
                                  uint32_t flags, TkPromptResolved *out) {
    const TkPromptSeatBindings *seat = &g_pv.seat;
    if (r->expected_crc32 == TK_VS_SPR_PRESS_JOIN_CRC32 && r->vram_y < 384) {
        const int player = (r->vram_x > 600) + 2 * (r->vram_y > 200);
        if (g_pv.has_player[player]) seat = &g_pv.player[player];
    }
    if (tk_prompt_resolve_mask(bit, TK_PROMPT_COMBINE_SINGLE, seat, &g_pv.guest_map, pref, flags, out) && out->glyph_count > 0u) {
        return true;
    }
    const bool keys = out->resolved_set == TK_PROMPT_SET_KEYBOARD;
    TkPromptSeatBindings other = *seat;
    if (other.active_device == TK_INPUT_DEVICE_KEYBOARD) other.active_device = TK_INPUT_DEVICE_XBOX;
    const TkPromptStylePref fb_pref = keys
        ? (pref == TK_PROMPT_STYLE_KEYBOARD ? TK_PROMPT_STYLE_AUTO : pref)
        : TK_PROMPT_STYLE_KEYBOARD;
    return tk_prompt_resolve_mask(bit, TK_PROMPT_COMBINE_SINGLE, &other, &g_pv.guest_map,
                                  fb_pref, flags, out) && out->glyph_count > 0u;
}

/* Controller Config shows a drawn pad. Its buttons stay, and each gets a legend: the glyph, the middle of the
 * drawn button and the room there, in texels of the picture. */
typedef struct TkLegend {
    TkPromptGlyphId glyph;
    float x, y;
    int   w, h;
    char  on;                                   /* 'n' a plain dark button: LB or L2 is written on it
                                                 * 's' a button with a sign, which goes first */
} TkLegend;

/* The legends of a rule, 0 to 4; -1 when it is not about the drawn pad. A direction that is on a d-pad needs
 * none, a key gets its cap on that arm of the cross. */
static int tk_diagram_legends(const TkVramSpritePromptRule *r, TkPromptStylePref pref, TkLegend out[4]) {
    static const struct { uint16_t bit; TkLegend at; } k_drawn[14] = {
        { TK_PSX_BIT_L2,       { 0,  42.5f,  38.5f, 20, 12, 'n' } }, { TK_PSX_BIT_R2,     { 0, 146.5f,  38.5f, 20, 12, 'n' } },
        { TK_PSX_BIT_L1,       { 0,  42.5f,  58.5f, 20, 12, 'n' } }, { TK_PSX_BIT_R1,     { 0, 146.5f,  58.5f, 20, 12, 'n' } },
        { TK_PSX_BIT_SELECT,   { 0,  83.6f, 136.0f, 12,  9,  0  } }, { TK_PSX_BIT_START,  { 0, 104.6f, 136.0f, 12,  9,  0  } },
        { TK_PSX_BIT_TRIANGLE, { 0, 145.9f, 110.6f, 15, 15, 's' } }, { TK_PSX_BIT_CIRCLE, { 0, 161.4f, 124.9f, 15, 15, 's' } },
        { TK_PSX_BIT_SQUARE,   { 0, 130.2f, 124.9f, 15, 15, 's' } }, { TK_PSX_BIT_CROSS,  { 0, 145.9f, 139.1f, 15, 15, 's' } },
        { TK_PSX_BIT_UP,       { 0,  44.2f, 114.8f, 12, 11,  0  } }, { TK_PSX_BIT_DOWN,   { 0,  44.2f, 135.6f, 12, 11,  0  } },
        { TK_PSX_BIT_LEFT,     { 0,  33.8f, 125.2f, 12, 11,  0  } }, { TK_PSX_BIT_RIGHT,  { 0,  54.5f, 125.2f, 12, 11,  0  } },
    };
    if (r->expected_crc32 != TK_OPT_SPR_DIAGRAM_CRC32) return -1;
    int n = 0;
    for (int i = 0; i < 14 && n < 4; ++i) {
        TkPromptResolved one;
        if (!(k_drawn[i].bit & r->psx_bit) ||
            !tk_resolve_for_sprite(r, k_drawn[i].bit, pref, 0u, &one)) continue;
        const TkPromptGlyphId g = one.glyphs[0];
        if (r->psx_bit == TK_PSX_MASK_DPAD_ALL && g < TK_GLYPH_KEY_ENTER && g % 18 >= TK_GLYPH_XBOX_DPAD_UP) continue;
        out[n] = k_drawn[i].at;
        out[n++].glyph = g;
    }
    return n;
}

/* sx, sy pixels to a texel; (ox, oy) is where the picture starts on the surface. */
static void tk_draw_legends(const TkLegend *l, int n, TkRgbaSurface *dst, int ox, int oy, int sx, int sy) {
    TkPromptBlitParams bp = tk_prompt_blit_params_default();
    bp.preserve_dest_alpha = 1;
    bp.texel_aspect = TK_MENU_TEXEL_ASPECT * (float)sy / (float)sx;
    for (; n > 0; --n, ++l) {
        const int w = l->w * sx, h = l->h * sy;
        const int x = ox + (int)(l->x * (float)sx + 0.5f) - w / 2, y = oy + (int)(l->y * (float)sy + 0.5f) - h / 2;
        for (int j = 0; l->on == 's' && j < h; ++j) {
            for (int i = 0; i < w; ++i) {
                const float u = ((float)i + 0.5f) / (float)sx - 0.5f * (float)l->w, v = ((float)j + 0.5f) / (float)sy - 0.5f * (float)l->h;
                const int px = x + i, py = y + j;
                if (u * u + v * v > 5.6f * 5.6f || px < 0 || py < 0 || px >= dst->width || py >= dst->height) continue;
                memcpy(dst->pixels + (size_t)py * (size_t)dst->stride_bytes + (size_t)px * 4u, "\x0e\x0f\x13", 3u);
            }
        }
        bp.name_only = l->on == 'n' && l->glyph < TK_GLYPH_KEY_ENTER && l->glyph % 18 >= TK_GLYPH_XBOX_LB && l->glyph % 18 <= TK_GLYPH_XBOX_RT;
        const TkGlyphPlace at = bp.name_only ? (TkGlyphPlace){ x, y + 2 * sy, w, h - 4 * sy }
                                             : tk_place_glyph(l->glyph, x, y, w, h, bp.texel_aspect, false);
        (void)tk_prompt_blit_glyph_rgba(&g_pv.atlas, l->glyph, dst, at.x, at.y, at.w, at.h, &bp);
    }
}

static bool tk_patch_sprite_slot(TkSpriteSlotState *slot, bool capture_backup) {
    if (!slot) {
        return false;
    }
    const TkVramSpritePromptRule *r = &slot->rule;
    if (slot->sub_vram_w <= 0 || slot->sub_vram_h <= 0 ||
        (size_t)slot->sub_vram_w * (size_t)slot->sub_vram_h > TK_SPRITE_MAX_BACKUP_WORDS) {
        return false;
    }

    if (!capture_backup) {
        const uint32_t live_crc = tk_vram_rect_crc32(slot->sub_vram_x, slot->sub_vram_y,
                                                     slot->sub_vram_w, slot->sub_vram_h);
        if (live_crc != slot->last_patched_crc && live_crc != slot->orig_sub_crc) {
            slot->resident = false;
            g_pv.stats.refused_stale_live_vram++;
            return false;
        }
        if (r->format == TK_VRAM_FMT_4BPP_CLUT && r->dedicated_clut && slot->has_orig_clut16) {
            uint16_t live_clut[16];
            for (int i = 0; i < 16; ++i) {
                live_clut[i] = gr_vram_read((r->clut_x + i) & 1023, r->clut_y & 511);
            }
            const bool matches_orig = (memcmp(live_clut, slot->orig_clut16, sizeof(live_clut)) == 0);
            const bool matches_patched = slot->has_patched_clut16 &&
                                         (memcmp(live_clut, slot->last_patched_clut16, sizeof(live_clut)) == 0);
            if (!matches_orig && !matches_patched) {
                slot->resident = false;
                g_pv.stats.refused_stale_live_vram++;
                return false;
            }
        }
    } else {
        tk_vram_copy_out(slot->sub_vram_x, slot->sub_vram_y,
                         slot->sub_vram_w, slot->sub_vram_h,
                         slot->orig_sub_words);
        slot->orig_sub_crc = tk_vram_rect_crc32(slot->sub_vram_x, slot->sub_vram_y,
                                                slot->sub_vram_w, slot->sub_vram_h);
        if (r->format == TK_VRAM_FMT_4BPP_CLUT) {
            for (int i = 0; i < 16; ++i) {
                slot->orig_clut16[i] = gr_vram_read((r->clut_x + i) & 1023, r->clut_y & 511);
            }
            slot->has_orig_clut16 = true;
        }
    }

    const TkPromptStylePref pref = tk_effective_style_pref();
    TkPromptResolved resolved;
    if (!tk_resolve_for_sprite(r, r->psx_bit, pref, r->prompt_flags, &resolved)) {
        /* Unbound button: restore original sub-rect & dedicated CLUT if previously patched,
         * while keeping residency alive so later rebinding refreshes cleanly. */
        const bool was_patched = !capture_backup && (slot->last_patched_crc != slot->orig_sub_crc);
        if (was_patched) {
            /* Preserve the shared HD dynamic rect on multi-rule sprites (e.g. OPTIONS.SPR[34]):
             * restore only this rule's sub-rect from clean HD base and re-register after tk_vram_copy_in(). */
            uint8_t *hd_rgba = NULL;
            uint32_t hd_w = 0u, hd_h = 0u;
            const bool shared_hd = r->preserve_border_bg && (r->expected_crc32 != TK_VS_SPR_PRESS_JOIN_CRC32);
            if (shared_hd && gpu_hd_textures_copy_dynamic_rect(
                    r->vram_x, r->vram_y, r->vram_w, r->vram_h, &hd_rgba, &hd_w, &hd_h) && hd_rgba) {
                const int px_per_word = (r->format == TK_VRAM_FMT_4BPP_CLUT) ? 4
                                      : (r->format == TK_VRAM_FMT_8BPP_CLUT) ? 2 : 1;
                const uint32_t full_px_w = (uint32_t)(r->vram_w * px_per_word);
                const uint32_t full_px_h = (uint32_t)r->vram_h;
                if (full_px_w > 0u && full_px_h > 0u &&
                    (hd_w % full_px_w) == 0u && (hd_h % full_px_h) == 0u) {
                    const int sx = (int)(hd_w / full_px_w), sy = (int)(hd_h / full_px_h);
                    uint8_t *clean = NULL;
                    uint32_t clean_w = 0u, clean_h = 0u;
                    if (gpu_hd_textures_copy_beetle_rgba(r->expected_crc32, slot->hd_palette,
                                                         &clean, &clean_w, &clean_h) &&
                        clean && clean_w == hd_w && clean_h == hd_h) {
                        const int hx = slot->eff_sub_x * sx, hy = slot->eff_sub_y * sy;
                        const int hw = slot->eff_sub_w * sx, hh = slot->eff_sub_h * sy;
                        for (int row = 0; row < hh && (hy + row) < (int)hd_h; ++row) {
                            const size_t at = ((size_t)(hy + row) * hd_w + (size_t)hx) * 4u;
                            if (hx >= 0 && hw > 0 && hx + hw <= (int)hd_w) {
                                memcpy(hd_rgba + at, clean + at, (size_t)hw * 4u);
                            }
                        }
                    }
                    free(clean);
                }
            }
            tk_vram_copy_in(slot->sub_vram_x, slot->sub_vram_y,
                            slot->sub_vram_w, slot->sub_vram_h,
                            slot->orig_sub_words);
            if (r->format == TK_VRAM_FMT_4BPP_CLUT && r->dedicated_clut && slot->has_orig_clut16) {
                for (int i = 0; i < 16; ++i) {
                    gr_vram_write((r->clut_x + i) & 1023, r->clut_y & 511, slot->orig_clut16[i]);
                }
                slot->has_patched_clut16 = false;
            }
            if (hd_rgba) {
                (void)gpu_hd_textures_set_dynamic_rect(
                    r->vram_x, r->vram_y, r->vram_w, r->vram_h, hd_rgba, hd_w, hd_h, 1);
                free(hd_rgba);
            }
        }
        slot->last_patched_crc = slot->orig_sub_crc;
        slot->resident = true;
        return was_patched;
    }

    const TkPromptGlyphId gid = resolved.glyphs[0];
    const int sub_w = slot->eff_sub_w;
    const int sub_h = slot->eff_sub_h;
    if (sub_w <= 0 || sub_h <= 0 || sub_w > TK_SPRITE_MAX_SUB_DIM || sub_h > TK_SPRITE_MAX_SUB_DIM) {
        return false;
    }

    /* Render into a local RGBA scratch buffer sized to (sub_w x sub_h). */
    uint8_t rgba_buf[TK_SPRITE_MAX_SUB_DIM * TK_SPRITE_MAX_SUB_DIM * 4];
    memset(rgba_buf, 0, (size_t)(sub_w * sub_h * 4));

    TkLegend legend[4];
    const int legends = tk_diagram_legends(r, pref, legend);

    uint16_t clut256[256];
    if (r->format == TK_VRAM_FMT_8BPP_CLUT) {
        for (int i = 0; i < 256; ++i) {
            clut256[i] = gr_vram_read((r->clut_x + i) & 1023, r->clut_y & 511);
        }
    }

    /* If preserve_border_bg is set (e.g. VS.SPR[11] grunge or OPTIONS.SPR[34] button cap),
     * decode the original sub-rect pixels into rgba_buf and inpaint the interior from the
     * 1px border before compositing the resolved glyph over the clean backdrop! */
    if (r->preserve_border_bg) {
        const int px_per_word = (r->format == TK_VRAM_FMT_4BPP_CLUT) ? 4
                              : (r->format == TK_VRAM_FMT_8BPP_CLUT) ? 2 : 1;
        const int word_x0 = slot->eff_sub_x / px_per_word;
        for (int row = 0; row < sub_h; ++row) {
            for (int col = 0; col < sub_w; ++col) {
                const int px = slot->eff_sub_x + col;
                const int wcol = (px / px_per_word) - word_x0;
                const uint16_t word = slot->orig_sub_words[(size_t)row * (size_t)slot->sub_vram_w + (size_t)wcol];
                uint16_t c15 = 0x8000u;
                if (r->format == TK_VRAM_FMT_16BPP_DIRECT) {
                    c15 = word;
                } else if (r->format == TK_VRAM_FMT_8BPP_CLUT) {
                    const uint8_t idx = (uint8_t)((px & 1) ? ((word >> 8) & 0xFFu) : (word & 0xFFu));
                    c15 = clut256[idx];
                } else {
                    const uint8_t idx = (uint8_t)((word >> ((px & 3) * 4)) & 0xFu);
                    c15 = slot->orig_clut16[idx];
                }
                uint8_t *dst_p = &rgba_buf[(row * sub_w + col) * 4];
                tk_abgr1555_to_rgb(c15, &dst_p[0], &dst_p[1], &dst_p[2]);
                dst_p[3] = 255u;
            }
        }
        TkRgbaSurface bg_surf;
        bg_surf.pixels = rgba_buf;
        bg_surf.width = sub_w;
        bg_surf.height = sub_h;
        bg_surf.stride_bytes = sub_w * 4;

        TkBgReconParams recon;
        memset(&recon, 0, sizeof(recon));
        recon.mode = TK_BG_RECON_BORDER_BILINEAR;
        recon.x = (sub_w > 2) ? 1 : 0;
        recon.y = (sub_h > 2) ? 1 : 0;
        recon.w = (sub_w > 2) ? (sub_w - 2) : sub_w;
        recon.h = (sub_h > 2) ? (sub_h - 2) : sub_h;
        recon.feather_px = 1;
        recon.elliptical_mask = 0;
        recon.strength = 1.0f;
        if (legends < 0) (void)tk_prompt_reconstruct_bg_rgba(&bg_surf, &recon);
    }

    TkRgbaSurface surf;
    surf.pixels = rgba_buf;
    surf.width = sub_w;
    surf.height = sub_h;
    surf.stride_bytes = sub_w * 4;

    const bool banner = r->format == TK_VRAM_FMT_4BPP_CLUT && r->transparent_idx == 15u;
    const bool two_tone = r->format == TK_VRAM_FMT_4BPP_CLUT && r->transparent_idx == 1u && !r->dedicated_clut;
    TkPromptBlitParams bp = tk_prompt_blit_params_default();
    bp.preserve_dest_alpha = r->preserve_border_bg ? 1 : 0;
    bp.texel_aspect = TK_MENU_TEXEL_ASPECT;
    if (legends >= 0) {
        tk_draw_legends(legend, legends, &surf, -slot->eff_sub_x, -slot->eff_sub_y, 1, 1);
    } else if (resolved.token_count > 1u) {
        int glyph_px = sub_h;
        while (glyph_px > 6 && tk_prompt_run_width(&resolved, glyph_px, 1, bp.texel_aspect) > sub_w) {
            glyph_px--;
        }
        if (!tk_prompt_compose_run_rgba(&g_pv.atlas, &resolved, &surf,
                                        0, 0, sub_w, sub_h, glyph_px, 1, &bp, NULL)) {
            return false;
        }
    } else {
        /* L2 LB F12: two colours can show the letters, but no button. */
        bp.name_only = two_tone;
        if (!two_tone || !tk_prompt_blit_glyph_rgba(&g_pv.atlas, gid, &surf, 0, 1, sub_w, sub_h - 2, &bp)) {
            const TkGlyphPlace at = tk_place_glyph(gid, 0, 0, sub_w, sub_h, bp.texel_aspect, banner);
            bp.name_only = 0;
            if (!tk_prompt_blit_glyph_rgba(&g_pv.atlas, gid, &surf, at.x, at.y, at.w, at.h, &bp)) {
                return false;
            }
        }
    }

    /* Start from exact original sub-rect words so pixels outside [sub_x, sub_x+sub_w)
     * inside boundary halfwords stay bit-for-bit untouched! */
    uint16_t out_words[TK_SPRITE_MAX_BACKUP_WORDS];
    memcpy(out_words, slot->orig_sub_words,
           (size_t)slot->sub_vram_w * (size_t)slot->sub_vram_h * sizeof(uint16_t));

    if (r->format == TK_VRAM_FMT_16BPP_DIRECT) {
        for (int row = 0; row < sub_h; ++row) {
            for (int col = 0; col < sub_w; ++col) {
                const uint8_t *p = &rgba_buf[(row * sub_w + col) * 4];
                if (!r->preserve_border_bg && p[3] < 64u) {
                    out_words[(size_t)row * (size_t)slot->sub_vram_w + (size_t)col] = 0x8000u;
                } else {
                    out_words[(size_t)row * (size_t)slot->sub_vram_w + (size_t)col] =
                        tk_rgb_to_abgr1555(p[0], p[1], p[2], 1);
                }
            }
        }
    } else if (r->format == TK_VRAM_FMT_8BPP_CLUT) {
        const int word_x0 = slot->eff_sub_x / 2;
        for (int row = 0; row < sub_h; ++row) {
            for (int col = 0; col < sub_w; ++col) {
                const uint8_t *p = &rgba_buf[(row * sub_w + col) * 4];
                uint8_t idx = r->transparent_idx;
                if (r->preserve_border_bg || p[3] >= 96u) {
                    idx = tk_nearest_clut_index(clut256, 256, 0,
                                                r->preserve_border_bg ? -1 : (int)r->transparent_idx,
                                                true, p[0], p[1], p[2]);
                }
                const int px = slot->eff_sub_x + col;
                const int wcol = (px / 2) - word_x0;
                uint16_t *wptr = &out_words[(size_t)row * (size_t)slot->sub_vram_w + (size_t)wcol];
                if (px & 1) {
                    *wptr = (uint16_t)((*wptr & 0x00FFu) | ((uint16_t)idx << 8));
                } else {
                    *wptr = (uint16_t)((*wptr & 0xFF00u) | (uint16_t)idx);
                }
            }
        }
    } else {
        /* 4bpp CLUT sprite (OPTIONS.SPR[55..62] full icons & GENERAL/OPTIONS banners). */
        uint16_t pal[16];
        memcpy(pal, slot->orig_clut16, sizeof(pal));

        const int word_x0 = slot->eff_sub_x / 4;
        if (r->dedicated_clut && slot->has_orig_clut16) {
            /* Build an adaptive 14-color palette in entries 2..15 while preserving
             * index 0 (0xFFFF pure white) and index 1 (0x8000 opaque dark bg):
             * always the color farthest from all that are in, so that the shades of
             * the rim cannot crowd out the few texels of the letter. */
            int pal_used = 2;
            while (pal_used < 16) {
                int most = 255;                         /* nearer than 16 steps is the same color */
                uint16_t pick = 0u;
                for (int i = 0; i < sub_w * sub_h; ++i) {
                    const uint8_t *p = &rgba_buf[i * 4];
                    if (p[3] < 96u) {
                        continue;
                    }
                    const uint16_t c15 = tk_rgb_to_abgr1555(p[0], p[1], p[2], 1);
                    uint8_t c[3], q[3];
                    tk_abgr1555_to_rgb(c15, &c[0], &c[1], &c[2]);
                    const uint8_t like = tk_nearest_clut_index(pal, pal_used, 0, 1, true, c[0], c[1], c[2]);
                    tk_abgr1555_to_rgb(pal[like], &q[0], &q[1], &q[2]);
                    const int dr = c[0] - q[0], dg = c[1] - q[1], db = c[2] - q[2];
                    if (dr * dr + dg * dg + db * db > most) {
                        most = dr * dr + dg * dg + db * db;
                        pick = c15;
                    }
                }
                if (!pick) {
                    break;
                }
                pal[pal_used++] = pick;
            }
            for (int i = 0; i < 16; ++i) {
                gr_vram_write((r->clut_x + i) & 1023, r->clut_y & 511, pal[i]);
                slot->last_patched_clut16[i] = pal[i];
            }
            slot->has_patched_clut16 = true;

            for (int row = 0; row < sub_h; ++row) {
                for (int col = 0; col < sub_w; ++col) {
                    const uint8_t *p = &rgba_buf[(row * sub_w + col) * 4];
                    uint8_t idx = r->transparent_idx;
                    if (p[3] >= 96u) {
                        idx = tk_nearest_clut_index(pal, pal_used,
                                                    0, 1, true, p[0], p[1], p[2]);
                    }
                    const int px = slot->eff_sub_x + col;
                    const int wcol = (px / 4) - word_x0;
                    const int shift = (px & 3) * 4;
                    uint16_t *wptr = &out_words[(size_t)row * (size_t)slot->sub_vram_w + (size_t)wcol];
                    *wptr = (uint16_t)((*wptr & ~(0xFu << shift)) | ((uint16_t)(idx & 0xFu) << shift));
                }
            }
        } else {
            /* Shared 4bpp CLUT: never mutate the shared CLUT.
             * Distinguish monochrome 2-entry icon CLUTs (transparent_idx == 1)
             * from banner CLUTs (transparent_idx == 15 or 0; allow min_idx == 0 so bright
             * white glyphs select pal[0] = 0xFFFF). Those are greys: a texel takes the grey
             * of its strongest channel, or a glowing green or blue letter would go dark. The
             * range is stretched, or rim, face and ring would all be as grey as the metal
             * behind them: dark rim and face, grey ring, white letter. */
            for (int row = 0; row < sub_h; ++row) {
                for (int col = 0; col < sub_w; ++col) {
                    const uint8_t *p = &rgba_buf[(row * sub_w + col) * 4];
                    uint8_t idx = r->transparent_idx;
                    if (r->transparent_idx == 1u) {
                        const uint32_t luma = ((uint32_t)p[0] * 77u +
                                               (uint32_t)p[1] * 150u +
                                               (uint32_t)p[2] * 29u) >> 8;
                        idx = (p[3] >= 96u && luma >= 96u) ? 2u : 1u;
                    } else if (p[3] >= 96u) {
                        uint8_t v = p[0] > p[1] ? p[0] : p[1];
                        if (p[2] > v) v = p[2];
                        v = v <= 95u ? 8u : v >= 230u ? 255u : (uint8_t)(8 + (v - 95) * 247 / 135);
                        idx = tk_nearest_clut_index(pal, 16, 0, (int)r->transparent_idx, true, v, v, v);
                    }
                    const int px = slot->eff_sub_x + col;
                    const int wcol = (px / 4) - word_x0;
                    const int shift = (px & 3) * 4;
                    uint16_t *wptr = &out_words[(size_t)row * (size_t)slot->sub_vram_w + (size_t)wcol];
                    *wptr = (uint16_t)((*wptr & ~(0xFu << shift)) | ((uint16_t)(idx & 0xFu) << shift));
                }
            }
        }
    }

    /* If an HD texture pack is active, composite the crisp scaled prompt glyph
     * onto a copy of the HD sprite so patched prompts (CONFIRM, BACK, etc.)
     * stay HD instead of falling back to 1x VRAM. The sprite may be drawn finer
     * across than down (8x8, 8x6, 4x4): sx and sy pixels to a texel. */
    uint8_t *hd_rgba = NULL;
    uint32_t hd_w = 0u, hd_h = 0u;
    {
        const int px_per_word = (r->format == TK_VRAM_FMT_4BPP_CLUT) ? 4
                              : (r->format == TK_VRAM_FMT_8BPP_CLUT) ? 2 : 1;
        const uint32_t full_px_w = (uint32_t)(r->vram_w * px_per_word);
        const uint32_t full_px_h = (uint32_t)r->vram_h;
        uint32_t pal_crc = 0u;
        if (r->format == TK_VRAM_FMT_4BPP_CLUT && slot->has_orig_clut16) {
            pal_crc = tk_words_crc32(slot->orig_clut16, 16u);
        } else if (r->format == TK_VRAM_FMT_8BPP_CLUT) {
            pal_crc = tk_words_crc32(clut256, 256u);
        }
        slot->hd_palette = pal_crc;
        int got_hd = 0;
        const bool join = r->expected_crc32 == TK_VS_SPR_PRESS_JOIN_CRC32;
        if (r->preserve_border_bg && !join) {           /* the diagram: eleven rules paint one picture */
            got_hd = gpu_hd_textures_copy_dynamic_rect(
                r->vram_x, r->vram_y, r->vram_w, r->vram_h, &hd_rgba, &hd_w, &hd_h);
        }
        if (!got_hd && r->expected_crc32 != 0u) {
            got_hd = gpu_hd_textures_copy_beetle_rgba(
                r->expected_crc32, pal_crc, &hd_rgba, &hd_w, &hd_h);
        }
        slot->hd_missing = !got_hd;
        if (!got_hd && capture_backup) g_pv.hd_wait = 120u;
        if (got_hd && hd_rgba && full_px_w > 0u && full_px_h > 0u &&
            (hd_w % full_px_w) == 0u && (hd_h % full_px_h) == 0u &&
            (hd_w / full_px_w) >= 2u && (hd_h / full_px_h) >= 2u) {
            if (banner && full_px_h == 12u && hd_w / full_px_w == hd_h / full_px_h)
                tk_expand_prompt_banner(&hd_rgba, &hd_w, &hd_h);
            const int sx = (int)(hd_w / full_px_w), sy = (int)(hd_h / full_px_h);
            const float aspect = TK_MENU_TEXEL_ASPECT * (float)sy / (float)sx;
            const int hx = slot->eff_sub_x * sx;
            const int hy = slot->eff_sub_y * sy;
            const int hw = sub_w * sx;
            const int hh = sub_h * sy;
            TkRgbaSurface hd_surf;
            hd_surf.pixels = hd_rgba;
            hd_surf.width = (int)hd_w;
            hd_surf.height = (int)hd_h;
            hd_surf.stride_bytes = (int)(hd_w * 4u);

            if (legends >= 0) {
                /* The drawn buttons stay; earlier legends on them go. */
                uint8_t *clean = NULL;
                uint32_t clean_w = 0u, clean_h = 0u;
                if (gpu_hd_textures_copy_beetle_rgba(r->expected_crc32, pal_crc, &clean, &clean_w, &clean_h) &&
                    clean && clean_w == hd_w && clean_h == hd_h) {
                    for (int row = 0; row < hh; ++row) {
                        const size_t at = ((size_t)(hy + row) * hd_w + (size_t)hx) * 4u;
                        memcpy(hd_rgba + at, clean + at, (size_t)hw * 4u);
                    }
                }
                free(clean);
            } else if (r->preserve_border_bg) {
                TkBgReconParams hrecon;
                memset(&hrecon, 0, sizeof(hrecon));
                hrecon.mode = TK_BG_RECON_BORDER_BILINEAR;
                hrecon.x = hx + ((hw > 2 * sx) ? sx : 0);
                hrecon.y = hy + ((hh > 2 * sy) ? sy : 0);
                hrecon.w = (hw > 2 * sx) ? (hw - 2 * sx) : hw;
                hrecon.h = (hh > 2 * sy) ? (hh - 2 * sy) : hh;
                hrecon.feather_px = sx < sy ? sx : sy;
                hrecon.elliptical_mask = 0;
                hrecon.strength = 1.0f;
                (void)tk_prompt_reconstruct_bg_rgba(&hd_surf, &hrecon);
            } else {
                const uint8_t fill_a = (r->format == TK_VRAM_FMT_4BPP_CLUT &&
                                        r->transparent_idx == 1u) ? 255u : 0u;
                for (int row = 0; row < hh; ++row) {
                    uint8_t *dst_row = hd_rgba + (size_t)(hy + row) * (size_t)hd_surf.stride_bytes +
                                       (size_t)hx * 4u;
                    for (int col = 0; col < hw; ++col) {
                        dst_row[col * 4 + 0] = 0u;
                        dst_row[col * 4 + 1] = 0u;
                        dst_row[col * 4 + 2] = 0u;
                        dst_row[col * 4 + 3] = fill_a;
                    }
                }
            }

            TkPromptBlitParams hbp = tk_prompt_blit_params_default();
            hbp.preserve_dest_alpha = (r->preserve_border_bg ||
                (r->format == TK_VRAM_FMT_4BPP_CLUT && r->transparent_idx == 1u)) ? 1 : 0;
            hbp.texel_aspect = aspect;
            if (legends >= 0) {
                tk_draw_legends(legend, legends, &hd_surf, 0, 0, sx, sy);
            } else if (resolved.token_count > 1u) {
                int hglyph_px = hh;
                while (hglyph_px > 6 * sy &&
                       tk_prompt_run_width(&resolved, hglyph_px, sx, aspect) > hw) {
                    hglyph_px--;
                }
                (void)tk_prompt_compose_run_rgba(&g_pv.atlas, &resolved, &hd_surf,
                                                 hx, hy, hw, hh, hglyph_px, sx, &hbp, NULL);
            } else {
                int bx = hx, by = hy, bw = hw, bh = hh;
                if (join) {
                    tk_room_between_words(&hd_surf, &by, &bh, 22 * sy);
                    bw = bh * 2;                        /* free on both sides */
                    bx = hx + (hw - bw) / 2;
                }
                const TkGlyphPlace at = tk_place_glyph(gid, bx, by, bw, bh, aspect, banner);
                (void)tk_prompt_blit_glyph_rgba(&g_pv.atlas, gid, &hd_surf, at.x, at.y, at.w, at.h, &hbp);
            }
        } else if (hd_rgba) {
            free(hd_rgba);
            hd_rgba = NULL;
        }
    }

    tk_vram_copy_in(slot->sub_vram_x, slot->sub_vram_y,
                    slot->sub_vram_w, slot->sub_vram_h, out_words);
    if (hd_rgba) {
        /* Footer sprites are opaque cutouts. Use a consistent half-coverage
         * edge instead of letting native STP turn filter fringes solid. */
        (void)gpu_hd_textures_set_dynamic_rect(
            r->vram_x, r->vram_y, r->vram_w, r->vram_h, hd_rgba, hd_w, hd_h, banner ? 2 : 1);
        free(hd_rgba);
    }
    slot->last_patched_crc = tk_vram_rect_crc32(slot->sub_vram_x, slot->sub_vram_y,
                                                slot->sub_vram_w, slot->sub_vram_h);
    slot->resident = true;
    return true;
}

/* =========================================================================
 * Clean-Room Procedural Metallic "SAVE / LOAD" Label Renderer (132x13 4bpp)
 *
 * Replaces OPTIONS.SPR[4] @ (960,377,33x13) and KLUDGE.SPR[18] @ (960,304,33x13)
 * ("MEMORY CARD", verified IEEE CRC-32 0x5CD29907) with "SAVE / LOAD" in exact
 * Thrill Kill Title-Case small-caps brushed-chrome typography using the existing
 * shared CLUT ramp (index 1 = transparent background, 2..4 = bevel/shadow rim,
 * 5..9 = mid brushed steel, 10..14 = dual-band chrome specular highlight).
 * NEVER mutates the shared CLUT!
 * ========================================================================= */

typedef struct TkChromeGlyph {
    char        ch;
    int         width;
    int         y_top; /* 0 for full-height caps S/L, 2 for small-caps AVE/OAD, 1 for '/' */
    int         height;
    const char *rows[13];
} TkChromeGlyph;

static const TkChromeGlyph k_chrome_glyphs[] = {
    {
        'S', 11, 0, 13, {
            "..#######..",
            ".#########.",
            "###.....###",
            "###........",
            "####.......",
            ".########..",
            "..########.",
            ".......####",
            "........###",
            "###.....###",
            ".#########.",
            "..#######..",
            "..........."
        }
    },
    {
        'A', 10, 2, 11, {
            "...####...",
            "..######..",
            ".###..###.",
            ".##....##.",
            "###....###",
            "##########",
            "##########",
            "##......##",
            "##......##",
            "##......##",
            ".........."
        }
    },
    {
        'V', 10, 2, 11, {
            "##......##",
            "##......##",
            "##......##",
            ".##....##.",
            ".##....##.",
            "..##..##..",
            "..##..##..",
            "...####...",
            "...####...",
            "....##....",
            ".........."
        }
    },
    {
        'E', 9, 2, 11, {
            "#########",
            "#########",
            "##.......",
            "##.......",
            "#######..",
            "#######..",
            "##.......",
            "##.......",
            "#########",
            "#########",
            "........."
        }
    },
    {
        '/', 7, 1, 11, {
            ".....##",
            "....###",
            "....##.",
            "...###.",
            "...##..",
            "..###..",
            "..##...",
            ".###...",
            ".##....",
            "###....",
            "##....."
        }
    },
    {
        'L', 10, 0, 13, {
            "###.......",
            "###.......",
            "###.......",
            "###.......",
            "###.......",
            "###.......",
            "###.......",
            "###.......",
            "###.......",
            "###.......",
            "##########",
            "##########",
            ".........."
        }
    },
    {
        'O', 10, 2, 11, {
            "..######..",
            ".########.",
            "###....###",
            "##......##",
            "##......##",
            "##......##",
            "##......##",
            "###....###",
            ".########.",
            "..######..",
            ".........."
        }
    },
    {
        'D', 10, 2, 11, {
            "#######...",
            "########..",
            "##....###.",
            "##.....###",
            "##......##",
            "##......##",
            "##.....###",
            "##....###.",
            "########..",
            "#######...",
            ".........."
        }
    }
};

static const TkChromeGlyph *tk_find_chrome_glyph(char ch) {
    for (size_t i = 0u; i < sizeof(k_chrome_glyphs) / sizeof(k_chrome_glyphs[0]); ++i) {
        if (k_chrome_glyphs[i].ch == ch) {
            return &k_chrome_glyphs[i];
        }
    }
    return NULL;
}

static void tk_render_save_load_label_4bpp(uint16_t out_words[TK_SAVE_LABEL_WORDS]) {
    enum { W_PX = TK_SAVE_LABEL_VRAM_W * 4, H_PX = TK_SAVE_LABEL_VRAM_H };
    uint8_t core[H_PX][W_PX];
    uint8_t ytop_map[H_PX][W_PX];
    uint8_t h_map[H_PX][W_PX];
    memset(core, 0, sizeof(core));
    memset(ytop_map, 0, sizeof(ytop_map));
    memset(h_map, 11, sizeof(h_map));

    static const char k_label[] = "SAVE / LOAD";
    const int letter_gap = 2;
    const int space_w = 5;

    int total_w = 0;
    for (size_t i = 0u; k_label[i] != '\0'; ++i) {
        if (k_label[i] == ' ') {
            total_w += space_w;
        } else {
            const TkChromeGlyph *g = tk_find_chrome_glyph(k_label[i]);
            if (g) {
                total_w += g->width + letter_gap;
            }
        }
    }
    if (total_w > letter_gap) {
        total_w -= letter_gap;
    }

    int pen_x = (W_PX - total_w) / 2;
    if (pen_x < 2) {
        pen_x = 2;
    }

    for (size_t i = 0u; k_label[i] != '\0'; ++i) {
        if (k_label[i] == ' ') {
            pen_x += space_w;
            continue;
        }
        const TkChromeGlyph *g = tk_find_chrome_glyph(k_label[i]);
        if (!g) {
            continue;
        }
        for (int r = 0; r < g->height; ++r) {
            const int py = g->y_top + r;
            if (py < 0 || py >= H_PX || !g->rows[r]) {
                continue;
            }
            for (int c = 0; c < g->width; ++c) {
                const int px = pen_x + c;
                if (px < 0 || px >= W_PX) {
                    continue;
                }
                if (g->rows[r][c] == '#') {
                    core[py][px] = 1u;
                    ytop_map[py][px] = (uint8_t)g->y_top;
                    h_map[py][px] = (uint8_t)g->height;
                }
            }
        }
        pen_x += g->width + letter_gap;
    }

    /* Dual-band chrome metallic ramp indexed by normalized vertical position (0..10)
     * matching OPTIONS.SPR[0..6] CLUT (896,493) indices 2..14 on bg 1. */
    static const uint8_t k_chrome_band[11] = {
        11u, 14u, 13u, 9u, 8u, 12u, 14u, 11u, 8u, 12u, 10u
    };

    uint8_t idx_img[H_PX][W_PX];
    for (int y = 0; y < H_PX; ++y) {
        for (int x = 0; x < W_PX; ++x) {
            if (core[y][x]) {
                const int rel = y - (int)ytop_map[y][x];
                const int span = (h_map[y][x] > 1u) ? ((int)h_map[y][x] - 1) : 1;
                int b = (rel * 10) / span;
                if (b < 0) b = 0;
                if (b > 10) b = 10;

                int val = (int)k_chrome_band[b];
                /* Subtle edge bevel: slightly darken right/bottom edge pixels, brighten top-left */
                const bool up_empty = (y == 0 || !core[y - 1][x]);
                const bool dn_empty = (y + 1 >= H_PX || !core[y + 1][x]);
                const bool lt_empty = (x == 0 || !core[y][x - 1]);
                const bool rt_empty = (x + 1 >= W_PX || !core[y][x + 1]);
                if (dn_empty) {
                    val -= 3;
                } else if (rt_empty && !lt_empty) {
                    val -= 2;
                } else if (up_empty) {
                    val += 1;
                }
                if (val < 5) val = 5;
                if (val > 14) val = 14;
                idx_img[y][x] = (uint8_t)val;
            } else {
                /* 1px dark metallic outer bevel / drop shadow around glyph silhouettes */
                bool adj_tl = (y > 0 && core[y - 1][x]) || (x > 0 && core[y][x - 1]);
                bool adj_br = (y + 1 < H_PX && core[y + 1][x]) || (x + 1 < W_PX && core[y][x + 1]);
                bool adj_diag = (y > 0 && x > 0 && core[y - 1][x - 1]);
                if (adj_tl || adj_diag) {
                    idx_img[y][x] = 3u;
                } else if (adj_br) {
                    idx_img[y][x] = 4u;
                } else {
                    idx_img[y][x] = 1u; /* Transparent background */
                }
            }
        }
    }

    for (int y = 0; y < H_PX; ++y) {
        for (int hw = 0; hw < TK_SAVE_LABEL_VRAM_W; ++hw) {
            const int x0 = hw * 4;
            const uint16_t word = (uint16_t)(((uint16_t)(idx_img[y][x0 + 0] & 0xFu)) |
                                             ((uint16_t)(idx_img[y][x0 + 1] & 0xFu) << 4) |
                                             ((uint16_t)(idx_img[y][x0 + 2] & 0xFu) << 8) |
                                             ((uint16_t)(idx_img[y][x0 + 3] & 0xFu) << 12));
            out_words[(size_t)y * (size_t)TK_SAVE_LABEL_VRAM_W + (size_t)hw] = word;
        }
    }
}

static bool tk_sync_save_label_slot(TkSaveLabelSlot *slot, bool want_patched, bool capture_backup) {
    if (!slot) {
        return false;
    }
    if (!capture_backup) {
        if (!slot->resident) {
            return false;
        }
        const uint32_t live_crc = tk_vram_rect_crc32(slot->vram_x, slot->vram_y,
                                                     TK_SAVE_LABEL_VRAM_W, TK_SAVE_LABEL_VRAM_H);
        if (live_crc != slot->last_patched_crc && live_crc != slot->orig_crc) {
            slot->resident = false;
            slot->patched_active = false;
            g_pv.stats.refused_stale_live_vram++;
            return false;
        }
        if (want_patched == slot->patched_active) {
            return false;
        }
    } else {
        tk_vram_copy_out(slot->vram_x, slot->vram_y,
                         TK_SAVE_LABEL_VRAM_W, TK_SAVE_LABEL_VRAM_H,
                         slot->orig_words);
        slot->orig_crc = tk_vram_rect_crc32(slot->vram_x, slot->vram_y,
                                            TK_SAVE_LABEL_VRAM_W, TK_SAVE_LABEL_VRAM_H);
        slot->resident = true;
        slot->patched_active = false;
        slot->last_patched_crc = slot->orig_crc;
        if (!want_patched) {
            return false;
        }
    }

    if (want_patched) {
        uint16_t out_words[TK_SAVE_LABEL_WORDS];
        tk_render_save_load_label_4bpp(out_words);
        gr_vram_transfer_in(slot->vram_x, slot->vram_y,
                            TK_SAVE_LABEL_VRAM_W, TK_SAVE_LABEL_VRAM_H,
                            out_words);
        slot->last_patched_crc = tk_vram_rect_crc32(slot->vram_x, slot->vram_y,
                                                    TK_SAVE_LABEL_VRAM_W, TK_SAVE_LABEL_VRAM_H);
        slot->patched_active = true;
        return true;
    } else {
        gr_vram_transfer_in(slot->vram_x, slot->vram_y,
                            TK_SAVE_LABEL_VRAM_W, TK_SAVE_LABEL_VRAM_H,
                            slot->orig_words);
        slot->last_patched_crc = slot->orig_crc;
        slot->patched_active = false;
        return true;
    }
}

/* =========================================================================
 * Core Hash-Guarded VRAM Upload Handler
 * ========================================================================= */

static bool tk_rect_contains(int ux, int uy, int uw, int uh,
                             int rx, int ry, int rw, int rh) {
    return (int64_t)rx >= (int64_t)ux &&
           (int64_t)ry >= (int64_t)uy &&
           ((int64_t)rx + (int64_t)rw) <= ((int64_t)ux + (int64_t)uw) &&
           ((int64_t)ry + (int64_t)rh) <= ((int64_t)uy + (int64_t)uh);
}

static bool tk_rect_overlaps(int ax, int ay, int aw, int ah,
                             int bx, int by, int bw, int bh) {
    return (int64_t)ax < ((int64_t)bx + (int64_t)bw) &&
           ((int64_t)ax + (int64_t)aw) > (int64_t)bx &&
           (int64_t)ay < ((int64_t)by + (int64_t)bh) &&
           ((int64_t)ay + (int64_t)ah) > (int64_t)by;
}

TkVramPromptPatchStatus tk_prompt_vram_on_upload(int x, int y, int w, int h) {
    pv_lock();
    if (!g_pv.initialized) {
        (void)tk_prompt_vram_init();
    }
    if (w <= 0 || h <= 0) {
        g_pv.stats.last_status = TK_VRAM_PATCH_REFUSED_RECT;
        g_pv.stats.refused_rect_mismatch++;
        pv_unlock();
        return TK_VRAM_PATCH_REFUSED_RECT;
    }
    if (!g_pv.enabled) {
        g_pv.stats.last_status = TK_VRAM_PATCH_REFUSED_DISABLED;
        pv_unlock();
        return TK_VRAM_PATCH_REFUSED_DISABLED;
    }

    g_pv.stats.uploads_inspected++;

    /* 1. Check full-screen 512x480 (NTSC) or 512x512 (PAL/raw) direct-color WARNING.PSX
     *    (PIRACY.PSX, SWITCH.PSX, and any unrecognized still are refused untouched.) */
    if (x == TK_STILL_WARNING_VRAM_X && y == TK_STILL_WARNING_VRAM_Y &&
        w == TK_STILL_WARNING_VRAM_W && (h == 480 || h == 512)) {
        g_pv.back_glyph = 0;
        const uint32_t crc = tk_vram_rect_crc32(x, y, w, h);
        g_pv.stats.last_upload_crc32 = crc;
        const int y_off = (h == 512) ? 16 : 0;

        const uint32_t exp_warn = g_pv.warning_crc_override
            ? g_pv.warning_crc_override
            : ((h == 512) ? TK_STILL_WARNING_RAW512_CRC32 : TK_STILL_WARNING_CRC32);

        if (crc == exp_warn) {
            const uint32_t warn_scenes = TK_VRAM_SCENE_BIT(TK_SCENE_WARNING);
            if (!tk_scene_allows(warn_scenes)) {
                g_pv.warning_res.resident = false;
                g_pv.stats.refused_scene_mismatch++;
                g_pv.stats.last_status = TK_VRAM_PATCH_REFUSED_SCENE;
                pv_unlock();
                return TK_VRAM_PATCH_REFUSED_SCENE;
            }
            g_pv.warning_res.orig_full_crc = crc;
            if (tk_patch_still_callouts(&g_pv.warning_res,
                                        k_warning_callouts,
                                        sizeof(k_warning_callouts) / sizeof(k_warning_callouts[0]),
                                        y_off,
                                        true,
                                        g_pv.stats.last_warning_text,
                                        sizeof(g_pv.stats.last_warning_text))) {
                g_pv.stats.warning_patches++;
                g_pv.stats.last_status = TK_VRAM_PATCH_APPLIED;
                pv_unlock();
                psx_mod_counter_add("tk_prompts.warning_patched", 1u);
                return TK_VRAM_PATCH_APPLIED;
            }
            g_pv.warning_res.resident = false;
            g_pv.stats.last_status = TK_VRAM_PATCH_NONE;
            pv_unlock();
            return TK_VRAM_PATCH_NONE;
        } else {
            /* Unrecognized 512x480/512x512 still (PIRACY.PSX / SWITCH.PSX / etc.):
             * drop stale residency and refuse without touching a single pixel. */
            g_pv.warning_res.resident = false;
            g_pv.stats.refused_hash_mismatch++;
            g_pv.stats.last_status = TK_VRAM_PATCH_REFUSED_HASH_MISMATCH;
            pv_unlock();
            psx_mod_counter_add("tk_prompts.refused_hash", 1u);
            return TK_VRAM_PATCH_REFUSED_HASH_MISMATCH;
        }
    }

    /* If any other upload (e.g. 320x128 LOADING.PSX or partial redraw) overlaps
     * a resident WARNING.PSX callout rect, invalidate warning residency immediately. */
    if (g_pv.warning_res.resident) {
        for (size_t i = 0u; i < g_pv.warning_res.callout_count; ++i) {
            const TkStillCalloutBackup *bk = &g_pv.warning_res.callouts[i];
            if (tk_rect_overlaps(x, y, w, h, bk->x, bk->y, bk->w, bk->h)) {
                g_pv.warning_res.resident = false;
                break;
            }
        }
    }

    /* 1b. Deferred CLUT arrival handling: in GENERAL.DAT, chunk 18 uploads the
     *     16-entry CLUT at (800, 481) AFTER GENERAL[15] (chunk 16) & GENERAL[16]
     *     (chunk 17) pixels are already uploaded. When a CLUT upload (1-row or
     *     multi-row CLUT block) lands covering any already-resident 4bpp/8bpp
     *     sprite's CLUT, refresh its saved CLUT from VRAM and re-quantize cleanly! */
    uint32_t clut_refreshed = 0u;
    if (h >= 1 && h <= 64) {
        for (size_t i = 0u; i < g_pv.sprite_rule_count; ++i) {
            TkSpriteSlotState *slot = &g_pv.sprites[i];
            const TkVramSpritePromptRule *r = &slot->rule;
            if (!slot->resident || r->format == TK_VRAM_FMT_16BPP_DIRECT) {
                continue;
            }
            const int clut_w = (r->format == TK_VRAM_FMT_4BPP_CLUT) ? 16 : 256;
            if (!tk_rect_contains(x, y, w, h, r->clut_x, r->clut_y, clut_w, 1)) {
                continue;
            }
            if (!tk_scene_allows(r->allowed_scenes)) {
                continue;
            }
            const uint32_t live_crc = tk_vram_rect_crc32(slot->sub_vram_x, slot->sub_vram_y,
                                                         slot->sub_vram_w, slot->sub_vram_h);
            if (live_crc != slot->last_patched_crc && live_crc != slot->orig_sub_crc) {
                slot->resident = false;
                g_pv.stats.refused_stale_live_vram++;
                continue;
            }
            if (r->format == TK_VRAM_FMT_4BPP_CLUT) {
                uint16_t live_clut[16];
                for (int k = 0; k < 16; ++k) {
                    live_clut[k] = gr_vram_read((r->clut_x + k) & 1023, r->clut_y & 511);
                }
                if (!r->dedicated_clut || !slot->has_patched_clut16 ||
                    memcmp(live_clut, slot->last_patched_clut16, sizeof(live_clut)) != 0) {
                    memcpy(slot->orig_clut16, live_clut, sizeof(live_clut));
                    slot->has_orig_clut16 = true;
                }
            }
            if (tk_patch_sprite_slot(slot, false)) {
                clut_refreshed++;
            }
        }
        if (clut_refreshed > 0u) {
            g_pv.stats.clut_deferred_refreshes += clut_refreshed;
            psx_mod_counter_add("tk_prompts.clut_deferred_refresh", clut_refreshed);
        }
    }
    /* Fall through to step 1c & 2 so combined CLUT+pixel uploads are not skipped. */

    /* 1c. Check CRC-verified "MEMORY CARD" -> "SAVE / LOAD" metallic label slots
     *     (OPTIONS.SPR[4] @ (960,377,33x13) & KLUDGE.SPR[18] @ (960,304,33x13),
     *      exact IEEE CRC-32 0x5CD29907). Never mutates the shared CLUT! */
    bool label_candidate = false;
    bool label_applied = false;
    bool label_hash_refused = false;
    for (size_t i = 0u; i < TK_SAVE_LABEL_SLOT_COUNT; ++i) {
        TkSaveLabelSlot *ls = &g_pv.save_labels[i];
        if (!tk_rect_contains(x, y, w, h, ls->vram_x, ls->vram_y,
                              TK_SAVE_LABEL_VRAM_W, TK_SAVE_LABEL_VRAM_H)) {
            if (ls->resident &&
                tk_rect_overlaps(x, y, w, h, ls->vram_x, ls->vram_y,
                                 TK_SAVE_LABEL_VRAM_W, TK_SAVE_LABEL_VRAM_H)) {
                ls->resident = false;
                ls->patched_active = false;
            }
            continue;
        }
        label_candidate = true;
        const uint32_t crc = tk_vram_rect_crc32(ls->vram_x, ls->vram_y,
                                                TK_SAVE_LABEL_VRAM_W, TK_SAVE_LABEL_VRAM_H);
        g_pv.stats.last_upload_crc32 = crc;
        if (crc != TK_SAVE_LABEL_CRC32) {
            ls->resident = false;
            ls->patched_active = false;
            label_hash_refused = true;
            continue;
        }
        if (tk_sync_save_label_slot(ls, tk_pc_save_is_enabled(), true)) {
            label_applied = true;
            g_pv.stats.sprite_patches++;
            psx_mod_counter_add("tk_prompts.save_label_patched", 1u);
        }
    }

    /* 2. Two-phase verification of FRONT/<bank>.SPR rules contained in (x, y, w, h):
     *    Phase A hashes and verifies ALL matching candidates BEFORE any VRAM pixel
     *    is mutated (required for multi-region sprites like OPTIONS.SPR[34] where
     *    11 rules share one 96x192 upload rect and CRC!).
     *    Phase B applies all verified patches atomically. */
    bool matched[TK_VRAM_PROMPT_MAX_SPRITE_RULES];
    memset(matched, 0, sizeof(matched));

    bool any_rect_candidate = label_candidate;
    bool any_scene_refused = false;
    bool any_hash_refused = label_hash_refused;
    bool any_applied = label_applied || (clut_refreshed > 0u);

    /* Cache last hashed rect so multi-region sprites only hash once per upload! */
    bool has_cached_crc = false;
    int cached_rx = 0, cached_ry = 0, cached_rw = 0, cached_rh = 0;
    uint32_t cached_crc = 0u;

    for (size_t i = 0u; i < g_pv.sprite_rule_count; ++i) {
        TkSpriteSlotState *slot = &g_pv.sprites[i];
        const TkVramSpritePromptRule *r = &slot->rule;

        if (!tk_rect_contains(x, y, w, h, r->vram_x, r->vram_y, r->vram_w, r->vram_h)) {
            /* If this upload partially overlaps an active sprite sub-rect, drop residency. */
            if (slot->resident &&
                tk_rect_overlaps(x, y, w, h, slot->sub_vram_x, slot->sub_vram_y,
                                 slot->sub_vram_w, slot->sub_vram_h)) {
                slot->resident = false;
            }
            continue;
        }

        any_rect_candidate = true;
        uint32_t crc = 0u;
        if (has_cached_crc &&
            cached_rx == r->vram_x && cached_ry == r->vram_y &&
            cached_rw == r->vram_w && cached_rh == r->vram_h) {
            crc = cached_crc;
        } else {
            crc = tk_vram_rect_crc32(r->vram_x, r->vram_y, r->vram_w, r->vram_h);
            cached_rx = r->vram_x;
            cached_ry = r->vram_y;
            cached_rw = r->vram_w;
            cached_rh = r->vram_h;
            cached_crc = crc;
            has_cached_crc = true;
        }
        g_pv.stats.last_upload_crc32 = crc;

        if (crc != r->expected_crc32) {
            slot->resident = false;
            any_hash_refused = true;
            continue;
        }
        if (!tk_scene_allows(r->allowed_scenes)) {
            any_scene_refused = true;
            continue;
        }
        matched[i] = true;
    }

    uint32_t sprites_patched_now = 0u;
    for (size_t i = 0u; i < g_pv.sprite_rule_count; ++i) {
        if (!matched[i]) {
            continue;
        }
        if (tk_patch_sprite_slot(&g_pv.sprites[i], true)) {
            any_applied = true;
            g_pv.stats.sprite_patches++;
            sprites_patched_now++;
        }
    }

    TkVramPromptPatchStatus st = TK_VRAM_PATCH_NONE;
    if (any_applied) {
        st = TK_VRAM_PATCH_APPLIED;
    } else if (any_scene_refused) {
        g_pv.stats.refused_scene_mismatch++;
        st = TK_VRAM_PATCH_REFUSED_SCENE;
    } else if (any_hash_refused) {
        g_pv.stats.refused_hash_mismatch++;
        st = TK_VRAM_PATCH_REFUSED_HASH_MISMATCH;
    } else if (!any_rect_candidate) {
        g_pv.stats.refused_rect_mismatch++;
        st = TK_VRAM_PATCH_REFUSED_RECT;
    }
    g_pv.stats.last_status = st;
    pv_unlock();

    if (sprites_patched_now > 0u) {
        psx_mod_counter_add("tk_prompts.sprite_patched", sprites_patched_now);
    } else if (st == TK_VRAM_PATCH_REFUSED_HASH_MISMATCH) {
        psx_mod_counter_add("tk_prompts.refused_hash", 1u);
    }
    return st;
}

/* =========================================================================
 * Live Re-Apply on Binding or Prompt Style Change
 * ========================================================================= */

uint32_t tk_prompt_vram_refresh_live(void) {
    pv_lock();
    if (!g_pv.initialized || !g_pv.enabled) {
        pv_unlock();
        return 0u;
    }

    uint32_t refreshed = 0u;
    if (g_pv.warning_res.resident &&
        tk_patch_still_callouts(&g_pv.warning_res,
                                k_warning_callouts,
                                sizeof(k_warning_callouts) / sizeof(k_warning_callouts[0]),
                                g_pv.warning_res.y_offset,
                                false,
                                g_pv.stats.last_warning_text,
                                sizeof(g_pv.stats.last_warning_text))) {
        refreshed++;
    }
    for (size_t i = 0u; i < g_pv.sprite_rule_count; ++i) {
        if (g_pv.sprites[i].resident) {
            const TkVramSpritePromptRule *sr = &g_pv.sprites[i].rule;
            gpu_hd_textures_clear_dynamic_rect(sr->vram_x, sr->vram_y, sr->vram_w, sr->vram_h);
        }
    }
    for (size_t i = 0u; i < g_pv.sprite_rule_count; ++i) {
        if (g_pv.sprites[i].resident && tk_patch_sprite_slot(&g_pv.sprites[i], false)) {
            refreshed++;
        }
    }
    const bool want_save_label = tk_pc_save_is_enabled();
    for (size_t i = 0u; i < TK_SAVE_LABEL_SLOT_COUNT; ++i) {
        if (g_pv.save_labels[i].resident &&
            tk_sync_save_label_slot(&g_pv.save_labels[i], want_save_label, false)) {
            refreshed++;
        }
    }

    g_pv.dirty_reapply = false;
    if (refreshed > 0u) {
        g_pv.stats.live_refreshes += refreshed;
    }
    pv_unlock();

    if (refreshed > 0u) {
        psx_mod_counter_add("tk_prompts.live_refresh", refreshed);
    }
    return refreshed;
}

/* =========================================================================
 * Guarded SLUS_007.52 _LoadImage_worker (0x801B5B9C) & LoadImage (0x801B4668)
 * overrides + VBlank hook
 * ========================================================================= */

static bool tk_slus_loadimage_worker_resident(void) {
    for (uint32_t i = 0u; i < 4u; ++i) {
        if (psx_host_read_word(TK_SLUS_LOADIMAGE_WORKER_PC + i * 4u) !=
            k_guard_slus_loadimage_worker[i]) {
            return false;
        }
    }
    return true;
}

static int tk_ov_slus_loadimage_worker(CPUState *cpu) {
    if (tk_match_active()) return 0;     /* the pads differ from player to player */
    if (!cpu) {
        return 0;
    }
    /* Read RECT *a0 BEFORE running original _ld_c, because 0x801B5B9C may clamp
     * rect->w / rect->h in place (0x801B5C10 / 0x801B5C50). */
    const uint32_t rect_va = cpu->gpr[4];
    int16_t rx = 0, ry = 0, rw = 0, rh = 0;
    bool have_rect = false;
    if (rect_va != 0u && (rect_va & 0x1FFFFFFFu) <= 0x001FFFF8u) {
        rx = (int16_t)psx_host_read_half(rect_va + 0u);
        ry = (int16_t)psx_host_read_half(rect_va + 2u);
        rw = (int16_t)psx_host_read_half(rect_va + 4u);
        rh = (int16_t)psx_host_read_half(rect_va + 6u);
        have_rect = (rw > 0 && rh > 0);
    }

    /* Run original _LoadImage_worker (_ld_c): commits PIO / DMA2 synchronously
     * into VRAM via gp0_commit_cpu_to_vram() BEFORE returning! */
    func_override_call_original(cpu);

    if (have_rect) {
        (void)tk_prompt_vram_on_upload((int)rx, (int)ry, (int)rw, (int)rh);
    }
    return 1;
}

static int tk_ov_slus_loadimage(CPUState *cpu) {
    if (tk_match_active()) return 0;     /* the pads differ from player to player */
    if (!cpu) {
        return 0;
    }
    /* When PsyQ GPU vtable[8] _LoadImage_worker (0x801B5B9C) is resident in
     * guest RAM, decline the public LoadImage queue-enqueuing wrapper so _ld_c
     * handles 100% of sync & async DMA2 uploads cleanly ONCE after VRAM commit. */
    if (tk_slus_loadimage_worker_resident()) {
        return 0;
    }
    const uint32_t rect_va = cpu->gpr[4];
    int16_t rx = 0, ry = 0, rw = 0, rh = 0;
    bool have_rect = false;
    if (rect_va != 0u && (rect_va & 0x1FFFFFFFu) <= 0x001FFFF8u) {
        rx = (int16_t)psx_host_read_half(rect_va + 0u);
        ry = (int16_t)psx_host_read_half(rect_va + 2u);
        rw = (int16_t)psx_host_read_half(rect_va + 4u);
        rh = (int16_t)psx_host_read_half(rect_va + 6u);
        have_rect = (rw > 0 && rh > 0);
    }

    /* Fallback wrapper when only 0x801B4668 is stubbed (e.g. unit tests). */
    func_override_call_original(cpu);

    if (have_rect) {
        (void)tk_prompt_vram_on_upload((int)rx, (int)ry, (int)rw, (int)rh);
    }
    return 1;
}

/* The largest pictures of the HD pack are decoded only when the game uploads their sprite (more of them on a
 * PC with less memory). Until then the sprite keeps the button of the 1998 size. */
static void tk_take_late_hd(void) {
    if (g_pv.hd_wait == 0u || (--g_pv.hd_wait & 3u) != 0u) {
        return;
    }
    for (size_t i = 0u; i < g_pv.sprite_rule_count; ++i) {
        TkSpriteSlotState *slot = &g_pv.sprites[i];
        uint8_t *rgba = NULL;
        uint32_t w = 0u, h = 0u;
        if (slot->resident && slot->hd_missing &&
            gpu_hd_textures_copy_beetle_rgba(slot->rule.expected_crc32, slot->hd_palette, &rgba, &w, &h)) {
            free(rgba);
            (void)tk_patch_sprite_slot(slot, false);
        }
    }
}

void tk_prompt_vram_on_vblank(void) {
    if (tk_match_active()) return;
    pv_lock();
    if (!g_pv.initialized) {
        (void)tk_prompt_vram_init();
    }
    if (!g_pv.enabled) {
        pv_unlock();
        return;
    }
    if (g_pv.dirty_reapply) {
        pv_unlock();
        (void)tk_prompt_vram_refresh_live();
        return;
    }
    tk_take_late_hd();
    const bool want_save_label = tk_pc_save_is_enabled();
    for (size_t i = 0u; i < TK_SAVE_LABEL_SLOT_COUNT; ++i) {
        if (g_pv.save_labels[i].resident &&
            g_pv.save_labels[i].patched_active != want_save_label) {
            (void)tk_sync_save_label_slot(&g_pv.save_labels[i], want_save_label, false);
        }
    }
    pv_unlock();
}

/* =========================================================================
 * Configuration & Public API
 * ========================================================================= */

static bool tk_seat_bindings_equal(const TkPromptSeatBindings *a,
                                   const TkPromptSeatBindings *b) {
    if (a->active_device != b->active_device ||
        a->pc_settings_pad_a != b->pc_settings_pad_a ||
        a->pc_settings_pad_b != b->pc_settings_pad_b ||
        a->pc_settings_key != b->pc_settings_key) {
        return false;
    }
    if (memcmp(a->pad_to_psx, b->pad_to_psx, sizeof(a->pad_to_psx)) != 0) {
        return false;
    }
    if (memcmp(a->key_to_psx, b->key_to_psx, sizeof(a->key_to_psx)) != 0 ||
        memcmp(a->key_scan, b->key_scan, sizeof(a->key_scan)) != 0) {
        return false;
    }
    return true;
}

static void tk_json_escape_copy(const char *src, char *dst, size_t dst_cap) {
    if (!dst || dst_cap == 0u) return;
    size_t out = 0u;
    if (src) {
        for (const unsigned char *p = (const unsigned char *)src; *p != '\0'; ++p) {
            const char *esc = NULL;
            char hex_buf[8];
            if (*p == '"') esc = "\\\"";
            else if (*p == '\\') esc = "\\\\";
            else if (*p == '\n') esc = "\\n";
            else if (*p == '\r') esc = "\\r";
            else if (*p == '\t') esc = "\\t";
            else if (*p < 0x20u) {
                (void)snprintf(hex_buf, sizeof(hex_buf), "\\u%04x", (unsigned)*p);
                esc = hex_buf;
            }
            if (esc) {
                const size_t elen = strlen(esc);
                if (out + elen + 1u > dst_cap) break;
                memcpy(dst + out, esc, elen);
                out += elen;
            } else {
                if (out + 2u > dst_cap) break;
                dst[out++] = (char)*p;
            }
        }
    }
    dst[out] = '\0';
}

#ifdef _WIN32
/* The embedded 32px cells cover native VRAM. The HD sprites are up to 130 px
 * high in the slot, so sample the larger packaged artwork when available: beside
 * the program, or above it for a development build. */
static void tk_load_hd_prompt_atlas(TkPromptAtlas *atlas) {
    static const char *const k_up[3] = { "", "../", "../../" };
    wchar_t module[1024];
    DWORD n = GetModuleFileNameW(NULL, module, 1024);
    if (!n || n >= 1024) return;
    while (n && module[n - 1] != L'\\' && module[n - 1] != L'/') --n;
    if (!n) return;
    char path[4096];
    int len = WideCharToMultiByte(CP_UTF8, 0, module, (int)n, path,
                                  sizeof(path) - 64, NULL, NULL);
    if (len <= 0) return;
    for (int i = 0; i < 3; ++i) {
        snprintf(path + len, sizeof(path) - len, "%sassets/prompts/tk_prompts_4x.png", k_up[i]);
        if (!tk_prompt_atlas_load_png_file(atlas, TK_ATLAS_TIER_4X, path)) continue;
        snprintf(path + len, sizeof(path) - len, "%sassets/prompts/tk_prompts_2x.png", k_up[i]);
        (void)tk_prompt_atlas_load_png_file(atlas, TK_ATLAS_TIER_2X, path);
        return;
    }
}
#endif

bool tk_prompt_vram_init(void) {
    pv_lock();
    if (g_pv.initialized) {
        pv_unlock();
        return true;
    }
    memset(&g_pv, 0, sizeof(g_pv));
    if (!tk_prompt_atlas_init_embedded(&g_pv.atlas)) {
        pv_unlock();
        return false;
    }
#ifdef _WIN32
    tk_load_hd_prompt_atlas(&g_pv.atlas);
#endif
    tk_prompt_seat_bindings_init_default(&g_pv.seat, TK_INPUT_DEVICE_XBOX);
    tk_guest_control_map_init_identity(&g_pv.guest_map);

    g_pv.enabled = true;
    g_pv.active_scene = TK_SCENE_UNKNOWN;
    g_pv.style_pref = TK_PROMPT_STYLE_XBOX;

    const size_t n_builtin = sizeof(k_builtin_sprite_rules) / sizeof(k_builtin_sprite_rules[0]);
    for (size_t i = 0u; i < n_builtin; ++i) {
        (void)tk_prompt_vram_register_sprite_rule(&k_builtin_sprite_rules[i]);
    }

    /* Verified "MEMORY CARD" label rects (OPTIONS.SPR[4] & KLUDGE.SPR[18]) */
    g_pv.save_labels[0].vram_x = 960;
    g_pv.save_labels[0].vram_y = 377;
    g_pv.save_labels[1].vram_x = 960;
    g_pv.save_labels[1].vram_y = 304;

    g_pv.initialized = true;
    pv_unlock();
    return true;
}

void tk_prompt_vram_reset(void) {
    pv_lock();
    if (!g_pv.initialized) {
        (void)tk_prompt_vram_init();
        pv_unlock();
        return;
    }
    /* Clear residency & session counters while keeping atlas, rules, and user style/bindings. */
    g_pv.warning_res.resident = false;
    g_pv.back_glyph = 0;
    for (size_t i = 0u; i < g_pv.sprite_rule_count; ++i) {
        g_pv.sprites[i].resident = false;
        g_pv.sprites[i].has_orig_clut16 = false;
        g_pv.sprites[i].has_patched_clut16 = false;
        g_pv.sprites[i].last_patched_crc = 0u;
        g_pv.sprites[i].orig_sub_crc = 0u;
    }
    for (size_t i = 0u; i < TK_SAVE_LABEL_SLOT_COUNT; ++i) {
        g_pv.save_labels[i].resident = false;
        g_pv.save_labels[i].patched_active = false;
        g_pv.save_labels[i].orig_crc = 0u;
        g_pv.save_labels[i].last_patched_crc = 0u;
    }
    g_pv.dirty_reapply = false;
    g_pv.active_scene = TK_SCENE_UNKNOWN;
    memset(&g_pv.stats, 0, sizeof(g_pv.stats));
    pv_unlock();
}

bool tk_prompt_vram_install_overrides(void) {
    pv_lock();
    if (!g_pv.initialized) {
        (void)tk_prompt_vram_init();
    }
    if (g_pv.overrides_installed) {
        pv_unlock();
        return true;
    }
    int rc_worker = func_override_add_guarded("tk.slus.loadimage_worker_prompts",
                                              TK_SLUS_LOADIMAGE_WORKER_PC,
                                              tk_ov_slus_loadimage_worker,
                                              k_guard_slus_loadimage_worker,
                                              4,
                                              FO_CREDIT_SELF);
    int rc_pub = func_override_add_guarded("tk.slus.loadimage_prompts",
                                           TK_SLUS_LOADIMAGE_PC,
                                           tk_ov_slus_loadimage,
                                           k_guard_slus_loadimage,
                                           4,
                                           FO_CREDIT_SELF);
    func_override_install();
    g_pv.overrides_installed =
        (rc_worker == FO_OK || rc_worker == FO_ERR_DUPLICATE) &&
        (rc_pub == FO_OK || rc_pub == FO_ERR_DUPLICATE);
    const bool ok = g_pv.overrides_installed;
    pv_unlock();
    return ok;
}

void tk_prompt_vram_set_active_scene(TkSceneId scene) {
    pv_lock();
    if (!g_pv.initialized) {
        (void)tk_prompt_vram_init();
    }
    g_pv.active_scene = scene;
    pv_unlock();
}

TkSceneId tk_prompt_vram_get_active_scene(void) {
    pv_lock();
    const TkSceneId sc = g_pv.active_scene;
    pv_unlock();
    return sc;
}

void tk_prompt_vram_set_style(TkPromptStylePref pref) {
    pv_lock();
    if (!g_pv.initialized) {
        (void)tk_prompt_vram_init();
    }
    if (g_pv.style_pref != pref) {
        g_pv.style_pref = pref;
        g_pv.dirty_reapply = true;
    }
    pv_unlock();
}

TkPromptStylePref tk_prompt_vram_get_style(void) {
    pv_lock();
    const TkPromptStylePref pref = g_pv.style_pref;
    pv_unlock();
    return pref;
}

void tk_prompt_vram_set_seat_bindings(const TkPromptSeatBindings *bindings) {
    if (!bindings) {
        return;
    }
    pv_lock();
    if (!g_pv.initialized) {
        (void)tk_prompt_vram_init();
    }
    if (!tk_seat_bindings_equal(&g_pv.seat, bindings)) {
        g_pv.seat = *bindings;
        g_pv.dirty_reapply = true;
    }
    pv_unlock();
}

void tk_prompt_vram_set_player_bindings(int player, const TkPromptSeatBindings *bindings) {
    if (!bindings || player < 0 || player > 3) {
        return;
    }
    pv_lock();
    if (!g_pv.initialized) {
        (void)tk_prompt_vram_init();
    }
    if (!g_pv.has_player[player] || !tk_seat_bindings_equal(&g_pv.player[player], bindings)) {
        g_pv.player[player] = *bindings;
        g_pv.has_player[player] = true;
        g_pv.dirty_reapply = true;
    }
    pv_unlock();
}

void tk_prompt_vram_set_high_contrast(bool enabled) {
    pv_lock();
    if (!g_pv.initialized) {
        (void)tk_prompt_vram_init();
    }
    if (g_pv.high_contrast_override != enabled) {
        g_pv.high_contrast_override = enabled;
        g_pv.dirty_reapply = true;
    }
    pv_unlock();
}

bool tk_prompt_vram_register_sprite_rule(const TkVramSpritePromptRule *rule) {
    if (!rule) {
        return false;
    }
    pv_lock();
    if (g_pv.sprite_rule_count >= TK_VRAM_PROMPT_MAX_SPRITE_RULES) {
        pv_unlock();
        return false;
    }
    int esx = 0, esy = 0, esw = 0, esh = 0;
    int svx = 0, svy = 0, svw = 0, svh = 0;
    if (!tk_sprite_compute_sub_bounds(rule, &esx, &esy, &esw, &esh,
                                      &svx, &svy, &svw, &svh)) {
        pv_unlock();
        return false;
    }
    TkSpriteSlotState *slot = &g_pv.sprites[g_pv.sprite_rule_count++];
    memset(slot, 0, sizeof(*slot));
    slot->rule = *rule;
    (void)snprintf(slot->name_copy, sizeof(slot->name_copy), "%s",
                   rule->name ? rule->name : "");
    slot->rule.name = slot->name_copy;
    slot->eff_sub_x = esx;
    slot->eff_sub_y = esy;
    slot->eff_sub_w = esw;
    slot->eff_sub_h = esh;
    slot->sub_vram_x = svx;
    slot->sub_vram_y = svy;
    slot->sub_vram_w = svw;
    slot->sub_vram_h = svh;
    pv_unlock();
    return true;
}

size_t tk_prompt_vram_sprite_rule_count(void) {
    pv_lock();
    const size_t cnt = g_pv.sprite_rule_count;
    pv_unlock();
    return cnt;
}

void tk_prompt_vram_set_test_still_crc(TkSceneId still_scene, uint32_t override_crc32) {
    pv_lock();
    if (!g_pv.initialized) {
        (void)tk_prompt_vram_init();
    }
    if (still_scene == TK_SCENE_WARNING) {
        g_pv.warning_crc_override = override_crc32;
    }
    pv_unlock();
}

void tk_prompt_vram_get_stats(TkPromptVramStats *out) {
    if (!out) {
        return;
    }
    pv_lock();
    if (!g_pv.initialized) {
        (void)tk_prompt_vram_init();
    }
    *out = g_pv.stats;
    out->initialized = g_pv.initialized;
    out->enabled = g_pv.enabled;
    out->overrides_installed = g_pv.overrides_installed;
    out->active_scene = g_pv.active_scene;
    out->style_pref = g_pv.style_pref;
    out->effective_set = tk_prompt_resolve_set(g_pv.seat.active_device,
                                               tk_effective_style_pref(),
                                               TK_PROMPT_FLAG_NONE);
    for (int i = 0; i < 4; ++i) {
        out->player_set[i] = tk_prompt_resolve_set(g_pv.has_player[i] ? g_pv.player[i].active_device : g_pv.seat.active_device,
                                                   tk_effective_style_pref(), TK_PROMPT_FLAG_NONE);
    }
    pv_unlock();
}

bool tk_prompt_vram_format_status_json(char *buf, size_t buf_cap, size_t *out_len) {
    TkPromptVramStats s;
    tk_prompt_vram_get_stats(&s);
    const size_t rules = tk_prompt_vram_sprite_rule_count();

    char esc_warn[256];
    tk_json_escape_copy(s.last_warning_text, esc_warn, sizeof(esc_warn));

    const size_t safe_cap = buf ? buf_cap : 0u;
    int n = snprintf(buf, safe_cap,
        "{\"plugin\":\"%s\",\"enabled\":%s,\"scene\":\"%s\",\"style_pref\":%u,"
        "\"effective_set\":%u,\"rules\":%u,\"uploads\":%llu,\"warning_patches\":%llu,"
        "\"sprite_patches\":%llu,\"clut_refreshes\":%llu,\"live_refreshes\":%llu,"
        "\"refused_hash\":%llu,\"refused_scene\":%llu,\"refused_rect\":%llu,"
        "\"refused_stale\":%llu,\"last_crc\":\"0x%08X\","
        "\"warning_prompt\":\"%s\"}",
        TK_PLUGIN_ID_PROMPT_VRAM,
        s.enabled ? "true" : "false",
        tk_scene_name(s.active_scene),
        (unsigned)s.style_pref,
        (unsigned)s.effective_set,
        (unsigned)rules,
        (unsigned long long)s.uploads_inspected,
        (unsigned long long)s.warning_patches,
        (unsigned long long)s.sprite_patches,
        (unsigned long long)s.clut_deferred_refreshes,
        (unsigned long long)s.live_refreshes,
        (unsigned long long)s.refused_hash_mismatch,
        (unsigned long long)s.refused_scene_mismatch,
        (unsigned long long)s.refused_rect_mismatch,
        (unsigned long long)s.refused_stale_live_vram,
        s.last_upload_crc32,
        esc_warn);
    if (n < 0) {
        return false;
    }
    if (out_len) {
        *out_len = (size_t)n;
    }
    return buf && buf_cap > (size_t)n;
}

/* =========================================================================
 * Plugin lifecycle & PSX_MOD_CONSTRUCTOR registration
 * ========================================================================= */

static void tk_prompt_vram_on_session_reset(void) {
    tk_prompt_vram_reset();
}

static void tk_prompt_vram_on_activation(void) {
    (void)tk_prompt_vram_init();
    (void)tk_prompt_vram_install_overrides();
}

static void tk_prompt_vram_on_savestate_loaded(void) {
    /* Drop host residency caches; restored VRAM will re-verify on next upload. */
    tk_prompt_vram_reset();
}

static int tk_cmd_prompts_cb(const char *args, char *reply, int cap) {
    if (!reply || cap <= 0) {
        return -1;
    }
    reply[0] = '\0';
    if (args && strcmp(args, "refresh") == 0) {
        uint32_t n = tk_prompt_vram_refresh_live();
        int w = snprintf(reply, (size_t)cap, "{\"refreshed\":%u}", n);
        reply[cap - 1] = '\0';
        return (w >= 0 && w < cap) ? 0 : -1;
    }
    const bool ok = tk_prompt_vram_format_status_json(reply, (size_t)cap, NULL);
    reply[cap - 1] = '\0';
    return ok ? 0 : -1;
}

PSX_MOD_CONSTRUCTOR(tk_prompt_vram_plugin_register) {
    (void)tk_prompt_vram_init();
    (void)tk_prompt_vram_install_overrides();

    (void)psx_mod_register_session_reset_plugin(TK_PLUGIN_ID_PROMPT_VRAM,
                                                tk_prompt_vram_on_session_reset);
    (void)psx_mod_register_activation_plugin(TK_PLUGIN_ID_PROMPT_VRAM,
                                             tk_prompt_vram_on_activation);
    (void)psx_mod_register_vblank_plugin(TK_PLUGIN_ID_PROMPT_VRAM,
                                         tk_prompt_vram_on_vblank);
    (void)psx_mod_register_savestate_plugin(TK_PLUGIN_ID_PROMPT_VRAM,
                                            tk_prompt_vram_on_savestate_loaded);
    (void)psx_mod_register_command(TK_CMD_PROMPT_VRAM_STATUS, tk_cmd_prompts_cb);
}
