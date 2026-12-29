/*
 * tk_movie_restore.cpp — Thrill Kill Remaster (M9.4)
 *                        14-Stream STR Movie Registry, Original/Remaster Dual
 *                        Path, Deterministic MDEC Chroma Deblocking, Directional
 *                        EASU/Lanczos Enlargement, Industrial Border Framing &
 *                        XA Sync / Skip-Window / End-Callback Engine
 */

#include "tk_movie_restore.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <vector>

static_assert(sizeof(TkMovieRestoreGpuParams) == 160u,
              "TkMovieRestoreGpuParams must match 160-byte std140 UBO in tk_movie_restore.comp");

namespace {

constexpr uint32_t kThumbW = 64u;
constexpr uint32_t kThumbH = 48u;

inline float clampf(float v, float lo, float hi) {
    if (!std::isfinite(v)) return lo;
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

inline int32_t clampi(int32_t v, int32_t lo, int32_t hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

inline int32_t round_i32(double v) {
    return static_cast<int32_t>(std::llround(v));
}

inline uint8_t float_to_u8(float v) {
    const float c = clampf(v, 0.0f, 1.0f);
    const int iv = static_cast<int>(std::lround(static_cast<double>(c) * 255.0));
    return static_cast<uint8_t>(clampi(iv, 0, 255));
}

inline float smoothstep_f(float e0, float e1, float x) {
    if (e1 <= e0) return (x >= e1) ? 1.0f : 0.0f;
    const float t = clampf((x - e0) / (e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

struct Vec3f {
    float r;
    float g;
    float b;
};

inline Vec3f vec3_min(Vec3f a, Vec3f b) {
    return { std::min(a.r, b.r), std::min(a.g, b.g), std::min(a.b, b.b) };
}

inline Vec3f vec3_max(Vec3f a, Vec3f b) {
    return { std::max(a.r, b.r), std::max(a.g, b.g), std::max(a.b, b.b) };
}

inline Vec3f vec3_clamp(Vec3f v, Vec3f lo, Vec3f hi) {
    return { clampf(v.r, lo.r, hi.r), clampf(v.g, lo.g, hi.g), clampf(v.b, lo.b, hi.b) };
}

inline Vec3f vec3_mix(Vec3f a, Vec3f b, float t) {
    return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t };
}

/* Exact ITU-R BT.601 color matrix matching PlayStation 1 MDEC hardware. */
inline void rgb_to_ycbcr601(Vec3f rgb, float &y, float &cb, float &cr) {
    y  =  0.299000f * rgb.r + 0.587000f * rgb.g + 0.114000f * rgb.b;
    cb = -0.168736f * rgb.r - 0.331264f * rgb.g + 0.500000f * rgb.b;
    cr =  0.500000f * rgb.r - 0.418688f * rgb.g - 0.081312f * rgb.b;
}

inline Vec3f ycbcr601_to_rgb(float y, float cb, float cr) {
    Vec3f out;
    out.r = clampf(y + 1.402000f * cr, 0.0f, 1.0f);
    out.g = clampf(y - 0.344136f * cb - 0.714136f * cr, 0.0f, 1.0f);
    out.b = clampf(y + 1.772000f * cb, 0.0f, 1.0f);
    return out;
}

inline float luma601(Vec3f rgb) {
    return 0.299000f * rgb.r + 0.587000f * rgb.g + 0.114000f * rgb.b;
}

inline float spatial_hash(int32_t x, int32_t y) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u +
                 static_cast<uint32_t>(y) * 668265263u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    return static_cast<float>(h ^ (h >> 16u)) * (1.0f / 4294967295.0f);
}

inline Vec3f rgba8_u32_to_vec3(uint32_t rgba) {
    return {
        static_cast<float>((rgba >> 24u) & 0xFFu) / 255.0f,
        static_cast<float>((rgba >> 16u) & 0xFFu) / 255.0f,
        static_cast<float>((rgba >>  8u) & 0xFFu) / 255.0f
    };
}

inline void rgba8_u32_to_float4(uint32_t rgba, float out[4]) {
    out[0] = static_cast<float>((rgba >> 24u) & 0xFFu) / 255.0f;
    out[1] = static_cast<float>((rgba >> 16u) & 0xFFu) / 255.0f;
    out[2] = static_cast<float>((rgba >>  8u) & 0xFFu) / 255.0f;
    out[3] = static_cast<float>((rgba >>  0u) & 0xFFu) / 255.0f;
}

/* =========================================================================
 * Authoritative 14-Stream STR Table (tk-us-19981013-uncensored / SLUS-00752)
 * Cross-verified against:
 *   - work/uncensored-probe/disc-profile-uncensored.json
 *   - profiles/tk-us-19981013-uncensored/front_assets_analysis.json
 *   - profiles/tk-us-19981013-uncensored/screen_inventory.csv
 *   - Direct Mode2/CD-XA sector audit of THRILL_KILL.BIN
 * ========================================================================= */

#define MAKE_STR_DESC(enum_id, tbl_idx, kind_val, stem_str, path_str, char_str, \
                      char_id_val, fid_val, va_val, lba_val, dir_sz_val,       \
                      coded_h_val, y_off_val, end_fr_val, flags_val,           \
                      skip_bool, next_val)                                     \
    {                                                                          \
        (enum_id),                                                             \
        (tbl_idx),                                                             \
        (kind_val),                                                            \
        (stem_str),                                                            \
        (path_str),                                                            \
        (char_str),                                                            \
        (char_id_val),                                                         \
        (fid_val),                                                             \
        (va_val),                                                              \
        (lba_val),                                                             \
        (dir_sz_val),                                                          \
        ((dir_sz_val) / TK_MOVIE_ISO_SECTOR_BYTES),                            \
        (((dir_sz_val) / TK_MOVIE_ISO_SECTOR_BYTES) * TK_MOVIE_FORM2_SECTOR_BYTES), \
        TK_MOVIE_DISPLAY_W,                                                    \
        (coded_h_val),                                                         \
        TK_MOVIE_DISPLAY_W,                                                    \
        TK_MOVIE_DISPLAY_H,                                                    \
        (y_off_val),                                                           \
        { 0, static_cast<int32_t>(y_off_val),                                  \
          static_cast<int32_t>(TK_MOVIE_DISPLAY_W),                            \
          static_cast<int32_t>(coded_h_val) },                                 \
        static_cast<double>(TK_MOVIE_DISPLAY_W) / static_cast<double>(coded_h_val), \
        4.0 / 3.0,                                                             \
        TK_MOVIE_NATIVE_FPS_NUM,                                               \
        TK_MOVIE_NATIVE_FPS_DEN,                                               \
        TK_MOVIE_SECTORS_PER_VIDEO_FRAME,                                      \
        (end_fr_val),                                                          \
        (flags_val),                                                           \
        127u,                                                                  \
        true,                                                                  \
        TK_MOVIE_XA_SAMPLE_RATE_HZ,                                            \
        TK_MOVIE_XA_CHANNELS,                                                  \
        TK_MOVIE_XA_SECTOR_STRIDE,                                             \
        (skip_bool),                                                           \
        (skip_bool) ? 0u : UINT32_MAX,                                         \
        (skip_bool) ? TK_MOVIE_SKIP_BTN_STD_MASK : 0u,                         \
        (next_val)                                                             \
    }

static const TkMovieStreamDesc k_movie_streams[TK_MOVIE_STREAM_COUNT] = {
    /* 4 FRONT/ streams */
    MAKE_STR_DESC(TK_MOVIE_VIRGIN, 0u, TK_MOVIE_KIND_INTRO_LOGO,
                  "VIRGIN", "PSXDATA/FRONT/VIRGIN.STR", nullptr, -1,
                  0x159u, 0x801D3284u, 63972u, 5140480u,
                  240u, 0u, 249u, TK_MOVIE_FLAGS_UNSKIPPABLE, false,
                  TK_MOVIE_NEXT_PARADOX),
    MAKE_STR_DESC(TK_MOVIE_PARADOX, 1u, TK_MOVIE_KIND_INTRO_LOGO,
                  "PARADOX", "PSXDATA/FRONT/PARADOX.STR", nullptr, -1,
                  0x15Au, 0x801D32A4u, 66482u, 5685248u,
                  144u, 48u, 271u, TK_MOVIE_FLAGS_SKIPPABLE_STD, true,
                  TK_MOVIE_NEXT_KRIS),
    MAKE_STR_DESC(TK_MOVIE_KRIS, 2u, TK_MOVIE_KIND_INTRO_FMV,
                  "KRIS", "PSXDATA/FRONT/KRIS.STR", nullptr, -1,
                  0x15Cu, 0x801D32C4u, 114638u, 18432000u,
                  240u, 0u, 860u, TK_MOVIE_FLAGS_SKIPPABLE_STD, true,
                  TK_MOVIE_NEXT_FRONT_MENU),
    MAKE_STR_DESC(TK_MOVIE_CREDITS, 3u, TK_MOVIE_KIND_CREDITS,
                  "CREDITS", "PSXDATA/FRONT/CREDITS.STR", nullptr, -1,
                  0x15Bu, 0x801D32E4u, 69258u, 92938240u,
                  144u, 48u, 4530u, TK_MOVIE_FLAGS_SKIPPABLE_STD, true,
                  TK_MOVIE_NEXT_FRONT_MENU),

    /* 10 character-directory ending streams (320x176, y_offset=32; Marukka/char_id=4 has none) */
    MAKE_STR_DESC(TK_MOVIE_TOR_NTSC, 4u, TK_MOVIE_KIND_CHARACTER_ENDING,
                  "TOR_NTSC", "PSXDATA/TORTURE/TOR_NTSC.STR", "Tormentor", 0,
                  0x0DDu, 0x801D3304u, 3077u, 18145280u,
                  176u, 32u, 880u, TK_MOVIE_FLAGS_SKIPPABLE_STD, true,
                  TK_MOVIE_NEXT_CREDITS_OR_MOVIES_MENU),
    MAKE_STR_DESC(TK_MOVIE_ODD_NTSC, 5u, TK_MOVIE_KIND_CHARACTER_ENDING,
                  "ODD_NTSC", "PSXDATA/JESTER/ODD_NTSC.STR", "Oddball", 1,
                  0x0E9u, 0x801D3324u, 12351u, 9828352u,
                  176u, 32u, 471u, TK_MOVIE_FLAGS_SKIPPABLE_STD, true,
                  TK_MOVIE_NEXT_CREDITS_OR_MOVIES_MENU),
    MAKE_STR_DESC(TK_MOVIE_DOM_NTSC, 6u, TK_MOVIE_KIND_CHARACTER_ENDING,
                  "DOM_NTSC", "PSXDATA/DOMINA/DOM_NTSC.STR", "Belladonna", 3,
                  0x0FEu, 0x801D3344u, 22396u, 17408000u,
                  176u, 32u, 844u, TK_MOVIE_FLAGS_SKIPPABLE_STD, true,
                  TK_MOVIE_NEXT_CREDITS_OR_MOVIES_MENU),
    MAKE_STR_DESC(TK_MOVIE_DOC_NTSC, 7u, TK_MOVIE_KIND_CHARACTER_ENDING,
                  "DOC_NTSC", "PSXDATA/DOCTOR/DOC_NTSC.STR", "Dr. Faustus", 2,
                  0x0F4u, 0x801D3364u, 17528u, 9172992u,
                  176u, 32u, 440u, TK_MOVIE_FLAGS_SKIPPABLE_STD, true,
                  TK_MOVIE_NEXT_CREDITS_OR_MOVIES_MENU),
    MAKE_STR_DESC(TK_MOVIE_IMP_NTSC, 8u, TK_MOVIE_KIND_CHARACTER_ENDING,
                  "IMP_NTSC", "PSXDATA/IMP/IMP_NTSC.STR", "The Imp", 5,
                  0x141u, 0x801D3384u, 56734u, 11190272u,
                  176u, 32u, 538u, TK_MOVIE_FLAGS_SKIPPABLE_STD, true,
                  TK_MOVIE_NEXT_CREDITS_OR_MOVIES_MENU),
    MAKE_STR_DESC(TK_MOVIE_EVE_NTSC, 9u, TK_MOVIE_KIND_CHARACTER_ENDING,
                  "EVE_NTSC", "PSXDATA/CONTORT/EVE_NTSC.STR", "Violet", 8,
                  0x11Cu, 0x801D33A4u, 42819u, 10752000u,
                  176u, 32u, 520u, TK_MOVIE_FLAGS_SKIPPABLE_STD, true,
                  TK_MOVIE_NEXT_CREDITS_OR_MOVIES_MENU),
    MAKE_STR_DESC(TK_MOVIE_APE_NTSC, 10u, TK_MOVIE_KIND_CHARACTER_ENDING,
                  "APE_NTSC", "PSXDATA/APE/APE_NTSC.STR", "Mammoth", 9,
                  0x108u, 0x801D33C4u, 31277u, 8970240u,
                  176u, 32u, 432u, TK_MOVIE_FLAGS_SKIPPABLE_STD, true,
                  TK_MOVIE_NEXT_CREDITS_OR_MOVIES_MENU),
    MAKE_STR_DESC(TK_MOVIE_CAN_NTSC, 11u, TK_MOVIE_KIND_CHARACTER_ENDING,
                  "CAN_NTSC", "PSXDATA/CANIBAL/CAN_NTSC.STR", "Cleetus", 6,
                  0x112u, 0x801D33E4u, 36052u, 13074432u,
                  176u, 32u, 633u, TK_MOVIE_FLAGS_SKIPPABLE_STD, true,
                  TK_MOVIE_NEXT_CREDITS_OR_MOVIES_MENU),
    MAKE_STR_DESC(TK_MOVIE_FIR_NTSC, 12u, TK_MOVIE_KIND_CHARACTER_ENDING,
                  "FIR_NTSC", "PSXDATA/FIRE/FIR_NTSC.STR", "Cain", 10,
                  0x12Eu, 0x801D3404u, 48642u, 7127040u,
                  176u, 32u, 340u, TK_MOVIE_FLAGS_SKIPPABLE_STD, true,
                  TK_MOVIE_NEXT_CREDITS_OR_MOVIES_MENU),
    MAKE_STR_DESC(TK_MOVIE_HAF_NTSC, 13u, TK_MOVIE_KIND_CHARACTER_ENDING,
                  "HAF_NTSC", "PSXDATA/HAFF/HAF_NTSC.STR", "Judas", 7,
                  0x137u, 0x801D3424u, 52414u, 8060928u,
                  176u, 32u, 382u, TK_MOVIE_FLAGS_SKIPPABLE_STD, true,
                  TK_MOVIE_NEXT_CREDITS_OR_MOVIES_MENU)
};

#undef MAKE_STR_DESC

bool equals_normalized_str(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        const char ca = (*a == '\\') ? '/' : static_cast<char>(std::toupper(static_cast<unsigned char>(*a)));
        const char cb = (*b == '\\') ? '/' : static_cast<char>(std::toupper(static_cast<unsigned char>(*b)));
        if (ca != cb) return false;
        ++a;
        ++b;
    }
    return (*a == '\0') && (*b == '\0');
}

/* Strip leading slashes/backslashes and trailing ISO9660 ";1" version suffix. */
void normalize_query(const char *in, char *out, size_t out_cap) {
    if (!in || !out || out_cap == 0u) return;
    while (*in == '/' || *in == '\\') ++in;
    size_t n = 0u;
    while (in[n] != '\0' && n + 1u < out_cap) {
        if (in[n] == ';') break;
        out[n] = (in[n] == '\\')
                     ? '/'
                     : static_cast<char>(std::toupper(static_cast<unsigned char>(in[n])));
        ++n;
    }
    out[n] = '\0';
}

/* Fit target ratio (target_num / target_den) centered inside (out_w x out_h). */
void fit_rect_ratio(int32_t bound_x, int32_t bound_y, int32_t bound_w, int32_t bound_h,
                    uint64_t target_num, uint64_t target_den,
                    TkMovieRectI *out_rect) {
    const uint64_t lhs = static_cast<uint64_t>(bound_w) * target_den;
    const uint64_t rhs = static_cast<uint64_t>(bound_h) * target_num;

    if (lhs == rhs) {
        out_rect->x = bound_x;
        out_rect->y = bound_y;
        out_rect->w = bound_w;
        out_rect->h = bound_h;
    } else if (lhs < rhs) {
        /* Container is taller than target: letterbox top/bottom. */
        int32_t h = round_i32(static_cast<double>(bound_w) * static_cast<double>(target_den) /
                              static_cast<double>(target_num));
        h = clampi(h, 1, bound_h);
        out_rect->x = bound_x;
        out_rect->y = bound_y + (bound_h - h) / 2;
        out_rect->w = bound_w;
        out_rect->h = h;
    } else {
        /* Container is wider than target: pillarbox left/right. */
        int32_t w = round_i32(static_cast<double>(bound_h) * static_cast<double>(target_num) /
                              static_cast<double>(target_den));
        w = clampi(w, 1, bound_w);
        out_rect->x = bound_x + (bound_w - w) / 2;
        out_rect->y = bound_y;
        out_rect->w = w;
        out_rect->h = bound_h;
    }
}

bool rects_overlap(TkMovieRectI a, TkMovieRectI b) {
    if (a.w <= 0 || a.h <= 0 || b.w <= 0 || b.h <= 0) return false;
    return (a.x < b.x + b.w) && (b.x < a.x + a.w) &&
           (a.y < b.y + b.h) && (b.y < a.y + a.h);
}

/* Measure average chroma discontinuity along 8x8 and 16x16 macroblock seams
 * where luma is locally smooth (isolates MDEC chroma blocking from true edges). */
double measure_chroma_seam_energy(const std::vector<Vec3f> &img, uint32_t w, uint32_t h) {
    if (w < 16u || h < 16u) return 0.0;
    double sum = 0.0;
    uint64_t count = 0u;

    auto sample_ycc = [&](uint32_t x, uint32_t y, float &ly, float &lcb, float &lcr) {
        rgb_to_ycbcr601(img[static_cast<size_t>(y) * w + x], ly, lcb, lcr);
    };

    /* Vertical 8x8 / 16x16 seams */
    for (uint32_t y = 0u; y < h; ++y) {
        for (uint32_t x = 8u; x < w; x += 8u) {
            float y0, cb0, cr0, y1, cb1, cr1;
            sample_ycc(x - 1u, y, y0, cb0, cr0);
            sample_ycc(x,      y, y1, cb1, cr1);
            if (std::fabs(y1 - y0) < 0.08f) {
                const double d = std::hypot(static_cast<double>(cb1 - cb0),
                                            static_cast<double>(cr1 - cr0));
                sum += d;
                ++count;
            }
        }
    }

    /* Horizontal 8x8 / 16x16 seams */
    for (uint32_t y = 8u; y < h; y += 8u) {
        for (uint32_t x = 0u; x < w; ++x) {
            float y0, cb0, cr0, y1, cb1, cr1;
            sample_ycc(x, y - 1u, y0, cb0, cr0);
            sample_ycc(x, y,      y1, cb1, cr1);
            if (std::fabs(y1 - y0) < 0.08f) {
                const double d = std::hypot(static_cast<double>(cb1 - cb0),
                                            static_cast<double>(cr1 - cr0));
                sum += d;
                ++count;
            }
        }
    }

    return (count > 0u) ? (sum / static_cast<double>(count)) : 0.0;
}

/* Stage B: Deterministic BT.601 4:2:0 luma-guided chroma deblocking + 8x8 luma seam filter.
 * Mirrors deblockPixel() in src/render/shaders/tk_movie_restore.comp bit-for-algorithm! */
void deblock_active_buffer(const std::vector<Vec3f> &src,
                           uint32_t w,
                           uint32_t h,
                           const TkMovieRestoreConfig &cfg,
                           std::vector<Vec3f> &dst) {
    dst.resize(static_cast<size_t>(w) * h);
    const float chroma_strength = clampf(cfg.chroma_deblock_strength, 0.0f, 1.0f);
    if (chroma_strength <= 1e-5f) {
        dst = src;
        return;
    }

    const float sigma_y = clampf(cfg.luma_edge_sigma, 0.01f, 0.30f);
    const float seam_boost_cfg = clampf(cfg.chroma_seam_boost, 1.0f, 3.0f);
    const float luma_thresh = clampf(cfg.luma_deblock_thresh, 0.0f, 0.15f);
    const float flat_thresh = luma_thresh * 0.45f;

    /* Precompute YCbCr planes for deterministic O(25 * W * H) pass. */
    const size_t n = static_cast<size_t>(w) * h;
    std::vector<float> y_plane(n);
    std::vector<float> cb_plane(n);
    std::vector<float> cr_plane(n);
    for (size_t i = 0u; i < n; ++i) {
        rgb_to_ycbcr601(src[i], y_plane[i], cb_plane[i], cr_plane[i]);
    }

    const int32_t iw = static_cast<int32_t>(w);
    const int32_t ih = static_cast<int32_t>(h);

    auto idx_clamped = [&](int32_t x, int32_t y) -> size_t {
        const int32_t cx = clampi(x, 0, iw - 1);
        const int32_t cy = clampi(y, 0, ih - 1);
        return static_cast<size_t>(cy) * w + static_cast<size_t>(cx);
    };

    for (int32_t py = 0; py < ih; ++py) {
        const int32_t my8 = py & 7;
        const int32_t my16 = py & 15;
        const bool on_seam8_y = (my8 == 0 || my8 == 7);
        const bool on_seam16_y = (my16 <= 1 || my16 >= 14);

        for (int32_t px = 0; px < iw; ++px) {
            const size_t ci = static_cast<size_t>(py) * w + static_cast<size_t>(px);
            const Vec3f center_rgb = src[ci];
            const float cy = y_plane[ci];
            const float ccb = cb_plane[ci];
            const float ccr = cr_plane[ci];

            /* Pure black protection for fades and black letterbox mattes. */
            if (cy <= 1e-5f && std::fabs(ccb) <= 1e-5f && std::fabs(ccr) <= 1e-5f) {
                dst[ci] = { 0.0f, 0.0f, 0.0f };
                continue;
            }

            const int32_t mx8 = px & 7;
            const int32_t mx16 = px & 15;
            const bool on_seam8_x = (mx8 == 0 || mx8 == 7);
            const bool on_seam16_x = (mx16 <= 1 || mx16 >= 14);
            const bool on_seam = on_seam8_x || on_seam8_y || on_seam16_x || on_seam16_y;

            const float seam_boost = on_seam ? seam_boost_cfg : 1.0f;
            const float sigma_s = on_seam ? 1.65f : 1.15f;
            const float sigma_c = 0.140f * seam_boost;

            const float inv2_s2 = 0.5f / (sigma_s * sigma_s);
            const float inv2_y2 = 0.5f / (sigma_y * sigma_y);
            const float inv2_c2 = 0.5f / (sigma_c * sigma_c);

            const float fade_atten = smoothstep_f(0.01f, 0.06f, cy);
            const float eff_strength = chroma_strength * fade_atten;

            float sum_cb = 0.0f;
            float sum_cr = 0.0f;
            float sum_w = 0.0f;
            Vec3f nb_min = center_rgb;
            Vec3f nb_max = center_rgb;

            for (int32_t dy = -2; dy <= 2; ++dy) {
                for (int32_t dx = -2; dx <= 2; ++dx) {
                    const size_t ni = idx_clamped(px + dx, py + dy);
                    if (dx >= -1 && dx <= 1 && dy >= -1 && dy <= 1) {
                        nb_min = vec3_min(nb_min, src[ni]);
                        nb_max = vec3_max(nb_max, src[ni]);
                    }
                    const float d2 = static_cast<float>(dx * dx + dy * dy);
                    const float d_y = y_plane[ni] - cy;
                    const float d_cb = cb_plane[ni] - ccb;
                    const float d_cr = cr_plane[ni] - ccr;
                    const float wgt = std::exp(-d2 * inv2_s2 -
                                               (d_y * d_y) * inv2_y2 -
                                               (d_cb * d_cb + d_cr * d_cr) * inv2_c2);
                    sum_cb += cb_plane[ni] * wgt;
                    sum_cr += cr_plane[ni] * wgt;
                    sum_w += wgt;
                }
            }

            const float clean_cb = (sum_w > 1e-7f) ? (sum_cb / sum_w) : ccb;
            const float clean_cr = (sum_w > 1e-7f) ? (sum_cr / sum_w) : ccr;
            const float out_cb = ccb + (clean_cb - ccb) * eff_strength;
            const float out_cr = ccr + (clean_cr - ccr) * eff_strength;

            float out_y = cy;
            if (luma_thresh > 1e-5f && fade_atten > 0.0f) {
                if (on_seam8_x) {
                    const int32_t step = (mx8 == 0) ? -1 : 1;
                    const float y_across = y_plane[idx_clamped(px + step, py)];
                    const float y_inner  = y_plane[idx_clamped(px - step, py)];
                    const float y_outer  = y_plane[idx_clamped(px + step * 2, py)];
                    const float gap = y_across - cy;
                    if (std::fabs(gap) > 1e-4f && std::fabs(gap) < luma_thresh &&
                        std::fabs(y_inner - cy) < flat_thresh &&
                        std::fabs(y_outer - y_across) < flat_thresh) {
                        out_y += clampf(gap * 0.25f, -luma_thresh * 0.25f, luma_thresh * 0.25f) * fade_atten;
                    }
                }
                if (on_seam8_y) {
                    const int32_t step = (my8 == 0) ? -1 : 1;
                    const float y_across = y_plane[idx_clamped(px, py + step)];
                    const float y_inner  = y_plane[idx_clamped(px, py - step)];
                    const float y_outer  = y_plane[idx_clamped(px, py + step * 2)];
                    const float gap = y_across - out_y;
                    if (std::fabs(gap) > 1e-4f && std::fabs(gap) < luma_thresh &&
                        std::fabs(y_inner - out_y) < flat_thresh &&
                        std::fabs(y_outer - y_across) < flat_thresh) {
                        out_y += clampf(gap * 0.25f, -luma_thresh * 0.25f, luma_thresh * 0.25f) * fade_atten;
                    }
                }
            }

            const Vec3f raw_out = ycbcr601_to_rgb(clampf(out_y, 0.0f, 1.0f), out_cb, out_cr);
            /* Strict 3x3 neighborhood clamp -> zero overshoot / zero haloing. */
            dst[ci] = vec3_clamp(raw_out, nb_min, nb_max);
        }
    }
}

/* Stage C: Directional EASU / Elliptical Lanczos-2 Upscaler (exact match to GLSL shader). */
inline float easu_weight(float d2, float lob, float clp) {
    const float x = (d2 < clp) ? d2 : clp;
    const float a = (2.0f / 5.0f) * x - 1.0f;
    const float b = lob * x - 1.0f;
    const float w = (25.0f / 16.0f) * (a * a) - (9.0f / 16.0f);
    return w * (b * b);
}

inline void accumulate_dir(float &dir_x, float &dir_y, float &len,
                           float px_w, float py_w,
                           float lB, float lD, float lE, float lF, float lH) {
    const float dc = lF - lD;
    const float len_x = std::max(std::fabs(lD - lE), std::fabs(lF - lE));
    float len_x_norm = (len_x > 1e-6f) ? clampf(std::fabs(dc) / len_x, 0.0f, 1.0f) : 0.0f;
    len_x_norm *= len_x_norm;

    const float dv = lH - lB;
    const float len_y = std::max(std::fabs(lB - lE), std::fabs(lH - lE));
    float len_y_norm = (len_y > 1e-6f) ? clampf(std::fabs(dv) / len_y, 0.0f, 1.0f) : 0.0f;
    len_y_norm *= len_y_norm;

    const float w = px_w * py_w;
    dir_x += dc * w;
    dir_y += dv * w;
    len += (len_x_norm + len_y_norm) * 0.5f * w;
}

Vec3f sample_easu_lanczos(const std::vector<Vec3f> &img,
                          uint32_t w,
                          uint32_t h,
                          float src_x,
                          float src_y,
                          float edge_anisotropy,
                          float sharpness_lobe,
                          Vec3f *out_min4,
                          Vec3f *out_max4) {
    const int32_t iw = static_cast<int32_t>(w);
    const int32_t ih = static_cast<int32_t>(h);
    const int32_t fpx = static_cast<int32_t>(std::floor(src_x));
    const int32_t fpy = static_cast<int32_t>(std::floor(src_y));
    const float fx = src_x - static_cast<float>(fpx);
    const float fy = src_y - static_cast<float>(fpy);

    auto load = [&](int32_t dx, int32_t dy) -> Vec3f {
        const int32_t cx = clampi(fpx + dx, 0, iw - 1);
        const int32_t cy = clampi(fpy + dy, 0, ih - 1);
        return img[static_cast<size_t>(cy) * w + static_cast<size_t>(cx)];
    };

    const Vec3f cB = load( 0, -1), cC = load( 1, -1);
    const Vec3f cE = load(-1,  0), cF = load( 0,  0), cG = load( 1,  0), cH = load( 2,  0);
    const Vec3f cI = load(-1,  1), cJ = load( 0,  1), cK = load( 1,  1), cL = load( 2,  1);
    const Vec3f cN = load( 0,  2), cO = load( 1,  2);

    const float lB = luma601(cB), lC = luma601(cC);
    const float lE = luma601(cE), lF = luma601(cF), lG = luma601(cG), lH = luma601(cH);
    const float lI = luma601(cI), lJ = luma601(cJ), lK = luma601(cK), lL = luma601(cL);
    const float lN = luma601(cN), lO = luma601(cO);

    float dir_x = 0.0f, dir_y = 0.0f, len = 0.0f;
    accumulate_dir(dir_x, dir_y, len, 1.0f - fx, 1.0f - fy, lB, lE, lF, lG, lJ);
    accumulate_dir(dir_x, dir_y, len,        fx, 1.0f - fy, lC, lF, lG, lH, lK);
    accumulate_dir(dir_x, dir_y, len, 1.0f - fx,        fy, lF, lI, lJ, lK, lN);
    accumulate_dir(dir_x, dir_y, len,        fx,        fy, lG, lJ, lK, lL, lO);

    const float dir_len2 = dir_x * dir_x + dir_y * dir_y;
    float nx = 1.0f, ny = 0.0f;
    if (dir_len2 > 1e-10f) {
        const float inv = 1.0f / std::sqrt(dir_len2);
        nx = dir_x * inv;
        ny = dir_y * inv;
    }

    const float aniso = clampf(len * clampf(edge_anisotropy, 0.0f, 1.0f), 0.0f, 1.0f);
    const float stretch = 1.0f / std::max(std::fabs(nx), std::fabs(ny));
    const float sx = 1.0f + (stretch - 1.0f) * aniso;
    const float sy = 1.0f - 0.5f * aniso;

    const float sharp = clampf(sharpness_lobe, 0.0f, 1.0f);
    const float lob = 0.5f - 0.29f * aniso * sharp;
    const float clp = 1.0f / std::max(lob, 0.20f);

    static constexpr float kOx[12] = {  0.0f,  1.0f, -1.0f, 0.0f, 1.0f, 2.0f, -1.0f, 0.0f, 1.0f, 2.0f, 0.0f, 1.0f };
    static constexpr float kOy[12] = { -1.0f, -1.0f,  0.0f, 0.0f, 0.0f, 0.0f,  1.0f, 1.0f, 1.0f, 1.0f, 2.0f, 2.0f };
    const Vec3f cols[12] = { cB, cC, cE, cF, cG, cH, cI, cJ, cK, cL, cN, cO };

    float ar = 0.0f, ag = 0.0f, ab = 0.0f, aw = 0.0f;
    for (int i = 0; i < 12; ++i) {
        const float dx = kOx[i] - fx;
        const float dy = kOy[i] - fy;
        const float rx = (dx * nx + dy * ny) * sx;
        const float ry = (-dx * ny + dy * nx) * sy;
        const float wgt = easu_weight(rx * rx + ry * ry, lob, clp);
        ar += cols[i].r * wgt;
        ag += cols[i].g * wgt;
        ab += cols[i].b * wgt;
        aw += wgt;
    }

    const Vec3f top = vec3_mix(cF, cG, fx);
    const Vec3f bot = vec3_mix(cJ, cK, fx);
    const Vec3f bilin = vec3_mix(top, bot, fy);

    Vec3f res = (std::fabs(aw) > 1e-5f) ? Vec3f{ ar / aw, ag / aw, ab / aw } : bilin;
    const Vec3f min4 = vec3_min(vec3_min(cF, cG), vec3_min(cJ, cK));
    const Vec3f max4 = vec3_max(vec3_max(cF, cG), vec3_max(cJ, cK));
    if (out_min4) *out_min4 = min4;
    if (out_max4) *out_max4 = max4;

    /* Strict 2x2 neighborhood anti-ringing clamp -> mathematically zero overshoot! */
    res = vec3_clamp(res, min4, max4);
    return vec3_clamp(res, { 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f });
}

/* Stage D: Industrial Cinema-Steel border pixel evaluator (mirrors GLSL evalCinemaBorder). */
Vec3f eval_cinema_border_px(int32_t px, int32_t py,
                            const TkMovieFramingLayout &layout,
                            float dim_factor) {
    if (layout.border_style != TK_MOVIE_BORDER_CINEMA_STEEL) {
        return { 0.0f, 0.0f, 0.0f };
    }

    const TkMovieRectI &canvas = layout.canvas_rect;
    const TkMovieRectI &dest   = layout.video_dest_rect;
    const int32_t dest_right   = dest.x + dest.w;
    const int32_t dest_bottom  = dest.y + dest.h;
    const int32_t canvas_right = canvas.x + canvas.w;
    const int32_t canvas_bot   = canvas.y + canvas.h;

    const bool in_left_wing  = (px < dest.x);
    const bool in_right_wing = (px >= dest_right);
    const bool in_side_wing  = in_left_wing || in_right_wing;

    int32_t bevel_w = std::max(layout.left_bevel.w, layout.right_bevel.w);
    if (bevel_w < 2) bevel_w = 2;
    int32_t rail_h = std::max(layout.left_top_rail.h, layout.right_top_rail.h);
    if (rail_h < 2) rail_h = 2;
    int32_t rail_inset_y = round_i32(static_cast<double>(canvas.h) * 0.03);
    if (rail_inset_y < 2) rail_inset_y = 2;

    const Vec3f bg_col     = rgba8_u32_to_vec3(layout.wing_bg_rgba);
    const Vec3f bevel_col  = rgba8_u32_to_vec3(layout.bevel_rgba);
    const Vec3f accent_col = rgba8_u32_to_vec3(layout.accent_rgba);

    const float brush_line = (spatial_hash(px / 16, py) - 0.5f) * 0.010f;
    const float fine_grain = (spatial_hash(px, py) - 0.5f) * 0.004f;

    auto scale_dim = [&](Vec3f c) -> Vec3f {
        return {
            clampf(c.r * dim_factor, 0.0f, 1.0f),
            clampf(c.g * dim_factor, 0.0f, 1.0f),
            clampf(c.b * dim_factor, 0.0f, 1.0f)
        };
    };

    if (in_side_wing) {
        const int32_t dist_to_video = in_left_wing ? (dest.x - 1 - px) : (px - dest_right);
        const int32_t wing_w = in_left_wing ? (dest.x - canvas.x) : (canvas_right - dest_right);

        if (dist_to_video < bevel_w) {
            const float t = static_cast<float>(dist_to_video) / static_cast<float>(std::max(bevel_w, 1));
            const float s = 0.72f + (1.05f - 0.72f) * t;
            return scale_dim({ bevel_col.r * s, bevel_col.g * s, bevel_col.b * s });
        }

        const float wing_frac = clampf(static_cast<float>(dist_to_video) /
                                       static_cast<float>(std::max(wing_w, 1)), 0.0f, 1.0f);
        const float grad = 1.05f + (0.75f - 1.05f) * wing_frac;
        Vec3f col = {
            bg_col.r * grad + brush_line + fine_grain,
            bg_col.g * grad + brush_line + fine_grain,
            bg_col.b * grad + brush_line + fine_grain
        };

        const int32_t top_rail_y0 = canvas.y + rail_inset_y;
        const int32_t top_rail_y1 = top_rail_y0 + rail_h;
        const int32_t bot_rail_y1 = canvas_bot - rail_inset_y;
        const int32_t bot_rail_y0 = bot_rail_y1 - rail_h;

        if ((py >= top_rail_y0 && py < top_rail_y1) ||
            (py >= bot_rail_y0 && py < bot_rail_y1)) {
            col = {
                accent_col.r + fine_grain * 0.5f,
                accent_col.g + fine_grain * 0.5f,
                accent_col.b + fine_grain * 0.5f
            };
        } else {
            const int32_t rib_step = std::max(canvas.h / 6, 48);
            const int32_t rel_y = py - canvas.y;
            if (wing_w > bevel_w * 8 && (dist_to_video == bevel_w + 10) && ((rel_y % rib_step) < 3)) {
                col = vec3_mix(col, bevel_col, 0.45f);
            }
        }
        return scale_dim(col);
    }

    const int32_t dist_y = (py < dest.y) ? (dest.y - 1 - py) : (py - dest_bottom);
    if (dist_y < std::max(bevel_w / 2, 1)) {
        return scale_dim({ bevel_col.r * 0.55f, bevel_col.g * 0.55f, bevel_col.b * 0.55f });
    }
    return scale_dim({
        bg_col.r * 0.55f + fine_grain * 0.5f,
        bg_col.g * 0.55f + fine_grain * 0.5f,
        bg_col.b * 0.55f + fine_grain * 0.5f
    });
}

void fire_end_callback_once(TkMovieSession *session, TkMovieEndReason reason, uint32_t final_frame) {
    if (!session || session->end_fired) return;
    const TkMovieStreamDesc *desc = tk_movie_get_desc(session->stream_id);
    session->end_fired = true;
    session->end_reason = reason;
    session->end_frame_reached = final_frame;
    session->active = false;
    if (session->on_end && desc) {
        session->on_end(session->stream_id, reason, final_frame, desc->next_target, session->on_end_user);
    }
}

} /* anonymous namespace */

/* =========================================================================
 * 4. 14-Stream STR Registry API
 * ========================================================================= */

extern "C" {

size_t tk_movie_stream_count(void) {
    return static_cast<size_t>(TK_MOVIE_STREAM_COUNT);
}

const TkMovieStreamDesc *tk_movie_get_desc(TkMovieId id) {
    if (id < TK_MOVIE_VIRGIN || id >= TK_MOVIE_COUNT) {
        return nullptr;
    }
    return &k_movie_streams[static_cast<size_t>(id)];
}

const TkMovieStreamDesc *tk_movie_get_desc_by_index(size_t index) {
    if (index >= static_cast<size_t>(TK_MOVIE_STREAM_COUNT)) {
        return nullptr;
    }
    return &k_movie_streams[index];
}

const TkMovieStreamDesc *tk_movie_find_by_lba(uint32_t iso_lba) {
    if (iso_lba == 0u) return nullptr;
    for (size_t i = 0u; i < static_cast<size_t>(TK_MOVIE_STREAM_COUNT); ++i) {
        if (k_movie_streams[i].iso_lba == iso_lba) {
            return &k_movie_streams[i];
        }
    }
    return nullptr;
}

const TkMovieStreamDesc *tk_movie_find_by_lba_range(uint32_t sector_lba) {
    if (sector_lba == 0u) return nullptr;
    for (size_t i = 0u; i < static_cast<size_t>(TK_MOVIE_STREAM_COUNT); ++i) {
        const TkMovieStreamDesc &d = k_movie_streams[i];
        if (sector_lba >= d.iso_lba && sector_lba < d.iso_lba + d.sector_count) {
            return &d;
        }
    }
    return nullptr;
}

const TkMovieStreamDesc *tk_movie_find_by_path(const char *path_or_stem) {
    if (!path_or_stem || !path_or_stem[0]) return nullptr;

    char norm[128];
    normalize_query(path_or_stem, norm, sizeof(norm));
    if (!norm[0]) return nullptr;

    /* Extract basename after last '/' if present. */
    const char *base = std::strrchr(norm, '/');
    base = base ? (base + 1) : norm;

    /* Also extract stem without ".STR". */
    char stem_buf[64];
    size_t blen = std::strlen(base);
    if (blen >= 4u && std::strcmp(base + blen - 4u, ".STR") == 0) {
        blen -= 4u;
    }
    if (blen >= sizeof(stem_buf)) blen = sizeof(stem_buf) - 1u;
    std::memcpy(stem_buf, base, blen);
    stem_buf[blen] = '\0';

    for (size_t i = 0u; i < static_cast<size_t>(TK_MOVIE_STREAM_COUNT); ++i) {
        const TkMovieStreamDesc &d = k_movie_streams[i];
        if (equals_normalized_str(norm, d.disc_path)) {
            return &d;
        }
        const char *d_base = std::strrchr(d.disc_path, '/');
        d_base = d_base ? (d_base + 1) : d.disc_path;
        if (equals_normalized_str(base, d_base)) {
            return &d;
        }
        if (equals_normalized_str(stem_buf, d.stem)) {
            return &d;
        }
    }
    return nullptr;
}

const TkMovieStreamDesc *tk_movie_find_by_file_id(uint32_t file_id) {
    for (size_t i = 0u; i < static_cast<size_t>(TK_MOVIE_STREAM_COUNT); ++i) {
        if (k_movie_streams[i].file_id == file_id) {
            return &k_movie_streams[i];
        }
    }
    return nullptr;
}

const TkMovieStreamDesc *tk_movie_find_by_char_id(int32_t char_id) {
    if (char_id < 0 || char_id == TK_MOVIE_CHAR_ID_NO_ENDING) {
        return nullptr;
    }
    for (size_t i = 0u; i < static_cast<size_t>(TK_MOVIE_STREAM_COUNT); ++i) {
        if (k_movie_streams[i].character_id == char_id) {
            return &k_movie_streams[i];
        }
    }
    return nullptr;
}

bool tk_movie_unpack_rgb24_to_rgba8(const uint8_t *src_rgb24,
                                    uint32_t width,
                                    uint32_t height,
                                    uint8_t *dst_rgba8) {
    if (!src_rgb24 || !dst_rgba8 || width == 0u || height == 0u) return false;
    const size_t n = static_cast<size_t>(width) * static_cast<size_t>(height);
    for (size_t i = 0u; i < n; ++i) {
        dst_rgba8[i * 4u + 0u] = src_rgb24[i * 3u + 0u];
        dst_rgba8[i * 4u + 1u] = src_rgb24[i * 3u + 1u];
        dst_rgba8[i * 4u + 2u] = src_rgb24[i * 3u + 2u];
        dst_rgba8[i * 4u + 3u] = 255u;
    }
    return true;
}

bool tk_movie_pack_rgba8_to_rgb24(const uint8_t *src_rgba8,
                                  uint32_t width,
                                  uint32_t height,
                                  uint8_t *dst_rgb24) {
    if (!src_rgba8 || !dst_rgb24 || width == 0u || height == 0u) return false;
    const size_t n = static_cast<size_t>(width) * static_cast<size_t>(height);
    for (size_t i = 0u; i < n; ++i) {
        dst_rgb24[i * 3u + 0u] = src_rgba8[i * 4u + 0u];
        dst_rgb24[i * 3u + 1u] = src_rgba8[i * 4u + 1u];
        dst_rgb24[i * 3u + 2u] = src_rgba8[i * 4u + 2u];
    }
    return true;
}

/* =========================================================================
 * 5. Configuration & Aspect Framing API
 * ========================================================================= */

void tk_movie_default_config(TkMoviePresentationMode presentation,
                             TkMovieAspectMode aspect_mode,
                             TkMovieRestoreConfig *out_cfg) {
    if (!out_cfg) return;
    std::memset(out_cfg, 0, sizeof(*out_cfg));
    out_cfg->presentation = (presentation == TK_MOVIE_PRES_REMASTER)
                                ? TK_MOVIE_PRES_REMASTER
                                : TK_MOVIE_PRES_ORIGINAL;
    out_cfg->aspect_mode = (aspect_mode >= TK_MOVIE_ASPECT_4_3 &&
                            aspect_mode < TK_MOVIE_ASPECT_COUNT)
                               ? aspect_mode
                               : TK_MOVIE_ASPECT_4_3;
    out_cfg->crop_letterbox_in_remaster  = true;
    out_cfg->enable_industrial_border    = (out_cfg->presentation == TK_MOVIE_PRES_REMASTER);
    out_cfg->enable_fade_border_coupling = true;
    out_cfg->enable_output_dither        = false;
    out_cfg->chroma_deblock_strength     = 0.85f;
    out_cfg->luma_edge_sigma             = 0.075f;
    out_cfg->chroma_seam_boost           = 1.75f;
    out_cfg->luma_deblock_thresh         = 0.055f;
    out_cfg->edge_anisotropy             = 0.80f;
    out_cfg->sharpness_lobe              = 1.00f;
    out_cfg->border_brightness           = 1.00f;
    out_cfg->shot_cut_mad_threshold      = 0.22f;
    out_cfg->shot_cut_hist_threshold     = 0.45f;
}

bool tk_movie_compute_framing(TkMovieId stream_id,
                              uint32_t src_width,
                              uint32_t src_height,
                              uint32_t out_width,
                              uint32_t out_height,
                              const TkMovieRestoreConfig *cfg,
                              TkMovieFramingLayout *out_layout) {
    const TkMovieStreamDesc *desc = tk_movie_get_desc(stream_id);
    if (!desc || !out_layout || out_width == 0u || out_height == 0u) {
        return false;
    }

    TkMovieRestoreConfig local_cfg;
    if (cfg) {
        local_cfg = *cfg;
    } else {
        tk_movie_default_config(TK_MOVIE_PRES_REMASTER, TK_MOVIE_ASPECT_16_9, &local_cfg);
    }

    const uint32_t eff_src_w = (src_width > 0u) ? src_width : desc->display_width;
    const uint32_t eff_src_h = (src_height > 0u) ? src_height : desc->display_height;

    std::memset(out_layout, 0, sizeof(*out_layout));
    out_layout->stream_id    = stream_id;
    out_layout->presentation = (local_cfg.presentation == TK_MOVIE_PRES_REMASTER)
                                   ? TK_MOVIE_PRES_REMASTER
                                   : TK_MOVIE_PRES_ORIGINAL;
    out_layout->aspect_mode  = (out_layout->presentation == TK_MOVIE_PRES_ORIGINAL)
                                   ? TK_MOVIE_ASPECT_4_3
                                   : ((local_cfg.aspect_mode >= TK_MOVIE_ASPECT_4_3 &&
                                       local_cfg.aspect_mode < TK_MOVIE_ASPECT_COUNT)
                                          ? local_cfg.aspect_mode
                                          : TK_MOVIE_ASPECT_4_3);
    out_layout->out_width    = out_width;
    out_layout->out_height   = out_height;
    out_layout->src_width    = eff_src_w;
    out_layout->src_height   = eff_src_h;

    /* Determine active crop rect inside the supplied MDEC frame buffer. */
    if (out_layout->presentation == TK_MOVIE_PRES_REMASTER &&
        local_cfg.crop_letterbox_in_remaster &&
        eff_src_w == desc->display_width &&
        eff_src_h == desc->display_height) {
        out_layout->src_active_crop = desc->active_crop;
    } else if (eff_src_w == desc->coded_width && eff_src_h == desc->coded_height) {
        out_layout->src_active_crop = {
            0, 0, static_cast<int32_t>(eff_src_w), static_cast<int32_t>(eff_src_h)
        };
    } else {
        out_layout->src_active_crop = {
            0, 0, static_cast<int32_t>(eff_src_w), static_cast<int32_t>(eff_src_h)
        };
    }

    const int32_t ow = static_cast<int32_t>(out_width);
    const int32_t oh = static_cast<int32_t>(out_height);
    const double drawable_aspect = static_cast<double>(out_width) / static_cast<double>(out_height);

    /* Compute authoritative aspect canvas_rect inside output surface. */
    switch (out_layout->aspect_mode) {
        case TK_MOVIE_ASPECT_4_3:
            fit_rect_ratio(0, 0, ow, oh, 4ULL, 3ULL, &out_layout->canvas_rect);
            break;

        case TK_MOVIE_ASPECT_16_9:
            fit_rect_ratio(0, 0, ow, oh, 16ULL, 9ULL, &out_layout->canvas_rect);
            break;

        case TK_MOVIE_ASPECT_21_9:
            if (drawable_aspect >= (21.0 / 9.0 - 0.01) && drawable_aspect <= 2.42) {
                out_layout->canvas_rect = { 0, 0, ow, oh };
            } else {
                fit_rect_ratio(0, 0, ow, oh, 64ULL, 27ULL, &out_layout->canvas_rect);
            }
            break;

        case TK_MOVIE_ASPECT_32_9:
            fit_rect_ratio(0, 0, ow, oh, 32ULL, 9ULL, &out_layout->canvas_rect);
            break;

        case TK_MOVIE_ASPECT_FIT:
            if (static_cast<uint64_t>(out_width) * 3ULL < static_cast<uint64_t>(out_height) * 4ULL) {
                fit_rect_ratio(0, 0, ow, oh, 4ULL, 3ULL, &out_layout->canvas_rect);
            } else {
                out_layout->canvas_rect = { 0, 0, ow, oh };
            }
            break;

        default:
            fit_rect_ratio(0, 0, ow, oh, 4ULL, 3ULL, &out_layout->canvas_rect);
            break;
    }

    /* Fit active video inside canvas_rect at exact square-pixel native aspect (zero stretch!). */
    const uint64_t aw = static_cast<uint64_t>(out_layout->src_active_crop.w);
    const uint64_t ah = static_cast<uint64_t>(out_layout->src_active_crop.h);
    fit_rect_ratio(out_layout->canvas_rect.x, out_layout->canvas_rect.y,
                   out_layout->canvas_rect.w, out_layout->canvas_rect.h,
                   aw, ah, &out_layout->video_dest_rect);

    /* Side wings & top/bottom matte regions strictly inside canvas_rect. */
    const TkMovieRectI &c = out_layout->canvas_rect;
    const TkMovieRectI &d = out_layout->video_dest_rect;

    const int32_t lw = d.x - c.x;
    const int32_t rx = d.x + d.w;
    const int32_t rw = (c.x + c.w) - rx;
    if (lw > 0) out_layout->left_wing  = { c.x, c.y, lw, c.h };
    if (rw > 0) out_layout->right_wing = { rx,  c.y, rw, c.h };

    const int32_t th = d.y - c.y;
    const int32_t by = d.y + d.h;
    const int32_t bh = (c.y + c.h) - by;
    if (th > 0) out_layout->top_matte    = { d.x, c.y, d.w, th };
    if (bh > 0) out_layout->bottom_matte = { d.x, by,  d.w, bh };

    /* Outer display bars outside canvas_rect. */
    if (c.x > 0) {
        out_layout->outer_pillar_left = { 0, 0, c.x, oh };
        const int32_t orx = c.x + c.w;
        out_layout->outer_pillar_right = { orx, 0, ow - orx, oh };
    }
    if (c.y > 0) {
        out_layout->outer_letter_top = { 0, 0, ow, c.y };
        const int32_t oby = c.y + c.h;
        out_layout->outer_letter_bottom = { 0, oby, ow, oh - oby };
    }

    /* Border style & industrial seam geometry (strictly outside video_dest_rect!). */
    const bool has_inner_margin = (lw > 0 || rw > 0 || th > 0 || bh > 0);
    if (!has_inner_margin) {
        out_layout->border_style = TK_MOVIE_BORDER_NONE;
    } else if (out_layout->presentation == TK_MOVIE_PRES_REMASTER &&
               local_cfg.enable_industrial_border) {
        out_layout->border_style = TK_MOVIE_BORDER_CINEMA_STEEL;
        out_layout->wing_bg_rgba = TK_MOVIE_BORDER_CINEMA_BG_RGBA;
        out_layout->bevel_rgba   = TK_MOVIE_BORDER_CINEMA_BEVEL_RGBA;
        out_layout->accent_rgba  = TK_MOVIE_BORDER_CINEMA_ACCENT_RGBA;

        if (lw > 0 && rw > 0) {
            int32_t bevel_w = round_i32(static_cast<double>(c.h) * 0.004);
            if (bevel_w < 2) bevel_w = 2;
            bevel_w = std::min(bevel_w, std::min(lw, rw));

            out_layout->left_bevel  = { (c.x + lw) - bevel_w, c.y, bevel_w, c.h };
            out_layout->right_bevel = { rx,                   c.y, bevel_w, c.h };

            int32_t rail_h = round_i32(static_cast<double>(c.h) * 0.008);
            if (rail_h < 2) rail_h = 2;
            int32_t rail_inset_y = round_i32(static_cast<double>(c.h) * 0.03);
            if (rail_inset_y < 2) rail_inset_y = 2;

            const int32_t l_rail_w = std::max(0, lw - bevel_w);
            const int32_t r_rail_w = std::max(0, rw - bevel_w);
            if (l_rail_w > 0) {
                out_layout->left_top_rail    = { c.x, c.y + rail_inset_y, l_rail_w, rail_h };
                out_layout->left_bottom_rail = { c.x, (c.y + c.h) - rail_inset_y - rail_h, l_rail_w, rail_h };
            }
            if (r_rail_w > 0) {
                out_layout->right_top_rail    = { rx + bevel_w, c.y + rail_inset_y, r_rail_w, rail_h };
                out_layout->right_bottom_rail = { rx + bevel_w, (c.y + c.h) - rail_inset_y - rail_h, r_rail_w, rail_h };
            }
        }
    } else {
        out_layout->border_style = TK_MOVIE_BORDER_MATTE_BLACK;
        out_layout->wing_bg_rgba = 0x000000FFu;
        out_layout->bevel_rgba   = 0x000000FFu;
        out_layout->accent_rgba  = 0x000000FFu;
    }

    /* Audit scale factors and hard anti-stretch / zero-overlap guarantees. */
    out_layout->scale_x = static_cast<double>(d.w) / static_cast<double>(out_layout->src_active_crop.w);
    out_layout->scale_y = static_cast<double>(d.h) / static_cast<double>(out_layout->src_active_crop.h);
    out_layout->active_aspect_expected = static_cast<double>(out_layout->src_active_crop.w) /
                                         static_cast<double>(out_layout->src_active_crop.h);
    out_layout->active_aspect_actual   = static_cast<double>(d.w) / static_cast<double>(d.h);
    out_layout->aspect_distortion_ratio = (out_layout->scale_y > 0.0)
                                              ? (out_layout->scale_x / out_layout->scale_y)
                                              : 1.0;

    out_layout->preserves_full_active_source  = true;
    out_layout->uses_stretch                  = false;
    out_layout->synthesizes_offscreen_footage = false;
    out_layout->uses_blur_fill                = false;
    out_layout->border_overlaps_video =
        rects_overlap(out_layout->left_wing, d) ||
        rects_overlap(out_layout->right_wing, d) ||
        rects_overlap(out_layout->top_matte, d) ||
        rects_overlap(out_layout->bottom_matte, d) ||
        rects_overlap(out_layout->left_bevel, d) ||
        rects_overlap(out_layout->right_bevel, d) ||
        rects_overlap(out_layout->left_top_rail, d) ||
        rects_overlap(out_layout->left_bottom_rail, d) ||
        rects_overlap(out_layout->right_top_rail, d) ||
        rects_overlap(out_layout->right_bottom_rail, d);

    return true;
}

bool tk_movie_build_gpu_params(const TkMovieFramingLayout *layout,
                               const TkMovieRestoreConfig *cfg,
                               TkMovieGpuPassMode pass_mode,
                               float fade_level,
                               uint32_t frame_index,
                               TkMovieRestoreGpuParams *out_params) {
    if (!layout || !out_params) return false;

    TkMovieRestoreConfig local_cfg;
    if (cfg) {
        local_cfg = *cfg;
    } else {
        tk_movie_default_config(layout->presentation, layout->aspect_mode, &local_cfg);
    }

    std::memset(out_params, 0, sizeof(*out_params));
    out_params->src_crop[0] = static_cast<uint32_t>(std::max(0, layout->src_active_crop.x));
    out_params->src_crop[1] = static_cast<uint32_t>(std::max(0, layout->src_active_crop.y));
    out_params->src_crop[2] = static_cast<uint32_t>(std::max(1, layout->src_active_crop.w));
    out_params->src_crop[3] = static_cast<uint32_t>(std::max(1, layout->src_active_crop.h));

    uint32_t flags = 0u;
    if (layout->presentation == TK_MOVIE_PRES_REMASTER) {
        flags |= TK_MOVIE_GPU_FLAG_REMASTER;
    }
    if (layout->border_style == TK_MOVIE_BORDER_CINEMA_STEEL) {
        flags |= TK_MOVIE_GPU_FLAG_CINEMA_BORDER;
    }
    if (local_cfg.enable_fade_border_coupling) {
        flags |= TK_MOVIE_GPU_FLAG_FADE_COUPLING;
    }
    if (local_cfg.enable_output_dither) {
        flags |= TK_MOVIE_GPU_FLAG_OUTPUT_DITHER;
    }

    out_params->out_dims[0] = layout->out_width;
    out_params->out_dims[1] = layout->out_height;
    out_params->out_dims[2] = static_cast<uint32_t>(pass_mode);
    out_params->out_dims[3] = flags;

    out_params->canvas_rect[0] = layout->canvas_rect.x;
    out_params->canvas_rect[1] = layout->canvas_rect.y;
    out_params->canvas_rect[2] = layout->canvas_rect.w;
    out_params->canvas_rect[3] = layout->canvas_rect.h;

    out_params->dest_rect[0] = layout->video_dest_rect.x;
    out_params->dest_rect[1] = layout->video_dest_rect.y;
    out_params->dest_rect[2] = layout->video_dest_rect.w;
    out_params->dest_rect[3] = layout->video_dest_rect.h;

    out_params->deblock_params[0] = clampf(local_cfg.chroma_deblock_strength, 0.0f, 1.0f);
    out_params->deblock_params[1] = clampf(local_cfg.luma_edge_sigma, 0.01f, 0.30f);
    out_params->deblock_params[2] = clampf(local_cfg.chroma_seam_boost, 1.0f, 3.0f);
    out_params->deblock_params[3] = clampf(local_cfg.luma_deblock_thresh, 0.0f, 0.15f);

    out_params->scale_params[0] = clampf(local_cfg.edge_anisotropy, 0.0f, 1.0f);
    out_params->scale_params[1] = clampf(local_cfg.sharpness_lobe, 0.0f, 1.0f);
    out_params->scale_params[2] = clampf(fade_level, 0.0f, 1.0f);
    out_params->scale_params[3] = clampf(local_cfg.border_brightness, 0.0f, 1.5f);

    rgba8_u32_to_float4(layout->wing_bg_rgba, out_params->border_bg);
    rgba8_u32_to_float4(layout->bevel_rgba,   out_params->border_bevel);
    rgba8_u32_to_float4(layout->accent_rgba,  out_params->border_accent);

    int32_t bevel_w = std::max(layout->left_bevel.w, layout->right_bevel.w);
    if (bevel_w < 2) bevel_w = 2;
    int32_t rail_h = std::max(layout->left_top_rail.h, layout->right_top_rail.h);
    if (rail_h < 2) rail_h = 2;
    int32_t rail_inset_y = round_i32(static_cast<double>(layout->canvas_rect.h) * 0.03);
    if (rail_inset_y < 2) rail_inset_y = 2;

    out_params->border_geom[0] = static_cast<float>(bevel_w);
    out_params->border_geom[1] = static_cast<float>(rail_h);
    out_params->border_geom[2] = static_cast<float>(rail_inset_y);
    out_params->border_geom[3] = static_cast<float>(frame_index);
    return true;
}

/* =========================================================================
 * 6. Session Lifecycle, Presentation Switch, Skip Window & XA Sync API
 * ========================================================================= */

bool tk_movie_session_begin(TkMovieSession *session,
                            TkMovieId stream_id,
                            const TkMovieRestoreConfig *cfg,
                            TkMovieEndCallback on_end,
                            void *on_end_user) {
    if (!session || !tk_movie_get_desc(stream_id)) return false;

    std::memset(session, 0, sizeof(*session));
    session->active    = true;
    session->stream_id = stream_id;
    if (cfg) {
        session->config = *cfg;
    } else {
        tk_movie_default_config(TK_MOVIE_PRES_REMASTER, TK_MOVIE_ASPECT_16_9, &session->config);
    }
    session->on_end              = on_end;
    session->on_end_user         = on_end_user;
    session->shot_epoch          = 1u;
    session->smoothed_fade_level = 1.0f;
    return true;
}

void tk_movie_session_reset_history(TkMovieSession *session) {
    if (!session) return;
    session->has_prev_frame      = false;
    session->prev_thumb_valid    = false;
    session->prev_mean_luma      = 0.0;
    std::memset(session->prev_luma_hist, 0, sizeof(session->prev_luma_hist));
    std::memset(session->prev_luma_thumb, 0, sizeof(session->prev_luma_thumb));
    session->fade_ramp_streak    = 0u;
    session->smoothed_fade_level = 1.0f;
    session->shot_epoch         += 1u;
    session->history_reset_count += 1u;
}

bool tk_movie_session_set_presentation(TkMovieSession *session,
                                       TkMoviePresentationMode mode) {
    if (!session) return false;
    if (mode != TK_MOVIE_PRES_ORIGINAL && mode != TK_MOVIE_PRES_REMASTER) {
        return false;
    }
    if (session->config.presentation != mode) {
        session->config.presentation = mode;
        session->config.enable_industrial_border = (mode == TK_MOVIE_PRES_REMASTER);
        /* Reset host-side restoration history ONLY; guest frame/XA/skip state stays untouched. */
        tk_movie_session_reset_history(session);
    }
    return true;
}

bool tk_movie_session_advance_xa_clock(TkMovieSession *session,
                                       uint64_t total_xa_samples_played,
                                       double host_present_time_ms,
                                       TkMovieXaSyncStatus *out_sync) {
    if (!session) return false;
    const TkMovieStreamDesc *desc = tk_movie_get_desc(session->stream_id);
    if (!desc) return false;

    /* Enforce monotonic XA sample timeline. */
    if (total_xa_samples_played < session->xa_samples_played) {
        tk_movie_session_reset_history(session);
    }
    session->xa_samples_played = total_xa_samples_played;

    const double xa_audio_pts_ms =
        (static_cast<double>(total_xa_samples_played) * 1000.0) /
        static_cast<double>(desc->xa_sample_rate_hz);

    const uint64_t raw_frame = total_xa_samples_played / TK_MOVIE_XA_SAMPLES_PER_FRAME;
    const uint32_t clamped_frame = (raw_frame >= desc->end_frame)
                                       ? desc->end_frame
                                       : static_cast<uint32_t>(raw_frame);

    if (session->active) {
        if (clamped_frame == session->current_frame && total_xa_samples_played > 0u) {
            session->host_present_repeats += 1u;
        }
        session->current_frame = clamped_frame;
    }

    const double video_frame_pts_ms =
        (static_cast<double>(session->current_frame) * 1000.0 * static_cast<double>(desc->native_fps_den)) /
        static_cast<double>(desc->native_fps_num);

    const double presented_pts_ms =
        (std::isfinite(host_present_time_ms) && host_present_time_ms >= 0.0)
            ? host_present_time_ms
            : xa_audio_pts_ms;

    session->presented_pts_ms = presented_pts_ms;
    const double sync_delta_ms = presented_pts_ms - xa_audio_pts_ms;
    const double abs_delta = std::fabs(sync_delta_ms);
    if (abs_delta > session->max_abs_sync_delta_ms) {
        session->max_abs_sync_delta_ms = abs_delta;
    }

    if (session->active && raw_frame >= desc->end_frame) {
        fire_end_callback_once(session, TK_MOVIE_END_COMPLETED, desc->end_frame);
    }

    if (out_sync) {
        out_sync->stream_frame_index    = session->current_frame;
        out_sync->xa_samples_played     = session->xa_samples_played;
        out_sync->xa_audio_pts_ms       = xa_audio_pts_ms;
        out_sync->video_frame_pts_ms    = video_frame_pts_ms;
        out_sync->presented_pts_ms      = presented_pts_ms;
        out_sync->sync_delta_ms         = sync_delta_ms;
        out_sync->max_abs_sync_delta_ms = session->max_abs_sync_delta_ms;
        out_sync->within_budget         = (abs_delta <= TK_MOVIE_XA_MAX_SYNC_DELTA_MS);
        out_sync->host_present_repeats  = session->host_present_repeats;
        out_sync->pipeline_frame_delay  = 0u;
    }
    return true;
}

bool tk_movie_session_try_skip(TkMovieSession *session,
                               uint32_t pressed_button_mask) {
    if (!session || !session->active || session->end_fired) return false;
    const TkMovieStreamDesc *desc = tk_movie_get_desc(session->stream_id);
    if (!desc) return false;

    if (!desc->skippable || desc->flags_word == TK_MOVIE_FLAGS_UNSKIPPABLE) {
        if (pressed_button_mask != 0u) {
            session->rejected_skip_attempts += 1u;
        }
        return false;
    }
    if (session->current_frame < desc->skip_min_frame ||
        session->current_frame >= desc->end_frame) {
        if (pressed_button_mask != 0u) {
            session->rejected_skip_attempts += 1u;
        }
        return false;
    }
    if ((pressed_button_mask & desc->skip_button_mask) == 0u) {
        return false;
    }

    fire_end_callback_once(session, TK_MOVIE_END_SKIPPED, session->current_frame);
    return true;
}

/* =========================================================================
 * 7. Deterministic Restoration Pipeline (CPU Reference)
 * ========================================================================= */

bool tk_movie_deblock_chroma_rgba8(const uint8_t *src_rgba8,
                                   uint32_t width,
                                   uint32_t height,
                                   const TkMovieRestoreConfig *cfg,
                                   uint8_t *dst_rgba8,
                                   double *out_seam_before,
                                   double *out_seam_after) {
    if (!src_rgba8 || !dst_rgba8 || width == 0u || height == 0u) return false;

    TkMovieRestoreConfig local_cfg;
    if (cfg) {
        local_cfg = *cfg;
    } else {
        tk_movie_default_config(TK_MOVIE_PRES_REMASTER, TK_MOVIE_ASPECT_16_9, &local_cfg);
    }

    const size_t n = static_cast<size_t>(width) * static_cast<size_t>(height);
    std::vector<Vec3f> src_f(n);
    for (size_t i = 0u; i < n; ++i) {
        src_f[i] = {
            static_cast<float>(src_rgba8[i * 4u + 0u]) / 255.0f,
            static_cast<float>(src_rgba8[i * 4u + 1u]) / 255.0f,
            static_cast<float>(src_rgba8[i * 4u + 2u]) / 255.0f
        };
    }

    if (out_seam_before) {
        *out_seam_before = measure_chroma_seam_energy(src_f, width, height);
    }

    std::vector<Vec3f> dst_f;
    deblock_active_buffer(src_f, width, height, local_cfg, dst_f);

    if (out_seam_after) {
        *out_seam_after = measure_chroma_seam_energy(dst_f, width, height);
    }

    for (size_t i = 0u; i < n; ++i) {
        dst_rgba8[i * 4u + 0u] = float_to_u8(dst_f[i].r);
        dst_rgba8[i * 4u + 1u] = float_to_u8(dst_f[i].g);
        dst_rgba8[i * 4u + 2u] = float_to_u8(dst_f[i].b);
        dst_rgba8[i * 4u + 3u] = src_rgba8[i * 4u + 3u];
    }
    return true;
}

bool tk_movie_restore_frame_rgba8(TkMovieSession *session,
                                  TkMovieId stream_id,
                                  uint32_t frame_index,
                                  const uint8_t *src_rgba8,
                                  uint32_t src_width,
                                  uint32_t src_height,
                                  const TkMovieRestoreConfig *cfg,
                                  uint8_t *dst_rgba8,
                                  uint32_t out_width,
                                  uint32_t out_height,
                                  TkMovieFramingLayout *out_layout,
                                  TkMovieFrameMetrics *out_metrics) {
    const TkMovieStreamDesc *desc = tk_movie_get_desc(stream_id);
    if (!desc || !src_rgba8 || !dst_rgba8 ||
        src_width == 0u || src_height == 0u || out_width == 0u || out_height == 0u) {
        return false;
    }

    TkMovieRestoreConfig local_cfg;
    if (cfg) {
        local_cfg = *cfg;
    } else if (session) {
        local_cfg = session->config;
    } else {
        tk_movie_default_config(TK_MOVIE_PRES_REMASTER, TK_MOVIE_ASPECT_16_9, &local_cfg);
    }

    TkMovieFramingLayout layout;
    if (!tk_movie_compute_framing(stream_id, src_width, src_height,
                                  out_width, out_height, &local_cfg, &layout)) {
        return false;
    }
    if (out_layout) {
        *out_layout = layout;
    }

    TkMovieFrameMetrics metrics;
    std::memset(&metrics, 0, sizeof(metrics));
    metrics.frame_index = frame_index;
    metrics.fade_level  = 1.0f;

    /* Extract active source crop to float RGB + compute input luma statistics. */
    const uint32_t crop_x = static_cast<uint32_t>(std::max(0, layout.src_active_crop.x));
    const uint32_t crop_y = static_cast<uint32_t>(std::max(0, layout.src_active_crop.y));
    const uint32_t active_w = static_cast<uint32_t>(std::max(1, layout.src_active_crop.w));
    const uint32_t active_h = static_cast<uint32_t>(std::max(1, layout.src_active_crop.h));

    if (crop_x + active_w > src_width || crop_y + active_h > src_height) {
        return false;
    }

    const size_t active_n = static_cast<size_t>(active_w) * static_cast<size_t>(active_h);
    std::vector<Vec3f> active_src(active_n);
    double sum_luma_in = 0.0;
    float hist[16] = { 0.0f };

    for (uint32_t y = 0u; y < active_h; ++y) {
        const size_t src_row = static_cast<size_t>(crop_y + y) * src_width + crop_x;
        const size_t dst_row = static_cast<size_t>(y) * active_w;
        for (uint32_t x = 0u; x < active_w; ++x) {
            const uint8_t *p = src_rgba8 + (src_row + x) * 4u;
            const Vec3f c = {
                static_cast<float>(p[0]) / 255.0f,
                static_cast<float>(p[1]) / 255.0f,
                static_cast<float>(p[2]) / 255.0f
            };
            active_src[dst_row + x] = c;
            const float ly = luma601(c);
            sum_luma_in += static_cast<double>(ly);
            const int bin = clampi(static_cast<int>(ly * 16.0f), 0, 15);
            hist[bin] += 1.0f;
        }
    }
    const double mean_luma_in = sum_luma_in / static_cast<double>(active_n);
    for (int b = 0; b < 16; ++b) {
        hist[b] /= static_cast<float>(active_n);
    }
    metrics.mean_luma_in = mean_luma_in;

    /* =====================================================================
     * Stage A: Shot-Boundary Detection & Fade Preservation (Session State)
     * ===================================================================== */
    uint8_t cur_thumb[kThumbW * kThumbH];
    for (uint32_t ty = 0u; ty < kThumbH; ++ty) {
        const uint32_t sy = (ty * active_h) / kThumbH;
        for (uint32_t tx = 0u; tx < kThumbW; ++tx) {
            const uint32_t sx = (tx * active_w) / kThumbW;
            const float ly = luma601(active_src[static_cast<size_t>(sy) * active_w + sx]);
            cur_thumb[ty * kThumbW + tx] = float_to_u8(ly);
        }
    }

    bool shot_cut = false;
    bool fade_det = false;
    float fade_level = clampf(static_cast<float>(mean_luma_in / 0.14), 0.0f, 1.0f);

    if (session) {
        const bool stream_changed = (session->stream_id != stream_id);
        const bool non_sequential = session->has_prev_frame &&
                                    (frame_index != session->last_processed_frame + 1u);

        double mad = 0.0;
        double struct_mad = 0.0;
        double hist_l1 = 0.0;
        if (session->prev_thumb_valid && !stream_changed) {
            double mad_sum = 0.0;
            double smad_sum = 0.0;
            const double cur_scale  = (mean_luma_in > 0.03) ? (0.5 / mean_luma_in) : 0.0;
            const double prev_scale = (session->prev_mean_luma > 0.03) ? (0.5 / session->prev_mean_luma) : 0.0;
            for (size_t i = 0u; i < kThumbW * kThumbH; ++i) {
                const double cv = static_cast<double>(cur_thumb[i]) / 255.0;
                const double pv = static_cast<double>(session->prev_luma_thumb[i]) / 255.0;
                mad_sum += std::fabs(cv - pv);
                if (cur_scale > 0.0 && prev_scale > 0.0) {
                    smad_sum += std::fabs(clampf(static_cast<float>(cv * cur_scale), 0.0f, 1.0f) -
                                          clampf(static_cast<float>(pv * prev_scale), 0.0f, 1.0f));
                } else {
                    smad_sum += std::fabs(cv - pv);
                }
            }
            mad        = mad_sum / static_cast<double>(kThumbW * kThumbH);
            struct_mad = smad_sum / static_cast<double>(kThumbW * kThumbH);
            for (int b = 0; b < 16; ++b) {
                hist_l1 += std::fabs(static_cast<double>(hist[b]) -
                                     static_cast<double>(session->prev_luma_hist[b]));
            }
            metrics.luma_mad_vs_prev = mad;
            metrics.hist_l1_vs_prev  = hist_l1;

            const double mad_thr  = static_cast<double>(clampf(local_cfg.shot_cut_mad_threshold, 0.05f, 0.90f));
            const double hist_thr = static_cast<double>(clampf(local_cfg.shot_cut_hist_threshold, 0.10f, 1.80f));
            const double d_mean   = mean_luma_in - session->prev_mean_luma;
            const bool is_global_fade_step =
                (std::fabs(d_mean) > 0.004 && std::fabs(d_mean) < 0.12 && struct_mad < 0.12);

            if (non_sequential ||
                mad > mad_thr ||
                (hist_l1 > hist_thr && !is_global_fade_step && struct_mad > 0.14)) {
                shot_cut = true;
            } else {
                if (is_global_fade_step) {
                    session->fade_ramp_streak += 1u;
                } else {
                    session->fade_ramp_streak = 0u;
                }
                if (mean_luma_in < 0.08 || session->fade_ramp_streak >= 2u) {
                    fade_det = true;
                }
            }
        } else if (stream_changed) {
            shot_cut = true;
        }

        if (shot_cut) {
            tk_movie_session_reset_history(session);
            session->stream_id = stream_id;
            session->smoothed_fade_level = fade_level;
        } else {
            session->smoothed_fade_level =
                session->has_prev_frame
                    ? (0.65f * session->smoothed_fade_level + 0.35f * fade_level)
                    : fade_level;
        }

        session->last_processed_frame = frame_index;
        session->has_prev_frame       = true;
        session->prev_mean_luma       = mean_luma_in;
        std::memcpy(session->prev_luma_hist, hist, sizeof(hist));
        std::memcpy(session->prev_luma_thumb, cur_thumb, sizeof(cur_thumb));
        session->prev_thumb_valid     = true;
        fade_level = session->smoothed_fade_level;
    } else {
        fade_det = (mean_luma_in < 0.08);
    }

    metrics.shot_boundary_detected = shot_cut;
    metrics.fade_detected          = fade_det;
    metrics.fade_level             = fade_level;

    /* =====================================================================
     * Original Path: 100% Bit-Faithful Native MDEC Passthrough
     * ===================================================================== */
    if (layout.presentation == TK_MOVIE_PRES_ORIGINAL) {
        const double seam = measure_chroma_seam_energy(active_src, active_w, active_h);
        metrics.chroma_seam_energy_before = seam;
        metrics.chroma_seam_energy_after  = seam;
        metrics.bit_identical_original    = true;

        if (out_width == src_width && out_height == src_height &&
            layout.video_dest_rect.x == 0 && layout.video_dest_rect.y == 0 &&
            layout.video_dest_rect.w == static_cast<int32_t>(out_width) &&
            layout.video_dest_rect.h == static_cast<int32_t>(out_height)) {
            std::memcpy(dst_rgba8, src_rgba8,
                        static_cast<size_t>(src_width) * static_cast<size_t>(src_height) * 4u);
            metrics.mean_luma_out = mean_luma_in;
            if (out_metrics) *out_metrics = metrics;
            return true;
        }

        /* Scaled 4:3 Original presentation: pure black outside video_dest_rect,
         * exact bit-preserving nearest-neighbor native MDEC pixels inside. */
        std::memset(dst_rgba8, 0, static_cast<size_t>(out_width) * static_cast<size_t>(out_height) * 4u);
        for (size_t i = 0u; i < static_cast<size_t>(out_width) * static_cast<size_t>(out_height); ++i) {
            dst_rgba8[i * 4u + 3u] = 255u;
        }

        const TkMovieRectI &d = layout.video_dest_rect;
        double out_luma_sum = 0.0;
        uint64_t out_luma_cnt = 0u;

        for (int32_t oy = d.y; oy < d.y + d.h; ++oy) {
            if (oy < 0 || oy >= static_cast<int32_t>(out_height)) continue;
            const double v = (static_cast<double>(oy - d.y) + 0.5) / static_cast<double>(d.h);
            const uint32_t sy = crop_y + static_cast<uint32_t>(
                clampi(static_cast<int32_t>(std::floor(v * static_cast<double>(active_h))),
                       0, static_cast<int32_t>(active_h) - 1));
            for (int32_t ox = d.x; ox < d.x + d.w; ++ox) {
                if (ox < 0 || ox >= static_cast<int32_t>(out_width)) continue;
                const double u = (static_cast<double>(ox - d.x) + 0.5) / static_cast<double>(d.w);
                const uint32_t sx = crop_x + static_cast<uint32_t>(
                    clampi(static_cast<int32_t>(std::floor(u * static_cast<double>(active_w))),
                           0, static_cast<int32_t>(active_w) - 1));
                const uint8_t *sp = src_rgba8 + (static_cast<size_t>(sy) * src_width + sx) * 4u;
                uint8_t *dp = dst_rgba8 + (static_cast<size_t>(oy) * out_width + static_cast<size_t>(ox)) * 4u;
                dp[0] = sp[0];
                dp[1] = sp[1];
                dp[2] = sp[2];
                dp[3] = sp[3];
                const Vec3f c = {
                    static_cast<float>(dp[0]) / 255.0f,
                    static_cast<float>(dp[1]) / 255.0f,
                    static_cast<float>(dp[2]) / 255.0f
                };
                out_luma_sum += static_cast<double>(luma601(c));
                ++out_luma_cnt;
            }
        }
        metrics.mean_luma_out = (out_luma_cnt > 0u) ? (out_luma_sum / static_cast<double>(out_luma_cnt)) : 0.0;
        if (out_metrics) *out_metrics = metrics;
        return true;
    }

    /* =====================================================================
     * Remaster Path: Stage B (Chroma Deblock) + Stage C (EASU) + Stage D (Border)
     * ===================================================================== */
    metrics.chroma_seam_energy_before = measure_chroma_seam_energy(active_src, active_w, active_h);

    std::vector<Vec3f> cleaned;
    deblock_active_buffer(active_src, active_w, active_h, local_cfg, cleaned);
    metrics.chroma_seam_energy_after = measure_chroma_seam_energy(cleaned, active_w, active_h);

    const TkMovieRectI &c_rect = layout.canvas_rect;
    const TkMovieRectI &d_rect = layout.video_dest_rect;
    const float border_dim =
        clampf(local_cfg.border_brightness, 0.0f, 1.5f) *
        (local_cfg.enable_fade_border_coupling ? (0.15f + 0.85f * fade_level) : 1.0f);

    double sum_luma_out = 0.0;
    uint64_t cnt_luma_out = 0u;

    for (uint32_t oy = 0u; oy < out_height; ++oy) {
        const int32_t py = static_cast<int32_t>(oy);
        const bool in_canvas_y = (py >= c_rect.y && py < c_rect.y + c_rect.h);
        const bool in_video_y  = (py >= d_rect.y && py < d_rect.y + d_rect.h);
        const float src_y_f = in_video_y
            ? (static_cast<float>((static_cast<double>(py - d_rect.y) + 0.5) /
                                  static_cast<double>(d_rect.h) * static_cast<double>(active_h)) - 0.5f)
            : 0.0f;

        for (uint32_t ox = 0u; ox < out_width; ++ox) {
            const int32_t px = static_cast<int32_t>(ox);
            uint8_t *dp = dst_rgba8 + (static_cast<size_t>(oy) * out_width + ox) * 4u;

            const bool in_canvas = in_canvas_y && (px >= c_rect.x && px < c_rect.x + c_rect.w);
            if (!in_canvas) {
                dp[0] = 0u; dp[1] = 0u; dp[2] = 0u; dp[3] = 255u;
                continue;
            }

            const bool in_video = in_video_y && (px >= d_rect.x && px < d_rect.x + d_rect.w);
            Vec3f rgb;
            if (in_video) {
                const float src_x_f =
                    static_cast<float>((static_cast<double>(px - d_rect.x) + 0.5) /
                                       static_cast<double>(d_rect.w) * static_cast<double>(active_w)) - 0.5f;
                Vec3f min4{}, max4{};
                rgb = sample_easu_lanczos(cleaned, active_w, active_h,
                                          src_x_f, src_y_f,
                                          local_cfg.edge_anisotropy,
                                          local_cfg.sharpness_lobe,
                                          &min4, &max4);

                if (!std::isfinite(rgb.r) || !std::isfinite(rgb.g) || !std::isfinite(rgb.b)) {
                    metrics.nan_or_inf_count += 1u;
                    rgb = { 0.0f, 0.0f, 0.0f };
                }

                /* Audit anti-ringing envelope (guaranteed 0 overshoot). */
                const double over_r = std::max({ 0.0, static_cast<double>(min4.r - rgb.r), static_cast<double>(rgb.r - max4.r) });
                const double over_g = std::max({ 0.0, static_cast<double>(min4.g - rgb.g), static_cast<double>(rgb.g - max4.g) });
                const double over_b = std::max({ 0.0, static_cast<double>(min4.b - rgb.b), static_cast<double>(rgb.b - max4.b) });
                const double over   = std::max({ over_r, over_g, over_b });
                if (over > 1e-6) {
                    metrics.ringing_overshoot_pixels += 1u;
                    if (over > metrics.max_ringing_overshoot) {
                        metrics.max_ringing_overshoot = over;
                    }
                }

                if (local_cfg.enable_output_dither) {
                    const float d = (spatial_hash(px + static_cast<int32_t>(frame_index) * 13, py) - 0.5f) * (1.0f / 255.0f);
                    rgb = vec3_clamp({ rgb.r + d, rgb.g + d, rgb.b + d },
                                     { 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f });
                }

                sum_luma_out += static_cast<double>(luma601(rgb));
                ++cnt_luma_out;
            } else {
                rgb = eval_cinema_border_px(px, py, layout, border_dim);
                if (!std::isfinite(rgb.r) || !std::isfinite(rgb.g) || !std::isfinite(rgb.b)) {
                    metrics.nan_or_inf_count += 1u;
                    rgb = { 0.0f, 0.0f, 0.0f };
                }
            }

            dp[0] = float_to_u8(rgb.r);
            dp[1] = float_to_u8(rgb.g);
            dp[2] = float_to_u8(rgb.b);
            dp[3] = 255u;
        }
    }

    metrics.mean_luma_out = (cnt_luma_out > 0u) ? (sum_luma_out / static_cast<double>(cnt_luma_out)) : 0.0;
    if (out_metrics) *out_metrics = metrics;
    return true;
}

} /* extern "C" */
