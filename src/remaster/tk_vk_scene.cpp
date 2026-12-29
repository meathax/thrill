/*
 * tk_vk_scene.cpp — Thrill Kill Remaster (M2 & M3)
 * Native-Resolution Vulkan Scene Renderer, Artifact-Free Geometry Reconstruction,
 * Palette-Aware Texture/Atlas Pipeline, Full G-Buffer & Ordered Compositor.
 */

#include "remaster/tk_vk_scene.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <numeric>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  define TK_VK_CALL __stdcall
#else
#  include <dlfcn.h>
#  define TK_VK_CALL
#endif

namespace tk {
namespace remaster {

namespace {

constexpr double kPi = 3.1415926535897932384626433832795;

inline float clamp01f(float v) {
    return (v < 0.0f) ? 0.0f : ((v > 1.0f) ? 1.0f : v);
}

inline double clamp01d(double v) {
    return (v < 0.0) ? 0.0 : ((v > 1.0) ? 1.0 : v);
}

inline int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

inline Vec4d lerp_vec4d(const Vec4d &a, const Vec4d &b, double t) {
    const double u = 1.0 - t;
    return {a.x * u + b.x * t,
            a.y * u + b.y * t,
            a.z * u + b.z * t,
            a.w * u + b.w * t};
}

inline Vec3d lerp_vec3d(const Vec3d &a, const Vec3d &b, double t) {
    const double u = 1.0 - t;
    return {a.x * u + b.x * t,
            a.y * u + b.y * t,
            a.z * u + b.z * t};
}

inline Vec2d lerp_vec2d(const Vec2d &a, const Vec2d &b, double t) {
    const double u = 1.0 - t;
    return {a.x * u + b.x * t, a.y * u + b.y * t};
}

inline Vec4f lerp_vec4f(const Vec4f &a, const Vec4f &b, double t) {
    const double u = 1.0 - t;
    return {static_cast<float>(a.x * u + b.x * t),
            static_cast<float>(a.y * u + b.y * t),
            static_cast<float>(a.z * u + b.z * t),
            static_cast<float>(a.w * u + b.w * t)};
}

/* =========================================================================
 * Minimal Zero-Dependency Vulkan 1.3 C ABI Declarations (for runtime probe)
 * ========================================================================= */

using TkVkInstance       = void *;
using TkVkPhysicalDevice = void *;
using TkVkResult         = int32_t;
using TkVkBool32         = uint32_t;
using TkVkFlags          = uint32_t;

constexpr TkVkResult kVkSuccess = 0;
constexpr uint32_t kVkStructureTypeAppInfo        = 0u;
constexpr uint32_t kVkStructureTypeInstCreateInfo = 1u;
constexpr uint32_t kVkFormatD32Sfloat             = 126u;
constexpr uint32_t kVkFormatFeatDepthStencilBit   = 0x00000200u;

struct TkVkApplicationInfo {
    uint32_t    sType;
    const void *pNext;
    const char *pApplicationName;
    uint32_t    applicationVersion;
    const char *pEngineName;
    uint32_t    engineVersion;
    uint32_t    apiVersion;
};

struct TkVkInstanceCreateInfo {
    uint32_t                   sType;
    const void                *pNext;
    TkVkFlags                  flags;
    const TkVkApplicationInfo *pApplicationInfo;
    uint32_t                   enabledLayerCount;
    const char *const         *ppEnabledLayerNames;
    uint32_t                   enabledExtensionCount;
    const char *const         *ppEnabledExtensionNames;
};

struct TkVkLayerProperties {
    char     layerName[256];
    uint32_t specVersion;
    uint32_t implementationVersion;
    char     description[256];
};

struct TkVkExtensionProperties {
    char     extensionName[256];
    uint32_t specVersion;
};

struct TkVkFormatProperties {
    TkVkFlags linearTilingFeatures;
    TkVkFlags optimalTilingFeatures;
    TkVkFlags bufferFeatures;
};

struct alignas(8) TkVkPhysicalDevicePropertiesPadded {
    uint32_t apiVersion;
    uint32_t driverVersion;
    uint32_t vendorID;
    uint32_t deviceID;
    uint32_t deviceType;
    char     deviceName[256];
    uint8_t  pipelineCacheUUID[16];
    uint8_t  limits_and_sparse_tail[1024];
};

struct TkVkPhysicalDeviceFeaturesPadded {
    TkVkBool32 features[64]; /* 55 defined in Vulkan 1.0..1.3 */
};

using PFN_tk_vkVoidFunction = void (TK_VK_CALL *)(void);
using PFN_tk_vkGetInstanceProcAddr = PFN_tk_vkVoidFunction (TK_VK_CALL *)(TkVkInstance, const char *);
using PFN_tk_vkEnumerateInstanceVersion = TkVkResult (TK_VK_CALL *)(uint32_t *);
using PFN_tk_vkEnumerateInstanceLayerProperties = TkVkResult (TK_VK_CALL *)(uint32_t *, TkVkLayerProperties *);
using PFN_tk_vkCreateInstance = TkVkResult (TK_VK_CALL *)(const TkVkInstanceCreateInfo *, const void *, TkVkInstance *);
using PFN_tk_vkDestroyInstance = void (TK_VK_CALL *)(TkVkInstance, const void *);
using PFN_tk_vkEnumeratePhysicalDevices = TkVkResult (TK_VK_CALL *)(TkVkInstance, uint32_t *, TkVkPhysicalDevice *);
using PFN_tk_vkGetPhysicalDeviceProperties = void (TK_VK_CALL *)(TkVkPhysicalDevice, TkVkPhysicalDevicePropertiesPadded *);
using PFN_tk_vkGetPhysicalDeviceFeatures = void (TK_VK_CALL *)(TkVkPhysicalDevice, TkVkPhysicalDeviceFeaturesPadded *);
using PFN_tk_vkGetPhysicalDeviceFormatProperties = void (TK_VK_CALL *)(TkVkPhysicalDevice, uint32_t, TkVkFormatProperties *);
using PFN_tk_vkEnumerateDeviceExtensionProperties = TkVkResult (TK_VK_CALL *)(TkVkPhysicalDevice, const char *, uint32_t *, TkVkExtensionProperties *);

/* =========================================================================
 * Canonical Edge-Intersection & Vertex Transform Cache Keys
 * ========================================================================= */

struct EdgeClipKey {
    VertexKey lo;
    VertexKey hi;

    bool operator==(const EdgeClipKey &o) const {
        return lo == o.lo && hi == o.hi;
    }
};

struct EdgeClipKeyHash {
    size_t operator()(const EdgeClipKey &k) const noexcept {
        VertexKeyHash vh;
        const size_t h1 = vh(k.lo);
        const size_t h2 = vh(k.hi);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ull + (h1 << 6u) + (h1 >> 2u));
    }
};

struct CachedVertexTransform {
    Vec3d world_pos;
    Vec3d view_pos;
    Vec4d clip_jit;
    Vec4d clip_curr_unj;
    Vec4d clip_prev_unj;
};

struct CachedEdgeClip {
    double t_canon = 0.0; /* Parameter from lo -> hi */
    Vec3d  world_pos;
    Vec3d  view_pos;
    Vec4d  clip_jit;
    Vec4d  clip_curr_unj;
    Vec4d  clip_prev_unj;
};

/* Lexicographic comparison of 2D screen coordinates for canonical edge evaluation. */
inline bool screen_pt_less(const Vec2d &a, const Vec2d &b) {
    if (a.y != b.y) return a.y < b.y;
    return a.x < b.x;
}

/* Exact Vulkan / D3D11 top-left fill convention for CW triangles in Y-down screen space. */
inline bool is_top_left_edge(const Vec2d &a, const Vec2d &b) {
    return (b.y < a.y) || (b.y == a.y && b.x > a.x);
}

/* Canonical edge function: evaluating (a,b) and (b,a) yields BIT-EXACT negatives! */
inline double canonical_edge_fn(const Vec2d &a, const Vec2d &b, double px, double py) {
    if (screen_pt_less(a, b)) {
        return (b.x - a.x) * (py - a.y) - (b.y - a.y) * (px - a.x);
    }
    return -((a.x - b.x) * (py - b.y) - (a.y - b.y) * (px - b.x));
}

inline bool edge_covered(double e, const Vec2d &a, const Vec2d &b) {
    return (e > 0.0) || (e == 0.0 && is_top_left_edge(a, b));
}

inline void finalize_screen_vertex(ClippedVertex &cv, uint32_t w, uint32_t h) {
    const double inv_w = (std::fabs(cv.clip_jit.w) > 1e-12) ? (1.0 / cv.clip_jit.w) : 0.0;
    const double ndc_x = cv.clip_jit.x * inv_w;
    const double ndc_y = cv.clip_jit.y * inv_w;
    double ndc_z = cv.clip_jit.z * inv_w;
    if (ndc_z > 1.0) ndc_z = 1.0;
    if (ndc_z < 0.0) ndc_z = 0.0;
    cv.inv_w = inv_w;
    cv.z_ndc = ndc_z;
    cv.screen_px.x = (ndc_x * 0.5 + 0.5) * static_cast<double>(w);
    cv.screen_px.y = (ndc_y * 0.5 + 0.5) * static_cast<double>(h);
}

inline float perceptual_luma(const Vec3f &c) {
    return c.x * 0.2126f + c.y * 0.7152f + c.z * 0.0722f;
}

inline float max_chroma_delta(const Vec3f &a, const Vec3f &b) {
    const float dr = std::fabs(a.x - b.x);
    const float dg = std::fabs(a.y - b.y);
    const float db = std::fabs(a.z - b.z);
    return std::max(dr, std::max(dg, db));
}

inline Vec3f apply_ps1_semi_blend(const Vec3f &dst_lin, const Vec3f &src_lin, SemiMode mode) {
    /* PS1 semi-transparency modes operate in display sRGB space to match
     * original hardware contrast & additive/subtractive energy curves. */
    const Vec3f b = linear_to_srgb(dst_lin);
    const Vec3f f = linear_to_srgb(src_lin);
    Vec3f out_srgb = f;
    switch (mode) {
        case SemiMode::Average50_50:
            out_srgb = {0.5f * b.x + 0.5f * f.x,
                        0.5f * b.y + 0.5f * f.y,
                        0.5f * b.z + 0.5f * f.z};
            break;
        case SemiMode::Additive:
            out_srgb = {clamp01f(b.x + f.x),
                        clamp01f(b.y + f.y),
                        clamp01f(b.z + f.z)};
            break;
        case SemiMode::Subtractive:
            out_srgb = {clamp01f(b.x - f.x),
                        clamp01f(b.y - f.y),
                        clamp01f(b.z - f.z)};
            break;
        case SemiMode::QuarterAdd:
            out_srgb = {clamp01f(b.x + 0.25f * f.x),
                        clamp01f(b.y + 0.25f * f.y),
                        clamp01f(b.z + 0.25f * f.z)};
            break;
        case SemiMode::Opaque:
        default:
            return src_lin;
    }
    return srgb_to_linear(out_srgb);
}

inline DecodedTexel unpack_abgr1555_word(uint16_t raw) {
    DecodedTexel t;
    t.raw = raw;
    if (raw == 0u) {
        t.r = t.g = t.b = t.a = 0.0f;
        t.stp = 0u;
        return t;
    }
    t.r = static_cast<float>(raw & 31u) / 31.0f;
    t.g = static_cast<float>((raw >> 5u) & 31u) / 31.0f;
    t.b = static_cast<float>((raw >> 10u) & 31u) / 31.0f;
    t.a = 1.0f;
    t.stp = static_cast<uint8_t>((raw >> 15u) & 1u);
    return t;
}

inline int32_t floor_mod(int32_t x, int32_t m) {
    if (m <= 0) return 0;
    int32_t r = x % m;
    return (r < 0) ? (r + m) : r;
}

} /* anonymous namespace */

uint32_t tk_vk_material_flags_from_capture(uint32_t capture_draw_flags,
                                           uint32_t texture_role,
                                           uint32_t draw_class) {
    /* Constants match TkMaterialDrawFlags / TkTextureRole / TkDrawClass in tk_scene_capture.h:
     *   TK_MAT_FLAG_TEXTURED    = 1u << 0
     *   TK_MAT_FLAG_RAW_TEXTURE = 1u << 1
     *   TK_MAT_FLAG_MASK_SET    = 1u << 5
     *   TK_MAT_FLAG_MASK_CHECK  = 1u << 6
     *   TK_TEX_ROLE_SHADOW_BLOB = 10u
     *   TK_DRAW_CLASS_STOCK_SHADOW = 4u */
    uint32_t flags = kMatFlagNone;
    if ((capture_draw_flags & (1u << 0u)) != 0u) flags |= kMatFlagTextured;
    if ((capture_draw_flags & (1u << 1u)) != 0u) flags |= kMatFlagRawTexture;
    if ((capture_draw_flags & (1u << 5u)) != 0u) flags |= kMatFlagMaskSet;
    if ((capture_draw_flags & (1u << 6u)) != 0u) flags |= kMatFlagMaskCheck;
    if (texture_role == 10u || draw_class == 4u) {
        flags |= kMatFlagShadowBlob;
    }
    return flags;
}

/* =========================================================================
 * Vector, Matrix & Colour Math
 * ========================================================================= */

Vec3d vec3d_add(const Vec3d &a, const Vec3d &b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

Vec3d vec3d_sub(const Vec3d &a, const Vec3d &b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

Vec3d vec3d_scale(const Vec3d &a, double s) {
    return {a.x * s, a.y * s, a.z * s};
}

double vec3d_dot(const Vec3d &a, const Vec3d &b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vec3d vec3d_cross(const Vec3d &a, const Vec3d &b) {
    return {a.y * b.z - a.z * b.y,
            a.z * b.x - a.x * b.z,
            a.x * b.y - a.y * b.x};
}

double vec3d_length(const Vec3d &a) {
    return std::sqrt(vec3d_dot(a, a));
}

Vec3d vec3d_normalize(const Vec3d &a) {
    const double len = vec3d_length(a);
    if (len <= 1e-12) return {0.0, -1.0, 0.0};
    return {a.x / len, a.y / len, a.z / len};
}

Mat4d Mat4d::identity() {
    return Mat4d{};
}

Mat4d Mat4d::translation(double tx, double ty, double tz) {
    Mat4d r = identity();
    r.at(0, 3) = tx;
    r.at(1, 3) = ty;
    r.at(2, 3) = tz;
    return r;
}

Mat4d Mat4d::scale(double sx, double sy, double sz) {
    Mat4d r = identity();
    r.at(0, 0) = sx;
    r.at(1, 1) = sy;
    r.at(2, 2) = sz;
    return r;
}

Mat4d Mat4d::rotation_x(double rad) {
    Mat4d r = identity();
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    r.at(1, 1) = c;
    r.at(1, 2) = -s;
    r.at(2, 1) = s;
    r.at(2, 2) = c;
    return r;
}

Mat4d Mat4d::rotation_y(double rad) {
    Mat4d r = identity();
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    r.at(0, 0) = c;
    r.at(0, 2) = s;
    r.at(2, 0) = -s;
    r.at(2, 2) = c;
    return r;
}

Mat4d Mat4d::rotation_z(double rad) {
    Mat4d r = identity();
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    r.at(0, 0) = c;
    r.at(0, 1) = -s;
    r.at(1, 0) = s;
    r.at(1, 1) = c;
    return r;
}

Mat4d Mat4d::from_ps1_fixed_pose(int32_t rx_q12, int32_t ry_q12, int32_t rz_q12,
                                 double tx, double ty, double tz,
                                 double sx, double sy, double sz) {
    const double q12_to_rad = (2.0 * kPi) / 4096.0;
    const Mat4d rot = rotation_z(static_cast<double>(rz_q12) * q12_to_rad) *
                      rotation_y(static_cast<double>(ry_q12) * q12_to_rad) *
                      rotation_x(static_cast<double>(rx_q12) * q12_to_rad);
    return translation(tx, ty, tz) * rot * scale(sx, sy, sz);
}

Mat4d Mat4d::operator*(const Mat4d &rhs) const {
    Mat4d out;
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            double sum = 0.0;
            for (int k = 0; k < 4; ++k) {
                sum += at(row, k) * rhs.at(k, col);
            }
            out.at(row, col) = sum;
        }
    }
    return out;
}

Vec4d Mat4d::mul_vec4(const Vec4d &v) const {
    return {
        at(0, 0) * v.x + at(0, 1) * v.y + at(0, 2) * v.z + at(0, 3) * v.w,
        at(1, 0) * v.x + at(1, 1) * v.y + at(1, 2) * v.z + at(1, 3) * v.w,
        at(2, 0) * v.x + at(2, 1) * v.y + at(2, 2) * v.z + at(2, 3) * v.w,
        at(3, 0) * v.x + at(3, 1) * v.y + at(3, 2) * v.z + at(3, 3) * v.w
    };
}

Vec3d Mat4d::mul_point(const Vec3d &p) const {
    const Vec4d r = mul_vec4({p.x, p.y, p.z, 1.0});
    return {r.x, r.y, r.z};
}

Vec3d Mat4d::mul_dir(const Vec3d &d) const {
    return {
        at(0, 0) * d.x + at(0, 1) * d.y + at(0, 2) * d.z,
        at(1, 0) * d.x + at(1, 1) * d.y + at(1, 2) * d.z,
        at(2, 0) * d.x + at(2, 1) * d.y + at(2, 2) * d.z
    };
}

Mat4d Mat4d::normal_matrix() const {
    /* Inverse-transpose of upper-left 3x3 submatrix. */
    const double a00 = at(0, 0), a01 = at(0, 1), a02 = at(0, 2);
    const double a10 = at(1, 0), a11 = at(1, 1), a12 = at(1, 2);
    const double a20 = at(2, 0), a21 = at(2, 1), a22 = at(2, 2);

    const double c00 =  (a11 * a22 - a12 * a21);
    const double c01 = -(a10 * a22 - a12 * a20);
    const double c02 =  (a10 * a21 - a11 * a20);

    const double c10 = -(a01 * a22 - a02 * a21);
    const double c11 =  (a00 * a22 - a02 * a20);
    const double c12 = -(a00 * a21 - a01 * a20);

    const double c20 =  (a01 * a12 - a02 * a11);
    const double c21 = -(a00 * a12 - a02 * a10);
    const double c22 =  (a00 * a11 - a01 * a10);

    const double det = a00 * c00 + a01 * c01 + a02 * c02;
    Mat4d out = identity();
    if (std::fabs(det) < 1e-12) {
        return out;
    }
    const double inv_det = 1.0 / det;
    /* Cofactor matrix divided by det IS the inverse-transpose directly! */
    out.at(0, 0) = c00 * inv_det; out.at(0, 1) = c01 * inv_det; out.at(0, 2) = c02 * inv_det;
    out.at(1, 0) = c10 * inv_det; out.at(1, 1) = c11 * inv_det; out.at(1, 2) = c12 * inv_det;
    out.at(2, 0) = c20 * inv_det; out.at(2, 1) = c21 * inv_det; out.at(2, 2) = c22 * inv_det;
    return out;
}

bool Mat4d::inverse(Mat4d &out) const {
    /* Gauss-Jordan elimination with partial pivoting on 4x4 matrix. */
    double aug[4][8];
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            aug[r][c] = at(r, c);
            aug[r][c + 4] = (r == c) ? 1.0 : 0.0;
        }
    }
    for (int col = 0; col < 4; ++col) {
        int pivot = col;
        double best = std::fabs(aug[col][col]);
        for (int r = col + 1; r < 4; ++r) {
            const double val = std::fabs(aug[r][col]);
            if (val > best) {
                best = val;
                pivot = r;
            }
        }
        if (best < 1e-15) return false;
        if (pivot != col) {
            for (int c = 0; c < 8; ++c) std::swap(aug[col][c], aug[pivot][c]);
        }
        const double inv_p = 1.0 / aug[col][col];
        for (int c = 0; c < 8; ++c) aug[col][c] *= inv_p;
        for (int r = 0; r < 4; ++r) {
            if (r == col) continue;
            const double factor = aug[r][col];
            for (int c = 0; c < 8; ++c) aug[r][c] -= factor * aug[col][c];
        }
    }
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            out.at(r, c) = aug[r][c + 4];
        }
    }
    return true;
}

