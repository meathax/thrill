/*
 * tk_nextgen_gfx.cpp — Thrill Kill PC Real-Time Next-Gen Multi-Pass GPU Pipeline
 *
 * Implements:
 *   1. Full live hardware enhancement wiring (texture filtering, 16x AF,
 *      PGXP vertex/projection/color/seam/depth-buffer, perspective texturing,
 *      AMD FSR 1.0 EASU+RCAS, FXAA/FXAA-HQ, dithering, FMV Bicubic+Chroma,
 *      HD texture mode, Display Brightness/Gamma, internal scale live).
 *   2. 15-pass GLSL 330 Next-Gen shader pipeline (`tk_nextgen.pfx`):
 *      - Zero-halo PGXP view-space normal + Sobel micro-relief + wet/blood/metal roughness
 *      - Live triangle BVH, soft key shadows, diffuse bounce and emitter gathering
 *      - Half-res Horizon GTAO + Screen-Space Colored Bounce GI (raster fallback)
 *      - Half-res depth-raymarched Screen-Space Reflections (SSR)
 *      - Separable depth/normal/mask-aware joint bilateral denoiser
 *      - Linear HDR Cook-Torrance GGX PBR + wet clearcoat + fighter rim +
 *        per-arena animated dual lights + volumetric arena haze & scattering
 *      - Quarter-res Karis-averaged firefly-free HDR Bloom + wide Gaussian
 *      - CAS sharpening + selectable Filmic ACES / Neutral PBR / Gritty Noir /
 *        Vivid HDR tone mapping + authored arena grading + strict 2D HUD
 *        exemption + Trinitron Aperture Grille / Scanlines CRT + IGN dither
 *   3. All 11 authored per-arena lighting profiles synced live from stage_id.
 */

#include "tk_nextgen_gfx.h"
#include "tk_light_live.h"
#include "../title/tk_match_profile.h"
#include "../title/tk_timeline.h"
#include "tk_light_render.h"
#include "tk_light_upscale.h"
#include "tk_live_scene.h"
#include "../title/psx_title_shadow.h"

#include "gpu_gl_renderer.h"
#include "gpu_hd_textures.h"
#include "gpu_render.h"
#include "host_overlay.h"
#include "pgxp.h"
#include "video_texture_filter.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

/* Declared in psxrecomp/runtime/include/gpu.h, gte.h, and
 * src/render/tk_presentation_provider.h — forward-declared cleanly here with
 * exact C linkage so unit tests with mock host stubs don't need full emulator
 * CPU/GTE/presentation struct headers. */
extern "C" {
void gpu_texture_correction_set(int enabled);
void gte_geometry_correction_set(int enabled);
void tk_presentation_provider_set_render_flags(bool perspective_uv, bool allow_dither);
#if defined(__GNUC__) || defined(__clang__)
/* Weak no-op fallbacks so synthetic harness targets that mock only a subset of
 * runtime PGXP / presentation symbols (e.g. test_header_glue.cpp) stay link-
 * compatible; real builds and full mocks provide strong definitions that win
 * unconditionally. */
__attribute__((weak, noinline)) void pgxp_set_cpu_mode(int) {}
__attribute__((weak, noinline)) void pgxp_set_culling(int) {}
__attribute__((weak, noinline)) void pgxp_set_tolerance(float) {}
__attribute__((weak, noinline)) void pgxp_set_position_fallback(int) {}
__attribute__((weak, noinline)) void tk_presentation_provider_set_render_flags(bool, bool) {}
#endif
}

namespace {

/* ============================================================================
 * 1. Authored Per-Arena Lighting, Atmosphere & Color Grade Table
 *    Mirrors `profiles/tk-us-19981013-uncensored/remaster/arenas/<arena>.json`
 * ============================================================================ */

constexpr TkNextGenArenaProfile kDefaultMenuProfile = {
    /* stage_id     */ 0,
    /* arena_id     */ "gothic_default",
    /* display_name */ "Thrill Kill Gothic Baseline",
    /* key_color    */ { 0.92f, 0.84f, 0.78f }, 2.10f, { 0.25f, -0.82f, 0.51f }, 0.0f, 0.0f,
    /* fill_color   */ { 0.62f, 0.24f, 0.28f }, 1.05f, { -0.60f, -0.35f, -0.72f },
    /* fog          */ { 0.28f, 0.24f, 0.28f }, 0.022f,
    /* gi & rough   */ { 0.26f, 0.22f, 0.24f }, 0.30f,
    /* exposure     */ -0.15f, 1.45f, 0.34f,
    /* lift/gain    */ { 0.001f, 0.000f, 0.001f }, { 1.02f, 0.99f, 0.98f },
    /* sat/con/lift */ 1.02f, 1.08f, 0.05f
};

constexpr TkNextGenArenaProfile kArenaProfiles[] = {
    /* Stage 4: Slaughterhouse of Flesh (PSXDATA/ARENAS/SLGHT.DTA) */
    {
        4, "slaughterhouse_of_flesh", "Slaughterhouse of Flesh",
        { 0.92f, 0.88f, 0.80f }, 2.30f, { 0.00f, -0.78f, 0.62f }, 0.0f, 0.0f,
        { 0.88f, 0.85f, 0.78f }, 1.45f, { -0.74f, -0.62f, -0.26f },
        { 0.48f, 0.52f, 0.58f }, 0.030f,
        { 0.28f, 0.30f, 0.34f }, 0.26f,
        -0.15f, 1.60f, 0.32f,
        { 0.000f, 0.001f, 0.002f }, { 1.00f, 1.00f, 1.02f },
        0.96f, 1.07f, 0.05f
    },
    /* Stage 5: Chamber of Anguish (PSXDATA/ARENAS/CHMBR.DTA) */
    {
        5, "chamber_of_anguish", "Chamber of Anguish",
        { 0.84f, 0.86f, 0.90f }, 2.40f, { 0.00f, -0.98f, 0.20f }, 0.5f, 0.05f,
        { 0.74f, 0.16f, 0.22f }, 1.25f, { 0.58f, -0.46f, 0.67f },
        { 0.58f, 0.60f, 0.64f }, 0.032f,
        { 0.24f, 0.19f, 0.22f }, 0.32f,
        -0.25f, 1.45f, 0.30f,
        { 0.001f, 0.000f, 0.001f }, { 1.01f, 0.99f, 1.01f },
        0.97f, 1.09f, 0.05f
    },
    /* Stage 6: The Crematorium (PSXDATA/ARENAS/CREM.DTA) */
    {
        6, "the_crematorium", "The Crematorium",
        { 0.95f, 0.52f, 0.18f }, 2.55f, { 0.00f, -0.25f, 0.97f }, 3.5f, 0.09f,
        { 0.76f, 0.68f, 0.56f }, 1.15f, { -0.14f, -0.96f, -0.24f },
        { 0.64f, 0.36f, 0.16f }, 0.046f,
        { 0.36f, 0.22f, 0.12f }, 0.34f,
        -0.25f, 1.50f, 0.34f,
        { 0.002f, 0.000f, 0.000f }, { 1.03f, 0.98f, 0.93f },
        0.99f, 1.09f, 0.05f
    },
    /* Stage 8: The Lavatory (PSXDATA/ARENAS/BATH.DTA) */
    {
        8, "the_lavatory", "The Lavatory",
        { 0.68f, 0.84f, 0.62f }, 2.15f, { 0.00f, -1.00f, 0.00f }, 11.5f, 0.06f,
        { 0.60f, 0.72f, 0.50f }, 0.95f, { 0.58f, -0.70f, 0.41f },
        { 0.36f, 0.46f, 0.34f }, 0.036f,
        { 0.28f, 0.38f, 0.25f }, 0.22f,
        -0.20f, 1.45f, 0.28f,
        { 0.000f, 0.003f, 0.000f }, { 0.96f, 1.02f, 0.92f },
        0.94f, 1.06f, 0.05f
    },
    /* Stage 9: Insane Asylum (PSXDATA/ARENAS/ASYL.DTA) */
    {
        9, "insane_asylum", "Insane Asylum",
        { 0.76f, 0.82f, 0.88f }, 2.05f, { 0.00f, -1.00f, 0.00f }, 14.0f, 0.03f,
        { 0.68f, 0.76f, 0.86f }, 0.95f, { 0.78f, -0.58f, -0.22f },
        { 0.56f, 0.60f, 0.66f }, 0.020f,
        { 0.34f, 0.37f, 0.41f }, 0.28f,
        -0.10f, 1.55f, 0.30f,
        { 0.000f, 0.000f, 0.002f }, { 0.97f, 0.99f, 1.03f },
        0.88f, 1.06f, 0.05f
    },
    /* Stage 10: Sewer of Styx (PSXDATA/ARENAS/SEWER.DTA) */
    {
        10, "sewer_of_styx", "Sewer of Styx",
        { 0.44f, 0.78f, 0.42f }, 2.65f, { 0.00f, -0.96f, 0.28f }, 1.2f, 0.04f,
        { 0.88f, 0.68f, 0.46f }, 1.15f, { 0.65f, -0.55f, -0.52f },
        { 0.30f, 0.48f, 0.30f }, 0.060f,
        { 0.22f, 0.34f, 0.20f }, 0.24f,
        -0.28f, 1.35f, 0.34f,
        { 0.000f, 0.002f, 0.000f }, { 1.02f, 1.00f, 0.96f },
        0.98f, 1.08f, 0.05f
    },
    /* Stage 11: Sinner's Cell (PSXDATA/ARENAS/CELL.DTA) */
    {
        11, "sinners_cell", "Sinner's Cell",
        { 0.64f, 0.78f, 0.94f }, 2.75f, { 0.64f, -0.62f, 0.45f }, 0.0f, 0.0f,
        { 0.40f, 0.52f, 0.68f }, 0.82f, { -0.68f, -0.45f, -0.58f },
        { 0.46f, 0.58f, 0.74f }, 0.038f,
        { 0.18f, 0.24f, 0.32f }, 0.38f,
        -0.28f, 1.50f, 0.32f,
        { 0.000f, 0.001f, 0.003f }, { 0.95f, 0.99f, 1.05f },
        0.93f, 1.11f, 0.05f
    },
    /* Stage 12: Homicide Avenue (PSXDATA/ARENAS/ALLEY.DTA) */
    {
        12, "homicide_avenue", "Homicide Avenue",
        { 0.42f, 0.56f, 0.88f }, 2.35f, { 0.28f, -0.88f, -0.38f }, 0.0f, 0.0f,
        { 0.88f, 0.14f, 0.12f }, 1.55f, { -0.55f, -0.42f, 0.72f },
        { 0.18f, 0.24f, 0.38f }, 0.042f,
        { 0.11f, 0.15f, 0.28f }, 0.28f,
        -0.32f, 1.40f, 0.34f,
        { 0.000f, 0.000f, 0.003f }, { 0.96f, 0.98f, 1.05f },
        0.97f, 1.10f, 0.05f
    },
    /* Stage 13: Sacrificial Ruins (PSXDATA/ARENAS/RUINS.DTA) */
    {
        13, "sacrificial_ruins", "Sacrificial Ruins",
        { 0.96f, 0.56f, 0.22f }, 2.45f, { 0.55f, -0.68f, 0.48f }, 4.6f, 0.11f,
        { 0.92f, 0.50f, 0.18f }, 1.95f, { -0.62f, -0.64f, -0.45f },
        { 0.58f, 0.34f, 0.16f }, 0.044f,
        { 0.34f, 0.20f, 0.10f }, 0.45f,
        -0.30f, 1.45f, 0.34f,
        { 0.002f, 0.001f, 0.000f }, { 1.04f, 0.98f, 0.91f },
        1.00f, 1.12f, 0.05f
    },
    /* Stage 14: Dante's Cage (PSXDATA/ARENAS/CAGE.DTA) */
    {
        14, "dantes_cage", "Dante's Cage",
        { 0.95f, 0.42f, 0.12f }, 2.90f, { 0.00f, 1.00f, 0.00f }, 3.2f, 0.08f,
        { 0.92f, 0.36f, 0.10f }, 1.45f, { 0.45f, 0.89f, 0.00f },
        { 0.76f, 0.30f, 0.10f }, 0.052f,
        { 0.46f, 0.21f, 0.08f }, 0.30f,
        -0.20f, 1.55f, 0.34f,
        { 0.002f, 0.000f, 0.000f }, { 1.05f, 0.97f, 0.90f },
        1.03f, 1.12f, 0.05f
    },
    /* Stage 15: Practice Room (PSXDATA/ARENAS/PRACT.DTA) */
    {
        15, "practice", "Practice Room",
        { 0.95f, 0.95f, 0.95f }, 2.00f, { 0.00f, -0.97f, -0.24f }, 0.0f, 0.0f,
        { 0.80f, 0.80f, 0.82f }, 0.75f, { 0.58f, -0.58f, -0.58f },
        { 0.35f, 0.35f, 0.38f }, 0.000f,
        { 0.32f, 0.32f, 0.32f }, 0.35f,
        0.00f, 1.70f, 0.28f,
        { 0.000f, 0.000f, 0.000f }, { 1.00f, 1.00f, 1.00f },
        1.00f, 1.02f, 0.04f
    }
};

/* ============================================================================
 * 2. Multi-Pass Next-Gen GLSL 330 Shader Pipeline (`tk_nextgen.pfx`)
 *
 * Remember: `gl_postfx.inc` prepends:
 *   #version 330
 *   in vec2 v_uv; out vec4 o;
 *   uniform vec2 u_rcp; uniform vec2 u_size; uniform ivec2 u_org;
 *   uniform float u_time; uniform vec4 u_proj;
 *   uniform sampler2D <inputs>;
 *   uniform <type> <uniforms>;
 * and set_chain() puts TK_TRACED before each body: true with Path Tracing on, a constant,
 * so that the everyday shader does not carry the traced one along.
 * ============================================================================ */

/* Normal and signed roughness in 32 bits: the normal faces the camera, 12 bits an axis on the
 * folded square; roughness has 7 bits, finer where it is smooth. Read it unfiltered. */
#define TK_GBUF R"GLSL(
vec4 packGbuf(vec3 n, float rough) {
  vec2 e = n.xy / (abs(n.x) + abs(n.y) + max(n.z, 0.0));
  ivec2 q = ivec2(vec2(e.x + e.y, e.x - e.y) * 2047.5 + 2048.0);
  int r = rough == 0.0 ? 0 : 1 + int(clamp(log2(abs(rough) / 0.12) * 43.0, 0.0, 126.0) + 0.5);
  return vec4(q.x >> 4, q.y >> 4, (q.x & 15) << 4 | (q.y & 15), rough < 0.0 ? r + 128 : r) / 255.0;
}
vec4 readGbuf(sampler2D s, vec2 uv) {
  ivec4 b = ivec4(textureLod(s, uv, 0.0) * 255.0 + 0.5);
  vec2 e = (vec2(b.x << 4 | b.z >> 4, b.y << 4 | (b.z & 15)) - 2047.5) / 2047.5;
  vec2 p = vec2(e.x + e.y, e.x - e.y) * 0.5;
  float r = float(b.w & 127);
  r = r < 0.5 ? 0.0 : 0.12 * exp2((r - 1.0) / 43.0);
  return vec4(normalize(vec3(p, 1.0 - abs(p.x) - abs(p.y))), b.w > 127 ? -r : r);
}
)GLSL"

