#include "tk_theme.h"

#include <math.h>
#include <string.h>

static float tk_clampf(float v, float lo, float hi) {
    if (!isfinite(v)) {
        return lo;
    }
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static float tk_roundf(float v) {
    return floorf(v + 0.5f);
}

static uint8_t tk_float_to_u8(float v) {
    float clamped = tk_clampf(v, 0.0f, 1.0f);
    return (uint8_t)tk_roundf(clamped * 255.0f);
}

/* ---- Color helpers ---- */

TkColor tk_color_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    TkColor c = { r, g, b, a };
    return c;
}

TkColor tk_color_hex(uint32_t rgb_hex, uint8_t a) {
    TkColor c;
    c.r = (uint8_t)((rgb_hex >> 16) & 0xFFu);
    c.g = (uint8_t)((rgb_hex >> 8) & 0xFFu);
    c.b = (uint8_t)(rgb_hex & 0xFFu);
    c.a = a;
    return c;
}

TkColor tk_color_blend(TkColor dst, TkColor src, float t) {
    float k = tk_clampf(t, 0.0f, 1.0f);
    float inv = 1.0f - k;
    TkColor out;
    out.r = tk_float_to_u8(((float)dst.r * inv + (float)src.r * k) / 255.0f);
    out.g = tk_float_to_u8(((float)dst.g * inv + (float)src.g * k) / 255.0f);
    out.b = tk_float_to_u8(((float)dst.b * inv + (float)src.b * k) / 255.0f);
    out.a = tk_float_to_u8(((float)dst.a * inv + (float)src.a * k) / 255.0f);
    return out;
}

static float tk_srgb_channel_linear(uint8_t ch) {
    float s = (float)ch / 255.0f;
    if (s <= 0.04045f) {
        return s / 12.92f;
    }
    return powf((s + 0.055f) / 1.055f, 2.4f);
}

float tk_color_relative_luminance(TkColor c) {
    float r = tk_srgb_channel_linear(c.r);
    float g = tk_srgb_channel_linear(c.g);
    float b = tk_srgb_channel_linear(c.b);
    return 0.2126f * r + 0.7152f * g + 0.0722f * b;
}

float tk_color_contrast_ratio(TkColor a, TkColor b) {
    float la = tk_color_relative_luminance(a);
    float lb = tk_color_relative_luminance(b);
    float hi = (la > lb) ? la : lb;
    float lo = (la > lb) ? lb : la;
    return (hi + 0.05f) / (lo + 0.05f);
}

/* ---- Palette ---- */