Mat4f Mat4f::from_double(const Mat4d &d) {
    Mat4f out;
    for (int i = 0; i < 16; ++i) {
        out.m[i] = static_cast<float>(d.m[i]);
    }
    return out;
}

Vec4f Mat4f::mul_vec4(const Vec4f &v) const {
    return {
        m[0] * v.x + m[4] * v.y + m[8]  * v.z + m[12] * v.w,
        m[1] * v.x + m[5] * v.y + m[9]  * v.z + m[13] * v.w,
        m[2] * v.x + m[6] * v.y + m[10] * v.z + m[14] * v.w,
        m[3] * v.x + m[7] * v.y + m[11] * v.z + m[15] * v.w
    };
}

Vec3f srgb_to_linear(const Vec3f &srgb) {
    auto conv = [](float c) -> float {
        c = std::max(c, 0.0f);
        if (c <= 0.04045f) return c / 12.92f;
        return std::pow((c + 0.055f) / 1.055f, 2.4f);
    };
    return {conv(srgb.x), conv(srgb.y), conv(srgb.z)};
}

Vec3f linear_to_srgb(const Vec3f &lin) {
    auto conv = [](float c) -> float {
        c = std::max(c, 0.0f);
        if (c <= 0.0031308f) return c * 12.92f;
        return 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    };
    return {conv(lin.x), conv(lin.y), conv(lin.z)};
}

Vec3f remaster_tonemap(const Vec3f &hdr, float exposure) {
    auto tm = [exposure](float v) -> float {
        const float x = std::max(v * exposure, 0.0f);
        const float knee = 0.85f;
        if (x <= knee) return x;
        const float excess = x - knee;
        return knee + (1.0f - knee) * (excess / (excess + (1.0f - knee)));
    };
    return {tm(hdr.x), tm(hdr.y), tm(hdr.z)};
}

float interleaved_gradient_noise(float px, float py, uint32_t frame_index) {
    const float off = static_cast<float>(frame_index & 63u) * 5.588238f;
    const float dot_val = (px + off) * 0.06711056f + (py + off) * 0.00583715f;
    const float f1 = dot_val - std::floor(dot_val);
    const float v = 52.9829189f * f1;
    return v - std::floor(v);
}

Vec2f oct_encode(const Vec3f &n) {
    const float l1 = std::fabs(n.x) + std::fabs(n.y) + std::fabs(n.z);
    float px = (l1 > 1e-6f) ? (n.x / l1) : 0.0f;
    float py = (l1 > 1e-6f) ? (n.y / l1) : 0.0f;
    if (n.z < 0.0f) {
        const float sx = (px >= 0.0f) ? 1.0f : -1.0f;
        const float sy = (py >= 0.0f) ? 1.0f : -1.0f;
        const float ox = (1.0f - std::fabs(py)) * sx;
        const float oy = (1.0f - std::fabs(px)) * sy;
        px = ox;
        py = oy;
    }
    return {px, py};
}

Vec3f oct_decode(const Vec2f &e) {
    float x = e.x;
    float y = e.y;
    float z = 1.0f - std::fabs(x) - std::fabs(y);
    if (z < 0.0f) {
        const float sx = (x >= 0.0f) ? 1.0f : -1.0f;
        const float sy = (y >= 0.0f) ? 1.0f : -1.0f;
        const float ox = (1.0f - std::fabs(y)) * sx;
        const float oy = (1.0f - std::fabs(x)) * sy;
        x = ox;
        y = oy;
    }
    const float len = std::sqrt(x * x + y * y + z * z);
    if (len <= 1e-8f) return {0.0f, 0.0f, 1.0f};
    return {x / len, y / len, z / len};
}

/* =========================================================================
 * M2 Dimensions, VRAM Snapshot Pool, Staging Ring & Dynamic Vulkan Probe
 * ========================================================================= */

void RenderDimensions::recompute() {
    output_width  = drawable_width;
    output_height = drawable_height;
    if (drawable_width == 0u || drawable_height == 0u) {
        world_width = 0u;
        world_height = 0u;
        gi_width = 0u;
        gi_height = 0u;
        return;
    }
    const float clamped_world = std::clamp(world_scale_percent, 25.0f, 200.0f);
    const float clamped_gi    = std::clamp(gi_scale_percent, 25.0f, 100.0f);
    if (!dynamic_scaling && std::fabs(clamped_world - 100.0f) < 1e-4f) {
        /* Exact 1:1 native pixel ownership, including odd window sizes (e.g. 1919x1079). */
        world_width  = drawable_width;
        world_height = drawable_height;
    } else {
        world_width  = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(drawable_width  * (clamped_world / 100.0))));
        world_height = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(drawable_height * (clamped_world / 100.0))));
    }
    gi_width  = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(world_width  * (clamped_gi / 100.0))));
    gi_height = std::max<uint32_t>(1u, static_cast<uint32_t>(std::lround(world_height * (clamped_gi / 100.0))));
}

uint64_t VramSnapshotPool::capture(const uint16_t *vram_words, size_t word_count, uint64_t fence_serial) {
    if (!vram_words || word_count != kVramPixels) return 0u;
    /* Reuse an unreferenced, fence-retired slot before growing. */
    for (auto &slot : slots_) {
        if (slot.refcount == 0u && slot.version == 0u) {
            slot.version = next_version_++;
            slot.refcount = 1u;
            slot.last_fence_serial = fence_serial;
            slot.words.assign(vram_words, vram_words + word_count);
            return slot.version;
        }
    }
    if (slots_.size() >= kMaxVramSnapshots) {
        return 0u;
    }
    VramSnapshot snap;
    snap.version = next_version_++;
    snap.refcount = 1u;
    snap.last_fence_serial = fence_serial;
    snap.words.assign(vram_words, vram_words + word_count);
    slots_.push_back(std::move(snap));
    return slots_.back().version;
}

bool VramSnapshotPool::retain(uint64_t version) {
    if (version == 0u) return false;
    for (auto &slot : slots_) {
        if (slot.version == version && slot.refcount > 0u) {
            ++slot.refcount;
            return true;
        }
    }
    return false;
}

void VramSnapshotPool::release(uint64_t version) {
    if (version == 0u) return;
    for (auto &slot : slots_) {
        if (slot.version == version && slot.refcount > 0u) {
            --slot.refcount;
            return;
        }
    }
}

void VramSnapshotPool::retire_completed(uint64_t completed_fence_serial) {
    for (auto &slot : slots_) {
        if (slot.refcount == 0u && slot.last_fence_serial <= completed_fence_serial) {
            slot.version = 0u;
        }
    }
}

void VramSnapshotPool::invalidate_all() {
    slots_.clear();
}

const VramSnapshot *VramSnapshotPool::find(uint64_t version) const {
    if (version == 0u) return nullptr;
    for (const auto &slot : slots_) {
        if (slot.version == version && slot.refcount > 0u) return &slot;
    }
    return nullptr;
}

size_t VramSnapshotPool::active_count() const {
    size_t count = 0u;
    for (const auto &slot : slots_) {
        if (slot.refcount > 0u) ++count;
    }
    return count;
}

bool StagingRing::allocate(uint64_t bytes, uint64_t alignment, uint64_t &out_offset) {
    if (bytes == 0u || bytes > capacity_bytes) return false;
    const uint64_t align = (alignment == 0u) ? 1u : alignment;
    uint64_t aligned = (write_offset + align - 1u) & ~(align - 1u);
    if (aligned + bytes > capacity_bytes) {
        aligned = 0u;
        ++wrap_count;
    }
    if (aligned + bytes > capacity_bytes) return false;
    out_offset = aligned;
    write_offset = aligned + bytes;
    if (write_offset > peak_used) peak_used = write_offset;
    ++alloc_count;
    return true;
}

void StagingRing::reset_frame() {
    write_offset = 0u;
}

VulkanDeviceReport probe_vulkan_device(bool request_validation_check) {
    VulkanDeviceReport rep;

#if defined(_WIN32)
    HMODULE lib = LoadLibraryA("vulkan-1.dll");
    auto load_sym = [&](const char *name) -> void * {
        return lib ? reinterpret_cast<void *>(GetProcAddress(lib, name)) : nullptr;
    };
    auto close_lib = [&]() {
        if (lib) FreeLibrary(lib);
    };
#else
    void *lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!lib) lib = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    auto load_sym = [&](const char *name) -> void * {
        return lib ? dlsym(lib, name) : nullptr;
    };
    auto close_lib = [&]() {
        if (lib) dlclose(lib);
    };