/* Pass 1: View-space normal reconstruction + Sobel micro-relief + roughness/wetness.
 * Output: .xyz = signed unit view-space normal (+X right, +Y up, +Z toward camera),
 *         .w   = signed roughness (negative for fighters, zero for masked HUD). */
static const char kShaderGbuf[] =
#include "tk_live_trace.glsl.h"
TK_GBUF R"GLSL(
uniform sampler2D u_tk_gore;   /* Ultra Gore: share already lit, wetness, roughness, coverage */
uniform float u_tk_gore_on;
vec3 viewPos(vec2 uv, float sz) {
  return vec3((uv.x - u_proj.y) * u_proj.w * u_proj.x * sz,
              (uv.y - u_proj.z) * u_proj.x * sz,
              -sz);
}
float lumaSrgb(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }

void main() {
  float m = textureLod(u_mask, v_uv, 0.0).r;
  float sz = textureLod(u_depth, v_uv, 0.0).r;
  if (m < 0.5 || sz <= 0.5) {
    o = packGbuf(vec3(0.0, 0.0, 1.0), 0.0);
    return;
  }
  vec3 c = textureLod(u_src, v_uv, 0.0).rgb;
  vec3 N = vec3(0.0, 0.0, 1.0);
  bool hasDepth = true;

  if (hasDepth) {
    /* Resolution-adaptive step prevents sub-pixel depth quantization noise while
     * depth-guarded central differences keep continuous floors/walls silky-smooth
     * (never collapsing to flat plateaus or snapping into 1px silhouette lines). */
    vec2 stepUv = max(u_rcp, vec2(1.0 / 960.0, 1.0 / 540.0));
    vec2 dxUv = vec2(stepUv.x, 0.0);
    vec2 dyUv = vec2(0.0, stepUv.y);
    float szL = textureLod(u_depth, clamp(v_uv - dxUv, vec2(0.0005), vec2(0.9995)), 0.0).r;
    float szR = textureLod(u_depth, clamp(v_uv + dxUv, vec2(0.0005), vec2(0.9995)), 0.0).r;
    float szD = textureLod(u_depth, clamp(v_uv - dyUv, vec2(0.0005), vec2(0.9995)), 0.0).r;
    float szU = textureLod(u_depth, clamp(v_uv + dyUv, vec2(0.0005), vec2(0.9995)), 0.0).r;

    vec3 P = viewPos(v_uv, sz);
    float dL = (szL > 0.5) ? abs(szL - sz) : 1e9;
    float dR = (szR > 0.5) ? abs(szR - sz) : 1e9;
    float dD = (szD > 0.5) ? abs(szD - sz) : 1e9;
    float dU = (szU > 0.5) ? abs(szU - sz) : 1e9;

    float maxJump = max(64.0, sz * 0.06);
    vec3 dPdx;
    if (dL < maxJump && dR < maxJump) {
      dPdx = 0.5 * (viewPos(v_uv + dxUv, szR) - viewPos(v_uv - dxUv, szL));
    } else if (dR < dL && dR < maxJump) {
      dPdx = viewPos(v_uv + dxUv, szR) - P;
    } else if (dL < maxJump) {
      dPdx = P - viewPos(v_uv - dxUv, szL);
    } else {
      dPdx = vec3(1.0, 0.0, 0.0);
    }

    vec3 dPdy;
    if (dD < maxJump && dU < maxJump) {
      dPdy = 0.5 * (viewPos(v_uv + dyUv, szU) - viewPos(v_uv - dyUv, szD));
    } else if (dU < dD && dU < maxJump) {
      dPdy = viewPos(v_uv + dyUv, szU) - P;
    } else if (dD < maxJump) {
      dPdy = P - viewPos(v_uv - dyUv, szD);
    } else {
      dPdy = vec3(0.0, 1.0, 0.0);
    }

    vec3 Ng = cross(dPdx, dPdy);
    float len2 = dot(Ng, Ng);
    if (len2 > 1e-10) {
      N = Ng * inversesqrt(len2);
      if (N.z < 0.0) N = -N;
    }
  }

  /* Depth- and mask-guarded Sobel micro-relief perturbation so brick mortar,
   * chains, leather seams, gore splatters, and cage steel catch real specular! */
  float dynMode = u_cfg_a.z;
  if (dynMode > 0.5) {
    vec2 s = u_rcp * 1.25;
    float mL = textureLod(u_mask, v_uv - vec2(s.x, 0.0), 0.0).r;
    float mR = textureLod(u_mask, v_uv + vec2(s.x, 0.0), 0.0).r;
    float mD = textureLod(u_mask, v_uv - vec2(0.0, s.y), 0.0).r;
    float mU = textureLod(u_mask, v_uv + vec2(0.0, s.y), 0.0).r;
    float depthGuard = 1.0;
    if (hasDepth) {
      float zMax = max(max(abs(textureLod(u_depth, v_uv + vec2(s.x, 0.0), 0.0).r - sz),
                           abs(textureLod(u_depth, v_uv - vec2(s.x, 0.0), 0.0).r - sz)),
                       max(abs(textureLod(u_depth, v_uv + vec2(0.0, s.y), 0.0).r - sz),
                           abs(textureLod(u_depth, v_uv - vec2(0.0, s.y), 0.0).r - sz)));
      depthGuard = 1.0 - smoothstep(max(48.0, sz * 0.04), max(120.0, sz * 0.09), zMax);
    }
    if (mL > 0.5 && mR > 0.5 && mD > 0.5 && mU > 0.5 && depthGuard > 0.05) {
      float lC  = lumaSrgb(c);
      float lL  = lumaSrgb(textureLod(u_src, v_uv - vec2(s.x, 0.0), 0.0).rgb);
      float lR  = lumaSrgb(textureLod(u_src, v_uv + vec2(s.x, 0.0), 0.0).rgb);
      float lD  = lumaSrgb(textureLod(u_src, v_uv - vec2(0.0, s.y), 0.0).rgb);
      float lU  = lumaSrgb(textureLod(u_src, v_uv + vec2(0.0, s.y), 0.0).rgb);
      float lTL = lumaSrgb(textureLod(u_src, v_uv + vec2(-s.x,  s.y), 0.0).rgb);
      float lTR = lumaSrgb(textureLod(u_src, v_uv + vec2( s.x,  s.y), 0.0).rgb);
      float lBL = lumaSrgb(textureLod(u_src, v_uv + vec2(-s.x, -s.y), 0.0).rgb);
      float lBR = lumaSrgb(textureLod(u_src, v_uv + vec2( s.x, -s.y), 0.0).rgb);

      float gx = (lTR + 2.0 * lR + lBR) - (lTL + 2.0 * lL + lBL);
      float gy = (lTL + 2.0 * lU + lTR) - (lBL + 2.0 * lD + lBR);
      float bumpStrength = (TK_TRACED ? 0.19 : (dynMode > 1.5 ? 0.68 : 0.38)) * depthGuard;
      /* Soft-clamp gradient so hard PS1 texture borders never flip normals. */
      vec2 g = clamp(vec2(-gx, -gy) * bumpStrength, vec2(-0.62), vec2(0.62));
      vec3 upVec = abs(N.y) < 0.92 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
      vec3 T = normalize(cross(upVec, N));
      vec3 B = cross(N, T);
      N = normalize(N + T * g.x + B * g.y);
      if (N.z < 0.05) N = normalize(vec3(N.xy, 0.05));
    }
  }

  /* Physically plausible surface roughness estimation:
   * - Fresh crimson blood pools -> glossy wet clearcoat (0.15)
   * - Upward-facing arena floors -> arena authored min_floor_roughness + puddle patchiness
   * - Low-saturation mid/high luma steel/metal -> 0.28..0.40
   * - Gritty brick/skin/fabric -> 0.58..0.78 */
  float luma = lumaSrgb(c);
  float cMax = max(c.r, max(c.g, c.b));
  float cMin = min(c.r, min(c.g, c.b));
  float sat  = (cMax > 1e-4) ? (cMax - cMin) / cMax : 0.0;

  float bloodMask = smoothstep(0.12, 0.26, c.r) *
                    smoothstep(0.08, 0.24, c.r - max(c.g, c.b) * 1.28);
  float metalMask = (1.0 - smoothstep(0.10, 0.26, sat)) *
                    smoothstep(0.22, 0.62, luma);
  float floorMask = smoothstep(0.45, 0.78, N.y);

  float rough = 0.66 - 0.10 * smoothstep(0.15, 0.75, luma);
  float minFloor = clamp(u_arena_gi.w, 0.16, 0.55);
  /* Organic floor dampness variation from screen/view hash so floors look damp, not plastic. */
  float puddle = 0.5 + 0.5 * sin(v_uv.x * 23.0 + sin(v_uv.y * 17.0)) *
                             cos(v_uv.y * 19.0 - cos(v_uv.x * 13.0));
  float floorRough = mix(minFloor, min(minFloor + 0.26, 0.68), smoothstep(0.25, 0.80, puddle));
  rough = mix(rough, floorRough, floorMask);
  rough = mix(rough, 0.30, metalMask * 0.70);
  rough = mix(rough, 0.15, bloodMask * 0.85);
  bool fighter = false;
  if (TK_TRACED) {
    // A short camera segment identifies the mesh at the actual depth, even
    // when a fighter and a wall share a colour or overlap in screen space.
    if (u_tk_ranges.x > 0) {
      vec3 P = viewPos(v_uv, sz);
      vec3 ray = normalize(P), unused;
      float band = max(7.0, sz * 0.005);
      float t = 2.0 * band;
      fighter = traceScene(P - band * ray, ray, u_tk_ranges.x, true, t, unused);
    }
    if (fighter) floorMask = 0.0;
    // Painted PS1 colours carry baked lighting. Neutral highlights on cloth
    // need a broad dielectric lobe, not the mirror response of polished steel.
    float skin = smoothstep(0.035, 0.15, c.r - c.b) * smoothstep(0.24, 0.56, c.g / max(c.r, 0.01))
               * smoothstep(0.12, 0.35, luma);
    float steel = metalMask * (1.0 - smoothstep(0.54, 0.78, luma))
                * smoothstep(-0.012, 0.054, c.b - c.r + 0.025);
    float leather = (1.0 - smoothstep(0.14, 0.38, luma)) * (1.0 - smoothstep(0.12, 0.5, sat));
    rough = mix(0.81, 0.45, leather);
    rough = mix(rough, 0.55, fighter ? skin : 0.0);
    rough = mix(rough, 0.31, steel);
    rough = mix(rough, minFloor + 0.19 * (1.0 - luma), floorMask);
    rough = mix(rough, 0.22, bloodMask * floorMask);
  }
  // Painted highlights often resemble steel. Keep dry surfaces broad under both rigs.
  if (dynMode > 0.5) rough = max(rough, mix(0.68, 0.34, floorMask));
  // Known liquid replaces the colour guess: only wet film is glossy, dried
  // marks go matt whatever their colour.
  if (u_tk_gore_on > 0.5) {
    vec4 liquid = textureLod(u_tk_gore, v_uv, 0.0);
    rough = mix(rough, mix(0.72, 0.13 + 0.35 * liquid.b, liquid.g), liquid.a);
  }
  rough = clamp(rough, 0.12, 0.90);

  // The nearest-filtered signed roughness channel also carries mesh ownership.
  o = packGbuf(N, fighter ? -rough : rough);
}
)GLSL";

/* Pass 2: Gather small bright sources that a single diffuse sample rarely
 * hits, especially the red grilles. Alpha holds radiance-weighted depth. */
static const char kShaderEmitters[] = TK_GBUF R"GLSL(
void main() {
  o = vec4(0.0);
  if (u_cfg_a.z < 2.5) return;
  vec3 sum = vec3(0.0);
  float zsum = 0.0, weight = 0.0;
  for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) {
    vec2 uv = v_uv + (vec2(x,y) - 3.5) * (u_rcp / 8.0);
    vec4 gb = readGbuf(u_gbuf, uv);
    if (gb.w <= 0.0 || abs(gb.y) > 0.72) continue;
    vec3 c = textureLod(u_src, uv, 0.0).rgb;
    float peak = max(c.r, max(c.g, c.b));
    float chroma = peak - min(c.r, min(c.g, c.b));
    float w = smoothstep(0.13, 0.38, peak) * smoothstep(0.09, 0.24, chroma);
    if (w <= 0.0) continue;
    sum += c * (c + 0.16) * w;
    zsum += textureLod(u_depth, uv, 0.0).r * w;
    weight += w;
  }
  if (weight > 0.0) {
    vec3 flux = sum / 64.0;
    o = vec4(flux, (zsum / weight) * dot(flux, vec3(1.0)));
  }
}
)GLSL";

/* What the half-size passes read of depth, marks and normals, once and at their own size:
 * the depth, 0 where the picture is flat, and the normal with that depth. */
static const char kShaderNear[] = R"GLSL(
void main() {
  float sz = textureLod(u_depth, v_uv, 0.0).r;
  o = vec4(textureLod(u_mask, v_uv, 0.0).r < 0.5 || sz <= 0.5 ? 0.0 : sz);
}
)GLSL";
static const char kShaderGuide[] = TK_GBUF R"GLSL(
void main() { o = vec4(readGbuf(u_gbuf, v_uv).xyz, textureLod(u_near, v_uv, 0.0).r); }
)GLSL";

