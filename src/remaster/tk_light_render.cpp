/*
 * tk_light_render.cpp — GL owner of the path traced picture.
 *
 * The game's own picture supplies what is on screen; its models, read from
 * guest memory by tk_light_live.cpp, supply the room. Order: material buffer
 * (HD pictures, relief, normals, motion) -> paths at reduced size -> history
 * -> edge-aware smoothing -> lit air -> full size shading -> steady picture
 * -> glow -> film. Anything 2D passes through untouched.
 *
 * The size the paths work at follows the time the card has for a picture.
 *
 * Needs OpenGL 4.3. Older contexts keep the screen-space chain.
 */
#include "tk_frame_tag.h"
#include "tk_arena_atmosphere.h"
#include "tk_effects_live.h"
#include "tk_gore_frame.h"
#include "tk_layer_files.h"
#include "tk_light_edges.h"
#include "tk_light_maps.h"
#include "tk_light_render.h"
#include "tk_finisher_timing.h"
#include "tk_light_scene.h"
#include "tk_light_upscale.h"
#include "tk_shader_queue.h"
#include "tk_gore_guts.h"
#include "tk_gore_layers.h"
#include "../title/psx_title_lighting.h"

#include "gpu_hd_textures.h"
#include "presentation_gpu.h"
#include "psx_capture.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <mutex>
#include <string>
#include <unordered_map>

namespace tklight {
namespace {
#include "tk_light_shaders.inc"
#include "tk_light_effects_shaders.inc"
#include "tk_light_rite_shaders.inc"
using tkgore::dot; using tkgore::normalize;

using GLenum = unsigned; using GLuint = unsigned; using GLint = int; using GLsizei = int; using GLboolean = unsigned char;
#if defined(_WIN32)
#define GLA __stdcall
#else
#define GLA
#endif
#define GL_FUNCS(X) \
    X(void, GenTextures, (GLsizei, GLuint *)) X(void, DeleteTextures, (GLsizei, const GLuint *)) X(void, BindTexture, (GLenum, GLuint)) \
    X(void, ActiveTexture, (GLenum)) X(void, TexParameteri, (GLenum, GLenum, GLint)) X(void, TexParameterf, (GLenum, GLenum, float)) \
    X(void, TexStorage2D, (GLenum, GLsizei, GLenum, GLsizei, GLsizei)) X(void, TexStorage3D, (GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei)) \
    X(void, TexImage3D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) X(void, TexSubImage3D, (GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
    X(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *)) X(void, GenerateMipmap, (GLenum)) \
    X(void, PixelStorei, (GLenum, GLint)) X(void, BindImageTexture, (GLuint, GLuint, GLint, GLboolean, GLint, GLenum, GLenum)) \
    X(void, GenFramebuffers, (GLsizei, GLuint *)) X(void, DeleteFramebuffers, (GLsizei, const GLuint *)) X(void, BindFramebuffer, (GLenum, GLuint)) \
    X(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) X(void, FramebufferTextureLayer, (GLenum, GLenum, GLuint, GLint, GLint)) \
    X(GLenum, CheckFramebufferStatus, (GLenum)) X(void, DrawBuffers, (GLsizei, const GLenum *)) X(void, BlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLenum, GLenum)) \
    X(void, GenVertexArrays, (GLsizei, GLuint *)) X(void, DeleteVertexArrays, (GLsizei, const GLuint *)) X(void, BindVertexArray, (GLuint)) \
    X(void, GenBuffers, (GLsizei, GLuint *)) X(void, DeleteBuffers, (GLsizei, const GLuint *)) X(void, BindBuffer, (GLenum, GLuint)) X(void, BindBufferBase, (GLenum, GLuint, GLuint)) \
    X(void, BufferData, (GLenum, ptrdiff_t, const void *, GLenum)) X(void, BufferSubData, (GLenum, ptrdiff_t, ptrdiff_t, const void *)) X(void, GetBufferSubData, (GLenum, ptrdiff_t, ptrdiff_t, void *)) \
    X(void *, MapBufferRange, (GLenum, ptrdiff_t, ptrdiff_t, unsigned)) X(GLboolean, UnmapBuffer, (GLenum)) X(void, CopyBufferSubData, (GLenum, GLenum, ptrdiff_t, ptrdiff_t, ptrdiff_t)) \
    X(void *, FenceSync, (GLenum, unsigned)) X(GLenum, ClientWaitSync, (void *, unsigned, uint64_t)) X(void, DeleteSync, (void *)) \
    X(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) X(void, EnableVertexAttribArray, (GLuint)) X(void, DisableVertexAttribArray, (GLuint)) X(void, VertexAttribDivisor, (GLuint, GLuint)) \
    X(GLuint, CreateShader, (GLenum)) X(void, ShaderSource, (GLuint, GLsizei, const char *const *, const GLint *)) X(void, CompileShader, (GLuint)) \
    X(void, GetShaderiv, (GLuint, GLenum, GLint *)) X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei *, char *)) X(void, DeleteShader, (GLuint)) \
    X(GLuint, CreateProgram, (void)) X(void, AttachShader, (GLuint, GLuint)) X(void, LinkProgram, (GLuint)) X(void, GetProgramiv, (GLuint, GLenum, GLint *)) \
    X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei *, char *)) X(void, DeleteProgram, (GLuint)) X(void, UseProgram, (GLuint)) X(GLint, GetUniformLocation, (GLuint, const char *)) \
    X(void, Uniform1i, (GLint, GLint)) X(void, Uniform1ui, (GLint, GLuint)) X(void, Uniform2i, (GLint, GLint, GLint)) X(void, Uniform3i, (GLint, GLint, GLint, GLint)) X(void, Uniform4i, (GLint, GLint, GLint, GLint, GLint)) X(void, Uniform1f, (GLint, float)) X(void, Uniform1fv, (GLint, GLsizei, const float *)) X(void, Uniform2f, (GLint, float, float)) X(void, Uniform3f, (GLint, float, float, float)) X(void, Uniform3fv, (GLint, GLsizei, const float *)) X(void, Uniform4f, (GLint, float, float, float, float)) X(void, Uniform4fv, (GLint, GLsizei, const float *)) \
    X(void, UniformMatrix4fv, (GLint, GLsizei, GLboolean, const float *)) X(void, UniformMatrix3fv, (GLint, GLsizei, GLboolean, const float *)) \
    X(void, DrawArrays, (GLenum, GLint, GLsizei)) X(void, DrawElements, (GLenum, GLsizei, GLenum, const void *)) X(void, DispatchCompute, (GLuint, GLuint, GLuint)) X(void, MemoryBarrier, (unsigned)) \
    X(void, Enable, (GLenum)) X(void, Disable, (GLenum)) X(void, DepthFunc, (GLenum)) X(void, DepthMask, (GLboolean)) X(void, BlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum)) \
    X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) X(void, ClearBufferfv, (GLenum, GLint, const float *)) X(void, ClearBufferiv, (GLenum, GLint, const GLint *)) X(void, ColorMask, (GLboolean, GLboolean, GLboolean, GLboolean)) \
    X(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *)) X(void, GetIntegerv, (GLenum, GLint *)) X(void, GetFloatv, (GLenum, float *)) X(GLenum, GetError, (void)) \
    X(void, GenQueries, (GLsizei, GLuint *)) X(void, DeleteQueries, (GLsizei, const GLuint *)) X(void, QueryCounter, (GLuint, GLenum)) \
    X(void, GetQueryObjectiv, (GLuint, GLenum, GLint *)) X(void, GetQueryObjectui64v, (GLuint, GLenum, uint64_t *))
/* winnt.h owns MemoryBarrier as a macro on some toolchains. */
#undef MemoryBarrier
struct Gl {
#define X(r, n, a) r(GLA *n) a = nullptr;
    GL_FUNCS(X)
#undef X
};
constexpr GLenum TEX2D = 0x0DE1, TEXARR = 0x8C1A, TEX3D = 0x806F, FBO = 0x8D40, VBUF = 0x8892, SSBO = 0x90D2, COLOR0 = 0x8CE0, F32 = 0x1406, U8 = 0x1401, DEPTHT = 0x0B71;
constexpr GLenum COLORBUF = 0x1800, DEPTHBUF = 0x1801, RGBA8 = 0x8058, RGBA16F = 0x881A, RGBA32F = 0x8814, RGBA16 = 0x805B, R32F = 0x822E, R11G11B10F = 0x8C3A, DEPTH32F = 0x8CAC, R16I = 0x8233, RGBA = 0x1908, RW = 0x88BA;
constexpr float kFoot = .42f;                /* from a torch's burner up to its lamp   */
constexpr int kProbes[3] = {12, 7, 12}, kProbeRays = 20;      /* rays of a probe: as N in k_probe_rays */
constexpr int kLayers = 160, kLayerPx = 256, kMatPx = 128, kGlow = 6, kStamps = 33;

/* Seamless close-ups of bare materials (tools/remaster/grain_tiles.py), in the order of assets/grain/grain.txt. */
enum Grain { STONE, PLASTER, CONCRETE, ASPHALT, STEEL, RUST, GLAZE, CANVAS, BRICK, MARBLE, SKIN, LEATHER, COTTON, MEAT, GRAINS };
constexpr float kGrainM[GRAINS] = {.50f, .55f, .60f, .45f, .40f, .45f, .20f, .10f, .30f, .50f, .070f, .11f, .035f, .12f};      /* metres across */
constexpr int kGrainPx = 512, kGrainRow = 4;
int grain_of(const std::string &kind) {
    static const struct { const char *kind; int grain; } t[] = {{"brick", BRICK}, {"stone", STONE}, {"wetstone", STONE}, {"asphalt", ASPHALT}, {"concrete", CONCRETE}, {"plaster", PLASTER}, {"marble", MARBLE}, {"tile", GLAZE}, {"ceramic", GLAZE},
        {"padding", CANVAS}, {"canvas", CANVAS}, {"painted", STEEL}, {"steel", STEEL}, {"plate", STEEL}, {"rust", RUST}, {"fence", RUST}, {"grille", RUST}, {"furnace", RUST}, {"flesh", MEAT}, {"bone", MARBLE}};
    for (const auto &r : t) if (kind == r.kind) return r.grain;
    return -1;
}
/* A program with what it was last told: a value that stands already is not sent again. */
struct Told { const char *name; GLint at; size_t after = 0; int n = 0; float v[4] = {}; };      /* after: the one asked for next, last time */
struct Prog { GLuint id = 0; std::vector<Told> at; size_t last = 0; };
struct Tex { GLuint id = 0; int w = 0, h = 0; };
/* One picture of the pack with its material maps. */
struct Image {
    uint64_t key = 0;
    GLuint alb = 0, nrm = 0, mat = 0, gain = 0, bare = 0;      /* bare: the finished surface, see KEY_a.png */
    int w = 0, h = 0, src_w = 1, src_h = 1, layer = 0, kind = 0, fine = 0;      /* fine: longer side of the finished surface */
    float relief = 0, mean = .1f;            /* what it reflects on average */
    int grain = -1;                          /* its material close up, see Grain    */
    bool cut = false, ghost = false, asked = false, filled = false, set = false;
};
/* A texture page rectangle and the picture that replaces it right now. */
struct Ref { uint16_t tp, clut; int lim[4]; int u, v, w, h; int image; uint32_t seen; };
struct Run { int image, first, count; };
constexpr float kBodyPaint = .35f;           /* painted light left on fighters */
struct Still { float info, rgb, uv[8]; };    /* what the rays know of a triangle beside its place */
struct Shape {                               /* how a mesh is drawn: triangles sorted by picture */
    uint32_t serial = 0, version = 0;
    std::vector<uint32_t> order;
    std::vector<int> image;                  /* per source triangle, -1 none      */
    std::vector<float> uv;                   /* two per source corner, 0..1       */
    std::vector<Run> runs;
    std::vector<Still> still;                /* per source triangle, once the rays have asked */
    size_t room = 0; GLuint vbo_s = 0, vbo_d = 0, vao = 0;      /* uv + colour, and positions; how a vertex is put together from them */
};
/* Fire, sparks and lightning of the picture itself, as a lamp. */
struct Flash { V3 at{0, 0, 0}; float rgb[3] = {}, power = 0; };
struct Body {
    std::shared_ptr<const Mesh> mesh;
    std::vector<V3> na, pb, nb, p, n, shown;   /* older, newer, this picture, last picture */
    bool a_ok = false, live = false, drawn = false;
    Shape shape;
};
struct Vtx { V3 p, q, n; float fade; };
struct Gpu3 { float v[12]; };

/* An effect of the game while it is seen (tk_light_effects.inc), and the card it is drawn on. */
struct FxLife { uint32_t rec = 0; tkfx::Is cls = tkfx::Is::None; int kind = 0, anim = 0; bool taken = false, flat = false; uint8_t blend = 0; double born = 0, seen = 0; float seed = 0, k = 1, age = 0, wet = 0, half[2] = {}, turn[3] = {}, rgb[3] = {1, 1, 1}; V3 at{0, 0, 0}; };
struct FxCard { float v[20]; float far_; };
/* The moment of the kill move as it stands in this picture (tk_light_rite.inc). All but the places, times and `reach` run 0..1. */
struct RiteNow {
    bool on = false, earning = false, brief = false;      /* brief: a short kill is his, see Rite::brief */
    float charge = 0;  /* short elimination lightning envelope */
    int slot = -1, who = -1;
    float T = 0, t = 0, boom = -9;           /* ticks and seconds since it began, seconds since it broke loose */
    V3 at{0, 0, 0}, him{0, 0, 0}; float top = 1.75f;      /* where the floor broke; where he is, how high */
    float hue[3] = {1, 0, 0};
    float beat = 0, dread = 0, heat = 0, reach = .1f, column = 0, flash = 0, wave = 0, wave_k = 0, armed = 0, rim = 0, glow = 0, dim = 0;      /* heart, gathering, cracks and how far they reach (metres), pillar, first flash, the blow over the floor (metres) and its strength, the lasting sign, light on his outline, how far its fire rules the room, how far the lamps step back */
};

/* What changes with every picture goes to the card through here: written where the card is done reading, and carried
 * on by the card itself. Sent directly, a megabyte took it longer than all rays to the lamps. */
struct Ferry { GLuint buf = 0; uint8_t *mem = nullptr; size_t room = 0, at = 0, most = 0; void *done[3] = {}; uint32_t left = 0, due[3] = {}; int turn = 0; };
/* And the way back: what the card notes down lies in memory the processor reads whenever it likes. The driver works on a thread
 * of its own, and any question to it (an error, a clock, a buffer to be mapped) first waits until that one has done all it was given. */
struct Notes { GLuint buf = 0; uint8_t *mem = nullptr; };
constexpr size_t kNoteTold = 4 * kStamps * 8 + 32, kNoteFerry = kNoteTold + 3 * 64, kNotes = kNoteFerry + 3 * 64;      /* the clocks of four pictures, then what three of them say about their flashes, then which ferry has been unloaded */
struct Renderer {
    Gl gl;
    int state = 0;                           /* 0 new, 1 ready, 2 shaders on their way, -1 failed here */
    tkgl::ShaderQueue queue;
    GLuint vao = 0, fbo = 0, fbo_g = 0; bool whole_fbo = false;      /* whole_fbo: the driver has said that the surfaces of this size can be drawn to */
    Prog prep, mesh, deep, front, find, mend, gore, shine, spray, down, probe, gather, lamps, bounce, mirror, temporal, atrous, air, coarse, shade, taa, feed, after, glow_dn, glow_up, meter, tiles, film, layer, inner;
    Tex whole, scene, seen, lens, busy[2];      /* what the console drew: its depth at the window's size, picture and depth at the world's */
    Tex g_n, g_a, g_m, g_v, g_z, g_g, g_d, far_, lit, todo, t0[2], t1, t2, raw[4], hist[2][5], tmp[2][4], mist[2], hdr, steady[2], glow[kGlow], glow_b[kGlow], expo;
    GLuint talb = 0, tmat = 0, white = 0;
    GLuint b_node = 0, b_tri = 0, b_uv = 0, b_light = 0, b_probe = 0, b_flash = 0, b_told[3] = {}; void *told[3] = {};      /* what the picture says about its flashes, and the way back from the card */
    Ferry ferry; Notes notes; uint32_t told_is[3] = {};
    void(GLA *BufferStorage)(GLenum, ptrdiff_t, const void *, unsigned) = nullptr; bool clocks = false;      /* newer than 4.3: null and false without them. clocks: the card writes its times into a buffer itself */
    Flash flash;
    int told_at = 0; float show = 1;        /* how much of the arena the game shows: it fades behind the result screen */
    int probe_fresh = 0; uint32_t probe_arena = 0;
    size_t cap_node = 0, cap_tri = 0, cap_fx = 0;
    size_t rt_uv_at = 0;
    std::vector<Still> rt_all;
    uint64_t rt_cast_was = 0;
    uint32_t rt_version_was = 0;
    std::vector<uint32_t> rt_order_was;
    uint32_t flash_v[8] = {};
    std::vector<Image> images;
    std::unordered_map<uint64_t, int> by_key;
    std::vector<Ref> refs;
    std::unordered_map<uint32_t, std::vector<int>> by_page;
    uint32_t version = 1;                    /* bumped when a picture or map changes */
    size_t check = 0; uint64_t checked = 0;  /* the next one to be looked up again, and the frame of the game that was done in */
    std::unique_ptr<MapLoader> maps;
    std::string pack;
    int maps_on = 0;
    float aniso = 1;
    std::shared_ptr<const LightFrame> older, newer;
    LightFrame mid;
    std::shared_ptr<const Mesh> arena;
    std::vector<V3> arena_p, arena_n;
    Tree arena_tree, actor_tree;
    int sticks = 0; float way[48][4], wide[48];      /* where the console has drawn what we draw better: sticks() */
    struct {                                 /* how far it is to where the set stops: made in the background, comes in softly */
        GLuint tex = 0; int n[3] = {}; V3 lo{}; float cell = 1; uint64_t want = 0, have = 0; std::vector<float> now; bool still = false, snap = true; int stage = -1;
        std::unordered_map<uint64_t, EdgeField> known; std::future<EdgeField> next; uint64_t next_is = 0;
    } edge;
    Shape arena_shape;
    V3 lo, hi;
    uint32_t rt_version = 0;
    Body body_[kSlots];
    std::vector<V3> actors;                  /* corners of every actor, one list  */
    std::vector<std::pair<int, int>> owner;  /* slot and triangle of each; slot kSlots: a piece, and its colour */
    struct Grown { uint64_t name = 0; std::vector<Tree> limb; } grown[kSlots];      /* what a fighter is made of: sorted once */
    uint64_t cast = 0;                       /* names all that is in the list, not where it is */
    bool stale = true;                       /* the actor tree needs sorting      */
    std::vector<V3> bits; std::vector<uint32_t> bit_rgb;
    uint64_t tree_serial = 0;
    Prog fx; Tex fx_t; GLuint b_fx = 0;      /* fire, sparks, smoke, chains of the game's own effects */
    std::vector<FxLife> fx_live; std::vector<FxCard> fx_card; std::vector<float> fx_sent; std::vector<const FxLife *> fx_chain;
    float fx_dt = 0, mix = -1;               /* mix: where between older and newer this picture is, below 0: on newer */
    float vp[16] = {}, eye[3] = {}, cam[9] = {};
    float last_vp[16] = {};
    bool has_last = false;
    int flip = 0, stage = -1;
    uint32_t frame = 0;
    double last_now = 0, started = 0;
    GLuint query[4][kStamps] = {}; const char *query_name[4][kStamps] = {}; int queries[4] = {};
    bool query_live[4] = {}, query_on = false;
    int query_at = 0; const char *mark = nullptr; std::chrono::steady_clock::time_point marked;      /* see stamp() */
    int full_w = 0, full_h = 0, world_w = 0, world_h = 0, ray_w = 0, ray_h = 0;      /* window, world, rays */
    float jit[2] = {}, crisp = 1;            /* the shift of this picture; a pixel of the window in pixels of the world */
    tkup::Choice up; bool upped = false;     /* DLSS or FSR puts this picture together; it did the last one */
    double up_at = 0;
    uint64_t sized_sample = 0;
    int level = -1, over = 0, under = 0, settle = 0, tight = 0, loose = 0, eased_h = 0; bool level_traced = false;      /* see sizes() */
    LightReport rep;
    bool dirty_rt = true;
    float lift = 2.3f, top = .62f, mean = .02f; /* see stone() and unlit() in the shaders */
    int fires = 0;                           /* torches; they lead a rig's list */
    float torch[24] = {};
    /* the loop of gas that burns on them (assets/fire/torch), and what each of its pictures gives off: how much, where */
    std::unique_ptr<tklayer::Files> files; GLuint grain = 0, gas = 0, drift = 0; int gas_px[2] = {}; float beat[tklayer::kLoop][3] = {}, mid_high = .3f;
    float foot[32] = {}, moment[8] = {};
    bool lit_torch[8] = {};                  /* the game leaves out what stands before the camera */
    float high = 1.8f;                       /* top of the highest body in a kill move */
    RiteNow rite;
    float sharp[2] = {0, 3};                 /* a kill move: from where to where the lens is sharp, metres */
    int nletters = 0;                        /* boxes of the see-through letters, y up */
    float letters[TK_FRAME_LETTERS][4] = {};
    uint32_t arena_sent[2] = {};             /* serial and version in its buffer  */
    uint64_t arena_gone = 0;                 /* parts it leaves out               */
};
Renderer &rr() { static Renderer r; return r; }
std::mutex g_mu;
Look g_look;
LightReport g_report;
std::atomic<int> g_failed{0};               /* 1 while running: tried again, 2 never got ready: not before the player chooses anew */