void tk_theme_get_palette(TkThemeVariant variant, TkThemePalette *out_palette) {
    if (!out_palette) {
        return;
    }

    if (variant == TK_THEME_HIGH_CONTRAST) {
        /* Accessibility high-contrast variant: deep black ground, stark ivory/white
         * ink, vivid crimson oxblood, and unmistakable high-contrast gold focus ring. */
        out_palette->bg_canvas          = tk_color_hex(0x050506u, 255u);
        out_palette->bg_scrim           = tk_color_hex(0x050506u, 238u);
        out_palette->panel_bg           = tk_color_hex(0x0E0D10u, 255u);
        out_palette->panel_elevated     = tk_color_hex(0x161419u, 255u);
        out_palette->row_hover          = tk_color_hex(0x211E26u, 255u);
        out_palette->row_selected       = tk_color_hex(0x45121Au, 255u);
        out_palette->row_disabled       = tk_color_hex(0x0A090Cu, 255u);

        out_palette->accent             = tk_color_hex(0xA82330u, 255u);
        out_palette->accent_active      = tk_color_hex(0xD92B3Au, 255u);
        out_palette->accent_pressed     = tk_color_hex(0x7A1822u, 255u);
        out_palette->border_metal       = tk_color_hex(0xA69EA2u, 255u);
        out_palette->border_subtle      = tk_color_hex(0x5E575Bu, 255u);
        out_palette->border_strong      = tk_color_hex(0xE8DFCEu, 255u);

        out_palette->text_primary       = tk_color_hex(0xFFFFFFu, 255u);
        out_palette->text_secondary     = tk_color_hex(0xE2DAD0u, 255u);
        out_palette->text_disabled      = tk_color_hex(0x9A9288u, 255u);
        out_palette->text_on_accent     = tk_color_hex(0xFFFFFFu, 255u);

        out_palette->focus_ring_outer   = tk_color_hex(0xFFE066u, 255u);
        out_palette->focus_ring_inner   = tk_color_hex(0xFFFFFFu, 255u);
        out_palette->focus_ring_shadow  = tk_color_hex(0x000000u, 255u);

        out_palette->status_ok          = tk_color_hex(0x6EE087u, 255u);
        out_palette->status_warn        = tk_color_hex(0xFFD04Au, 255u);
        out_palette->status_error       = tk_color_hex(0xFF5E6Cu, 255u);
        out_palette->status_unavailable = tk_color_hex(0xACA49Au, 255u);

        out_palette->badge_bg           = tk_color_hex(0x1B191Eu, 255u);
        out_palette->badge_border       = tk_color_hex(0xFFFFFFu, 255u);
        out_palette->badge_text         = tk_color_hex(0xFFFFFFu, 255u);
        out_palette->glyph_a_green      = tk_color_hex(0x5BD975u, 255u);
        out_palette->glyph_b_red        = tk_color_hex(0xFF5964u, 255u);
        out_palette->glyph_x_blue       = tk_color_hex(0x63A8FFu, 255u);
        out_palette->glyph_y_yellow     = tk_color_hex(0xFFD95Au, 255u);
        return;
    }

    /* Default Thrill Kill PC palette: near-black, charcoal panel, oxblood,
     * aged ivory, muted bone, and battered-metal borders. */
    out_palette->bg_canvas          = tk_color_hex(TK_HEX_NEAR_BLACK, 255u);
    out_palette->bg_scrim           = tk_color_hex(TK_HEX_NEAR_BLACK, 218u);
    out_palette->panel_bg           = tk_color_hex(TK_HEX_CHARCOAL_PANEL, 255u);
    out_palette->panel_elevated     = tk_color_hex(0x211D22u, 255u);
    out_palette->row_hover          = tk_color_hex(0x252026u, 255u);
    out_palette->row_selected       = tk_color_hex(0x32171Cu, 255u);
    out_palette->row_disabled       = tk_color_hex(0x131114u, 255u);

    out_palette->accent             = tk_color_hex(TK_HEX_OXBLOOD_ACCENT, 255u);
    out_palette->accent_active      = tk_color_hex(TK_HEX_OXBLOOD_ACTIVE, 255u);
    out_palette->accent_pressed     = tk_color_hex(0x5C1119u, 255u);
    out_palette->border_metal       = tk_color_hex(TK_HEX_METAL_BORDER, 255u);
    out_palette->border_subtle      = tk_color_hex(0x2E292Cu, 255u);
    out_palette->border_strong      = tk_color_hex(0x786E72u, 255u);

    out_palette->text_primary       = tk_color_hex(TK_HEX_AGED_IVORY, 255u);
    out_palette->text_secondary     = tk_color_hex(TK_HEX_MUTED_BONE, 255u);
    out_palette->text_disabled      = tk_color_hex(0x6F6860u, 255u);
    out_palette->text_on_accent     = tk_color_hex(0xFAF5EAu, 255u);

    out_palette->focus_ring_outer   = tk_color_hex(0xF5E6C8u, 255u);
    out_palette->focus_ring_inner   = tk_color_hex(TK_HEX_OXBLOOD_ACTIVE, 255u);
    out_palette->focus_ring_shadow  = tk_color_hex(0x060507u, 235u);

    out_palette->status_ok          = tk_color_hex(0x5FA36Eu, 255u);
    out_palette->status_warn        = tk_color_hex(0xD69B3Au, 255u);
    out_palette->status_error       = tk_color_hex(0xD9414Eu, 255u);
    out_palette->status_unavailable = tk_color_hex(0x7E766Cu, 255u);

    out_palette->badge_bg           = tk_color_hex(0x242024u, 255u);
    out_palette->badge_border       = tk_color_hex(0x5E5558u, 255u);
    out_palette->badge_text         = tk_color_hex(TK_HEX_AGED_IVORY, 255u);
    out_palette->glyph_a_green      = tk_color_hex(0x4B9B5Au, 255u);
    out_palette->glyph_b_red        = tk_color_hex(0xC43C42u, 255u);
    out_palette->glyph_x_blue       = tk_color_hex(0x4179B8u, 255u);
    out_palette->glyph_y_yellow     = tk_color_hex(0xC99D38u, 255u);
}