#endif

    if (!lib) {
        rep.fallback_reason = FallbackReason::VulkanLibraryMissing;
        rep.recommended_tier = LightingTier::OriginalFallback;
        rep.status_message = "vulkan-1 runtime library not found; falling back to Original";
        return rep;
    }
    rep.library_loaded = true;

    auto p_gipa = reinterpret_cast<PFN_tk_vkGetInstanceProcAddr>(load_sym("vkGetInstanceProcAddr"));
    if (!p_gipa) {
        close_lib();
        rep.fallback_reason = FallbackReason::VulkanLibraryMissing;
        rep.recommended_tier = LightingTier::OriginalFallback;
        rep.status_message = "vkGetInstanceProcAddr symbol missing; falling back to Original";
        return rep;
    }

    auto p_enum_ver = reinterpret_cast<PFN_tk_vkEnumerateInstanceVersion>(
        p_gipa(nullptr, "vkEnumerateInstanceVersion"));
    if (p_enum_ver) {
        uint32_t ver = 0u;
        if (p_enum_ver(&ver) == kVkSuccess) rep.instance_api_version = ver;
    } else {
        rep.instance_api_version = (1u << 22u);
    }

    if (request_validation_check) {
        auto p_enum_layers = reinterpret_cast<PFN_tk_vkEnumerateInstanceLayerProperties>(
            p_gipa(nullptr, "vkEnumerateInstanceLayerProperties"));
        if (p_enum_layers) {
            uint32_t layer_count = 0u;
            if (p_enum_layers(&layer_count, nullptr) == kVkSuccess && layer_count > 0u) {
                std::vector<TkVkLayerProperties> layers(layer_count);
                if (p_enum_layers(&layer_count, layers.data()) == kVkSuccess) {
                    for (uint32_t i = 0u; i < layer_count; ++i) {
                        if (std::strcmp(layers[i].layerName, "VK_LAYER_KHRONOS_validation") == 0) {
                            rep.validation_layer_avail = true;
                            break;
                        }
                    }
                }
            }
        }
    }

    auto p_create_inst = reinterpret_cast<PFN_tk_vkCreateInstance>(p_gipa(nullptr, "vkCreateInstance"));
    if (!p_create_inst) {
        close_lib();
        rep.fallback_reason = FallbackReason::VulkanLibraryMissing;
        rep.recommended_tier = LightingTier::OriginalFallback;
        rep.status_message = "vkCreateInstance symbol missing; falling back to Original";
        return rep;
    }

    TkVkApplicationInfo app{};
    app.sType = kVkStructureTypeAppInfo;
    app.pApplicationName = "ThrillKillRemaster";
    app.applicationVersion = 1u;
    app.pEngineName = "tk_vk_scene";
    app.engineVersion = 1u;
    app.apiVersion = (rep.instance_api_version >= ((1u << 22u) | (2u << 12u)))
                         ? ((1u << 22u) | (2u << 12u))
                         : (1u << 22u);

    TkVkInstanceCreateInfo ci{};
    ci.sType = kVkStructureTypeInstCreateInfo;
    ci.pApplicationInfo = &app;

    TkVkInstance inst = nullptr;
    if (p_create_inst(&ci, nullptr, &inst) != kVkSuccess || !inst) {
        close_lib();
        rep.fallback_reason = FallbackReason::NoPhysicalDevice;
        rep.recommended_tier = LightingTier::OriginalFallback;
        rep.status_message = "vkCreateInstance failed; falling back to Original";
        return rep;
    }
    rep.instance_created = true;

    auto p_destroy_inst = reinterpret_cast<PFN_tk_vkDestroyInstance>(p_gipa(inst, "vkDestroyInstance"));
    auto p_enum_pd = reinterpret_cast<PFN_tk_vkEnumeratePhysicalDevices>(p_gipa(inst, "vkEnumeratePhysicalDevices"));
    auto p_get_props = reinterpret_cast<PFN_tk_vkGetPhysicalDeviceProperties>(p_gipa(inst, "vkGetPhysicalDeviceProperties"));
    auto p_get_feats = reinterpret_cast<PFN_tk_vkGetPhysicalDeviceFeatures>(p_gipa(inst, "vkGetPhysicalDeviceFeatures"));
    auto p_get_fmt = reinterpret_cast<PFN_tk_vkGetPhysicalDeviceFormatProperties>(p_gipa(inst, "vkGetPhysicalDeviceFormatProperties"));
    auto p_enum_ext = reinterpret_cast<PFN_tk_vkEnumerateDeviceExtensionProperties>(p_gipa(inst, "vkEnumerateDeviceExtensionProperties"));

    uint32_t pd_count = 0u;
    if (p_enum_pd && p_enum_pd(inst, &pd_count, nullptr) == kVkSuccess && pd_count > 0u) {
        std::vector<TkVkPhysicalDevice> pds(pd_count);
        if (p_enum_pd(inst, &pd_count, pds.data()) == kVkSuccess && pd_count > 0u) {
            /* Prefer discrete GPU (deviceType == 2), then integrated (1), else first. */
            TkVkPhysicalDevice chosen = pds[0];
            TkVkPhysicalDevicePropertiesPadded chosen_props{};
            int best_rank = -1;
            for (uint32_t i = 0u; i < pd_count; ++i) {
                TkVkPhysicalDevicePropertiesPadded props{};
                if (p_get_props) p_get_props(pds[i], &props);
                int rank = (props.deviceType == 2u) ? 3 : ((props.deviceType == 1u) ? 2 : 1);
                if (rank > best_rank) {
                    best_rank = rank;
                    chosen = pds[i];
                    chosen_props = props;
                }
            }

            rep.device_found = true;
            rep.device_api_version = chosen_props.apiVersion;
            rep.vendor_id = chosen_props.vendorID;
            rep.device_id = chosen_props.deviceID;
            chosen_props.deviceName[255] = '\0';
            rep.device_name = chosen_props.deviceName;

            if (p_get_feats) {
                TkVkPhysicalDeviceFeaturesPadded feats{};
                p_get_feats(chosen, &feats);
                rep.supports_dual_src   = (feats.features[7] != 0u);
                rep.supports_anisotropy = (feats.features[19] != 0u);
            }
            if (p_get_fmt) {
                TkVkFormatProperties fp{};
                p_get_fmt(chosen, kVkFormatD32Sfloat, &fp);
                rep.supports_d32_sfloat = (fp.optimalTilingFeatures & kVkFormatFeatDepthStencilBit) != 0u;
            }
            if (p_enum_ext) {
                uint32_t ext_count = 0u;
                if (p_enum_ext(chosen, nullptr, &ext_count, nullptr) == kVkSuccess && ext_count > 0u) {
                    std::vector<TkVkExtensionProperties> exts(ext_count);
                    if (p_enum_ext(chosen, nullptr, &ext_count, exts.data()) == kVkSuccess) {
                        for (uint32_t i = 0u; i < ext_count; ++i) {
                            const char *en = exts[i].extensionName;
                            if (std::strcmp(en, "VK_EXT_shader_stencil_export") == 0) rep.supports_stencil_exp = true;
                            else if (std::strcmp(en, "VK_KHR_ray_tracing_pipeline") == 0) rep.supports_rt_pipeline = true;
                            else if (std::strcmp(en, "VK_KHR_ray_query") == 0) rep.supports_ray_query = true;
                            else if (std::strcmp(en, "VK_KHR_acceleration_structure") == 0) rep.supports_accel_struct = true;
                            else if (std::strcmp(en, "VK_KHR_buffer_device_address") == 0) rep.supports_bda = true;
                        }
                    }
                }
            }
        }
    }

    if (p_destroy_inst) p_destroy_inst(inst, nullptr);
    close_lib();

    if (!rep.device_found) {
        rep.fallback_reason = FallbackReason::NoPhysicalDevice;
        rep.recommended_tier = LightingTier::OriginalFallback;
        rep.status_message = "No Vulkan physical device found; falling back to Original";
        return rep;
    }

    if (!rep.supports_d32_sfloat) {
        rep.fallback_reason = FallbackReason::MissingRequiredFeat;
        rep.recommended_tier = LightingTier::OriginalFallback;
        rep.status_message = "Vulkan device lacks D32_SFLOAT reversed-Z depth; falling back to Original";
        return rep;
    }

    if (rep.supports_accel_struct && rep.supports_rt_pipeline && rep.supports_bda) {
        rep.recommended_tier = LightingTier::PathTracing;
        rep.status_message = "Vulkan ready (Path Tracing & Hardware RT capable): " + rep.device_name;
    } else if (rep.supports_accel_struct && rep.supports_ray_query && rep.supports_bda) {
        rep.recommended_tier = LightingTier::HardwareRt;
        rep.status_message = "Vulkan ready (Hardware RT Ray Query capable): " + rep.device_name;
    } else {
        rep.recommended_tier = LightingTier::RasterOnly;
        rep.status_message = "Vulkan ready (Raster Remaster path; no HW RT): " + rep.device_name;
    }
    return rep;
}

/* =========================================================================
 * M3 Camera Projection (Unsnapped Reversed-Z + Aspect + Jitter)
 * ========================================================================= */

CameraParams CameraParams::from_fov_aspect(const Mat4d &view,
                                           double vfov_radians,
                                           uint32_t width,
                                           uint32_t height,
                                           double near_z_in,
                                           double far_z_in,
                                           double jitter_x,
                                           double jitter_y) {
    CameraParams c;
    c.view_matrix = view;
    const double w = static_cast<double>(std::max<uint32_t>(1u, width));
    const double h = static_cast<double>(std::max<uint32_t>(1u, height));
    const double f = (0.5 * h) / std::tan(0.5 * vfov_radians);
    c.focal_x = f;
    c.focal_y = f;
    c.center_x = 0.5 * w;
    c.center_y = 0.5 * h;
    c.vp_left = 0.0;
    c.vp_top = 0.0;
    c.vp_right = w;
    c.vp_bottom = h;
    c.near_z = near_z_in;
    c.far_z = far_z_in;
    c.jitter_px_x = jitter_x;
    c.jitter_px_y = jitter_y;
    return c;
}

void CameraParams::apply_aspect_expansion(double base_aspect, double target_aspect) {
    if (base_aspect <= 0.0 || target_aspect <= 0.0) return;
    const double base_w = vp_right - vp_left;
    const double scale = target_aspect / base_aspect;
    if (scale > 1.0) {
        /* Wider display (16:9, 21:9, 32:9): reveal more world horizontally while
         * preserving exact vertical framing and center (M4: tan(hFOV/2)=tan(vFOV/2)*aspect). */
        const double new_w = base_w * scale;
        const double mid_x = 0.5 * (vp_left + vp_right);
        vp_left  = mid_x - 0.5 * new_w;
        vp_right = mid_x + 0.5 * new_w;
    }
}

Mat4d CameraParams::build_projection(uint32_t target_w, uint32_t target_h, bool include_jitter) const {
    Mat4d p{};
    for (int i = 0; i < 16; ++i) p.m[i] = 0.0;

    const double vp_w = std::max(1e-9, vp_right - vp_left);
    const double vp_h = std::max(1e-9, vp_bottom - vp_top);

    const double sx = (2.0 * focal_x) / vp_w;
    const double sy = (2.0 * focal_y) / vp_h;
    double ox = (2.0 * (center_x - vp_left)) / vp_w - 1.0;
    double oy = (2.0 * (center_y - vp_top))  / vp_h - 1.0;

    if (include_jitter && target_w > 0u && target_h > 0u) {
        ox += (2.0 * jitter_px_x) / static_cast<double>(target_w);
        oy += (2.0 * jitter_px_y) / static_cast<double>(target_h);
    }

    const double nz = std::max(1e-6, near_z);
    double a = 0.0;
    double b = nz;
    if (far_z > nz && std::isfinite(far_z)) {
        a = -nz / (far_z - nz);
        b = (far_z * nz) / (far_z - nz);
    }

    /* Reversed-Z Vulkan projection acting on +X right, +Y down, +Z forward view space:
     *   clip.x = sx * vx + ox * vz
     *   clip.y = sy * vy + oy * vz
     *   clip.z = a  * vz + b        (1.0 at vz=near_z, 0.0 at vz=far_z)
     *   clip.w = vz */
    p.at(0, 0) = sx;
    p.at(0, 2) = ox;
    p.at(1, 1) = sy;
    p.at(1, 2) = oy;
    p.at(2, 2) = a;
    p.at(2, 3) = b;
    p.at(3, 2) = 1.0;
    return p;
}

Mat4d CameraParams::build_view_proj(uint32_t target_w, uint32_t target_h, bool include_jitter) const {
    return build_projection(target_w, target_h, include_jitter) * view_matrix;
}

double CameraParams::linearize_reversed_z(double z_ndc) const {
    const double nz = std::max(1e-6, near_z);
    if (far_z > nz && std::isfinite(far_z)) {
        const double a = -nz / (far_z - nz);
        const double b = (far_z * nz) / (far_z - nz);
        const double denom = z_ndc - a;
        if (denom <= 1e-12) return far_z;
        return b / denom;
    }
    if (z_ndc <= 1e-12) return std::numeric_limits<double>::infinity();
    return nz / z_ndc;
}

FixedPointValidation validate_fixed_point_matrix_endpoint(
    const Mat4d &continuous_pose,
    const int16_t ps1_rot_q12[9],
    const int32_t ps1_trans[3],
    double rot_tolerance,
    double trans_tolerance) {
    FixedPointValidation res;
    if (!ps1_rot_q12 || !ps1_trans) return res;

    double max_r = 0.0;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            const double q_val = static_cast<double>(ps1_rot_q12[r * 3 + c]) / 4096.0;
            const double diff = std::fabs(continuous_pose.at(r, c) - q_val);
            if (diff > max_r) max_r = diff;
        }
    }
    double max_t = 0.0;
    for (int r = 0; r < 3; ++r) {
        const double diff = std::fabs(continuous_pose.at(r, 3) - static_cast<double>(ps1_trans[r]));
        if (diff > max_t) max_t = diff;
    }
    res.max_rot_error = max_r;
    res.max_trans_error = max_t;
    res.valid = (max_r <= rot_tolerance) && (max_t <= trans_tolerance);
    return res;
}

/* =========================================================================
 * M3 Legacy PGXP W-Provenance Validation Gate
 * ========================================================================= */

PgxpValidationStats validate_pgxp_groups(const std::vector<PgxpTriangleInput> &tris,
                                         std::vector<bool> &out_use_pgxp,
                                         double min_valid_w) {
    PgxpValidationStats stats;
    out_use_pgxp.assign(tris.size(), false);

    std::unordered_map<uint32_t, bool> group_ok;
    std::unordered_map<uint32_t, bool> group_failed_recorded;

    for (const auto &t : tris) {
        if (group_ok.find(t.group_id) == group_ok.end()) {
            group_ok[t.group_id] = true;
        }
        if (t.is_reconstructed) {
            /* M3: Never apply PGXP on top of reconstructed geometry! */
            ++stats.rejected_on_reconstructed;
            continue;
        }

        bool tri_valid = true;
        bool missing_xy = false;
        bool missing_w = false;
        bool inferred_forbidden = false;

        for (int c = 0; c < 3; ++c) {
            const PgxpCorner &corner = t.corners[c];
            if (corner.source == PgxpProvenanceSource::InferredFromOtz ||
                corner.source == PgxpProvenanceSource::InferredFromXy) {
                inferred_forbidden = true;
                tri_valid = false;
            }
            if (!corner.has_valid_xy || !corner.packed_match || !corner.generation_match ||
                !std::isfinite(corner.screen_x) || !std::isfinite(corner.screen_y)) {
                missing_xy = true;
                tri_valid = false;
            }
            if (!corner.has_valid_w || !std::isfinite(corner.w) || corner.w <= min_valid_w ||
                corner.source != PgxpProvenanceSource::GteNclipValid) {
                missing_w = true;
                tri_valid = false;
            }
        }

        if (inferred_forbidden) ++stats.rejected_inferred_otz_xy;
        if (missing_xy)         ++stats.missing_source_xy;
        if (missing_w)          ++stats.missing_depth_w;

        if (!tri_valid) {
            group_ok[t.group_id] = false;
        }
    }

    for (size_t i = 0u; i < tris.size(); ++i) {
        const auto &t = tris[i];
        if (t.is_reconstructed) {
            out_use_pgxp[i] = false;
            continue;
        }
        if (group_ok[t.group_id]) {
            out_use_pgxp[i] = true;
            ++stats.accepted_tris;
        } else {
            out_use_pgxp[i] = false;
            if (!group_failed_recorded[t.group_id]) {
                group_failed_recorded[t.group_id] = true;
                ++stats.group_fallbacks;
            }
        }
    }
    return stats;
}

/* =========================================================================
 * M3 Palette-Aware VRAM Decode, UV Unwrap, Padded Gutter & Coverage Mips
 * ========================================================================= */

void unwrap_face_uvs(Vec2d uvs[3], bool wrap_u, bool wrap_v) {
    /* If a triangle straddles the 255->0 page seam on a wrapped axis, its raw
     * UVs span > 128 texels (e.g., 250, 254, 2). Shift low coordinates by +256
     * so linear/perspective interpolation moves continuously across 254->258,
     * and per-texel modulo 256 wraps cleanly after interpolation. */
    if (wrap_u) {
        const double u_min = std::min({uvs[0].x, uvs[1].x, uvs[2].x});
        const double u_max = std::max({uvs[0].x, uvs[1].x, uvs[2].x});
        if ((u_max - u_min) > 128.0) {
            for (int i = 0; i < 3; ++i) {
                if (uvs[i].x < 128.0) uvs[i].x += 256.0;
            }
        }
    }
    if (wrap_v) {
        const double v_min = std::min({uvs[0].y, uvs[1].y, uvs[2].y});
        const double v_max = std::max({uvs[0].y, uvs[1].y, uvs[2].y});
        if ((v_max - v_min) > 128.0) {
            for (int i = 0; i < 3; ++i) {
                if (uvs[i].y < 128.0) uvs[i].y += 256.0;
            }
        }
    }
}

DecodedTexel decode_ps1_vram_texel(const uint16_t *vram,
                                   const SceneMaterial &mat,
                                   int32_t u,
                                   int32_t v) {
    if (!vram) return DecodedTexel{};
    auto vram_at = [vram](int32_t x, int32_t y) -> uint16_t {
        const uint32_t vx = static_cast<uint32_t>(x & 1023);
        const uint32_t vy = static_cast<uint32_t>(y & 511);
        return vram[vy * kVramWidth + vx];
    };

    if ((mat.tex_window.mask_x | mat.tex_window.mask_y) != 0) {
        u &= 255;
        v &= 255;
        u = (u & ~(mat.tex_window.mask_x * 8)) | ((mat.tex_window.off_x & mat.tex_window.mask_x) * 8);
        v = (v & ~(mat.tex_window.mask_y * 8)) | ((mat.tex_window.off_y & mat.tex_window.mask_y) * 8);
    } else {
        /* Clamp in the base page BEFORE modulo-256 wrap so negative / >255 UVs
         * (e.g. -1 at u0==0 or 256 at u1==255) clamp to the near edge instead of
         * wrapping across the 255<->0 boundary to the opposite edge! */
        if ((mat.flags & kMatFlagWrapU) == 0u) {
            u = clamp_i32(u, mat.uv_limits[0], mat.uv_limits[2]);
        }
        if ((mat.flags & kMatFlagWrapV) == 0u) {
            v = clamp_i32(v, mat.uv_limits[1], mat.uv_limits[3]);
        }
        u &= 255;
        v &= 255;
    }

    uint16_t raw = 0u;
    if (mat.depth == TexDepth::Clut4Bit) {
        const uint16_t word = vram_at(mat.tpage_x + (u >> 2), mat.tpage_y + v);
        const int32_t idx = (word >> ((u & 3) * 4)) & 0xF;
        raw = vram_at(mat.clut_x + idx, mat.clut_y);
    } else if (mat.depth == TexDepth::Clut8Bit) {
        const uint16_t word = vram_at(mat.tpage_x + (u >> 1), mat.tpage_y + v);
        const int32_t idx = (word >> ((u & 1) * 8)) & 0xFF;
        raw = vram_at(mat.clut_x + idx, mat.clut_y);
    } else if (mat.depth == TexDepth::Direct15Bit) {
        raw = vram_at(mat.tpage_x + u, mat.tpage_y + v);
    }
    return unpack_abgr1555_word(raw);
}