int env_int(const char *n, int d) { const char *e = std::getenv(n); return e && *e ? std::atoi(e) : d; }
/* TK_LIGHT_VIEW=1 normals 2 albedo 3 rough/metal/skin 4 lamps 5 bounce 6 gloss
 * 7 shadow 8 class 9 air 10 smooth normals 11 console depth 12 facing 13 what the
 * console drew 14 light in front of the set. Test runs only. */
/* Several, as in 4,5,7, take turns, one picture each. */
int debug_view() {
    static const std::vector<int> v = [] { std::vector<int> o; const char *e = std::getenv("TK_LIGHT_VIEW"); for (char *n; e && *e; e = *n ? n + 1 : n) { o.push_back((int)std::strtol(e, &n, 10)); if (n == e) break; } return o; }();
    return v.empty() ? 0 : v[rr().frame % v.size()];
}
/* TK_LIGHT_SKIP: 1 lens and shutter, 2 steady picture, 4 spray and fire. Test runs only. */
bool skip(int what) { static const int v = env_int("TK_LIGHT_SKIP", 0); return (v & what) != 0; }

void publish(Renderer &r) { std::lock_guard<std::mutex> l(g_mu); g_report = r.rep; }
void fail(Renderer &r, const char *why) {
    g_failed.store(r.state == 1 ? 1 : 2);
    r.state = -1; r.rep.ready = false;
    std::snprintf(r.rep.reason, sizeof r.rep.reason, "%s", why);
    std::fprintf(stdout, "thrillkill light: %s\n", why);
}

#include "tk_light_tape.inc"

/* --- small GL helpers -------------------------------------------------------- */
/* Handed over by init() as time allows; a program that was refused keeps the id 0. */
bool program(Renderer &r, Prog &p, const char *name, std::initializer_list<std::pair<GLenum, std::string>> parts) {
    p = Prog{};
    r.queue.add(&p.id, name, {parts.begin(), parts.end()});
    return true;
}
/* Every picture asks for them in the same order, so the one that came next the last time is nearly always the right one. */
Told &told(Renderer &r, Prog &p, const char *n) {
    const size_t all = p.at.size();
    if (all && p.at[p.at[p.last].after].name == n) return p.at[p.last = p.at[p.last].after];
    size_t i = 0;
    while (i < all && p.at[i].name != n) ++i;
    if (i == all) { i = 0; while (i < all && std::strcmp(p.at[i].name, n)) ++i; }      /* the same name written elsewhere is still the same uniform */
    if (i == all) p.at.push_back({n, r.gl.GetUniformLocation(p.id, n)});
    p.at[p.last].after = i;
    return p.at[p.last = i];
}
GLint at(Renderer &r, Prog &p, const char *n) { return told(r, p, n).at; }
/* Is this news to the program? */
bool news(Told &q, std::initializer_list<float> v) {
    if (q.at < 0 || (q.n == (int)v.size() && !std::memcmp(q.v, v.begin(), v.size() * sizeof(float)))) return false;
    q.n = (int)v.size(); std::memcpy(q.v, v.begin(), v.size() * sizeof(float));
    return true;
}
void ui(Renderer &r, Prog &p, const char *n, int v) { Told &q = told(r, p, n); float f; std::memcpy(&f, &v, sizeof f); if (news(q, {f})) r.gl.Uniform1i(q.at, v); }
void uf(Renderer &r, Prog &p, const char *n, float v) { Told &q = told(r, p, n); if (news(q, {v})) r.gl.Uniform1f(q.at, v); }
void u2(Renderer &r, Prog &p, const char *n, float a, float b) { Told &q = told(r, p, n); if (news(q, {a, b})) r.gl.Uniform2f(q.at, a, b); }
void u3(Renderer &r, Prog &p, const char *n, const float *v) { Told &q = told(r, p, n); if (news(q, {v[0], v[1], v[2]})) r.gl.Uniform3f(q.at, v[0], v[1], v[2]); }
void u4(Renderer &r, Prog &p, const char *n, float a, float b, float c, float d) { Told &q = told(r, p, n); if (news(q, {a, b, c, d})) r.gl.Uniform4f(q.at, a, b, c, d); }
void sampler(Renderer &r, Prog &p, const char *n, int unit, GLuint tex, GLenum kind = TEX2D) {
    Told &q = told(r, p, n);
    if (q.at < 0) return;
    r.gl.ActiveTexture(0x84C0u + (GLenum)unit);
    r.gl.BindTexture(kind, tex);
    float f; std::memcpy(&f, &unit, sizeof f);
    if (news(q, {f})) r.gl.Uniform1i(q.at, unit);
}
void image(Renderer &r, int unit, const Tex &t, GLenum fmt, GLenum access = 0x88B9) { r.gl.BindImageTexture((GLuint)unit, t.id, 0, 0, 0, access, fmt); }

bool texture(Renderer &r, Tex &t, int w, int h, GLenum fmt, bool linear, int levels = 1) {
    if (t.id && t.w == w && t.h == h) return true;
    Gl &g = r.gl;
    while (g.GetError()) {}
    if (t.id) g.DeleteTextures(1, &t.id);
    g.GenTextures(1, &t.id);
    g.ActiveTexture(0x84C0);
    g.BindTexture(TEX2D, t.id);
    g.TexStorage2D(TEX2D, levels, fmt, w, h);
    for (const GLenum k : {0x2801u, 0x2800u}) g.TexParameteri(TEX2D, k, linear ? 0x2601 : 0x2600);
    for (const GLenum k : {0x2802u, 0x2803u}) g.TexParameteri(TEX2D, k, 0x812F);
    t.w = w; t.h = h;
    r.whole_fbo = false;
    if (fmt == DEPTH32F || fmt == R16I) return true;
    g.BindFramebuffer(FBO, r.fbo);                   /* start from nothing */
    g.FramebufferTexture2D(FBO, COLOR0, TEX2D, t.id, 0);
    const float zero[4] = {};
    if (g.CheckFramebufferStatus(FBO) == 0x8CD5) g.ClearBufferfv(COLORBUF, 0, zero);
    return g.GetError() != 0x0505;
}
void into(Renderer &r, const Tex &t) {
    r.gl.BindFramebuffer(FBO, r.fbo);
    r.gl.FramebufferTexture2D(FBO, COLOR0, TEX2D, t.id, 0);
    r.gl.Viewport(0, 0, t.w, t.h);
}
void full(Renderer &r) { r.gl.DrawArrays(4, 0, 3); }

/* The place of a pass in the report. */
int stage(LightReport &o, const char *name) {
    int s = 0;
    while (s < o.stages && std::strcmp(o.stage[s].name, name)) ++s;
    if (s == o.stages) { if (s == 32) return 31; o.stage[o.stages++] = {name, 0, 0, 0, 0}; }
    return s;
}
/* TK_LIGHT_TIME=n, test runs only: every n pictures what each pass took, here the processor's side of it. The middle one of them: another program on the PC does not show in it. */
int timing() { static const int v = env_int("TK_LIGHT_TIME", 0); return v; }
struct Lap { const char *name; std::vector<float> ms; };
std::vector<Lap> &laps() { static std::vector<Lap> l; return l; }
void lap(const char *name, float ms) { for (Lap &l : laps()) if (!std::strcmp(l.name, name)) { l.ms.push_back(ms); return; } laps().push_back({name, {ms}}); }
void tell_laps() {
    std::fprintf(stdout, "thrillkill light: processor");
    for (Lap &l : laps()) if (!l.ms.empty()) { std::sort(l.ms.begin(), l.ms.end()); std::fprintf(stdout, " %s %.3f/%.3f", l.name, l.ms[l.ms.size() / 2], l.ms[l.ms.size() * 9 / 10]); l.ms.clear(); }
    std::fputc('\n', stdout);
}
/* The clocks: what is drawn from here on belongs to `name`, up to the next mark. The first one of a
 * picture reads what an earlier picture took on the card, null ends it. Never waits. */
void stamp(Renderer &r, const char *name) {
    Gl &g = r.gl;
    const int k = r.query_at;
    const auto now_ = std::chrono::steady_clock::now();
    if (r.mark) { float &c = r.rep.stage[stage(r.rep, r.mark)].cpu; const float ms = std::chrono::duration<float, std::milli>(now_ - r.marked).count(); c += (ms - c) * .1f; if (timing()) lap(r.mark, ms); }
    r.mark = name; r.marked = now_;
    if (!r.query_on && name) {
        if (r.query_live[k]) {
            const int n = r.queries[k];
            GLint ok = 1; uint64_t t[kStamps] = {};
            if (r.clocks) { std::memcpy(t, r.notes.mem + (size_t)k * sizeof t, sizeof t); for (int q = 0; q < n; ++q) ok = ok && t[q]; }
            else g.GetQueryObjectiv(r.query[k][n - 1], 0x8867, &ok);
            if (!ok) return;                 /* the card is that far behind: this picture goes unmeasured */
            if (r.clocks) std::memset(r.notes.mem + (size_t)k * sizeof t, 0, sizeof t);
            else for (int q = 0; q < n; ++q) g.GetQueryObjectui64v(r.query[k][q], 0x8866, &t[q]);
            // Skip incomplete pictures and invalid GPU intervals.
            bool complete = n >= 2 && !r.query_name[k][n - 1] &&
                !std::strcmp(r.query_name[k][0], "seen") && !std::strcmp(r.query_name[k][n - 2], "film");
            for (int q = 1; q < n; ++q) complete &= t[q] >= t[q - 1];
            if (complete && t[n - 1] > t[0]) {
                static std::atomic<uint64_t> serial{0};
                LightReport &o = r.rep;
                o.sample = ++serial;
                static const float slow = (float)std::max(1, env_int("TK_LIGHT_SLOW", 1));      /* test runs only: as if the card needed that many times as long */
                float now[32] = {};
                for (int q = 0; q + 1 < n; ++q)
                    now[stage(o, r.query_name[k][q])] += (float)(t[q + 1] - t[q]) * 1e-6f * slow;
                for (int s = 0; s < o.stages; ++s) {
                    auto &q = o.stage[s];
                    q.last = now[s];
                    q.ms += (q.last - q.ms) * .1f;
                    if (q.last > 0 && (q.least <= 0 || q.last < q.least)) q.least = q.last;
                }
                o.last_ms = (float)(t[n - 1] - t[0]) * 1e-6f * slow;
                o.gpu_ms += (o.last_ms - o.gpu_ms) * .1f;
                // Unsmoothed GPU samples for percentile analysis. Keep the
                // normal TK_LIGHT_TIME summary independent of this opt-in log.
                static const bool raw = env_int("TK_LIGHT_SAMPLES", 0) != 0;
                if (raw) {
                    std::fprintf(stdout, "thrillkill gpu: %llu %.6f", (unsigned long long)o.sample, o.last_ms);
                    for (int s = 0; s < o.stages; ++s)
                        std::fprintf(stdout, " %s=%.6f", o.stage[s].name, o.stage[s].last);
                    std::fputc('\n', stdout);
                }
            }
            r.query_live[k] = false;
        }
        r.query_on = true; r.queries[k] = 0;
    }
    if (!r.query_on) return;
    if (r.queries[k] < kStamps) {
        r.query_name[k][r.queries[k]] = name;
        g.QueryCounter(r.query[k][r.queries[k]++], 0x8E28);
    }
    if (!name && r.clocks) { g.BindBuffer(0x9192, r.notes.buf); for (int q = 0; q < r.queries[k]; ++q) g.GetQueryObjectui64v(r.query[k][q], 0x8866, (uint64_t *)(((size_t)k * kStamps + (size_t)q) * 8)); g.BindBuffer(0x9192, 0); }
    if (!name) { r.query_live[k] = r.queries[k] > 0; r.query_at = (k + 1) & 3; r.query_on = false; }
}
float took(const Renderer &r, std::initializer_list<const char *> names) { float ms = 0; for (int s = 0; s < r.rep.stages; ++s) for (const char *n : names) if (!std::strcmp(n, r.rep.stage[s].name)) ms += r.rep.stage[s].ms; return ms; }

/* TK_LIGHT_SHADERS=file, test runs only: read a shader from another copy of tk_light_shaders.inc, so a try needs no build. */
std::string text(const char *name, const char *own) {
    static const std::string file = [] {
        std::string s;
        const char *e = std::getenv("TK_LIGHT_SHADERS");
        if (FILE *f = e && *e ? std::fopen(e, "rb") : nullptr) { char b[4096]; for (size_t n; (n = std::fread(b, 1, sizeof b, f)) > 0;) s.append(b, n); std::fclose(f); std::fprintf(stdout, "thrillkill light: shaders from %s\n", e); }
        return s;
    }();
    const std::string head = std::string("static const char ") + name + "[] = R\"(";
    const size_t a = file.empty() ? std::string::npos : file.find(head), b = a == std::string::npos ? a : file.find(")\";", a);
    return b == std::string::npos ? own : file.substr(a + head.size(), b - a - head.size());
}

bool start(Renderer &r, PsxTitleGoreProc proc) {
    Gl &g = r.gl;
    const char *missing = proc ? nullptr : "loader";
#define X(ret, n, a) if (!missing) { g.n = (ret(GLA *) a)proc("gl" #n); if (!g.n) missing = #n; }
    GL_FUNCS(X)
#undef X
    if (missing) { fail(r, "OpenGL functions missing. Using screen-space lighting."); return false; }
    GLint major = 0, minor = 0, blocks = 0, images = 0;
    g.GetIntegerv(0x821B, &major); g.GetIntegerv(0x821C, &minor); g.GetIntegerv(0x90DB, &blocks); g.GetIntegerv(0x91BD, &images);
    if (major * 10 + minor < 43 || blocks < 6 || images < 5) { fail(r, "Needs OpenGL 4.3. Using screen-space lighting."); return false; }
    while (g.GetError()) {}
    const GLenum VS = 0x8B31, FS = 0x8B30, CS = 0x91B9;
#define X(n) text(#n, n)
    const std::string c = X(k_common), l = c + X(k_lights), t = l + X(k_trace) + X(k_probe), burn = t + X(k_flame), rite = X(k_rite);
    bool ok = program(r, r.mesh, "surfaces", {{VS, c + X(k_mesh_vs)}, {FS, c + X(k_gbuf_fs)}});
    ok = ok && program(r, r.deep, "surfaces", {{VS, c + X(k_mesh_vs)}, {FS, c + "#define DEEP\n" + X(k_gbuf_fs)}});
    ok = ok && program(r, r.front, "surfaces", {{VS, c + X(k_mesh_vs)}, {FS, c + "#define SEEN\n" + X(k_gbuf_fs)}});
    ok = ok && program(r, r.find, "gaps", {{CS, c + X(k_find_cs)}}) && program(r, r.mend, "props", {{CS, c + X(k_mend_cs)}});
    ok = ok && program(r, r.gore, "gore", {{CS, c + X(k_gore_cs)}}) && program(r, r.shine, "shine", {{VS, X(k_full_vs)}, {FS, c + X(k_shine_fs)}}) && program(r, r.spray, "spray", {{VS, X(k_full_vs)}, {FS, burn + rite + X(k_motes) + X(k_spray_fs)}});
    ok = ok && program(r, r.prep, "picture", {{VS, X(k_full_vs)}, {FS, c + X(k_prep_fs)}}) && program(r, r.inner, "picture", {{VS, X(k_full_vs)}, {FS, c + X(k_inner_fs)}});
    ok = ok && program(r, r.layer, "layers", {{VS, X(k_full_vs)}, {FS, c + X(k_layer_fs)}});
    ok = ok && program(r, r.down, "reduce", {{CS, c + X(k_down_cs)}});
    ok = ok && program(r, r.probe, "probes", {{CS, t + X(k_probe_rays) + X(k_probe_cs)}}) && program(r, r.gather, "probes", {{CS, t + X(k_probe_rays) + X(k_gather_cs)}});
    ok = ok && program(r, r.lamps, "lamps", {{CS, t + X(k_spot) + X(k_lamps_cs)}}) && program(r, r.bounce, "bounce", {{CS, t + X(k_spot) + X(k_bounce_cs)}}) && program(r, r.mirror, "mirrors", {{CS, burn + rite + X(k_spot) + X(k_mirror_cs)}});
    ok = ok && program(r, r.temporal, "history", {{CS, c + X(k_temporal_cs)}});
    ok = ok && program(r, r.atrous, "smoothing", {{CS, c + X(k_atrous_cs)}});
    ok = ok && program(r, r.air, "air", {{CS, t + rite + X(k_air_cs)}});
    ok = ok && program(r, r.coarse, "shading", {{CS, c + X(k_coarse_cs)}});
    ok = ok && program(r, r.shade, "shading", {{VS, X(k_full_vs)}, {FS, l + X(k_edge) + rite + X(k_rite_floor) + X(k_under) + X(k_shade_fs)}});
    ok = ok && program(r, r.taa, "steady", {{VS, X(k_full_vs)}, {FS, c + X(k_panel) + X(k_taa_fs)}});
    ok = ok && program(r, r.feed, "steady", {{VS, X(k_full_vs)}, {FS, c + X(k_feed_fs)}}) && program(r, r.after, "steady", {{VS, X(k_full_vs)}, {FS, c + X(k_panel) + X(k_after_fs)}});
    ok = ok && program(r, r.glow_dn, "glow", {{VS, X(k_full_vs)}, {FS, c + X(k_bloom_down_fs)}});
    ok = ok && program(r, r.glow_up, "glow", {{VS, X(k_full_vs)}, {FS, c + X(k_bloom_up_fs)}});
    ok = ok && program(r, r.meter, "meter", {{CS, c + X(k_meter_cs)}});
    ok = ok && program(r, r.tiles, "tiles", {{CS, c + rite + X(k_motes) + X(k_smear) + X(k_tiles_cs)}}) && program(r, r.film, "film", {{VS, X(k_full_vs)}, {FS, c + X(k_smear) + X(k_edge) + X(k_under) + X(k_film_fs)}});
    if (GLint n = 0; ok && (g.GetIntegerv(0x90D6, &n), n >= 6)) { if (program(r, r.fx, "effects", {{VS, t + X(k_fx_vs)}, {FS, burn + X(k_fx_shapes) + X(k_rite_fx) + X(k_fx_solid) + X(k_fx_fs) + X(k_fx_main)}})) g.GenBuffers(1, &r.b_fx); }
#undef X
    using Strings = const unsigned char *(GLA *)(GLenum, GLuint); using Threads = void(GLA *)(GLuint);
    {
        const auto has = [&, strings = (Strings)proc("glGetStringi")](const char *name) { GLint n = 0; g.GetIntegerv(0x821D, &n); for (GLint i = 0; strings && i < n; ++i) if (const char *e = (const char *)strings(0x1F03, (GLuint)i); e && !std::strcmp(e, name)) return true; return false; };
        if (has("GL_ARB_buffer_storage")) r.BufferStorage = (decltype(r.BufferStorage))proc("glBufferStorage");
        r.clocks = r.BufferStorage && has("GL_ARB_query_buffer_object");
    }
    void *threads = (void *)proc("glMaxShaderCompilerThreadsKHR");
    r.queue.ask(g, (Strings)proc("glGetStringi"), (Threads)(threads ? threads : (void *)proc("glMaxShaderCompilerThreadsARB")));
    r.state = 2;
    return ok;
}
bool init(Renderer &r, PsxTitleGoreProc proc) {
    if (r.state == 1) return true;
    if (r.state < 0 || (r.state == 0 && !start(r, proc))) return false;
    Gl &g = r.gl;
    while (!r.queue.step(g, "thrillkill light")) if (!psx_capture_requested()) return false;      /* a capture run has its light from the first picture on */
    bool ok = true;
    for (const GLuint *p : r.queue.refused) if (p != &r.fx.id) ok = false;
    GLint major = 0, minor = 0;
    g.GetIntegerv(0x821B, &major); g.GetIntegerv(0x821C, &minor);
    if (!ok) { fail(r, "Lighting shaders failed. Using screen-space lighting."); return false; }
    g.GenVertexArrays(1, &r.vao); g.GenFramebuffers(1, &r.fbo); g.GenFramebuffers(1, &r.fbo_g);
    GLuint b[5]; g.GenBuffers(5, b);
    r.b_node = b[0]; r.b_tri = b[1]; r.b_uv = b[2]; r.b_light = b[3]; r.b_probe = b[4];
    g.BindBuffer(SSBO, r.b_light); g.BufferData(SSBO, (ptrdiff_t)((kMaxLights + 12) * 16 * sizeof(float)), nullptr, 0x88E0);
    g.BindBuffer(SSBO, r.b_probe); g.BufferData(SSBO, kProbes[0] * kProbes[1] * kProbes[2] * (64 + 16 * kProbeRays), nullptr, 0x88E8);
    g.GenBuffers(1, &r.b_flash); g.GenBuffers(3, r.b_told);
    g.BindBuffer(SSBO, r.b_flash); g.BufferData(SSBO, 64, nullptr, 0x88E8);
    if (r.BufferStorage) {                   /* read, write, for good, without asking */
        const std::vector<uint8_t> none(kNotes);
        g.GenBuffers(1, &r.notes.buf); g.BindBuffer(0x8F37, r.notes.buf); r.BufferStorage(0x8F37, (ptrdiff_t)kNotes, none.data(), 0x1 | 0x2 | 0x40 | 0x80 | 0x200);
        r.notes.mem = (uint8_t *)g.MapBufferRange(0x8F37, 0, (ptrdiff_t)kNotes, 0x1 | 0x2 | 0x40 | 0x80);
    }
    r.clocks = r.clocks && r.notes.mem;
    for (const GLuint q : r.b_told) { g.BindBuffer(SSBO, q); g.BufferData(SSBO, 32, nullptr, 0x88E1); }
    for (auto &q : r.query) g.GenQueries(kStamps, q);
    const auto layers = [&](GLuint &id, int px, int levels) {
        g.GenTextures(1, &id); g.BindTexture(TEXARR, id);
        g.TexStorage3D(TEXARR, levels, RGBA8, px, px, kLayers);
        g.TexParameteri(TEXARR, 0x2801, 0x2703); g.TexParameteri(TEXARR, 0x2800, 0x2601);
        for (const GLenum k : {0x2802u, 0x2803u}) g.TexParameteri(TEXARR, k, 0x812F);
        g.BindTexture(TEXARR, 0);
    };
    g.ActiveTexture(0x84C0);
    layers(r.talb, kLayerPx, 9); layers(r.tmat, kMatPx, 8);
    /* Layer 0 stands for whatever has no picture: plain dull grey. */
    g.BindFramebuffer(FBO, r.fbo);
    for (int m = 0; m < 9; ++m) {
        const float grey[4] = {.60f, .60f, .60f, 1}, dull[4] = {.75f, 0, 0, 0};
        g.FramebufferTextureLayer(FBO, COLOR0, r.talb, m, 0); g.ClearBufferfv(COLORBUF, 0, grey);
        if (m < 8) { g.FramebufferTextureLayer(FBO, COLOR0, r.tmat, m, 0); g.ClearBufferfv(COLORBUF, 0, dull); }
    }
    g.GetFloatv(0x84FF, &r.aniso);
    r.aniso = std::max(1.f, std::min(8.f, r.aniso));
    r.maps.reset(new MapLoader);
    r.maps_on = env_int("TK_LIGHT_MAPS", 1);
    const auto fire = tklayer::asset_dir("assets/fire/torch.jpg");
    if (fire.empty()) std::fprintf(stdout, "thrillkill light: assets/fire/torch.jpg not found, torches keep their painted fire\n");
    else { r.files.reset(new tklayer::Files); r.files->ask(0, fire / "torch.jpg", 1); r.files->ask(1, fire / "torch_flow.png", 3); }
    if (const auto near_by = tklayer::asset_dir("assets/grain/grain.jpg"); !near_by.empty()) { if (!r.files) r.files.reset(new tklayer::Files); r.files->ask(2, near_by / "grain.jpg", 3); }
    if (g.GetError() == 0x0505) { fail(r, "Out of video memory. Using screen-space lighting."); return false; }
    r.state = 1;
    r.rep.ready = true;
    std::fprintf(stdout, "thrillkill light: path tracing ready, OpenGL %d.%d\n", major, minor);
    return true;
}

