#include "tk_image_registry.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

/* =========================================================================
 * Portable FIPS 180-4 SHA-256 implementation
 * ========================================================================= */
static const uint32_t k_sha256_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static inline uint32_t sha256_rotr(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

static void sha256_transform(TkSha256Ctx *ctx, const uint8_t block[64]) {
    uint32_t w[64];
    for (size_t i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)block[i * 4u + 0u] << 24) |
               ((uint32_t)block[i * 4u + 1u] << 16) |
               ((uint32_t)block[i * 4u + 2u] << 8)  |
               ((uint32_t)block[i * 4u + 3u]);
    }
    for (size_t i = 16; i < 64; ++i) {
        uint32_t s0 = sha256_rotr(w[i - 15], 7) ^ sha256_rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = sha256_rotr(w[i - 2], 17) ^ sha256_rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = ctx->state[0];
    uint32_t b = ctx->state[1];
    uint32_t c = ctx->state[2];
    uint32_t d = ctx->state[3];
    uint32_t e = ctx->state[4];
    uint32_t f = ctx->state[5];
    uint32_t g = ctx->state[6];
    uint32_t h = ctx->state[7];

    for (size_t i = 0; i < 64; ++i) {
        uint32_t s1 = sha256_rotr(e, 6) ^ sha256_rotr(e, 11) ^ sha256_rotr(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + s1 + ch + k_sha256_k[i] + w[i];
        uint32_t s0 = sha256_rotr(a, 2) ^ sha256_rotr(a, 13) ^ sha256_rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = s0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

void tk_sha256_init(TkSha256Ctx *ctx) {
    if (!ctx) {
        return;
    }
    ctx->state[0] = 0x6a09e667u;
    ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u;
    ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu;
    ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu;
    ctx->state[7] = 0x5be0cd19u;
    ctx->bit_len = 0;
    ctx->buffer_len = 0;
}

void tk_sha256_update(TkSha256Ctx *ctx, const uint8_t *data, size_t len) {
    if (!ctx || (!data && len > 0)) {
        return;
    }
    size_t offset = 0;
    while (offset < len) {
        size_t take = 64u - ctx->buffer_len;
        if (take > len - offset) {
            take = len - offset;
        }
        memcpy(ctx->buffer + ctx->buffer_len, data + offset, take);
        ctx->buffer_len += take;
        offset += take;
        if (ctx->buffer_len == 64u) {
            sha256_transform(ctx, ctx->buffer);
            ctx->bit_len += 512u;
            ctx->buffer_len = 0;
        }
    }
}

void tk_sha256_final(TkSha256Ctx *ctx, uint8_t out[TK_SHA256_BYTES]) {
    if (!ctx || !out) {
        return;
    }
    uint64_t total_bits = ctx->bit_len + (uint64_t)ctx->buffer_len * 8u;
    ctx->buffer[ctx->buffer_len++] = 0x80u;
    if (ctx->buffer_len > 56u) {
        memset(ctx->buffer + ctx->buffer_len, 0, 64u - ctx->buffer_len);
        sha256_transform(ctx, ctx->buffer);
        ctx->buffer_len = 0;
    }
    memset(ctx->buffer + ctx->buffer_len, 0, 56u - ctx->buffer_len);
    for (size_t i = 0; i < 8u; ++i) {
        ctx->buffer[56u + i] = (uint8_t)((total_bits >> ((7u - i) * 8u)) & 0xFFu);
    }
    sha256_transform(ctx, ctx->buffer);

    for (size_t i = 0; i < 8u; ++i) {
        out[i * 4u + 0u] = (uint8_t)((ctx->state[i] >> 24) & 0xFFu);
        out[i * 4u + 1u] = (uint8_t)((ctx->state[i] >> 16) & 0xFFu);
        out[i * 4u + 2u] = (uint8_t)((ctx->state[i] >> 8) & 0xFFu);
        out[i * 4u + 3u] = (uint8_t)(ctx->state[i] & 0xFFu);
    }
    memset(ctx, 0, sizeof(*ctx));
}

void tk_sha256_compute(const uint8_t *data, size_t len, uint8_t out[TK_SHA256_BYTES]) {
    TkSha256Ctx ctx;
    tk_sha256_init(&ctx);
    tk_sha256_update(&ctx, data, len);
    tk_sha256_final(&ctx, out);
}

void tk_sha256_to_hex(const uint8_t digest[TK_SHA256_BYTES], char out_hex[TK_SHA256_HEX_LEN]) {
    static const char k_hex[] = "0123456789abcdef";
    if (!digest || !out_hex) {
        return;
    }
    for (size_t i = 0; i < TK_SHA256_BYTES; ++i) {
        out_hex[i * 2u + 0u] = k_hex[(digest[i] >> 4) & 0x0Fu];
        out_hex[i * 2u + 1u] = k_hex[digest[i] & 0x0Fu];
    }
    out_hex[64] = '\0';
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

bool tk_sha256_from_hex(const char *hex, uint8_t out_digest[TK_SHA256_BYTES]) {
    if (!hex || !out_digest) {
        return false;
    }
    for (size_t i = 0; i < TK_SHA256_BYTES; ++i) {
        int hi = hex_nibble(hex[i * 2u + 0u]);
        if (hi < 0) {
            return false;
        }
        int lo = hex_nibble(hex[i * 2u + 1u]);
        if (lo < 0) {
            return false;
        }
        out_digest[i] = (uint8_t)((hi << 4) | lo);
    }
    return hex[64] == '\0';
}

bool tk_sha256_equal(const uint8_t a[TK_SHA256_BYTES], const uint8_t b[TK_SHA256_BYTES]) {
    if (!a || !b) {
        return false;
    }
    uint8_t diff = 0;
    for (size_t i = 0; i < TK_SHA256_BYTES; ++i) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff == 0;
}

bool tk_sha256_is_zero(const uint8_t digest[TK_SHA256_BYTES]) {
    if (!digest) {
        return true;
    }
    uint8_t acc = 0;
    for (size_t i = 0; i < TK_SHA256_BYTES; ++i) {
        acc |= digest[i];
    }
    return acc == 0;
}

/* =========================================================================
 * Address normalization
 * ========================================================================= */
TkAddrSegment tk_addr_segment(uint32_t va) {
    if (va < 0x80000000u) {
        return TK_SEG_KUSEG;
    }
    if (va < 0xA0000000u) {
        return TK_SEG_KSEG0;
    }
    if (va < 0xC0000000u) {
        return TK_SEG_KSEG1;
    }
    return TK_SEG_OTHER;
}

bool tk_addr_to_phys_ram(uint32_t va, uint32_t *phys_out) {
    TkAddrSegment seg = tk_addr_segment(va);
    if (seg == TK_SEG_OTHER) {
        return false;
    }
    uint32_t offset = (seg == TK_SEG_KUSEG) ? va : (va & 0x1FFFFFFFu);
    if (offset >= TK_PS1_RAM_SIZE) {
        return false;
    }
    if (phys_out) {
        *phys_out = offset;
    }
    return true;
}

bool tk_addr_write_to_phys_ram(uint32_t va, uint32_t *phys_out) {
    TkAddrSegment seg = tk_addr_segment(va);
    if (seg == TK_SEG_OTHER) {
        return false;
    }
    uint32_t offset = (seg == TK_SEG_KUSEG) ? va : (va & 0x1FFFFFFFu);
    if (offset >= TK_PS1_RAM_MIRROR_WINDOW) {
        return false;
    }
    if (phys_out) {
        *phys_out = offset & (TK_PS1_RAM_SIZE - 1u);
    }
    return true;
}

uint32_t tk_phys_to_kseg0(uint32_t phys) {
    return 0x80000000u | (phys & (TK_PS1_RAM_SIZE - 1u));
}

bool tk_addr_same_phys_ram(uint32_t va_a, uint32_t va_b) {
    uint32_t pa = 0;
    uint32_t pb = 0;
    return tk_addr_to_phys_ram(va_a, &pa) &&
           tk_addr_to_phys_ram(va_b, &pb) &&
           pa == pb;
}

/* =========================================================================
 * Verified catalog for tk-us-19981013-uncensored (SLUS-00752)
 * From work/uncensored-probe/disc-profile-uncensored.json and inputs/.
 * ========================================================================= */
static const TkImageCatalogEntry k_catalog[TK_IMG_COUNT] = {
    {
        TK_IMG_NONE, TK_IMAGE_KIND_UNKNOWN, "<none>", 0u, 0u, 0u, 0u, 0u, 0u,
        "0000000000000000000000000000000000000000000000000000000000000000",
        "0000000000000000000000000000000000000000000000000000000000000000"
    },
    {
        TK_IMG_BOOT_SLUS, TK_IMAGE_KIND_RESIDENT_EXE,
        "SLUS_007.52", 125035u, 292864u, TK_PS1_EXE_HEADER_SIZE,
        0x801A0000u, 0x00047000u, 0x801B1F34u,
        "1cbbcbfe17dc682d4a62bf3063164cc9fb1c629d77e91d7256f3b5b45c77b4e7",
        "48ed630cca302a09b00592fca9fa2cd39d9bef545fe8153266efaa0b831b5982"
    },
    {
        TK_IMG_MAIN_GAME, TK_IMAGE_KIND_RESIDENT_EXE,
        "GAME.EXE", 125178u, 589824u, TK_PS1_EXE_HEADER_SIZE,
        0x80010000u, 0x0008F800u, 0x800665E0u,
        "b1d9bf906292b817287bd0ff2d9f3d3a4767b61f3c50e2ba4a7598001e27af31",
        "6000d85fdbe9178c3c13f6c707aa1c5847952d71ad2fdab957aa1e0d7c7da1b9"
    },
    {
        TK_IMG_OVL_PRACTICE, TK_IMAGE_KIND_OVERLAY,
        "PSXDATA/PRACTICE.BIN", 318u, 13800u, 0u,
        TK_OVERLAY_DEFAULT_LOAD_BASE, 13800u, 0u,
        "229237f56a80e775c34e6a0b428726e90766b5b50a04443a0ecbcd08bfed3446",
        "229237f56a80e775c34e6a0b428726e90766b5b50a04443a0ecbcd08bfed3446"
    },
    {
        TK_IMG_OVL_KAPE, TK_IMAGE_KIND_OVERLAY,
        "PSXDATA/KILLS/APE/KAPE.BIN", 1435u, 22576u, 0u,
        TK_OVERLAY_DEFAULT_LOAD_BASE, 22576u, 0u,
        "c6037f9a55abfb49f4b69c8472aa17f46b7827f6d70c9c46806a747ac0b1b4fc",
        "c6037f9a55abfb49f4b69c8472aa17f46b7827f6d70c9c46806a747ac0b1b4fc"
    },
    {
        TK_IMG_OVL_KCAN, TK_IMAGE_KIND_OVERLAY,
        "PSXDATA/KILLS/CANIBAL/KCAN.BIN", 1478u, 9780u, 0u,
        TK_OVERLAY_DEFAULT_LOAD_BASE, 9780u, 0u,
        "bfaa0f3f4de88137b6f57402a87311685ccef02bb2d83862a839c599ab04be11",
        "bfaa0f3f4de88137b6f57402a87311685ccef02bb2d83862a839c599ab04be11"
    },
    {
        TK_IMG_OVL_KCNT, TK_IMAGE_KIND_OVERLAY,
        "PSXDATA/KILLS/CONTORT/KCNT.BIN", 1696u, 6860u, 0u,
        TK_OVERLAY_DEFAULT_LOAD_BASE, 6860u, 0u,
        "33d951de68260302bcad5f064d0a1925326fb49a242ff5bb81a13720be4ae5e3",
        "33d951de68260302bcad5f064d0a1925326fb49a242ff5bb81a13720be4ae5e3"
    },
    {
        TK_IMG_OVL_KDMN, TK_IMAGE_KIND_OVERLAY,
        "PSXDATA/KILLS/DEMON/KDMN.BIN", 1859u, 11948u, 0u,
        TK_OVERLAY_DEFAULT_LOAD_BASE, 11948u, 0u,
        "63d6fca2b65e6e9abfae70c1ad004700b07da5dda4c607c6c725982ebae463b8",
        "63d6fca2b65e6e9abfae70c1ad004700b07da5dda4c607c6c725982ebae463b8"
    },
    {
        TK_IMG_OVL_KDOC, TK_IMAGE_KIND_OVERLAY,
        "PSXDATA/KILLS/DOCTOR/KDOC.BIN", 925u, 17452u, 0u,
        TK_OVERLAY_DEFAULT_LOAD_BASE, 17452u, 0u,
        "972ab222b4d36660c1ce10a1705c63a9def4e57f52cf778192eb707d3f28d922",
        "972ab222b4d36660c1ce10a1705c63a9def4e57f52cf778192eb707d3f28d922"
    },
    {
        TK_IMG_OVL_KDOM, TK_IMAGE_KIND_OVERLAY,
        "PSXDATA/KILLS/DOMINA/KDOM.BIN", 1234u, 14520u, 0u,
        TK_OVERLAY_DEFAULT_LOAD_BASE, 14520u, 0u,
        "931738740dceb2630ea8d3cb3f9a6615a2276c98ecafbfcb6b6c65b7caf92ccb",
        "931738740dceb2630ea8d3cb3f9a6615a2276c98ecafbfcb6b6c65b7caf92ccb"
    },
    {
        TK_IMG_OVL_KFIR, TK_IMAGE_KIND_OVERLAY,
        "PSXDATA/KILLS/FIRE/KFIR.BIN", 2059u, 18160u, 0u,
        TK_OVERLAY_DEFAULT_LOAD_BASE, 18160u, 0u,
        "7c714def40e62165a67e6da4ba1ca1909e8997486a695b04ae48d273b01efc42",
        "7c714def40e62165a67e6da4ba1ca1909e8997486a695b04ae48d273b01efc42"
    },
    {
        TK_IMG_OVL_KHAF, TK_IMAGE_KIND_OVERLAY,
        "PSXDATA/KILLS/HAFFHAFF/KHAF.BIN", 2244u, 16752u, 0u,
        TK_OVERLAY_DEFAULT_LOAD_BASE, 16752u, 0u,
        "9bb2cc5e9ef98eb84abc334b8f775bba5445fcc60b587e9584edb92338a455a5",
        "9bb2cc5e9ef98eb84abc334b8f775bba5445fcc60b587e9584edb92338a455a5"
    },
    {
        TK_IMG_OVL_KIMP, TK_IMAGE_KIND_OVERLAY,
        "PSXDATA/KILLS/IMP/KIMP.BIN", 2376u, 8844u, 0u,
        TK_OVERLAY_DEFAULT_LOAD_BASE, 8844u, 0u,
        "6e4536b1a6dd402311d42a765ac296212887e9c1c638b5b8d1e427ce48b78895",
        "6e4536b1a6dd402311d42a765ac296212887e9c1c638b5b8d1e427ce48b78895"
    },
    {
        TK_IMG_OVL_KJES, TK_IMAGE_KIND_OVERLAY,
        "PSXDATA/KILLS/JESTER/KJES.BIN", 774u, 11952u, 0u,
        TK_OVERLAY_DEFAULT_LOAD_BASE, 11952u, 0u,
        "21e75b0e0a5df4645a3e6b07252b65da5d06afcbcf79f88b07e541a1e4f14abc",
        "21e75b0e0a5df4645a3e6b07252b65da5d06afcbcf79f88b07e541a1e4f14abc"
    },
    {
        TK_IMG_OVL_KTOR, TK_IMAGE_KIND_OVERLAY,
        "PSXDATA/KILLS/TORTURE/KTOR.BIN", 557u, 18136u, 0u,
        TK_OVERLAY_DEFAULT_LOAD_BASE, 18136u, 0u,
        "f371abb77835520b2771a4d0ce068199c0c5162cce4e289dd8a1425cea8b0491",
        "f371abb77835520b2771a4d0ce068199c0c5162cce4e289dd8a1425cea8b0491"
    }
};

static bool path_equals_normalized(const char *a, const char *b) {
    if (!a || !b) {
        return false;
    }
    while (*a && *b) {
        char ca = (*a == '\\') ? '/' : (char)toupper((unsigned char)*a);
        char cb = (*b == '\\') ? '/' : (char)toupper((unsigned char)*b);
        if (ca != cb) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

const TkImageCatalogEntry *tk_image_catalog_get(TkProgramId program_id) {
    if ((unsigned)program_id >= (unsigned)TK_IMG_COUNT) {
        return NULL;
    }
    return &k_catalog[program_id];
}

const TkImageCatalogEntry *tk_image_catalog_find_by_path(const char *disc_path) {
    if (!disc_path || !disc_path[0]) {
        return NULL;
    }
    for (size_t i = 1; i < (size_t)TK_IMG_COUNT; ++i) {
        if (path_equals_normalized(disc_path, k_catalog[i].disc_path)) {
            return &k_catalog[i];
        }
    }
    return NULL;
}

const TkImageCatalogEntry *tk_image_catalog_find_by_lba(uint32_t lba) {
    if (lba == 0u) {
        return NULL;
    }
    for (size_t i = 1; i < (size_t)TK_IMG_COUNT; ++i) {
        if (k_catalog[i].lba == lba) {
            return &k_catalog[i];
        }
    }
    return NULL;
}

size_t tk_image_catalog_count(void) {
    return (size_t)TK_IMG_COUNT - 1u;
}

/* =========================================================================
 * Internal helpers
 * ========================================================================= */
static bool ranges_overlap_u32(uint32_t a_start, uint32_t a_end,
                               uint32_t b_start, uint32_t b_end) {
    return a_start < b_end && b_start < a_end;
}

static uint32_t read_le32(const uint8_t *p) {
    return ((uint32_t)p[0]) |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void add_tombstone_excluding(TkImageRegistry *reg,
                                    TkProgramId prev_prog,
                                    uint64_t prev_gen,
                                    uint32_t phys_start,
                                    uint32_t phys_end,
                                    TkInvalReason reason,
                                    size_t exclude_idx) {
    if (!reg || phys_start >= phys_end) {
        return;
    }
    size_t idx = TK_MAX_TOMBSTONES;
    for (size_t i = 0; i < TK_MAX_TOMBSTONES; ++i) {
        if (i != exclude_idx && !reg->tombstones[i].valid) {
            idx = i;
            break;
        }
    }
    if (idx == TK_MAX_TOMBSTONES) {
        idx = reg->tombstone_cursor % TK_MAX_TOMBSTONES;
        if (idx == exclude_idx) {
            idx = (idx + 1u) % TK_MAX_TOMBSTONES;
        }
        reg->tombstone_cursor = idx + 1u;
    }

    TkInvalTombstone *ts = &reg->tombstones[idx];
    ts->valid = true;
    ts->previous_program_id = prev_prog;
    ts->previous_generation = prev_gen;
    ts->phys_start = phys_start;
    ts->phys_end = phys_end;
    ts->reason = reason;
}

static void add_tombstone(TkImageRegistry *reg,
                          TkProgramId prev_prog,
                          uint64_t prev_gen,
                          uint32_t phys_start,
                          uint32_t phys_end,
                          TkInvalReason reason) {
    add_tombstone_excluding(reg, prev_prog, prev_gen, phys_start, phys_end,
                            reason, TK_MAX_TOMBSTONES);
}

/* Trim or split tombstones overlapped by a newly active range [phys_start, phys_end). */
static void clear_tombstones_in_range(TkImageRegistry *reg,
                                      uint32_t phys_start,
                                      uint32_t phys_end) {
    for (size_t i = 0; i < TK_MAX_TOMBSTONES; ++i) {
        TkInvalTombstone *ts = &reg->tombstones[i];
        if (!ts->valid) {
            continue;
        }
        if (!ranges_overlap_u32(ts->phys_start, ts->phys_end, phys_start, phys_end)) {
            continue;
        }
        if (phys_start <= ts->phys_start && phys_end >= ts->phys_end) {
            ts->valid = false;
        } else if (phys_start <= ts->phys_start && phys_end < ts->phys_end) {
            ts->phys_start = phys_end;
        } else if (phys_start > ts->phys_start && phys_end >= ts->phys_end) {
            ts->phys_end = phys_start;
        } else {
            /* Split: keep head in-place at index i and append tail elsewhere. */
            uint32_t tail_start = phys_end;
            uint32_t tail_end = ts->phys_end;
            TkProgramId prog = ts->previous_program_id;
            uint64_t gen = ts->previous_generation;
            TkInvalReason reason = ts->reason;
            ts->phys_end = phys_start;
            add_tombstone_excluding(reg, prog, gen, tail_start, tail_end, reason, i);
        }
    }
}

static TkDispatchReason inval_to_dispatch_reason(TkInvalReason reason) {
    switch (reason) {
        case TK_INVAL_OVERWRITE_TAIL:   return TK_DISPATCH_REASON_INVALIDATED_TAIL;
        case TK_INVAL_CPU_RESET:        return TK_DISPATCH_REASON_INVALIDATED_RESET;
        case TK_INVAL_SAVESTATE_RELOAD: return TK_DISPATCH_REASON_INVALIDATED_SAVESTATE;
        case TK_INVAL_DIGEST_MISMATCH:  return TK_DISPATCH_REASON_DIGEST_MISMATCH;
        case TK_INVAL_CPU_WRITE:
        case TK_INVAL_DMA_WRITE:
        case TK_INVAL_CD_LOAD:
        case TK_INVAL_OVERWRITE:
        case TK_INVAL_MANUAL:
            return TK_DISPATCH_REASON_INVALIDATED_WRITE;
        case TK_INVAL_NONE:
        default:
            return TK_DISPATCH_REASON_NO_OWNER;
    }
}

static TkPcStats *get_or_create_pc_stats(TkImageRegistry *reg,
                                         TkProgramId program_id,
                                         uint32_t pc) {
    uint32_t phys = 0;
    TkAddrSegment seg = tk_addr_segment(pc);
    uint32_t key_pc = tk_addr_to_phys_ram(pc, &phys) ? tk_phys_to_kseg0(phys) : pc;

    for (size_t i = 0; i < reg->pc_stats_count; ++i) {
        if (reg->pc_stats[i].program_id == program_id && reg->pc_stats[i].pc == key_pc) {
            reg->pc_stats[i].segment_mask |= (1u << (unsigned)seg);
            return &reg->pc_stats[i];
        }
    }

    if (reg->pc_stats_count == reg->pc_stats_cap) {
        size_t new_cap = (reg->pc_stats_cap == 0u) ? 64u : (reg->pc_stats_cap * 2u);
        TkPcStats *grown = (TkPcStats *)realloc(reg->pc_stats, new_cap * sizeof(TkPcStats));
        if (!grown) {
            return NULL;
        }
        reg->pc_stats = grown;
        reg->pc_stats_cap = new_cap;
    }

    TkPcStats *entry = &reg->pc_stats[reg->pc_stats_count++];
    memset(entry, 0, sizeof(*entry));
    entry->program_id = program_id;
    entry->pc = key_pc;
    entry->segment_mask = (1u << (unsigned)seg);
    return entry;
}

static TkExecCounters *image_phase_counters(TkImageRegistry *reg, TkProgramId program_id) {
    size_t phase = (reg->run_phase == TK_RUN_PHASE_WARM) ? 1u : 0u;
    if ((unsigned)program_id > 0u && (unsigned)program_id < (unsigned)TK_IMG_COUNT) {
        return &reg->image_stats[program_id].counters[phase];
    }
    return &reg->unowned_counters[phase];
}

static bool slot_verify_live_ram(const TkImageSlot *slot,
                                 const uint8_t *live_ram,
                                 size_t ram_size) {
    if (!slot || !live_ram) {
        return true;
    }
    uint64_t end = (uint64_t)slot->phys_start + (uint64_t)slot->size;
    if (end > (uint64_t)ram_size || end > (uint64_t)TK_PS1_RAM_SIZE) {
        return false;
    }
    uint8_t digest[TK_SHA256_BYTES];
    tk_sha256_compute(live_ram + slot->phys_start, slot->size, digest);
    return tk_sha256_equal(digest, slot->live_digest_sha256);
}

static TkImageSlot *find_active_slot_at_phys(TkImageRegistry *reg, uint32_t phys) {
    for (size_t i = 0; i < TK_MAX_IMAGE_SLOTS; ++i) {
        TkImageSlot *s = &reg->slots[i];
        if (!s->occupied || !s->active) {
            continue;
        }
        if (phys >= s->phys_start && phys < s->phys_start + s->size) {
            return s;
        }
    }
    return NULL;
}

static const TkImageSlot *find_active_slot_at_phys_const(const TkImageRegistry *reg, uint32_t phys) {
    for (size_t i = 0; i < TK_MAX_IMAGE_SLOTS; ++i) {
        const TkImageSlot *s = &reg->slots[i];
        if (!s->occupied || !s->active) {
            continue;
        }
        if (phys >= s->phys_start && phys < s->phys_start + s->size) {
            return s;
        }
    }
    return NULL;
}

static const TkInvalTombstone *find_latest_tombstone_at_phys(const TkImageRegistry *reg, uint32_t phys) {
    const TkInvalTombstone *best = NULL;
    for (size_t i = 0; i < TK_MAX_TOMBSTONES; ++i) {
        const TkInvalTombstone *ts = &reg->tombstones[i];
        if (!ts->valid) {
            continue;
        }
        if (phys >= ts->phys_start && phys < ts->phys_end) {
            if (!best || ts->previous_generation >= best->previous_generation) {
                best = ts;
            }
        }
    }
    return best;
}

static size_t invalidate_phys_span(TkImageRegistry *reg,
                                   uint32_t phys_start,
                                   uint32_t phys_end,
                                   TkInvalReason reason,
                                   bool record_tail_only,
                                   uint32_t cover_start,
                                   uint32_t cover_end) {
    size_t count = 0;
    for (size_t i = 0; i < TK_MAX_IMAGE_SLOTS; ++i) {
        TkImageSlot *s = &reg->slots[i];
        if (!s->occupied || !s->active) {
            continue;
        }
        uint32_t s_start = s->phys_start;
        uint32_t s_end = s->phys_start + s->size;
        if (!ranges_overlap_u32(s_start, s_end, phys_start, phys_end)) {
            continue;
        }

        s->active = false;
        s->last_inval_reason = reason;
        s->last_inval_phys = phys_start;
        s->last_inval_size = phys_end - phys_start;
        ++count;

        if ((unsigned)s->program_id < (unsigned)TK_IMG_COUNT) {
            reg->image_stats[s->program_id].invalidation_count++;
        }

        if (record_tail_only) {
            /* A new image covers [cover_start, cover_end). Any portion of the
             * previously active image outside [cover_start, cover_end) is a stale
             * head/tail that still retains old bytes in RAM and MUST be invalidated. */
            bool had_stale_tail = false;
            if (s_start < cover_start) {
                uint32_t head_end = (s_end < cover_start) ? s_end : cover_start;
                add_tombstone(reg, s->program_id, s->generation,
                              s_start, head_end, TK_INVAL_OVERWRITE_TAIL);
                had_stale_tail = true;
            }
            if (s_end > cover_end) {
                uint32_t tail_start = (s_start > cover_end) ? s_start : cover_end;
                add_tombstone(reg, s->program_id, s->generation,
                              tail_start, s_end, TK_INVAL_OVERWRITE_TAIL);
                had_stale_tail = true;
            }
            if (had_stale_tail && (unsigned)s->program_id < (unsigned)TK_IMG_COUNT) {
                reg->image_stats[s->program_id].tail_invalidation_count++;
            }
        } else {
            add_tombstone(reg, s->program_id, s->generation, s_start, s_end, reason);
        }
    }
    return count;
}

/* =========================================================================
 * Public registry lifecycle and configuration
 * ========================================================================= */
bool tk_image_registry_init(TkImageRegistry *reg, const char *revision_id) {
    if (!reg) {
        return false;
    }
    memset(reg, 0, sizeof(*reg));

    const char *rev = (revision_id && revision_id[0])
                          ? revision_id
                          : TK_REVISION_US_19981013_UNCENSORED;
    size_t rev_len = strlen(rev);
    if (rev_len >= TK_REVISION_ID_MAX) {
        return false;
    }
    memcpy(reg->revision_id, rev, rev_len + 1u);

    reg->overlay_load_base = TK_OVERLAY_DEFAULT_LOAD_BASE;
    reg->global_generation = 0u;
    reg->run_phase = TK_RUN_PHASE_COLD;

    for (size_t i = 0; i < (size_t)TK_IMG_COUNT; ++i) {
        reg->image_stats[i].program_id = (TkProgramId)i;
    }
    return true;
}

void tk_image_registry_destroy(TkImageRegistry *reg) {
    if (!reg) {
        return;
    }
    free(reg->bindings);
    free(reg->pc_stats);
    memset(reg, 0, sizeof(*reg));
}

bool tk_image_registry_set_overlay_base(TkImageRegistry *reg, uint32_t load_addr) {
    if (!reg) {
        return false;
    }
    uint32_t phys = 0;
    if (!tk_addr_to_phys_ram(load_addr, &phys) || (phys & 3u) != 0u) {
        return false;
    }
    reg->overlay_load_base = tk_phys_to_kseg0(phys);
    return true;
}

uint32_t tk_image_registry_get_overlay_base(const TkImageRegistry *reg) {
    return reg ? reg->overlay_load_base : 0u;
}

void tk_image_registry_set_run_phase(TkImageRegistry *reg, TkRunPhase phase) {
    if (!reg) {
        return;
    }
    reg->run_phase = (phase == TK_RUN_PHASE_WARM) ? TK_RUN_PHASE_WARM : TK_RUN_PHASE_COLD;
}

/* =========================================================================
 * Image loading and invalidation
 * ========================================================================= */
bool tk_image_registry_load_image(TkImageRegistry *reg,
                                  TkProgramId program_id,
                                  uint32_t load_addr,
                                  const uint8_t *bytes,
                                  uint32_t size,
                                  uint64_t *out_generation) {
    if (!reg || !bytes || size == 0u) {
        return false;
    }
    const TkImageCatalogEntry *cat = tk_image_catalog_get(program_id);
    if (!cat || program_id == TK_IMG_NONE) {
        return false;
    }

    uint32_t eff_load_addr = load_addr;
    if (eff_load_addr == 0u) {
        eff_load_addr = (cat->kind == TK_IMAGE_KIND_OVERLAY)
                            ? reg->overlay_load_base
                            : cat->default_load_addr;
    }

    uint32_t phys_start = 0;
    if (!tk_addr_to_phys_ram(eff_load_addr, &phys_start) || (phys_start & 3u) != 0u) {
        return false;
    }
    if ((uint64_t)phys_start + (uint64_t)size > (uint64_t)TK_PS1_RAM_SIZE) {
        return false;
    }
    uint32_t phys_end = phys_start + size;

    /* Invalidate any previously active instance of the same program_id (e.g., relocated)
     * as well as any active image whose span overlaps [phys_start, phys_end). */
    for (size_t i = 0; i < TK_MAX_IMAGE_SLOTS; ++i) {
        TkImageSlot *s = &reg->slots[i];
        if (!s->occupied || !s->active) {
            continue;
        }
        if (s->program_id == program_id &&
            !ranges_overlap_u32(s->phys_start, s->phys_start + s->size, phys_start, phys_end)) {
            s->active = false;
            s->last_inval_reason = TK_INVAL_OVERWRITE;
            s->last_inval_phys = s->phys_start;
            s->last_inval_size = s->size;
            add_tombstone(reg, s->program_id, s->generation,
                          s->phys_start, s->phys_start + s->size, TK_INVAL_OVERWRITE);
            reg->image_stats[s->program_id].invalidation_count++;
        }
    }

    (void)invalidate_phys_span(reg, phys_start, phys_end, TK_INVAL_OVERWRITE,
                               true, phys_start, phys_end);

    /* Clear tombstones specifically inside the newly loaded range, leaving any
     * stale tail tombstones outside [phys_start, phys_end) intact. */
    clear_tombstones_in_range(reg, phys_start, phys_end);

    /* Select a slot: reuse existing slot for this program_id if available, else first free/inactive. */
    TkImageSlot *target = NULL;
    for (size_t i = 0; i < TK_MAX_IMAGE_SLOTS; ++i) {
        if (reg->slots[i].occupied && reg->slots[i].program_id == program_id) {
            target = &reg->slots[i];
            break;
        }
    }
    if (!target) {
        for (size_t i = 0; i < TK_MAX_IMAGE_SLOTS; ++i) {
            if (!reg->slots[i].occupied) {
                target = &reg->slots[i];
                break;
            }
        }
    }
    if (!target) {
        for (size_t i = 0; i < TK_MAX_IMAGE_SLOTS; ++i) {
            if (!reg->slots[i].active) {
                target = &reg->slots[i];
                break;
            }
        }
    }
    if (!target) {
        return false;
    }

    uint8_t digest[TK_SHA256_BYTES];
    tk_sha256_compute(bytes, size, digest);

    uint8_t expected[TK_SHA256_BYTES];
    const char *expected_hex = (cat->expected_payload_sha256_hex && cat->expected_payload_sha256_hex[0])
        ? cat->expected_payload_sha256_hex
        : cat->expected_sha256_hex;
    bool expected_ok = tk_sha256_from_hex(expected_hex, expected);

    reg->global_generation++;
    uint64_t gen = reg->global_generation;

    target->occupied = true;
    target->active = true;
    target->program_id = program_id;
    target->kind = cat->kind;
    target->phys_start = phys_start;
    target->size = size;
    target->canonical_load_addr = tk_phys_to_kseg0(phys_start);
    target->entry_pc = cat->entry_pc;
    target->generation = gen;
    memcpy(target->live_digest_sha256, digest, TK_SHA256_BYTES);
    target->matches_expected_digest = expected_ok && tk_sha256_equal(digest, expected);
    target->last_inval_reason = TK_INVAL_NONE;
    target->last_inval_phys = 0u;
    target->last_inval_size = 0u;

    reg->image_stats[program_id].load_count++;

    if (out_generation) {
        *out_generation = gen;
    }
    return true;
}

bool tk_image_registry_load_psx_exe(TkImageRegistry *reg,
                                    TkProgramId program_id,
                                    const uint8_t *exe_file,
                                    size_t exe_file_size,
                                    bool verify_expected_file_sha256,
                                    uint64_t *out_generation) {
    if (!reg || !exe_file || exe_file_size < TK_PS1_EXE_HEADER_SIZE) {
        return false;
    }
    const TkImageCatalogEntry *cat = tk_image_catalog_get(program_id);
    if (!cat || cat->kind != TK_IMAGE_KIND_RESIDENT_EXE) {
        return false;
    }
    if (memcmp(exe_file, "PS-X EXE", 8u) != 0) {
        return false;
    }

    uint8_t file_digest[TK_SHA256_BYTES];
    tk_sha256_compute(exe_file, exe_file_size, file_digest);

    uint8_t expected[TK_SHA256_BYTES];
    bool expected_ok = tk_sha256_from_hex(cat->expected_sha256_hex, expected);
    bool file_matches = expected_ok && tk_sha256_equal(file_digest, expected);
    if (verify_expected_file_sha256 && !file_matches) {
        return false;
    }

    uint32_t hdr_pc   = read_le32(exe_file + 0x10u);
    uint32_t hdr_load = read_le32(exe_file + 0x18u);
    uint32_t hdr_size = read_le32(exe_file + 0x1Cu);

    uint32_t hdr_pc_phys = 0u;
    if (hdr_size == 0u ||
        !tk_addr_to_phys_ram(hdr_pc, &hdr_pc_phys) || (hdr_pc_phys & 3u) != 0u ||
        (uint64_t)TK_PS1_EXE_HEADER_SIZE + (uint64_t)hdr_size > (uint64_t)exe_file_size) {
        return false;
    }

    uint64_t gen = 0;
    if (!tk_image_registry_load_image(reg, program_id, hdr_load,
                                      exe_file + TK_PS1_EXE_HEADER_SIZE,
                                      hdr_size, &gen)) {
        return false;
    }

    for (size_t i = 0; i < TK_MAX_IMAGE_SLOTS; ++i) {
        TkImageSlot *s = &reg->slots[i];
        if (s->occupied && s->active && s->program_id == program_id && s->generation == gen) {
            s->entry_pc = hdr_pc;
            s->matches_expected_digest = file_matches;
            break;
        }
    }

    if (out_generation) {
        *out_generation = gen;
    }
    return true;
}

size_t tk_image_registry_invalidate_range(TkImageRegistry *reg,
                                          uint32_t addr,
                                          uint32_t size,
                                          TkInvalReason reason) {
    if (!reg || size == 0u) {
        return 0u;
    }

    uint32_t phys_start = 0;
    if (!tk_addr_write_to_phys_ram(addr, &phys_start)) {
        return 0u;
    }

    size_t invalidated = 0u;
    if (size >= TK_PS1_RAM_SIZE) {
        invalidated = invalidate_phys_span(reg, 0u, TK_PS1_RAM_SIZE, reason, false, 0u, 0u);
    } else {
        uint64_t end64 = (uint64_t)phys_start + (uint64_t)size;
        if (end64 <= (uint64_t)TK_PS1_RAM_SIZE) {
            invalidated = invalidate_phys_span(reg, phys_start, (uint32_t)end64, reason, false, 0u, 0u);
        } else {
            /* Hardware 2 MiB mirror wraparound. */
            uint32_t wrap_end = (uint32_t)(end64 - (uint64_t)TK_PS1_RAM_SIZE);
            invalidated += invalidate_phys_span(reg, phys_start, TK_PS1_RAM_SIZE, reason, false, 0u, 0u);
            invalidated += invalidate_phys_span(reg, 0u, wrap_end, reason, false, 0u, 0u);
        }
    }

    if (invalidated > 0u) {
        reg->global_generation++;
    }
    return invalidated;
}

static size_t invalidate_all_active(TkImageRegistry *reg, TkInvalReason reason) {
    if (!reg) {
        return 0u;
    }
    size_t count = invalidate_phys_span(reg, 0u, TK_PS1_RAM_SIZE, reason, false, 0u, 0u);
    reg->global_generation++;
    return count;
}

size_t tk_image_registry_on_cpu_reset(TkImageRegistry *reg) {
    return invalidate_all_active(reg, TK_INVAL_CPU_RESET);
}

size_t tk_image_registry_on_savestate_reload(TkImageRegistry *reg) {
    return invalidate_all_active(reg, TK_INVAL_SAVESTATE_RELOAD);
}

/* =========================================================================
 * Ownership queries
 * ========================================================================= */
bool tk_image_registry_find_active_at(const TkImageRegistry *reg,
                                      uint32_t va,
                                      TkImageSlot *out_slot) {
    if (!reg) {
        return false;
    }
    uint32_t phys = 0;
    if (!tk_addr_to_phys_ram(va, &phys)) {
        return false;
    }
    const TkImageSlot *s = find_active_slot_at_phys_const(reg, phys);
    if (!s) {
        return false;
    }
    if (out_slot) {
        *out_slot = *s;
    }
    return true;
}

bool tk_image_registry_get_active_program(const TkImageRegistry *reg,
                                          TkProgramId program_id,
                                          TkImageSlot *out_slot) {
    if (!reg || program_id == TK_IMG_NONE) {
        return false;
    }
    for (size_t i = 0; i < TK_MAX_IMAGE_SLOTS; ++i) {
        const TkImageSlot *s = &reg->slots[i];
        if (s->occupied && s->active && s->program_id == program_id) {
            if (out_slot) {
                *out_slot = *s;
            }
            return true;
        }
    }
    return false;
}

bool tk_image_registry_find_tombstone_at(const TkImageRegistry *reg,
                                         uint32_t va,
                                         TkInvalTombstone *out_tombstone) {
    if (!reg) {
        return false;
    }
    uint32_t phys = 0;
    if (!tk_addr_to_phys_ram(va, &phys)) {
        return false;
    }
    const TkInvalTombstone *ts = find_latest_tombstone_at_phys(reg, phys);
    if (!ts) {
        return false;
    }
    if (out_tombstone) {
        *out_tombstone = *ts;
    }
    return true;
}

/* =========================================================================
 * Native target binding and 6-tuple keyed dispatch
 * ========================================================================= */
bool tk_image_registry_register_native(TkImageRegistry *reg,
                                       const TkDispatchKey *key,
                                       TkNativeDispatchFn fn,
                                       void *user_data,
                                       bool pin_generation) {
    if (!reg || !key || !fn) {
        return false;
    }
    if (!memchr(key->revision_id, '\0', TK_REVISION_ID_MAX) ||
        strcmp(key->revision_id, reg->revision_id) != 0) {
        return false;
    }
    if (key->program_id == TK_IMG_NONE || (unsigned)key->program_id >= (unsigned)TK_IMG_COUNT) {
        return false;
    }
    if (tk_sha256_is_zero(key->byte_digest_sha256)) {
        return false;
    }

    uint32_t phys_load = 0;
    uint32_t phys_pc = 0;
    if (!tk_addr_to_phys_ram(key->load_addr, &phys_load) ||
        !tk_addr_to_phys_ram(key->pc, &phys_pc) ||
        (phys_pc & 3u) != 0u) {
        return false;
    }

    /* Update existing binding if same key identity. */
    for (size_t i = 0; i < reg->binding_count; ++i) {
        TkNativeBinding *b = &reg->bindings[i];
        bool same = (strcmp(b->key.revision_id, key->revision_id) == 0) &&
                    (b->key.program_id == key->program_id) &&
                    (b->phys_load_addr == phys_load) &&
                    (b->phys_pc == phys_pc) &&
                    tk_sha256_equal(b->key.byte_digest_sha256, key->byte_digest_sha256) &&
                    (b->pin_generation == pin_generation) &&
                    (!pin_generation || b->key.generation == key->generation);
        if (same) {
            b->key.generation = key->generation;
            b->fn = fn;
            b->user_data = user_data;
            return true;
        }
    }

    if (reg->binding_count == reg->binding_cap) {
        size_t new_cap = (reg->binding_cap == 0u) ? 64u : (reg->binding_cap * 2u);
        TkNativeBinding *grown = (TkNativeBinding *)realloc(reg->bindings,
                                                            new_cap * sizeof(TkNativeBinding));
        if (!grown) {
            return false;
        }
        reg->bindings = grown;
        reg->binding_cap = new_cap;
    }

    TkNativeBinding *b = &reg->bindings[reg->binding_count++];
    memset(b, 0, sizeof(*b));
    b->key = *key;
    b->key.load_addr = tk_phys_to_kseg0(phys_load);
    b->key.pc = tk_phys_to_kseg0(phys_pc);
    b->phys_load_addr = phys_load;
    b->phys_pc = phys_pc;
    b->pin_generation = pin_generation;
    b->fn = fn;
    b->user_data = user_data;
    return true;
}

bool tk_image_registry_build_dispatch_key(const TkImageRegistry *reg,
                                          uint32_t pc,
                                          const uint8_t *live_ram,
                                          size_t ram_size,
                                          TkDispatchKey *out_key,
                                          TkDispatchReason *out_reason) {
    if (!reg || !out_key) {
        if (out_reason) {
            *out_reason = TK_DISPATCH_REASON_BAD_ADDR;
        }
        return false;
    }

    uint32_t phys_pc = 0;
    if (!tk_addr_to_phys_ram(pc, &phys_pc)) {
        if (out_reason) {
            *out_reason = TK_DISPATCH_REASON_BAD_ADDR;
        }
        return false;
    }
    if ((phys_pc & 3u) != 0u) {
        if (out_reason) {
            *out_reason = TK_DISPATCH_REASON_UNALIGNED_PC;
        }
        return false;
    }

    const TkImageSlot *slot = find_active_slot_at_phys_const(reg, phys_pc);
    if (!slot) {
        const TkInvalTombstone *ts = find_latest_tombstone_at_phys(reg, phys_pc);
        if (out_reason) {
            *out_reason = ts ? inval_to_dispatch_reason(ts->reason) : TK_DISPATCH_REASON_NO_OWNER;
        }
        return false;
    }

    if (live_ram && !slot_verify_live_ram(slot, live_ram, ram_size)) {
        if (out_reason) {
            *out_reason = TK_DISPATCH_REASON_DIGEST_MISMATCH;
        }
        return false;
    }

    memset(out_key, 0, sizeof(*out_key));
    memcpy(out_key->revision_id, reg->revision_id, TK_REVISION_ID_MAX);
    out_key->program_id = slot->program_id;
    out_key->load_addr = slot->canonical_load_addr;
    out_key->generation = slot->generation;
    memcpy(out_key->byte_digest_sha256, slot->live_digest_sha256, TK_SHA256_BYTES);
    out_key->pc = tk_phys_to_kseg0(phys_pc);

    if (out_reason) {
        *out_reason = TK_DISPATCH_REASON_OK;
    }
    return true;
}

bool tk_image_registry_validate_key(const TkImageRegistry *reg,
                                    const TkDispatchKey *key,
                                    const uint8_t *live_ram,
                                    size_t ram_size,
                                    TkDispatchReason *out_reason) {
    if (!reg || !key) {
        if (out_reason) {
            *out_reason = TK_DISPATCH_REASON_KEY_MISMATCH;
        }
        return false;
    }
    if (!memchr(key->revision_id, '\0', TK_REVISION_ID_MAX) ||
        strcmp(key->revision_id, reg->revision_id) != 0) {
        if (out_reason) {
            *out_reason = TK_DISPATCH_REASON_KEY_MISMATCH;
        }
        return false;
    }

    uint32_t key_phys_load = 0;
    uint32_t key_phys_pc = 0;
    if (!tk_addr_to_phys_ram(key->load_addr, &key_phys_load) ||
        !tk_addr_to_phys_ram(key->pc, &key_phys_pc)) {
        if (out_reason) {
            *out_reason = TK_DISPATCH_REASON_BAD_ADDR;
        }
        return false;
    }
    if ((key_phys_pc & 3u) != 0u) {
        if (out_reason) {
            *out_reason = TK_DISPATCH_REASON_UNALIGNED_PC;
        }
        return false;
    }

    TkDispatchKey live_key;
    TkDispatchReason reason = TK_DISPATCH_REASON_OK;
    if (!tk_image_registry_build_dispatch_key(reg, key->pc, live_ram, ram_size, &live_key, &reason)) {
        if (out_reason) {
            *out_reason = reason;
        }
        return false;
    }

    uint32_t live_phys_load = 0;
    uint32_t live_phys_pc = 0;
    (void)tk_addr_to_phys_ram(live_key.load_addr, &live_phys_load);
    (void)tk_addr_to_phys_ram(live_key.pc, &live_phys_pc);

    if (live_key.program_id != key->program_id ||
        live_phys_load != key_phys_load ||
        live_key.generation != key->generation ||
        live_phys_pc != key_phys_pc ||
        !tk_sha256_equal(live_key.byte_digest_sha256, key->byte_digest_sha256)) {
        if (out_reason) {
            *out_reason = TK_DISPATCH_REASON_KEY_MISMATCH;
        }
        return false;
    }

    if (out_reason) {
        *out_reason = TK_DISPATCH_REASON_OK;
    }
    return true;
}

static const TkNativeBinding *find_native_binding(const TkImageRegistry *reg,
                                                  const TkDispatchKey *live_key) {
    uint32_t phys_load = 0;
    uint32_t phys_pc = 0;
    if (!tk_addr_to_phys_ram(live_key->load_addr, &phys_load) ||
        !tk_addr_to_phys_ram(live_key->pc, &phys_pc)) {
        return NULL;
    }

    for (size_t i = 0; i < reg->binding_count; ++i) {
        const TkNativeBinding *b = &reg->bindings[i];
        if (strcmp(b->key.revision_id, live_key->revision_id) != 0) {
            continue;
        }
        if (b->key.program_id != live_key->program_id) {
            continue;
        }
        if (b->phys_load_addr != phys_load || b->phys_pc != phys_pc) {
            continue;
        }
        if (!tk_sha256_equal(b->key.byte_digest_sha256, live_key->byte_digest_sha256)) {
            continue;
        }
        if (b->pin_generation && b->key.generation != live_key->generation) {
            continue;
        }
        return b;
    }
    return NULL;
}

static void record_dispatch_outcome(TkImageRegistry *reg,
                                    TkProgramId program_id,
                                    uint32_t pc,
                                    bool is_native,
                                    bool is_stale_rejection) {
    size_t phase = (reg->run_phase == TK_RUN_PHASE_WARM) ? 1u : 0u;
    TkExecCounters *img_c = image_phase_counters(reg, program_id);
    TkPcStats *pc_s = get_or_create_pc_stats(reg, program_id, pc);

    if (is_native) {
        img_c->native_hits++;
        if (pc_s) {
            pc_s->counters[phase].native_hits++;
        }
    } else {
        img_c->fallback_entries++;
        img_c->fallback_calls++;
        if (is_stale_rejection) {
            img_c->stale_rejections++;
        }
        if (pc_s) {
            pc_s->counters[phase].fallback_entries++;
            pc_s->counters[phase].fallback_calls++;
            if (is_stale_rejection) {
                pc_s->counters[phase].stale_rejections++;
            }
        }
    }
}

TkDispatchStatus tk_image_registry_dispatch(TkImageRegistry *reg,
                                            uint32_t pc,
                                            const uint8_t *live_ram,
                                            size_t ram_size,
                                            TkDispatchResult *out_result) {
    TkDispatchResult res;
    memset(&res, 0, sizeof(res));
    res.status = TK_DISPATCH_FALLBACK;
    res.reason = TK_DISPATCH_REASON_NO_OWNER;

    if (!reg) {
        res.reason = TK_DISPATCH_REASON_BAD_ADDR;
        if (out_result) {
            *out_result = res;
        }
        return res.status;
    }

    uint32_t phys_pc = 0;
    if (!tk_addr_to_phys_ram(pc, &phys_pc)) {
        res.reason = TK_DISPATCH_REASON_BAD_ADDR;
        record_dispatch_outcome(reg, TK_IMG_NONE, pc, false, false);
        if (out_result) {
            *out_result = res;
        }
        return res.status;
    }
    if ((phys_pc & 3u) != 0u) {
        res.reason = TK_DISPATCH_REASON_UNALIGNED_PC;
        record_dispatch_outcome(reg, TK_IMG_NONE, pc, false, false);
        if (out_result) {
            *out_result = res;
        }
        return res.status;
    }

    TkImageSlot *slot = find_active_slot_at_phys(reg, phys_pc);
    if (!slot) {
        const TkInvalTombstone *ts = find_latest_tombstone_at_phys(reg, phys_pc);
        if (ts) {
            res.reason = inval_to_dispatch_reason(ts->reason);
            res.last_inval_reason = ts->reason;
            record_dispatch_outcome(reg, ts->previous_program_id, pc, false, true);
        } else {
            res.reason = TK_DISPATCH_REASON_NO_OWNER;
            record_dispatch_outcome(reg, TK_IMG_NONE, pc, false, false);
        }
        if (out_result) {
            *out_result = res;
        }
        return res.status;
    }

    /* Live RAM integrity verification: detect silent uninstrumented overwrites immediately. */
    if (live_ram && !slot_verify_live_ram(slot, live_ram, ram_size)) {
        TkProgramId prog = slot->program_id;
        slot->active = false;
        slot->last_inval_reason = TK_INVAL_DIGEST_MISMATCH;
        slot->last_inval_phys = slot->phys_start;
        slot->last_inval_size = slot->size;
        add_tombstone(reg, slot->program_id, slot->generation,
                      slot->phys_start, slot->phys_start + slot->size,
                      TK_INVAL_DIGEST_MISMATCH);
        reg->image_stats[prog].invalidation_count++;
        reg->global_generation++;

        res.reason = TK_DISPATCH_REASON_DIGEST_MISMATCH;
        res.last_inval_reason = TK_INVAL_DIGEST_MISMATCH;
        record_dispatch_outcome(reg, prog, pc, false, true);
        if (out_result) {
            *out_result = res;
        }
        return res.status;
    }

    memcpy(res.key.revision_id, reg->revision_id, TK_REVISION_ID_MAX);
    res.key.program_id = slot->program_id;
    res.key.load_addr = slot->canonical_load_addr;
    res.key.generation = slot->generation;
    memcpy(res.key.byte_digest_sha256, slot->live_digest_sha256, TK_SHA256_BYTES);
    res.key.pc = tk_phys_to_kseg0(phys_pc);

    const TkNativeBinding *b = find_native_binding(reg, &res.key);
    if (!b) {
        res.status = TK_DISPATCH_FALLBACK;
        res.reason = TK_DISPATCH_REASON_UNCOMPILED_PC;
        record_dispatch_outcome(reg, slot->program_id, pc, false, false);
        if (out_result) {
            *out_result = res;
        }
        return res.status;
    }

    res.status = TK_DISPATCH_NATIVE;
    res.reason = TK_DISPATCH_REASON_OK;
    res.fn = b->fn;
    res.user_data = b->user_data;
    record_dispatch_outcome(reg, slot->program_id, pc, true, false);
    if (out_result) {
        *out_result = res;
    }
    return res.status;
}

TkDispatchStatus tk_image_registry_dispatch_keyed(TkImageRegistry *reg,
                                                  const TkDispatchKey *key,
                                                  const uint8_t *live_ram,
                                                  size_t ram_size,
                                                  TkDispatchResult *out_result) {
    TkDispatchResult res;
    memset(&res, 0, sizeof(res));
    res.status = TK_DISPATCH_FALLBACK;
    res.reason = TK_DISPATCH_REASON_KEY_MISMATCH;

    if (!reg || !key) {
        if (out_result) {
            *out_result = res;
        }
        return res.status;
    }

    TkDispatchReason reason = TK_DISPATCH_REASON_OK;
    if (!tk_image_registry_validate_key(reg, key, live_ram, ram_size, &reason)) {
        res.reason = reason;
        uint32_t phys_pc = 0;
        if (tk_addr_to_phys_ram(key->pc, &phys_pc)) {
            const TkInvalTombstone *ts = find_latest_tombstone_at_phys(reg, phys_pc);
            if (ts) {
                res.last_inval_reason = ts->reason;
            }
        }
        record_dispatch_outcome(reg, key->program_id, key->pc, false, true);
        if (out_result) {
            *out_result = res;
        }
        return res.status;
    }

    /* Single-pass dispatch: live RAM was already verified inside validate_key() above,
     * so pass live_ram=NULL to avoid hashing the entire resident image twice. */
    return tk_image_registry_dispatch(reg, key->pc, NULL, 0u, out_result);
}

/* =========================================================================
 * Counters and JSON/CSV coverage export
 * ========================================================================= */
void tk_image_registry_record_fallback(TkImageRegistry *reg,
                                       TkProgramId program_id,
                                       uint32_t pc,
                                       uint64_t entries,
                                       uint64_t calls,
                                       uint64_t cycles) {
    if (!reg) {
        return;
    }
    size_t phase = (reg->run_phase == TK_RUN_PHASE_WARM) ? 1u : 0u;
    TkExecCounters *img_c = image_phase_counters(reg, program_id);
    img_c->fallback_entries += entries;
    img_c->fallback_calls += calls;
    img_c->fallback_cycles += cycles;

    TkPcStats *pc_s = get_or_create_pc_stats(reg, program_id, pc);
    if (pc_s) {
        pc_s->counters[phase].fallback_entries += entries;
        pc_s->counters[phase].fallback_calls += calls;
        pc_s->counters[phase].fallback_cycles += cycles;
    }
}

bool tk_image_registry_get_image_stats(const TkImageRegistry *reg,
                                       TkProgramId program_id,
                                       TkImageStats *out_stats) {
    if (!reg || !out_stats || (unsigned)program_id >= (unsigned)TK_IMG_COUNT) {
        return false;
    }
    *out_stats = reg->image_stats[program_id];
    return true;
}

bool tk_image_registry_get_pc_stats(const TkImageRegistry *reg,
                                    TkProgramId program_id,
                                    uint32_t pc,
                                    TkPcStats *out_stats) {
    if (!reg || !out_stats) {
        return false;
    }
    uint32_t phys = 0;
    uint32_t key_pc = tk_addr_to_phys_ram(pc, &phys) ? tk_phys_to_kseg0(phys) : pc;
    for (size_t i = 0; i < reg->pc_stats_count; ++i) {
        if (reg->pc_stats[i].program_id == program_id && reg->pc_stats[i].pc == key_pc) {
            *out_stats = reg->pc_stats[i];
            return true;
        }
    }
    return false;
}

typedef struct TkStrBuf {
    char  *data;
    size_t cap;
    size_t len;
    bool   overflow;
} TkStrBuf;

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
static void sb_appendf(TkStrBuf *sb, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char *dst = (sb->data && sb->len < sb->cap) ? (sb->data + sb->len) : NULL;
    size_t avail = (sb->data && sb->len < sb->cap) ? (sb->cap - sb->len) : 0u;
    int n = vsnprintf(dst, avail, fmt, ap);
    va_end(ap);
    if (n < 0) {
        sb->overflow = true;
        return;
    }
    size_t un = (size_t)n;
    if (!sb->data || sb->len + un >= sb->cap) {
        sb->overflow = true;
    }
    sb->len += un;
}

static void sb_append_json_str(TkStrBuf *sb, const char *s) {
    sb_appendf(sb, "\"");
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
            if (*p == '"' || *p == '\\') {
                sb_appendf(sb, "\\%c", (char)*p);
            } else if (*p < 0x20u) {
                sb_appendf(sb, "\\u%04x", (unsigned)*p);
            } else {
                sb_appendf(sb, "%c", (char)*p);
            }
        }
    }
    sb_appendf(sb, "\"");
}

static const TkImageSlot *find_latest_slot_for_program(const TkImageRegistry *reg,
                                                       TkProgramId program_id) {
    const TkImageSlot *best = NULL;
    for (size_t i = 0; i < TK_MAX_IMAGE_SLOTS; ++i) {
        const TkImageSlot *s = &reg->slots[i];
        if (s->occupied && s->program_id == program_id) {
            if (!best || s->generation >= best->generation) {
                best = s;
            }
        }
    }
    return best;
}

bool tk_image_registry_export_coverage_json(const TkImageRegistry *reg,
                                            char *buf,
                                            size_t buf_cap,
                                            size_t *out_len) {
    if (!reg) {
        return false;
    }
    TkStrBuf sb = { buf, buf_cap, 0u, false };
    if (buf && buf_cap > 0u) {
        buf[0] = '\0';
    }

    sb_appendf(&sb, "{\n  \"revision_id\": ");
    sb_append_json_str(&sb, reg->revision_id);
    sb_appendf(&sb, ",\n  \"overlay_load_base\": \"0x%08X\",\n", reg->overlay_load_base);
    sb_appendf(&sb, "  \"global_generation\": %llu,\n", (unsigned long long)reg->global_generation);
    sb_appendf(&sb, "  \"run_phase\": \"%s\",\n",
               (reg->run_phase == TK_RUN_PHASE_WARM) ? "warm" : "cold");
    sb_appendf(&sb, "  \"images\": [\n");

    for (size_t i = 1; i < (size_t)TK_IMG_COUNT; ++i) {
        const TkImageCatalogEntry *cat = &k_catalog[i];
        const TkImageStats *st = &reg->image_stats[i];
        const TkImageSlot *slot = find_latest_slot_for_program(reg, (TkProgramId)i);
        char live_hex[TK_SHA256_HEX_LEN];
        if (slot) {
            tk_sha256_to_hex(slot->live_digest_sha256, live_hex);
        } else {
            live_hex[0] = '\0';
        }

        sb_appendf(&sb, "    {\n");
        sb_appendf(&sb, "      \"program_id\": %u,\n", (unsigned)cat->program_id);
        sb_appendf(&sb, "      \"name\": ");
        sb_append_json_str(&sb, cat->disc_path);
        sb_appendf(&sb, ",\n      \"kind\": \"%s\",\n", tk_image_kind_name(cat->kind));
        sb_appendf(&sb, "      \"active\": %s,\n", (slot && slot->active) ? "true" : "false");
        sb_appendf(&sb, "      \"load_addr\": \"0x%08X\",\n",
                   slot ? slot->canonical_load_addr : cat->default_load_addr);
        sb_appendf(&sb, "      \"size\": %u,\n", slot ? slot->size : cat->mapped_size);
        sb_appendf(&sb, "      \"generation\": %llu,\n",
                   (unsigned long long)(slot ? slot->generation : 0u));
        sb_appendf(&sb, "      \"expected_sha256\": \"%s\",\n", cat->expected_sha256_hex);
        sb_appendf(&sb, "      \"live_sha256\": \"%s\",\n", live_hex);
        sb_appendf(&sb, "      \"loads\": %llu,\n", (unsigned long long)st->load_count);
        sb_appendf(&sb, "      \"invalidations\": %llu,\n", (unsigned long long)st->invalidation_count);
        sb_appendf(&sb, "      \"tail_invalidations\": %llu,\n", (unsigned long long)st->tail_invalidation_count);
        sb_appendf(&sb,
                   "      \"cold\": {\"native_hits\": %llu, \"fallback_entries\": %llu, "
                   "\"fallback_calls\": %llu, \"fallback_cycles\": %llu, \"stale_rejections\": %llu},\n",
                   (unsigned long long)st->counters[TK_RUN_PHASE_COLD].native_hits,
                   (unsigned long long)st->counters[TK_RUN_PHASE_COLD].fallback_entries,
                   (unsigned long long)st->counters[TK_RUN_PHASE_COLD].fallback_calls,
                   (unsigned long long)st->counters[TK_RUN_PHASE_COLD].fallback_cycles,
                   (unsigned long long)st->counters[TK_RUN_PHASE_COLD].stale_rejections);
        sb_appendf(&sb,
                   "      \"warm\": {\"native_hits\": %llu, \"fallback_entries\": %llu, "
                   "\"fallback_calls\": %llu, \"fallback_cycles\": %llu, \"stale_rejections\": %llu}\n",
                   (unsigned long long)st->counters[TK_RUN_PHASE_WARM].native_hits,
                   (unsigned long long)st->counters[TK_RUN_PHASE_WARM].fallback_entries,
                   (unsigned long long)st->counters[TK_RUN_PHASE_WARM].fallback_calls,
                   (unsigned long long)st->counters[TK_RUN_PHASE_WARM].fallback_cycles,
                   (unsigned long long)st->counters[TK_RUN_PHASE_WARM].stale_rejections);
        sb_appendf(&sb, "    }%s\n", (i + 1u < (size_t)TK_IMG_COUNT) ? "," : "");
    }

    sb_appendf(&sb, "  ],\n  \"pcs\": [\n");
    for (size_t i = 0; i < reg->pc_stats_count; ++i) {
        const TkPcStats *p = &reg->pc_stats[i];
        const TkImageCatalogEntry *cat = tk_image_catalog_get(p->program_id);
        const char *prog_name = cat ? cat->disc_path : "<unowned>";

        sb_appendf(&sb, "    {\n");
        sb_appendf(&sb, "      \"program_id\": %u,\n", (unsigned)p->program_id);
        sb_appendf(&sb, "      \"program_name\": ");
        sb_append_json_str(&sb, prog_name);
        sb_appendf(&sb, ",\n      \"pc\": \"0x%08X\",\n", p->pc);
        sb_appendf(&sb, "      \"segment_mask\": %u,\n", p->segment_mask);
        sb_appendf(&sb,
                   "      \"cold\": {\"native_hits\": %llu, \"fallback_entries\": %llu, "
                   "\"fallback_calls\": %llu, \"fallback_cycles\": %llu, \"stale_rejections\": %llu},\n",
                   (unsigned long long)p->counters[TK_RUN_PHASE_COLD].native_hits,
                   (unsigned long long)p->counters[TK_RUN_PHASE_COLD].fallback_entries,
                   (unsigned long long)p->counters[TK_RUN_PHASE_COLD].fallback_calls,
                   (unsigned long long)p->counters[TK_RUN_PHASE_COLD].fallback_cycles,
                   (unsigned long long)p->counters[TK_RUN_PHASE_COLD].stale_rejections);
        sb_appendf(&sb,
                   "      \"warm\": {\"native_hits\": %llu, \"fallback_entries\": %llu, "
                   "\"fallback_calls\": %llu, \"fallback_cycles\": %llu, \"stale_rejections\": %llu}\n",
                   (unsigned long long)p->counters[TK_RUN_PHASE_WARM].native_hits,
                   (unsigned long long)p->counters[TK_RUN_PHASE_WARM].fallback_entries,
                   (unsigned long long)p->counters[TK_RUN_PHASE_WARM].fallback_calls,
                   (unsigned long long)p->counters[TK_RUN_PHASE_WARM].fallback_cycles,
                   (unsigned long long)p->counters[TK_RUN_PHASE_WARM].stale_rejections);
        sb_appendf(&sb, "    }%s\n", (i + 1u < reg->pc_stats_count) ? "," : "");
    }
    sb_appendf(&sb, "  ]\n}\n");

    if (out_len) {
        *out_len = sb.len;
    }
    return buf != NULL && !sb.overflow;
}

bool tk_image_registry_export_coverage_csv(const TkImageRegistry *reg,
                                           char *buf,
                                           size_t buf_cap,
                                           size_t *out_len) {
    if (!reg) {
        return false;
    }
    TkStrBuf sb = { buf, buf_cap, 0u, false };
    if (buf && buf_cap > 0u) {
        buf[0] = '\0';
    }

    sb_appendf(&sb,
               "revision,scope,program_id,program_name,load_addr,size,generation,pc,active,"
               "loads,invalidations,tail_invalidations,"
               "cold_native_hits,cold_fallback_entries,cold_fallback_calls,cold_fallback_cycles,cold_stale_rejections,"
               "warm_native_hits,warm_fallback_entries,warm_fallback_calls,warm_fallback_cycles,warm_stale_rejections\n");

    for (size_t i = 1; i < (size_t)TK_IMG_COUNT; ++i) {
        const TkImageCatalogEntry *cat = &k_catalog[i];
        const TkImageStats *st = &reg->image_stats[i];
        const TkImageSlot *slot = find_latest_slot_for_program(reg, (TkProgramId)i);

        sb_appendf(&sb,
                   "%s,image,%u,%s,0x%08X,%u,%llu,,%s,"
                   "%llu,%llu,%llu,"
                   "%llu,%llu,%llu,%llu,%llu,"
                   "%llu,%llu,%llu,%llu,%llu\n",
                   reg->revision_id,
                   (unsigned)cat->program_id,
                   cat->disc_path,
                   slot ? slot->canonical_load_addr : cat->default_load_addr,
                   slot ? slot->size : cat->mapped_size,
                   (unsigned long long)(slot ? slot->generation : 0u),
                   (slot && slot->active) ? "true" : "false",
                   (unsigned long long)st->load_count,
                   (unsigned long long)st->invalidation_count,
                   (unsigned long long)st->tail_invalidation_count,
                   (unsigned long long)st->counters[TK_RUN_PHASE_COLD].native_hits,
                   (unsigned long long)st->counters[TK_RUN_PHASE_COLD].fallback_entries,
                   (unsigned long long)st->counters[TK_RUN_PHASE_COLD].fallback_calls,
                   (unsigned long long)st->counters[TK_RUN_PHASE_COLD].fallback_cycles,
                   (unsigned long long)st->counters[TK_RUN_PHASE_COLD].stale_rejections,
                   (unsigned long long)st->counters[TK_RUN_PHASE_WARM].native_hits,
                   (unsigned long long)st->counters[TK_RUN_PHASE_WARM].fallback_entries,
                   (unsigned long long)st->counters[TK_RUN_PHASE_WARM].fallback_calls,
                   (unsigned long long)st->counters[TK_RUN_PHASE_WARM].fallback_cycles,
                   (unsigned long long)st->counters[TK_RUN_PHASE_WARM].stale_rejections);
    }

    for (size_t i = 0; i < reg->pc_stats_count; ++i) {
        const TkPcStats *p = &reg->pc_stats[i];
        const TkImageCatalogEntry *cat = tk_image_catalog_get(p->program_id);
        const char *prog_name = cat ? cat->disc_path : "<unowned>";
        const TkImageSlot *slot = find_latest_slot_for_program(reg, p->program_id);

        sb_appendf(&sb,
                   "%s,pc,%u,%s,0x%08X,%u,%llu,0x%08X,%s,"
                   "0,0,0,"
                   "%llu,%llu,%llu,%llu,%llu,"
                   "%llu,%llu,%llu,%llu,%llu\n",
                   reg->revision_id,
                   (unsigned)p->program_id,
                   prog_name,
                   slot ? slot->canonical_load_addr : 0u,
                   slot ? slot->size : 0u,
                   (unsigned long long)(slot ? slot->generation : 0u),
                   p->pc,
                   (slot && slot->active) ? "true" : "false",
                   (unsigned long long)p->counters[TK_RUN_PHASE_COLD].native_hits,
                   (unsigned long long)p->counters[TK_RUN_PHASE_COLD].fallback_entries,
                   (unsigned long long)p->counters[TK_RUN_PHASE_COLD].fallback_calls,
                   (unsigned long long)p->counters[TK_RUN_PHASE_COLD].fallback_cycles,
                   (unsigned long long)p->counters[TK_RUN_PHASE_COLD].stale_rejections,
                   (unsigned long long)p->counters[TK_RUN_PHASE_WARM].native_hits,
                   (unsigned long long)p->counters[TK_RUN_PHASE_WARM].fallback_entries,
                   (unsigned long long)p->counters[TK_RUN_PHASE_WARM].fallback_calls,
                   (unsigned long long)p->counters[TK_RUN_PHASE_WARM].fallback_cycles,
                   (unsigned long long)p->counters[TK_RUN_PHASE_WARM].stale_rejections);
    }

    if (out_len) {
        *out_len = sb.len;
    }
    return buf != NULL && !sb.overflow;
}

static bool write_text_file(const char *path, const char *data, size_t len) {
    if (!path || !data) {
        return false;
    }
#ifdef _WIN32
    int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (wn <= 0) {
        return false;
    }
    wchar_t *wp = (wchar_t *)malloc((size_t)wn * sizeof(wchar_t));
    if (!wp) {
        return false;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wp, wn) <= 0) {
        free(wp);
        return false;
    }
    FILE *fp = _wfopen(wp, L"wb");
    free(wp);
#else
    FILE *fp = fopen(path, "wb");
#endif
    if (!fp) {
        return false;
    }
    size_t written = fwrite(data, 1u, len, fp);
    int close_rc = fclose(fp);
    return written == len && close_rc == 0;
}

bool tk_image_registry_write_coverage_json(const TkImageRegistry *reg, const char *path) {
    if (!reg || !path) {
        return false;
    }
    size_t needed = 0;
    (void)tk_image_registry_export_coverage_json(reg, NULL, 0u, &needed);
    char *buf = (char *)malloc(needed + 1u);
    if (!buf) {
        return false;
    }
    bool ok = tk_image_registry_export_coverage_json(reg, buf, needed + 1u, &needed) &&
              write_text_file(path, buf, needed);
    free(buf);
    return ok;
}

bool tk_image_registry_write_coverage_csv(const TkImageRegistry *reg, const char *path) {
    if (!reg || !path) {
        return false;
    }
    size_t needed = 0;
    (void)tk_image_registry_export_coverage_csv(reg, NULL, 0u, &needed);
    char *buf = (char *)malloc(needed + 1u);
    if (!buf) {
        return false;
    }
    bool ok = tk_image_registry_export_coverage_csv(reg, buf, needed + 1u, &needed) &&
              write_text_file(path, buf, needed);
    free(buf);
    return ok;
}

/* =========================================================================
 * Diagnostic names
 * ========================================================================= */

const char *tk_image_kind_name(TkImageKind kind) {
    switch (kind) {
        case TK_IMAGE_KIND_RESIDENT_EXE: return "resident_exe";
        case TK_IMAGE_KIND_OVERLAY:      return "overlay";
        case TK_IMAGE_KIND_UNKNOWN:
        default:                         return "unknown";
    }
}
