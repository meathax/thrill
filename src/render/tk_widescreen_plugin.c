/*
 * tk_widescreen_plugin.c — Thrill Kill (USA Full Uncensored, 1998-10-13) Live
 *                          Runtime Widescreen 3D, 2D/HUD/Transition & Wide
 *                          Media Compositor Plugin
 *
 * Original C99/C11 implementation for the Thrill Kill PC recompilation project.
 *
 * Architecture:
 *   1. Independent runtime preflight verifier (SHA-256 of all 3 804-byte
 *      triangle frustum-cull routines in GAME.EXE + all 12 branch/delay-slot
 *      pairs + g_screen_width @ 0x8009F7A8 + overlap proof against SLUS_007.52
 *      and the 0x800EEC90 overlay slot).
 *   2. Mode 2 native-wide activation (4:3 bypass, 16:9, 21:9, 32:9, and Fit
 *      to window) with render-only projection clamping recovery
 *      (psx_mod_set_native_wide_projection_correction(1)) leaving guest SXY,
 *      FLAG, NCLIP, collision, and physics 100% untouched.
 *   3. Shared bounded read-only OT observer via tk_scene_id + tk_ws_layout
 *      hooked on SLUS_007.52 (0x801B60D0) and GAME.EXE (0x8007D148) PsyQ _ot_c
 *      submit boundaries + VBlank observer. Runs BEFORE any aspect early return
 *      so 4:3 Original and wide modes share live scene/OT observation, while
 *      Mode 2 GPU tags emit strictly when widescreen is active.
 *   4. Universal OpenGL 3.3 Core industrial cut-metal/oxblood side-art
 *      compositor via psx_host_set_hud_draw_cb, framing finite 4:3 stills
 *      (5 .PSX direct VRAM blits) and 4:3 STR movies (all 14 .STR MDEC streams)
 *      with zero overlap, zero blur, zero stretch, and full --headless-opengl
 *      capture coverage.
 */

#include "tk_widescreen_plugin.h"
#include "../title/tk_match_profile.h"
#include "../title/tk_timeline.h"
#include "psx_title_rollback.h"
#include "tk_side_art.h"
#include "../title/psx_title_fire.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <unistd.h>
#endif

#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
#include "cdrom.h"
#include "cpu_state.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wtypedef-redefinition"
#endif
#include "gpu.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#include "host_overlay.h"
#include "mdec.h"
#include "mod_plugins.h"
#include "psx_memory.h"
#include "video_telemetry.h"
#include "../remaster/tk_frame_tag.h"
#include "../remaster/tk_front_live.h"
#include "../remaster/tk_hud_live.h"
#include "../remaster/tk_light_live.h"
#include "../remaster/tk_menu_live.h"
#include "../remaster/tk_words_live.h"

extern uint8_t *memory_get_ram_ptr(void);
extern bool tk_fast_load_is_effective(void);        /* tk_fast_load.h */
/* gpu_gl_renderer.h: 1 while the lists are flat pages, whose lettering no anti-aliasing may soften. */
extern void gl_renderer_set_flat_page(int on);
/* gpu_gl_renderer.h: films and stills with black sides run on beside themselves. */
extern void gl_renderer_set_side_glow(int on);
/* gpu_gl_renderer.h: pixels beside a 4:3 page and the page's height, in the window as last shown. */
extern int gl_renderer_side_room(int *page_h);
extern int gr_texture_filter(void);     /* video_texture_filter.h */

/* Exposed by psxrecomp/runtime/src/main.cpp for runtime game.toml path inspection. */
extern void debug_get_fmv_config(int *auto_skip, uint32_t *total_table,
                                 uint32_t *movie_id, int *no_xa_hold,
                                 const char **cfg_path);
#endif

/* Portable C99/C11 atomic load/store helpers (work under -std=c99 and -std=c11). */
#if defined(__GNUC__) || defined(__clang__)
#define TK_ATOMIC_LOAD(ptr)       __atomic_load_n((ptr), __ATOMIC_ACQUIRE)
#define TK_ATOMIC_STORE(ptr, val) __atomic_store_n((ptr), (val), __ATOMIC_RELEASE)
#define TK_ATOMIC_ADD(ptr, d)     __atomic_fetch_add((ptr), (d), __ATOMIC_RELAXED)
#else
#define TK_ATOMIC_LOAD(ptr)       (*(volatile typeof(*(ptr)) *)(ptr))
#define TK_ATOMIC_STORE(ptr, val) (*(volatile typeof(*(ptr)) *)(ptr) = (val))
#define TK_ATOMIC_ADD(ptr, d)     ((*(volatile typeof(*(ptr)) *)(ptr)) += (d))
#endif

/* ============================================================================
 * Internal Byte & Word Helpers
 * ============================================================================ */

static uint16_t tk_read_le16(const uint8_t *p) {
    return (uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8));
}

static uint32_t tk_read_le32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint32_t tk_read_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static void tk_write_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