/* --- bare materials close up ------------------------------------------------------- */
void grains(Renderer &r, const tklayer::Pixels &p) {
    Gl &g = r.gl;
    if (p.w != kGrainPx * kGrainRow || p.h != kGrainPx * ((GRAINS + kGrainRow - 1) / kGrainRow)) { std::fprintf(stdout, "thrillkill light: assets/grain/grain.jpg does not fit this build\n"); return; }
    if (!r.grain) g.GenTextures(1, &r.grain);
    g.ActiveTexture(0x84C0); g.BindTexture(TEXARR, r.grain);
    g.TexStorage3D(TEXARR, 10, RGBA8, kGrainPx, kGrainPx, GRAINS);
    g.PixelStorei(0x0CF5, 1); g.PixelStorei(0x0CF2, p.w);
    for (int i = 0; i < GRAINS; ++i) g.TexSubImage3D(TEXARR, 0, 0, 0, i, kGrainPx, kGrainPx, 1, 0x1907, U8, p.d.data() + ((size_t)(i / kGrainRow) * kGrainPx * (size_t)p.w + (size_t)(i % kGrainRow) * kGrainPx) * 3);
    g.PixelStorei(0x0CF5, 4); g.PixelStorei(0x0CF2, 0);
    g.GenerateMipmap(TEXARR);
    g.TexParameteri(TEXARR, 0x2801, 0x2703); g.TexParameteri(TEXARR, 0x2800, 0x2601); g.TexParameteri(TEXARR, 0x2802, 0x2901); g.TexParameteri(TEXARR, 0x2803, 0x2901);
    g.TexParameterf(TEXARR, 0x84FE, r.aniso);
    g.BindTexture(TEXARR, 0);
}

/* --- burning gas ---------------------------------------------------------------- */
void burn(Renderer &r) {
    int id = 0; tklayer::Pixels p;
    while (r.files && r.files->get(id, p)) {
        if (id == 2) { grains(r, p); continue; }
        if (!tklayer::loop_layers(r.gl, p, id ? r.drift : r.gas)) { std::fprintf(stdout, "thrillkill light: assets/fire/torch does not fit this build\n"); continue; }
        if (id) continue;
        const int w = p.w / tklayer::kLoopSide, h = p.h / tklayer::kLoopSide; float all = 0;
        for (int i = 0; i < tklayer::kLoop; ++i) {
            const unsigned char *q = p.d.data() + (size_t)(i / tklayer::kLoopSide) * h * p.w + (size_t)(i % tklayer::kLoopSide) * w;
            float s = 1e-3f, x = 0, y = 0;
            for (int j = 0; j < h; j += 4) for (int k = 0; k < w; k += 4) { float v = q[(size_t)j * p.w + k] / 255.f; v = v * v * std::sqrt(v); s += v; x += v * ((float)k / (float)w - .5f); y += v * (1 - (float)j / (float)h); }
            r.beat[i][0] = s; r.beat[i][1] = x / s; r.beat[i][2] = y / s; all += s / (float)tklayer::kLoop;
        }
        r.mid_high = 0;
        for (auto &b : r.beat) { b[0] /= all; r.mid_high += b[0] * b[2] / (float)tklayer::kLoop; }
        r.gas_px[0] = w; r.gas_px[1] = h;
    }
}
/* What the flame of torch i gives off now: strength round 1, and its middle over the burner. */
void lick(const Renderer &r, int i, float out[3]) {
    const int a = (int)r.moment[i] % tklayer::kLoop, b = (a + 1) % tklayer::kLoop; const float k = r.moment[i] - std::floor(r.moment[i]);
    for (int c = 0; c < 3; ++c) out[c] = r.beat[a][c] + (r.beat[b][c] - r.beat[a][c]) * k;
    if (i & 1) out[1] = -out[1];
}
void flames(Renderer &r, Prog &p, const Rig &rig, int unit, float strength) {
    Gl &g = r.gl;
    sampler(r, p, "u_gas", unit, r.gas, TEXARR); sampler(r, p, "u_drift", unit + 1, r.drift, TEXARR);
    u4(r, p, "u_loop", (float)tklayer::kLoop, (float)r.gas_px[0], (float)r.gas_px[1], rig.fire[2]); u2(r, p, "u_tall", rig.fire[0], rig.fire[1]); uf(r, p, "u_fired", strength);
    if (r.fires) { g.Uniform4fv(at(r, p, "u_foot"), r.fires, r.foot); g.Uniform1fv(at(r, p, "u_moment"), r.fires, r.moment); }
}

void rite_cards(Renderer &r, bool calm);
#include "tk_light_effects.inc"
#include "tk_light_rite.inc"

/* --- pictures and their maps -------------------------------------------------- */
GLuint upload(Renderer &r, int w, int h, GLenum internal, GLenum fmt, const void *px) {
    Gl &g = r.gl;
    GLuint t = 0;
    int levels = 1;
    while ((std::max(w, h) >> levels) > 0) ++levels;
    g.GenTextures(1, &t);
    g.ActiveTexture(0x84C0);
    g.BindTexture(TEX2D, t);
    g.TexStorage2D(TEX2D, levels, internal, w, h);
    g.PixelStorei(0x0CF5, 1); g.PixelStorei(0x0CF2, 0);
    g.TexSubImage2D(TEX2D, 0, 0, 0, w, h, fmt, U8, px);
    g.GenerateMipmap(TEX2D);
    g.PixelStorei(0x0CF5, 4);
    g.TexParameteri(TEX2D, 0x2801, 0x2703); g.TexParameteri(TEX2D, 0x2800, 0x2601);
    for (const GLenum k : {0x2802u, 0x2803u}) g.TexParameteri(TEX2D, k, 0x812F);
    if (r.aniso > 1) g.TexParameterf(TEX2D, 0x84FE, r.aniso);
    return t;
}
/* What the pack shows for this part of a texture page, or -1. */
int look_up(Renderer &r, uint16_t tp, uint16_t clut, const int lim[4], int semi, int rect[4]) {
    GpuHdTextureImage im{};
    if (!gpu_hd_textures_acquire_draw(tp, (uint16_t)((clut & 63) << 4), (uint16_t)((clut >> 6) & 511), lim, 0, semi, &im)) return -1;
    rect[0] = im.origin_u; rect[1] = im.origin_v; rect[2] = (int)im.source_width; rect[3] = (int)im.source_height;
    int id = -1;
    const auto f = r.by_key.find(im.cache_key);
    if (f != r.by_key.end()) id = f->second;
    else if (im.rgba && im.width && im.height && im.stride == im.width * 4u && rect[2] > 0 && rect[3] > 0) {
        Image q;
        q.key = im.cache_key; q.w = (int)im.width; q.h = (int)im.height; q.src_w = rect[2]; q.src_h = rect[3];
        // Compute the transfer curve once instead of three powers per sample.
        static const auto linear = [] {
            std::array<double, 256> values{};
            for (int i = 0; i < 256; ++i) values[i] = std::pow(i / 255., 2.2);
            return values;
        }();
        size_t holes = 0, n = 0;
        double sum = 0;
        for (size_t i = 0; i < (size_t)im.width * im.height; i += 3) {
            const uint8_t *c = &im.rgba[i * 4];
            if (c[3] < 128) { ++holes; continue; }
            if (c[0] + c[1] + c[2] < 14) continue;       /* black paint is an opening, not a stone */
            sum += .2126 * linear[c[0]] + .7152 * linear[c[1]] + .0722 * linear[c[2]]; ++n;
        }
        if (n) q.mean = (float)(sum / (double)n);
        q.cut = holes * 3 > (size_t)im.width * im.height / 200;
        q.alb = upload(r, q.w, q.h, RGBA8, RGBA, im.rgba);
        q.layer = (int)r.images.size() + 1 < kLayers ? (int)r.images.size() + 1 : 0;
        const MapInfo m = r.maps->info(q.key);
        q.relief = m.relief; q.grain = grain_of(m.kind);
        q.kind = m.kind == "water" ? 1 : m.kind == "lava" ? 2 : m.kind == "flame" ? 3 : 0;
        q.ghost = m.kind == "flame" || m.kind == "glass";
        id = (int)r.images.size();
        r.images.push_back(q);
        tape_image(im);
        r.by_key[q.key] = id;
        ++r.version;
    }
    gpu_hd_textures_release_image(&im);
    return id;
}
int find_ref(Renderer &r, const MeshTri &t, const MeshVert *v) {
    int lim[4] = {255, 255, 0, 0};
    for (int k = 0; k < 3; ++k) {
        lim[0] = std::min(lim[0], (int)v[k].u); lim[1] = std::min(lim[1], (int)v[k].v);
        lim[2] = std::max(lim[2], (int)v[k].u); lim[3] = std::max(lim[3], (int)v[k].v);
    }
    std::vector<int> &page = r.by_page[((uint32_t)t.tpage << 16) | t.clut];
    for (const int i : page) { const Ref &q = r.refs[(size_t)i]; if (lim[0] >= q.u && lim[1] >= q.v && lim[2] < q.u + q.w && lim[3] < q.v + q.h) return i; }
    Ref q{t.tpage, t.clut, {lim[0], lim[1], lim[2], lim[3]}, lim[0], lim[1], lim[2] - lim[0] + 1, lim[3] - lim[1] + 1, -1, r.frame};
    int rect[4] = {q.u, q.v, q.w, q.h};
    q.image = look_up(r, t.tpage, t.clut, lim, t.semi, rect);
    if (q.image >= 0) { q.u = rect[0]; q.v = rect[1]; q.w = rect[2]; q.h = rect[3]; }
    page.push_back((int)r.refs.size());
    r.refs.push_back(q);
    return (int)r.refs.size() - 1;
}
void drop_pictures(Renderer &r) {
    for (Image &q : r.images) for (GLuint *t : {&q.alb, &q.nrm, &q.mat, &q.gain, &q.bare}) if (*t) r.gl.DeleteTextures(1, t);
    r.images.clear(); r.by_key.clear(); r.refs.clear(); r.by_page.clear();
    ++r.version;
}
void pictures(Renderer &r) {
    Gl &g = r.gl;
    GpuHdTextureDiag diag{};
    gpu_hd_textures_get_diag(&diag);
    const std::string pack = diag.active && diag.replacements && diag.root ? diag.root : "";
    if (pack != r.pack) { r.pack = pack; drop_pictures(r); r.maps->open(pack.c_str()); }
    /* Guest video memory changes under a mesh now and then: ask again, a few in every frame of the game. Between two of them only what is still to come. */
    const bool moved = r.newer && r.newer->serial != r.checked; if (moved) r.checked = r.newer->serial;
    for (int n = 0; n < 40 && !r.refs.empty(); ++n) {
        if (r.check >= r.refs.size()) r.check = 0;
        Ref &q = r.refs[r.check++];
        if (!moved && q.image >= 0) continue;
        int rect[4] = {q.u, q.v, q.w, q.h};
        const int now = look_up(r, q.tp, q.clut, q.lim, 0, rect);
        if (now == q.image) continue;
        q.image = now; ++r.version;
        if (now >= 0) { q.u = rect[0]; q.v = rect[1]; q.w = rect[2]; q.h = rect[3]; }
    }
    if ((int)r.images.size() + 1 >= kLayers) {       /* another cast: start over  */
        drop_pictures(r);
        return;
    }
    if (r.maps_on && r.frame % 64 == 1) {            /* the finest surfaces are for large screens on cards with room to spare */
        GLint room = 0;
        g.GetIntegerv(0x9049, &room);                /* NVIDIA: free video memory in KiB; elsewhere the call fails and leaves 0 */
        while (g.GetError()) {}
        r.maps->halve((r.full_h > 0 && r.full_h < 1300) || (room > 0 && room < 2200 * 1024));
    }
    if (r.maps_on) for (Image &q : r.images) if (!q.asked) { q.asked = true; r.maps->request(q.key); }
    MapSet s;
    size_t load = 0;                                 /* a set of them may take several frames, a picture must not wait */
    for (int n = 0; n < 24 && load < (24u << 20) && r.maps->take(s); ++n) {
        load += s.n.size() + s.m.size() + s.d.size() + s.a.size();
        const auto f = r.by_key.find(s.key);
        if (f == r.by_key.end()) continue;
        Image &q = r.images[(size_t)f->second];
        if (!s.w || q.nrm) continue;
        q.nrm = upload(r, s.w, s.h, RGBA8, RGBA, s.n.data());
        q.mat = upload(r, s.w, s.h, RGBA8, RGBA, s.m.data());
        q.gain = upload(r, s.w, s.h, 0x8229, 0x1903, s.d.data());
        if (!s.a.empty()) { q.bare = upload(r, s.aw, s.ah, RGBA8, RGBA, s.a.data()); q.fine = std::max(s.aw, s.ah); }
        q.filled = false; ++r.version;
    }
    /* Small copies for the rays, every level drawn from the big picture. */
    bool any = false;
    for (Image &q : r.images) {
        if (q.filled || !q.layer) continue;
        q.filled = true; any = true;
        Prog &p = r.layer;
        g.UseProgram(p.id);
        g.BindFramebuffer(FBO, r.fbo);
        sampler(r, p, "u_alb", 0, q.bare ? q.bare : q.alb);
        sampler(r, p, "u_mat", 1, q.mat);
        sampler(r, p, "u_gain", 2, q.gain);
        ui(r, p, "u_maps", q.bare ? 2 : q.mat ? 1 : 0);
        for (int pass = 0; pass < 2; ++pass) {
            const int px = pass ? kMatPx : kLayerPx, levels = pass ? 8 : 9;
            const float base = std::log2(std::max(1.f, (float)(q.bare && !pass ? q.fine : std::max(q.w, q.h)) / (float)px));
            ui(r, p, "u_pass", pass); uf(r, p, "u_mean", q.set && !q.kind ? r.mean : 0.f);
            for (int m = 0; m < levels; ++m) {
                g.FramebufferTextureLayer(FBO, COLOR0, pass ? r.tmat : r.talb, m, q.layer);
                g.Viewport(0, 0, px >> m, px >> m);
                uf(r, p, "u_lod", base + (float)m);
                full(r);
            }
        }
    }
    if (any) for (int u = 2; u >= 0; --u) { g.ActiveTexture(0x84C0u + (GLenum)u); g.BindTexture(TEX2D, 0); }
    r.rep.textures = (int)r.images.size();
    r.rep.maps = 0;
    /* TK_LIGHT_DUMP=dir, test runs only: which picture of the pack lies where on the texture pages. */
    if (const char *d = std::getenv("TK_LIGHT_DUMP"); d && *d && r.frame % 8 == 5 && r.newer) {
        if (FILE *o = std::fopen((std::string(d) + "/refs_" + std::to_string(r.newer->stage) + ".txt").c_str(), "w")) {
            for (const Ref &q : r.refs) if (q.image >= 0) std::fprintf(o, "%04x %04x %d %d %d %d %08x-%08x\n", q.tp, q.clut, q.u, q.v, q.w, q.h, (unsigned)(r.images[(size_t)q.image].key >> 32), (unsigned)r.images[(size_t)q.image].key);
            std::fclose(o);
        }
    }
    for (const Image &q : r.images) r.rep.maps += q.nrm != 0;
}

