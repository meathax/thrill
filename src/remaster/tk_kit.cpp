#include "tk_kit.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "tk_layer_files.h"

#if defined(_WIN32)
#define GLA APIENTRY
#else
#define GLA
#endif

namespace tkkit {
namespace {
using GLenum = unsigned; using GLuint = unsigned; using GLint = int; using GLsizei = int; using GLboolean = unsigned char;
#include "tk_type_atlas.inc"
#include "tk_kit_shaders.inc"

struct Cell { int x, y, w, h; };
#define X(n, x, y, w, h) {x, y, w, h},
const Cell k_cell[] = {TK_UI_PIECES(X)};
#undef X

#define GL_FUNCS(X) \
    X(void, GenTextures, (GLsizei, GLuint *)) X(void, DeleteTextures, (GLsizei, const GLuint *)) X(void, BindTexture, (GLenum, GLuint)) X(void, ActiveTexture, (GLenum)) \
    X(void, TexParameteri, (GLenum, GLenum, GLint)) X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    X(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *)) X(void, GenerateMipmap, (GLenum)) X(void, PixelStorei, (GLenum, GLint)) X(void, BindBuffer, (GLenum, GLuint)) X(void, GenBuffers, (GLsizei, GLuint *)) X(void, DeleteBuffers, (GLsizei, const GLuint *)) \
    X(void, BufferData, (GLenum, ptrdiff_t, const void *, GLenum)) X(void, GenVertexArrays, (GLsizei, GLuint *)) X(void, DeleteVertexArrays, (GLsizei, const GLuint *)) X(void, BindVertexArray, (GLuint)) \
    X(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) X(void, EnableVertexAttribArray, (GLuint)) X(void, VertexAttribDivisor, (GLuint, GLuint)) \
    X(void, GenFramebuffers, (GLsizei, GLuint *)) X(void, DeleteFramebuffers, (GLsizei, const GLuint *)) X(void, BindFramebuffer, (GLenum, GLuint)) X(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
    X(void, BlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLenum, GLenum)) \
    X(GLuint, CreateShader, (GLenum)) X(void, ShaderSource, (GLuint, GLsizei, const char *const *, const GLint *)) X(void, CompileShader, (GLuint)) X(void, GetShaderiv, (GLuint, GLenum, GLint *)) \
    X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei *, char *)) X(void, DeleteShader, (GLuint)) X(GLuint, CreateProgram, (void)) X(void, AttachShader, (GLuint, GLuint)) X(void, LinkProgram, (GLuint)) \
    X(void, GetProgramiv, (GLuint, GLenum, GLint *)) X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei *, char *)) X(void, DeleteProgram, (GLuint)) X(void, UseProgram, (GLuint)) \
    X(GLint, GetUniformLocation, (GLuint, const char *)) X(void, Uniform1i, (GLint, GLint)) X(void, Uniform1f, (GLint, float)) X(void, Uniform2f, (GLint, float, float)) X(void, Uniform4f, (GLint, float, float, float, float)) \
    X(void, DrawArrays, (GLenum, GLint, GLsizei)) X(void, DrawArraysInstanced, (GLenum, GLint, GLsizei, GLsizei)) X(void, Enable, (GLenum)) X(void, Disable, (GLenum)) X(GLboolean, IsEnabled, (GLenum)) X(void, BlendEquation, (GLenum)) \
    X(void, BlendEquationSeparate, (GLenum, GLenum)) X(void, BlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum)) X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) X(void, ColorMask, (GLboolean, GLboolean, GLboolean, GLboolean)) X(void, GetIntegerv, (GLenum, GLint *))
struct Gl {
#define X(r, n, a) r(GLA *n) a = nullptr;
    GL_FUNCS(X)
#undef X
};
constexpr GLenum TEX2D = 0x0DE1, RGBA = 0x1908, RGBA8 = 0x8058, U8 = 0x1401, FBO = 0x8D40, DRAW_FBO = 0x8CA9, READ_FBO = 0x8CA8;
enum { T_back, T_type, T_forge, T_relief, T_steel, T_steel_n, T_img, T_count };
enum { F_type = 1, F_forge, F_relief, F_steel, F_steel_n, F_prompt };
constexpr int kPromptCell = 128, kPromptAcross = 18, kPromptW = kPromptAcross * kPromptCell, kPromptH = 6 * kPromptCell;