/* ---- Responsive DPI-aware typography & metrics ---- */

void tk_theme_compute_typography(float viewport_w,
                                 float viewport_h,
                                 float dpi_scale,
                                 float ui_scale,
                                 float text_scale,
                                 TkThemeTypography *out_type) {
    if (!out_type) {
        return;
    }

    float safe_dpi = tk_clampf(dpi_scale, 0.5f, 4.0f);
    float safe_ui  = tk_clampf(ui_scale, 0.75f, 2.0f);
    float safe_txt = tk_clampf(text_scale, 0.75f, 1.5f);

    float scale = safe_dpi * safe_ui;

    /* Prevent oversized UI on tiny windows while preserving true DPI scaling on
     * standard 720p/1080p/1440p/2160p displays. */
    if (viewport_w > 0.0f && viewport_h > 0.0f) {
        float logical_w = viewport_w / scale;
        float logical_h = viewport_h / scale;
        const float min_logical_w = 640.0f;
        const float min_logical_h = 420.0f;
        if (logical_w < min_logical_w) {
            scale = viewport_w / min_logical_w;
        }
        if (logical_h < min_logical_h) {
            float cap_h = viewport_h / min_logical_h;
            if (cap_h < scale) {
                scale = cap_h;
            }
        }
        scale = tk_clampf(scale, 0.5f, 6.0f);
    }

    float font_mult = scale * safe_txt;

    out_type->effective_scale = scale;
    out_type->text_scale      = safe_txt;

    out_type->title_px   = fmaxf(20.0f, tk_roundf(32.0f * font_mult));
    out_type->section_px = fmaxf(16.0f, tk_roundf(22.0f * font_mult));
    out_type->body_px    = fmaxf(13.0f, tk_roundf(18.0f * font_mult));
    out_type->caption_px = fmaxf(11.0f, tk_roundf(14.5f * font_mult));
    out_type->mono_px    = fmaxf(12.0f, tk_roundf(15.5f * font_mult));

    out_type->title_line_h   = tk_roundf(out_type->title_px * 1.25f);
    out_type->section_line_h = tk_roundf(out_type->section_px * 1.30f);
    out_type->body_line_h    = tk_roundf(out_type->body_px * 1.35f);
    out_type->caption_line_h = tk_roundf(out_type->caption_px * 1.35f);
    out_type->mono_line_h    = tk_roundf(out_type->mono_px * 1.35f);
}