void send(Renderer &r, GLuint to, size_t ofs, const void *p, size_t n) {
    constexpr GLenum FROM = 0x8F36, TO = 0x8F37;
    Gl &g = r.gl; Ferry &f = r.ferry;
    f.most += n;
    g.BindBuffer(TO, to);
    if (!n) return;
    void *at_ = nullptr;
    if (f.at + n > f.room) {} else if (g.BindBuffer(FROM, f.buf); f.mem) at_ = f.mem + (size_t)f.turn * f.room + f.at;
    else at_ = g.MapBufferRange(FROM, (ptrdiff_t)((size_t)f.turn * f.room + f.at), (ptrdiff_t)n, 0x2 | 0x4 | 0x20);      /* write, forget what was there, do not wait */
    if (!at_) { g.BufferSubData(TO, (ptrdiff_t)ofs, (ptrdiff_t)n, p); return; }
    std::memcpy(at_, p, n); if (!f.mem) g.UnmapBuffer(FROM);
    g.CopyBufferSubData(FROM, TO, (ptrdiff_t)((size_t)f.turn * f.room + f.at), (ptrdiff_t)ofs, (ptrdiff_t)n);
    f.at += (n + 255) & ~(size_t)255;
}
/* The same for what is made up on the way: `fill` writes the n bytes from front to back, straight to where the card fetches them. */
template <class F> void send(Renderer &r, GLuint to, size_t ofs, size_t n, const F &fill) {
    Gl &g = r.gl; Ferry &f = r.ferry;
    if (!f.mem || f.at + n > f.room) { static std::vector<uint8_t> v; v.resize(n); fill(v.data()); send(r, to, ofs, v.data(), n); return; }
    const size_t from = (size_t)f.turn * f.room + f.at;
    fill(f.mem + from); f.most += n; f.at += (n + 255) & ~(size_t)255;
    g.BindBuffer(0x8F37, to); g.BindBuffer(0x8F36, f.buf); g.CopyBufferSubData(0x8F36, 0x8F37, (ptrdiff_t)from, (ptrdiff_t)ofs, (ptrdiff_t)n);
}
/* Before the first and after the last thing one picture sends. */
void ferry_starts(Renderer &r) {
    Gl &g = r.gl; Ferry &f = r.ferry;
    if (f.most > f.room) {
        f.room = (f.most + (1u << 20)) & ~(size_t)0xFFFF;
        if (f.buf && r.BufferStorage) { g.DeleteBuffers(1, &f.buf); f.buf = 0; f.mem = nullptr; }      /* the card keeps it until it is through with it */
        if (!f.buf) g.GenBuffers(1, &f.buf);
        g.BindBuffer(0x8F36, f.buf);
        if (r.BufferStorage) { r.BufferStorage(0x8F36, (ptrdiff_t)(f.room * 3 + 3 * 64), nullptr, 0x2 | 0x40 | 0x80); f.mem = (uint8_t *)g.MapBufferRange(0x8F36, 0, (ptrdiff_t)(f.room * 3 + 3 * 64), 0x2 | 0x40 | 0x80); }
        else g.BufferData(0x8F36, (ptrdiff_t)(f.room * 3), nullptr, 0x88E0);
    }
    if (const uint32_t due = f.due[f.turn]) {      /* three pictures ago: as good as always long done */
        const volatile uint32_t *said = (const volatile uint32_t *)(r.notes.mem + kNoteFerry + (size_t)f.turn * 64);
        if (*said != due) { for (const auto t = std::chrono::steady_clock::now(); *said != due && std::chrono::steady_clock::now() - t < std::chrono::milliseconds(100);) std::this_thread::yield(); }
        f.due[f.turn] = 0;
    }
    if (void *&d = f.done[f.turn]) { g.ClientWaitSync(d, 1, 100000000ull); g.DeleteSync(d); d = nullptr; }
    f.at = f.most = 0;
}
void ferry_leaves(Renderer &r) {
    Ferry &f = r.ferry;
    if (!f.at) {}
    else if (f.mem && r.notes.mem) {      /* a fence object makes a threaded driver catch up first; the card can leave a note instead */
        const size_t at = f.room * 3 + (size_t)f.turn * 64;
        if (!++f.left) ++f.left;
        std::memcpy(f.mem + at, &f.left, 4); f.due[f.turn] = f.left;
        r.gl.BindBuffer(0x8F36, f.buf); r.gl.BindBuffer(0x8F37, r.notes.buf); r.gl.CopyBufferSubData(0x8F36, 0x8F37, (ptrdiff_t)at, (ptrdiff_t)(kNoteFerry + (size_t)f.turn * 64), 4);
    } else f.done[f.turn] = r.gl.FenceSync(0x9117, 0);
    f.turn = (f.turn + 1) % 3;
}
void attributes(Renderer &r, const Shape &s) {
    Gl &g = r.gl;
    g.BindBuffer(VBUF, s.vbo_d);
    for (GLuint i = 0; i < 3; ++i) { g.EnableVertexAttribArray(i); g.VertexAttribPointer(i, 3, F32, 0, sizeof(Vtx), (const void *)(size_t)(i * 12)); }
    g.EnableVertexAttribArray(5); g.VertexAttribPointer(5, 1, F32, 0, sizeof(Vtx), (const void *)(size_t)36);
    g.BindBuffer(VBUF, s.vbo_s);
    g.EnableVertexAttribArray(3); g.VertexAttribPointer(3, 2, F32, 0, 12, nullptr);
    g.EnableVertexAttribArray(4); g.VertexAttribPointer(4, 4, U8, 1, 12, (const void *)(size_t)8);
}

/* Sort a mesh by picture and send what never moves. */
void shape(Renderer &r, Shape &s, const Mesh &m) {
    if (s.serial == m.serial && s.version == r.version) return;
    Gl &g = r.gl;
    const size_t n = m.tris.size();
    s.image.assign(n, -1); s.uv.assign(n * 6, 0.f); s.still.clear();
    std::vector<int> ref(n, -1);
    for (size_t t = 0; t < n; ++t) if (m.tris[t].textured) ref[t] = find_ref(r, m.tris[t], &m.verts[t * 3]);
    for (size_t t = 0; t < n; ++t) {
        if (ref[t] < 0) continue;
        const Ref &q = r.refs[(size_t)ref[t]];
        s.image[t] = q.image;
        for (size_t k = 0; k < 3; ++k) { s.uv[t * 6 + k * 2] = (m.verts[t * 3 + k].u - (float)q.u) / (float)std::max(1, q.w); s.uv[t * 6 + k * 2 + 1] = (m.verts[t * 3 + k].v - (float)q.v) / (float)std::max(1, q.h); }
    }
    s.order.clear();
    for (size_t t = 0; t < n; ++t) if (!m.tris[t].semi) s.order.push_back((uint32_t)t);
    std::stable_sort(s.order.begin(), s.order.end(), [&](uint32_t a, uint32_t b) { return s.image[a] < s.image[b]; });
    s.runs.clear();
    struct Fixed { float u, v; uint8_t c[4]; };
    std::vector<Fixed> f;
    f.reserve(s.order.size() * 3);
    for (const uint32_t t : s.order) {
        if (s.runs.empty() || s.runs.back().image != s.image[t]) s.runs.push_back({s.image[t], (int)f.size(), 0});
        s.runs.back().count += 3;
        for (size_t k = 0; k < 3; ++k) { const MeshVert &v = m.verts[t * 3 + k]; f.push_back({s.uv[t * 6 + k * 2], s.uv[t * 6 + k * 2 + 1], {v.rgb[0], v.rgb[1], v.rgb[2], 255}}); }
    }
    if (!s.vao) { g.GenBuffers(1, &s.vbo_s); g.GenBuffers(1, &s.vbo_d); g.GenVertexArrays(1, &s.vao); g.BindVertexArray(s.vao); attributes(r, s); g.BindVertexArray(r.vao); }
    g.BindBuffer(VBUF, s.vbo_s);
    g.BufferData(VBUF, (ptrdiff_t)(f.size() * sizeof(Fixed)), f.data(), 0x88E4);
    s.serial = m.serial; s.version = r.version;
    r.dirty_rt = true;
}
void moving(Renderer &r, Shape &s, const std::vector<V3> &p, const std::vector<V3> &q, const std::vector<V3> &n, const std::vector<float> *fade = nullptr) {
    const size_t size = s.order.size() * 3 * sizeof(Vtx);
    if (s.room < size) { s.room = size; r.gl.BindBuffer(VBUF, s.vbo_d); r.gl.BufferData(VBUF, (ptrdiff_t)size, nullptr, 0x88E8); }
    if (size) send(r, s.vbo_d, 0, size, [&](void *to) { Vtx *o = (Vtx *)to; for (const uint32_t t : s.order) for (size_t k = t * 3u; k < t * 3u + 3; ++k) *o++ = {p[k], q[k], n[k], fade ? (*fade)[k] : 1.f}; });
}

/* --- the room for the rays ------------------------------------------------------ */
Still still(const Renderer &r, const Shape &s, const Mesh &m, uint32_t t, int extra, float keep) {
    int info = extra; Still o;
    if (s.image[t] >= 0) { const Image &q = r.images[(size_t)s.image[t]]; info |= q.layer | (q.cut ? 1024 : 0) | (q.ghost ? 2048 : 0); }
    if (m.tris[t].semi) info |= 2048;
    float q[3] = {};                         /* as unpaint() in the shaders */
    for (int k = 0; k < 3; ++k) for (int i = 0; i < 3; ++i) q[k] += (float)m.verts[t * 3u + (size_t)i].rgb[k] / 384.f;
    const float v = q[0] * .2126f + q[1] * .7152f + q[2] * .0722f, w0 = std::max(0.f, std::min(1.f, (v - .02f) / .14f)), k0 = .75f * w0 * w0 * (3 - 2 * w0), level = .95f * std::pow(std::max(v, .02f) / .95f, keep);
    uint32_t rgb = 0xFF000000u;
    for (int k = 0; k < 3; ++k) rgb |= (uint32_t)(std::min(1.f, std::pow((1 - k0 + k0 * q[k] / std::max(v, 1e-3f)) * level, 2.2f) * .5f) * 255.f + .5f) << (8 * k);
    std::memcpy(&o.info, &info, 4); std::memcpy(&o.rgb, &rgb, 4);
    std::memcpy(o.uv, &s.uv[t * 6u], 24); o.uv[6] = o.uv[7] = 0;
    return o;
}
void triangle(float *o, const Still &s, const V3 *c) {
    const V3 a = c[0], e = c[1] - a, f = c[2] - a;
    o[0] = a.x; o[1] = a.y; o[2] = a.z; o[3] = s.info; o[4] = e.x; o[5] = e.y; o[6] = e.z; o[7] = s.rgb; o[8] = f.x; o[9] = f.y; o[10] = f.z; o[11] = 0;
}
/* One number for the whole arena, so neighbouring tiles never part. */
void level(Renderer &r, const Rig &rig) {
    const Mesh &m = *r.arena;
    std::vector<std::pair<float, float>> part;           /* area, reflectance */
    float all = 0, plain = 0;
    for (const uint32_t t : r.arena_tree.order) {
        const int i = r.arena_shape.image[t];
        if (i < 0 || r.images[(size_t)i].kind || r.images[(size_t)i].ghost || m.tris[t].semi) continue;
        const V3 *c = &r.arena_p[t * 3u], n = cross(c[1] - c[0], c[2] - c[0]), mid = (c[0] + c[1] + c[2]) * (1.f / 3);
        if (std::fabs(mid.x) > 6 || std::fabs(mid.z) > 6 || mid.y > 5 || mid.y < -.6f) continue;
        float v = 0;
        for (size_t k = 0; k < 3; ++k) { const uint8_t *q = m.verts[t * 3u + k].rgb; v += (q[0] * .2126f + q[1] * .7152f + q[2] * .0722f) / 384.f; }
        const float a = std::sqrt(dot(n, n)) * .5f, lit = std::pow(.95f * std::pow(std::max(v, .02f) / .95f, rig.baked), 2.2f);
        Image &q = r.images[(size_t)i];
        if (!q.set) { q.set = true; q.filled = false; }
        part.push_back({a, std::min(.95f, q.mean * lit)}); all += a; plain += a * q.mean;
    }
    if (all > 0 && std::fabs(std::log(plain / all / r.mean)) > .08f) { r.mean = plain / all; for (Image &q : r.images) q.filled = q.filled && !q.set; }
    for (auto &p : part) p.second *= std::max(.34f, std::min(1.45f, std::sqrt(r.mean / std::max(p.second, 1e-4f))));      /* as unlit() */
    float lo = 1, hi = 18;
    r.top = rig.reflect > .3f ? .86f : .62f;               /* white padding is white; stone never is */
    const auto mean = [&](float k) { float s = 0; for (const auto &p : part) s += p.first * p.second * k / (1 + (k / r.top - 1) * p.second); return s / all; };
    if (all <= 0) { r.lift = 2.3f; return; }
    for (int i = 0; i < 18; ++i) { const float k = (lo + hi) * .5f; (mean(k) < rig.reflect ? lo : hi) = k; }
    if (std::fabs(r.lift - lo) > .02f) std::fprintf(stdout, "thrillkill light: arena %d reflects %.4f, lifted x%.1f to %.3f\n", rig.stage, mean(1), lo, mean(lo));
    r.lift = lo;
}
/* A loose piece. rgb: screen encoded. Undoes what surfAt() does to layer 0, which is grey. */
Still piece(uint32_t rgb) {
    static struct { uint32_t rgb = 0; Still is; } known[64];      /* a room full of them has a handful of colours */
    auto &q = known[(rgb * 2654435761u) >> 26];
    if (q.rgb == rgb && rgb) return q.is;
    uint32_t k = 0xFF000000u;
    for (int i = 0; i < 3; ++i) { const float v = std::pow((float)((rgb >> (8 * i)) & 255u) / 255.f, 2.2f); k |= (uint32_t)(std::min(1.f, v / (1.35f - .35f * v) / .65f) * 255.f + .5f) << (8 * i); }
    const int info = 4096;
    std::memcpy(&q.is.info, &info, 4); std::memcpy(&q.is.rgb, &k, 4);
    std::fill(q.is.uv, q.is.uv + 8, .5f); q.rgb = rgb;
    return q.is;
}
Node *add_tree(const Tree &t, size_t node0, size_t tri0, Node *to) {
    for (Node n : t.nodes) {
        for (int32_t *c : {&n.c0, &n.c1}) *c = *c >= 0 ? *c + (int32_t)node0 : ~(int32_t)((((uint32_t)~*c >> 3) + (uint32_t)tri0) * 8u + ((uint32_t)~*c & 7u));
        *to++ = n;
    }
    return to;
}
void room(Renderer &r) {
    Gl &g = r.gl;
    static std::vector<float> tri, uv;
    const size_t an = r.arena_tree.nodes.size(), at_ = r.arena_tree.order.size(), bn = r.actor_tree.nodes.size(), bt = r.actor_tree.order.size();
    if (an + bn > r.cap_node || at_ + bt > r.cap_tri) {
        r.cap_node = an + bn + 8000; r.cap_tri = at_ + bt + 30000;      /* a room full of pieces is 26,000 triangles: they are not to make this grow in the middle of a kill */
        for (const auto &b : {std::make_pair(r.b_node, r.cap_node * sizeof(Node)), std::make_pair(r.b_tri, r.cap_tri * 48), std::make_pair(r.b_uv, r.cap_tri * 32)}) { g.BindBuffer(SSBO, b.first); g.BufferData(SSBO, (ptrdiff_t)b.second, nullptr, 0x88E8); }
        r.dirty_rt = true; r.rt_uv_at = 0;
    }
    if (r.dirty_rt || r.rt_version != r.version) {
        const Rig &rig = rig_for(r.newer ? r.newer->stage : 0);
        tri.resize(at_ * 12); uv.resize(at_ * 8);
        for (size_t i = 0; i < at_; ++i) { const uint32_t t = r.arena_tree.order[i]; const unsigned part = r.arena->tris[t].part; const Still q = still(r, r.arena_shape, *r.arena, t, part < 64 && (r.arena_gone >> part & 1u) ? 8192 : 0, rig.baked); triangle(&tri[i * 12], q, &r.arena_p[t * 3u]); std::memcpy(&uv[i * 8], q.uv, 32); }
        level(r, rig);
        send(r, r.b_node, 0, an * sizeof(Node), [&](void *to) { add_tree(r.arena_tree, 0, 0, (Node *)to); }); send(r, r.b_tri, 0, tri.data(), tri.size() * 4); send(r, r.b_uv, 0, uv.data(), uv.size() * 4);
        r.dirty_rt = false; r.rt_version = r.version;
    }
    if (bt) {
        const std::vector<uint32_t> &order = r.actor_tree.order;
        if (r.rt_cast_was != r.cast || r.rt_version_was != r.version || r.rt_order_was != order || r.rt_uv_at != at_) {
            for (Body &b : r.body_) if (b.live && b.shape.still.empty()) for (size_t t = 0; t < b.mesh->tris.size(); ++t) b.shape.still.push_back(still(r, b.shape, *b.mesh, (uint32_t)t, 4096, kBodyPaint));
            r.rt_all.resize(r.owner.size());
            for (size_t i = 0; i < r.rt_all.size(); ++i) { const auto o = r.owner[i]; r.rt_all[i] = o.first == kSlots ? piece((uint32_t)o.second) : r.body_[o.first].shape.still[(size_t)o.second]; }
            uv.resize(bt * 8); for (size_t i = 0; i < bt; ++i) std::memcpy(&uv[i * 8], r.rt_all[order[i]].uv, 32);
            send(r, r.b_uv, at_ * 32, uv.data(), uv.size() * 4);
            r.rt_cast_was = r.cast; r.rt_version_was = r.version; r.rt_order_was = order; r.rt_uv_at = at_;
        }
        send(r, r.b_node, an * sizeof(Node), bn * sizeof(Node), [&](void *to) { add_tree(r.actor_tree, an, at_, (Node *)to); });
        send(r, r.b_tri, at_ * 48, bt * 48, [&](void *to) { float *o = (float *)to; for (const uint32_t t : order) { triangle(o, r.rt_all[t], &r.actors[t * 3u]); o += 12; } });
    }
    g.BindBuffer(SSBO, 0);
    r.rep.triangles = (int)(at_ + bt);
}

/* A new game frame: pose, round off, sort for the rays. */
void accept(Renderer &r, const std::shared_ptr<const LightFrame> &f) {
    r.older = std::move(r.newer); r.newer = f;
    if (f->arena != r.arena) {
        r.arena = f->arena;
        const Mesh &m = *r.arena;
        r.arena_p.resize(m.verts.size());
        r.lo = {1e9f, 1e9f, 1e9f}; r.hi = {-1e9f, -1e9f, -1e9f};
        for (size_t i = 0; i < m.verts.size(); ++i) {
            const V3 p = r.arena_p[i] = m.verts[i].p;
            r.lo = {std::min(r.lo.x, p.x), std::min(r.lo.y, p.y), std::min(r.lo.z, p.z)}; r.hi = {std::max(r.hi.x, p.x), std::max(r.hi.y, p.y), std::max(r.hi.z, p.z)};
        }
        smooth_normals(r.arena_p, .64f, r.arena_n);
        build_tree(r.arena_p, r.arena_tree);
        r.dirty_rt = true;
    }
    for (int s = 0; s < kSlots; ++s) {
        Body &b = r.body_[s];
        const Actor &a = f->actor[s];
        const bool same = b.live && a.live && b.mesh == a.mesh;
        b.a_ok = same && r.older && !tkgore::pose_jumps(r.older->actor[s].pose, a.pose, a.mesh->parts, a.hidden);
        b.live = a.live && a.mesh;
        if (!b.live) { b.mesh.reset(); continue; }
        b.na.swap(b.nb);
        b.mesh = a.mesh;
        pose_actor(a, b.pb);
        smooth_normals(b.pb, .20f, b.nb);
        if (!same) b.shown.clear();
    }
    r.stale = true;
    r.tree_serial = f->serial;
}
/* Fighters of this picture. t < 0: exactly the newest frame. */
void pose(Renderer &r, float t) {
    for (int s = 0; s < kSlots; ++s) {
        Body &b = r.body_[s];
        b.drawn = b.live;
        if (!b.live) continue;
        const size_t n = b.pb.size();
        if (t < 0 || !b.a_ok || b.na.size() != n) { b.p = b.pb; b.n = b.nb; }
        else {
            // Use the same rigid part transforms as the painted wounds.
            // Linear vertex blends used to collapse fast rotating hands and feet.
            pose_actor(r.mid.actor[s], b.p);
            b.n.resize(n);
            for (size_t i = 0; i < n; ++i) {
                const V3 d = b.pb[i] - b.p[i];
                const bool jump = dot(d, d) > 1.f;
                b.n[i] = jump ? b.nb[i] : normalize(b.na[i] + (b.nb[i] - b.na[i]) * t, b.nb[i]);
            }
        }
        if (b.shown.size() != n) b.shown = b.p;
    }
}
/* Trees for `count` triangles of the list from `first` on, one for all that `group` gives the same number: they move as
 * one. Sorted when `name` is new, afterwards only joined. */
