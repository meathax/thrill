/*
 * tk_prompt_glyphs.h — Thrill Kill PC Controller Prompt Art & Inverse Glyph Resolver.
 *
 * Implements Section 06 ("Replace guest prompts throughout"):
 *   - Maps (PS1 logical button bitmask, active seat binding table,
 *     guest control-menu remap, prompt style preference) -> resolved physical prompt glyph(s).
 *   - Explicitly preserves semantic distinction between simultaneous chords
 *     (TK_PROMPT_COMBINE_CHORD, e.g. "X + A" at warning) and ordered sequences
 *     (TK_PROMPT_COMBINE_SEQUENCE, e.g. "X -> A").
 *   - Defaults to Xbox prompts on all gamepads; supports Auto, PlayStation,
 *     Nintendo, Keyboard, and High Contrast monochrome legends.
 *   - Includes an embedded 1x (32px) RGBA atlas plus a zero-dependency pure-C
 *     PNG loader for high-DPI 2x (64px) and 4x (128px) atlases.
 *   - Software RGBA8888 and PS1 ABGR1555 blitter/compositor with alpha blending,
 *     fade opacity/brightness scaling, and local background mask reconstruction.
 */

#ifndef TK_PROMPT_GLYPHS_H
#define TK_PROMPT_GLYPHS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * 1. PS1 Digital Pad Bitmasks (matches psxrecomp/runtime/include/sio.h)
 *
 * Note: SIO wire words are active-low (0 = pressed). Prompt specs and masks in
 * this API are active-high (1 = button included/pressed). Use the inline
 * conversion helpers below when bridging to/from SIO words.
 * ============================================================================ */

#define TK_PSX_BIT_SELECT   ((uint16_t)(1u << 0))
#define TK_PSX_BIT_L3       ((uint16_t)(1u << 1))
#define TK_PSX_BIT_R3       ((uint16_t)(1u << 2))
#define TK_PSX_BIT_START    ((uint16_t)(1u << 3))
#define TK_PSX_BIT_UP       ((uint16_t)(1u << 4))
#define TK_PSX_BIT_RIGHT    ((uint16_t)(1u << 5))
#define TK_PSX_BIT_DOWN     ((uint16_t)(1u << 6))
#define TK_PSX_BIT_LEFT     ((uint16_t)(1u << 7))
#define TK_PSX_BIT_L2       ((uint16_t)(1u << 8))
#define TK_PSX_BIT_R2       ((uint16_t)(1u << 9))
#define TK_PSX_BIT_L1       ((uint16_t)(1u << 10))
#define TK_PSX_BIT_R1       ((uint16_t)(1u << 11))
#define TK_PSX_BIT_TRIANGLE ((uint16_t)(1u << 12))
#define TK_PSX_BIT_CIRCLE   ((uint16_t)(1u << 13))
#define TK_PSX_BIT_CROSS    ((uint16_t)(1u << 14))
#define TK_PSX_BIT_SQUARE   ((uint16_t)(1u << 15))

/* Canonical Thrill Kill compound bitmasks */
#define TK_PSX_MASK_WARNING_CHORD     ((uint16_t)(TK_PSX_BIT_SQUARE | TK_PSX_BIT_CROSS))
#define TK_PSX_MASK_DPAD_ALL          ((uint16_t)(TK_PSX_BIT_UP | TK_PSX_BIT_DOWN | TK_PSX_BIT_LEFT | TK_PSX_BIT_RIGHT))
#define TK_PSX_MASK_PC_SETTINGS_CHORD ((uint16_t)(TK_PSX_BIT_L3 | TK_PSX_BIT_R3))

typedef enum TkPsxButtonIndex {
    TK_PSX_BTN_SELECT = 0,
    TK_PSX_BTN_L3 = 1,
    TK_PSX_BTN_R3 = 2,
    TK_PSX_BTN_START = 3,
    TK_PSX_BTN_UP = 4,
    TK_PSX_BTN_RIGHT = 5,
    TK_PSX_BTN_DOWN = 6,
    TK_PSX_BTN_LEFT = 7,
    TK_PSX_BTN_L2 = 8,
    TK_PSX_BTN_R2 = 9,
    TK_PSX_BTN_L1 = 10,
    TK_PSX_BTN_R1 = 11,
    TK_PSX_BTN_TRIANGLE = 12,
    TK_PSX_BTN_CIRCLE = 13,
    TK_PSX_BTN_CROSS = 14,
    TK_PSX_BTN_SQUARE = 15,
    TK_PSX_BTN_COUNT = 16
} TkPsxButtonIndex;