void tk_theme_compute_metrics(const TkThemeTypography *type,
                              TkThemeVariant variant,
                              TkThemeMetrics *out_metrics) {
    if (!type || !out_metrics) {
        return;
    }

    float s = tk_clampf(type->effective_scale, 0.5f, 6.0f);
    bool hc = (variant == TK_THEME_HIGH_CONTRAST);

    out_metrics->effective_scale      = s;
    out_metrics->panel_padding        = tk_roundf(24.0f * s);
    out_metrics->section_gap          = tk_roundf(16.0f * s);
    out_metrics->row_height           = fmaxf(tk_roundf(44.0f * s),
                                              tk_roundf(type->body_line_h + 18.0f * s));
    out_metrics->row_gap              = tk_roundf(6.0f * s);
    out_metrics->border_thickness     = fmaxf(1.0f, tk_roundf((hc ? 2.0f : 1.0f) * s));
    out_metrics->focus_ring_thickness = fmaxf(2.0f, tk_roundf((hc ? 4.0f : 3.0f) * s));
    out_metrics->focus_ring_offset    = fmaxf(1.0f, tk_roundf(2.0f * s));
    out_metrics->corner_radius        = tk_roundf(3.0f * s);
    out_metrics->badge_height         = fmaxf(tk_roundf(26.0f * s),
                                              tk_roundf(type->caption_line_h + 6.0f * s));
    out_metrics->badge_pad_x          = tk_roundf(9.0f * s);
    out_metrics->item_gap             = tk_roundf(18.0f * s);
    out_metrics->footer_height        = fmaxf(tk_roundf(48.0f * s),
                                              tk_roundf(out_metrics->badge_height + 20.0f * s));
}

void tk_theme_build(TkTheme *out_theme,
                    TkThemeVariant variant,
                    float viewport_w,
                    float viewport_h,
                    float dpi_scale,
                    float ui_scale,
                    float text_scale) {
    if (!out_theme) {
        return;
    }
    out_theme->variant = variant;
    tk_theme_get_palette(variant, &out_theme->palette);
    tk_theme_compute_typography(viewport_w, viewport_h, dpi_scale, ui_scale, text_scale,
                                &out_theme->type);
    tk_theme_compute_metrics(&out_theme->type, variant, &out_theme->metrics);
}

/* ---- Safe-area & aspect-fit layout math ---- */

TkRect tk_theme_compute_safe_area(float viewport_w,
                                  float viewport_h,
                                  float safe_area_pct,
                                  TkInsets *out_insets) {
    float w = (viewport_w > 0.0f && isfinite(viewport_w)) ? viewport_w : 0.0f;
    float h = (viewport_h > 0.0f && isfinite(viewport_h)) ? viewport_h : 0.0f;
    float pct = tk_clampf(safe_area_pct, 0.0f, 10.0f);

    float pad_x = tk_roundf(w * (pct * 0.01f));
    float pad_y = tk_roundf(h * (pct * 0.01f));

    if (pad_x * 2.0f > w) {
        pad_x = floorf(w * 0.5f);
    }
    if (pad_y * 2.0f > h) {
        pad_y = floorf(h * 0.5f);
    }

    if (out_insets) {
        out_insets->left   = pad_x;
        out_insets->top    = pad_y;
        out_insets->right  = pad_x;
        out_insets->bottom = pad_y;
    }

    TkRect r;
    r.x = pad_x;
    r.y = pad_y;
    r.w = fmaxf(0.0f, w - 2.0f * pad_x);
    r.h = fmaxf(0.0f, h - 2.0f * pad_y);
    return r;
}

TkRect tk_theme_compute_hud_bounds(float viewport_w,
                                   float viewport_h,
                                   float safe_area_pct,
                                   float hud_inset_pct,
                                   TkInsets *out_insets) {
    float combined = tk_clampf(safe_area_pct, 0.0f, 10.0f) +
                     tk_clampf(hud_inset_pct, 0.0f, 10.0f);
    if (combined > 15.0f) {
        combined = 15.0f;
    }

    float w = (viewport_w > 0.0f && isfinite(viewport_w)) ? viewport_w : 0.0f;
    float h = (viewport_h > 0.0f && isfinite(viewport_h)) ? viewport_h : 0.0f;
    float pad_x = tk_roundf(w * (combined * 0.01f));
    float pad_y = tk_roundf(h * (combined * 0.01f));

    if (out_insets) {
        out_insets->left   = pad_x;
        out_insets->top    = pad_y;
        out_insets->right  = pad_x;
        out_insets->bottom = pad_y;
    }

    TkRect r;
    r.x = pad_x;
    r.y = pad_y;
    r.w = fmaxf(0.0f, w - 2.0f * pad_x);
    r.h = fmaxf(0.0f, h - 2.0f * pad_y);
    return r;
}