template <class G> void grow(const std::vector<V3> &corners, Renderer::Grown &k, uint64_t name, size_t first, size_t count, const G &group, std::vector<Limb> &limbs) {
    if (k.name != name) {
        k.name = name; k.limb.clear();
        std::vector<std::vector<uint32_t>> of; std::vector<V3> c;
        for (size_t i = 0; i < count; ++i) { const size_t n = (size_t)group(i); if (n >= of.size()) of.resize(n + 1); of[n].push_back((uint32_t)i); }
        for (const auto &q : of) if (!q.empty()) {
            c.clear(); for (const uint32_t i : q) c.insert(c.end(), corners.begin() + (ptrdiff_t)((first + i) * 3), corners.begin() + (ptrdiff_t)((first + i) * 3 + 3));
            k.limb.emplace_back(); build_tree(c, k.limb.back());
            for (uint32_t &i : k.limb.back().order) i = q[i];
        }
    }
    for (const Tree &q : k.limb) limbs.push_back({(uint32_t)first, &q});
}
uint64_t mix_in(uint64_t h, uint64_t v) { return (h ^ (v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2))) * 0x100000001B3ull; }
/* Everything that moves and that rays can meet. */
void rays_meet(Renderer &r, float t) {
    static std::vector<Limb> limbs;
    const LightFrame &f = t < 0 ? *r.newer : r.mid;
    limbs.clear(); r.actors.clear(); r.owner.clear(); r.cast = 1;
    for (int s = 0; s < kSlots; ++s) {
        const Body &b = r.body_[s];
        if (!b.live) continue;
        const size_t first = r.owner.size();
        const size_t n = b.p.size() / 3;
        for (size_t i = 0; i < n; ++i) r.owner.push_back({s, (int)i});
        r.actors.insert(r.actors.end(), b.p.begin(), b.p.end());
        const uint64_t name = mix_in(mix_in(n + 1, f.actor[s].hidden), b.mesh->serial);
        r.cast = mix_in(r.cast, name);
        grow(r.actors, r.grown[s], name, first, n, [&](size_t i) { return (int)b.mesh->tris[i].part; }, limbs);
    }
    /* what lies about is seen in mirrors and throws shadows too: lumps of eight triangles */
    static const std::vector<Tree> few = [] { std::vector<Tree> o(9); for (int n = 1; n < 9; ++n) { const int a = std::min(n, 4); Node q{}; q.c0 = ~a; q.c1 = ~(a * 8 + n - a); o[(size_t)n].nodes = {q}; for (int i = 0; i < n; ++i) o[(size_t)n].order.push_back((uint32_t)i); } return o; }();
    const size_t base = r.owner.size();
    r.bits.clear(); r.bit_rgb.clear();
    if (const tkgore::GoreLayers *g = tkgore::gore_layers()) if (g->guts && g->frame) tkgore::guts_proxy(*g->guts, *g->frame, g->alpha, r.bits, r.bit_rgb);
    const size_t lumps = r.bit_rgb.size();
    r.actors.insert(r.actors.end(), r.bits.begin(), r.bits.end());
    for (const uint32_t c : r.bit_rgb) { r.owner.push_back({kSlots, (int)c}); r.cast = mix_in(r.cast, c); }
    for (size_t i = 0; i < lumps; i += 8) limbs.push_back({(uint32_t)(base + i), &few[std::min<size_t>(8, lumps - i)]});
    join_trees(r.actors, limbs, r.actor_tree);
}

/* --- one picture ------------------------------------------------------------------ */
struct Cut { bool reset, jump; };
void camera(Renderer &r, const LightFrame &f, float width, Cut &cut) {
    clip_matrix(f, width, 90.f, r.vp);
    camera_rays(f, width, r.eye, r.cam);
    /* The game cuts by moving, by turning and by changing the lens. All of them show in how far
     * the picture itself went: five points 4 m away, in shares of its height. */
    float far_ = 0;
    for (int i = 0; i < 5 && r.has_last; ++i) {
        const float x = i ? (i & 1 ? .8f : -.8f) : 0, y = i ? (i & 2 ? .8f : -.8f) : 0;
        float p[3], c[4];
        for (int k = 0; k < 3; ++k) p[k] = r.eye[k] + 4 * (r.cam[k * 3] * x + r.cam[k * 3 + 1] * y + r.cam[k * 3 + 2]);
        for (int k = 0; k < 4; ++k) c[k] = r.last_vp[k] * p[0] + r.last_vp[4 + k] * p[1] + r.last_vp[8 + k] * p[2] + r.last_vp[12 + k];
        if (c[3] < .2f) { far_ = 9; break; }
        const float dx = (c[0] / c[3] - x) * .5f * width / 240.f, dy = (c[1] / c[3] - y) * .5f;
        far_ = std::max(far_, std::sqrt(dx * dx + dy * dy));
    }
    cut.reset = !r.has_last || far_ > .55f || r.stage != f.stage;
    cut.jump = cut.reset || far_ > .16f;                       /* too fast for a shutter: smear, not motion */
    r.stage = f.stage;
}
void common(Renderer &r, Prog &p, const Tex &trace, int w, int h, const float jit[2]) {
    Gl &g = r.gl;
    g.UseProgram(p.id);
    u3(r, p, "u_eye", r.eye);
    g.UniformMatrix3fv(at(r, p, "u_cam"), 1, 1, r.cam);
    g.UniformMatrix4fv(at(r, p, "u_vp"), 1, 0, r.vp);
    g.UniformMatrix4fv(at(r, p, "u_pvp"), 1, 0, r.last_vp);
    u2(r, p, "u_px", (float)w, (float)h); u2(r, p, "u_tpx", (float)trace.w, (float)trace.h);
    u2(r, p, "u_jit", jit[0], jit[1]); uf(r, p, "u_crisp", r.crisp);
    const float lift[3] = {r.lift, r.top, r.mean}; u3(r, p, "u_lift", lift); ui(r, p, "u_fires", r.fires);
    if (r.fires) g.Uniform3fv(at(r, p, "u_torch"), r.fires, r.torch);
    ui(r, p, "u_nhud", r.nletters);
    if (r.nletters) g.Uniform4fv(at(r, p, "u_hud"), r.nletters, r.letters[0]);
    ui(r, p, "u_frame", (int)(r.frame & 0xFFFFF)); uf(r, p, "u_time", (float)std::fmod(r.last_now - r.started, 4096.0));
}
/* How large the world is drawn and how many rays light it. The world has the window's rows up to 1440, above that two thirds
 * of them or 1440, and every pixel of the window collects several pictures of it. In 24ths of that: the world, its rays.
 * The second step is where it starts. It gives way when the card needs longer than the time between two pictures leaves;
 * with room to spare it grows back. What was collected carries over from one size to the next, so no step shows.
 * The last two steps are for the slowest cards alone: half the size was not enough for them.
 * Scripted captures always get the same size. DLSS and FSR want one size and keep it: then only the rays give way. Where that
 * is not enough for 60 pictures a second, the world goes down one of their modes at a time, and comes back the same way. */
constexpr struct { int world, rays; } kLevels[] = {{36, 12}, {24, 12}, {24, 10}, {24, 8}, {21, 8}, {18, 8}, {16, 7}, {14, 7}, {12, 6}, {10, 6}, {8, 6}};
void sizes(Renderer &r, int w, int h, bool traced) {
    static const int world_rows = env_int("TK_LIGHT_WORLD", 0), ray_rows = env_int("TK_LIGHT_ROWS", 0), fixed = env_int("TK_LIGHT_LEVEL", -1);
    constexpr int kLast = (int)(sizeof kLevels / sizeof kLevels[0]) - 1, kHalf = kLast - 2;
    const int usual = std::min(h, std::max(1440, h * 2 / 3)), start = traced ? 1 : 3, best = traced && usual < h ? 0 : start;
    if (r.eased_h != h) { r.eased_h = h; r.tight = r.loose = 0; tkup::ease(0); }
    r.up = world_rows ? tkup::Choice{} : tkup::wanted(w, h);
    const float up = r.up.kind ? tkup::kRatio[r.up.quality] : 0;
    const auto rows = [&](int l) { return up > 0 ? std::max(1, (int)std::lround((float)h / up)) : std::min(h, usual * kLevels[l].world / 24); };
    if (r.level < 0 || r.level_traced != traced) { r.level = start; r.level_traced = traced; r.over = r.under = 0; r.settle = 90; }
    if (fixed >= 0) r.level = std::min(fixed, kLast);
    else if (psx_capture_requested()) r.level = start;
    else if (r.sized_sample != r.rep.sample) {
        // Missing GPU timestamps must not be counted as repeated slow frames.
        r.sized_sample = r.rep.sample;
        if (r.settle > 0) --r.settle;
        else {
            const float period = psx_presentation_gpu_period_ms(), budget = r.rep.budget_ms = period > 0 ? std::max(4.f, std::min(10.f, period * .8f)) : 10.f;
            const float ray = took(r, {"shadow", "bounce", "mirror", "history", "smooth", "air"}), window = took(r, {"steady", "cards", "tiles", "spray", "film"}), world = std::max(0.f, r.rep.gpu_ms - ray - window);
            const auto cost = [&](int l) { const float a = (float)rows(l) / (float)rows(r.level), b = a * (float)kLevels[l].rays / (float)kLevels[r.level].rays; return window + world * a * a + ray * b * b; };
            // Below half the size only a card that cannot hold 60 pictures a second goes, whatever the display's rate.
            const int last = cost(kHalf) > 10.f && !r.up.kind ? kLast : kHalf;
            // React faster to sustained severe overruns, but ignore a single hitch.
            const bool severe = r.rep.last_ms > budget * 1.35f && r.rep.gpu_ms > budget * 1.35f;
            r.over = r.rep.gpu_ms > budget && r.level < last ? r.over + (severe ? 3 : 1) : 0;
            r.under = r.level > best && cost(r.level - 1) < (r.level > kHalf ? 10.f : budget) * .85f ? r.under + 1 : 0;
            if (r.over > 30) {
                int l = r.level + 1;
                while (l < last && cost(l) > (l < kHalf ? budget : 10.f) * .93f) ++l;
                r.level = l; r.over = r.under = 0; r.settle = 45;
            } else if (r.under > 300) { --r.level; r.over = r.under = 0; r.settle = 45; }
            if (r.up.kind) {
                const int q = r.up.quality, gave = tkup::eased();
                const auto mode = [&](int to) { const float a = tkup::kRatio[q] / tkup::kRatio[to]; return window + (world + ray) * a * a; };
                r.tight = r.level >= kHalf && r.rep.gpu_ms > 10.f && q < TK_UP_ULTRA_PERFORMANCE && (float)h / tkup::kRatio[q + 1] >= 360.f && mode(q + 1) < r.rep.gpu_ms * .9f ? r.tight + (severe ? 3 : 1) : 0;
                r.loose = gave > 0 && mode(q - 1) < 8.f ? r.loose + 1 : 0;
                if (r.tight > 60 || r.loose > 600) { tkup::ease(gave + (r.tight > 60 ? 1 : -1)); r.tight = r.loose = r.over = r.under = 0; r.settle = 90; }
            }
        }
    }
    r.world_h = world_rows ? std::min(h, world_rows) : std::max(std::min(h, 360), rows(r.level));
    r.world_w = r.world_h == h ? w : (int)(((int64_t)r.world_h * w / h + 1) & ~(int64_t)1);
    if (up > 0) { r.world_h = rows(0); r.world_w = std::max(1, (int)std::lround((float)w / up)); }
    r.ray_h = ray_rows ? ray_rows : std::max(180, r.world_h * kLevels[r.level].rays / 24);
    r.ray_w = std::max(16, (int)((int64_t)r.ray_h * w / h));
    r.crisp = (float)r.world_h / (float)h;
}
float halton(uint32_t i, uint32_t b) { float f = 1, v = 0; for (; i; i /= b) { f /= (float)b; v += f * (float)(i % b); } return v; }
/* How far picture `frame` is shifted, in parts of the screen: every picture samples another spot of the pixel. */
void shift_of(uint64_t frame, int w, int h, int turns, float o[2]) {
    static const int still = env_int("TK_LIGHT_NOJITTER", 0);
    frame %= (uint64_t)turns;
    o[0] = still ? 0 : (halton((uint32_t)frame + 1, 2) - .5f) / (float)w; o[1] = still ? 0 : (halton((uint32_t)frame + 1, 3) - .5f) / (float)h;
}
constexpr float kEdgeWidth = 1.6f;      /* metres from the open edge of a set to its full light */
/* Finds the open edges of what is shown now, off this thread, and lets their dark come and go within a third of a second.
 * The wall between the camera and the fight is there, but the console does not draw its back: to the eye the floor ends there. */
void edges(Renderer &r, float dt, bool cut) {
    auto &e = r.edge; auto &g = r.gl;
    if (e.stage != r.newer->stage) {      /* another arena: nothing of the last one */
        e.stage = r.newer->stage; e.known.clear(); e.have = 0; e.snap = true;
        if (e.tex) { g.DeleteTextures(1, &e.tex); e.tex = 0; }
    }
    const V3 eye{r.eye[0], r.eye[1], r.eye[2]};
    std::vector<uint8_t> shown(r.arena->tris.size());
    uint64_t key = 1469598103934665603ull;
    const auto mix = [&key](uint64_t v) { key = (key ^ v) * 1099511628211ull; };
    for (size_t i = 0; i < shown.size(); ++i) {
        const MeshTri &t = r.arena->tris[i]; const V3 *c = &r.arena_p[i * 3];
        shown[i] = !t.semi && !(t.part < 64 && (r.arena_gone >> t.part & 1u)) && dot(cross(c[1] - c[0], c[2] - c[0]), eye - c[0]) < 0;
        mix(shown[i] | (uint64_t)(int64_t)std::lround(c[0].x * 50.f + c[1].y * 977.f + c[2].z * 7919.f) << 1);
    }
    e.want = key;
    const auto keep = [&e](uint64_t k, EdgeField &&f) { if (e.known.size() > 48) e.known.clear(); e.known[k] = std::move(f); };
    if (e.next.valid() && e.next.wait_for(std::chrono::seconds(0)) == std::future_status::ready) keep(e.next_is, e.next.get());
    auto at_ = e.known.find(key);
    e.snap = e.snap || cut;      /* another shot: no time to come in softly */
    if (at_ == e.known.end()) {
        if (!e.next.valid()) {
            std::vector<V3> niches;
            const Rig &rig = rig_for(r.newer->stage);
            for (int i = 0; rig.stage == 13 && i < rig.count; ++i) if (rig.lights[i].flicker == Flicker::Flame) niches.push_back(rig.lights[i].pos);
            e.next_is = key; e.next = std::async(std::launch::async, find_edges, r.arena_p, std::move(shown), std::move(niches));
        }
        at_ = e.known.find(e.have);      /* meanwhile on towards the last one */
        if (at_ == e.known.end()) return;
        key = e.have;
    } else if (e.snap) { cut = true; e.snap = false; }
    const EdgeField &f = at_->second;
    if (f.away.empty()) return;
    const bool other = !e.tex || e.n[0] != f.n[0] || e.n[1] != f.n[1] || e.n[2] != f.n[2] || e.lo.x != f.lo.x || e.lo.y != f.lo.y || e.lo.z != f.lo.z;
    if (!other && e.have == key && e.still && !cut) return;
    if (other) {
        if (e.tex) g.DeleteTextures(1, &e.tex);
        std::memcpy(e.n, f.n, sizeof e.n); e.lo = f.lo; e.cell = f.cell;
        g.GenTextures(1, &e.tex); g.ActiveTexture(0x84C0); g.BindTexture(TEX3D, e.tex);
        g.TexStorage3D(TEX3D, 1, 0x8229, e.n[0], e.n[1], e.n[2]);
        g.TexParameteri(TEX3D, 0x2801, 0x2601); g.TexParameteri(TEX3D, 0x2800, 0x2601);
        for (const GLenum k : {0x2802u, 0x2803u, 0x8072u}) g.TexParameteri(TEX3D, k, 0x812F);
        e.now.assign(f.away.begin(), f.away.end());
    }
    e.have = key;
    const float k = cut ? 1.f : std::min(1.f, dt * 9.f);
    static std::vector<uint8_t> px; px.resize(e.now.size());
    const uint8_t *to = f.away.data(); float *now = e.now.data(); uint8_t *o = px.data(); int far_ = 0;      /* one straight line, so that the compiler does many at once */
    for (size_t i = 0, n = px.size(); i < n; ++i) { const float d = (float)to[i] - now[i]; const bool there = std::fabs(d) < .6f; now[i] = there ? (float)to[i] : now[i] + d * k; far_ |= !there; o[i] = (uint8_t)(int)(now[i] + .5f); }
    e.still = !far_;
    g.ActiveTexture(0x84C0); g.BindTexture(TEX3D, e.tex); g.PixelStorei(0x0CF5, 1);
    g.TexSubImage3D(TEX3D, 0, 0, 0, 0, e.n[0], e.n[1], e.n[2], 0x1903, U8, px.data());
    g.PixelStorei(0x0CF5, 4); g.BindTexture(TEX3D, 0);
}
void edges_to(Renderer &r, Prog &p, int unit) {
    const auto &e = r.edge;
    uf(r, p, "u_edge_w", e.tex ? kEdgeWidth : 0.f); sampler(r, p, "u_edge", unit, e.tex, TEX3D);
    u4(r, p, "u_edge_at", e.lo.x, e.lo.y, e.lo.z, e.cell); const float n[3] = {(float)e.n[0], (float)e.n[1], (float)e.n[2]}; u3(r, p, "u_edge_n", n);
}
/* The console takes the light from most sets while a kill move runs, but not from every wall: how much brighter than ours they stay there. */
float kill_walls(int stage) { return stage == 6 ? 2.6f : stage == 4 ? 3.6f : 0.f; }
/* Where the console has drawn a spike or a limb's trail, in parts of the picture: a way, and how wide it is in parts of the
 * height. Its own pixels are shown past the set and in the cracks of it, and flat ones pass for letters: there they would
 * stand as sticks and boxes. */
void sticks(Renderer &r, const LightFrame &a, const LightFrame &b, float t, float width) {
    LightFrame mid; float vp[16]; clip_matrix(t >= 0 && between(a, b, t, mid) ? mid : b, width, 90.f, vp);
    constexpr int kMost = (int)(sizeof r.wide / sizeof r.wide[0]); int &n = r.sticks; n = 0;
    for (const LightFrame *m : {&b, t >= 0 && &a != &b ? &a : nullptr}) if (const auto f = m ? tkfx::frame(m->flip) : nullptr) for (const tkfx::Band &q : f->bands) {
        if (n == kMost) return;
        if (fx_band(q) == Beam) continue;
        float c[2][3];
        for (int e = 0; e < 2; ++e) { const V3 p = (q.at[e] + q.at[2 + e]) * .5f; for (int k = 0; k < 3; ++k) { const int row = k < 2 ? k : 3; c[e][k] = vp[row] * p.x + vp[4 + row] * p.y + vp[8 + row] * p.z + vp[12 + row]; } }
        constexpr float kNear = .10f; if (c[0][2] < kNear && c[1][2] < kNear) continue;
        for (int e = 0; e < 2; ++e) if (c[e][2] < kNear) { const float *o = c[1 - e], x = (kNear - c[e][2]) / (o[2] - c[e][2]); for (int k = 0; k < 3; ++k) c[e][k] += (o[k] - c[e][k]) * x; }
        const V3 u = q.at[0] - q.at[2], v = q.at[1] - q.at[3];
        for (int e = 0; e < 2; ++e) for (int k = 0; k < 2; ++k) r.way[n][e * 2 + k] = c[e][k] / c[e][2] * .5f + .5f;
        r.wide[n++] = .5f * std::sqrt(std::max(dot(u, u), dot(v, v))) * std::sqrt(vp[1] * vp[1] + vp[5] * vp[5] + vp[9] * vp[9]) * .5f / std::min(c[0][2], c[1][2]) * 1.2f + .008f;      /* the console draws in whole pixels of its own */
    }
}
void sticks_to(Renderer &r, Prog &p) { ui(r, p, "u_sticks", r.sticks); if (r.sticks) { r.gl.Uniform4fv(at(r, p, "u_way"), r.sticks, r.way[0]); r.gl.Uniform1fv(at(r, p, "u_wide"), r.sticks, r.wide); } }
/* What the console drew comes first, at the window's size and at the world's: the gore pass looks at it too. */
bool take_in(Renderer &r, const PsxTitleLightDraw &d, bool traced, int stage_) {
    Gl &g = r.gl;
    sizes(r, d.w, d.h, traced);
    const int w = r.world_w, h = r.world_h;
    if (!texture(r, r.whole, d.w, d.h, R32F, false) || !texture(r, r.seen, w, h, R32F, false) || !texture(r, r.scene, w, h, RGBA8, true)) { fail(r, "Out of video memory. Using screen-space lighting."); return false; }
    if (r.query_on) stamp(r, nullptr);
    stamp(r, "seen");
    shift_of(r.frame + 1, w, h, r.up.kind ? tkup::turns(r.up.quality) : 32, r.jit);
    g.BindVertexArray(r.vao);
    g.Disable(0x0BE2); g.Disable(0x0C11); g.Disable(0x0B44); g.Disable(DEPTHT); g.ColorMask(1, 1, 1, 1);
    const float still[2] = {};
    into(r, r.whole);
    common(r, r.prep, r.whole, d.w, d.h, still);
    sampler(r, r.prep, "u_scene", 0, d.scene_tex); sampler(r, r.prep, "u_depth", 1, d.depth_tex); sampler(r, r.prep, "u_mask", 2, d.mask_tex);
    sticks_to(r, r.prep); ui(r, r.prep, "u_marks", d.mask_tex != 0); ui(r, r.prep, "u_lava", stage_ == 14);
    full(r);
    const GLenum two[2] = {COLOR0, COLOR0 + 1};
    into(r, r.scene);
    g.FramebufferTexture2D(FBO, COLOR0 + 1, TEX2D, r.seen.id, 0); g.DrawBuffers(2, two);
    common(r, r.inner, r.seen, w, h, r.jit);
    sampler(r, r.inner, "u_scene", 0, d.scene_tex); sampler(r, r.inner, "u_whole", 1, r.whole.id);
    full(r);
    g.DrawBuffers(1, two); g.FramebufferTexture2D(FBO, COLOR0 + 1, TEX2D, 0, 0);
    stamp(r, "guts");
    for (int u = 2; u >= 0; --u) { g.ActiveTexture(0x84C0u + (GLenum)u); g.BindTexture(TEX2D, 0); }
    g.BindVertexArray(0); g.UseProgram(0);
    d.bind_window();
    return true;
}

