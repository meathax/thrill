/* Draws the remastered fight HUD over the finished picture, at window resolution.
 *
 * The art is forged iron and chrome (tools/remaster/hud_art, assets/hud) with a
 * relief map, so it takes the colour of the room behind it and mirrors it. The
 * fighters' faces come from the player's own high-resolution pack. Blood in the
 * meters, heat and splashes are computed.
 */
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../title/psx_title_screen.h"
#include "../title/tk_title_glue.h"
#include "gpu_gl_renderer.h"
#include "gpu_hd_textures.h"
#include "psx_capture.h"
#include "tk_frame_tag.h"
#include "tk_front_live.h"
#include "tk_hud_live.h"
#include "tk_kit_parts.h"

#include "tk_layer_files.h"
#include "tk_menu_render.h"
#include "tk_movie_hd.h"
#include "tk_words_render.h"

#if defined(_WIN32)
#define GLA APIENTRY
#else
#define GLA
#endif

namespace {
namespace fs = tklayer::fs;
using tklayer::Files; using tklayer::Pixels;
using GLenum = unsigned; using GLuint = unsigned; using GLint = int; using GLsizei = int; using GLboolean = unsigned char;
#include "tk_hud_atlas.inc"
#include "tk_hud_faces.inc"

struct Cell { int x, y, w, h; };
#define X(n, x, y, w, h) P_##n,
enum Part { TK_HUD_PIECES(X) kParts };
#undef X
#define X(n, x, y, w, h) {x, y, w, h},
const Cell k_cell[] = {TK_HUD_PIECES(X)};
#undef X

#define GL_FUNCS(X) \
    X(void, GenTextures, (GLsizei, GLuint *)) X(void, DeleteTextures, (GLsizei, const GLuint *)) X(void, BindTexture, (GLenum, GLuint)) X(void, ActiveTexture, (GLenum)) \
    X(void, TexParameteri, (GLenum, GLenum, GLint)) X(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
    X(void, TexImage3D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) X(void, TexSubImage3D, (GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void *)) \
    X(void, GenerateMipmap, (GLenum)) X(void, PixelStorei, (GLenum, GLint)) X(void, BindBuffer, (GLenum, GLuint)) X(void, GenBuffers, (GLsizei, GLuint *)) X(void, DeleteBuffers, (GLsizei, const GLuint *)) \
    X(void, BufferData, (GLenum, ptrdiff_t, const void *, GLenum)) X(void, GenVertexArrays, (GLsizei, GLuint *)) X(void, DeleteVertexArrays, (GLsizei, const GLuint *)) X(void, BindVertexArray, (GLuint)) \
    X(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void *)) X(void, EnableVertexAttribArray, (GLuint)) X(void, VertexAttribDivisor, (GLuint, GLuint)) \
    X(void, GenFramebuffers, (GLsizei, GLuint *)) X(void, DeleteFramebuffers, (GLsizei, const GLuint *)) X(void, BindFramebuffer, (GLenum, GLuint)) X(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint)) \
    X(void, BlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLenum, GLenum)) X(GLenum, CheckFramebufferStatus, (GLenum)) \
    X(GLuint, CreateShader, (GLenum)) X(void, ShaderSource, (GLuint, GLsizei, const char *const *, const GLint *)) X(void, CompileShader, (GLuint)) X(void, GetShaderiv, (GLuint, GLenum, GLint *)) \
    X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei *, char *)) X(void, DeleteShader, (GLuint)) X(GLuint, CreateProgram, (void)) X(void, AttachShader, (GLuint, GLuint)) X(void, LinkProgram, (GLuint)) \
    X(void, GetProgramiv, (GLuint, GLenum, GLint *)) X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei *, char *)) X(void, DeleteProgram, (GLuint)) X(void, UseProgram, (GLuint)) \
    X(GLint, GetUniformLocation, (GLuint, const char *)) X(void, Uniform1i, (GLint, GLint)) X(void, Uniform1f, (GLint, float)) X(void, Uniform2f, (GLint, float, float)) \
    X(void, DrawArraysInstanced, (GLenum, GLint, GLsizei, GLsizei)) X(void, Enable, (GLenum)) X(void, Disable, (GLenum)) X(void, BlendEquation, (GLenum)) \
    X(void, BlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum)) X(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) X(GLenum, GetError, (void)) X(void, ColorMask, (GLboolean, GLboolean, GLboolean, GLboolean))
struct Gl {
#define X(r, n, a) r(GLA *n) a = nullptr;
    GL_FUNCS(X)
#undef X
};

const char k_vs[] = R"(#version 330
layout(location=0) in vec4 i_box; layout(location=1) in vec4 i_uv; layout(location=2) in vec4 i_a; layout(location=3) in vec4 i_b;
uniform vec2 u_pic;
out vec2 v_q; out vec2 v_uv; out vec2 v_px; flat out vec4 v_a; flat out vec4 v_b; flat out vec4 v_box; flat out vec4 v_cell;
void main() {
  vec2 c = vec2(gl_VertexID & 1, gl_VertexID >> 1);
  vec2 mid = (i_box.xy + i_box.zw) * .5, d = (c - .5) * (i_box.zw - i_box.xy);
  int k = int(i_a.x + .5); float a = k == 2 || k == 5 ? i_b.w : 0.;
  vec2 p = mid + vec2(d.x * cos(a) - d.y * sin(a), d.x * sin(a) + d.y * cos(a));
  v_q = c; v_uv = mix(i_uv.xy, i_uv.zw, c); v_px = p; v_a = i_a; v_b = i_b; v_box = i_box; v_cell = i_uv;
  gl_Position = vec4(p.x / u_pic.x * 2. - 1., 1. - p.y / u_pic.y * 2., 0., 1.);
}
)";
/* v_a.x: 0 shade, 1 face, 2 forged piece, 3 meter, 4 glow, 5 a piece's shadow */
const char k_fs[] = R"(#version 330
in vec2 v_q; in vec2 v_uv; in vec2 v_px; flat in vec4 v_a; flat in vec4 v_b; flat in vec4 v_box; flat in vec4 v_cell;
uniform sampler2D u_back, u_art, u_relief; uniform sampler2DArray u_face;
uniform vec2 u_pic, u_tone; uniform float u_now, u_shown, u_unit;
out vec4 frag;
float hash(vec2 p) { vec3 q = fract(vec3(p.xyx) * .1031); q += dot(q, q.yzx + 33.33); return fract((q.x + q.y) * q.z); }
float vn(vec2 p) { vec2 i = floor(p), f = fract(p); f = f * f * (3. - 2. * f);
  return mix(mix(hash(i), hash(i + vec2(1, 0)), f.x), mix(hash(i + vec2(0, 1)), hash(i + vec2(1, 1)), f.x), f.y); }
float fb(vec2 p) { float s = 0., a = .5; for (int i = 0; i < 4; ++i) { s += a * vn(p); p = p * 2.03 + 17.1; a *= .5; } return s / .9375; }
vec3 room(vec2 px, float lod) { return textureLod(u_back, vec2(px.x / u_pic.x, 1. - px.y / u_pic.y), lod - 1.).rgb; }
float lum(vec3 c) { return dot(c, vec3(.2126, .7152, .0722)); }

vec4 shade() { vec2 d = max(abs(v_q * 2. - 1.) - .35, 0.) / .65; float k = 1. - smoothstep(0., 1., length(d)); return vec4(0, 0, 0, v_a.y * k * k); }

/* What a piece of iron takes from the light behind it: its outline, softened. v_cell is the grown quad, v_a.zw the growth in uv. */
vec4 shadow_at() {
  vec2 lo = min(v_cell.xy, v_cell.zw) + v_a.zw, hi = max(v_cell.xy, v_cell.zw) - v_a.zw; float s = 0.;
  for (int i = 0; i < 12; ++i) {
    float r = sqrt((float(i) + .5) / 12.), a = float(i) * 2.39996; vec2 p = v_uv + v_a.zw * r * .95 * vec2(cos(a), sin(a));
    vec2 in_ = step(lo, p) * step(p, hi); s += in_.x * in_.y * textureLod(u_art, p, 2.5).a;
  }
  s /= 12.; return vec4(0, 0, 0, v_a.y * s * (1.6 - .6 * s) * v_b.y);
}

