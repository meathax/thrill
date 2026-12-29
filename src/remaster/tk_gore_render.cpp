/*
 * tk_gore_render.cpp — GL owner of the Ultra Gore picture.
 *
 * Order: stamp new marks into the atlases, step the cosmetic droplets and the
 * pieces, draw wet surfaces on re-projected game geometry and the pieces over
 * them, add up the liquid in flight, fill the mist slices, composite. The
 * simulation on the CPU stays the only authority over blood: nothing computed
 * here is read back, deposited or heard.
 *
 * With path traced light (lit == 2) everything up to the composite is the same,
 * but surfaces keep their plain colour, and tk_light_render.cpp lights them.
 *
 * GL 3.3 core is enough for everything except the compute droplets and the
 * position-based core, which then run as a small CPU set through the same
 * instance layout.
 */
#include "tk_frame_tag.h"
#include "tk_gore_guts.h"
#include "tk_gore_layers.h"
#include "tk_gore_raster.h"
#include "tk_light_render.h"
#include "tk_light_scene.h"
#include "tk_shader_queue.h"
#include "../title/psx_title_gore.h"
#include "psx_capture.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace tkgore {
namespace {
#include "tk_gore_shaders.inc"

using GLenum = unsigned; using GLuint = unsigned; using GLint = int; using GLsizei = int; using GLboolean = unsigned char;
#if defined(_WIN32)
#define GLA __stdcall
#else
#define GLA
#endif
#define GL_FUNCS(X) \
    X(void, GenTextures, (GLsizei, GLuint *)) X(void, DeleteTextures, (GLsizei, const GLuint *)) X(void, BindTexture, (GLenum, GLuint)) \
    X(void, ActiveTexture, (GLenum)) X(void, TexParameteri, (GLenum, GLenum, GLint)) \
    X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    X(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
    X(void, TexImage3D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    X(void, PixelStorei, (GLenum, GLint)) \
    X(void, GenFramebuffers, (GLsizei, GLuint *)) X(void, DeleteFramebuffers, (GLsizei, const GLuint *)) X(void, BindFramebuffer, (GLenum, GLuint)) \
    X(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) X(void, FramebufferTextureLayer, (GLenum, GLenum, GLuint, GLint, GLint)) \
    X(GLenum, CheckFramebufferStatus, (GLenum)) X(void, DrawBuffers, (GLsizei, const GLenum *)) \
    X(void, GenVertexArrays, (GLsizei, GLuint *)) X(void, DeleteVertexArrays, (GLsizei, const GLuint *)) X(void, BindVertexArray, (GLuint)) \
    X(void, GenBuffers, (GLsizei, GLuint *)) X(void, DeleteBuffers, (GLsizei, const GLuint *)) X(void, BindBuffer, (GLenum, GLuint)) \
    X(void, BufferData, (GLenum, ptrdiff_t, const void *, GLenum)) X(void, BufferSubData, (GLenum, ptrdiff_t, ptrdiff_t, const void *)) \
    X(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) X(void, EnableVertexAttribArray, (GLuint)) X(void, VertexAttribDivisor, (GLuint, GLuint)) \
    X(GLuint, CreateShader, (GLenum)) X(void, ShaderSource, (GLuint, GLsizei, const char *const *, const GLint *)) X(void, CompileShader, (GLuint)) \
    X(void, GetShaderiv, (GLuint, GLenum, GLint *)) X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei *, char *)) X(void, DeleteShader, (GLuint)) \
    X(GLuint, CreateProgram, (void)) X(void, AttachShader, (GLuint, GLuint)) X(void, LinkProgram, (GLuint)) X(void, GetProgramiv, (GLuint, GLenum, GLint *)) \
    X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei *, char *)) X(void, DeleteProgram, (GLuint)) X(void, UseProgram, (GLuint)) X(GLint, GetUniformLocation, (GLuint, const char *)) \
    X(void, Uniform1i, (GLint, GLint)) X(void, Uniform1ui, (GLint, GLuint)) X(void, Uniform1f, (GLint, float)) X(void, Uniform2f, (GLint, float, float)) X(void, Uniform4f, (GLint, float, float, float, float)) \
    X(void, Uniform4fv, (GLint, GLsizei, const float *)) X(void, UniformMatrix4fv, (GLint, GLsizei, GLboolean, const float *)) X(void, UniformMatrix3fv, (GLint, GLsizei, GLboolean, const float *)) \
    X(void, DrawArrays, (GLenum, GLint, GLsizei)) X(void, DrawArraysInstanced, (GLenum, GLint, GLsizei, GLsizei)) \
    X(void, Enable, (GLenum)) X(void, Disable, (GLenum)) X(void, BlendFunc, (GLenum, GLenum)) X(void, BlendEquation, (GLenum)) \
    X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) X(void, ClearBufferfv, (GLenum, GLint, const float *)) X(void, ColorMask, (GLboolean, GLboolean, GLboolean, GLboolean)) \
    X(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)) X(void, GetIntegerv, (GLenum, GLint *)) X(GLenum, GetError, (void)) \
    X(void, GenQueries, (GLsizei, GLuint *)) X(void, DeleteQueries, (GLsizei, const GLuint *)) X(void, QueryCounter, (GLuint, GLenum)) \
    X(void, GetQueryObjectiv, (GLuint, GLenum, GLint *)) X(void, GetQueryObjectui64v, (GLuint, GLenum, uint64_t *)) \
    X(void, DrawElementsInstancedBaseVertex, (GLenum, GLsizei, GLenum, const void *, GLsizei, GLint)) X(void, TexSubImage3D, (GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
    X(void, GenerateMipmap, (GLenum)) X(void, DepthFunc, (GLenum)) X(void, DepthMask, (GLboolean)) X(void, Scissor, (GLint, GLint, GLsizei, GLsizei)) \
    X(void, Uniform3f, (GLint, float, float, float)) X(void, Uniform2i, (GLint, GLint, GLint)) X(void, Uniform2fv, (GLint, GLsizei, const float *)) X(void, Uniform2iv, (GLint, GLsizei, const GLint *))
struct Gl {
#define X(r, n, a) r(GLA *n) a = nullptr;
    GL_FUNCS(X)
#undef X
    void(GLA *DispatchCompute)(GLuint, GLuint, GLuint) = nullptr;
    void(GLA *Barrier)(GLuint) = nullptr;
    void(GLA *BindBufferBase)(GLenum, GLuint, GLuint) = nullptr;
    void(GLA *DrawElementsFrom)(GLenum, GLsizei, GLenum, const void *, GLsizei, GLint, GLuint) = nullptr;      /* ...BaseVertexBaseInstance, OpenGL 4.2: null without it */
    int version = 0;
};
constexpr GLenum TEX2D = 0x0DE1, TEXARR = 0x8C1A, FBO = 0x8D40, VBUF = 0x8892, SSBO = 0x90D2, COLOR0 = 0x8CE0, F32 = 0x1406, U8 = 0x1401, RGBA = 0x1908, BLEND = 0x0BE2, DEPTH = 0x0B71;
constexpr GLenum COLORBUF = 0x1800, RGBA8 = 0x8058;
constexpr uint32_t kFineCpu = 2048, kPlanes = 48;
static_assert(kPlanes <= 64, "k_step_cs has two 32-bit plane masks");

struct Target { GLuint tex = 0, fbo = 0; int w = 0, h = 0; };
/* One burst or spurt in the air. The shaders know its whole flight. */
struct Splash { V3 o, d, n; float spread = 0, lift = 0, speed = 0, run = 0, size = 1, seed = 0, life = .9f; int shape = 0, beads = 0; double born = 0; bool kill = false; };
constexpr size_t kMaxSplashes = 20;
/* Blood that runs: a heavy mark on a wall or a body lets go of a few threads
 * that creep down, hesitate and stop. Picture only: the simulation still owns
 * every millilitre. */
struct Run { Paint m; V3 at; float len = 0, width = 0, tau = 1, mm = 0, wait = 0, done = 0, phase = 0; };
constexpr size_t kMaxRuns = 900;
/* One static index buffer for all procedural grids. Adjacent triangles
 * share expensive spline, lighting and trajectory evaluations. */
struct Grid {
    int nx, ny;
    size_t offset = 0;
    void append(std::vector<uint16_t> &all) {
        offset = all.size() * sizeof(uint16_t);
        for (int y = 0; y < ny; ++y) for (int x = 0; x < nx; ++x) {
            const int a = y * (nx + 1) + x, b = a + nx + 1;
            for (int i : {a, a + 1, b + 1, a, b + 1, b}) all.push_back((uint16_t)i);
        }
    }
    void draw(Gl &g, int rows, int count) const {
        g.DrawElementsInstancedBaseVertex(4, nx * rows * 6, 0x1403, (const void *)offset, count, 0);
    }
};
constexpr int kWhere = 256;              /* see where()                       */
struct Renderer {
    GLuint ibo_grid = 0;
    Grid cord{14, (kRopeNodes - 1) * 4}, sheet{144, 44}, jet{9, 200};
    Gl gl;
    int state = 0;                       /* 0 new, 1 ready, 2 shaders on their way, -1 failed on this context */
    tkgl::ShaderQueue queue;
    bool compute = false;
    GLuint vao = 0, vbo_stamp = 0, vbo_arena = 0, vbo_skin[kSlots] = {}, vbo_splat = 0, vbo_mist = 0;
    GLuint vao_prop = 0, vao_none = 0, vbo_prop = 0, ibo_prop = 0, vbo_chunk = 0, t_colour = 0, t_detail = 0, t_nodes = 0;
    GLuint p_prop = 0, p_rope = 0, p_prop_z = 0, p_rope_z = 0, p_sheet = 0, p_bead = 0, p_zall = 0, p_show = 0, p_base = 0;
    GLuint p_stamp = 0, p_arena = 0, p_skin = 0, p_fluid = 0, p_liquid = 0, p_mist = 0, p_comp = 0, p_copy = 0, p_za = 0, p_zs = 0, p_zfix = 0, p_fill = 0, p_tint = 0, p_over = 0, p_later = 0, c_emit = 0, c_step = 0, c_pbf = 0;
    Target atlas, film, surf_n, surf_m, fluid, mist, out, mat, zown, zmix, flesh, solid, moved, zbuf, zall, show, base, fluid_n;
    GLuint film_pbo = 0, where_pbo = 0, t_where = 0;
    std::vector<uint8_t> where;          /* see where()                       */
    bool where_new = false;
    size_t film_bytes = 0;
    std::vector<float> film_upload;
    Frame mid;
    std::shared_ptr<const Frame> held;  /* what layers.frame points into: the light pass reads it after this one */
    GLuint coat = 0, coat_fbo = 0, fill_fbo = 0;
    GLuint fine = 0, planes = 0, dense = 0, dense_q = 0, dense_l = 0;
    GLuint query[4][8] = {};            /* four frames of eight stamps        */
    int32_t query_tick[4] = {};
    bool query_on = false;
    int query_at = 0;
    bool query_live[4] = {};
    std::vector<FineParticle> fine_cpu;
    int plane_count = 0;
    uint32_t fine_head = 0, fine_high = 0, dense_head = 0, dense_high = 0;
    double fine_until = 0, dense_until = 0, clock = 0;
    uint32_t arena_serial = 0, epoch = 0, round = 0, skin_serial[kSlots] = {}, skin_gen[kSlots] = {};
    int arena_verts = 0, skin_verts[kSlots] = {};
    std::array<float, 3> set_lo{-1e9f, -1e9f, -1e9f}, set_hi{1e9f, 1e9f, 1e9f};      /* how far the arena reaches: past that it is black, and no blood flies there */
    uint64_t marks = 0, frame_serial = 0;
    uint32_t frame_flip = 0;
    int tick_shown = 0;
    int32_t last_tick = -1, block = 0;   /* block: see moment()               */
    std::shared_ptr<const ArenaMesh> arena;
    std::shared_ptr<const SkinMesh> skin[kSlots];
    std::vector<Paint> paints;
    std::vector<Stamp> stamps;
    std::vector<Run> runs;
    float atlas_k = 1;                   /* atlas texels per simulated one    */
    std::vector<Splat> splats;
    std::vector<LiquidVertex> liquid;
    std::vector<MistSprite> mists;
    std::vector<Event> events;
    Guts guts;
    GutsStream stream;
    std::vector<ChunkGpu> seen_chunks; std::vector<float> seen_ropes;      /* those of them the picture can show, see pieces_draw() */
    std::vector<Fleck> flecks;
    std::vector<FineParticle> fleck_gpu;
    std::vector<Splash> splashes;
    std::shared_ptr<const PropPack> pack;     /* until its pictures are on the card */
    PropMesh mesh[kProps];
    float tiles[kTiles * 4] = {};
    int pack_layers = 0, pack_at = 0;
    bool pack_ready = false;
    double lens_from = -99, last_spurt = -99; float lens = 0, lens_seed = 0;
    float vp_last[16] = {}; bool vp_known = false;
    GoreLayers layers;
    RendererReport rep;
    bool presented = false;
    struct ULoc { const char *name; GLint loc; int unit = -1; };      /* unit: the one a sampler was last told */
    struct ULocs { std::vector<ULoc> of; size_t last = 0; uint64_t scene = 0; };      /* scene: the one it was last told, see use() */
    std::vector<ULocs> ulocs;            /* by program */
    uint64_t scenes = 0;
};
Renderer &rr() { static Renderer r; return r; }

bool fault(const char *what) {           /* TK_GORE_FAULT=shader|upload|page|gl33|lost, test runs only */
    static const std::string f = [] { const char *e = std::getenv("TK_GORE_FAULT"); return std::string(e ? e : ""); }();
    return !f.empty() && f == what;
}
int debug_view() {                       /* TK_GORE_VIEW=1 depth 2 surfaces 3 fluid 4 mist */
    static const int v = [] { const char *e = std::getenv("TK_GORE_VIEW"); return e ? std::atoi(e) : 0; }();
    return v;
}
void fail(Renderer &r, const char *why) { r.state = -1; r.rep.ready = false; std::snprintf(r.rep.reason, sizeof r.rep.reason, "%s", why); }

/* TK_GORE_SHADERS=file, test runs only: read a shader from another copy of tk_gore_shaders.inc, so a try needs no build. */
std::string text(const char *own) {
    static const std::string file = [] {
        std::string s;
        const char *e = std::getenv("TK_GORE_SHADERS");
        if (FILE *f = e && *e ? std::fopen(e, "rb") : nullptr) { char b[4096]; for (size_t n; (n = std::fread(b, 1, sizeof b, f)) > 0;) s.append(b, n); std::fclose(f); std::fprintf(stdout, "thrillkill gore: shaders from %s\n", e); }
        return s;
    }();
    if (file.empty()) return own;
    static const struct { const char *name, *own; } known[] = {{"k_noise", k_noise}, {"k_embers", k_embers}, {"k_light", k_light}, {"k_flesh", k_flesh}, {"k_stamp_vs", k_stamp_vs}, {"k_stamp_fs", k_stamp_fs}, {"k_arena_vs", k_arena_vs}, {"k_arena_fs", k_arena_fs}, {"k_skin_vs", k_skin_vs}, {"k_skin_fs", k_skin_fs}, {"k_prop_vs", k_prop_vs}, {"k_prop_fs", k_prop_fs}, {"k_rope_vs", k_rope_vs}, {"k_rope_fs", k_rope_fs}, {"k_zfix_fs", k_zfix_fs}, {"k_fill_fs", k_fill_fs}, {"k_tint_fs", k_tint_fs}, {"k_zall_fs", k_zall_fs}, {"k_show_fs", k_show_fs}, {"k_spot", k_spot}, {"k_liquid_vs", k_liquid_vs}, {"k_liquid_fs", k_liquid_fs}, {"k_fluid_vs", k_fluid_vs}, {"k_fluid_fs", k_fluid_fs}, {"k_fly", k_fly}, {"k_sheet_vs", k_sheet_vs}, {"k_sheet_fs", k_sheet_fs}, {"k_bead_vs", k_bead_vs}, {"k_mist_vs", k_mist_vs}, {"k_mist_fs", k_mist_fs}, {"k_full_vs", k_full_vs}, {"k_see", k_see}, {"k_base_fs", k_base_fs}, {"k_comp_fs", k_comp_fs}, {"k_emit_cs", k_emit_cs}, {"k_step_cs", k_step_cs}, {"k_pbf_cs", k_pbf_cs}};
    for (const auto &k : known) if (k.own == own) {
        const std::string head = std::string("static const char ") + k.name + "[] = R\"(";
        const size_t a = file.find(head), b = a == std::string::npos ? a : file.find(")\";", a);
        if (b != std::string::npos) return file.substr(a + head.size(), b - a - head.size());
    }
    return own;
}

std::string shader(const char *src) {
    std::string s = text(src);
    static const struct { const char *name, *text; } blocks[] = {{"%NOISE%", k_noise}, {"%LIGHT%", k_light}, {"%FLESH%", k_flesh}, {"%SPOT%", k_spot}, {"%FLY%", k_fly}, {"%SEE%", k_see}, {"%EMBERS%", k_embers}};
    for (const auto &b : blocks) if (const size_t at = s.find(b.name); at != std::string::npos) s.replace(at, std::strlen(b.name), text(b.text));
    return s;
}
/* Handed over as time allows (build); a program that was refused keeps the id 0. */
void program(Renderer &r, GLuint &p, const char *vs, const char *fs, const char *cs = nullptr) {
    if (cs) r.queue.add(&p, "program", {{0x91B9u, shader(cs)}});
    else r.queue.add(&p, "program", {{0x8B31u, shader(vs)}, {0x8B30u, shader(fs)}});
}
bool target(Renderer &r, Target &t, int w, int h, GLenum internal, GLenum fmt, GLenum type, bool linear, uint64_t bpp) {
    if (t.tex && t.w == w && t.h == h) return true;
    Gl &g = r.gl;
    if (t.tex) r.rep.bytes -= (uint64_t)t.w * (uint64_t)t.h * bpp;
    else { g.GenTextures(1, &t.tex); g.GenFramebuffers(1, &t.fbo); }
    g.ActiveTexture(0x84C0);
    g.BindTexture(TEX2D, t.tex);
    g.TexImage2D(TEX2D, 0, (GLint)internal, w, h, 0, fmt, type, nullptr);
    for (const GLenum k : {0x2801u, 0x2800u}) g.TexParameteri(TEX2D, k, linear ? 0x2601 : 0x2600);
    for (const GLenum k : {0x2802u, 0x2803u}) g.TexParameteri(TEX2D, k, 0x812F);
    g.BindFramebuffer(FBO, t.fbo);
    g.FramebufferTexture2D(FBO, COLOR0, TEX2D, t.tex, 0);
    t.w = w; t.h = h;
    r.rep.bytes += (uint64_t)w * (uint64_t)h * bpp;
    const float zero[4] = {};
    const bool ok = g.CheckFramebufferStatus(FBO) == 0x8CD5;
    if (ok) g.ClearBufferfv(COLORBUF, 0, zero);
    return ok;
}
bool depth_target(Renderer &r, Target &t, int w, int h) {
    if (t.tex && t.w == w && t.h == h) return true;
    Gl &g = r.gl;
    if (t.tex) r.rep.bytes -= (uint64_t)t.w * (uint64_t)t.h * 4u; else g.GenTextures(1, &t.tex);
    g.ActiveTexture(0x84C0);
    g.BindTexture(TEX2D, t.tex);
    g.TexImage2D(TEX2D, 0, 0x81A6, w, h, 0, 0x1902, 0x1405, nullptr);
    for (const GLenum k : {0x2801u, 0x2800u}) g.TexParameteri(TEX2D, k, 0x2600);
    t.w = w; t.h = h;
    r.rep.bytes += (uint64_t)w * (uint64_t)h * 4u;
    return true;
}
void attrib(Gl &g, GLuint i, int n, int stride, size_t ofs, GLuint div) {
    g.EnableVertexAttribArray(i);
    g.VertexAttribPointer(i, n, F32, 0, stride, (const void *)ofs);
    g.VertexAttribDivisor(i, div);
}
Renderer::ULoc &place(Renderer &r, GLuint p, const char *n) {
    if (r.ulocs.size() <= p) r.ulocs.resize((size_t)p + 1);
    Renderer::ULocs &l = r.ulocs[p];
    const size_t count = l.of.size();
    for (size_t k = 0, i = l.last; k < count; ++k) {      /* each pass asks in the same order: go on from the last answer */
        i = i + 1 < count ? i + 1 : 0;
        if (l.of[i].name == n || std::strcmp(l.of[i].name, n) == 0) { l.last = i; return l.of[i]; }
    }
    l.last = count;
    l.of.push_back({n, r.gl.GetUniformLocation(p, n)});
    return l.of.back();
}
GLint loc(Renderer &r, GLuint p, const char *n) { return place(r, p, n).loc; }
void bind(Renderer &r, GLuint p, const char *n, int unit, GLenum kind, GLuint tex) {
    r.gl.ActiveTexture(0x84C0u + (GLenum)unit);
    r.gl.BindTexture(kind, tex);
    Renderer::ULoc &u = place(r, p, n);
    if (u.unit != unit) { u.unit = unit; r.gl.Uniform1i(u.loc, unit); }
}
/* Colour attachments of one framebuffer, and a depth buffer when there is one. */
void attach(Renderer &r, const Target &to, std::initializer_list<const Target *> more, const Target *depth) {
    Gl &g = r.gl;
    g.BindFramebuffer(FBO, to.fbo);
    GLenum on[6] = {COLOR0}; GLsizei n = 1;
    for (const Target *t : more) { g.FramebufferTexture2D(FBO, COLOR0 + (GLenum)n, TEX2D, t ? t->tex : 0, 0); on[n] = t ? COLOR0 + (GLenum)n : 0; ++n; }
    if (depth) g.FramebufferTexture2D(FBO, 0x8D00, TEX2D, depth->tex, 0);
    g.DrawBuffers(n, on);
}
void coat_layer(Renderer &r, int s) { r.gl.BindFramebuffer(FBO, r.coat_fbo); r.gl.FramebufferTextureLayer(FBO, COLOR0, r.coat, 0, s); }

/* The shaders, begun long before the first fight. True once all are there. */
bool build(Renderer &r, PsxTitleGoreProc proc) {
    if (r.state) return r.state == 1 || (r.state == 2 && r.queue.step(r.gl, "thrillkill gore"));
    Gl &g = r.gl;
    bool all = proc != nullptr;
#define X(ret, n, a) if (all) { g.n = (ret(GLA *) a)proc("gl" #n); all = g.n != nullptr; }
    GL_FUNCS(X)
#undef X
    if (!all) { fail(r, "OpenGL functions missing. Using original effects."); return false; }
    GLint major = 0, minor = 0, tex = 0;
    g.GetIntegerv(0x821B, &major); g.GetIntegerv(0x821C, &minor); g.GetIntegerv(0x0D33, &tex);
    g.version = major * 10 + minor;
    if (g.version < 33 || tex < 4096) { fail(r, "Needs OpenGL 3.3. Using original effects."); return false; }
    while (g.GetError()) {}
    program(r, r.p_stamp, k_stamp_vs, fault("shader") ? "#version 330 core\nbroken" : k_stamp_fs);
    program(r, r.p_arena, k_arena_vs, k_arena_fs);
    program(r, r.p_skin, k_skin_vs, k_skin_fs);
    program(r, r.p_liquid, k_liquid_vs, k_liquid_fs);
    program(r, r.p_fluid, k_fluid_vs, k_fluid_fs);
    program(r, r.p_mist, k_mist_vs, k_mist_fs);
    program(r, r.p_comp, k_full_vs, k_comp_fs);
    program(r, r.p_copy, k_full_vs, "#version 330 core\nin vec2 v_uv; out vec4 o; uniform sampler2D u_s; void main(){ o=texture(u_s,v_uv); }");
    program(r, r.p_za, k_arena_vs, k_za_fs);
    program(r, r.p_zs, k_skin_vs, k_z_fs);
    program(r, r.p_zfix, k_full_vs, k_zfix_fs); program(r, r.p_fill, k_full_vs, k_fill_fs); program(r, r.p_tint, k_full_vs, k_tint_fs); program(r, r.p_over, k_full_vs, k_over_fs);
    program(r, r.p_later, k_full_vs, "#version 330 core\nin vec2 v_uv; out vec4 o; uniform float u_by; void main(){ o=vec4(0.0,u_by+v_uv.x*0.0,0.0,0.0); }");
    program(r, r.p_prop, k_prop_vs, k_prop_fs); program(r, r.p_rope, k_rope_vs, k_rope_fs); program(r, r.p_prop_z, k_prop_vs, k_near_fs); program(r, r.p_rope_z, k_rope_vs, k_near_fs); program(r, r.p_sheet, k_sheet_vs, k_sheet_fs); program(r, r.p_bead, k_bead_vs, k_fluid_fs);
    program(r, r.p_zall, k_full_vs, k_zall_fs); program(r, r.p_show, k_full_vs, k_show_fs); program(r, r.p_base, k_full_vs, k_base_fs);
    if (g.version >= 42 && !fault("gl33")) g.DrawElementsFrom = (decltype(g.DrawElementsFrom))proc("glDrawElementsInstancedBaseVertexBaseInstance");
    if (g.version >= 43 && !fault("gl33")) {
        g.DispatchCompute = (void(GLA *)(GLuint, GLuint, GLuint))proc("glDispatchCompute");
        g.Barrier = (void(GLA *)(GLuint))proc("glMemoryBarrier");
        g.BindBufferBase = (void(GLA *)(GLenum, GLuint, GLuint))proc("glBindBufferBase");
        GLint blocks = 0;
        g.GetIntegerv(0x90DD, &blocks);                     /* MAX_SHADER_STORAGE_BUFFER_BINDINGS */
        if (g.DispatchCompute && g.Barrier && g.BindBufferBase && blocks >= 4) {
            program(r, r.c_emit, nullptr, nullptr, k_emit_cs);
            program(r, r.c_step, nullptr, nullptr, k_step_cs);
            program(r, r.c_pbf, nullptr, nullptr, k_pbf_cs);
        }
    }
    using Strings = const unsigned char *(GLA *)(GLenum, GLuint); using Threads = void(GLA *)(GLuint);
    void *threads = (void *)proc("glMaxShaderCompilerThreadsKHR");
    r.queue.ask(g, (Strings)proc("glGetStringi"), (Threads)(threads ? threads : (void *)proc("glMaxShaderCompilerThreadsARB")));
    r.state = 2;
    return r.queue.step(g, "thrillkill gore");
}

bool init(Renderer &r, PsxTitleGoreProc proc) {
    if (r.state == 1) return true;
    while (!build(r, proc)) {
        if (r.state < 0) return false;
        if (psx_capture_requested()) continue;      /* a capture run has its blood from the first picture on */
        r.rep.ready = false;
        std::snprintf(r.rep.reason, sizeof r.rep.reason, "Getting ready. Using original effects.");
        return false;
    }
    Gl &g = r.gl;
    GLint major = 0, minor = 0, tex = 0;
    g.GetIntegerv(0x821B, &major); g.GetIntegerv(0x821C, &minor); g.GetIntegerv(0x0D33, &tex);
    r.compute = r.c_emit && r.c_step && r.c_pbf;
    if (!r.p_prop || !r.p_rope || !r.p_prop_z || !r.p_rope_z || !r.p_sheet || !r.p_bead || !r.p_zall || !r.p_show || !r.p_base) { fail(r, "Effect shaders failed. Using original effects."); return false; }
    if (!r.p_za || !r.p_zs || !r.p_zfix || !r.p_fill || !r.p_tint || !r.p_over || !r.p_later || !r.p_stamp || !r.p_arena || !r.p_skin || !r.p_fluid || !r.p_mist || !r.p_comp || !r.p_copy) { fail(r, "Effect shaders failed. Using original effects."); return false; }
    g.GenFramebuffers(1, &r.fill_fbo);
    g.GenVertexArrays(1, &r.vao); g.GenVertexArrays(1, &r.vao_prop); g.GenVertexArrays(1, &r.vao_none);
    g.GenBuffers(1, &r.vbo_prop); g.GenBuffers(1, &r.ibo_prop); g.GenBuffers(1, &r.vbo_chunk);
    g.GenBuffers(1, &r.film_pbo); g.GenBuffers(1, &r.where_pbo);
    (void)prop_pack();                       /* starts reading */
    g.GenTextures(1, &r.t_nodes);
    g.BindTexture(TEX2D, r.t_nodes);
    g.TexImage2D(TEX2D, 0, 0x8814, kRopeTexels, kMaxRopes, 0, RGBA, F32, nullptr);
    for (const GLenum k : {0x2801u, 0x2800u}) g.TexParameteri(TEX2D, k, 0x2600);
    r.where.assign((size_t)kWhere * kWhere * 4, 0); r.where_new = true;
    g.GenTextures(1, &r.t_where); g.BindTexture(TEX2D, r.t_where);
    g.TexImage2D(TEX2D, 0, RGBA8, kWhere, kWhere, 0, RGBA, U8, nullptr);
    for (const GLenum k : {0x2801u, 0x2800u}) g.TexParameteri(TEX2D, k, 0x2600);
    GLuint b[4 + kSlots];
    g.GenBuffers(4 + kSlots, b);
    r.vbo_stamp = b[0]; r.vbo_arena = b[1]; r.vbo_splat = b[2]; r.vbo_mist = b[3];
    for (int s = 0; s < kSlots; ++s) r.vbo_skin[s] = b[4 + s];
    g.GenQueries(32, r.query[0]);
    {
        std::vector<uint16_t> index;
        r.cord.append(index); r.sheet.append(index); r.jet.append(index);
        r.rep.bytes = index.size() * sizeof(uint16_t);
        g.GenBuffers(1, &r.ibo_grid);
        g.BindVertexArray(r.vao_none);
        g.BindBuffer(0x8893, r.ibo_grid);
        g.BufferData(0x8893, (ptrdiff_t)r.rep.bytes, index.data(), 0x88E4);
        g.BindVertexArray(r.vao);
    }
    const Capacity cap;
    const int C = (int)cap.coat_atlas;
    GLint room[4] = {};                      /* kilobytes free on the card, when it says so */
    while (g.GetError()) {}
    g.GetIntegerv(0x9049, room);             /* GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX */
    if (g.GetError()) { room[0] = 0; g.GetIntegerv(0x87FC, room); if (g.GetError()) room[0] = 0; }      /* TEXTURE_FREE_MEMORY_ATI */
    r.atlas_k = tex >= (GLint)cap.arena_atlas * 2 && room[0] > 3 * 1024 * 1024 ? 2.f : 1.f;
    const int A = (int)((float)cap.arena_atlas * r.atlas_k);
    if (!target(r, r.atlas, A, A, RGBA8, RGBA, U8, true, 4) || !target(r, r.film, 1024, 1024, 0x881A, RGBA, F32, true, 8)) { fail(r, "Out of video memory. Using original effects."); return false; }
    g.GenTextures(1, &r.coat);
    g.BindTexture(TEXARR, r.coat);
    g.TexImage3D(TEXARR, 0, (GLint)RGBA8, C, C, kSlots, 0, RGBA, U8, nullptr);
    for (const GLenum k : {0x2801u, 0x2800u}) g.TexParameteri(TEXARR, k, 0x2601);
    for (const GLenum k : {0x2802u, 0x2803u}) g.TexParameteri(TEXARR, k, 0x812F);
    r.rep.bytes += (uint64_t)C * (uint64_t)C * 4u * kSlots;
    g.GenFramebuffers(1, &r.coat_fbo);
    g.BindTexture(TEXARR, 0);
    if (r.compute) {
        GLuint s[5];
        g.GenBuffers(5, s);
        r.fine = s[0]; r.planes = s[1]; r.dense = s[2]; r.dense_q = s[3]; r.dense_l = s[4];
        const std::vector<char> zero((size_t)cap.fine_drops * sizeof(FineParticle));
        const auto store = [&](GLuint id, size_t n) { g.BindBuffer(SSBO, id); g.BufferData(SSBO, (ptrdiff_t)n, zero.data(), 0x88EA); r.rep.bytes += n; };
        store(r.fine, zero.size());
        store(r.dense, cap.dense_particles * sizeof(FineParticle));
        store(r.dense_q, cap.dense_particles * 3u * 16u);  /* positions, constrained inputs, incoming velocities */
        // Counts and 47 neighbour rows, then two sets of 3 x 16 spatial masks per workgroup.
        const uint32_t groups = (cap.dense_particles + 63u) / 64u;
        store(r.dense_l, (cap.dense_particles * 48u + groups * 96u) * sizeof(uint32_t));
        store(r.planes, kPlanes * 64u);
        g.BindBuffer(SSBO, 0);
    } else r.fine_cpu.assign(kFineCpu, FineParticle{});
    if (g.GetError() == 0x0505) { fail(r, "Out of video memory. Using original effects."); return false; }
    r.rep.compute = r.compute;
    r.state = 1;
    std::fprintf(stdout, "thrillkill gore: renderer ready, OpenGL %d.%d, %s\n", major, minor, r.compute ? "compute droplets" : "CPU droplets");
    return true;
}

/* The pictures of the pieces go up one layer a frame, so nothing stalls. */
void feed_pack(Renderer &r) {
    if (r.pack_ready) return;
    Gl &g = r.gl;
    if (!r.pack) {
        if (!(r.pack = prop_pack())) return;
        const PropPack &p = *r.pack;
        g.BindVertexArray(r.vao_prop);
        g.BindBuffer(VBUF, r.vbo_prop); g.BufferData(VBUF, (ptrdiff_t)(p.verts.size() * sizeof(PropVert)), p.verts.data(), 0x88E4);
        const int st = sizeof(PropVert);
        attrib(g, 0, 3, st, 0, 0);
        for (GLuint k = 1; k < 3; ++k) { g.EnableVertexAttribArray(k); g.VertexAttribPointer(k, 4, 0x8D9F, 1, st, (const void *)(size_t)(8 + 4 * k)); }
        g.EnableVertexAttribArray(3); g.VertexAttribPointer(3, 2, 0x1403, 1, st, (const void *)(size_t)20);
        g.BindBuffer(0x8893, r.ibo_prop); g.BufferData(0x8893, (ptrdiff_t)(p.index.size() * 2), p.index.data(), 0x88E4);
        g.BindVertexArray(r.vao);
        for (GLuint *t : {&r.t_colour, &r.t_detail}) {
            g.GenTextures(1, t);
            g.BindTexture(TEXARR, *t);
            int levels = 0;
            for (int n = p.px; n; n >>= 1, ++levels) g.TexImage3D(TEXARR, levels, (GLint)RGBA8, n, n, p.layers, 0, RGBA, U8, nullptr);
            g.TexParameteri(TEXARR, 0x813D, levels - 1);
            g.TexParameteri(TEXARR, 0x2801, 0x2703); g.TexParameteri(TEXARR, 0x2800, 0x2601);
            for (const GLenum k : {0x2802u, 0x2803u}) g.TexParameteri(TEXARR, k, 0x2901);          /* the tiles repeat */
        }
        r.rep.bytes += (uint64_t)p.px * (uint64_t)p.px * (uint64_t)p.layers * 8u * 4u / 3u + p.verts.size() * sizeof(PropVert) + p.index.size() * 2;
        std::copy(p.mesh, p.mesh + kProps, r.mesh);
        for (int k = 0; k < kTiles; ++k) { r.tiles[k * 4] = (float)p.tile[k].layer; r.tiles[k * 4 + 1] = p.tile[k].u; r.tiles[k * 4 + 2] = p.tile[k].v; }
        r.pack_layers = p.layers; r.pack_at = 0;
        return;
    }
    const PropPack &p = *r.pack;
    const size_t one = (size_t)p.px * (size_t)p.px * 4;
    g.PixelStorei(0x0CF5, 4);
    g.BindTexture(TEXARR, r.t_colour); g.TexSubImage3D(TEXARR, 0, 0, 0, r.pack_at, p.px, p.px, 1, RGBA, U8, p.colour.data() + one * (size_t)r.pack_at);
    g.BindTexture(TEXARR, r.t_detail); g.TexSubImage3D(TEXARR, 0, 0, 0, r.pack_at, p.px, p.px, 1, RGBA, U8, p.detail.data() + one * (size_t)r.pack_at);
    if (++r.pack_at < r.pack_layers) { g.BindTexture(TEXARR, 0); return; }
    for (const GLuint t : {r.t_colour, r.t_detail}) { g.BindTexture(TEXARR, t); g.GenerateMipmap(TEXARR); }
    g.BindTexture(TEXARR, 0);
    r.pack.reset(); prop_pack_reload();                       /* the card has it all: give the memory back */
    r.pack_ready = true;
}

/* Where on the set there may be blood, 256 by 256: red for the atlas as far as a spot of it is looked up from beside it, green as
 * far as a drop runs down a wall (runs() in k_arena_fs looks .33 m up), blue for the film, four cells to a texel. The shader leaves
 * the rest alone. It only grows until the maps are cleared, so it may say yes too often, never no. */
void where(Renderer &r, int channel, float x0, float y0, float x1, float y1) {
    const auto at = [](float v) { return (int)std::max(0.f, std::min((float)(kWhere - 1), std::floor(v))); };
    for (int y = at(y0); y <= at(y1); ++y) for (int x = at(x0); x <= at(x1); ++x) {
        uint8_t &q = r.where[(size_t)(y * kWhere + x) * 4 + (size_t)channel];
        if (!q) { q = 255; r.where_new = true; }
    }
}
void where_stamps(Renderer &r, int size) {
    const float to = (float)kWhere / (float)size, px = (float)size / (float)Capacity().arena_atlas;
    const float near_ = 10.f * px, run = (.36f * std::max(1.f, r.arena ? r.arena->atlas_scale : 1.f) + 10.f) * px;
    for (const Stamp &s : r.stamps) {
        const float ex = s.kind < 1.5f ? (s.stretch + 3.6f) / s.stretch : 1.75f, ey = s.kind < 1.5f ? 3.4f : 1.75f;      /* as k_stamp_vs */
        const float hx = std::fabs(s.ux) * ex + std::fabs(s.vx) * ey, hy = std::fabs(s.uy) * ex + std::fabs(s.vy) * ey;
        const float x0 = std::max(s.cx - hx, s.clip[0]), y0 = std::max(s.cy - hy, s.clip[1]), x1 = std::min(s.cx + hx, s.clip[2]), y1 = std::min(s.cy + hy, s.clip[3]);
        if (x0 > x1 || y0 > y1) continue;
        where(r, 0, (x0 - near_) * to, (y0 - near_) * to, (x1 + near_) * to, (y1 + near_) * to);
        where(r, 1, (x0 - run) * to, (y0 - run) * to, (x1 + run) * to, (y1 + run) * to);
    }
}
void where_film(Renderer &r, const FilmPatch &p) {
    for (int y = 0; y < p.h; ++y) for (int x = 0; x < p.w; x += 4) {
        const float *v = &p.rg[(size_t)(y * p.w + x) * 2];
        bool any = false;
        for (int k = 0; k < std::min(4, p.w - x) * 2; ++k) any |= v[k] != 0;
        if (any) where(r, 2, (float)(p.x + x - 7) * .25f, (float)(p.y + y - 7) * .25f, (float)(p.x + x + 11) * .25f, (float)(p.y + y + 8) * .25f);
    }
}
void where_send(Renderer &r) {
    if (!r.where_new) return;
    Gl &g = r.gl;
    r.where_new = false;
    g.ActiveTexture(0x84C0); g.BindTexture(TEX2D, r.t_where);
    g.PixelStorei(0x0CF5, 4);
    g.BindBuffer(0x88EC, r.where_pbo);
    g.BufferData(0x88EC, (ptrdiff_t)r.where.size(), r.where.data(), 0x88E0);
    g.TexSubImage2D(TEX2D, 0, 0, 0, kWhere, kWhere, RGBA, U8, nullptr);
    g.BindBuffer(0x88EC, 0);
}

/* when: on a body, the moment the marks came (moment()); the newest stays. */
void draw_stamps(Renderer &r, GLuint fbo, int size, float when = 0) {
    if (r.stamps.empty()) return;
    if (fbo == r.atlas.fbo) where_stamps(r, size);
    Gl &g = r.gl;
    g.BindFramebuffer(FBO, fbo);
    g.Viewport(0, 0, size, size);
    g.UseProgram(r.p_stamp);
    g.Uniform1f(loc(r, r.p_stamp, "u_size"), (float)size); g.Uniform1f(loc(r, r.p_stamp, "u_when"), when / 255.f);
    g.BindBuffer(VBUF, r.vbo_stamp);
    g.BufferData(VBUF, (ptrdiff_t)(r.stamps.size() * sizeof(Stamp)), r.stamps.data(), 0x88E0);
    attrib(g, 0, 2, sizeof(Stamp), 0, 1); attrib(g, 1, 4, sizeof(Stamp), 8, 1); attrib(g, 2, 4, sizeof(Stamp), 24, 1); attrib(g, 3, 4, sizeof(Stamp), 40, 1);
    g.Enable(BLEND); g.BlendEquation(0x8006); g.BlendFunc(1, 1);
    if (when > 0) g.ColorMask(1, 0, 1, 1);
    g.DrawArraysInstanced(5, 0, 4, (GLsizei)r.stamps.size());
    if (when > 0) { g.ColorMask(0, 1, 0, 0); g.BlendEquation(0x8008); g.DrawArraysInstanced(5, 0, 4, (GLsizei)r.stamps.size()); g.BlendEquation(0x8006); g.ColorMask(1, 1, 1, 1); }
    g.Disable(BLEND);
    r.rep.stamps += (uint32_t)r.stamps.size();
}

float unit(uint32_t &s) { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float)(s >> 8) / 16777216.f; }
float clampf(float v, float a, float b) { return std::max(a, std::min(b, v)); }

void on_arena(Renderer &r, const Frame &f, const Paint &p) {
    Stamp s;
    if (!f.arena || !arena_stamp(*f.arena, p, s)) return;
    const auto put = [&]() { for (float *v : {&s.cx, &s.cy, &s.ux, &s.uy, &s.vx, &s.vy, &s.clip[0], &s.clip[1], &s.clip[2], &s.clip[3]}) *v *= r.atlas_k; r.stamps.push_back(s); };
    put();
    for (int i = 0; i < (int)f.arena->charts.size(); ++i) if (arena_spill(*f.arena, p, i, s)) put();      /* no straight edge where the floor changes direction */
}
void start_runs(Renderer &r, const Frame &f, const std::vector<Paint> &marks) {
    for (const Paint &p : marks) {
        if (r.runs.size() >= kMaxRuns) return;
        if (p.ml < .09f || p.moved || (p.kind != PaintKind::Splat && p.kind != PaintKind::Streak && p.kind != PaintKind::Drip)) continue;
        const bool wall = p.chart >= 0;
        if (wall && (!f.arena || p.chart >= (int)f.arena->charts.size() || std::fabs(f.arena->charts[(size_t)p.chart].n.y) > .85f)) continue;
        uint32_t s = (p.seed * 2654435761u) | 1u;
        const float big = std::cbrt(std::min(p.ml, 6.f));
        const int n = 1 + (p.ml > .5f) + (p.ml > 1.4f) + (p.ml > 4.f);
        for (int i = 0; i < n; ++i) {
            if (unit(s) > .62f) continue;
            Run q;
            q.m = p;
            const V3 d = wall ? f.arena->charts[(size_t)p.chart].n : p.n, side = normalize(cross(d, std::fabs(d.y) < .9f ? V3{0, 1, 0} : V3{1, 0, 0}));
            q.at = p.p + side * ((unit(s) - .5f) * 1.3f * p.radius);
            q.len = (wall ? .05f + .34f * big : .03f + .15f * big) * (.30f + 1.0f * unit(s));
            q.width = (wall ? .0019f + .0027f * big : .0015f + .0019f * big) * (.65f + .6f * unit(s));
            q.tau = 1.1f + 3.6f * unit(s); q.wait = .06f + .8f * unit(s); q.mm = .20f + .34f * unit(s); q.phase = unit(s) * 40.f;
            r.runs.push_back(q);
        }
    }
}
/* Moves every thread on to where it is at this tick and stamps what it left behind. */
void crawl(Renderer &r, const Frame &f) {
    const int C = (int)Capacity().coat_atlas;
    const auto wave = [](float x) { return std::sin(x) * .5f + std::sin(x * 2.31f + 1.7f) * .3f + std::sin(x * 5.13f + .4f) * .2f; };
    std::vector<Stamp> body[kSlots];
    r.stamps.clear();
    size_t budget = 6000;
    for (size_t i = 0; i < r.runs.size();) {
        Run &q = r.runs[i];
        const bool wall = q.m.chart >= 0;
        const float age = (float)(f.tick - q.m.tick) * kTickSec - q.wait, seg = std::max(wall ? .008f : .006f, q.width * 1.7f);
        bool over = !wall && (!f.fighter[q.m.slot].mesh || q.m.part < 0 || q.m.part >= f.fighter[q.m.slot].mesh->parts);
        if (!over && age > 0) {
            float u = age / q.tau;
            u += .17f * std::sin(u * 5.2f + q.phase);                      /* it sticks, gathers, lets go */
            const float to = q.len * (1.f - std::exp(-std::max(0.f, u)));
            while (!over && q.done + seg <= to && budget) {
                --budget;
                V3 n = q.m.n, down{0, -1, 0};
                const Pose *w = nullptr;
                if (wall) n = f.arena && q.m.chart < (int)f.arena->charts.size() ? f.arena->charts[(size_t)q.m.chart].n : V3{0, 1, 0};
                else { w = &f.fighter[q.m.slot].pose[q.m.part]; down = V3{-w->r[3], -w->r[4], -w->r[5]}; }
                down = down - n * dot(n, down);
                if (length(down) < .4f) { over = true; break; }
                down = normalize(down);
                const V3 side = cross(n, down);
                const float bend = (wave((q.done + seg) * 31.f + q.phase) - wave(q.done * 31.f + q.phase)) * (wall ? .0065f : .0045f);
                const V3 go = down * seg + side * bend;
                Paint p;
                p.chart = q.m.chart; p.slot = q.m.slot; p.part = q.m.part; p.kind = PaintKind::Run;
                p.p = q.at + go * .5f; p.n = n; p.dir = normalize(go);
                p.radius = q.width * (1.f - .42f * q.done / q.len) * (.88f + .22f * wave(q.done * 60.f + q.phase * 3.f));
                p.stretch = std::max(1.f, seg * .555f / std::max(.0022f, p.radius));
                const float r2 = std::max(.0022f, p.radius);
                p.ml = q.mm * (1.f - .35f * q.done / q.len) * 3.14159265f * r2 * r2 * p.stretch * 1e3f;
                p.seed = q.m.seed + (uint32_t)(q.done * 1e4f);
                q.at = q.at + go; q.done += seg;
                const bool last = q.done + seg > q.len * .985f;
                if (wall) {
                    const Chart &c = f.arena->charts[(size_t)q.m.chart];
                    const float x = dot(q.at - c.o, c.u), y = dot(q.at - c.o, c.v);
                    over = x < 0 || y < 0 || x > c.w || y > c.h;
                } else {
                    const PartShape &z = f.fighter[q.m.slot].mesh->shape[q.m.part];
                    const float e = .012f;
                    over = q.at.x < z.lo.x - e || q.at.y < z.lo.y - e || q.at.z < z.lo.z - e || q.at.x > z.hi.x + e || q.at.y > z.hi.y + e || q.at.z > z.hi.z + e;
                }
                const auto put = [&](const Paint &m) {
                    if (wall) { on_arena(r, f, m); return; }
                    Stamp s[6];
                    const int k = coat_stamps(*f.fighter[m.slot].mesh, m, (float)C, s);
                    body[m.slot].insert(body[m.slot].end(), s, s + k);
                };
                put(p);
                if (last && !over) {                                      /* a bead hangs at its end */
                    p.kind = PaintKind::Drip; p.p = q.at; p.radius = q.width * 1.25f; p.stretch = 1.3f; p.ml = q.mm * 1.7f * 3.14159265f * p.radius * p.radius * 1.3f * 1e3f;
                    put(p); over = true;
                }
            }
            over = over || u > 7.f;
        }
        if (over) { q = r.runs.back(); r.runs.pop_back(); } else ++i;
    }
    draw_stamps(r, r.atlas.fbo, r.atlas.w);
    for (int s = 0; s < kSlots; ++s) if (!body[s].empty()) { r.stamps.swap(body[s]); coat_layer(r, s); draw_stamps(r, r.coat_fbo, C, std::floor(moment(f.tick, r.block))); }
    r.stamps.clear();
}

/* Stream all charts through one unpack buffer. Individual client-memory
 * uploads can stall for the previous draw that sampled the film texture. */
void upload_film(Renderer &r, const Frame &f) {
    if (f.film.empty()) return;
    constexpr GLenum unpack = 0x88EC;  /* GL_PIXEL_UNPACK_BUFFER */
    Gl &g = r.gl;
    /* Upload only RG for still patches. GL fills BA with (0,1), the same
     * bias we give the current so a slowing stream can come to a full stop. */
    auto &data = r.film_upload;
    data.clear();
    for (const FilmPatch &p : f.film) {
        if (p.velocity.empty()) { data.insert(data.end(), p.rg.begin(), p.rg.end()); continue; }
        const size_t at = data.size();
        data.resize(at + p.rg.size() * 2);
        float *dst = data.data() + at;
        for (size_t i = 0; i < p.rg.size(); i += 2, dst += 4) {
            dst[0] = p.rg[i]; dst[1] = p.rg[i + 1];
            dst[2] = p.velocity[i]; dst[3] = p.velocity[i + 1] + 1.f;
        }
    }
    g.ActiveTexture(0x84C0);
    g.BindTexture(TEX2D, r.film.tex);
    g.PixelStorei(0x0CF5, 4);
    g.BindBuffer(unpack, r.film_pbo);
    r.rep.bytes -= r.film_bytes;
    r.film_bytes = data.size() * sizeof(float);
    r.rep.bytes += r.film_bytes;
    g.BufferData(unpack, (ptrdiff_t)r.film_bytes, data.data(), 0x88E0);
    size_t offset = 0;
    for (const FilmPatch &p : f.film) {
        const bool moving = !p.velocity.empty();
        where_film(r, p);
        g.TexSubImage2D(TEX2D, 0, p.x, p.y, p.w, p.h, moving ? RGBA : 0x8227, F32, (const void *)offset);
        offset += p.rg.size() * sizeof(float) * (moving ? 2 : 1);
    }
    g.BindBuffer(unpack, 0);
}

void upload(Renderer &r, const Frame &f) {
    Gl &g = r.gl;
    const Capacity cap;
    const float zero[4] = {};
    bool replay = r.epoch != f.epoch;
    if (f.arena && f.arena->serial != r.arena_serial) {
        r.arena = f.arena; r.arena_serial = f.arena->serial; r.arena_verts = (int)f.arena->verts.size();
        r.set_lo = {1e9f, 1e9f, 1e9f}; r.set_hi = {-1e9f, -1e9f, -1e9f};
        for (const ArenaVert &v : f.arena->verts) for (int q = 0; q < 3; ++q) { r.set_lo[q] = std::min(r.set_lo[q], v.p[q]); r.set_hi[q] = std::max(r.set_hi[q], v.p[q]); }
        g.BindBuffer(VBUF, r.vbo_arena);
        g.BufferData(VBUF, (ptrdiff_t)(f.arena->verts.size() * sizeof(ArenaVert)), f.arena->verts.data(), 0x88E4);
        const auto &c = f.arena->charts;
        std::vector<int> order(c.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = (int)i;
        std::sort(order.begin(), order.end(), [&](int a, int b) { return c[(size_t)a].w * c[(size_t)a].h > c[(size_t)b].w * c[(size_t)b].h; });
        std::vector<float> w;
        r.plane_count = (int)std::min<size_t>(order.size(), kPlanes);
        for (int i = 0; i < r.plane_count; ++i) {
            const Chart &q = c[(size_t)order[(size_t)i]];
            w.insert(w.end(), {q.n.x, q.n.y, q.n.z, dot(q.n, q.o), q.o.x, q.o.y, q.o.z, q.w, q.u.x, q.u.y, q.u.z, 0, q.v.x, q.v.y, q.v.z, q.h});
        }
        if (r.compute && !w.empty()) { g.BindBuffer(SSBO, r.planes); g.BufferSubData(SSBO, 0, (ptrdiff_t)(w.size() * 4), w.data()); g.BindBuffer(SSBO, 0); }
        replay = true;
    }
    for (int s = 0; s < kSlots; ++s) {
        const FighterView &w = f.fighter[s];
        if (!w.mesh) continue;
        if (w.mesh->serial != r.skin_serial[s]) {
            r.skin[s] = w.mesh; r.skin_serial[s] = w.mesh->serial; r.skin_verts[s] = (int)w.mesh->verts.size();
            g.BindBuffer(VBUF, r.vbo_skin[s]);
            g.BufferData(VBUF, (ptrdiff_t)(w.mesh->verts.size() * sizeof(SkinVert)), w.mesh->verts.data(), 0x88E4);
        }
        if (w.generation != r.skin_gen[s]) {        /* another actor: clean layer */
            r.skin_gen[s] = w.generation;
            coat_layer(r, s);
            g.ClearBufferfv(COLORBUF, 0, zero);
            r.runs.erase(std::remove_if(r.runs.begin(), r.runs.end(), [&](const Run &q) { return q.m.chart < 0 && q.m.slot == s; }), r.runs.end());
        }
    }
    const int32_t block = moment_block(f.tick);
    /* The next round of the match: its ticks start anew over the blood of the last one. A body in it is another one, its layer is wiped above. */
    const bool new_round = f.round != r.round;
    if (!replay && new_round) { r.block = block; r.runs.clear(); }
    r.round = f.round;
    replay = replay || block < r.block || f.paint_serial < r.marks;
    const uint64_t from = replay ? 0 : r.marks;
    const bool paint = f.paint_serial > from;
    /* A slow consumer may have fallen behind the retained log. That reply
     * contains the full remaining history, not just the new marks. */
    const bool rebuild_marks = paint && !live_marks(f.epoch, from, f.paint_serial, r.paints);
    if (!replay && !rebuild_marks && block > r.block) {
        g.UseProgram(r.p_later);
        g.Uniform1f(loc(r, r.p_later, "u_by"), std::min(1.f, (float)(block - r.block) * (float)kMomentSpan / 255.f));
        g.Viewport(0, 0, (GLsizei)cap.coat_atlas, (GLsizei)cap.coat_atlas);
        g.Enable(BLEND); g.BlendEquation(0x800B); g.BlendFunc(1, 1);       /* what is there minus this */
        for (int s = 0; s < kSlots; ++s) { coat_layer(r, s); g.BindVertexArray(r.vao_none); g.DrawArrays(4, 0, 3); g.BindVertexArray(r.vao); }
        g.BlendEquation(0x8006); g.Disable(BLEND);
    }
    r.block = block;
    if (replay || rebuild_marks) {
        r.epoch = f.epoch; r.marks = 0; r.runs.clear();
        std::fill(r.where.begin(), r.where.end(), (uint8_t)0); r.where_new = true;
        g.BindFramebuffer(FBO, r.atlas.fbo); g.ClearBufferfv(COLORBUF, 0, zero);
        const float empty_film[4] = {0, 0, 0, 1};
        g.BindFramebuffer(FBO, r.film.fbo); g.ClearBufferfv(COLORBUF, 0, empty_film);
        for (int s = 0; s < kSlots; ++s) { coat_layer(r, s); g.ClearBufferfv(COLORBUF, 0, zero); }
    }
    if (replay || new_round) {
        /* An event on the first frame can immediately extend the lifetime
         * again. Exclude the old GPU particles before appending any new ones. */
        r.fine_head = r.fine_high = r.dense_head = r.dense_high = 0;
        r.last_spurt = r.lens_from = -99;
        r.fine_until = r.dense_until = 0; r.splashes.clear(); r.lens = 0;
        for (FineParticle &p : r.fine_cpu) p.life = 0;
    }
    r.rep.stamps = 0;
    if (paint) {
        r.marks = f.paint_serial;
        r.stamps.clear();
        for (const Paint &p : r.paints) on_arena(r, f, p);
        draw_stamps(r, r.atlas.fbo, r.atlas.w);
        start_runs(r, f, r.paints);
        for (int k = 0; k < kSlots; ++k) {
            r.stamps.clear();
            float when = 0;
            for (const Paint &p : r.paints) if (p.chart < 0 && p.slot == k && f.fighter[k].mesh) {
                const float at_ = std::floor(moment(p.tick, r.block));
                if (at_ != when) { coat_layer(r, k); draw_stamps(r, r.coat_fbo, (int)cap.coat_atlas, when); r.stamps.clear(); when = at_; }
                Stamp s[6];
                const int n = coat_stamps(*f.fighter[k].mesh, p, (float)cap.coat_atlas, s);
                r.stamps.insert(r.stamps.end(), s, s + n);
            }
            if (r.stamps.empty()) continue;
            coat_layer(r, k);
            draw_stamps(r, r.coat_fbo, (int)cap.coat_atlas, when);
        }
    }
    upload_film(r, *r.held);
}

/* Cosmetic droplets: same event IDs, never a deposit, never a cue. */
void droplets(Renderer &r, bool step, V3 eye, const std::vector<Spurt> &spurts) {
    if (step) r.clock += kTickSec;          /* game time: a pause keeps what is in the air */
    const double now = r.clock;
    Gl &g = r.gl;
    const Capacity cap;
    const auto add = [&](const Splash &q) {
        if (r.splashes.size() >= kMaxSplashes) r.splashes.erase(std::min_element(r.splashes.begin(), r.splashes.end(), [](const Splash &a, const Splash &b) { return a.born < b.born; }));
        r.splashes.push_back(q);
    };
    r.splashes.erase(std::remove_if(r.splashes.begin(), r.splashes.end(), [&](const Splash &q) { return now - q.born > q.life + q.run; }), r.splashes.end());
    for (const Spurt &p : spurts) {
        Splash q;
        q.o = p.p; q.d = q.n = normalize(p.dir + V3{0, .25f, 0}, {0, 1, 0}); q.shape = 6; q.speed = 1.9f + 2.6f * p.power; q.run = .16f + .16f * p.power; q.size = .36f + .52f * p.power; q.kill = true;
        q.seed = (float)(p.seed % 89u); q.born = now - kTickSec; q.beads = 300 + (int)(500.f * p.power);
        add(q);
    }
    for (const Event &e : r.events) {
        if (e.act >= 0 && !e.id) continue;             /* pieces only */
        if (e.profile.sound != (uint8_t)CueType::Steam) {
            const bool gush = e.beat > 0 && e.more, again = e.beat > 0 && (e.id == 0 || gush);
            if (!again || gush || now - r.last_spurt > .09) {
                if (again) r.last_spurt = now;
                const float ml = e.profile.volume_ml * e.severity;
                Splash q;
                q.o = e.pos; q.n = normalize(e.normal, {0, 1, 0}); q.d = normalize(normalize(e.velocity, q.n) + V3{0, e.profile.lift * .55f, 0} + q.n * .35f, q.n);
                q.shape = again ? 6 : (int)e.profile.shape; q.spread = clampf(e.profile.spread_deg * .01745f, .12f, 1.1f); q.lift = e.profile.lift; q.speed = clampf(e.profile.speed, 2.2f, 7.5f) * (gush ? .80f : again ? .62f : .92f);
                q.size = clampf(std::cbrt(ml / 45.f), .55f, 1.75f) * (gush ? .85f : again ? .45f : 1.f); q.run = again ? .12f : 0.f; q.seed = (float)((e.seed ^ (e.seed >> 23)) % 97u); q.born = now - kTickSec;
                q.beads = gush ? 1100 : again ? 420 : (int)clampf(ml * 26.f, 700.f, 4200.f); q.kill = e.beat > 0;
                add(q);
                if (e.beat > 0 && !again) { const V3 a = e.pos - eye; if (dot(a, a) < 30.f) { r.lens_from = now; r.lens = clampf(1.35f - std::sqrt(dot(a, a)) * .16f, .45f, 1.f); r.lens_seed = (float)(e.seed % 211u); } }
            }
        }
        const float sev = e.beat && !e.id ? .10f : e.more ? .16f : std::max(.3f, std::min(2.2f, e.severity));
        const V3 dir = normalize(normalize(e.velocity) + V3{0, e.profile.lift, 0} + e.normal * .35f, e.normal);
        const uint32_t seed = (uint32_t)(e.seed ^ (e.seed >> 32));
        const float spread = std::sin(std::min(1.4f, e.profile.spread_deg * .01745f));
        if (r.compute) {
            const auto emit = [&](GLuint buf, uint32_t head, uint32_t count, uint32_t size, float speed, float radius, float life) {
                if (!count) return;
                const GLuint p = r.c_emit;
                g.UseProgram(p);
                g.BindBufferBase(SSBO, 0, buf);
                g.Uniform1ui(loc(r, p, "u_first"), head); g.Uniform1ui(loc(r, p, "u_count"), count); g.Uniform1ui(loc(r, p, "u_cap"), size); g.Uniform1ui(loc(r, p, "u_seed"), seed);
                g.Uniform4f(loc(r, p, "u_pos"), e.pos.x, e.pos.y, e.pos.z, 0); g.Uniform4f(loc(r, p, "u_dir"), dir.x, dir.y, dir.z, spread);
                g.Uniform4f(loc(r, p, "u_n"), e.normal.x, e.normal.y, e.normal.z, 0); g.Uniform4f(loc(r, p, "u_prm"), speed, radius, life, 0);
                g.Uniform1i(loc(r, p, "u_shape"), (int)e.profile.shape);
                g.DispatchCompute((count + 63) / 64, 1, 1);
                ++r.rep.dispatches;
            };
            const uint32_t n = std::min<uint32_t>(cap.fine_drops / 4, (uint32_t)(9000.f * sev * (e.profile.mist / .09f) * (e.profile.sound == (uint8_t)CueType::Steam ? .02f : 1.f)));
            emit(r.fine, r.fine_head, n, cap.fine_drops, e.profile.speed * 1.25f, .0015f, .7f);
            r.fine_high = r.fine_head + n >= cap.fine_drops ? cap.fine_drops : std::max(r.fine_high, r.fine_head + n);
            r.fine_head = (r.fine_head + n) % cap.fine_drops;
            r.fine_until = now + 1.0;
            if (((e.beat && e.id) || e.profile.shape == Shape::Radial || e.profile.shape == Shape::Ring) && e.id && !e.more) {      /* its lumps are for the first blow: they are dear, and gushes come all the time */
                const uint32_t m = std::min<uint32_t>(cap.dense_particles / 2, (uint32_t)(420.f * sev));
                emit(r.dense, r.dense_head, m, cap.dense_particles, e.profile.speed * .55f, .0085f, 1.2f);
                r.dense_high = r.dense_head + m >= cap.dense_particles ? cap.dense_particles : std::max(r.dense_high, r.dense_head + m);
                r.dense_head = (r.dense_head + m) % cap.dense_particles;
                r.dense_until = now + 2.0;
            }
        } else {
            uint32_t s = seed | 1;
            const uint32_t n = std::min<uint32_t>(kFineCpu / 4, (uint32_t)(260.f * sev));
            for (uint32_t i = 0; i < n; ++i) {
                const V3 d = normalize(dir + V3{unit(s) - .5f, unit(s) - .5f, unit(s) - .5f} * (.3f + 1.6f * spread));
                const float v = e.profile.speed * (.3f + 1.2f * unit(s));
                r.fine_cpu[(r.fine_head + i) % kFineCpu] = {{e.pos.x, e.pos.y, e.pos.z}, .0011f * (.6f + unit(s)), {d.x * v, d.y * v, d.z * v}, .35f + .5f * unit(s)};
            }
            r.fine_head = (r.fine_head + n) % kFineCpu;
            r.fine_until = now + 1.2;
        }
    }
    if (!r.flecks.empty()) {                 /* what flying and landing pieces throw off */
        std::vector<FineParticle> &b = r.fleck_gpu;
        b.clear();
        for (const Fleck &q : r.flecks) b.push_back({{q.p.x, q.p.y, q.p.z}, q.r, {q.v.x, q.v.y, q.v.z}, q.life});
        r.flecks.clear();
        if (r.compute) {
            g.Barrier(0x200);       /* shader writes before the buffer update */
            g.BindBuffer(SSBO, r.fine);
            append_particles(r.fine_head, r.fine_high, cap.fine_drops, b.size(), [&](uint32_t at, size_t from, uint32_t n) {
                g.BufferSubData(SSBO, (ptrdiff_t)(at * sizeof(FineParticle)), (ptrdiff_t)(n * sizeof(FineParticle)), b.data() + from);
            });
            g.BindBuffer(SSBO, 0);
        } else for (const FineParticle &q : b) { r.fine_cpu[r.fine_head] = q; r.fine_head = (r.fine_head + 1) % kFineCpu; }
        r.fine_until = std::max(r.fine_until, now + 1.0);
    }
    if (!step) {
        /* A new event can arrive on the same game tick. Make it visible
         * to the vertex fetch even though there is no integration pass. */
        if (r.compute && !r.events.empty()) {
            g.Barrier(0x2000 | 1);
            g.BindBufferBase(SSBO, 0, 0);
        }
        return;
    }
    const float dt = 1.f / 240.f;
    if (r.compute) {
        if (now < r.fine_until && r.fine_high) {
            g.UseProgram(r.c_step);
            g.BindBufferBase(SSBO, 0, r.fine); g.BindBufferBase(SSBO, 1, r.planes);
            g.Uniform1f(loc(r, r.c_step, "u_dt"), dt); g.Uniform1i(loc(r, r.c_step, "u_planes"), r.plane_count); g.Uniform1ui(loc(r, r.c_step, "u_n"), r.fine_high); g.Uniform1f(loc(r, r.c_step, "u_drag"), 1.4f);
            /* Fine drops read only their own state and static planes. Keep all eight substeps local. */
            g.Barrier(0x2000); g.DispatchCompute((r.fine_high + 127) / 128, 1, 1); ++r.rep.dispatches;
        } else r.fine_high = r.fine_head = 0;
        if (now < r.dense_until && r.dense_high) {
            g.UseProgram(r.c_pbf);
            g.BindBufferBase(SSBO, 0, r.dense); g.BindBufferBase(SSBO, 1, r.planes); g.BindBufferBase(SSBO, 2, r.dense_q); g.BindBufferBase(SSBO, 3, r.dense_l);
            g.Uniform1f(loc(r, r.c_pbf, "u_dt"), dt * 2); g.Uniform1i(loc(r, r.c_pbf, "u_planes"), r.plane_count); g.Uniform1ui(loc(r, r.c_pbf, "u_n"), r.dense_high);
            const GLint pass = loc(r, r.c_pbf, "u_pass");
            for (int i = 0; i < 4; ++i) for (const int k : {0, 4, 1, 2, 1, 2, 3}) {
                if (k == 4 && (i & 1)) continue;             /* a list lasts two steps */
                g.Uniform1i(pass, k); g.Barrier(0x2000); g.DispatchCompute((r.dense_high + 63) / 64, 1, 1); ++r.rep.dispatches;
            }
        } else r.dense_high = r.dense_head = 0;
        g.Barrier(0x2000 | 1);               /* storage and vertex attributes */
        for (GLuint i = 0; i < 4; ++i) g.BindBufferBase(SSBO, i, 0);
    } else for (FineParticle &p : r.fine_cpu) {
        if (p.life <= 0) continue;
        for (int i = 0; i < 4; ++i) { p.v[1] -= 9.81f * dt * 2; for (int k = 0; k < 3; ++k) { p.v[k] *= .985f; p.p[k] += p.v[k] * dt * 2; } }
        p.life = p.p[1] < .003f && p.v[1] < 0 ? 0 : p.life - kTickSec;
    }
}

/* TK_GORE_LAPS=1, test runs only: what every step inside a stage takes on the card. Read four pictures later, so the card is not kept waiting. */
struct Laps { GLuint q[24] = {}; const char *name[24] = {}; int n = 0; };
void lap(Renderer &r, const char *name) {
    static const bool on = [] { const char *e = std::getenv("TK_GORE_LAPS"); return e && *e == '1'; }();
    if (!on) return;
    static Laps ring[4];
    static int at = 0;
    Gl &g = r.gl;
    Laps &l = ring[at];
    if (!l.q[0]) g.GenQueries(24, l.q);
    if (l.n < 24) { l.name[l.n] = name; g.QueryCounter(l.q[l.n++], 0x8E28); }
    if (name) return;
    Laps &old = ring[at = (at + 1) & 3];
    if (!old.n) return;
    uint64_t t[24] = {};
    for (int i = 0; i < old.n; ++i) g.GetQueryObjectui64v(old.q[i], 0x8866, &t[i]);
    std::fprintf(stdout, "thrillkill gore laps:");
    for (int i = 0; i + 1 < old.n; ++i) std::fprintf(stdout, " %s=%.4f", old.name[i], (double)(t[i + 1] - t[i]) * 1e-6);
    std::fputc('\n', stdout);
    old.n = 0;
}

/* Eight stamps a frame: the start and the end of each stage. Never waits. */
void stamp(Renderer &r, int stage, int32_t tick = 0) {
    Gl &g = r.gl;
    const int k = r.query_at;
    if (stage == 0) {
        r.query_on = r.rep.frames % 16 == 0;      /* reading them is a question the driver's own thread has to answer: seldom */
        if (r.query_on && r.query_live[k]) {
            uint64_t t[8] = {};
            GLint ok = 1;
            g.GetQueryObjectiv(r.query[k][7], 0x8867, &ok);
            if (!ok) { r.query_on = false; return; }
            for (int i = 0; i < 8; ++i) g.GetQueryObjectui64v(r.query[k][i], 0x8866, &t[i]);
            for (int i = 0; i < 7; ++i) r.rep.gpu_stage[i] = t[i + 1] > t[i] ? (float)(t[i + 1] - t[i]) * 1e-6f : 0;
            const float ms = t[7] > t[0] ? (float)(t[7] - t[0]) * 1e-6f : 0;
            r.rep.gpu_ms += (ms - r.rep.gpu_ms) * .15f;
            r.rep.gpu_last = ms; r.rep.gpu_tick = r.query_tick[k]; ++r.rep.gpu_samples;
            r.query_live[k] = false;
        }
        r.query_tick[k] = tick;
    }
    if (!r.query_on) return;
    g.QueryCounter(r.query[k][stage], 0x8E28);
    if (stage != 7) return;
    r.query_live[k] = true; r.query_at = (k + 1) & 3; r.query_on = false;
}

/* One picture: where it is seen from and what lights it. */
struct Scene {
    Scene(const PsxTitleGoreDraw &d_, const Frame &f_) : d(d_), f(f_) {}
    const PsxTitleGoreDraw &d; const Frame &f;
    float alpha = 0, vp[16] = {}, view[9] = {}, scale[2] = {1, 1}, jit[2] = {};     /* jit: see tklight::next_shift */
    V3 eye;
    GLuint depth = 0;
    bool half = false, traced = false;
    int lamps = 0;
    uint64_t id = 0;                      /* this eye and these lamps: new when any of it changes */
    float lp[32] = {}, lc[32] = {}, ld[32] = {}, lx[16] = {}, amb[3] = {};
};
void light_up(Scene &s, double seconds) {
    const tklight::Rig &rig = tklight::rig_for(s.f.arena ? s.f.arena->stage : 0);
    V3 mid{0, 0, 0}; int n = 0;
    for (const FighterView &w : s.f.fighter) if (w.live && w.mesh) { mid = mid + w.pose[0].t; ++n; }
    mid = n ? mid * (1.f / (float)n) : V3{0, 1, 0};
    std::vector<std::pair<float, int>> order;
    for (int i = 0; i < rig.count; ++i) { const tklight::Light &l = rig.lights[i]; const V3 v = l.pos - mid; order.push_back({-l.power * (l.rgb[0] + l.rgb[1] + l.rgb[2]) / (dot(v, v) + .5f), i}); }
    std::sort(order.begin(), order.end());
    for (const auto &[weight, i] : order) {
        if (s.lamps == 8) break;
        const tklight::Light &l = rig.lights[i];
        const float k = l.power * tklight::flicker(l, i, seconds, false);
        float *p = s.lp + s.lamps * 4, *c = s.lc + s.lamps * 4, *v = s.ld + s.lamps * 4;
        p[0] = l.pos.x; p[1] = l.pos.y; p[2] = l.pos.z; p[3] = l.radius;
        for (int q = 0; q < 3; ++q) c[q] = l.rgb[q] * k;
        const V3 to = normalize(l.dir, V3{0, -1, 0}); c[3] = l.range; v[0] = to.x; v[1] = to.y; v[2] = to.z; s.lx[s.lamps * 2] = l.outer; s.lx[s.lamps * 2 + 1] = std::max(l.inner, l.outer + 1e-3f);
        ++s.lamps;
    }
    for (int q = 0; q < 3; ++q) s.amb[q] = std::max(1e-4f, rig.ambient[q]);
}
/* Uniforms a program does not have are at -1, which GL ignores. */
void use(Renderer &r, const Scene &s, GLuint p) {
    Gl &g = r.gl;
    g.UseProgram(p);
    bind(r, p, "u_depth", 0, TEX2D, s.depth); bind(r, p, "u_scene", 1, TEX2D, s.d.scene_tex); bind(r, p, "u_show", 2, TEX2D, r.show.tex);
    if (r.ulocs[p].scene == s.id) return;
    r.ulocs[p].scene = s.id;
    g.UniformMatrix4fv(loc(r, p, "u_vp"), 1, 0, s.vp); g.UniformMatrix4fv(loc(r, p, "u_last"), 1, 0, r.vp_known ? r.vp_last : s.vp); g.UniformMatrix3fv(loc(r, p, "u_view"), 1, 0, s.view);
    g.Uniform2f(loc(r, p, "u_org"), s.jit[0] * (float)s.d.w, s.jit[1] * (float)s.d.h); g.Uniform2f(loc(r, p, "u_jit"), s.jit[0], s.jit[1]); g.Uniform2f(loc(r, p, "u_px"), (float)s.d.w, (float)s.d.h); g.Uniform2f(loc(r, p, "u_scale"), s.scale[0], s.scale[1]);
    g.Uniform3f(loc(r, p, "u_set_lo"), r.set_lo[0] - .10f, r.set_lo[1] - .03f, r.set_lo[2] - .10f); g.Uniform3f(loc(r, p, "u_set_hi"), r.set_hi[0] + .10f, r.set_hi[1] + 9.f, r.set_hi[2] + .10f);
    g.Uniform3f(loc(r, p, "u_eye"), s.eye.x, s.eye.y, s.eye.z); g.Uniform3f(loc(r, p, "u_amb"), s.amb[0], s.amb[1], s.amb[2]); g.Uniform1i(loc(r, p, "u_ln"), s.lamps);
    g.Uniform4fv(loc(r, p, "u_lp"), 8, s.lp); g.Uniform4fv(loc(r, p, "u_lc"), 8, s.lc); g.Uniform4fv(loc(r, p, "u_ld"), 8, s.ld); g.Uniform2fv(loc(r, p, "u_lx"), 8, s.lx);
    g.Uniform1f(loc(r, p, "u_pass"), s.traced ? 1.f : 0.f); g.Uniform1f(loc(r, p, "u_pack"), r.pack_ready ? 1.f : 0.f); g.Uniform4fv(loc(r, p, "u_tile"), kTiles, r.tiles);
}
void full(Renderer &r) { r.gl.BindVertexArray(r.vao_none); r.gl.DrawArrays(4, 0, 3); r.gl.BindVertexArray(r.vao); ++r.rep.draws; }

void skin_draw(Renderer &r, const Scene &c, GLuint p, int s) {
    Gl &g = r.gl;
    const FighterView &v = c.f.fighter[s];
    float m[kParts * 12] = {}, lo[kParts * 4] = {}, hi[kParts * 4] = {};
    for (int q = 0; q < v.mesh->parts; ++q) {
        for (int k = 0; k < 3; ++k) {
            for (int j = 0; j < 3; ++j) m[(q * 3 + k) * 4 + j] = v.pose[q].r[k * 3 + j];
            m[(q * 3 + k) * 4 + 3] = k == 0 ? v.pose[q].t.x : k == 1 ? v.pose[q].t.y : v.pose[q].t.z;
        }
        const PartShape &z = v.mesh->shape[q];
        lo[q * 4] = z.lo.x; lo[q * 4 + 1] = z.lo.y; lo[q * 4 + 2] = z.lo.z; lo[q * 4 + 3] = (float)z.mat;
        hi[q * 4] = z.hi.x; hi[q * 4 + 1] = z.hi.y; hi[q * 4 + 2] = z.hi.z; hi[q * 4 + 3] = v.coat[q];
    }
    g.Uniform4fv(loc(r, p, "u_r"), kParts * 3, m); g.Uniform4fv(loc(r, p, "u_lo"), kParts, lo); g.Uniform4fv(loc(r, p, "u_hi"), kParts, hi);
    g.Uniform1ui(loc(r, p, "u_hidden"), v.hidden); g.Uniform1f(loc(r, p, "u_layer"), (float)s); g.Uniform1f(loc(r, p, "u_size"), (float)Capacity().coat_atlas);
    g.BindBuffer(VBUF, r.vbo_skin[s]);
    float bend[26 * 4] = {};
    if (v.bent) for (int k = 0; k < 26; ++k) { bend[k * 4] = v.bend[k].x; bend[k * 4 + 1] = v.bend[k].y; bend[k * 4 + 2] = v.bend[k].z; bend[k * 4 + 3] = 1; }
    g.Uniform4fv(loc(r, p, "u_bend"), 26, bend);
    const int st = sizeof(SkinVert);
    attrib(g, 0, 3, st, 0, 0); attrib(g, 1, 3, st, 12, 0); attrib(g, 2, 1, st, 24, 0); attrib(g, 3, 1, st, 28, 0);
    g.DrawArrays(4, 0, r.skin_verts[s]);
    ++r.rep.draws;
}
void arena_draw(Renderer &r, const Frame &f, GLuint p, GLuint vbo, int verts) {
    Gl &g = r.gl;
    g.Uniform1ui(loc(r, p, "u_gone[0]"), (GLuint)f.arena_hidden); g.Uniform1ui(loc(r, p, "u_gone[1]"), (GLuint)(f.arena_hidden >> 32));
    g.BindBuffer(VBUF, vbo);
    const int st = sizeof(ArenaVert);
    attrib(g, 0, 3, st, 0, 0); attrib(g, 1, 3, st, 12, 0); attrib(g, 2, 2, st, 24, 0); attrib(g, 3, 2, st, 32, 0); attrib(g, 4, 1, st, 40, 0); attrib(g, 5, 1, st, 44, 0); attrib(g, 6, 1, st, 48, 0);
    g.DrawArrays(4, 0, verts);
    ++r.rep.draws;
}
/* The newest openings of one fighter, sorted by part. */
bool openings(Renderer &r, const Scene &c, GLuint p, int s) {
    constexpr int kMost = 48;
    std::vector<const Wound *> pick;
    const std::vector<Wound> &all = r.guts.wounds();
    for (size_t i = all.size(); i-- > 0 && (int)pick.size() < kMost;) if (all[i].at.slot == s && all[i].generation == c.f.fighter[s].generation) pick.push_back(&all[i]);
    std::stable_sort(pick.begin(), pick.end(), [](const Wound *a, const Wound *b) { return a->at.part < b->at.part; });
    float v[kMost * 12] = {}; GLint of[kParts * 2] = {};
    for (size_t i = 0; i < pick.size(); ++i) {
        const Paint &q = pick[i]->at;
        const V3 n = normalize(q.n, {0, 0, 1}), x = normalize(q.dir - n * dot(n, q.dir), normalize(cross(n, V3{.31f, .77f, .55f})));
        const float one[12] = {q.p.x, q.p.y, q.p.z, q.radius, x.x, x.y, x.z, std::max(1.f, q.stretch), n.x, n.y, n.z, (float)(q.seed % 61u) + clampf(q.ml, 0, 1) * .98f};
        std::copy(one, one + 12, v + i * 12);
        if (q.part >= 0 && q.part < kParts) { if (!of[q.part * 2 + 1]) of[q.part * 2] = (GLint)i; ++of[q.part * 2 + 1]; }
    }
    r.gl.Uniform4fv(loc(r, p, "u_open"), kMost * 3, v); r.gl.Uniform2iv(loc(r, p, "u_of"), kParts, of);
    return !pick.empty();
}
/* The four sides of the picture and the lens: is anything of a ball inside? */
struct Sides {
    float n[5][4], len[5];
    explicit Sides(const float vp[16]) {
        for (int k = 0; k < 5; ++k) {
            for (int c = 0; c < 4; ++c) n[k][c] = vp[c * 4 + 3] + (k == 4 ? 0.f : (k & 1 ? -1.f : 1.f) * vp[c * 4 + k / 2]);
            len[k] = std::sqrt(n[k][0] * n[k][0] + n[k][1] * n[k][1] + n[k][2] * n[k][2]);
        }
    }
    bool show(V3 p, float r) const {
        for (int k = 0; k < 5; ++k) if (n[k][0] * p.x + n[k][1] * p.y + n[k][2] * p.z + n[k][3] < -r * len[k]) return false;
        return true;
    }
};
/* Organs, bones, scraps and stumps, one call a kind and detail, then gut and sinew. Each piece has the corners its own size in the
 * picture asks for. By the nearest of its kind, hundreds of scraps were drawn with a thousand triangles each that no pixel could show. */
void pieces_draw(Renderer &r, const Scene &c) {
    Gl &g = r.gl;
    const GutsStream &q = r.stream;
    const Sides sides(c.vp);
    const auto pictures = [&](GLuint p) { bind(r, p, "u_col", 3, TEXARR, r.t_colour); bind(r, p, "u_det", 4, TEXARR, r.t_detail); };
    struct Batch { const PropMesh *mesh; int lod, first, count; };
    static thread_local std::vector<Batch> batches;
    bool some = false;
    if (r.pack_ready && !q.chunks.empty()) {
        static thread_local std::vector<const ChunkGpu *> of[3];
        std::vector<ChunkGpu> &out = r.seen_chunks;
        out.clear(); batches.clear();
        for (const ChunkBatch &b : q.batches) {
            const PropMesh &m = r.mesh[(size_t)b.prop];
            const float half = length(prop_info(b.prop).half);
            for (auto &l : of) l.clear();
            for (int i = b.first; i < b.first + b.count; ++i) {
                const ChunkGpu &k = q.chunks[(size_t)i];
                const V3 p{k.p[0], k.p[1], k.p[2]};
                const float size = half * k.scale;
                if (!sides.show(p, size * 1.3f + .01f)) continue;
                const float tall = size / std::max(.2f, length(p - c.eye)) * c.scale[1] * (float)c.d.h;      /* in pixels */
                of[tall > 170 ? 0 : tall > 55 ? 1 : 2].push_back(&k);
            }
            for (int l = 0; l < 3; ++l) if (!of[l].empty()) {
                batches.push_back({&m, l, (int)out.size(), (int)of[l].size()});
                for (const ChunkGpu *k : of[l]) out.push_back(*k);
            }
        }
        if (!out.empty()) {
            g.BindVertexArray(r.vao_prop);
            g.BindBuffer(VBUF, r.vbo_chunk);
            g.BufferData(VBUF, (ptrdiff_t)(out.size() * sizeof(ChunkGpu)), out.data(), 0x88E0);
            g.BindVertexArray(r.vao);
        }
        some = !out.empty();
    }
    int count = 0, brief = 0;
    r.seen_ropes.clear();
    for (int i = 0; i < q.rope_count; ++i) {
        const float *const v = q.ropes.data() + (size_t)i * kRopeTexels * 4;
        V3 lo{v[0], v[1], v[2]}, hi = lo;
        for (int k = 1; k < kRopeNodes; ++k) { const float *n = v + k * 12; lo = {std::min(lo.x, n[0]), std::min(lo.y, n[1]), std::min(lo.z, n[2])}; hi = {std::max(hi.x, n[0]), std::max(hi.y, n[1]), std::max(hi.z, n[2])}; }
        if (!sides.show((lo + hi) * .5f, length(hi - lo) * .55f + .08f)) continue;
        r.seen_ropes.insert(r.seen_ropes.end(), v, v + kRopeTexels * 4);
        ++count; brief += i < q.rope_short;
    }
    if (count) {
        g.ActiveTexture(0x84C0); g.BindTexture(TEX2D, r.t_nodes);
        g.PixelStorei(0x0CF5, 4);
        g.TexSubImage2D(TEX2D, 0, 0, 0, kRopeTexels, count, RGBA, F32, r.seen_ropes.data());
    }
    if (!some && !count) return;
    const auto props = [&](GLuint p, bool paint) {
        use(r, c, p);
        if (paint) pictures(p);
        g.BindVertexArray(r.vao_prop);
        g.BindBuffer(VBUF, r.vbo_chunk);
        const auto from = [&](size_t first) { for (GLuint k = 0; k < 6; ++k) attrib(g, 4 + k, 4, sizeof(ChunkGpu), first * sizeof(ChunkGpu) + k * 16u, 1); };
        if (g.DrawElementsFrom) from(0);
        float layer = -1;
        for (const Batch &b : batches) {
            if (paint && layer != (float)b.mesh->layer) g.Uniform1f(loc(r, p, "u_layer"), layer = (float)b.mesh->layer);
            const void *const at = (const void *)(size_t)(b.mesh->first[b.lod] * 2u);
            if (g.DrawElementsFrom) g.DrawElementsFrom(4, (GLsizei)b.mesh->count[b.lod], 0x1403, at, b.count, b.mesh->base, (GLuint)b.first);
            else { from((size_t)b.first); g.DrawElementsInstancedBaseVertex(4, (GLsizei)b.mesh->count[b.lod], 0x1403, at, b.count, b.mesh->base); }
            ++r.rep.draws;
        }
    };
    const auto ropes = [&](GLuint p, bool paint) {
        use(r, c, p);
        if (paint) pictures(p);
        bind(r, p, "u_nodes", 5, TEX2D, r.t_nodes);
        g.BindVertexArray(r.vao_none);
        for (int long_ = 0; long_ < 2; ++long_) {
            const int n = long_ ? count - brief : brief;
            if (!n) continue;
            g.Uniform1i(loc(r, p, "u_first"), long_ ? brief : 0);
            r.cord.draw(g, ((long_ ? kRopeNodes : kShortRope) - 1) * 4, n);
            ++r.rep.draws;
        }
    };
    /* They lie in heaps, and flesh is dear to paint: first only how near each spot is, then the paint of what is nearest. */
    lap(r, "heap");
    g.ColorMask(0, 0, 0, 0);
    if (some) props(r.p_prop_z, false);
    if (count) ropes(r.p_rope_z, false);
    g.ColorMask(1, 1, 1, 1); g.DepthMask(0); g.DepthFunc(0x0202);
    lap(r, "pieces");
    if (some) props(r.p_prop, true);
    lap(r, "ropes");
    if (count) ropes(r.p_rope, true);
    g.DepthMask(1); g.DepthFunc(0x0201);
    g.BindVertexArray(r.vao);
}
/* Bursts: the sheet, then the beads it turns into. */
void bursts_draw(Renderer &r, const Scene &c, double time) {
    Gl &g = r.gl;
    static const float cells[7][3] = {{9, 4, 1}, {11, 4, 0}, {8, 5, 1}, {10, 4, 0}, {13, 4, 1}, {15, 4, 1}, {3, 20, 1}};
    g.BindVertexArray(r.vao_none);
    for (const GLuint p : {r.p_sheet, r.p_bead}) {
        use(r, c, p);
        g.Uniform1f(loc(r, p, "u_near"), r.layers.near_);
        for (const Splash &q : r.splashes) {
            const float age = (float)(time - q.born);
            if (age <= 0 || age > q.life + q.run) continue;
            const int k = std::max(0, std::min(6, q.shape));
            /* After the last delayed launch the entire sheet is discarded in k_sheet_fs.
             * Its separate bead draw still lives to the end of the splash. */
            const float delay = k == 6 ? q.run : k == 3 ? .045f : 0.f;
            if (p == r.p_sheet && age > delay + (q.kill ? (k == 6 ? .62f : .48f) : .70f)) continue;
            g.Uniform4f(loc(r, p, "u_so"), q.o.x, q.o.y, q.o.z, age); g.Uniform4f(loc(r, p, "u_sd"), q.d.x, q.d.y, q.d.z, q.spread);
            g.Uniform4f(loc(r, p, "u_sn"), q.n.x, q.n.y, q.n.z, q.lift); g.Uniform4f(loc(r, p, "u_sq"), q.speed, q.run, q.size, q.seed); g.Uniform1i(loc(r, p, "u_shape"), k); g.Uniform1f(loc(r, p, "u_kill"), q.kill ? 1.f : 0.f);
            if (p == r.p_sheet) {
                const Grid &grid = k == 6 ? r.jet : r.sheet;
                g.Uniform3f(loc(r, p, "u_cells"), cells[k][0], cells[k][1], cells[k][2]); g.Uniform2i(loc(r, p, "u_grid"), grid.nx, grid.ny);
                grid.draw(g, grid.ny, k == 6 ? 1 : 2);
            } else g.DrawArraysInstanced(5, 0, 4, q.beads);
            ++r.rep.draws;
        }
    }
    g.BindVertexArray(r.vao);
}

bool draw(Renderer &r, const PsxTitleGoreDraw &d, const Frame &f) {
    Gl &g = r.gl;
    Scene c(d, f);
    c.half = d.between >= 0 && !d.own_depth; c.traced = d.lit == 2; c.depth = d.depth_tex;
    const bool half = c.half;
    /* After an in-between picture its first frame can come once more: what moves stands where it was then. */
    const bool same_round = f.epoch == r.epoch && f.round == r.round;
    const bool late = same_round && f.flip < r.frame_flip && r.frame_flip - f.flip < 60;
    const bool fresh = !same_round || (!late && f.serial != r.frame_serial);
    if (fresh) { r.frame_serial = f.serial; r.frame_flip = f.flip; }
    const float alpha = c.alpha = d.between >= 0 ? d.between : late ? 0.f : 1.f;
    const int w = d.w, h = d.h;
    r.layers = GoreLayers{};
    const auto rgba8 = [&](Target &t, bool smooth) { return target(r, t, w, h, RGBA8, RGBA, U8, smooth, 4); };
    if (!target(r, r.surf_n, w, h, 0x805B, RGBA, 0x1403, false, 8) || !rgba8(r.surf_m, false) || !rgba8(r.flesh, false) || !target(r, r.solid, w, h, 0x822E, 0x1903, F32, false, 4) || !depth_target(r, r.zbuf, w, h) ||
        !target(r, r.zall, w, h, 0x822E, 0x1903, F32, false, 4) || !target(r, r.show, 3, 1, 0x881A, RGBA, F32, false, 8) || !target(r, r.fluid, w, h, 0x881A, RGBA, F32, true, 8) || !target(r, r.fluid_n, w, h, 0x822F, 0x8227, F32, true, 4) ||
        !target(r, r.mist, std::max(4, w / 3) * 4, std::max(4, h / 3) * 2, 0x822F, 0x8227, F32, true, 4) || (c.traced ? !target(r, r.moved, w, h, 0x881A, RGBA, F32, false, 8) : !rgba8(r.out, true) || !rgba8(r.mat, true) || !rgba8(r.base, true))) {
        fail(r, "Out of video memory. Using original effects.");
        return false;
    }
    clip_matrix(f, (float)d.width, 40.f, c.vp);
    c.scale[0] = f.h * 1.6f / ((float)d.width * .5f); c.scale[1] = f.h / 120.f;
    const float *V = f.view;                             /* metric, x right, y up, z away */
    const float vm[9] = {V[0] / 1.6f, -V[3], V[6], V[1] / 1.6f, -V[4], V[7], V[2] / 1.6f, -V[5], V[8]};
    std::copy(vm, vm + 9, c.view);
    for (int i = 0; i < 3; ++i) { const V3 row{V[i * 3], V[i * 3 + 1], V[i * 3 + 2]}; c.eye = c.eye - row * (f.view_t[i] / std::max(1e-6f, dot(row, row))); }
    light_up(c, d.now);
    c.id = ++r.scenes;

    /* The console's side never culls, writes depth and names its depth test before each use: what is left here is that, unasked. */
    g.BindVertexArray(r.vao);
    g.Disable(DEPTH); g.Disable(BLEND); g.Disable(0x0B44); g.ColorMask(1, 1, 1, 1);
    feed_pack(r);
    if (fresh) {
        const bool stepped = !same_round || f.tick != r.last_tick;
        r.last_tick = f.tick;
        upload(r, f);
        stamp(r, 1);
        live_take_events(f.flip, r.events);
        std::vector<Spurt> spurts;
        if (stepped || !r.events.empty()) {
            r.guts.tick(f, r.events);
            spurts = r.guts.take_spurts(); r.flecks = r.guts.take_flecks();
            r.stamps.clear();
            std::vector<Paint> marks = r.guts.take_marks();
            for (Paint &p : marks) { on_arena(r, f, p); p.tick = f.tick; }
            draw_stamps(r, r.atlas.fbo, r.atlas.w);
            start_runs(r, f, marks);
            crawl(r, f);
        }
        droplets(r, stepped, c.eye, spurts);
    } else stamp(r, 1);
    stamp(r, 2);

    const float zero[4] = {}, one4[4] = {1, 1, 1, 1};
    const auto drawn = [&](int s) { return f.fighter[s].live && f.fighter[s].mesh && r.skin_verts[s]; };
    g.Viewport(0, 0, w, h);
    {                                        /* the wall behind black texels; every surface of an in-between picture */
        if (!target(r, r.zown, w, h, 0x8230, 0x8227, F32, false, 8) || !target(r, r.zmix, w, h, 0x8230, 0x8227, F32, false, 8)) {
            fail(r, "Out of video memory. Using original effects.");
            return false;
        }
        lap(r, "own");
        const float far4[4] = {1e9f, 1e9f, 1e9f, 1e9f};
        g.BindFramebuffer(FBO, r.zown.fbo);
        g.ClearBufferfv(COLORBUF, 0, far4);
        g.Enable(BLEND); g.BlendEquation(0x8007); g.BlendFunc(1, 1);      /* MIN */
        if (f.arena && r.arena_verts) { use(r, c, r.p_za); arena_draw(r, f, r.p_za, r.vbo_arena, r.arena_verts); }
        if (half) for (int s = 0; s < kSlots; ++s) if (drawn(s)) { use(r, c, r.p_zs); skin_draw(r, c, r.p_zs, s); }
        g.Disable(BLEND); g.BlendEquation(0x8006);
        lap(r, "zfix");
        g.BindFramebuffer(FBO, r.zmix.fbo);
        g.UseProgram(r.p_zfix);
        bind(r, r.p_zfix, "u_own", 0, TEX2D, r.zown.tex); bind(r, r.p_zfix, "u_depth", 1, TEX2D, d.seen_tex ? d.seen_tex : d.depth_tex); bind(r, r.p_zfix, "u_mask", 2, TEX2D, d.mask_tex); bind(r, r.p_zfix, "u_scene", 3, TEX2D, d.scene_tex);
        g.Uniform1i(loc(r, r.p_zfix, "u_marks"), d.mask_tex && !d.seen_tex); g.Uniform1i(loc(r, r.p_zfix, "u_lava"), !d.seen_tex && f.arena && f.arena->stage == 14); g.Uniform1i(loc(r, r.p_zfix, "u_half"), half); g.Uniform1i(loc(r, r.p_zfix, "u_behind"), d.seen_tex != 0 && !c.traced);
        full(r);
        c.depth = r.zmix.tex;
        if (d.relit && d.mask_tex) {
            const GLenum two[2] = {COLOR0, COLOR0 + 1};
            g.BindFramebuffer(FBO, r.fill_fbo);
            g.FramebufferTexture2D(FBO, COLOR0, TEX2D, d.depth_tex, 0); g.FramebufferTexture2D(FBO, COLOR0 + 1, TEX2D, d.mask_tex, 0);
            g.DrawBuffers(2, two);
            if (g.CheckFramebufferStatus(FBO) == 0x8CD5) {
                g.UseProgram(r.p_fill);
                for (GLenum u = 1; u < 4; ++u) { g.ActiveTexture(0x84C0u + u); g.BindTexture(TEX2D, 0); }       /* not read while written */
                bind(r, r.p_fill, "u_own", 0, TEX2D, r.zmix.tex); bind(r, r.p_fill, "u_seen", 1, TEX2D, d.seen_tex); g.Uniform1i(loc(r, r.p_fill, "u_half"), half); g.Uniform1i(loc(r, r.p_fill, "u_behind"), d.seen_tex != 0);
                full(r);
            }
            g.FramebufferTexture2D(FBO, COLOR0 + 1, TEX2D, 0, 0);
            attach(r, r.out, {}, nullptr);
            g.ClearBufferfv(COLORBUF, 0, std::array<float, 4>{}.data());
            g.UseProgram(r.p_tint);
            bind(r, r.p_tint, "u_own", 0, TEX2D, r.zmix.tex); bind(r, r.p_tint, "u_scene", 1, TEX2D, d.scene_tex);
            full(r);
            g.UseProgram(r.p_over);
            g.ActiveTexture(0x84C1); g.BindTexture(TEX2D, 0);
            bind(r, r.p_over, "u_s", 0, TEX2D, r.out.tex);
            g.BindFramebuffer(FBO, r.fill_fbo);
            g.FramebufferTexture2D(FBO, COLOR0, TEX2D, d.scene_tex, 0);
            g.DrawBuffers(1, two);
            if (g.CheckFramebufferStatus(FBO) == 0x8CD5) full(r);
            g.FramebufferTexture2D(FBO, COLOR0, TEX2D, 0, 0);
            d.bind_window();
            g.Viewport(d.x, d.y, w, h);
            full(r);
            g.Viewport(0, 0, w, h);
        }
    }
    {
        float at[160] = {}; int n = 0;       /* where limbs of the fighters should be seen */
        for (int s = 0; s < kSlots; ++s) if (drawn(s)) for (int q = 0; q < f.fighter[s].mesh->parts && n < 40; ++q) {
            const PartShape &z = f.fighter[s].mesh->shape[q];
            if (!z.valid || ((f.fighter[s].hidden >> q) & 1u)) continue;
            const Pose &o = f.fighter[s].pose[q]; const V3 m = (z.lo + z.hi) * .5f;
            const V3 p{o.r[0] * m.x + o.r[1] * m.y + o.r[2] * m.z + o.t.x, o.r[3] * m.x + o.r[4] * m.y + o.r[5] * m.z + o.t.y, o.r[6] * m.x + o.r[7] * m.y + o.r[8] * m.z + o.t.z};
            float v[2] = {}, depth = 0;
            if (!project(f, (float)d.width, p, v, &depth) || depth < .1f) continue;
            at[n * 4] = v[0] * .5f + .5f; at[n * 4 + 1] = v[1] * .5f + .5f; at[n * 4 + 2] = depth; ++n;
        }
        float ground[160] = {}; int m = 0;   /* and the floor round them: dusk() */
        V3 mid; int live = 0;
        for (int s = 0; s < kSlots; ++s) if (drawn(s)) { mid = mid + f.fighter[s].pose[0].t; ++live; }
        for (int k = 0; live && k < 40; ++k) {
            const float turn_ = (float)k * 2.39996f, far_ = 2.2f * std::sqrt(((float)k + .5f) / 40.f);
            const V3 p{mid.x / (float)live + std::cos(turn_) * far_, 0, mid.z / (float)live + std::sin(turn_) * far_};
            float v[2] = {}, depth = 0;
            if (!project(f, (float)d.width, p, v, &depth) || depth < .1f) continue;
            ground[m * 4] = v[0] * .5f + .5f; ground[m * 4 + 1] = v[1] * .5f + .5f; ground[m * 4 + 2] = depth; ++m;
        }
        g.BindFramebuffer(FBO, r.show.fbo); g.Viewport(0, 0, 3, 1); g.UseProgram(r.p_show);
        g.Uniform4fv(loc(r, r.p_show, "u_ground"), 40, ground); g.Uniform1i(loc(r, r.p_show, "u_m"), m);
        bind(r, r.p_show, "u_scene", 1, TEX2D, d.scene_tex); bind(r, r.p_show, "u_depth", 0, TEX2D, c.depth);
        g.Uniform4fv(loc(r, r.p_show, "u_at"), 40, at); g.Uniform1i(loc(r, r.p_show, "u_n"), n); g.Uniform1f(loc(r, r.p_show, "u_left"), tk_frame_shown(d.tag, d.between));
        full(r); g.Viewport(0, 0, w, h);
    }

    lap(r, "clear");
    /* wet surfaces, openings and pieces, all attachments of one framebuffer */
    guts_streams(r.guts, f, alpha, r.stream);
    guts_clear_lens(r.stream, c.eye);
    r.rep.models = r.pack_ready; r.rep.pieces = (uint32_t)r.stream.chunks.size(); r.rep.ropes = (uint32_t)r.stream.rope_count; r.rep.stumps = (uint32_t)r.guts.stumps().size(); r.rep.wounds = (uint32_t)r.guts.wounds().size();
    /* The traced picture samples another spot of the pixel each time and puts them together: what it gets from here takes the same shift.
     * The console's own depth has none, so the shaders look it up where the pixel would be without. */
    float still[16];
    std::copy(c.vp, c.vp + 16, still);
    if (c.traced) { tklight::next_shift(c.jit); for (int i = 0; i < 4; ++i) for (int k = 0; k < 2; ++k) c.vp[i * 4 + k] += 2 * c.jit[k] * still[i * 4 + 3]; c.id = ++r.scenes; }
    const bool torn = !r.guts.wounds().empty(), solids = (r.pack_ready && !r.stream.chunks.empty()) || r.stream.rope_count;
    attach(r, r.surf_n, {&r.surf_m, &r.flesh, &r.solid, c.traced ? &r.moved : nullptr}, &r.zbuf);
    for (int i = 0; i < (c.traced ? 5 : 4); ++i) g.ClearBufferfv(COLORBUF, i, zero);
    const bool marked = r.marks > 0 || r.guts.any();
    bool burning = false;
    for (int s = 0; s < kSlots; ++s) if (drawn(s) && f.fighter[s].burn > 0) {
        const FighterView &v = f.fighter[s];
        V3 mid{0, 0, 0}; int n = 0;
        for (int q = 0; q < v.mesh->parts; ++q) if (v.mesh->shape[q].valid && !((v.hidden >> q) & 1u)) { mid = mid + v.pose[q].t; ++n; }
        if (n) { mid = mid * (1.f / (float)n); burning = true; r.layers.fire[0] = mid.x; r.layers.fire[1] = mid.y; r.layers.fire[2] = mid.z; r.layers.fire[3] = v.burn; }
    }
    if (marked && f.arena && r.arena_verts) {
        where_send(r);
        lap(r, "arena");
        use(r, c, r.p_arena);
        bind(r, r.p_arena, "u_where", 5, TEX2D, r.t_where); bind(r, r.p_arena, "u_atlas", 3, TEX2D, r.atlas.tex); bind(r, r.p_arena, "u_film", 4, TEX2D, r.film.tex);
        g.Uniform1f(loc(r, r.p_arena, "u_flow_time"), ((float)f.tick - 1.f + alpha) * kTickSec);
        g.Uniform1f(loc(r, r.p_arena, "u_size"), (float)Capacity().arena_atlas); g.Uniform1f(loc(r, r.p_arena, "u_perm"), std::max(1.f, r.arena->atlas_scale));
        arena_draw(r, f, r.p_arena, r.vbo_arena, r.arena_verts);
    }
    /* The scene depth admits a margin for the console's projection. Inside that
     * margin only the nearest skin owns a pixel, even when it is clean. */
    const bool skins = marked || torn || burning;
    lap(r, "skin");
    if (skins || solids) {
        g.DepthMask(1); g.DepthFunc(0x0201); g.Enable(DEPTH);
        g.ClearBufferfv(0x1801, 0, one4);
    }
    if (skins) for (int s = 0; s < kSlots; ++s) {
        if (!drawn(s)) continue;
        const GLuint p = r.p_skin;
        use(r, c, p);
        bind(r, p, "u_coat", 3, TEXARR, r.coat); bind(r, p, "u_col", 4, TEXARR, r.t_colour); bind(r, p, "u_det", 5, TEXARR, r.t_detail);
        (void)openings(r, c, p, s);
        g.Uniform2f(loc(r, p, "u_bath"), f.fighter[s].bath, f.fighter[s].bath_wet);
        g.Uniform1f(loc(r, p, "u_burn"), f.fighter[s].burn); g.Uniform1f(loc(r, p, "u_clock"), (float)f.tick / (float)kMomentTicks - (float)((r.block - 1) * kMomentSpan)); g.Uniform1f(loc(r, p, "u_now"), (float)std::fmod(d.now, 1024.0));
        skin_draw(r, c, p, s);
    }
    if (solids) {
        if (skins) g.ClearBufferfv(0x1801, 0, one4);     /* pieces have their own depth test */
        lap(r, "sort");
        pieces_draw(r, c);
        lap(r, "zall");
    }
    if (skins || solids) {
        g.Disable(DEPTH); g.DepthFunc(0x0203);
    }
    if (solids) {
        attach(r, r.zall, {}, nullptr);
        g.UseProgram(r.p_zall);
        bind(r, r.p_zall, "u_solid", 3, TEX2D, r.solid.tex); bind(r, r.p_zall, "u_depth", 0, TEX2D, c.depth);
        full(r);
        c.depth = r.zall.tex;
    }
    for (int u = 5; u >= 3; --u) { g.ActiveTexture(0x84C0u + (GLenum)u); g.BindTexture(TEXARR, 0); }
    std::copy(still, still + 16, c.vp); c.jit[0] = c.jit[1] = 0; c.id = ++r.scenes;
    lap(r, "fluid");

    stamp(r, 3);
    /* liquid in flight */
    // These interpolate their own endpoints. Never duplicate the simulation
    // buffers in the blended camera and fighter view.
    if (r.p_liquid) build_liquid(*r.held, alpha, r.liquid); else r.liquid.clear();
    build_splats(*r.held, alpha, r.splats);
    const double time = r.clock - kTickSec * (1.0 - (double)alpha);
    r.layers.near_ = 4;
    if (!r.splashes.empty() || !r.splats.empty()) {
        const V3 p = !r.splashes.empty() ? r.splashes.back().o : V3{r.splats.back().p[0], r.splats.back().p[1], r.splats.back().p[2]};
        r.layers.near_ = clampf(V[6] * p.x + V[7] * p.y + V[8] * p.z + f.view_t[2], .3f, 30.f);
    }
    attach(r, r.fluid, {&r.fluid_n}, r.liquid.empty() ? nullptr : &r.zbuf);
    g.ClearBufferfv(COLORBUF, 0, zero); g.ClearBufferfv(COLORBUF, 1, zero);
    if (!r.liquid.empty()) {
        /* Resolve the nearest part of the moving surface before accumulating
         * the finer spray. Scene depth still clips the floor and fighters. */
        g.DepthMask(1); g.DepthFunc(0x0201); g.Enable(DEPTH);
        g.ClearBufferfv(0x1801, 0, one4);
        use(r, c, r.p_liquid);
        g.Uniform1f(loc(r, r.p_liquid, "u_near"), r.layers.near_);
        g.BindBuffer(VBUF, r.vbo_splat);
        g.BufferData(VBUF, (ptrdiff_t)(r.liquid.size() * sizeof(LiquidVertex)), r.liquid.data(), 0x88E0);
        attrib(g, 0, 3, sizeof(LiquidVertex), 0, 0);
        attrib(g, 1, 3, sizeof(LiquidVertex), offsetof(LiquidVertex, n), 0);
        g.DrawArrays(4, 0, (GLsizei)r.liquid.size());
        ++r.rep.draws;
        g.Disable(DEPTH); g.DepthFunc(0x0203);
        g.FramebufferTexture2D(FBO, 0x8D00, TEX2D, 0, 0);
    }
    use(r, c, r.p_fluid);
    g.Uniform1f(loc(r, r.p_fluid, "u_near"), r.layers.near_);
    g.Enable(BLEND); g.BlendEquation(0x8006); g.BlendFunc(1, 1);
    const auto splat = [&](GLuint buf, int n, float axis, float fine) {
        if (n <= 0) return;
        g.Uniform1f(loc(r, r.p_fluid, "u_axis"), axis); g.Uniform1f(loc(r, r.p_fluid, "u_fine"), fine);
        /* Cosmetic droplets hold only their newest spot: walk them back. */
        g.Uniform1f(loc(r, r.p_fluid, "u_back"), fine > 0 ? (1.f - alpha) * kTickSec : 0.f);
        g.BindBuffer(VBUF, buf);
        attrib(g, 0, 4, 32, 0, 1); attrib(g, 1, 4, 32, 16, 1);
        g.DrawArraysInstanced(5, 0, 4, n);
        ++r.rep.draws;
    };
    if (!r.splats.empty()) {
        g.BindBuffer(VBUF, r.vbo_splat);
        g.BufferData(VBUF, (ptrdiff_t)(r.splats.size() * sizeof(Splat)), r.splats.data(), 0x88E0);
        splat(r.vbo_splat, (int)r.splats.size(), 1, 0);
    }
    const bool cosmetic = r.clock < r.fine_until || r.clock < r.dense_until;
    if (r.compute) {
        if (r.clock < r.fine_until) splat(r.fine, (int)r.fine_high, 1.f / 300.f, 1);
        if (r.clock < r.dense_until) splat(r.dense, (int)r.dense_high, 0, 1);
    } else if (cosmetic) {
        g.BindBuffer(VBUF, r.vbo_splat);
        g.BufferData(VBUF, (ptrdiff_t)(r.fine_cpu.size() * sizeof(FineParticle)), r.fine_cpu.data(), 0x88E0);
        splat(r.vbo_splat, (int)kFineCpu, 1.f / 300.f, 1);
    }
    if (!r.splashes.empty()) bursts_draw(r, c, time);
    r.rep.drops_drawn = (uint32_t)r.splats.size();
    r.rep.fine_live = r.clock < r.fine_until ? (r.compute ? r.fine_high : kFineCpu) : 0;

    stamp(r, 4);
    lap(r, nullptr);
    /* mist */
    build_mist(f, alpha, r.mists);
    float z0 = 1e9f, z1 = 0;
    for (const MistSprite &m : r.mists) {
        float n[2], z = 0;
        (void)project(f, (float)d.width, {m.p[0], m.p[1], m.p[2]}, n, &z);
        z0 = std::min(z0, z - m.radius * 1.4f); z1 = std::max(z1, z + m.radius * 1.4f);
    }
    z0 = std::max(.1f, std::min(z0, 100.f)); z1 = std::max(z0 + .2f, z1);
    attach(r, r.mist, {}, nullptr);
    g.Viewport(0, 0, r.mist.w, r.mist.h);
    g.ClearBufferfv(COLORBUF, 0, zero);
    if (!r.mists.empty()) {
        use(r, c, r.p_mist);
        g.Uniform2f(loc(r, r.p_mist, "u_range"), z0, z1); g.Uniform1f(loc(r, r.p_mist, "u_time"), (float)f.tick / 30.f);
        g.BindBuffer(VBUF, r.vbo_mist);
        g.BufferData(VBUF, (ptrdiff_t)(r.mists.size() * sizeof(MistSprite)), r.mists.data(), 0x88E0);
        attrib(g, 0, 4, 24, 0, 1); attrib(g, 1, 2, 24, 16, 1);
        g.DrawArraysInstanced(4, 0, 48, (GLsizei)r.mists.size());
        ++r.rep.draws;
    }
    g.Disable(BLEND);
    g.Viewport(0, 0, w, h);
    stamp(r, 5);

    GoreLayers &o = r.layers;
    o.w = w; o.h = h; o.normal = r.surf_n.tex; o.surface = r.surf_m.tex; o.flesh = r.flesh.tex; o.solid = r.solid.tex; o.moved = r.moved.tex; o.fluid = r.fluid.tex; o.fluid_n = r.fluid_n.tex; o.mist = r.mist.tex;
    o.range[0] = z0; o.range[1] = z1; o.airborne = !r.liquid.empty() || !r.splats.empty() || cosmetic || !r.splashes.empty(); o.misty = !r.mists.empty(); o.pieces = solids || torn || burning;
    const float since = (float)(time - r.lens_from);
    const float lens = r.lens * (since <= 0 ? 0.f : clampf(since * 14.f, 0, 1) * clampf((3.4f - since) / 1.8f, 0, 1));
    o.lens[0] = lens; o.lens[1] = std::max(0.f, since); o.lens[2] = r.lens_seed; o.lens[3] = clampf(.30f + since * 3.f, 0, 1) * r.lens;
    o.guts = &r.guts; o.frame = &f; o.alpha = alpha; o.any = marked || torn || solids || burning || o.airborne || o.misty || lens > 0;
    std::copy(c.vp, c.vp + 16, r.vp_last); r.vp_known = true;
    if (!o.any || c.traced) return o.any;

    /* pieces and openings into the picture, then blood over all of it */
    GLuint under = d.scene_tex;
    if (o.pieces) {
        attach(r, r.base, {}, nullptr);
        use(r, c, r.p_base);
        bind(r, r.p_base, "u_flesh", 3, TEX2D, r.flesh.tex); bind(r, r.p_base, "u_solid", 4, TEX2D, r.solid.tex);
        bind(r, r.p_base, "u_m", 5, TEX2D, r.surf_m.tex); g.Uniform1f(loc(r, r.p_base, "u_now"), (float)std::fmod(d.now, 1024.0));
        g.Uniform1f(loc(r, r.p_base, "u_reach"), solids ? .13f : 0.f);
        full(r);
        under = r.base.tex;
    }
    const GLuint p = r.p_comp;
    attach(r, r.out, {&r.mat}, nullptr);
    use(r, c, p);
    bind(r, p, "u_scene", 1, TEX2D, under); bind(r, p, "u_n", 3, TEX2D, r.surf_n.tex); bind(r, p, "u_m", 4, TEX2D, r.surf_m.tex); bind(r, p, "u_fluid", 5, TEX2D, r.fluid.tex); bind(r, p, "u_fluidn", 6, TEX2D, r.fluid_n.tex); bind(r, p, "u_mist", 7, TEX2D, r.mist.tex); bind(r, p, "u_flesh", 8, TEX2D, r.flesh.tex);
    bind(r, p, "u_solid", 9, TEX2D, r.solid.tex);
    g.Uniform2f(loc(r, p, "u_range"), z0, z1); g.Uniform1f(loc(r, p, "u_near"), o.near_); g.Uniform4f(loc(r, p, "u_lens"), o.lens[0], o.lens[1], o.lens[2], o.lens[3]);
    g.Uniform4fv(loc(r, p, "u_fire"), 1, o.fire); g.Uniform1f(loc(r, p, "u_now"), (float)std::fmod(d.now, 1024.0));
    g.Uniform1f(loc(r, p, "u_lit"), d.lit ? 1.f : 0.f); g.Uniform1i(loc(r, p, "u_debug"), debug_view());
    full(r);
    attach(r, r.out, {}, nullptr);
    return true;
}

} // namespace
} // namespace tkgore