/* The next letter of a UTF-8 text; bytes that are none count as Latin-1. */
unsigned next(std::string_view s, size_t &i) {
    const unsigned c = (unsigned char)s[i++];
    const int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC2 ? 1 : 0;
    if (!more || c >= 0xF5 || i + (size_t)more > s.size()) return c;
    unsigned v = c & (0x3Fu >> more);
    for (int k = 0; k < more; ++k) { const unsigned d = (unsigned char)s[i + (size_t)k]; if ((d & 0xC0) != 0x80) return c; v = v << 6 | (d & 63); }
    i += (size_t)more; return v;
}
unsigned capital(unsigned c) { return (c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7) ? c - 32 : c; }
const TypeGlyph *find(Face f, unsigned c) {
    const TypeFace &t = k_type_face[f]; const TypeGlyph *a = k_type_glyph + t.first, *b = a + t.count;
    const TypeGlyph *g = std::lower_bound(a, b, c, [](const TypeGlyph &x, unsigned v) { return x.code < v; });
    return g != b && g->code == c ? g : nullptr;
}
int kern(Face f, unsigned a, unsigned b) {
    if (a > 126 || b > 126) return 0;
    const TypeFace &t = k_type_face[f]; const TypeKern *k = k_type_kern + t.kern, *e = k + t.kerns; const unsigned v = a << 8 | b;
    k = std::lower_bound(k, e, v, [](const TypeKern &x, unsigned w) { return (unsigned)(x.a << 8 | x.b) < w; });
    return k != e && (unsigned)(k->a << 8 | k->b) == v ? k->k : 0;
}
/* Walks a line: fn(glyph, pen) with the pen in capitals' heights; returns the whole width in them. */
template <class Fn> float walk(std::string_view s, const Type &t, Fn fn) {
    const TypeFace &f = k_type_face[t.face]; const float one = 1.f / (16.f * (float)f.cap); float x = 0; unsigned was = 0; bool any = false;
    static const int zero[3] = {find(kDisplay, '0')->adv, find(kStrong, '0')->adv, find(kBody, '0')->adv};
    for (size_t i = 0; i < s.size();) {
        unsigned c = next(s, i); if (t.caps) c = capital(c);
        if (c == ' ' || c == 0xA0) { x += (float)f.space * one + t.track; was = 0; continue; }
        const TypeGlyph *g = find(t.face, c); if (!g) g = find(t.face, '?');
        if (!g) continue;
        const bool wide = t.figures && c >= '0' && c <= '9';
        if (!wide) x += (float)kern(t.face, was, c) * one;
        const float adv = (float)(wide ? zero[t.face] : g->adv) * one;
        fn(*g, x + (wide ? (adv - (float)g->adv * one) * .5f : 0)); x += adv + t.track; was = wide ? 0 : c; any = true;
    }
    return any ? x - t.track : x;
}
void col(float (&o)[4], Col c) { o[0] = c.r; o[1] = c.g; o[2] = c.b; o[3] = c.a; }
Kit *g_kit = nullptr;
} // namespace

struct Kit::State {
    Gl gl; int phase = 0;                                         /* 0 new, 1 ready, 2 pictures on their way, -1 failed */
    tklayer::Files files; int waiting = 0;
    GLuint prog = 0, scale = 0, vao = 0, vbo = 0, fbo = 0, tex[T_count] = {}, prompt = 0;
    int back_w = 0, back_h = 0;
    GLint pic = -1, back_px = -1, tone = -1, now = -1, unit = -1, fire = -1, from = -1, to = -1, to_tone = -1;
    GLint was_draw = 0, was_read = 0, was_view[4] = {}, was_prog = 0, was_vao = 0, was_buf = 0, was_unit = 0, was_tex[T_count] = {}; bool was_on[4] = {};
    GLint was_bsrc_rgb = 1, was_bdst_rgb = 0, was_bsrc_a = 1, was_bdst_a = 0, was_beq_rgb = 0x8006, was_beq_a = 0x8006, was_cmask[4] = {1, 1, 1, 1};
};

Kit &kit() { if (!g_kit) g_kit = new Kit; return *g_kit; }
float follow(float x, float to, float dt, float tau) { return to + (x - to) * std::exp(-std::max(dt, 0.f) / std::max(tau, 1e-4f)); }

static void give_up(int &phase, const char *why) { phase = -1; std::fprintf(stdout, "thrillkill kit: %s; the original screens stay\n", why); std::fflush(stdout); }
bool Kit::failed() const { return s_ && s_->phase < 0; }
static unsigned g_opened, g_begun, g_ended, g_quads;              /* over all GL contexts */
Kit::Stand Kit::stand() const { return {s_ ? s_->phase : 0, s_ ? s_->waiting : 0, g_opened, g_begun, g_ended, g_quads, (int)t_.fbo, t_.w, t_.h}; }

static GLuint build(Gl &g, const char *vs, const char *fs) {
    GLuint o[2] = {}; const GLenum kind[2] = {0x8B31, 0x8B30}; const char *src[2] = {vs, fs}; GLint ok = 1;
    for (int i = 0; i < 2 && ok; ++i) {
        o[i] = g.CreateShader(kind[i]); g.ShaderSource(o[i], 1, &src[i], nullptr); g.CompileShader(o[i]); g.GetShaderiv(o[i], 0x8B81, &ok);
        if (!ok) { char log[2000] = ""; g.GetShaderInfoLog(o[i], sizeof log, nullptr, log); std::fprintf(stdout, "thrillkill kit: %s\n", log); }
    }
    GLuint p = 0;
    if (ok) {
        p = g.CreateProgram(); g.AttachShader(p, o[0]); g.AttachShader(p, o[1]); g.LinkProgram(p); g.GetProgramiv(p, 0x8B82, &ok);
        if (!ok) { char log[2000] = ""; g.GetProgramInfoLog(p, sizeof log, nullptr, log); std::fprintf(stdout, "thrillkill kit: %s\n", log); g.DeleteProgram(p); p = 0; }
    }
    for (const GLuint s : o) if (s) g.DeleteShader(s);
    return p;
}

/* The art as it was read. A match over the network and the way back have a GL context each: the menus are there at once. */
static tklayer::Pixels g_art[F_prompt + 1];