TkRect tk_theme_fit_aspect(float viewport_w, float viewport_h, float target_aspect) {
    TkRect r = { 0.0f, 0.0f, 0.0f, 0.0f };
    if (!(viewport_w > 0.0f) || !(viewport_h > 0.0f) ||
        !(target_aspect > 0.0f) || !isfinite(target_aspect)) {
        return r;
    }

    float view_aspect = viewport_w / viewport_h;
    if (view_aspect > target_aspect) {
        /* Pillarbox: height constrained */
        r.h = tk_roundf(viewport_h);
        r.w = tk_roundf(r.h * target_aspect);
        if (r.w > viewport_w) {
            r.w = viewport_w;
        }
        r.x = tk_roundf((viewport_w - r.w) * 0.5f);
        r.y = 0.0f;
    } else {
        /* Letterbox: width constrained */
        r.w = tk_roundf(viewport_w);
        r.h = tk_roundf(r.w / target_aspect);
        if (r.h > viewport_h) {
            r.h = viewport_h;
        }
        r.x = 0.0f;
        r.y = tk_roundf((viewport_h - r.h) * 0.5f);
    }
    return r;
}

TkRect tk_theme_center_panel(TkRect safe_rect,
                             float preferred_w,
                             float preferred_h,
                             float min_w,
                             float min_h) {
    float sw = (isfinite(safe_rect.w) && safe_rect.w > 0.0f) ? safe_rect.w : 0.0f;
    float sh = (isfinite(safe_rect.h) && safe_rect.h > 0.0f) ? safe_rect.h : 0.0f;
    float sx = isfinite(safe_rect.x) ? safe_rect.x : 0.0f;
    float sy = isfinite(safe_rect.y) ? safe_rect.y : 0.0f;
    float w = (isfinite(preferred_w) && preferred_w > 0.0f) ? preferred_w : 0.0f;
    float h = (isfinite(preferred_h) && preferred_h > 0.0f) ? preferred_h : 0.0f;
    float mw = (isfinite(min_w) && min_w > 0.0f) ? min_w : 0.0f;
    float mh = (isfinite(min_h) && min_h > 0.0f) ? min_h : 0.0f;
    if (w < mw) {
        w = mw;
    }
    if (h < mh) {
        h = mh;
    }
    if (w > sw) {
        w = sw;
    }
    if (h > sh) {
        h = sh;
    }

    TkRect r;
    r.w = fmaxf(0.0f, tk_roundf(w));
    r.h = fmaxf(0.0f, tk_roundf(h));
    r.x = tk_roundf(sx + (sw - r.w) * 0.5f);
    r.y = tk_roundf(sy + (sh - r.h) * 0.5f);
    return r;
}

/* ---- Footer glyph bar layout helpers ---- */

static float tk_estimate_text_width(const char *text, float px_size) {
    if (!text) {
        return 0.0f;
    }
    float total = 0.0f;
    for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; ++p) {
        unsigned char ch = *p;
        /* Count UTF-8 leading bytes only so multibyte labels do not inflate width */
        if ((ch & 0xC0u) == 0x80u) {
            continue;
        }
        if (ch == ' ') {
            total += 0.30f;
        } else if (ch == 'i' || ch == 'l' || ch == 'I' || ch == '!' || ch == '|' || ch == '.') {
            total += 0.32f;
        } else if (ch == 'm' || ch == 'M' || ch == 'w' || ch == 'W') {
            total += 0.78f;
        } else if (ch >= 'A' && ch <= 'Z') {
            total += 0.64f;
        } else {
            total += 0.56f;
        }
    }
    return ceilf(total * px_size);
}