using namespace tkgore;

namespace tkgore { const GoreLayers *gore_layers() { Renderer &r = rr(); return r.state > 0 && r.layers.any ? &r.layers : nullptr; } }

extern "C" int psx_title_gore_wanted(void) { return live_wanted(); }
extern "C" void psx_title_gore_prepare(PsxTitleGoreProc proc) {
    Renderer &r = rr();
    if ((r.state == 0 || (r.state == 2 && !r.queue.items.empty())) && live_chosen()) (void)build(r, proc);
}
extern "C" unsigned psx_title_gore_material(void) { Renderer &r = rr(); return r.state > 0 && r.presented ? r.mat.tex : 0; }

extern "C" unsigned psx_title_gore_picture(void) { Renderer &r = rr(); return r.state > 0 && r.presented ? r.out.tex : 0; }
extern "C" void psx_title_gore_show(const PsxTitleGoreDraw *d) {     /* one opaque pass of the same size */
    Renderer &r = rr();
    Gl &g = r.gl;
    if (!psx_title_gore_picture()) return;
    d->bind_window();
    g.Viewport(d->x, d->y, d->w, d->h);
    g.BindVertexArray(r.vao_none);
    g.UseProgram(r.p_copy);
    bind(r, r.p_copy, "u_s", 0, TEX2D, r.out.tex);
    g.DrawArrays(4, 0, 3);
    g.BindVertexArray(0); g.UseProgram(0);
}