/* Pass 3: Geometry transport, or GTAO and screen-space GI on raster.
 * RGB carries indirect irradiance, alpha carries visibility. */
static const char kShaderGtaoGi[] =
#include "tk_live_trace.glsl.h"
R"GLSL(
vec3 viewPos(vec2 uv, float sz);

vec3 panelLight(vec3 P, vec3 N, float rotation) {
  vec3 sum = vec3(0.0);
  vec2 dir = vec2(cos(rotation), sin(rotation));
  for (int k = 0; k < 28; ++k) {
    dir = mat2(-0.73737, 0.67549, -0.67549, -0.73737) * dir;
    vec2 uv = v_uv + dir * vec2(1.0 / u_proj.w, 1.0) * (float(k) + 0.5) * 0.019;
    if (any(lessThan(uv, vec2(0))) || any(greaterThan(uv, vec2(1)))) continue;
    vec4 e = textureLod(u_emitters, uv, 0.0);
    float energy = dot(e.rgb, vec3(1.0));
    if (energy < 0.0001) continue;
    vec3 delta = viewPos(uv, e.w / energy) - P;
    float r2 = max(dot(delta,delta), 1.0);
    float facing = clamp(dot(N,delta) * inversesqrt(r2) * 0.55 + 0.45, 0.0, 1.0);
    sum += e.rgb * (facing / (1.0 + r2 * 0.0000013));
  }
  return 0.74 * (1.0 - exp(-sum * 6.0));
}

// Importance sample a diffuse path. The rasterized first hit supplies the
// primary albedo. At the next hit use the visible colour only if depth agrees
// (occluded texels and HUD pixels fall back to the arena probe).
vec4 transport(vec3 P, vec3 N, float noise) {
  vec3 L = normalize(-u_arena_key_dir.xyz + vec3(-0.24, 0.18, 0.24));
  vec3 probe = pow(max(u_arena_gi.rgb, vec3(0.0)), vec3(2.2));
  float eps = clamp(-P.z * 0.0024, 3.0, 14.0);
  vec3 origin = P + N * eps;
  float phi = noise * 6.2831853;
  vec2 disk = vec2(cos(phi), sin(phi));
  vec3 offset = vec3(disk.x, 0.0, disk.y) * 0.057;
  float visibility = 1.0;
  vec3 hitN;
  float t = 2400.0;
  if (traceScene(origin, L + offset, u_tk_ranges.x, true, t, hitN)) visibility -= 0.5;
  t = 2400.0;
  if (traceScene(origin, L - offset, u_tk_ranges.x, true, t, hitN)) visibility -= 0.5;

  vec3 T = normalize(cross(abs(N.y) < 0.9 ? vec3(0,1,0) : vec3(1,0,0), N));
  float r2 = fract(0.75487766 * gl_FragCoord.x + 0.56984029 * gl_FragCoord.y);
  vec3 D = (disk.x * T + disk.y * cross(N,T)) * sqrt(r2) + N * sqrt(1.0-r2);
  vec3 irradiance = probe * 0.52 + panelLight(P, N, phi);
  t = 3800.0;
  if (traceScene(origin, D, u_tk_ranges.y, false, t, hitN)) {
    vec3 Q = origin + D * t;
    vec2 uv = Q.xy / (vec2(u_proj.w, 1.0) * u_proj.x * max(-Q.z, 1.0)) + u_proj.yz;
    float falloff = 1.0 / (1.0 + t*t * 0.00000036);
    if (all(greaterThan(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0))) &&
        textureLod(u_mask, uv, 0.0).r > 0.5 &&
        abs(textureLod(u_depth, uv, 0.0).r + Q.z) < max(22.0, -Q.z * 0.012)) {
      vec3 c = clamp(textureLod(u_src, uv, 0.0).rgb, 0.0, 1.0);
      vec3 rho = pow(c, vec3(2.2));
      float diffuse = max(0.0, dot(hitN, L));
      float path = 2400.0;
      vec3 unused;
      if (diffuse > 0.0 && traceScene(Q + hitN * eps, L, u_tk_ranges.x, true, path, unused))
        diffuse = 0.0;
      vec3 reflected = rho * (probe + u_arena_key.rgb * (0.52 * u_arena_key.w * diffuse));
      irradiance += min(reflected, vec3(0.85)) * falloff;
    }
    visibility *= mix(0.30, 1.0, smoothstep(0.0, 145.0, t));
  }
  return vec4(irradiance, visibility);
}

vec3 viewPos(vec2 uv, float sz) {
  return vec3((uv.x - u_proj.y) * u_proj.w * u_proj.x * sz,
              (uv.y - u_proj.z) * u_proj.x * sz,
              -sz);
}
float ign(vec2 p) {
  return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

void main() {
  float aoStrength = u_cfg_a.x;
  float aoTier = u_cfg_a.y;
  float sz = textureLod(u_near, v_uv, 0.0).r;
  if (aoStrength <= 0.01 || aoTier < 0.5 || sz <= 0.0) {
    o = vec4(0.0, 0.0, 0.0, 1.0);
    return;
  }

  vec3 P = viewPos(v_uv, sz);
  vec3 N = textureLod(u_guide, v_uv, 0.0).xyz;
  vec3 V = normalize(-P);

  const bool ptMode = TK_TRACED;
  if (ptMode && u_tk_ranges.x > 0) {
    o = transport(P, N, ign(gl_FragCoord.xy));
    return;
  }
  int numDirs  = ptMode ? 12 : ((aoTier > 2.5) ? 8 : ((aoTier > 1.5) ? 6 : 4));
  int numSteps = ptMode ? 7  : ((aoTier > 2.5) ? 5 : ((aoTier > 1.5) ? 4 : 3));

  /* Adaptive screen-space radius in UV units so contact shadows stay tight around
   * boots/limbs close up and span corners cleanly in the background. */
  float radiusPx = clamp((ptMode ? 38.0 : 26.0) * (2200.0 / max(sz, 320.0)), 6.0, ptMode ? 64.0 : 44.0);
  vec2 radiusUv  = vec2(radiusPx) * u_rcp;
  float worldFalloff = max(ptMode ? 240.0 : 140.0, sz * (ptMode ? 0.28 : 0.16));
  float invFalloff2  = 1.0 / (worldFalloff * worldFalloff);

  float noiseA = ign(gl_FragCoord.xy);
  float noiseS = ign(gl_FragCoord.xy + vec2(17.0, 31.0));
  float pi = 3.14159265;

  float occSum = 0.0;
  vec3  giSum  = vec3(0.0);

  for (int d = 0; d < 12; d++) {
    if (d >= numDirs) break;
    float angle = (float(d) + noiseA) * (pi / float(numDirs));
    vec2 dir = vec2(cos(angle), sin(angle));

    float maxHPos = 0.0;
    float maxHNeg = 0.0;

    for (int s = 1; s <= 7; s++) {
      if (s > numSteps) break;
      float frac = (float(s) - 0.35 + 0.55 * noiseS) / float(numSteps);
      /* Quadratic step distribution concentrates samples near contact creases! */
      vec2 off = dir * radiusUv * (frac * frac);

      /* +dir sample */
      vec2 uv1 = (floor(clamp(v_uv + off, vec2(0.001), vec2(0.999)) * u_size) + 0.5) * u_rcp;
      float z1 = textureLod(u_near, uv1, 0.0).r;
      if (z1 > 0.0) {
        vec3 D1 = viewPos(uv1, z1) - P;
        float dist2 = dot(D1, D1);
        float att = clamp(1.0 - dist2 * invFalloff2, 0.0, 1.0);
        if (att > 0.001 && dist2 > 1e-4) {
          float elev = dot(N, D1 * inversesqrt(dist2));
          float contrib = clamp((elev - 0.18) / 0.82, 0.0, 1.0) * att;
          if (contrib > maxHPos) {
            float delta = contrib - maxHPos;
            maxHPos = contrib;
            vec3 sCol = pow(clamp(textureLod(u_src, uv1, 0.0).rgb, 0.0, 1.0), vec3(2.2));
            giSum += sCol * delta;
          }
        }
      }

      /* -dir sample */
      vec2 uv2 = (floor(clamp(v_uv - off, vec2(0.001), vec2(0.999)) * u_size) + 0.5) * u_rcp;
      float z2 = textureLod(u_near, uv2, 0.0).r;
      if (z2 > 0.0) {
        vec3 D2 = viewPos(uv2, z2) - P;
        float dist2 = dot(D2, D2);
        float att = clamp(1.0 - dist2 * invFalloff2, 0.0, 1.0);
        if (att > 0.001 && dist2 > 1e-4) {
          float elev = dot(N, D2 * inversesqrt(dist2));
          float contrib = clamp((elev - 0.18) / 0.82, 0.0, 1.0) * att;
          if (contrib > maxHNeg) {
            float delta = contrib - maxHNeg;
            maxHNeg = contrib;
            vec3 sCol = pow(clamp(textureLod(u_src, uv2, 0.0).rgb, 0.0, 1.0), vec3(2.2));
            giSum += sCol * delta;
          }
        }
      }
    }

    occSum += 0.5 * (maxHPos + maxHNeg);
  }

  float norm = 1.0 / float(numDirs);
  float vis = clamp(1.0 - occSum * norm * (ptMode ? 1.42 : 1.25), ptMode ? 0.18 : 0.28, 1.0);
  vec3 gi = giSum * (norm * (ptMode ? 1.65 : 1.15));

  o = vec4(gi, vis);
}
)GLSL";

/* Pass 4: Half-resolution Screen-Space Reflections (SSR) raymarch on slick
 * floors, blood pools, tiles, and arena steel.
 * Output: .rgb = linear reflected radiance, .a = confidence [0, 1]. */
static const char kShaderSsr[] = TK_GBUF R"GLSL(
vec3 viewPos(vec2 uv, float sz) {
  return vec3((uv.x - u_proj.y) * u_proj.w * u_proj.x * sz,
              (uv.y - u_proj.z) * u_proj.x * sz,
              -sz);
}
vec2 projUv(vec3 P) {
  float sz = max(-P.z, 1.0);
  return vec2(P.x / (u_proj.w * u_proj.x * sz) + u_proj.y,
              P.y / (u_proj.x * sz) + u_proj.z);
}
float ign(vec2 p) {
  return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

void main() {
  /* Only raymarch in Full SSR mode (refl_mode >= 1.5). */
  if (u_cfg_a.w < 1.5) {
    o = vec4(0.0);
    return;
  }
  float m = textureLod(u_mask, v_uv, 0.0).r;
  float sz = textureLod(u_depth, v_uv, 0.0).r;
  vec4 gb = readGbuf(u_gbuf, v_uv);
  float rough = abs(gb.w);
  const bool ptRefl = TK_TRACED;
  float maxRough = ptRefl ? 0.68 : 0.54;
  if (m < 0.5 || sz <= 0.5 || rough > maxRough) {
    o = vec4(0.0);
    return;
  }

  vec3 P = viewPos(v_uv, sz);
  vec3 N = gb.xyz;
  vec3 V = normalize(-P);
  vec3 R = reflect(-V, N);
  /* Reject rays heading back toward the camera (no off-screen back-face hit). */
  if (R.z > 0.35) {
    o = vec4(0.0);
    return;
  }

  float stepBase = max(ptRefl ? 42.0 : 55.0, sz * (ptRefl ? 0.036 : 0.045));
  float jitter = 0.4 + 0.6 * ign(gl_FragCoord.xy);
  float t = stepBase * jitter;
  float prevT = 0.0;
  bool hit = false;
  vec2 hitUv = v_uv;
  int maxSteps = ptRefl ? 22 : 14;

  for (int i = 0; i < 22; i++) {
    if (i >= maxSteps) break;
    vec3 Q = P + R * t;
    if (-Q.z <= 24.0) break;
    vec2 qUv = projUv(Q);
    if (qUv.x <= 0.002 || qUv.x >= 0.998 || qUv.y <= 0.002 || qUv.y >= 0.998) break;

    float qm = textureLod(u_mask, qUv, 0.0).r;
    float qz = textureLod(u_depth, qUv, 0.0).r;
    if (qm > 0.5 && qz > 0.5) {
      float rayZ = -Q.z;
      float diff = rayZ - qz;
      float thick = max(65.0, qz * 0.075);
      if (diff > 0.0 && diff < thick) {
        /* 3-step binary refinement for crisp reflection alignment. */
        float lo = prevT, hi = t;
        for (int b = 0; b < 3; b++) {
          float mid = 0.5 * (lo + hi);
          vec3 M = P + R * mid;
          vec2 mUv = clamp(projUv(M), vec2(0.002), vec2(0.998));
          float mz = textureLod(u_depth, mUv, 0.0).r;
          if (mz > 0.5 && (-M.z) > mz) { hi = mid; hitUv = mUv; }
          else { lo = mid; }
        }
        hit = true;
        break;
      }
    }
    prevT = t;
    t += stepBase * (1.0 + float(i) * 0.28);
  }

  if (!hit) {
    o = vec4(0.0);
    return;
  }

  vec3 reflSrgb = textureLod(u_src, hitUv, 0.0).rgb;
  /* Soft 5-tap blur proportional to roughness so rougher floors have glossy blur. */
  vec2 blur = u_rcp * (0.8 + rough * 3.5);
  reflSrgb = 0.40 * reflSrgb
           + 0.15 * textureLod(u_src, clamp(hitUv + vec2( blur.x, 0.0), vec2(0.002), vec2(0.998)), 0.0).rgb
           + 0.15 * textureLod(u_src, clamp(hitUv + vec2(-blur.x, 0.0), vec2(0.002), vec2(0.998)), 0.0).rgb
           + 0.15 * textureLod(u_src, clamp(hitUv + vec2(0.0,  blur.y), vec2(0.002), vec2(0.998)), 0.0).rgb
           + 0.15 * textureLod(u_src, clamp(hitUv + vec2(0.0, -blur.y), vec2(0.002), vec2(0.998)), 0.0).rgb;

  vec3 reflLin = pow(clamp(reflSrgb, 0.0, 1.0), vec3(2.2));
  vec2 edge = min(hitUv, 1.0 - hitUv);
  float edgeFade = smoothstep(0.0, 0.08, min(edge.x, edge.y));
  float roughFade = 1.0 - smoothstep(0.18, maxRough, rough);
  float camFade = 1.0 - smoothstep(0.0, 0.35, R.z);
  float conf = clamp(edgeFade * roughFade * camFade, 0.0, 1.0);

  o = vec4(reflLin, conf);
}
)GLSL";