vec4 face() {
  vec2 q = v_q * 2. - 1.; float r = length(q), edge = 1.5 / ((v_box.z - v_box.x) * .5);
  float cover = 1. - smoothstep(1. - edge, 1. + edge, r);
  if (cover <= 0.) discard;
  vec3 c = vec3(.012, .010, .010);
  if (v_a.y >= 0.) { vec3 t = texture(u_face, vec3(v_uv, v_a.y)).rgb; t = t * v_b.x / (1. + max(v_b.x - 1., 0.) * t); c += t * 1.12 + pow(t, vec3(2.2)) * .25; }
  c *= mix(1., .22, smoothstep(.50, 1., r));
  c = mix(c, lum(c) * vec3(2.4, .42, .16) + vec3(.10, .008, 0), v_a.z * .62);
  /* a dome of dirty glass over the picture */
  vec2 n = q * r * r; vec3 m = room(v_px + n * 240. * u_unit - vec2(0, 60. * u_unit), 4.);
  c += m * (.05 + .55 * pow(r, 5.));
  float arc = smoothstep(.10, 0., abs(length(q - vec2(.10, .13)) - .80)) * smoothstep(.55, 1., dot(normalize(q + 1e-4), vec2(-.62, -.78)));
  c += arc * (.10 + m * .9);
  float dirt = fb(v_px / u_unit * .045 + 4.); c *= 1. - .35 * smoothstep(.55, .85, dirt) * smoothstep(.25, 1., r);
  if (v_a.w > .5) {                                               /* dead: the colour is gone, blood runs over the glass */
    c = pow(vec3(lum(c)), vec3(.8)) * vec3(.62, .50, .47); vec2 g = v_uv * 7.; float runs = fb(vec2(g.x * 2.6, g.y * .22) + 3.1);
    float b = smoothstep(.50, .60, runs + .34 * (.42 - v_q.y) + .10 * (fb(g * 3.) - .5)); c = mix(c, vec3(.20, .004, .004) * (.45 + .9 * fb(g * 5.)), b * .94);
  }
  c = mix(c, vec3(.17, .004, .003), smoothstep(.60, .70, fb(v_px / u_unit * .028 + 9.7)) * smoothstep(.45, .95, r) * .85);
  return vec4(c, 1) * cover;
}

vec4 forged() {
  vec4 c = texture(u_art, v_uv);                                  /* premultiplied */
  if (c.a < .003) discard;
  vec4 m = texture(u_relief, v_uv); vec3 n = vec3((m.xy * 2. - 1.) * vec2(v_b.x, 1.), 0); n.z = sqrt(max(0., 1. - dot(n.xy, n.xy)));
  vec2 up = vec2(n.x, -n.y);                                      /* screen y runs down */
  vec3 air = room(v_px, 5.); float l = lum(air);
  vec3 cast_ = mix(vec3(1), clamp(air / max(l, .04), 0., 2.2), .28);
  vec3 col = c.rgb * cast_ * mix(.86, 1.12, smoothstep(.03, .45, l));
  float peak = max(c.r, max(c.g, c.b)) / max(c.a, .01); col *= mix(.42, 1., smoothstep(.08, .24, peak)) * mix(1., 1.16, smoothstep(.30, .60, peak));    /* black iron stays black */
  if (v_b.z > .5) {                                               /* a pool of blood: dark, wet, with small hard lights */
    float v = lum(col) / max(c.a, .01); col *= mix(vec3(.80, .30, .28), vec3(1), smoothstep(.55, .95, v));
    vec2 q = v_px + up * 420. * u_unit; col += c.a * smoothstep(.10, .42, 1. - n.z) * room(q, 2.) * vec3(.42, .34, .32) * smoothstep(.0, .6, n.y + .15);
    col += c.a * pow(max(dot(n, normalize(vec3(-.30, .52, .80))), 0.), 60.) * vec3(.30, .26, .25);
  }
  col += c.a * m.b * room(v_px + up * vec2(260., 330.) * u_unit + vec2(0, 90. * u_unit), 3.) * (.07 + .30 * (1. - n.z));
  float sweep = v_px.x + v_px.y * .55 - v_a.z, w = 46. * u_unit;
  float glint = exp(-sweep * sweep / (w * w)) * v_a.w;
  col += c.a * glint * m.b * (.16 + .95 * pow(max(dot(n, normalize(vec3(-.35, .62, .70))), 0.), 6.)) * vec3(1., .97, .92);
  if (v_a.y > .002) {                                             /* iron out of the fire */
    vec2 p = v_px / u_unit; float h = v_a.y * (.42 + .85 * fb(p * .035 + vec2(0, u_now * .22)));
    vec3 glow = vec3(1., .13, .010) * smoothstep(.12, .75, h) + vec3(.9, .42, .07) * smoothstep(.55, 1.05, h);
    col += c.a * glow * (.30 + .9 * lum(c.rgb)) * (.35 + .65 * m.b + .25);
  }
  return vec4(col, c.a) * v_b.y;
}

vec4 meter() {
  float len = v_b.w, tall = (v_box.w - v_box.y) / u_unit, t = u_now;
  vec2 p = vec2(v_uv.x * len, v_uv.y * tall); float y = v_uv.y * 2. - 1., bulge = sqrt(max(0., 1. - y * y));
  float level = v_a.y, late = v_a.z, kick = v_a.w, full = v_b.x, seed = v_b.y;
  float wild = .55 + 2.6 * kick + 1.9 * full;
  float front = max(level, late);
  float edge = front <= .5 ? -30. : front + 4. * bulge - 3. + wild * (1.2 * sin(y * 3.4 + t * 5.1) + .8 * sin(y * 6.1 - t * 7.7)) + wild * 2.4 * (vn(vec2(y * 1.7, t * 2.3)) - .5);
  float inside = smoothstep(.7, -.7, p.x - edge);
  /* the empty tube: black glass, old stains, a little of the room */
  vec3 c = room(v_px + vec2(0, -y * 34.) * u_unit, 3.) * .13 + vec3(.011, .009, .009);
  c = mix(c, vec3(.060, .004, .003), smoothstep(.50, .78, fb(p * vec2(.035, .06) + seed * 3.1)) * .75);
  c *= mix(.30, 1., bulge);
  if (inside > 0.) {
    vec2 q = p * vec2(.026, .050) + vec2(-t * .12, seed);
    q += .75 * vec2(fb(q * 1.6 + t * .13), fb(q * 1.6 + 7.3 - t * .10));
    float n = fb(q * 2.1), clot = smoothstep(.56, .74, fb(q * 3.3 + 3.));
    vec3 b = mix(vec3(.105, .0015, .002), vec3(.47, .010, .010), smoothstep(.22, .74, n));
    b = mix(b, vec3(.80, .055, .030), smoothstep(.62, .92, n) * .65); b = mix(b, vec3(.050, .001, .002), clot * .6);
    b *= mix(.34, 1.12, pow(bulge, .8)); b += vec3(.17, .006, .004) * smoothstep(-.1, 1., y) * bulge;
    float fresh = level > late + .5 ? smoothstep(late - 7., late + 7., p.x) : 0.;
    b += fresh * bulge * (vec3(.95, .23, .03) * (.42 + .55 * n) + vec3(.75, .48, .13) * n * n * n);
    float drain = late > level + .5 ? smoothstep(level - 3., level + 3., p.x) : 0.; b = mix(b, b * .30, drain);
    b += full * (.55 + .45 * sin(t * 7.)) * vec3(.95, .16, .02) * (.18 + .55 * n * bulge);
    for (int i = 0; i < 9; ++i) {                                 /* bubbles */
      float k = float(i) + seed * 11., s = fract(t * (.42 + .4 * hash(vec2(k, 1.))) + hash(vec2(k, 2.)));
      vec2 at = vec2(mix(8., max(front - 6., 9.), hash(vec2(k, floor(t * (.42 + .4 * hash(vec2(k, 1.))) + hash(vec2(k, 2.)))))), tall * (1. - s * .92));
      float rr = (1.2 + 2.4 * hash(vec2(k, 3.))) * (.4 + .6 * s), d = length(p - at), on = clamp(kick * 1.6 + full - .1 * float(i) * (1. - full), 0., 1.) * step(8., front);
      b += on * (smoothstep(1.3, 0., abs(d - rr)) * vec3(.42, .07, .05) + smoothstep(rr * .5, 0., length(p - at + rr * .35)) * vec3(.55, .35, .30));
    }
    b += vec3(.85, .13, .06) * exp(-abs(p.x - edge + 2.4) / 2.0) * .55 * (.4 + .6 * bulge);
    c = mix(c, b, inside);
  }
  /* round glass in front of all of it */
  float line = exp(-(y + .60) * (y + .60) / .0121);
  c += line * (.35 + .65 * vn(vec2(p.x * .022, 3. + seed))) * (vec3(.15) + room(v_px + vec2(60., -150.) * u_unit, 3.) * .75);
  c += exp(-(y - .78) * (y - .78) / .0064) * (.035 + room(v_px + vec2(0, 200.) * u_unit, 4.) * .18);
  c *= .45 + .55 * smoothstep(-1.02, -.70, y) * smoothstep(1.02, .84, y);
  float a = smoothstep(0., .012, v_uv.x) * smoothstep(1., .995, v_uv.x);
  return vec4(c, 1) * a * v_b.z;
}