#ifdef __cplusplus
#define TK_PROMPT_INLINE inline
#else
#define TK_PROMPT_INLINE static inline
#endif

TK_PROMPT_INLINE uint16_t tk_psx_mask_from_sio_word(uint16_t sio_active_low) {
    return (uint16_t)(~sio_active_low);
}

TK_PROMPT_INLINE uint16_t tk_psx_sio_word_from_mask(uint16_t active_high_mask) {
    return (uint16_t)(~active_high_mask);
}

/* ============================================================================
 * 2. Prompt Sets, Style Preferences, Devices & Physical Controls
 * ============================================================================ */

typedef enum TkPromptAtlasSet {
    TK_PROMPT_SET_XBOX = 0,          /* Default on all pads */
    TK_PROMPT_SET_PLAYSTATION = 1,
    TK_PROMPT_SET_NINTENDO = 2,
    TK_PROMPT_SET_HIGH_CONTRAST = 3,
    TK_PROMPT_SET_KEYBOARD = 4,
    TK_PROMPT_SET_COUNT = 5
} TkPromptAtlasSet;

typedef enum TkPromptStylePref {
    TK_PROMPT_STYLE_XBOX = 0,        /* Default: Xbox on all pads, Keyboard on keyboard-only seat */
    TK_PROMPT_STYLE_AUTO = 1,        /* Match active seat's connected physical device */
    TK_PROMPT_STYLE_PLAYSTATION = 2,
    TK_PROMPT_STYLE_NINTENDO = 3,
    TK_PROMPT_STYLE_KEYBOARD = 4,
    TK_PROMPT_STYLE_HIGH_CONTRAST = 5
} TkPromptStylePref;

typedef enum TkInputDeviceKind {
    TK_INPUT_DEVICE_XBOX = 0,
    TK_INPUT_DEVICE_PLAYSTATION = 1,
    TK_INPUT_DEVICE_NINTENDO = 2,
    TK_INPUT_DEVICE_GENERIC_PAD = 3,
    TK_INPUT_DEVICE_KEYBOARD = 4
} TkInputDeviceKind;

/* SDL3-aligned positional gamepad controls (indices 0..17 match atlas cols 0..17) */
typedef enum TkPhysicalPadControl {
    TK_PHYS_PAD_NONE = -1,
    TK_PHYS_PAD_SOUTH = 0,       /* Xbox A / PS Cross / Nintendo B */
    TK_PHYS_PAD_EAST = 1,        /* Xbox B / PS Circle / Nintendo A */
    TK_PHYS_PAD_WEST = 2,        /* Xbox X / PS Square / Nintendo Y */
    TK_PHYS_PAD_NORTH = 3,       /* Xbox Y / PS Triangle / Nintendo X */
    TK_PHYS_PAD_LB = 4,
    TK_PHYS_PAD_RB = 5,
    TK_PHYS_PAD_LT = 6,
    TK_PHYS_PAD_RT = 7,
    TK_PHYS_PAD_MENU = 8,        /* Start / Plus */
    TK_PHYS_PAD_VIEW = 9,        /* Select / Minus */
    TK_PHYS_PAD_LS = 10,         /* Left stick click (L3) */
    TK_PHYS_PAD_RS = 11,         /* Right stick click (R3) */
    TK_PHYS_PAD_LS_RS_CHORD = 12,/* Compound stick-click chord icon */
    TK_PHYS_PAD_DPAD_UP = 13,
    TK_PHYS_PAD_DPAD_DOWN = 14,
    TK_PHYS_PAD_DPAD_LEFT = 15,
    TK_PHYS_PAD_DPAD_RIGHT = 16,
    TK_PHYS_PAD_DPAD_ALL = 17,
    TK_PHYS_PAD_COUNT = 18
} TkPhysicalPadControl;