bool Kit::open(PsxTitleGoreProc proc) {
    if (!s_) s_ = new State;
    State &s = *s_; Gl &g = s.gl;
    const auto land = [&](int id) { const tklayer::Pixels &p = g_art[id]; (id == F_prompt ? s.prompt : s.tex[id]) = texture(p.w, p.h, 4, p.d.data(), true, id == F_steel || id == F_steel_n); };
    if (s.phase < 0) return false;
    if (!s.phase) {
        const char *missing = proc ? nullptr : "loader";
#define X(ret, n, a) if (!missing) { g.n = (ret(GLA *) a)proc("gl" #n); if (!g.n) missing = #n; }
        GL_FUNCS(X)
#undef X
        if (missing) { give_up(s.phase, "OpenGL functions missing"); return false; }
        const auto ui = tklayer::asset_dir("assets/ui/type.png"), keys = tklayer::asset_dir("assets/prompts/tk_prompts_4x.png");
        if (ui.empty()) { give_up(s.phase, "assets/ui not found"); return false; }
        s.prog = build(g, k_kit_vs, k_kit_fs); s.scale = build(g, k_kit_scale_vs, k_kit_scale_fs);
        if (!s.prog || !s.scale) {
            if (s.prog) { g.DeleteProgram(s.prog); s.prog = 0; }
            if (s.scale) { g.DeleteProgram(s.scale); s.scale = 0; }
            give_up(s.phase, "shader rejected"); return false;
        }
        GLint was = 0; g.GetIntegerv(0x8B8D, &was);
        g.UseProgram(s.prog); int unit = 0;
        for (const char *n : {"u_back", "u_type", "u_forge", "u_relief", "u_steel", "u_steel_n", "u_img"}) g.Uniform1i(g.GetUniformLocation(s.prog, n), unit++);
        g.Uniform2f(g.GetUniformLocation(s.prog, "u_type_px"), (float)kTypeW, (float)kTypeH);
        const auto at = [&](const char *n) { return g.GetUniformLocation(s.prog, n); };
        s.pic = at("u_pic"); s.back_px = at("u_back_px"); s.tone = at("u_tone"); s.now = at("u_now"); s.unit = at("u_unit"); s.fire = at("u_fire");
        g.UseProgram(s.scale); g.Uniform1i(g.GetUniformLocation(s.scale, "u_img"), 0); s.from = g.GetUniformLocation(s.scale, "u_from"); s.to = g.GetUniformLocation(s.scale, "u_to"); s.to_tone = g.GetUniformLocation(s.scale, "u_tone");
        g.UseProgram((GLuint)was);
        GLint vao = 0, buf = 0; g.GetIntegerv(0x85B5, &vao); g.GetIntegerv(0x8894, &buf);
        g.GenVertexArrays(1, &s.vao); g.GenBuffers(1, &s.vbo); g.GenFramebuffers(1, &s.fbo); g.BindVertexArray(s.vao); g.BindBuffer(0x8892, s.vbo);
        for (GLuint i = 0; i < 8; ++i) { g.VertexAttribPointer(i, 4, 0x1406, 0, sizeof(Quad), (const void *)(uintptr_t)(i * 16)); g.EnableVertexAttribArray(i); g.VertexAttribDivisor(i, 1); }
        g.BindVertexArray((GLuint)vao); g.BindBuffer(0x8892, (GLuint)buf);
        const tklayer::fs::path from[F_prompt + 1] = {{}, ui / "type.png", ui / "forge.png", ui / "forge_relief.png", ui / "steel.jpg", ui / "steel_n.png", keys / "tk_prompts_4x.png"};
        for (int i = F_type; i <= F_prompt; ++i) if (g_art[i].d.empty()) { s.files.ask(i, from[i]); ++s.waiting; }
        s.phase = 2;
    }
    if (s.phase == 2) {
        int id = 0; tklayer::Pixels p; GLint unit = 0, bound = 0; g.GetIntegerv(0x84E0, &unit); g.ActiveTexture(0x84C0); g.GetIntegerv(0x8069, &bound);
        for (int i = F_type; i <= F_prompt; ++i) if (!g_art[i].d.empty() && !(i == F_prompt ? s.prompt : s.tex[i])) land(i);
        while (s.files.get(id, p)) {
            --s.waiting;
            if (p.d.empty() || (id == F_type && (p.w != kTypeW || p.h != kTypeH)) || (id == F_forge && (p.w != kForgeW || p.h != kForgeH)) || (id == F_prompt && (p.w != kPromptW || p.h != kPromptH))) { give_up(s.phase, "assets/ui does not fit this build"); break; }
            if (id == F_forge || id == F_prompt) for (size_t i = 0; i < p.d.size(); i += 4) for (size_t k = 0; k < 3; ++k) p.d[i + k] = (unsigned char)((p.d[i + k] * p.d[i + 3] + 127) / 255);
            g_art[id] = std::move(p); land(id);
        }
        g.BindTexture(TEX2D, (GLuint)bound); g.ActiveTexture((GLenum)unit);
        if (s.phase == 2 && s.waiting <= 0) { s.phase = 1; ++g_opened; }
    }
    return s.phase == 1;
}

