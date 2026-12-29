#ifndef TK_UI_THEME_H
#define TK_UI_THEME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Thrill Kill PC — Shared Visual Theme, Typography & Layout Math
 *
 * Zero-external-dependency C11 module shared between:
 *   - host/ (ThrillKill.exe: first-launch import wizard, progress UI, settings)
 *   - src/  (ThrillKillRuntime.exe: in-game PC SETTINGS overlay & HUD helpers)
 * ============================================================================ */

/* Core Thrill Kill palette hex tokens (Section 04 & Section 07). */
#define TK_HEX_NEAR_BLACK        0x0D0C0Eu
#define TK_HEX_CHARCOAL_PANEL    0x181519u
#define TK_HEX_OXBLOOD_ACCENT    0x7A1822u
#define TK_HEX_OXBLOOD_ACTIVE    0xA82330u
#define TK_HEX_AGED_IVORY        0xE8DFCEu
#define TK_HEX_MUTED_BONE        0xA99F90u
#define TK_HEX_METAL_BORDER      0x4A4346u

#define TK_FOOTER_MAX_ITEMS      12u

typedef struct TkColor {
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t a;
} TkColor;

typedef struct TkColorF {
    float r;
    float g;
    float b;
    float a;
} TkColorF;

typedef struct TkRect {
    float x;
    float y;
    float w;
    float h;
} TkRect;

typedef struct TkInsets {
    float left;
    float top;
    float right;
    float bottom;
} TkInsets;

typedef enum TkThemeVariant {
    TK_THEME_DEFAULT = 0,
    TK_THEME_HIGH_CONTRAST = 1
} TkThemeVariant;

typedef struct TkThemePalette {
    /* Backgrounds & surfaces */
    TkColor bg_canvas;          /* #0D0C0E near-black */
    TkColor bg_scrim;           /* Semi-opaque pause backdrop */
    TkColor panel_bg;           /* #181519 charcoal panel */
    TkColor panel_elevated;     /* Modal / dialog surface */
    TkColor row_hover;          /* Subtle hovered row fill */
    TkColor row_selected;       /* Selected row tinted oxblood */
    TkColor row_disabled;       /* Unavailable / game-only row fill */

    /* Accents & battered-metal borders */
    TkColor accent;             /* #7A1822 oxblood */
    TkColor accent_active;      /* #A82330 active oxblood */
    TkColor accent_pressed;     /* Deep pressed oxblood */
    TkColor border_metal;       /* #4A4346 battered-metal border */
    TkColor border_subtle;      /* Inner divider */
    TkColor border_strong;      /* Emphasized frame edge */

    /* Typography */
    TkColor text_primary;       /* #E8DFCE aged ivory */
    TkColor text_secondary;     /* #A99F90 muted bone */
    TkColor text_disabled;      /* Unavailable setting / muted hint */
    TkColor text_on_accent;     /* High-legibility text on oxblood fill */

    /* High-contrast focus ring */
    TkColor focus_ring_outer;   /* Primary unmistakable outer focus ring */
    TkColor focus_ring_inner;   /* Secondary inner accent ring */
    TkColor focus_ring_shadow;  /* Dark halo separating ring from surface */

    /* Semantic statuses */
    TkColor status_ok;
    TkColor status_warn;
    TkColor status_error;
    TkColor status_unavailable;

    /* Footer / prompt badge enamel tokens */
    TkColor badge_bg;
    TkColor badge_border;
    TkColor badge_text;
    TkColor glyph_a_green;
    TkColor glyph_b_red;
    TkColor glyph_x_blue;
    TkColor glyph_y_yellow;
} TkThemePalette;

typedef struct TkThemeTypography {
    float effective_scale;      /* Combined DPI + UI scale factor */
    float text_scale;           /* Accessibility text multiplier (0.75..1.5) */

    float title_px;             /* "THRILL KILL" / "PC SETTINGS" heading */
    float section_px;           /* Page tabs & section headers */
    float body_px;              /* Setting labels & values */
    float caption_px;           /* Descriptions, hints & footer glyphs */
    float mono_px;              /* Numeric readouts, paths & counters */

    float title_line_h;
    float section_line_h;
    float body_line_h;
    float caption_line_h;
    float mono_line_h;
} TkThemeTypography;

typedef struct TkThemeMetrics {
    float effective_scale;
    float panel_padding;
    float section_gap;
    float row_height;
    float row_gap;
    float border_thickness;
    float focus_ring_thickness;
    float focus_ring_offset;
    float corner_radius;
    float footer_height;
    float badge_height;
    float badge_pad_x;
    float item_gap;
} TkThemeMetrics;

typedef struct TkTheme {
    TkThemeVariant variant;
    TkThemePalette palette;
    TkThemeTypography type;
    TkThemeMetrics metrics;
} TkTheme;

/* Footer glyph visual styling & layout structures */
typedef enum TkGlyphAccent {
    TK_GLYPH_NEUTRAL = 0,
    TK_GLYPH_CONFIRM_A,
    TK_GLYPH_BACK_B,
    TK_GLYPH_ACTION_X,
    TK_GLYPH_ALT_Y,
    TK_GLYPH_BUMPER,
    TK_GLYPH_KEY
} TkGlyphAccent;

typedef enum TkFooterAlign {
    TK_FOOTER_ALIGN_LEFT = 0,
    TK_FOOTER_ALIGN_RIGHT = 1
} TkFooterAlign;