const DecodedTexel &TextureIslandMip::at_full(int32_t fx, int32_t fy) const {
    const int32_t cx = clamp_i32(fx, 0, static_cast<int32_t>(full_w) - 1);
    const int32_t cy = clamp_i32(fy, 0, static_cast<int32_t>(full_h) - 1);
    return pixels[static_cast<size_t>(cy) * full_w + static_cast<size_t>(cx)];
}

float TextureIslandMip::opaque_coverage(float alpha_ref) const {
    if (width == 0u || height == 0u) return 0.0f;
    uint32_t covered = 0u;
    for (uint32_t y = 0u; y < height; ++y) {
        for (uint32_t x = 0u; x < width; ++x) {
            const DecodedTexel &t = at_full(static_cast<int32_t>(x + gutter),
                                            static_cast<int32_t>(y + gutter));
            if (t.a >= alpha_ref) ++covered;
        }
    }
    return static_cast<float>(covered) / static_cast<float>(width * height);
}

float TextureIslandMip::bilinear_coverage(float alpha_ref, bool wrap_u, bool wrap_v) const {
    if (width == 0u || height == 0u) return 0.0f;
    constexpr int kSub = 4;
    uint32_t covered = 0u;
    const uint32_t total = width * height * static_cast<uint32_t>(kSub * kSub);
    const double dw = static_cast<double>(width);
    const double dh = static_cast<double>(height);
    for (uint32_t y = 0u; y < height; ++y) {
        for (uint32_t x = 0u; x < width; ++x) {
            for (int sy = 0; sy < kSub; ++sy) {
                double ly = static_cast<double>(y) + (static_cast<double>(sy) + 0.5) / static_cast<double>(kSub);
                if (wrap_v) {
                    ly = std::fmod(ly, dh);
                    if (ly < 0.0) ly += dh;
                } else {
                    ly = std::clamp(ly, 0.5, std::max(0.5, dh - 0.5));
                }
                const double fy = ly + static_cast<double>(gutter) - 0.5;
                const int32_t y0 = static_cast<int32_t>(std::floor(fy));
                const float ty = static_cast<float>(fy - static_cast<double>(y0));
                for (int sx = 0; sx < kSub; ++sx) {
                    double lx = static_cast<double>(x) + (static_cast<double>(sx) + 0.5) / static_cast<double>(kSub);
                    if (wrap_u) {
                        lx = std::fmod(lx, dw);
                        if (lx < 0.0) lx += dw;
                    } else {
                        lx = std::clamp(lx, 0.5, std::max(0.5, dw - 0.5));
                    }
                    const double fx = lx + static_cast<double>(gutter) - 0.5;
                    const int32_t x0 = static_cast<int32_t>(std::floor(fx));
                    const float tx = static_cast<float>(fx - static_cast<double>(x0));

                    const float a00 = at_full(x0,     y0).a;
                    const float a10 = at_full(x0 + 1, y0).a;
                    const float a01 = at_full(x0,     y0 + 1).a;
                    const float a11 = at_full(x0 + 1, y0 + 1).a;
                    const float a = a00 * (1.0f - tx) * (1.0f - ty) +
                                    a10 * tx * (1.0f - ty) +
                                    a01 * (1.0f - tx) * ty +
                                    a11 * tx * ty;
                    if (a >= alpha_ref) ++covered;
                }
            }
        }
    }
    return static_cast<float>(covered) / static_cast<float>(total);
}

namespace {

/* Dilate RGB into interior transparent texels (preserving a == 0.0) so linear
 * filtering at cutout edges never develops dark/magenta alpha halos. */
void dilate_interior_transparent_rgb(TextureIslandMip &mip, uint32_t passes) {
    std::vector<DecodedTexel> cur = mip.pixels;
    std::vector<uint8_t> has_rgb(mip.pixels.size(), 0u);
    for (uint32_t y = 0u; y < mip.height; ++y) {
        for (uint32_t x = 0u; x < mip.width; ++x) {
            const size_t idx = static_cast<size_t>(y + mip.gutter) * mip.full_w + (x + mip.gutter);
            if (cur[idx].a > 0.0f) has_rgb[idx] = 1u;
        }
    }
    for (uint32_t p = 0u; p < passes; ++p) {
        std::vector<DecodedTexel> next = cur;
        std::vector<uint8_t> next_has = has_rgb;
        bool changed = false;
        for (uint32_t y = 0u; y < mip.height; ++y) {
            for (uint32_t x = 0u; x < mip.width; ++x) {
                const int32_t fx = static_cast<int32_t>(x + mip.gutter);
                const int32_t fy = static_cast<int32_t>(y + mip.gutter);
                const size_t idx = static_cast<size_t>(fy) * mip.full_w + static_cast<size_t>(fx);
                if (has_rgb[idx]) continue;

                float r_sum = 0.0f, g_sum = 0.0f, b_sum = 0.0f;
                int count = 0;
                for (int dy = -1; dy <= 1; ++dy) {
                    const int32_t ny = static_cast<int32_t>(y) + dy;
                    if (ny < 0 || ny >= static_cast<int32_t>(mip.height)) continue;
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (dx == 0 && dy == 0) continue;
                        const int32_t nx = static_cast<int32_t>(x) + dx;
                        if (nx < 0 || nx >= static_cast<int32_t>(mip.width)) continue;
                        const size_t nidx = static_cast<size_t>(ny + static_cast<int32_t>(mip.gutter)) * mip.full_w +
                                            static_cast<size_t>(nx + static_cast<int32_t>(mip.gutter));
                        if (has_rgb[nidx]) {
                            r_sum += cur[nidx].r;
                            g_sum += cur[nidx].g;
                            b_sum += cur[nidx].b;
                            ++count;
                        }
                    }
                }
                if (count > 0) {
                    next[idx].r = r_sum / static_cast<float>(count);
                    next[idx].g = g_sum / static_cast<float>(count);
                    next[idx].b = b_sum / static_cast<float>(count);
                    next[idx].a = 0.0f; /* Preserve cutout transparency strictly! */
                    next_has[idx] = 1u;
                    changed = true;
                }
            }
        }
        cur.swap(next);
        has_rgb.swap(next_has);
        if (!changed) break;
    }
    mip.pixels.swap(cur);
}

/* Fill padded exterior gutter strictly from THIS island's edges (clamp or wrap).
 * Guarantees ZERO colour bleed from neighbouring atlas islands! */
void fill_exterior_gutter(TextureIslandMip &mip, bool wrap_u, bool wrap_v) {
    const int32_t g = static_cast<int32_t>(mip.gutter);
    const int32_t w = static_cast<int32_t>(mip.width);
    const int32_t h = static_cast<int32_t>(mip.height);
    for (int32_t fy = 0; fy < static_cast<int32_t>(mip.full_h); ++fy) {
        const int32_t ly = fy - g;
        const int32_t sy = wrap_v ? floor_mod(ly, h) : clamp_i32(ly, 0, h - 1);
        for (int32_t fx = 0; fx < static_cast<int32_t>(mip.full_w); ++fx) {
            const int32_t lx = fx - g;
            if (lx >= 0 && lx < w && ly >= 0 && ly < h) continue;
            const int32_t sx = wrap_u ? floor_mod(lx, w) : clamp_i32(lx, 0, w - 1);
            mip.pixels[static_cast<size_t>(fy) * mip.full_w + static_cast<size_t>(fx)] =
                mip.pixels[static_cast<size_t>(sy + g) * mip.full_w + static_cast<size_t>(sx + g)];
        }
    }
}

} /* anonymous namespace */

void TextureIsland::build_from_vram(const uint16_t *vram,
                                    const SceneMaterial &mat,
                                    uint32_t gutter_px,
                                    uint32_t max_mip_levels) {
    mips.clear();
    u_min = mat.uv_limits[0];
    v_min = mat.uv_limits[1];
    u_max = mat.uv_limits[2];
    v_max = mat.uv_limits[3];
    gutter = std::max<uint32_t>(1u, gutter_px);
    wrap_u = (mat.flags & kMatFlagWrapU) != 0u;
    wrap_v = (mat.flags & kMatFlagWrapV) != 0u;

    const uint32_t w0 = static_cast<uint32_t>(std::max<int32_t>(1, u_max - u_min + 1));
    const uint32_t h0 = static_cast<uint32_t>(std::max<int32_t>(1, v_max - v_min + 1));

    TextureIslandMip base;
    base.width  = w0;
    base.height = h0;
    base.gutter = gutter;
    base.full_w = w0 + 2u * gutter;
    base.full_h = h0 + 2u * gutter;
    base.pixels.resize(static_cast<size_t>(base.full_w) * base.full_h);

    for (uint32_t y = 0u; y < h0; ++y) {
        for (uint32_t x = 0u; x < w0; ++x) {
            const DecodedTexel t = decode_ps1_vram_texel(vram, mat,
                                                         u_min + static_cast<int32_t>(x),
                                                         v_min + static_cast<int32_t>(y));
            base.pixels[static_cast<size_t>(y + gutter) * base.full_w + (x + gutter)] = t;
        }
    }

    dilate_interior_transparent_rgb(base, std::max(4u, gutter));
    fill_exterior_gutter(base, wrap_u, wrap_v);

    const float target_cov = base.opaque_coverage(mat.cutout_ref);
    const bool has_cutouts = (target_cov > 0.0f && target_cov < 1.0f);
    mips.push_back(std::move(base));

    /* Generate isolated coverage-preserving mip chain strictly inside this island. */
    for (uint32_t level = 1u; level < max_mip_levels; ++level) {
        const TextureIslandMip &prev = mips.back();
        if (prev.width <= 1u && prev.height <= 1u) break;

        TextureIslandMip cur;
        cur.width  = std::max<uint32_t>(1u, prev.width / 2u);
        cur.height = std::max<uint32_t>(1u, prev.height / 2u);
        cur.gutter = gutter;
        cur.full_w = cur.width + 2u * gutter;
        cur.full_h = cur.height + 2u * gutter;
        cur.pixels.resize(static_cast<size_t>(cur.full_w) * cur.full_h);

        for (uint32_t y = 0u; y < cur.height; ++y) {
            for (uint32_t x = 0u; x < cur.width; ++x) {
                float r_acc = 0.0f, g_acc = 0.0f, b_acc = 0.0f;
                float a_acc = 0.0f, w_rgb = 0.0f, stp_acc = 0.0f;
                float r_all = 0.0f, g_all = 0.0f, b_all = 0.0f;
                int taps = 0;
                for (uint32_t dy = 0u; dy < 2u; ++dy) {
                    const uint32_t py = std::min(prev.height - 1u, y * 2u + dy);
                    for (uint32_t dx = 0u; dx < 2u; ++dx) {
                        const uint32_t px = std::min(prev.width - 1u, x * 2u + dx);
                        const DecodedTexel &s = prev.at_full(
                            static_cast<int32_t>(px + prev.gutter),
                            static_cast<int32_t>(py + prev.gutter));
                        r_all += s.r;
                        g_all += s.g;
                        b_all += s.b;
                        a_acc += s.a;
                        if (s.a > 0.0f) {
                            r_acc += s.r * s.a;
                            g_acc += s.g * s.a;
                            b_acc += s.b * s.a;
                            stp_acc += static_cast<float>(s.stp) * s.a;
                            w_rgb += s.a;
                        }
                        ++taps;
                    }
                }
                DecodedTexel dst;
                if (w_rgb > 0.0f) {
                    dst.r = r_acc / w_rgb;
                    dst.g = g_acc / w_rgb;
                    dst.b = b_acc / w_rgb;
                    dst.stp = ((stp_acc / w_rgb) >= 0.5f) ? 1u : 0u;
                } else if (taps > 0) {
                    dst.r = r_all / static_cast<float>(taps);
                    dst.g = g_all / static_cast<float>(taps);
                    dst.b = b_all / static_cast<float>(taps);
                }
                dst.a = (taps > 0) ? (a_acc / static_cast<float>(taps)) : 0.0f;
                cur.pixels[static_cast<size_t>(y + gutter) * cur.full_w + (x + gutter)] = dst;
            }
        }

        /* Coverage-preserving alpha scaling (Castano 2010): binary-search alpha scale
         * over bilinear sub-texel alpha-test coverage so mip cutout coverage matches
         * mip 0 (prevents vanishing thin chain links/grates under trilinear filtering). */
        fill_exterior_gutter(cur, wrap_u, wrap_v);
        if (has_cutouts) {
            std::vector<float> orig_alpha(cur.pixels.size());
            for (size_t i = 0u; i < cur.pixels.size(); ++i) orig_alpha[i] = cur.pixels[i].a;

            float lo = 0.25f;
            float hi = 4.0f;
            float best_scale = 1.0f;
            float best_err = 1e9f;
            for (int iter = 0; iter < 14; ++iter) {
                const float mid = 0.5f * (lo + hi);
                for (size_t i = 0u; i < cur.pixels.size(); ++i) {
                    cur.pixels[i].a = clamp01f(orig_alpha[i] * mid);
                }
                const float cov = cur.bilinear_coverage(mat.cutout_ref, wrap_u, wrap_v);
                const float err = std::fabs(cov - target_cov);
                if (err < best_err) {
                    best_err = err;
                    best_scale = mid;
                }
                if (cov < target_cov) lo = mid;
                else hi = mid;
            }
            for (size_t i = 0u; i < cur.pixels.size(); ++i) {
                cur.pixels[i].a = clamp01f(orig_alpha[i] * best_scale);
            }
        }

        dilate_interior_transparent_rgb(cur, std::max(2u, gutter));
        fill_exterior_gutter(cur, wrap_u, wrap_v);
        mips.push_back(std::move(cur));
    }
}

namespace {

DecodedTexel sample_island_mip_bilinear(const TextureIslandMip &mip,
                                        double lx,
                                        double ly,
                                        bool wrap_u,
                                        bool wrap_v) {
    const double w = static_cast<double>(mip.width);
    const double h = static_cast<double>(mip.height);
    if (wrap_u) {
        lx = std::fmod(lx, w);
        if (lx < 0.0) lx += w;
    } else {
        lx = std::clamp(lx, 0.5, std::max(0.5, w - 0.5));
    }
    if (wrap_v) {
        ly = std::fmod(ly, h);
        if (ly < 0.0) ly += h;
    } else {
        ly = std::clamp(ly, 0.5, std::max(0.5, h - 0.5));
    }

    /* Half-texel centered bilinear coordinates inside padded guttered mip. */
    const double fx_full = lx + static_cast<double>(mip.gutter) - 0.5;
    const double fy_full = ly + static_cast<double>(mip.gutter) - 0.5;
    const int32_t x0 = static_cast<int32_t>(std::floor(fx_full));
    const int32_t y0 = static_cast<int32_t>(std::floor(fy_full));
    const float tx = static_cast<float>(fx_full - static_cast<double>(x0));
    const float ty = static_cast<float>(fy_full - static_cast<double>(y0));

    const DecodedTexel &c00 = mip.at_full(x0,     y0);
    const DecodedTexel &c10 = mip.at_full(x0 + 1, y0);
    const DecodedTexel &c01 = mip.at_full(x0,     y0 + 1);
    const DecodedTexel &c11 = mip.at_full(x0 + 1, y0 + 1);

    const float w00 = (1.0f - tx) * (1.0f - ty);
    const float w10 = tx * (1.0f - ty);
    const float w01 = (1.0f - tx) * ty;
    const float w11 = tx * ty;

    DecodedTexel out;
    out.r = c00.r * w00 + c10.r * w10 + c01.r * w01 + c11.r * w11;
    out.g = c00.g * w00 + c10.g * w10 + c01.g * w01 + c11.g * w11;
    out.b = c00.b * w00 + c10.b * w10 + c01.b * w01 + c11.b * w11;
    out.a = c00.a * w00 + c10.a * w10 + c01.a * w01 + c11.a * w11;
    const float stpf = c00.stp * w00 + c10.stp * w10 + c01.stp * w01 + c11.stp * w11;
    out.stp = (stpf >= 0.5f) ? 1u : 0u;
    return out;
}

} /* anonymous namespace */