unsigned Kit::texture(int w, int h, int channels, const void *px, bool mips, bool repeat) {
    Gl &g = s_->gl; GLuint t = 0; const GLenum form = channels == 4 ? RGBA : channels == 3 ? 0x1907u : 0x1903u;
    g.ActiveTexture(0x84C0); g.GenTextures(1, &t); g.BindTexture(TEX2D, t); g.PixelStorei(0x0CF2, 0); g.PixelStorei(0x0CF5, channels == 4 ? 4 : 1);
    g.TexImage2D(TEX2D, 0, channels == 4 ? 0x8058 : channels == 3 ? 0x8051 : 0x8229, w, h, 0, form, U8, px); g.PixelStorei(0x0CF5, 4);
    if (mips) g.GenerateMipmap(TEX2D);
    g.TexParameteri(TEX2D, 0x2801, mips ? 0x2703 : 0x2601); g.TexParameteri(TEX2D, 0x2800, 0x2601);
    for (const GLenum k : {0x2802u, 0x2803u}) g.TexParameteri(TEX2D, k, repeat ? 0x2901 : 0x812F);
    g.BindTexture(TEX2D, 0);
    return t;
}
void Kit::drop(unsigned &t) { if (t && s_) s_->gl.DeleteTextures(1, &t); t = 0; }

bool Kit::begin(const Target &t) {
    if (!open(t.proc) || t.w < 16 || t.h < 16) return false;
    ++g_begun;
    State &s = *s_; Gl &g = s.gl; t_ = t; u_ = (float)t.h / 2160.f; w_ = (float)t.w / u_; now_ = t.now;
    q_.clear(); b_.clear(); f_.assign(1, {0, 0, 1, 1}); c_.assign(1, {-1e6f, -1e6f, 1e6f, 1e6f, 0});
    if (t.guard) {
        g.GetIntegerv(0x8CA6, &s.was_draw); g.GetIntegerv(0x8CAA, &s.was_read); g.GetIntegerv(0x0BA2, s.was_view); g.GetIntegerv(0x8B8D, &s.was_prog); g.GetIntegerv(0x85B5, &s.was_vao); g.GetIntegerv(0x8894, &s.was_buf); g.GetIntegerv(0x84E0, &s.was_unit);
        g.GetIntegerv(0x80C9, &s.was_bsrc_rgb); g.GetIntegerv(0x80C8, &s.was_bdst_rgb); g.GetIntegerv(0x80CB, &s.was_bsrc_a); g.GetIntegerv(0x80CA, &s.was_bdst_a);
        g.GetIntegerv(0x8009, &s.was_beq_rgb); g.GetIntegerv(0x883D, &s.was_beq_a); g.GetIntegerv(0x0C23, s.was_cmask);
        for (int i = 0; i < T_count; ++i) { g.ActiveTexture(0x84C0u + (GLenum)i); g.GetIntegerv(0x8069, &s.was_tex[i]); }
        const GLenum on[4] = {0x0BE2, 0x0C11, 0x0B71, 0x0B44}; for (int i = 0; i < 4; ++i) s.was_on[i] = g.IsEnabled(on[i]) != 0;
    }
    if (!t.same_back || !s.tex[T_back]) {                         /* a small, soft copy of what is behind */
        const int bw = std::max(8, t.w / 8), bh = std::max(8, t.h / 8); g.ActiveTexture(0x84C0);
        if (!s.tex[T_back] || bw != s.back_w || bh != s.back_h) {
            if (!s.tex[T_back]) g.GenTextures(1, &s.tex[T_back]);
            g.BindTexture(TEX2D, s.tex[T_back]); g.TexImage2D(TEX2D, 0, RGBA8, bw, bh, 0, RGBA, U8, nullptr);
            g.TexParameteri(TEX2D, 0x2801, 0x2703); g.TexParameteri(TEX2D, 0x2800, 0x2601); for (const GLenum k : {0x2802u, 0x2803u}) g.TexParameteri(TEX2D, k, 0x812F);
            s.back_w = bw; s.back_h = bh;
        }
        int x = t.x, y = t.y, w = t.w, h = t.h;
        if (t.back_box[2] > 0) { g.BindFramebuffer(READ_FBO, t.back_fbo); x = t.back_box[0]; y = t.back_box[1]; w = t.back_box[2]; h = t.back_box[3]; }
        else if (t.bind) t.bind(); else g.BindFramebuffer(FBO, t.fbo);
        g.BindFramebuffer(DRAW_FBO, s.fbo); g.FramebufferTexture2D(DRAW_FBO, 0x8CE0, TEX2D, s.tex[T_back], 0); g.Disable(0x0C11); g.ColorMask(1, 1, 1, 1);
        g.BlitFramebuffer(x, y, x + w, y + h, 0, 0, bw, bh, 0x4000, 0x2601); g.BindTexture(TEX2D, s.tex[T_back]); g.GenerateMipmap(TEX2D); g.BindTexture(TEX2D, 0);
    }
    return true;
}