static int tk_strcasecmp_ascii(const char *a, const char *b) {
    if (!a || !b) return (a == b) ? 0 : (a ? 1 : -1);
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        ++a;
        ++b;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static uint32_t tk_rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

/* ============================================================================
 * 1. Standalone FIPS 180-4 SHA-256 Implementation
 * ============================================================================ */

typedef struct TkSha256Ctx {
    uint32_t state[8];
    uint64_t bit_count;
    uint8_t  buf[64];
    size_t   buf_len;
} TkSha256Ctx;

static const uint32_t k_sha256_k[64] = {
    0x428A2F98u, 0x71374491u, 0xB5C0FBCFu, 0xE9B5DBA5u,
    0x3956C25Bu, 0x59F111F1u, 0x923F82A4u, 0xAB1C5ED5u,
    0xD807AA98u, 0x12835B01u, 0x243185BEu, 0x550C7DC3u,
    0x72BE5D74u, 0x80DEB1FEu, 0x9BDC06A7u, 0xC19BF174u,
    0xE49B69C1u, 0xEFBE4786u, 0x0FC19DC6u, 0x240CA1CCu,
    0x2DE92C6Fu, 0x4A7484AAu, 0x5CB0A9DCu, 0x76F988DAu,
    0x983E5152u, 0xA831C66Du, 0xB00327C8u, 0xBF597FC7u,
    0xC6E00BF3u, 0xD5A79147u, 0x06CA6351u, 0x14292967u,
    0x27B70A85u, 0x2E1B2138u, 0x4D2C6DFCu, 0x53380D13u,
    0x650A7354u, 0x766A0ABBu, 0x81C2C92Eu, 0x92722C85u,
    0xA2BFE8A1u, 0xA81A664Bu, 0xC24B8B70u, 0xC76C51A3u,
    0xD192E819u, 0xD6990624u, 0xF40E3585u, 0x106AA070u,
    0x19A4C116u, 0x1E376C08u, 0x2748774Cu, 0x34B0BCB5u,
    0x391C0CB3u, 0x4ED8AA4Au, 0x5B9CCA4Fu, 0x682E6FF3u,
    0x748F82EEu, 0x78A5636Fu, 0x84C87814u, 0x8CC70208u,
    0x90BEFFFAu, 0xA4506CEBu, 0xBEF9A3F7u, 0xC67178F2u
};

static void tk_sha256_compress(TkSha256Ctx *ctx, const uint8_t block[64]) {
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, h;
    size_t i;

    for (i = 0u; i < 16u; ++i)
        w[i] = tk_read_be32(block + i * 4u);
    for (i = 16u; i < 64u; ++i) {
        uint32_t s0 = tk_rotr32(w[i - 15u], 7u) ^ tk_rotr32(w[i - 15u], 18u) ^ (w[i - 15u] >> 3);
        uint32_t s1 = tk_rotr32(w[i - 2u], 17u) ^ tk_rotr32(w[i - 2u], 19u) ^ (w[i - 2u] >> 10);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }

    a = ctx->state[0]; b = ctx->state[1]; c = ctx->state[2]; d = ctx->state[3];
    e = ctx->state[4]; f = ctx->state[5]; g = ctx->state[6]; h = ctx->state[7];

    for (i = 0u; i < 64u; ++i) {
        uint32_t S1 = tk_rotr32(e, 6u) ^ tk_rotr32(e, 11u) ^ tk_rotr32(e, 25u);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + k_sha256_k[i] + w[i];
        uint32_t S0 = tk_rotr32(a, 2u) ^ tk_rotr32(a, 13u) ^ tk_rotr32(a, 22u);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;

        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }

    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static void tk_sha256_init(TkSha256Ctx *ctx) {
    ctx->state[0] = 0x6A09E667u; ctx->state[1] = 0xBB67AE85u;
    ctx->state[2] = 0x3C6EF372u; ctx->state[3] = 0xA54FF53Au;
    ctx->state[4] = 0x510E527Fu; ctx->state[5] = 0x9B05688Cu;
    ctx->state[6] = 0x1F83D9ABu; ctx->state[7] = 0x5BE0CD19u;
    ctx->bit_count = 0ULL;
    ctx->buf_len = 0u;
}

static void tk_sha256_update(TkSha256Ctx *ctx, const uint8_t *data, size_t len) {
    size_t offset = 0u;
    if (!data || len == 0u) return;

    ctx->bit_count += (uint64_t)len * 8ULL;

    if (ctx->buf_len > 0u) {
        size_t take = 64u - ctx->buf_len;
        if (take > len) take = len;
        memcpy(ctx->buf + ctx->buf_len, data, take);
        ctx->buf_len += take;
        offset += take;
        if (ctx->buf_len == 64u) {
            tk_sha256_compress(ctx, ctx->buf);
            ctx->buf_len = 0u;
        }
    }

    while (offset + 64u <= len) {
        tk_sha256_compress(ctx, data + offset);
        offset += 64u;
    }

    if (offset < len) {
        ctx->buf_len = len - offset;
        memcpy(ctx->buf, data + offset, ctx->buf_len);
    }
}

static void tk_sha256_final(TkSha256Ctx *ctx, uint8_t out_digest[32]) {
    size_t i;
    ctx->buf[ctx->buf_len++] = 0x80u;
    if (ctx->buf_len > 56u) {
        memset(ctx->buf + ctx->buf_len, 0, 64u - ctx->buf_len);
        tk_sha256_compress(ctx, ctx->buf);
        ctx->buf_len = 0u;
    }
    memset(ctx->buf + ctx->buf_len, 0, 56u - ctx->buf_len);
    tk_write_be32(ctx->buf + 56u, (uint32_t)(ctx->bit_count >> 32));
    tk_write_be32(ctx->buf + 60u, (uint32_t)(ctx->bit_count & 0xFFFFFFFFu));
    tk_sha256_compress(ctx, ctx->buf);

    for (i = 0u; i < 8u; ++i)
        tk_write_be32(out_digest + i * 4u, ctx->state[i]);
}

void tk_ws_sha256(const uint8_t *data, size_t len, uint8_t out_digest[32]) {
    TkSha256Ctx ctx;
    if (!out_digest) return;
    tk_sha256_init(&ctx);
    tk_sha256_update(&ctx, data, len);
    tk_sha256_final(&ctx, out_digest);
}

void tk_ws_sha256_hex(const uint8_t digest[32], char out_hex[65]) {
    static const char k_hex[] = "0123456789abcdef";
    size_t i;
    if (!digest || !out_hex) return;
    for (i = 0u; i < 32u; ++i) {
        out_hex[i * 2u]      = k_hex[(digest[i] >> 4) & 0xFu];
        out_hex[i * 2u + 1u] = k_hex[digest[i] & 0xFu];
    }
    out_hex[64] = '\0';
}

/* ============================================================================
 * 2. Verified 3-Routine / 12-Branch Cull Specification & Runtime Preflight
 *    (Verified directly from USA Full Uncensored 1998-10-13 GAME.EXE)
 * ============================================================================ */

/* Expected instruction words for g_screen_width (0x8009F7A8) load & shift:
 *   +0x1C: 3C02800A  lui  v0, 0x800A
 *   +0x20: 8C42F7A8  lw   v0, -2136(v0)   ; 0x800A0000 - 0x0858 = 0x8009F7A8
 *   +0x30: 000263C0  sll  t4, v0, 0x0F
 */
#define TK_INSN_LUI_V0_800A     0x3C02800Au
#define TK_INSN_LW_V0_F7A8_V0   0x8C42F7A8u
#define TK_INSN_SLL_T4_V0_0F    0x000263C0u

static const TkWsCullRoutineSpec k_cull_routines[TK_WS_CULL_ROUTINE_COUNT] = {
    {
        /* Routine 0: POLY_G3 (lui s0, 0x0600, caller 0x80079104, 804 bytes) */
        .entry = TK_WS_RENDER_POLY_G3_ADDR,
        .span_bytes = TK_WS_RENDER_SPAN_BYTES,
        .width_addr = TK_WS_SCREEN_WIDTH_ADDR,
        .expected_span_sha256 = {
            0xA9u, 0xA1u, 0x6Fu, 0x16u, 0x6Eu, 0xC9u, 0x9Du, 0xB6u,
            0x8Bu, 0x56u, 0x46u, 0x4Fu, 0x42u, 0x92u, 0x16u, 0xC9u,
            0x20u, 0xFEu, 0xBBu, 0xAEu, 0xB2u, 0xDBu, 0x31u, 0x7Eu,
            0x20u, 0xC0u, 0xB1u, 0x42u, 0xFDu, 0x86u, 0x9Bu, 0x49u
        },
        .prim_name = "POLY_G3",
        .branches = {
            {
                .pc = 0x80076A60u, .taken_target = 0x80076B34u,
                .expected_branch_word = 0x10400034u, /* beq v0, zero, +0xD4 */
                .expected_delay_word  = 0x00041400u, /* sll v0, a0, 0x10 */
                .expected_sha256 = {
                    0x04u, 0xF7u, 0xE7u, 0xD2u, 0x3Fu, 0xEAu, 0xD6u, 0x1Eu,
                    0xCBu, 0xD7u, 0x47u, 0x5Eu, 0xD7u, 0xBEu, 0x16u, 0xF2u,
                    0x2Fu, 0xFEu, 0x06u, 0x5Du, 0x1Au, 0x1Fu, 0x2Bu, 0xB0u,
                    0x74u, 0xA8u, 0xE4u, 0xE9u, 0xC8u, 0xB4u, 0x59u, 0xFBu
                },
                .role = "loop_left_x"
            },
            {
                .pc = 0x80076A8Cu, .taken_target = 0x80076B34u,
                .expected_branch_word = 0x10400029u, /* beq v0, zero, +0xA8 */
                .expected_delay_word  = 0x01E4102Au, /* slt v0, t7, a0 */
                .expected_sha256 = {
                    0xDDu, 0xEBu, 0xB2u, 0x90u, 0xEFu, 0x19u, 0xBAu, 0xE5u,
                    0x86u, 0xB8u, 0x6Fu, 0x0Du, 0x4Eu, 0xAAu, 0x1Au, 0xB9u,
                    0xDBu, 0x91u, 0x2Eu, 0x4Au, 0x5Cu, 0x2Fu, 0x75u, 0x18u,
                    0xAFu, 0x4Cu, 0xA3u, 0xC4u, 0x1Du, 0x1Bu, 0xADu, 0xA7u
                },
                .role = "loop_right_x"
            },
            {
                .pc = 0x80076B94u, .taken_target = 0x80076C68u,
                .expected_branch_word = 0x14400034u, /* bne v0, zero, +0xD4 */
                .expected_delay_word  = 0x00000000u, /* nop */
                .expected_sha256 = {
                    0x99u, 0xC0u, 0x11u, 0x79u, 0x87u, 0x3Au, 0x3Au, 0x93u,
                    0x34u, 0x80u, 0x6Bu, 0x8Du, 0x0Cu, 0xDBu, 0x68u, 0xC5u,
                    0x3Bu, 0xA8u, 0xDEu, 0x1Au, 0xCDu, 0xFBu, 0x98u, 0xCEu,
                    0xBAu, 0x05u, 0x63u, 0x16u, 0x60u, 0x8Cu, 0x17u, 0x78u
                },
                .role = "tail_left_x"
            },
            {
                .pc = 0x80076BBCu, .taken_target = 0x80076C68u,
                .expected_branch_word = 0x1440002Au, /* bne v0, zero, +0xAC */
                .expected_delay_word  = 0x00000000u, /* nop */
                .expected_sha256 = {
                    0xF4u, 0x3Au, 0xB7u, 0x83u, 0xDFu, 0x02u, 0x07u, 0x7Cu,
                    0xBEu, 0xECu, 0xF0u, 0x11u, 0xF4u, 0xF6u, 0x43u, 0xA0u,
                    0xA2u, 0x29u, 0x1Au, 0x4Fu, 0x57u, 0x08u, 0x88u, 0xDBu,
                    0x95u, 0x9Au, 0x94u, 0x8Du, 0xAFu, 0xD9u, 0x5Cu, 0x80u
                },
                .role = "tail_right_x"
            }
        }
    },
    {
        /* Routine 1: POLY_FT3 (lui s0, 0x0700, caller 0x8007911C, 804 bytes) */
        .entry = TK_WS_RENDER_POLY_FT3_ADDR,
        .span_bytes = TK_WS_RENDER_SPAN_BYTES,
        .width_addr = TK_WS_SCREEN_WIDTH_ADDR,
        .expected_span_sha256 = {
            0xD4u, 0xAEu, 0x8Fu, 0xA1u, 0xDCu, 0xD7u, 0x63u, 0x44u,
            0x4Cu, 0xDEu, 0x39u, 0xEBu, 0x68u, 0x5Bu, 0x5Eu, 0x95u,
            0x99u, 0x22u, 0x16u, 0xF7u, 0x19u, 0xA0u, 0x34u, 0xE8u,
            0x23u, 0x0Bu, 0x84u, 0x46u, 0x6Au, 0x90u, 0x62u, 0xE3u
        },
        .prim_name = "POLY_FT3",
        .branches = {
            {
                .pc = 0x80076D84u, .taken_target = 0x80076E58u,
                .expected_branch_word = 0x10400034u,
                .expected_delay_word  = 0x00041400u,
                .expected_sha256 = {
                    0x04u, 0xF7u, 0xE7u, 0xD2u, 0x3Fu, 0xEAu, 0xD6u, 0x1Eu,
                    0xCBu, 0xD7u, 0x47u, 0x5Eu, 0xD7u, 0xBEu, 0x16u, 0xF2u,
                    0x2Fu, 0xFEu, 0x06u, 0x5Du, 0x1Au, 0x1Fu, 0x2Bu, 0xB0u,
                    0x74u, 0xA8u, 0xE4u, 0xE9u, 0xC8u, 0xB4u, 0x59u, 0xFBu
                },
                .role = "loop_left_x"
            },
            {
                .pc = 0x80076DB0u, .taken_target = 0x80076E58u,
                .expected_branch_word = 0x10400029u,
                .expected_delay_word  = 0x01E4102Au,
                .expected_sha256 = {
                    0xDDu, 0xEBu, 0xB2u, 0x90u, 0xEFu, 0x19u, 0xBAu, 0xE5u,
                    0x86u, 0xB8u, 0x6Fu, 0x0Du, 0x4Eu, 0xAAu, 0x1Au, 0xB9u,
                    0xDBu, 0x91u, 0x2Eu, 0x4Au, 0x5Cu, 0x2Fu, 0x75u, 0x18u,
                    0xAFu, 0x4Cu, 0xA3u, 0xC4u, 0x1Du, 0x1Bu, 0xADu, 0xA7u
                },
                .role = "loop_right_x"
            },
            {
                .pc = 0x80076EB8u, .taken_target = 0x80076F8Cu,
                .expected_branch_word = 0x14400034u,
                .expected_delay_word  = 0x00000000u,
                .expected_sha256 = {
                    0x99u, 0xC0u, 0x11u, 0x79u, 0x87u, 0x3Au, 0x3Au, 0x93u,
                    0x34u, 0x80u, 0x6Bu, 0x8Du, 0x0Cu, 0xDBu, 0x68u, 0xC5u,
                    0x3Bu, 0xA8u, 0xDEu, 0x1Au, 0xCDu, 0xFBu, 0x98u, 0xCEu,
                    0xBAu, 0x05u, 0x63u, 0x16u, 0x60u, 0x8Cu, 0x17u, 0x78u
                },
                .role = "tail_left_x"
            },
            {
                .pc = 0x80076EE0u, .taken_target = 0x80076F8Cu,
                .expected_branch_word = 0x1440002Au,
                .expected_delay_word  = 0x00000000u,
                .expected_sha256 = {
                    0xF4u, 0x3Au, 0xB7u, 0x83u, 0xDFu, 0x02u, 0x07u, 0x7Cu,
                    0xBEu, 0xECu, 0xF0u, 0x11u, 0xF4u, 0xF6u, 0x43u, 0xA0u,
                    0xA2u, 0x29u, 0x1Au, 0x4Fu, 0x57u, 0x08u, 0x88u, 0xDBu,
                    0x95u, 0x9Au, 0x94u, 0x8Du, 0xAFu, 0xD9u, 0x5Cu, 0x80u
                },
                .role = "tail_right_x"
            }
        }
    },
    {
        /* Routine 2: POLY_GT3 (lui s0, 0x0900, caller 0x80079134, 804 bytes) */
        .entry = TK_WS_RENDER_POLY_GT3_ADDR,
        .span_bytes = TK_WS_RENDER_SPAN_BYTES,
        .width_addr = TK_WS_SCREEN_WIDTH_ADDR,
        .expected_span_sha256 = {
            0x51u, 0xD2u, 0xEFu, 0xE0u, 0x7Bu, 0x95u, 0x66u, 0x02u,
            0x7Au, 0x09u, 0x9Bu, 0x86u, 0xEBu, 0xC0u, 0x6Fu, 0x0Bu,
            0x83u, 0xD7u, 0x15u, 0x36u, 0xAFu, 0xD8u, 0x82u, 0x9Cu,
            0xA9u, 0xD4u, 0xC0u, 0x5Bu, 0x74u, 0x1Eu, 0x16u, 0xAFu
        },
        .prim_name = "POLY_GT3",
        .branches = {
            {
                .pc = 0x800785ACu, .taken_target = 0x80078680u,
                .expected_branch_word = 0x10400034u,
                .expected_delay_word  = 0x00041400u,
                .expected_sha256 = {
                    0x04u, 0xF7u, 0xE7u, 0xD2u, 0x3Fu, 0xEAu, 0xD6u, 0x1Eu,
                    0xCBu, 0xD7u, 0x47u, 0x5Eu, 0xD7u, 0xBEu, 0x16u, 0xF2u,
                    0x2Fu, 0xFEu, 0x06u, 0x5Du, 0x1Au, 0x1Fu, 0x2Bu, 0xB0u,
                    0x74u, 0xA8u, 0xE4u, 0xE9u, 0xC8u, 0xB4u, 0x59u, 0xFBu
                },
                .role = "loop_left_x"
            },
            {
                .pc = 0x800785D8u, .taken_target = 0x80078680u,
                .expected_branch_word = 0x10400029u,
                .expected_delay_word  = 0x01E4102Au,
                .expected_sha256 = {
                    0xDDu, 0xEBu, 0xB2u, 0x90u, 0xEFu, 0x19u, 0xBAu, 0xE5u,
                    0x86u, 0xB8u, 0x6Fu, 0x0Du, 0x4Eu, 0xAAu, 0x1Au, 0xB9u,
                    0xDBu, 0x91u, 0x2Eu, 0x4Au, 0x5Cu, 0x2Fu, 0x75u, 0x18u,
                    0xAFu, 0x4Cu, 0xA3u, 0xC4u, 0x1Du, 0x1Bu, 0xADu, 0xA7u
                },
                .role = "loop_right_x"
            },
            {
                .pc = 0x800786E0u, .taken_target = 0x800787B4u,
                .expected_branch_word = 0x14400034u,
                .expected_delay_word  = 0x00000000u,
                .expected_sha256 = {
                    0x99u, 0xC0u, 0x11u, 0x79u, 0x87u, 0x3Au, 0x3Au, 0x93u,
                    0x34u, 0x80u, 0x6Bu, 0x8Du, 0x0Cu, 0xDBu, 0x68u, 0xC5u,
                    0x3Bu, 0xA8u, 0xDEu, 0x1Au, 0xCDu, 0xFBu, 0x98u, 0xCEu,
                    0xBAu, 0x05u, 0x63u, 0x16u, 0x60u, 0x8Cu, 0x17u, 0x78u
                },
                .role = "tail_left_x"
            },
            {
                .pc = 0x80078708u, .taken_target = 0x800787B4u,
                .expected_branch_word = 0x1440002Au,
                .expected_delay_word  = 0x00000000u,
                .expected_sha256 = {
                    0xF4u, 0x3Au, 0xB7u, 0x83u, 0xDFu, 0x02u, 0x07u, 0x7Cu,
                    0xBEu, 0xECu, 0xF0u, 0x11u, 0xF4u, 0xF6u, 0x43u, 0xA0u,
                    0xA2u, 0x29u, 0x1Au, 0x4Fu, 0x57u, 0x08u, 0x88u, 0xDBu,
                    0x95u, 0x9Au, 0x94u, 0x8Du, 0xAFu, 0xD9u, 0x5Cu, 0x80u
                },
                .role = "tail_right_x"
            }
        }
    }
};

const TkWsCullRoutineSpec *tk_ws_cull_routine_specs(size_t *out_count) {
    if (out_count) *out_count = TK_WS_CULL_ROUTINE_COUNT;
    return k_cull_routines;
}

static bool tk_ranges_overlap(uint32_t a_lo, uint32_t a_hi,
                              uint32_t b_lo, uint32_t b_hi) {
    return a_lo < b_hi && b_lo < a_hi;
}

bool tk_ws_preflight_check_overlap(char *err_buf, size_t err_cap) {
    const uint32_t main_lo = TK_WS_MAIN_LOAD_ADDR & 0x1FFFFFFFu;
    const uint32_t main_hi = TK_WS_MAIN_END_ADDR & 0x1FFFFFFFu;
    const uint32_t boot_lo = TK_WS_BOOT_LOAD_ADDR & 0x1FFFFFFFu;
    const uint32_t boot_hi = TK_WS_BOOT_END_ADDR & 0x1FFFFFFFu;
    const uint32_t ovl_lo  = TK_WS_OVERLAY_BASE_ADDR & 0x1FFFFFFFu;
    const uint32_t ovl_hi  = TK_WS_OVERLAY_RESERVE_END_ADDR & 0x1FFFFFFFu;
    size_t i, j;

    if (tk_ranges_overlap(main_lo, main_hi, boot_lo, boot_hi) ||
        tk_ranges_overlap(main_lo, main_hi, ovl_lo, ovl_hi) ||
        tk_ranges_overlap(boot_lo, boot_hi, ovl_lo, ovl_hi)) {
        if (err_buf && err_cap > 0u) {
            (void)snprintf(err_buf, err_cap,
                           "Memory map regions GAME.EXE / SLUS_007.52 / 0x800EEC90 overlap");
        }
        return false;
    }

    for (i = 0u; i < TK_WS_CULL_ROUTINE_COUNT; ++i) {
        const TkWsCullRoutineSpec *r = &k_cull_routines[i];
        uint32_t r_lo = r->entry & 0x1FFFFFFFu;
        uint32_t r_hi = r_lo + r->span_bytes;

        if ((r_lo & 3u) != 0u || r_lo < main_lo || r_hi > main_hi) {
            if (err_buf && err_cap > 0u) {
                (void)snprintf(err_buf, err_cap,
                               "Renderer 0x%08X..0x%08X outside GAME.EXE bounds",
                               r->entry, r->entry + r->span_bytes);
            }
            return false;
        }
        if (tk_ranges_overlap(r_lo, r_hi, boot_lo, boot_hi) ||
            tk_ranges_overlap(r_lo, r_hi, ovl_lo, ovl_hi)) {
            if (err_buf && err_cap > 0u) {
                (void)snprintf(err_buf, err_cap,
                               "Renderer 0x%08X overlaps SLUS_007.52 or 0x800EEC90 overlay",
                               r->entry);
            }
            return false;
        }

        for (j = 0u; j < TK_WS_CULL_BRANCHES_PER_ROUTINE; ++j) {
            const TkWsCullBranchSpec *b = &r->branches[j];
            uint32_t b_lo = b->pc & 0x1FFFFFFFu;
            uint32_t b_hi = b_lo + 8u;
            if ((b_lo & 3u) != 0u || b_lo < r_lo || b_hi > r_hi) {
                if (err_buf && err_cap > 0u) {
                    (void)snprintf(err_buf, err_cap,
                                   "Branch 0x%08X outside renderer 0x%08X span",
                                   b->pc, r->entry);
                }
                return false;
            }
            if (tk_ranges_overlap(b_lo, b_hi, boot_lo, boot_hi) ||
                tk_ranges_overlap(b_lo, b_hi, ovl_lo, ovl_hi)) {
                if (err_buf && err_cap > 0u) {
                    (void)snprintf(err_buf, err_cap,
                                   "Branch 0x%08X overlaps SLUS_007.52 or 0x800EEC90 overlay",
                                   b->pc);
                }
                return false;
            }
        }
    }

    return true;
}

static bool tk_is_valid_screen_width(uint32_t w) {
    /* 0 = before SetVideoMode runs; standard PS1 horizontal modes otherwise. */
    return w == 0u || w == 256u || w == 320u || w == 368u || w == 512u || w == 640u;
}

bool tk_ws_preflight_verify_cull_sites(const uint8_t *ps1_ram,
                                       size_t ram_size,
                                       bool check_live_width_value,
                                       TkWsPreflightReport *out_report) {
    TkWsPreflightReport rep;
    size_t i, j;

    memset(&rep, 0, sizeof(rep));

    if (!ps1_ram || ram_size < TK_PS1_RAM_SIZE) {
        rep.status = (!ps1_ram) ? TK_WS_PREFLIGHT_ERR_INVALID_ARGS : TK_WS_PREFLIGHT_ERR_OOB;
        (void)snprintf(rep.message, sizeof(rep.message),
                       "Invalid PS1 RAM buffer (ptr=%s, size=%zu, need >= %u)",
                       ps1_ram ? "non-null" : "NULL", ram_size, TK_PS1_RAM_SIZE);
        if (out_report) *out_report = rep;
        return false;
    }

    if (!tk_ws_preflight_check_overlap(rep.message, sizeof(rep.message))) {
        rep.status = TK_WS_PREFLIGHT_ERR_ADDRESS_OVERLAP;
        if (out_report) *out_report = rep;
        return false;
    }
    rep.overlap_clean = true;
    rep.screen_width_load_ok = true;

    for (i = 0u; i < TK_WS_CULL_ROUTINE_COUNT; ++i) {
        const TkWsCullRoutineSpec *r = &k_cull_routines[i];
        uint32_t r_phys = r->entry & 0x1FFFFFFFu;
        uint8_t actual_span_digest[32];
        uint32_t w_lui, w_lw, w_sll;

        if ((size_t)r_phys + (size_t)r->span_bytes > ram_size) {
            rep.status = TK_WS_PREFLIGHT_ERR_OOB;
            rep.failing_routine_addr = r->entry;
            (void)snprintf(rep.message, sizeof(rep.message),
                           "Renderer 0x%08X exceeds RAM bounds", r->entry);
            if (out_report) *out_report = rep;
            return false;
        }

        /* 1. Verify all 4 (branch, delay_slot) pairs FIRST for precise diagnostics. */
        for (j = 0u; j < TK_WS_CULL_BRANCHES_PER_ROUTINE; ++j) {
            const TkWsCullBranchSpec *b = &r->branches[j];
            uint32_t b_phys = b->pc & 0x1FFFFFFFu;
            uint8_t actual_br_digest[32];
            uint32_t w0 = tk_read_le32(ps1_ram + b_phys);
            uint32_t w1 = tk_read_le32(ps1_ram + b_phys + 4u);
            uint32_t op = w0 >> 26;
            int32_t rel = (int32_t)(int16_t)(w0 & 0xFFFFu);
            uint32_t decoded_target = b->pc + 4u + (uint32_t)(rel << 2);

            tk_ws_sha256(ps1_ram + b_phys, 8u, actual_br_digest);
            if (memcmp(actual_br_digest, b->expected_sha256, 32u) != 0) {
                char exp_hex[65], act_hex[65];
                tk_ws_sha256_hex(b->expected_sha256, exp_hex);
                tk_ws_sha256_hex(actual_br_digest, act_hex);
                rep.status = TK_WS_PREFLIGHT_ERR_BRANCH_HASH_MISMATCH;
                rep.failing_routine_addr = r->entry;
                rep.failing_branch_pc = b->pc;
                memcpy(rep.expected_sha256, b->expected_sha256, 32u);
                memcpy(rep.actual_sha256, actual_br_digest, 32u);
                (void)snprintf(rep.message, sizeof(rep.message),
                               "Branch 0x%08X (%s %s) SHA-256 mismatch: expected %.16s.. got %.16s..",
                               b->pc, r->prim_name, b->role, exp_hex, act_hex);
                if (out_report) *out_report = rep;
                return false;
            }

            /* Confirm exact conditional branch opcode (beq=0x04 / bne=0x05) & words. */
            if ((op != 0x04u && op != 0x05u) ||
                w0 != b->expected_branch_word || w1 != b->expected_delay_word) {
                rep.status = TK_WS_PREFLIGHT_ERR_BRANCH_OPCODE_INVALID;
                rep.failing_routine_addr = r->entry;
                rep.failing_branch_pc = b->pc;
                (void)snprintf(rep.message, sizeof(rep.message),
                               "Branch 0x%08X invalid opcode/words (w0=0x%08X w1=0x%08X)",
                               b->pc, w0, w1);
                if (out_report) *out_report = rep;
                return false;
            }

            if (decoded_target != b->taken_target) {
                rep.status = TK_WS_PREFLIGHT_ERR_BRANCH_TARGET_MISMATCH;
                rep.failing_routine_addr = r->entry;
                rep.failing_branch_pc = b->pc;
                (void)snprintf(rep.message, sizeof(rep.message),
                               "Branch 0x%08X target mismatch: expected 0x%08X decoded 0x%08X",
                               b->pc, b->taken_target, decoded_target);
                if (out_report) *out_report = rep;
                return false;
            }

            rep.branches_verified++;
        }

        /* 2. Verify g_screen_width (0x8009F7A8) load + shift instructions at +0x1C/+0x20/+0x30. */
        w_lui = tk_read_le32(ps1_ram + r_phys + 0x1Cu);
        w_lw  = tk_read_le32(ps1_ram + r_phys + 0x20u);
        w_sll = tk_read_le32(ps1_ram + r_phys + 0x30u);
        if (w_lui != TK_INSN_LUI_V0_800A ||
            w_lw  != TK_INSN_LW_V0_F7A8_V0 ||
            w_sll != TK_INSN_SLL_T4_V0_0F) {
            rep.status = TK_WS_PREFLIGHT_ERR_WIDTH_LOAD_MISMATCH;
            rep.screen_width_load_ok = false;
            rep.failing_routine_addr = r->entry;
            (void)snprintf(rep.message, sizeof(rep.message),
                           "Renderer 0x%08X g_screen_width (0x8009F7A8) load mismatch "
                           "(0x%08X, 0x%08X, 0x%08X)",
                           r->entry, w_lui, w_lw, w_sll);
            if (out_report) *out_report = rep;
            return false;
        }

        /* 3. Verify complete 804-byte renderer SHA-256 against Full Uncensored GAME.EXE. */
        tk_ws_sha256(ps1_ram + r_phys, r->span_bytes, actual_span_digest);
        if (memcmp(actual_span_digest, r->expected_span_sha256, 32u) != 0) {
            char exp_hex[65], act_hex[65];
            tk_ws_sha256_hex(r->expected_span_sha256, exp_hex);
            tk_ws_sha256_hex(actual_span_digest, act_hex);
            rep.status = TK_WS_PREFLIGHT_ERR_ROUTINE_HASH_MISMATCH;
            rep.failing_routine_addr = r->entry;
            memcpy(rep.expected_sha256, r->expected_span_sha256, 32u);
            memcpy(rep.actual_sha256, actual_span_digest, 32u);
            (void)snprintf(rep.message, sizeof(rep.message),
                           "Renderer 0x%08X (%s) 804B SHA-256 mismatch: expected %.16s.. got %.16s..",
                           r->entry, r->prim_name, exp_hex, act_hex);
            if (out_report) *out_report = rep;
            return false;
        }

        rep.routines_verified++;
    }

    /* 4. Read g_screen_width at 0x8009F7A8 and validate when live check requested. */
    rep.observed_screen_width = tk_read_le32(ps1_ram + (TK_WS_SCREEN_WIDTH_ADDR & 0x1FFFFFFFu));
    rep.screen_width_value_ok = tk_is_valid_screen_width(rep.observed_screen_width);
    if (check_live_width_value && !rep.screen_width_value_ok) {
        rep.status = TK_WS_PREFLIGHT_ERR_WIDTH_VALUE_INVALID;
        (void)snprintf(rep.message, sizeof(rep.message),
                       "g_screen_width @ 0x%08X holds invalid value %u (0x%08X)",
                       TK_WS_SCREEN_WIDTH_ADDR,
                       rep.observed_screen_width,
                       rep.observed_screen_width);
        if (out_report) *out_report = rep;
        return false;
    }

    rep.status = TK_WS_PREFLIGHT_OK;
    rep.passed = true;
    (void)snprintf(rep.message, sizeof(rep.message),
                   "Preflight OK: %u/3 routines, %u/12 branches verified, g_screen_width=%u, 0 overlaps",
                   rep.routines_verified, rep.branches_verified, rep.observed_screen_width);
    if (out_report) *out_report = rep;
    return true;
}

bool tk_ws_preflight_verify_psx_exe_buffer(const uint8_t *exe_bytes,
                                           size_t exe_size,
                                           TkWsPreflightReport *out_report) {
    TkWsPreflightReport rep;
    uint32_t entry_pc, load_addr, text_size;
    uint8_t *ram;
    bool ok;

    memset(&rep, 0, sizeof(rep));

    if (!exe_bytes || exe_size < 0x800u) {
        rep.status = TK_WS_PREFLIGHT_ERR_EXE_HEADER_INVALID;
        (void)snprintf(rep.message, sizeof(rep.message),
                       "PS-X EXE buffer missing or smaller than 2048-byte header");
        if (out_report) *out_report = rep;
        return false;
    }

    if (memcmp(exe_bytes, "PS-X EXE", 8u) != 0) {
        rep.status = TK_WS_PREFLIGHT_ERR_EXE_HEADER_INVALID;
        (void)snprintf(rep.message, sizeof(rep.message),
                       "Invalid PS-X EXE magic");
        if (out_report) *out_report = rep;
        return false;
    }

    entry_pc  = tk_read_le32(exe_bytes + 0x10u);
    load_addr = tk_read_le32(exe_bytes + 0x18u);
    text_size = tk_read_le32(exe_bytes + 0x1Cu);

    if (entry_pc != TK_WS_MAIN_ENTRY_PC ||
        load_addr != TK_WS_MAIN_LOAD_ADDR ||
        text_size != TK_WS_MAIN_PAYLOAD_SIZE ||
        exe_size < 0x800u + (size_t)text_size) {
        rep.status = TK_WS_PREFLIGHT_ERR_EXE_HEADER_INVALID;
        (void)snprintf(rep.message, sizeof(rep.message),
                       "GAME.EXE header mismatch (pc=0x%08X load=0x%08X size=0x%08X file=%zu)",
                       entry_pc, load_addr, text_size, exe_size);
        if (out_report) *out_report = rep;
        return false;
    }

    ram = (uint8_t *)calloc(1u, TK_PS1_RAM_SIZE);
    if (!ram) {
        rep.status = TK_WS_PREFLIGHT_ERR_INVALID_ARGS;
        (void)snprintf(rep.message, sizeof(rep.message), "Out of memory allocating 2 MiB RAM");
        if (out_report) *out_report = rep;
        return false;
    }

    memcpy(ram + (load_addr & 0x1FFFFFFFu), exe_bytes + 0x800u, text_size);
    ok = tk_ws_preflight_verify_cull_sites(ram, TK_PS1_RAM_SIZE, false, out_report);
    free(ram);
    return ok;
}

/* ============================================================================
 * 3. Read-Only OT Prepass & Mode-2 GPU Tag Planner (2D Menus, HUD, Transitions)
 * ============================================================================ */

typedef struct TkOtPlanState {
    const uint8_t *ram;
    size_t ram_size;
    const TkSceneClassification *scene;
    const TkWsViewport *vp;
    bool emit_tags;
    int32_t hud_shift_native;
    int32_t initial_off_x;
    int32_t initial_off_y;
    bool seen_e5;
    int32_t cur_off_x;
    int32_t cur_off_y;
    TkWsTagAction *actions;
    size_t max_actions;
    size_t action_count;
    TkWsOtPassSummary *summary;
} TkOtPlanState;

typedef struct TkOtObserveState {
    int32_t initial_off_x;
    int32_t initial_off_y;
    bool seen_e5;
    int32_t cur_off_x;
    int32_t cur_off_y;
    int32_t ref_w;
    int32_t ref_h;
    int32_t fire_disp_w;
    int32_t fire_disp_h;
    TkWsOtPassSummary *summary;
    TkWsSlusFireSnapshot *fire_snap;
} TkOtObserveState;

static bool tk_is_wide_fade_strip_cmd(const TkGp0Prim *p) {
    if (!p || p->opcode != 0x2Cu || p->word_count != 9u) return false;
    /* 15-bit direct-color texture page (depth == 2) & greyscale modulation <= 128 */
    if (((p->words[4] >> 23) & 3u) != 2u) return false;
    uint32_t c = p->words[0] & 0x00FFFFFFu;
    uint32_t ch = c & 0xFFu;
    if (c != ch * 0x010101u || ch > 128u) return false;
    return true;
}

static bool tk_is_single_texel_quad(const TkGp0Prim *p) {
    if (!p || (p->opcode & 0xFCu) != 0x2Cu || p->word_count < 9u) return false;
    uint32_t uv0 = p->words[2] & 0xFFFFu;
    uint32_t uv1 = p->words[4] & 0xFFFFu;
    uint32_t uv2 = p->words[6] & 0xFFFFu;
    uint32_t uv3 = p->words[8] & 0xFFFFu;
    return uv0 == uv1 && uv0 == uv2 && uv0 == uv3;
}

static bool tk_is_axis_aligned_quad(const TkGp0Prim *p) {
    if (!p || !p->is_quad || !p->is_poly) return false;
    uint32_t stride = 1u + (uint32_t)p->is_gouraud + (uint32_t)p->is_textured;
    if (1u + 3u * stride >= (uint32_t)p->word_count) return false;
    int16_t x0 = (int16_t)(p->words[1u + 0u * stride] & 0xFFFFu);
    int16_t y0 = (int16_t)(p->words[1u + 0u * stride] >> 16);
    int16_t x1 = (int16_t)(p->words[1u + 1u * stride] & 0xFFFFu);
    int16_t y1 = (int16_t)(p->words[1u + 1u * stride] >> 16);
    int16_t x2 = (int16_t)(p->words[1u + 2u * stride] & 0xFFFFu);
    int16_t y2 = (int16_t)(p->words[1u + 2u * stride] >> 16);
    int16_t x3 = (int16_t)(p->words[1u + 3u * stride] & 0xFFFFu);
    int16_t y3 = (int16_t)(p->words[1u + 3u * stride] >> 16);
    return (x0 == x2 && x1 == x3 && y0 == y1 && y2 == y3) ||
           (x0 == x1 && x2 == x3 && y0 == y2 && y1 == y3);
}

static bool tk_is_gte_recent_quad(const TkGp0Prim *p) {
#ifdef TK_WIDESCREEN_PLUGIN_STANDALONE
    (void)p;
    return false;
#else
    if (!p || !p->is_quad || !p->is_poly) return false;
    uint32_t stride = 1u + (uint32_t)p->is_gouraud + (uint32_t)p->is_textured;
    if (1u + 3u * stride >= (uint32_t)p->word_count) return false;
    for (uint32_t v = 0u; v < 4u; ++v) {
        uint32_t w = p->words[1u + v * stride];
        int32_t vx = (int32_t)(int16_t)(w & 0xFFFFu);
        int32_t vy = (int32_t)(int16_t)(w >> 16);
        if (!psx_mod_gte_sxy_recent(vx, vy))
            return false;
    }
    return true;
#endif
}

static void tk_normalize_prim_coords(const TkGp0Prim *raw_prim,
                                     int32_t off_x,
                                     int32_t off_y,
                                     int32_t ref_w,
                                     int32_t ref_h,
                                     TkGp0Prim *out_norm) {
    int32_t local_ox = off_x;
    int32_t local_oy = off_y % 256;
    if (local_oy < 0) local_oy += 256;

    *out_norm = *raw_prim;
    {
        bool centered_x = (abs(local_ox - ref_w / 2) <= 32) || (raw_prim->min_x < -16);
        bool centered_y = (abs(local_oy - ref_h / 2) <= 32) || (raw_prim->min_y < -16);

        if (centered_x) {
            int32_t sx = (abs(local_ox - ref_w / 2) <= 32) ? local_ox : (ref_w / 2);
            out_norm->x += sx; out_norm->min_x += sx; out_norm->max_x += sx;
        }
        if (centered_y) {
            int32_t sy = (abs(local_oy - ref_h / 2) <= 32) ? local_oy : (ref_h / 2);
            out_norm->y += sy; out_norm->min_y += sy; out_norm->max_y += sy;
        }
    }
}

static void tk_ot_observe_slus_fire_prim(const TkGp0Prim *raw_prim,
                                         int32_t off_x,
                                         int32_t off_y,
                                         int32_t disp_w,
                                         int32_t disp_h,
                                         TkWsSlusFireSnapshot *snap) {
    if (!raw_prim || !snap || disp_w <= 0 || disp_h <= 0)
        return;

    /* Track OT[0] GP0(0xE3) SetDrawAreaTopLeft wipe clip line (0, g_fire_wipe_y). */
    if (raw_prim->opcode == 0xE3u) {
        uint32_t param = raw_prim->words[0] & 0x00FFFFFFu;
        int32_t top_x = (int32_t)(param & 0x3FFu);
        int32_t top_y = (int32_t)((param >> 10) & 0x3FFu);
        if (top_x == 0 && top_y > 0 && top_y < disp_h) {
            snap->has_wipe_clip = true;
            snap->wipe_clip_y = top_y;
        }
        return;
    }

    /* Detect SLUS_007.52 GP0(0x2E) POLY_FT4+semi fire strips using CLUT 0x7830
     * (VRAM 768, 480) and 8bpp additive tpages (tpage_x in [12..15], y=0, abr=1, depth=1). */
    if (raw_prim->opcode != 0x2Eu || raw_prim->word_count != 9u)
        return;

    {
        uint32_t clut    = (raw_prim->words[2] >> 16) & 0xFFFFu;
        uint32_t tpage   = (raw_prim->words[4] >> 16) & 0xFFFFu;
        uint32_t tpage_x = tpage & 0xFu;
        uint32_t tpage_y = (tpage >> 4) & 1u;
        uint32_t abr     = (tpage >> 5) & 3u;
        uint32_t depth   = (tpage >> 7) & 3u;
        int32_t vx[4], vy[4];
        uint32_t u[4], v[4];
        int32_t min_x, max_x, min_y, max_y, w, h;
        uint32_t i, col, min_v, row, frame_idx, u_seam;
        int v_flip, h_flip;
        bool is_left;
        TkWsSlusFireLayer *dst;

        if (clut != TK_WS_BOOT_FIRE_CLUT_WORD)
            return;
        if (tpage_x < 12u || tpage_x > 15u || tpage_y != 0u || abr != 1u || depth != 1u)
            return;

        for (i = 0u; i < 4u; ++i) {
            uint32_t xy = raw_prim->words[1u + i * 2u];
            uint32_t uv = raw_prim->words[2u + i * 2u];
            vx[i] = (int32_t)(int16_t)(xy & 0xFFFFu) + off_x;
            vy[i] = (int32_t)(int16_t)((xy >> 16) & 0xFFFFu) + off_y;
            u[i]  = uv & 0xFFu;
            v[i]  = (uv >> 8) & 0xFFu;
        }

        if (disp_w == 512 && disp_h == 480)
            psx_title_fire_edges(raw_prim->opcode, clut, tpage, vx, vy);
        min_x = max_x = vx[0];
        min_y = max_y = vy[0];
        for (i = 1u; i < 4u; ++i) {
            if (vx[i] < min_x) min_x = vx[i];
            if (vx[i] > max_x) max_x = vx[i];
            if (vy[i] < min_y) min_y = vy[i];
            if (vy[i] > max_y) max_y = vy[i];
        }

        w = max_x - min_x;
        h = max_y - min_y;
        /* Must be a horizontal fire strip and visibly intersecting [0, disp_h)
         * (CRITICAL: ignore parked post-wipe quads sitting off-screen at y=-120 / -670!). */
        if (w < 128 || h < 16)
            return;
        if (max_y <= 0 || min_y >= disp_h)
            return;

        col = tpage_x - 12u;
        min_v = (v[0] < v[2]) ? v[0] : v[2];
        row = min_v / 44u;
        if (row > 3u) row = 3u;
        frame_idx = row * 4u + col;
        if (frame_idx > 14u) frame_idx = 14u;

        v_flip = (vy[0] <= vy[2])
                     ? ((v[0] > v[2]) ? 1 : 0)
                     : ((v[2] > v[0]) ? 1 : 0);

        is_left = ((min_x + max_x) < disp_w);

        /* Determine h_flip relative to the 4:3 outer seam (LEFT: min_x; RIGHT: max_x). */
        u_seam = is_left ? u[0] : u[1];
        for (i = 0u; i < 4u; ++i) {
            if (is_left && vx[i] == min_x) {
                u_seam = u[i];
                break;
            }
            if (!is_left && vx[i] == max_x) {
                u_seam = u[i];
                break;
            }
        }
        h_flip = (u_seam >= 64u) ? 1 : 0;

        dst = is_left
                  ? (v_flip ? &snap->left_lower : &snap->left_upper)
                  : (v_flip ? &snap->right_lower : &snap->right_upper);

        dst->active    = 1;
        /* Keep exact unclamped normalized Y so rising/exiting flames preserve 1:1 texel scale. */
        dst->y0        = (float)min_y / (float)disp_h;
        dst->y1        = (float)max_y / (float)disp_h;
        dst->frame_idx = (int)frame_idx;
        dst->v_flip    = v_flip;
        dst->h_flip    = h_flip;
        dst->period    = (float)w / (float)disp_w;
        dst->r         = (float)(raw_prim->words[0] & 0xFFu) / 128.0f;
        dst->g         = (float)((raw_prim->words[0] >> 8) & 0xFFu) / 128.0f;
        dst->b         = (float)((raw_prim->words[0] >> 16) & 0xFFu) / 128.0f;

        snap->has_any_fire = true;
        if (v_flip)
            snap->has_lower_fire = true;
    }
}

static bool tk_ot_observe_cb(const TkGp0Prim *raw_prim, void *user) {
    TkOtObserveState *st = (TkOtObserveState *)user;
    TkGp0Prim norm;
    int32_t off_x, off_y;

    if (!st || !raw_prim || (!st->summary && !st->fire_snap)) return false;

    if (raw_prim->opcode == 0xE5u) {
        st->seen_e5 = true;
        st->cur_off_x = raw_prim->draw_offset_x;
        st->cur_off_y = raw_prim->draw_offset_y;
        return true;
    }

    off_x = st->seen_e5 ? st->cur_off_x : st->initial_off_x;
    off_y = st->seen_e5 ? st->cur_off_y : st->initial_off_y;

    if (st->fire_snap) {
        tk_ot_observe_slus_fire_prim(raw_prim, off_x, off_y,
                                     st->fire_disp_w, st->fire_disp_h,
                                     st->fire_snap);
    }

    if (!st->summary)
        return true;

    if (!raw_prim->is_poly && !raw_prim->is_rect && !raw_prim->is_line)
        return true;
    if (raw_prim->opcode == 0x02u)
        return true;

    /* Pass 1 unconditionally counts 3-vertex polygons (0x20..0x37) independent
     * of the prior scene classification, breaking the MAIN_MENU -> FIGHT_3D
     * ot_3d=0 deadlock on frame 1! */
    if (raw_prim->is_poly && !raw_prim->is_quad) {
        st->summary->poly_3d_count++;
        return true;
    }

    if (raw_prim->is_poly && raw_prim->is_quad && !tk_is_axis_aligned_quad(raw_prim)) {
        st->summary->quad_world_count++;
        return true;
    }

    if (st->ref_w <= 0 || st->ref_h <= 0)
        return true;

    tk_normalize_prim_coords(raw_prim, off_x, off_y, st->ref_w, st->ref_h, &norm);

    if (tk_is_wide_fade_strip_cmd(raw_prim) && norm.x <= 4 && norm.h >= st->ref_h - 8) {
        st->summary->has_fullscreen_fade = true;
        return true;
    }
    if (!norm.is_textured && (norm.is_rect || norm.is_quad) &&
        norm.w >= st->ref_w - 4 && norm.h >= st->ref_h - 4 &&
        norm.x <= 2 && norm.y <= 2) {
        st->summary->has_fullscreen_fade = true;
    }
    return true;
}

static bool tk_ws_observe_ot_summary_ex(const uint8_t *ram,
                                        size_t ram_size,
                                        uint32_t ot_head_addr,
                                        int32_t initial_draw_off_x,
                                        int32_t initial_draw_off_y,
                                        uint32_t ref_w,
                                        uint32_t ref_h,
                                        uint32_t fire_disp_w,
                                        uint32_t fire_disp_h,
                                        TkWsOtPassSummary *out_summary,
                                        TkWsSlusFireSnapshot *out_fire_snap) {
    TkOtObserveState st;
    TkOtWalkLimits limits;
    TkOtWalkResult walk;
    TkWsOtPassSummary local_summary;
    TkWsSlusFireSnapshot local_fire;

    memset(&local_summary, 0, sizeof(local_summary));
    memset(&local_fire, 0, sizeof(local_fire));
    local_fire.wipe_clip_y = -1;

    if (!ram || ram_size < 4u) {
        if (out_summary) *out_summary = local_summary;
        if (out_fire_snap) *out_fire_snap = local_fire;
        return false;
    }

    memset(&st, 0, sizeof(st));
    st.initial_off_x = initial_draw_off_x;
    st.initial_off_y = initial_draw_off_y;
    st.cur_off_x = initial_draw_off_x;
    st.cur_off_y = initial_draw_off_y;
    st.ref_w = (ref_w > 0u) ? (int32_t)ref_w : 512;
    st.ref_h = (ref_h > 0u) ? (int32_t)ref_h : 240;
    st.fire_disp_w = (fire_disp_w > 0u) ? (int32_t)fire_disp_w : 512;
    st.fire_disp_h = (fire_disp_h > 0u) ? (int32_t)fire_disp_h : 480;
    st.summary = out_summary ? &local_summary : NULL;
    st.fire_snap = out_fire_snap ? &local_fire : NULL;

    limits.max_nodes    = TK_OT_DEFAULT_MAX_NODES;
    limits.max_packets  = TK_OT_DEFAULT_MAX_PACKETS;
    limits.max_commands = TK_OT_DEFAULT_MAX_COMMANDS;

    walk = tk_ot_walk(ram, ram_size, ot_head_addr, &limits, tk_ot_observe_cb, &st);

    local_summary.stop_reason      = walk.stop_reason;
    local_summary.nodes_visited    = walk.nodes_visited;
    local_summary.packets_visited  = walk.packets_visited;
    local_summary.commands_emitted = walk.commands_emitted;

    if (out_summary) *out_summary = local_summary;
    if (out_fire_snap) *out_fire_snap = local_fire;
    return walk.stop_reason == TK_OT_STOP_TERMINATOR ||
           walk.stop_reason == TK_OT_STOP_EARLY_CALLBACK;
}

bool tk_ws_observe_ot_summary(const uint8_t *ram,
                              size_t ram_size,
                              uint32_t ot_head_addr,
                              int32_t initial_draw_off_x,
                              int32_t initial_draw_off_y,
                              uint32_t ref_w,
                              uint32_t ref_h,
                              TkWsOtPassSummary *out_summary) {
    TkWsOtPassSummary local_summary;
    bool ok = tk_ws_observe_ot_summary_ex(ram, ram_size, ot_head_addr,
                                          initial_draw_off_x, initial_draw_off_y,
                                          ref_w, ref_h, ref_w, ref_h,
                                          &local_summary, NULL);
    if (out_summary) *out_summary = local_summary;
    return ok;
}

bool tk_ws_observe_slus_fire_ot(const uint8_t *ram,
                                size_t ram_size,
                                uint32_t ot_head_addr,
                                int32_t initial_draw_off_x,
                                int32_t initial_draw_off_y,
                                uint32_t disp_w,
                                uint32_t disp_h,
                                TkWsSlusFireSnapshot *out_snap) {
    TkWsSlusFireSnapshot local_fire;
    bool ok = tk_ws_observe_ot_summary_ex(ram, ram_size, ot_head_addr,
                                          initial_draw_off_x, initial_draw_off_y,
                                          disp_w ? disp_w : 512u,
                                          disp_h ? disp_h : 480u,
                                          disp_w ? disp_w : 512u,
                                          disp_h ? disp_h : 480u,
                                          NULL, &local_fire);
    if (out_snap) *out_snap = local_fire;
    return ok;
}

static bool tk_menu_sprite_pair(const uint8_t *page, const uint8_t *sprite,
                                uint32_t tpage, uint32_t uv, uint32_t width) {
    return page[3] == 1 && tk_read_le32(page + 4) == (0xe1000000u | tpage) &&
           sprite[3] == 4 && sprite[7] == 0x64 && tk_read_le16(sprite + 10) == 432 &&
           tk_read_le32(sprite + 12) == (0x78720000u | uv) && /* CLUT (800,481) */
           tk_read_le32(sprite + 16) == ((12u << 16) | width);
}

/* SLUS draws the opaque footer sprites first, then adds the idle flames to
 * every pixel, including the button faces. Move both sprite/page pairs as
 * a unit. The moving wipe uses a different drawing area and must stay last. */
bool tk_ws_order_menu_prompts(uint8_t *ram, size_t ram_size, uint32_t ot_head) {
    /* The stationary title lists contain 32 or 34 nodes including empty OT
     * buckets. Validate the entire chain before changing any DMA links. */
    uint8_t *nodes[64];
    size_t count = 0;
    uint32_t addr = ot_head;
    if (!ram) return false;
    while (addr != TK_OT_TERMINATOR) {
        uint32_t phys;
        if (count == sizeof(nodes) / sizeof(nodes[0]) ||
            !tk_ram_addr_to_phys(addr, ram_size, &phys) || (phys & 3u) ||
            phys + 4u > ram_size) return false;
        uint8_t *tag = ram + phys;
        if (phys + 4u + 4u * tag[3] > ram_size) return false;
        nodes[count++] = tag;
        addr = tk_read_le32(tag) & 0xffffffu;
    }

    size_t footer = 0;
    for (size_t i = 1; i + 3 < count; ++i) {
        /* GENERAL.SPR[16] CONFIRM, [30] CHOOSE, each with its own E1 page. */
        if (tk_menu_sprite_pair(nodes[i], nodes[i + 1], 14, 0xc6a0, 92) &&
            tk_menu_sprite_pair(nodes[i + 2], nodes[i + 3], 15, 0xbca8, 88)) {
            footer = i;
            break;
        }
    }
    if (!footer) return false;
    for (size_t i = footer + 4; i + 2 < count; ++i) {
        if (nodes[i][3] != 2 || tk_read_le32(nodes[i] + 4) != 0xe3000000u ||
            tk_read_le32(nodes[i] + 8) != 0xe4077dffu) continue;
        for (size_t side = 0; side < 2; ++side) {
            const uint8_t *quad = nodes[i + 1 + side];
            const uint32_t x = side ? 0 : 256;
            if (quad[3] != 9 || quad[7] != 0x2e ||
                tk_read_le16(quad + 14) != TK_WS_BOOT_FIRE_CLUT_WORD ||
                (tk_read_le16(quad + 22) & 0x1fc) != 0xac ||
                tk_read_le32(quad + 8) != (244u << 16) + x ||
                tk_read_le32(quad + 16) != (244u << 16) + x + 256 ||
                tk_read_le32(quad + 24) != (464u << 16) + x ||
                tk_read_le32(quad + 32) != (464u << 16) + x + 256)
                return false;
        }
        /* Rotate only the low 24-bit links, preserving all packet lengths,
         * draw commands, modulation and the final framebuffer copy. */
        uint8_t first[3];
        memcpy(first, nodes[footer - 1], 3);
        memcpy(nodes[footer - 1], nodes[footer + 3], 3);
        memcpy(nodes[footer + 3], nodes[i + 2], 3);
        memcpy(nodes[i + 2], first, 3);
        return true;
    }
    return false;
}

static void tk_emit_tag(TkOtPlanState *st,
                        uint32_t cmd_phys,
                        TkWsGpuTagKind kind,
                        int32_t param,
                        TkPrimGroup group,
                        TkHudElemKind elem_kind,
                        int8_t player_slot,
                        double bar_ratio) {
    if (!st || !st->emit_tags || kind == TK_WS_GPU_TAG_NONE || cmd_phys < 4u) return;

    if (st->actions && st->action_count < st->max_actions) {
        TkWsTagAction *act = &st->actions[st->action_count++];
        act->prim_tag_addr = TK_PS1_KSEG0_BASE | (cmd_phys - 4u);
        act->kind = kind;
        act->param = param;
        act->group = group;
        act->elem_kind = elem_kind;
        act->player_slot = player_slot;
        act->bar_ratio = bar_ratio;
    }

    if (st->summary) {
        switch (kind) {
            case TK_WS_GPU_TAG_HUD_ANCHOR:
            case TK_WS_GPU_TAG_HUD_ANCHOR_DELTA:
                if (param < 0) st->summary->hud_left_tagged++;
                else if (param > 0) st->summary->hud_right_tagged++;
                else st->summary->hud_center_tagged++;
                break;
            case TK_WS_GPU_TAG_BACKGROUND:
                st->summary->bg_tagged++;
                break;
            case TK_WS_GPU_TAG_REPEAT_RECT:
                st->summary->repeat_rect_tagged++;
                break;
            case TK_WS_GPU_TAG_WIDE_FADE_STRIP:
                st->summary->fade_strip_tagged++;
                break;
            case TK_WS_GPU_TAG_SCREEN_MASK_QUAD:
                st->summary->screen_mask_tagged++;
                break;
            case TK_WS_GPU_TAG_REVEAL_EDGE_QUAD:
                st->summary->reveal_edge_tagged++;
                break;
            default:
                break;
        }
    }
}

/*
 * Exact GAME.EXE 2D HUD sprite-pool classifier (USA Full Uncensored 1998-10-13).
 *
 * All GAME.EXE combat/practice OT HUD widgets (player names, kill bars, fills,
 * flashes, "3 HIT" combos, "KILL!" badge, round-win pips, bottom-left icon) are
 * allocated from the 530-entry double-buffered POLY_FT4 pool at 0x800C3998
 * (88-byte stride, DB0 @ +0, DB1 @ +40) with live per-slot X anchors in
 * g_panel_x[4] @ 0x800C1F78. Identifying them directly by packet address +
 * pool index lets us:
 *   1. Evenly spread 1P/2P/3P/4P/Team bars across the active HUD safe band
 *      (-S, -S/3, +S/3, +S) honoring Display -> HUD Safe Band & HUD Inset live;
 *   2. Handle both opaque (0x2C) and semi-transparent (0x2E) HUD layers cleanly
 *      without ever misclassifying 3D VFX sprites (blood/smoke/shadow/flash);
 *   3. Keep HUD bars rock-steady (zero jump!) while PAUSE_OVERLAY is open,
 *      while Pause modal boxes and centered callouts remain dead centered.
 */
static bool tk_try_plan_game_hud_sprite(TkOtPlanState *st,
                                        const TkGp0Prim *raw_prim,
                                        const TkGp0Prim *norm) {
    TkSceneId primary;
    uint32_t tag_phys, rel, sub, sprite_id, id_base, pool_idx;
    uint32_t panel_base, combo_base, kill_idx, rw_base, bl_base;
    int32_t px0, px1, px2, px3;
    int32_t delta_x = 0;
    int8_t slot = -1;
    TkPrimGroup grp = TK_PRIM_GROUP_HUD_CENTER;
    TkHudElemKind elem = TK_HUD_ELEM_GENERIC;
    bool matched = false;

    if (!st || !st->ram || st->ram_size < TK_PS1_RAM_SIZE ||
        !st->vp || !st->vp->widescreen_enabled || !st->scene || !raw_prim || !norm) {
        return false;
    }

    primary = st->scene->primary_scene;
    if (primary != TK_SCENE_FIGHT_3D &&
        primary != TK_SCENE_PRACTICE &&
        primary != TK_SCENE_FIGHT_FINISHER &&
        primary != TK_SCENE_ATTRACT_DEMO) {
        return false;
    }

    if (!raw_prim->is_poly || !raw_prim->is_quad || !raw_prim->is_textured ||
        !tk_is_axis_aligned_quad(raw_prim) || raw_prim->cmd_addr < 4u) {
        return false;
    }

    tag_phys = (raw_prim->cmd_addr - 4u) & 0x1FFFFFFFu;
    if (tag_phys < TK_WS_SPRITE_PKT_BASE_PHYS ||
        tag_phys >= TK_WS_SPRITE_PKT_BASE_PHYS +
                    TK_WS_SPRITE_PKT_COUNT * TK_WS_SPRITE_PKT_STRIDE) {
        return false;
    }

    rel = tag_phys - TK_WS_SPRITE_PKT_BASE_PHYS;
    sub = rel % TK_WS_SPRITE_PKT_STRIDE;
    if (sub != 0u && sub != TK_WS_SPRITE_PKT_DB1_OFF) {
        return false;
    }

    sprite_id = rel / TK_WS_SPRITE_PKT_STRIDE;
    id_base = (uint32_t)tk_read_le16(
        st->ram + (TK_WS_SPRITE_ID_BASE_ADDR & 0x1FFFFFFFu));
    if (sprite_id < id_base) {
        return false;
    }
    pool_idx = sprite_id - id_base;

    px0 = (int32_t)tk_read_le32(st->ram + ((TK_WS_HUD_PANEL_X_ADDR +  0u) & 0x1FFFFFFFu));
    px1 = (int32_t)tk_read_le32(st->ram + ((TK_WS_HUD_PANEL_X_ADDR +  4u) & 0x1FFFFFFFu));
    px2 = (int32_t)tk_read_le32(st->ram + ((TK_WS_HUD_PANEL_X_ADDR +  8u) & 0x1FFFFFFFu));
    px3 = (int32_t)tk_read_le32(st->ram + ((TK_WS_HUD_PANEL_X_ADDR + 12u) & 0x1FFFFFFFu));
    const bool panel_x_ready = (px0 != 0 || px1 != 0 || px2 != 0 || px3 != 0);

    /* 1. Top-row Player Panels (16 sprites: panel_base + 0..15, slot = offset & 3). */
    panel_base = tk_read_le32(st->ram + (TK_WS_HUD_PANEL_BASE_ADDR & 0x1FFFFFFFu));
    if (panel_x_ready && panel_base < TK_WS_SPRITE_PKT_COUNT &&
        pool_idx >= panel_base && pool_idx < panel_base + 16u) {
        uint32_t s = (pool_idx - panel_base) & 3u;
        uint32_t kind = (pool_idx - panel_base) >> 2;
        int32_t panel_x = (s == 0u) ? px0 : (s == 1u) ? px1 : (s == 2u) ? px2 : px3;
        if (panel_x >= -256 && panel_x <= 256 &&
            norm->y >= 0 && norm->y <= 76 &&
            abs(norm->x - (panel_x + 256)) <= 64) {
            delta_x = tk_ws_player_panel_delta_x(panel_x, st->hud_shift_native);
            slot = (int8_t)s;
            grp = (delta_x < 0) ? TK_PRIM_GROUP_HUD_P1_TL
                : (delta_x > 0) ? TK_PRIM_GROUP_HUD_P2_TR
                                : TK_PRIM_GROUP_HUD_CENTER;
            elem = (kind == 0u) ? TK_HUD_ELEM_PLAYER_TAG
                 : (kind == 3u) ? TK_HUD_ELEM_BAR_BASE
                 : (kind == 1u) ? TK_HUD_ELEM_BAR_FILL
                                : TK_HUD_ELEM_BAR_FLASH;
            if ((kind == 1u || kind == 2u) && st->summary) {
                st->summary->bar_fills_verified++;
            }
            matched = true;
        }
    }

    /* 2. Per-player Combo Counter ("3 HIT": 12 sprites, combo_base + 0..11). */
    if (!matched && panel_x_ready) {
        combo_base = tk_read_le32(st->ram + (TK_WS_HUD_COMBO_BASE_ADDR & 0x1FFFFFFFu));
        if (combo_base > 0u && combo_base < TK_WS_SPRITE_PKT_COUNT &&
            pool_idx >= combo_base && pool_idx < combo_base + 12u) {
            uint32_t s = (pool_idx - combo_base) & 3u;
            int32_t panel_x = (s == 0u) ? px0 : (s == 1u) ? px1 : (s == 2u) ? px2 : px3;
            if (panel_x >= -256 && panel_x <= 256 &&
                norm->y >= 0 && norm->y <= 112) {
                delta_x = tk_ws_player_panel_delta_x(panel_x, st->hud_shift_native);
                slot = (int8_t)s;
                grp = (delta_x < 0) ? TK_PRIM_GROUP_HUD_P1_TL
                    : (delta_x > 0) ? TK_PRIM_GROUP_HUD_P2_TR
                                    : TK_PRIM_GROUP_HUD_CENTER;
                elem = TK_HUD_ELEM_GENERIC;
                matched = true;
            }
        }
    }

    /* 3. Active-Killer "KILL!" Badge (1 sprite @ kill_badge_idx). */
    if (!matched && panel_x_ready) {
        kill_idx = tk_read_le32(st->ram + (TK_WS_HUD_KILL_BADGE_ADDR & 0x1FFFFFFFu));
        if (kill_idx > 0u && kill_idx < TK_WS_SPRITE_PKT_COUNT &&
            pool_idx == kill_idx) {
            uint32_t s = tk_read_le32(st->ram + (TK_WS_HUD_KILL_SLOT_ADDR & 0x1FFFFFFFu));
            if (s < 4u && norm->y >= 0 && norm->y <= 112) {
                int32_t panel_x = (s == 0u) ? px0 : (s == 1u) ? px1 : (s == 2u) ? px2 : px3;
                if (panel_x >= -256 && panel_x <= 256) {
                    delta_x = tk_ws_player_panel_delta_x(panel_x, st->hud_shift_native);
                    slot = (int8_t)s;
                    grp = (delta_x < 0) ? TK_PRIM_GROUP_HUD_P1_TL
                        : (delta_x > 0) ? TK_PRIM_GROUP_HUD_P2_TR
                                        : TK_PRIM_GROUP_HUD_CENTER;
                    elem = TK_HUD_ELEM_PLAYER_TAG;
                    matched = true;
                }
            }
        }
    }

    /* 4. Round Win Counters (4 sprites: 0..1 left, 2..3 right). */
    if (!matched) {
        rw_base = tk_read_le32(st->ram + (TK_WS_HUD_ROUND_WIN_BASE_ADDR & 0x1FFFFFFFu));
        if (rw_base > 0u && rw_base < TK_WS_SPRITE_PKT_COUNT &&
            pool_idx >= rw_base && pool_idx < rw_base + 4u &&
            norm->y >= 0 && norm->y <= 96) {
            uint32_t k = pool_idx - rw_base;
            if (k < 2u && norm->x < 160) {
                delta_x = -st->hud_shift_native;
                slot = 0;
                grp = TK_PRIM_GROUP_HUD_P1_TL;
                elem = TK_HUD_ELEM_ELIM_MARKER;
                matched = true;
            } else if (k >= 2u && norm->x > 300) {
                delta_x = +st->hud_shift_native;
                slot = 1;
                grp = TK_PRIM_GROUP_HUD_P2_TR;
                elem = TK_HUD_ELEM_ELIM_MARKER;
                matched = true;
            }
        }
    }

    /* 5. Bottom-Left Indicator (2 sprites: bl_base + 0..1). */
    if (!matched) {
        bl_base = tk_read_le32(st->ram + (TK_WS_HUD_BOTTOM_LEFT_BASE_ADDR & 0x1FFFFFFFu));
        if (bl_base > 0u && bl_base < TK_WS_SPRITE_PKT_COUNT &&
            pool_idx >= bl_base && pool_idx < bl_base + 2u &&
            norm->y >= 150 && norm->x < 160) {
            delta_x = -st->hud_shift_native;
            slot = 0;
            grp = TK_PRIM_GROUP_HUD_P3_BL;
            elem = TK_HUD_ELEM_GENERIC;
            matched = true;
        }
    }

    if (!matched) {
        return false;
    }

    if (st->emit_tags) {
        tk_emit_tag(st, raw_prim->cmd_addr, TK_WS_GPU_TAG_HUD_ANCHOR_DELTA,
                    delta_x, grp, elem, slot, 0.0);
    }
    return true;
}

/* Combo counters and the "KILL!" badge are added to the picture like fire is.
 * The path traced look has to know which of the two it is looking at. */
static int s_hud_forged;   /* tk_hud_live.h draws this list's HUD */
static void tk_note_see_through_letters(const TkOtPlanState *st, const TkGp0Prim *raw_prim, const TkGp0Prim *norm) {
#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
    uint32_t rel, idx, base, kill, s;
    int32_t panel_x;
    double x0, y0;
    if (!raw_prim->is_semi_transparent || !raw_prim->is_quad || !raw_prim->is_textured || !tk_is_axis_aligned_quad(raw_prim) ||
        st->ram_size < TK_PS1_RAM_SIZE || raw_prim->cmd_addr < 4u + TK_WS_SPRITE_PKT_BASE_PHYS || st->vp->canvas_f.w <= 0.0 || st->vp->canvas_f.h <= 0.0) return;
    rel = ((raw_prim->cmd_addr - 4u) & 0x1FFFFFFFu) - TK_WS_SPRITE_PKT_BASE_PHYS;
    if (rel >= TK_WS_SPRITE_PKT_COUNT * TK_WS_SPRITE_PKT_STRIDE) return;
    idx = rel / TK_WS_SPRITE_PKT_STRIDE - (uint32_t)tk_read_le16(st->ram + (TK_WS_SPRITE_ID_BASE_ADDR & 0x1FFFFFFFu));
    base = tk_read_le32(st->ram + (TK_WS_HUD_COMBO_BASE_ADDR & 0x1FFFFFFFu));
    kill = tk_read_le32(st->ram + (TK_WS_HUD_KILL_BADGE_ADDR & 0x1FFFFFFFu));
    if (base > 0u && base < TK_WS_SPRITE_PKT_COUNT && idx >= base && idx < base + 12u) s = (idx - base) & 3u;
    else if (kill > 0u && idx == kill) s = tk_read_le32(st->ram + (TK_WS_HUD_KILL_SLOT_ADDR & 0x1FFFFFFFu));
    else return;
    if (s > 3u || norm->y < 0 || norm->y > 112) return;
    panel_x = (int32_t)tk_read_le32(st->ram + ((TK_WS_HUD_PANEL_X_ADDR + s * 4u) & 0x1FFFFFFFu));
    if (panel_x < -256 || panel_x > 256) return;
    x0 = (st->vp->safe_43_f.x - st->vp->canvas_f.x + (norm->x + tk_ws_player_panel_delta_x(panel_x, st->hud_shift_native)) * st->vp->scale_x) / st->vp->canvas_f.w;
    y0 = (st->vp->safe_43_f.y - st->vp->canvas_f.y + norm->y * st->vp->scale_y) / st->vp->canvas_f.h;
    tk_frame_letter((float)x0, (float)y0, (float)(x0 + norm->w * st->vp->scale_x / st->vp->canvas_f.w), (float)(y0 + (norm->h + 1) * st->vp->scale_y / st->vp->canvas_f.h));
#else
    (void)st; (void)raw_prim; (void)norm;
#endif
}

#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
/* TK_HUD_LOG=<file>, test runs only: every sprite of the game's 2D pool, once per change. */
static void tk_log_hud_sprite(const TkOtPlanState *st, const TkGp0Prim *raw_prim, const TkGp0Prim *norm) {
    static FILE *file; static int tried; static uint32_t seen[4096];
    uint32_t rel, idx, h, k; const uint32_t *w = raw_prim->words;
    if (!tried) { const char *e = getenv("TK_HUD_LOG"); tried = 1; if (e && *e) file = fopen(e, "w"); }
    if (!file || !raw_prim->is_quad || !raw_prim->is_textured || !tk_is_axis_aligned_quad(raw_prim) || raw_prim->cmd_addr < 4u + TK_WS_SPRITE_PKT_BASE_PHYS) return;
    rel = ((raw_prim->cmd_addr - 4u) & 0x1FFFFFFFu) - TK_WS_SPRITE_PKT_BASE_PHYS;
    if (rel >= TK_WS_SPRITE_PKT_COUNT * TK_WS_SPRITE_PKT_STRIDE) return;
    idx = rel / TK_WS_SPRITE_PKT_STRIDE;
    h = 2166136261u; for (k = 0; k < 9; ++k) h = (h ^ (k == 1 || k == 3 || k == 5 || k == 7 ? (w[k] & 0xFFFCFFFCu) : w[k])) * 16777619u;
    h ^= idx * 2654435761u; if (seen[h & 4095u] == h) return; seen[h & 4095u] = h;
    fprintf(file, "%u idx %u op %02X page %u,%u uv %u,%u-%u,%u clut %u,%u rgb %06X at %d,%d %dx%d base %u panels %u combo %u kill %u wins %u bl %u\n", tk_frame_now(), idx, raw_prim->opcode,
            ((w[4] >> 16) & 15u) * 64u, ((w[4] >> 20) & 1u) * 256u, w[2] & 255u, (w[2] >> 8) & 255u, w[8] & 255u, (w[8] >> 8) & 255u, ((w[2] >> 16) & 63u) * 16u, (w[2] >> 22) & 511u, w[0] & 0xFFFFFFu,
            norm->x, norm->y, norm->w, norm->h, (unsigned)tk_read_le16(st->ram + (TK_WS_SPRITE_ID_BASE_ADDR & 0x1FFFFFFFu)), tk_read_le32(st->ram + (TK_WS_HUD_PANEL_BASE_ADDR & 0x1FFFFFFFu)),
            tk_read_le32(st->ram + (TK_WS_HUD_COMBO_BASE_ADDR & 0x1FFFFFFFu)), tk_read_le32(st->ram + (TK_WS_HUD_KILL_BADGE_ADDR & 0x1FFFFFFFu)), tk_read_le32(st->ram + (TK_WS_HUD_ROUND_WIN_BASE_ADDR & 0x1FFFFFFFu)),
            tk_read_le32(st->ram + (TK_WS_HUD_BOTTOM_LEFT_BASE_ADDR & 0x1FFFFFFFu)));
    fflush(file);
}
#endif

static bool tk_ot_plan_cb(const TkGp0Prim *raw_prim, void *user) {
    TkOtPlanState *st = (TkOtPlanState *)user;
    TkGp0Prim norm;
    TkPrimHint hint;
    TkWsPrimPlacement placed;
    const TkSceneInventoryEntry *inv;
    int32_t off_x, off_y;
    int32_t ref_w, ref_h;
    bool full_w, full_h, is_fullscreen_flat;

    if (!st || !raw_prim || !st->vp || !st->scene) return false;

    if (raw_prim->opcode == 0xE5u) {
        st->seen_e5 = true;
        st->cur_off_x = raw_prim->draw_offset_x;
        st->cur_off_y = raw_prim->draw_offset_y;
        return true;
    }

    /* Ignore non-drawing GP0 commands (E1..E6, NOP, VRAM transfers, etc.). */
    if (!raw_prim->is_poly && !raw_prim->is_rect && !raw_prim->is_line)
        return true;
    if (raw_prim->opcode == 0x02u)
        return true; /* Quick VRAM clear rect is handled directly by GPU wide clear */

    ref_w = (int32_t)st->vp->ref_w;
    ref_h = (int32_t)st->vp->ref_h;
    if (ref_w <= 0 || ref_h <= 0) return true;

    /* Unconditionally count 3-vertex triangles so summary->poly_3d_count is
     * never suppressed by a stale prior scene classification. */
    if (raw_prim->is_poly && !raw_prim->is_quad) {
        if (st->summary) st->summary->poly_3d_count++;
        inv = tk_scene_inventory_get(st->scene->primary_scene);
        if (inv->has_3d_world)
            return true; /* 3D world triangle: emit 0 HUD tags! */
    } else {
        inv = tk_scene_inventory_get(st->scene->primary_scene);
    }

    /* Normalize PS1 coordinates (handles both GAME.EXE origin-centered
     * [-W/2, +W/2] DRAWENV.ofs and SLUS_007.52 [0, W] screen-origin coords). */
    off_x = st->seen_e5 ? st->cur_off_x : st->initial_off_x;
    off_y = st->seen_e5 ? st->cur_off_y : st->initial_off_y;
    tk_normalize_prim_coords(raw_prim, off_x, off_y, ref_w, ref_h, &norm);

    memset(&hint, 0, sizeof(hint));
    hint.player_slot = -1;
    hint.elem_kind = TK_HUD_ELEM_GENERIC;

    full_w = (norm.w >= ref_w - 4 && norm.x <= 2 && (norm.x + norm.w) >= ref_w - 2);
    full_h = (norm.h >= ref_h - 4 && norm.y <= 2 && (norm.y + norm.h) >= ref_h - 2);
    is_fullscreen_flat = (!norm.is_textured && (norm.is_rect || norm.is_quad) &&
                          full_w && full_h);

    /* 1. Detect 15-bit monochrome framebuffer fade strip (Mode 2 GL fade hook). */
    if (tk_is_wide_fade_strip_cmd(raw_prim) && norm.x <= 4 && norm.h >= ref_h - 8) {
        if (st->summary) st->summary->has_fullscreen_fade = true;
        tk_emit_tag(st, raw_prim->cmd_addr, TK_WS_GPU_TAG_WIDE_FADE_STRIP, 0,
                    TK_PRIM_GROUP_FULLSCREEN_FADE, TK_HUD_ELEM_GENERIC, -1, 0.0);
        return true;
    }

    /* 1b. Exact GAME.EXE 2D HUD sprite-pool placement (before 0x2E world-quad
     *     exclusion and PAUSE_OVERLAY centering so semi-transparent bar frames/
     *     flashes are matched and HUD bars never jump inward on pause). */
    if (inv->has_3d_world && !is_fullscreen_flat)
        if (!s_hud_forged) tk_note_see_through_letters(st, raw_prim, &norm);
#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
    tk_log_hud_sprite(st, raw_prim, &norm);
#endif
    if (inv->has_3d_world && !is_fullscreen_flat &&
        tk_try_plan_game_hud_sprite(st, raw_prim, &norm)) {
        return true;
    }

    /* 2. Exclude ALL 3D world polygons & quads in gameplay/practice/finisher/attract
     *    so arena geometry, floor shadows (0x2E), blood/sparks, and hit-flash quads
     *    (0x3A) NEVER receive 2D HUD tags!
     *    Exception: axis-aligned, non-GTE-recent, full-width Gouraud horizon/band
     *    quads (0x38..0x3B, e.g. Dante's Cage 0x38 X=[-255..+255], Y=[0..+119])
     *    extend cleanly across the widescreen reveal bands via REVEAL_EDGE_QUAD! */
    if (inv->has_3d_world && norm.is_poly && norm.is_quad && !is_fullscreen_flat) {
        if (!tk_is_axis_aligned_quad(raw_prim) || tk_is_gte_recent_quad(raw_prim)) {
            if (st->summary) st->summary->quad_world_count++;
            return true;
        }
        if (((raw_prim->opcode == 0x2Eu) || (raw_prim->opcode == 0x3Au && !full_w)) &&
            st->scene->transition_overlay_scene != TK_SCENE_PAUSE_OVERLAY) {
            if (st->summary) st->summary->quad_world_count++;
            return true;
        }
        if ((raw_prim->opcode & 0xFCu) == 0x38u && raw_prim->word_count == 8u && full_w) {
            if (st->emit_tags) {
                tk_emit_tag(st, raw_prim->cmd_addr, TK_WS_GPU_TAG_REVEAL_EDGE_QUAD,
                            3 /* LEFT | RIGHT */, TK_PRIM_GROUP_FULLWIDTH_BG,
                            TK_HUD_ELEM_GENERIC, -1, 0.0);
            }
            return true;
        }
    }

    /* 3. Finite 4:3 stills, FMV streams, AND textured 512x480i 2D menus stay at
     *    undistorted native 4:3 center with present-pass outpainted/seamless/black
     *    wings — NEVER stretch via BACKGROUND or tile via REPEAT_RECT! */
    if (inv->is_finite_still || inv->is_fmv ||
        st->scene->effective_strategy == TK_WIDE_STRATEGY_RECOMPOSED_2D_UI ||
        inv->wide_strategy == TK_WIDE_STRATEGY_RECOMPOSED_2D_UI) {
        if (is_fullscreen_flat) {
            if (st->summary) st->summary->has_fullscreen_fade = true;
            if ((raw_prim->opcode & 0xFDu) == 0x28u && raw_prim->word_count == 5u &&
                (inv->is_finite_still || inv->is_fmv)) {
                tk_emit_tag(st, raw_prim->cmd_addr, TK_WS_GPU_TAG_SCREEN_MASK_QUAD, 0,
                            TK_PRIM_GROUP_FULLSCREEN_FADE, TK_HUD_ELEM_GENERIC, -1, 0.0);
            }
        }
        return true;
    }

    /* 4. Pause modal overlay detection over an active 3D scene (WS2 Fix P3):
     *    when GAME.EXE is paused (poly_3d_count == 0 during PAUSE_OVERLAY),
     *    EVERY non-fullscreen primitive belongs to the centered Pause/Practice
     *    modal and stays locked at edge = 0 in safe_43. */
    if (st->scene->transition_overlay_scene == TK_SCENE_PAUSE_OVERLAY &&
        !is_fullscreen_flat) {
        hint.is_overlay_layer = true;
        if (st->summary) st->summary->has_modal_overlay_prims = true;
    }

    /* Observe-only 4:3/Original pass: keep exact summary counts (3D/fade/modal)
     * while emitting zero Mode-2 GPU tags. */
    if (!st->emit_tags) {
        if (is_fullscreen_flat && norm.is_semi_transparent) {
            if (st->summary) st->summary->has_fullscreen_fade = true;
        }
        return true;
    }

    /* 5. General placement via tk_ws_place_prim():
     *    - Fullscreen fades expand across the full wide canvas
     *    - GAME.EXE 4P top-row combat HUD, Practice HUD, and Pause modal sprites
     *      stay rigidly centered in the 4:3 safe band (edge = 0) across 16:9/21:9/32:9 */
    placed = tk_ws_place_prim(st->vp, st->scene, &norm, &hint);

    switch (placed.action) {
        case TK_WS_ACTION_EXPAND_FULLWIDTH: {
            uint8_t op = raw_prim->opcode;
            if (placed.group == TK_PRIM_GROUP_FULLSCREEN_FADE) {
                if (st->summary) st->summary->has_fullscreen_fade = true;
                if ((op & 0xFDu) == 0x28u && raw_prim->word_count == 5u) {
                    tk_emit_tag(st, raw_prim->cmd_addr, TK_WS_GPU_TAG_SCREEN_MASK_QUAD, 0,
                                placed.group, placed.elem_kind, -1, 0.0);
                    return true;
                }
            }
            /* Axis-aligned flat quad (0x28..0x2B), Gouraud quad (0x38..0x3B),
             * or single-texel quad (0x2C..0x2F): grow outer vertical borders
             * cleanly without double-blending interior (OpenGL + Vulkan parity). */
            if (((op >= 0x28u && op <= 0x2Bu) ||
                 ((op & 0xFCu) == 0x38u && raw_prim->word_count == 8u) ||
                 tk_is_single_texel_quad(raw_prim)) &&
                tk_is_axis_aligned_quad(raw_prim)) {
                tk_emit_tag(st, raw_prim->cmd_addr, TK_WS_GPU_TAG_REVEAL_EDGE_QUAD,
                            3 /* LEFT | RIGHT */, placed.group, placed.elem_kind, -1, 0.0);
                return true;
            }
            /* Opaque polygon or opaque variable textured rect: background stretch. */
            if ((op >= 0x20u && op <= 0x3Fu && !(op & 2u)) ||
                op == 0x64u || op == 0x65u) {
                tk_emit_tag(st, raw_prim->cmd_addr, TK_WS_GPU_TAG_BACKGROUND, 0,
                            placed.group, placed.elem_kind, -1, 0.0);
                return true;
            }
            break;
        }

        case TK_WS_ACTION_ANCHOR_LEFT:
            tk_emit_tag(st, raw_prim->cmd_addr, TK_WS_GPU_TAG_HUD_ANCHOR, -1,
                        placed.group, placed.elem_kind, placed.player_slot, 0.0);
            break;

        case TK_WS_ACTION_ANCHOR_RIGHT:
            tk_emit_tag(st, raw_prim->cmd_addr, TK_WS_GPU_TAG_HUD_ANCHOR, +1,
                        placed.group, placed.elem_kind, placed.player_slot, 0.0);
            break;

        case TK_WS_ACTION_ANCHOR_CORNER:
        case TK_WS_ACTION_BAR_FILL_RATIO: {
            int edge = (placed.player_slot == 1 || placed.player_slot == 3) ? +1 : -1;
            tk_emit_tag(st, raw_prim->cmd_addr, TK_WS_GPU_TAG_HUD_ANCHOR, edge,
                        placed.group, placed.elem_kind, placed.player_slot, placed.bar_ratio);
            break;
        }

        case TK_WS_ACTION_CENTER_SAFE:
            /* Explicit edge=0 center shield protects 4P top-row HUD, Practice HUD,
             * timers, callouts, and Pause modal boxes with ZERO REPEAT_RECT tiling! */
            tk_emit_tag(st, raw_prim->cmd_addr, TK_WS_GPU_TAG_HUD_ANCHOR, 0,
                        placed.group, placed.elem_kind, -1, 0.0);
            break;

        case TK_WS_ACTION_WORLD_WIDE:
        case TK_WS_ACTION_PASSTHROUGH_43:
        default:
            break;
    }

    return true;
}

bool tk_ws_plan_ot_tags(const uint8_t *ram,
                        size_t ram_size,
                        uint32_t ot_head_addr,
                        int32_t initial_draw_off_x,
                        int32_t initial_draw_off_y,
                        const TkSceneClassification *scene,
                        const TkWsViewport *vp,
                        TkWsTagAction *out_actions,
                        size_t max_actions,
                        size_t *out_action_count,
                        TkWsOtPassSummary *out_summary) {
    TkOtPlanState st;
    TkOtWalkLimits limits;
    TkOtWalkResult walk;
    TkWsOtPassSummary local_summary;

    if (out_action_count) *out_action_count = 0u;
    memset(&local_summary, 0, sizeof(local_summary));

    if (!ram || ram_size < 4u || !scene || !vp) {
        if (out_summary) *out_summary = local_summary;
        return false;
    }

    /* Always perform the bounded read-only OT walk so Original 4:3 and wide
     * modes share identical OT observation summaries; emit Mode-2 GPU tags ONLY
     * when widescreen is enabled and the classified scene is wide_active. */
    memset(&st, 0, sizeof(st));
    st.ram = ram;
    st.ram_size = ram_size;
    st.scene = scene;
    st.vp = vp;
    st.emit_tags = (vp->widescreen_enabled && scene->wide_active);
    {
        int32_t max_reveal = (vp->reveal_ref_per_side > 0.0)
                                 ? (int32_t)llround(vp->reveal_ref_per_side)
                                 : 0;
#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
        int32_t live_reveal = psx_mod_widescreen_view_x_margin();
        if (live_reveal > 0 && live_reveal < max_reveal) {
            max_reveal = live_reveal;
        }
#endif
        st.hud_shift_native = tk_ws_native_hud_shift_x(vp, max_reveal);
    }
    st.initial_off_x = initial_draw_off_x;
    st.initial_off_y = initial_draw_off_y;
    st.cur_off_x = initial_draw_off_x;
    st.cur_off_y = initial_draw_off_y;
    st.actions = out_actions;
    st.max_actions = max_actions;
    st.summary = &local_summary;

    limits.max_nodes    = TK_OT_DEFAULT_MAX_NODES;
    limits.max_packets  = TK_OT_DEFAULT_MAX_PACKETS;
    limits.max_commands = TK_OT_DEFAULT_MAX_COMMANDS;

    walk = tk_ot_walk(ram, ram_size, ot_head_addr, &limits, tk_ot_plan_cb, &st);

    local_summary.stop_reason      = walk.stop_reason;
    local_summary.nodes_visited    = walk.nodes_visited;
    local_summary.packets_visited  = walk.packets_visited;
    local_summary.commands_emitted = walk.commands_emitted;

    if (out_action_count) *out_action_count = st.action_count;
    if (out_summary) *out_summary = local_summary;

    return walk.stop_reason == TK_OT_STOP_TERMINATOR ||
           walk.stop_reason == TK_OT_STOP_EARLY_CALLBACK;
}

/* ============================================================================
 * 4. Procedural 16:9 Side-Art Compositor (4:3 Stills & STR Movies)
 * ============================================================================ */

static void tk_letterbox_aspect_i(int ww, int wh, int num, int den,
                                  int *x, int *y, int *w, int *h) {
    int dw = ww;
    int dh = (ww * den) / num;
    if (dh > wh) {
        dh = wh;
        dw = (wh * num) / den;
    }
    *x = (ww - dw) / 2;
    *y = (wh - dh) / 2;
    *w = dw;
    *h = dh;
}

bool tk_ws_compute_wing_layout(int drawable_w,
                               int drawable_h,
                               bool widescreen_enabled,
                               TkSceneId scene_id,
                               TkWsWingLayout *out) {
    TkWsViewport vp;
    TkWsFramedComposition comp;
    int lx43, ly43, lw43, lh43;
    int lx16, ly16, lw16, lh16;
    int left_x, left_w, right_x, right_end, right_w;

    if (!out) return false;
    memset(out, 0, sizeof(*out));

    if (!widescreen_enabled || drawable_w <= 0 || drawable_h <= 0)
        return true;

    /* Match gpu_gl_renderer.c::letterbox_pin_43() integer math pixel-for-pixel. */
    tk_letterbox_aspect_i(drawable_w, drawable_h, 4, 3, &lx43, &ly43, &lw43, &lh43);
    tk_letterbox_aspect_i(drawable_w, drawable_h, 16, 9, &lx16, &ly16, &lw16, &lh16);

    out->picture_4_3.x = lx43;
    out->picture_4_3.y = ly43;
    out->picture_4_3.w = lw43;
    out->picture_4_3.h = lh43;

    out->canvas_16_9.x = lx16;
    out->canvas_16_9.y = ly16;
    out->canvas_16_9.w = lw16;
    out->canvas_16_9.h = lh16;

    /* Wings span the full drawable width on 16:9, 16:10, 21:9, and 32:9 (zero
     * secondary outer black pillarbox bars on ultrawide displays, 0px overlap). */
    left_x = 0;
    right_end = drawable_w;

    left_w  = lx43 - left_x;
    right_x = lx43 + lw43;
    right_w = right_end - right_x;

    if (left_w <= 0 || right_w <= 0)
        return true;

    out->left_wing.x = left_x;
    out->left_wing.y = ly43;
    out->left_wing.w = left_w;
    out->left_wing.h = lh43;

    out->right_wing.x = right_x;
    out->right_wing.y = ly43;
    out->right_wing.w = right_w;
    out->right_wing.h = lh43;

    /* Resolve style via tk_ws_layout's authoritative framed-media classifier. */
    if (tk_ws_viewport_compute((uint32_t)drawable_w, (uint32_t)drawable_h,
                               320u, 240u, 1.0, true, 0.0, &vp) &&
        tk_ws_compose_framed_media(&vp, scene_id, 320u, 240u, &comp)) {
        out->style = comp.style;
    } else {
        out->style = TK_FRAME_STYLE_ASYLUM_STEEL;
    }
    if (out->style == TK_FRAME_STYLE_NONE)
        out->style = TK_FRAME_STYLE_BRUSHED_IRON;

    out->active = true;
    return true;
}

static uint32_t tk_hash_u32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}

static uint8_t tk_clamp_u8(int v) {
    if (v < 0) return 0u;
    if (v > 255) return 255u;
    return (uint8_t)v;
}

static void tk_blend_px(uint8_t *dst, uint8_t sr, uint8_t sg, uint8_t sb, float a) {
    float inv = 1.0f - a;
    dst[0] = tk_clamp_u8((int)((float)dst[0] * inv + (float)sr * a + 0.5f));
    dst[1] = tk_clamp_u8((int)((float)dst[1] * inv + (float)sg * a + 0.5f));
    dst[2] = tk_clamp_u8((int)((float)dst[2] * inv + (float)sb * a + 0.5f));
    dst[3] = 255u;
}

static void tk_draw_rivet(uint8_t *rgba, int w, int h, int cx, int cy, int r,
                          uint8_t base_r, uint8_t base_g, uint8_t base_b) {
    int y, x;
    for (y = cy - r - 2; y <= cy + r + 2; ++y) {
        if (y < 0 || y >= h) continue;
        for (x = cx - r - 2; x <= cx + r + 2; ++x) {
            if (x < 0 || x >= w) continue;
            int dx = x - cx;
            int dy = y - cy;
            int d2 = dx * dx + dy * dy;
            uint8_t *p = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            if (d2 <= (r + 1) * (r + 1) && d2 > r * r) {
                /* Recessed dark socket ring */
                tk_blend_px(p, 8u, 7u, 9u, 0.85f);
            } else if (d2 <= r * r) {
                /* Metallic domed bolt head lit from upper-left */
                float shade = (float)(-dx - dy) / (float)(r * 2 + 1);
                int delta = (int)(shade * 52.0f);
                p[0] = tk_clamp_u8((int)base_r + delta);
                p[1] = tk_clamp_u8((int)base_g + delta);
                p[2] = tk_clamp_u8((int)base_b + delta);
                p[3] = 255u;
            }
        }
    }
}

bool tk_ws_generate_wing_rgba(TkWsFrameStyle style,
                              uint8_t *out_rgba,
                              size_t out_bytes) {
    const int W = (int)TK_WS_WING_TEX_W;
    const int H = (int)TK_WS_WING_TEX_H;
    const size_t need = (size_t)W * (size_t)H * 4u;
    int base_r, base_g, base_b;
    int panel_r, panel_g, panel_b;
    int accent_r, accent_g, accent_b;
    int bevel_r, bevel_g, bevel_b;
    int x, y;

    if (!out_rgba || out_bytes < need) return false;

    /* Palette anchored to assets/branding/ThrillKill.svg & src/ui/tk_theme.h */
    switch (style) {
        case TK_FRAME_STYLE_ASYLUM_STEEL:
            base_r = 0x16; base_g = 0x12; base_b = 0x14;
            panel_r = 0x24; panel_g = 0x1F; panel_b = 0x22;
            accent_r = 0x8C; accent_g = 0x19; accent_b = 0x22; /* Oxblood */
            bevel_r = 0x52; bevel_g = 0x48; bevel_b = 0x4A;   /* Cut iron */
            break;
        case TK_FRAME_STYLE_BRUSHED_IRON:
            base_r = 0x14; base_g = 0x15; base_b = 0x18;
            panel_r = 0x20; panel_g = 0x22; panel_b = 0x28;
            accent_r = 0x6E; accent_g = 0x16; accent_b = 0x1B;
            bevel_r = 0x48; bevel_g = 0x4C; bevel_b = 0x54;
            break;
        case TK_FRAME_STYLE_SCHEMATIC_PLATE:
            base_r = 0x11; base_g = 0x13; base_b = 0x16;
            panel_r = 0x1B; panel_g = 0x1F; panel_b = 0x25;
            accent_r = 0x9A; accent_g = 0x89; accent_b = 0x76; /* Aged ivory/brass */
            bevel_r = 0x4E; bevel_g = 0x54; bevel_b = 0x5C;
            break;
        case TK_FRAME_STYLE_CINEMA_STEEL:
        default:
            /* Matte low-luminance gunmetal for STR FMVs (non-distracting). */
            base_r = 0x0D; base_g = 0x0C; base_b = 0x0E;
            panel_r = 0x15; panel_g = 0x13; panel_b = 0x17;
            accent_r = 0x4A; accent_g = 0x11; accent_b = 0x16;
            bevel_r = 0x30; bevel_g = 0x2C; bevel_b = 0x32;
            break;
    }

    for (y = 0; y < H; ++y) {
        /* Fine horizontal brushed-metal streak seed per scanline */
        int row_grain = (int)(tk_hash_u32((uint32_t)y * 2654435761u + (uint32_t)style) & 7u) - 3;
        float vy = (float)y / (float)(H - 1);
        /* Subtle vertical architectural vignette (dark top/bottom, metallic sheen mid) */
        float v_sheen = 1.0f - fabsf(vy * 2.0f - 1.0f) * 0.28f;

        for (x = 0; x < W; ++x) {
            uint8_t *p = out_rgba + ((size_t)y * (size_t)W + (size_t)x) * 4u;
            int px_grain = (int)(tk_hash_u32(((uint32_t)x * 374761393u) ^ ((uint32_t)y * 668265263u)) & 3u) - 1;
            float hx = (float)x / (float)(W - 1);
            /* Slight bevel darkening toward outer screen edge (x=0), crisper near seam (x=W-1) */
            float h_sheen = 0.78f + 0.24f * hx;
            float lit = v_sheen * h_sheen;

            int r = (int)((float)base_r * lit) + row_grain + px_grain;
            int g = (int)((float)base_g * lit) + row_grain + px_grain;
            int b = (int)((float)base_b * lit) + row_grain + px_grain;

            /* Recessed central industrial steel plate (x in [24..228], y in [34..478]) */
            if (x >= 24 && x <= 228 && y >= 34 && y <= 478) {
                r = (int)((float)panel_r * lit) + row_grain + px_grain;
                g = (int)((float)panel_g * lit) + row_grain + px_grain;
                b = (int)((float)panel_b * lit) + row_grain + px_grain;

                /* Chamfered plate edge (1-2px recessed dark top/left, bright bottom/right) */
                if (x <= 26 || y <= 36) {
                    r -= 14; g -= 14; b -= 14;
                } else if (x >= 226 || y >= 476) {
                    r += 16; g += 15; b += 15;
                }

                /* Style-specific period industrial detailing inside the recessed plate */
                if (style == TK_FRAME_STYLE_SCHEMATIC_PLATE) {
                    /* Crisp hairline blueprint grid for CONTROL.PSX */
                    if ((x % 32) == 0 || (y % 32) == 0) {
                        r += 12; g += 14; b += 16;
                    }
                    /* Inner calibration tick marks facing the diagram */
                    if (x >= 214 && x <= 224 && (y % 16) == 0) {
                        r = accent_r; g = accent_g; b = accent_b;
                    }
                } else if (style == TK_FRAME_STYLE_BRUSHED_IRON) {
                    /* Vertical stamped reinforcement ribs */
                    if (x == 96 || x == 97 || x == 160 || x == 161) {
                        r -= 10; g -= 10; b -= 10;
                    } else if (x == 98 || x == 162) {
                        r += 14; g += 14; b += 15;
                    }
                } else if (style == TK_FRAME_STYLE_ASYLUM_STEEL) {
                    /* Diagonal cut-metal structural seam slash (echoing ThrillKill.svg) */
                    int diag = (x * 2) - (y - 160);
                    if (diag >= -2 && diag <= 0) {
                        r -= 16; g -= 15; b -= 15;
                    } else if (diag == 1 || diag == 2) {
                        r += 18; g += 14; b += 14;
                    }
                    /* Subtle horizontal steel seam at mid-height */
                    if (y == 255 || y == 256) {
                        r -= 15; g -= 14; b -= 14;
                    } else if (y == 257) {
                        r += 14; g += 13; b += 13;
                    }
                } else {
                    /* Cinema steel: restrained recessed vertical channel */
                    if (x >= 188 && x <= 212) {
                        r -= 4; g -= 4; b -= 4;
                    }
                }
            }

            /* Top & bottom industrial trim rails (y in [14..22] and [490..498]) */
            if (x >= 16 && x <= 240 && ((y >= 14 && y <= 22) || (y >= 490 && y <= 498))) {
                r = accent_r + px_grain;
                g = accent_g + px_grain;
                b = accent_b + px_grain;
                /* Subtle hazard bevel notches on ASYLUM_STEEL rails only */
                if (style == TK_FRAME_STYLE_ASYLUM_STEEL && (((x + y) / 10) & 1) == 0 && x < 120) {
                    r = (r * 3) / 5;
                    g = (g * 3) / 5;
                    b = (b * 3) / 5;
                }
            }

            /* Inner vertical steel bezel & seam abutting 4:3 picture (x = 242..255) */
            if (x >= 242 && x <= 255) {
                if (x == 242 || x == 243) {
                    /* Recessed shadow channel */
                    r = 8; g = 7; b = 9;
                } else if (x >= 244 && x <= 246) {
                    /* Accent hairline running vertically beside picture */
                    r = accent_r; g = accent_g; b = accent_b;
                } else if (x >= 247 && x <= 253) {
                    /* Brushed machined steel flange */
                    float flange = 0.85f + 0.15f * (float)(253 - x) / 6.0f;
                    r = (int)((float)bevel_r * flange) + row_grain;
                    g = (int)((float)bevel_g * flange) + row_grain;
                    b = (int)((float)bevel_b * flange) + row_grain;
                } else {
                    /* 2px crisp dark inner lip right at the 4:3 boundary */
                    r = 6; g = 6; b = 8;
                }
            }

            p[0] = tk_clamp_u8(r);
            p[1] = tk_clamp_u8(g);
            p[2] = tk_clamp_u8(b);
            p[3] = 255u;
        }
    }

    /* Corner bolts / rivets inside recessed industrial plate (omitted on minimal cinema frame) */
    if (style != TK_FRAME_STYLE_CINEMA_STEEL) {
        uint8_t rv_r = (uint8_t)bevel_r;
        uint8_t rv_g = (uint8_t)bevel_g;
        uint8_t rv_b = (uint8_t)bevel_b;
        tk_draw_rivet(out_rgba, W, H, 42, 52, 6, rv_r, rv_g, rv_b);
        tk_draw_rivet(out_rgba, W, H, 210, 52, 6, rv_r, rv_g, rv_b);
        tk_draw_rivet(out_rgba, W, H, 42, 460, 6, rv_r, rv_g, rv_b);
        tk_draw_rivet(out_rgba, W, H, 210, 460, 6, rv_r, rv_g, rv_b);
        if (style == TK_FRAME_STYLE_ASYLUM_STEEL || style == TK_FRAME_STYLE_BRUSHED_IRON) {
            tk_draw_rivet(out_rgba, W, H, 42, 256, 5, rv_r, rv_g, rv_b);
            tk_draw_rivet(out_rgba, W, H, 210, 256, 5, rv_r, rv_g, rv_b);
        }
    }

    return true;
}

/* ============================================================================
 * 5. Aspect Option Parsing & Shared Diagnostic State
 * ============================================================================ */

TkWsAspectSelection tk_ws_parse_aspect_option(const char *opt_str) {
    if (!opt_str || !opt_str[0])
        return TK_WS_ASPECT_WIDE_16_9;
    if (tk_strcasecmp_ascii(opt_str, "4:3") == 0 ||
        tk_strcasecmp_ascii(opt_str, "faithful") == 0 ||
        tk_strcasecmp_ascii(opt_str, "original") == 0 ||
        tk_strcasecmp_ascii(opt_str, "off") == 0) {
        return TK_WS_ASPECT_FAITHFUL_4_3;
    }
    if (tk_strcasecmp_ascii(opt_str, "32:9") == 0 ||
        tk_strcasecmp_ascii(opt_str, "superwide") == 0 ||
        tk_strcasecmp_ascii(opt_str, "super-ultrawide") == 0) {
        return TK_WS_ASPECT_WIDE_32_9;
    }
    if (tk_strcasecmp_ascii(opt_str, "21:9") == 0 ||
        tk_strcasecmp_ascii(opt_str, "ultrawide") == 0) {
        return TK_WS_ASPECT_WIDE_21_9;
    }
    if (tk_strcasecmp_ascii(opt_str, "fit") == 0 ||
        tk_strcasecmp_ascii(opt_str, "adaptive") == 0 ||
        tk_strcasecmp_ascii(opt_str, "window") == 0 ||
        tk_strcasecmp_ascii(opt_str, "auto") == 0) {
        return TK_WS_ASPECT_ADAPTIVE_FIT;
    }
    return TK_WS_ASPECT_WIDE_16_9;
}

const char *tk_ws_aspect_option_name(TkWsAspectSelection sel) {
    switch (sel) {
        case TK_WS_ASPECT_FAITHFUL_4_3: return "4:3";
        case TK_WS_ASPECT_WIDE_16_9:    return "16:9";
        case TK_WS_ASPECT_WIDE_21_9:    return "21:9";
        case TK_WS_ASPECT_WIDE_32_9:    return "32:9";
        case TK_WS_ASPECT_ADAPTIVE_FIT: return "fit";
        default:                        return "16:9";
    }
}

TkWsAspectSelection tk_ws_aspect_from_settings_mode(TkAspectMode mode) {
    switch (mode) {
        case TK_ASPECT_4_3:  return TK_WS_ASPECT_FAITHFUL_4_3;
        case TK_ASPECT_16_9: return TK_WS_ASPECT_WIDE_16_9;
        case TK_ASPECT_21_9: return TK_WS_ASPECT_WIDE_21_9;
        case TK_ASPECT_32_9: return TK_WS_ASPECT_WIDE_32_9;
        case TK_ASPECT_FIT:  return TK_WS_ASPECT_ADAPTIVE_FIT;
        default:             return TK_WS_ASPECT_FAITHFUL_4_3;
    }
}

TkAspectMode tk_ws_aspect_to_settings_mode(TkWsAspectSelection sel) {
    switch (sel) {
        case TK_WS_ASPECT_FAITHFUL_4_3: return TK_ASPECT_4_3;
        case TK_WS_ASPECT_WIDE_16_9:    return TK_ASPECT_16_9;
        case TK_WS_ASPECT_WIDE_21_9:    return TK_ASPECT_21_9;
        case TK_WS_ASPECT_WIDE_32_9:    return TK_ASPECT_32_9;
        case TK_WS_ASPECT_ADAPTIVE_FIT: return TK_ASPECT_FIT;
        default:                        return TK_ASPECT_16_9;
    }
}

#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
static TkWsPreflightReport s_last_preflight;
#endif
static TkSceneClassification s_last_classification;
static TkWsAspectSelection s_requested_aspect = TK_WS_ASPECT_FAITHFUL_4_3;
static TkWsAspectSelection s_effective_aspect = TK_WS_ASPECT_FAITHFUL_4_3;
static bool s_explicit_aspect_set = false;
static double s_hud_inset_norm = 0.0;
static TkHudSafeWidth s_hud_safe_width = TK_HUD_SAFE_16_9;
#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
static int32_t s_last_hud_shift_native = 0;
#endif
static bool s_faithful_mode = false;
static int s_remaster = 0;          /* the Remaster presentation is on: any thread */
static int s_hd_pages = 0;          /* the texture pack draws the pages: any thread */
static TkWsOtObserverFn s_ot_observer_cb = NULL;
static void *s_ot_observer_user = NULL;

void tk_ws_set_ot_observer(TkWsOtObserverFn cb, void *user) {
    s_ot_observer_cb = cb;
    s_ot_observer_user = user;
}

bool tk_ws_observe_ot(TkProgramImageId image_id,
                      const uint8_t *ram,
                      size_t ram_size,
                      uint32_t ot_head_addr,
                      int32_t initial_draw_off_x,
                      int32_t initial_draw_off_y,
                      const TkSceneClassification *scene,
                      const TkWsViewport *vp,
                      TkWsTagAction *out_actions,
                      size_t max_actions,
                      size_t *out_action_count,
                      TkWsOtPassSummary *out_summary) {
    TkWsOtPassSummary local_summary;
    bool ok = tk_ws_plan_ot_tags(ram, ram_size, ot_head_addr,
                                 initial_draw_off_x, initial_draw_off_y,
                                 scene, vp,
                                 out_actions, max_actions,
                                 out_action_count, &local_summary);
    if (out_summary) *out_summary = local_summary;
    if (s_ot_observer_cb) {
        s_ot_observer_cb(image_id, ot_head_addr, &local_summary, scene, s_ot_observer_user);
    }
    return ok;
}

#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
static void tk_ws_apply_aspect_selection(TkWsAspectSelection sel);
#endif

void tk_ws_set_aspect_selection(TkWsAspectSelection sel) {
    s_requested_aspect = sel;
    s_explicit_aspect_set = true;
    s_effective_aspect = s_faithful_mode ? TK_WS_ASPECT_FAITHFUL_4_3 : sel;
#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
    tk_ws_apply_aspect_selection(s_effective_aspect);
#endif
}

bool tk_ws_picture_is_wide(void) { return tk_ws_get_aspect_selection() != TK_WS_ASPECT_FAITHFUL_4_3; }

TkWsAspectSelection tk_ws_get_aspect_selection(void) {
    return s_effective_aspect;
}

void tk_ws_set_hud_inset_norm(double hud_inset_norm) {
    if (!isfinite(hud_inset_norm) || hud_inset_norm < 0.0)
        hud_inset_norm = 0.0;
    if (hud_inset_norm > TK_WS_MAX_HUD_INSET_NORM)
        hud_inset_norm = TK_WS_MAX_HUD_INSET_NORM;
    s_hud_inset_norm = hud_inset_norm;
}

double tk_ws_get_hud_inset_norm(void) {
    return s_hud_inset_norm;
}

void tk_ws_set_hud_safe_width(TkHudSafeWidth safe_width) {
    if ((unsigned)safe_width > (unsigned)TK_HUD_SAFE_FULL)
        safe_width = TK_HUD_SAFE_16_9;
    s_hud_safe_width = safe_width;
}

TkHudSafeWidth tk_ws_get_hud_safe_width(void) {
    return s_hud_safe_width;
}

void tk_ws_set_faithful_mode(bool faithful) {
    s_faithful_mode = faithful;
    s_effective_aspect = faithful ? TK_WS_ASPECT_FAITHFUL_4_3 : s_requested_aspect;
#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
    tk_ws_apply_aspect_selection(s_effective_aspect);
#endif
}

void tk_ws_set_remaster(bool on) {
    TK_ATOMIC_STORE(&s_remaster, on ? 1 : 0);
}

void tk_ws_set_hd_pages(bool on) {
    TK_ATOMIC_STORE(&s_hd_pages, on ? 1 : 0);
}

TkSceneClassification tk_ws_get_last_scene_classification(void) {
    return s_last_classification;
}

/* ============================================================================
 * 5B. Complete 35-Screen SLUS_007.52 Map, Wing Policy, Atlas Path & TOML Parser
 * ============================================================================ */

uint32_t tk_ws_flow_code_for_slus_screen_id(uint32_t screen_id,
                                            uint32_t selected_movie_idx,
                                            uint32_t *out_extra_flags) {
    uint32_t extra = 0u;
    uint32_t flow = TK_GUEST_STATE_MAIN_MENU;

    switch (screen_id) {
        case 0u:
            flow = TK_GUEST_STATE_MAIN_MENU;
            break;

        /* Character Select (1=Arcade, 2=Versus, 3=Team, 7=Practice, 8/24=Rematch/CPU Picker) */
        case 1u:
        case 2u:
        case 3u:
        case 7u:
        case 8u:
        case 24u:
            flow = TK_GUEST_STATE_CHAR_SELECT;
            break;

        /* Mode / CPU / Rules Setup (4=CPU Chars, 5=Team Setup, 30=Game Style, 31=Rounds/Time) */
        case 4u:
        case 5u:
        case 30u:
        case 31u:
            flow = TK_GUEST_STATE_MODE_SELECT;
            break;

        /* Pre-Match Fire Wipe / Match Launch Handoff -> LOADING.PSX */
        case 6u:
            flow = TK_GUEST_STATE_LOADING;
            extra |= TK_GUEST_FLAG_LOADING_PENDING;
            break;

        /* Options Submenus (9=Options Hub, 14=Audio, 20=Records, 32=Other, 33=Character Movies) */
        case 9u:
        case 14u:
        case 20u:
        case 32u:
        case 33u:
            flow = TK_GUEST_STATE_OPTIONS;
            break;

        /* Controller Config & Remap Diagram (10=Diagram, 11..13=Remap/Revert, 25=Pad Select) */
        case 10u:
        case 11u:
        case 12u:
        case 13u:
        case 25u:
            flow = TK_GUEST_STATE_CONTROLS_DIAGRAM;
            break;

        /* Memory Card Screens (19=Boot Load Data, 29=Hub, 15..18=Save/Load/Del, 22/23/28=Auto-Save) */
        case 15u:
        case 16u:
        case 17u:
        case 18u:
        case 19u:
        case 22u:
        case 23u:
        case 28u:
        case 29u:
            flow = TK_GUEST_STATE_MEMCARD;
            break;

        /* FMV Launch Handoffs (21=CREDITS.STR, 34=Character Ending *_NTSC.STR) */
        case 21u:
            flow = TK_GUEST_STATE_FMV_CREDITS;
            extra |= TK_GUEST_FLAG_LOADING_PENDING;
            break;
        case 34u:
            flow = (selected_movie_idx == 3u)
                       ? TK_GUEST_STATE_FMV_CREDITS
                       : TK_GUEST_STATE_FMV_ENDING;
            extra |= TK_GUEST_FLAG_LOADING_PENDING;
            break;

        /* Real Arena Select (26=Select Arena 1..10, 27=Confirm Arena/Random) */
        case 26u:
        case 27u:
            flow = TK_GUEST_STATE_ARENA_SELECT;
            break;

        default:
            flow = TK_GUEST_STATE_MAIN_MENU;
            break;
    }

    if (out_extra_flags) *out_extra_flags = extra;
    return flow;
}

uint32_t tk_ws_flow_code_for_fight(TkOverlayId overlay,
                                   uint32_t game_mode,
                                   uint32_t demo_runs,
                                   uint32_t *out_extra_flags) {
    uint32_t flow = TK_GUEST_STATE_FIGHT_3D;
    uint32_t extra = 0u;
    if (overlay == TK_OVERLAY_PRACTICE || game_mode == 3u) {
        flow = TK_GUEST_STATE_PRACTICE;
        extra = TK_GUEST_FLAG_PRACTICE_MODE;
    } else if (tk_scene_is_kill_overlay(overlay)) {
        flow = TK_GUEST_STATE_FIGHT_FINISHER;
        extra = TK_GUEST_FLAG_FINISHER_ACTIVE;
    } else if (demo_runs == 1u) {
        flow = TK_GUEST_STATE_ATTRACT_DEMO;
        extra = TK_GUEST_FLAG_ATTRACT_MODE;
    }
    if (out_extra_flags) *out_extra_flags = extra;
    return flow;
}

uint32_t tk_ws_select_loading_banner_fid(uint32_t a0_show,
                                         int32_t a1_banner,
                                         uint32_t handoff_mode,
                                         int32_t sub_flag,
                                         uint32_t match_flag) {
    /* Both SLUS_007.52 0x801ADB08 (0x801ADD04: blez s3) and GAME.EXE 0x80063820
     * (0x80063A1C: blez s3) suppress the banner ONLY when a0 == 0. When a1 <= 0
     * (e.g. Quit to Main Menu a1=-1 or SLUS launch a1=0), they skip only the
     * MATCH.PSX check and ALWAYS display LOADING.PSX (0x143)! */
    if (a0_show == 0u)
        return 0u;
    if (a1_banner > 0 && handoff_mode == 0u && sub_flag >= 2 && match_flag == 2u)
        return 0x146u; /* MATCH.PSX */
    return 0x143u; /* LOADING.PSX */
}

const char *tk_ws_backdrop_id_name(TkWsBackdropId id) {
    switch (id) {
        case TK_WS_BACKDROP_TITLE_MAIN:                 return "title_main";
        case TK_WS_BACKDROP_GENERIC_VAULT:              return "generic_vault";
        case TK_WS_BACKDROP_CHAR_SELECT_4BAY:           return "char_select_4bay";
        case TK_WS_BACKDROP_CHAR_SELECT_PRACTICE_TL_BR: return "char_select_practice_tl_br";
        case TK_WS_BACKDROP_CHAR_SELECT_PRACTICE_TR_BL: return "char_select_practice_tr_bl";
        case TK_WS_BACKDROP_NONE:
        default:                                        return "none";
    }
}

const char *tk_ws_wing_mode_name(int mode) {
    switch (mode) {
        case TK_WS_WING_MODE_PURE_BLACK:    return "PURE_BLACK";
        case TK_WS_WING_MODE_SEAMLESS_EDGE: return "SEAMLESS_EDGE";
        case TK_WS_WING_MODE_TEXTURE:       return "TEXTURE";
        case TK_WS_WING_MODE_NONE:
        default:                            return "NONE";
    }
}

TkWsBackdropId tk_ws_resolve_menu_backdrop(TkSceneId scene_id,
                                           bool has_slus_sid,
                                           uint32_t slus_sid,
                                           uint32_t slus_bg_bank,
                                           uint32_t slus_practice_slot) {
    /* Pure-black stills, FMVs, BIOS, and 3D gameplay NEVER use a menu wing atlas. */
    switch (scene_id) {
        case TK_SCENE_UNKNOWN:
        case TK_SCENE_BOOT_BIOS:
        case TK_SCENE_WARNING:
        case TK_SCENE_LOADING:
        case TK_SCENE_MATCH_RESULTS:
        case TK_SCENE_FMV_PARADOX:
        case TK_SCENE_FMV_VIRGIN:
        case TK_SCENE_FMV_CREDITS:
        case TK_SCENE_FMV_ENDING:
        case TK_SCENE_FIGHT_3D:
        case TK_SCENE_FIGHT_FINISHER:
        case TK_SCENE_PRACTICE:
        case TK_SCENE_ATTRACT_DEMO:
        case TK_SCENE_PAUSE_OVERLAY:
        case TK_SCENE_GAME_OVER:
            return TK_WS_BACKDROP_NONE;
        default:
            break;
    }

    if (has_slus_sid) {
        switch (slus_sid) {
            case 0u:
                return TK_WS_BACKDROP_TITLE_MAIN;

            case 1u:
            case 2u:
            case 3u:
            case 8u:
            case 24u:
                return TK_WS_BACKDROP_CHAR_SELECT_4BAY;

            case 7u:
                /* SLUS_007.52 0x801A4890: build_vs_bg(2, player_slot + 6):
                 * P1(0)->var6, P4(3)->var9 => tl_br; P2(1)->var7, P3(2)->var8 => tr_bl. */
                return (slus_practice_slot == 1u || slus_practice_slot == 2u)
                           ? TK_WS_BACKDROP_CHAR_SELECT_PRACTICE_TR_BL
                           : TK_WS_BACKDROP_CHAR_SELECT_PRACTICE_TL_BR;

            /* SID 6 (Pre-Match Fire Wipe) and SID 21/34 (FMVs) stay pure #000000. */
            case 6u:
            case 21u:
            case 34u:
                return TK_WS_BACKDROP_NONE;

            /* ALL GENERIC.SPR vault menus (CPU Chars, Team, Options, Controls, Audio,
             * MemCard/Load Data, Records, Auto-Save, Pad Select, Arena Select, Style, Other, Movies). */
            case 4u:
            case 5u:
            case 9u:
            case 10u:
            case 11u:
            case 12u:
            case 13u:
            case 14u:
            case 15u:
            case 16u:
            case 17u:
            case 18u:
            case 19u:
            case 20u:
            case 22u:
            case 23u:
            case 25u:
            case 26u:
            case 27u:
            case 28u:
            case 29u:
            case 30u:
            case 31u:
            case 32u:
            case 33u:
                return TK_WS_BACKDROP_GENERIC_VAULT;

            default:
                if (slus_bg_bank == 1u) return TK_WS_BACKDROP_TITLE_MAIN;
                if (slus_bg_bank == 2u) return TK_WS_BACKDROP_CHAR_SELECT_4BAY;
                if (slus_bg_bank == 3u) return TK_WS_BACKDROP_GENERIC_VAULT;
                break;
        }
    }

    /* Scene-ID fallback when SLUS_007.52 screen_id is unavailable. */
    switch (scene_id) {
        case TK_SCENE_TITLE:
        case TK_SCENE_MAIN_MENU:
            return TK_WS_BACKDROP_TITLE_MAIN;
        case TK_SCENE_CHAR_SELECT:
            return TK_WS_BACKDROP_CHAR_SELECT_4BAY;
        case TK_SCENE_MODE_SELECT:
        case TK_SCENE_ARENA_SELECT:
        case TK_SCENE_OPTIONS:
        case TK_SCENE_CONTROLS_DIAGRAM:
        case TK_SCENE_MEMCARD:
        case TK_SCENE_CONTINUE:
            return TK_WS_BACKDROP_GENERIC_VAULT;
        default:
            return TK_WS_BACKDROP_NONE;
    }
}

TkWsWingPolicyMode tk_ws_resolve_wing_mode(bool wide_on,
                                           const TkSceneClassification *cls,
                                           bool has_slus_sid,
                                           uint32_t slus_sid,
                                           bool has_loaded_wing_texture) {
    TkSceneId scene_id;

    if (!wide_on)
        return TK_WS_WING_MODE_NONE;

    if (!cls)
        return TK_WS_WING_MODE_PURE_BLACK;

    /* SID 6 (Pre-Match Fire Wipe) and SID 21/34 (FMV handoff) are ALWAYS pure black. */
    if (has_slus_sid && (slus_sid == 6u || slus_sid == 21u || slus_sid == 34u))
        return TK_WS_WING_MODE_PURE_BLACK;

    scene_id = cls->primary_scene;

    /* Native-wide 3D arenas & in-game pause render true wide geometry (no 4:3 wings). */
    if (cls->effective_strategy == TK_WIDE_STRATEGY_NATIVE_3D_WORLD ||
        cls->effective_strategy == TK_WIDE_STRATEGY_MODAL_OVER_BASE) {
        return TK_WS_WING_MODE_NONE;
    }

    /* Pure-black screens: BIOS, UNKNOWN, WARNING/SWITCH/PIRACY, LOADING, MATCH, all 14 FMVs. */
    switch (scene_id) {
        case TK_SCENE_UNKNOWN:
        case TK_SCENE_BOOT_BIOS:
        case TK_SCENE_WARNING:
        case TK_SCENE_LOADING:
        case TK_SCENE_MATCH_RESULTS:
        case TK_SCENE_FMV_PARADOX:
        case TK_SCENE_FMV_VIRGIN:
        case TK_SCENE_FMV_CREDITS:
        case TK_SCENE_FMV_ENDING:
            return TK_WS_WING_MODE_PURE_BLACK;

        case TK_SCENE_GAME_OVER:
            return TK_WS_WING_MODE_SEAMLESS_EDGE;

        default:
            break;
    }

    /* Textured 512x480i SLUS_007.52 2D menus: prefer outpainted wing atlas,
     * falling back cleanly to C1 seamless edge diffusion when PNG is absent. */
    if (cls->effective_strategy == TK_WIDE_STRATEGY_RECOMPOSED_2D_UI) {
        return has_loaded_wing_texture
                   ? TK_WS_WING_MODE_TEXTURE
                   : TK_WS_WING_MODE_SEAMLESS_EDGE;
    }

    return TK_WS_WING_MODE_PURE_BLACK;
}

static FILE *tk_ws_fopen_utf8(const char *path, const char *mode) {
    if (!path || !path[0] || !mode || !mode[0]) return NULL;
#if defined(_WIN32)
    {
        wchar_t wpath[1024];
        wchar_t wmode[16];
        int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1,
                                     wpath, (int)(sizeof(wpath) / sizeof(wpath[0])));
        if (wn > 0) {
            size_t mi = 0u;
            while (mode[mi] && mi + 1u < (sizeof(wmode) / sizeof(wmode[0]))) {
                wmode[mi] = (wchar_t)(unsigned char)mode[mi];
                ++mi;
            }
            wmode[mi] = L'\0';
            return _wfopen(wpath, wmode);
        }
    }
#endif
    return fopen(path, mode);
}