/* Keyboard keys with authored prompt keycaps (indices 0..29) */
typedef enum TkPhysicalKey {
    TK_PHYS_KEY_NONE = -1,
    TK_PHYS_KEY_ENTER = 0,
    TK_PHYS_KEY_ESC = 1,
    TK_PHYS_KEY_F1 = 2,
    TK_PHYS_KEY_SPACE = 3,
    TK_PHYS_KEY_TAB = 4,
    TK_PHYS_KEY_SHIFT = 5,
    TK_PHYS_KEY_UP = 6,
    TK_PHYS_KEY_DOWN = 7,
    TK_PHYS_KEY_LEFT = 8,
    TK_PHYS_KEY_RIGHT = 9,
    TK_PHYS_KEY_ARROWS_ALL = 10,
    TK_PHYS_KEY_W = 11,
    TK_PHYS_KEY_A = 12,
    TK_PHYS_KEY_S = 13,
    TK_PHYS_KEY_D = 14,
    TK_PHYS_KEY_Z = 15,
    TK_PHYS_KEY_X = 16,
    TK_PHYS_KEY_C = 17,
    TK_PHYS_KEY_V = 18,
    TK_PHYS_KEY_J = 19,
    TK_PHYS_KEY_K = 20,
    TK_PHYS_KEY_L = 21,
    TK_PHYS_KEY_I = 22,
    TK_PHYS_KEY_Q = 23,
    TK_PHYS_KEY_E = 24,
    TK_PHYS_KEY_U = 25,
    TK_PHYS_KEY_O = 26,
    TK_PHYS_KEY_R = 27,
    TK_PHYS_KEY_T = 28,
    TK_PHYS_KEY_Y = 29,
    TK_PHYS_KEY_COUNT = 30
} TkPhysicalKey;

/* Bridge standard SDL3/USB-HID scancodes to TkPhysicalKey (returns TK_PHYS_KEY_NONE if unmapped). */
TkPhysicalKey tk_prompt_key_from_sdl_scancode(int sdl_scancode);

/* A key's name for a key cap: "K", "F6", "BKSP", "NUM 4", "KEY 200"; "" for 0. Returns out. */
#define TK_PROMPT_KEY_NAME 16
const char *tk_prompt_key_name(int sdl_scancode, char out[TK_PROMPT_KEY_NAME]);
/* The scancode of a name as SDL writes it ("F6", "Keypad 4", "Left Ctrl") or as above; 0 = no such key. */
int tk_prompt_scancode_from_name(const char *name);

/* ============================================================================
 * 3. Atlas Glyph IDs (108 glyphs in an 18x6 grid, matching tk_prompts_manifest.json)
 * ============================================================================ */