static void tk_resolve_badge_colors(const TkThemePalette *pal,
                                    TkGlyphAccent accent,
                                    TkColor *out_fill,
                                    TkColor *out_border,
                                    TkColor *out_text) {
    *out_fill   = pal->badge_bg;
    *out_border = pal->badge_border;
    *out_text   = pal->badge_text;

    switch (accent) {
    case TK_GLYPH_CONFIRM_A:
        *out_border = pal->glyph_a_green;
        *out_text   = pal->glyph_a_green;
        break;
    case TK_GLYPH_BACK_B:
        *out_border = pal->glyph_b_red;
        *out_text   = pal->glyph_b_red;
        break;
    case TK_GLYPH_ACTION_X:
        *out_border = pal->glyph_x_blue;
        *out_text   = pal->glyph_x_blue;
        break;
    case TK_GLYPH_ALT_Y:
        *out_border = pal->glyph_y_yellow;
        *out_text   = pal->glyph_y_yellow;
        break;
    case TK_GLYPH_BUMPER:
        *out_border = pal->border_strong;
        *out_text   = pal->text_primary;
        break;
    case TK_GLYPH_KEY:
        *out_border = pal->border_metal;
        *out_text   = pal->text_primary;
        break;
    case TK_GLYPH_NEUTRAL:
    default:
        break;
    }
}