static bool tk_ws_file_readable(const char *path) {
    FILE *f;
    if (!path || !path[0]) return false;
    f = tk_ws_fopen_utf8(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

static void tk_ws_strip_trailing_slashes(char *path) {
    size_t n;
    if (!path) return;
    n = strlen(path);
    while (n > 1u && (path[n - 1u] == '/' || path[n - 1u] == '\\')) {
        /* Preserve Windows drive root like "C:\\". */
        if (n == 3u && path[1] == ':')
            break;
        path[--n] = '\0';
    }
}

static bool tk_ws_get_exe_dir(char *out_dir, size_t out_cap) {
    char buf[1024];
    char *last_slash = NULL;
    char *p;

    if (!out_dir || out_cap < 2u) return false;
    out_dir[0] = '\0';
    buf[0] = '\0';

#if defined(_WIN32)
    {
        wchar_t wbuf[1024];
        DWORD wn = GetModuleFileNameW(NULL, wbuf, (DWORD)(sizeof(wbuf) / sizeof(wbuf[0]) - 1u));
        int n;
        if (wn == 0u || wn >= (DWORD)(sizeof(wbuf) / sizeof(wbuf[0]) - 1u))
            return false;
        wbuf[wn] = L'\0';
        n = WideCharToMultiByte(CP_UTF8, 0, wbuf, (int)wn,
                                buf, (int)(sizeof(buf) - 1u), NULL, NULL);
        if (n <= 0 || (size_t)n >= sizeof(buf))
            return false;
        buf[n] = '\0';
    }
#elif defined(__APPLE__)
    {
        uint32_t sz = (uint32_t)(sizeof(buf) - 1u);
        if (_NSGetExecutablePath(buf, &sz) != 0)
            return false;
        buf[sizeof(buf) - 1u] = '\0';
    }
#else
    {
        ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1u);
        if (n <= 0 || (size_t)n >= sizeof(buf) - 1u)
            return false;
        buf[n] = '\0';
    }
#endif

    for (p = buf; *p; ++p) {
        if (*p == '/' || *p == '\\')
            last_slash = p;
    }
    if (!last_slash || last_slash == buf)
        return false;
    *last_slash = '\0';
    tk_ws_strip_trailing_slashes(buf);
    if (strlen(buf) + 1u > out_cap)
        return false;
    memcpy(out_dir, buf, strlen(buf) + 1u);
    return true;
}

bool tk_ws_find_wing_png_path(const char *backdrop_id,
                              char *out_path,
                              size_t out_cap) {
    char cand[1024];
    char exe_dir[768];
    const char *data_dir;
    int n;

    if (!backdrop_id || !backdrop_id[0] || !out_path || out_cap < 2u)
        return false;
    out_path[0] = '\0';

    /* 1. $TK_DATA_DIR/assets/widescreen_menus/<id>_wings.png */
    data_dir = getenv("TK_DATA_DIR");
    if (data_dir && data_dir[0]) {
        char base[768];
        size_t len = strlen(data_dir);
        if (len < sizeof(base)) {
            memcpy(base, data_dir, len + 1u);
            tk_ws_strip_trailing_slashes(base);
            n = snprintf(cand, sizeof(cand), "%s/assets/widescreen_menus/%s_wings.png",
                         base, backdrop_id);
            if (n > 0 && (size_t)n < sizeof(cand) && tk_ws_file_readable(cand)) {
                if ((size_t)n + 1u <= out_cap) {
                    memcpy(out_path, cand, (size_t)n + 1u);
                    return true;
                }
            }
        }
    }

    /* 2. <exe_dir>/assets/widescreen_menus/<id>_wings.png
     * 3. <exe_dir>/../assets/widescreen_menus/<id>_wings.png */
    if (tk_ws_get_exe_dir(exe_dir, sizeof(exe_dir))) {
        n = snprintf(cand, sizeof(cand), "%s/assets/widescreen_menus/%s_wings.png",
                     exe_dir, backdrop_id);
        if (n > 0 && (size_t)n < sizeof(cand) && tk_ws_file_readable(cand)) {
            if ((size_t)n + 1u <= out_cap) {
                memcpy(out_path, cand, (size_t)n + 1u);
                return true;
            }
        }

        n = snprintf(cand, sizeof(cand), "%s/../assets/widescreen_menus/%s_wings.png",
                     exe_dir, backdrop_id);
        if (n > 0 && (size_t)n < sizeof(cand) && tk_ws_file_readable(cand)) {
            if ((size_t)n + 1u <= out_cap) {
                memcpy(out_path, cand, (size_t)n + 1u);
                return true;
            }
        }
    }

    /* 4. assets/widescreen_menus/<id>_wings.png */
    n = snprintf(cand, sizeof(cand), "assets/widescreen_menus/%s_wings.png", backdrop_id);
    if (n > 0 && (size_t)n < sizeof(cand) && tk_ws_file_readable(cand)) {
        if ((size_t)n + 1u <= out_cap) {
            memcpy(out_path, cand, (size_t)n + 1u);
            return true;
        }
    }

    /* 5. work/widescreen-outpaint/packed/<id>_wings.png (dev convenience) */
    n = snprintf(cand, sizeof(cand), "work/widescreen-outpaint/packed/%s_wings.png", backdrop_id);
    if (n > 0 && (size_t)n < sizeof(cand) && tk_ws_file_readable(cand)) {
        if ((size_t)n + 1u <= out_cap) {
            memcpy(out_path, cand, (size_t)n + 1u);
            return true;
        }
    }

    return false;
}

bool tk_ws_parse_game_toml_aspect_text(const char *toml_text,
                                       TkWsAspectSelection *out_sel) {
    const char *p = toml_text;
    bool in_video = false;

    if (!toml_text || !out_sel) return false;

    while (*p) {
        const char *line_start = p;
        const char *line_end;
        const char *s;

        while (*p && *p != '\n' && *p != '\r')
            ++p;
        line_end = p;
        while (*p == '\r' || *p == '\n')
            ++p;

        s = line_start;
        while (s < line_end && (*s == ' ' || *s == '\t'))
            ++s;
        if (s >= line_end || *s == '#')
            continue;

        if (*s == '[') {
            const char *sec_s = s + 1;
            const char *sec_e;
            while (sec_s < line_end && (*sec_s == ' ' || *sec_s == '\t'))
                ++sec_s;
            sec_e = sec_s;
            while (sec_e < line_end && *sec_e != ']' && *sec_e != ' ' && *sec_e != '\t')
                ++sec_e;
            in_video = ((size_t)(sec_e - sec_s) == 5u &&
                        memcmp(sec_s, "video", 5u) == 0);
            continue;
        }

        if (!in_video)
            continue;

        /* Match key "aspect_ratio" followed by whitespace and '='. */
        if ((size_t)(line_end - s) >= 12u && memcmp(s, "aspect_ratio", 12u) == 0) {
            const char *q = s + 12;
            char val[32];
            size_t vi = 0u;
            char quote = '\0';

            while (q < line_end && (*q == ' ' || *q == '\t'))
                ++q;
            if (q >= line_end || *q != '=')
                continue;
            ++q;
            while (q < line_end && (*q == ' ' || *q == '\t'))
                ++q;
            if (q >= line_end)
                continue;
            if (*q == '"' || *q == '\'') {
                quote = *q++;
            }
            while (q < line_end && vi + 1u < sizeof(val)) {
                if (quote) {
                    if (*q == quote) break;
                } else {
                    if (*q == ' ' || *q == '\t' || *q == '#') break;
                }
                val[vi++] = *q++;
            }
            val[vi] = '\0';
            if (vi > 0u) {
                *out_sel = tk_ws_parse_aspect_option(val);
                return true;
            }
        }
    }

    return false;
}

bool tk_ws_read_game_toml_aspect(const char *toml_path,
                                 TkWsAspectSelection *out_sel) {
    FILE *f;
    long sz;
    char *buf;
    size_t got;
    bool ok;

    if (!toml_path || !toml_path[0] || !out_sel)
        return false;
    f = tk_ws_fopen_utf8(toml_path, "rb");
    if (!f) return false;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return false;
    }
    sz = ftell(f);
    if (sz <= 0 || sz > 262144L) {
        fclose(f);
        return false;
    }
    rewind(f);
    buf = (char *)malloc((size_t)sz + 1u);
    if (!buf) {
        fclose(f);
        return false;
    }
    got = fread(buf, 1u, (size_t)sz, f);
    fclose(f);
    buf[got] = '\0';
    ok = tk_ws_parse_game_toml_aspect_text(buf, out_sel);
    free(buf);
    return ok;
}