/* Passes 5 & 6: Depth-, normal-, and mask-aware 7-tap separable joint bilateral
 * denoiser for GTAO + SSGI (eliminates sample noise with zero halo bleeding). */
static const char kShaderBilateral[] = R"GLSL(
void main() {
  vec4 center = textureLod(u_in, v_uv, 0.0);
  vec4 g0 = textureLod(u_guide, v_uv, 0.0);
  if (g0.w <= 0.0) {
    o = center;
    return;
  }
  float zSigma = max(35.0, g0.w * 0.032);
  float invZ2 = 1.0 / (zSigma * zSigma);

  vec4 sum = center * 0.266;
  float wSum = 0.266;
  const float wSp[3] = float[3](0.213, 0.115, 0.039);

  for (int i = -3; i <= 3; i++) {
    if (i == 0) continue;
    vec2 uv = clamp(v_uv + u_dir * u_rcp * float(i), vec2(0.001), vec2(0.999));
    vec4 g = textureLod(u_guide, uv, 0.0);
    if (g.w <= 0.0) continue;
    float dz = g.w - g0.w, nw = max(dot(g0.xyz, g.xyz), 0.0);
    nw *= nw;
    float w = wSp[abs(i) - 1] * exp(-dz * dz * invZ2) * nw * nw;
    sum += textureLod(u_in, uv, 0.0) * w;
    wSum += w;
  }
  o = sum / max(wSum, 1e-4);
}
)GLSL";

/* Pass 7: Full-res Linear HDR PBR Relighting + Wet Clearcoat + Fighter Rim +
 * SSR Reflections + Volumetric Arena Atmosphere (strictly 3D masked!). */
static const char kShaderPbrAtmo[] = TK_GBUF R"GLSL(
uniform sampler2D u_tk_gore;
uniform float u_tk_gore_on;
uniform ivec2 u_tk_ranges;
vec3 viewPos(vec2 uv, float sz) {
  return vec3((uv.x - u_proj.y) * u_proj.w * u_proj.x * sz,
              (uv.y - u_proj.z) * u_proj.x * sz,
              -sz);
}

float ggxD(float NdotH, float a) {
  float a2 = a * a;
  float d = (NdotH * NdotH) * (a2 - 1.0) + 1.0;
  return a2 / max(3.14159265 * d * d, 1e-5);
}

float ggxVis(float NdotV, float NdotL, float a) {
  float a2 = a * a;
  float gv = NdotL * sqrt(NdotV * NdotV * (1.0 - a2) + a2);
  float gl = NdotV * sqrt(NdotL * NdotL * (1.0 - a2) + a2);
  return 0.5 / max(gv + gl, 1e-5);
}

vec3 fresnelSchlick(float cosT, vec3 F0) {
  return F0 + (1.0 - F0) * pow(clamp(1.0 - cosT, 0.0, 1.0), 5.0);
}

void main() {
  vec3 srcSrgb = clamp(textureLod(u_src, v_uv, 0.0).rgb, 0.0, 1.0);
  float m = textureLod(u_mask, v_uv, 0.0).r;
  float sz = textureLod(u_depth, v_uv, 0.0).r;
  if (m < 0.5 || sz <= 0.5) {
    /* 2D HUD / menus / text / 2D additive sprites pass through untouched
     * (alpha = 0 marks non-3D so menus never get 3D PBR/ACES boxes). */
    o = vec4(srcSrgb, 0.0);
    return;
  }

  float aoStrength = u_cfg_a.x;
  float dynMode    = u_cfg_a.z;
  const bool ptLighting = TK_TRACED;
  bool geometryPT = ptLighting && u_tk_ranges.x > 0;
  float reflMode   = u_cfg_a.w;
  float fogMode    = u_cfg_b.x;
  float reduceFlsh = u_cfg_c.z;
  float finisher   = u_cfg_c.w;

  vec3 albedo = pow(srcSrgb, vec3(2.2));
  bool hasDepth = true;

  vec4 gb = readGbuf(u_gbuf, v_uv);
  vec3 N = gb.xyz;
  bool fighter = gb.w < 0.0;
  float rough = clamp(abs(gb.w), 0.12, 0.90);
  vec3 P = hasDepth ? viewPos(v_uv, sz) : vec3(0.0, 0.0, -2400.0);
  vec3 V = normalize(-P);
  float NdotV = clamp(dot(N, V), 0.02, 1.0);

  /* 1. GTAO Contact Shadows & SSGI Colored Bounce */
  vec4 aogi = textureLod(u_aogi, v_uv, 0.0);
  float ao = mix(1.0, clamp(aogi.a, 0.28, 1.0), aoStrength * 0.92);
  if (geometryPT) {
    // Keep some ambient fill on self-shadowed faces. The floor gets a
    // stronger response so foot contact survives the baked arena lighting.
    float floorWeight = fighter ? 0.0 : smoothstep(0.38, 0.78, N.y);
    ao = mix(0.78 - 0.33 * floorWeight, 1.0, clamp(aogi.a, 0.0, 1.0));
  }
  float specAo = clamp(pow(ao, 1.35), 0.22, 1.0);

  /* Classify glossy blood & metallic surfaces for PBR F0 / clearcoat */
  float lumaS = dot(srcSrgb, vec3(0.299, 0.587, 0.114));
  /* Dark-cutout seam guard: keeps near-black texels bordering PS1 alpha-cutout
   * mask==0 void seamlessly black with zero milky halo or black sticker holes! */
  float darkGate = smoothstep(0.018, 0.11, lumaS);
  vec3 giLin  = pow(max(u_arena_gi.rgb,  vec3(0.0)), vec3(2.2));
  vec3 fogLin = pow(max(u_arena_fog.rgb, vec3(0.0)), vec3(2.2));
  float cMax  = max(srcSrgb.r, max(srcSrgb.g, srcSrgb.b));
  float cMin  = min(srcSrgb.r, min(srcSrgb.g, srcSrgb.b));
  float sat   = (cMax > 1e-4) ? (cMax - cMin) / cMax : 0.0;
  float blood = smoothstep(0.11, 0.25, srcSrgb.r) *
                smoothstep(0.07, 0.22, srcSrgb.r - max(srcSrgb.g, srcSrgb.b) * 1.25);
  float metal = (1.0 - smoothstep(0.10, 0.26, sat)) * smoothstep(0.22, 0.62, lumaS);
  float wetFloor = smoothstep(0.45, 0.78, N.y) * (1.0 - smoothstep(0.20, 0.52, rough));
  float skin = smoothstep(0.035, 0.15, srcSrgb.r - srcSrgb.b) *
               smoothstep(0.24, 0.56, srcSrgb.g / max(srcSrgb.r, 0.01)) * smoothstep(0.12, 0.35, lumaS);
  if (ptLighting) {
    if (fighter) wetFloor = blood = 0.0;
    else skin = 0.0;
    metal *= (1.0 - smoothstep(0.33, 0.52, rough)) * (1.0 - wetFloor);
    blood *= smoothstep(0.4, 0.8, N.y);
  }
  if (u_tk_gore_on > 0.5) {
    vec4 liquid = textureLod(u_tk_gore, v_uv, 0.0);
    blood = mix(blood, liquid.g, liquid.a);
    metal *= 1.0 - liquid.a;
    skin *= 1.0 - liquid.a;
  }
  // Let dark paint absorb reflected light. Retain glints on wet floors and fresh blood.
  float gloss = mix(0.13, 0.54, max(wetFloor, blood)) * smoothstep(0.025, 0.24, lumaS);
  vec3 F0 = mix(vec3(0.04), max(albedo, vec3(0.18)), metal * 0.78);
  if (ptLighting) F0 = mix(F0, vec3(0.028, 0.024, 0.022), skin);
  F0 = mix(F0, vec3(0.075), blood * 0.75);

  /* 2. Animated Per-Arena Dual Light Rig (Key + Fill/Rim) */
  float flickAmp = u_arena_key_dir.w * mix(1.0, 0.22, reduceFlsh);
  float flickHz  = u_arena_fill_dir.w;
  float organic  = 1.0;
  if (flickAmp > 0.001 && flickHz > 0.01) {
    float t = u_time * flickHz;
    organic = 1.0 + flickAmp * (0.65 * sin(t * 6.28318) + 0.35 * sin(t * 14.37 + 1.7));
  }

  /* Light directions are stored as light-travel vectors in arena JSONs -> negate for to-light L. */
  vec3 Lkey  = normalize(-u_arena_key_dir.xyz + vec3(0.0, 0.0, 0.24));
  if (ptLighting) Lkey = normalize(-u_arena_key_dir.xyz + vec3(-0.24, 0.18, 0.24));
  vec3 Lfill = normalize(-u_arena_fill_dir.xyz + vec3(0.0, 0.0, 0.18));
  vec3 keyCol  = u_arena_key.rgb * (u_arena_key.w * 0.50 * organic);
  vec3 fillCol = u_arena_fill.rgb * (u_arena_fill.w * 0.44);

  /* Finisher dramatic crimson/key intensification (attenuated if Reduce Flashes is On). */
  float finAmt = finisher * mix(1.0, 0.35, reduceFlsh);
  keyCol = mix(keyCol, keyCol * vec3(1.22, 0.84, 0.78), finAmt * 0.70);

  vec3 lit = albedo * ao;

  if (dynMode > 0.5) {
    float pbrWeight = (dynMode > 1.5) ? 1.0 : 0.58;

    /* Use traced visibility where available, with a depth-only fallback. */
    float keyShadow = 1.0;
    if (geometryPT) {
      keyShadow = clamp(aogi.a, 0.0, 1.0);
    } else if (ptLighting && hasDepth) {
      float shStep = max(28.0, sz * 0.028);
      float shT = shStep * (0.45 + 0.55 * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))));
      float occ = 0.0;
      for (int si = 0; si < 8; si++) {
        vec3 Qs = P + Lkey * shT;
        float qsz = max(-Qs.z, 1.0);
        vec2 sUv = vec2(Qs.x / (u_proj.w * u_proj.x * qsz) + u_proj.y,
                        Qs.y / (u_proj.x * qsz) + u_proj.z);
        if (sUv.x <= 0.002 || sUv.x >= 0.998 || sUv.y <= 0.002 || sUv.y >= 0.998) break;
        if (textureLod(u_mask, sUv, 0.0).r > 0.5) {
          float depthAt = textureLod(u_depth, sUv, 0.0).r;
          if (depthAt > 0.5) {
            float diff = qsz - depthAt;
            float thick = max(48.0, depthAt * 0.065);
            if (diff > 6.0 && diff < thick) {
              occ = max(occ, 1.0 - float(si) * 0.09);
            }
          }
        }
        shT += shStep * (1.0 + float(si) * 0.35);
      }
      keyShadow = mix(1.0, 0.22, clamp(occ, 0.0, 1.0));
    }

    /* Sculpted directional wrap diffuse: dramatic 3D micro-relief chiaroscuro
     * from the arena's authored key + fill lights while keeping shadows deep. */
    float wrapK = clamp((dot(N, Lkey)  + 0.42) / 1.42, 0.0, 1.0) * keyShadow;
    float wrapF = clamp((dot(N, Lfill) + 0.48) / 1.48, 0.0, 1.0);
    vec3 dirSculpt = vec3(ptLighting ? 0.62 : 0.74)
                   + keyCol * ((ptLighting ? 0.78 : 0.62) * wrapK)
                   + fillCol * ((ptLighting ? 0.42 : 0.38) * wrapF);
    /* Preserve emissive/bright fire pixels so flames & lamps stay fiery and un-darkened! */
    float emissiveMask = smoothstep(0.58, 0.90, cMax);
    lit = mix(lit, albedo * dirSculpt * ao, pbrWeight * (1.0 - emissiveMask * 0.85));
    if (ptLighting) {
      // Restore the toe of the baked colour response before lighting. Preserve
      // true cutouts. Only strongly coloured wall lights bypass the key.
      float surface = smoothstep(0.001, 0.048, lumaS);
      float lamp = fighter ? 0.0 : smoothstep(0.18, 0.46, cMax) *
                   smoothstep(0.11, 0.30, cMax - cMin) *
                   (1.0 - smoothstep(0.4, 0.8, abs(N.y)));
      albedo = pow(srcSrgb, vec3(1.88)) * (1.0 - 0.22 * smoothstep(0.44, 0.94, lumaS));
      vec3 base = vec3(0.32) + giLin * 0.80;
      vec3 warmWrap = vec3(1.0, 0.57, 0.36) * skin * 0.15 * (1.0 - wrapK);
      lit = albedo * (base + keyCol * (0.94 * wrapK) + fillCol * (0.56 * wrapF) + warmWrap) * ao;
      lit += (0.0016 + surface * (0.0016 + 0.017 * giLin)) * ao + albedo * lamp * 1.82;
      if (fighter) {
        // Low reflectance on black leather still catches the key and coloured fill.
        vec3 weave = mix(vec3(0.002), vec3(0.007), 1.0 - smoothstep(0.4, 0.8, rough));
        lit += weave * (keyCol * wrapK + fillCol * wrapF + 0.28) * ao;
      }
    }

    /* Cook-Torrance GGX Microfacet Specular (Key + Fill) */
    float a = max(rough * rough, 0.022);
    float NdotLk = max(dot(N, Lkey), 0.0);
    float NdotLf = max(dot(N, Lfill), 0.0);
    vec3 spec = vec3(0.0);
    if (NdotLk > 0.001) {
      vec3 Hk = normalize(V + Lkey);
      float NdotHk = clamp(dot(N, Hk), 0.0, 1.0);
      float VdotHk = clamp(dot(V, Hk), 0.0, 1.0);
      spec += ggxD(NdotHk, a) * ggxVis(NdotV, NdotLk, a) * fresnelSchlick(VdotHk, F0) *
              keyCol * (NdotLk * keyShadow);
    }
    if (NdotLf > 0.001) {
      vec3 Hf = normalize(V + Lfill);
      float NdotHf = clamp(dot(N, Hf), 0.0, 1.0);
      float VdotHf = clamp(dot(V, Hf), 0.0, 1.0);
      spec += ggxD(NdotHf, a) * ggxVis(NdotV, NdotLf, a) * fresnelSchlick(VdotHf, F0) *
              fillCol * NdotLf * 0.72;
    }

    /* Wet Clearcoat lobe (fresh blood, damp ceramic/sludge floor, wet metal) */
    if (reflMode > 0.5) {
      float coatWeight = clamp(blood * 1.0 + wetFloor * 0.50 + metal * 0.12, 0.0, 1.0);
      if (coatWeight > 0.02 && NdotLk > 0.001) {
        vec3 Hk = normalize(V + Lkey);
        float NdotHk = clamp(dot(N, Hk), 0.0, 1.0);
        float VdotHk = clamp(dot(V, Hk), 0.0, 1.0);
        float coat = ggxD(NdotHk, 0.055) * ggxVis(NdotV, NdotLk, 0.055) *
                     (0.04 + 0.96 * pow(1.0 - VdotHk, 5.0)) * NdotLk;
        spec += keyCol * (coat * coatWeight * 0.74) * (ptLighting ? keyShadow : 1.0);
      }
    }

    /* Clamp specular energy so single noisy pixels never produce harsh aliasing */
    spec = min(spec, vec3(2.8)) * specAo * pbrWeight * darkGate * (0.35 + 0.65 * smoothstep(0.05, 0.28, lumaS));
    if (ptLighting) spec = spec / (1.0 + spec * 1.6) * mix(0.64, 1.0, max(metal, wetFloor));
    lit += spec * gloss;

    /* Dramatic Fighter Silhouette Rim Light (stronger on near-midground fighters) */
    float fgWeight = hasDepth ? (1.0 - smoothstep(2600.0, 6800.0, sz)) : 0.65;
    /* 1/depth runs straight across any flat wall, however steep; only where one thing
     * ends in front of another does it break. Normals next to an edge are unreliable,
     * so the best one within reach on the same surface counts. */
    float rimMask = darkGate * (1.0 - smoothstep(0.55, 0.85, N.y));
    float edge = 0.0, facing = NdotV;
    if (!ptLighting) {
      vec2 far_ = vec2(0.0055 * u_rcp.x / u_rcp.y, 0.0055);
      const vec2 dirs[4] = vec2[4](vec2(1, 0), vec2(0, 1), vec2(.7, .7), vec2(.7, -.7));
      if (rimMask * fgWeight > 0.0) for (int k = 0; k < 4; ++k) {
        float za = textureLod(u_depth, v_uv + dirs[k] * far_, 0.0).r, zb = textureLod(u_depth, v_uv - dirs[k] * far_, 0.0).r;
        edge = max(edge, 2.0 - (za > 0.5 ? sz / za : 0.0) - (zb > 0.5 ? sz / zb : 0.0));
      }
      if (edge > 0.03) for (int k = 0; k < 8; ++k) {
        vec2 q = v_uv + dirs[k & 3] * u_rcp * (k < 4 ? -2.5 : 2.5);
        float zq = textureLod(u_depth, q, 0.0).r;
        if (abs(zq - sz) < sz * 0.02) facing = max(facing, dot(readGbuf(u_gbuf, q).xyz, V));
      }
      edge = smoothstep(0.03, 0.16, edge);
    }
    float fresRim  = pow(1.0 - clamp(facing, 0.0, 1.0), 2.5) * (ptLighting ? 1.0 : edge * 0.34);
    vec3 rimTint   = (mix(fillCol, keyCol, 0.48) + vec3(0.16, 0.03, 0.03) * finAmt) * (1.0 - 0.45 * finAmt);
    float rim = ptLighting ? 0.18 * (0.3 + 0.7 * wrapF) : 0.46;
    if (ptLighting && fighter) {
      rimTint = mix(rimTint, fillCol, 0.84);
      rimMask = max(rimMask, 0.58);
      rim = 0.44 * (0.22 + 0.78 * wrapF);
    }
    lit += 0.34 * rimTint * (fresRim * fgWeight * rimMask * rim * pbrWeight * specAo);
  }

  /* 3. Indirect irradiance with a small minimum reflectance on dark fighters. */
  if (aoStrength > 0.01) {
    const bool ptGi = TK_TRACED;
    vec3 bounce = aogi.rgb * albedo * ((ptGi ? 1.85 : 1.25) * aoStrength);
    vec3 probeTint = giLin * albedo * ((ptGi ? 0.58 : 0.45) * ao);
    if (geometryPT) {
      vec3 receiver = albedo * 0.85 + vec3(fighter ? 0.032 : 0.009 + 0.036 * smoothstep(0.005, 0.085, lumaS));
      lit += receiver * aogi.rgb * ao;
    } else lit += bounce + probeTint;
  }

  /* 4. Screen-Space Reflections (Full SSR) & Wet Sheen Fresnel (dark-cutout safe) */
  if (reflMode > 0.5) {
    const bool ptRefl = TK_TRACED;
    float reflection = (1.0 - smoothstep(0.14, ptRefl ? 0.68 : 0.56, rough));
    float Fenv  = (0.05 + 0.95 * pow(1.0 - NdotV, 3.2)) * reflection * specAo * (dynMode > 0.5 ? gloss : 1.0);
    if (reflMode > 1.5) {
      vec4 ssr = textureLod(u_ssr, v_uv, 0.0);
      vec3 envFallback = giLin * 0.20 + keyCol * (0.045 * clamp(N.y * 0.5 + 0.5, 0.0, 1.0));
      vec3 reflCol = mix(envFallback * darkGate, ssr.rgb * (ptRefl ? 1.38 : 1.25), ssr.a);
      float reflGate = max(darkGate, ssr.a * smoothstep(0.012, 0.07, lumaS));
      float reflAmt = clamp(Fenv * mix(0.20, ptRefl ? 0.86 : 0.78, ssr.a), 0.0, ptRefl ? 0.66 : 0.56) * reflGate;
      lit += reflCol * reflAmt;
    } else {
      vec3 sheenCol = giLin * 0.22 + keyCol * (0.06 * clamp(N.y * 0.5 + 0.5, 0.0, 1.0));
      lit += sheenCol * (Fenv * 0.28 * darkGate);
    }
  }

  /* 5. Per-Arena Volumetric Atmospheric Haze & Forward Light Scattering
   *    Uses linearized dark fog radiance & cutout gating so deep gothic shadows
   *    and alpha-cutout seams stay razor-clean with zero milky gray veil! */
  if (fogMode > 0.5 && hasDepth && u_arena_fog.w > 0.0005) {
    float fogScale = (fogMode > 1.5) ? 1.0 : 0.48;
    float fogDist = max(0.0, (sz - 2200.0) / 5200.0);
    float heightFactor = mix(1.18, 0.58, smoothstep(0.12, 0.85, v_uv.y));
    float opticalDepth = fogDist * u_arena_fog.w * 4.2 * fogScale * heightFactor;
    float fogFactor = clamp(1.0 - exp(-opticalDepth), 0.0, 0.24 * fogScale) * darkGate;

    float cosTheta = clamp(dot(-V, Lkey), -1.0, 1.0);
    float g = 0.48;
    float hg = (1.0 - g * g) / (4.0 * 3.14159265 * pow(max(1.0 + g * g - 2.0 * g * cosTheta, 0.05), 1.5));
    vec3 fogScatter = fogLin * 0.34 + keyCol * (0.10 * clamp(hg, 0.0, 1.2));
    lit = mix(lit, fogScatter, fogFactor);
  }

  /* A kill move paints the killer in light no lamp gives: keep the shape, lose the glare. Fire stays. */
  float glare = smoothstep(0.42, 0.95, cMax) * (1.0 - smoothstep(0.08, 0.36, srcSrgb.r - srcSrgb.b)) * finisher;
  lit *= 1.0 - 0.62 * glare;

  if (dynMode > 0.5) lit *= mix(0.55, 0.96, smoothstep(0.0, 0.55, lumaS));

  /* Blood in the air, wounds and organs come in lit: this depth is not theirs. */
  if (u_tk_gore_on > 0.5) lit = mix(lit, pow(srcSrgb, vec3(2.2)), textureLod(u_tk_gore, v_uv, 0.0).r);
  o = vec4(max(lit, vec3(0.0)), 1.0);
}
)GLSL";