extern "C" int psx_title_gore_draw(const PsxTitleGoreDraw *d) {
    Renderer &r = rr();
    r.presented = false; r.layers.any = false;
    ++r.rep.frames;
    static int lost = 0;                     /* a new context, as after a driver reset */
    if (fault("lost") && r.marks > 2000 && ++lost == 60) { psx_title_gore_release(1); std::fprintf(stdout, "thrillkill gore: context lost (test)\n"); }
    if (!d || !init(r, d->proc)) { live_report(r.rep); return 0; }
    r.rep.ready = d->depth_tex != 0 && d->page >= 0 && !fault("page") && !fault("upload");
    std::snprintf(r.rep.reason, sizeof r.rep.reason, "%s", r.rep.ready ? "" : d->depth_tex && d->page < 0 ? "Waiting for a fight." : "Depth not available. Using original effects.");
    std::shared_ptr<const Frame> f;
    PsxTitleGoreDraw own = *d;
    uint32_t from = 0, to = 0;
    const Frame *shown = nullptr;
    if (r.rep.ready && d->between < 0) shown = (f = live_frame(d->tag)).get();
    else if (r.rep.ready && tk_frame_picture(&from, &to, &own.between) && (f = live_frame(to))) {
        const auto a = live_frame(from);
        if (a && between(*a, *f, own.between, r.mid)) shown = &r.mid;
        else { shown = f.get(); own.between = 1; }   /* cut: drops and mist must also use the new endpoint */
    }
    if (own.lit == 2) tklight::inner(own);
    d = &own;
    if (!f || d->w < 16 || d->h < 16) { live_report(r.rep); return 0; }
    const auto t0 = std::chrono::steady_clock::now();
    Gl &g = r.gl;
    const bool ask = r.rep.frames < 60 || r.rep.frames % 64 == 1;      /* for errors: often at first, then once a second */
    while (ask && g.GetError()) {}
    stamp(r, 0, f->tick);
    r.held = f;
    const bool any = draw(r, *d, *shown);
    r.presented = any && d->lit != 2;        /* else the traced picture puts it on screen */
    stamp(r, 6);
    r.tick_shown = f->tick;
    if (r.presented && !d->hold) psx_title_gore_show(d);
    stamp(r, 7);
    for (int u = 9; u >= 0; --u) { g.ActiveTexture(0x84C0u + (GLenum)u); g.BindTexture(TEX2D, 0); }
    g.BindBuffer(VBUF, 0); g.BindVertexArray(0); g.UseProgram(0);
    d->bind_window();
    if (const GLenum e = ask ? g.GetError() : 0) { char m[96]; std::snprintf(m, sizeof m, "OpenGL error %04X. Using original effects.", e); std::fprintf(stdout, "thrillkill gore: %s\n", m); fail(r, m); }
    r.rep.cpu_ms += (std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count() - r.rep.cpu_ms) * .1f;
    live_report(r.rep);
    return r.presented;
}