typedef enum TkPromptGlyphId {
    TK_GLYPH_NONE = -1,

    /* Row 0: TK_PROMPT_SET_XBOX (0..17) */
    TK_GLYPH_XBOX_A = 0,
    TK_GLYPH_XBOX_B = 1,
    TK_GLYPH_XBOX_X = 2,
    TK_GLYPH_XBOX_Y = 3,
    TK_GLYPH_XBOX_LB = 4,
    TK_GLYPH_XBOX_RB = 5,
    TK_GLYPH_XBOX_LT = 6,
    TK_GLYPH_XBOX_RT = 7,
    TK_GLYPH_XBOX_MENU = 8,
    TK_GLYPH_XBOX_VIEW = 9,
    TK_GLYPH_XBOX_LS = 10,
    TK_GLYPH_XBOX_RS = 11,
    TK_GLYPH_XBOX_L3_R3 = 12,
    TK_GLYPH_XBOX_DPAD_UP = 13,
    TK_GLYPH_XBOX_DPAD_DOWN = 14,
    TK_GLYPH_XBOX_DPAD_LEFT = 15,
    TK_GLYPH_XBOX_DPAD_RIGHT = 16,
    TK_GLYPH_XBOX_DPAD_ALL = 17,

    /* Row 1: TK_PROMPT_SET_PLAYSTATION (18..35) */
    TK_GLYPH_PS_CROSS = 18,
    TK_GLYPH_PS_CIRCLE = 19,
    TK_GLYPH_PS_SQUARE = 20,
    TK_GLYPH_PS_TRIANGLE = 21,
    TK_GLYPH_PS_L1 = 22,
    TK_GLYPH_PS_R1 = 23,
    TK_GLYPH_PS_L2 = 24,
    TK_GLYPH_PS_R2 = 25,
    TK_GLYPH_PS_START = 26,
    TK_GLYPH_PS_SELECT = 27,
    TK_GLYPH_PS_L3 = 28,
    TK_GLYPH_PS_R3 = 29,
    TK_GLYPH_PS_L3_R3 = 30,
    TK_GLYPH_PS_DPAD_UP = 31,
    TK_GLYPH_PS_DPAD_DOWN = 32,
    TK_GLYPH_PS_DPAD_LEFT = 33,
    TK_GLYPH_PS_DPAD_RIGHT = 34,
    TK_GLYPH_PS_DPAD_ALL = 35,

    /* Row 2: TK_PROMPT_SET_NINTENDO (36..53) */
    TK_GLYPH_NIN_B = 36,
    TK_GLYPH_NIN_A = 37,
    TK_GLYPH_NIN_Y = 38,
    TK_GLYPH_NIN_X = 39,
    TK_GLYPH_NIN_L = 40,
    TK_GLYPH_NIN_R = 41,
    TK_GLYPH_NIN_ZL = 42,
    TK_GLYPH_NIN_ZR = 43,
    TK_GLYPH_NIN_PLUS = 44,
    TK_GLYPH_NIN_MINUS = 45,
    TK_GLYPH_NIN_LS = 46,
    TK_GLYPH_NIN_RS = 47,
    TK_GLYPH_NIN_L3_R3 = 48,
    TK_GLYPH_NIN_DPAD_UP = 49,
    TK_GLYPH_NIN_DPAD_DOWN = 50,
    TK_GLYPH_NIN_DPAD_LEFT = 51,
    TK_GLYPH_NIN_DPAD_RIGHT = 52,
    TK_GLYPH_NIN_DPAD_ALL = 53,

    /* Row 3: TK_PROMPT_SET_HIGH_CONTRAST (54..71) */
    TK_GLYPH_HC_A = 54,
    TK_GLYPH_HC_B = 55,
    TK_GLYPH_HC_X = 56,
    TK_GLYPH_HC_Y = 57,
    TK_GLYPH_HC_LB = 58,
    TK_GLYPH_HC_RB = 59,
    TK_GLYPH_HC_LT = 60,
    TK_GLYPH_HC_RT = 61,
    TK_GLYPH_HC_MENU = 62,
    TK_GLYPH_HC_VIEW = 63,
    TK_GLYPH_HC_LS = 64,
    TK_GLYPH_HC_RS = 65,
    TK_GLYPH_HC_L3_R3 = 66,
    TK_GLYPH_HC_DPAD_UP = 67,
    TK_GLYPH_HC_DPAD_DOWN = 68,
    TK_GLYPH_HC_DPAD_LEFT = 69,
    TK_GLYPH_HC_DPAD_RIGHT = 70,
    TK_GLYPH_HC_DPAD_ALL = 71,

    /* Row 4: TK_PROMPT_SET_KEYBOARD Part 1 (72..89) */
    TK_GLYPH_KEY_ENTER = 72,
    TK_GLYPH_KEY_ESC = 73,
    TK_GLYPH_KEY_F1 = 74,
    TK_GLYPH_KEY_SPACE = 75,
    TK_GLYPH_KEY_TAB = 76,
    TK_GLYPH_KEY_SHIFT = 77,
    TK_GLYPH_KEY_UP = 78,
    TK_GLYPH_KEY_DOWN = 79,
    TK_GLYPH_KEY_LEFT = 80,
    TK_GLYPH_KEY_RIGHT = 81,
    TK_GLYPH_KEY_ARROWS_ALL = 82,
    TK_GLYPH_KEY_W = 83,
    TK_GLYPH_KEY_A = 84,
    TK_GLYPH_KEY_S = 85,
    TK_GLYPH_KEY_D = 86,
    TK_GLYPH_KEY_Z = 87,
    TK_GLYPH_KEY_X = 88,
    TK_GLYPH_KEY_C = 89,

    /* Row 5: TK_PROMPT_SET_KEYBOARD Part 2 (90..101) + Combiners (102..107) */
    TK_GLYPH_KEY_V = 90,
    TK_GLYPH_KEY_J = 91,
    TK_GLYPH_KEY_K = 92,
    TK_GLYPH_KEY_L = 93,
    TK_GLYPH_KEY_I = 94,
    TK_GLYPH_KEY_Q = 95,
    TK_GLYPH_KEY_E = 96,
    TK_GLYPH_KEY_U = 97,
    TK_GLYPH_KEY_O = 98,
    TK_GLYPH_KEY_R = 99,
    TK_GLYPH_KEY_T = 100,
    TK_GLYPH_KEY_Y = 101,

    TK_GLYPH_COMBINE_PLUS = 102,
    TK_GLYPH_COMBINE_ARROW = 103,
    TK_GLYPH_COMBINE_SLASH = 104,
    TK_GLYPH_HC_COMBINE_PLUS = 105,
    TK_GLYPH_HC_COMBINE_ARROW = 106,
    TK_GLYPH_HC_COMBINE_SLASH = 107,

    TK_GLYPH_COUNT = 108,

    /* Keys without a cell: TK_GLYPH_KEYCAP_BASE + SDL scancode. They are drawn as a blank key cap with
     * the key's name, by the blitters below only; the atlas files know nothing of them. */
    TK_GLYPH_KEYCAP_BASE = 256,
    TK_GLYPH_KEYCAP_END = 256 + 512
} TkPromptGlyphId;