/* ============================================================================
 * 5C. Live SLUS_007.52 VRAM Fire Atlas Decoder & Wing Wipe Transition Machine
 * ============================================================================ */

bool tk_ws_decode_slus_fire_atlas_from_vram(const uint16_t *vram_1024x512,
                                            uint8_t *out_rgba,
                                            size_t out_bytes,
                                            uint64_t *out_hash) {
    const uint16_t *clut;
    uint32_t idx, y, x;
    uint32_t non_zero_pixels = 0u;
    uint64_t hash = 14695981039346656037ULL;
    size_t i;

    if (out_hash) *out_hash = 0ULL;
    if (!vram_1024x512 || !out_rgba || out_bytes < TK_WS_BOOT_FIRE_ATLAS_BYTES)
        return false;

    /* Zero-fill full 512x176 atlas (ensures cell 15 at col=3,row=3 stays transparent). */
    memset(out_rgba, 0, TK_WS_BOOT_FIRE_ATLAS_BYTES);

    /* CLUT sits at VRAM row 480, halfword columns 768..1023 (256 16-bit entries). */
    clut = vram_1024x512 + 480u * 1024u + 768u;

    for (idx = 0u; idx < 15u; ++idx) {
        const uint32_t col = idx & 3u;
        const uint32_t row = idx >> 2;
        const uint32_t vx = 768u + col * 64u;
        const uint32_t vy = row * 44u;
        const uint32_t dst_x0 = col * 128u;
        const uint32_t dst_y0 = row * 44u;

        for (y = 0u; y < 44u; ++y) {
            const uint16_t *vrow = vram_1024x512 + (vy + y) * 1024u + vx;
            uint8_t *drow = out_rgba + ((dst_y0 + y) * TK_WS_BOOT_FIRE_ATLAS_W + dst_x0) * 4u;

            for (x = 0u; x < 128u; ++x) {
                uint16_t w = vrow[x >> 1];
                uint8_t pal_idx = (x & 1u) ? (uint8_t)(w >> 8) : (uint8_t)(w & 0xFFu);
                uint16_t c = clut[pal_idx];
                uint8_t *dst = drow + x * 4u;

                if (c == 0x0000u) {
                    dst[0] = 0u;
                    dst[1] = 0u;
                    dst[2] = 0u;
                    dst[3] = 0u;
                } else {
                    uint8_t r5 = (uint8_t)((c >> 0) & 0x1Fu);
                    uint8_t g5 = (uint8_t)((c >> 5) & 0x1Fu);
                    uint8_t b5 = (uint8_t)((c >> 10) & 0x1Fu);
                    dst[0] = (uint8_t)((r5 << 3) | (r5 >> 2));
                    dst[1] = (uint8_t)((g5 << 3) | (g5 >> 2));
                    dst[2] = (uint8_t)((b5 << 3) | (b5 >> 2));
                    /* Encode exact PS1 STP bit: 128 = STP additive B+F, 255 = opaque. */
                    dst[3] = (c & 0x8000u) ? 128u : 255u;
                    if ((c & 0x7FFFu) != 0u)
                        non_zero_pixels++;
                }
            }
        }
    }

    for (i = 0u; i < TK_WS_BOOT_FIRE_ATLAS_BYTES; ++i) {
        hash ^= (uint64_t)out_rgba[i];
        hash *= 1099511628211ULL;
    }
    if (out_hash) *out_hash = hash;

    return non_zero_pixels > 0u;
}