/* TK_GORE_SEQ=dir|first tick|count[|log], test runs only: every finished
 * picture and when it was made, the in-between ones too, which no other
 * capture sees. log = only the times. */
extern "C" void psx_title_picture_done(int x, int y, int w, int h, float between, double now) {
    static const std::string arg = [] { const char *e = std::getenv("TK_GORE_SEQ"); return std::string(e ? e : ""); }();
    if (arg.empty()) return;
    static int n = 0;
    static double start = now;
    Renderer &r = rr();
    const size_t a = arg.find('|'), b = arg.find('|', a + 1), c = b == std::string::npos ? b : arg.find('|', b + 1);
    if (b == std::string::npos || r.state != 1 || r.tick_shown < std::atoi(arg.c_str() + a + 1) || n >= std::atoi(arg.c_str() + b + 1)) return;
    uint32_t from = 0, to = 0;
    float t = -1;
    if (between >= 0) (void)tk_frame_picture(&from, &to, &t); else from = r.frame_flip;
    const std::string dir = arg.substr(0, a);
    if (FILE *o = std::fopen((dir + "/seq.txt").c_str(), n ? "a" : "w")) { std::fprintf(o, "%d %.3f tick %d %u %u %.3f %dx%d\n", n, (now - start) * 1000, r.tick_shown, from, to, t, w, h); std::fclose(o); }
    if (c == std::string::npos) {
        std::vector<unsigned char> px((size_t)w * (size_t)h * 4);
        r.gl.ReadPixels(x, y, w, h, RGBA, U8, px.data());
        char name[64];
        std::snprintf(name, sizeof name, "/%03d_t%d_%03d_%dx%d.rgba", n, r.tick_shown, t < 0 ? -1 : (int)(t * 100), w, h);
        if (FILE *o = std::fopen((dir + name).c_str(), "wb")) { std::fwrite(px.data(), 1, px.size(), o); std::fclose(o); }
    }
    ++n;
}