/* Pass 8: Quarter-resolution Karis-averaged soft-knee HDR Bloom extraction
 * (completely firefly-free, strictly masked to 3D & additive pixels). */
static const char kShaderBloomBright[] = R"GLSL(
float lumaLin(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }

vec3 karisSample(vec2 uv) {
  vec4 lit = textureLod(u_lit, uv, 0.0);
  if (lit.a < 0.5) return vec3(0.0);
  vec3 c = max(lit.rgb, vec3(0.0));
  return c / (1.0 + lumaLin(c));
}

void main() {
  if (u_cfg_b.y <= 0.005) {
    o = vec4(0.0);
    return;
  }
  vec2 d = 0.25 * u_rcp;
  vec3 avg = 0.25 * (karisSample(v_uv + vec2(-d.x, -d.y)) +
                     karisSample(v_uv + vec2( d.x, -d.y)) +
                     karisSample(v_uv + vec2(-d.x,  d.y)) +
                     karisSample(v_uv + vec2( d.x,  d.y)));
  /* Undo Karis compression cleanly before soft-knee thresholding */
  vec3 c = avg / max(1.0 - lumaLin(avg), 0.08);

  /* Authored bloom threshold mapped into our linear HDR range */
  float thr = clamp(u_arena_tone.z * 0.30, 0.28, 0.58);
  float knee = 0.20;
  float br = max(c.r, max(c.g, c.b));
  float soft = clamp(br - thr + knee, 0.0, 2.0 * knee);
  soft = (soft * soft) / (4.0 * knee + 1e-5);
  float contrib = max(soft, br - thr) / max(br, 1e-4);
  vec3 outC = c * contrib;

  /* Enforce authored max_bloom_luma guard so fire/FX stay rich, never blinding. */
  float maxB = max(u_arena_tone.w * 2.8, 0.72);
  float outL = max(outC.r, max(outC.g, outC.b));
  if (outL > maxB) outC *= (maxB / outL);

  o = vec4(outC, 1.0);
}
)GLSL";

/* Pass 13: Final Window Present — CAS sharpening (3D only), HDR Bloom blend,
 * selectable Filmic ACES / Neutral PBR / Gritty Noir / Vivid HDR tone-mapping,
 * per-arena authored Lift/Gain/Contrast/Saturation color grade, strict 2D HUD
 * exemption, optional Trinitron Aperture Grille / Scanlines CRT, and IGN dither! */
static const char kShaderFinalPresent[] = R"GLSL(
/* Khronos PBR Neutral tone mapper (preserves dark shadow detail & faithful colors). */
vec3 tonemapNeutral(vec3 color) {
  const float startCompression = 0.78;
  const float desaturation = 0.15;
  float peak = max(color.r, max(color.g, color.b));
  if (peak < startCompression) return clamp(color, 0.0, 1.0);
  float d = 1.0 - startCompression;
  float newPeak = 1.0 - d * d / (peak + d - startCompression);
  color *= newPeak / peak;
  float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
  return clamp(mix(color, vec3(newPeak), g), 0.0, 1.0);
}

/* Shadow-preserving Filmic ACES: keeps deep gothic darks rich & readable while
 * delivering cinematic ACES highlight roll-off and punchy modern contrast. */
vec3 tonemapAces(vec3 x) {
  vec3 xs = x * 1.24;
  vec3 aces = clamp((xs * (2.51 * xs + 0.03)) / (xs * (2.43 * xs + 0.59) + 0.14), 0.0, 1.0);
  vec3 neut = tonemapNeutral(x * 1.12);
  float lum = dot(x, vec3(0.2126, 0.7152, 0.0722));
  return mix(neut, aces, smoothstep(0.01, 0.16, lum));
}

/* Gritty gothic horror bleach-bypass tone curve with electrifying crimson preservation. */
vec3 tonemapNoir(vec3 x) {
  vec3 m = tonemapAces(x * 1.16);
  float l = dot(m, vec3(0.2126, 0.7152, 0.0722));
  float redKeep = smoothstep(0.03, 0.16, m.r - max(m.g, m.b) * 1.15);
  vec3 coolSilver = vec3(l) * vec3(0.95, 0.99, 1.08);
  vec3 desat = mix(coolSilver, m * vec3(1.12, 0.92, 0.90), mix(0.24, 1.40, redKeep));
  return clamp(desat, 0.0, 1.0);
}

/* Vivid AgX-inspired wide-gamut punchy HDR curve. */
vec3 tonemapVivid(vec3 x) {
  vec3 m = tonemapAces(x * 1.32);
  float l = dot(m, vec3(0.2126, 0.7152, 0.0722));
  return clamp(mix(vec3(l), m, 1.24), 0.0, 1.0);
}

vec3 applyCrt(vec3 col, float crtMode, float crtStr) {
  if (crtMode < 0.5 || crtStr <= 0.001) return col;
  vec2 px = gl_FragCoord.xy - vec2(u_org);
  float luma = dot(col, vec3(0.299, 0.587, 0.114));

  /* Luminance-reactive 240p-style scanlines (bright phosphors swell cleanly). */
  float scanLines = max(240.0, floor(u_size.y / max(1.0, floor(u_size.y / 240.0 + 0.5))));
  float phase = fract(v_uv.y * scanLines);
  float off = (phase - 0.5) * mix(3.8, 2.2, luma);
  float beam = exp(-off * off);
  float scanMul = mix(1.0 - 0.45 * crtStr, 1.0 + 0.16 * crtStr, beam);

  if (crtMode < 1.5) {
    return clamp(col * scanMul, 0.0, 1.0);
  }

  /* Trinitron Aperture Grille vertical RGB phosphor triad mask + phosphor glow. */
  int triad = int(mod(floor(px.x), 3.0));
  vec3 grille = (triad == 0) ? vec3(1.20, 0.82, 0.82)
              : (triad == 1) ? vec3(0.82, 1.20, 0.82)
                             : vec3(0.82, 0.82, 1.20);
  grille = mix(vec3(1.0), grille, 0.80 * crtStr);
  vec3 outC = col * scanMul * grille;
  /* Phosphor halation recovery to keep overall brightness punchy. */
  outC *= mix(1.0, 1.16, crtStr);
  return clamp(outC, 0.0, 1.0);
}