/* The title's fire stands tallest in the outer columns of its frames, and so it frames the 4:3 page. The sides
 * begin with those columns and went on with the same frame turned round, which put two pillars of fire into the
 * middle of a wide screen. Beside the picture the flames keep the height of its edge instead, and rise a little to
 * the rim: the columns at the join stay as they are, the others are drawn up above their white foot, now more, now
 * less, and two copies of the tall flame, some frames later in the loop, lead over from the one to the other.
 * In place, on what the decoder above has written. */
void tk_ws_raise_side_flames(uint8_t *rgba) {
    enum { CELL_W = 128, CELL_H = 44, FRAMES = 15, JOIN = 13, TALL = 14, FOOT = 6, COPIES = 2 };
    static const struct { int x, later, lower, turned; } copy[COPIES] = { { 10, 4, 3, 1 }, { 20, 9, 1, 0 } };
    static uint8_t tall[FRAMES][CELL_H][TALL][4], cell[CELL_H][CELL_W][4];      /* emulation thread only */
    const size_t pitch = TK_WS_BOOT_FIRE_ATLAS_W * 4u;
    float height[CELL_W] = { 0 }, mean[CELL_W], grow[CELL_W], edge = 0.0f;
    int f, x, y, i, k, c;
    if (!rgba) return;
#define CELL_AT(f, x, y) (rgba + (size_t)(((f) >> 2) * CELL_H + (y)) * pitch + (size_t)(((f) & 3) * CELL_W + (x)) * 4u)

    for (f = 0; f < FRAMES; ++f)
        for (x = 0; x < CELL_W; ++x) {
            for (y = 0; y < CELL_H; ++y) {
                const uint8_t *t = CELL_AT(f, x, y);
                if (t[0] + t[1] + t[2] > 200) break;
            }
            height[x] += (float)(CELL_H - y) / FRAMES;
        }
    for (x = 0; x < CELL_W; ++x) {
        for (mean[x] = 0.0f, i = -4; i <= 4; ++i)
            mean[x] += height[x + i < 0 ? 0 : x + i >= CELL_W ? CELL_W - 1 : x + i] / 9.0f;
        if (x < JOIN) edge += mean[x] / JOIN;
    }
    for (x = 0; x < CELL_W; ++x) {
        const float away = x < JOIN ? 0.0f : (float)(x - JOIN);
        const float want = edge * (0.94f + 0.16f * (away < 30.0f ? away / 30.0f : 1.0f)
                                         + 0.14f * (away < 20.0f ? away / 20.0f : 1.0f) * sinf((float)x * 0.33f + 1.0f));
        grow[x] = x < JOIN || mean[x] < 1.0f ? 1.0f : want / mean[x];
        if (grow[x] < 1.0f) grow[x] = 1.0f;
        if (grow[x] > 3.6f) grow[x] = 3.6f;
        if (x < JOIN + 9) grow[x] = 1.0f + (grow[x] - 1.0f) * (float)(x < JOIN ? 0 : x - JOIN + 1) / 10.0f;
    }
    for (f = 0; f < FRAMES; ++f)
        for (y = 0; y < CELL_H; ++y) memcpy(tall[f][y], CELL_AT(f, 0, y), sizeof(tall[f][y]));

    for (f = 0; f < FRAMES; ++f) {
        for (y = 0; y < CELL_H; ++y)
            for (x = 0; x < CELL_W; ++x) {
                const float up_from_foot = (float)(CELL_H - y) - 0.5f - (float)FOOT;
                const float from = up_from_foot <= 0.0f ? (float)y : (float)(CELL_H - FOOT) - 0.5f - up_from_foot / grow[x] + 0.0001f;
                const int a = (int)from, b = a + 1 < CELL_H ? a + 1 : a;
                const float w = grow[x] > 1.0f ? from - (float)a : 0.0f;
                const uint8_t *up = CELL_AT(f, x, a), *down = CELL_AT(f, x, b);
                for (c = 0; c < 3; ++c) cell[y][x][c] = (uint8_t)((float)up[c] * (1.0f - w) + (float)down[c] * w + 0.5f);
                cell[y][x][3] = w > 0.0f && down[3] > up[3] ? down[3] : up[3];
            }
        for (k = 0; k < COPIES; ++k)
            for (y = copy[k].lower; y < CELL_H; ++y)
                for (i = 0; i < TALL; ++i) {
                    const uint8_t *t = tall[(f + copy[k].later) % FRAMES][y - copy[k].lower][copy[k].turned ? TALL - 1 - i : i];
                    const int in = i + 1 < TALL - i ? i + 1 : TALL - i, full = in < 3 ? in : 3;       /* thirds, at both ends */
                    uint8_t *d = cell[y][copy[k].x + i];
                    if (!t[3]) continue;
                    for (c = 0; c < 3; ++c) if (t[c] * full / 3 > d[c]) d[c] = (uint8_t)(t[c] * full / 3);
                    if (t[3] > d[3]) d[3] = t[3];
                }
        for (y = 0; y < CELL_H; ++y) memcpy(CELL_AT(f, 0, y), cell[y], sizeof(cell[y]));
    }
#undef CELL_AT
}

void tk_ws_wing_transition_reset(TkWsWingTransitionState *st) {
    if (!st) return;
    st->settled_backdrop = TK_WS_BACKDROP_NONE;
    st->wipe_prev_backdrop = TK_WS_BACKDROP_NONE;
    st->wipe_active = false;
    st->prev_had_idle_fire = false;
    st->wipe_ot_frames = 0u;
    st->settle_hold_ots = 0u;
}

void tk_ws_wing_transition_update(TkWsWingTransitionState *st,
                                  bool wide_on,
                                  bool slus_active,
                                  const TkSceneClassification *cls,
                                  bool has_slus_sid,
                                  uint32_t slus_sid,
                                  TkWsBackdropId resolved_cur_backdrop,
                                  bool cur_tex_loaded,
                                  bool prev_tex_loaded,
                                  uint32_t wipe_mode,
                                  int32_t fire_wipe_y,
                                  uint32_t disp_h,
                                  const TkWsSlusFireSnapshot *fire_snap,
                                  TkWsWingTransitionResult *out_res) {
    TkWsWingTransitionResult res;
    TkWsSlusFireSnapshot snap;
    int32_t eff_disp_h;
    bool is_blackout_target;
    TkWsBackdropId cur_backdrop;
    TkWsBackdropId prev_backdrop;
    bool wipe_now;
    bool cur_has_tex;
    bool prev_has_tex;
    bool need_fx;

    memset(&res, 0, sizeof(res));
    res.fire_mirror = 1;
    res.luma_lock_max_y = 0.92f;

    if (!wide_on) {
        if (st) tk_ws_wing_transition_reset(st);
        res.effective_mode = TK_WS_WING_MODE_NONE;
        if (out_res) *out_res = res;
        return;
    }

    if (!slus_active) {
        TkWsWingPolicyMode mode;
        /* Entering BIOS, direct-VRAM stills, MDEC FMVs, or GAME.EXE 3D resets
         * settled_backdrop to NONE so returning to menus never flashes an old wing. */
        if (st) tk_ws_wing_transition_reset(st);
        mode = tk_ws_resolve_wing_mode(wide_on, cls, false, 0u, cur_tex_loaded);
        res.effective_mode = mode;
        res.cur_backdrop = (mode == TK_WS_WING_MODE_TEXTURE)
                               ? resolved_cur_backdrop
                               : TK_WS_BACKDROP_NONE;
        res.prev_backdrop = TK_WS_BACKDROP_NONE;
        res.fx_active = false;
        if (out_res) *out_res = res;
        return;
    }

    if (fire_snap) {
        snap = *fire_snap;
    } else {
        memset(&snap, 0, sizeof(snap));
        snap.wipe_clip_y = -1;

        /* CD-read / VBlank-only pause between SLUS screens (no fresh OT yet):
         * VRAM still displays the outgoing settled screen, so NEVER prematurely
         * snap the outer wings or overwrite settled_backdrop before the new
         * screen submits its first OT (which launches the vertical fire wipe). */
        if (st && !st->wipe_active && st->settled_backdrop != TK_WS_BACKDROP_NONE) {
            res.cur_backdrop = st->settled_backdrop;
            res.prev_backdrop = TK_WS_BACKDROP_NONE;
            res.fx_active = false;
            res.effective_mode = prev_tex_loaded
                                     ? TK_WS_WING_MODE_TEXTURE
                                     : TK_WS_WING_MODE_SEAMLESS_EDGE;
            if (out_res) *out_res = res;
            return;
        }
    }

    eff_disp_h = (disp_h > 0u) ? (int32_t)disp_h : 480;

    /* SID 6 (Pre-Match), SID 21 (Credits), SID 34 (Endings), and SID 23 (wipe_mode==1)
     * wipe into pure #000000 black below the flame curtain. */
    is_blackout_target = (wipe_mode == 1u) ||
                         (has_slus_sid && (slus_sid == 6u || slus_sid == 21u || slus_sid == 34u));
    cur_backdrop = is_blackout_target ? TK_WS_BACKDROP_NONE : resolved_cur_backdrop;

    /* False-positive-free active wipe predicate:
     *   - Steady Main Menu (cold boot fire_wipe_y=0 or post-wipe -160, wipe_mode=0,
     *     Fire[0..1] only, no lower fire, no DR_AREA clip) => wipe_now = false!
     *   - Active wipe entry (fire_wipe_y in [disp_h .. disp_h+132], e.g. 600..480)
     *     or sweeping (has_lower_fire / has_wipe_clip) or blackout wipe_mode==1
     *     while any flame is visible => wipe_now = true! */
    wipe_now = snap.has_lower_fire ||
               snap.has_wipe_clip ||
               (snap.has_any_fire &&
                (wipe_mode == 1u ||
                 (fire_wipe_y >= eff_disp_h && fire_wipe_y <= eff_disp_h + 132)));

    if (st && st->wipe_active) {
        /* Once a vertical fire wipe is underway, keep it active until the flame
         * curtain actually clears the top of the screen (g_fire_wipe_y <= -66),
         * so transient single-frame pauses never drop prev_backdrop or reset burn! */
        if (fire_wipe_y > -66 && fire_wipe_y <= eff_disp_h + 132) {
            wipe_now = true;
        }
    }

    cur_has_tex = (cur_backdrop != TK_WS_BACKDROP_NONE) && cur_tex_loaded;

    if (st) {
        if (wipe_now) {
            if (!st->wipe_active) {
                st->wipe_prev_backdrop = st->settled_backdrop;
                st->wipe_active = true;
                st->settle_hold_ots = 0u;
                st->wipe_ot_frames = st->prev_had_idle_fire ? 1u : 0u;
            } else if (fire_snap && st->wipe_ot_frames < 36u) {
                st->wipe_ot_frames++;
            }
        } else {
            if (st->wipe_active) {
                /* Fire wipe just finished: settle immediately on the incoming screen. */
                st->wipe_active = false;
                st->wipe_prev_backdrop = TK_WS_BACKDROP_NONE;
                st->wipe_ot_frames = 0u;
                st->settle_hold_ots = 0u;
                st->settled_backdrop = cur_backdrop;
            } else if (cur_backdrop != st->settled_backdrop &&
                       st->settled_backdrop != TK_WS_BACKDROP_NONE &&
                       st->settle_hold_ots < 2u) {
                /* Guard against 1-2 pre-wipe OTs after g_front_screen_id flips before
                 * 0x801A40C4 activates Fire[0..3]: hold settled outgoing wings. */
                st->settle_hold_ots++;
                cur_backdrop = st->settled_backdrop;
                cur_has_tex = prev_tex_loaded;
                is_blackout_target = false;
            } else {
                st->settle_hold_ots = 0u;
                st->settled_backdrop = cur_backdrop;
            }
            st->prev_had_idle_fire = snap.has_any_fire;
        }
    }

    prev_backdrop = (wipe_now && st) ? st->wipe_prev_backdrop : TK_WS_BACKDROP_NONE;
    prev_has_tex = wipe_now && (prev_backdrop != TK_WS_BACKDROP_NONE) && prev_tex_loaded;
    need_fx = wipe_now || snap.has_any_fire;

    res.cur_backdrop = cur_backdrop;
    res.prev_backdrop = prev_backdrop;
    res.wipe_accum_frames = (wipe_now && st) ? (int)st->wipe_ot_frames : 0;

    if (!need_fx) {
        res.fx_active = false;
        if (is_blackout_target) {
            res.effective_mode = TK_WS_WING_MODE_PURE_BLACK;
        } else {
            res.effective_mode = tk_ws_resolve_wing_mode(wide_on, cls,
                                                         has_slus_sid, slus_sid,
                                                         cur_has_tex);
        }
        if (out_res) *out_res = res;
        return;
    }

    res.fx_active = true;
    res.wipe_active = wipe_now ? 1 : 0;
    if (wipe_now) {
        int32_t eff_y = (wipe_mode == 0u && snap.has_wipe_clip && snap.wipe_clip_y >= 0)
                            ? snap.wipe_clip_y
                            : fire_wipe_y;
        float wy = (float)eff_y / (float)eff_disp_h;
        if (wy < 0.0f) wy = 0.0f;
        if (wy > 1.0f) wy = 1.0f;
        res.wipe_y = wy;
    } else {
        res.wipe_y = 0.0f;
    }

    res.prev_is_black = prev_has_tex ? 0 : 1;
    res.cur_is_black  = cur_has_tex ? 0 : 1;
    res.fire_mirror   = 1;

    if (wipe_now) {
        /* Lock fade = 1.0 during vertical wipes so brightness never jumps. */
        res.luma_lock_max_y = 0.0f;
    } else if (snap.has_any_fire) {
        /* Sample seam luma strictly above the rising flames (eliminates fire flicker). */
        float min_y0 = 1.0f;
        bool found_upper = false;
        if (snap.left_upper.active) {
            min_y0 = snap.left_upper.y0;
            found_upper = true;
        }
        if (snap.right_upper.active && (!found_upper || snap.right_upper.y0 < min_y0)) {
            min_y0 = snap.right_upper.y0;
            found_upper = true;
        }
        res.luma_lock_max_y = (found_upper && min_y0 > 0.20f) ? (min_y0 - 0.04f) : 0.0f;
    } else {
        res.luma_lock_max_y = 0.92f;
    }

    res.left_layers[0]  = snap.left_upper;
    res.left_layers[1]  = snap.left_lower;
    res.right_layers[0] = snap.right_upper;
    res.right_layers[1] = snap.right_lower;

    if (wipe_now) {
        if (!res.prev_is_black || !res.cur_is_black) {
            /* Keep TEXTURE mode active across menu->blackout and black->menu wipes so
             * the textured side renders cleanly alongside pure #000000 and flames! */
            res.effective_mode = TK_WS_WING_MODE_TEXTURE;
        } else if (cur_backdrop == TK_WS_BACKDROP_NONE) {
            /* Pure black on both sides + trailing flames (shader mode 4). */
            res.effective_mode = TK_WS_WING_MODE_PURE_BLACK;
        } else {
            res.effective_mode = TK_WS_WING_MODE_SEAMLESS_EDGE;
        }
    } else {
        res.effective_mode = is_blackout_target
                                 ? TK_WS_WING_MODE_PURE_BLACK
                                 : tk_ws_resolve_wing_mode(wide_on, cls,
                                                           has_slus_sid, slus_sid,
                                                           cur_has_tex);
    }

    if (out_res) *out_res = res;
}

/* ============================================================================
 * 6. Live psxrecomp Runtime Plugin (2-Pass OT, 35-SID, Present-Pass Wings)
 * ============================================================================ */

#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE

/* Emulation-thread state */
static int s_plugin_enabled = 0;
static TkWsAspectSelection s_aspect_mode = TK_WS_ASPECT_FAITHFUL_4_3;
static TkSceneClassifier s_classifier;
static int s_preflight_attempted = 0;
static int s_preflight_passed = 0;
static uint32_t s_vblank_counter = 0u;

/* Live game-hook signals (updated on emulation thread) */
static TkProgramImageId s_last_hook_image = TK_IMAGE_UNKNOWN;
static uint32_t s_last_hook_vblank = 0u;
static uint32_t s_last_still_fid = 0u;
static uint32_t s_last_still_vblank = 0u;
static bool s_loading_still_active = false;
/* Fast Loading: black in place of the loading picture, until the program that follows draws a page. */
static uint32_t s_cover_since = 0u;     /* the vblank it began in, + 1; 0: there is none */
static bool s_quit_page = false, s_quit_asked = false;     /* the pause shows CONFIRM QUIT; and its button was seen up since */
static uint32_t s_leave_since = 0u;     /* as s_cover_since: YES was pressed there. The game waits for the button to come up again, then goes black */
#define TK_WS_COVER_LONGEST 300u        /* a load that takes 5 s after all shows its picture */
static uint32_t s_last_movie_fid = 0u;
static uint32_t s_page_list_vblank = 0u;    /* when the last full list came; 0: a film or a reset since */
static uint32_t s_last_movie_vblank = 0u;
static uint32_t s_last_pause_vblank = 0u;
static bool s_pause_overlay_latched = false;
static uint32_t s_last_ot_vblank = 0u;
static uint32_t s_last_ot_head = 0u;
static TkWsOtPassSummary s_last_ot_summary;
static int s_was_holding_retained = 0;

/* Live SLUS_007.52 front-end screen telemetry (updated on emulation thread) */
static bool s_last_slus_sid_valid = false;
static uint32_t s_last_slus_sid = 0u;
static uint32_t s_last_slus_bg_bank = 0u;
static uint32_t s_last_slus_practice_slot = 0u;
static bool s_last_slus_menu_active = false;

/* Live SLUS_007.52 OT fire snapshot & outgoing/incoming wing transition state */
static TkWsSlusFireSnapshot s_last_fire_snap;
static bool s_last_fire_snap_valid = false;
static uint32_t s_last_fire_snap_vblank = 0u;
static TkWsWingTransitionState s_wing_tx;
static TkWsWingTransitionState s_fire_tx;   /* the same wipe, followed for tk_menu_render in every aspect */

static bool s_21_9_takes_window = false;
static bool tk_ws_window_is_21_9_class(void);
static uint64_t s_uploaded_wing_gen = 0u;
static uint64_t s_uploaded_prev_wing_gen = 0u;

/* Cached live PS1 VRAM 15-frame fire atlas (512x176 RGBA8, emulation thread only). */
static uint8_t s_fx_atlas_rgba[TK_WS_BOOT_FIRE_ATLAS_BYTES];
static bool s_fx_atlas_need_recheck = true;
static uint64_t s_fx_atlas_hash = 0ULL;
static uint64_t s_fx_atlas_gen_seq = 0u;
static uint64_t s_uploaded_fx_atlas_gen = 0u;
static uint32_t s_fx_atlas_last_check_vb = 0u;

/* Cross-thread atomic telemetry snapshot published for tk_widescreen debug cmd */
static int s_pub_wing_mode = (int)TK_WS_WING_MODE_NONE;
static int s_pub_wing_backdrop = (int)TK_WS_BACKDROP_NONE;
static int s_pub_slus_sid = -1;
static int s_pub_wipe_active = 0;
static int s_pub_wipe_y = -1;
static int s_pub_fire_active = 0;
static int s_pub_prev_backdrop = (int)TK_WS_BACKDROP_NONE;

/* ---- The art beside the menus ---- */

/* Names the files once and says how much room the window has beside a page. A size that
 * changes from tick to tick (a window being dragged) is waited out. */
static void tk_ws_side_art_tick(void) {
    static bool named = false;
    static int room_w = 0, room_h = 0;
    static uint32_t since = 0u;
    static bool told = false;
    static int room_look = -1;
    static int sent_w = 0, sent_h = 0, sent_look = -1;
    /* Without the texture pack a page is 512 x 480 texels of 1998, and so is the art beside it:
     * squares, or smooth where the player's texture filter smooths the pages too (bilinear, xBR). */
    const int look = TK_ATOMIC_LOAD(&s_hd_pages) ? 2 : gr_texture_filter() & 1;
    int w, h = 0;

    if (!named) {
        char path[512], twin[512];
        int id;
        named = true;
        for (id = TK_WS_BACKDROP_NONE + 1; id < TK_WS_BACKDROP_COUNT; ++id) {
            if (tk_ws_find_wing_png_path(tk_ws_backdrop_id_name((TkWsBackdropId)id), path, sizeof(path)))
                tk_side_art_file(id, path, 0);
            else if (id == TK_WS_BACKDROP_CHAR_SELECT_PRACTICE_TR_BL &&     /* the other one's mirror image */
                     tk_ws_find_wing_png_path(tk_ws_backdrop_id_name(TK_WS_BACKDROP_CHAR_SELECT_PRACTICE_TL_BR),
                                              twin, sizeof(twin)))
                tk_side_art_file(id, twin, 1);
        }
    }
    w = gl_renderer_side_room(&h);
    if (w <= 0 || h <= 0) return;
    if (w != room_w || h != room_h || look != room_look) {
        room_w = w;
        room_h = h;
        room_look = look;
        since = s_vblank_counter;
        if (told) return;
    }
    if (!told || ((w != sent_w || h != sent_h || look != sent_look) &&
                  s_vblank_counter - since >= 20u)) {
        told = true;
        sent_w = w;
        sent_h = h;
        sent_look = look;
        tk_side_art_room(w, h, look == 2 ? 0 : 512, look == 2 ? 0 : 480, look == 1);
    }
}

/* ---- Verified USA Full Uncensored (1998-10-13) File ID / LBA Mapping ---- */

static uint64_t tk_hash_for_still_fid(uint32_t fid, uint32_t *out_flow_code) {
    uint32_t flow = TK_GUEST_STATE_UNKNOWN;
    const char *name = NULL;

    /* Verified against SLUS_007.52 CdlLOC table @ 0x801C9F68 & ISO-9660 TOC. */
    switch (fid) {
        case 0x142u: name = "SWITCH.PSX";   flow = TK_GUEST_STATE_WARNING;          break;
        case 0x143u: name = "LOADING.PSX";  flow = TK_GUEST_STATE_LOADING;          break;
        case 0x144u: name = "PIRACY.PSX";   flow = TK_GUEST_STATE_WARNING;          break;
        case 0x145u: name = "WARNING.PSX";  flow = TK_GUEST_STATE_WARNING;          break;
        case 0x146u: name = "MATCH.PSX";    flow = TK_GUEST_STATE_LOADING;          break;
        default: break;
    }

    if (out_flow_code) *out_flow_code = flow;
    return name ? tk_still_hash_name(name) : 0ULL;
}

