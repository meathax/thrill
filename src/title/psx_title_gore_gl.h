#ifndef PSX_TITLE_GORE_GL_H
#define PSX_TITLE_GORE_GL_H

/* Included by the GL post-effect executor after psx_title_lighting_gl.h, on
 * the context owner. Independent of Path Tracing: psx_title_gore_wanted()
 * alone asks for depth and precise positions. */
#include "psx_capture.h"
#include "psx_title_gore.h"
#include "psx_title_screen.h"

/* Seconds. A scripted capture runs on its picture count instead of the clock on the wall: the same script draws the same pictures. */
static double tk_picture_clock(void) {
    return psx_capture_requested() ? 1000.0 + (double)psx_capture_frame_index() / 60.0 : (double)SDL_GetPerformanceCounter() / (double)SDL_GetPerformanceFrequency();
}

static int tk_gore_was_wanted = 0, tk_light_was_wanted = 0, tk_gore_page = -1, tk_gore_width = 0;
static float tk_gore_between = -1.0f;
static unsigned tk_gore_tag;              /* of the present being drawn */
static GLuint s_depth_tex, s_mask_tex;
static void pfx_mask_wanted_update(void);
static int  pfx_depth_build(int fresh, int lw, int lh);
static int  pfx_mask_build(int fresh, int lw, int lh);
static int  pfx_window_unseen(int with_aa, int mask_ok, int depth_ok);

/* Once per noted present: depth follows the setting without a restart. */
static void tk_gore_poll(int y, int w, int h) {
    /* Its own copy: tk_light is cleared whenever Path Tracing is off. */
    tk_gore_page = h == 240 && (y == 0 || y == 256) ? y / 256 : -1;
    tk_gore_width = w;
    tk_gore_between = -1.0f;
    psx_title_gore_prepare((PsxTitleGoreProc)glk_proc);
    const int want = psx_title_gore_wanted(), light = psx_title_light_wanted();
    if (want == tk_gore_was_wanted && light == tk_light_was_wanted) return;
    if (!want && tk_gore_was_wanted) psx_title_gore_release(0);
    if (!light && tk_light_was_wanted) psx_title_light_release(0);
    tk_gore_was_wanted = want; tk_light_was_wanted = light;
    pfx_mask_wanted_update();
}
/* The provider's picture halfway between two game frames replaces the repeated
 * present of a 30 Hz page; its own rows say nothing about the guest page. */
static void tk_gore_midpoint(int y, int w, int h) { tk_gore_poll(y, w, h); tk_gore_between = 0.5f; }
static void tk_gore_bind_window(void) { p_glBindFramebuffer(PSXGL_FRAMEBUFFER, 0); }

/* What lies behind the sprites the title draws itself: the draw area as it stands
 * when the first of them comes up (GpuHdHiddenRects.behind). */