DecodedTexel TextureIsland::sample(double u_texel,
                                   double v_texel,
                                   TexFilterMode filter,
                                   Vec2d duv_dx,
                                   Vec2d duv_dy) const {
    if (mips.empty()) return DecodedTexel{};
    const double w0 = static_cast<double>(mips[0].width);
    const double h0 = static_cast<double>(mips[0].height);

    double lx = u_texel - static_cast<double>(u_min);
    double ly = v_texel - static_cast<double>(v_min);

    if (filter == TexFilterMode::Nearest) {
        int32_t ix = static_cast<int32_t>(std::floor(lx));
        int32_t iy = static_cast<int32_t>(std::floor(ly));
        ix = wrap_u ? floor_mod(ix, static_cast<int32_t>(mips[0].width))
                    : clamp_i32(ix, 0, static_cast<int32_t>(mips[0].width) - 1);
        iy = wrap_v ? floor_mod(iy, static_cast<int32_t>(mips[0].height))
                    : clamp_i32(iy, 0, static_cast<int32_t>(mips[0].height) - 1);
        return mips[0].at_full(ix + static_cast<int32_t>(mips[0].gutter),
                               iy + static_cast<int32_t>(mips[0].gutter));
    }

    if (filter == TexFilterMode::Bilinear || mips.size() == 1u) {
        return sample_island_mip_bilinear(mips[0], lx, ly, wrap_u, wrap_v);
    }

    /* Trilinear + anisotropic footprint from screen-space derivatives. */
    const double len_x = std::sqrt(duv_dx.x * duv_dx.x + duv_dx.y * duv_dx.y);
    const double len_y = std::sqrt(duv_dy.x * duv_dy.x + duv_dy.y * duv_dy.y);
    const double major = std::max(len_x, len_y);
    const double minor = std::max(1e-6, std::min(len_x, len_y));
    const int aniso_taps = clamp_i32(static_cast<int32_t>(std::ceil(major / minor)), 1, 8);
    const Vec2d major_vec = (len_x >= len_y) ? duv_dx : duv_dy;

    const double lod_raw = std::log2(std::max(1.0, major / static_cast<double>(aniso_taps)));
    const double max_lod = static_cast<double>(mips.size() - 1u);
    const double lod = std::clamp(lod_raw, 0.0, max_lod);
    const uint32_t m0 = static_cast<uint32_t>(std::floor(lod));
    const uint32_t m1 = std::min<uint32_t>(static_cast<uint32_t>(mips.size() - 1u), m0 + 1u);
    const float frac = static_cast<float>(lod - static_cast<double>(m0));

    float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f, stpf = 0.0f;
    for (int t = 0; t < aniso_taps; ++t) {
        const double offset = (aniso_taps == 1)
            ? 0.0
            : ((static_cast<double>(t) + 0.5) / static_cast<double>(aniso_taps) - 0.5);
        const double tx_l = lx + major_vec.x * offset;
        const double ty_l = ly + major_vec.y * offset;

        const double scale0_x = static_cast<double>(mips[m0].width) / w0;
        const double scale0_y = static_cast<double>(mips[m0].height) / h0;
        const DecodedTexel s0 = sample_island_mip_bilinear(
            mips[m0], tx_l * scale0_x, ty_l * scale0_y, wrap_u, wrap_v);

        DecodedTexel blended = s0;
        if (m1 != m0 && frac > 0.0f) {
            const double scale1_x = static_cast<double>(mips[m1].width) / w0;
            const double scale1_y = static_cast<double>(mips[m1].height) / h0;
            const DecodedTexel s1 = sample_island_mip_bilinear(
                mips[m1], tx_l * scale1_x, ty_l * scale1_y, wrap_u, wrap_v);
            blended.r = s0.r * (1.0f - frac) + s1.r * frac;
            blended.g = s0.g * (1.0f - frac) + s1.g * frac;
            blended.b = s0.b * (1.0f - frac) + s1.b * frac;
            blended.a = s0.a * (1.0f - frac) + s1.a * frac;
            blended.stp = ((s0.stp * (1.0f - frac) + s1.stp * frac) >= 0.5f) ? 1u : 0u;
        }
        r += blended.r;
        g += blended.g;
        b += blended.b;
        a += blended.a;
        stpf += static_cast<float>(blended.stp);
    }

    const float inv_n = 1.0f / static_cast<float>(aniso_taps);
    DecodedTexel out;
    out.r = r * inv_n;
    out.g = g * inv_n;
    out.b = b * inv_n;
    out.a = a * inv_n;
    out.stp = (stpf * inv_n >= 0.5f) ? 1u : 0u;
    return out;
}

/* =========================================================================
 * TkVkSceneRenderer Implementation
 * ========================================================================= */

TkVkSceneRenderer::TkVkSceneRenderer() {
    dims_.recompute();
}

VulkanDeviceReport TkVkSceneRenderer::initialize(bool probe_host_vulkan) {
    fallback_reason_ = FallbackReason::None;
    fallback_detail_.clear();
    if (probe_host_vulkan) {
        device_report_ = probe_vulkan_device(true);
        if (device_report_.fallback_reason != FallbackReason::None) {
            apply_fallback(device_report_.fallback_reason, device_report_.status_message);
        } else {
            effective_tier_ = device_report_.recommended_tier;
            effective_mode_ = requested_mode_;
        }
    } else {
        device_report_ = VulkanDeviceReport{};
        device_report_.supports_d32_sfloat = true;
        device_report_.recommended_tier = LightingTier::RasterOnly;
        device_report_.status_message = "Headless software reference mode active";
        effective_tier_ = LightingTier::RasterOnly;
        effective_mode_ = requested_mode_;
    }
    return device_report_;
}

void TkVkSceneRenderer::apply_fallback(FallbackReason reason, const std::string &detail) {
    fallback_reason_ = reason;
    fallback_detail_ = detail;
    effective_mode_  = PresentationMode::Original;
    effective_tier_  = LightingTier::OriginalFallback;
    invalidate_history();
}

void TkVkSceneRenderer::report_device_lost(const std::string &detail) {
    vram_pool_.invalidate_all();
    ++resource_generation_;
    apply_fallback(FallbackReason::DeviceLost,
                   detail.empty() ? "VK_ERROR_DEVICE_LOST; recovered to Original" : detail);
}

void TkVkSceneRenderer::report_validation_failure(const std::string &detail) {
    apply_fallback(FallbackReason::ValidationFailure,
                   detail.empty() ? "Vulkan validation error; recovered to Original" : detail);
}

void TkVkSceneRenderer::attempt_recovery(bool probe_host_vulkan) {
    ++resource_generation_;
    invalidate_history();
    initialize(probe_host_vulkan);
}

void TkVkSceneRenderer::set_presentation_mode(PresentationMode mode) {
    if (requested_mode_ != mode) {
        invalidate_history();
    }
    requested_mode_ = mode;
    if (fallback_reason_ == FallbackReason::None) {
        effective_mode_ = mode;
    } else {
        effective_mode_ = PresentationMode::Original;
    }
}

void TkVkSceneRenderer::set_effective_lighting_tier(LightingTier tier) {
    if (fallback_reason_ != FallbackReason::None) {
        effective_tier_ = LightingTier::OriginalFallback;
        return;
    }
    if (effective_tier_ != tier) {
        invalidate_history();
        effective_tier_ = tier;
    }
}

void TkVkSceneRenderer::configure_dimensions(uint32_t drawable_w,
                                             uint32_t drawable_h,
                                             float world_scale_percent,
                                             float gi_scale_percent,
                                             bool dynamic_scaling) {
    const bool changed = (dims_.drawable_width != drawable_w) ||
                         (dims_.drawable_height != drawable_h) ||
                         (std::fabs(dims_.world_scale_percent - world_scale_percent) > 1e-4f) ||
                         (std::fabs(dims_.gi_scale_percent - gi_scale_percent) > 1e-4f) ||
                         (dims_.dynamic_scaling != dynamic_scaling);
    dims_.drawable_width      = drawable_w;
    dims_.drawable_height     = drawable_h;
    dims_.world_scale_percent = world_scale_percent;
    dims_.gi_scale_percent    = gi_scale_percent;
    dims_.dynamic_scaling     = dynamic_scaling;
    dims_.recompute();

    if (changed) {
        ++resource_generation_;
        invalidate_history();
    }
}

void TkVkSceneRenderer::invalidate_history() {
    has_prev_disp_cam_ = false;
}

int32_t TkVkSceneRenderer::register_texture_island(const uint16_t *vram,
                                                   const SceneMaterial &mat,
                                                   uint32_t gutter_px,
                                                   uint32_t max_mips) {
    TextureIsland island;
    island.build_from_vram(vram, mat, gutter_px, max_mips);
    const int32_t id = static_cast<int32_t>(islands_.size());
    islands_.push_back(std::move(island));
    return id;
}

void TkVkSceneRenderer::clear_texture_islands() {
    islands_.clear();
}

const TextureIsland *TkVkSceneRenderer::get_texture_island(int32_t island_id) const {
    if (island_id < 0 || static_cast<size_t>(island_id) >= islands_.size()) return nullptr;
    return &islands_[static_cast<size_t>(island_id)];
}

uint32_t TkVkSceneRenderer::split_t_junctions(std::vector<SceneTriangle> &triangles,
                                              double collinear_eps) const {
    /* Collect all unique vertices grouped by (instance_id, limb_id) ONLY —
     * never welding or splitting across independent joints! */
    struct LimbBucketKey {
        uint64_t instance_id;
        uint32_t limb_id;
        bool operator<(const LimbBucketKey &o) const {
            if (instance_id != o.instance_id) return instance_id < o.instance_id;
            return limb_id < o.limb_id;
        }
    };

    std::map<LimbBucketKey, std::vector<SourceVertex>> limb_verts;
    std::unordered_map<VertexKey, bool, VertexKeyHash> seen;
    for (const auto &tri : triangles) {
        for (int i = 0; i < 3; ++i) {
            if (!seen[tri.v[i].key]) {
                seen[tri.v[i].key] = true;
                limb_verts[{tri.v[i].key.instance_id, tri.v[i].key.limb_id}].push_back(tri.v[i]);
            }
        }
    }

    uint32_t splits = 0u;
    std::vector<SceneTriangle> work = std::move(triangles);
    std::vector<SceneTriangle> result;
    result.reserve(work.size());

    for (size_t idx = 0u; idx < work.size(); ++idx) {
        const SceneTriangle tri = work[idx];
        const LimbBucketKey lk{tri.v[0].key.instance_id, tri.v[0].key.limb_id};
        /* Only split if all 3 corners belong to the same (instance, limb). */
        if (tri.v[1].key.instance_id != lk.instance_id || tri.v[1].key.limb_id != lk.limb_id ||
            tri.v[2].key.instance_id != lk.instance_id || tri.v[2].key.limb_id != lk.limb_id) {
            result.push_back(tri);
            continue;
        }

        const auto it = limb_verts.find(lk);
        if (it == limb_verts.end()) {
            result.push_back(tri);
            continue;
        }

        bool did_split = false;
        for (int e = 0; e < 3 && !did_split; ++e) {
            const int i0 = e;
            const int i1 = (e + 1) % 3;
            const int i2 = (e + 2) % 3;
            const SourceVertex &a = tri.v[i0];
            const SourceVertex &b = tri.v[i1];
            const Vec3d ab = vec3d_sub(b.local_pos, a.local_pos);
            const double ab_len2 = vec3d_dot(ab, ab);
            if (ab_len2 <= 1e-12) continue;

            for (const auto &cand : it->second) {
                if (cand.key == a.key || cand.key == b.key || cand.key == tri.v[i2].key) continue;
                const Vec3d ac = vec3d_sub(cand.local_pos, a.local_pos);
                const double t = vec3d_dot(ac, ab) / ab_len2;
                if (t <= 1e-5 || t >= 1.0 - 1e-5) continue;

                const Vec3d proj = vec3d_add(a.local_pos, vec3d_scale(ab, t));
                const double dist = vec3d_length(vec3d_sub(cand.local_pos, proj));
                if (dist <= collinear_eps) {
                    /* Interpolate face attributes at t while adopting cand.key + exact local_pos! */
                    SourceVertex mid = a;
                    mid.key = cand.key;
                    mid.local_pos = cand.local_pos;
                    mid.local_normal = vec3d_normalize(lerp_vec3d(a.local_normal, b.local_normal, t));
                    mid.uv = lerp_vec2d(a.uv, b.uv, t);
                    mid.color = lerp_vec4f(a.color, b.color, t);

                    SceneTriangle t1 = tri;
                    t1.v[i0] = a;
                    t1.v[i1] = mid;
                    t1.v[i2] = tri.v[i2];

                    SceneTriangle t2 = tri;
                    t2.v[i0] = mid;
                    t2.v[i1] = b;
                    t2.v[i2] = tri.v[i2];

                    work.push_back(t1);
                    work.push_back(t2);
                    ++splits;
                    did_split = true;
                    break;
                }
            }
        }
        if (!did_split) {
            result.push_back(tri);
        }
    }

    triangles = std::move(result);
    return splits;
}