void Kit::end() {
    if (!s_ || s_->phase != 1) return;
    State &s = *s_; Gl &g = s.gl; ++g_ended; g_quads = (unsigned)q_.size();
    if (t_.bind) t_.bind(); else g.BindFramebuffer(FBO, t_.fbo);
    if (!q_.empty()) {
        g.Viewport(t_.x, t_.y, t_.w, t_.h); g.UseProgram(s.prog); g.ColorMask(1, 1, 1, 1); g.Disable(0x0C11); g.Disable(0x0B71); g.Disable(0x0B44);
        g.Uniform2f(s.pic, (float)t_.w, (float)t_.h); g.Uniform2f(s.back_px, (float)s.back_w, (float)s.back_h); g.Uniform2f(s.tone, t_.bright, 1.f / std::max(t_.gamma, .1f));
        g.Uniform1f(s.now, (float)std::fmod(now_, 512.0)); g.Uniform1f(s.unit, u_); g.Uniform1f(s.fire, t_.fire);
        for (int i = T_count - 1; i >= 0; --i) { g.ActiveTexture(0x84C0u + (GLenum)i); g.BindTexture(TEX2D, i == T_img ? 0 : s.tex[i]); }
        g.Enable(0x0BE2); g.BlendEquation(0x8006); g.BlendFuncSeparate(1, 0x0303, 1, 0x0303);
        g.BindVertexArray(s.vao); g.BindBuffer(0x8892, s.vbo); g.BufferData(0x8892, (ptrdiff_t)(q_.size() * sizeof(Quad)), q_.data(), 0x88E0);
        for (size_t i = 0; i < b_.size(); ++i) {
            const size_t a = b_[i].first, n = (i + 1 < b_.size() ? b_[i + 1].first : q_.size()) - a;
            if (!n) continue;
            if (b_[i].tex) { g.ActiveTexture(0x84C0u + T_img); g.BindTexture(TEX2D, b_[i].tex); }
            for (GLuint k = 0; k < 8; ++k) g.VertexAttribPointer(k, 4, 0x1406, 0, sizeof(Quad), (const void *)(uintptr_t)(a * sizeof(Quad) + k * 16));
            g.DrawArraysInstanced(5, 0, 4, (GLsizei)n);
        }
        g.BindBuffer(0x8892, 0); g.BindVertexArray(0); g.UseProgram(0); g.Disable(0x0BE2);
        for (int i = T_count - 1; i >= 0; --i) { g.ActiveTexture(0x84C0u + (GLenum)i); g.BindTexture(TEX2D, 0); }
    }
    if (t_.guard) {
        g.BindFramebuffer(DRAW_FBO, (GLuint)s.was_draw); g.BindFramebuffer(READ_FBO, (GLuint)s.was_read); g.Viewport(s.was_view[0], s.was_view[1], s.was_view[2], s.was_view[3]);
        g.UseProgram((GLuint)s.was_prog); g.BindVertexArray((GLuint)s.was_vao); g.BindBuffer(0x8892, (GLuint)s.was_buf);
        g.BlendEquationSeparate((GLenum)s.was_beq_rgb, (GLenum)s.was_beq_a);
        g.BlendFuncSeparate((GLenum)s.was_bsrc_rgb, (GLenum)s.was_bdst_rgb, (GLenum)s.was_bsrc_a, (GLenum)s.was_bdst_a);
        g.ColorMask((GLboolean)(s.was_cmask[0] != 0), (GLboolean)(s.was_cmask[1] != 0), (GLboolean)(s.was_cmask[2] != 0), (GLboolean)(s.was_cmask[3] != 0));
        for (int i = 0; i < T_count; ++i) { g.ActiveTexture(0x84C0u + (GLenum)i); g.BindTexture(TEX2D, (GLuint)s.was_tex[i]); }
        g.ActiveTexture((GLenum)s.was_unit); const GLenum on[4] = {0x0BE2, 0x0C11, 0x0B71, 0x0B44}; for (int i = 0; i < 4; ++i) (s.was_on[i] ? g.Enable : g.Disable)(on[i]);
    }
}

void Kit::rows(unsigned tex, int y, int w, int n, int channels, const unsigned char *px, int stride) {
    Gl &g = s_->gl; g.ActiveTexture(0x84C0); g.BindTexture(TEX2D, tex); g.PixelStorei(0x0CF5, 1); g.PixelStorei(0x0CF2, stride);
    g.TexSubImage2D(TEX2D, 0, 0, y, w, n, channels == 4 ? RGBA : 0x1907u, U8, px); g.PixelStorei(0x0CF5, 4); g.PixelStorei(0x0CF2, 0); g.BindTexture(TEX2D, 0);
}
void Kit::resample(unsigned tex, int tw, int th, const float uv[4], const Target &to) {
    State &s = *s_; Gl &g = s.gl;
    if (to.bind) to.bind(); else g.BindFramebuffer(FBO, to.fbo);
    g.Viewport(to.x, to.y, to.w, to.h); g.UseProgram(s.scale); g.Disable(0x0BE2); g.Disable(0x0C11); g.Disable(0x0B71); g.Disable(0x0B44); g.ColorMask(1, 1, 1, 1);
    g.Uniform4f(s.from, uv[0] * (float)tw, uv[1] * (float)th, uv[2] * (float)tw, uv[3] * (float)th); g.Uniform2f(s.to, (float)to.w, (float)to.h); g.Uniform2f(s.to_tone, to.bright, 1.f / std::max(to.gamma, .1f));
    g.ActiveTexture(0x84C0); g.BindTexture(TEX2D, tex); g.BindVertexArray(s.vao); g.DrawArrays(4, 0, 3); g.BindVertexArray(0); g.BindTexture(TEX2D, 0); g.UseProgram(0);
}
void Kit::resample_into(unsigned dst, int w, int h, unsigned tex, int tw, int th, const float uv[4]) {
    Gl &g = s_->gl;
    GLint prev_draw = 0, prev_read = 0, prev_view[4] = {};
    g.GetIntegerv(0x8CA6, &prev_draw); g.GetIntegerv(0x8CAA, &prev_read); g.GetIntegerv(0x0BA2, prev_view);
    g.BindFramebuffer(FBO, s_->fbo); g.FramebufferTexture2D(FBO, 0x8CE0, TEX2D, dst, 0);
    Target t; t.w = w; t.h = h; t.fbo = s_->fbo;
    const float turned[4] = {uv[0], uv[3], uv[2], uv[1]};         /* a picture in a texture has its upper row first, a window its lower one */
    resample(tex, tw, th, turned, t);
    g.BindFramebuffer(DRAW_FBO, (GLuint)prev_draw); g.BindFramebuffer(READ_FBO, (GLuint)prev_read);
    g.Viewport(prev_view[0], prev_view[1], prev_view[2], prev_view[3]);
}