static GLuint tk_behind_tex, tk_behind_fbo;
static int tk_behind_size[2], tk_behind_rect[4], tk_behind_scale;
static struct { GLuint tex; float tw, th; int sx, sy, dx, dy, w, h, lx, ly, lw, lh; } tk_screen_src;
static void tk_behind_keep(void) {
    const int x0 = s_area_x1, x1 = s_area_x2 + 1, y0 = s_area_y1, y1 = s_area_y2 + 1;
    if (x1 - x0 < 64 || y1 <= y0 || x1 > VRAM_W || y1 > VRAM_H) return;
    flush_flat_batch(); flush_tex_batch(); flush_cpu_upload();
    GLuint fbo = s_hr_fbo; int S = s_hr_scale, sx = x0;
    if (s_hiw) {
        const HiwTile *T;
        hiw_flush_queue();
        if ((T = hiw_tile_holding(x0, x1)) != NULL) { fbo = T->fbo; S = s_out_scale; sx = x0 - T->x0; }
    }
    /* A wipe narrows the draw area from above: the rows it left out stay as they were. */
    const int same = tk_behind_scale == S && x0 == tk_behind_rect[0] && x1 == tk_behind_rect[2] && y1 == tk_behind_rect[3] && y0 >= tk_behind_rect[1];
    if (!same) {
        tk_behind_rect[0] = x0; tk_behind_rect[1] = y0; tk_behind_rect[2] = x1; tk_behind_rect[3] = y1; tk_behind_scale = S;
        const int w = (x1 - x0) * S, h = (y1 - y0) * S;
        if (!tk_behind_tex || w != tk_behind_size[0] || h != tk_behind_size[1]) {
            if (!tk_behind_tex) { glGenTextures(1, &tk_behind_tex); p_glGenFramebuffers(1, &tk_behind_fbo); }
            p_glActiveTexture(PSXGL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, tk_behind_tex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindTexture(GL_TEXTURE_2D, 0);
            p_glBindFramebuffer(PSXGL_FRAMEBUFFER, tk_behind_fbo);
            p_glFramebufferTexture2D(PSXGL_FRAMEBUFFER, PSXGL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tk_behind_tex, 0);
            tk_behind_size[0] = w; tk_behind_size[1] = h;
        }
    }
    const int top = (y0 - tk_behind_rect[1]) * S, h = (y1 - y0) * S, w = (x1 - x0) * S;
    p_glBindFramebuffer(PSXGL_READ_FRAMEBUFFER, fbo);
    p_glBindFramebuffer(PSXGL_DRAW_FRAMEBUFFER, tk_behind_fbo);
    glDisable(GL_SCISSOR_TEST);
    p_glBlitFramebuffer(sx * S, y0 * S, sx * S + w, y0 * S + h, 0, top, w, top + h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    p_glBindFramebuffer(PSXGL_FRAMEBUFFER, 0);
}
static void tk_behind_release(int lost) {
    if (!lost && tk_behind_tex) { glDeleteTextures(1, &tk_behind_tex); p_glDeleteFramebuffers(1, &tk_behind_fbo); }
    tk_behind_tex = tk_behind_fbo = 0; tk_behind_scale = 0; tk_behind_size[0] = tk_behind_size[1] = 0;
}
/* The present being drawn: the emulated frame buffer it shows, and where. */
static void tk_screen_note(GLuint tex, float tw, float th, int sx, int sy, int dx, int dy, int w, int h, int lx, int ly, int lw, int lh) {
    tk_screen_src.tex = tex; tk_screen_src.tw = tw; tk_screen_src.th = th; tk_screen_src.sx = sx; tk_screen_src.sy = sy; tk_screen_src.dx = dx; tk_screen_src.dy = dy;
    tk_screen_src.w = w; tk_screen_src.h = h; tk_screen_src.lx = lx; tk_screen_src.ly = ly; tk_screen_src.lw = lw; tk_screen_src.lh = lh;
}
/* After the last effect, on game frames and in-between pictures alike. A picture
 * drawn again while the game is paused keeps the time it had (tk_screen_still). */
static double tk_screen_at = 0, tk_screen_still = 0;
static void tk_picture_done(int x, int y, int w, int h) {
    const double now = tk_picture_clock();
    if (tk_screen_still <= 0) tk_screen_at = now;
    if (psx_title_screen_wanted()) {
        PsxTitleScreenDraw d;
        memset(&d, 0, sizeof d);
        d.x = d.px = x; d.y = d.py = y; d.w = d.pw = w; d.h = d.ph = h;
        d.tag = tk_gore_tag; d.between = tk_gore_between; d.now = tk_screen_still > 0 ? tk_screen_still : now;
        d.proc = (PsxTitleGoreProc)glk_proc; d.bind_window = tk_gore_bind_window;
        if (tk_screen_src.tex) {
            const int dx = tk_screen_src.dx, dy = tk_screen_src.dy, sw = tk_screen_src.w, sh = tk_screen_src.h;
            d.px = tk_screen_src.lx; d.py = tk_screen_src.ly; d.pw = tk_screen_src.lw; d.ph = tk_screen_src.lh; d.lines = sh;
            d.page_tex = tk_screen_src.tex;
            d.page[0] = (float)tk_screen_src.sx / tk_screen_src.tw; d.page[1] = (float)tk_screen_src.sy / tk_screen_src.th;
            d.page[2] = (float)(tk_screen_src.sx + sw) / tk_screen_src.tw; d.page[3] = (float)(tk_screen_src.sy + sh) / tk_screen_src.th;
            const int *k = tk_behind_rect;
            if (tk_behind_scale && dx >= k[0] && dx + sw <= k[2] && dy >= k[1] && dy + sh <= k[3]) {
                const float kw = (float)(k[2] - k[0]), kh = (float)(k[3] - k[1]);
                d.behind_tex = tk_behind_tex;
                d.behind[0] = (float)(dx - k[0]) / kw; d.behind[1] = (float)(dy - k[1]) / kh; d.behind[2] = (float)(dx + sw - k[0]) / kw; d.behind[3] = (float)(dy + sh - k[1]) / kh;
            }
        }
        psx_title_screen_draw(&d);
    } else if (tk_behind_scale) tk_behind_release(0);
    tk_screen_src.tex = 0;
    tk_gore_bind_window();
    psx_title_picture_done(x, y, w, h, tk_gore_between, now);
}

/* A 24-bit picture (a film) has none of the effects and none of the above. lba: the disc sector the game had when it showed it. */
static void tk_film_done(int x, int y, int w, int h, int lba) {
    PsxTitleScreenDraw d;
    memset(&d, 0, sizeof d);
    d.x = d.px = x; d.y = d.py = y; d.w = d.pw = w; d.h = d.ph = h;
    d.proc = (PsxTitleGoreProc)glk_proc; d.bind_window = tk_gore_bind_window;
    psx_title_film_draw(&d, lba);
    tk_gore_bind_window();
}

/* Before every stage, so sharpening, bloom and AA see the result. The depth it
 * built serves the later stages too. With a path traced picture the gore pass
 * only prepares its surfaces (lit == 2) and the light pass shades them.
 * Returns 1 when the window rect holds that finished picture. */
static int tk_gore_present(int fresh, int with_aa, int lx, int ly, int lw, int lh, int *mask_done, int *mask_ok,
                           int *depth_done, int *depth_ok) {
    const int gore = tk_gore_was_wanted && psx_title_gore_wanted();
    if (!gore && !psx_title_light_wanted()) return 0;
    if (!*depth_done) { *depth_ok = pfx_depth_build(fresh, lw, lh); *depth_done = 1; }
    if (!*mask_done) { *mask_ok = pfx_mask_build(fresh, lw, lh); *mask_done = 1; }
    post_copy_bind(lw, lh);
    post_copy_window(lx, ly, lw, lh);
    PsxTitleGoreDraw d;
    memset(&d, 0, sizeof d);
    d.page = tk_gore_page; d.width = tk_gore_width;
    d.x = lx; d.y = ly; d.w = lw; d.h = lh;
    d.scene_tex = s_post_copy_tex;
    d.depth_tex = *depth_ok ? s_depth_tex : 0;
    d.mask_tex = *mask_ok ? s_mask_tex : 0;
    d.now = tk_picture_clock();
    d.tag = tk_gore_tag;
    d.between = tk_gore_between;
    d.own_depth = fresh && *depth_ok && *mask_ok && s_mask_src_valid;
    d.proc = (PsxTitleGoreProc)glk_proc;
    d.bind_window = tk_gore_bind_window;
    const int traced = psx_title_light_begin(&d);
    d.lit = traced ? 2 : psx_title_suppress_fighter_blobs() ? 1 : 0;
    d.relit = !traced && psx_title_relights();
    d.hold = !traced && pfx_window_unseen(with_aa, *mask_ok, *depth_ok);
    if (gore) (void)psx_title_gore_draw(&d);
    if (traced) return psx_title_light_draw(&d);
    s_post_is = gore ? psx_title_gore_picture() : 0;
    s_post_held = s_post_is && d.hold;
    if (!s_post_is) s_post_is = s_post_copy_tex;     /* the window is as it was */
    return 0;
}
static void tk_gore_show(int lx, int ly, int lw, int lh) {
    PsxTitleGoreDraw d;
    memset(&d, 0, sizeof d);
    d.x = lx; d.y = ly; d.w = lw; d.h = lh; d.bind_window = tk_gore_bind_window;
    psx_title_gore_show(&d);
    s_post_held = 0;
}

#endif