std::vector<ClippedTriangle> TkVkSceneRenderer::reconstruct_geometry(
    const CameraParams &curr_cam,
    const CameraParams &prev_disp_cam,
    const std::unordered_map<uint64_t, SceneInstance> &instances,
    const std::vector<SceneTriangle> &input_triangles,
    const std::vector<SceneMaterial> &materials,
    FrameDiagnostics *out_diag) const {

    std::vector<ClippedTriangle> output;
    if (dims_.world_width == 0u || dims_.world_height == 0u) return output;
    output.reserve(input_triangles.size());

    const Mat4d vp_jit      = curr_cam.build_view_proj(dims_.world_width, dims_.world_height, true);
    const Mat4d vp_curr_unj = curr_cam.build_view_proj(dims_.world_width, dims_.world_height, false);
    const Mat4d vp_prev_unj = prev_disp_cam.build_view_proj(dims_.world_width, dims_.world_height, false);

    /* Shared vertex position cache keyed by (instance_id, limb_id, position_id):
     * every split UV/material corner with the same VertexKey gets BIT-IDENTICAL
     * world/view/clip coordinates, while distinct limbs NEVER weld. */
    std::unordered_map<VertexKey, CachedVertexTransform, VertexKeyHash> vtx_cache;
    vtx_cache.reserve(input_triangles.size() * 2u);

    /* Canonical edge-plane near-clip cache keyed by sorted (min_key, max_key):
     * guarantees adjacent clipped triangles receive BIT-IDENTICAL intersection points. */
    std::unordered_map<EdgeClipKey, CachedEdgeClip, EdgeClipKeyHash> edge_clip_cache;

    uint32_t vtx_hits = 0u;
    uint32_t clip_hits = 0u;

    auto find_material = [&](uint32_t mat_id) -> const SceneMaterial * {
        if (mat_id < materials.size() && materials[mat_id].material_id == mat_id) {
            return &materials[mat_id];
        }
        for (const auto &m : materials) {
            if (m.material_id == mat_id) return &m;
        }
        return nullptr;
    };

    const bool suppress_shadows = suppress_blob_static_shadows();

    for (const auto &src_tri : input_triangles) {
        const SceneMaterial *mat = find_material(src_tri.material_id);
        if (suppress_shadows && mat && ((mat->flags & kMatFlagBlobOrStaticShadow) != 0u)) {
            if (out_diag) {
                ++out_diag->suppressed_shadow_triangles;
            }
            continue;
        }

        const uint64_t inst_id = src_tri.v[0].key.instance_id;
        const auto inst_it = instances.find(inst_id);
        SceneInstance default_inst;
        const SceneInstance &inst = (inst_it != instances.end()) ? inst_it->second : default_inst;
        const Mat4d inst_normal_mat = inst.model_curr.normal_matrix();

        const bool wrap_u = mat && ((mat->flags & kMatFlagWrapU) != 0u);
        const bool wrap_v = mat && ((mat->flags & kMatFlagWrapV) != 0u);

        Vec2d face_uvs[3] = {src_tri.v[0].uv, src_tri.v[1].uv, src_tri.v[2].uv};
        unwrap_face_uvs(face_uvs, wrap_u, wrap_v);

        ClippedVertex poly[6];
        for (int i = 0; i < 3; ++i) {
            const SourceVertex &sv = src_tri.v[i];
            /* Per-vertex instance lookup allows multi-limb triangles if ever provided. */
            const auto vit = instances.find(sv.key.instance_id);
            const SceneInstance &v_inst = (vit != instances.end()) ? vit->second : inst;
            const Mat4d v_normal_mat = (&v_inst == &inst) ? inst_normal_mat
                                                          : v_inst.model_curr.normal_matrix();

            CachedVertexTransform xf{};
            const auto cit = vtx_cache.find(sv.key);
            if (cit != vtx_cache.end()) {
                xf = cit->second;
                ++vtx_hits;
            } else {
                xf.world_pos = v_inst.model_curr.mul_point(sv.local_pos);
                xf.view_pos  = curr_cam.view_matrix.mul_point(xf.world_pos);
                const Vec4d wh_curr{xf.world_pos.x, xf.world_pos.y, xf.world_pos.z, 1.0};
                const Vec3d wp_prev = v_inst.model_prev_disp.mul_point(sv.local_pos);
                const Vec4d wh_prev{wp_prev.x, wp_prev.y, wp_prev.z, 1.0};

                xf.clip_jit      = vp_jit.mul_vec4(wh_curr);
                xf.clip_curr_unj = vp_curr_unj.mul_vec4(wh_curr);
                xf.clip_prev_unj = vp_prev_unj.mul_vec4(wh_prev);
                vtx_cache.emplace(sv.key, xf);
            }

            ClippedVertex cv;
            cv.key = sv.key;
            cv.is_clip_generated = false;
            cv.world_pos = xf.world_pos;
            cv.view_pos = xf.view_pos;
            cv.shading_normal = vec3d_normalize(v_normal_mat.mul_dir(sv.local_normal));
            cv.clip_jit = xf.clip_jit;
            if (src_tri.depth_bias != 0.0f) {
                /* Positive reversed-Z clip bias shifts OT decal slightly toward near plane. */
                cv.clip_jit.z += static_cast<double>(src_tri.depth_bias) * cv.clip_jit.w;
            }
            cv.clip_curr_unj = xf.clip_curr_unj;
            cv.clip_prev_unj = xf.clip_prev_unj;
            cv.uv = face_uvs[i];
            cv.color = sv.color;
            poly[i] = cv;
        }

        /* Compute exact facet geometric normal in world space before clipping. */
        const Vec3d e1 = vec3d_sub(poly[1].world_pos, poly[0].world_pos);
        const Vec3d e2 = vec3d_sub(poly[2].world_pos, poly[0].world_pos);
        Vec3d geo_n = vec3d_cross(e1, e2);
        if (vec3d_length(geo_n) > 1e-12) {
            geo_n = vec3d_normalize(geo_n);
            if (vec3d_dot(geo_n, poly[0].shading_normal) < 0.0) {
                geo_n = vec3d_scale(geo_n, -1.0);
            }
        } else {
            geo_n = poly[0].shading_normal;
        }

        /* Homogeneous pre-division near-plane clipping:
         * Inside near plane iff d(v) = clip_curr_unj.w - clip_curr_unj.z >= 0.
         * (Exact equivalence to view_z >= near_z for all finite and infinite far planes.) */
        auto near_dist = [](const ClippedVertex &v) -> double {
            return v.clip_curr_unj.w - v.clip_curr_unj.z;
        };

        ClippedVertex clipped[6];
        int clipped_n = 0;

        for (int i = 0; i < 3; ++i) {
            const ClippedVertex &curr = poly[i];
            const ClippedVertex &next = poly[(i + 1) % 3];
            const double d_curr = near_dist(curr);
            const double d_next = near_dist(next);
            const bool in_curr = (d_curr >= 0.0);
            const bool in_next = (d_next >= 0.0);

            if (in_curr) {
                clipped[clipped_n++] = curr;
            }
            if (in_curr != in_next) {
                /* Canonicalize edge endpoint order so both faces sharing this edge
                 * compute and reuse the BIT-IDENTICAL near-plane intersection! */
                const bool forward = (curr.key < next.key);
                const EdgeClipKey ekey = forward ? EdgeClipKey{curr.key, next.key}
                                                 : EdgeClipKey{next.key, curr.key};
                CachedEdgeClip ec{};
                const auto ec_it = edge_clip_cache.find(ekey);
                if (ec_it != edge_clip_cache.end() && src_tri.depth_bias == 0.0f) {
                    ec = ec_it->second;
                    ++clip_hits;
                } else {
                    const ClippedVertex &v_lo = forward ? curr : next;
                    const ClippedVertex &v_hi = forward ? next : curr;
                    const double d_lo = near_dist(v_lo);
                    const double d_hi = near_dist(v_hi);
                    const double denom = d_lo - d_hi;
                    const double t_c = (std::fabs(denom) > 1e-15) ? clamp01d(d_lo / denom) : 0.5;
                    ec.t_canon       = t_c;
                    ec.world_pos     = lerp_vec3d(v_lo.world_pos, v_hi.world_pos, t_c);
                    ec.view_pos      = lerp_vec3d(v_lo.view_pos, v_hi.view_pos, t_c);
                    ec.clip_jit      = lerp_vec4d(v_lo.clip_jit, v_hi.clip_jit, t_c);
                    ec.clip_curr_unj = lerp_vec4d(v_lo.clip_curr_unj, v_hi.clip_curr_unj, t_c);
                    ec.clip_prev_unj = lerp_vec4d(v_lo.clip_prev_unj, v_hi.clip_prev_unj, t_c);
                    if (src_tri.depth_bias == 0.0f) {
                        edge_clip_cache.emplace(ekey, ec);
                    }
                }

                const double t_attr = forward ? ec.t_canon : (1.0 - ec.t_canon);
                ClippedVertex iv;
                iv.key = ekey.lo;
                iv.is_clip_generated = true;
                iv.world_pos = ec.world_pos;
                iv.view_pos = ec.view_pos;
                iv.clip_jit = ec.clip_jit;
                iv.clip_curr_unj = ec.clip_curr_unj;
                iv.clip_prev_unj = ec.clip_prev_unj;
                iv.shading_normal = vec3d_normalize(lerp_vec3d(curr.shading_normal, next.shading_normal, t_attr));
                iv.uv = lerp_vec2d(curr.uv, next.uv, t_attr);
                iv.color = lerp_vec4f(curr.color, next.color, t_attr);
                clipped[clipped_n++] = iv;
            }
        }

        if (clipped_n < 3) continue;

        /* Perform perspective divide strictly AFTER homogeneous clipping. */
        for (int i = 0; i < clipped_n; ++i) {
            finalize_screen_vertex(clipped[i], dims_.world_width, dims_.world_height);
        }

        /* Fan-triangulate clipped polygon (1 or 2 output triangles per input triangle). */
        for (int i = 1; i + 1 < clipped_n; ++i) {
            ClippedTriangle ct;
            ct.face_id        = src_tri.face_id;
            ct.material_id    = src_tri.material_id;
            ct.instance_id    = inst_id;
            ct.limb_id        = src_tri.v[0].key.limb_id;
            ct.stage          = src_tri.stage;
            ct.ot_group_id    = src_tri.ot_group_id;
            ct.ot_order       = src_tri.ot_order;
            ct.depth_bias     = src_tri.depth_bias;
            ct.force_affine   = src_tri.force_affine;
            ct.history_valid  = inst.history_valid;
            ct.reactive_flags = inst.reactive_flags;
            ct.geo_normal     = geo_n;
            ct.v[0] = clipped[0];
            ct.v[1] = clipped[i];
            ct.v[2] = clipped[i + 1];
            output.push_back(ct);
        }
    }

    if (out_diag) {
        out_diag->unique_vertices_cached = static_cast<uint32_t>(vtx_cache.size());
        out_diag->vertex_cache_hits      = vtx_hits;
        out_diag->edge_clip_cache_hits   = clip_hits;
        out_diag->input_triangles        = static_cast<uint32_t>(input_triangles.size());
        out_diag->clipped_triangles      = static_cast<uint32_t>(output.size());
    }
    return output;
}

void TkVkSceneRenderer::rasterize_triangle(const ClippedTriangle &tri,
                                           const SceneMaterial &mat,
                                           const uint16_t *vram_words,
                                           uint32_t w,
                                           uint32_t h) {
    ClippedVertex v0 = tri.v[0];
    ClippedVertex v1 = tri.v[1];
    ClippedVertex v2 = tri.v[2];

    double area = canonical_edge_fn(v0.screen_px, v1.screen_px, v2.screen_px.x, v2.screen_px.y);
    if (std::fabs(area) < 1e-12) return;
    if (area < 0.0) {
        std::swap(v1, v2);
        area = -area;
    }
    const double inv_area = 1.0 / area;

    const double min_xf = std::min({v0.screen_px.x, v1.screen_px.x, v2.screen_px.x});
    const double max_xf = std::max({v0.screen_px.x, v1.screen_px.x, v2.screen_px.x});
    const double min_yf = std::min({v0.screen_px.y, v1.screen_px.y, v2.screen_px.y});
    const double max_yf = std::max({v0.screen_px.y, v1.screen_px.y, v2.screen_px.y});

    const int32_t x0 = clamp_i32(static_cast<int32_t>(std::floor(min_xf)), 0, static_cast<int32_t>(w) - 1);
    const int32_t x1 = clamp_i32(static_cast<int32_t>(std::ceil(max_xf)),  0, static_cast<int32_t>(w) - 1);
    const int32_t y0 = clamp_i32(static_cast<int32_t>(std::floor(min_yf)), 0, static_cast<int32_t>(h) - 1);
    const int32_t y1 = clamp_i32(static_cast<int32_t>(std::ceil(max_yf)),  0, static_cast<int32_t>(h) - 1);

    const bool is_textured = ((mat.flags & kMatFlagTextured) != 0u) && (mat.depth != TexDepth::Untextured);
    const bool is_raw_tex  = (mat.flags & kMatFlagRawTexture) != 0u;
    const TextureIsland *island = (mat.island_id >= 0) ? get_texture_island(mat.island_id) : nullptr;

    /* Depth rules per M3 stage:
     *   - Background: no depth test, no depth write (far = 0)
     *   - OpaqueWorld / Cutouts: reversed-Z test (GREATER_OR_EQUAL), depth write ON
     *   - OtProtectedGroups: reversed-Z test (GREATER_OR_EQUAL), depth write ON (biased)
     *   - TransparentWorld: reversed-Z test (GREATER_OR_EQUAL), depth write OFF */
    const bool depth_test_en  = (tri.stage != CompositeStage::Background);
    const bool depth_write_en = (tri.stage == CompositeStage::OpaqueWorld ||
                                 tri.stage == CompositeStage::Cutouts ||
                                 tri.stage == CompositeStage::OtProtectedGroups);

    const Vec3f geo_n_f{
        static_cast<float>(tri.geo_normal.x),
        static_cast<float>(tri.geo_normal.y),
        static_cast<float>(tri.geo_normal.z)
    };
    const Vec2f oct_geo = oct_encode(geo_n_f);

    /* Helper to evaluate perspective-correct UV at arbitrary subpixel screen point (sx, sy)
     * for exact screen-space derivatives (duv/dx, duv/dy). */
    auto eval_uv_at = [&](double sx, double sy) -> Vec2d {
        const double l0 = canonical_edge_fn(v1.screen_px, v2.screen_px, sx, sy) * inv_area;
        const double l1 = canonical_edge_fn(v2.screen_px, v0.screen_px, sx, sy) * inv_area;
        const double l2 = 1.0 - l0 - l1;
        if (tri.force_affine) {
            return {l0 * v0.uv.x + l1 * v1.uv.x + l2 * v2.uv.x,
                    l0 * v0.uv.y + l1 * v1.uv.y + l2 * v2.uv.y};
        }
        const double w_den = l0 * v0.inv_w + l1 * v1.inv_w + l2 * v2.inv_w;
        const double inv_den = (std::fabs(w_den) > 1e-15) ? (1.0 / w_den) : 1.0;
        const double p0 = (l0 * v0.inv_w) * inv_den;
        const double p1 = (l1 * v1.inv_w) * inv_den;
        const double p2 = (l2 * v2.inv_w) * inv_den;
        return {p0 * v0.uv.x + p1 * v1.uv.x + p2 * v2.uv.x,
                p0 * v0.uv.y + p1 * v1.uv.y + p2 * v2.uv.y};
    };

    for (int32_t py = y0; py <= y1; ++py) {
        const double sy = static_cast<double>(py) + 0.5;
        for (int32_t px = x0; px <= x1; ++px) {
            const double sx = static_cast<double>(px) + 0.5;

            const double e0 = canonical_edge_fn(v1.screen_px, v2.screen_px, sx, sy);
            const double e1 = canonical_edge_fn(v2.screen_px, v0.screen_px, sx, sy);
            const double e2 = canonical_edge_fn(v0.screen_px, v1.screen_px, sx, sy);

            if (!edge_covered(e0, v1.screen_px, v2.screen_px) ||
                !edge_covered(e1, v2.screen_px, v0.screen_px) ||
                !edge_covered(e2, v0.screen_px, v1.screen_px)) {
                continue;
            }

            const double l0 = e0 * inv_area;
            const double l1 = e1 * inv_area;
            const double l2 = 1.0 - l0 - l1;

            /* Hardware reversed-Z depth interpolates linearly in screen space. */
            const float z_ndc = static_cast<float>(clamp01d(l0 * v0.z_ndc + l1 * v1.z_ndc + l2 * v2.z_ndc));

            GBufferPixel &dst = gbuffer_[static_cast<size_t>(py) * w + static_cast<size_t>(px)];

            /* Reversed-Z test: GREATER_OR_EQUAL passes (1.0 = near, 0.0 = far).
             * For OT-protected coplanar groups, >= preserves deterministic OT order! */
            if (depth_test_en && dst.covered) {
                if (z_ndc < dst.device_depth) {
                    continue;
                }
            }

            /* Perspective-correct barycentric weights: sum(l_i * A_i / w_i) / sum(l_i / w_i). */
            const double w_den = l0 * v0.inv_w + l1 * v1.inv_w + l2 * v2.inv_w;
            const double inv_den = (std::fabs(w_den) > 1e-15) ? (1.0 / w_den) : 1.0;
            const double p0 = (l0 * v0.inv_w) * inv_den;
            const double p1 = (l1 * v1.inv_w) * inv_den;
            const double p2 = (l2 * v2.inv_w) * inv_den;

            const Vec2d uv_persp = {
                p0 * v0.uv.x + p1 * v1.uv.x + p2 * v2.uv.x,
                p0 * v0.uv.y + p1 * v1.uv.y + p2 * v2.uv.y
            };
            const Vec2d uv_use = tri.force_affine
                ? Vec2d{l0 * v0.uv.x + l1 * v1.uv.x + l2 * v2.uv.x,
                        l0 * v0.uv.y + l1 * v1.uv.y + l2 * v2.uv.y}
                : uv_persp;

            Vec3f tex_srgb{1.0f, 1.0f, 1.0f};
            uint8_t stp = (mat.semi_mode != SemiMode::Opaque) ? 1u : 0u;

            if (is_textured) {
                if (island) {
                    const Vec2d uv_dx_pt = eval_uv_at(sx + 1.0, sy);
                    const Vec2d uv_dy_pt = eval_uv_at(sx, sy + 1.0);
                    const Vec2d duv_dx{uv_dx_pt.x - uv_use.x, uv_dx_pt.y - uv_use.y};
                    const Vec2d duv_dy{uv_dy_pt.x - uv_use.x, uv_dy_pt.y - uv_use.y};
                    const DecodedTexel t = island->sample(uv_use.x, uv_use.y, mat.filter_mode, duv_dx, duv_dy);
                    if (t.a < mat.cutout_ref) continue;
                    tex_srgb = {t.r, t.g, t.b};
                    stp = t.stp;
                } else if (vram_words) {
                    if (mat.filter_mode == TexFilterMode::Nearest) {
                        const DecodedTexel t = decode_ps1_vram_texel(
                            vram_words, mat,
                            static_cast<int32_t>(std::floor(uv_use.x)),
                            static_cast<int32_t>(std::floor(uv_use.y)));
                        if (t.raw == 0u) continue;
                        tex_srgb = {t.r, t.g, t.b};
                        stp = t.stp;
                    } else {
                        /* Palette-decoded cutout-aware bilinear directly over raw VRAM. */
                        const int32_t iu = static_cast<int32_t>(std::floor(uv_use.x));
                        const int32_t iv = static_cast<int32_t>(std::floor(uv_use.y));
                        double fx = uv_use.x - static_cast<double>(iu) - 0.5;
                        double fy = uv_use.y - static_cast<double>(iv) - 0.5;
                        const int32_t sx_n = (fx < 0.0) ? -1 : 1;
                        const int32_t sy_n = (fy < 0.0) ? -1 : 1;
                        fx = std::fabs(fx);
                        fy = std::fabs(fy);

                        auto fetch_neighbor = [&](int32_t nu, int32_t nv) -> DecodedTexel {
                            if ((mat.tex_window.mask_x | mat.tex_window.mask_y) == 0) {
                                if ((mat.flags & kMatFlagWrapU) == 0u) {
                                    nu = clamp_i32(nu, mat.uv_limits[0], mat.uv_limits[2]);
                                }
                                if ((mat.flags & kMatFlagWrapV) == 0u) {
                                    nv = clamp_i32(nv, mat.uv_limits[1], mat.uv_limits[3]);
                                }
                            }
                            return decode_ps1_vram_texel(vram_words, mat, nu, nv);
                        };

                        const DecodedTexel c00 = decode_ps1_vram_texel(vram_words, mat, iu, iv);
                        if (c00.raw == 0u) continue;
                        const DecodedTexel c10 = fetch_neighbor(iu + sx_n, iv);
                        const DecodedTexel c01 = fetch_neighbor(iu, iv + sy_n);
                        const DecodedTexel c11 = fetch_neighbor(iu + sx_n, iv + sy_n);

                        const float w00 = static_cast<float>((1.0 - fx) * (1.0 - fy));
                        const float w10 = (c10.raw == 0u ? 0.0f : 1.0f) * static_cast<float>(fx * (1.0 - fy));
                        const float w01 = (c01.raw == 0u ? 0.0f : 1.0f) * static_cast<float>((1.0 - fx) * fy);
                        const float w11 = (c11.raw == 0u ? 0.0f : 1.0f) * static_cast<float>(fx * fy);
                        const float wsum = std::max(w00 + w10 + w01 + w11, 1e-6f);

                        tex_srgb = {
                            (c00.r * w00 + c10.r * w10 + c01.r * w01 + c11.r * w11) / wsum,
                            (c00.g * w00 + c10.g * w10 + c01.g * w01 + c11.g * w11) / wsum,
                            (c00.b * w00 + c10.b * w10 + c01.b * w01 + c11.b * w11) / wsum
                        };
                        const float stpf = (c00.stp * w00 + c10.stp * w10 + c01.stp * w01 + c11.stp * w11) / wsum;
                        stp = (stpf >= 0.5f) ? 1u : 0u;
                    }
                }
            }

            const Vec4f vcol{
                static_cast<float>(p0 * v0.color.x + p1 * v1.color.x + p2 * v2.color.x),
                static_cast<float>(p0 * v0.color.y + p1 * v1.color.y + p2 * v2.color.y),
                static_cast<float>(p0 * v0.color.z + p1 * v1.color.z + p2 * v2.color.z),
                static_cast<float>(p0 * v0.color.w + p1 * v1.color.w + p2 * v2.color.w)
            };

            Vec3f mod_srgb = tex_srgb;
            if (!is_textured) {
                mod_srgb = {clamp01f(vcol.x), clamp01f(vcol.y), clamp01f(vcol.z)};
            } else if (!is_raw_tex) {
                mod_srgb = {clamp01f(tex_srgb.x * vcol.x * 2.0f),
                            clamp01f(tex_srgb.y * vcol.y * 2.0f),
                            clamp01f(tex_srgb.z * vcol.z * 2.0f)};
            }

            const Vec3f linear_albedo = srgb_to_linear(tex_srgb);
            const Vec3f linear_src    = srgb_to_linear(mod_srgb);

            const bool use_semi = (tri.stage == CompositeStage::TransparentWorld) &&
                                  (mat.semi_mode != SemiMode::Opaque) &&
                                  (stp != 0u || !is_textured);

            if (use_semi) {
                const Vec3f dst_lin{dst.hdr_color.x, dst.hdr_color.y, dst.hdr_color.z};
                const Vec3f blended = apply_ps1_semi_blend(dst_lin, linear_src, mat.semi_mode);
                dst.hdr_color = {blended.x, blended.y, blended.z, 1.0f};
                dst.reactive_mask = std::max(dst.reactive_mask, 0.85f);
                /* Depth write strictly OFF for TransparentWorld! */
                continue;
            }

            /* Shading normal (inverse-transpose, normalized). */
            const Vec3d sn = vec3d_normalize({
                p0 * v0.shading_normal.x + p1 * v1.shading_normal.x + p2 * v2.shading_normal.x,
                p0 * v0.shading_normal.y + p1 * v1.shading_normal.y + p2 * v2.shading_normal.y,
                p0 * v0.shading_normal.z + p1 * v1.shading_normal.z + p2 * v2.shading_normal.z
            });
            const Vec3f sn_f{static_cast<float>(sn.x), static_cast<float>(sn.y), static_cast<float>(sn.z)};

            /* Linear view depth (view_pos.z). */
            const float view_z = static_cast<float>(
                p0 * v0.view_pos.z + p1 * v1.view_pos.z + p2 * v2.view_pos.z);

            /* Jitter-free motion vector from previous DISPLAYED pose -> current pose. */
            Vec2f motion_uv{0.0f, 0.0f};
            const Vec4d c_unj{
                p0 * v0.clip_curr_unj.x + p1 * v1.clip_curr_unj.x + p2 * v2.clip_curr_unj.x,
                p0 * v0.clip_curr_unj.y + p1 * v1.clip_curr_unj.y + p2 * v2.clip_curr_unj.y,
                p0 * v0.clip_curr_unj.z + p1 * v1.clip_curr_unj.z + p2 * v2.clip_curr_unj.z,
                p0 * v0.clip_curr_unj.w + p1 * v1.clip_curr_unj.w + p2 * v2.clip_curr_unj.w
            };
            const Vec4d p_unj{
                p0 * v0.clip_prev_unj.x + p1 * v1.clip_prev_unj.x + p2 * v2.clip_prev_unj.x,
                p0 * v0.clip_prev_unj.y + p1 * v1.clip_prev_unj.y + p2 * v2.clip_prev_unj.y,
                p0 * v0.clip_prev_unj.z + p1 * v1.clip_prev_unj.z + p2 * v2.clip_prev_unj.z,
                p0 * v0.clip_prev_unj.w + p1 * v1.clip_prev_unj.w + p2 * v2.clip_prev_unj.w
            };
            const bool hist_ok = tri.history_valid &&
                                 std::fabs(c_unj.w) > 1e-6 &&
                                 std::fabs(p_unj.w) > 1e-6;
            if (hist_ok) {
                const double c_ndc_x = c_unj.x / c_unj.w;
                const double c_ndc_y = c_unj.y / c_unj.w;
                const double p_ndc_x = p_unj.x / p_unj.w;
                const double p_ndc_y = p_unj.y / p_unj.w;
                motion_uv.x = static_cast<float>((c_ndc_x - p_ndc_x) * 0.5);
                motion_uv.y = static_cast<float>((c_ndc_y - p_ndc_y) * 0.5);
            }

            float reactive = 0.0f;
            if (!hist_ok) reactive = 1.0f;
            if (tri.stage == CompositeStage::Cutouts) reactive = std::max(reactive, 0.50f);
            if ((mat.flags & kMatFlagAnimPalette) != 0u) reactive = std::max(reactive, 0.75f);
            if ((tri.reactive_flags & 1u) != 0u) reactive = 1.0f;

            dst.hdr_color         = {linear_src.x, linear_src.y, linear_src.z, 1.0f};
            dst.linear_view_depth = view_z;
            if (depth_write_en) {
                dst.device_depth = z_ndc;
            }
            dst.geo_normal        = geo_n_f;
            dst.shading_normal    = sn_f;
            dst.oct_geo_normal    = oct_geo;
            dst.oct_shade_normal  = oct_encode(sn_f);
            dst.albedo            = linear_albedo;
            dst.roughness         = mat.roughness;
            dst.material_id       = tri.material_id;
            dst.instance_id       = tri.instance_id;
            dst.face_id           = tri.face_id;
            dst.stage_id          = static_cast<uint32_t>(tri.stage);
            dst.ot_group_id       = tri.ot_group_id;
            dst.motion_uv         = motion_uv;
            dst.reactive_mask     = reactive;
            dst.sampled_uv        = uv_use;
            dst.covered           = true;
        }
    }
}