void Kit::release(bool lost) {
    if (!s_) return;
    State &s = *s_; Gl &g = s.gl;
    if (!lost && s.vao) {
        for (GLuint &t : s.tex) if (t) g.DeleteTextures(1, &t);
        if (s.prompt) g.DeleteTextures(1, &s.prompt);
        g.DeleteBuffers(1, &s.vbo); g.DeleteVertexArrays(1, &s.vao); g.DeleteFramebuffers(1, &s.fbo);
        for (const GLuint p : {s.prog, s.scale}) if (p) g.DeleteProgram(p);
    }
    delete s_; s_ = nullptr;
}

/* --------------------------------------------------------------------------------------------- */
void Kit::push(float dx, float dy, float scale, float cx, float cy, float alpha) {
    const Frame &p = f_.back(); f_.push_back({p.dx + p.k * (dx + cx * (1 - scale)), p.dy + p.k * (dy + cy * (1 - scale)), p.k * scale, p.alpha * alpha});
}
void Kit::pop() { if (f_.size() > 1) f_.pop_back(); }
void Kit::clip(const Box &b, float soft) {
    const Frame &f = f_.back(); const Clip &o = c_.back(); Clip n{(f.dx + b.x * f.k) * u_, (f.dy + b.y * f.k) * u_, (f.dx + (b.x + b.w) * f.k) * u_, (f.dy + (b.y + b.h) * f.k) * u_, soft * f.k * u_};
    n.x0 = std::max(n.x0, o.x0); n.y0 = std::max(n.y0, o.y0); n.x1 = std::min(n.x1, o.x1); n.y1 = std::min(n.y1, o.y1); c_.push_back(n);
}
void Kit::unclip() { if (c_.size() > 1) c_.pop_back(); }

Kit::Quad &Kit::put(int kind, const Box &b, unsigned tex) {
    if (b_.empty() || (tex && b_.back().tex && b_.back().tex != tex)) b_.push_back({q_.size(), tex});
    else if (tex) b_.back().tex = tex;
    const Frame &f = f_.back(); const Clip &c = c_.back(); q_.emplace_back(); Quad &q = q_.back(); std::memset(&q, 0, sizeof q);
    q.box[0] = (f.dx + b.x * f.k) * u_; q.box[1] = (f.dy + b.y * f.k) * u_; q.box[2] = (f.dx + (b.x + b.w) * f.k) * u_; q.box[3] = (f.dy + (b.y + b.h) * f.k) * u_;
    q.uv[2] = q.uv[3] = 1; q.p[0] = (float)kind; q.clip[0] = c.x0; q.clip[1] = c.y0; q.clip[2] = c.x1; q.clip[3] = c.y1; q.e[0] = c.soft;
    return q;
}

float Kit::width(std::string_view s, const Type &t) { return walk(s, t, [](const TypeGlyph &, float) {}) * t.cap; }

void Kit::letters(float x, float y, std::string_view s, const Type &t, int pass) {
    const TypeFace &f = k_type_face[t.face]; const float k = t.cap / (float)f.cap, one = k / 16.f, px = f_.back().k * u_;
    const float top = (f_.back().dy + (y - t.cap) * f_.back().k) * u_, base = (f_.back().dy + y * f_.back().k) * u_;
    walk(s, t, [&](const TypeGlyph &g, float pen) {
        const float sh = pass == 0 ? std::max(2.f, t.cap * .045f) : 0;
        Quad &q = put(pass == 0 || pass == 1 ? 2 : t.ink == kPlain ? 1 : t.ink == kIron ? 3 : 4, {x + pen * t.cap + (float)g.ox * one + sh * .7f, y + (float)g.oy * one + sh, (float)g.w * k, (float)g.h * k});
        q.uv[0] = (float)g.x / kTypeW; q.uv[1] = (float)g.y / kTypeH; q.uv[2] = (float)(g.x + g.w) / kTypeW; q.uv[3] = (float)(g.y + g.h) / kTypeH;
        q.r[1] = top; q.r[2] = base; q.r[3] = (float)f.pad;
        if (pass == 0) { q.c0[3] = std::min(1.f, t.shadow) * t.col.a * f_.back().alpha; q.p[1] = std::max(1.5f, t.cap * .16f * px); }
        else if (pass == 1) { col(q.c0, t.halo); q.c0[3] *= f_.back().alpha; q.p[1] = (float)f.pad * k * px; q.p[2] = 1; }
        else {
            col(q.c0, t.col); q.c0[3] *= f_.back().alpha;
            if (t.ink == kPlain) { q.c1[3] = q.c0[3]; for (int i = 0; i < 3; ++i) { q.c1[i] = q.c0[i] * .80f; q.c0[i] = std::min(1.f, q.c0[i] * 1.06f); } }
            if (t.ink == kIron) { q.p[1] = std::max(1.2f, t.cap * .072f * px); q.p[2] = t.heat; q.p[3] = -1; }
            if (t.ink == kHot) q.p[2] = t.heat > 0 ? t.heat : 1;
        }
    });
}