vec4 glow() { vec2 q = v_q * 2. - 1.; float r = dot(q, q); return vec4(v_b.rgb * v_a.y * exp(-r * 3.6) * smoothstep(1., .55, r), 0); }

void main() {
  int k = int(v_a.x + .5);
  vec4 c = k == 5 ? shadow_at() : k == 0 ? shade() : k == 1 ? face() : k == 2 ? forged() : k == 3 ? meter() : glow();
  if (u_tone.x != 1. || u_tone.y != 1.) {      /* brightness and gamma of the player, as in the picture */
    if (c.a > 1e-4) c.rgb = pow(max((c.rgb / c.a) * u_tone.x, 0.), vec3(u_tone.y)) * c.a;
    else c.rgb = pow(max(c.rgb * u_tone.x, 0.), vec3(u_tone.y));
  }
  frag = c * u_shown;
}
)";

struct Quad { float box[4], uv[4], a[4], b[4]; };
fs::path face_file(int i) {
    GpuHdTextureDiag g{};
    gpu_hd_textures_get_diag(&g);
    if (!g.root || !*g.root || i < 0 || i >= 44) return {};
    char name[40];
    std::snprintf(name, sizeof name, "%08x-%08x.png", k_faces[i][0], k_faces[i][1]);
    const fs::path root = fs::u8path(g.root);
    std::error_code e;
    for (const char *sub : {"", "SLUS-00752-texture-replacements"}) if (fs::is_regular_file(root / sub / name, e)) return root / sub / name;
    return {};
}

constexpr int kFaces = 8, kFacePx = 424;
/* The head in each picture: its middle, and how far the medallion reaches around it. Every costume
 * has its own (masks, hats, horns, another turn of the head); costume * 11 + fighter, as k_faces. */
struct Head { float x, y, zoom; };
constexpr Head k_head[44] = {
    {.514f, .348f, .348f}, {.492f, .334f, .318f}, {.492f, .376f, .375f}, {.500f, .393f, .270f}, {.483f, .348f, .348f}, {.475f, .320f, .314f}, {.486f, .360f, .361f}, {.553f, .317f, .324f}, {.478f, .331f, .293f}, {.492f, .340f, .272f}, {.492f, .320f, .314f},
    {.508f, .360f, .354f}, {.497f, .348f, .301f}, {.492f, .376f, .375f}, {.500f, .351f, .331f}, {.483f, .348f, .348f}, {.486f, .351f, .351f}, {.497f, .365f, .354f}, {.539f, .326f, .341f}, {.472f, .331f, .284f}, {.486f, .343f, .280f}, {.492f, .337f, .334f},
    {.508f, .360f, .354f}, {.497f, .348f, .301f}, {.492f, .385f, .371f}, {.489f, .329f, .338f}, {.483f, .348f, .348f}, {.486f, .354f, .328f}, {.497f, .365f, .354f}, {.539f, .334f, .324f}, {.478f, .323f, .318f}, {.486f, .343f, .280f}, {.444f, .329f, .324f},
    {.508f, .331f, .354f}, {.497f, .348f, .294f}, {.492f, .376f, .375f}, {.494f, .371f, .308f}, {.483f, .348f, .348f}, {.475f, .331f, .341f}, {.497f, .365f, .354f}, {.548f, .326f, .334f}, {.486f, .320f, .288f}, {.486f, .346f, .280f}, {.492f, .320f, .314f},
};
constexpr GLenum TEX2D = 0x0DE1, TEXARR = 0x8C1A, RGBA = 0x1908, RGBA8 = 0x8058, U8 = 0x1401, DRAW_FBO = 0x8CA9;

struct Anim {                              /* one panel, as it moves on the screen */
    int fighter = -1, costume = -1, combo = 0;
    uint32_t flip = 0; double born = 0, combo_at = -1e9, kill_at = -1e9, glint_at = -1e9;
    float now = 0, late = 0, kick = 0, heat = 0, target = 0, kill_light = 0;
    bool kill = false;
};
/* What is written comes from the lettering of the menus: sharp at any size. Pixels of the picture, y down; the word stands on (x, y). */
struct Say { std::string s; float x, y, cap; int side; float pop, alpha, heat; bool hot; float glow; };
struct Renderer {
    Gl gl; int state = 0;                  /* 0 new, 1 ready, -1 failed, 2 pictures on their way */
    Files files;
    GLuint prog = 0, vao = 0, vbo = 0, art = 0, relief = 0, back = 0, back_fbo = 0, faces = 0;
    int back_w = 0, back_h = 0;
    GLint at_pic = -1, at_now = -1, at_shown = -1, at_unit = -1, at_tone = -1;
    int face_id[kFaces]; bool face_in[kFaces] = {}; float face_gain[kFaces] = {}; double face_used[kFaces] = {};
    std::vector<Quad> quads; std::vector<Say> says; bool typed = false; float grow = 1;
    Anim anim[4]; double clock = 0, host = 0; uint32_t flip = 0;
};
Renderer *g_r = nullptr;
Renderer &rr() { if (!g_r) { g_r = new Renderer; for (int &i : g_r->face_id) i = -1; } return *g_r; }

void fail(Renderer &r, const char *why) { r.state = -1; tk_hud_set_ready(0); std::fprintf(stdout, "thrillkill hud: %s\n", why); std::fflush(stdout); }

