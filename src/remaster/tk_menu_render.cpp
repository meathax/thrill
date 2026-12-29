/* Burns the front end's screens: flames along the lower edge of the title and the
 * main menu, and the page that burns away when one screen gives way to the next.
 *
 * The flames are a loop of simulated gas (tools/remaster/fire, assets/fire) stored
 * with its motion, so they run at any display rate. They cross the whole picture,
 * side panels included, and stay behind the text. The pages themselves come from
 * tk_front_render.cpp, drawn anew at window resolution with a mask of what stands in
 * front of the fire. Without that art the game's own picture burns: there the emulated
 * frame buffer is compared with what it held when the hidden fire came up.
 */
#include "tk_menu_render.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "tk_front_render.h"
#include "tk_kit.h"
#include "tk_layer_files.h"
#include "tk_menu_live.h"
#include "tk_words_live.h"
#include "tk_frame_tag.h"
#include "gpu_gl_renderer.h"
#include "psx_capture.h"

#if defined(_WIN32)
#include "psx_sdl.h"
#define GLA APIENTRY
#else
#define GLA
#endif

namespace {
using GLenum = unsigned; using GLuint = unsigned; using GLint = int; using GLsizei = int; using GLboolean = unsigned char;
#include "tk_menu_shaders.inc"

#if defined(_WIN32)
/* On an uncapped borderless swap, Windows can still be composing parts of the
 * previous frame when the next burn edge arrives. Pace only this transition
 * against the desktop. Leave driver sync and threaded presentation alone. */
void pace_wipe() {
    if (gl_renderer_present_thread_active() || gl_renderer_render_thread_active()) return;
    SDL_Window *win = SDL_GL_GetCurrentWindow();
    if (!win || !(SDL_GetWindowFlags(win) & SDL_WINDOW_BORDERLESS) || gl_renderer_get_swap_interval() != 0) return;
    using Flush = HRESULT (WINAPI *)();
    static const auto flush = [] {
        const HMODULE dll = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return dll ? reinterpret_cast<Flush>(GetProcAddress(dll, "DwmFlush")) : nullptr;
    }();
    if (flush) flush();
}
#endif

#define GL_FUNCS(X) \
    X(void, GenTextures, (GLsizei, GLuint *)) X(void, DeleteTextures, (GLsizei, const GLuint *)) X(void, BindTexture, (GLenum, GLuint)) X(void, ActiveTexture, (GLenum)) \
    X(void, TexParameteri, (GLenum, GLenum, GLint)) X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    X(void, TexImage3D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) X(void, TexSubImage3D, (GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
    X(void, GenerateMipmap, (GLenum)) X(void, PixelStorei, (GLenum, GLint)) X(void, GenVertexArrays, (GLsizei, GLuint *)) X(void, DeleteVertexArrays, (GLsizei, const GLuint *)) X(void, BindVertexArray, (GLuint)) \
    X(void, GenFramebuffers, (GLsizei, GLuint *)) X(void, DeleteFramebuffers, (GLsizei, const GLuint *)) X(void, BindFramebuffer, (GLenum, GLuint)) X(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
    X(void, BlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLenum, GLenum)) \
    X(GLuint, CreateShader, (GLenum)) X(void, ShaderSource, (GLuint, GLsizei, const char *const *, const GLint *)) X(void, CompileShader, (GLuint)) X(void, GetShaderiv, (GLuint, GLenum, GLint *)) \
    X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei *, char *)) X(void, DeleteShader, (GLuint)) X(GLuint, CreateProgram, (void)) X(void, AttachShader, (GLuint, GLuint)) X(void, LinkProgram, (GLuint)) \
    X(void, GetProgramiv, (GLuint, GLenum, GLint *)) X(void, DeleteProgram, (GLuint)) X(void, UseProgram, (GLuint)) X(GLint, GetUniformLocation, (GLuint, const char *)) \
    X(void, Uniform1i, (GLint, GLint)) X(void, Uniform1f, (GLint, float)) X(void, Uniform3f, (GLint, float, float, float)) X(void, Uniform4f, (GLint, float, float, float, float)) \
    X(void, DrawArrays, (GLenum, GLint, GLsizei)) X(void, Disable, (GLenum)) X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) X(void, ColorMask, (GLboolean, GLboolean, GLboolean, GLboolean))