/* What a kill move's lens keeps sharp: a metre and a half round the two, and the depth of every limb one can see, however far
 * it has flown. (The film spares their pixels anyway; this is the floor and the wall beside them.) Hidden parts lie anywhere. */
void focus(Renderer &r, const LightFrame &f, const V3 &mid, float k) {
    const auto deep = [&f](const V3 &p) { return f.view[6] * p.x + f.view[7] * p.y + f.view[8] * p.z + f.view_t[2]; };
    float lo = deep(mid) - 1.5f, hi = lo + 3.f;
    for (int s = 0; s < kSlots; ++s) if (const Body &b = r.body_[s]; b.live && b.drawn && b.mesh) for (size_t i = 0; i < b.p.size(); i += 37) {
        const unsigned part = b.mesh->tris[i / 3].part; if (part < 32 && (f.actor[s].hidden >> part & 1u)) continue;
        const float z = deep(b.p[i]); if (z < .2f || z > 14.f) continue;
        lo = std::min(lo, z - .35f); hi = std::max(hi, z + .35f);
    }
    r.sharp[0] += (lo - r.sharp[0]) * k; r.sharp[1] += (hi - r.sharp[1]) * k;
}

/* Every limb as a rod with a thickness: what stands over a spot of the floor takes light from it. The rays know that too, but four
 * or eight lamps wash each other's shadows out, and the fighters seemed to hover where 1998 had put a dark patch under each. */
void limbs_to(Renderer &r, Prog &p, const LightFrame &f, float strength) {
    constexpr int kMost = 64; static_assert(kSlots == 4);
    float rod[kMost * 2][4], man[kSlots][4] = {}; GLint from[kSlots + 1] = {}; int n = 0;
    for (int s = 0; s < kSlots; ++s) {
        from[s] = n; const Body &b = r.body_[s];
        if (!b.live || !b.drawn || !b.mesh || b.p.size() < 3 || strength <= 0) continue;
        struct Part { V3 sum{0, 0, 0}, a{0, 0, 0}, b{0, 0, 0}; float da = -1, db = -1, wide = 0; int count = 0; } part[32];
        const auto each = [&](const auto &use) { for (size_t i = 0; i + 2 < b.p.size(); i += 3) { const unsigned k = b.mesh->tris[i / 3].part; if (k < 32 && !(f.actor[s].hidden >> k & 1u)) for (size_t j = i; j < i + 3; ++j) use(part[k], b.p[j]); } };
        each([](Part &q, const V3 &v) { q.sum = q.sum + v; ++q.count; });
        for (Part &q : part) if (q.count) q.sum = q.sum * (1.f / (float)q.count);
        /* the far ends, and by two in a hundred: of two that lie equally far the first one stays, or the rod would jump */
        each([](Part &q, const V3 &v) { const V3 d = v - q.sum; const float k = dot(d, d); if (k > q.da * 1.02f) { q.da = k; q.a = v; } });
        each([](Part &q, const V3 &v) { const V3 d = v - q.a; const float k = dot(d, d); if (k > q.db * 1.02f) { q.db = k; q.b = v; } });
        const auto axis = [](const Part &q) { return normalize(q.b - q.a, V3{0, 1, 0}); };
        each([&](Part &q, const V3 &v) { const V3 u = axis(q), d = v - q.sum, e = d - u * dot(d, u); q.wide += std::sqrt(dot(e, e)); });
        V3 mid{0, 0, 0}; const int first = n;
        for (const Part &q : part) if (q.count && n < kMost) {
            const V3 u = axis(q); const float w = std::clamp(q.wide / (float)q.count, .02f, .32f), h = std::max(0.f, std::sqrt(std::max(q.db, 0.f)) * .5f - w);
            const V3 m = (q.a + q.b) * .5f, a = m - u * h, c = m + u * h;
            const float x[8] = {a.x, a.y, a.z, w, c.x, c.y, c.z, 0}; std::memcpy(rod[n * 2], x, sizeof x); mid = mid + m; ++n;
        }
        if (n == first) continue;
        mid = mid * (1.f / (float)(n - first)); float far_ = 0;
        for (int i = first; i < n; ++i) for (int e = 0; e < 2; ++e) { const V3 d = V3{rod[i * 2 + e][0], rod[i * 2 + e][1], rod[i * 2 + e][2]} - mid; far_ = std::max(far_, std::sqrt(dot(d, d))); }
        const float x[4] = {mid.x, mid.y, mid.z, far_ + 1.7f}; std::memcpy(man[s], x, sizeof x);
    }
    from[kSlots] = n;
    r.gl.Uniform4fv(at(r, p, "u_man"), kSlots, man[0]);
    r.gl.Uniform4i(at(r, p, "u_from"), from[0], from[1], from[2], from[3]); ui(r, p, "u_rods", n); uf(r, p, "u_under", strength);
    if (n) r.gl.Uniform4fv(at(r, p, "u_rod"), n * 2, rod[0]);
}