GLuint shader(Gl &g, GLenum kind, const char *src) {
    const GLuint o = g.CreateShader(kind);
    g.ShaderSource(o, 1, &src, nullptr); g.CompileShader(o);
    GLint ok = 0; g.GetShaderiv(o, 0x8B81, &ok);
    if (ok) return o;
    char log[1500] = ""; g.GetShaderInfoLog(o, sizeof log, nullptr, log); std::fprintf(stdout, "thrillkill hud: %s\n", log);
    g.DeleteShader(o); return 0;
}
void smooth(Gl &g, GLenum kind, bool mips) {
    g.TexParameteri(kind, 0x2801, mips ? 0x2703 : 0x2601); g.TexParameteri(kind, 0x2800, 0x2601);
    g.TexParameteri(kind, 0x2802, 0x812F); g.TexParameteri(kind, 0x2803, 0x812F);
}
/* Some portraits lie almost in the dark; at the size of the medallion they need more light. */
float face_light(const Pixels &p, const Head &h) {
    int bins[256] = {}, n = 0;
    for (int y = 0; y < p.h; y += 3) for (int x = 0; x < p.w; x += 3) {
        const float u = ((float)x / (float)p.w - h.x) / h.zoom, v = ((float)y / (float)p.h - h.y) / h.zoom;
        if (u * u + v * v > .45f) continue;
        const unsigned char *q = p.d.data() + (size_t)(y * p.w + x) * 4;
        ++bins[(q[0] * 54 + q[1] * 183 + q[2] * 19) >> 8]; ++n;
    }
    int at = 255; for (int left = n / 5; at > 0 && (left -= bins[at]) > 0;) --at;      /* the brightest fifth begins here */
    return std::clamp(118.f / (float)std::max(at, 1), 1.f, 2.6f);
}
bool init(Renderer &r, PsxTitleGoreProc proc) {
    if (r.state) return r.state > 0;
    Gl &g = r.gl; const char *missing = proc ? nullptr : "loader";
#define X(ret, n, a) if (!missing) { g.n = (ret(GLA *) a)proc("gl" #n); if (!g.n) missing = #n; }
    GL_FUNCS(X)
#undef X
    if (missing) { fail(r, "OpenGL functions missing, the original HUD stays"); return false; }
    const fs::path dir = tklayer::asset_dir("assets/hud/hud.png");
    if (dir.empty()) { fail(r, "assets/hud/hud.png not found, the original HUD stays"); return false; }
    const GLuint v = shader(g, 0x8B31, k_vs), f = shader(g, 0x8B30, k_fs);
    r.prog = v && f ? g.CreateProgram() : 0;
    if (r.prog) { g.AttachShader(r.prog, v); g.AttachShader(r.prog, f); g.LinkProgram(r.prog); }
    if (v) g.DeleteShader(v);
    if (f) g.DeleteShader(f);
    GLint ok = 0; if (r.prog) g.GetProgramiv(r.prog, 0x8B82, &ok);
    if (!ok) { if (r.prog) { g.DeleteProgram(r.prog); r.prog = 0; } fail(r, "shader rejected, the original HUD stays"); return false; }
    g.UseProgram(r.prog);
    int unit = 0; for (const char *n : {"u_back", "u_art", "u_relief", "u_face"}) g.Uniform1i(g.GetUniformLocation(r.prog, n), unit++);
    r.at_pic = g.GetUniformLocation(r.prog, "u_pic"); r.at_now = g.GetUniformLocation(r.prog, "u_now"); r.at_shown = g.GetUniformLocation(r.prog, "u_shown"); r.at_unit = g.GetUniformLocation(r.prog, "u_unit"); r.at_tone = g.GetUniformLocation(r.prog, "u_tone");
    g.UseProgram(0);
    g.GenVertexArrays(1, &r.vao); g.GenBuffers(1, &r.vbo); g.GenFramebuffers(1, &r.back_fbo);
    g.BindVertexArray(r.vao); g.BindBuffer(0x8892, r.vbo);
    for (GLuint i = 0; i < 4; ++i) { g.VertexAttribPointer(i, 4, 0x1406, 0, sizeof(Quad), (const void *)(uintptr_t)(i * 16)); g.EnableVertexAttribArray(i); g.VertexAttribDivisor(i, 1); }
    g.BindVertexArray(0); g.BindBuffer(0x8892, 0);
    r.files.ask(-1, dir / "hud.png"); r.files.ask(-2, dir / "relief.png");
    r.state = 2;
    return true;
}
/* Pictures that arrived. */
void take(Renderer &r) {
    Gl &g = r.gl; int id = 0; Pixels p;
    bool faces_dirty = false;
    while (r.files.get(id, p)) {
        g.ActiveTexture(0x84C0); g.PixelStorei(0x0CF2, 0); g.PixelStorei(0x0CF5, 4);
        if (id < 0) {
            if (p.d.empty() || (id == -1 && (p.w != kAtlasW || p.h != kAtlasH))) { fail(r, "assets/hud does not fit this build, the original HUD stays"); return; }
            if (id == -1) for (size_t i = 0; i < p.d.size(); i += 4) for (int k = 0; k < 3; ++k) p.d[i + (size_t)k] = (unsigned char)((p.d[i + (size_t)k] * p.d[i + 3] + 127) / 255);
            GLuint &t = id == -1 ? r.art : r.relief;
            if (!t) g.GenTextures(1, &t);
            g.BindTexture(TEX2D, t); g.TexImage2D(TEX2D, 0, RGBA8, p.w, p.h, 0, RGBA, U8, p.d.data()); smooth(g, TEX2D, true); g.GenerateMipmap(TEX2D); g.BindTexture(TEX2D, 0);
        } else if ((p.w == kFacePx || p.w == 2 * kFacePx) && p.w == p.h) {
            if (p.w != kFacePx) {                                       /* more than the panel can show: every four pixels become one */
                for (int y = 0; y < kFacePx; ++y) for (int x = 0; x < kFacePx; ++x) for (int k = 0; k < 4; ++k) {
                    const unsigned char *s = p.d.data() + (size_t)(2 * y * p.w + 2 * x) * 4 + k;
                    p.d[(size_t)(y * kFacePx + x) * 4 + (size_t)k] = (unsigned char)((s[0] + s[4] + s[p.w * 4] + s[p.w * 4 + 4] + 2) / 4);
                }
                p.w = p.h = kFacePx;
            }
            for (int i = 0; i < kFaces; ++i) if (r.face_id[i] == id) {
                r.face_gain[i] = face_light(p, k_head[id]);
                if (!r.faces) {
                    g.GenTextures(1, &r.faces); g.BindTexture(TEXARR, r.faces);
                    for (int l = 0, s = kFacePx; l < 6; ++l, s /= 2) g.TexImage3D(TEXARR, l, RGBA8, s, s, kFaces, 0, RGBA, U8, nullptr);
                    smooth(g, TEXARR, true); g.TexParameteri(TEXARR, 0x813D, 5);
                }
                g.BindTexture(TEXARR, r.faces); g.TexSubImage3D(TEXARR, 0, 0, 0, i, kFacePx, kFacePx, 1, RGBA, U8, p.d.data()); g.BindTexture(TEXARR, 0);
                r.face_in[i] = true;
                faces_dirty = true;
            }
        }
    }
    if (faces_dirty && r.faces) { g.ActiveTexture(0x84C0); g.BindTexture(TEXARR, r.faces); g.GenerateMipmap(TEXARR); g.BindTexture(TEXARR, 0); }
    if (r.state == 2 && r.art && r.relief) { r.state = 1; tk_hud_set_ready(1); }
}
int face_layer(Renderer &r, int id, double now) {
    int oldest = 0;
    for (int i = 0; i < kFaces; ++i) {
        if (r.face_id[i] == id) { r.face_used[i] = now; return r.face_in[i] ? i : -1; }
        if (r.face_id[i] < 0) { oldest = i; break; }
        if (r.face_used[i] < r.face_used[oldest]) oldest = i;
    }
    r.face_id[oldest] = id; r.face_in[oldest] = false; r.face_used[oldest] = now;
    const fs::path p = face_file(id);
    if (!p.empty()) r.files.ask(id, p);
    return -1;
}