void tk_theme_layout_footer_bar(const TkTheme *theme,
                                TkRect container_rect,
                                const TkFooterGlyphItem *items,
                                size_t item_count,
                                TkTextMeasureFn measure_fn,
                                void *measure_user_data,
                                TkFooterBarLayout *out_layout) {
    if (!theme || !out_layout) {
        return;
    }

    memset(out_layout, 0, sizeof(*out_layout));

    float cw = (isfinite(container_rect.w) && container_rect.w > 0.0f) ? container_rect.w : 0.0f;
    float ch = (isfinite(container_rect.h) && container_rect.h > 0.0f) ? container_rect.h : 0.0f;
    float cx = isfinite(container_rect.x) ? container_rect.x : 0.0f;
    float cy = isfinite(container_rect.y) ? container_rect.y : 0.0f;

    float bar_h = theme->metrics.footer_height;
    if (bar_h > ch) {
        bar_h = ch;
    }

    out_layout->bar_rect.x = cx;
    out_layout->bar_rect.y = cy + ch - bar_h;
    out_layout->bar_rect.w = cw;
    out_layout->bar_rect.h = bar_h;

    out_layout->divider_rect.x = cx;
    out_layout->divider_rect.y = out_layout->bar_rect.y;
    out_layout->divider_rect.w = cw;
    out_layout->divider_rect.h = theme->metrics.border_thickness;

    if (!items || item_count == 0) {
        return;
    }

    if (item_count > TK_FOOTER_MAX_ITEMS) {
        item_count = TK_FOOTER_MAX_ITEMS;
    }
    out_layout->count = item_count;

    float pad_x = theme->metrics.panel_padding;
    float gap = theme->metrics.item_gap;
    float badge_h = theme->metrics.badge_height;
    float badge_pad_x = theme->metrics.badge_pad_x;
    float badge_label_gap = tk_roundf(8.0f * theme->metrics.effective_scale);
    float caption_px = theme->type.caption_px;
    float label_h = theme->type.caption_line_h;

    float left_cursor = out_layout->bar_rect.x + pad_x;
    float right_cursor = out_layout->bar_rect.x + out_layout->bar_rect.w - pad_x;
    float center_y = out_layout->bar_rect.y + bar_h * 0.5f;

    /* Precompute dimensions for all items */
    float badge_widths[TK_FOOTER_MAX_ITEMS];
    float label_widths[TK_FOOTER_MAX_ITEMS];
    float total_widths[TK_FOOTER_MAX_ITEMS];

    for (size_t i = 0; i < item_count; ++i) {
        const char *g = items[i].glyph ? items[i].glyph : "";
        const char *a = items[i].action ? items[i].action : "";
        float gw = measure_fn ? measure_fn(g, caption_px, measure_user_data)
                              : tk_estimate_text_width(g, caption_px);
        float aw = measure_fn ? measure_fn(a, caption_px, measure_user_data)
                              : tk_estimate_text_width(a, caption_px);
        float bw = fmaxf(badge_h, tk_roundf(gw + 2.0f * badge_pad_x));
        badge_widths[i] = bw;
        label_widths[i] = tk_roundf(aw);
        total_widths[i] = bw + (aw > 0.0f ? (badge_label_gap + label_widths[i]) : 0.0f);
    }

    /* Place right-aligned items from the right edge inward (preserving visual order:
     * last right-aligned item sits farthest right). */
    for (size_t rev = item_count; rev > 0; --rev) {
        size_t i = rev - 1u;
        if (items[i].align != TK_FOOTER_ALIGN_RIGHT) {
            continue;
        }
        float w = total_widths[i];
        float x0 = right_cursor - w;
        if (x0 < left_cursor) {
            out_layout->slots[i].visible = false;
            break;
        }

        TkFooterGlyphSlot *slot = &out_layout->slots[i];
        slot->visible = true;
        slot->item_rect.x = x0;
        slot->item_rect.y = tk_roundf(center_y - badge_h * 0.5f);
        slot->item_rect.w = w;
        slot->item_rect.h = badge_h;

        slot->badge_rect.x = x0;
        slot->badge_rect.y = slot->item_rect.y;
        slot->badge_rect.w = badge_widths[i];
        slot->badge_rect.h = badge_h;

        slot->label_rect.x = x0 + badge_widths[i] + badge_label_gap;
        slot->label_rect.y = tk_roundf(center_y - label_h * 0.5f);
        slot->label_rect.w = label_widths[i];
        slot->label_rect.h = label_h;

        tk_resolve_badge_colors(&theme->palette, items[i].accent,
                                &slot->badge_fill, &slot->badge_border, &slot->badge_text);
        slot->label_text = theme->palette.text_secondary;

        right_cursor = x0 - gap;
        out_layout->visible_count++;
    }

    /* Place left-aligned items from left edge rightward without colliding with right group. */
    for (size_t i = 0; i < item_count; ++i) {
        if (items[i].align != TK_FOOTER_ALIGN_LEFT) {
            continue;
        }
        float w = total_widths[i];
        if (left_cursor + w > right_cursor) {
            out_layout->slots[i].visible = false;
            break;
        }

        TkFooterGlyphSlot *slot = &out_layout->slots[i];
        slot->visible = true;
        slot->item_rect.x = left_cursor;
        slot->item_rect.y = tk_roundf(center_y - badge_h * 0.5f);
        slot->item_rect.w = w;
        slot->item_rect.h = badge_h;

        slot->badge_rect.x = left_cursor;
        slot->badge_rect.y = slot->item_rect.y;
        slot->badge_rect.w = badge_widths[i];
        slot->badge_rect.h = badge_h;

        slot->label_rect.x = left_cursor + badge_widths[i] + badge_label_gap;
        slot->label_rect.y = tk_roundf(center_y - label_h * 0.5f);
        slot->label_rect.w = label_widths[i];
        slot->label_rect.h = label_h;

        tk_resolve_badge_colors(&theme->palette, items[i].accent,
                                &slot->badge_fill, &slot->badge_border, &slot->badge_text);
        slot->label_text = theme->palette.text_secondary;

        left_cursor += w + gap;
        out_layout->visible_count++;
    }
}