static uint64_t tk_hash_for_movie_fid(uint32_t fid, uint32_t *out_flow_code) {
    uint32_t flow = TK_GUEST_STATE_UNKNOWN;
    const char *name = NULL;

    /* Verified against SLUS_007.52 movie table @ 0x801D3444 (indices 0..13). */
    switch (fid) {
        case 0x159u: name = "VIRGIN.STR";   flow = TK_GUEST_STATE_FMV_VIRGIN;  break;
        case 0x15Au: name = "PARADOX.STR";  flow = TK_GUEST_STATE_FMV_PARADOX; break;
        case 0x15Bu: name = "CREDITS.STR";  flow = TK_GUEST_STATE_FMV_CREDITS; break;
        case 0x15Cu: name = "KRIS.STR";     flow = TK_GUEST_STATE_FMV_PARADOX; break;
        case 0x0DDu: name = "TOR_NTSC.STR"; flow = TK_GUEST_STATE_FMV_ENDING;  break;
        case 0x0E9u: name = "ODD_NTSC.STR"; flow = TK_GUEST_STATE_FMV_ENDING;  break;
        case 0x0F4u: name = "DOC_NTSC.STR"; flow = TK_GUEST_STATE_FMV_ENDING;  break;
        case 0x0FEu: name = "DOM_NTSC.STR"; flow = TK_GUEST_STATE_FMV_ENDING;  break;
        case 0x108u: name = "APE_NTSC.STR"; flow = TK_GUEST_STATE_FMV_ENDING;  break;
        case 0x112u: name = "CAN_NTSC.STR"; flow = TK_GUEST_STATE_FMV_ENDING;  break;
        case 0x11Cu: name = "EVE_NTSC.STR"; flow = TK_GUEST_STATE_FMV_ENDING;  break;
        case 0x12Eu: name = "FIR_NTSC.STR"; flow = TK_GUEST_STATE_FMV_ENDING;  break;
        case 0x137u: name = "HAF_NTSC.STR"; flow = TK_GUEST_STATE_FMV_ENDING;  break;
        case 0x141u: name = "IMP_NTSC.STR"; flow = TK_GUEST_STATE_FMV_ENDING;  break;
        default: break;
    }

    if (out_flow_code) *out_flow_code = flow;
    return name ? tk_still_hash_name(name) : 0ULL;
}

static uint64_t tk_hash_for_cd_stream_lba(int lba, uint32_t *out_flow_code) {
    /* Verified USA Full Uncensored (1998-10-13) ISO TOC LBA ranges for all 14 STR files. */
    typedef struct TkStrLbaRange {
        int lo;
        int hi;
        const char *name;
        uint32_t flow;
    } TkStrLbaRange;
    static const TkStrLbaRange k_ranges[14] = {
        {   3077,   3077 +  8860, "TOR_NTSC.STR", TK_GUEST_STATE_FMV_ENDING  },
        {  12351,  12351 +  4799, "ODD_NTSC.STR", TK_GUEST_STATE_FMV_ENDING  },
        {  17528,  17528 +  4479, "DOC_NTSC.STR", TK_GUEST_STATE_FMV_ENDING  },
        {  22396,  22396 +  8500, "DOM_NTSC.STR", TK_GUEST_STATE_FMV_ENDING  },
        {  31277,  31277 +  4380, "APE_NTSC.STR", TK_GUEST_STATE_FMV_ENDING  },
        {  36052,  36052 +  6384, "CAN_NTSC.STR", TK_GUEST_STATE_FMV_ENDING  },
        {  42819,  42819 +  5250, "EVE_NTSC.STR", TK_GUEST_STATE_FMV_ENDING  },
        {  48642,  48642 +  3480, "FIR_NTSC.STR", TK_GUEST_STATE_FMV_ENDING  },
        {  52414,  52414 +  3936, "HAF_NTSC.STR", TK_GUEST_STATE_FMV_ENDING  },
        {  56734,  56734 +  5464, "IMP_NTSC.STR", TK_GUEST_STATE_FMV_ENDING  },
        {  63972,  63972 +  2510, "VIRGIN.STR",   TK_GUEST_STATE_FMV_VIRGIN  },
        {  66482,  66482 +  2776, "PARADOX.STR",  TK_GUEST_STATE_FMV_PARADOX },
        {  69258,  69258 + 45380, "CREDITS.STR",  TK_GUEST_STATE_FMV_CREDITS },
        { 114638, 114638 +  9000, "KRIS.STR",     TK_GUEST_STATE_FMV_PARADOX }
    };
    size_t i;
    if (out_flow_code) *out_flow_code = TK_GUEST_STATE_UNKNOWN;
    if (lba < 0) return 0ULL;
    for (i = 0u; i < 14u; ++i) {
        if (lba >= k_ranges[i].lo && lba < k_ranges[i].hi) {
            if (out_flow_code) *out_flow_code = k_ranges[i].flow;
            return tk_still_hash_name(k_ranges[i].name);
        }
    }
    return 0ULL;
}

static bool tk_main_exe_resident_in_ram(void) {
    /* Verify GAME.EXE PsyQ _ot_c DMA2 kick fingerprint at 0x8007D148. */
    return psx_mod_read_word(TK_WS_MAIN_OT_SUBMIT_ADDR)        == 0x3C030400u &&
           psx_mod_read_word(TK_WS_MAIN_OT_SUBMIT_ADDR + 12u)  == 0x34630002u &&
           psx_mod_read_word(TK_WS_MAIN_OT_SUBMIT_ADDR + 60u)  == 0x34630401u;
}

static bool tk_boot_exe_resident_in_ram(void) {
    /* Verify SLUS_007.52 PsyQ _ot_c DMA2 kick fingerprint at 0x801B60D0. */
    return psx_mod_read_word(TK_WS_BOOT_OT_SUBMIT_ADDR)        == 0x3C030400u &&
           psx_mod_read_word(TK_WS_BOOT_OT_SUBMIT_ADDR + 12u)  == 0x34630002u &&
           psx_mod_read_word(TK_WS_BOOT_OT_SUBMIT_ADDR + 60u)  == 0x34630401u;
}

static TkOverlayId tk_probe_active_overlay(bool has_3d_world) {
    uint32_t ovl_id;
    uint32_t mode;
    uint32_t killer_slot, k2, kill_loader_state, kill_move_id;

    if (!tk_main_exe_resident_in_ram())
        return TK_OVERLAY_NONE;

    ovl_id = psx_mod_read_word(TK_WS_OVERLAY_BASE_ADDR);
    mode   = psx_mod_read_word(TK_WS_HANDOFF_MODE_ADDR);

    if (ovl_id == 0x0Fu && mode == 3u)
        return TK_OVERLAY_PRACTICE;

    if (!has_3d_world)
        return TK_OVERLAY_NONE;

    /* The overlay and its slots stay behind after a finisher. */
    if (psx_mod_read_word(TK_WS_FINISHER_ACTIVE_ADDR) == 0u)
        return TK_OVERLAY_NONE;

    /* Corroborate K*.BIN kill overlays with active killer slot & kill loader/move state. */
    killer_slot       = psx_mod_read_word(TK_WS_KILL_P1_SLOT_ADDR);
    k2                = psx_mod_read_word(TK_WS_KILL_P2_SLOT_ADDR);
    kill_loader_state = psx_mod_read_word(TK_WS_KILL_LOADER_STATE_ADDR);
    kill_move_id      = psx_mod_read_word(TK_WS_ACTIVE_KILL_MOVE_ADDR);
    if (killer_slot >= 4u && k2 >= 4u && kill_loader_state == 0u && kill_move_id == 0u)
        return TK_OVERLAY_NONE;

    switch (ovl_id) {
        case 0x04u: return TK_OVERLAY_KILL_TORTURE;
        case 0x05u: return TK_OVERLAY_KILL_JESTER;
        case 0x06u: return TK_OVERLAY_KILL_DOMINA;
        case 0x07u: return TK_OVERLAY_KILL_DOCTOR;
        case 0x08u: return TK_OVERLAY_KILL_APE;
        case 0x09u: return TK_OVERLAY_KILL_IMP;
        case 0x0Au: return TK_OVERLAY_KILL_CONTORT;
        case 0x0Bu: return TK_OVERLAY_KILL_CANIBAL;
        case 0x0Cu: return TK_OVERLAY_KILL_DEMON;
        case 0x0Du: return TK_OVERLAY_KILL_HAFFHAFF;
        case 0x0Eu: return TK_OVERLAY_KILL_FIRE;
        default:    return TK_OVERLAY_NONE;
    }
}

static void tk_ws_run_live_preflight_if_needed(void) {
    const uint8_t *ram;
    uint32_t ram_bytes;

    if (!s_plugin_enabled || s_aspect_mode == TK_WS_ASPECT_FAITHFUL_4_3)
        return;

    if (!tk_main_exe_resident_in_ram()) {
        /* GAME.EXE not resident yet (still in BIOS or SLUS_007.52 boot EXE). */
        return;
    }

    if (s_preflight_attempted)
        return;

    s_preflight_attempted = 1;
    ram = memory_get_ram_ptr();
    ram_bytes = memory_get_ram_bytes();

    if (tk_ws_preflight_verify_cull_sites(ram, ram_bytes, true, &s_last_preflight)) {
        s_preflight_passed = 1;
        psx_mod_set_native_wide_projection_correction(1);
        psx_mod_counter_add("tk.ws.preflight_pass", 1u);
    } else {
        /* Fail-closed: disable projection correction if renderer bytes mismatch. */
        s_preflight_passed = 0;
        psx_mod_set_native_wide_projection_correction(0);
        psx_mod_counter_add("tk.ws.preflight_fail", 1u);
        fprintf(stderr, "[tk.widescreen] PREFLIGHT REJECTED: %s\n", s_last_preflight.message);
    }
}

static void tk_ws_clear_fire_snap(void) {
    memset(&s_last_fire_snap, 0, sizeof(s_last_fire_snap));
    s_last_fire_snap.wipe_clip_y = -1;
    s_last_fire_snap_valid = false;
}

static void tk_ws_reset_wing_fx_runtime_state(bool clear_gpu_textures) {
    s_uploaded_wing_gen = 0u;
    s_uploaded_prev_wing_gen = 0u;
    s_uploaded_fx_atlas_gen = 0u;
    s_fx_atlas_need_recheck = true;
    s_fx_atlas_hash = 0ULL;
    s_fx_atlas_last_check_vb = 0u;
    s_last_slus_menu_active = false;
    tk_ws_clear_fire_snap();
    s_last_fire_snap_vblank = 0u;
    tk_ws_wing_transition_reset(&s_wing_tx);
    tk_ws_wing_transition_reset(&s_fire_tx);
    tk_menu_leave();
    psx_mod_set_ws_wing_fx(NULL);
    if (clear_gpu_textures) {
        psx_mod_set_ws_wing_prev_texture(NULL, 0, 0, 0u);
        psx_mod_set_ws_wing_fx_texture(NULL, 0, 0, 0u);
    }
    TK_ATOMIC_STORE(&s_pub_wipe_active, 0);
    TK_ATOMIC_STORE(&s_pub_wipe_y, -1);
    TK_ATOMIC_STORE(&s_pub_fire_active, 0);
    TK_ATOMIC_STORE(&s_pub_prev_backdrop, (int)TK_WS_BACKDROP_NONE);
}

static void tk_ws_copy_fire_layer_to_mod(const TkWsSlusFireLayer *src,
                                         PsxModWingFxLayer *dst) {
    dst->active    = src->active;
    dst->y0        = src->y0;
    dst->y1        = src->y1;
    dst->frame_idx = src->frame_idx;
    dst->v_flip    = src->v_flip;
    dst->h_flip    = src->h_flip;
    dst->period    = src->period;
    dst->r         = src->r;
    dst->g         = src->g;
    dst->b         = src->b;
}

static void tk_ws_maybe_upload_slus_fire_atlas(void) {
    const uint16_t *vram;
    uint64_t h = 0ULL;

    if (s_uploaded_fx_atlas_gen != 0u && !s_fx_atlas_need_recheck &&
        (s_vblank_counter - s_fx_atlas_last_check_vb) < 60u) {
        return;
    }

    s_fx_atlas_last_check_vb = s_vblank_counter;
    vram = gpu_get_vram();
    if (!vram)
        return;

    if (tk_ws_decode_slus_fire_atlas_from_vram(vram, s_fx_atlas_rgba,
                                               sizeof(s_fx_atlas_rgba), &h)) {
        s_fx_atlas_need_recheck = false;
        if (s_uploaded_fx_atlas_gen == 0u || h != s_fx_atlas_hash) {
            uint64_t next_gen = ++s_fx_atlas_gen_seq;
            s_fx_atlas_hash = h;
            s_uploaded_fx_atlas_gen = next_gen;
            tk_ws_raise_side_flames(s_fx_atlas_rgba);
            psx_mod_set_ws_wing_fx_texture(s_fx_atlas_rgba,
                                           (int)TK_WS_BOOT_FIRE_ATLAS_W,
                                           (int)TK_WS_BOOT_FIRE_ATLAS_H,
                                           next_gen);
            psx_mod_counter_add("tk.ws.fx_atlas_uploaded", 1u);
        }
    }
}

/* Hands the front end's fire to the window-resolution layer (tk_menu_render.cpp). */
static void tk_ws_publish_menu_fire(const TkSceneClassification *cls, bool slus_active, bool is_fresh_ot,
                                    uint32_t wipe_mode, int32_t fire_wipe_y, uint32_t disp_h) {
    TkWsWingTransitionResult res;
    const TkWsSlusFireSnapshot *s = &s_last_fire_snap;
    const TkWsSlusFireLayer *l;
    TkMenuFire f;

    if (!slus_active) {
        tk_ws_wing_transition_reset(&s_fire_tx);
        tk_menu_leave();
        tk_front_leave();
        return;
    }
    if (!is_fresh_ot || !s_last_fire_snap_valid) return;
    tk_ws_wing_transition_update(&s_fire_tx, true, true, cls, s_last_slus_sid_valid, s_last_slus_sid,
                                 TK_WS_BACKDROP_NONE, false, false, wipe_mode, fire_wipe_y, disp_h, s, &res);
    memset(&f, 0, sizeof(f));
    l = s->left_upper.active ? &s->left_upper : &s->left_lower;
    f.wipe  = res.wipe_active;
    f.idle  = s->has_any_fire && !res.wipe_active;
    f.room  = tk_ws_resolve_menu_backdrop(cls ? cls->primary_scene : TK_SCENE_UNKNOWN, s_last_slus_sid_valid, s_last_slus_sid,
                                          s_last_slus_bg_bank, s_last_slus_practice_slot) > TK_WS_BACKDROP_TITLE_MAIN;
    f.lines = (int)disp_h;
    f.line  = (float)(s->has_wipe_clip && s->wipe_clip_y >= 0 ? s->wipe_clip_y : fire_wipe_y);
    f.light[0] = l->active ? l->r : 1.0f;
    f.light[1] = l->active ? l->g : 1.0f;
    f.light[2] = l->active ? l->b : 1.0f;
    tk_menu_on_list(&f);
}

/* Publish unified OpenGL + Vulkan present-pass wing mode, outgoing/incoming
 * wipe atlases, and live VRAM fire FX state. */
static void tk_ws_publish_wing_state(const TkSceneClassification *cls, bool is_fresh_ot) {
    const bool wide_on = (s_plugin_enabled != 0) &&
                         (s_aspect_mode != TK_WS_ASPECT_FAITHFUL_4_3);
    const TkSceneId scene_id = cls ? cls->primary_scene : TK_SCENE_UNKNOWN;
    const bool slus_active = s_last_slus_menu_active && tk_boot_exe_resident_in_ram();
    TkWsBackdropId resolved_cur = TK_WS_BACKDROP_NONE;
    TkWsBackdropId candidate_prev = TK_WS_BACKDROP_NONE;
    bool cur_loaded = false;
    bool prev_loaded = false;
    TkSideArt art;
    uint32_t wipe_mode = 0u;
    int32_t fire_wipe_y = 0;
    uint32_t disp_h = 480u;
    const TkWsSlusFireSnapshot *snap_ptr = NULL;
    TkWsWingTransitionResult tx_res;
    int pub_wipe_y = -1;

    if (!slus_active) {
        /* Force an immediate VRAM fire-atlas recheck when returning from GAME.EXE. */
        s_fx_atlas_need_recheck = true;
    } else {
        uint32_t sh = psx_mod_read_word(TK_WS_BOOT_DISP_H_ADDR);
        wipe_mode = psx_mod_read_word(TK_WS_BOOT_WIPE_MODE_ADDR);
        fire_wipe_y = (int32_t)psx_mod_read_word(TK_WS_BOOT_FIRE_WIPE_Y_ADDR);
        if (sh >= 200u && sh <= 512u)
            disp_h = sh;
    }
    tk_ws_publish_menu_fire(cls, slus_active, is_fresh_ot, wipe_mode, fire_wipe_y, disp_h);
#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
    gl_renderer_set_side_glow(wide_on && TK_ATOMIC_LOAD(&s_remaster));
#endif

    if (wide_on) {
        tk_ws_side_art_tick();
        resolved_cur = tk_ws_resolve_menu_backdrop(scene_id,
                                                   s_last_slus_sid_valid,
                                                   s_last_slus_sid,
                                                   s_last_slus_bg_bank,
                                                   s_last_slus_practice_slot);
    }

    /* On VBlank ticks between fresh SLUS OTs, keep the exact published wipe/idle
     * fire state intact without double-counting wipe_ot_frames or clearing fire. */
    if (!is_fresh_ot && wide_on && slus_active && s_last_fire_snap_valid &&
        (s_vblank_counter - s_last_fire_snap_vblank) <= 2u &&
        (s_wing_tx.wipe_active || resolved_cur == s_wing_tx.settled_backdrop)) {
        return;
    }

    if (slus_active && is_fresh_ot && s_last_fire_snap_valid) {
        snap_ptr = &s_last_fire_snap;
    }

    if (wide_on) {
        if (resolved_cur != TK_WS_BACKDROP_NONE)
            cur_loaded = tk_side_art_get((int)resolved_cur, &art) != 0;

        candidate_prev = s_wing_tx.wipe_active
                             ? s_wing_tx.wipe_prev_backdrop
                             : s_wing_tx.settled_backdrop;
        if (candidate_prev != TK_WS_BACKDROP_NONE)
            prev_loaded = tk_side_art_get((int)candidate_prev, &art) != 0;
    }

    tk_ws_wing_transition_update(&s_wing_tx,
                                 wide_on,
                                 slus_active,
                                 cls,
                                 s_last_slus_sid_valid,
                                 s_last_slus_sid,
                                 resolved_cur,
                                 cur_loaded,
                                 prev_loaded,
                                 wipe_mode,
                                 fire_wipe_y,
                                 disp_h,
                                 snap_ptr,
                                 &tx_res);

    /* Upload incoming/current wing texture if active. */
    if (tx_res.effective_mode == TK_WS_WING_MODE_TEXTURE) {
        if (tk_side_art_get((int)tx_res.cur_backdrop, &art)) {
            if (s_uploaded_wing_gen != art.serial) {
                psx_mod_set_ws_wing_texture(art.rgba, art.w, art.h, art.serial);
                s_uploaded_wing_gen = art.serial;
            }
        } else if (tx_res.fx_active && tx_res.wipe_active && s_uploaded_wing_gen == 0u &&
                   tk_side_art_get((int)tx_res.prev_backdrop, &art)) {
            /* Ensure primary slot is bound during a blackout wipe after savestate load
             * (cur_is_black=1 prevents sampling it while avoiding SEAMLESS_EDGE fallback). */
            psx_mod_set_ws_wing_texture(art.rgba, art.w, art.h, art.serial);
            s_uploaded_wing_gen = art.serial;
        }
    }

    /* Upload outgoing previous wing texture & live VRAM fire atlas when FX active. */
    if (tx_res.fx_active) {
        PsxModWingFxState fx;
        memset(&fx, 0, sizeof(fx));

        if (tx_res.wipe_active && tk_side_art_get((int)tx_res.prev_backdrop, &art) &&
            s_uploaded_prev_wing_gen != art.serial) {
            psx_mod_set_ws_wing_prev_texture(art.rgba, art.w, art.h, art.serial);
            s_uploaded_prev_wing_gen = art.serial;
        }

        const int forged = tk_menu_forged();   /* that layer burns across the panels itself */

        if (snap_ptr && snap_ptr->has_any_fire && !forged) {
            tk_ws_maybe_upload_slus_fire_atlas();
        }

        fx.wipe_active       = tx_res.wipe_active;
        fx.wipe_y            = tx_res.wipe_y;
        fx.prev_is_black     = tx_res.prev_is_black;
        fx.cur_is_black      = tx_res.cur_is_black;
        fx.fire_mirror       = tx_res.fire_mirror;
        fx.wipe_accum_frames = forged ? 0 : tx_res.wipe_accum_frames;
        fx.luma_lock_max_y   = forged && !tx_res.wipe_active ? 0.92f : tx_res.luma_lock_max_y;

        if (s_uploaded_fx_atlas_gen != 0u && !forged) {
            tk_ws_copy_fire_layer_to_mod(&tx_res.left_layers[0],  &fx.left_layers[0]);
            tk_ws_copy_fire_layer_to_mod(&tx_res.left_layers[1],  &fx.left_layers[1]);
            tk_ws_copy_fire_layer_to_mod(&tx_res.right_layers[0], &fx.right_layers[0]);
            tk_ws_copy_fire_layer_to_mod(&tx_res.right_layers[1], &fx.right_layers[1]);
        }

        psx_mod_set_ws_wing_fx(&fx);
        if (tx_res.wipe_active) {
            pub_wipe_y = (int)llround((double)tx_res.wipe_y * (double)disp_h);
        }
    } else {
        psx_mod_set_ws_wing_fx(NULL);
    }

    if (tx_res.effective_mode == TK_WS_WING_MODE_TEXTURE) {
        psx_mod_set_ws_wing_mode(PSX_MOD_WING_TEXTURE);
    } else if (tx_res.effective_mode == TK_WS_WING_MODE_SEAMLESS_EDGE) {
        psx_mod_set_ws_wing_mode(PSX_MOD_WING_SEAMLESS_EDGE);
    } else if (tx_res.effective_mode == TK_WS_WING_MODE_PURE_BLACK) {
        psx_mod_set_ws_wing_mode(PSX_MOD_WING_PURE_BLACK);
    } else {
        psx_mod_set_ws_wing_mode(PSX_MOD_WING_NONE);
    }

    TK_ATOMIC_STORE(&s_pub_wing_mode, (int)tx_res.effective_mode);
    TK_ATOMIC_STORE(&s_pub_wing_backdrop,
                    (tx_res.effective_mode == TK_WS_WING_MODE_TEXTURE)
                        ? (int)tx_res.cur_backdrop
                        : (int)TK_WS_BACKDROP_NONE);
    TK_ATOMIC_STORE(&s_pub_slus_sid, s_last_slus_sid_valid ? (int)s_last_slus_sid : -1);
    TK_ATOMIC_STORE(&s_pub_wipe_active, (tx_res.fx_active && tx_res.wipe_active) ? 1 : 0);
    TK_ATOMIC_STORE(&s_pub_wipe_y, pub_wipe_y);
    TK_ATOMIC_STORE(&s_pub_fire_active,
                    (tx_res.fx_active && snap_ptr && snap_ptr->has_any_fire) ? 1 : 0);
    TK_ATOMIC_STORE(&s_pub_prev_backdrop,
                    (tx_res.fx_active && tx_res.wipe_active)
                        ? (int)tx_res.prev_backdrop
                        : (int)TK_WS_BACKDROP_NONE);
}

static TkSceneClassification tk_ws_classify_current_frame(const TkWsOtPassSummary *ot_opt) {
    TkSceneSignals sig;
    GpuDisplayInfo di;
    bool mdec_on;
    bool movie_entry_latch;
    bool page_list;
    bool live_pause_flags = false;
    bool load_ot_match = false;
    bool still_active = false;
    uint32_t flow_code = TK_GUEST_STATE_UNKNOWN;
    uint32_t flags = 0u;
    uint64_t still_hash = 0ULL;
    bool has_3d = false;
    uint32_t prim_count = 0u;

    memset(&sig, 0, sizeof(sig));
    memset(&di, 0, sizeof(di));
    gpu_get_display_info(&di);

    /* A full display list on a 16-bit screen is a page or a fight: the film before it is
     * over, however lately its decoder still ran. */
    page_list = ot_opt && ot_opt->commands_emitted > 8u && di.depth24 == 0;
    if (page_list) {
        s_last_movie_fid = 0u;
        s_page_list_vblank = s_vblank_counter;
    }

    /* STR FMV detection: live MDEC decode OR 24-bit display (no 180-frame cap!)
     * OR 12-frame entry latch immediately after SLUS_007.52 play_movie(idx). */
    movie_entry_latch = (s_last_movie_fid != 0u &&
                         (s_vblank_counter - s_last_movie_vblank) <= 12u);
    mdec_on = (di.depth24 != 0) || movie_entry_latch ||
              (!page_list && mdec_recently_active(6u) != 0 &&
               (s_page_list_vblank == 0u || s_vblank_counter - s_page_list_vblank > 6u));

    if (!psx_mod_game_started()) {
        s_last_slus_sid_valid = false;
        s_last_slus_menu_active = false;
        s_pause_overlay_latched = false;
        s_loading_still_active = false;
        tk_ws_clear_fire_snap();
        sig.active_image_id = TK_IMAGE_BIOS;
        sig.guest_state_word = TK_GUEST_STATE_BOOT_BIOS;
        sig.draw_phase = TK_DRAW_PHASE_2D_FRONT_UI;
        sig.display_mode_w = di.width ? di.width : 320u;
        sig.display_mode_h = di.height ? di.height : 240u;
        s_last_classification = tk_scene_classify(&s_classifier, &sig);
        tk_ws_publish_wing_state(&s_last_classification, false);
        return s_last_classification;
    }

    /* Active executable image resolution. */
    if (s_last_hook_image != TK_IMAGE_UNKNOWN &&
        (s_vblank_counter - s_last_hook_vblank) <= 15u) {
        sig.active_image_id = s_last_hook_image;
    } else if (tk_main_exe_resident_in_ram()) {
        sig.active_image_id = TK_IMAGE_MAIN_GAME_EXE;
    } else if (tk_boot_exe_resident_in_ram()) {
        sig.active_image_id = TK_IMAGE_BOOT_SLUS_00752;
    }

    if (sig.active_image_id != TK_IMAGE_MAIN_GAME_EXE) {
        s_pause_overlay_latched = false;
    }

    sig.display_mode_w = di.width ? di.width : psx_mod_display_width();
    sig.display_mode_h = di.height ? di.height : psx_mod_display_height();
    if (sig.display_mode_w == 0u) sig.display_mode_w = 320u;
    if (sig.display_mode_h == 0u) sig.display_mode_h = 240u;

    if (ot_opt) {
        has_3d = (ot_opt->poly_3d_count >= 12u);
        prim_count = ot_opt->commands_emitted;
        if (ot_opt->has_fullscreen_fade)
            flags |= TK_GUEST_FLAG_FADING_OUT;
        if (ot_opt->has_modal_overlay_prims)
            flags |= TK_GUEST_FLAG_MODAL_DIALOG;
    } else if ((s_vblank_counter - s_last_ot_vblank) <= 2u) {
        has_3d = (s_last_ot_summary.poly_3d_count >= 12u);
        prim_count = s_last_ot_summary.commands_emitted;
        if (s_last_ot_summary.has_fullscreen_fade)
            flags |= TK_GUEST_FLAG_FADING_OUT;
    }

    /* Inspect live GAME.EXE pause flags (0x8009EECC / 0x8009F714) AND persistent
     * s_pause_overlay_latched so idle pause NEVER drops back to MAIN_MENU after 3 VBlanks! */
    if (sig.active_image_id == TK_IMAGE_MAIN_GAME_EXE && tk_main_exe_resident_in_ram()) {
        live_pause_flags = (psx_mod_read_word(TK_WS_MAIN_PAUSE_FLAG_A_ADDR) != 0u) ||
                           (psx_mod_read_word(TK_WS_MAIN_PAUSE_FLAG_B_ADDR) != 0u);
    }
    if (has_3d && !live_pause_flags) {
        s_pause_overlay_latched = false;
    }
    if (s_pause_overlay_latched || live_pause_flags) {
        flags |= TK_GUEST_FLAG_PAUSED;
    }

    /* Corroborate loading progress-bar OT heads for GAME.EXE and SLUS_007.52. */
    if (s_last_ot_head != 0u && !has_3d && prim_count <= 8u) {
        uint32_t ot_phys = s_last_ot_head & 0x1FFFFFFFu;
        if (sig.active_image_id == TK_IMAGE_MAIN_GAME_EXE && tk_main_exe_resident_in_ram()) {
            if (ot_phys == (TK_WS_MAIN_LOAD_OT_A_ADDR & 0x1FFFFFFFu) ||
                ot_phys == (TK_WS_MAIN_LOAD_OT_B_ADDR & 0x1FFFFFFFu)) {
                load_ot_match = true;
            }
        } else if (sig.active_image_id == TK_IMAGE_BOOT_SLUS_00752 && tk_boot_exe_resident_in_ram()) {
            uint32_t cur_db = psx_mod_read_word(TK_WS_BOOT_LOAD_DB_ADDR);
            if (cur_db != 0u && ot_phys == ((cur_db + 112u) & 0x1FFFFFFFu)) {
                load_ot_match = true;
            }
        }
    }

    if (has_3d) {
        s_loading_still_active = false;
        s_last_still_fid = 0u;
        s_last_movie_fid = 0u;
    } else if (prim_count > 8u && !mdec_on) {
        s_loading_still_active = false;
        s_last_still_fid = 0u;
        if (di.depth24 == 0)
            s_last_movie_fid = 0u;
    }

    still_active = !has_3d && prim_count <= 8u &&
                   (s_loading_still_active || load_ot_match ||
                    (s_last_still_fid != 0u &&
                     (s_vblank_counter - s_last_still_vblank) <= 240u));

    /* Track live SLUS_007.52 front-end menu identity only when SLUS menus are active. */
    s_last_slus_sid_valid = false;
    s_last_slus_menu_active = (sig.active_image_id == TK_IMAGE_BOOT_SLUS_00752) &&
                              tk_boot_exe_resident_in_ram() &&
                              !mdec_on && !still_active && !has_3d;

    /* Movie / FMV stream identification via MDEC + depth24 + CD LBA + play_movie hook. */
    if (mdec_on) {
        uint32_t lba_flow = TK_GUEST_STATE_UNKNOWN;
        uint64_t lba_hash = tk_hash_for_cd_stream_lba(cdrom_get_delivered_lba(), &lba_flow);
        if (lba_hash == 0ULL)
            lba_hash = tk_hash_for_cd_stream_lba(cdrom_get_stream_start_lba(), &lba_flow);

        if (lba_hash != 0ULL) {
            still_hash = lba_hash;
            flow_code = lba_flow;
        } else if (s_last_movie_fid != 0u) {
            still_hash = tk_hash_for_movie_fid(s_last_movie_fid, &flow_code);
        } else {
            flow_code = TK_GUEST_STATE_FMV_PARADOX;
        }
        sig.has_mdec_stream = true;
        sig.draw_phase = TK_DRAW_PHASE_MDEC_STREAM;
    } else if (still_active) {
        /* Direct CPU->VRAM still (SWITCH/LOADING/PIRACY/WARNING/MATCH) + load bar. */
        uint32_t fid = (s_last_still_fid != 0u) ? s_last_still_fid : 0x143u;
        still_hash = tk_hash_for_still_fid(fid, &flow_code);
        sig.draw_phase = TK_DRAW_PHASE_DIRECT_FB_STILL;
    } else if (has_3d) {
        const bool main_exe = tk_main_exe_resident_in_ram();
        uint32_t extra = 0u;
        sig.has_3d_gte_prims = true;
        sig.overlay_id = tk_probe_active_overlay(true);
        flow_code = tk_ws_flow_code_for_fight(sig.overlay_id,
                                              main_exe ? psx_mod_read_word(TK_WS_HANDOFF_MODE_ADDR) : 0u,
                                              main_exe ? psx_mod_read_word(TK_WS_HANDOFF_DEMO_ADDR) : 0u,
                                              &extra);
        flags |= extra;
        sig.draw_phase = (flags & TK_GUEST_FLAG_PAUSED)
                             ? TK_DRAW_PHASE_MODAL_OVERLAY
                             : TK_DRAW_PHASE_3D_WITH_HUD;
    } else if (flags & TK_GUEST_FLAG_PAUSED) {
        /* Idle or active GAME.EXE Pause modal (even when prim_count == 0 while idle!). */
        sig.draw_phase = TK_DRAW_PHASE_MODAL_OVERLAY;
    } else if (prim_count > 0u) {
        /* 2D front-end menu / char select / options / controls / memcard / arena UI.
         * Always read SLUS_007.52 screen globals even on transient 1-2 prim fades so
         * Practice P2/P3 (tr_bl) and blackout wipes (SID 6/21/34) never lose their SID! */
        bool is_tiny_fade = ((flags & TK_GUEST_FLAG_FADING_OUT) != 0u && prim_count <= 2u);
        sig.draw_phase = is_tiny_fade
                             ? TK_DRAW_PHASE_TRANSITION_FADE
                             : TK_DRAW_PHASE_2D_FRONT_UI;
        if (sig.active_image_id == TK_IMAGE_BOOT_SLUS_00752 &&
            tk_boot_exe_resident_in_ram()) {
            uint32_t screen_ptr = psx_mod_read_word(TK_WS_BOOT_SCREEN_PTR_ADDR);
            uint32_t screen_id = psx_mod_read_word(TK_WS_BOOT_SCREEN_ID_ADDR);
            uint32_t launching = psx_mod_read_word(TK_WS_BOOT_LAUNCH_GAME_ADDR);
            uint32_t movie_idx = psx_mod_read_word(TK_WS_BOOT_MOVIE_IDX_ADDR);
            uint32_t sid_flags = 0u;

            if (screen_ptr != 0u) {
                s_last_slus_sid_valid = true;
                s_last_slus_sid = screen_id;
                s_last_slus_bg_bank = psx_mod_read_word(TK_WS_BOOT_BG_BANK_ADDR);
                s_last_slus_practice_slot = psx_mod_read_word(TK_WS_BOOT_PRACTICE_SLOT_ADDR);
            }

            if (launching != 0u)
                flags |= TK_GUEST_FLAG_LOADING_PENDING;
            if (!is_tiny_fade) {
                flow_code = tk_ws_flow_code_for_slus_screen_id(screen_id, movie_idx, &sid_flags);
                flags |= sid_flags;
            }
        }
    } else {
        /* No-draw frame (CD seek / loading pause): retain previous scene! */
        if (sig.active_image_id == TK_IMAGE_BOOT_SLUS_00752 &&
            tk_boot_exe_resident_in_ram()) {
            uint32_t screen_ptr = psx_mod_read_word(TK_WS_BOOT_SCREEN_PTR_ADDR);
            if (screen_ptr != 0u) {
                s_last_slus_sid_valid = true;
                s_last_slus_sid = psx_mod_read_word(TK_WS_BOOT_SCREEN_ID_ADDR);
                s_last_slus_bg_bank = psx_mod_read_word(TK_WS_BOOT_BG_BANK_ADDR);
                s_last_slus_practice_slot = psx_mod_read_word(TK_WS_BOOT_PRACTICE_SLOT_ADDR);
            }
            if (psx_mod_read_word(TK_WS_BOOT_LAUNCH_GAME_ADDR) != 0u)
                flags |= TK_GUEST_FLAG_LOADING_PENDING;
        }
        sig.draw_phase = TK_DRAW_PHASE_NONE;
    }

    sig.guest_state_word  = (flow_code & TK_GUEST_STATE_CODE_MASK) | flags;
    sig.active_still_hash = still_hash;
    sig.prim_count        = prim_count;

    s_last_classification = tk_scene_classify(&s_classifier, &sig);
    tk_ws_publish_wing_state(&s_last_classification, ot_opt != NULL);
    return s_last_classification;
}