float ease_drop(float t) {                 /* falls on its chain and swings out */
    if (t >= 1) return 1;
    return 1 - std::exp(-6.5f * t) * std::cos(9.5f * t);
}
struct Pen {                               /* design units (1/2160 of the picture's height) to pixels */
    std::vector<Quad> &out; float x0, y0, s; bool flip;
    float px(float x) const { return flip ? x0 - x * s : x0 + x * s; }
    void put(int kind, float x, float y, float w, float h, const float uv[4], const float (&a)[3], const float (&b)[4], bool mirror) {
        Quad q; const float l = px(x), r = px(x + w);
        q.box[0] = std::min(l, r); q.box[2] = std::max(l, r); q.box[1] = y0 + y * s; q.box[3] = y0 + (y + h) * s;
        const bool turn = flip && mirror;
        q.uv[0] = turn ? uv[2] : uv[0]; q.uv[2] = turn ? uv[0] : uv[2]; q.uv[1] = uv[1]; q.uv[3] = uv[3];
        q.a[0] = (float)kind; for (int i = 0; i < 3; ++i) q.a[i + 1] = a[i];
        for (int i = 0; i < 4; ++i) q.b[i] = b[i];
        out.push_back(q);
    }
    /* a forged piece, its art scaled by k, centre at (cx, cy) */
    void piece(int p, float cx, float cy, float k, float heat, float sweep, float glint, float alpha = 1, float angle = 0, bool mirror = false, float shadow = 0, bool turned = false, float tall = 1) {
        const Cell &c = k_cell[p]; const float w = (float)c.w * k, h = (float)c.h * k * tall;
        float uv[4] = {(float)c.x / kAtlasW, (float)c.y / kAtlasH, (float)(c.x + c.w) / kAtlasW, (float)(c.y + c.h) / kAtlasH};
        if (turned) std::swap(uv[0], uv[2]);
        if (shadow > 0) {                                                 /* soft, falls down and to the right of the piece */
            const float g = 15, gu = g / k / kAtlasW, gv = g / k / tall / kAtlasH, d = uv[0] < uv[2] ? 1.f : -1.f;
            const float wide[4] = {uv[0] - gu * d, uv[1] - gv, uv[2] + gu * d, uv[3] + gv};
            put(5, cx - w / 2 - g + (flip ? -5.f : 5.f), cy - h / 2 - g + 8, w + 2 * g, h + 2 * g, wide, {shadow, gu, gv}, {1, alpha, 0, flip && mirror ? -angle : angle}, mirror);
        }
        put(2, cx - w / 2, cy - h / 2, w, h, uv, {heat, sweep, glint}, {(flip && mirror) != turned ? -1.f : 1.f, alpha, 0, flip && mirror ? -angle : angle}, mirror);
    }
    /* a splash of blood: it lands, then runs a little */
    void blood(int p, float cx, float cy, float k, float age, float alpha, bool turned) {
        const Cell &c = k_cell[p]; const float grow = std::min(1.f, .45f + age * 7), run = 1 + .16f * (1 - std::exp(-age * .9f)), w = (float)c.w * k * grow, h = (float)c.h * k * grow;
        float uv[4] = {(float)c.x / kAtlasW, (float)c.y / kAtlasH, (float)(c.x + c.w) / kAtlasW, (float)(c.y + c.h) / kAtlasH};
        if (turned) std::swap(uv[0], uv[2]);
        put(2, cx - w / 2, cy - h * .42f, w, h * run, uv, {0, 0, 0}, {turned ? -1.f : 1.f, alpha, 1, 0}, false);
    }
    /* chains from above the picture down to (cx, cy) */
    void chain(float cx, float cy, float k, float sweep, float glint) {
        const Cell &c = k_cell[P_chain]; const float h = (float)c.h * k * .998f, top = -y0 / s;
        for (float y = cy - h / 2; y + h / 2 > top; y -= h) piece(P_chain, cx, y, k, 0, sweep, glint, 1, 0, false, .55f);
    }
    void chain_from(float cx, float from, float to, float k, float sweep, float glint) {
        const Cell &c = k_cell[P_chain]; const float w = (float)c.w * k, h = to - from, part = h / ((float)c.h * k);
        const float uv[4] = {(float)c.x / kAtlasW, (float)c.y / kAtlasH, (float)(c.x + c.w) / kAtlasW, ((float)c.y + (float)c.h * std::min(1.f, part)) / kAtlasH};
        if (h > 0) put(2, cx - w / 2, from, w, h, uv, {0, sweep, glint}, {1, 1, 0, 0}, false);
    }
    void light(float cx, float cy, float w, float h, float power, float r, float g, float b) { const float uv[4] = {0, 0, 1, 1}; put(4, cx - w / 2, cy - h / 2, w, h, uv, {power, 0, 0}, {r, g, b, 0}, false); }
    void dark(float cx, float cy, float w, float h, float power) { const float uv[4] = {0, 0, 1, 1}; put(0, cx - w / 2, cy - h / 2, w, h, uv, {power, 0, 0}, {0, 0, 0, 0}, false); }
};
void face_at(Pen &pen, const Renderer &r, int id, int layer, float cx, float cy, float rad, float heat) {
    const Head &h = k_head[id]; const float uv[4] = {h.x - h.zoom, h.y - h.zoom, h.x + h.zoom, h.y + h.zoom};
    pen.put(1, cx - rad, cy - rad, rad * 2, rad * 2, uv, {(float)layer, std::max(0.f, heat), heat < 0 ? 1.f : 0.f}, {layer >= 0 ? r.face_gain[layer] : 1.f, 0, 0, 0}, false);
}