float Kit::text(float x, float y, std::string_view s, const Type &type, Side side, float room) {
    if (s.empty()) return 0;
    Type t = type; std::string cut; float w = width(s, t);
    if (room > 0 && w > room) {
        const float k = std::max(.86f, room / w); t.cap *= k; w *= k;
        if (w > room + .5f) {
            size_t n = s.size();
            do { while (n && ((unsigned char)s[--n] & 0xC0) == 0x80) {} cut.assign(s.substr(0, n)); while (!cut.empty() && cut.back() == ' ') cut.pop_back(); cut += "\xE2\x80\xA6"; w = width(cut, t); } while (n && w > room);
            s = cut;
        }
    }
    x -= side == kMiddle ? w * .5f : side == kRight ? w : 0;
    if (noted_) { const Frame &f = f_.back(); lines_.push_back({std::string(s), {f.dx + x * f.k, f.dy + (y - t.cap) * f.k, w * f.k, t.cap * f.k}, f.alpha * t.col.a}); }
    if (t.halo.a > 0) letters(x, y, s, t, 1);
    if (t.shadow > 0) letters(x, y, s, t, 0);
    const size_t first = q_.size(); letters(x, y, s, t, 2);
    if (t.ink == kIron && t.sweep >= 0) for (size_t i = first; i < q_.size(); ++i) q_[i].p[3] = (f_.back().dx + (x + (t.sweep * 1.5f - .25f) * w) * f_.back().k) * u_;
    return w;
}

std::vector<std::string> Kit::wrap(std::string_view s, const Type &t, float room) {
    std::vector<std::string> out; std::string line;
    for (size_t i = 0; i <= s.size();) {
        size_t e = i; while (e < s.size() && s[e] != ' ' && s[e] != '\n') ++e;
        const std::string word(s.substr(i, e - i)), more = line.empty() ? word : line + ' ' + word;
        if (!line.empty() && width(more, t) > room) { out.push_back(line); line = word; } else line = more;
        if (e >= s.size()) break;
        if (s[e] == '\n') { out.push_back(line); line.clear(); }
        i = e + 1;
    }
    if (!line.empty() || out.empty()) out.push_back(line);
    return out;
}
float Kit::paragraph(const Box &b, std::string_view s, const Type &t, float lead, Side side, int most) {
    std::vector<std::string> l = wrap(s, t, b.w); int n = 0;
    for (const std::string &line : l) {
        if (n == most) break;
        std::string last = line; if (n == most - 1 && (int)l.size() > most) last += "\xE2\x80\xA6";
        text(b.x + (side == kMiddle ? b.w * .5f : side == kRight ? b.w : 0), b.y + t.cap + (float)n * lead, last, t, side, b.w); ++n;
    }
    return n ? t.cap + (float)(n - 1) * lead : 0;
}

void Kit::fill(const Box &b, Col top, Col bottom, float cut, float soft) {
    const float g = std::max(soft, 1.f / u_); Quad &q = put(0, {b.x - g, b.y - g, b.w + 2 * g, b.h + 2 * g}); const float a = f_.back().alpha, px = f_.back().k * u_;
    col(q.c0, top); col(q.c1, bottom); q.c0[3] *= a; q.c1[3] *= a; q.p[1] = cut * px; q.p[2] = soft * px; q.e[1] = g * px;
}
void Kit::frame(const Box &b, float thick, Col c, float cut) { fill(b, c, c, cut, 0); q_.back().p[3] = std::max(1.f, thick * f_.back().k * u_); }
void Kit::fade_x(const Box &b, Col l, Col r) { fill(b, l, r, 0, 0); q_.back().r[1] = 1; }
void Kit::glow(float cx, float cy, float w, float h, Col c) { Quad &q = put(10, {cx - w / 2, cy - h / 2, w, h}); col(q.c0, c); q.c0[3] *= f_.back().alpha; }
void Kit::dark(float cx, float cy, float w, float h, float power) { Quad &q = put(11, {cx - w / 2, cy - h / 2, w, h}); q.c0[3] = power * f_.back().alpha; }