typedef struct TkPromptGlyphInfo {
    TkPromptGlyphId id;
    TkPromptAtlasSet set;
    int col;
    int row;
    float u0, v0, u1, v1;
    const char *label;
    const char *slug;
} TkPromptGlyphInfo;

int tk_prompt_glyph_info(TkPromptGlyphId id, TkPromptGlyphInfo *out);
const char *tk_prompt_glyph_label(TkPromptGlyphId id);
TkPromptGlyphId tk_prompt_glyph_for_pad_control(TkPromptAtlasSet set, TkPhysicalPadControl ctrl);
TkPromptGlyphId tk_prompt_glyph_for_key(TkPhysicalKey key);
/* Its cell, or the labelled key cap; TK_GLYPH_NONE for 0. */
TkPromptGlyphId tk_prompt_glyph_for_scancode(int sdl_scancode);

/* ============================================================================
 * 4. Active Seat Binding Table & Guest Control-Menu Remap
 * ============================================================================ */

typedef struct TkPromptSeatBindings {
    TkInputDeviceKind active_device;
    /* Forward binding maps: physical control -> active-high PS1 bit(s) */
    uint16_t pad_to_psx[TK_PHYS_PAD_COUNT];
    uint16_t key_to_psx[TK_PHYS_KEY_COUNT];
    /* Host-only PC SETTINGS shortcut bindings */
    TkPhysicalPadControl pc_settings_pad_a;
    TkPhysicalPadControl pc_settings_pad_b;
    TkPhysicalKey pc_settings_key;
    /* SDL scancode bound to PS1 bit n, for keys that key_to_psx has no place for; 0 = none */
    uint16_t key_scan[TK_PSX_BTN_COUNT];
} TkPromptSeatBindings;

typedef struct TkGuestControlMap {
    /* logical_to_hw_bit[logical_btn] = PS1 hardware SIO bit that invokes logical_btn
     * under the guest Options -> Controller configuration. */
    uint16_t logical_to_hw_bit[TK_PSX_BTN_COUNT];
} TkGuestControlMap;

void tk_prompt_seat_bindings_init_default(TkPromptSeatBindings *out, TkInputDeviceKind device);
void tk_prompt_seat_bind_pad(TkPromptSeatBindings *b, TkPhysicalPadControl phys, uint16_t psx_mask);
void tk_prompt_seat_swap_pad_controls(TkPromptSeatBindings *b, TkPhysicalPadControl a, TkPhysicalPadControl c);
void tk_prompt_seat_bind_key(TkPromptSeatBindings *b, TkPhysicalKey key, uint16_t psx_mask);