extern "C" void psx_title_gore_release(int lost) {
    Renderer &r = rr();
    if (r.state == 0) return;
    if (!lost && r.gl.GetQueryObjectui64v) {     /* also after a failure: what was made is still ours */
        Gl &g = r.gl;
        for (Target *t : {&r.atlas, &r.film, &r.surf_n, &r.surf_m, &r.fluid, &r.mist, &r.out, &r.mat, &r.zown, &r.zmix, &r.flesh, &r.solid, &r.moved, &r.zbuf, &r.zall, &r.show, &r.base, &r.fluid_n}) if (t->tex) { g.DeleteTextures(1, &t->tex); if (t->fbo) g.DeleteFramebuffers(1, &t->fbo); }
        for (const GLuint t : {r.t_colour, r.t_detail, r.t_nodes, r.t_where}) if (t) g.DeleteTextures(1, &t);
        g.DeleteVertexArrays(1, &r.vao_prop); g.DeleteVertexArrays(1, &r.vao_none);
        g.DeleteTextures(1, &r.coat); g.DeleteFramebuffers(1, &r.coat_fbo); g.DeleteFramebuffers(1, &r.fill_fbo); g.DeleteQueries(32, r.query[0]); g.DeleteVertexArrays(1, &r.vao);
        for (const GLuint b : {r.vbo_stamp, r.vbo_arena, r.vbo_splat, r.vbo_mist, r.fine, r.planes, r.dense, r.dense_q, r.dense_l, r.vbo_prop, r.ibo_prop, r.vbo_chunk, r.ibo_grid}) g.DeleteBuffers(1, &b);
        g.DeleteBuffers(kSlots, r.vbo_skin);
        g.DeleteBuffers(1, &r.film_pbo); g.DeleteBuffers(1, &r.where_pbo);
        for (const GLuint p : {r.p_stamp, r.p_arena, r.p_skin, r.p_liquid, r.p_fluid, r.p_mist, r.p_comp, r.p_copy, r.p_za, r.p_zs, r.p_zfix, r.p_fill, r.p_tint, r.p_over, r.p_later, r.p_prop_z, r.p_rope_z, r.p_prop, r.p_rope, r.p_sheet, r.p_bead, r.p_zall, r.p_show, r.p_base, r.c_emit, r.c_step, r.c_pbf}) if (p) g.DeleteProgram(p);
    }
    r = Renderer{};
    live_report(r.rep);
}