void Kit::plate(const Box &b, const Plate &p) {
    const float px = f_.back().k * u_, a = f_.back().alpha;
    if (p.shadow > 0 && !p.sunk) fill({b.x + 5, b.y + 12, b.w, b.h}, {0, 0, 0, .62f * p.shadow * p.alpha}, {0, 0, 0, .78f * p.shadow * p.alpha}, p.cut + 12, 26);
    const float g = 4; Quad &q = put(8, {b.x - g, b.y - g, b.w + 2 * g, b.h + 2 * g});
    col(q.c0, p.tint); q.c0[3] *= p.alpha * a; q.c1[0] = std::fmod(b.w * .37f + b.h * 1.7f + 91.f, 1024.f);
    q.p[1] = p.cut * px; q.p[2] = std::max(1.f, p.bevel * px); q.p[3] = p.bare; q.e[1] = g * px; q.r[1] = p.heat; q.r[2] = p.rust; q.r[3] = p.sunk ? -1.f : 1.f;
}
void Kit::glass(const Box &b, const Glass &c) {
    const float px = f_.back().k * u_;
    if (c.shadow > 0) fill({b.x + 4, b.y + 10, b.w, b.h}, {0, 0, 0, .6f * c.shadow * c.alpha}, {0, 0, 0, .7f * c.shadow * c.alpha}, c.cut + 10, 24);
    const float g = 2; Quad &q = put(9, {b.x - g, b.y - g, b.w + 2 * g, b.h + 2 * g});
    col(q.c0, c.tint); q.c0[3] *= c.alpha * f_.back().alpha; q.p[1] = c.cut * px; q.p[2] = c.blur; q.p[3] = c.keep; q.e[1] = g * px; q.r[1] = c.rim; q.r[2] = c.melt * px;
}
void Kit::tube(const Box &b, float level, float seed, float heat, float alpha) {
    Quad &q = put(12, b); q.c0[3] = alpha * f_.back().alpha; q.p[1] = level <= .0005f ? 0 : (b.h * .3f + std::min(level, 1.f) * (b.w - b.h * .45f)) * f_.back().k; q.p[2] = heat; q.p[3] = seed;
}

float Kit::wide(Part p, float high) { return high * (float)k_cell[p].w / (float)std::max(1, k_cell[p].h); }
void Kit::piece(Part p, float cx, float cy, float high, const Art &a) {
    const Cell &c = k_cell[p]; const float w = wide(p, high), k = high / (float)std::max(1, c.h), al = a.alpha * f_.back().alpha;
    float uv[4] = {(float)c.x / kForgeW, (float)c.y / kForgeH, (float)(c.x + c.w) / kForgeW, (float)(c.y + c.h) / kForgeH};
    if (a.mirror) std::swap(uv[0], uv[2]);
    if (a.flip) std::swap(uv[1], uv[3]);
    if (a.shadow > 0) {
        const float g = 15, gu = g / k / kForgeW, gv = g / k / kForgeH, dx = a.mirror ? -1.f : 1.f, dy = a.flip ? -1.f : 1.f;
        Quad &q = put(6, {cx - w / 2 - g + 5, cy - high / 2 - g + 8, w + 2 * g, high + 2 * g}); q.uv[0] = uv[0] - gu * dx; q.uv[2] = uv[2] + gu * dx; q.uv[1] = uv[1] - gv * dy; q.uv[3] = uv[3] + gv * dy;
        q.c0[3] = a.shadow * al; q.c1[0] = gu; q.c1[1] = gv; q.r[0] = a.angle;
    }
    Quad &q = put(5, {cx - w / 2, cy - high / 2, w, high}); std::copy(uv, uv + 4, q.uv); col(q.c0, a.tint); q.c0[3] *= al;
    q.p[1] = a.heat; q.p[2] = a.sweep >= 0 ? (f_.back().dx + (cx + (a.sweep * 1.5f - .75f) * w) * f_.back().k + (f_.back().dy + cy * f_.back().k) * .55f) * u_ : -1; q.p[3] = a.wet; q.r[0] = a.angle; q.r[1] = a.mirror ? -1.f : 1.f; q.r[2] = a.flip ? -1.f : 1.f;
}

void Kit::picture(unsigned tex, const Box &b, const float uv[4], const Photo &p) {
    if (!tex) return;
    Quad &q = put(7, b, tex); std::copy(uv, uv + 4, q.uv); col(q.c0, p.tint); q.c0[3] *= p.alpha * f_.back().alpha; const float px = f_.back().k * u_;
    q.p[1] = p.cut * px; q.p[2] = p.light; q.p[3] = p.grey; q.r[1] = p.edge * px; q.r[2] = p.premultiplied ? 1.f : 0.f;
}

float Kit::prompt_width(int cell, std::string_view label, float size) {
    return cell >= 0 || label.empty() ? size : std::max(size, width(label, {kStrong, size * .42f}) + size * .62f);
}
float Kit::prompt(int cell, std::string_view label, float x, float cy, float size, float alpha) {
    const float w = prompt_width(cell, label, size);
    if (cell >= 0 && s_) {
        const float u = (float)(cell % kPromptAcross) / kPromptAcross, v = (float)(cell / kPromptAcross) / 6, uv[4] = {u, v, u + 1.f / kPromptAcross, v + 1.f / 6};
        dark(x + size / 2, cy + size * .06f, size * 1.7f, size * 1.7f, .55f * alpha); Photo p; p.alpha = alpha; p.premultiplied = true; picture(s_->prompt, {x, cy - size / 2, size, size}, uv, p);
    } else if (!label.empty()) {
        Plate p; p.cut = size * .16f; p.bevel = size * .09f; p.bare = .12f; p.rust = .2f; p.alpha = alpha; p.shadow = .8f; plate({x + size * .04f, cy - size * .43f, w - size * .08f, size * .86f}, p);
        Type t; t.cap = size * .40f; t.col = hex(0xF4EEE2, alpha); t.caps = true; text(x + w / 2, cy + size * .20f, label, t, kMiddle, w - size * .3f);
    }
    return w;
}
} // namespace tkkit