struct Gl {
#define X(r, n, a) r(GLA *n) a = nullptr;
    GL_FUNCS(X)
#undef X
};
constexpr GLenum TEX2D = 0x0DE1, TEXARR = 0x8C1A, RGBA = 0x1908, RGBA8 = 0x8058, U8 = 0x1401, FBO = 0x8D40, DRAW_FBO = 0x8CA9, READ_FBO = 0x8CA8;

/* assets/fire/wall.jpg: 8 x 8 pictures of 768 x 352, periodic from left to right; the
 * 0.4th power of the glow. wall_flow.png: how far the gas moves until the next one. */
constexpr int kFps = 30;
constexpr float kAcross = 560;                     /* rows that one loop covers */
constexpr float kIdleAcross = 1.32f * kAcross;

struct Renderer {
    Gl gl; int state = 0;                          /* 0 new, 1 ready, 2 pictures on their way, -1 failed */
    tklayer::Files files;
    GLuint front = 0, fire = 0, pause = 0, vao = 0, wall = 0, flow = 0, plate = 0, page[2] = {}, fbo[2] = {};
    GLint f_rect = -1, f_puv = -1, f_buv = -1;
    GLint p_pic = -1, p_rect = -1, p_puv = -1, p_box = -1;
    GLint u_pic = -1, u_time = -1, u_burn = -1, u_tile = -1, u_home_scale = -1, u_light = -1, u_own = -1, u_calm = -1, u_lines = -1, u_rise = -1, u_walls = -1;
    int w = 0, h = 0, cell_w = 0, cell_h = 0, keep = 0;   /* page[keep]: the last whole picture */
    int sid[2] = {-1, -1};                       /* look up the clean walls again if their textures change */
    bool kept = false, returning = false;
    uint32_t vblank = 0, serial = 0; double seen = 0, game = 0, clock = 0, at = 0;
    float from = 0, to = 0, idle = 0, rise = 0, wipe = 0, after = 0, calm = 0, seed = 0; bool wiping = false; int still = 0;
    float across = kIdleAcross;
    uint32_t paused = 0; double since = 0;
    bool own = false, burnt = false; double drawn = -1;   /* the page is ours; the one before it has got its last picture */
};
Renderer *g_r = nullptr;
Renderer &rr() { if (!g_r) g_r = new Renderer; return *g_r; }
std::atomic<int> g_live{0};

void fail(Renderer &r, const char *why) { r.state = -1; tk_menu_set_ready(0); tk_menu_set_plate(0); g_live.store(0); std::fprintf(stdout, "thrillkill menu fire: %s; the original stays\n", why); std::fflush(stdout); }