float ign(vec2 p) {
  return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

void main() {
  vec4 litC = textureLod(u_lit, v_uv, 0.0);
  bool is3d = (litC.a >= 0.5);
  vec3 finalSrgb;

  if (!is3d) {
    /* Strictly preserve 2D HUD, health bars, portraits, menus, and text! */
    finalSrgb = clamp(textureLod(u_src, v_uv, 0.0).rgb, 0.0, 1.0);
  } else {
    vec3 hdr = max(litC.rgb, vec3(0.0));

    /* Masked Contrast-Adaptive Sharpening (CAS) in linear space — zero HUD halo! */
    float sharp = clamp(u_cfg_b.w, 0.0, 1.0);
    if (sharp > 0.01) {
      vec4 lL = textureLod(u_lit, v_uv - vec2(u_rcp.x, 0.0), 0.0);
      vec4 lR = textureLod(u_lit, v_uv + vec2(u_rcp.x, 0.0), 0.0);
      vec4 lD = textureLod(u_lit, v_uv - vec2(0.0, u_rcp.y), 0.0);
      vec4 lU = textureLod(u_lit, v_uv + vec2(0.0, u_rcp.y), 0.0);
      if (lL.a > 0.5 && lR.a > 0.5 && lD.a > 0.5 && lU.a > 0.5) {
        vec3 b = max(lU.rgb, vec3(0.0));
        vec3 d = max(lL.rgb, vec3(0.0));
        vec3 f = max(lR.rgb, vec3(0.0));
        vec3 h = max(lD.rgb, vec3(0.0));
        vec3 mn = min(hdr, min(min(b, d), min(f, h)));
        vec3 mx = max(hdr, max(max(b, d), max(f, h)));
        vec3 amp = clamp(min(mn, 2.0 - mx) / max(mx, vec3(1e-4)), 0.0, 1.0);
        float w = -mix(0.0, 0.145, sharp) * sqrt(max(amp.r, max(amp.g, amp.b)));
        hdr = max((hdr + w * (b + d + f + h)) / (1.0 + 4.0 * w), vec3(0.0));
      }
    }

    /* Linear HDR Bloom addition BEFORE filmic tone-mapping (preserves color & roll-off) */
    float bloomStr = u_cfg_b.y;
    if (bloomStr > 0.005) {
      vec3 bloom = max(textureLod(u_bloom, v_uv, 0.0).rgb, vec3(0.0));
      hdr += bloom * (bloomStr * 1.15);
    }

    /* Per-arena exposure & authored color gain (cutout-safe lift never raises #000000!) */
    float exposure = u_arena_tone.x;
    float hdrLum = dot(hdr, vec3(0.2126, 0.7152, 0.0722));
    vec3 safeLift = u_arena_lift.rgb * smoothstep(0.008, 0.06, hdrLum);
    hdr = max(hdr * exposure * u_arena_grade.rgb + safeLift, vec3(0.0));

    /* Selectable HDR Filmic Tone Mapping */
    float tm = u_cfg_b.z;
    vec3 mapped;
    if (tm < 0.5)      mapped = tonemapAces(hdr);
    else if (tm < 1.5) mapped = tonemapNeutral(hdr);
    else if (tm < 2.5) mapped = tonemapNoir(hdr);
    else               mapped = tonemapVivid(hdr);

    /* Subtle edge vignette (tighter during Gritty Noir & Kill Move finishers) */
    vec2 vc = (v_uv - 0.5) * 2.0;
    float noirVig = (tm >= 1.5 && tm < 2.5) ? 0.055 : 0.0;
    float vig = 1.0 - dot(vc, vc) * (0.045 + noirVig + 0.075 * u_cfg_c.w);
    mapped *= clamp(vig, 0.72, 1.0);

    /* Convert linear HDR -> perceptual sRGB BEFORE applying saturation & smooth S-curve
     * contrast so dark gothic midtones stay deep and velvety without ever crushing! */
    finalSrgb = pow(clamp(mapped, 0.0, 1.0), vec3(1.0 / 2.2));
    float l = dot(finalSrgb, vec3(0.299, 0.587, 0.114));
    float satBoost = (tm >= 2.5) ? 1.18 : ((tm < 0.5) ? 1.08 : 1.0);
    finalSrgb = clamp(mix(vec3(l), finalSrgb, u_arena_grade.w * satBoost), 0.0, 1.0);
    float conBase = mix(1.0, clamp(u_arena_tone.y, 0.92, 1.18), 0.72);
    float conExtra = (tm >= 1.5 && tm < 2.5) ? 0.16 : ((tm >= 2.5) ? 0.12 : 0.05);
    /* Smooth S-curve contrast around perceptual mid-gray (strictly preserves black floor!) */
    vec3 sCurve = finalSrgb * finalSrgb * (3.0 - 2.0 * finalSrgb);
    finalSrgb = clamp(mix(finalSrgb, sCurve, clamp((conBase - 1.0) * 1.4 + conExtra, -0.20, 0.36)), 0.0, 1.0);
  }

  /* Optional CRT Scanlines / Trinitron Aperture Grille */
  finalSrgb = applyCrt(finalSrgb, u_cfg_c.x, u_cfg_c.y);

  /* Sub-LSB IGN anti-banding dither for smooth dark 3D gothic gradients only
   * (2D HUD / menus / text stay bit-exact without even 0.5-LSB perturbation). */
  if (is3d) {
    float dither = (ign(gl_FragCoord.xy) - 0.5) / 255.0;
    finalSrgb = clamp(finalSrgb + dither, 0.0, 1.0);
  }
  o = vec4(finalSrgb, 1.0);
}
)GLSL";

/* Lightweight 1-pass CRT-only shader for Original presentation when the user
 * selects CRT: Scanlines or CRT: Aperture Grille (zero 3D lighting changes!). */
static const char kShaderCrtOnly[] = R"GLSL(
float ign(vec2 p) {
  return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

void main() {
  vec3 col = clamp(textureLod(u_src, v_uv, 0.0).rgb, 0.0, 1.0);
  float crtMode = u_cfg_c.x;
  float crtStr  = u_cfg_c.y;
  if (crtMode >= 0.5 && crtStr > 0.001) {
    vec2 px = gl_FragCoord.xy - vec2(u_org);
    float luma = dot(col, vec3(0.299, 0.587, 0.114));
    float scanLines = max(240.0, floor(u_size.y / max(1.0, floor(u_size.y / 240.0 + 0.5))));
    float phase = fract(v_uv.y * scanLines);
    float off = (phase - 0.5) * mix(3.4, 2.1, luma);
    float beam = exp(-off * off);
    float scanMul = mix(1.0 - 0.36 * crtStr, 1.0 + 0.14 * crtStr, beam);
    if (crtMode < 1.5) {
      col = clamp(col * scanMul, 0.0, 1.0);
    } else {
      int triad = int(mod(floor(px.x), 3.0));
      vec3 grille = (triad == 0) ? vec3(1.16, 0.86, 0.86)
                  : (triad == 1) ? vec3(0.86, 1.16, 0.86)
                                 : vec3(0.86, 0.86, 1.16);
      grille = mix(vec3(1.0), grille, 0.72 * crtStr);
      col = clamp(col * scanMul * grille * mix(1.0, 1.10, crtStr), 0.0, 1.0);
    }
  }
  float dither = (ign(gl_FragCoord.xy) - 0.5) / 255.0;
  o = vec4(clamp(col + dither, 0.0, 1.0), 1.0);
}
)GLSL";

static const char kRemasterPfxText[] =
    "pfx 1\n"
    "# Thrill Kill PC — 15-Pass Real-Time Next-Gen Remaster Pipeline\n"
    "pass gbuf\n"
    "  shader tk_gbuf\n"
    "  input u_src source\n"
    "  input u_depth depth\n"
    "  input u_mask mask\n"
    "  scale 1.0\n"
    "  filter nearest\n"
    "  generated reuse\n"
    "  uniform u_cfg_a 0.78 2.0 2.0 2.0\n"
    "  uniform u_arena_gi 0.26 0.22 0.24 0.30\n"
    "pass near\n"
    "  shader tk_near\n"
    "  input u_depth depth\n"
    "  input u_mask mask\n"
    "  scale 0.5\n"
    "  format r32f\n"
    "  filter nearest\n"
    "  generated reuse\n"
    "pass guide\n"
    "  shader tk_guide\n"
    "  input u_gbuf gbuf\n"
    "  input u_near near\n"
    "  scale 0.5\n"
    "  format rgba16f\n"
    "  filter nearest\n"
    "  generated reuse\n"
    "pass emitters\n"
    "  shader tk_emitters\n"
    "  input u_src source\n"
    "  input u_depth depth\n"
    "  input u_gbuf gbuf\n"
    "  scale 0.03125\n"
    "  format rgba16f\n"
    "  generated reuse\n"
    "  uniform u_cfg_a 0.78 2.0 2.0 2.0\n"
    "  when u_cfg_a 3 2.5\n"
    "pass gtao_gi\n"
    "  shader tk_gtao_gi\n"
    "  input u_emitters emitters\n"
    "  input u_src source\n"
    "  input u_depth depth\n"
    "  input u_mask mask\n"
    "  input u_guide guide\n"
    "  input u_near near\n"
    "  scale 0.5\n"
    "  format rgba16f\n"
    "  generated reuse\n"
    "  uniform u_cfg_a 0.78 2.0 2.0 2.0\n"
    "  uniform u_arena_gi 0.26 0.22 0.24 0.30\n"
    "  uniform u_arena_key 0.92 0.84 0.78 2.10\n"
    "  uniform u_arena_key_dir 0.25 -0.82 0.51 0.0\n"
    "  when u_cfg_a 1 0.01\n"
    "pass ssr_trace\n"
    "  shader tk_ssr\n"
    "  input u_src source\n"
    "  input u_depth depth\n"
    "  input u_mask mask\n"
    "  input u_gbuf gbuf\n"
    "  scale 0.5\n"
    "  format rgba16f\n"
    "  generated reuse\n"
    "  uniform u_cfg_a 0.78 2.0 2.0 2.0\n"
    "  uniform u_arena_gi 0.26 0.22 0.24 0.30\n"
    "  uniform u_arena_key 0.92 0.84 0.78 2.10\n"
    "  when u_cfg_a 4 1.5\n"
    "pass denoise_h\n"
    "  shader tk_bilateral\n"
    "  input u_in gtao_gi\n"
    "  input u_guide guide\n"
    "  scale 0.5\n"
    "  format rgba16f\n"
    "  generated reuse\n"
    "  uniform u_dir 1 0\n"
    "  uniform u_cfg_a 0.78 2.0 2.0 2.0\n"
    "  when u_cfg_a 1 0.01\n"
    "pass denoise_v\n"
    "  shader tk_bilateral\n"
    "  input u_in denoise_h\n"
    "  input u_guide guide\n"
    "  scale 0.5\n"
    "  format rgba16f\n"
    "  generated reuse\n"
    "  uniform u_dir 0 1\n"
    "  uniform u_cfg_a 0.78 2.0 2.0 2.0\n"
    "  when u_cfg_a 1 0.01\n"
    "pass pbr_lit\n"
    "  shader tk_pbr_atmo\n"
    "  input u_src source\n"
    "  input u_depth depth\n"
    "  input u_mask mask\n"
    "  input u_gbuf gbuf\n"
    "  input u_aogi denoise_v\n"
    "  input u_ssr ssr_trace\n"
    "  scale 1.0\n"
    "  format rgba16f\n"
    "  uniform u_cfg_a 0.78 2.0 2.0 2.0\n"
    "  uniform u_cfg_b 2.0 0.40 0.0 0.35\n"
    "  uniform u_cfg_c 0.0 0.0 0.0 0.0\n"
    "  uniform u_arena_key 0.92 0.84 0.78 2.10\n"
    "  uniform u_arena_key_dir 0.25 -0.82 0.51 0.0\n"
    "  uniform u_arena_fill 0.62 0.24 0.28 1.05\n"
    "  uniform u_arena_fill_dir -0.60 -0.35 -0.72 0.0\n"
    "  uniform u_arena_fog 0.28 0.24 0.28 0.022\n"
    "  uniform u_arena_gi 0.26 0.22 0.24 0.30\n"
    "  uniform u_arena_tone 0.95 1.08 1.45 0.34\n"
    "  uniform u_arena_lift 0.001 0.0 0.001 0.05\n"
    "pass bloom_bright\n"
    "  shader tk_bloom_bright\n"
    "  input u_lit pbr_lit\n"
    "  input u_mask mask\n"
    "  scale 0.25\n"
    "  format rgba16f\n"
    "  generated reuse\n"
    "  uniform u_cfg_b 2.0 0.40 0.0 0.35\n"
    "  uniform u_arena_tone 0.95 1.08 1.45 0.34\n"
    "  when u_cfg_b 2 0.005\n"
    "pass bloom_h1\n"
    "  shader builtin:blur\n"
    "  input u_tex previous\n"
    "  scale 0.25\n"
    "  format rgba16f\n"
    "  generated reuse\n"
    "  uniform u_dir 1.5 0\n"
    "  uniform u_cfg_b 2.0 0.40 0.0 0.35\n"
    "  when u_cfg_b 2 0.005\n"
    "pass bloom_v1\n"
    "  shader builtin:blur\n"
    "  input u_tex previous\n"
    "  scale 0.25\n"
    "  format rgba16f\n"
    "  generated reuse\n"
    "  uniform u_dir 0 1.5\n"
    "  uniform u_cfg_b 2.0 0.40 0.0 0.35\n"
    "  when u_cfg_b 2 0.005\n"
    "pass bloom_h2\n"
    "  shader builtin:blur\n"
    "  input u_tex previous\n"
    "  scale 0.25\n"
    "  format rgba16f\n"
    "  generated reuse\n"
    "  uniform u_dir 3.5 0\n"
    "  uniform u_cfg_b 2.0 0.40 0.0 0.35\n"
    "  when u_cfg_b 2 0.005\n"
    "pass bloom_v2\n"
    "  shader builtin:blur\n"
    "  input u_tex previous\n"
    "  scale 0.25\n"
    "  format rgba16f\n"
    "  generated reuse\n"
    "  uniform u_dir 0 3.5\n"
    "  uniform u_cfg_b 2.0 0.40 0.0 0.35\n"
    "  when u_cfg_b 2 0.005\n"
    "pass final_present\n"
    "  shader tk_final_present\n"
    "  input u_src source\n"
    "  input u_lit pbr_lit\n"
    "  input u_bloom bloom_v2\n"
    "  input u_mask mask\n"
    "  uniform u_cfg_b 2.0 0.40 0.0 0.35\n"
    "  uniform u_cfg_c 0.0 0.0 0.0 0.0\n"
    "  uniform u_arena_grade 1.02 0.99 0.98 1.02\n"
    "  uniform u_arena_tone 0.95 1.08 1.45 0.34\n"
    "  uniform u_arena_lift 0.001 0.0 0.001 0.05\n";

