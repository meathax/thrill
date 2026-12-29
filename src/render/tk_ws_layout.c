/*
 * tk_ws_layout.c — Thrill Kill Authoritative 16:9 Widescreen Coordinate Math,
 *                  Bounded PS1 Ordering Table Walker, Primitive Placement Engine,
 *                  Industrial Media Framing, and Unified Hit-Test Transforms
 */

#include "tk_ws_layout.h"

#include <math.h>
#include <string.h>

/* -------------------------------------------------------------------------
 * Internal Helpers
 * ------------------------------------------------------------------------- */

static double clamp_d(double v, double lo, double hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int32_t round_i32(double v) {
    return (int32_t)llround(v);
}

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int32_t sign_extend_11(uint32_t v) {
    v &= 0x7FFu;
    if (v & 0x400u)
        return (int32_t)(v | 0xFFFFF800u);
    return (int32_t)v;
}

static int32_t unpack_s16_lo(uint32_t word) {
    return (int32_t)(int16_t)(word & 0xFFFFu);
}

static int32_t unpack_s16_hi(uint32_t word) {
    return (int32_t)(int16_t)((word >> 16) & 0xFFFFu);
}

TkWsRectI tk_ws_rect_round_px(const TkWsRectF *r) {
    TkWsRectI out = { 0, 0, 0, 0 };
    if (!r)
        return out;
    int32_t x0 = round_i32(r->x);
    int32_t y0 = round_i32(r->y);
    int32_t x1 = round_i32(r->x + r->w);
    int32_t y1 = round_i32(r->y + r->h);
    out.x = x0;
    out.y = y0;
    out.w = (x1 > x0) ? (x1 - x0) : 0;
    out.h = (y1 > y0) ? (y1 - y0) : 0;
    return out;
}

/* -------------------------------------------------------------------------
 * Authoritative 4:3 / 16:9 / 21:9 / 32:9 / Fit Viewport Geometry
 * ------------------------------------------------------------------------- */

static void fit_canvas_ratio(uint32_t out_w,
                             uint32_t out_h,
                             uint64_t target_num,
                             uint64_t target_den,
                             TkWsRectI *out_canvas) {
    const uint64_t lhs = (uint64_t)out_w * target_den;
    const uint64_t rhs = (uint64_t)out_h * target_num;

    if (lhs == rhs) {
        out_canvas->x = 0;
        out_canvas->y = 0;
        out_canvas->w = (int32_t)out_w;
        out_canvas->h = (int32_t)out_h;
    } else if (lhs < rhs) {
        /* Display is taller than target: letterbox top/bottom. */
        int32_t cw = (int32_t)out_w;
        int32_t ch = round_i32((double)out_w * (double)target_den / (double)target_num);
        if (ch < 1) ch = 1;
        if (ch > (int32_t)out_h) ch = (int32_t)out_h;
        out_canvas->w = cw;
        out_canvas->h = ch;
        out_canvas->x = 0;
        out_canvas->y = ((int32_t)out_h - ch) / 2;
    } else {
        /* Display is wider than target: pillarbox left/right. */
        int32_t ch = (int32_t)out_h;
        int32_t cw = round_i32((double)out_h * (double)target_num / (double)target_den);
        if (cw < 1) cw = 1;
        if (cw > (int32_t)out_w) cw = (int32_t)out_w;
        out_canvas->w = cw;
        out_canvas->h = ch;
        out_canvas->x = ((int32_t)out_w - cw) / 2;
        out_canvas->y = 0;
    }
}

static TkWsRectI center_band_in_canvas(const TkWsRectI *canvas,
                                       int32_t min_w,
                                       double band_aspect) {
    TkWsRectI band = *canvas;
    int32_t bw = round_i32((double)canvas->h * band_aspect);
    if (bw < min_w) bw = min_w;
    if (bw < 1) bw = 1;
    if (bw < canvas->w) {
        band.w = bw;
        band.h = canvas->h;
        band.x = canvas->x + (canvas->w - bw) / 2;
        band.y = canvas->y;
    }
    return band;
}

bool tk_ws_viewport_compute_for_aspect(uint32_t out_w,
                                       uint32_t out_h,
                                       uint32_t ref_w,
                                       uint32_t ref_h,
                                       double dpi_scale,
                                       TkAspectMode target_aspect_mode,
                                       TkHudSafeWidth hud_safe_width,
                                       double hud_inset_norm,
                                       TkWsViewport *out) {
    if (!out || out_w == 0u || out_h == 0u || ref_w == 0u || ref_h == 0u)
        return false;

    /* Sanitize out-of-range enum inputs safely. */
    if ((int32_t)target_aspect_mode < (int32_t)TK_ASPECT_ORIGINAL_4_3 ||
        (int32_t)target_aspect_mode >= (int32_t)TK_ASPECT_COUNT) {
        target_aspect_mode = TK_ASPECT_ORIGINAL_4_3;
    }
    if ((int32_t)hud_safe_width < (int32_t)TK_HUD_SAFE_16_9 ||
        (int32_t)hud_safe_width > (int32_t)TK_HUD_SAFE_FULL) {
        hud_safe_width = TK_HUD_SAFE_16_9;
    }

    memset(out, 0, sizeof(*out));
    out->out_w = out_w;
    out->out_h = out_h;
    out->ref_w = ref_w;
    out->ref_h = ref_h;
    out->dpi_scale = (dpi_scale > 0.0 && isfinite(dpi_scale))
                         ? clamp_d(dpi_scale, 0.25, 8.0)
                         : 1.0;
    out->hud_inset_norm = isfinite(hud_inset_norm)
                              ? clamp_d(hud_inset_norm, 0.0, TK_WS_MAX_HUD_INSET_NORM)
                              : 0.0;
    out->aspect_mode = target_aspect_mode;
    out->hud_safe_width = hud_safe_width;

    const double drawable_aspect = (double)out_w / (double)out_h;
    bool effective_wide = false;

    switch (target_aspect_mode) {
        case TK_ASPECT_ORIGINAL_4_3:
            effective_wide = false;
            fit_canvas_ratio(out_w, out_h, 4ULL, 3ULL, &out->canvas);
            break;

        case TK_ASPECT_ENHANCED_16_9:
            effective_wide = true;
            fit_canvas_ratio(out_w, out_h, 16ULL, 9ULL, &out->canvas);
            break;

        case TK_ASPECT_21_9:
            effective_wide = true;
            /* Actual 21:9-class panels (2520x1080 = 7:3, 2560x1080 = 64:27,
             * 3440x1440 = 43:18, 3840x1600 = 12:5) fill 100% of the drawable
             * with zero bars and zero stretch; non-21:9 panels fit 64:27. */
            if (drawable_aspect >= (21.0 / 9.0 - 0.01) && drawable_aspect <= 2.42) {
                out->canvas.x = 0;
                out->canvas.y = 0;
                out->canvas.w = (int32_t)out_w;
                out->canvas.h = (int32_t)out_h;
            } else {
                fit_canvas_ratio(out_w, out_h, 64ULL, 27ULL, &out->canvas);
            }
            break;

        case TK_ASPECT_32_9:
            effective_wide = true;
            fit_canvas_ratio(out_w, out_h, 32ULL, 9ULL, &out->canvas);
            break;

        case TK_ASPECT_FIT:
            /* Fit preserves full 4:3 composition on panels narrower than 4:3,
             * and uses exact drawable aspect on 4:3 and wider panels. */
            if ((uint64_t)out_w * 3ULL < (uint64_t)out_h * 4ULL) {
                effective_wide = false;
                fit_canvas_ratio(out_w, out_h, 4ULL, 3ULL, &out->canvas);
            } else {
                out->canvas.x = 0;
                out->canvas.y = 0;
                out->canvas.w = (int32_t)out_w;
                out->canvas.h = (int32_t)out_h;
                effective_wide = ((uint64_t)out_w * 3ULL > (uint64_t)out_h * 4ULL);
            }
            break;

        default:
            effective_wide = false;
            fit_canvas_ratio(out_w, out_h, 4ULL, 3ULL, &out->canvas);
            break;
    }

    out->widescreen_enabled = effective_wide;
    out->canvas_f.x = (double)out->canvas.x;
    out->canvas_f.y = (double)out->canvas.y;
    out->canvas_f.w = (double)out->canvas.w;
    out->canvas_f.h = (double)out->canvas.h;
    out->canvas_aspect = (out->canvas_f.h > 0.0)
                             ? (out->canvas_f.w / out->canvas_f.h)
                             : (4.0 / 3.0);

    /* Centered 4:3 safe rect inside canvas. */
    if (effective_wide) {
        out->safe_43 = center_band_in_canvas(&out->canvas, 1, 4.0 / 3.0);
    } else {
        out->safe_43 = out->canvas;
    }

    out->safe_43_f.x = (double)out->safe_43.x;
    out->safe_43_f.y = (double)out->safe_43.y;
    out->safe_43_f.w = (double)out->safe_43.w;
    out->safe_43_f.h = (double)out->safe_43.h;

    /* Centered 16:9 safe band inside canvas (clamped to canvas on <= 16:9). */
    if (effective_wide) {
        out->safe_169 = center_band_in_canvas(&out->canvas, out->safe_43.w, 16.0 / 9.0);
    } else {
        out->safe_169 = out->safe_43;
    }
    out->safe_169_f.x = (double)out->safe_169.x;
    out->safe_169_f.y = (double)out->safe_169.y;
    out->safe_169_f.w = (double)out->safe_169.w;
    out->safe_169_f.h = (double)out->safe_169.h;

    /* Configurable fight HUD safe band (defaults to centered 16:9 on ultrawide). */
    if (!effective_wide) {
        out->hud_safe_band = out->safe_43;
    } else {
        switch (hud_safe_width) {
            case TK_HUD_SAFE_4_3:
                out->hud_safe_band = out->safe_43;
                break;
            case TK_HUD_SAFE_21_9:
                out->hud_safe_band = center_band_in_canvas(&out->canvas, out->safe_43.w, 64.0 / 27.0);
                break;
            case TK_HUD_SAFE_FULL:
                out->hud_safe_band = out->canvas;
                break;
            case TK_HUD_SAFE_16_9:
            default:
                out->hud_safe_band = out->safe_169;
                break;
        }
    }
    out->hud_safe_band_f.x = (double)out->hud_safe_band.x;
    out->hud_safe_band_f.y = (double)out->hud_safe_band.y;
    out->hud_safe_band_f.w = (double)out->hud_safe_band.w;
    out->hud_safe_band_f.h = (double)out->hud_safe_band.h;

    /* Side reveal wings inside the full wide canvas (partition canvas with safe_43). */
    int32_t left_wing_w = out->safe_43.x - out->canvas.x;
    int32_t right_wing_x = out->safe_43.x + out->safe_43.w;
    int32_t right_wing_w = (out->canvas.x + out->canvas.w) - right_wing_x;

    out->wing_left.x = out->canvas.x;
    out->wing_left.y = out->canvas.y;
    out->wing_left.w = (left_wing_w > 0) ? left_wing_w : 0;
    out->wing_left.h = (left_wing_w > 0) ? out->canvas.h : 0;

    out->wing_right.x = right_wing_x;
    out->wing_right.y = out->canvas.y;
    out->wing_right.w = (right_wing_w > 0) ? right_wing_w : 0;
    out->wing_right.h = (right_wing_w > 0) ? out->canvas.h : 0;

    /* Outer display letterbox / pillarbox bounds outside canvas. */
    if (out->canvas.x > 0) {
        out->outer_pillar_left.x = 0;
        out->outer_pillar_left.y = 0;
        out->outer_pillar_left.w = out->canvas.x;
        out->outer_pillar_left.h = (int32_t)out_h;

        int32_t rx = out->canvas.x + out->canvas.w;
        out->outer_pillar_right.x = rx;
        out->outer_pillar_right.y = 0;
        out->outer_pillar_right.w = (int32_t)out_w - rx;
        out->outer_pillar_right.h = (int32_t)out_h;
    }
    if (out->canvas.y > 0) {
        out->outer_letter_top.x = 0;
        out->outer_letter_top.y = 0;
        out->outer_letter_top.w = (int32_t)out_w;
        out->outer_letter_top.h = out->canvas.y;

        int32_t by = out->canvas.y + out->canvas.h;
        out->outer_letter_bottom.x = 0;
        out->outer_letter_bottom.y = by;
        out->outer_letter_bottom.w = (int32_t)out_w;
        out->outer_letter_bottom.h = (int32_t)out_h - by;
    }

    /* Projection, pixel aspect ratio, and linear scaling factors. */
    out->guest_par = (4.0 / 3.0) / ((double)ref_w / (double)ref_h);
    if (effective_wide) {
        if (target_aspect_mode == TK_ASPECT_ENHANCED_16_9) {
            out->reveal_factor = TK_WS_REVEAL_FACTOR; /* exact 4/3 */
        } else if (target_aspect_mode == TK_ASPECT_32_9) {
            out->reveal_factor = 8.0 / 3.0;           /* exact (32/9) / (4/3) */
        } else {
            out->reveal_factor = out->canvas_aspect / (4.0 / 3.0);
        }
        if (out->reveal_factor < 1.0)
            out->reveal_factor = 1.0;
    } else {
        out->reveal_factor = 1.0;
    }
    out->wide_ref_w = (double)ref_w * out->reveal_factor;
    out->reveal_ref_per_side = effective_wide
                                   ? ((double)ref_w * (out->reveal_factor - 1.0) * 0.5)
                                   : 0.0;

    /*
     * Use exact continuous safe_43 ratio derived from canvas height so circles
     * keep exact 1:1 physical aspect without integer rounding skew.
     */
    const double exact_safe_w = out->canvas_f.h * (4.0 / 3.0);
    out->scale_x = exact_safe_w / (double)ref_w;
    out->scale_y = out->safe_43_f.h / (double)ref_h;

    /* Compute configurable HUD inset and rigid outward anchor shift bounded
     * strictly inside hud_safe_band (centered 16:9 band on ultrawide by default). */
    int32_t hud_wing_left_w = out->safe_43.x - out->hud_safe_band.x;
    int32_t hud_wing_right_w = (out->hud_safe_band.x + out->hud_safe_band.w) -
                               (out->safe_43.x + out->safe_43.w);
    if (hud_wing_left_w < 0) hud_wing_left_w = 0;
    if (hud_wing_right_w < 0) hud_wing_right_w = 0;
    int32_t hud_wing_w = (hud_wing_left_w < hud_wing_right_w)
                             ? hud_wing_left_w
                             : hud_wing_right_w;

    out->hud_inset_x_px = round_i32(out->hud_inset_norm * out->hud_safe_band_f.w);
    if (out->hud_inset_x_px > hud_wing_w)
        out->hud_inset_x_px = hud_wing_w;
    if (out->hud_inset_x_px < 0)
        out->hud_inset_x_px = 0;

    out->hud_inset_y_px = round_i32(out->hud_inset_norm * 0.5 * out->canvas_f.h);
    if (out->hud_inset_y_px < 0)
        out->hud_inset_y_px = 0;

    out->hud_shift_x_px = effective_wide
                              ? (hud_wing_w - out->hud_inset_x_px)
                              : 0;
    if (out->hud_shift_x_px < 0)
        out->hud_shift_x_px = 0;

    return true;
}

bool tk_ws_viewport_compute(uint32_t out_w,
                            uint32_t out_h,
                            uint32_t ref_w,
                            uint32_t ref_h,
                            double dpi_scale,
                            bool widescreen_enabled,
                            double hud_inset_norm,
                            TkWsViewport *out) {
    return tk_ws_viewport_compute_for_aspect(
        out_w, out_h, ref_w, ref_h, dpi_scale,
        widescreen_enabled ? TK_ASPECT_ENHANCED_16_9 : TK_ASPECT_ORIGINAL_4_3,
        TK_HUD_SAFE_16_9, hud_inset_norm, out);
}

int32_t tk_ws_native_hud_shift_x(const TkWsViewport *vp, int32_t max_native_reveal) {
    if (!vp || !vp->widescreen_enabled || vp->hud_shift_x_px <= 0 || vp->scale_x <= 0.0)
        return 0;
    int32_t shift = round_i32((double)vp->hud_shift_x_px / vp->scale_x);
    if (shift < 0)
        shift = 0;
    if (max_native_reveal >= 0 && shift > max_native_reveal)
        shift = max_native_reveal;
    return shift;
}

int32_t tk_ws_player_panel_delta_x(int32_t panel_base_x, int32_t native_hud_shift) {
    if (native_hud_shift <= 0)
        return 0;
    if (panel_base_x < -240)
        panel_base_x = -240;
    if (panel_base_x > 120)
        panel_base_x = 120;
    /* Linearly map panel_base_x in [-240, +120] (midpoint -60, half-span 180)
     * onto [-native_hud_shift, +native_hud_shift]. */
    return round_i32(((double)(panel_base_x + 60) / 180.0) * (double)native_hud_shift);
}

double tk_ws_widen_hfov_rad(double old_hfov_rad, double reveal_factor) {
    if (!isfinite(old_hfov_rad) || old_hfov_rad <= 0.0 ||
        !isfinite(reveal_factor) || reveal_factor <= 0.0) {
        return 0.0;
    }
    return 2.0 * atan(tan(old_hfov_rad * 0.5) * reveal_factor);
}

double tk_ws_hfov_from_vfov_rad(double vfov_rad, double aspect_ratio) {
    if (!isfinite(vfov_rad) || vfov_rad <= 0.0 ||
        !isfinite(aspect_ratio) || aspect_ratio <= 0.0) {
        return 0.0;
    }
    return 2.0 * atan(tan(vfov_rad * 0.5) * aspect_ratio);
}

TkWsCameraBorders tk_ws_camera_borders(int32_t picture_w, int32_t reveal_per_side) {
    TkWsCameraBorders b = { 35, 50, 98 };
    if (picture_w > 0 && reveal_per_side > 0) {
        const double k = 1.0 + 2.0 * (double)reveal_per_side / (double)picture_w;
        b.inner = (int32_t)lround(b.inner * k);
        b.outer = (int32_t)lround(b.outer * k);
        b.outer_far = (int32_t)lround(b.outer_far * k);
    }
    return b;
}

double tk_ws_circle_aspect_ratio(const TkWsViewport *vp, double guest_radius_y) {
    if (!vp || guest_radius_y <= 0.0 || vp->guest_par <= 0.0 || vp->scale_y <= 0.0)
        return 0.0;
    /* A physically circular object in guest framebuffer has dx = dy / guest_par. */
    double guest_dx = guest_radius_y / vp->guest_par;
    double out_dx = guest_dx * vp->scale_x;
    double out_dy = guest_radius_y * vp->scale_y;
    return out_dx / out_dy;
}

/* -------------------------------------------------------------------------
 * Bounded PS1 Ordering Table (OT) Walker
 * ------------------------------------------------------------------------- */

int tk_gp0_command_words(uint8_t opcode) {
    if (opcode >= 0x20u && opcode <= 0x3Fu) {
        uint32_t verts = (opcode & 0x08u) ? 4u : 3u;
        uint32_t gouraud = (opcode & 0x10u) ? 1u : 0u;
        uint32_t textured = (opcode & 0x04u) ? 1u : 0u;
        uint32_t words = 1u + verts;
        if (textured)
            words += verts;
        if (gouraud)
            words += verts - 1u;
        return (int)words;
    }

    if (opcode >= 0x40u && opcode <= 0x5Fu) {
        if ((opcode & 0x08u) != 0u)
            return -1; /* Polyline terminated by 0x50005000 */
        return (opcode & 0x10u) ? 4 : 3;
    }

    if (opcode >= 0x60u && opcode <= 0x7Fu) {
        uint32_t size_sel = (opcode >> 3) & 3u;
        uint32_t textured = (opcode & 0x04u) ? 1u : 0u;
        if (size_sel == 0u)
            return textured ? 4 : 3;
        return textured ? 3 : 2;
    }

    if (opcode >= 0x80u && opcode <= 0x9Fu)
        return 4; /* VRAM -> VRAM copy */
    if (opcode >= 0xA0u && opcode <= 0xDFu)
        return 3; /* CPU <-> VRAM transfer header */

    switch (opcode) {
        case 0x00u: /* NOP */
        case 0x01u: /* Clear texture cache */
        case 0x1Fu: /* IRQ1 */
        case 0xE1u: /* Draw mode */
        case 0xE2u: /* Texture window */
        case 0xE3u: /* Draw area top-left */
        case 0xE4u: /* Draw area bottom-right */
        case 0xE5u: /* Draw offset */
        case 0xE6u: /* Mask bit setting */
            return 1;
        case 0x02u: /* Quick VRAM fill rectangle */
            return 3;
        default:
            return 0;
    }
}

bool tk_ram_addr_to_phys(uint32_t guest_addr, size_t ram_size, uint32_t *out_phys) {
    uint32_t limit = (ram_size >= TK_PS1_RAM_SIZE)
                         ? TK_PS1_RAM_SIZE
                         : (uint32_t)ram_size;
    uint32_t phys = 0u;

    if (limit == 0u)
        return false;

    if (guest_addr < TK_PS1_RAM_SIZE) {
        phys = guest_addr;
    } else if (guest_addr >= TK_PS1_KSEG0_BASE &&
               guest_addr < TK_PS1_KSEG0_BASE + TK_PS1_RAM_SIZE) {
        phys = guest_addr - TK_PS1_KSEG0_BASE;
    } else if (guest_addr >= TK_PS1_KSEG1_BASE &&
               guest_addr < TK_PS1_KSEG1_BASE + TK_PS1_RAM_SIZE) {
        phys = guest_addr - TK_PS1_KSEG1_BASE;
    } else {
        return false;
    }

    if (phys >= limit)
        return false;
    if (out_phys)
        *out_phys = phys;
    return true;
}

static void decode_gp0_geometry(const uint32_t *words,
                                uint32_t nwords,
                                TkGp0Prim *p) {
    uint8_t op = p->opcode;
    p->color_rgb = words[0] & 0x00FFFFFFu;

    if (op >= 0x20u && op <= 0x3Fu) {
        uint32_t verts = (op & 0x08u) ? 4u : 3u;
        uint32_t gouraud = (op & 0x10u) ? 1u : 0u;
        uint32_t textured = (op & 0x04u) ? 1u : 0u;
        uint32_t stride = 1u + gouraud + textured;

        p->is_poly = 1u;
        p->is_quad = (verts == 4u) ? 1u : 0u;
        p->is_gouraud = (uint8_t)gouraud;
        p->is_textured = (uint8_t)textured;
        p->is_semi_transparent = (op & 0x02u) ? 1u : 0u;

        int32_t min_x = 0, max_x = 0, min_y = 0, max_y = 0;
        for (uint32_t i = 0; i < verts; ++i) {
            uint32_t idx = 1u + i * stride;
            if (idx >= nwords)
                break;
            int32_t vx = unpack_s16_lo(words[idx]);
            int32_t vy = unpack_s16_hi(words[idx]);
            if (i == 0u) {
                min_x = max_x = vx;
                min_y = max_y = vy;
            } else {
                if (vx < min_x) min_x = vx;
                if (vx > max_x) max_x = vx;
                if (vy < min_y) min_y = vy;
                if (vy > max_y) max_y = vy;
            }
        }
        p->min_x = min_x;
        p->max_x = max_x;
        p->min_y = min_y;
        p->max_y = max_y;
        p->x = min_x;
        p->y = min_y;
        p->w = (max_x > min_x) ? (max_x - min_x) : 0;
        p->h = (max_y > min_y) ? (max_y - min_y) : 0;
        return;
    }

    if (op >= 0x60u && op <= 0x7Fu) {
        uint32_t size_sel = (op >> 3) & 3u;
        uint32_t textured = (op & 0x04u) ? 1u : 0u;
        int32_t x = (nwords > 1u) ? unpack_s16_lo(words[1]) : 0;
        int32_t y = (nwords > 1u) ? unpack_s16_hi(words[1]) : 0;
        int32_t w = 0, h = 0;

        p->is_rect = 1u;
        p->is_textured = (uint8_t)textured;
        p->is_semi_transparent = (op & 0x02u) ? 1u : 0u;

        if (size_sel == 0u) {
            uint32_t sz_idx = textured ? 3u : 2u;
            if (sz_idx < nwords) {
                w = unpack_s16_lo(words[sz_idx]);
                h = unpack_s16_hi(words[sz_idx]);
            }
        } else if (size_sel == 1u) {
            w = 1; h = 1;
        } else if (size_sel == 2u) {
            w = 8; h = 8;
        } else {
            w = 16; h = 16;
        }
        if (w < 0) w = 0;
        if (h < 0) h = 0;
        p->x = x;
        p->y = y;
        p->w = w;
        p->h = h;
        p->min_x = x;
        p->max_x = x + w;
        p->min_y = y;
        p->max_y = y + h;
        return;
    }

    if (op == 0x02u && nwords >= 3u) {
        /* Quick VRAM fill rectangle. */
        int32_t x = (int32_t)(words[1] & 0x3F0u);
        int32_t y = (int32_t)((words[1] >> 16) & 0x1FFu);
        int32_t w = (int32_t)((((words[2] & 0x3FFu) + 0x0Fu) & ~0x0Fu));
        int32_t h = (int32_t)((words[2] >> 16) & 0x1FFu);
        p->is_rect = 1u;
        p->x = x; p->y = y; p->w = w; p->h = h;
        p->min_x = x; p->max_x = x + w;
        p->min_y = y; p->max_y = y + h;
        return;
    }

    if (op >= 0x40u && op <= 0x5Fu && nwords >= 3u) {
        uint32_t gouraud = (op & 0x10u) ? 1u : 0u;
        p->is_line = 1u;
        p->is_gouraud = (uint8_t)gouraud;
        p->is_semi_transparent = (op & 0x02u) ? 1u : 0u;

        int32_t x0 = unpack_s16_lo(words[1]);
        int32_t y0 = unpack_s16_hi(words[1]);
        uint32_t idx1 = gouraud ? 3u : 2u;
        int32_t x1 = (idx1 < nwords) ? unpack_s16_lo(words[idx1]) : x0;
        int32_t y1 = (idx1 < nwords) ? unpack_s16_hi(words[idx1]) : y0;
        p->min_x = (x0 < x1) ? x0 : x1;
        p->max_x = (x0 > x1) ? x0 : x1;
        p->min_y = (y0 < y1) ? y0 : y1;
        p->max_y = (y0 > y1) ? y0 : y1;
        p->x = p->min_x;
        p->y = p->min_y;
        p->w = p->max_x - p->min_x;
        p->h = p->max_y - p->min_y;
    }
}

TkOtWalkResult tk_ot_walk(const uint8_t *ram,
                          size_t ram_size,
                          uint32_t head_addr,
                          const TkOtWalkLimits *limits,
                          TkOtCmdCallback cb,
                          void *user) {
    TkOtWalkResult res;
    memset(&res, 0, sizeof(res));

    if (!ram || ram_size < 4u) {
        res.stop_reason = TK_OT_STOP_INVALID_ARGS;
        return res;
    }

    const uint32_t ram_limit = (ram_size >= TK_PS1_RAM_SIZE)
                                   ? TK_PS1_RAM_SIZE
                                   : (uint32_t)ram_size;
    const uint32_t max_nodes = (limits && limits->max_nodes > 0u)
                                   ? limits->max_nodes
                                   : TK_OT_DEFAULT_MAX_NODES;
    const uint32_t max_packets = (limits && limits->max_packets > 0u)
                                     ? limits->max_packets
                                     : TK_OT_DEFAULT_MAX_PACKETS;
    const uint32_t max_commands = (limits && limits->max_commands > 0u)
                                      ? limits->max_commands
                                      : TK_OT_DEFAULT_MAX_COMMANDS;

    /* Exact O(1) visited bitset across all 524,288 4-byte aligned RAM words (64 KiB). */
    uint8_t visited_bits[TK_PS1_RAM_SIZE / 32u];
    memset(visited_bits, 0, sizeof(visited_bits));

    uint32_t current = head_addr;
    int32_t draw_off_x = 0;
    int32_t draw_off_y = 0;

    for (;;) {
        uint32_t phys = 0u;
        if (!tk_ram_addr_to_phys(current, ram_limit, &phys)) {
            res.stop_reason = TK_OT_STOP_OUT_OF_BOUNDS;
            res.fault_addr = current;
            return res;
        }
        if ((phys & 3u) != 0u) {
            res.stop_reason = TK_OT_STOP_MISALIGNED;
            res.fault_addr = current;
            return res;
        }
        if (phys + 4u > ram_limit) {
            res.stop_reason = TK_OT_STOP_OUT_OF_BOUNDS;
            res.fault_addr = current;
            return res;
        }

        /* Cycle detection before revisiting any node. */
        uint32_t word_idx = phys >> 2;
        uint8_t bit_mask = (uint8_t)(1u << (word_idx & 7u));
        if ((visited_bits[word_idx >> 3] & bit_mask) != 0u) {
            res.stop_reason = TK_OT_STOP_CYCLE;
            res.fault_addr = phys;
            return res;
        }
        if (res.nodes_visited >= max_nodes) {
            res.stop_reason = TK_OT_STOP_NODE_LIMIT;
            res.fault_addr = phys;
            return res;
        }

        visited_bits[word_idx >> 3] |= bit_mask;
        res.last_addr = phys;
        uint32_t node_index = res.nodes_visited++;

        uint32_t tag = read_le32(ram + phys);
        uint32_t next_link = tag & 0x00FFFFFFu;
        uint32_t payload_words = tag >> 24;

        if (payload_words > 0u) {
            if (res.packets_visited >= max_packets) {
                res.stop_reason = TK_OT_STOP_PACKET_LIMIT;
                res.fault_addr = phys;
                return res;
            }
            if (payload_words > (ram_limit - phys - 4u) / 4u) {
                res.stop_reason = TK_OT_STOP_PAYLOAD_OOB;
                res.fault_addr = phys;
                return res;
            }
            res.packets_visited++;

            uint32_t wi = 0u;
            while (wi < payload_words) {
                uint32_t cmd_phys = phys + 4u + wi * 4u;
                uint32_t w0 = read_le32(ram + cmd_phys);
                uint8_t op = (uint8_t)(w0 >> 24);
                int cmd_words = tk_gp0_command_words(op);

                if (cmd_words == 0) {
                    res.invalid_commands++;
                    break;
                }

                uint32_t actual_words = 0u;
                if (cmd_words < 0) {
                    /* Terminated polyline: scan within payload_words for 0x50005000. */
                    uint32_t min_words = (op & 0x10u) ? 4u : 3u;
                    bool found_term = false;
                    uint32_t scan = wi + min_words;
                    while (scan < payload_words) {
                        uint32_t w_term = read_le32(ram + phys + 4u + scan * 4u);
                        if ((w_term & 0xF000F000u) == 0x50005000u) {
                            actual_words = (scan - wi) + 1u;
                            found_term = true;
                            break;
                        }
                        scan++;
                    }
                    if (!found_term) {
                        res.invalid_commands++;
                        break;
                    }
                } else {
                    actual_words = (uint32_t)cmd_words;
                    if (wi + actual_words > payload_words) {
                        res.invalid_commands++;
                        break;
                    }
                }

                if (op == 0xE5u) {
                    draw_off_x = sign_extend_11(w0 & 0x7FFu);
                    draw_off_y = sign_extend_11((w0 >> 11) & 0x7FFu);
                }

                if (res.commands_emitted >= max_commands) {
                    res.stop_reason = TK_OT_STOP_COMMAND_LIMIT;
                    res.fault_addr = cmd_phys;
                    return res;
                }

                TkGp0Prim prim;
                memset(&prim, 0, sizeof(prim));
                prim.packet_addr = phys;
                prim.cmd_addr = cmd_phys;
                prim.ot_node_index = node_index;
                prim.opcode = op;
                prim.word_count = (uint8_t)((actual_words <= 255u) ? actual_words : 255u);
                prim.draw_offset_x = draw_off_x;
                prim.draw_offset_y = draw_off_y;

                uint32_t copy_n = (actual_words < 16u) ? actual_words : 16u;
                for (uint32_t k = 0; k < copy_n; ++k)
                    prim.words[k] = read_le32(ram + cmd_phys + k * 4u);

                decode_gp0_geometry(prim.words, copy_n, &prim);
                res.commands_emitted++;

                if (cb && !cb(&prim, user)) {
                    res.stop_reason = TK_OT_STOP_EARLY_CALLBACK;
                    return res;
                }

                wi += actual_words;
            }
        }

        if (next_link == TK_OT_TERMINATOR) {
            res.stop_reason = TK_OT_STOP_TERMINATOR;
            return res;
        }
        current = next_link;
    }
}

/* -------------------------------------------------------------------------
 * Unified Transform & Cursor Hit-Testing
 * ------------------------------------------------------------------------- */

TkWsTransform2D tk_ws_build_group_transform(const TkWsViewport *vp,
                                            TkPrimGroup group,
                                            TkWsPlaceAction action) {
    TkWsTransform2D tx = { 1.0, 1.0, 0.0, 0.0, 1.0 };
    if (!vp)
        return tx;

    tx.dpi_scale = vp->dpi_scale;
    tx.scale_x = vp->scale_x;
    tx.scale_y = vp->scale_y;
    tx.offset_x = vp->safe_43_f.x;
    tx.offset_y = vp->safe_43_f.y;

    if (!vp->widescreen_enabled || action == TK_WS_ACTION_PASSTHROUGH_43)
        return tx;

    switch (action) {
        case TK_WS_ACTION_EXPAND_FULLWIDTH:
            /* Stretch linearly across the complete 16:9 canvas horizontally. */
            tx.scale_x = vp->canvas_f.w / (double)vp->ref_w;
            tx.offset_x = vp->canvas_f.x;
            break;

        case TK_WS_ACTION_ANCHOR_LEFT:
            if (group == TK_PRIM_GROUP_DECORATIVE_BORDER) {
                /* Extend outer decorative borders to the full wide canvas edge. */
                tx.offset_x = vp->safe_43_f.x - (double)vp->wing_left.w;
            } else {
                tx.offset_x = vp->safe_43_f.x - (double)vp->hud_shift_x_px;
            }
            break;

        case TK_WS_ACTION_ANCHOR_RIGHT:
            if (group == TK_PRIM_GROUP_DECORATIVE_BORDER) {
                /* Extend outer decorative borders to the full wide canvas edge. */
                tx.offset_x = vp->safe_43_f.x + (double)vp->wing_right.w;
            } else {
                tx.offset_x = vp->safe_43_f.x + (double)vp->hud_shift_x_px;
            }
            break;

        case TK_WS_ACTION_ANCHOR_CORNER:
            if (group == TK_PRIM_GROUP_HUD_P1_TL) {
                tx.offset_x = vp->safe_43_f.x - (double)vp->hud_shift_x_px;
                tx.offset_y = vp->safe_43_f.y + (double)vp->hud_inset_y_px;
            } else if (group == TK_PRIM_GROUP_HUD_P2_TR) {
                tx.offset_x = vp->safe_43_f.x + (double)vp->hud_shift_x_px;
                tx.offset_y = vp->safe_43_f.y + (double)vp->hud_inset_y_px;
            } else if (group == TK_PRIM_GROUP_HUD_P3_BL) {
                tx.offset_x = vp->safe_43_f.x - (double)vp->hud_shift_x_px;
                tx.offset_y = vp->safe_43_f.y - (double)vp->hud_inset_y_px;
            } else if (group == TK_PRIM_GROUP_HUD_P4_BR) {
                tx.offset_x = vp->safe_43_f.x + (double)vp->hud_shift_x_px;
                tx.offset_y = vp->safe_43_f.y - (double)vp->hud_inset_y_px;
            }
            break;

        case TK_WS_ACTION_CENTER_SAFE:
        case TK_WS_ACTION_WORLD_WIDE:
        case TK_WS_ACTION_BAR_FILL_RATIO:
        case TK_WS_ACTION_PASSTHROUGH_43:
        default:
            /* Centered 4:3 origin inside 16:9 canvas with uniform physical aspect. */
            break;
    }

    return tx;
}

TkWsPointF tk_ws_guest_to_physical(const TkWsTransform2D *tx, double gx, double gy) {
    TkWsPointF p = { gx, gy };
    if (!tx)
        return p;
    p.x = gx * tx->scale_x + tx->offset_x;
    p.y = gy * tx->scale_y + tx->offset_y;
    return p;
}

TkWsPointF tk_ws_physical_to_guest(const TkWsTransform2D *tx, double px, double py) {
    TkWsPointF p = { px, py };
    if (!tx || tx->scale_x == 0.0 || tx->scale_y == 0.0)
        return p;
    p.x = (px - tx->offset_x) / tx->scale_x;
    p.y = (py - tx->offset_y) / tx->scale_y;
    return p;
}

TkWsPointF tk_ws_guest_to_logical(const TkWsTransform2D *tx, double gx, double gy) {
    TkWsPointF p = tk_ws_guest_to_physical(tx, gx, gy);
    if (tx && tx->dpi_scale > 0.0) {
        p.x /= tx->dpi_scale;
        p.y /= tx->dpi_scale;
    }
    return p;
}

TkWsPointF tk_ws_logical_to_guest(const TkWsTransform2D *tx, double lx, double ly) {
    double scale = (tx && tx->dpi_scale > 0.0) ? tx->dpi_scale : 1.0;
    return tk_ws_physical_to_guest(tx, lx * scale, ly * scale);
}

TkWsRectF tk_ws_transform_rect_physical(const TkWsTransform2D *tx,
                                        const TkWsRectF *guest_rect) {
    TkWsRectF out = { 0.0, 0.0, 0.0, 0.0 };
    if (!tx || !guest_rect)
        return out;
    TkWsPointF p0 = tk_ws_guest_to_physical(tx, guest_rect->x, guest_rect->y);
    TkWsPointF p1 = tk_ws_guest_to_physical(tx,
                                            guest_rect->x + guest_rect->w,
                                            guest_rect->y + guest_rect->h);
    out.x = p0.x;
    out.y = p0.y;
    out.w = (p1.x > p0.x) ? (p1.x - p0.x) : 0.0;
    out.h = (p1.y > p0.y) ? (p1.y - p0.y) : 0.0;
    return out;
}

TkWsRectF tk_ws_transform_rect_logical(const TkWsTransform2D *tx,
                                       const TkWsRectF *guest_rect) {
    TkWsRectF phys = tk_ws_transform_rect_physical(tx, guest_rect);
    if (tx && tx->dpi_scale > 0.0) {
        phys.x /= tx->dpi_scale;
        phys.y /= tx->dpi_scale;
        phys.w /= tx->dpi_scale;
        phys.h /= tx->dpi_scale;
    }
    return phys;
}

bool tk_ws_hit_test_physical(const TkWsTransform2D *tx,
                             const TkWsRectF *guest_rect,
                             double px,
                             double py) {
    if (!tx || !guest_rect || guest_rect->w <= 0.0 || guest_rect->h <= 0.0)
        return false;
    TkWsPointF g = tk_ws_physical_to_guest(tx, px, py);
    return g.x >= guest_rect->x && g.x < guest_rect->x + guest_rect->w &&
           g.y >= guest_rect->y && g.y < guest_rect->y + guest_rect->h;
}

bool tk_ws_hit_test_logical(const TkWsTransform2D *tx,
                            const TkWsRectF *guest_rect,
                            double lx,
                            double ly) {
    if (!tx || !guest_rect || guest_rect->w <= 0.0 || guest_rect->h <= 0.0)
        return false;
    TkWsPointF g = tk_ws_logical_to_guest(tx, lx, ly);
    return g.x >= guest_rect->x && g.x < guest_rect->x + guest_rect->w &&
           g.y >= guest_rect->y && g.y < guest_rect->y + guest_rect->h;
}

/* -------------------------------------------------------------------------
 * Bar Fill Ratio Reconstruction (Pixel-Perfect Endpoints)
 * ------------------------------------------------------------------------- */

TkWsRectI tk_ws_rebuild_bar_fill(const TkWsRectI *guest_base,
                                 const TkWsRectI *guest_fill,
                                 const TkWsRectI *placed_base,
                                 TkBarFillDir dir,
                                 double *out_ratio) {
    TkWsRectI out = { 0, 0, 0, 0 };
    if (out_ratio)
        *out_ratio = 0.0;
    if (!guest_base || !guest_fill || !placed_base ||
        guest_base->w <= 0 || placed_base->w <= 0 || placed_base->h <= 0) {
        return out;
    }

    /* Clip guest fill span strictly inside guest base horizontal span. */
    int32_t gb_x0 = guest_base->x;
    int32_t gb_x1 = guest_base->x + guest_base->w;
    int32_t gf_x0 = guest_fill->x;
    int32_t gf_x1 = guest_fill->x + guest_fill->w;

    int32_t cl_x0 = (gf_x0 > gb_x0) ? gf_x0 : gb_x0;
    int32_t cl_x1 = (gf_x1 < gb_x1) ? gf_x1 : gb_x1;
    int32_t raw_w = (cl_x1 > cl_x0) ? (cl_x1 - cl_x0) : 0;

    /* Resolve fill direction automatically if AUTO. */
    TkBarFillDir resolved_dir = dir;
    if (resolved_dir == TK_BAR_FILL_AUTO) {
        int32_t dist_left = (cl_x0 >= gb_x0) ? (cl_x0 - gb_x0) : (gb_x0 - cl_x0);
        int32_t dist_right = (gb_x1 >= cl_x1) ? (gb_x1 - cl_x1) : (cl_x1 - gb_x1);
        resolved_dir = (dist_right < dist_left) ? TK_BAR_FILL_RTL : TK_BAR_FILL_LTR;
    }

    double ratio = clamp_d((double)raw_w / (double)guest_base->w, 0.0, 1.0);
    if (out_ratio)
        *out_ratio = ratio;

    /* Reconstruct vertical bounds faithfully relative to placed_base. */
    if (guest_base->h > 0 &&
        guest_fill->y == guest_base->y &&
        guest_fill->h == guest_base->h) {
        out.y = placed_base->y;
        out.h = placed_base->h;
    } else if (guest_base->h > 0 && guest_fill->h > 0) {
        double rel_y0 = clamp_d((double)(guest_fill->y - guest_base->y) /
                                    (double)guest_base->h,
                                0.0, 1.0);
        double rel_y1 = clamp_d((double)((guest_fill->y + guest_fill->h) - guest_base->y) /
                                    (double)guest_base->h,
                                0.0, 1.0);
        int32_t py0 = placed_base->y + round_i32(rel_y0 * (double)placed_base->h);
        int32_t py1 = placed_base->y + round_i32(rel_y1 * (double)placed_base->h);
        out.y = py0;
        out.h = (py1 > py0) ? (py1 - py0) : 1;
    } else {
        out.y = placed_base->y;
        out.h = placed_base->h;
    }

    /* Exact endpoint rules: 0 -> 0px, 1/N -> >=1px, (N-1)/N -> <base_w, N/N -> base_w. */
    int32_t out_w = 0;
    if (raw_w <= 0) {
        out_w = 0;
    } else if (raw_w >= guest_base->w) {
        out_w = placed_base->w;
    } else {
        out_w = round_i32(ratio * (double)placed_base->w);
        if (out_w < 1)
            out_w = 1;
        if (placed_base->w > 1 && out_w >= placed_base->w)
            out_w = placed_base->w - 1;
    }

    out.w = out_w;
    if (resolved_dir == TK_BAR_FILL_RTL) {
        out.x = (placed_base->x + placed_base->w) - out_w;
    } else {
        out.x = placed_base->x;
    }
    return out;
}

/* -------------------------------------------------------------------------
 * Primitive Group Classifier & 16:9 Placement Engine
 * ------------------------------------------------------------------------- */

static bool is_full_width_span(const TkGp0Prim *p, uint32_t ref_w) {
    return p->w >= (int32_t)ref_w - 4 &&
           p->x <= 2 &&
           (p->x + p->w) >= (int32_t)ref_w - 2;
}

static bool is_full_height_span(const TkGp0Prim *p, uint32_t ref_h) {
    return p->h >= (int32_t)ref_h - 4 &&
           p->y <= 2 &&
           (p->y + p->h) >= (int32_t)ref_h - 2;
}

static TkPrimGroup corner_group_for_slot(int8_t slot) {
    switch (slot) {
        case 0:  return TK_PRIM_GROUP_HUD_P1_TL;
        case 1:  return TK_PRIM_GROUP_HUD_P2_TR;
        case 2:  return TK_PRIM_GROUP_HUD_P3_BL;
        case 3:  return TK_PRIM_GROUP_HUD_P4_BR;
        default: return TK_PRIM_GROUP_HUD_CENTER;
    }
}

static int8_t infer_corner_slot(const TkGp0Prim *p, uint32_t ref_w, uint32_t ref_h) {
    int32_t cx = p->x + p->w / 2;
    int32_t cy = p->y + p->h / 2;
    int32_t left_band = (int32_t)(ref_w * 42u / 100u);
    int32_t right_band = (int32_t)(ref_w * 58u / 100u);
    int32_t top_band = (int32_t)(ref_h * 35u / 100u);
    int32_t bottom_band = (int32_t)(ref_h * 65u / 100u);

    if (cx <= left_band && cy <= top_band)
        return 0; /* P1 Top-Left */
    if (cx >= right_band && cy <= top_band)
        return 1; /* P2 Top-Right */
    if (cx <= left_band && cy >= bottom_band)
        return 2; /* P3 Bottom-Left */
    if (cx >= right_band && cy >= bottom_band)
        return 3; /* P4 Bottom-Right */
    return -1;    /* Center */
}

TkWsPrimPlacement tk_ws_place_prim(const TkWsViewport *vp,
                                   const TkSceneClassification *scene,
                                   const TkGp0Prim *prim,
                                   const TkPrimHint *hint) {
    TkWsPrimPlacement out;
    memset(&out, 0, sizeof(out));
    out.group = TK_PRIM_GROUP_UNKNOWN;
    out.elem_kind = hint ? hint->elem_kind : TK_HUD_ELEM_GENERIC;
    out.action = TK_WS_ACTION_PASSTHROUGH_43;
    out.player_slot = -1;

    if (!vp || !prim)
        return out;

    TkWsRectF guest_rect = {
        (double)prim->x, (double)prim->y,
        (double)prim->w, (double)prim->h
    };

    const TkSceneId primary = scene ? scene->primary_scene : TK_SCENE_UNKNOWN;
    const TkSceneId overlay = scene ? scene->transition_overlay_scene : TK_SCENE_UNKNOWN;
    const bool wide = vp->widescreen_enabled &&
                      (scene ? scene->wide_active : true);
    out.uses_widescreen = wide;

    /* Strict 4:3 identity when widescreen is disabled or BIOS boot. */
    if (!wide) {
        out.action = TK_WS_ACTION_PASSTHROUGH_43;
        out.transform = tk_ws_build_group_transform(vp, out.group, out.action);
        out.out_rect_f = tk_ws_transform_rect_physical(&out.transform, &guest_rect);
        out.out_rect = tk_ws_rect_round_px(&out.out_rect_f);
        out.preserves_aspect = true;
        return out;
    }

    /* 1. Fullscreen fades & dimmers ALWAYS expand across the full 16:9 canvas
     *    in every scene (including pause dimmers and fade-out transitions). */
    const bool full_w = is_full_width_span(prim, vp->ref_w);
    const bool full_h = is_full_height_span(prim, vp->ref_h);
    const bool is_untextured_flat = (!prim->is_textured) &&
                                    (prim->is_rect || prim->is_quad);

    if (full_w && full_h && is_untextured_flat) {
        out.group = TK_PRIM_GROUP_FULLSCREEN_FADE;
        out.action = TK_WS_ACTION_EXPAND_FULLWIDTH;
        out.transform = tk_ws_build_group_transform(vp, out.group, out.action);
        out.out_rect = vp->canvas;
        out.out_rect_f = vp->canvas_f;
        out.spans_full_canvas = true;
        out.preserves_aspect = false;
        return out;
    }

    /* 2. Full-width horizontal backgrounds, borders, and sky/menu backdrops. */
    const bool is_still_or_fmv_scene =
        tk_scene_inventory_get(primary)->is_finite_still ||
        tk_scene_inventory_get(primary)->is_fmv;

    if (full_w && !(hint && hint->is_world_3d) &&
        !(is_still_or_fmv_scene && prim->is_textured && full_h)) {
        out.group = TK_PRIM_GROUP_FULLWIDTH_BG;
        out.action = TK_WS_ACTION_EXPAND_FULLWIDTH;
        out.transform = tk_ws_build_group_transform(vp, out.group, out.action);
        out.out_rect_f = tk_ws_transform_rect_physical(&out.transform, &guest_rect);
        /* Snap horizontal edges cleanly to full canvas width to prevent seams. */
        out.out_rect_f.x = vp->canvas_f.x;
        out.out_rect_f.w = vp->canvas_f.w;
        out.out_rect = tk_ws_rect_round_px(&out.out_rect_f);
        out.out_rect.x = vp->canvas.x;
        out.out_rect.w = vp->canvas.w;
        out.spans_full_canvas = true;
        out.preserves_aspect = false;
        return out;
    }

    /* 3. Pause / modal overlay items drawn over a base scene stay centered
     *    while the underlying base scene keeps its 16:9 layout untouched. */
    if ((hint && hint->is_overlay_layer) && overlay == TK_SCENE_PAUSE_OVERLAY) {
        out.group = TK_PRIM_GROUP_MENU_PANEL_CENTER;
        out.action = TK_WS_ACTION_CENTER_SAFE;
        out.transform = tk_ws_build_group_transform(vp, out.group, out.action);
        out.out_rect_f = tk_ws_transform_rect_physical(&out.transform, &guest_rect);
        out.out_rect = tk_ws_rect_round_px(&out.out_rect_f);
        out.preserves_aspect = true;
        return out;
    }

    /* 4. 3D world geometry (fights, finishers, practice, attract demo). */
    if (hint && hint->is_world_3d) {
        out.group = TK_PRIM_GROUP_WORLD_3D;
        out.action = TK_WS_ACTION_WORLD_WIDE;
        out.transform = tk_ws_build_group_transform(vp, out.group, out.action);
        out.out_rect_f = tk_ws_transform_rect_physical(&out.transform, &guest_rect);
        out.out_rect = tk_ws_rect_round_px(&out.out_rect_f);
        out.preserves_aspect = true;
        return out;
    }

    /* 5. Fight / Practice / Attract HUD (4-corner anchoring + bar fill rebuild + centered timer/callouts). */
    const bool is_fight_hud_scene =
        (primary == TK_SCENE_FIGHT_3D ||
         primary == TK_SCENE_FIGHT_FINISHER ||
         primary == TK_SCENE_PRACTICE ||
         primary == TK_SCENE_ATTRACT_DEMO);

    if (is_fight_hud_scene) {
        /* Explicit center elements (timer, callouts) never split or duplicate. */
        if (out.elem_kind == TK_HUD_ELEM_TIMER ||
            out.elem_kind == TK_HUD_ELEM_CALLOUT) {
            out.group = TK_PRIM_GROUP_HUD_CENTER;
            out.action = TK_WS_ACTION_CENTER_SAFE;
            out.player_slot = -1;
            out.transform = tk_ws_build_group_transform(vp, out.group, out.action);
            out.out_rect_f = tk_ws_transform_rect_physical(&out.transform, &guest_rect);
            out.out_rect = tk_ws_rect_round_px(&out.out_rect_f);
            out.preserves_aspect = true;
            return out;
        }

        /* Thrill Kill's live GAME.EXE 4P combat HUD is a single horizontal top row
         * (P1..P4 at 120px stride across x=[-240..+235]) and Practice HUD combines
         * OT quads with direct DrawPrim text. Keep generic/unassigned fight HUD
         * primitives rigidly centered inside the 4:3 safe band (edge = 0) across
         * 16:9, 21:9, and 32:9 so P1..P4 bars never tear and "3 HIT" never detaches.
         * Explicit corner-element hints (portraits, paired bar bases/fills, tags,
         * elimination markers, or explicit player_slot 0..3) retain corner anchoring. */
        const bool explicit_corner_hint =
            (hint != NULL) &&
            ((hint->player_slot >= 0 && hint->player_slot <= 3) ||
             out.elem_kind == TK_HUD_ELEM_PORTRAIT ||
             out.elem_kind == TK_HUD_ELEM_BAR_BASE ||
             out.elem_kind == TK_HUD_ELEM_BAR_FILL ||
             out.elem_kind == TK_HUD_ELEM_BAR_FLASH ||
             out.elem_kind == TK_HUD_ELEM_ELIM_MARKER ||
             out.elem_kind == TK_HUD_ELEM_PLAYER_TAG);

        int8_t slot = -1;
        if (explicit_corner_hint) {
            slot = (hint->player_slot >= 0 && hint->player_slot <= 3)
                       ? hint->player_slot
                       : infer_corner_slot(prim, vp->ref_w, vp->ref_h);
        }
        out.player_slot = slot;

        if (slot >= 0) {
            out.group = corner_group_for_slot(slot);

            /* Bar fills & flashes rebuild strictly from parent bar base ratio. */
            if (hint && hint->bar_ctx.active &&
                (out.elem_kind == TK_HUD_ELEM_BAR_FILL ||
                 out.elem_kind == TK_HUD_ELEM_BAR_FLASH)) {
                TkBarFillDir dir = hint->bar_ctx.dir;
                if (dir == TK_BAR_FILL_AUTO)
                    dir = (slot == 1 || slot == 3) ? TK_BAR_FILL_RTL : TK_BAR_FILL_LTR;

                TkWsRectI guest_fill = { prim->x, prim->y, prim->w, prim->h };
                out.action = TK_WS_ACTION_BAR_FILL_RATIO;
                out.transform = tk_ws_build_group_transform(
                    vp, out.group, TK_WS_ACTION_ANCHOR_CORNER);
                out.out_rect = tk_ws_rebuild_bar_fill(
                    &hint->bar_ctx.guest_base_rect,
                    &guest_fill,
                    &hint->bar_ctx.placed_base_rect,
                    dir,
                    &out.bar_ratio);
                out.out_rect_f.x = (double)out.out_rect.x;
                out.out_rect_f.y = (double)out.out_rect.y;
                out.out_rect_f.w = (double)out.out_rect.w;
                out.out_rect_f.h = (double)out.out_rect.h;
                out.preserves_aspect = false;
                return out;
            }

            /* Rigidly anchor portrait, bar base, elim marker, player tag toward corner. */
            out.action = TK_WS_ACTION_ANCHOR_CORNER;
            out.transform = tk_ws_build_group_transform(vp, out.group, out.action);
            out.out_rect_f = tk_ws_transform_rect_physical(&out.transform, &guest_rect);
            out.out_rect = tk_ws_rect_round_px(&out.out_rect_f);
            out.preserves_aspect = true; /* Portraits & markers NEVER stretched! */
            return out;
        }

        /* Unassigned mid-screen fight HUD stays safely centered. */
        out.group = TK_PRIM_GROUP_HUD_CENTER;
        out.action = TK_WS_ACTION_CENTER_SAFE;
        out.transform = tk_ws_build_group_transform(vp, out.group, out.action);
        out.out_rect_f = tk_ws_transform_rect_physical(&out.transform, &guest_rect);
        out.out_rect = tk_ws_rect_round_px(&out.out_rect_f);
        out.preserves_aspect = true;
        return out;
    }

    /* 6. Character & Arena Select: centered roster grid + outward player panels. */
    if (primary == TK_SCENE_CHAR_SELECT || primary == TK_SCENE_ARENA_SELECT) {
        if (hint && hint->player_slot >= 0 && hint->player_slot <= 3 &&
            out.elem_kind != TK_HUD_ELEM_CURSOR) {
            bool is_left = (hint->player_slot == 0 || hint->player_slot == 2);
            out.player_slot = hint->player_slot;
            out.group = is_left ? TK_PRIM_GROUP_SELECT_PLAYER_LEFT
                                : TK_PRIM_GROUP_SELECT_PLAYER_RIGHT;
            out.action = is_left ? TK_WS_ACTION_ANCHOR_LEFT : TK_WS_ACTION_ANCHOR_RIGHT;
            out.transform = tk_ws_build_group_transform(vp, out.group, out.action);
            out.out_rect_f = tk_ws_transform_rect_physical(&out.transform, &guest_rect);
            out.out_rect = tk_ws_rect_round_px(&out.out_rect_f);
            out.preserves_aspect = true;
            return out;
        }

        out.group = TK_PRIM_GROUP_ROSTER_GRID;
        out.action = TK_WS_ACTION_CENTER_SAFE;
        out.transform = tk_ws_build_group_transform(vp, out.group, out.action);
        out.out_rect_f = tk_ws_transform_rect_physical(&out.transform, &guest_rect);
        out.out_rect = tk_ws_rect_round_px(&out.out_rect_f);
        out.preserves_aspect = true;
        return out;
    }

    /* 7. Decorative vertical outer edge chrome on menus. */
    if (prim->h >= (int32_t)(vp->ref_h / 2u) && prim->w > 0 && prim->w <= 24) {
        if (prim->x <= 8) {
            out.group = TK_PRIM_GROUP_DECORATIVE_BORDER;
            out.action = TK_WS_ACTION_ANCHOR_LEFT;
            out.transform = tk_ws_build_group_transform(vp, out.group, out.action);
            out.out_rect_f = tk_ws_transform_rect_physical(&out.transform, &guest_rect);
            out.out_rect = tk_ws_rect_round_px(&out.out_rect_f);
            out.preserves_aspect = true;
            return out;
        }
        if (prim->x + prim->w >= (int32_t)vp->ref_w - 8) {
            out.group = TK_PRIM_GROUP_DECORATIVE_BORDER;
            out.action = TK_WS_ACTION_ANCHOR_RIGHT;
            out.transform = tk_ws_build_group_transform(vp, out.group, out.action);
            out.out_rect_f = tk_ws_transform_rect_physical(&out.transform, &guest_rect);
            out.out_rect = tk_ws_rect_round_px(&out.out_rect_f);
            out.preserves_aspect = true;
            return out;
        }
    }

    /* 8. Default for Warning, Title, Main Menu, Options, Memcard, Results, Continue,
     *    Controls, Game Over, Stills: preserve exact aspect centered in safe_43. */
    out.group = TK_PRIM_GROUP_MENU_PANEL_CENTER;
    out.action = TK_WS_ACTION_CENTER_SAFE;
    out.transform = tk_ws_build_group_transform(vp, out.group, out.action);
    out.out_rect_f = tk_ws_transform_rect_physical(&out.transform, &guest_rect);
    out.out_rect = tk_ws_rect_round_px(&out.out_rect_f);
    out.preserves_aspect = true;
    return out;
}

/* -------------------------------------------------------------------------
 * 16:9 Industrial Frame Composition for Finite 4:3 Stills & STR Movies
 * ------------------------------------------------------------------------- */

static TkWsFrameStyle frame_style_for_scene(TkSceneId scene_id) {
    switch (scene_id) {
        case TK_SCENE_WARNING:
        case TK_SCENE_GAME_OVER:
        case TK_SCENE_TITLE:
        case TK_SCENE_MAIN_MENU:
            return TK_FRAME_STYLE_ASYLUM_STEEL;
        case TK_SCENE_LOADING:
        case TK_SCENE_MATCH_RESULTS:
        case TK_SCENE_MODE_SELECT:
        case TK_SCENE_CHAR_SELECT:
        case TK_SCENE_ARENA_SELECT:
        case TK_SCENE_CONTINUE:
            return TK_FRAME_STYLE_BRUSHED_IRON;
        case TK_SCENE_OPTIONS:
        case TK_SCENE_CONTROLS_DIAGRAM:
        case TK_SCENE_MEMCARD:
            return TK_FRAME_STYLE_SCHEMATIC_PLATE;
        case TK_SCENE_FMV_PARADOX:
        case TK_SCENE_FMV_VIRGIN:
        case TK_SCENE_FMV_CREDITS:
        case TK_SCENE_FMV_ENDING:
            return TK_FRAME_STYLE_CINEMA_STEEL;
        default:
            return TK_FRAME_STYLE_NONE;
    }
}

bool tk_ws_compose_framed_media(const TkWsViewport *vp,
                                TkSceneId scene_id,
                                uint32_t src_w,
                                uint32_t src_h,
                                TkWsFramedComposition *out) {
    if (!vp || !out || !tk_scene_is_valid(scene_id))
        return false;

    memset(out, 0, sizeof(*out));
    out->scene_id = scene_id;
    out->src_w = (src_w > 0u) ? src_w : vp->ref_w;
    out->src_h = (src_h > 0u) ? src_h : vp->ref_h;

    /* Center picture is ALWAYS 100% undistorted 4:3 safe_43: zero crop, zero stretch. */
    out->center_picture = vp->safe_43;
    out->preserves_full_source = true;
    out->uses_blur_fill = false;
    out->uses_stretch = false;

    if (!vp->widescreen_enabled || vp->wing_left.w <= 0 || vp->wing_right.w <= 0) {
        out->style = TK_FRAME_STYLE_NONE;
        out->uses_raw_black_pillarbox = false;
        return true;
    }

    TkWsFrameStyle style = frame_style_for_scene(scene_id);
    if (style == TK_FRAME_STYLE_NONE)
        style = TK_FRAME_STYLE_BRUSHED_IRON;

    out->style = style;
    out->left_wing = vp->wing_left;
    out->right_wing = vp->wing_right;
    out->uses_raw_black_pillarbox = false;

    /* Period-appropriate Thrill Kill palette (near-black, oxblood, tarnished steel). */
    switch (style) {
        case TK_FRAME_STYLE_ASYLUM_STEEL:
            out->wing_bg_rgba = 0x161214FFu; /* Dark charcoal steel */
            out->bevel_rgba   = 0x3E383AFFu; /* Riveted brushed metal seam */
            out->accent_rgba  = 0x6E161BFFu; /* Oxblood hazard trim */
            break;
        case TK_FRAME_STYLE_BRUSHED_IRON:
            out->wing_bg_rgba = 0x141518FFu; /* Brushed iron */
            out->bevel_rgba   = 0x363A40FFu; /* Vertical steel seam */
            out->accent_rgba  = 0x52181CFFu; /* Muted oxblood rail */
            break;
        case TK_FRAME_STYLE_SCHEMATIC_PLATE:
            out->wing_bg_rgba = 0x121417FFu; /* Dark slate schematic plate */
            out->bevel_rgba   = 0x42474EFFu; /* Etched border line */
            out->accent_rgba  = 0x8C7B6BFFu; /* Aged ivory/brass schematic rule */
            break;
        case TK_FRAME_STYLE_CINEMA_STEEL:
        default:
            out->wing_bg_rgba = 0x0E0D0FFFu; /* Matte dark gunmetal (non-distracting) */
            out->bevel_rgba   = 0x262428FFu; /* Subtle low-luminance edge bevel */
            out->accent_rgba  = 0x3A1115FFu; /* Deep oxblood hairline */
            break;
    }

    /* Thin industrial seam bevels placed strictly inside wings (0px overlap on picture!). */
    int32_t bevel_w = round_i32((double)vp->canvas.h * 0.004);
    if (bevel_w < 2) bevel_w = 2;
    if (bevel_w > out->left_wing.w) bevel_w = out->left_wing.w;
    if (bevel_w > out->right_wing.w) bevel_w = out->right_wing.w;

    out->left_seam_bevel.x = (out->left_wing.x + out->left_wing.w) - bevel_w;
    out->left_seam_bevel.y = out->left_wing.y;
    out->left_seam_bevel.w = bevel_w;
    out->left_seam_bevel.h = out->left_wing.h;

    out->right_seam_bevel.x = out->right_wing.x;
    out->right_seam_bevel.y = out->right_wing.y;
    out->right_seam_bevel.w = bevel_w;
    out->right_seam_bevel.h = out->right_wing.h;

    /* Top & bottom industrial trim rails spanning ONLY the side wings. */
    int32_t rail_h = round_i32((double)vp->canvas.h * 0.008);
    if (rail_h < 2) rail_h = 2;
    int32_t rail_inset_y = round_i32((double)vp->canvas.h * 0.03);

    out->left_top_rail.x = out->left_wing.x;
    out->left_top_rail.y = out->left_wing.y + rail_inset_y;
    out->left_top_rail.w = out->left_wing.w - bevel_w;
    out->left_top_rail.h = rail_h;

    out->left_bottom_rail.x = out->left_wing.x;
    out->left_bottom_rail.y = (out->left_wing.y + out->left_wing.h) - rail_inset_y - rail_h;
    out->left_bottom_rail.w = out->left_wing.w - bevel_w;
    out->left_bottom_rail.h = rail_h;

    out->right_top_rail.x = out->right_wing.x + bevel_w;
    out->right_top_rail.y = out->right_wing.y + rail_inset_y;
    out->right_top_rail.w = out->right_wing.w - bevel_w;
    out->right_top_rail.h = rail_h;

    out->right_bottom_rail.x = out->right_wing.x + bevel_w;
    out->right_bottom_rail.y = (out->right_wing.y + out->right_wing.h) - rail_inset_y - rail_h;
    out->right_bottom_rail.w = out->right_wing.w - bevel_w;
    out->right_bottom_rail.h = rail_h;

    return true;
}