GLuint program(Gl &g, const char *vs, const char *fs) {
    GLuint o[2] = {}; const GLenum kind[2] = {0x8B31, 0x8B30}; const char *src[2] = {vs, fs}; GLint ok = 1;
    for (int i = 0; i < 2 && ok; ++i) {
        o[i] = g.CreateShader(kind[i]); g.ShaderSource(o[i], 1, &src[i], nullptr); g.CompileShader(o[i]); g.GetShaderiv(o[i], 0x8B81, &ok);
        if (!ok) { char log[1500] = ""; g.GetShaderInfoLog(o[i], sizeof log, nullptr, log); std::fprintf(stdout, "thrillkill menu fire: %s\n", log); }
    }
    GLuint p = 0;
    if (ok) { p = g.CreateProgram(); g.AttachShader(p, o[0]); g.AttachShader(p, o[1]); g.LinkProgram(p); g.GetProgramiv(p, 0x8B82, &ok); if (!ok) { g.DeleteProgram(p); p = 0; } }
    for (const GLuint s : o) if (s) g.DeleteShader(s);
    return p;
}
bool init(Renderer &r, PsxTitleGoreProc proc) {
    if (r.state) return r.state > 0;
    Gl &g = r.gl; const char *missing = proc ? nullptr : "loader";
#define X(ret, n, a) if (!missing) { g.n = (ret(GLA *) a)proc("gl" #n); if (!g.n) missing = #n; }
    GL_FUNCS(X)
#undef X
    if (missing) { fail(r, "OpenGL functions missing"); return false; }
    const auto dir = tklayer::asset_dir("assets/fire/wall.jpg");
    if (dir.empty()) { fail(r, "assets/fire/wall.jpg not found"); return false; }
    r.front = program(g, k_menu_vs, k_menu_front_fs); r.fire = program(g, k_menu_vs, k_menu_fire_fs); r.pause = program(g, k_menu_vs, k_menu_pause_fs);
    if (!r.front || !r.fire || !r.pause) {
        if (r.front) { g.DeleteProgram(r.front); r.front = 0; }
        if (r.fire)  { g.DeleteProgram(r.fire);  r.fire = 0; }
        if (r.pause) { g.DeleteProgram(r.pause); r.pause = 0; }
        fail(r, "shader rejected"); return false;
    }
    g.UseProgram(r.front); g.Uniform1i(g.GetUniformLocation(r.front, "u_page"), 0); g.Uniform1i(g.GetUniformLocation(r.front, "u_behind"), 1);
    r.f_rect = g.GetUniformLocation(r.front, "u_rect"); r.f_puv = g.GetUniformLocation(r.front, "u_puv"); r.f_buv = g.GetUniformLocation(r.front, "u_buv");
    g.UseProgram(r.fire); int unit = 0; for (const char *n : {"u_old", "u_new", "u_fire", "u_flow", "u_old_wall", "u_new_wall"}) g.Uniform1i(g.GetUniformLocation(r.fire, n), unit++);
    r.u_pic = g.GetUniformLocation(r.fire, "u_pic"); r.u_time = g.GetUniformLocation(r.fire, "u_time"); r.u_burn = g.GetUniformLocation(r.fire, "u_burn");
    r.u_tile = g.GetUniformLocation(r.fire, "u_tile"); r.u_home_scale = g.GetUniformLocation(r.fire, "u_home_scale"); r.u_light = g.GetUniformLocation(r.fire, "u_light");
    r.u_own = g.GetUniformLocation(r.fire, "u_own"); r.u_calm = g.GetUniformLocation(r.fire, "u_calm"); r.u_lines = g.GetUniformLocation(r.fire, "u_lines");
    r.u_rise = g.GetUniformLocation(r.fire, "u_rise"); r.u_walls = g.GetUniformLocation(r.fire, "u_walls");
    g.UseProgram(r.pause); unit = 0; for (const char *n : {"u_old", "u_page", "u_plate"}) g.Uniform1i(g.GetUniformLocation(r.pause, n), unit++);
    r.p_pic = g.GetUniformLocation(r.pause, "u_pic"); r.p_rect = g.GetUniformLocation(r.pause, "u_rect"); r.p_puv = g.GetUniformLocation(r.pause, "u_puv"); r.p_box = g.GetUniformLocation(r.pause, "u_box");
    g.UseProgram(0);
    g.GenVertexArrays(1, &r.vao); g.GenFramebuffers(2, r.fbo);
    r.files.ask(0, dir / "wall.jpg", 1); r.files.ask(1, dir / "wall_flow.png", 3); r.files.ask(2, dir / "pause.png", 4);
    r.state = 2;
    return true;
}
/* The loop, cut into the layers of an array. */
void take(Renderer &r) {
    Gl &g = r.gl; int id = 0; tklayer::Pixels p;
    while (r.files.get(id, p)) {
        if (id == 2) {                             /* without it the game's own box stays */
            if (p.d.empty()) { std::fprintf(stdout, "thrillkill menu fire: assets/fire/pause.png not read; the original pause stays\n"); continue; }
            g.GenTextures(1, &r.plate); g.ActiveTexture(0x84C0); g.BindTexture(TEX2D, r.plate);
            g.PixelStorei(0x0CF2, 0); g.PixelStorei(0x0CF5, 4);
            g.TexImage2D(TEX2D, 0, RGBA8, p.w, p.h, 0, RGBA, U8, p.d.data()); g.GenerateMipmap(TEX2D);
            g.TexParameteri(TEX2D, 0x2801, 0x2703); g.TexParameteri(TEX2D, 0x2800, 0x2601); for (const GLenum k : {0x2802u, 0x2803u}) g.TexParameteri(TEX2D, k, 0x812F);
            g.BindTexture(TEX2D, 0); tk_menu_set_plate(1);
            continue;
        }
        if (!tklayer::loop_layers(g, p, id ? r.flow : r.wall)) { fail(r, "assets/fire does not fit this build"); return; }
        if (!id) { r.cell_w = p.w / tklayer::kLoopSide; r.cell_h = p.h / tklayer::kLoopSide; }
    }
    if (r.state == 2 && r.wall && r.flow) { r.state = 1; tk_menu_set_ready(1); }
}
void pages(Renderer &r, int w, int h) {
    Gl &g = r.gl;
    if (r.page[0] && r.w == w && r.h == h) return;
    for (int i = 0; i < 2; ++i) {
        if (!r.page[i]) g.GenTextures(1, &r.page[i]);
        g.ActiveTexture(0x84C0); g.BindTexture(TEX2D, r.page[i]); g.TexImage2D(TEX2D, 0, RGBA8, w, h, 0, RGBA, U8, nullptr); for (const GLenum k : {0x2801u, 0x2800u}) g.TexParameteri(TEX2D, k, 0x2601); for (const GLenum k : {0x2802u, 0x2803u}) g.TexParameteri(TEX2D, k, 0x812F); g.BindTexture(TEX2D, 0);
        g.BindFramebuffer(FBO, r.fbo[i]); g.FramebufferTexture2D(FBO, 0x8CE0, TEX2D, r.page[i], 0);
    }
    r.w = w; r.h = h; r.kept = false;
}
/* The finished picture, and in its alpha what stands in front of the fire. */
void keep(Renderer &r, int i, const PsxTitleScreenDraw &d) {
    Gl &g = r.gl;
    r.sid[i] = -1;
    d.bind_window(); g.Disable(0x0C11); g.Disable(0x0B71); g.Disable(0x0B44); g.Disable(0x0BE2);
    g.BindFramebuffer(DRAW_FBO, r.fbo[i]); g.ColorMask(1, 1, 1, 1);
    g.BlitFramebuffer(d.x, d.y, d.x + d.w, d.y + d.h, 0, 0, d.w, d.h, 0x4000, 0x2600);
    g.BindFramebuffer(FBO, r.fbo[i]); g.Viewport(0, 0, d.w, d.h); g.ColorMask(0, 0, 0, 1);
    g.UseProgram(r.front);
    const bool known = d.page_tex && d.behind_tex;
    g.Uniform4f(r.f_rect, known ? (float)(d.px - d.x) : -9.f, known ? (float)(d.py - d.y) : -9.f, known ? (float)d.pw : 1.f, known ? (float)d.ph : 1.f);
    g.Uniform4f(r.f_puv, d.page[0], d.page[1], d.page[2], d.page[3]); g.Uniform4f(r.f_buv, d.behind[0], d.behind[1], d.behind[2], d.behind[3]);
    g.ActiveTexture(0x84C1); g.BindTexture(TEX2D, d.behind_tex); g.ActiveTexture(0x84C0); g.BindTexture(TEX2D, d.page_tex);
    g.BindVertexArray(r.vao); g.DrawArrays(4, 0, 3); g.BindVertexArray(0); g.UseProgram(0);
    g.ColorMask(1, 1, 1, 1);
    g.ActiveTexture(0x84C1); g.BindTexture(TEX2D, 0); g.ActiveTexture(0x84C0); g.BindTexture(TEX2D, 0);
    d.bind_window();
}
void drop_pages(Renderer &r) {
    if (!r.page[0]) return;
    r.gl.DeleteTextures(2, r.page); r.page[0] = r.page[1] = 0; r.w = r.h = 0; r.kept = false;
}
/* The pause of a fight. True when it was drawn. */
bool pause(Renderer &r, const PsxTitleScreenDraw &d) {
    Gl &g = r.gl; uint32_t from = 0, to = 0; float t = 0, top = 0, bottom = 0;
    uint32_t tag = d.tag;
    if (d.between >= 0) tag = tk_frame_picture(&from, &to, &t) ? from : 0;
    static const bool log = std::getenv("TK_MENU_LOG") != nullptr;                             /* test runs only */
    if (static uint32_t was = 0; log && was != (tag ^ (d.page_tex ? 1u << 31 : 0u))) { was = tag ^ (d.page_tex ? 1u << 31 : 0u); std::fprintf(stdout, "menu tag %u between %.2f over %u base %u plate %u page %u pause %d now %u\n", tag, d.between, tk_frame_over(), tk_frame_base(tag), r.plate, d.page_tex, tkmenu::pause(tag, top, bottom), tk_frame_now()); }
    if (!r.plate || !tkmenu::pause(tag, top, bottom)) { r.paused = 0; return false; }
    if (!d.page_tex) {                                 /* an in-between picture: the one before it stands */
        if (r.kept && r.paused == tag) { d.bind_window(); g.Disable(0x0C11); g.ColorMask(1, 1, 1, 1); g.BindFramebuffer(READ_FBO, r.fbo[1]); g.BlitFramebuffer(0, 0, r.w, r.h, d.x, d.y, d.x + d.w, d.y + d.h, 0x4000, 0x2601); d.bind_window(); }
        return true;
    }
    if (r.paused != tag) { r.paused = tag; r.since = d.now; }
    float in = std::clamp((float)(d.now - r.since) / .22f, 0.f, 1.f); in = 1 - (1 - in) * (1 - in) * (1 - in);
    g_live.store(in < 1); r.still = 0;
    pages(r, d.w, d.h); r.kept = false;
    d.bind_window(); g.Disable(0x0C11); g.Disable(0x0B71); g.Disable(0x0B44); g.Disable(0x0BE2); g.ColorMask(1, 1, 1, 1);
    g.BindFramebuffer(DRAW_FBO, r.fbo[0]); g.BlitFramebuffer(d.x, d.y, d.x + d.w, d.y + d.h, 0, 0, d.w, d.h, 0x4000, 0x2600); d.bind_window();
    g.Viewport(d.x, d.y, d.w, d.h); g.UseProgram(r.pause);
    g.Uniform4f(r.p_pic, (float)d.x, (float)d.y, (float)d.w, (float)d.h); g.Uniform4f(r.p_rect, (float)(d.px - d.x), (float)(d.py - d.y), (float)d.pw, (float)d.ph);
    g.Uniform4f(r.p_puv, d.page[0], d.page[1], d.page[2], d.page[3]); g.Uniform3f(r.p_box, top, bottom, in);
    g.ActiveTexture(0x84C2); g.BindTexture(TEX2D, r.plate); g.ActiveTexture(0x84C1); g.BindTexture(TEX2D, d.page_tex); g.ActiveTexture(0x84C0); g.BindTexture(TEX2D, r.page[0]);
    g.BindVertexArray(r.vao); g.DrawArrays(4, 0, 3); g.BindVertexArray(0); g.UseProgram(0);
    for (int i = 2; i >= 0; --i) { g.ActiveTexture(0x84C0u + (GLenum)i); g.BindTexture(TEX2D, 0); }
    g.BindFramebuffer(DRAW_FBO, r.fbo[1]); g.BlitFramebuffer(d.x, d.y, d.x + d.w, d.y + d.h, 0, 0, d.w, d.h, 0x4000, 0x2600); d.bind_window(); r.kept = true;
    return true;
}
} // namespace