void panel(Renderer &r, std::vector<Quad> &out, const tkhud::Frame &f, int s, const PsxTitleScreenDraw &d, double now, float dt, int wins) {
    const tkhud::Panel &p = f.panel[s]; Anim &a = r.anim[s];
    const float H = (float)d.h, W = (float)d.w;
    if (a.fighter != p.fighter || a.costume != p.costume || (uint32_t)(f.flip - a.flip + 24u) > 48u) { a = Anim{}; a.fighter = p.fighter; a.costume = p.costume; a.born = now; a.now = a.target = p.now; a.late = p.late; a.glint_at = now + .55; }
    a.flip = f.flip;
    if (p.now > a.target + .004f) { a.kick = std::min(1.f, a.kick + .35f + (p.now - a.target) * 4); if (now - a.glint_at > 1.6) a.glint_at = now; }
    a.target = p.now;
    const float follow = 1 - std::exp(-dt * 16);
    a.now += (p.now - a.now) * follow; a.late += (p.late - a.late) * follow;
    a.kick *= std::exp(-dt * 2.6f);
    const bool full = p.now > .985f;
    a.heat += ((full ? 1.f : 0.f) - a.heat) * (1 - std::exp(-dt * (full ? 2.2f : 5.f)));
    if (now - a.glint_at > 9.0 + s * .7) a.glint_at = now;
    if (p.combo > 0 && p.combo != a.combo) a.combo_at = now;
    a.combo = p.combo;
    if (p.kill && !a.kill) a.kill_at = now;
    a.kill = p.kill;
    if (p.kill) a.kill_light = p.kill_light;

    const float unit = H / 2160.f, left = (f.ox + f.kx * p.x) * W, wide = 120 * f.kx * W;
    const bool right = left + wide * .5f > W * .5f + 1;
    const float fit = r.grow;
    const float t = (float)(now - a.born);
    const float drop = -300 * (1 - ease_drop(t / .95f));
    /* Every panel reads the same way: portrait left, meter to the right. Those on the right half of the
     * picture still end at their outer edge, the bar's point (680) where the ring's spikes (-42) would reach. */
    constexpr float kSpan = 680 - 42;
    Pen pen{out, right ? left + wide - kSpan * unit * fit : left, (f.oy + f.ky * p.y) * H + (-92 + drop) * unit * fit, unit * fit, false};
    const float beat = a.heat * std::pow(std::max(0.f, std::sin((float)std::fmod(now, 512.0) * 6.4f)), 6.f);
    const float sweep_x = left + ((float)(now - a.glint_at) / .75f * 1.35f - .15f) * wide, glint = now - a.glint_at < .9 && now >= a.glint_at ? .8f : 0.f;
    const float shake = a.kick * a.kick * 3.2f, sx = shake * std::sin((float)std::fmod(now, 512.0) * 71), sy = shake * std::cos((float)std::fmod(now, 512.0) * 83);

    const float cx = 108 + sx, cy = 116 + sy;
    pen.dark(330, 118, 960, 400, .54f);
    if (a.heat > .01f) { pen.light(110, 116, 520, 520, a.heat * (.30f + .20f * beat), 1.f, .16f, .02f); pen.light(420, 150, 780, 260, a.heat * (.22f + .10f * beat), 1.f, .14f, .02f); }
    /* it hangs on chains */
    pen.chain(cx - 58, cy - 62, .42f, sweep_x, glint); pen.chain(cx + 58, cy - 62, .42f, sweep_x, glint);
    pen.chain(618 + sx * .4f, 132 + sy * .4f, .38f, sweep_x, glint);
    for (int i = 1; i >= 0; --i) if (p.mate[i].fighter >= 0) {           /* who else fights on this side */
        const tkhud::Mate &m = p.mate[i]; const float mx = cx + (i ? 92.f : -26.f) + 5 * std::sin((float)std::fmod(now, 512.0) * 1.3f + (float)i * 2) * std::exp(-t * .5f), my = cy + (i ? 152.f : 176.f), mr = 45;
        const int id = m.costume * 11 + m.fighter, l = face_layer(r, id, now);
        pen.chain_from(mx * .5f + cx * .5f, cy + 60, my - mr - 4, .34f, sweep_x, glint);
        face_at(pen, r, id, l, mx, my, mr, m.dead ? -1.f : 0.f);
        pen.piece(P_ring, mx, my, mr / 80 * 300.f / 640.f, 0, sweep_x, glint, 1, .7f + (float)i, false, .7f);
    }
    /* the meter: the tube, then its frame */
    const float full_uv[4] = {0, 0, 1, 1}, tube = 424, zero = 10;
    const auto level = [&](float v) { return v <= .0005f ? 0.f : zero + v * (tube - zero - 3); };
    pen.put(3, 205 + sx * .4f, 126.5f + sy * .4f, tube, 47, full_uv, {level(a.now), level(a.late), std::min(1.f, a.kick)}, {a.heat, (float)s * 1.7f + 1, 1, tube}, true);
    pen.piece(P_bar, 200 + 240 + sx * .4f, 150 + sy * .4f, .3125f, a.heat * .8f, sweep_x, glint, 1, 0, true, .55f, false, 1.2f);
    /* the medallion */
    const float rad = 80 * (1 + .015f * beat);
    const int id = p.costume * 11 + p.fighter, layer = face_layer(r, id, now);
    face_at(pen, r, id, layer, cx, cy, rad, std::min(1.f, a.heat * (.55f + .45f * beat)));
    // The optional portrait pack can be absent or still decoding. Keep a
    // readable slot number inside the glass until its portrait arrives.
    if (layer < 0) pen.piece(P_digit0 + s + 1, cx, cy, .32f, .28f + .55f * a.heat, sweep_x, glint);
    pen.piece(P_ring, cx, cy, 300.f / 640.f, a.heat, sweep_x, glint, 1, .05f * a.kick * std::sin((float)std::fmod(now, 512.0) * 38), true, .7f);
    /* the name, from the ring towards the middle of the picture */
    const auto say = [&](std::string w, float x, float y, float cap, int side, float pop, float alpha, float heat, bool hot, float glow) { r.says.push_back({std::move(w), pen.px(x), pen.y0 + y * pen.s, cap * pen.s, side, pop, alpha, heat, hot, glow}); };
    if (r.typed) say(p.name > 10 ? "Team " + std::to_string(p.name - 10) : tkfront::fighter_name(p.name), 210, 97, 53, 0, 1, 1, .10f + .85f * a.heat, false, .35f * a.heat);
    else {
        const int part = P_name00 + p.name; const float k = .62f, w = (float)k_cell[part].w * k, h = (float)k_cell[part].h * k;
        pen.piece(part, 206 + w / 2, 26 + h / 2, k, 0, sweep_x, glint * 1.2f, 1, 0, false, .85f);
    }
    if (wins >= 0) {
        const int n = wins <= 3 ? wins : 1;
        for (int i = 0; i < n; ++i) pen.piece(P_skull, 236 + (float)i * 60, 208, .34f, 0, sweep_x, glint, 1, 0, false, .8f);
        if (wins > 3) pen.piece(P_digit0 + std::min(9, wins), 292, 214, .23f, 0, sweep_x, glint, 1, 0, false, .8f);
    }
    /* hits in a row, and the bonus below them; the blood lies behind both */
    const bool hits = p.combo > 0 && p.combo_light > .02f;
    const float c = (float)(now - a.combo_at), kc = (float)(now - a.kill_at), row = wins > 0 ? 330.f : 300.f, low = row + (hits ? 162.f : 12.f);
    const float fade = std::min(1.f, p.combo_light * 2.4f) * std::min(1.f, c / .05f);
    if (hits) pen.dark(372, row + 14, 700, 300, .64f * fade);             /* flames and white tiles must not swallow it */
    if (hits) pen.blood(P_splash0 + (p.combo + s) % 3, 372, row + 14, 1.25f + .10f * std::min(6, p.combo), c, fade, (p.combo + s) / 3 % 2 != 0);
    const float gone = std::min(1.f, a.kill_light * 4) ;                  /* the last quarter of it fades */
    if (p.kill) {
        pen.light(372, low, 900, 330, .35f * std::exp(-kc * 2.2f), 1.f, .10f, .02f);
        pen.dark(372, low + 6, 1040, 300, .52f * gone * std::min(1.f, kc / .06f));
        pen.blood(P_splash1, 372, low + 14, 1.75f, kc, gone, s % 2 != 0);
    }
    if (hits) {
        const float pop = c < .16f ? 2.1f - 1.1f * (c / .16f) * (2 - c / .16f) : 1 + .05f * std::exp(-(c - .16f) * 9) * std::sin((c - .16f) * 40), size = p.combo >= 5 ? .60f : .54f;
        const int tens = p.combo / 10, ones = p.combo % 10, said = p.combo == 1 ? P_hit : P_hits;
        const float w1 = (float)k_cell[P_digit0 + ones].w * size, w0 = tens ? (float)k_cell[P_digit0 + tens].w * size : 0, w2 = (float)k_cell[said].w * .54f, gap = -30, total = w0 + (tens ? gap : 0) + w1 + gap + w2;
        float x = 372 - total / 2;
        const auto word = [&](int part, float w, float dy, float k, float tilt) { pen.piece(part, x + w / 2, row + dy, k, std::max(0.f, .9f - c * 3), sweep_x, std::max(glint, .9f * std::exp(-c * 5)), fade, tilt, false, .95f); x += w + gap; };
        if (r.typed) {                                                    /* number and word stand on one line, struck hot */
            const std::string n = std::to_string(p.combo); const float nc = p.combo >= 5 ? 142.f : 124.f, wc = 66; const tkkit::Type a1 = tkkit::title_type(nc), a2 = tkkit::title_type(wc); const float nw = tkkit::Kit::width(n, a1), ww = tkkit::Kit::width("Hits", a2), all = nw + 20 + ww, hot = std::max(.30f, 1.1f - c * 1.6f), x0 = 372 - all / 2;
            say(n, x0 + nw / 2, row + nc * .46f, nc, 1, pop, fade, hot, true, .5f * std::exp(-c * 3) + .18f); say(p.combo == 1 ? "Hit" : "Hits", x0 + nw + 20 + ww / 2, row + nc * .46f, wc, 1, 1 + (pop - 1) * .5f, fade, .25f, false, 0);
        } else {
        if (tens) word(P_digit0 + tens, w0, 0, size * pop, -.07f);
        word(P_digit0 + ones, w1, 0, size * pop, -.07f);
        word(said, w2, 30, .54f * (1 + (pop - 1) * .5f), -.03f);
        }
    }
    if (p.kill) {
        const float pop = kc < .2f ? 2.6f - 1.6f * (kc / .2f) * (2 - kc / .2f) : 1.f;
        if (r.typed) say("Kill Bonus!", 372, low + 48, 98, 1, pop, std::min(1.f, kc / .06f) * gone, .55f + .6f * std::exp(-kc * 2), true, .35f + .6f * std::exp(-kc * 2.2f));
        else pen.piece(P_kill, 372, low, .64f * pop, std::max(0.f, 1 - kc * 1.4f), sweep_x, std::exp(-kc * 2) + glint, std::min(1.f, kc / .06f) * gone, -.035f, false, .95f);
    }
}