/* Forward evaluators (for live input pipeline & round-trip verification) */
uint16_t tk_prompt_seat_eval_pad(const TkPromptSeatBindings *b, uint32_t held_phys_pad_bits);
uint16_t tk_prompt_seat_eval_keys(const TkPromptSeatBindings *b, uint64_t held_phys_key_bits);

void tk_guest_control_map_init_identity(TkGuestControlMap *m);
void tk_guest_control_map_swap(TkGuestControlMap *m, TkPsxButtonIndex a, TkPsxButtonIndex b);
uint16_t tk_guest_control_map_eval_hw_to_logical(const TkGuestControlMap *m, uint16_t sio_active_high_mask);

/* ============================================================================
 * 5. Semantic Prompt Specification & Inverse Resolver
 * ============================================================================ */

typedef enum TkPromptCombineMode {
    TK_PROMPT_COMBINE_SINGLE = 0,
    TK_PROMPT_COMBINE_CHORD = 1,       /* Simultaneous hold/press: e.g. X + A */
    TK_PROMPT_COMBINE_SEQUENCE = 2,    /* Ordered sequence:        e.g. X -> A */
    TK_PROMPT_COMBINE_ALTERNATIVE = 3  /* Either option:           e.g. F1 / LS+RS */
} TkPromptCombineMode;

typedef enum TkPromptHostAction {
    TK_HOST_ACTION_PC_SETTINGS = 0,
    TK_HOST_ACTION_UI_CONFIRM = 1,
    TK_HOST_ACTION_UI_BACK = 2,
    TK_HOST_ACTION_UI_PAGE_PREV = 3,
    TK_HOST_ACTION_UI_PAGE_NEXT = 4
} TkPromptHostAction;

enum {
    TK_PROMPT_FLAG_NONE              = 0u,
    TK_PROMPT_FLAG_RAW_SIO_BITS      = (1u << 0), /* Bypass guest Options remap (e.g. Warning screen) */
    TK_PROMPT_FLAG_COMPACT_COMPOUNDS = (1u << 1), /* Use compound glyphs for L3+R3 and 4-way D-Pad */
    TK_PROMPT_FLAG_FORCE_PREF_SET    = (1u << 2)  /* Force preferred gamepad set even on keyboard seat */
};

#define TK_PROMPT_MAX_STEPS           8u
#define TK_PROMPT_MAX_RESOLVED_GLYPHS 16u
#define TK_PROMPT_MAX_TOKENS          32u

typedef struct TkPromptSpec {
    TkPromptCombineMode combine;
    uint32_t flags;
    size_t step_count;
    uint16_t step_masks[TK_PROMPT_MAX_STEPS];
} TkPromptSpec;

typedef enum TkPromptTokenKind {
    TK_PROMPT_TOKEN_GLYPH = 0,
    TK_PROMPT_TOKEN_CHORD_PLUS = 1,
    TK_PROMPT_TOKEN_SEQ_ARROW = 2,
    TK_PROMPT_TOKEN_ALT_SLASH = 3
} TkPromptTokenKind;

typedef struct TkPromptToken {
    TkPromptTokenKind kind;
    TkPromptGlyphId glyph;
} TkPromptToken;

typedef struct TkPromptResolved {
    TkPromptAtlasSet resolved_set;
    TkPromptCombineMode combine;
    int has_unbound;
    size_t glyph_count;
    TkPromptGlyphId glyphs[TK_PROMPT_MAX_RESOLVED_GLYPHS];
    size_t token_count;
    TkPromptToken tokens[TK_PROMPT_MAX_TOKENS];
    char accessible_text[128];
} TkPromptResolved;

TkPromptAtlasSet tk_prompt_resolve_set(TkInputDeviceKind active_device,
                                  TkPromptStylePref pref,
                                  uint32_t flags);

int tk_prompt_resolve_mask(uint16_t psx_logical_mask,
                           TkPromptCombineMode combine,
                           const TkPromptSeatBindings *seat,
                           const TkGuestControlMap *guest_map,
                           TkPromptStylePref pref,
                           uint32_t flags,
                           TkPromptResolved *out);