/* ---- Runtime Scene Predicates (Emulation Thread, Pure, Zero Guest Writes) ---- */

static int tk_ws_world_scene_predicate(void) {
    if (!s_plugin_enabled || s_aspect_mode == TK_WS_ASPECT_FAITHFUL_4_3)
        return 0;
    if (!psx_mod_game_started())
        return 0;
    switch (s_last_classification.effective_strategy) {
        case TK_WIDE_STRATEGY_NATIVE_3D_WORLD:
        case TK_WIDE_STRATEGY_MODAL_OVER_BASE:
            return s_last_classification.wide_active ? 1 : 0;
        default:
            /* ALL 2D menus (RECOMPOSED_2D_UI), stills, FMVs, and BIOS present at
             * undistorted 1:1 native 4:3 center with present-pass wings! */
            return 0;
    }
}

static int tk_ws_native_43_scene_predicate(void) {
    GpuDisplayInfo di;

    if (!s_plugin_enabled || s_aspect_mode == TK_WS_ASPECT_FAITHFUL_4_3)
        return 0; /* Defer to stock 4:3 when widescreen is off */
    if (!psx_mod_game_started())
        return 1; /* BIOS always stays authentic 4:3 */

    /* Immediate FMV refresh if 24-bit MDEC turned on without a VBlank hook tick. */
    memset(&di, 0, sizeof(di));
    gpu_get_display_info(&di);
    if (di.depth24 != 0 &&
        s_last_classification.effective_strategy != TK_WIDE_STRATEGY_INDUSTRIAL_FRAME_FMV) {
        (void)tk_ws_classify_current_frame(NULL);
    }

    /* SID 6 Pre-Match Fire Wipe stays native 4:3 with pure #000000 matte. */
    if (s_last_slus_sid_valid && s_last_slus_sid == 6u)
        return 1;

    switch (s_last_classification.effective_strategy) {
        case TK_WIDE_STRATEGY_RECOMPOSED_2D_UI:
        case TK_WIDE_STRATEGY_INDUSTRIAL_FRAME_STILL:
        case TK_WIDE_STRATEGY_INDUSTRIAL_FRAME_FMV:
        case TK_WIDE_STRATEGY_NATIVE_43_BIOS:
            return 1;
        default:
            return 0;
    }
}

static int tk_ws_retained_scene_predicate(void) {
    if (!s_plugin_enabled || s_aspect_mode == TK_WS_ASPECT_FAITHFUL_4_3)
        return PSX_MOD_SCENE_RELEASE;
    if (!psx_mod_game_started())
        return PSX_MOD_SCENE_RELEASE;

    if (s_last_classification.transition_active ||
        s_last_classification.confidence == TK_CONFIDENCE_RETAINED ||
        s_last_classification.transition_overlay_scene == TK_SCENE_PAUSE_OVERLAY) {
        s_was_holding_retained = 1;
        return PSX_MOD_SCENE_HOLD;
    }

    if (s_was_holding_retained) {
        s_was_holding_retained = 0;
        return PSX_MOD_SCENE_UNTIL_FLIP;
    }
    return PSX_MOD_SCENE_RELEASE;
}

/* ---- Function-Entry & VBlank Observers ---- */

#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
static void tk_ws_cover_end(int at_once) {
    if (at_once) s_leave_since = 0u;
    if (at_once ? !s_cover_since && !tk_frame_covered() && !tk_frame_leaving() : !s_cover_since) return;
    s_cover_since = 0u;
    tk_frame_uncover(at_once);
}
static void tk_ws_cover_begin(void) {
    if (!tk_fast_load_is_effective()) { tk_ws_cover_end(1); return; }
    s_cover_since = s_vblank_counter + 1u;
    s_leave_since = 0u;
    tk_frame_cover();
}
static void tk_ws_leave_end(void) {
    if (!s_leave_since) return;
    s_leave_since = 0u;
    tk_frame_leave(0);
}
static void tk_ws_leave_watch(void) {
    const bool paused = tk_main_exe_resident_in_ram() &&
                        (psx_mod_read_word(TK_WS_MAIN_PAUSE_FLAG_A_ADDR) != 0u || psx_mod_read_word(TK_WS_MAIN_PAUSE_FLAG_B_ADDR) != 0u);
    if (s_leave_since) {
        if (paused) s_leave_since = s_vblank_counter + 1u;
        else if (s_vblank_counter + 1u - s_leave_since > 30u) tk_ws_leave_end();      /* no loading came of it */
        return;
    }
    if (!paused) s_quit_page = false;
    if (!s_quit_page || !tk_fast_load_is_effective()) return;
    if (!(psx_mod_read_word(TK_WS_MAIN_PAUSE_PRESSED_ADDR) & 0x40u)) s_quit_asked = true;
    else if (s_quit_asked && psx_mod_read_word(TK_WS_MAIN_QUIT_CURSOR_ADDR) == 1u) {
        s_leave_since = s_vblank_counter + 1u;
        tk_frame_leave(1);
    }
}
void tk_ws_on_wait(void) { if (s_plugin_enabled) tk_ws_leave_watch(); }
#else
static void tk_ws_cover_end(int at_once) { (void)at_once; s_cover_since = 0u; }
static void tk_ws_leave_end(void) { s_leave_since = 0u; }
static void tk_ws_leave_watch(void) {}
#endif
static void tk_ws_cover_watch(void) {
    tk_ws_leave_watch();
    if (s_cover_since && s_vblank_counter + 1u - s_cover_since > TK_WS_COVER_LONGEST) tk_ws_cover_end(1);
}

static void tk_ws_on_show_still(CPUState *cpu, uint32_t address) {
    (void)address;
    if (!s_plugin_enabled) return;
    tk_ws_cover_end(1);
    s_last_hook_image = TK_IMAGE_BOOT_SLUS_00752;
    s_last_hook_vblank = s_vblank_counter;
    s_last_still_fid = cpu ? cpu->gpr[4] : 0u;
    s_last_still_vblank = s_vblank_counter;
    s_loading_still_active = (s_last_still_fid == 0x143u || s_last_still_fid == 0x146u);
    s_last_movie_fid = 0u;
    s_pause_overlay_latched = false;
    tk_ws_clear_fire_snap();
    tk_ws_wing_transition_reset(&s_wing_tx);
#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
    gl_renderer_set_flat_page(1);
#endif
    psx_mod_counter_add("tk.ws.still_hook", 1u);
    (void)tk_ws_classify_current_frame(NULL);
}

static void tk_ws_on_play_movie(CPUState *cpu, uint32_t address) {
    uint32_t idx, desc_ptr, fid;
    (void)address;
    if (!s_plugin_enabled || !cpu) return;
    s_last_hook_image = TK_IMAGE_BOOT_SLUS_00752;
    s_last_hook_vblank = s_vblank_counter;
    idx = cpu->gpr[4];
    if (idx < TK_WS_BOOT_MOVIE_COUNT) {
        desc_ptr = psx_mod_read_word(TK_WS_BOOT_MOVIE_TABLE_ADDR + idx * 4u);
        if (desc_ptr >= TK_WS_BOOT_LOAD_ADDR && desc_ptr < TK_WS_BOOT_END_ADDR - 4u) {
            tk_ws_cover_end(1);
            fid = psx_mod_read_word(desc_ptr);
            s_last_movie_fid = fid;
            s_last_movie_vblank = s_vblank_counter;
            s_page_list_vblank = 0u;
            s_last_still_fid = 0u;
            s_loading_still_active = false;
            s_pause_overlay_latched = false;
            tk_ws_clear_fire_snap();
            tk_ws_wing_transition_reset(&s_wing_tx);
        }
    }
    psx_mod_counter_add("tk.ws.movie_hook", 1u);
    (void)tk_ws_classify_current_frame(NULL);
}

static void tk_ws_on_slus_loading_banner(CPUState *cpu, uint32_t address) {
    uint32_t a0_show, handoff_mode, match_flag, fid;
    int32_t a1_banner, sub_flag;
    (void)address;
    if (!s_plugin_enabled) return;
    s_last_hook_image = TK_IMAGE_BOOT_SLUS_00752;
    s_last_hook_vblank = s_vblank_counter;

    a0_show   = cpu ? cpu->gpr[4] : 1u;
    a1_banner = cpu ? (int32_t)cpu->gpr[5] : 0;
    handoff_mode = psx_mod_read_word(TK_WS_HANDOFF_MODE_ADDR);
    sub_flag     = (int32_t)psx_mod_read_word(TK_WS_HANDOFF_SUB_FLAG_ADDR);
    match_flag   = tk_main_exe_resident_in_ram()
                       ? psx_mod_read_word(TK_WS_MATCH_FLAG_ADDR)
                       : 0u;
#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
    if (cpu) tk_words_on_loading(memory_get_ram_ptr(), (int)a0_show, a1_banner, 1);       /* 0: goes on with the picture that is there */
#endif

    fid = tk_ws_select_loading_banner_fid(a0_show, a1_banner,
                                          handoff_mode, sub_flag, match_flag);
    if (fid == 0u)
        return;

    s_last_still_fid = fid;
    s_last_still_vblank = s_vblank_counter;
    s_loading_still_active = true;
    s_last_movie_fid = 0u;
    s_pause_overlay_latched = false;
    tk_ws_clear_fire_snap();
    tk_ws_wing_transition_reset(&s_wing_tx);
#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
    tk_frame_forget();      /* the picture covers the page: no fight is lit over it */
    tk_ws_cover_begin();
    tk_hud_leave();
    gl_renderer_set_flat_page(1);
#endif
    psx_mod_counter_add("tk.ws.slus_loading_banner", 1u);
    (void)tk_ws_classify_current_frame(NULL);
}

static void tk_ws_on_loading_banner(CPUState *cpu, uint32_t address) {
    uint32_t a0_show, handoff_mode, match_flag, fid;
    int32_t a1_banner, sub_flag;
    (void)address;
    if (!s_plugin_enabled) return;
    s_last_hook_image = TK_IMAGE_MAIN_GAME_EXE;
    s_last_hook_vblank = s_vblank_counter;

    /* Mirrors GAME.EXE loading_banner @ 0x80063820 (0x80063A1C blez s3):
     * a0 == 0 disables the visual banner; a1 <= 0 (e.g. Quit to Main Menu a1=-1)
     * skips only MATCH.PSX and ALWAYS displays LOADING.PSX (0x143)! */
    a0_show      = cpu ? cpu->gpr[4] : 1u;
    a1_banner    = cpu ? (int32_t)cpu->gpr[5] : 0;
    handoff_mode = psx_mod_read_word(TK_WS_HANDOFF_MODE_ADDR);
    sub_flag     = (int32_t)psx_mod_read_word(TK_WS_HANDOFF_SUB_FLAG_ADDR);
    match_flag   = psx_mod_read_word(TK_WS_MATCH_FLAG_ADDR);
#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
    if (cpu) tk_words_on_loading(memory_get_ram_ptr(), (int)a0_show, a1_banner, 0);       /* 0: goes on with the picture that is there */
#endif

    fid = tk_ws_select_loading_banner_fid(a0_show, a1_banner,
                                          handoff_mode, sub_flag, match_flag);
    if (fid == 0u)
        return;

    s_last_still_fid = fid;
    s_last_still_vblank = s_vblank_counter;
    s_loading_still_active = true;
    s_last_movie_fid = 0u;
    s_pause_overlay_latched = false;
    tk_ws_clear_fire_snap();
    tk_ws_wing_transition_reset(&s_wing_tx);
#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
    tk_frame_forget();      /* the picture covers the page: no fight is lit over it */
    tk_ws_cover_begin();
    tk_hud_leave();
    gl_renderer_set_flat_page(1);
#endif
    psx_mod_counter_add("tk.ws.loading_banner", 1u);
    (void)tk_ws_classify_current_frame(NULL);
}

static void tk_ws_on_draw_pause(CPUState *cpu, uint32_t address) {
    (void)cpu;
    (void)address;
    if (!s_plugin_enabled) return;
#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
    if (cpu) tk_words_on_pause(memory_get_ram_ptr(), (int32_t)cpu->gpr[4], (int32_t)cpu->gpr[5]);
#endif
    s_last_hook_image = TK_IMAGE_MAIN_GAME_EXE;
    s_last_hook_vblank = s_vblank_counter;
    s_last_pause_vblank = s_vblank_counter;
    s_pause_overlay_latched = true;
    tk_ws_leave_end();                      /* the pause goes on after all */
    if (cpu) { const bool quit = cpu->gpr[4] == 1u; if (quit != s_quit_page) s_quit_asked = false; s_quit_page = quit; }
    psx_mod_counter_add("tk.ws.pause_hook", 1u);
    (void)tk_ws_classify_current_frame(NULL);
}

static bool tk_ws_compute_live_viewport(uint32_t disp_w,
                                        uint32_t disp_h,
                                        bool wide_active,
                                        int32_t ws_off,
                                        TkWsViewport *out_vp,
                                        int32_t *out_hud_shift) {
    TkAspectMode eff_mode = wide_active
                                ? tk_ws_aspect_to_settings_mode(s_aspect_mode)
                                : TK_ASPECT_4_3;
    uint32_t ref_out_w = 1920u;
    uint32_t ref_out_h = 1080u;
    if (eff_mode == TK_ASPECT_21_9) {
        ref_out_w = 2520u;
    } else if (eff_mode == TK_ASPECT_32_9) {
        ref_out_w = 3840u;
    }
    if ((eff_mode == TK_ASPECT_FIT || eff_mode == TK_ASPECT_21_9) && disp_w > 0u && ws_off > 0) {
        double wide_ratio = (double)(disp_w + 2u * (uint32_t)ws_off) / (double)disp_w;
        int32_t fit_w = (int32_t)llround(1440.0 * wide_ratio);
        if (fit_w >= 1440 && fit_w <= 7680) {
            ref_out_w = (uint32_t)fit_w;
        }
    }
    if (!tk_ws_viewport_compute_for_aspect(ref_out_w, ref_out_h, disp_w, disp_h,
                                           1.0, eff_mode, s_hud_safe_width,
                                           s_hud_inset_norm, out_vp)) {
        if (out_hud_shift) *out_hud_shift = 0;
        return false;
    }
    if (out_hud_shift) {
        *out_hud_shift = (wide_active && ws_off > 0)
                             ? tk_ws_native_hud_shift_x(out_vp, ws_off)
                             : 0;
    }
    return true;
}

static int32_t tk_ws_compute_live_hud_shift(void) {
    uint32_t disp_w, disp_h;
    int32_t ws_off;
    bool wide_active;
    TkWsViewport vp;
    int32_t shift = 0;

    ws_off = psx_mod_widescreen_view_x_margin();
    wide_active = (s_plugin_enabled != 0) &&
                  (s_aspect_mode != TK_WS_ASPECT_FAITHFUL_4_3) &&
                  (ws_off > 0);
    if (!wide_active) {
        s_last_hud_shift_native = 0;
        return 0;
    }

    disp_w = psx_mod_display_width();
    disp_h = psx_mod_display_height();
    if (disp_w == 0u || disp_h == 0u) {
        GpuDisplayInfo di;
        gpu_get_display_info(&di);
        disp_w = di.width ? di.width : 512u;
        disp_h = di.height ? di.height : 240u;
    }
    if (tk_ws_compute_live_viewport(disp_w, disp_h, wide_active, ws_off, &vp, &shift)) {
        s_last_hud_shift_native = shift;
        return shift;
    }
    s_last_hud_shift_native = 0;
    return 0;
}

static void tk_ws_on_draw_str(CPUState *cpu, uint32_t address) {
    uint32_t ra;
    int32_t hud_shift;
    int32_t delta = 0;
    const uint8_t *ram;
    uint32_t ram_bytes;

    if (!cpu) return;
    if (!s_plugin_enabled || s_aspect_mode == TK_WS_ASPECT_FAITHFUL_4_3 ||
        tk_ws_native_43_scene_predicate()) {
        psx_mod_set_direct_hud_delta(0);
        return;
    }

    ra = cpu->gpr[31];
    /* 0x80067FE4 delegates large-font glyphs to 0x80067CF4 at 0x80068034
     * (ra == 0x8006803Cu); preserve the delta already classified for 0x80067FE4. */
    if (address == TK_WS_MAIN_DRAW_STR_LG_ADDR &&
        ra == TK_WS_MAIN_DRAW_STR_DELEGATE_RA) {
        return;
    }

    hud_shift = tk_ws_compute_live_hud_shift();
    if (hud_shift > 0) {
        ram = memory_get_ram_ptr();
        ram_bytes = memory_get_ram_bytes();
        if (ram && ram_bytes >= TK_PS1_RAM_SIZE) {
            uint32_t game_mode = tk_read_le32(
                ram + (TK_WS_HANDOFF_MODE_ADDR & 0x1FFFFFFFu));
            if (game_mode == 3u) { /* Practice mode (PRACTICE.BIN @ 0x800EEC90) */
                if (ra >= TK_WS_PRACTICE_PROMPT_RA_LO &&
                    ra < TK_WS_PRACTICE_PROMPT_RA_HI) {
                    delta = -hud_shift;
                } else if (ra >= TK_WS_PRACTICE_STATS_RA_LO &&
                           ra < TK_WS_PRACTICE_STATS_RA_HI) {
                    delta = +hud_shift;
                }
            }
        }
    }

    psx_mod_set_direct_hud_delta(delta);
}

/* Bounded static buffer for per-OT tag actions (emulation thread only). */
#define TK_WS_MAX_TAGS_PER_OT 2048u
static TkWsTagAction s_ot_actions[TK_WS_MAX_TAGS_PER_OT];

/* The camera frames the fighters inside the picture that is really shown. The
 * values follow from the aspect alone, so a savestate made at another one, or a
 * live aspect change, is right again after one frame. */
static void tk_ws_update_camera_borders(void) {
    static const uint32_t at[3] = { TK_WS_CAMERA_INNER_ADDR, TK_WS_CAMERA_OUTER_ADDR, TK_WS_CAMERA_OUTER_FAR_ADDR };
    const int32_t w = (int32_t)psx_mod_read_word(TK_WS_SCREEN_WIDTH_ADDR);
    int32_t want[3];
    static int game_camera = -1;
    TkWsCameraBorders b;
    if (w < 256 || w > 1024 || psx_mod_read_word(TK_WS_CAMERA_GROW_FROM_ADDR) != 2500u ||
        psx_mod_read_word(TK_WS_CAMERA_GROW_ON_ADDR) != 1u || !tk_main_exe_resident_in_ram())
        return;
    /* TK_WS_CAMERA=game holds the camera of 1998 in a wide picture, too: then its middle is the 4:3 picture, which is how
     * tests/verify_widescreen_16x9.py finds a stretched or cropped one. */
    if (game_camera < 0) { const char *e = getenv("TK_WS_CAMERA"); game_camera = e && !strcmp(e, "game"); }
    /* In a match the camera is the game's own for everybody: nobody leaves a 4:3 screen. */
    b = tk_ws_camera_borders(w, s_aspect_mode == TK_WS_ASPECT_FAITHFUL_4_3 || game_camera || tk_match_active() ? 0 : psx_mod_widescreen_view_x_margin());
    want[0] = b.inner; want[1] = b.outer; want[2] = b.outer_far;
    for (int i = 0; i < 3; ++i)
        if (psx_mod_read_word(at[i]) != (uint32_t)want[i]) psx_mod_write_word(at[i], (uint32_t)want[i]);
}

extern void tk_presentation_provider_on_list_kick(uint32_t head);

static void tk_ws_on_ot_submit_body(CPUState *cpu, uint32_t address) {
    uint32_t ot_head;
    uint8_t *ram;
    uint32_t ram_bytes;
    uint32_t disp_w, disp_h;
    int32_t ws_off;
    int32_t hud_shift = 0;
    GpuDrawArea area;
    TkWsViewport vp;
    TkWsOtPassSummary probe_summary;
    TkSceneClassification cls;
    TkProgramImageId image_id;
    bool wide_active;
    size_t action_count = 0u;
    size_t i;

    psx_mod_set_direct_hud_delta(0);

    if (!cpu || (!s_plugin_enabled && !s_ot_observer_cb))
        return;

    if (address == TK_WS_MAIN_OT_SUBMIT_ADDR) {
        image_id = TK_IMAGE_MAIN_GAME_EXE;
        s_last_hook_image = image_id;
        tk_ws_run_live_preflight_if_needed();
        if (s_plugin_enabled || tk_match_active()) tk_ws_update_camera_borders();
    } else if (address == TK_WS_BOOT_OT_SUBMIT_ADDR) {
        tk_match_on_menu_list();
        image_id = TK_IMAGE_BOOT_SLUS_00752;
        s_last_hook_image = image_id;
    } else {
        return;
    }
    s_last_hook_vblank = s_vblank_counter;

    ram = memory_get_ram_ptr();
    ram_bytes = memory_get_ram_bytes();
    if (!ram || ram_bytes < TK_PS1_RAM_SIZE)
        return;

    disp_w = psx_mod_display_width();
    disp_h = psx_mod_display_height();
    if (disp_w == 0u || disp_h == 0u) {
        GpuDisplayInfo di;
        gpu_get_display_info(&di);
        disp_w = di.width ? di.width : 512u;
        disp_h = di.height ? di.height : 240u;
    }

    memset(&area, 0, sizeof(area));
    gpu_get_draw_area(&area);

    ws_off = psx_mod_widescreen_view_x_margin();
    wide_active = (s_plugin_enabled != 0) &&
                  (s_aspect_mode != TK_WS_ASPECT_FAITHFUL_4_3) &&
                  (ws_off > 0);

    if (!tk_ws_compute_live_viewport(disp_w, disp_h, wide_active, ws_off,
                                     &vp, &hud_shift)) {
        return;
    }
    s_last_hud_shift_native = hud_shift;
#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
    s_hud_forged = 0;
    if (image_id == TK_IMAGE_MAIN_GAME_EXE && vp.canvas_f.w > 0.0 && vp.canvas_f.h > 0.0) {
        TkHudView v, bars;
        uint32_t s;
        v.ox = (float)((vp.safe_43_f.x - vp.canvas_f.x) / vp.canvas_f.w); v.kx = (float)(vp.scale_x / vp.canvas_f.w);
        v.oy = (float)((vp.safe_43_f.y - vp.canvas_f.y) / vp.canvas_f.h); v.ky = (float)(vp.scale_y / vp.canvas_f.h);
        for (s = 0; s < 4u; ++s)
            v.shift[s] = wide_active ? tk_ws_player_panel_delta_x((int32_t)tk_read_le32(ram + ((TK_WS_HUD_PANEL_X_ADDR + s * 4u) & 0x1FFFFFFFu)), hud_shift) : 0;
        v.side = wide_active ? hud_shift : 0;
        bars = v;
        bars.oy += (float)(2.0 * vp.hud_inset_y_px / vp.canvas_f.h);      /* hud_inset_y_px: half the share */
        s_hud_forged = tk_hud_on_list(ram, cpu->gpr[4], &bars);
        tk_words_on_list(ram, cpu->gpr[4], &v);
        gl_renderer_set_flat_page(s_loading_still_active);       /* the loading page sends its bar from here */
    } else if (image_id == TK_IMAGE_BOOT_SLUS_00752) {
        tk_hud_leave();
        gl_renderer_set_flat_page(1);
    }
#endif

    ot_head = cpu->gpr[4];
    s_last_ot_head = ot_head;

    /* Pass 1: scene-independent read-only OT observation walk!
     * Counts 3-vertex triangles unconditionally BEFORE scene classification so
     * MAIN_MENU -> FIGHT_3D never deadlocks at ot_3d=0, captures live SLUS_007.52
     * Fire[0..3] strips & OT[0] DR_AREA wipe clips in the same walk, and runs
     * identically in both 4:3 Original and wide modes for shared observers. */
    memset(&probe_summary, 0, sizeof(probe_summary));
    {
        bool slus_aux_ot = false;
        if (image_id == TK_IMAGE_BOOT_SLUS_00752) {
            uint32_t fire_disp_w = disp_w;
            uint32_t fire_disp_h = (disp_h >= 400u) ? disp_h : 480u;
            TkWsSlusFireSnapshot fire_snap;

            if (tk_boot_exe_resident_in_ram()) {
                uint32_t sw = psx_mod_read_word(TK_WS_BOOT_DISP_W_ADDR);
                uint32_t sh = psx_mod_read_word(TK_WS_BOOT_DISP_H_ADDR);
                if (sw >= 256u && sw <= 640u) fire_disp_w = sw;
                if (sh >= 200u && sh <= 512u) fire_disp_h = sh;
            }
            if (!tk_ws_observe_ot_summary_ex(ram, ram_bytes, ot_head,
                                             area.offset_x, area.offset_y,
                                             disp_w, disp_h,
                                             fire_disp_w, fire_disp_h,
                                             &probe_summary, &fire_snap)) {
                psx_mod_counter_add("tk.ws.ot_walk_abort", 1u);
            } else if (fire_snap.has_any_fire && !fire_snap.has_lower_fire &&
                       !fire_snap.has_wipe_clip && fire_disp_w == 512 && fire_disp_h == 480) {
                (void)tk_ws_order_menu_prompts(ram, ram_bytes, ot_head);
            }
            /* SLUS_007.52 issues 1-node PutDrawEnv/DrawPrim DMA kicks via _ot_c
             * between 16-bucket scene OTs (ot_nodes < 8, zero fire quads). Never
             * overwrite s_last_fire_snap or disturb an active fire wipe on those
             * auxiliary kicks! */
            slus_aux_ot = (probe_summary.nodes_visited < 8u) && !fire_snap.has_any_fire;
            if (!slus_aux_ot) {
                s_last_fire_snap = fire_snap;
                s_last_fire_snap_valid = true;
                s_last_fire_snap_vblank = s_vblank_counter;
                cpu->gpr[4] = tk_front_on_list(ram, ram_bytes, s_vblank_counter, ot_head);
                tk_words_leave();
            }
        } else {
            tk_ws_clear_fire_snap();
            if (!tk_ws_observe_ot_summary(ram, ram_bytes, ot_head,
                                          area.offset_x, area.offset_y,
                                          disp_w, disp_h, &probe_summary)) {
                psx_mod_counter_add("tk.ws.ot_walk_abort", 1u);
            }
        }

        s_last_ot_summary = probe_summary;
        s_last_ot_vblank = s_vblank_counter;
        psx_mod_counter_add("tk.ws.ot_observed", 1u);

        /* Classify using fresh Pass 1 3D/command/fade counts (treat auxiliary 1-node
         * SLUS PutDrawEnv kicks as non-fresh for the wing wipe state machine). */
        cls = tk_ws_classify_current_frame(slus_aux_ot ? NULL : &probe_summary);
        /* More than the loading bar: a page. A fight's goes to the page behind, the front end's to the one on display. */
        if (probe_summary.commands_emitted > 8u) tk_ws_cover_end(image_id != TK_IMAGE_MAIN_GAME_EXE);
    }

    /* Pass 2: plan Mode-2 GPU tags ONLY when wide_active AND the active scene
     * is native-wide (3D world / pause) — skip completely on 4:3, stills, FMVs,
     * and all 18 textured 512x480i SLUS_007.52 2D menus! */
    if (wide_active && !tk_ws_native_43_scene_predicate()) {
        TkWsOtPassSummary tag_summary;
        memset(&tag_summary, 0, sizeof(tag_summary));
        if (!tk_ws_plan_ot_tags(ram, ram_bytes, ot_head,
                                area.offset_x, area.offset_y,
                                &cls, &vp,
                                s_ot_actions, TK_WS_MAX_TAGS_PER_OT,
                                &action_count, &tag_summary)) {
            psx_mod_counter_add("tk.ws.ot_plan_abort", 1u);
        }
        probe_summary.quad_world_count      = tag_summary.quad_world_count;
        probe_summary.hud_left_tagged       = tag_summary.hud_left_tagged;
        probe_summary.hud_center_tagged     = tag_summary.hud_center_tagged;
        probe_summary.hud_right_tagged      = tag_summary.hud_right_tagged;
        probe_summary.bg_tagged             = tag_summary.bg_tagged;
        probe_summary.repeat_rect_tagged    = tag_summary.repeat_rect_tagged;
        probe_summary.fade_strip_tagged     = tag_summary.fade_strip_tagged;
        probe_summary.screen_mask_tagged    = tag_summary.screen_mask_tagged;
        probe_summary.reveal_edge_tagged    = tag_summary.reveal_edge_tagged;
        probe_summary.bar_fills_verified    = tag_summary.bar_fills_verified;
        probe_summary.has_modal_overlay_prims = tag_summary.has_modal_overlay_prims;
        if (tag_summary.has_fullscreen_fade)
            probe_summary.has_fullscreen_fade = true;
        s_last_ot_summary = probe_summary;
    }
#ifndef TK_WIDESCREEN_PLUGIN_STANDALONE
    else if (!wide_active && image_id == TK_IMAGE_MAIN_GAME_EXE && !s_hud_forged && tk_light_live_wanted()) {
        /* 4:3 plans no tags, but the path traced look needs the boxes of the letters here too
         * (tk_note_see_through_letters): without them it takes "3 HIT" for fire. */
        TkWsOtPassSummary unused;
        size_t none = 0u;
        (void)tk_ws_plan_ot_tags(ram, ram_bytes, ot_head, area.offset_x, area.offset_y, &cls, &vp, NULL, 0u, &none, &unused);
    }
#endif

    if (s_ot_observer_cb) {
        s_ot_observer_cb(image_id, ot_head, &probe_summary, &cls, s_ot_observer_user);
    }

    /* Exact 4:3 / native-4:3 bypass: emit zero GPU tags when none were planned. */
    if (!wide_active || action_count == 0u) {
        return;
    }

    /* Apply planned Mode 2 GPU tags (zero guest RAM writes). */
    for (i = 0u; i < action_count; ++i) {
        const TkWsTagAction *act = &s_ot_actions[i];
        switch (act->kind) {
            case TK_WS_GPU_TAG_HUD_ANCHOR:
                psx_mod_anchor_hud_primitive(act->prim_tag_addr, act->param);
                break;
            case TK_WS_GPU_TAG_HUD_ANCHOR_DELTA:
                psx_mod_anchor_hud_primitive_delta(act->prim_tag_addr, act->param);
                break;
            case TK_WS_GPU_TAG_BACKGROUND:
                gpu_ws_tag_background_prim(act->prim_tag_addr);
                break;
            case TK_WS_GPU_TAG_REPEAT_RECT:
                psx_mod_tag_widescreen_repeat_rect(act->prim_tag_addr, act->param);
                break;
            case TK_WS_GPU_TAG_WIDE_FADE_STRIP:
                psx_mod_tag_wide_fade_strip(act->prim_tag_addr);
                break;
            case TK_WS_GPU_TAG_SCREEN_MASK_QUAD:
                psx_mod_tag_screen_mask_quad(act->prim_tag_addr);
                break;
            case TK_WS_GPU_TAG_REVEAL_EDGE_QUAD:
                psx_mod_tag_reveal_edge_quad(act->prim_tag_addr, act->param);
                break;
            default:
                break;
        }
    }

    psx_mod_counter_add("tk.ws.tags_emitted", (uint32_t)action_count);
    if (probe_summary.bar_fills_verified > 0u)
        psx_mod_counter_add("tk.ws.bar_fills_ok", probe_summary.bar_fills_verified);
}