static const char kCrtOnlyPfxText[] =
    "pfx 1\n"
    "# Thrill Kill PC — Original Presentation Trinitron CRT / Scanline Pass\n"
    "pass crt_present\n"
    "  shader tk_crt_only\n"
    "  input u_src source\n"
    "  uniform u_cfg_c 0.0 0.0 0.0 0.0\n";

static const char *const kShaderNames[] = {
    "tk_gbuf",
    "tk_near",
    "tk_guide",
    "tk_emitters",
    "tk_gtao_gi",
    "tk_ssr",
    "tk_bilateral",
    "tk_pbr_atmo",
    "tk_bloom_bright",
    "tk_final_present",
    "tk_crt_only"
};

static const char *const kShaderBodies[] = {
    kShaderGbuf,
    kShaderNear,
    kShaderGuide,
    kShaderEmitters,
    kShaderGtaoGi,
    kShaderSsr,
    kShaderBilateral,
    kShaderPbrAtmo,
    kShaderBloomBright,
    kShaderFinalPresent,
    kShaderCrtOnly
};

constexpr int kShaderCount = static_cast<int>(sizeof(kShaderNames) / sizeof(kShaderNames[0]));

/* ============================================================================
 * 3. Module Runtime State & Uniform Pushing
 * ============================================================================ */

struct NextGenState {
    std::mutex mu;
    std::atomic<bool> suppress_fighter_blobs{false};       /* something else draws the shadows */
    std::atomic<bool> path_traced{false};
    std::atomic<bool> relights{false};
    TkNextGenChainMode active_chain = TK_NEXTGEN_CHAIN_NONE;
    bool chain_traced = false;      /* its shaders were built for Path Tracing */
    int32_t active_stage_id = 0;
    bool finisher_active = false;
    float smoothed_finisher = 0.0f;
    bool put_back = false;          /* a match went back: the shader has the later values */
    uint32_t apply_count = 0u;
    uint32_t uniform_push_count = 0u;
    int32_t last_pushed_scale = -1;
    bool vblank_synced = false;
};

NextGenState &ng() {
    static NextGenState s;
    return s;
}

struct Eased { int32_t stage; bool finisher; float smoothed; };
Eased keep_eased() {
    NextGenState &s = ng();
    std::lock_guard<std::mutex> lk(s.mu);
    return {s.active_stage_id, s.finisher_active, s.smoothed_finisher};
}
void back_eased(const Eased &e) {
    NextGenState &s = ng();
    std::lock_guard<std::mutex> lk(s.mu);
    s.put_back = s.put_back || e.stage != s.active_stage_id || e.finisher != s.finisher_active || e.smoothed != s.smoothed_finisher;
    s.active_stage_id = e.stage; s.finisher_active = e.finisher; s.smoothed_finisher = e.smoothed;
}
const tktime::Add<keep_eased, back_eased> g_kept("finisher easing");

const TkNextGenArenaProfile *lookup_arena_impl(int32_t stage_id) {
    for (const auto &p : kArenaProfiles) {
        if (p.stage_id == stage_id) {
            return &p;
        }
    }
    return &kDefaultMenuProfile;
}

void push_uniforms_locked(NextGenState &s,
                          const TkSettings &cfg,
                          const TkNextGenArenaProfile &arena) {
    /* u_cfg_a: (ao_strength, ao_tier, dyn_light_mode, refl_mode) */
    float ao_str = 0.0f;
    float ao_tier = 0.0f;
    switch (cfg.graphics.ambient_occlusion) {
    case TK_AO_MEDIUM: ao_str = 0.62f; ao_tier = 1.0f; break;
    case TK_AO_HIGH:   ao_str = 0.78f; ao_tier = 2.0f; break;
    case TK_AO_ULTRA:  ao_str = 0.90f; ao_tier = 3.0f; break;
    case TK_AO_OFF:
    default:           ao_str = 0.0f;  ao_tier = 0.0f; break;
    }

    const bool pt_on =
        (cfg.presentation == TK_PRESENTATION_REMASTER) && cfg.graphics.path_tracing;
    if (pt_on) {
        ao_str = std::max(ao_str, 0.95f);
        ao_tier = 4.0f;
    }

    const float dyn_mode = pt_on ? 3.0f : static_cast<float>(cfg.graphics.dynamic_lighting);
    const float refl_mode = pt_on ? 3.0f : static_cast<float>(cfg.graphics.reflections);
    const float fog_mode = static_cast<float>(cfg.graphics.volumetric_fog);
    const float bloom_str = std::max(0.0f, std::min(1.0f,
        static_cast<float>(cfg.graphics.bloom_intensity) / 100.0f));
    const float tonemap_mode = static_cast<float>(cfg.graphics.tonemap_mode);
    const float sharp_str = std::max(0.0f, std::min(1.0f,
        static_cast<float>(cfg.graphics.sharpening) / 100.0f));

    float crt_mode = 0.0f;
    float crt_str = 0.0f;
    if (cfg.graphics.crt_filter == TK_CRT_SCANLINES) {
        crt_mode = 1.0f;
        crt_str = 0.85f;
    } else if (cfg.graphics.crt_filter == TK_CRT_APERTURE) {
        crt_mode = 2.0f;
        crt_str = 0.90f;
    }
    const float reduce_flashes = cfg.ui.reduce_flashes ? 1.0f : 0.0f;

    /* The relit picture (tk_light_render.cpp) reads the same choices. */
    tklight::Look look;
    look.traced = pt_on;
    switch (cfg.graphics.ambient_occlusion) {
    case TK_AO_OFF:    look.reach = 0.25f; break;
    case TK_AO_MEDIUM: look.reach = 0.80f; break;
    case TK_AO_ULTRA:  look.reach = 2.40f; break;
    default:           look.reach = 1.40f; break;
    }
    look.reflect = (int)cfg.graphics.reflections;
    look.bloom = bloom_str; look.sharpen = sharp_str; look.fog = (int)fog_mode; look.tonemap = (int)tonemap_mode;
    look.crt = (int)crt_mode; look.crt_strength = crt_str; look.calm = cfg.ui.reduce_flashes; look.finisher = s.smoothed_finisher;
    look.brightness = cfg.display.brightness; look.gamma = cfg.display.gamma;
    tklight::set_look(look);
    tkup::Choice up;                         /* TkUpscalerQuality has the bridge's numbers */
    static_assert((int)TK_UPSCALER_NATIVE == (int)TK_UP_NATIVE && (int)TK_UPSCALER_ULTRA_PERFORMANCE == (int)TK_UP_ULTRA_PERFORMANCE);
    up.quality = (int)cfg.graphics.upscaler_quality;
    switch (cfg.graphics.upscaler) {
    case TK_UPSCALER_DLSS: up.kind = TK_UP_DLSS; if (up.quality == TK_UP_NATIVE) up.quality = TK_UP_QUALITY; break;
    case TK_UPSCALER_DLAA: up.kind = TK_UP_DLSS; up.quality = TK_UP_NATIVE; break;
    case TK_UPSCALER_FSR:  up.kind = TK_UP_FSR; break;
    default: break;
    }
    tkup::choose(up);

    /* Authored EV100 mapped cleanly around 1.0 neutral baseline (clamped so dark
     * arenas keep deep gothic mood without losing fighter silhouettes). */
    const float exp_mult = std::max(0.82f, std::min(1.18f,
        std::pow(2.0f, arena.exposure_ev * 0.45f)));

    psx_host_set_post_uniform("u_cfg_a", ao_str, ao_tier, dyn_mode, refl_mode);
    psx_host_set_post_uniform("u_cfg_b", fog_mode, pt_on ? bloom_str * 0.45f : bloom_str,
                              tonemap_mode, sharp_str);
    psx_host_set_post_uniform("u_cfg_c", crt_mode, crt_str, reduce_flashes, s.smoothed_finisher);

    // The practice grilles line both rear walls. Retain some of their red
    // backlight when a close-up takes the visible emitters out of frame.
    if (pt_on && arena.stage_id == 15) {
        psx_host_set_post_uniform("u_arena_key", 0.83f, 0.90f, 1.00f, 2.12f);
        psx_host_set_post_uniform("u_arena_key_dir", 0.46f, -0.80f, 0.37f, 0.0f);
        psx_host_set_post_uniform("u_arena_fill", 1.0f, 0.16f, 0.085f, 1.54f);
        psx_host_set_post_uniform("u_arena_fill_dir", -0.60f, -0.23f, 0.86f, 0.0f);
    } else {
        psx_host_set_post_uniform("u_arena_key",
                                  arena.key_color[0], arena.key_color[1], arena.key_color[2],
                                  arena.key_intensity);
        psx_host_set_post_uniform("u_arena_key_dir",
                                  arena.key_dir[0], arena.key_dir[1], arena.key_dir[2],
                                  arena.key_flicker_amp);
        psx_host_set_post_uniform("u_arena_fill",
                                  arena.fill_color[0], arena.fill_color[1], arena.fill_color[2],
                                  arena.fill_intensity);
        psx_host_set_post_uniform("u_arena_fill_dir",
                                  arena.fill_dir[0], arena.fill_dir[1], arena.fill_dir[2],
                                  arena.key_flicker_hz);
    }
    psx_host_set_post_uniform("u_arena_fog",
                              arena.fog_color[0], arena.fog_color[1], arena.fog_color[2],
                              arena.fog_density);
    psx_host_set_post_uniform("u_arena_gi",
                              arena.gi_color[0], arena.gi_color[1], arena.gi_color[2],
                              arena.min_floor_roughness);
    psx_host_set_post_uniform("u_arena_grade",
                              arena.gain[0], arena.gain[1], arena.gain[2],
                              arena.saturation);
    psx_host_set_post_uniform("u_arena_tone",
                              exp_mult, arena.contrast,
                              arena.bloom_threshold, arena.bloom_clamp_max);
    psx_host_set_post_uniform("u_arena_lift",
                              arena.lift[0], arena.lift[1], arena.lift[2],
                              arena.max_ambient_lift);
    s.uniform_push_count++;
}

void set_chain(const char *name, const char *text, bool traced) {
    std::string body[kShaderCount];
    const char *at[kShaderCount];
    for (int i = 0; i < kShaderCount; ++i) {
        body[i] = std::string("#define TK_TRACED ") + (traced ? "true\n" : "false\n") + kShaderBodies[i];
        at[i] = body[i].c_str();
    }
    gl_renderer_set_post_shader_memory(name, text, kShaderNames, at, kShaderCount);
}