int tk_prompt_resolve_spec(const TkPromptSpec *spec,
                           const TkPromptSeatBindings *seat,
                           const TkGuestControlMap *guest_map,
                           TkPromptStylePref pref,
                           TkPromptResolved *out);

int tk_prompt_resolve_host_action(TkPromptHostAction action,
                                  const TkPromptSeatBindings *seat,
                                  TkPromptStylePref pref,
                                  uint32_t flags,
                                  TkPromptResolved *out);

/* ============================================================================
 * 6. Atlas Loader (Embedded 1x + Pure-C Runtime PNG Loader for 1x/2x/4x)
 * ============================================================================ */

typedef enum TkPromptAtlasTier {
    TK_ATLAS_TIER_1X = 0, /* 32px cells  (576x192) */
    TK_ATLAS_TIER_2X = 1, /* 64px cells  (1152x384) */
    TK_ATLAS_TIER_4X = 2, /* 128px cells (2304x768) */
    TK_ATLAS_TIER_COUNT = 3
} TkPromptAtlasTier;

typedef struct TkPromptAtlasImage {
    uint8_t *rgba;
    uint32_t width;
    uint32_t height;
    uint32_t cell_px;
} TkPromptAtlasImage;

typedef struct TkPromptAtlas {
    TkPromptAtlasImage tiers[TK_ATLAS_TIER_COUNT];
    TkPromptAtlasImage keycap;   /* a blank key cap, one cell */
    TkPromptAtlasImage letters;  /* distance fields of the letters for its name */
} TkPromptAtlas;

int tk_prompt_atlas_init_embedded(TkPromptAtlas *atlas);
int tk_prompt_atlas_load_png_memory(TkPromptAtlas *atlas,
                                    TkPromptAtlasTier tier,
                                    const uint8_t *png_data,
                                    size_t png_size);
int tk_prompt_atlas_load_png_file(TkPromptAtlas *atlas,
                                  TkPromptAtlasTier tier,
                                  const char *png_path);
int tk_prompt_atlas_load_dir(TkPromptAtlas *atlas, const char *prompts_dir);
void tk_prompt_atlas_free(TkPromptAtlas *atlas);

/* Returns pointer to top-left RGBA pixel of glyph in requested (or fallback) tier. */
const uint8_t *tk_prompt_atlas_get_glyph_pixels(const TkPromptAtlas *atlas,
                                                TkPromptAtlasTier preferred_tier,
                                                TkPromptGlyphId glyph,
                                                uint32_t *out_cell_px,
                                                uint32_t *out_stride_bytes);

/* ============================================================================
 * 7. Software RGBA8888 & PS1 ABGR1555 Blitter / Background Mask Reconstructor
 * ============================================================================ */

typedef struct TkRgbaSurface {
    uint8_t *pixels;
    int width;
    int height;
    int stride_bytes;
} TkRgbaSurface;

typedef struct TkPsx1555Surface {
    uint16_t *pixels;
    int width;
    int height;
    int stride_pixels;
} TkPsx1555Surface;

typedef enum TkBgReconMode {
    TK_BG_RECON_NONE = 0,
    TK_BG_RECON_SOLID = 1,
    TK_BG_RECON_BORDER_BILINEAR = 2,   /* Smooth Coons-patch border interpolation */
    TK_BG_RECON_BORDER_HORIZONTAL = 3, /* Interpolate left <-> right clean borders */
    TK_BG_RECON_BORDER_VERTICAL = 4,   /* Interpolate top <-> bottom clean borders */
    TK_BG_RECON_INPAINT_RING = 5       /* Radial clean-ring interpolation for circular icons */
} TkBgReconMode;

typedef struct TkBgReconParams {
    TkBgReconMode mode;
    int x;
    int y;
    int w;
    int h;
    int feather_px;        /* Soft edge feathering (0 = crisp mask) */
    int elliptical_mask;   /* 0 = rectangle, 1 = inscribed ellipse */
    float strength;        /* 0.0..1.0 blend strength (1.0 = full replacement) */
    uint8_t solid_rgba[4]; /* Used for TK_BG_RECON_SOLID */
} TkBgReconParams;