namespace tkmenu {
bool wanted() { return (tk_menu_wanted() || tk_front_wanted()) && !(g_r && g_r->state < 0); }
bool live() { return g_live.load() != 0; }

void draw(const PsxTitleScreenDraw &d) {
    Renderer &r = rr();
    if (!init(r, d.proc)) return;
    take(r);
    /* The pages' art comes in from the first picture on, not in the middle of a fight. The fire is read
     * before the page: the page is never the older one of the two. */
    const State s = state();
    const auto page = (tk_front_wanted() || s.on) ? tkfront::latest() : nullptr;
    const bool home = page && page->sid == 0;
    const float step = r.drawn < 0 ? 0.f : (float)std::clamp(d.now - r.drawn, 0.0, .1); r.drawn = d.now;
    tkfront::Canvas c; c.w = d.w; c.h = d.h; c.proc = d.proc; c.now = d.now; c.dt = step; c.bright = gl_renderer_get_post_brightness(); c.gamma = gl_renderer_get_post_gamma(); c.words = 1 - tkentry::covered();
    bool own = tk_front_wanted() && (page || !d.tag) && tkfront::prepare(c, page.get());
    if (own) tk_front_set_ready(1);
    if (r.state != 1 || d.w < 16 || d.h < 16) return;
    if (!tk_words_forged() && ::pause(r, d)) return;
    own = own && s.on;
    if (!s.on || (d.between >= 0 && !own)) {
        if (!s.on) { r.idle = r.rise = r.wipe = r.after = r.calm = 0; r.wiping = r.kept = r.returning = false; r.serial = s.serial; g_live.store(0); if (++r.still > 240) drop_pages(r); }
        return;
    }
    r.still = 0;
    /* game time, carried on by the host's clock between two ticks */
    if (s.vblank != r.vblank) { r.vblank = s.vblank; r.seen = d.now; }
    const double game = s.vblank / 60.0 + std::clamp(d.now - r.seen, 0.0, psx_capture_requested() ? 1 / 60.0 : .5);
    const float dt = (float)std::clamp(game - r.game, 0.0, .1); r.clock += dt;
    if (dt > 0 || game < r.game - 1) r.game = game;
    /* the burning edge follows the game's line one list behind it: it never runs ahead of the new page */
    if (s.serial != r.serial) {
        const bool first = s.fire.wipe && !r.wiping;
        r.from = first ? s.fire.line : r.to; r.to = s.fire.line; r.at = game; r.serial = s.serial;
        if (first) {
            /* Carry the burning page's scale, height and brightness into the lift.
             * A page without a fire starts a new one at the bottom. */
            r.across = r.idle > 0 ? kIdleAcross : kAcross;
            if (r.idle <= 0) r.rise = 1;
            r.seed = (float)(s.serial % 97) * 1.37f;
            r.wipe = r.idle;
        }
        r.wiping = s.fire.wipe != 0;
    }
    const float line = r.from + (r.to - r.from) * std::clamp((float)((game - r.at) * 60), 0.f, 1.f);
    if (r.wiping) { r.wipe += (1 - r.wipe) * (1 - std::exp(-dt * 9)); r.after = std::max(r.after, r.wipe); }
    else { r.wipe = 0; r.after *= std::exp(-dt * 1.1f); if (r.after < .01f) r.after = 0; }
    /* The guest starts its idle sprites dark several lists after the curtain
     * clears. The exposed fire is already lit: skip only that second fade-in. */
    r.returning = home && (r.wiping || r.returning);
    if (!r.wiping && r.returning) {
        r.idle = r.rise = 1;
        if (!page->wipe && s.fire.idle && std::min({s.fire.light[0], s.fire.light[1], s.fire.light[2]}) >= .5f) r.returning = false;
    } else if (!r.wiping || s.fire.line < s.fire.lines * .5f) r.idle = s.fire.idle ? r.idle + (1 - r.idle) * (1 - std::exp(-dt * 1.6f)) : 0;
    if (!r.wiping) r.rise = r.idle > 0 ? std::min(1.f, r.rise + dt * .9f) : 0.f;

    if (r.wiping) r.calm *= std::exp(-dt * 2.5f);
    else if (!s.fire.room) r.calm = 0;
    else r.calm += (1 - r.idle - r.calm) * (1 - std::exp(-dt * 1.4f));

    pages(r, d.w, d.h);
    bool new_page = r.wiping && s.fire.line < (float)s.fire.lines;         /* its lower part is already another screen */
    if (own) {
        /* the page before burns as it was last seen, its chosen row still hot from the press */
        /* The page counts its wipe a few ticks longer than the flames are seen: without them, and with the line above the picture, it is over. */
        const bool over = page->wipe && r.kept && (r.wiping || page->line > 0); int i = over ? r.keep ^ 1 : r.keep;
        if (over && r.own && !r.burnt) if (const auto old = tkfront::previous()) {
            c.fbo = r.fbo[r.keep]; c.fire = r.idle;
            if (tkfront::paint(c, *old, tkentry::view(*old), true)) r.sid[r.keep] = old->sid;
        }
        r.burnt = over; c.fbo = r.fbo[i]; c.fire = r.wiping ? (home ? 1.f : 0.f) : r.idle;
        own = tkfront::paint(c, *page, tkentry::view(*page)); d.bind_window();
        if (own) { r.sid[i] = page->sid; if (!r.wiping && !page->wipe) r.keep = i; r.kept = true; new_page = r.wiping && i != r.keep; }      /* its wipe can be known before the fire's */
    }
    r.own = own;
    if (!own && (!new_page || !r.kept)) { keep(r, r.keep, d); r.kept = true; }
    const bool burn = r.idle > .003f || r.wiping || r.after > 0 || r.calm > .003f;
    g_live.store(own || burn || s.fire.idle || s.fire.room);
    if (!burn) {
        if (own) { d.bind_window(); r.gl.Disable(0x0C11); r.gl.ColorMask(1, 1, 1, 1); r.gl.BindFramebuffer(READ_FBO, r.fbo[r.keep]); r.gl.BlitFramebuffer(0, 0, r.w, r.h, d.x, d.y, d.x + d.w, d.y + d.h, 0x4000, 0x2600); d.bind_window(); }
        return;
    }
    if (new_page && !own) keep(r, r.keep ^ 1, d);
    const int now = new_page ? r.keep ^ 1 : r.keep;

    Gl &g = r.gl;
    g.Disable(0x0C11); g.Disable(0x0BE2); g.Disable(0x0B71); g.Disable(0x0B44); g.ColorMask(1, 1, 1, 1);    /* replace the entire picture, including the wings */
    g.Viewport(d.x, d.y, d.w, d.h); g.UseProgram(r.fire);
    g.Uniform4f(r.u_pic, (float)d.x, (float)d.y, (float)d.w, (float)d.h);
    g.Uniform4f(r.u_time, (float)std::fmod(r.clock, 64.0 * tklayer::kLoop / kFps), (float)kFps, (float)tklayer::kLoop, r.seed);
    g.Uniform4f(r.u_burn, r.idle, r.wiping ? r.wipe : 0.f, line, r.after);
    const float across = r.wiping ? r.across : kIdleAcross;
    g.Uniform4f(r.u_tile, across, across * (float)r.cell_h / (float)r.cell_w, (float)r.cell_w, (float)r.cell_h);
    g.Uniform1f(r.u_home_scale, new_page && home ? across / kIdleAcross : 0.f);
    const auto bright = [&](int i) {
        if (r.returning && !r.wiping) return 1.f;
        return s.fire.idle || s.fire.wipe ? std::clamp(s.fire.light[i] * 2, 0.f, 1.f) : 1.f;   /* the game's own full strength is one half */
    };
    g.Uniform3f(r.u_light, bright(0), bright(1), bright(2));
    g.Uniform1f(r.u_own, own ? 1.f : 0.f); g.Uniform1f(r.u_calm, r.calm); g.Uniform1f(r.u_lines, (float)std::max(200, s.fire.lines)); g.Uniform1f(r.u_rise, r.rise * r.rise * (3 - 2 * r.rise));
    const GLuint old_wall = tkfront::backdrop(r.sid[r.keep], r.w, r.h), new_wall = new_page ? tkfront::backdrop(r.sid[now], r.w, r.h) : 0;
    g.Uniform4f(r.u_walls, old_wall ? 1.f : 0.f, new_wall ? 1.f : 0.f, c.bright, 1.f / std::max(c.gamma, .1f));
    g.ActiveTexture(0x84C5); g.BindTexture(TEX2D, new_wall); g.ActiveTexture(0x84C4); g.BindTexture(TEX2D, old_wall);
    g.ActiveTexture(0x84C3); g.BindTexture(TEXARR, r.flow); g.ActiveTexture(0x84C2); g.BindTexture(TEXARR, r.wall);
    g.ActiveTexture(0x84C1); g.BindTexture(TEX2D, r.page[now]); g.ActiveTexture(0x84C0); g.BindTexture(TEX2D, r.page[r.keep]);
    g.BindVertexArray(r.vao); g.DrawArrays(4, 0, 3); g.BindVertexArray(0); g.UseProgram(0);
    for (int i = 5; i >= 0; --i) { g.ActiveTexture(0x84C0u + (GLenum)i); g.BindTexture(i == 2 || i == 3 ? TEXARR : TEX2D, 0); }
#if defined(_WIN32)
    if (r.wiping) pace_wipe();
#endif
    if (!r.wiping && new_page) r.kept = false;
}
void release(bool lost) {
    if (!g_r) return;
    tk_menu_set_ready(0); tk_menu_set_plate(0); tk_front_set_ready(0); g_live.store(0);
    tkfront::release(lost); tkkit::kit().release(lost);
    Renderer &r = *g_r; Gl &g = r.gl;
    if (!lost && r.vao) {
        drop_pages(r);
        for (const GLuint t : {r.wall, r.flow, r.plate}) if (t) g.DeleteTextures(1, &t);
        for (const GLuint p : {r.front, r.fire, r.pause}) if (p) g.DeleteProgram(p);
        g.DeleteFramebuffers(2, r.fbo); g.DeleteVertexArrays(1, &r.vao);
    }
    delete g_r; g_r = nullptr;
}
} // namespace tkmenu