/* How large the panels are drawn: 1 fills the 690 units they were made for. The wide layout leaves room for more. */
float size_of(const tkhud::Frame &f, const PsxTitleScreenDraw &d) {
    const float W = (float)d.w, unit = (float)d.h / 2160.f, wide = 120 * f.kx * W, was = std::min(1.f, wide / (690 * unit)); float at[4]; int n = 0;
    for (const tkhud::Panel &p : f.panel) if (p.on) at[n++] = (f.ox + f.kx * p.x) * W;
    std::sort(at, at + n); float room = 1e9f; const auto flip = [&](float left) { return left + wide * .5f > W * .5f + 1; };
    for (int i = 0; i + 1 < n; ++i) { const float a = at[i], b = at[i + 1]; room = std::min(room, flip(a) == flip(b) ? b - a : (b + wide - a) / 2); }
    if (n == 1) room = wide * 2;
    const float fits = (room / unit - 34) / 720, k = tk_hud_user_scale();      /* the player's size counts from what is shown at 100 % */
    return std::max(std::min(was, .7f) * std::min(k, 1.f), std::min(std::min(std::max(was, 1.12f), fits) * k, fits));
}
void write(Renderer &r, const PsxTitleScreenDraw &d, double now, float shown) {
    using namespace tkkit; if (!r.typed || r.says.empty()) return; Kit &k = kit();
    Target t; t.x = d.x; t.y = d.y; t.w = d.w; t.h = d.h; t.bind = d.bind_window; t.proc = d.proc; t.now = now; t.bright = gl_renderer_get_post_brightness(); t.gamma = gl_renderer_get_post_gamma(); if (!k.begin(t)) return;
    const float u = k.unit();
    for (const Say &s : r.says) {
        const float x = s.x / u, y = s.y / u, cap = s.cap / u; Type w = title_type(cap); w.shadow = 1; w.heat = std::min(s.heat, 1.3f); if (s.hot) { w.ink = kHot; w.halo = hex(0xFF5A10, .55f); }
        k.push(0, 0, s.pop, x, y - cap * .5f, s.alpha * shown); const float wide = Kit::width(s.s, w), cx = s.side == 1 ? x : s.side ? x - wide / 2 : x + wide / 2; if (s.glow > .01f) k.glow(cx, y - cap * .5f, wide * 1.5f + cap * 2, cap * 4.5f, hex(0xFF4A08, s.glow));
        k.text(x, y, s.s, w, (Side)s.side); k.pop();
    }
    k.end();
}

void draw(Renderer &r, const PsxTitleScreenDraw &d) {
    take(r);
    if (r.state != 1 || d.w < 16 || d.h < 16) return;
    uint32_t from = 0, to = 0; float t = 0;
    std::shared_ptr<const tkhud::Frame> f;
    if (d.between >= 0) { if (tk_frame_picture(&from, &to, &t)) { f = tkhud::frame(to); if (!f) f = tkhud::frame(from); } }
    else f = tkhud::frame(d.tag);
    if (!f) return;
    const float shown = tk_frame_shown(d.tag, d.between);
    if (shown < .004f) return;
    /* host time, but never more than the game itself moved on */
    const uint32_t step = f->flip - r.flip; r.flip = f->flip;
    const float dt = (float)std::clamp(d.now - r.host, 0.0, (step >= 1 && step <= 3 ? step : 1) / 30.0); r.host = d.now;
    const double now = r.clock += dt;
    std::vector<Quad> &q = r.quads; q.clear(); r.says.clear(); r.typed = tkkit::kit().open(d.proc);
    r.grow = size_of(*f, d);
    for (int s = 0; s < 4; ++s) if (f->panel[s].on) panel(r, q, *f, s, d, now, dt, s < 2 ? f->wins[s] : -1);     /* the game's two counts belong to the first two places, also while one panel is away */
    if (q.empty()) return;

    Gl &g = r.gl;
    // The metal only samples levels 2 through 5 of the old 1/8 copy.
    // Start one level smaller and retain the same screen-space blur radii.
    const int bw = std::max(8, d.w / 16), bh = std::max(8, d.h / 16);
    g.ActiveTexture(0x84C0);
    if (!r.back || bw != r.back_w || bh != r.back_h) {
        if (!r.back) g.GenTextures(1, &r.back);
        g.BindTexture(TEX2D, r.back); g.TexImage2D(TEX2D, 0, RGBA8, bw, bh, 0, RGBA, U8, nullptr); smooth(g, TEX2D, true);
        g.TexParameteri(TEX2D, 0x813D, 4); // GL_TEXTURE_MAX_LEVEL
        r.back_w = bw; r.back_h = bh;
    }
    d.bind_window();
    g.Disable(0x0C11); g.Disable(0x0B71); g.Disable(0x0B44);
    g.BindFramebuffer(DRAW_FBO, r.back_fbo); g.FramebufferTexture2D(DRAW_FBO, 0x8CE0, TEX2D, r.back, 0);
    g.ColorMask(1, 1, 1, 1);
    g.BlitFramebuffer(d.x, d.y, d.x + d.w, d.y + d.h, 0, 0, bw, bh, 0x4000, 0x2601);
    g.BindTexture(TEX2D, r.back); g.GenerateMipmap(TEX2D);
    d.bind_window();
    g.Viewport(d.x, d.y, d.w, d.h);
    g.UseProgram(r.prog);
    g.Uniform2f(r.at_pic, (float)d.w, (float)d.h); g.Uniform2f(r.at_tone, gl_renderer_get_post_brightness(), 1.f / std::max(gl_renderer_get_post_gamma(), .1f)); g.Uniform1f(r.at_now, (float)std::fmod(now, 512.0)); g.Uniform1f(r.at_shown, shown); g.Uniform1f(r.at_unit, (float)d.h / 2160.f);
    g.ActiveTexture(0x84C3); g.BindTexture(TEXARR, r.faces);
    g.ActiveTexture(0x84C2); g.BindTexture(TEX2D, r.relief);
    g.ActiveTexture(0x84C1); g.BindTexture(TEX2D, r.art);
    g.ActiveTexture(0x84C0); g.BindTexture(TEX2D, r.back);
    g.Enable(0x0BE2); g.BlendEquation(0x8006); g.BlendFuncSeparate(1, 0x0303, 1, 0x0303);
    g.BindVertexArray(r.vao); g.BindBuffer(0x8892, r.vbo); g.BufferData(0x8892, (ptrdiff_t)(q.size() * sizeof(Quad)), q.data(), 0x88E0);
    g.DrawArraysInstanced(5, 0, 4, (GLsizei)q.size());
    g.BindBuffer(0x8892, 0); g.BindVertexArray(0); g.UseProgram(0); g.Disable(0x0BE2);
    for (int i = 3; i >= 0; --i) { g.ActiveTexture(0x84C0u + (GLenum)i); g.BindTexture(i == 3 ? TEXARR : TEX2D, 0); }
    write(r, d, now, shown);
}

/* Black instead of the loading picture (tk_frame_tag.h), and the ways in and out: a fight the
 * player quits sinks into it, and the first pictures after it come up from it. */