typedef struct TkPromptBlitParams {
    float opacity;           /* 0.0..1.0 alpha fade multiplier */
    float brightness;        /* 0.0..1.0 RGB luminance scaling (for PS1 fade-to-black stills) */
    uint8_t tint_r;          /* 0..255 (255 = neutral) */
    uint8_t tint_g;
    uint8_t tint_b;
    int preserve_dest_alpha; /* 1 = keep dst alpha unchanged (opaque framebuffers) */
    int psx_stp_mode;        /* 0 = clear STP, 1 = set STP on painted pixels, 2 = preserve dst STP */
    float texel_aspect;      /* how wide a destination pixel is shown against its height; 0 = 1. A labelled
                              * key cap grows wide instead of being stretched. */
    int   name_only;         /* only the name (LB, L2, F12) in bright letters as high as the rectangle: for two
                              * colours, or on a button that is drawn already. The blit answers 0 and draws
                              * nothing when the name is no word of capitals and digits */
} TkPromptBlitParams;

TkPromptBlitParams tk_prompt_blit_params_default(void);

/* Shown width over height a glyph wants: 1, and up to 1.5 for a key cap with a long name. */
float tk_prompt_glyph_aspect(TkPromptGlyphId glyph);

/* What a glyph fills of its cell: left, top, right, bottom as shares of the cell. */
int tk_prompt_glyph_box(const TkPromptAtlas *atlas, TkPromptGlyphId glyph, float box[4]);

int tk_prompt_reconstruct_bg_rgba(TkRgbaSurface *dst, const TkBgReconParams *params);
int tk_prompt_reconstruct_bg_psx1555(TkPsx1555Surface *dst,
                                     const TkBgReconParams *params,
                                     int psx_stp_mode);

int tk_prompt_blit_glyph_rgba(const TkPromptAtlas *atlas,
                              TkPromptGlyphId glyph,
                              TkRgbaSurface *dst,
                              int dst_x, int dst_y,
                              int dst_w, int dst_h,
                              const TkPromptBlitParams *params);

/* A word of capitals and digits in the letters of the key caps, filling the height of the rectangle, and how
 * wide it is shown when it is 1 high. */
float tk_prompt_word_aspect(const char *word);
int tk_prompt_blit_word_rgba(const TkPromptAtlas *atlas, const char *word, TkRgbaSurface *dst,
                             int dst_x, int dst_y, int dst_w, int dst_h, const TkPromptBlitParams *params);

int tk_prompt_blit_glyph_psx1555(const TkPromptAtlas *atlas,
                                 TkPromptGlyphId glyph,
                                 TkPsx1555Surface *dst,
                                 int dst_x, int dst_y,
                                 int dst_w, int dst_h,
                                 const TkPromptBlitParams *params);

int tk_prompt_measure_run(const TkPromptResolved *resolved,
                          int glyph_px,
                          int spacing_px,
                          int *out_width,
                          int *out_height);

/* The width of the same run of glyph_px high glyphs where a pixel is shown texel_aspect times as wide as high. */
int tk_prompt_run_width(const TkPromptResolved *resolved, int glyph_px, int spacing_px, float texel_aspect);

int tk_prompt_compose_run_rgba(const TkPromptAtlas *atlas,
                               const TkPromptResolved *resolved,
                               TkRgbaSurface *dst,
                               int box_x, int box_y,
                               int box_w, int box_h,
                               int glyph_px,
                               int spacing_px,
                               const TkPromptBlitParams *blit_params,
                               const TkBgReconParams *bg_recon_or_null);

int tk_prompt_compose_run_psx1555(const TkPromptAtlas *atlas,
                                  const TkPromptResolved *resolved,
                                  TkPsx1555Surface *dst,
                                  int box_x, int box_y,
                                  int box_w, int box_h,
                                  int glyph_px,
                                  int spacing_px,
                                  const TkPromptBlitParams *blit_params,
                                  const TkBgReconParams *bg_recon_or_null);

#ifdef __cplusplus
}
#endif

#endif /* TK_PROMPT_GLYPHS_H */