bool draw(Renderer &r, const PsxTitleLightDraw &window, const LightFrame &f, const Look &look) {
    Gl &g = r.gl;
    /* Up to the steady picture everything has the world's size. */
    PsxTitleLightDraw d = window;
    inner(d);
    const int w = d.w, h = d.h, W = window.w, H = window.h, tw = r.ray_w, th = r.ray_h;
    const int cur = r.flip ^= 1, old = cur ^ 1;
    bool ok = texture(r, r.g_n, w, h, RGBA16, false) && texture(r, r.g_a, w, h, RGBA8, false) && texture(r, r.g_m, w, h, RGBA8, false) && texture(r, r.g_v, w, h, RGBA16F, false) &&
              texture(r, r.g_z, w, h, R32F, false) && texture(r, r.far_, w / 2, h / 2, R32F, false, 3) && texture(r, r.g_g, w, h, RGBA8, false) && texture(r, r.lit, w, h, R11G11B10F, true) && texture(r, r.g_d, w, h, DEPTH32F, false) && texture(r, r.todo, w, h, R16I, false) && texture(r, r.hdr, w, h, RGBA16F, true) && texture(r, r.steady[0], W, H, RGBA16F, true) &&
              texture(r, r.steady[1], W, H, RGBA16F, true) && texture(r, r.lens, W, H, RGBA16F, true) && texture(r, r.busy[0], (W + 47) / 48, (H + 47) / 48, RGBA16F, false) && texture(r, r.busy[1], (W + 47) / 48, (H + 47) / 48, RGBA16F, false) && texture(r, r.expo, 1, 1, RGBA16F, false);
    const bool resized = r.full_w != W || r.full_h != H || !r.has_last || !r.t0[old].id;
    r.full_w = W; r.full_h = H;
    ok = ok && texture(r, r.t0[cur], tw, th, RGBA32F, false) && texture(r, r.mist[cur], std::max(8, tw / 2), std::max(8, th / 2), RGBA16F, true);
    for (Tex &t : r.hist[cur]) ok = ok && texture(r, t, tw, th, RGBA16F, false);
    for (int i = 0; i < 2; ++i) for (Tex &t : r.tmp[i]) ok = ok && texture(r, t, tw, th, RGBA16F, false);
    ok = ok && texture(r, r.t1, tw, th, RGBA16F, false) && texture(r, r.t2, tw, th, RGBA16F, false);
    for (Tex &t : r.raw) ok = ok && texture(r, t, tw, th, RGBA16F, false);
    for (int i = 0; i < kGlow && ok; ++i) ok = texture(r, r.glow[i], std::max(2, w >> (i + 1)), std::max(2, h >> (i + 1)), R11G11B10F, true) && texture(r, r.glow_b[i], std::max(2, w >> (i + 1)), std::max(2, h >> (i + 1)), R11G11B10F, true);
    if (!ok) { fail(r, "Out of video memory. Using screen-space lighting."); return false; }
    r.rep.world_w = w; r.rep.world_h = h; r.rep.trace_w = tw; r.rep.trace_h = th;

    Cut cut{};
    camera(r, f, (float)d.width, cut);
    r.show = tk_frame_shown(d.tag, d.between);
    if ((r.newer && r.newer->rite.is == Rite::Earning) || (r.mix >= 0 && r.older && r.older->rite.is == Rite::Earning)) r.show = 1;      /* there the game throws its set from dark to bright and back with every tick, for want of lamps: ours do that */
    r.nletters = tk_frame_letters(f.flip, r.letters);
    for (int i = 0; i < r.nletters; ++i) { float *b = r.letters[i], y = 1.f - b[3]; b[3] = 1.f - b[1]; b[1] = y; }
    const bool reset = cut.reset || resized;
    if (reset) std::memcpy(r.last_vp, r.vp, sizeof r.vp);
    ++r.frame;
    const float *const jit = r.jit, still[2] = {};
    const float dt = (float)std::max(0.0, std::min(.1, d.now - r.last_now));
    r.last_now = d.now;
    edges(r, dt, cut.reset || cut.jump);
    const Tex &size = r.t0[cur];
    const float matte = look.traced ? .52f : look.reflect >= 2 ? .34f : look.reflect == 1 ? .20f : 0.f;
    const Rig &rig = rig_for(f.stage);

    /* lamps, and a hard white eye on a kill move */
    float lb[(kMaxLights + 12) * 16] = {};
    int nl = 0;
    const auto lamp = [&](const Light &l, float k) {
        if (nl >= kMaxLights + 12) return;
        float *v = lb + nl++ * 16;
        const V3 q = normalize(l.dir, V3{0, -1, 0});
        const float a[16] = {l.pos.x, l.pos.y, l.pos.z, l.radius, l.rgb[0] * k, l.rgb[1] * k, l.rgb[2] * k, l.haze, q.x, q.y, q.z, l.outer, l.inner, l.range, 0, 0};
        std::memcpy(v, a, sizeof a);
    };
    burn(r);
    rite_now(r, look.calm, dt, cut.reset);
    for (r.fires = 0; r.gas && r.drift && r.fires < rig.count && r.fires < 8 && rig.lights[r.fires].flicker == Flicker::Flame; ++r.fires) {
        const int i = r.fires; const V3 &p = rig.lights[i].pos;
        std::memcpy(&r.torch[i * 3], &p, 12);
        /* A kill move's camera backs into a torch now and then: its fire gives way, its light stays. */
        const float dx = p.x - r.eye[0], dz = p.z - r.eye[2], near_ = std::clamp((std::sqrt(dx * dx + dz * dz) - 1.9f) / 1.0f, 0.f, 1.f);
        const float foot[4] = {p.x, p.y - kFoot, p.z, r.lit_torch[i] ? near_ * near_ * (3 - 2 * near_) * gutter(r, i, look.calm) : 0.f};
        std::memcpy(&r.foot[i * 4], foot, sizeof foot);
        r.moment[i] = (float)std::fmod((d.now - r.started) * 30. * (.92 + .035 * (i * 3 % 5)) + i * 24.77, (double)tklayer::kLoop);
    }
    for (int i = 0; i < rig.count && i < kMaxLights; ++i) {
        Light l = rig.lights[i];
        float k = flicker(l, i, d.now - r.started, look.calm);
        if (i < r.fires) {                    /* the lamp is the flame one sees: as bright, and where its middle is */
            float b[3]; lick(r, i, b);
            const float move = look.calm ? .2f : 1.f;
            k = 1 + (b[0] - 1) * .85f * move;
            l.pos = l.pos + V3{b[1] * rig.fire[0] * .7f, (b[2] - r.mid_high) * rig.fire[1], b[1] * rig.fire[0] * .7f} * move;
            if (rig.stage == 13) {            /* a fire on the camera's side is not shown: it must not light the cut end of the last wall */
                const float e = (l.pos.x * r.eye[0] + l.pos.z * r.eye[2]) / std::max(.01f, std::sqrt((l.pos.x * l.pos.x + l.pos.z * l.pos.z) * (r.eye[0] * r.eye[0] + r.eye[2] * r.eye[2])));
                const float s = std::clamp((e + .2f) / .5f, 0.f, 1.f);
                k *= 1 - .85f * s * s * (3 - 2 * s);
            }
        }
        lamp(l, l.power * k * (1 - .50f * look.finisher) * (i < r.fires ? gutter(r, i, look.calm) : 1 - .88f * r.rite.dim));
    }
    /* A burning body is the light of the room; the eye above steps back. */
    const tkgore::GoreLayers *const burnt = tkgore::gore_layers();
    const float alight = burnt ? std::min(1.f, burnt->fire[3] * 12.f) : 0.f;
    V3 mid{0, 1, 0};
    if (look.finisher > .01f) {
        int n = 0; V3 sum{0, 0, 0}; float high = 1.8f;
        for (int s = 0; s < kSlots; ++s) {
            const Body &b = r.body_[s];
            if (!b.live || !b.drawn || !b.mesh) continue;
            for (size_t i = 0; i < b.p.size(); i += 97) {
                const unsigned part = b.mesh->tris[i / 3].part;
                if (part < 32 && (f.actor[s].hidden >> part & 1u)) continue;
                sum = sum + b.p[i]; high = std::max(high, b.p[i].y); ++n;
            }
        }
        if (n) mid = sum * (1.f / (float)n);
        focus(r, f, mid, cut.reset || cut.jump || look.finisher < .05f ? 1.f : (1.f - std::exp(-dt * 9.f)));
        r.high = cut.jump || look.finisher < .05f ? high : r.high + (high - r.high) * (1.f - std::exp(-dt * 6.f));
        const float accent = tkfinish::key(f.rite.move_id, f.rite.move_frame, look.calm);
        const float up = std::max(5.4f, r.high + 3.2f), away = up - r.high;       /* no closer to a body that is held or thrown high */
        Light eye_{{mid.x + 1.3f, up, mid.z + .8f}, .24f, {1.f, .89f, .74f}, 1, normalize(V3{-1.3f, 1.f - up, -.8f}), .88f, .985f, up + 8, 1.6f, Flicker::Steady};
        lamp(eye_, std::min(11.f, .95f * away * away) * (1.f + accent) * look.finisher * (1 - .62f * alight) * (1 - .82f * std::max(r.rite.dim, r.rite.glow)) * (r.rite.brief ? 1 - .60f * r.rite.charge : 1.f));      /* keep the charge lighting visible on polished steel */
    }
    FxLamp glare[3]; int glares = 0;
    r.fx_dt = dt;
    if (r.fx.id) {
        fx_follow(r, r.mix, cut.reset); glares = fx_build(r, look.calm, glare); tkfx::set_drawn(r.newer->flip);
        for (const FxLamp &q : glare) if (q.power > .02f) lamp(Light{q.at, q.radius, {q.rgb[0], q.rgb[1], q.rgb[2]}, 1, V3{0, -1, 0}, -2, 0, &q == glare ? 11.f : 2.7f, 1.f, Flicker::Steady}, q.power);      /* a fire lights the room; a blow or a spark the two who are in it, not the far end of the set */
    }
    rite_lamps(r, look.calm, lamp);
    {
        /* What an earlier picture showed: read when it has come, never waited for. */
        uint32_t *v = r.flash_v; const uint32_t none[9] = {0, 0, 0, 0, 0, 0, 0, 0, r.frame};      /* the last word comes back with the others: whose they are */
        if (cut.reset) std::memset(r.flash_v, 0, sizeof r.flash_v);
        if (r.notes.mem) { uint32_t is[9]; std::memcpy(is, r.notes.mem + kNoteTold + (size_t)r.told_at * 64, sizeof is); if (is[8] && is[8] == r.told_is[r.told_at]) std::memcpy(v, is, sizeof r.flash_v); }
        else if (void *&done = r.told[r.told_at]) {
            const GLenum e = g.ClientWaitSync(done, 0, 0);
            if (e == 0x911A || e == 0x911C) { g.BindBuffer(0x8F36, r.b_told[r.told_at]); g.GetBufferSubData(0x8F36, 0, sizeof r.flash_v, v); }
            g.DeleteSync(done); done = nullptr;
        }
        g.BindBuffer(SSBO, r.b_flash); g.BufferSubData(SSBO, 0, sizeof none, none);
        /* Whatever burns or flashes in front of the set lights the room: how large it is in
         * square metres, where, and its own colour. */
        Flash &q = r.flash;
        const float focal = std::sqrt(r.vp[1] * r.vp[1] + r.vp[5] * r.vp[5] + r.vp[9] * r.vp[9]) * .5f * (float)h;
        const float area = v[0] ? (float)v[4] / 60.f * 64.f / std::max(1.f, focal * focal) : 0.f;
        const float top = (float)std::max(v[5], std::max(v[6], v[7]));
        const float want = !glares && area > .004f && top > 0 ? std::min(9.f, 8.f * std::pow(area, .75f)) * (look.calm ? .35f : 1.f) : 0.f;
        if (cut.reset) q = {};
        if (want > 0) {
            const V3 at{(float)v[1] / (float)v[0] / 32.f - 16.f, (float)v[2] / (float)v[0] / 32.f - 16.f + .22f, (float)v[3] / (float)v[0] / 32.f - 16.f};
            const float k = q.power < .05f ? 1.f : .45f;
            q.at = q.at + (at - q.at) * k;
            for (int i = 0; i < 3; ++i) q.rgb[i] += ((float)v[5 + i] / top - q.rgb[i]) * k;
        }
        q.power += (want - q.power) * (want > q.power ? .75f : .35f);
        if (q.power > .03f && !glares) {
            V3 at = q.at;
            float lick = 1;
            if (alight > 0) {
                const V3 body{burnt->fire[0], burnt->fire[1] + .45f, burnt->fire[2]};
                const float t = look.calm ? 0.f : (float)std::fmod(d.now - r.started, 512.0);
                at = at + (body - at) * (.6f * alight) + V3{.05f * std::sin(t * 7.3f), .06f * std::sin(t * 9.1f + 1), .05f * std::sin(t * 6.1f + 2)} * alight;
                lick = 1 + alight * (.9f + .16f * std::sin(t * 11.7f) + .11f * std::sin(t * 19.3f + 1.3f) + .07f * std::sin(t * 31.f));
            }
            const float fire[3] = {1.f, .42f, .115f};
            Light l{at, .16f + .26f * alight, {}, 1, V3{0, -1, 0}, -2, 0, 9 + 3 * alight, 1.f, Flicker::Steady};
            for (int i = 0; i < 3; ++i) l.rgb[i] = q.rgb[i] + (fire[i] - q.rgb[i]) * alight;
            lamp(l, std::max(q.power, 10.f * alight * std::min(1.f, q.power * 2.f)) * lick);
        }
    }
    g.BindBuffer(SSBO, r.b_light);
    g.BufferSubData(SSBO, 0, sizeof lb, lb);
    stamp(r, "send");
    room(r);
    g.BindBufferBase(SSBO, 0, r.b_node); g.BindBufferBase(SSBO, 1, r.b_tri); g.BindBufferBase(SSBO, 2, r.b_uv); g.BindBufferBase(SSBO, 3, r.b_light); g.BindBufferBase(SSBO, 4, r.b_probe);

    const auto groups = [&](const Tex &t) { g.DispatchCompute(((GLuint)t.w + 7) / 8, ((GLuint)t.h + 7) / 8, 1); g.MemoryBarrier(0x28); };
    /* surfaces */
    stamp(r, "arena");
    g.BindBufferBase(SSBO, 5, r.b_flash);
    const float zero[4] = {}, one[1] = {1.f};
    g.BindFramebuffer(FBO, r.fbo_g);
    {   /* where a map opens what the console painted shut */
        const GLint none[4] = {};
        for (GLenum i = 1; i < 6; ++i) g.FramebufferTexture2D(FBO, COLOR0 + i, TEX2D, 0, 0);
        g.FramebufferTexture2D(FBO, COLOR0, TEX2D, r.todo.id, 0); g.FramebufferTexture2D(FBO, 0x8D00, TEX2D, 0, 0);
        const GLenum one_ = COLOR0; g.DrawBuffers(1, &one_); g.ClearBufferiv(COLORBUF, 0, none);
    }
    const Tex *mrt[6] = {&r.g_n, &r.g_a, &r.g_m, &r.g_v, &r.g_z, &r.g_g};
    GLenum bufs[6];
    for (int i = 0; i < 6; ++i) { g.FramebufferTexture2D(FBO, bufs[i] = COLOR0 + (GLenum)i, TEX2D, mrt[i]->id, 0); }
    g.FramebufferTexture2D(FBO, 0x8D00, TEX2D, r.g_d.id, 0);
    g.DrawBuffers(6, bufs);
    if (!r.whole_fbo && g.CheckFramebufferStatus(FBO) != 0x8CD5) { fail(r, "Lighting surfaces failed. Using screen-space lighting."); return false; }
    r.whole_fbo = true;
    for (int i = 0; i < 6; ++i) g.ClearBufferfv(COLORBUF, i, zero);
    g.DepthMask(1); g.ClearBufferfv(DEPTHBUF, 0, one);
    g.Enable(DEPTHT); g.DepthFunc(0x0203);
    g.Viewport(0, 0, w, h);
    const bool shut = f.stage == 6 || f.stage == 8 || f.stage == 9;      /* closed rooms: a hole in a picture is only black paint, a gap in the set only a joint */
    const auto surface = [&](Prog &p, const Shape &s, bool body, float mark = 0) {
        common(r, p, size, w, h, jit);
        image(r, 5, r.todo, R16I);
        sampler(r, p, "u_scene", 0, d.scene_tex); sampler(r, p, "u_depth", 1, r.seen.id);
        ui(r, p, "u_body", body); uf(r, p, "u_mark", mark); ui(r, p, "u_ownfx", r.fx.id != 0); ui(r, p, "u_half", d.between >= 0 && !d.own_depth); ui(r, p, "u_side", -1);
        u2(r, p, "u_post", look.brightness, look.gamma);
        uf(r, p, "u_baked", body ? kBodyPaint : rig.baked); uf(r, p, "u_wetfloor", body ? 0.f : rig.wet); ui(r, p, "u_shut", !body && shut && f.stage != 9 /* its wall has a doorway, the door hangs behind it */); uf(r, p, "u_show", r.show); uf(r, p, "u_alight", body ? alight : 0.f);
        sampler(r, p, "u_grain", 7, r.grain, TEXARR); if (r.grain) g.Uniform1fv(at(r, p, "u_grain_m"), GRAINS, kGrainM);
        g.BindVertexArray(s.vao);
        for (const Run &q : s.runs) {
            const Image *m = q.image >= 0 ? &r.images[(size_t)q.image] : nullptr;
            ui(r, p, "u_has", (m ? 1 : 0) | (m && m->nrm ? 2 : 0) | (m && m->bare ? 4 : 0));
            sampler(r, p, "u_alb", 2, m ? m->alb : 0); sampler(r, p, "u_nrm", 3, m ? m->nrm : 0); sampler(r, p, "u_mat", 4, m ? m->mat : 0); sampler(r, p, "u_gain", 5, m ? m->gain : 0); sampler(r, p, "u_bare", 6, m ? m->bare : 0);
            u2(r, p, "u_texels", m ? (float)m->src_w : 1.f, m ? (float)m->src_h : 1.f);
            ui(r, p, "u_near", !r.grain ? -1 : body && (!m || m->grain != MEAT) ? 99 : m ? m->grain : -1);
            uf(r, p, "u_relief", m ? m->relief : 0.f); ui(r, p, "u_kind", debug_view() == 12 ? -12 : m ? m->kind : 0);
            g.DrawArrays(4, q.first, q.count);
        }
    };
    if (!r.arena_shape.runs.empty() && !r.fx.id) surface(r.mesh, r.arena_shape, false);      /* counts the light in front of every wall, hidden ones too */
    else if (!r.arena_shape.runs.empty()) {      /* first what stands in front, then only that in full: half of the set lies behind the other half */
        g.ColorMask(0, 0, 0, 0); surface(r.deep, r.arena_shape, false);
        g.ColorMask(1, 1, 1, 1); g.DepthMask(0); g.DepthFunc(0x0202); surface(r.front, r.arena_shape, false);
        g.DepthMask(1); g.DepthFunc(0x0203);
    }
    stamp(r, "fighters");
    for (const Body &b : r.body_) if (b.drawn && !b.shape.runs.empty()) surface(r.mesh, b.shape, true, r.rite.rim > 0 && &b == &r.body_[r.rite.slot] ? .06f : 0.f);      /* as the disc has them */
    g.MemoryBarrier(0x200); g.BindBuffer(0x8F36, r.b_flash); g.BindBuffer(0x8F37, r.notes.mem ? r.notes.buf : r.b_told[r.told_at]);
    if (r.notes.mem) { g.CopyBufferSubData(0x8F36, 0x8F37, 0, (ptrdiff_t)(kNoteTold + (size_t)r.told_at * 64), 36); r.told_is[r.told_at] = r.frame; }
    else { g.CopyBufferSubData(0x8F36, 0x8F37, 0, 0, 32); r.told[r.told_at] = g.FenceSync(0x9117, 0); }
    r.told_at = (r.told_at + 1) % 3;
    stamp(r, "mend");
    g.Disable(DEPTHT);
    g.DrawBuffers(1, bufs);
    g.BindVertexArray(r.vao);
    {
        g.BindFramebuffer(FBO, 0);           /* nothing below may write what is still attached */
        Prog &p = r.find;
        common(r, p, size, w, h, jit);
        sampler(r, p, "u_depth", 0, r.seen.id); sampler(r, p, "u_z", 1, r.g_z.id); sampler(r, p, "u_scene", 2, d.scene_tex); ui(r, p, "u_shut", shut);
        g.MemoryBarrier(0x20);
        image(r, 0, r.todo, R16I, RW);
        groups(r.g_z);
        Prog &q = r.mend;
        common(r, q, size, w, h, jit);
        uf(r, q, "u_show", r.show); sticks_to(r, q);
        sampler(r, q, "u_do", 0, r.todo.id); sampler(r, q, "u_scene", 1, d.scene_tex); sampler(r, q, "u_depth", 2, r.seen.id);
        image(r, 0, r.g_n, RGBA16, RW); image(r, 1, r.g_a, RGBA8, RW); image(r, 2, r.g_m, RGBA8, RW); image(r, 3, r.g_v, RGBA16F, RW); image(r, 4, r.g_z, R32F, RW);
        groups(r.g_z);
    }
    stamp(r, "gore");
    const tkgore::GoreLayers *gore = tkgore::gore_layers();
    if (gore && (gore->w != w || gore->h != h)) gore = nullptr;
    if (gore) {
        Prog &p = r.gore;
        common(r, p, size, w, h, jit);
        sampler(r, p, "u_gn", 0, gore->normal); sampler(r, p, "u_gm", 1, gore->surface); sampler(r, p, "u_gf", 2, gore->flesh); sampler(r, p, "u_gz", 3, gore->solid); sampler(r, p, "u_gv", 4, gore->moved); uf(r, p, "u_show", r.show);
        image(r, 0, r.g_n, RGBA16, RW); image(r, 1, r.g_a, RGBA8, RW); image(r, 2, r.g_m, RGBA8, RW); image(r, 3, r.g_v, RGBA16F, RW); image(r, 4, r.g_z, R32F, RW);
        groups(r.g_z);
    }
    stamp(r, "shine");
    {
        Prog &p = r.shine;
        into(r, r.lit);
        common(r, p, size, w, h, jit);
        sampler(r, p, "u_g", 0, r.g_g.id); sampler(r, p, "u_z", 1, r.g_z.id);
        full(r);
    }
    stamp(r, "probes");

    /* paths */
    float glo[3], gstep[3];
    {
        const float lo[3] = {std::max(r.lo.x, -6.5f), std::max(r.lo.y, -1.f), std::max(r.lo.z, -8.f)}, hi[3] = {std::min(r.hi.x, 6.5f), std::min(r.hi.y, 5.2f), std::min(r.hi.z, 6.5f)};
        for (int k = 0; k < 3; ++k) { const float in = .12f * std::min(1.f, hi[k] - lo[k]); glo[k] = lo[k] + in; gstep[k] = std::max(.05f, (hi[k] - lo[k] - 2 * in) / (float)(kProbes[k] - 1)); }
    }
    const auto lights = [&](Prog &p) { ui(r, p, "u_nlights", nl); u3(r, p, "u_ambient", rig.ambient); uf(r, p, "u_emission", rig.emission); rite_floor(r, p); };
    const auto rays = [&](Prog &p) {
        lights(p);
        g.Uniform2i(at(r, p, "u_roots"), r.arena_tree.order.empty() ? -1 : 0, r.actor_tree.order.empty() ? -1 : (int)r.arena_tree.nodes.size());
        sampler(r, p, "u_talb", 8, r.talb, TEXARR); sampler(r, p, "u_tmat", 9, r.tmat, TEXARR);
        u3(r, p, "u_glo", glo); u3(r, p, "u_gstep", gstep); g.Uniform3i(at(r, p, "u_gn"), kProbes[0], kProbes[1], kProbes[2]);
    };
    {
        const bool fresh = r.probe_arena != r.arena_shape.serial || cut.reset;
        if (fresh) { r.probe_arena = r.arena_shape.serial; r.probe_fresh = 6; }
        const GLuint n = (GLuint)(kProbes[0] * kProbes[1] * kProbes[2]);
        for (int k = r.probe_fresh > 0 ? 6 : 1; k > 0; --k) {
            for (Prog *p : {&r.probe, &r.gather}) {
                common(r, *p, size, w, h, jit); rays(*p);
                ui(r, *p, "u_fresh", r.probe_fresh == 6); uf(r, *p, "u_quick", r.rite.glow > 0 ? .09f : 0.f); ui(r, *p, "u_frame", (int)(r.frame & 0xFFFF) * 7 + k);
                g.DispatchCompute((n * (p == &r.probe ? kProbeRays : 1) + 31) / 32, 1, 1); g.MemoryBarrier(0x2000);
            }
            if (r.probe_fresh > 0) --r.probe_fresh;
        }
    }
    stamp(r, "down");
    {
        Prog &p = r.down;
        common(r, p, size, w, h, jit);
        sampler(r, p, "u_n", 0, r.g_n.id); sampler(r, p, "u_m", 1, r.g_m.id); sampler(r, p, "u_v", 2, r.g_v.id); sampler(r, p, "u_z", 3, r.g_z.id);
        image(r, 0, r.t0[cur], RGBA32F); image(r, 1, r.t1, RGBA16F); image(r, 2, r.t2, RGBA16F);
        groups(r.t0[cur]);
    }
    stamp(r, "shadow");
    const auto kind = [&](Prog &p, std::initializer_list<const Tex *> to) {
        common(r, p, size, w, h, jit); rays(p); uf(r, p, "u_matte", matte);
        sampler(r, p, "u_t0", 0, r.t0[cur].id); sampler(r, p, "u_t1", 1, r.t1.id);
        GLuint i = 0; for (const Tex *t : to) image(r, i++, *t, RGBA16F);
    };
    kind(r.lamps, {&r.raw[2]}); ui(r, r.lamps, "u_shadows", look.traced ? 2 : 1);
    groups(size);
    stamp(r, "bounce");
    kind(r.bounce, {&r.raw[0], &r.raw[1]}); ui(r, r.bounce, "u_fast", !look.traced); uf(r, r.bounce, "u_reach", look.traced ? 30.f : look.reach);
    groups(size);
    stamp(r, "mirror");
    kind(r.mirror, {&r.raw[3]}); sampler(r, r.mirror, "u_dr", 4, r.raw[2].id); flames(r, r.mirror, rig, 2, 10.f * (1 - .50f * look.finisher)); rite_to(r, r.mirror);
    groups(size);
    stamp(r, "history");
    {
        Prog &p = r.temporal;
        common(r, p, size, w, h, jit);
        ui(r, p, "u_reset", reset); u2(r, p, "u_opx", (float)std::max(1, r.t0[old].w), (float)std::max(1, r.t0[old].h));
        static const char *const in[] = {"u_sh", "u_cc", "u_dr", "u_sp"}, *const before[] = {"u_hsh", "u_hcc", "u_hdr", "u_hsp", "u_hmo"};
        sampler(r, p, "u_t0", 0, r.t0[cur].id); sampler(r, p, "u_t1", 1, r.t1.id); sampler(r, p, "u_t2", 2, r.t2.id); sampler(r, p, "u_p0", 3, r.t0[old].id);
        for (int i = 0; i < 4; ++i) sampler(r, p, in[i], 4 + i, r.raw[i].id);
        for (int i = 0; i < 5; ++i) { sampler(r, p, before[i], 8 + i, r.hist[old][i].id); image(r, i, r.hist[cur][i], RGBA16F); }
        groups(size);
    }
    stamp(r, "smooth");
    const Tex *light = r.hist[cur];
    {
        Prog &p = r.atrous;
        common(r, p, size, w, h, jit);
        static const char *const in[] = {"u_sh", "u_cc", "u_dr", "u_sp"};
        sampler(r, p, "u_t0", 0, r.t0[cur].id); sampler(r, p, "u_t1", 1, r.t1.id); sampler(r, p, "u_mo", 2, r.hist[cur][4].id);
        for (int k = 0; k < 5; ++k) {
            const Tex *to = r.tmp[k & 1];
            ui(r, p, "u_step", 1 << k); ui(r, p, "u_pass", k);
            for (int i = 0; i < 4; ++i) { sampler(r, p, in[i], 3 + i, light[i].id); image(r, i, to[i], RGBA16F); }
            groups(size);
            light = to;
        }
    }
    stamp(r, "air");
    {
        Prog &p = r.air;
        common(r, p, size, w, h, jit); rays(p);
        const float k = look.fog == 0 ? .12f : look.fog == 1 ? .55f : 1.f;
        const auto air = tkroom::atmosphere(f.stage);
        u4(r, p, "u_drift", air.x, air.rise, air.z, air.low);
        u4(r, p, "u_fog", rig.fog[0], rig.fog[1], rig.fog[2], rig.density * k); uf(r, p, "u_fogh", rig.fog_height); rite_to(r, p);
        const float lo[3] = {std::max(r.lo.x, -9.f), std::max(r.lo.y, -3.f), std::max(r.lo.z, -11.f)}, hi[3] = {std::min(r.hi.x, 9.f), std::min(r.hi.y + .8f, 5.6f), std::min(r.hi.z, 9.f)};
        u3(r, p, "u_lo", lo); u3(r, p, "u_hi", hi);
        u2(r, p, "u_apx", (float)r.mist[cur].w, (float)r.mist[cur].h); ui(r, p, "u_reset", reset);
        sampler(r, p, "u_t0", 0, r.t0[cur].id); sampler(r, p, "u_hair", 1, r.mist[old].id);
        image(r, 0, r.mist[cur], RGBA16F);
        groups(r.mist[cur]);
    }
    stamp(r, "shade");
    {
        Prog &p = r.coarse;
        common(r, p, size, w, h, jit);
        sampler(r, p, "u_z", 0, r.g_z.id); sampler(r, p, "u_v", 1, r.g_v.id);
        for (GLuint i = 0; i < 3; ++i) g.BindImageTexture(i, r.far_.id, (GLint)i, 0, 0, 0x88B9, R32F);
        groups(r.far_);
    }
    {
        Prog &p = r.shade;
        into(r, r.hdr);
        common(r, p, size, w, h, jit); lights(p);
        // Carry the earned hue into the actual kill. Derive the transition
        // from the guest clock so pausing and rolling back need no new state.
        const Rite &kill = r.newer->rite;
        const int slot = kill.slot;
        const int who = kill.is == Rite::Killing && !kill.brief && slot >= 0 && slot < kSlots &&
            r.newer->actor[slot].mesh ? r.newer->actor[slot].mesh->who : -1;
        const float *hue = rite_hue(who);
        const float strength = who >= 0 && who < 11 ? ease(0, 10, kill.tick) * (look.calm ? .42f : 1.f) : 0.f;
        u4(r, p, "u_kill", hue[0], hue[1], hue[2], strength);
        uf(r, p, "u_damp", rig.wet);
        rite_to(r, p); uf(r, p, "u_floor", 1.f); uf(r, p, "u_fin", look.finisher); uf(r, p, "u_wall", kill_walls(f.stage)); uf(r, p, "u_show", r.show); uf(r, p, "u_matte", matte); u3(r, p, "u_rim", rig.rim); ui(r, p, "u_lava", f.stage == 14); ui(r, p, "u_view", debug_view() == 12 ? 2 : debug_view()); ui(r, p, "u_hasgore", gore && gore->pieces);
        sticks_to(r, p);
        limbs_to(r, p, f, 1.f - .7f * alight);       /* who burns throws light there, not a shadow */
        const std::pair<const char *, GLuint> in[] = {{"u_scene", d.scene_tex}, {"u_n", r.g_n.id}, {"u_a", r.g_a.id}, {"u_m", r.g_m.id}, {"u_v", r.g_v.id}, {"u_z", r.g_z.id}, {"u_t0", r.t0[cur].id}, {"u_t1", r.t1.id},
            {"u_sh", light[0].id}, {"u_cc", light[1].id}, {"u_dr", light[2].id}, {"u_sp", light[3].id}, {"u_air", r.mist[cur].id}, {"u_gore", gore ? gore->flesh : 0}, {"u_goren", gore ? gore->surface : 0}, {"u_depth", r.seen.id}, {"u_glow", r.lit.id}, {"u_far", r.far_.id}};
        int u = 0;
        for (const auto &q : in) sampler(r, p, q.first, u++, q.second);
        edges_to(r, p, u);
        full(r);
    }
    stamp(r, "steady");
    bool upped = false;
    if (!r.up.kind) tkup::idle();
    else if (!debug_view() && !skip(2) && tkup::ready(d.proc, r.up, w, h, W, H, d.now, psx_capture_requested() != 0)) {
        const GLenum three[3] = {COLOR0, COLOR0 + 1, COLOR0 + 2};
        g.BindFramebuffer(FBO, r.fbo); g.Viewport(0, 0, w, h);
        for (int i = 0; i < 3; ++i) g.FramebufferTexture2D(FBO, three[i], TEX2D, tkup::picture(i), 0);
        g.DrawBuffers(3, three); g.UseProgram(r.feed.id); uf(r, r.feed, "u_near", TK_UP_NEAR);
        sampler(r, r.feed, "u_cur", 0, r.hdr.id); sampler(r, r.feed, "u_v", 1, r.g_v.id); sampler(r, r.feed, "u_z", 2, r.g_z.id);
        full(r);
        g.DrawBuffers(1, three); for (const GLenum c : {three[1], three[2]}) g.FramebufferTexture2D(FBO, c, TEX2D, 0, 0);
        const float shift[2] = {jit[0] * (float)w, -jit[1] * (float)h}, tall = std::sqrt(r.vp[1] * r.vp[1] + r.vp[5] * r.vp[5] + r.vp[9] * r.vp[9]);
        upped = tkup::run(shift, dt, 2 * std::atan(1 / std::max(tall, .05f)), reset || !r.upped || d.now - r.up_at > .5);
        r.up_at = d.now;
    }
    r.upped = upped;
    if (upped) {
        Prog &p = r.after;
        into(r, r.steady[cur]);
        common(r, p, size, W, H, jit); u2(r, p, "u_in", (float)w, (float)h);
        sampler(r, p, "u_cur", 0, r.hdr.id); sampler(r, p, "u_up", 1, tkup::picture(TK_UP_OUT)); sampler(r, p, "u_whole", 4, r.whole.id); sampler(r, p, "u_scene", 5, window.scene_tex);
        full(r);
    } else {
        Prog &p = r.taa;
        into(r, r.steady[cur]);
        common(r, p, size, W, H, jit); u2(r, p, "u_in", (float)w, (float)h);
        ui(r, p, "u_reset", reset || debug_view() > 0 || skip(2)); ui(r, p, "u_smooth", debug_view() == 0);
        sampler(r, p, "u_whole", 4, r.whole.id); sampler(r, p, "u_scene", 5, window.scene_tex);
        sampler(r, p, "u_cur", 0, r.hdr.id); sampler(r, p, "u_hist", 1, r.steady[old].id); sampler(r, p, "u_v", 2, r.g_v.id); sampler(r, p, "u_z", 3, r.g_z.id);
        full(r);
    }
    stamp(r, "cards");
    const Tex *seen_ = &r.steady[cur];
    const bool shown_fx = !r.fx_card.empty() && !debug_view() && !skip(4) && texture(r, r.fx_t, W, H, RGBA16F, true);
    if (shown_fx) {
        common(r, r.fx, size, W, H, still); rays(r.fx);
        const bool stream = gore && gore->airborne && r.rite.earning;
        sampler(r, r.fx, "u_flow", 2, stream ? gore->fluid : 0);
        uf(r, r.fx, "u_flow_near", stream ? gore->near_ : 0.f);
        fx_draw(r, r.fx, rig);
    }
    const bool wet = gore && (gore->airborne || gore->misty || gore->lens[0] > 0);
    const float *const fire = gore ? gore->fire : nullptr;
    const auto camera_ = [&](Prog &p) {
        const float metre = std::sqrt(r.vp[1] * r.vp[1] + r.vp[5] * r.vp[5] + r.vp[9] * r.vp[9]) * .5f * (float)H;      /* in pixels, one metre away */
        common(r, p, size, W, H, still); u2(r, p, "u_in", (float)w, (float)h);
        u4(r, p, "u_focus", r.sharp[0], look.finisher > .01f && !skip(1) ? .0085f * (float)H * look.finisher : 0.f, r.sharp[1], cut.jump || reset || look.calm || skip(1) ? 0.f : .26f);
        u4(r, p, "u_look", rig.exposure, rig.adapt, 11.f * dt * metre * .26f, look.finisher);      /* fighters are sharp up to 11 m/s */
        sampler(r, p, "u_z", 4, r.g_z.id); sampler(r, p, "u_v", 5, r.g_v.id); sampler(r, p, "u_fx", 7, shown_fx ? r.fx_t.id : 0); ui(r, p, "u_hasfx", shown_fx);
    };
    const auto air_ = [&](Prog &p) {
        sampler(r, p, "u_glow", 6, r.lit.id); sampler(r, p, "u_fluid", 2, wet ? gore->fluid : 0); sampler(r, p, "u_mist", 3, wet ? gore->mist : 0);
        g.Uniform3i(at(r, p, "u_do"), wet && gore->airborne, wet && gore->misty, r.fires);
        u4(r, p, "u_fire", fire ? fire[0] : 0, fire ? fire[1] : 0, fire ? fire[2] : 0, fire ? fire[3] : 0);
        if (wet) u4(r, p, "u_lens", gore->lens[0], gore->lens[1], gore->lens[2], gore->lens[3]); else u4(r, p, "u_lens", 0, 0, 0, 0);
    };
    stamp(r, "tiles");
    {
        Prog &p = r.tiles;
        camera_(p); air_(p); rite_to(r, p);
        if (r.fires) g.Uniform4fv(at(r, p, "u_foot"), r.fires, r.foot);
        /* First reduce the samples with one 8x8 group per tile. Then one lane per tile reads its neighbours. */
        ui(r, p, "u_around", 0); sampler(r, p, "u_own", 1, 0); image(r, 0, r.busy[0], RGBA16F);
        g.DispatchCompute((GLuint)r.busy[0].w, (GLuint)r.busy[0].h, 1); g.MemoryBarrier(0x28);
        ui(r, p, "u_around", 1); sampler(r, p, "u_own", 1, r.busy[0].id); image(r, 0, r.busy[1], RGBA16F);
        groups(r.busy[1]);
    }
    stamp(r, "spray");
    if (!debug_view() && !skip(4)) {
        Prog &p = r.spray;
        into(r, r.lens);
        common(r, p, size, W, H, still); rays(p); u2(r, p, "u_in", (float)w, (float)h); air_(p); rite_to(r, p);
        sampler(r, p, "u_s", 0, r.steady[cur].id); sampler(r, p, "u_z", 1, r.g_z.id); sampler(r, p, "u_fluidn", 4, wet ? gore->fluid_n : 0);
        sampler(r, p, "u_seen", 5, r.seen.id); sampler(r, p, "u_exp", 10, r.expo.id); sampler(r, p, "u_busy", 13, r.busy[1].id); u2(r, p, "u_look", rig.exposure, rig.adapt);
        if (wet) { u2(r, p, "u_range", gore->range[0], gore->range[1]); uf(r, p, "u_near", gore->near_); }
        const V3 blaze = r.flash.power > .03f ? r.flash.at : V3{mid.x, mid.y, mid.z};
        u4(r, p, "u_blaze", blaze.x, blaze.y, blaze.z, r.flash.power);
        uf(r, p, "u_key", 1.f / std::max(.2f, rig.exposure)); uf(r, p, "u_show", r.show);
        flames(r, p, rig, 11, 6.5f); sampler(r, p, "u_fx", 7, shown_fx ? r.fx_t.id : 0); ui(r, p, "u_hasfx", shown_fx);
        full(r);
        seen_ = &r.lens;
    }
    stamp(r, "glow");
    {
        Prog &p = r.meter;
        common(r, p, size, W, H, still);
        ui(r, p, "u_reset", reset); uf(r, p, "u_dt", dt); uf(r, p, "u_show", r.show); uf(r, p, "u_fin", look.finisher); uf(r, p, "u_hold", r.rite.earning && !r.rite.brief ? .95f * ease(8, 40, r.rite.T) * (1 - ease(296, 336, r.rite.T)) : 0.f);
        sampler(r, p, "u_s", 0, r.steady[cur].id); sampler(r, p, "u_v", 1, r.g_v.id);
        image(r, 0, r.expo, RGBA16F, RW);
        g.DispatchCompute(1, 1, 1); g.MemoryBarrier(0x28);
        for (int i = 0; i < kGlow; ++i) {
            const Tex &from = i ? r.glow[i - 1] : *seen_;
            into(r, r.glow[i]);
            common(r, r.glow_dn, size, w, h, jit);
            sampler(r, r.glow_dn, "u_s", 0, from.id);
            u2(r, r.glow_dn, "u_e", .5f / (float)r.glow[i].w, .5f / (float)r.glow[i].h); ui(r, r.glow_dn, "u_first", i == 0); uf(r, r.glow_dn, "u_knee", .55f); sampler(r, r.glow_dn, "u_fx", 1, shown_fx ? r.fx_t.id : 0); sampler(r, r.glow_dn, "u_exp", 2, r.expo.id); ui(r, r.glow_dn, "u_hasfx", shown_fx); u2(r, r.glow_dn, "u_look", rig.exposure, rig.adapt);
            full(r);
        }
        for (int i = kGlow - 2; i >= 0; --i) {
            const Tex &from = i == kGlow - 2 ? r.glow[i + 1] : r.glow_b[i + 1];
            into(r, r.glow_b[i]);
            common(r, r.glow_up, size, w, h, jit);
            sampler(r, r.glow_up, "u_s", 0, from.id); sampler(r, r.glow_up, "u_b", 1, r.glow[i].id);
            u2(r, r.glow_up, "u_e", 1.f / (float)from.w, 1.f / (float)from.h); uf(r, r.glow_up, "u_mix", .85f);
            full(r);
        }
    }
    stamp(r, "film");
    {
        Prog &p = r.film;
        camera_(p); sticks_to(r, p);
        window.bind_window();
        g.Viewport(window.x, window.y, W, H);
        sampler(r, p, "u_s", 0, seen_->id); sampler(r, p, "u_scene", 1, window.scene_tex); sampler(r, p, "u_bloom", 2, r.glow_b[0].id); sampler(r, p, "u_exp", 3, r.expo.id); sampler(r, p, "u_glow", 6, r.lit.id); sampler(r, p, "u_small", 8, d.scene_tex); sampler(r, p, "u_busy", 9, r.busy[1].id); sampler(r, p, "u_fluid", 10, wet ? gore->fluid : 0);
        u3(r, p, "u_gain", rig.gain);
        u4(r, p, "u_grade", rig.saturation, rig.contrast + .06f * look.finisher, look.bloom * .16f, 0);
        uf(r, p, "u_show", r.show);
        u4(r, p, "u_set", (float)look.tonemap, look.sharpen, .85f + .9f * look.finisher, .34f); u4(r, p, "u_crt", (float)look.crt, look.crt_strength, look.brightness, 1.f / std::max(look.gamma, .1f));
        ui(r, p, "u_view", debug_view()); edges_to(r, p, 12); ui(r, p, "u_edge_card", f.stage == 14); if (f.stage == 14) limbs_to(r, p, f, 1.f - .7f * alight);
        full(r);
    }
    ferry_leaves(r);
    /* what the next picture measures its motion from */
    std::memcpy(r.last_vp, r.vp, sizeof r.vp);
    r.has_last = true;
    for (Body &b : r.body_) if (b.drawn) b.shown = b.p; else b.shown.clear();
    return true;
}
} // namespace