typedef enum TkThemePromptStyle {
    TK_THEME_PROMPT_XBOX = 0,
    TK_THEME_PROMPT_PLAYSTATION = 1,
    TK_THEME_PROMPT_NINTENDO = 2,
    TK_THEME_PROMPT_KEYBOARD = 3
} TkThemePromptStyle;

typedef struct TkFooterGlyphItem {
    const char *glyph;          /* Button cap text, e.g. "A", "B", "LB/RB", "F1" */
    const char *action;         /* Action label, e.g. "Apply", "Back" */
    TkGlyphAccent accent;
    TkFooterAlign align;
} TkFooterGlyphItem;

typedef struct TkFooterGlyphSlot {
    TkRect item_rect;           /* Bounding box of badge + action text */
    TkRect badge_rect;          /* Button/key cap pill */
    TkRect label_rect;          /* Action text box */
    TkColor badge_fill;
    TkColor badge_border;
    TkColor badge_text;
    TkColor label_text;
    bool visible;               /* False if dropped due to tight width */
} TkFooterGlyphSlot;

typedef struct TkFooterBarLayout {
    TkRect bar_rect;            /* Full footer bar rectangle */
    TkRect divider_rect;        /* Top 1-2px metal divider rule */
    size_t count;
    size_t visible_count;
    TkFooterGlyphSlot slots[TK_FOOTER_MAX_ITEMS];
} TkFooterBarLayout;

/* Optional caller text width callback (returns width in pixels for `text` at `px_size`).
 * Pass NULL to use built-in deterministic proportional width estimation. */
typedef float (*TkTextMeasureFn)(const char *text, float px_size, void *user_data);

/* Section 04 Progress UI stages */
typedef enum TkImportStage {
    TK_IMPORT_STAGE_CHOOSE = 0,
    TK_IMPORT_STAGE_VERIFY_TRACKS,
    TK_IMPORT_STAGE_PREPARE,
    TK_IMPORT_STAGE_COMPILE,
    TK_IMPORT_STAGE_CHECK,
    TK_IMPORT_STAGE_PLAY,
    TK_IMPORT_STAGE_COUNT
} TkImportStage;

/* ---- Color helpers ---- */

TkColor  tk_color_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a);
TkColor  tk_color_hex(uint32_t rgb_hex, uint8_t a);
TkColor  tk_color_blend(TkColor dst, TkColor src, float t);
float    tk_color_relative_luminance(TkColor c);
float    tk_color_contrast_ratio(TkColor a, TkColor b);

/* ---- Palette, typography & complete theme construction ---- */

void tk_theme_get_palette(TkThemeVariant variant, TkThemePalette *out_palette);

void tk_theme_compute_typography(float viewport_w,
                                 float viewport_h,
                                 float dpi_scale,
                                 float ui_scale,
                                 float text_scale,
                                 TkThemeTypography *out_type);

void tk_theme_compute_metrics(const TkThemeTypography *type,
                              TkThemeVariant variant,
                              TkThemeMetrics *out_metrics);

void tk_theme_build(TkTheme *out_theme,
                    TkThemeVariant variant,
                    float viewport_w,
                    float viewport_h,
                    float dpi_scale,
                    float ui_scale,
                    float text_scale);

/* ---- Safe-area & aspect-fit layout math ---- */

/* Computes pixel safe-area rect inside `(viewport_w, viewport_h)` for `safe_area_pct` (0..10%). */
TkRect tk_theme_compute_safe_area(float viewport_w,
                                  float viewport_h,
                                  float safe_area_pct,
                                  TkInsets *out_insets);

/* Combines safe_area_pct and hud_inset_pct (each clamped to 0..10%, total capped at 15%). */
TkRect tk_theme_compute_hud_bounds(float viewport_w,
                                   float viewport_h,
                                   float safe_area_pct,
                                   float hud_inset_pct,
                                   TkInsets *out_insets);

/* Fits `target_aspect` (e.g. 16.0f/9.0f or 4.0f/3.0f) cleanly inside `(viewport_w, viewport_h)`
 * without stretching, centered with pixel-rounded boundaries. */
TkRect tk_theme_fit_aspect(float viewport_w, float viewport_h, float target_aspect);

/* Computes centered panel rect inside `safe_rect` constrained to `[min_w..max_w]` & `[min_h..max_h]`. */
TkRect tk_theme_center_panel(TkRect safe_rect,
                             float preferred_w,
                             float preferred_h,
                             float min_w,
                             float min_h);

/* ---- Footer glyph bar layout helpers ---- */

void tk_theme_layout_footer_bar(const TkTheme *theme,
                                TkRect container_rect,
                                const TkFooterGlyphItem *items,
                                size_t item_count,
                                TkTextMeasureFn measure_fn,
                                void *measure_user_data,
                                TkFooterBarLayout *out_layout);

/* Populates canonical PC SETTINGS footer items for the selected prompt legend.
 * Returns number of items written (up to `max_items`). */
size_t tk_theme_fill_settings_footer(TkThemePromptStyle style,
                                     bool preview_active,
                                     TkFooterGlyphItem *out_items,
                                     size_t max_items);

/* Returns human-readable label for Section 04 Progress UI stages. */
const char *tk_theme_import_stage_label(TkImportStage stage);

#ifdef __cplusplus
}
#endif

#endif /* TK_UI_THEME_H */