void TkVkSceneRenderer::run_compositor(const VulkanFrameTarget &target,
                                       const std::vector<HudRect> &hud_rects,
                                       const FadeState &fade,
                                       const CompositeConfig &comp_cfg,
                                       const std::vector<Vec4f> *original_43_frame) {
    const uint32_t out_w = dims_.output_width;
    const uint32_t out_h = dims_.output_height;
    const uint32_t world_w = dims_.world_width;
    const uint32_t world_h = dims_.world_height;

    composited_.assign(static_cast<size_t>(out_w) * out_h, DisplayPixel{});

    const bool feedback_force_orig = comp_cfg.has_feedback_dependency && !comp_cfg.can_reconstruct_feedback;
    const bool base_original = (effective_mode_ == PresentationMode::Original) || feedback_force_orig;
    last_diag_.feedback_preserved_orig = feedback_force_orig;

    auto sample_orig = [&](uint32_t x, uint32_t y) -> Vec3f {
        if (!original_43_frame || original_43_frame->size() != static_cast<size_t>(out_w) * out_h) {
            return {0.0f, 0.0f, 0.0f};
        }
        const Vec4f &c = (*original_43_frame)[static_cast<size_t>(y) * out_w + x];
        return {c.x, c.y, c.z};
    };

    const float levels = (comp_cfg.dither_bits >= 10u) ? 1023.0f : 255.0f;

    /* 1. World tone-mapping + optional subtle Remaster display dither + split wipe. */
    for (uint32_t y = 0u; y < out_h; ++y) {
        const uint32_t wy = (world_h == out_h)
            ? y
            : std::min(world_h - 1u, static_cast<uint32_t>((static_cast<uint64_t>(y) * world_h) / out_h));
        for (uint32_t x = 0u; x < out_w; ++x) {
            DisplayPixel &out_px = composited_[static_cast<size_t>(y) * out_w + x];
            bool show_orig = base_original;
            bool divider = false;
            if (comp_cfg.split_wipe_x >= 0.0f) {
                const float wipe_px = std::floor(comp_cfg.split_wipe_x * static_cast<float>(out_w));
                const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(out_w);
                if (std::fabs(static_cast<float>(x) - wipe_px) < 0.75f) {
                    divider = true;
                } else {
                    show_orig = (u < comp_cfg.split_wipe_x);
                }
            }

            if (divider) {
                out_px.color_srgb = {1.0f, 1.0f, 1.0f, 1.0f};
                out_px.hud_mask = 1.0f;
                continue;
            }
            if (show_orig) {
                const Vec3f orig = sample_orig(x, y);
                out_px.color_srgb = {orig.x, orig.y, orig.z, 1.0f};
                out_px.hud_mask = 1.0f; /* Original never gets Remaster dither or SMAA. */
                continue;
            }

            const uint32_t wx = (world_w == out_w)
                ? x
                : std::min(world_w - 1u, static_cast<uint32_t>((static_cast<uint64_t>(x) * world_w) / out_w));
            const GBufferPixel &gp = gbuffer_[static_cast<size_t>(wy) * world_w + wx];
            const Vec3f hdr{gp.hdr_color.x, gp.hdr_color.y, gp.hdr_color.z};
            Vec3f disp = linear_to_srgb(remaster_tonemap(hdr, comp_cfg.exposure));

            if (comp_cfg.enable_display_dither) {
                const float ign = interleaved_gradient_noise(
                    static_cast<float>(x), static_cast<float>(y),
                    static_cast<uint32_t>(target.frame_serial)) - 0.5f;
                disp.x = clamp01f(disp.x + ign / levels);
                disp.y = clamp01f(disp.y + ign / levels);
                disp.z = clamp01f(disp.z + ign / levels);
            }

            out_px.color_srgb = {disp.x, disp.y, disp.z, 1.0f};
            out_px.hud_mask = 0.0f;
        }
    }

    /* 2. Stage HUD (strictly depth-exempt, output-resolution, never sampled twice). */
    if (!base_original && !hud_rects.empty()) {
        std::vector<size_t> order(hud_rects.size());
        std::iota(order.begin(), order.end(), 0u);
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            return hud_rects[a].ot_order < hud_rects[b].ot_order;
        });

        for (size_t idx : order) {
            const HudRect &r = hud_rects[idx];
            if (r.w <= 0 || r.h <= 0 || r.color_srgb.w <= 0.0f) continue;
            const int32_t x0 = clamp_i32(r.x, 0, static_cast<int32_t>(out_w));
            const int32_t x1 = clamp_i32(r.x + r.w, 0, static_cast<int32_t>(out_w));
            const int32_t y0 = clamp_i32(r.y, 0, static_cast<int32_t>(out_h));
            const int32_t y1 = clamp_i32(r.y + r.h, 0, static_cast<int32_t>(out_h));
            const float a = clamp01f(r.color_srgb.w);
            for (int32_t y = y0; y < y1; ++y) {
                for (int32_t x = x0; x < x1; ++x) {
                    if (comp_cfg.split_wipe_x >= 0.0f) {
                        const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(out_w);
                        if (u < comp_cfg.split_wipe_x) continue;
                    }
                    DisplayPixel &dp = composited_[static_cast<size_t>(y) * out_w + static_cast<size_t>(x)];
                    dp.color_srgb.x = dp.color_srgb.x * (1.0f - a) + r.color_srgb.x * a;
                    dp.color_srgb.y = dp.color_srgb.y * (1.0f - a) + r.color_srgb.y * a;
                    dp.color_srgb.z = dp.color_srgb.z * (1.0f - a) + r.color_srgb.z * a;
                    dp.hud_mask = (a > 0.01f) ? 1.0f : dp.hud_mask;
                }
            }
            ++last_diag_.stage_draw_counts[static_cast<size_t>(CompositeStage::Hud)];
        }
    }

    /* 3. Stage FADES (strictly depth-exempt, composited over world & HUD). */
    const float fade_a = clamp01f(fade.alpha);
    if (!base_original && fade_a > 0.0f) {
        for (uint32_t y = 0u; y < out_h; ++y) {
            for (uint32_t x = 0u; x < out_w; ++x) {
                if (comp_cfg.split_wipe_x >= 0.0f) {
                    const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(out_w);
                    if (u < comp_cfg.split_wipe_x) continue;
                }
                DisplayPixel &dp = composited_[static_cast<size_t>(y) * out_w + x];
                if (fade.additive) {
                    dp.color_srgb.x = clamp01f(dp.color_srgb.x + fade.color_srgb.x * fade_a);
                    dp.color_srgb.y = clamp01f(dp.color_srgb.y + fade.color_srgb.y * fade_a);
                    dp.color_srgb.z = clamp01f(dp.color_srgb.z + fade.color_srgb.z * fade_a);
                } else {
                    dp.color_srgb.x = dp.color_srgb.x * (1.0f - fade_a) + fade.color_srgb.x * fade_a;
                    dp.color_srgb.y = dp.color_srgb.y * (1.0f - fade_a) + fade.color_srgb.y * fade_a;
                    dp.color_srgb.z = dp.color_srgb.z * (1.0f - fade_a) + fade.color_srgb.z * fade_a;
                }
            }
        }
        ++last_diag_.stage_draw_counts[static_cast<size_t>(CompositeStage::Fades)];
    }
}