void set_look(const Look &l) { std::lock_guard<std::mutex> k(g_mu); g_look = l; }
void next_shift(float o[2]) { std::copy(rr().jit, rr().jit + 2, o); }
void inner(PsxTitleGoreDraw &d) { const Renderer &r = rr(); d.x = d.y = 0; d.w = r.world_w; d.h = r.world_h; d.scene_tex = r.scene.id; d.depth_tex = d.seen_tex = r.seen.id; d.mask_tex = 0; }
LightReport report() { std::lock_guard<std::mutex> l(g_mu); return g_report; }
} // namespace tklight

using namespace tklight;

extern "C" int psx_title_light_wanted(void) {
    const int failed = g_failed.load(std::memory_order_relaxed);
    if (tk_light_live_wanted()) return !failed;
    if (failed == 2) g_failed.store(0);
    return 0;
}

extern "C" int psx_title_light_begin(const PsxTitleLightDraw *d) {
    if (!d || !psx_title_light_wanted() || d->page < 0 || !d->depth_tex || d->w < 64 || d->h < 64) return 0;
    Renderer &r = rr();
    if (!init(r, d->proc)) { publish(r); return 0; }
    uint32_t from = d->tag, to = d->tag; float t;
    if (d->between >= 0 && !tk_frame_picture(&from, &to, &t)) return 0;
    const auto a = light_frame(from), b = light_frame(to);
    if (!a || !b || !a->arena || !b->arena) return 0;
    bool traced;
    { std::lock_guard<std::mutex> l(g_mu); traced = g_look.traced; }
    sticks(r, *a, *b, d->between >= 0 ? t : -1.f, (float)d->width);
    const bool ok = take_in(r, *d, traced, b->stage);
    if (!ok) publish(r);
    return ok;
}

extern "C" int psx_title_light_draw(const PsxTitleLightDraw *d) {
    Renderer &r = rr();
    if (r.state != 1 || !d) return 0;
    const auto t0 = std::chrono::steady_clock::now();
    Gl &g = r.gl;
    const bool ask = r.frame < 60 || r.frame % 64 == 1;      /* for errors: often at first, then once a second. See Notes */
    while (ask && g.GetError()) {}
    if (r.started == 0) r.started = d->now;
    float t = -1;
    if (d->between < 0) { const auto f = light_frame(d->tag); if (!f) return 0; if (f != r.newer) accept(r, f); }
    else {
        uint32_t from, to;
        if (!tk_frame_picture(&from, &to, &t)) return 0;
        const auto a = light_frame(from), b = light_frame(to);
        if (!a || !b) return 0;
        if (r.newer != b || r.older != a) { if (r.newer != a) accept(r, a); accept(r, b); }
    }
    if (!r.newer || !r.arena) return 0;
    const LightFrame *shown = r.newer.get();
    if (t >= 0) { if (between(*r.older, *r.newer, t, r.mid)) shown = &r.mid; else t = -1; }
    r.mix = t;
    Look look;
    { std::lock_guard<std::mutex> l(g_mu); look = g_look; }
    g.BindVertexArray(r.vao);
    g.Disable(0x0BE2); g.Disable(0x0C11); g.Disable(0x0B44); g.ColorMask(1, 1, 1, 1);
    pictures(r);
    stamp(r, "set");
    pose(r, t);
    stamp(r, "room");
    ferry_starts(r);
    shape(r, r.arena_shape, *r.arena);
    if (r.arena_sent[0] != r.arena_shape.serial || r.arena_sent[1] != r.arena_shape.version || r.arena_gone != r.newer->arena_hidden) {
        r.dirty_rt = r.dirty_rt || r.arena_gone != r.newer->arena_hidden;      /* rays that start inside a hidden pillar must know */
        r.arena_sent[0] = r.arena_shape.serial; r.arena_sent[1] = r.arena_shape.version; r.arena_gone = r.newer->arena_hidden;
        static std::vector<float> seen;
        seen.resize(r.arena_p.size());
        for (size_t i = 0; i < seen.size(); ++i) { const unsigned part = r.arena->tris[i / 3].part; seen[i] = part < 64 && (r.arena_gone >> part & 1u) ? -1.f : 1.f; }
        moving(r, r.arena_shape, r.arena_p, r.arena_p, r.arena_n, &seen);
        /* A torch burns when the game shows the bowl or niche it stands in: the nearest part of the set. */
        const Rig &rig = rig_for(r.newer->stage);
        V3 mid[64] = {}; float n[64] = {};
        for (size_t t = 0; t < r.arena->tris.size(); ++t) { const unsigned part = r.arena->tris[t].part; if (part < 64) { mid[part] = mid[part] + r.arena_p[t * 3] + r.arena_p[t * 3 + 1] + r.arena_p[t * 3 + 2]; n[part] += 3; } }
        for (int i = 0; i < 8 && i < rig.count; ++i) {
            float best = 1; int at_ = -1;
            for (int k = 0; k < 64; ++k) if (n[k] > 12) { const V3 d = mid[k] * (1 / n[k]) - rig.lights[i].pos; const float l = std::sqrt(dot(d, d)); if (l < best) { best = l; at_ = k; } }
            r.lit_torch[i] = at_ < 0 || !(r.arena_gone >> at_ & 1u);
        }
    }
    stamp(r, "bodies");
    for (int i = 0; i < kSlots; ++i) if (Body &b = r.body_[i]; b.live) { shape(r, b.shape, *b.mesh); moving(r, b.shape, b.p, b.shown, b.n); }
    stamp(r, "tree");
    rays_meet(r, t);
    stamp(r, "lamps");
    if (tape().on()) tape_write(r, *d, look, t);
    const bool ok = draw(r, *d, *shown, look);
    stamp(r, nullptr);
    for (int u = 15; u >= 0; --u) { g.ActiveTexture(0x84C0u + (GLenum)u); g.BindTexture(TEX2D, 0); if (u == 8 || u == 9) g.BindTexture(TEXARR, 0); }
    for (const GLenum u : {18u, 12u}) { g.ActiveTexture(0x84C0u + u); g.BindTexture(TEX3D, 0); } g.ActiveTexture(0x84C0);
    for (GLuint i = 0; i < 6; ++i) g.BindBufferBase(SSBO, i, 0);
    for (GLuint i = 0; i < 6; ++i) g.BindImageTexture(i, 0, 0, 0, 0, 0x88B8, RGBA8);
    g.BindBuffer(SSBO, 0); g.BindBuffer(VBUF, 0); g.BindVertexArray(0); g.UseProgram(0); g.DepthFunc(0x0201);
    d->bind_window();
    if (const GLenum e = ask ? g.GetError() : 0) { char m[96]; std::snprintf(m, sizeof m, "OpenGL error %04X. Using screen-space lighting.", e); fail(r, m); }
    r.rep.drawn = ok; ++r.rep.frames;
    r.rep.cpu_ms += (std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count() - r.rep.cpu_ms) * .1f;
    if (timing()) lap("whole", std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count());
    if (timing() && r.rep.frames % (uint64_t)timing() == 0) {
        const LightReport &q = r.rep;
        std::fprintf(stdout, "thrillkill light: frame %llu world %dx%d trace %dx%d tris %d tex %d maps %d cpu %.2f gpu %.2f ms of %.1f:", (unsigned long long)q.frames, q.world_w, q.world_h, q.trace_w, q.trace_h, q.triangles, q.textures, q.maps, q.cpu_ms, q.gpu_ms, q.budget_ms);
        float all = 0; for (int i = 0; i < q.stages; ++i) { std::fprintf(stdout, " %s %.2f", q.stage[i].name, q.stage[i].ms); all += q.stage[i].least; }
        if (const tkup::State up = tkup::state(false); up.on) std::fprintf(stdout, " | %s %dx%d to %dx%d", up.name, up.in_w, up.in_h, up.out_w, up.out_h);
        std::fprintf(stdout, "\nthrillkill light: least %.2f ms:", all);      /* what each pass takes when nothing else runs on the card */
        for (int i = 0; i < q.stages; ++i) { std::fprintf(stdout, " %s %.2f", q.stage[i].name, q.stage[i].least); r.rep.stage[i].least = 0; }
        std::fprintf(stdout, "\n");
        tell_laps();
        std::fflush(stdout);
    }
    publish(r);
    return ok;
}

extern "C" void psx_title_light_release(int lost) {
    Renderer &r = rr();
    tkup::release(lost != 0);
    if (lost || g_failed.load() == 1) g_failed.store(0);
    if (r.state == 0) return;
    if (!lost && r.gl.GetQueryObjectui64v) {
        Gl &g = r.gl;
        drop_pictures(r);
        std::vector<Tex *> t = {&r.seen, &r.g_n, &r.g_a, &r.g_m, &r.g_v, &r.g_z, &r.g_g, &r.far_, &r.lit, &r.g_d, &r.todo, &r.t0[0], &r.t0[1], &r.t1, &r.t2, &r.mist[0], &r.mist[1], &r.hdr, &r.steady[0], &r.steady[1], &r.expo, &r.fx_t, &r.whole, &r.scene, &r.lens, &r.busy[0], &r.busy[1]};
        for (Tex &q : r.raw) t.push_back(&q);
        for (int i = 0; i < 2; ++i) { for (Tex &q : r.hist[i]) t.push_back(&q); for (Tex &q : r.tmp[i]) t.push_back(&q); }
        for (int i = 0; i < kGlow; ++i) { t.push_back(&r.glow[i]); t.push_back(&r.glow_b[i]); }
        for (Tex *q : t) if (q->id) g.DeleteTextures(1, &q->id);
        for (const GLuint q : {r.talb, r.tmat, r.grain, r.gas, r.drift, r.edge.tex}) if (q) g.DeleteTextures(1, &q);
        for (Prog *p : {&r.probe, &r.prep, &r.mesh, &r.deep, &r.front, &r.find, &r.mend, &r.gore, &r.shine, &r.spray, &r.down, &r.gather, &r.lamps, &r.bounce, &r.mirror, &r.temporal, &r.atrous, &r.air, &r.coarse, &r.shade, &r.taa, &r.feed, &r.after, &r.glow_dn, &r.glow_up, &r.meter, &r.tiles, &r.film, &r.layer, &r.inner, &r.fx}) if (p->id) g.DeleteProgram(p->id);
        for (void *q : {r.ferry.done[0], r.ferry.done[1], r.ferry.done[2], r.told[0], r.told[1], r.told[2]}) if (q) g.DeleteSync(q);
        for (const GLuint b : {r.ferry.buf, r.notes.buf, r.b_fx, r.b_flash, r.b_told[0], r.b_told[1], r.b_told[2], r.b_probe, r.b_node, r.b_tri, r.b_uv, r.b_light, r.arena_shape.vbo_s, r.arena_shape.vbo_d}) if (b) g.DeleteBuffers(1, &b);
        for (Body &b : r.body_) { for (const GLuint q : {b.shape.vbo_s, b.shape.vbo_d}) if (q) g.DeleteBuffers(1, &q); if (b.shape.vao) g.DeleteVertexArrays(1, &b.shape.vao); }
        if (r.arena_shape.vao) g.DeleteVertexArrays(1, &r.arena_shape.vao);
        if (r.query[0][0]) for (auto &q : r.query) g.DeleteQueries(kStamps, q);
        g.DeleteFramebuffers(1, &r.fbo); g.DeleteFramebuffers(1, &r.fbo_g); g.DeleteVertexArrays(1, &r.vao);
    }
    r = Renderer{};
    if (!g_failed.load()) publish(r);        /* else the menu goes on saying why */
}