constexpr double kSink = .12, kRise = .25;
struct Shade {
    void (GLA *Enable)(GLenum) = nullptr; void (GLA *Disable)(GLenum) = nullptr; void (GLA *Viewport)(GLint, GLint, GLsizei, GLsizei) = nullptr;
    void (GLA *ClearColor)(float, float, float, float) = nullptr; void (GLA *Clear)(unsigned) = nullptr; void (GLA *ColorMask)(GLboolean, GLboolean, GLboolean, GLboolean) = nullptr;
    void (GLA *BlendFuncSeparate)(GLenum, GLenum, GLenum, GLenum) = nullptr; void (GLA *BlendEquation)(GLenum) = nullptr;
    void (GLA *GenVertexArrays)(GLsizei, GLuint *) = nullptr; void (GLA *DeleteVertexArrays)(GLsizei, const GLuint *) = nullptr; void (GLA *BindVertexArray)(GLuint) = nullptr;
    GLuint (GLA *CreateShader)(GLenum) = nullptr; void (GLA *ShaderSource)(GLuint, GLsizei, const char *const *, const GLint *) = nullptr; void (GLA *CompileShader)(GLuint) = nullptr; void (GLA *DeleteShader)(GLuint) = nullptr;
    GLuint (GLA *CreateProgram)(void) = nullptr; void (GLA *AttachShader)(GLuint, GLuint) = nullptr; void (GLA *LinkProgram)(GLuint) = nullptr; void (GLA *GetProgramiv)(GLuint, GLenum, GLint *) = nullptr;
    void (GLA *DeleteProgram)(GLuint) = nullptr; void (GLA *UseProgram)(GLuint) = nullptr; GLint (GLA *GetUniformLocation)(GLuint, const char *) = nullptr; void (GLA *Uniform1f)(GLint, float) = nullptr;
    void (GLA *DrawArrays)(GLenum, GLint, GLsizei) = nullptr;
    int state = 0; GLuint prog = 0, vao = 0; GLint at = -1;        /* 0 new, 1 ready, 2 black only: no way out but at once, -1 failed */
    double deep = 0, seen = -1;        /* 0 clear .. 1 black */
} g_shade;
std::atomic<int> g_shading{0};             /* the last picture was black or still coming up */

bool shade_init(Shade &s, PsxTitleGoreProc proc) {
    if (s.state) return s.state > 0;
    bool all = proc != nullptr;
#define L(n) if (all) { s.n = (decltype(s.n))proc("gl" #n); all = s.n != nullptr; }
    L(Enable) L(Disable) L(Viewport) L(ClearColor) L(Clear) L(ColorMask) L(BlendFuncSeparate) L(BlendEquation) L(GenVertexArrays) L(DeleteVertexArrays) L(BindVertexArray)
    L(CreateShader) L(ShaderSource) L(CompileShader) L(DeleteShader) L(CreateProgram) L(AttachShader) L(LinkProgram) L(GetProgramiv) L(DeleteProgram) L(UseProgram) L(GetUniformLocation) L(Uniform1f) L(DrawArrays)
#undef L
    if (!all) { s.state = -1; std::fprintf(stdout, "thrillkill loading: OpenGL functions missing; the picture stays\n"); return false; }
    const char *const src[2] = {"#version 330\nvoid main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(p*2.-1.,0.,1.);}",
                                "#version 330\nuniform float u_dark;out vec4 o;void main(){o=vec4(0.,0.,0.,u_dark);}"};
    s.prog = s.CreateProgram();
    for (int i = 0; i < 2; ++i) { const GLuint o = s.CreateShader(i ? 0x8B30 : 0x8B31); s.ShaderSource(o, 1, &src[i], nullptr); s.CompileShader(o); s.AttachShader(s.prog, o); s.DeleteShader(o); }
    GLint ok = 0; s.LinkProgram(s.prog); s.GetProgramiv(s.prog, 0x8B82, &ok);
    if (!ok) { s.DeleteProgram(s.prog); s.prog = 0; s.state = 2; return true; }
    s.at = s.GetUniformLocation(s.prog, "u_dark"); s.GenVertexArrays(1, &s.vao); s.state = 1;
    return true;
}
/* Over all other layers and the whole window, whatever stands beside the picture. */
void shade(const PsxTitleScreenDraw &d) {
    Shade &s = g_shade;
    const bool black = d.tag == TK_FRAME_BLACK;
    const bool leaving = tk_frame_leaving() != 0;
    if (!black && !leaving && s.deep <= 0) { g_shading.store(0); return; }
    if (!shade_init(s, d.proc)) { s.deep = 0; g_shading.store(0); return; }
    /* The first pictures of a fight take longer to draw: such a step counts as two frames, or the way up would be over unseen. */
    const double step = (psx_capture_requested() || s.seen < 0) ? 1 / 60.0 : std::clamp(d.now - s.seen, 0.0, 1 / 30.0); s.seen = d.now;
    s.deep = black ? 1 : s.state != 1 ? 0 : std::clamp(s.deep + (leaving ? step / kSink : -step / kRise), 0.0, 1.0);
    g_shading.store(s.deep > 0);
    if (s.deep <= 0) return;
    const float dark = (float)(s.deep * s.deep * (3 - 2 * s.deep));
    d.bind_window(); s.Disable(0x0C11); s.Disable(0x0B71); s.Disable(0x0B44); s.ColorMask(1, 1, 1, 1);
    if (black) { s.ClearColor(0, 0, 0, 1); s.Clear(0x4000); return; }
    s.Viewport(0, 0, 2 * d.x + d.w, 2 * d.y + d.h);
    s.Enable(0x0BE2); s.BlendEquation(0x8006); s.BlendFuncSeparate(0, 0x0303, 0, 1);
    s.UseProgram(s.prog); s.Uniform1f(s.at, dark); s.BindVertexArray(s.vao); s.DrawArrays(4, 0, 3);
    s.BindVertexArray(0); s.UseProgram(0); s.Disable(0x0BE2);
}
/* The game's screen and the layers over it. */
void layers(const PsxTitleScreenDraw &d) {
    if (tkmenu::wanted()) { PsxTitleScreenDraw m = d; if (m.tag == TK_FRAME_BLACK) m.tag = 0; tkmenu::draw(m); }      /* its art comes in meanwhile */
    if (tk_hud_wanted()) {
        Renderer &r = rr();
        if (init(r, d.proc)) draw(r, d);
    }
    if (tk_words_wanted()) tkwords::draw(d);           /* a pause dims the fight display, too */
}
} // namespace

extern "C" int psx_title_screen_wanted(void) { return (tk_hud_wanted() && !(g_r && g_r->state < 0)) || tk_words_wanted() || tkmenu::wanted() || tkmoviehd::film15() >= 0 || tk_frame_covered() || tk_frame_leaving() || g_shading.load(); }
extern "C" int psx_title_screen_live(void) { return tkmenu::live() || tkwords::live() || tkmoviehd::film15() >= 0 || tk_frame_leaving() || g_shading.load(); }
extern "C" void psx_title_screen_draw(const PsxTitleScreenDraw *d) {
    if (!d || !d->bind_window) return;
    if (const int lba = tkmoviehd::film15(); lba >= 0) { tkmoviehd::draw(*d, lba); return; }
    tkmoviehd::idle();
    layers(*d);
    shade(*d);
}
extern "C" void psx_title_film_draw(const PsxTitleScreenDraw *d, int lba) { if (d && d->bind_window) tkmoviehd::draw(*d, lba); }
extern "C" void psx_title_screen_release(int lost) {
    tkmoviehd::release(lost != 0);
    tkwords::release(lost != 0);
    tkmenu::release(lost != 0);
    if (!lost && g_shade.vao) { g_shade.DeleteVertexArrays(1, &g_shade.vao); g_shade.DeleteProgram(g_shade.prog); }
    g_shade = {}; g_shading.store(0);
    tkkit::kit().release(lost != 0);                   /* the menus over the picture use it, too, also while the drawn screens are off */
    if (!g_r) return;
    tk_hud_set_ready(0);
    Renderer &r = *g_r; Gl &g = r.gl;
    if (!lost && r.vao) {
        for (const GLuint t : {r.art, r.relief, r.back, r.faces}) if (t) g.DeleteTextures(1, &t);
        g.DeleteBuffers(1, &r.vbo); g.DeleteVertexArrays(1, &r.vao); g.DeleteFramebuffers(1, &r.back_fbo);
        if (r.prog) g.DeleteProgram(r.prog);
    }
    delete g_r; g_r = nullptr;
}