void TkVkSceneRenderer::run_smaa(const CompositeConfig &comp_cfg) {
    final_output_ = composited_;
    if (!comp_cfg.enable_smaa || dims_.output_width < 3u || dims_.output_height < 3u) {
        return;
    }

    const int32_t w = static_cast<int32_t>(dims_.output_width);
    const int32_t h = static_cast<int32_t>(dims_.output_height);
    const int32_t world_w = static_cast<int32_t>(dims_.world_width);
    const int32_t world_h = static_cast<int32_t>(dims_.world_height);
    const float thresh = std::max(comp_cfg.smaa_edge_threshold, 0.01f);
    const int32_t max_steps = clamp_i32(static_cast<int32_t>(comp_cfg.smaa_max_search_steps), 1, 16);

    auto px_at = [&](int32_t x, int32_t y) -> const DisplayPixel & {
        x = clamp_i32(x, 0, w - 1);
        y = clamp_i32(y, 0, h - 1);
        return composited_[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
    };
    auto col_at = [&](int32_t x, int32_t y) -> Vec3f {
        const Vec4f &c = px_at(x, y).color_srgb;
        return {c.x, c.y, c.z};
    };
    auto depth_at = [&](int32_t x, int32_t y) -> float {
        x = clamp_i32(x, 0, w - 1);
        y = clamp_i32(y, 0, h - 1);
        const int32_t wx = (world_w == w) ? x : std::min(world_w - 1, (x * world_w) / w);
        const int32_t wy = (world_h == h) ? y : std::min(world_h - 1, (y * world_h) / h);
        return std::max(gbuffer_[static_cast<size_t>(wy) * static_cast<size_t>(world_w) + static_cast<size_t>(wx)].linear_view_depth, 1e-4f);
    };

    auto search_span = [&](int32_t ox, int32_t oy, int32_t sx, int32_t sy, int32_t px_dir, int32_t py_dir) -> float {
        float dist = 0.0f;
        for (int32_t i = 1; i <= max_steps; ++i) {
            const int32_t nx = ox + sx * i;
            const int32_t ny = oy + sy * i;
            if (nx < 0 || nx >= w || ny < 0 || ny >= h) break;
            if (px_at(nx, ny).hud_mask > 0.01f) break;
            if (max_chroma_delta(col_at(nx, ny), col_at(nx + px_dir, ny + py_dir)) < thresh * 0.5f) break;
            dist = static_cast<float>(i);
        }
        return dist;
    };

    for (int32_t y = 0; y < h; ++y) {
        for (int32_t x = 0; x < w; ++x) {
            /* Strictly exempt HUD text, meters, and immediate HUD border pixels. */
            if (px_at(x, y).hud_mask > 0.01f ||
                px_at(x - 1, y).hud_mask > 0.01f ||
                px_at(x + 1, y).hud_mask > 0.01f ||
                px_at(x, y - 1).hud_mask > 0.01f ||
                px_at(x, y + 1).hud_mask > 0.01f) {
                continue;
            }

            const Vec3f c_c = col_at(x, y);
            const Vec3f c_l = col_at(x - 1, y);
            const Vec3f c_r = col_at(x + 1, y);
            const Vec3f c_u = col_at(x, y - 1);
            const Vec3f c_d = col_at(x, y + 1);

            const float d_l = max_chroma_delta(c_c, c_l);
            const float d_r = max_chroma_delta(c_c, c_r);
            const float d_u = max_chroma_delta(c_c, c_u);
            const float d_d = max_chroma_delta(c_c, c_d);

            const float z_c = depth_at(x, y);
            const float dz_h = std::max(std::fabs(z_c - depth_at(x - 1, y)),
                                        std::fabs(z_c - depth_at(x + 1, y))) / z_c;
            const float dz_v = std::max(std::fabs(z_c - depth_at(x, y - 1)),
                                        std::fabs(z_c - depth_at(x, y + 1))) / z_c;

            const float max_h = std::max(d_l, d_r);
            const float max_v = std::max(d_u, d_d);
            const bool edge_h = (max_v >= thresh) || (dz_v >= comp_cfg.smaa_depth_threshold);
            const bool edge_v = (max_h >= thresh) || (dz_h >= comp_cfg.smaa_depth_threshold);
            if (!edge_h && !edge_v) continue;

            float w_acc = 0.0f;
            Vec3f b_acc{0.0f, 0.0f, 0.0f};
            if (edge_h) {
                const int32_t py_dir = (d_u >= d_d) ? -1 : 1;
                const Vec3f opp = (d_u >= d_d) ? c_u : c_d;
                const float sn = search_span(x, y, -1, 0, 0, py_dir);
                const float sp = search_span(x, y,  1, 0, 0, py_dir);
                const float total = sn + sp + 1.0f;
                const float cov = std::clamp(0.5f - std::min(sn, sp) / std::max(total, 1.0f), 0.0f, 0.5f);
                const float cw = std::clamp((max_v - thresh * 0.5f) / std::max(thresh, 0.05f), 0.0f, 1.0f);
                const float bw = cov * cw;
                b_acc.x += c_c.x * (1.0f - bw) + opp.x * bw;
                b_acc.y += c_c.y * (1.0f - bw) + opp.y * bw;
                b_acc.z += c_c.z * (1.0f - bw) + opp.z * bw;
                w_acc += 1.0f;
            }
            if (edge_v) {
                const int32_t px_dir = (d_l >= d_r) ? -1 : 1;
                const Vec3f opp = (d_l >= d_r) ? c_l : c_r;
                const float sn = search_span(x, y, 0, -1, px_dir, 0);
                const float sp = search_span(x, y, 0,  1, px_dir, 0);
                const float total = sn + sp + 1.0f;
                const float cov = std::clamp(0.5f - std::min(sn, sp) / std::max(total, 1.0f), 0.0f, 0.5f);
                const float cw = std::clamp((max_h - thresh * 0.5f) / std::max(thresh, 0.05f), 0.0f, 1.0f);
                const float bw = cov * cw;
                b_acc.x += c_c.x * (1.0f - bw) + opp.x * bw;
                b_acc.y += c_c.y * (1.0f - bw) + opp.y * bw;
                b_acc.z += c_c.z * (1.0f - bw) + opp.z * bw;
                w_acc += 1.0f;
            }

            if (w_acc > 0.0f) {
                Vec3f res{b_acc.x / w_acc, b_acc.y / w_acc, b_acc.z / w_acc};
                const float lmin = std::min({perceptual_luma(c_c), perceptual_luma(c_l),
                                             perceptual_luma(c_r), perceptual_luma(c_u),
                                             perceptual_luma(c_d)});
                const float lmax = std::max({perceptual_luma(c_c), perceptual_luma(c_l),
                                             perceptual_luma(c_r), perceptual_luma(c_u),
                                             perceptual_luma(c_d)});
                const float lr = perceptual_luma(res);
                if (lr < lmin || lr > lmax) {
                    res = {0.5f * (c_c.x + res.x), 0.5f * (c_c.y + res.y), 0.5f * (c_c.z + res.z)};
                }
                final_output_[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)].color_srgb =
                    {res.x, res.y, res.z, 1.0f};
            }
        }
    }
}

bool TkVkSceneRenderer::render_frame(const VulkanFrameTarget &target,
                                     const CameraParams &curr_cam,
                                     const std::unordered_map<uint64_t, SceneInstance> &instances,
                                     const std::vector<SceneTriangle> &triangles,
                                     const std::vector<SceneMaterial> &materials,
                                     const uint16_t *vram_words,
                                     const std::vector<HudRect> &hud_rects,
                                     const FadeState &fade,
                                     const CompositeConfig &comp_cfg,
                                     const std::vector<Vec4f> *original_43_frame) {
    last_diag_ = FrameDiagnostics{};
    last_diag_.frame_serial   = target.frame_serial;
    last_diag_.generation_id  = resource_generation_;
    last_diag_.fallback_reason = fallback_reason_;
    last_diag_.effective_tier = effective_tier_;

    /* Sync target dimensions if caller resized the drawable target. */
    if (target.width != dims_.drawable_width || target.height != dims_.drawable_height) {
        configure_dimensions(target.width, target.height,
                             dims_.world_scale_percent, dims_.gi_scale_percent,
                             dims_.dynamic_scaling);
        last_diag_.generation_id = resource_generation_;
    }

    /* Handle minimized window (0x0) cleanly without crashing or invalidating state. */
    if (dims_.is_minimized()) {
        last_diag_.minimized_skipped = true;
        last_diag_.effective_mode = effective_mode_;
        return true;
    }

    /* Enforce single-owner presentation selection without alternating lighting. */
    set_presentation_mode(target.requested_mode);
    last_diag_.effective_mode = effective_mode_;
    last_diag_.used_original_fallback = (fallback_reason_ != FallbackReason::None);
    last_diag_.world_width   = dims_.world_width;
    last_diag_.world_height  = dims_.world_height;
    last_diag_.gi_width      = dims_.gi_width;
    last_diag_.gi_height     = dims_.gi_height;
    last_diag_.output_width  = dims_.output_width;
    last_diag_.output_height = dims_.output_height;

    /* Reset history on scene cut or epoch jump (M2/M5). */
    const bool cut_occurred = (target.cut_epoch != last_cut_epoch_) ||
                              (target.scene_epoch != last_scene_epoch_);
    if (cut_occurred) {
        invalidate_history();
        last_cut_epoch_   = target.cut_epoch;
        last_scene_epoch_ = target.scene_epoch;
    }

    const CameraParams prev_cam_used = has_prev_disp_cam_ ? prev_disp_cam_ : curr_cam;

    /* Bounded per-frame staging ring reservation for vertex/uniform upload simulation. */
    staging_ring_.reset_frame();
    uint64_t staging_off = 0u;
    const uint64_t upload_bytes = std::max<uint64_t>(
        256u,
        sizeof(GpuCameraUbo) +
            instances.size() * sizeof(GpuInstancePose) +
            materials.size() * sizeof(GpuMaterialRecord) +
            triangles.size() * 3u * 64u);
    (void)staging_ring_.allocate(upload_bytes, 256u, staging_off);

    /* Clear G-buffer (reversed-Z depth cleared to 0.0 = far plane). */
    const size_t world_pixels = static_cast<size_t>(dims_.world_width) * dims_.world_height;
    gbuffer_.assign(world_pixels, GBufferPixel{});
    for (auto &px : gbuffer_) {
        px.hdr_color = {comp_cfg.background_linear.x,
                        comp_cfg.background_linear.y,
                        comp_cfg.background_linear.z,
                        1.0f};
        px.device_depth = 0.0f;
    }

    /* Only reconstruct 3D world when Remaster is active (or split wipe previews it). */
    const bool need_world = (effective_mode_ == PresentationMode::Remaster) ||
                            (comp_cfg.split_wipe_x >= 0.0f && fallback_reason_ == FallbackReason::None);
    if (need_world && !(comp_cfg.has_feedback_dependency && !comp_cfg.can_reconstruct_feedback)) {
        std::unordered_map<uint64_t, SceneInstance> frame_instances = instances;
        if (!has_prev_disp_cam_) {
            for (auto &kv : frame_instances) {
                kv.second.history_valid = false;
            }
        }

        std::vector<ClippedTriangle> clipped = reconstruct_geometry(
            curr_cam, prev_cam_used, frame_instances, triangles, materials, &last_diag_);

        /* Deterministic M2 stage ordering:
         * BACKGROUND (0) -> OPAQUE_WORLD (1) -> CUTOUTS (2) ->
         * OT_PROTECTED_GROUPS (3) -> TRANSPARENT_WORLD (4),
         * preserving explicit OT order within each stage & OT group. */
        std::stable_sort(clipped.begin(), clipped.end(),
                         [](const ClippedTriangle &a, const ClippedTriangle &b) {
                             if (a.stage != b.stage) {
                                 return static_cast<uint32_t>(a.stage) < static_cast<uint32_t>(b.stage);
                             }
                             if (a.stage == CompositeStage::OtProtectedGroups &&
                                 a.ot_group_id != b.ot_group_id) {
                                 return a.ot_group_id < b.ot_group_id;
                             }
                             return a.ot_order < b.ot_order;
                         });

        SceneMaterial default_mat;
        auto resolve_mat = [&](uint32_t mat_id) -> const SceneMaterial & {
            if (mat_id < materials.size() && materials[mat_id].material_id == mat_id) {
                return materials[mat_id];
            }
            for (const auto &m : materials) {
                if (m.material_id == mat_id) return m;
            }
            return default_mat;
        };

        for (const auto &ct : clipped) {
            const uint32_t st = static_cast<uint32_t>(ct.stage);
            if (st < static_cast<uint32_t>(CompositeStage::Hud)) {
                ++last_diag_.stage_draw_counts[st];
                rasterize_triangle(ct, resolve_mat(ct.material_id), vram_words,
                                   dims_.world_width, dims_.world_height);
            }
        }
    }

    /* Ordered display-space compositing + HUD + FADES. */
    run_compositor(target, hud_rects, fade, comp_cfg, original_43_frame);

    /* HUD-exempt edge-aware post-process anti-aliasing (SMAA). */
    run_smaa(comp_cfg);

    /* Record this DISPLAYED frame's camera for next frame's previous-displayed motion vectors. */
    prev_disp_cam_ = curr_cam;
    has_prev_disp_cam_ = true;

    /* Retire completed VRAM snapshot fences cleanly. */
    vram_pool_.retire_completed(target.ready_fence);
    return true;
}

Vec2f TkVkSceneRenderer::query_motion_vector(uint32_t x, uint32_t y, MotionVectorConvention conv) const {
    const GBufferPixel &gp = gbuffer_at(x, y);
    const float w = static_cast<float>(dims_.world_width);
    const float h = static_cast<float>(dims_.world_height);
    switch (conv) {
        case MotionVectorConvention::UvCurrMinusPrev:
            return gp.motion_uv;
        case MotionVectorConvention::UvPrevMinusCurr:
            return {-gp.motion_uv.x, -gp.motion_uv.y};
        case MotionVectorConvention::PxCurrMinusPrev:
            return {gp.motion_uv.x * w, gp.motion_uv.y * h};
        case MotionVectorConvention::PxPrevMinusCurr:
            return {-gp.motion_uv.x * w, -gp.motion_uv.y * h};
    }
    return gp.motion_uv;
}

GpuCameraUbo TkVkSceneRenderer::build_camera_ubo(const CameraParams &curr_cam,
                                                 const CameraParams &prev_disp_cam) const {
    GpuCameraUbo ubo{};
    ubo.view_proj_jittered = Mat4f::from_double(
        curr_cam.build_view_proj(dims_.world_width, dims_.world_height, true));
    ubo.view_proj_unjittered = Mat4f::from_double(
        curr_cam.build_view_proj(dims_.world_width, dims_.world_height, false));
    ubo.prev_disp_view_proj_unjittered = Mat4f::from_double(
        prev_disp_cam.build_view_proj(dims_.world_width, dims_.world_height, false));
    ubo.view_matrix = Mat4f::from_double(curr_cam.view_matrix);
    ubo.viewport_and_jitter[0] = static_cast<float>(dims_.world_width);
    ubo.viewport_and_jitter[1] = static_cast<float>(dims_.world_height);
    ubo.viewport_and_jitter[2] = static_cast<float>(curr_cam.jitter_px_x);
    ubo.viewport_and_jitter[3] = static_cast<float>(curr_cam.jitter_px_y);
    ubo.depth_params[0] = static_cast<float>(curr_cam.near_z);
    ubo.depth_params[1] = static_cast<float>(curr_cam.far_z);
    ubo.depth_params[2] = 0.0f;
    ubo.depth_params[3] = 0.0f;
    return ubo;
}

const GBufferPixel &TkVkSceneRenderer::gbuffer_at(uint32_t x, uint32_t y) const {
    static const GBufferPixel kEmpty{};
    if (dims_.world_width == 0u || dims_.world_height == 0u || gbuffer_.empty()) return kEmpty;
    const uint32_t cx = std::min(x, dims_.world_width - 1u);
    const uint32_t cy = std::min(y, dims_.world_height - 1u);
    return gbuffer_[static_cast<size_t>(cy) * dims_.world_width + cx];
}

const DisplayPixel &TkVkSceneRenderer::composited_at(uint32_t x, uint32_t y) const {
    static const DisplayPixel kEmpty{};
    if (dims_.output_width == 0u || dims_.output_height == 0u || composited_.empty()) return kEmpty;
    const uint32_t cx = std::min(x, dims_.output_width - 1u);
    const uint32_t cy = std::min(y, dims_.output_height - 1u);
    return composited_[static_cast<size_t>(cy) * dims_.output_width + cx];
}

const DisplayPixel &TkVkSceneRenderer::final_at(uint32_t x, uint32_t y) const {
    static const DisplayPixel kEmpty{};
    if (dims_.output_width == 0u || dims_.output_height == 0u || final_output_.empty()) return kEmpty;
    const uint32_t cx = std::min(x, dims_.output_width - 1u);
    const uint32_t cy = std::min(y, dims_.output_height - 1u);
    return final_output_[static_cast<size_t>(cy) * dims_.output_width + cx];
}

} /* namespace remaster */
} /* namespace tk */