void apply_settings_locked(NextGenState &s,
                           const TkSettings &settings,
                           bool faithful_mode,
                           bool push_internal_scale) {
    const TkGraphicsSettings &gx = settings.graphics;
    const TkDisplaySettings &dp = settings.display;
    const bool remaster_on =
        !faithful_mode && (settings.presentation == TK_PRESENTATION_REMASTER);
    /* Strict two-preset graphics contract:
     *   - Original (or Faithful Mode): authentic PS1 native graphics (1x scale,
     *     nearest textures, no AF, no PGXP, PS1 15-bit dithering ON, no AA,
     *     no FSR, nearest FMV, no HD pack, no Remaster post-FX; only optional
     *     retro CRT overlay if enabled outside Faithful Mode).
     *   - Remaster (Enhanced PC Preset): activates all configured enhancements
     *     with clean true-color shading (PS1 15-bit ordered dithering forced OFF)
     *     and full PGXP dataflow stability. */
    const bool native_ps1 = !remaster_on;

    /* 1. Display Brightness & Gamma (applied once in PRESENT_FS across 3D, 2D, wings & FMVs). */
    gl_renderer_set_post_brightness(dp.brightness);
    gl_renderer_set_post_gamma(dp.gamma);

    /* 2. Internal Resolution Scale (live when supported).
     *    In Original / Faithful mode, always enforce 1x native PS1 resolution;
     *    switching back to Remaster restores the configured scale live. */
    const int32_t target_scale = native_ps1
        ? 1
        : std::max<int32_t>(1, std::min<int32_t>(8, gx.internal_scale));
    if ((push_internal_scale || native_ps1 || s.last_pushed_scale >= 0) &&
        gl_renderer_internal_scale_live_capable() &&
        s.last_pushed_scale != target_scale) {
        (void)gl_renderer_set_internal_scale_live(target_scale);
        s.last_pushed_scale = target_scale;
    }

    /* 3. 3D Texture Filtering & Anisotropic Filtering (2D HUD/text untouched). */
    int tex_mode = PSX_TEXTURE_FILTER_NEAREST;
    if (!native_ps1) {
        switch (gx.texture_filter) {
        case TK_TEX_FILTER_NEAREST:  tex_mode = PSX_TEXTURE_FILTER_NEAREST; break;
        case TK_TEX_FILTER_BILINEAR: tex_mode = PSX_TEXTURE_FILTER_BILINEAR; break;
        case TK_TEX_FILTER_SHARP_3D: tex_mode = PSX_TEXTURE_FILTER_STABLE_WORLD; break;
        case TK_TEX_FILTER_XBR:      tex_mode = PSX_TEXTURE_FILTER_XBR; break;
        default:                     tex_mode = PSX_TEXTURE_FILTER_STABLE_WORLD; break;
        }
    }
    gr_set_texture_filter(tex_mode);

    const int af = native_ps1 ? 1 : std::max<int>(1, std::min<int>(16, gx.anisotropic_filtering));
    gl_renderer_set_texture_lod(af > 1 ? 1 : 0, af);

    /* 4. Full PGXP Geometry Stabilization, CPU Propagation, Precise Culling,
     *    Unclamped Dataflow Tolerance, Perspective Texturing, Color Perspective,
     *    Seam Mitigation, and High-Precision Linear PGXP Depth Buffer. */
    // Tracing needs validated vertex positions and a matching primary depth buffer.
    // Keep the user's raster preferences intact when leaving the lighting mode.
    // Below path tracing, the top lighting mode lights the same scene with shorter
    // paths; it takes the depth and precision the player already has on.
    const bool traced = remaster_on && gx.path_tracing;
    const bool trace = traced || (remaster_on && gx.dynamic_lighting == TK_DYN_LIGHT_NEXTGEN_PBR &&
                                  gx.pgxp_stabilize && gx.pgxp_depth_buffer);
    const int pgxp_on = trace || (!native_ps1 && gx.pgxp_stabilize);
    const int persp_on = (!native_ps1 && gx.perspective_correct) ? 1 : 0;
    const int depth_on = trace || (pgxp_on && gx.pgxp_depth_buffer);
    pgxp_set_enabled(pgxp_on);
    gte_geometry_correction_set(pgxp_on);
    pgxp_set_preserve_projection(pgxp_on);
    pgxp_set_cpu_mode(pgxp_on);
    pgxp_set_culling(pgxp_on && !tk_match_active());   /* decides which faces the game itself leaves out */
    pgxp_set_tolerance(-1.0f);       /* Disable 0.5px fallback clamp that causes mixed-triangle cracks/wobble */
    pgxp_set_position_fallback(0);   /* Dataflow-only — never corrupt 2D/UI with stale position cache */
    gpu_texture_correction_set(persp_on);
    gl_renderer_set_pgxp_depth(depth_on);
    gl_renderer_set_pgxp_depth_near(160.0f);     /* 30 cm: kill moves go closer to a body than the default 2 m */
    /* One 3D scene a frame. The default guesses a new one from a jump of 8 m between two triangles and clears
     * the depth: a pulled back camera did that after the floor was drawn, and its blood vanished for a few frames. */
    gl_renderer_set_pgxp_depth_threshold(0.0f);
    gl_renderer_set_pgxp_color_perspective(pgxp_on);
    gl_renderer_set_pgxp_seam(pgxp_on ? 1 : 0);

    /* 5. PS1 15-bit Ordered Dithering:
     *    FORCED OFF in Remaster (eliminates 4x4 checkerboard noise & Sobel sparkle);
     *    ON in Original / Faithful PS1 native mode. */
    const bool dither_on = native_ps1;
    gl_renderer_set_dithering(dither_on ? 1 : 0);

    /* 5b. Sync uncapped/interpolated presentation provider render flags so
     *     interpolated sub-frames use matching perspective UV & dither policy. */
    tk_presentation_provider_set_render_flags(persp_on != 0, dither_on);

    /* 6. Post-Process Anti-Aliasing (Off / FXAA / FXAA HQ). */
    int aa_mode = GL_POST_AA_OFF;
    if (!native_ps1) {
        if (gx.anti_aliasing == TK_AA_FXAA) aa_mode = GL_POST_AA_FXAA;
        else if (gx.anti_aliasing == TK_AA_MSAA_2X || gx.anti_aliasing == TK_AA_MSAA_4X)
            aa_mode = GL_POST_AA_FXAA_HQ;
    }
    (void)gl_renderer_set_post_aa(aa_mode);

    /* 7. AMD FSR 1.0 Spatial Upscaler (EASU + RCAS).
     *    When Remaster CAS is already running at native/supersampled res, EASU
     *    only activates automatically if internal scale < output window size.
     *    It also stands in for DLSS and FSR where the full lighting does not draw. */
    const int fsr_mode = (!native_ps1 && gx.upscaler != TK_UPSCALER_OFF)
                             ? GL_UPSCALER_FSR1 : GL_UPSCALER_OFF;
    const int rcas_pct = (!native_ps1 && gx.sharpening > 0)
                             ? std::max(0, std::min(100, 45 + gx.sharpening / 2))
                             : 0;
    (void)gl_renderer_set_upscaler(fsr_mode, rcas_pct);

    /* 8. FMV (STR/MDEC) Filtering & 4:2:0 Chroma Smoothing.
     *    gl_renderer_set_fmv_filter takes VIDEO_FMV_FILTER_* (0=nearest, 1=bilinear, 2=sharp, 3=bicubic). */
    int fmv_mode = 0;
    int fmv_chroma = 0;
    if (!native_ps1) {
        switch (gx.film_filter) {
        case TK_FILM_NEAREST:
            fmv_mode = 0;
            fmv_chroma = 0;
            break;
        case TK_FILM_SMOOTH:
            fmv_mode = 1;
            fmv_chroma = 1;
            break;
        case TK_FILM_SHARP:
            fmv_mode = 2;
            fmv_chroma = 1;
            break;
        case TK_FILM_BICUBIC_CHROMA:
        default:
            fmv_mode = 3;
            fmv_chroma = 1;
            break;
        }
    }
    gl_renderer_set_fmv_filter(fmv_mode);
    gl_renderer_set_fmv_chroma_smoothing(fmv_chroma);

    /* 9. External High-Resolution Texture Pack Mode. It draws everything a second time on the
     *    processor, so not without a pack; one that comes later switches it on itself. */
    gl_renderer_set_hd_texture_mode((!native_ps1 && gx.hd_pack_enabled && gpu_hd_textures_active()) ? 1 : 0);
    gl_renderer_set_hd_texture_smooth((!native_ps1 && gx.hd_pack_enabled) ? 1 : 0);

    /* 10. Built-in simple Bloom stays OFF whenever Remaster handles linear HDR
     *     Karis bloom (preventing double bloom); also OFF in Original mode. */
    gl_renderer_set_bloom(0.0f);

    /* 11. Select & activate the live in-memory GPU post-FX shader chain!
     *     - Remaster + Lighting & FX On -> full 15-pass Next-Gen pipeline (`tk_nextgen.pfx`)
     *     - Otherwise + CRT Scanlines/Aperture (non-faithful) -> 1-pass `tk_crt_only.pfx`
     *     - Otherwise -> disable user post-FX chain cleanly.
     *     Always disable PRESENT_FS raw scanlines when our CRT shader handles it
     *     so scanlines are NEVER double-applied. */
    const bool remaster_fx_on =
        gx.path_tracing ||
        (gx.ambient_occlusion != TK_AO_OFF) ||
        (gx.dynamic_lighting != TK_DYN_LIGHT_OFF) ||
        (gx.reflections != TK_REFL_OFF) ||
        (gx.volumetric_fog != TK_VOL_FOG_OFF) ||
        (gx.bloom_intensity > 0);

    TkNextGenChainMode desired_chain = TK_NEXTGEN_CHAIN_NONE;
    if (remaster_on && remaster_fx_on) {
        desired_chain = TK_NEXTGEN_CHAIN_REMASTER;
    } else if (!faithful_mode && gx.crt_filter != TK_CRT_OFF) {
        desired_chain = TK_NEXTGEN_CHAIN_CRT_ONLY;
    }

    gl_renderer_set_scanlines(0, 0.0f);

    const bool chain_traced = desired_chain == TK_NEXTGEN_CHAIN_REMASTER && traced;
    if (desired_chain != s.active_chain || chain_traced != s.chain_traced) {
        if (desired_chain == TK_NEXTGEN_CHAIN_REMASTER) {
            set_chain("tk_nextgen.pfx", kRemasterPfxText, traced);
        } else if (desired_chain == TK_NEXTGEN_CHAIN_CRT_ONLY) {
            set_chain("tk_crt_only.pfx", kCrtOnlyPfxText, false);
        } else {
            gl_renderer_set_post_shader_memory(nullptr, nullptr, nullptr, nullptr, 0);
        }
        s.active_chain = desired_chain;
        s.chain_traced = chain_traced;
    }

    /* PT can toggle without changing chains. GP0 consumes this before post-FX. */
    s.suppress_fighter_blobs.store(trace, std::memory_order_relaxed);
    s.path_traced.store(traced, std::memory_order_relaxed);
    s.relights.store(desired_chain == TK_NEXTGEN_CHAIN_REMASTER, std::memory_order_relaxed);
    tk_light_live_set_wanted(trace);

    /* 12. Push live shader uniforms immediately so every slider & F6 toggle
     *     reflects on the very next presented frame (even while paused!). */
    const TkNextGenArenaProfile *arena = lookup_arena_impl(s.active_stage_id);
    push_uniforms_locked(s, settings, *arena);
    s.apply_count++;
}

}  // namespace

extern "C" {

const TkNextGenArenaProfile *tk_nextgen_gfx_lookup_arena(int32_t stage_id) {
    return lookup_arena_impl(stage_id);
}

const char *tk_nextgen_gfx_remaster_pfx(void) {
    return kRemasterPfxText;
}

const char *tk_nextgen_gfx_crt_only_pfx(void) {
    return kCrtOnlyPfxText;
}

int tk_nextgen_gfx_shader_table(const char *const **out_names,
                                const char *const **out_bodies) {
    if (out_names) *out_names = kShaderNames;
    if (out_bodies) *out_bodies = kShaderBodies;
    return kShaderCount;
}

void tk_nextgen_gfx_apply_settings(const TkSettings *settings,
                                   bool faithful_mode,
                                   bool push_internal_scale) {
    if (!settings) return;
    NextGenState &s = ng();
    std::lock_guard<std::mutex> lk(s.mu);
    apply_settings_locked(s, *settings, faithful_mode, push_internal_scale);
}

void tk_nextgen_gfx_on_vblank(const TkSettings *settings,
                              bool faithful_mode,
                              int32_t stage_id,
                              int32_t game_mode,
                              int32_t active_killer_slot) {
    (void)game_mode;
    if (!settings) return;
    NextGenState &s = ng();
    std::lock_guard<std::mutex> lk(s.mu);

    const bool finisher_now = (active_killer_slot >= 0 && active_killer_slot <= 3);
    const float target_fin = finisher_now ? 1.0f : 0.0f;
    const float prev_fin = s.smoothed_finisher;
    /* Smooth exponential envelope (~120 ms attack, ~240 ms release at 60 Hz) */
    const float alpha = finisher_now ? 0.22f : 0.12f;
    s.smoothed_finisher += (target_fin - s.smoothed_finisher) * alpha;
    if (std::fabs(s.smoothed_finisher - target_fin) < 0.005f) {
        s.smoothed_finisher = target_fin;
    }

    const bool stage_changed = (stage_id != s.active_stage_id);
    const bool fin_changed = (finisher_now != s.finisher_active) ||
                             (std::fabs(s.smoothed_finisher - prev_fin) > 0.001f) || s.put_back;
    s.put_back = false;
    s.active_stage_id = stage_id;
    s.finisher_active = finisher_now;

    /* Startup-order guard: tk_title_glue_init() and tk_glue_on_activate() run
     * BEFORE main.cpp's psx_pgxp_session_arm() and gl_renderer_set_dithering().
     * Re-apply the live GL/PGXP/dither/filter/presentation flags on the FIRST
     * live VBlank after boot or session reset so runtime defaults or stale host
     * settings.toml can never override Thrill Kill's Remaster configuration. */
    if (!s.vblank_synced) {
        s.vblank_synced = true;
        apply_settings_locked(s, *settings, faithful_mode, /*push_internal_scale=*/true);
        return;
    }

    if (!faithful_mode && s.active_chain == TK_NEXTGEN_CHAIN_REMASTER &&
        (stage_changed || fin_changed)) {
        const TkNextGenArenaProfile *arena = lookup_arena_impl(stage_id);
        push_uniforms_locked(s, *settings, *arena);
    }
}

/* Only the GL owner thread submits geometry or consumes the packed scene. */
static tk_live::Scene live_scene;
void psx_title_light_triangle(int page, int fighter, const float *x,
                              const float *y, const float *sz) {
    if (psx_title_light_wanted()) return;            /* it has the real models */
    live_scene.add(page, fighter != 0, x, y, sz);
}

TkLightScene psx_title_light_present(int page, float focal) {
    return live_scene.present(page, focal);
}

void psx_title_light_clear(int page) {
    live_scene.clear(page);
}

int psx_title_relights(void) { return ng().relights.load(std::memory_order_relaxed); }
/* Where the relit picture cannot run, the screen-space chain takes over. That has its own
 * shadows only with Path Tracing on; otherwise the game's round ones come back. */
int psx_title_suppress_fighter_blobs(void) {
    const NextGenState &s = ng();
    return s.suppress_fighter_blobs.load(std::memory_order_relaxed) &&
           (s.path_traced.load(std::memory_order_relaxed) || psx_title_light_wanted());
}

void tk_nextgen_gfx_reset(void) {
    NextGenState &s = ng();
    std::lock_guard<std::mutex> lk(s.mu);
    s.suppress_fighter_blobs.store(false, std::memory_order_relaxed);
    s.path_traced.store(false, std::memory_order_relaxed);
    s.relights.store(false, std::memory_order_relaxed);
    tk_light_live_set_wanted(0);
    if (s.active_chain != TK_NEXTGEN_CHAIN_NONE) {
        gl_renderer_set_post_shader_memory(nullptr, nullptr, nullptr, nullptr, 0);
    }
    s.active_chain = TK_NEXTGEN_CHAIN_NONE;
    s.chain_traced = false;
    s.active_stage_id = 0;
    s.finisher_active = false;
    s.smoothed_finisher = 0.0f;
    s.apply_count = 0u;
    s.uniform_push_count = 0u;
    s.last_pushed_scale = -1;
    s.vblank_synced = false;
}

void tk_nextgen_gfx_get_status(TkNextGenStatus *out_status) {
    if (!out_status) return;
    std::memset(out_status, 0, sizeof(*out_status));
    NextGenState &s = ng();
    std::lock_guard<std::mutex> lk(s.mu);
    const TkNextGenArenaProfile *arena = lookup_arena_impl(s.active_stage_id);
    out_status->active_chain = s.active_chain;
    out_status->remaster_active = (s.active_chain == TK_NEXTGEN_CHAIN_REMASTER);
    out_status->depth_required = (s.active_chain == TK_NEXTGEN_CHAIN_REMASTER);
    out_status->mask_required = (s.active_chain == TK_NEXTGEN_CHAIN_REMASTER);
    out_status->active_stage_id = s.active_stage_id;
    std::snprintf(out_status->active_arena_id, sizeof(out_status->active_arena_id),
                  "%s", arena->arena_id);
    out_status->finisher_active = s.finisher_active;
    out_status->smoothed_finisher_boost = s.smoothed_finisher;
    out_status->apply_count = s.apply_count;
    out_status->uniform_push_count = s.uniform_push_count;
    out_status->vblank_synced = s.vblank_synced;
}

}  // extern "C"