size_t tk_theme_fill_settings_footer(TkThemePromptStyle style,
                                     bool preview_active,
                                     TkFooterGlyphItem *out_items,
                                     size_t max_items) {
    if (!out_items || max_items == 0) {
        return 0;
    }

    const char *g_confirm = "A";
    const char *g_back    = "B";
    const char *g_pages   = "LB / RB";
    const char *g_adjust  = "Left / Right";
    const char *g_toggle  = "LS + RS";
    TkGlyphAccent acc_confirm = TK_GLYPH_CONFIRM_A;
    TkGlyphAccent acc_back    = TK_GLYPH_BACK_B;
    TkGlyphAccent acc_pages   = TK_GLYPH_BUMPER;
    TkGlyphAccent acc_toggle  = TK_GLYPH_BUMPER;

    switch (style) {
    case TK_THEME_PROMPT_PLAYSTATION:
        g_confirm = "Cross";
        g_back    = "Circle";
        g_pages   = "L1 / R1";
        g_toggle  = "L3 + R3";
        break;
    case TK_THEME_PROMPT_NINTENDO:
        g_confirm = "B";
        g_back    = "A";
        g_pages   = "L / R";
        g_toggle  = "LS + RS";
        break;
    case TK_THEME_PROMPT_KEYBOARD:
        g_confirm = "Enter";
        g_back    = "Esc";
        g_pages   = "Q / E";
        g_adjust  = "Left / Right";
        g_toggle  = "F1";
        acc_confirm = TK_GLYPH_KEY;
        acc_back    = TK_GLYPH_KEY;
        acc_pages   = TK_GLYPH_KEY;
        acc_toggle  = TK_GLYPH_KEY;
        break;
    case TK_THEME_PROMPT_XBOX:
    default:
        break;
    }

    size_t n = 0;
    if (preview_active) {
        if (n < max_items) {
            out_items[n++] = (TkFooterGlyphItem){ g_confirm, "Keep Changes", acc_confirm, TK_FOOTER_ALIGN_LEFT };
        }
        if (n < max_items) {
            out_items[n++] = (TkFooterGlyphItem){ g_back, "Revert Now", acc_back, TK_FOOTER_ALIGN_LEFT };
        }
        return n;
    }

    if (n < max_items) {
        out_items[n++] = (TkFooterGlyphItem){ g_confirm, "Apply", acc_confirm, TK_FOOTER_ALIGN_LEFT };
    }
    if (n < max_items) {
        out_items[n++] = (TkFooterGlyphItem){ g_adjust, "Adjust", TK_GLYPH_NEUTRAL, TK_FOOTER_ALIGN_LEFT };
    }
    if (n < max_items) {
        out_items[n++] = (TkFooterGlyphItem){ g_pages, "Pages", acc_pages, TK_FOOTER_ALIGN_LEFT };
    }
    if (n < max_items) {
        out_items[n++] = (TkFooterGlyphItem){ g_back, "Back", acc_back, TK_FOOTER_ALIGN_RIGHT };
    }
    if (n < max_items) {
        out_items[n++] = (TkFooterGlyphItem){ g_toggle, "Close", acc_toggle, TK_FOOTER_ALIGN_RIGHT };
    }
    return n;
}

const char *tk_theme_import_stage_label(TkImportStage stage) {
    switch (stage) {
    case TK_IMPORT_STAGE_CHOOSE:        return "Choose";
    case TK_IMPORT_STAGE_VERIFY_TRACKS: return "Verify tracks";
    case TK_IMPORT_STAGE_PREPARE:       return "Prepare";
    case TK_IMPORT_STAGE_COMPILE:       return "Compile";
    case TK_IMPORT_STAGE_CHECK:         return "Check";
    case TK_IMPORT_STAGE_PLAY:          return "Play";
    case TK_IMPORT_STAGE_COUNT:
    default:                            return "Unknown";
    }
}