static void tk_ws_on_ot_submit(CPUState *cpu, uint32_t address) {
    tk_ws_on_ot_submit_body(cpu, address);
    if (cpu && address == TK_WS_MAIN_OT_SUBMIT_ADDR)
        tk_presentation_provider_on_list_kick(cpu->gpr[4]);
}

/* The title's clock. In a match it is the match's own tick, the same for all players, which
 * goes back when ticks are played again. */
static uint64_t s_last_gpu_cur_frame;   /* the GPU counts from 0 again in a new session, and so must this */
static uint32_t s_last_tick;
static bool s_tick_seen;
static bool tk_ws_clock_follows_match(void) {
    uint32_t tick;
    if (!tk_match_active()) return false;
    tick = psx_title_tick();
    if (s_tick_seen && tick == s_last_tick) return false;
    s_tick_seen = true;
    s_last_tick = tick;
    s_vblank_counter = tick;
    return true;
}

/* The window may get or lose the shape of a 21:9 panel at any time. */
static void tk_ws_follow_21_9_window(void) {
    if (s_aspect_mode == TK_WS_ASPECT_WIDE_21_9 && tk_ws_window_is_21_9_class() != s_21_9_takes_window)
        tk_ws_apply_aspect_selection(s_aspect_mode);
}

static void tk_ws_on_vblank(void) {
    if (!tk_match_active()) s_vblank_counter++;
    else (void)tk_ws_clock_follows_match();
    tk_menu_on_vblank(s_vblank_counter);
    tk_words_on_vblank(memory_get_ram_ptr(), s_vblank_counter);
    psx_mod_set_direct_hud_delta(0);
    if (!s_plugin_enabled) return;

    tk_ws_follow_21_9_window();

    /* Re-run preflight automatically if GAME.EXE transitioned into RAM. */
    if (!s_preflight_attempted && tk_main_exe_resident_in_ram())
        tk_ws_run_live_preflight_if_needed();

    /* Reset preflight flag if guest returned to SLUS_007.52 and overwrote GAME.EXE. */
    if (s_preflight_attempted && !tk_main_exe_resident_in_ram()) {
        s_preflight_attempted = 0;
        s_preflight_passed = 0;
    }

    /* Update scene classification every VBlank (handles direct-VRAM stills,
     * 24-bit MDEC movies, idle pause, and zero-draw CD loading frames cleanly). */
    (void)tk_ws_classify_current_frame(NULL);
    tk_ws_cover_watch();
}

/* ---- Plugin Activation, Reset, Savestate & Live Option Callbacks ---- */

/* 21:9 panels are 64:27, 43:18 or 12:5: such a window is filled whole, any other one gets 21:9. */
static bool tk_ws_window_is_21_9_class(void) {
    PsxVideoTelemetry t;
    double ratio;
    memset(&t, 0, sizeof(t));
    psx_video_telemetry_snapshot(&t);
    if (!t.valid || t.drawable_width <= 0 || t.drawable_height <= 0)
        return s_21_9_takes_window;
    ratio = (double)t.drawable_width / (double)t.drawable_height;
    return ratio >= 21.0 / 9.0 - 0.01 && ratio <= 2.42;
}

static void tk_ws_apply_aspect_selection(TkWsAspectSelection sel) {
    s_aspect_mode = s_faithful_mode ? TK_WS_ASPECT_FAITHFUL_4_3 : sel;
    s_effective_aspect = s_aspect_mode;

    /* Legacy grey/red GL pillar callback is permanently disabled: the unified
     * GL 3.3 + Vulkan present-pass wing shader owns all outer wings cleanly. */
    psx_host_set_hud_draw_cb(NULL, NULL);

    if (s_aspect_mode == TK_WS_ASPECT_FAITHFUL_4_3) {
        /* Exact 4:3 bypass: zero widening, zero projection override, zero wings. */
        s_last_hud_shift_native = 0;
        psx_mod_set_direct_hud_delta(0);
        (void)psx_mod_set_fixed_display_aspect(4u, 3u);
        psx_mod_set_native_wide_projection_correction(0);
        psx_mod_set_gte_sxy_tracking(0);
        psx_mod_set_world_scene_predicate(NULL);
        gpu_ws_set_native_scene_predicate(NULL);
        psx_mod_set_retained_scene_predicate(NULL);
        psx_mod_set_ws_wing_mode(PSX_MOD_WING_NONE);
        tk_ws_reset_wing_fx_runtime_state(false);
        TK_ATOMIC_STORE(&s_pub_wing_mode, (int)TK_WS_WING_MODE_NONE);
        TK_ATOMIC_STORE(&s_pub_wing_backdrop, (int)TK_WS_BACKDROP_NONE);
        return;
    }

    if (s_aspect_mode == TK_WS_ASPECT_ADAPTIVE_FIT) {
        (void)psx_mod_set_fixed_display_aspect(16u, 9u);
        (void)psx_mod_set_adaptive_display_aspect(0u, 0u);
    } else if (s_aspect_mode == TK_WS_ASPECT_WIDE_32_9) {
        (void)psx_mod_set_fixed_display_aspect(32u, 9u);
    } else if (s_aspect_mode == TK_WS_ASPECT_WIDE_21_9) {
        (void)psx_mod_set_fixed_display_aspect(21u, 9u);
        s_21_9_takes_window = tk_ws_window_is_21_9_class();
        if (s_21_9_takes_window)
            (void)psx_mod_set_adaptive_display_aspect(0u, 0u);
    } else {
        /* Default 16:9 enhanced Mode 2 native-wide. */
        (void)psx_mod_set_fixed_display_aspect(16u, 9u);
    }

    psx_mod_set_native_wide_projection_correction(1);
    psx_mod_set_gte_sxy_tracking(1);
    psx_mod_set_world_scene_predicate(tk_ws_world_scene_predicate);
    gpu_ws_set_native_scene_predicate(tk_ws_native_43_scene_predicate);
    psx_mod_set_retained_scene_predicate(tk_ws_retained_scene_predicate);
    tk_ws_publish_wing_state(&s_last_classification, false);
}

static TkWsAspectSelection tk_ws_resolve_initial_aspect(void) {
    char opt[32];
    const char *env_ar = getenv("TK_ASPECT_RATIO");
    const char *cfg_path = NULL;
    TkWsAspectSelection toml_sel = TK_WS_ASPECT_WIDE_16_9;

    memset(opt, 0, sizeof(opt));
    if (psx_mod_option_value(TK_WS_PACKAGE_ID, TK_WS_FEATURE_ID, "aspect",
                             opt, (uint32_t)sizeof(opt)) && opt[0]) {
        return tk_ws_parse_aspect_option(opt);
    }
    if (s_explicit_aspect_set) {
        return s_requested_aspect;
    }
    if (env_ar && env_ar[0]) {
        return tk_ws_parse_aspect_option(env_ar);
    }
    debug_get_fmv_config(NULL, NULL, NULL, NULL, &cfg_path);
    if (cfg_path && cfg_path[0] &&
        strcmp(cfg_path, "(null)") != 0 &&
        tk_ws_read_game_toml_aspect(cfg_path, &toml_sel)) {
        /* V2 Bug E fix: honor game.toml's [video] aspect_ratio (e.g. "4:3")
         * whenever neither settings.toml nor TK_ASPECT_RATIO overrode it! */
        return toml_sel;
    }
    return TK_WS_ASPECT_WIDE_16_9;
}

static void tk_ws_on_activate(void) {
    TkWsAspectSelection sel;

    tk_ws_cover_end(1);

    s_plugin_enabled = 1;
    s_preflight_attempted = 0;
    s_preflight_passed = 0;
    s_vblank_counter = 0u;
    s_last_hook_image = TK_IMAGE_UNKNOWN;
    s_last_hook_vblank = 0u;
    s_last_still_fid = 0u;
    s_last_still_vblank = 0u;
    s_loading_still_active = false;
    s_last_movie_fid = 0u;
    s_last_movie_vblank = 0u;
    s_last_pause_vblank = 0u;
    s_pause_overlay_latched = false;
    s_last_ot_vblank = 0u;
    s_last_ot_head = 0u;
    s_was_holding_retained = 0;
    s_last_slus_sid_valid = false;
    s_last_slus_sid = 0u;
    s_last_slus_bg_bank = 0u;
    s_last_slus_practice_slot = 0u;
    tk_ws_reset_wing_fx_runtime_state(false);
    memset(&s_last_ot_summary, 0, sizeof(s_last_ot_summary));
    memset(&s_last_preflight, 0, sizeof(s_last_preflight));
    memset(&s_last_classification, 0, sizeof(s_last_classification));
    tk_scene_classifier_init(&s_classifier);

    sel = tk_ws_resolve_initial_aspect();
    s_requested_aspect = sel;
    tk_ws_apply_aspect_selection(sel);
}

static void tk_ws_on_session_reset(void) {
    tk_ws_cover_end(1);
    s_last_gpu_cur_frame = 0u;
    s_last_tick = 0u;
    s_tick_seen = false;
    s_vblank_counter = 0u;
    tk_timeline_forget();
    tk_menu_leave();
    tk_front_leave();
    s_plugin_enabled = 0;
    s_aspect_mode = TK_WS_ASPECT_FAITHFUL_4_3;
    s_effective_aspect = TK_WS_ASPECT_FAITHFUL_4_3;
    s_preflight_attempted = 0;
    s_preflight_passed = 0;
    s_was_holding_retained = 0;
    s_last_hook_image = TK_IMAGE_UNKNOWN;
    s_last_hook_vblank = 0u;
    s_last_still_fid = 0u;
    s_last_still_vblank = 0u;
    s_loading_still_active = false;
    s_cover_since = 0u;
    s_quit_page = false;
    s_quit_asked = false;
    s_leave_since = 0u;
    s_last_movie_fid = 0u;
    s_page_list_vblank = 0u;
    s_last_movie_vblank = 0u;
    s_last_pause_vblank = 0u;
    s_pause_overlay_latched = false;
    s_last_ot_vblank = 0u;
    s_last_ot_head = 0u;
    memset(&s_last_ot_summary, 0, sizeof(s_last_ot_summary));
    memset(&s_last_classification, 0, sizeof(s_last_classification));
    s_last_slus_sid_valid = false;
    s_last_slus_sid = 0u;
    s_last_slus_bg_bank = 0u;
    s_last_slus_practice_slot = 0u;
    s_last_slus_menu_active = false;
    s_last_hud_shift_native = 0;
    tk_ws_reset_wing_fx_runtime_state(true);
    psx_mod_set_direct_hud_delta(0);
    psx_mod_set_native_wide_projection_correction(0);
    psx_mod_set_gte_sxy_tracking(0);
    psx_mod_set_world_scene_predicate(NULL);
    gpu_ws_set_native_scene_predicate(NULL);
    psx_mod_set_retained_scene_predicate(NULL);
    psx_host_set_hud_draw_cb(NULL, NULL);
    psx_mod_set_ws_wing_mode(PSX_MOD_WING_NONE);
    TK_ATOMIC_STORE(&s_pub_wing_mode, (int)TK_WS_WING_MODE_NONE);
    TK_ATOMIC_STORE(&s_pub_wing_backdrop, (int)TK_WS_BACKDROP_NONE);
    TK_ATOMIC_STORE(&s_pub_slus_sid, -1);
}

static void tk_ws_on_savestate_restore(void) {
    tk_ws_cover_end(1);
    tk_timeline_cut();          /* also a match that starts from the host's game: nothing of the own one goes on */
    if (!s_plugin_enabled) return;
    s_preflight_attempted = 0;
    s_preflight_passed = 0;
    s_was_holding_retained = 0;
    s_last_hook_image = TK_IMAGE_UNKNOWN;
    s_last_hook_vblank = 0u;
    s_last_still_fid = 0u;
    s_last_still_vblank = 0u;
    s_loading_still_active = false;
    s_cover_since = 0u;
    s_quit_page = false;
    s_quit_asked = false;
    s_leave_since = 0u;
    s_last_movie_fid = 0u;
    s_page_list_vblank = 0u;
    s_last_movie_vblank = 0u;
    s_last_pause_vblank = 0u;
    s_pause_overlay_latched = false;
    s_last_ot_vblank = 0u;
    s_last_ot_head = 0u;
    memset(&s_last_ot_summary, 0, sizeof(s_last_ot_summary));
    s_last_slus_sid_valid = false;
    s_last_slus_sid = 0u;
    s_last_slus_bg_bank = 0u;
    s_last_slus_practice_slot = 0u;
    s_last_slus_menu_active = false;
    s_last_hud_shift_native = 0;
    tk_ws_reset_wing_fx_runtime_state(false);
    psx_mod_set_direct_hud_delta(0);
    tk_scene_classifier_reset(&s_classifier);
    tk_ws_run_live_preflight_if_needed();
    (void)tk_ws_classify_current_frame(NULL);
}

static int tk_ws_on_option_changed(const char *option_id, const char *value) {
    if (!option_id ||
        (strcmp(option_id, "aspect") != 0 && strcmp(option_id, "aspect_ratio") != 0))
        return 0;
    if (!s_plugin_enabled)
        return 0;
    /* Live toggle across 4:3, 16:9, 21:9, 32:9, and Fit presentation modes. */
    s_requested_aspect = tk_ws_parse_aspect_option(value);
    tk_ws_apply_aspect_selection(s_requested_aspect);
    return 1;
}

static int tk_ws_debug_command(const char *args, char *reply, int cap) {
    int n;
    int wmode;
    TkWsBackdropId wbid;
    TkWsBackdropId prev_wbid;
    int slus_sid;
    int wings_flag;
    int wipe_act;
    int wipe_y;
    int fire_act;
    if (!reply || cap <= 0) return -1;

    if (args && args[0]) {
        const char *p = args;
        while (*p == ' ' || *p == '\t') p++;
        if (strncmp(p, "hud_safe=", 9) == 0) {
            const char *v = p + 9;
            if (strncmp(v, "4:3", 3) == 0) tk_ws_set_hud_safe_width(TK_HUD_SAFE_4_3);
            else if (strncmp(v, "16:9", 4) == 0) tk_ws_set_hud_safe_width(TK_HUD_SAFE_16_9);
            else if (strncmp(v, "21:9", 4) == 0) tk_ws_set_hud_safe_width(TK_HUD_SAFE_21_9);
            else if (strncmp(v, "full", 4) == 0) tk_ws_set_hud_safe_width(TK_HUD_SAFE_FULL);
        } else if (strncmp(p, "hud_inset=", 10) == 0) {
            double pct = strtod(p + 10, NULL);
            if (isfinite(pct)) {
                if (pct > 1.0) pct /= 100.0;
                tk_ws_set_hud_inset_norm(pct);
            }
        } else if (strncmp(p, "aspect=", 7) == 0) {
            tk_ws_set_aspect_selection(tk_ws_parse_aspect_option(p + 7));
        }
        (void)tk_ws_compute_live_hud_shift();
    }

    wmode     = TK_ATOMIC_LOAD(&s_pub_wing_mode);
    wbid      = (TkWsBackdropId)TK_ATOMIC_LOAD(&s_pub_wing_backdrop);
    prev_wbid = (TkWsBackdropId)TK_ATOMIC_LOAD(&s_pub_prev_backdrop);
    slus_sid  = TK_ATOMIC_LOAD(&s_pub_slus_sid);
    wipe_act  = TK_ATOMIC_LOAD(&s_pub_wipe_active);
    wipe_y    = TK_ATOMIC_LOAD(&s_pub_wipe_y);
    fire_act  = TK_ATOMIC_LOAD(&s_pub_fire_active);
    wings_flag = (wmode == (int)TK_WS_WING_MODE_TEXTURE ||
                  wmode == (int)TK_WS_WING_MODE_SEAMLESS_EDGE) ? 1 : 0;

    n = snprintf(reply, (size_t)cap,
                 "enabled=%d aspect=%s(%d) preflight=%d/%d (%u/3r %u/12b w=%u) "
                 "scene=%s overlay=%s strategy=%d wide=%d wings=%d "
                 "gl_calls=0 gl_wings=0 ot_nodes=%u ot_3d=%u "
                 "wing_mode=%s(%d) wing_tex=%s slus_sid=%d "
                 "hud_shift=%d hud_safe=%d hud_inset=%.3f "
                 "wipe=%d wipe_y=%d fire=%d prev_tex=%s",
                 s_plugin_enabled,
                 tk_ws_aspect_option_name(s_aspect_mode),
                 (int)s_aspect_mode,
                 s_preflight_attempted,
                 s_preflight_passed,
                 s_last_preflight.routines_verified,
                 s_last_preflight.branches_verified,
                 s_last_preflight.observed_screen_width,
                 tk_scene_name(s_last_classification.primary_scene),
                 tk_scene_name(s_last_classification.transition_overlay_scene),
                 (int)s_last_classification.effective_strategy,
                 s_last_classification.wide_active ? 1 : 0,
                 wings_flag,
                 s_last_ot_summary.nodes_visited,
                 s_last_ot_summary.poly_3d_count,
                 tk_ws_wing_mode_name(wmode),
                 wmode,
                 tk_ws_backdrop_id_name(wbid),
                 slus_sid,
                 s_last_hud_shift_native,
                 (int)s_hud_safe_width,
                 s_hud_inset_norm,
                 wipe_act,
                 wipe_y,
                 fire_act,
                 tk_ws_backdrop_id_name(prev_wbid));
    return (n > 0) ? 0 : -1;
}

/* ---- Always-On Guarded Pre-Hooks (Active Even Without Preloaded Mod Plan) ---- */

static const uint32_t k_guard_slus_ot_c[4] = {
    0x3C030400u, 0x3C02801Eu, 0x8C424B44u, 0x34630002u
};
static const uint32_t k_guard_slus_show_still[4] = {
    0x27BDFFC0u, 0xAFB50034u, 0x00A0A821u, 0xAFB3002Cu
};
static const uint32_t k_guard_slus_play_movie[4] = {
    0x27BDFFE0u, 0xAFB10014u, 0x00808821u, 0xAFB00010u
};
static const uint32_t k_guard_slus_load_banner[4] = {
    0x27BDFFC8u, 0xAFB10024u, 0x00808821u, 0xAFB3002Cu
};
static const uint32_t k_guard_game_ot_c[4] = {
    0x3C030400u, 0x3C028009u, 0x8C427A5Cu, 0x34630002u
};
static const uint32_t k_guard_game_load_banner[4] = {
    0x27BDFFC8u, 0xAFB10024u, 0x00808821u, 0xAFB3002Cu
};
static const uint32_t k_guard_game_draw_pause[4] = {
    0x8F820148u, 0x27BDFFB0u, 0xAFB1003Cu, 0x00808821u
};
static const uint32_t k_guard_game_draw_str_lg[4] = {
    0x27BDFFC8u, 0xAFB20018u, 0x8FB20048u, 0xAFB10014u
};
static const uint32_t k_guard_game_draw_str_67fe4[4] = {
    0x27BDFFA0u, 0xAFB5004Cu, 0x00C0A821u, 0xAFB30044u
};

extern void tk_title_glue_on_vblank(void);

static void tk_ws_ensure_direct_active(void) {
    GpuWsDebug ws;
    bool frame_advanced = false;
    memset(&ws, 0, sizeof(ws));
    gpu_ws_get_debug(&ws);

    if (tk_match_active()) frame_advanced = tk_ws_clock_follows_match();
    else if (ws.cur_frame > s_last_gpu_cur_frame) {
        s_vblank_counter += (uint32_t)(ws.cur_frame - s_last_gpu_cur_frame);
        frame_advanced = true;
    }
    s_last_gpu_cur_frame = ws.cur_frame;
    if (frame_advanced) {
        tk_menu_on_vblank(s_vblank_counter);
        tk_words_on_vblank(memory_get_ram_ptr(), s_vblank_counter);
    }

    if (!s_plugin_enabled) {
        TkWsAspectSelection sel = tk_ws_resolve_initial_aspect();
        s_requested_aspect = sel;
        s_plugin_enabled = 1;
        tk_ws_reset_wing_fx_runtime_state(false);
        tk_scene_classifier_init(&s_classifier);
        tk_ws_apply_aspect_selection(sel);
    }
    tk_ws_follow_21_9_window();         /* the vblank callback above belongs to the mod package, which the finished game does not load */

    /* Reset preflight flag if guest returned to SLUS_007.52 and overwrote GAME.EXE. */
    if (s_preflight_attempted && !tk_main_exe_resident_in_ram()) {
        s_preflight_attempted = 0;
        s_preflight_passed = 0;
    }

    if (frame_advanced) {
        tk_ws_cover_watch();
        tk_title_glue_on_vblank();
#if defined(PSX_HAS_GAME_DISPATCH)
        tk_timeline_log_tick();
#endif
    }
}

static int tk_ws_ov_boot_ot(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_WS_BOOT_OT_SUBMIT_ADDR)) return 0;
    tk_ws_ensure_direct_active();
    tk_ws_on_ot_submit(cpu, TK_WS_BOOT_OT_SUBMIT_ADDR);
    return 0;
}

static int tk_ws_ov_main_ot(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_WS_MAIN_OT_SUBMIT_ADDR)) return 0;
    tk_ws_ensure_direct_active();
    tk_ws_on_ot_submit(cpu, TK_WS_MAIN_OT_SUBMIT_ADDR);
    return 0;
}

static int tk_ws_ov_show_still(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_WS_BOOT_SHOW_STILL_ADDR)) return 0;
    tk_ws_ensure_direct_active();
    tk_ws_on_show_still(cpu, TK_WS_BOOT_SHOW_STILL_ADDR);
    return 0;
}

static int tk_ws_ov_play_movie(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_WS_BOOT_PLAY_MOVIE_ADDR)) return 0;
    tk_ws_ensure_direct_active();
    tk_ws_on_play_movie(cpu, TK_WS_BOOT_PLAY_MOVIE_ADDR);
    return 0;
}

static int tk_ws_ov_slus_loading_banner(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_WS_BOOT_LOAD_BANNER_ADDR)) return 0;
    tk_ws_ensure_direct_active();
    tk_ws_on_slus_loading_banner(cpu, TK_WS_BOOT_LOAD_BANNER_ADDR);
    return 0;
}

static int tk_ws_ov_loading_banner(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_WS_MAIN_LOAD_BANNER_ADDR)) return 0;
    tk_ws_ensure_direct_active();
    tk_ws_on_loading_banner(cpu, TK_WS_MAIN_LOAD_BANNER_ADDR);
    return 0;
}

static int tk_ws_ov_draw_pause(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_WS_MAIN_DRAW_PAUSE_ADDR)) return 0;
    tk_ws_ensure_direct_active();
    tk_ws_on_draw_pause(cpu, TK_WS_MAIN_DRAW_PAUSE_ADDR);
    return 0;
}

static int tk_ws_ov_draw_str_lg(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_WS_MAIN_DRAW_STR_LG_ADDR)) return 0;
    tk_ws_ensure_direct_active();
    tk_ws_on_draw_str(cpu, TK_WS_MAIN_DRAW_STR_LG_ADDR);
    return 0;
}

static int tk_ws_ov_draw_str_67fe4(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_WS_MAIN_DRAW_STR_67FE4_ADDR)) return 0;
    tk_ws_ensure_direct_active();
    tk_ws_on_draw_str(cpu, TK_WS_MAIN_DRAW_STR_67FE4_ADDR);
    return 0;
}

static void tk_ws_install_direct_prehooks(void) {
    (void)func_override_add_guarded("tk.ws.slus.ot_c", TK_WS_BOOT_OT_SUBMIT_ADDR,
                                    tk_ws_ov_boot_ot, k_guard_slus_ot_c, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.ws.game.ot_c", TK_WS_MAIN_OT_SUBMIT_ADDR,
                                    tk_ws_ov_main_ot, k_guard_game_ot_c, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.ws.slus.show_still", TK_WS_BOOT_SHOW_STILL_ADDR,
                                    tk_ws_ov_show_still, k_guard_slus_show_still, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.ws.slus.play_movie", TK_WS_BOOT_PLAY_MOVIE_ADDR,
                                    tk_ws_ov_play_movie, k_guard_slus_play_movie, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.ws.slus.load_banner", TK_WS_BOOT_LOAD_BANNER_ADDR,
                                    tk_ws_ov_slus_loading_banner, k_guard_slus_load_banner, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.ws.game.load_banner", TK_WS_MAIN_LOAD_BANNER_ADDR,
                                    tk_ws_ov_loading_banner, k_guard_game_load_banner, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.ws.game.draw_pause", TK_WS_MAIN_DRAW_PAUSE_ADDR,
                                    tk_ws_ov_draw_pause, k_guard_game_draw_pause, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.ws.game.draw_str_lg", TK_WS_MAIN_DRAW_STR_LG_ADDR,
                                    tk_ws_ov_draw_str_lg, k_guard_game_draw_str_lg, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.ws.game.draw_str_67fe4", TK_WS_MAIN_DRAW_STR_67FE4_ADDR,
                                    tk_ws_ov_draw_str_67fe4, k_guard_game_draw_str_67fe4, 4, FO_CREDIT_SELF);
    func_override_install();
}

/* What follows the game's scenes from list to list goes back with a match, or the clock's
 * differences below would run over and a fight pass for a page. */
static void tk_ws_after_back(void) {
    GpuWsDebug ws;
    memset(&ws, 0, sizeof(ws));
    gpu_ws_get_debug(&ws);
    /* The self check has no match: there the clock goes by the GPU's count, which may have run
     * on. A tick is kept before its first instruction, so the clock is one behind. */
    if (ws.cur_frame < s_last_gpu_cur_frame || ws.cur_frame - s_last_gpu_cur_frame > 2u)
        s_last_gpu_cur_frame = ws.cur_frame ? ws.cur_frame - 1u : 0u;
}
static void tk_ws_after_cut(void) {
    tk_ws_after_back();
    s_tick_seen = false;
}
static void tk_ws_keep_by_tick(void) {
#define KEEP(v) tk_timeline_add_bytes(#v, &v, sizeof(v))
    KEEP(s_vblank_counter); KEEP(s_last_gpu_cur_frame); KEEP(s_last_tick); KEEP(s_tick_seen);
    KEEP(s_classifier); KEEP(s_last_classification); KEEP(s_preflight_attempted); KEEP(s_preflight_passed);
    KEEP(s_last_hook_image); KEEP(s_last_hook_vblank);
    KEEP(s_last_still_fid); KEEP(s_last_still_vblank); KEEP(s_loading_still_active);
    KEEP(s_last_movie_fid); KEEP(s_page_list_vblank); KEEP(s_last_movie_vblank);
    KEEP(s_last_pause_vblank); KEEP(s_pause_overlay_latched);
    KEEP(s_last_ot_vblank); KEEP(s_last_ot_head); KEEP(s_last_ot_summary);
    KEEP(s_last_slus_sid_valid); KEEP(s_last_slus_sid); KEEP(s_last_slus_bg_bank); KEEP(s_last_slus_practice_slot); KEEP(s_last_slus_menu_active);
    KEEP(s_last_fire_snap); KEEP(s_last_fire_snap_valid); KEEP(s_last_fire_snap_vblank); KEEP(s_wing_tx); KEEP(s_fire_tx);
    KEEP(s_last_hud_shift_native); KEEP(s_cover_since); KEEP(s_leave_since); KEEP(s_quit_page); KEEP(s_quit_asked);
#undef KEEP
    tk_timeline_add_calls("scene clock", tk_ws_after_back, tk_ws_after_cut);
}

PSX_MOD_CONSTRUCTOR(tk_register_widescreen_plugin) {
    tk_ws_keep_by_tick();
    tk_ws_install_direct_prehooks();

    (void)psx_mod_register_activation_plugin(TK_WS_PLUGIN_ID, tk_ws_on_activate);
    (void)psx_mod_register_session_reset_plugin(TK_WS_PLUGIN_ID, tk_ws_on_session_reset);
    (void)psx_mod_register_vblank_plugin(TK_WS_PLUGIN_ID, tk_ws_on_vblank);
    (void)psx_mod_register_savestate_plugin(TK_WS_PLUGIN_ID, tk_ws_on_savestate_restore);
    (void)psx_mod_register_option_changed_plugin(TK_WS_PLUGIN_ID, tk_ws_on_option_changed);

    /* Hook SLUS_007.52 & GAME.EXE PsyQ _ot_c DMA2 OT submit boundaries. */
    (void)psx_mod_register_function_entry_plugin(
        TK_WS_PLUGIN_ID, TK_WS_BOOT_OT_SUBMIT_ADDR, tk_ws_on_ot_submit);
    (void)psx_mod_register_function_entry_plugin(
        TK_WS_PLUGIN_ID, TK_WS_MAIN_OT_SUBMIT_ADDR, tk_ws_on_ot_submit);

    /* Hook direct-VRAM still, STR movie, dual loading banners, and pause drawer boundaries. */
    (void)psx_mod_register_function_entry_plugin(
        TK_WS_PLUGIN_ID, TK_WS_BOOT_SHOW_STILL_ADDR, tk_ws_on_show_still);
    (void)psx_mod_register_function_entry_plugin(
        TK_WS_PLUGIN_ID, TK_WS_BOOT_PLAY_MOVIE_ADDR, tk_ws_on_play_movie);
    (void)psx_mod_register_function_entry_plugin(
        TK_WS_PLUGIN_ID, TK_WS_BOOT_LOAD_BANNER_ADDR, tk_ws_on_slus_loading_banner);
    (void)psx_mod_register_function_entry_plugin(
        TK_WS_PLUGIN_ID, TK_WS_MAIN_LOAD_BANNER_ADDR, tk_ws_on_loading_banner);
    (void)psx_mod_register_function_entry_plugin(
        TK_WS_PLUGIN_ID, TK_WS_MAIN_DRAW_PAUSE_ADDR, tk_ws_on_draw_pause);
    (void)psx_mod_register_function_entry_plugin(
        TK_WS_PLUGIN_ID, TK_WS_MAIN_DRAW_STR_LG_ADDR, tk_ws_on_draw_str);
    (void)psx_mod_register_function_entry_plugin(
        TK_WS_PLUGIN_ID, TK_WS_MAIN_DRAW_STR_67FE4_ADDR, tk_ws_on_draw_str);

    /* Register TCP debug inspection command (`mod_cmd` -> `tk_widescreen`). */
    (void)psx_mod_register_command(TK_WS_DEBUG_CMD_NAME, tk_ws_debug_command);
}

#endif /* !TK_WIDESCREEN_PLUGIN_STANDALONE */
