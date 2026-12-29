/*
 * src/remaster/tk_vk_rt.cpp — Thrill Kill Remaster M7 Hardware Ray Tracing
 */

#include "tk_vk_rt.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace tk_rt {

namespace {

inline constexpr float kPi    = 3.14159265358979323846f;
inline constexpr float kTwoPi = 6.28318530717958647692f;

#if TK_RT_ENABLED
/* Vulkan VkStructureType numeric values (exact match with vulkan_core.h). */
inline constexpr uint32_t kStypeBufferDeviceAddressFeatures  = 1000257000u;
inline constexpr uint32_t kStypeAccelStructFeaturesKhr       = 1000150013u;
inline constexpr uint32_t kStypeRayQueryFeaturesKhr          = 1000348013u;
inline constexpr uint32_t kStypeDescriptorIndexingFeatures   = 1000161001u;
inline constexpr uint32_t kStypeSynchronization2Features     = 1000314002u;
inline constexpr uint32_t kStypeScalarBlockLayoutFeatures    = 1000221000u;
#endif

/* Vulkan VkPipelineStageFlags2 / VkAccessFlags2 exact bit values. */
inline constexpr uint64_t kStage2ComputeShader          = 0x0000000000000800ull;
inline constexpr uint64_t kStage2Transfer               = 0x0000000000001000ull;
inline constexpr uint64_t kStage2Host                   = 0x0000000000004000ull;
inline constexpr uint64_t kStage2AccelStructBuild       = 0x0000000002000000ull;

inline constexpr uint64_t kAccess2ShaderRead            = 0x0000000000000020ull;
inline constexpr uint64_t kAccess2ShaderWrite           = 0x0000000000000040ull;
inline constexpr uint64_t kAccess2TransferWrite         = 0x0000000000001000ull;
inline constexpr uint64_t kAccess2HostWrite             = 0x0000000000004000ull;
inline constexpr uint64_t kAccess2AccelStructRead       = 0x0000000000200000ull;
inline constexpr uint64_t kAccess2AccelStructWrite      = 0x0000000000400000ull;

/* Legacy sync1 flags */
inline constexpr uint32_t kStage1ComputeShader          = 0x00000800u;
inline constexpr uint32_t kStage1Transfer               = 0x00001000u;
inline constexpr uint32_t kStage1AccelStructBuild       = 0x02000000u;

inline constexpr uint32_t kAccess1ShaderRead            = 0x00000020u;
inline constexpr uint32_t kAccess1ShaderWrite           = 0x00000040u;
inline constexpr uint32_t kAccess1TransferWrite         = 0x00001000u;
inline constexpr uint32_t kAccess1AccelStructRead       = 0x00200000u;
inline constexpr uint32_t kAccess1AccelStructWrite      = 0x00400000u;

inline float clampf(float v, float lo, float hi) noexcept {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

inline Vec3 operator+(const Vec3 &a, const Vec3 &b) noexcept {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
inline Vec3 operator-(const Vec3 &a, const Vec3 &b) noexcept {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
inline Vec3 operator*(const Vec3 &a, float s) noexcept {
    return {a.x * s, a.y * s, a.z * s};
}
inline Vec3 operator*(const Vec3 &a, const Vec3 &b) noexcept {
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}

inline float dot(const Vec3 &a, const Vec3 &b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec3 cross(const Vec3 &a, const Vec3 &b) noexcept {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x,
    };
}

inline float length_sq(const Vec3 &a) noexcept {
    return dot(a, a);
}

inline float length(const Vec3 &a) noexcept {
    return std::sqrt(length_sq(a));
}

inline Vec3 normalize_safe(const Vec3 &a, const Vec3 &fallback = {0.0f, 1.0f, 0.0f}) noexcept {
    const float len = length(a);
    if (len <= 1e-12f || !std::isfinite(len)) {
        return fallback;
    }
    const float inv = 1.0f / len;
    return {a.x * inv, a.y * inv, a.z * inv};
}

inline Vec3 reflect_vec(const Vec3 &i, const Vec3 &n) noexcept {
    return i - n * (2.0f * dot(i, n));
}

inline Vec3 mix_vec3(const Vec3 &a, const Vec3 &b, float t) noexcept {
    return a * (1.0f - t) + b * t;
}

inline Vec3 transform_point(const Transform3x4 &xform, const Vec3 &p) noexcept {
    return {
        xform.m[0][0] * p.x + xform.m[0][1] * p.y + xform.m[0][2] * p.z + xform.m[0][3],
        xform.m[1][0] * p.x + xform.m[1][1] * p.y + xform.m[1][2] * p.z + xform.m[1][3],
        xform.m[2][0] * p.x + xform.m[2][1] * p.y + xform.m[2][2] * p.z + xform.m[2][3],
    };
}

inline Vec3 transform_vector(const Transform3x4 &xform, const Vec3 &v) noexcept {
    return {
        xform.m[0][0] * v.x + xform.m[0][1] * v.y + xform.m[0][2] * v.z,
        xform.m[1][0] * v.x + xform.m[1][1] * v.y + xform.m[1][2] * v.z,
        xform.m[2][0] * v.x + xform.m[2][1] * v.y + xform.m[2][2] * v.z,
    };
}

/* Transform normal by inverse-transpose of upper 3x3 (using precomputed inverse). */
inline Vec3 transform_normal_with_inv(const Transform3x4 &inv_xform, const Vec3 &n) noexcept {
    const Vec3 out = {
        inv_xform.m[0][0] * n.x + inv_xform.m[1][0] * n.y + inv_xform.m[2][0] * n.z,
        inv_xform.m[0][1] * n.x + inv_xform.m[1][1] * n.y + inv_xform.m[2][1] * n.z,
        inv_xform.m[0][2] * n.x + inv_xform.m[1][2] * n.y + inv_xform.m[2][2] * n.z,
    };
    return normalize_safe(out, n);
}

Transform3x4 invert_affine_3x4(const Transform3x4 &t) noexcept {
    const float a00 = t.m[0][0], a01 = t.m[0][1], a02 = t.m[0][2];
    const float a10 = t.m[1][0], a11 = t.m[1][1], a12 = t.m[1][2];
    const float a20 = t.m[2][0], a21 = t.m[2][1], a22 = t.m[2][2];

    const float c00 =  (a11 * a22 - a12 * a21);
    const float c01 = -(a10 * a22 - a12 * a20);
    const float c02 =  (a10 * a21 - a11 * a20);

    const float det = a00 * c00 + a01 * c01 + a02 * c02;
    if (std::fabs(det) < 1e-12f) {
        return Transform3x4::identity();
    }
    const float inv_det = 1.0f / det;

    Transform3x4 inv{};
    inv.m[0][0] = c00 * inv_det;
    inv.m[0][1] = -(a01 * a22 - a02 * a21) * inv_det;
    inv.m[0][2] =  (a01 * a12 - a02 * a11) * inv_det;

    inv.m[1][0] = c01 * inv_det;
    inv.m[1][1] =  (a00 * a22 - a02 * a20) * inv_det;
    inv.m[1][2] = -(a00 * a12 - a02 * a10) * inv_det;

    inv.m[2][0] = c02 * inv_det;
    inv.m[2][1] = -(a00 * a21 - a01 * a20) * inv_det;
    inv.m[2][2] =  (a00 * a11 - a01 * a10) * inv_det;

    const float tx = t.m[0][3], ty = t.m[1][3], tz = t.m[2][3];
    inv.m[0][3] = -(inv.m[0][0] * tx + inv.m[0][1] * ty + inv.m[0][2] * tz);
    inv.m[1][3] = -(inv.m[1][0] * tx + inv.m[1][1] * ty + inv.m[1][2] * tz);
    inv.m[2][3] = -(inv.m[2][0] * tx + inv.m[2][1] * ty + inv.m[2][2] * tz);
    return inv;
}

Aabb transform_aabb(const Transform3x4 &xform, const Aabb &box) noexcept {
    if (!box.valid()) {
        return Aabb{};
    }
    Aabb out{};
    const float xs[2] = {box.min_pt.x, box.max_pt.x};
    const float ys[2] = {box.min_pt.y, box.max_pt.y};
    const float zs[2] = {box.min_pt.z, box.max_pt.z};
    for (int ix = 0; ix < 2; ++ix) {
        for (int iy = 0; iy < 2; ++iy) {
            for (int iz = 0; iz < 2; ++iz) {
                out.expand(transform_point(xform, {xs[ix], ys[iy], zs[iz]}));
            }
        }
    }
    return out;
}

bool intersect_aabb(const Aabb &box,
                    const Vec3 &orig,
                    const Vec3 &inv_dir,
                    float t_min,
                    float t_max,
                    float &out_t_near) noexcept {
    float t0 = t_min;
    float t1 = t_max;

    const float orig_a[3] = {orig.x, orig.y, orig.z};
    const float inv_a[3]  = {inv_dir.x, inv_dir.y, inv_dir.z};
    const float bmin_a[3] = {box.min_pt.x, box.min_pt.y, box.min_pt.z};
    const float bmax_a[3] = {box.max_pt.x, box.max_pt.y, box.max_pt.z};

    for (int axis = 0; axis < 3; ++axis) {
        float ta = (bmin_a[axis] - orig_a[axis]) * inv_a[axis];
        float tb = (bmax_a[axis] - orig_a[axis]) * inv_a[axis];
        if (ta > tb) {
            const float tmp = ta;
            ta = tb;
            tb = tmp;
        }
        t0 = (ta > t0) ? ta : t0;
        t1 = (tb < t1) ? tb : t1;
        if (t1 < t0) {
            return false;
        }
    }
    out_t_near = t0;
    return true;
}

Vec3 safe_inv_dir(const Vec3 &d) noexcept {
    auto inv_comp = [](float v) noexcept -> float {
        if (std::fabs(v) < 1e-12f) {
            return (v < 0.0f) ? -1e12f : 1e12f;
        }
        return 1.0f / v;
    };
    return {inv_comp(d.x), inv_comp(d.y), inv_comp(d.z)};
}

/* Orthonormal tangent frame (Duff et al., JCGT 2017). */
void build_onb(const Vec3 &n, Vec3 &t, Vec3 &b) noexcept {
    const float sign = (n.z >= 0.0f) ? 1.0f : -1.0f;
    const float a = -1.0f / (sign + n.z);
    const float bb = n.x * n.y * a;
    t = {1.0f + sign * n.x * n.x * a, sign * bb, -sign * n.x};
    b = {bb, sign + n.y * n.y * a, -n.y};
}

/* Deterministic low-discrepancy R2 + pixel hash (matches GLSL shaders). */
uint32_t pcg_hash(uint32_t v) noexcept {
    uint32_t state = v * 747796405u + 2891336453u;
    uint32_t word  = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

Vec2 r2_stratified_sample(uint32_t px, uint32_t py, uint32_t frame, uint32_t sample_idx) noexcept {
    const uint32_t seed = pcg_hash(px + pcg_hash(py + pcg_hash(frame * 17u + 13u)));
    const float jx = static_cast<float>(seed & 0xFFFFu) / 65536.0f;
    const float jy = static_cast<float>((seed >> 16u) & 0xFFFFu) / 65536.0f;
    /* Generalized golden ratio R2 quasi-random sequence */
    const float a1 = 0.7548776662466927f;
    const float a2 = 0.5698402909980532f;
    const float n  = static_cast<float>(sample_idx + 1u);
    float u = std::fmod(jx + a1 * n, 1.0f);
    float v = std::fmod(jy + a2 * n, 1.0f);
    if (u < 0.0f) u += 1.0f;
    if (v < 0.0f) v += 1.0f;
    return {u, v};
}

Vec2 concentric_sample_disk(const Vec2 &u) noexcept {
    const float sx = 2.0f * u.x - 1.0f;
    const float sy = 2.0f * u.y - 1.0f;
    if (sx == 0.0f && sy == 0.0f) {
        return {0.0f, 0.0f};
    }
    float r = 0.0f;
    float theta = 0.0f;
    if (std::fabs(sx) > std::fabs(sy)) {
        r = sx;
        theta = (kPi * 0.25f) * (sy / sx);
    } else {
        r = sy;
        theta = (kPi * 0.5f) - (kPi * 0.25f) * (sx / sy);
    }
    return {r * std::cos(theta), r * std::sin(theta)};
}

/* GGX VNDF microfacet normal sampling (Heitz 2018) in shading-normal local frame. */
Vec3 sample_ggx_vndf_world(const Vec3 &view_dir,
                           const Vec3 &shading_normal,
                           float roughness,
                           const Vec2 &u) noexcept {
    const float alpha = clampf(roughness * roughness, 0.0016f, 1.0f);
    Vec3 t{}, b{};
    build_onb(shading_normal, t, b);

    Vec3 ve = {dot(view_dir, t), dot(view_dir, b), std::max(dot(view_dir, shading_normal), 0.001f)};
    Vec3 vh = normalize_safe({alpha * ve.x, alpha * ve.y, ve.z}, {0.0f, 0.0f, 1.0f});

    const float lensq = vh.x * vh.x + vh.y * vh.y;
    const Vec3 t1 = (lensq > 1e-7f)
                        ? Vec3{-vh.y, vh.x, 0.0f} * (1.0f / std::sqrt(lensq))
                        : Vec3{1.0f, 0.0f, 0.0f};
    const Vec3 t2 = cross(vh, t1);

    const float r   = std::sqrt(clampf(u.x, 0.0f, 0.999999f));
    const float phi = kTwoPi * u.y;
    float p1 = r * std::cos(phi);
    float p2 = r * std::sin(phi);
    const float s = 0.5f * (1.0f + vh.z);
    p2 = (1.0f - s) * std::sqrt(std::max(0.0f, 1.0f - p1 * p1)) + s * p2;

    const float pz = std::sqrt(std::max(0.0f, 1.0f - p1 * p1 - p2 * p2));
    const Vec3 nh = t1 * p1 + t2 * p2 + vh * pz;
    const Vec3 ne = normalize_safe({alpha * nh.x, alpha * nh.y, std::max(0.0f, nh.z)},
                                   {0.0f, 0.0f, 1.0f});
    return normalize_safe(t * ne.x + b * ne.y + shading_normal * ne.z, shading_normal);
}

Vec3 fresnel_schlick(float cos_theta, const Vec3 &f0) noexcept {
    const float m = clampf(1.0f - cos_theta, 0.0f, 1.0f);
    const float m2 = m * m;
    const float m5 = m2 * m2 * m;
    return {
        f0.x + (1.0f - f0.x) * m5,
        f0.y + (1.0f - f0.y) * m5,
        f0.z + (1.0f - f0.z) * m5,
    };
}

#if TK_RT_ENABLED
bool has_extension(const DeviceProbe &probe, const char *ext_name) noexcept {
    if (!probe.available_extensions || probe.available_extension_count == 0u || !ext_name) {
        return false;
    }
    for (uint32_t i = 0u; i < probe.available_extension_count; ++i) {
        if (probe.available_extensions[i] && std::strcmp(probe.available_extensions[i], ext_name) == 0) {
            return true;
        }
    }
    return false;
}
#endif

uint32_t fnv1a_step(uint32_t h, uint64_t val) noexcept {
    for (int i = 0; i < 8; ++i) {
        h ^= static_cast<uint32_t>((val >> (i * 8)) & 0xFFu);
        h *= 16777619u;
    }
    return h;
}

#if TK_RT_ENABLED
bool is_power_of_two(uint32_t v) noexcept {
    return v != 0u && (v & (v - 1u)) == 0u;
}

uint32_t next_power_of_two(uint32_t v) noexcept {
    if (v <= 1u) return 1u;
    --v;
    v |= v >> 1u;
    v |= v >> 2u;
    v |= v >> 4u;
    v |= v >> 8u;
    v |= v >> 16u;
    return v + 1u;
}
#endif

/* Compute sum of internal + leaf node surface areas (SAH proxy for BVH quality). */
float compute_bvh_sah_area(const std::vector<BvhNode> &nodes) noexcept {
    float total = 0.0f;
    for (const BvhNode &n : nodes) {
        if (n.bounds.valid()) {
            total += n.bounds.surface_area();
        }
    }
    return total;
}

} /* anonymous namespace */

/* =========================================================================
 * Math Helpers
 * ========================================================================= */

Transform3x4 Transform3x4::identity() noexcept {
    return Transform3x4{};
}

Transform3x4 Transform3x4::translation(float tx, float ty, float tz) noexcept {
    Transform3x4 t{};
    t.m[0][3] = tx;
    t.m[1][3] = ty;
    t.m[2][3] = tz;
    return t;
}

Transform3x4 Transform3x4::rotation_y_translation(float yaw_rad,
                                                  float tx,
                                                  float ty,
                                                  float tz) noexcept {
    const float c = std::cos(yaw_rad);
    const float s = std::sin(yaw_rad);
    Transform3x4 t{};
    t.m[0][0] =  c; t.m[0][2] = s; t.m[0][3] = tx;
    t.m[1][1] = 1.0f;              t.m[1][3] = ty;
    t.m[2][0] = -s; t.m[2][2] = c; t.m[2][3] = tz;
    return t;
}

void Aabb::expand(const Vec3 &p) noexcept {
    if (p.x < min_pt.x) min_pt.x = p.x;
    if (p.y < min_pt.y) min_pt.y = p.y;
    if (p.z < min_pt.z) min_pt.z = p.z;
    if (p.x > max_pt.x) max_pt.x = p.x;
    if (p.y > max_pt.y) max_pt.y = p.y;
    if (p.z > max_pt.z) max_pt.z = p.z;
}

void Aabb::expand(const Aabb &other) noexcept {
    if (!other.valid()) return;
    expand(other.min_pt);
    expand(other.max_pt);
}

float Aabb::surface_area() const noexcept {
    if (!valid()) return 0.0f;
    const float dx = std::max(0.0f, max_pt.x - min_pt.x);
    const float dy = std::max(0.0f, max_pt.y - min_pt.y);
    const float dz = std::max(0.0f, max_pt.z - min_pt.z);
    return 2.0f * (dx * dy + dy * dz + dz * dx);
}

Vec3 Aabb::centroid() const noexcept {
    return {
        0.5f * (min_pt.x + max_pt.x),
        0.5f * (min_pt.y + max_pt.y),
        0.5f * (min_pt.z + max_pt.z),
    };
}

bool Aabb::valid() const noexcept {
    return min_pt.x <= max_pt.x && min_pt.y <= max_pt.y && min_pt.z <= max_pt.z;
}

uint64_t align_up(uint64_t value, uint64_t alignment) noexcept {
    if (alignment <= 1ull) return value;
    return (value + alignment - 1ull) & ~(alignment - 1ull);
}

/* =========================================================================
 * 1. Vulkan RT Capability Negotiation
 * ========================================================================= */

DeviceProbe make_reference_rt_capable_probe() noexcept {
    static const char *const kDefaultExts[] = {
        kExtBufferDeviceAddress,
        kExtAccelerationStructure,
        kExtDeferredHostOperations,
        kExtRayQuery,
        kExtSpirv1_4,
        kExtShaderFloatControls,
        kExtDescriptorIndexing,
        kExtMemoryBudget,
        kExtSynchronization2,
    };
    DeviceProbe p{};
    p.api_version = kVkApi1_3;
    p.available_extensions = kDefaultExts;
    p.available_extension_count = static_cast<uint32_t>(sizeof(kDefaultExts) / sizeof(kDefaultExts[0]));
    p.feat_buffer_device_address  = true;
    p.feat_acceleration_structure = true;
    p.feat_ray_query              = true;
    p.feat_descriptor_indexing    = true;
    p.feat_runtime_descriptor_arr = true;
    p.feat_scalar_block_layout    = true;
    p.feat_synchronization2       = true;
    p.feat_shader_int64           = true;
    p.min_accel_scratch_offset_alignment    = 128u;
    p.storage_buffer_offset_alignment       = 64u;
    p.max_geometry_count                    = 16777215ull;
    p.max_instance_count                    = 16777215ull;
    p.max_primitive_count                   = 536870911ull;
    p.max_per_stage_descriptor_accel_struct = 16u;
    p.max_per_stage_descriptor_sampled_img  = 4096u;
    p.fmt_rgba16f_storage         = true;
    p.fmt_rg16f_storage           = true;
    p.fmt_rgb32f_accel_vertex     = true;
    p.has_memory_budget_ext       = true;
    p.device_local_budget_bytes   = 4096ull * 1024ull * 1024ull;
    p.device_local_usage_bytes    = 512ull * 1024ull * 1024ull;
    p.min_required_rt_budget_bytes = kDefaultMinRtBudgetBytes;
    p.disable_rt_at_device_creation = false;
    return p;
}

NegotiationResult negotiate_rt_capabilities(const DeviceProbe &probe) noexcept {
    NegotiationResult res{};
    res.startup_ok     = true; /* Missing optional RT must NEVER prevent startup! */
    res.rt_enabled     = false;
    res.effective_path = LightingPath::RasterFallback;

#if !TK_RT_ENABLED
    (void)probe;
    res.fallback_reason = FallbackReason::CompiledOut;
    std::snprintf(res.fallback_detail, sizeof(res.fallback_detail),
                  "Compiled with TK_RT_ENABLED=0 (raster-only variant without RT instructions)");
    return res;
#else
    if (probe.disable_rt_at_device_creation) {
        res.fallback_reason = FallbackReason::DisabledAtDeviceCreation;
        std::snprintf(res.fallback_detail, sizeof(res.fallback_detail),
                      "Hardware ray tracing disabled at Vulkan device creation; using raster fallback");
        return res;
    }

    if (probe.api_version < kVkApi1_2) {
        res.fallback_reason = FallbackReason::ApiVersionTooOld;
        std::snprintf(res.fallback_detail, sizeof(res.fallback_detail),
                      "Vulkan API version 0x%08X < 1.2 required for RT ray queries; using raster fallback",
                      probe.api_version);
        return res;
    }

    /* Required Vulkan RT extensions */
    const char *const kRequiredExts[] = {
        kExtBufferDeviceAddress,
        kExtAccelerationStructure,
        kExtDeferredHostOperations,
        kExtRayQuery,
    };
    for (const char *ext : kRequiredExts) {
        if (!has_extension(probe, ext)) {
            res.fallback_reason = FallbackReason::MissingExtension;
            std::snprintf(res.fallback_detail, sizeof(res.fallback_detail),
                          "Missing required RT extension %s; falling back to raster lighting", ext);
            return res;
        }
    }

    /* Required feature-chain flags */
    if (!probe.feat_buffer_device_address) {
        res.fallback_reason = FallbackReason::MissingFeature;
        std::snprintf(res.fallback_detail, sizeof(res.fallback_detail),
                      "Feature bufferDeviceAddress unsupported; falling back to raster lighting");
        return res;
    }
    if (!probe.feat_acceleration_structure) {
        res.fallback_reason = FallbackReason::MissingFeature;
        std::snprintf(res.fallback_detail, sizeof(res.fallback_detail),
                      "Feature accelerationStructure unsupported; falling back to raster lighting");
        return res;
    }
    if (!probe.feat_ray_query) {
        res.fallback_reason = FallbackReason::MissingFeature;
        std::snprintf(res.fallback_detail, sizeof(res.fallback_detail),
                      "Feature rayQuery unsupported; falling back to raster lighting");
        return res;
    }
    if (!probe.feat_descriptor_indexing || !probe.feat_runtime_descriptor_arr) {
        res.fallback_reason = FallbackReason::MissingFeature;
        std::snprintf(res.fallback_detail, sizeof(res.fallback_detail),
                      "Feature descriptorIndexing/runtimeDescriptorArray unsupported; falling back to raster");
        return res;
    }

    /* Required formats */
    if (!probe.fmt_rgba16f_storage || !probe.fmt_rg16f_storage || !probe.fmt_rgb32f_accel_vertex) {
        res.fallback_reason = FallbackReason::UnsupportedFormat;
        std::snprintf(res.fallback_detail, sizeof(res.fallback_detail),
                      "Required RT storage/vertex format unsupported (rgba16f=%d rg16f=%d as_vtx=%d)",
                      probe.fmt_rgba16f_storage ? 1 : 0,
                      probe.fmt_rg16f_storage ? 1 : 0,
                      probe.fmt_rgb32f_accel_vertex ? 1 : 0);
        return res;
    }

    /* Required limits & alignments */
    if (probe.max_instance_count < 256ull ||
        probe.max_geometry_count < 64ull ||
        probe.max_primitive_count < 65536ull ||
        probe.max_per_stage_descriptor_accel_struct < 1u ||
        probe.min_accel_scratch_offset_alignment == 0u) {
        res.fallback_reason = FallbackReason::InvalidLimits;
        std::snprintf(res.fallback_detail, sizeof(res.fallback_detail),
                      "Acceleration structure device limits below Remaster minimum; using raster fallback");
        return res;
    }

    /* Memory budget check */
    const uint64_t avail_budget =
        (probe.device_local_budget_bytes > probe.device_local_usage_bytes)
            ? (probe.device_local_budget_bytes - probe.device_local_usage_bytes)
            : 0ull;
    const uint64_t min_budget = (probe.min_required_rt_budget_bytes > 0ull)
                                    ? probe.min_required_rt_budget_bytes
                                    : kDefaultMinRtBudgetBytes;
    if (avail_budget < min_budget) {
        res.fallback_reason = FallbackReason::InsufficientMemoryBudget;
        std::snprintf(res.fallback_detail, sizeof(res.fallback_detail),
                      "Available device-local VRAM budget (%llu B) below RT minimum (%llu B); using raster",
                      static_cast<unsigned long long>(avail_budget),
                      static_cast<unsigned long long>(min_budget));
        return res;
    }

    /* All RT requirements satisfied — populate extensions, feature chain, alignments. */
    res.rt_enabled     = true;
    res.effective_path = LightingPath::RtRayQuery;
    res.fallback_reason = FallbackReason::None;
    res.fallback_detail[0] = '\0';

    auto push_ext = [&](const char *e) noexcept {
        if (res.enabled_extension_count < 12u) {
            res.enabled_extensions[res.enabled_extension_count++] = e;
        }
    };
    push_ext(kExtBufferDeviceAddress);
    push_ext(kExtAccelerationStructure);
    push_ext(kExtDeferredHostOperations);
    push_ext(kExtRayQuery);
    if (has_extension(probe, kExtSpirv1_4))        push_ext(kExtSpirv1_4);
    if (has_extension(probe, kExtShaderFloatControls)) push_ext(kExtShaderFloatControls);
    if (has_extension(probe, kExtDescriptorIndexing))  push_ext(kExtDescriptorIndexing);
    if (probe.has_memory_budget_ext && has_extension(probe, kExtMemoryBudget)) {
        push_ext(kExtMemoryBudget);
    }

    const bool use_sync2 =
        probe.feat_synchronization2 &&
        (probe.api_version >= kVkApi1_3 || has_extension(probe, kExtSynchronization2));
    if (use_sync2 && probe.api_version < kVkApi1_3 && has_extension(probe, kExtSynchronization2)) {
        push_ext(kExtSynchronization2);
    }
    res.use_synchronization2 = use_sync2;

    FeatureChainDesc &fc = res.feature_chain;
    fc.enable_buffer_device_address  = true;
    fc.enable_acceleration_structure = true;
    fc.enable_ray_query              = true;
    fc.enable_descriptor_indexing    = true;
    fc.enable_synchronization2       = use_sync2;
    fc.enable_scalar_block_layout    = probe.feat_scalar_block_layout;

    fc.chain_node_count = 0u;
    fc.chain_stypes[fc.chain_node_count++] = kStypeBufferDeviceAddressFeatures;
    fc.chain_stypes[fc.chain_node_count++] = kStypeAccelStructFeaturesKhr;
    fc.chain_stypes[fc.chain_node_count++] = kStypeRayQueryFeaturesKhr;
    fc.chain_stypes[fc.chain_node_count++] = kStypeDescriptorIndexingFeatures;
    if (fc.enable_synchronization2) {
        fc.chain_stypes[fc.chain_node_count++] = kStypeSynchronization2Features;
    }
    if (fc.enable_scalar_block_layout) {
        fc.chain_stypes[fc.chain_node_count++] = kStypeScalarBlockLayoutFeatures;
    }

    uint32_t scratch_align = probe.min_accel_scratch_offset_alignment;
    if (!is_power_of_two(scratch_align)) {
        scratch_align = next_power_of_two(scratch_align);
    }
    res.scratch_alignment         = std::max(scratch_align, kDefaultMinScratchAlignment);
    res.instance_alignment        = kDefaultInstanceAlignment;
    res.as_buffer_alignment       = kDefaultAsBufferAlignment;
    res.available_rt_budget_bytes = avail_budget;
    return res;
#endif
}

bool validate_rt_function_table(NegotiationResult &negotiation,
                                const FunctionTableStatus &funcs) noexcept {
    if (!negotiation.rt_enabled) {
        return false;
    }
    const bool ok =
        funcs.has_get_buffer_device_address &&
        funcs.has_create_accel_struct &&
        funcs.has_destroy_accel_struct &&
        funcs.has_get_accel_struct_build_sizes &&
        funcs.has_get_accel_struct_device_address &&
        funcs.has_cmd_build_accel_structs;
    if (!ok) {
        negotiation.rt_enabled      = false;
        negotiation.effective_path  = LightingPath::RasterFallback;
        negotiation.fallback_reason = FallbackReason::FunctionLoadFailed;
        std::snprintf(negotiation.fallback_detail, sizeof(negotiation.fallback_detail),
                      "Required Vulkan KHR RT device proc missing; falling back to raster lighting");
        return false;
    }
    return true;
}

#if TK_RT_ENABLED && TK_RT_USE_VULKAN_HEADERS
void build_vulkan_feature_chain(const NegotiationResult &neg,
                                VulkanRtFeatureChain &out_chain,
                                void *existing_pNext) noexcept {
    std::memset(&out_chain, 0, sizeof(out_chain));
    out_chain.pNext_head = existing_pNext;
    if (!neg.rt_enabled) {
        return;
    }

    void *tail = existing_pNext;

    if (neg.feature_chain.enable_synchronization2) {
        out_chain.sync2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES;
        out_chain.sync2.pNext = tail;
        out_chain.sync2.synchronization2 = VK_TRUE;
        tail = &out_chain.sync2;
    }

    out_chain.desc_indexing.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES;
    out_chain.desc_indexing.pNext = tail;
    out_chain.desc_indexing.runtimeDescriptorArray = VK_TRUE;
    out_chain.desc_indexing.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    out_chain.desc_indexing.descriptorBindingPartiallyBound = VK_TRUE;
    tail = &out_chain.desc_indexing;

    out_chain.ray_query.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
    out_chain.ray_query.pNext = tail;
    out_chain.ray_query.rayQuery = VK_TRUE;
    tail = &out_chain.ray_query;

    out_chain.accel.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    out_chain.accel.pNext = tail;
    out_chain.accel.accelerationStructure = VK_TRUE;
    tail = &out_chain.accel;

    out_chain.bda.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES;
    out_chain.bda.pNext = tail;
    out_chain.bda.bufferDeviceAddress = VK_TRUE;
    tail = &out_chain.bda;

    out_chain.pNext_head = tail;
}

FunctionTableStatus load_vulkan_rt_dispatch(VkDevice device,
                                            PFN_vkGetDeviceProcAddr get_device_proc_addr,
                                            VulkanRtDispatch &out_dispatch) noexcept {
    std::memset(&out_dispatch, 0, sizeof(out_dispatch));
    FunctionTableStatus st{};
    if (device == VK_NULL_HANDLE || !get_device_proc_addr) {
        return st;
    }
    auto load = [&](const char *name) noexcept -> PFN_vkVoidFunction {
        return get_device_proc_addr(device, name);
    };

    out_dispatch.get_buffer_device_address =
        reinterpret_cast<PFN_vkGetBufferDeviceAddress>(load("vkGetBufferDeviceAddress"));
    if (!out_dispatch.get_buffer_device_address) {
        out_dispatch.get_buffer_device_address =
            reinterpret_cast<PFN_vkGetBufferDeviceAddress>(load("vkGetBufferDeviceAddressKHR"));
    }
    out_dispatch.create_accel_struct =
        reinterpret_cast<PFN_vkCreateAccelerationStructureKHR>(load("vkCreateAccelerationStructureKHR"));
    out_dispatch.destroy_accel_struct =
        reinterpret_cast<PFN_vkDestroyAccelerationStructureKHR>(load("vkDestroyAccelerationStructureKHR"));
    out_dispatch.get_accel_struct_build_sizes =
        reinterpret_cast<PFN_vkGetAccelerationStructureBuildSizesKHR>(
            load("vkGetAccelerationStructureBuildSizesKHR"));
    out_dispatch.get_accel_struct_device_address =
        reinterpret_cast<PFN_vkGetAccelerationStructureDeviceAddressKHR>(
            load("vkGetAccelerationStructureDeviceAddressKHR"));
    out_dispatch.cmd_build_accel_structs =
        reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresKHR>(
            load("vkCmdBuildAccelerationStructuresKHR"));
    out_dispatch.cmd_copy_accel_struct =
        reinterpret_cast<PFN_vkCmdCopyAccelerationStructureKHR>(
            load("vkCmdCopyAccelerationStructureKHR"));
    out_dispatch.cmd_write_accel_struct_props =
        reinterpret_cast<PFN_vkCmdWriteAccelerationStructuresPropertiesKHR>(
            load("vkCmdWriteAccelerationStructuresPropertiesKHR"));

    st.has_get_buffer_device_address         = (out_dispatch.get_buffer_device_address != nullptr);
    st.has_create_accel_struct               = (out_dispatch.create_accel_struct != nullptr);
    st.has_destroy_accel_struct              = (out_dispatch.destroy_accel_struct != nullptr);
    st.has_get_accel_struct_build_sizes      = (out_dispatch.get_accel_struct_build_sizes != nullptr);
    st.has_get_accel_struct_device_address   = (out_dispatch.get_accel_struct_device_address != nullptr);
    st.has_cmd_build_accel_structs           = (out_dispatch.cmd_build_accel_structs != nullptr);
    st.has_cmd_copy_accel_struct             = (out_dispatch.cmd_copy_accel_struct != nullptr);
    st.has_cmd_write_accel_struct_properties = (out_dispatch.cmd_write_accel_struct_props != nullptr);
    return st;
}
#endif /* TK_RT_ENABLED && TK_RT_USE_VULKAN_HEADERS */

/* =========================================================================
 * 2. Texture & Reflection Probe Helpers
 * ========================================================================= */

void Texture2D::build_mip_chain_from_base(uint32_t w,
                                          uint32_t h,
                                          const std::vector<uint8_t> &rgba8) {
    mips.clear();
    width  = w;
    height = h;
    if (w == 0u || h == 0u || rgba8.size() < static_cast<size_t>(w) * h * 4u) {
        return;
    }
    mips.push_back(rgba8);
    uint32_t cw = w;
    uint32_t ch = h;
    while (cw > 1u || ch > 1u) {
        const uint32_t nw = std::max(1u, cw >> 1u);
        const uint32_t nh = std::max(1u, ch >> 1u);
        const std::vector<uint8_t> &prev = mips.back();
        std::vector<uint8_t> next(static_cast<size_t>(nw) * nh * 4u, 0u);
        for (uint32_t y = 0u; y < nh; ++y) {
            for (uint32_t x = 0u; x < nw; ++x) {
                const uint32_t sx0 = std::min(cw - 1u, x * 2u);
                const uint32_t sx1 = std::min(cw - 1u, x * 2u + 1u);
                const uint32_t sy0 = std::min(ch - 1u, y * 2u);
                const uint32_t sy1 = std::min(ch - 1u, y * 2u + 1u);
                const size_t idx[4] = {
                    (static_cast<size_t>(sy0) * cw + sx0) * 4u,
                    (static_cast<size_t>(sy0) * cw + sx1) * 4u,
                    (static_cast<size_t>(sy1) * cw + sx0) * 4u,
                    (static_cast<size_t>(sy1) * cw + sx1) * 4u,
                };
                for (size_t c = 0u; c < 4u; ++c) {
                    const uint32_t sum =
                        static_cast<uint32_t>(prev[idx[0] + c]) +
                        static_cast<uint32_t>(prev[idx[1] + c]) +
                        static_cast<uint32_t>(prev[idx[2] + c]) +
                        static_cast<uint32_t>(prev[idx[3] + c]);
                    next[(static_cast<size_t>(y) * nw + x) * 4u + c] =
                        static_cast<uint8_t>((sum + 2u) >> 2u);
                }
            }
        }
        mips.push_back(std::move(next));
        cw = nw;
        ch = nh;
    }
}

Vec4 Texture2D::sample_lod(float u, float v, float lod) const noexcept {
    if (mips.empty() || width == 0u || height == 0u) {
        return {1.0f, 1.0f, 1.0f, 1.0f};
    }
    const float max_lod = static_cast<float>(mips.size() - 1u);
    const float clamped = clampf(lod, 0.0f, max_lod);
    const uint32_t mip0 = static_cast<uint32_t>(std::floor(clamped));
    const uint32_t mip1 = std::min(static_cast<uint32_t>(mips.size() - 1u), mip0 + 1u);
    const float frac = clamped - static_cast<float>(mip0);

    auto sample_mip = [&](uint32_t mip_idx) noexcept -> Vec4 {
        const uint32_t mw = std::max(1u, width >> mip_idx);
        const uint32_t mh = std::max(1u, height >> mip_idx);
        float wu = u - std::floor(u);
        float wv = v - std::floor(v);
        if (wu < 0.0f) wu += 1.0f;
        if (wv < 0.0f) wv += 1.0f;
        const uint32_t ix = std::min(mw - 1u, static_cast<uint32_t>(wu * static_cast<float>(mw)));
        const uint32_t iy = std::min(mh - 1u, static_cast<uint32_t>(wv * static_cast<float>(mh)));
        const size_t base = (static_cast<size_t>(iy) * mw + ix) * 4u;
        const std::vector<uint8_t> &buf = mips[mip_idx];
        constexpr float inv255 = 1.0f / 255.0f;
        return {
            static_cast<float>(buf[base + 0u]) * inv255,
            static_cast<float>(buf[base + 1u]) * inv255,
            static_cast<float>(buf[base + 2u]) * inv255,
            static_cast<float>(buf[base + 3u]) * inv255,
        };
    };

    const Vec4 c0 = sample_mip(mip0);
    if (mip0 == mip1 || frac <= 1e-5f) {
        return c0;
    }
    const Vec4 c1 = sample_mip(mip1);
    return {
        c0.x + (c1.x - c0.x) * frac,
        c0.y + (c1.y - c0.y) * frac,
        c0.z + (c1.z - c0.z) * frac,
        c0.w + (c1.w - c0.w) * frac,
    };
}

float Texture2D::sample_alpha_cutout(float u, float v) const noexcept {
    return sample_lod(u, v, 0.0f).w;
}

Vec3 ReflectionProbe::evaluate(const Vec3 &dir, float roughness) const noexcept {
    const Vec3 d = normalize_safe(dir, {0.0f, 1.0f, 0.0f});
    /* Broaden vertical gradient on rougher surfaces to approximate prefiltered mip. */
    const float sharpen = 1.0f - 0.65f * clampf(roughness, 0.0f, 1.0f);
    const float y = clampf(d.y * sharpen, -1.0f, 1.0f);
    if (y >= 0.0f) {
        return mix_vec3(horizon_color, zenith_color, y);
    }
    return mix_vec3(horizon_color, ground_color, -y);
}

/* =========================================================================
 * 3. Ray-Origin Biasing & Ray-Cone Helpers (Exact GLSL Parity)
 * ========================================================================= */

Vec3 offset_ray_origin(const Vec3 &world_pos, const Vec3 &geom_normal) noexcept {
    /* Carsten Wachter & Nikolaus Binder (Ray Tracing Gems Ch. 6):
     * Scales offset strictly to IEEE-754 float precision at world_pos rather
     * than applying a large universal bias that erases foot contact shadows. */
    constexpr float kOrigin     = 1.0f / 32.0f;
    constexpr float kFloatScale = 1.0f / 65536.0f;
    constexpr float kIntScale   = 256.0f;

    const Vec3 n = normalize_safe(geom_normal, {0.0f, 1.0f, 0.0f});
    auto offset_comp = [&](float p_val, float n_val) noexcept -> float {
        const int32_t of_i = static_cast<int32_t>(kIntScale * n_val);
        int32_t bits = 0;
        std::memcpy(&bits, &p_val, sizeof(bits));
        bits += (p_val < 0.0f) ? -of_i : of_i;
        float p_i = 0.0f;
        std::memcpy(&p_i, &bits, sizeof(p_i));
        return (std::fabs(p_val) < kOrigin) ? (p_val + kFloatScale * n_val) : p_i;
    };

    return {
        offset_comp(world_pos.x, n.x),
        offset_comp(world_pos.y, n.y),
        offset_comp(world_pos.z, n.z),
    };
}

float compute_effective_roughness(float roughness, float wetness) noexcept {
    const float r = clampf(roughness, 0.02f, 1.0f);
    const float w = clampf(wetness, 0.0f, 1.0f);
    /* Wetness / fresh blood smoothly lowers effective roughness toward a glossy wet film. */
    return clampf(r * (1.0f - 0.88f * w) + 0.02f * w, 0.02f, 1.0f);
}

float compute_ray_cone_mip(float cone_width_at_hit,
                           float abs_ndotr,
                           float tri_world_area,
                           float tri_uv_area,
                           uint32_t tex_width,
                           uint32_t tex_height,
                           uint32_t mip_count) noexcept {
    if (mip_count <= 1u || tex_width == 0u || tex_height == 0u) {
        return 0.0f;
    }
    const float safe_world = std::max(tri_world_area, 1e-6f);
    const float safe_uv    = std::max(tri_uv_area, 1e-6f);
    const float texels_per_unit =
        std::sqrt((safe_uv * static_cast<float>(tex_width) * static_cast<float>(tex_height)) /
                  safe_world);
    const float footprint_texels =
        (std::max(cone_width_at_hit, 1e-5f) * texels_per_unit) / std::max(abs_ndotr, 0.1f);
    const float raw_mip = std::log2(std::max(footprint_texels, 1.0f));
    return clampf(raw_mip, 0.0f, static_cast<float>(mip_count - 1u));
}

/* =========================================================================
 * 4. RtSceneManager Implementation (BLAS / TLAS / BVH / Parity Evaluators)
 * ========================================================================= */

RtSceneManager::RtSceneManager() = default;
RtSceneManager::~RtSceneManager() = default;

bool RtSceneManager::initialize(const NegotiationResult &negotiation,
                                const ManagerConfig &config) {
    negotiation_ = negotiation;
    config_      = config;
    reset_arena();
    stats_ = ManagerStats{};
    for (uint32_t i = 0u; i < kMaxFramesInFlight; ++i) {
        fence_slots_[i] = FrameFenceSlot{};
    }
    return negotiation_.startup_ok;
}

void RtSceneManager::reset_arena() {
    active_arena_id_      = 0ull;
    active_arena_blas_id_ = 0ull;
    last_pose_serial_     = 0ull;
    blas_pool_.clear();
    tlas_instances_.clear();
    tlas_nodes_.clear();
    tlas_inst_indices_.clear();
    deform_bindings_.clear();
}

void RtSceneManager::register_material(const Material &mat) {
    for (Material &existing : materials_) {
        if (existing.material_id == mat.material_id) {
            existing = mat;
            return;
        }
    }
    materials_.push_back(mat);
}

void RtSceneManager::register_texture(const Texture2D &tex) {
    for (Texture2D &existing : textures_) {
        if (existing.texture_id == tex.texture_id) {
            existing = tex;
            return;
        }
    }
    textures_.push_back(tex);
}

const Material *RtSceneManager::find_material(uint32_t material_id) const noexcept {
    for (const Material &m : materials_) {
        if (m.material_id == material_id) return &m;
    }
    return nullptr;
}

const Texture2D *RtSceneManager::find_texture(uint32_t texture_id) const noexcept {
    for (const Texture2D &t : textures_) {
        if (t.texture_id == texture_id) return &t;
    }
    return nullptr;
}

BlasRecord *RtSceneManager::find_blas_mut(uint64_t blas_id) noexcept {
    for (BlasRecord &b : blas_pool_) {
        if (b.blas_id == blas_id && !b.pending_retire) return &b;
    }
    return nullptr;
}

const BlasRecord *RtSceneManager::find_blas(uint64_t blas_id) const noexcept {
    for (const BlasRecord &b : blas_pool_) {
        if (b.blas_id == blas_id && !b.pending_retire) return &b;
    }
    return nullptr;
}

BlasRecord *RtSceneManager::find_rigid_blas_by_key_mut(uint64_t mesh_key) noexcept {
    for (BlasRecord &b : blas_pool_) {
        if (!b.pending_retire &&
            b.geom_class == GeometryClass::RigidLimb &&
            b.mesh_key == mesh_key) {
            return &b;
        }
    }
    return nullptr;
}

const BlasRecord *RtSceneManager::find_deforming_blas_for_instance(
    uint64_t instance_id) const noexcept {
    for (const DeformingBinding &bind : deform_bindings_) {
        if (bind.instance_id == instance_id) {
            return find_blas(bind.blas_id);
        }
    }
    return nullptr;
}

void RtSceneManager::build_blas_bvh(BlasRecord &blas, const MeshData &mesh) {
    blas.vertices = mesh.vertices;
    blas.triangles.clear();
    blas.opaque_range_count = 0u;
    blas.cutout_range_count = 0u;
    blas.opaque_prim_count  = 0u;
    blas.cutout_prim_count  = 0u;

    /* Separate OPAQUE and CUTOUT geometry ranges explicitly (M7 item 1). */
    for (uint32_t r_idx = 0u; r_idx < static_cast<uint32_t>(mesh.ranges.size()); ++r_idx) {
        const GeometryRange &r = mesh.ranges[r_idx];
        const uint32_t tri_cnt = r.index_count / 3u;
        if (r.alpha_mode == AlphaMode::Opaque) {
            ++blas.opaque_range_count;
            blas.opaque_prim_count += tri_cnt;
        } else {
            ++blas.cutout_range_count;
            blas.cutout_prim_count += tri_cnt;
        }
        for (uint32_t t = 0u; t < tri_cnt; ++t) {
            const uint32_t base = r.first_index + t * 3u;
            if (base + 2u >= static_cast<uint32_t>(mesh.indices.size())) break;
            const uint32_t i0 = mesh.indices[base + 0u];
            const uint32_t i1 = mesh.indices[base + 1u];
            const uint32_t i2 = mesh.indices[base + 2u];
            if (i0 >= blas.vertices.size() ||
                i1 >= blas.vertices.size() ||
                i2 >= blas.vertices.size()) {
                continue;
            }
            BlasTriangle bt{};
            bt.v0          = i0;
            bt.v1          = i1;
            bt.v2          = i2;
            bt.material_id = r.material_id;
            bt.alpha_mode  = r.alpha_mode;
            bt.range_index = r_idx;
            blas.triangles.push_back(bt);
        }
    }

    const uint32_t total_tris = static_cast<uint32_t>(blas.triangles.size());
    blas.tri_indices.resize(total_tris);
    for (uint32_t i = 0u; i < total_tris; ++i) {
        blas.tri_indices[i] = i;
    }

    blas.nodes.clear();
    blas.local_bounds = Aabb{};

    if (total_tris == 0u) {
        blas.as_buffer_bytes      = align_up(256ull, negotiation_.as_buffer_alignment);
        blas.build_scratch_bytes  = align_up(256ull, negotiation_.scratch_alignment);
        blas.update_scratch_bytes = align_up(256ull, negotiation_.scratch_alignment);
        return;
    }

    blas.nodes.reserve(static_cast<size_t>(total_tris) * 2u);
    BvhNode root{};
    root.left_first = 0u;
    root.tri_count  = total_tris;
    blas.nodes.push_back(root);

    auto update_node_bounds = [&](uint32_t node_idx) {
        BvhNode &node = blas.nodes[node_idx];
        node.bounds = Aabb{};
        for (uint32_t i = 0u; i < node.tri_count; ++i) {
            const BlasTriangle &tri = blas.triangles[blas.tri_indices[node.left_first + i]];
            node.bounds.expand(blas.vertices[tri.v0].pos);
            node.bounds.expand(blas.vertices[tri.v1].pos);
            node.bounds.expand(blas.vertices[tri.v2].pos);
        }
    };

    auto tri_centroid = [&](uint32_t tri_id) -> Vec3 {
        const BlasTriangle &tri = blas.triangles[tri_id];
        const Vec3 &p0 = blas.vertices[tri.v0].pos;
        const Vec3 &p1 = blas.vertices[tri.v1].pos;
        const Vec3 &p2 = blas.vertices[tri.v2].pos;
        return {(p0.x + p1.x + p2.x) * (1.0f / 3.0f),
                (p0.y + p1.y + p2.y) * (1.0f / 3.0f),
                (p0.z + p1.z + p2.z) * (1.0f / 3.0f)};
    };

    /* Iterative median/midpoint split stack (zero recursion overflow risk). */
    std::vector<uint32_t> stack;
    stack.push_back(0u);
    update_node_bounds(0u);

    while (!stack.empty()) {
        const uint32_t node_idx = stack.back();
        stack.pop_back();

        const uint32_t first = blas.nodes[node_idx].left_first;
        const uint32_t count = blas.nodes[node_idx].tri_count;
        if (count <= 2u) {
            continue;
        }

        Aabb centroid_bounds{};
        for (uint32_t i = 0u; i < count; ++i) {
            centroid_bounds.expand(tri_centroid(blas.tri_indices[first + i]));
        }
        const Vec3 extent = centroid_bounds.max_pt - centroid_bounds.min_pt;
        int axis = 0;
        if (extent.y > extent.x) axis = 1;
        if ((axis == 0 && extent.z > extent.x) || (axis == 1 && extent.z > extent.y)) axis = 2;

        const float axis_extent = (axis == 0) ? extent.x : ((axis == 1) ? extent.y : extent.z);
        if (axis_extent <= 1e-6f) {
            continue;
        }

        const float split_pos =
            (axis == 0)
                ? 0.5f * (centroid_bounds.min_pt.x + centroid_bounds.max_pt.x)
                : ((axis == 1)
                       ? 0.5f * (centroid_bounds.min_pt.y + centroid_bounds.max_pt.y)
                       : 0.5f * (centroid_bounds.min_pt.z + centroid_bounds.max_pt.z));

        uint32_t i = first;
        uint32_t j = first + count - 1u;
        while (i <= j) {
            const Vec3 c = tri_centroid(blas.tri_indices[i]);
            const float cv = (axis == 0) ? c.x : ((axis == 1) ? c.y : c.z);
            if (cv < split_pos) {
                ++i;
            } else {
                std::swap(blas.tri_indices[i], blas.tri_indices[j]);
                if (j == 0u) break;
                --j;
            }
        }
        uint32_t left_count = i - first;
        if (left_count == 0u || left_count == count) {
            left_count = count / 2u;
        }

        const uint32_t left_child  = static_cast<uint32_t>(blas.nodes.size());
        const uint32_t right_child = left_child + 1u;
        blas.nodes.push_back(BvhNode{Aabb{}, first, left_count});
        blas.nodes.push_back(BvhNode{Aabb{}, first + left_count, count - left_count});

        blas.nodes[node_idx].left_first = left_child;
        blas.nodes[node_idx].tri_count  = 0u;

        update_node_bounds(left_child);
        update_node_bounds(right_child);
        stack.push_back(right_child);
        stack.push_back(left_child);
    }

    blas.local_bounds           = blas.nodes[0u].bounds;
    blas.topology_version       = mesh.topology_version;
    blas.initial_sah_area       = compute_bvh_sah_area(blas.nodes);
    blas.current_sah_area       = blas.initial_sah_area;
    blas.consecutive_refits     = 0u;
    blas.baseline_nodes_per_ray = std::max(2.0f, std::log2(static_cast<float>(total_tris + 2u)) * 2.0f);
    blas.measured_rays          = 0ull;
    blas.measured_node_visits   = 0ull;

    /* Conservative Vulkan AS buffer & scratch sizing estimates, aligned per device properties. */
    const uint64_t raw_as_bytes      = 512ull + static_cast<uint64_t>(total_tris) * 160ull;
    const uint64_t raw_build_scratch = 1024ull + static_cast<uint64_t>(total_tris) * 192ull;
    const uint64_t raw_upd_scratch   = 512ull + static_cast<uint64_t>(total_tris) * 64ull;
    blas.as_buffer_bytes      = align_up(raw_as_bytes, negotiation_.as_buffer_alignment);
    blas.build_scratch_bytes  = align_up(raw_build_scratch, negotiation_.scratch_alignment);
    blas.update_scratch_bytes = align_up(raw_upd_scratch, negotiation_.scratch_alignment);
}

void RtSceneManager::refit_blas_bvh(BlasRecord &blas, const MeshData &mesh) {
    blas.vertices = mesh.vertices;
    if (blas.nodes.empty()) {
        return;
    }
    /* Bottom-up AABB refit: nodes are created parent-before-children so reverse walk is exact. */
    for (int32_t idx = static_cast<int32_t>(blas.nodes.size()) - 1; idx >= 0; --idx) {
        BvhNode &node = blas.nodes[static_cast<size_t>(idx)];
        node.bounds = Aabb{};
        if (node.tri_count > 0u) {
            for (uint32_t i = 0u; i < node.tri_count; ++i) {
                const BlasTriangle &tri = blas.triangles[blas.tri_indices[node.left_first + i]];
                node.bounds.expand(blas.vertices[tri.v0].pos);
                node.bounds.expand(blas.vertices[tri.v1].pos);
                node.bounds.expand(blas.vertices[tri.v2].pos);
            }
        } else {
            node.bounds.expand(blas.nodes[node.left_first].bounds);
            node.bounds.expand(blas.nodes[node.left_first + 1u].bounds);
        }
    }
    blas.local_bounds     = blas.nodes[0u].bounds;
    blas.current_sah_area = compute_bvh_sah_area(blas.nodes);
    ++blas.refit_count;
    ++blas.consecutive_refits;
}

uint64_t RtSceneManager::register_static_arena(uint64_t arena_id, const MeshData &arena_mesh) {
    if (active_arena_id_ == arena_id && active_arena_blas_id_ != 0ull) {
        BlasRecord *existing = find_blas_mut(active_arena_blas_id_);
        if (existing) {
            existing->last_action = BlasUpdateAction::Reused;
            return existing->blas_id;
        }
    }
    /* New arena: retire old static arena BLAS if present. */
    if (active_arena_blas_id_ != 0ull) {
        if (BlasRecord *old = find_blas_mut(active_arena_blas_id_)) {
            old->pending_retire = true;
            old->retired_at_fence = last_pose_serial_;
        }
    }

    BlasRecord rec{};
    rec.blas_id      = next_blas_id_++;
    rec.mesh_key     = arena_mesh.mesh_key ? arena_mesh.mesh_key : arena_id;
    rec.geom_class   = GeometryClass::StaticArena;
    rec.allow_update = false;
    rec.rebuild_count = 1u;
    rec.last_action  = BlasUpdateAction::BuiltFresh;
    build_blas_bvh(rec, arena_mesh);

    const uint64_t id = rec.blas_id;
    blas_pool_.push_back(std::move(rec));
    active_arena_id_      = arena_id;
    active_arena_blas_id_ = id;
    ++stats_.total_arena_blas_builds;
    return id;
}

uint64_t RtSceneManager::register_or_get_rigid_limb(const MeshData &limb_mesh,
                                                    bool *out_was_reused) {
    if (BlasRecord *existing = find_rigid_blas_by_key_mut(limb_mesh.mesh_key)) {
        if (existing->topology_version == limb_mesh.topology_version) {
            existing->last_action = BlasUpdateAction::Reused;
            ++existing->ref_count;
            ++stats_.total_rigid_blas_reuses;
            if (out_was_reused) *out_was_reused = true;
            return existing->blas_id;
        }
    }

    BlasRecord rec{};
    rec.blas_id       = next_blas_id_++;
    rec.mesh_key      = limb_mesh.mesh_key;
    rec.geom_class    = GeometryClass::RigidLimb;
    rec.allow_update  = false;
    rec.ref_count     = 1u;
    rec.rebuild_count = 1u;
    rec.last_action   = BlasUpdateAction::BuiltFresh;
    build_blas_bvh(rec, limb_mesh);

    const uint64_t id = rec.blas_id;
    blas_pool_.push_back(std::move(rec));
    ++stats_.total_rigid_blas_builds;
    if (out_was_reused) *out_was_reused = false;
    return id;
}

void RtSceneManager::note_blas_traversal_sample(uint64_t blas_id, uint32_t node_visits) {
    if (BlasRecord *b = find_blas_mut(blas_id)) {
        ++b->measured_rays;
        b->measured_node_visits += node_visits;
    }
}

void RtSceneManager::build_tlas_bvh() {
    tlas_nodes_.clear();
    const uint32_t count = static_cast<uint32_t>(tlas_instances_.size());
    tlas_inst_indices_.resize(count);
    for (uint32_t i = 0u; i < count; ++i) {
        tlas_inst_indices_[i] = i;
    }
    if (count == 0u) return;

    tlas_nodes_.reserve(static_cast<size_t>(count) * 2u);
    tlas_nodes_.push_back(BvhNode{Aabb{}, 0u, count});

    auto update_bounds = [&](uint32_t idx) {
        BvhNode &n = tlas_nodes_[idx];
        n.bounds = Aabb{};
        for (uint32_t i = 0u; i < n.tri_count; ++i) {
            n.bounds.expand(tlas_instances_[tlas_inst_indices_[n.left_first + i]].world_bounds);
        }
    };

    update_bounds(0u);
    std::vector<uint32_t> stack;
    stack.push_back(0u);

    while (!stack.empty()) {
        const uint32_t idx = stack.back();
        stack.pop_back();
        const uint32_t first = tlas_nodes_[idx].left_first;
        const uint32_t cnt   = tlas_nodes_[idx].tri_count;
        if (cnt <= 1u) continue;

        Aabb cb{};
        for (uint32_t i = 0u; i < cnt; ++i) {
            cb.expand(tlas_instances_[tlas_inst_indices_[first + i]].world_bounds.centroid());
        }
        const Vec3 ext = cb.max_pt - cb.min_pt;
        int axis = 0;
        if (ext.y > ext.x) axis = 1;
        if ((axis == 0 && ext.z > ext.x) || (axis == 1 && ext.z > ext.y)) axis = 2;

        const float split =
            (axis == 0) ? 0.5f * (cb.min_pt.x + cb.max_pt.x)
                        : ((axis == 1) ? 0.5f * (cb.min_pt.y + cb.max_pt.y)
                                       : 0.5f * (cb.min_pt.z + cb.max_pt.z));
        uint32_t i = first;
        uint32_t j = first + cnt - 1u;
        while (i <= j) {
            const Vec3 c = tlas_instances_[tlas_inst_indices_[i]].world_bounds.centroid();
            const float cv = (axis == 0) ? c.x : ((axis == 1) ? c.y : c.z);
            if (cv < split) {
                ++i;
            } else {
                std::swap(tlas_inst_indices_[i], tlas_inst_indices_[j]);
                if (j == 0u) break;
                --j;
            }
        }
        uint32_t left_cnt = i - first;
        if (left_cnt == 0u || left_cnt == cnt) {
            left_cnt = cnt / 2u;
        }

        const uint32_t left_child  = static_cast<uint32_t>(tlas_nodes_.size());
        const uint32_t right_child = left_child + 1u;
        tlas_nodes_.push_back(BvhNode{Aabb{}, first, left_cnt});
        tlas_nodes_.push_back(BvhNode{Aabb{}, first + left_cnt, cnt - left_cnt});
        tlas_nodes_[idx].left_first = left_child;
        tlas_nodes_[idx].tri_count  = 0u;
        update_bounds(left_child);
        update_bounds(right_child);
        stack.push_back(right_child);
        stack.push_back(left_child);
    }
}

TlasBuildReport RtSceneManager::build_pose(const PoseBuildInput &pose) {
    TlasBuildReport rep{};
    rep.rt_active   = negotiation_.rt_enabled;
    rep.pose_serial = pose.pose_serial;

    current_scene_epoch_ = pose.scene_epoch;
    current_cut_epoch_   = pose.cut_epoch;
    last_pose_serial_    = pose.pose_serial;

    /* Compute deterministic hash of visible world instances/parts for history invalidation. */
    uint32_t vis_hash = 2166136261u;
    tlas_instances_.clear();

    uint64_t scratch_cursor = 0ull;
    bool skinned_this_pose  = false;
    bool blas_built_or_refit = false;

    for (const InstanceInput &in : pose.instances) {
        /* Strictly exclude tiny droplets, thin mist, and 2D/effect billboards from AS! */
        if (in.geom_class == GeometryClass::ParticleDroplet) {
            ++rep.excluded_droplet_count;
            continue;
        }
        if (in.geom_class == GeometryClass::ThinMist) {
            ++rep.excluded_mist_count;
            continue;
        }
        if (in.geom_class == GeometryClass::EffectBillboard) {
            ++rep.excluded_billboard_count;
            continue;
        }
        /* Strictly exclude stock blob shadows & static shadow patches from AS
         * so path-traced / ray-traced lighting casts all real shadows cleanly. */
        if (in.geom_class == GeometryClass::StockShadowBlob) {
            ++rep.excluded_shadow_blob_count;
            continue;
        }
        if (in.geom_class == GeometryClass::StaticShadow) {
            ++rep.excluded_static_shadow_count;
            continue;
        }
        /* Strictly exclude hidden/severed limbs: NEVER resurrect as a shadow/reflection caster! */
        if (!in.visible_in_world) {
            ++rep.excluded_hidden_limb_count;
            continue;
        }

        vis_hash = fnv1a_step(vis_hash, in.instance_id);
        vis_hash = fnv1a_step(vis_hash, static_cast<uint64_t>(in.part_index));
        vis_hash = fnv1a_step(vis_hash, static_cast<uint64_t>(in.topology_version));

        if (!negotiation_.rt_enabled) {
            /* Raster fallback does not build Vulkan acceleration structures. */
            continue;
        }

        uint64_t blas_id = 0ull;

        if (in.geom_class == GeometryClass::StaticArena) {
            if (active_arena_id_ == pose.arena_id && active_arena_blas_id_ != 0ull) {
                blas_id = active_arena_blas_id_;
            } else if (in.mesh) {
                blas_id = register_static_arena(pose.arena_id, *in.mesh);
                ++rep.arena_blas_built_count;
                blas_built_or_refit = true;
                if (const BlasRecord *b = find_blas(blas_id)) {
                    scratch_cursor = align_up(scratch_cursor, negotiation_.scratch_alignment);
                    scratch_cursor += b->build_scratch_bytes;
                }
            }
        } else if (in.geom_class == GeometryClass::RigidLimb ||
                   in.geom_class == GeometryClass::LightBlocker) {
            if (BlasRecord *existing = find_rigid_blas_by_key_mut(in.mesh_key)) {
                blas_id = existing->blas_id;
                existing->last_action = BlasUpdateAction::Reused;
                ++rep.rigid_blas_shared_hits;
                ++stats_.total_rigid_blas_reuses;
            } else if (in.mesh) {
                bool reused = false;
                blas_id = register_or_get_rigid_limb(*in.mesh, &reused);
                if (reused) {
                    ++rep.rigid_blas_shared_hits;
                } else {
                    ++rep.rigid_blas_built_count;
                    blas_built_or_refit = true;
                    if (const BlasRecord *b = find_blas(blas_id)) {
                        scratch_cursor = align_up(scratch_cursor, negotiation_.scratch_alignment);
                        scratch_cursor += b->build_scratch_bytes;
                    }
                }
            }
        } else if (in.geom_class == GeometryClass::DeformingMesh) {
            if (!in.mesh) {
                continue;
            }
            skinned_this_pose = true;
            BlasRecord *existing = nullptr;
            for (const DeformingBinding &bind : deform_bindings_) {
                if (bind.instance_id == in.instance_id) {
                    existing = find_blas_mut(bind.blas_id);
                    break;
                }
            }

            if (!existing) {
                BlasRecord rec{};
                rec.blas_id       = next_blas_id_++;
                rec.mesh_key      = in.mesh->mesh_key ? in.mesh->mesh_key : in.instance_id;
                rec.geom_class    = GeometryClass::DeformingMesh;
                rec.allow_update  = true;
                rec.rebuild_count = 1u;
                rec.last_action   = BlasUpdateAction::BuiltFresh;
                build_blas_bvh(rec, *in.mesh);
                blas_id = rec.blas_id;
                scratch_cursor = align_up(scratch_cursor, negotiation_.scratch_alignment);
                scratch_cursor += rec.build_scratch_bytes;
                blas_pool_.push_back(std::move(rec));
                deform_bindings_.push_back({in.instance_id, blas_id});
                ++stats_.total_deform_blas_builds;
                blas_built_or_refit = true;
            } else {
                const bool topo_changed =
                    (existing->topology_version != in.mesh->topology_version) ||
                    (existing->vertices.size() != in.mesh->vertices.size()) ||
                    (existing->triangles.size() * 3u != in.mesh->indices.size());

                if (topo_changed) {
                    /* Topology changed: retire old BLAS on GPU fence and build a fresh BLAS. */
                    existing->pending_retire   = true;
                    existing->retired_at_fence = pose.fence_value;

                    BlasRecord rec{};
                    rec.blas_id       = next_blas_id_++;
                    rec.mesh_key      = in.mesh->mesh_key ? in.mesh->mesh_key : in.instance_id;
                    rec.geom_class    = GeometryClass::DeformingMesh;
                    rec.allow_update  = true;
                    rec.rebuild_count = existing->rebuild_count + 1u;
                    rec.last_action   = BlasUpdateAction::RebuiltTopology;
                    build_blas_bvh(rec, *in.mesh);
                    blas_id = rec.blas_id;
                    scratch_cursor = align_up(scratch_cursor, negotiation_.scratch_alignment);
                    scratch_cursor += rec.build_scratch_bytes;
                    blas_pool_.push_back(std::move(rec));
                    for (DeformingBinding &bind : deform_bindings_) {
                        if (bind.instance_id == in.instance_id) {
                            bind.blas_id = blas_id;
                            break;
                        }
                    }
                    ++rep.deform_blas_topo_rebuilds;
                    ++stats_.total_deform_topo_rebuilds;
                    blas_built_or_refit = true;
                } else {
                    /* Attempt fast refit first, then evaluate BVH degradation. */
                    refit_blas_bvh(*existing, *in.mesh);

                    const float sah_ratio =
                        (existing->initial_sah_area > 1e-6f)
                            ? (existing->current_sah_area / existing->initial_sah_area)
                            : 1.0f;
                    const float measured_avg_visits =
                        (existing->measured_rays >= 16ull)
                            ? (static_cast<float>(existing->measured_node_visits) /
                               static_cast<float>(existing->measured_rays))
                            : 0.0f;
                    const bool visit_degraded =
                        (existing->measured_rays >= 16ull) &&
                        (measured_avg_visits >
                         existing->baseline_nodes_per_ray * config_.visit_degradation_ratio);
                    const bool sah_degraded = (sah_ratio > config_.sah_degradation_ratio);
                    const bool cap_reached =
                        (existing->consecutive_refits >= config_.max_consecutive_refits);

                    if (sah_degraded || visit_degraded || cap_reached) {
                        build_blas_bvh(*existing, *in.mesh);
                        ++existing->rebuild_count;
                        existing->last_action = BlasUpdateAction::RebuiltDegradation;
                        scratch_cursor = align_up(scratch_cursor, negotiation_.scratch_alignment);
                        scratch_cursor += existing->build_scratch_bytes;
                        ++rep.deform_blas_deg_rebuilds;
                        ++stats_.total_deform_deg_rebuilds;
                    } else {
                        existing->last_action = BlasUpdateAction::Refitted;
                        scratch_cursor = align_up(scratch_cursor, negotiation_.scratch_alignment);
                        scratch_cursor += existing->update_scratch_bytes;
                        ++rep.deform_blas_refit_count;
                        ++stats_.total_deform_blas_refits;
                    }
                    blas_id = existing->blas_id;
                    blas_built_or_refit = true;
                }
            }
        }

        const BlasRecord *blas = find_blas(blas_id);
        if (!blas) continue;

        /* Preserve visible off-camera blockers in TLAS! */
        if (!in.in_camera_frustum) {
            ++rep.off_camera_included_count;
        }

        TlasInstance inst{};
        inst.instance_id           = in.instance_id;
        inst.blas_id               = blas_id;
        inst.custom_index          = static_cast<uint32_t>(tlas_instances_.size());
        inst.geom_class            = in.geom_class;
        inst.world_transform       = in.world_transform;
        inst.inv_world_transform   = invert_affine_3x4(in.world_transform);
        inst.world_bounds          = transform_aabb(in.world_transform, blas->local_bounds);
        inst.ray_mask              = in.ray_mask;
        if (in.is_high_detail_caster) {
            inst.ray_mask |= kRayMaskHighDetailShadow;
        }
        inst.in_camera_frustum     = in.in_camera_frustum;
        inst.is_moving             = in.is_moving;
        inst.is_high_detail_caster = in.is_high_detail_caster;
        tlas_instances_.push_back(inst);
    }

    current_visible_parts_hash_ = vis_hash;
    rep.visible_parts_hash      = vis_hash;
    rep.active_instance_count   = static_cast<uint32_t>(tlas_instances_.size());

    if (!negotiation_.rt_enabled) {
        return rep;
    }

    build_tlas_bvh();
    ++stats_.total_tlas_builds;

    /* Account for TLAS instance buffer (64 bytes per VkAccelerationStructureInstanceKHR) & scratch. */
    const uint64_t raw_inst_bytes  =
        static_cast<uint64_t>(std::max<size_t>(1u, tlas_instances_.size())) * 64ull;
    const uint64_t raw_tlas_bytes  =
        512ull + static_cast<uint64_t>(tlas_instances_.size()) * 128ull;
    const uint64_t raw_tlas_scratch =
        512ull + static_cast<uint64_t>(tlas_instances_.size()) * 96ull;

    scratch_cursor = align_up(scratch_cursor, negotiation_.scratch_alignment);
    scratch_cursor += align_up(raw_tlas_scratch, negotiation_.scratch_alignment);

    rep.scratch_bytes_aligned  = align_up(scratch_cursor, negotiation_.scratch_alignment);
    rep.instance_bytes_aligned = align_up(raw_inst_bytes, negotiation_.instance_alignment);
    rep.tlas_bytes_aligned     = align_up(raw_tlas_bytes, negotiation_.as_buffer_alignment);

    /* Record fenced per-frame scratch/instance slot. */
    const uint32_t slot_idx = static_cast<uint32_t>(pose.pose_serial % kMaxFramesInFlight);
    rep.fence_slot_index = slot_idx;
    FrameFenceSlot &slot = fence_slots_[slot_idx];
    slot.fence_value           = pose.fence_value;
    slot.in_flight             = true;
    slot.scratch_bytes_used    = rep.scratch_bytes_aligned;
    slot.instance_bytes_used   = rep.instance_bytes_aligned;
    slot.tlas_bytes_used       = rep.tlas_bytes_aligned;
    slot.blas_builds_this_pose = rep.arena_blas_built_count + rep.rigid_blas_built_count +
                                 rep.deform_blas_topo_rebuilds + rep.deform_blas_deg_rebuilds;
    slot.blas_refits_this_pose = rep.deform_blas_refit_count;

    /* Assemble ordered synchronization barrier plan: SKINNING -> BLAS -> TLAS -> RAY_READ. */
    BarrierPlan &bp = rep.barrier_plan;
    bp.count = 0u;
    auto push_barrier = [&](BarrierStage st,
                            uint64_t src_s2, uint64_t src_a2,
                            uint64_t dst_s2, uint64_t dst_a2,
                            uint32_t src_s1, uint32_t src_a1,
                            uint32_t dst_s1, uint32_t dst_a1) {
        if (bp.count < 4u) {
            bp.barriers[bp.count++] = SyncBarrier{
                st, src_s2, src_a2, dst_s2, dst_a2, src_s1, src_a1, dst_s1, dst_a1};
        }
    };

    if (skinned_this_pose) {
        push_barrier(BarrierStage::SkinningToBlas,
                     kStage2ComputeShader, kAccess2ShaderWrite,
                     kStage2AccelStructBuild, kAccess2ShaderRead,
                     kStage1ComputeShader, kAccess1ShaderWrite,
                     kStage1AccelStructBuild, kAccess1ShaderRead);
    }
    if (blas_built_or_refit) {
        push_barrier(BarrierStage::BlasToTlas,
                     kStage2AccelStructBuild, kAccess2AccelStructWrite,
                     kStage2AccelStructBuild, kAccess2AccelStructRead,
                     kStage1AccelStructBuild, kAccess1AccelStructWrite,
                     kStage1AccelStructBuild, kAccess1AccelStructRead);
    }
    push_barrier(BarrierStage::InstanceUploadToTlas,
                 kStage2Transfer | kStage2Host, kAccess2TransferWrite | kAccess2HostWrite,
                 kStage2AccelStructBuild, kAccess2ShaderRead,
                 kStage1Transfer, kAccess1TransferWrite,
                 kStage1AccelStructBuild, kAccess1ShaderRead);
    push_barrier(BarrierStage::TlasToRayRead,
                 kStage2AccelStructBuild, kAccess2AccelStructWrite,
                 kStage2ComputeShader, kAccess2AccelStructRead,
                 kStage1AccelStructBuild, kAccess1AccelStructWrite,
                 kStage1ComputeShader, kAccess1AccelStructRead);

    return rep;
}

uint32_t RtSceneManager::signal_frame_complete(uint64_t completed_fence) {
    for (uint32_t i = 0u; i < kMaxFramesInFlight; ++i) {
        if (fence_slots_[i].in_flight && fence_slots_[i].fence_value <= completed_fence) {
            fence_slots_[i].in_flight = false;
        }
    }
    uint32_t freed = 0u;
    auto it = blas_pool_.begin();
    while (it != blas_pool_.end()) {
        if (it->pending_retire && it->retired_at_fence <= completed_fence) {
            it = blas_pool_.erase(it);
            ++freed;
            ++stats_.total_blas_retired_freed;
        } else {
            ++it;
        }
    }
    return freed;
}

uint32_t RtSceneManager::pending_retired_blas_count() const noexcept {
    uint32_t cnt = 0u;
    for (const BlasRecord &b : blas_pool_) {
        if (b.pending_retire) ++cnt;
    }
    return cnt;
}

/* =========================================================================
 * 5. BVH Traversal & Alpha-Cutout Candidate Confirmation
 * ========================================================================= */

bool RtSceneManager::evaluate_cutout_candidate(const BlasRecord &blas,
                                               const BlasTriangle &tri,
                                               float u,
                                               float v) const noexcept {
    const Material *mat = find_material(tri.material_id);
    if (!mat) {
        return true;
    }
    if (mat->alpha_mode == AlphaMode::Opaque) {
        return true;
    }
    const Texture2D *tex = find_texture(mat->texture_id);
    if (!tex) {
        return true;
    }
    const float w = 1.0f - u - v;
    const Vec2 &uv0 = blas.vertices[tri.v0].uv;
    const Vec2 &uv1 = blas.vertices[tri.v1].uv;
    const Vec2 &uv2 = blas.vertices[tri.v2].uv;
    const float interp_u = w * uv0.x + u * uv1.x + v * uv2.x;
    const float interp_v = w * uv0.y + u * uv1.y + v * uv2.y;
    const float alpha = tex->sample_alpha_cutout(interp_u, interp_v);
    return alpha >= mat->alpha_cutoff;
}

bool RtSceneManager::intersect_blas(const BlasRecord &blas,
                                    const TlasInstance &inst,
                                    const Ray &world_ray,
                                    bool terminate_on_first_hit,
                                    float &io_closest_t,
                                    RayHit &io_hit) const noexcept {
    if (blas.nodes.empty()) {
        return false;
    }
    const Vec3 local_orig = transform_point(inst.inv_world_transform, world_ray.origin);
    const Vec3 local_dir  = transform_vector(inst.inv_world_transform, world_ray.dir);
    const Vec3 inv_ldir   = safe_inv_dir(local_dir);

    uint32_t stack[64];
    uint32_t sp = 0u;
    float root_near = 0.0f;
    if (!intersect_aabb(blas.nodes[0u].bounds, local_orig, inv_ldir,
                        world_ray.t_min, io_closest_t, root_near)) {
        return false;
    }
    stack[sp++] = 0u;

    bool hit_any = false;
    while (sp > 0u) {
        const uint32_t node_idx = stack[--sp];
        const BvhNode &node = blas.nodes[node_idx];
        ++io_hit.node_visits;

        if (node.tri_count > 0u) {
            for (uint32_t i = 0u; i < node.tri_count; ++i) {
                const uint32_t tri_id = blas.tri_indices[node.left_first + i];
                const BlasTriangle &tri = blas.triangles[tri_id];
                ++io_hit.tri_tests;

                const Vec3 &p0 = blas.vertices[tri.v0].pos;
                const Vec3 &p1 = blas.vertices[tri.v1].pos;
                const Vec3 &p2 = blas.vertices[tri.v2].pos;

                /* Moller-Trumbore ray-triangle intersection (double-sided unless culled). */
                const Vec3 e1 = p1 - p0;
                const Vec3 e2 = p2 - p0;
                const Vec3 h  = cross(local_dir, e2);
                const float det = dot(e1, h);
                if (std::fabs(det) < 1e-9f) {
                    continue;
                }
                const float inv_det = 1.0f / det;
                const Vec3 s = local_orig - p0;
                const float u = inv_det * dot(s, h);
                if (u < 0.0f || u > 1.0f) {
                    continue;
                }
                const Vec3 q = cross(s, e1);
                const float v = inv_det * dot(local_dir, q);
                if (v < 0.0f || u + v > 1.0f) {
                    continue;
                }
                const float t = inv_det * dot(e2, q);
                if (t < world_ray.t_min || t >= io_closest_t) {
                    continue;
                }

                /* Alpha-cutout candidate intersection test (mirrors rayQueryConfirmIntersectionEXT). */
                if (tri.alpha_mode == AlphaMode::Cutout) {
                    ++io_hit.cutout_alpha_tests;
                    if (!evaluate_cutout_candidate(blas, tri, u, v)) {
                        continue;
                    }
                }

                io_closest_t = t;
                hit_any      = true;

                const float w = 1.0f - u - v;
                const Vec3 local_gn = normalize_safe(cross(e1, e2));
                const Vec3 local_sn = normalize_safe(
                    blas.vertices[tri.v0].normal * w +
                    blas.vertices[tri.v1].normal * u +
                    blas.vertices[tri.v2].normal * v,
                    local_gn);
                const Vec2 &uv0 = blas.vertices[tri.v0].uv;
                const Vec2 &uv1 = blas.vertices[tri.v1].uv;
                const Vec2 &uv2 = blas.vertices[tri.v2].uv;

                const Vec3 wp0 = transform_point(inst.world_transform, p0);
                const Vec3 wp1 = transform_point(inst.world_transform, p1);
                const Vec3 wp2 = transform_point(inst.world_transform, p2);
                const float world_area = 0.5f * length(cross(wp1 - wp0, wp2 - wp0));
                const float du1 = uv1.x - uv0.x, dv1 = uv1.y - uv0.y;
                const float du2 = uv2.x - uv0.x, dv2 = uv2.y - uv0.y;
                const float uv_area = 0.5f * std::fabs(du1 * dv2 - dv1 * du2);

                Vec3 world_gn = transform_normal_with_inv(inst.inv_world_transform, local_gn);
                Vec3 world_sn = transform_normal_with_inv(inst.inv_world_transform, local_sn);
                const bool front = (dot(world_gn, world_ray.dir) < 0.0f);
                if (!front) {
                    world_gn = world_gn * -1.0f;
                    world_sn = world_sn * -1.0f;
                }

                io_hit.hit                = true;
                io_hit.t                  = t;
                io_hit.u                  = u;
                io_hit.v                  = v;
                io_hit.instance_id        = inst.instance_id;
                io_hit.custom_index       = inst.custom_index;
                io_hit.primitive_id       = tri_id;
                io_hit.material_id        = tri.material_id;
                io_hit.world_pos          = world_ray.origin + world_ray.dir * t;
                io_hit.geom_normal        = world_gn;
                io_hit.shading_normal     = world_sn;
                io_hit.uv                 = {w * uv0.x + u * uv1.x + v * uv2.x,
                                             w * uv0.y + u * uv1.y + v * uv2.y};
                io_hit.tri_world_area     = world_area;
                io_hit.tri_uv_area        = uv_area;
                io_hit.front_face         = front;
                io_hit.is_moving_instance = inst.is_moving;
                io_hit.is_high_detail_hit = inst.is_high_detail_caster;

                if (terminate_on_first_hit) {
                    return true;
                }
            }
        } else {
            const uint32_t left_idx  = node.left_first;
            const uint32_t right_idx = left_idx + 1u;
            float t_left = 0.0f, t_right = 0.0f;
            const bool hit_l = intersect_aabb(blas.nodes[left_idx].bounds, local_orig, inv_ldir,
                                              world_ray.t_min, io_closest_t, t_left);
            const bool hit_r = intersect_aabb(blas.nodes[right_idx].bounds, local_orig, inv_ldir,
                                              world_ray.t_min, io_closest_t, t_right);
            if (hit_l && hit_r) {
                if (t_left < t_right) {
                    if (sp < 64u) stack[sp++] = right_idx;
                    if (sp < 64u) stack[sp++] = left_idx;
                } else {
                    if (sp < 64u) stack[sp++] = left_idx;
                    if (sp < 64u) stack[sp++] = right_idx;
                }
            } else if (hit_l) {
                if (sp < 64u) stack[sp++] = left_idx;
            } else if (hit_r) {
                if (sp < 64u) stack[sp++] = right_idx;
            }
        }
    }
    return hit_any;
}

RayHit RtSceneManager::trace_closest(const Ray &ray, uint8_t cull_mask) const noexcept {
    RayHit best{};
    if (!negotiation_.rt_enabled || tlas_nodes_.empty()) {
        return best;
    }
    ++stats_.total_rays_traced;

    const Vec3 inv_dir = safe_inv_dir(ray.dir);
    float closest_t = ray.t_max;

    uint32_t stack[64];
    uint32_t sp = 0u;
    float root_near = 0.0f;
    if (!intersect_aabb(tlas_nodes_[0u].bounds, ray.origin, inv_dir,
                        ray.t_min, closest_t, root_near)) {
        return best;
    }
    stack[sp++] = 0u;

    while (sp > 0u) {
        const uint32_t node_idx = stack[--sp];
        const BvhNode &node = tlas_nodes_[node_idx];
        ++best.node_visits;

        if (node.tri_count > 0u) {
            for (uint32_t i = 0u; i < node.tri_count; ++i) {
                const TlasInstance &inst = tlas_instances_[tlas_inst_indices_[node.left_first + i]];
                if ((inst.ray_mask & cull_mask) == 0u) {
                    continue;
                }
                float inst_near = 0.0f;
                if (!intersect_aabb(inst.world_bounds, ray.origin, inv_dir,
                                    ray.t_min, closest_t, inst_near)) {
                    continue;
                }
                const BlasRecord *blas = find_blas(inst.blas_id);
                if (!blas) continue;
                intersect_blas(*blas, inst, ray, false, closest_t, best);
            }
        } else {
            const uint32_t l = node.left_first;
            const uint32_t r = l + 1u;
            float tl = 0.0f, tr = 0.0f;
            const bool hl = intersect_aabb(tlas_nodes_[l].bounds, ray.origin, inv_dir,
                                           ray.t_min, closest_t, tl);
            const bool hr = intersect_aabb(tlas_nodes_[r].bounds, ray.origin, inv_dir,
                                           ray.t_min, closest_t, tr);
            if (hl && hr) {
                if (tl < tr) {
                    if (sp < 64u) stack[sp++] = r;
                    if (sp < 64u) stack[sp++] = l;
                } else {
                    if (sp < 64u) stack[sp++] = l;
                    if (sp < 64u) stack[sp++] = r;
                }
            } else if (hl) {
                if (sp < 64u) stack[sp++] = l;
            } else if (hr) {
                if (sp < 64u) stack[sp++] = r;
            }
        }
    }
    return best;
}

bool RtSceneManager::trace_any_hit(const Ray &ray,
                                   uint8_t cull_mask,
                                   RayHit *out_hit) const noexcept {
    RayHit hit{};
    if (!negotiation_.rt_enabled || tlas_nodes_.empty()) {
        if (out_hit) *out_hit = hit;
        return false;
    }
    ++stats_.total_rays_traced;

    const Vec3 inv_dir = safe_inv_dir(ray.dir);
    float closest_t = ray.t_max;

    uint32_t stack[64];
    uint32_t sp = 0u;
    float root_near = 0.0f;
    if (!intersect_aabb(tlas_nodes_[0u].bounds, ray.origin, inv_dir,
                        ray.t_min, closest_t, root_near)) {
        if (out_hit) *out_hit = hit;
        return false;
    }
    stack[sp++] = 0u;

    while (sp > 0u) {
        const uint32_t node_idx = stack[--sp];
        const BvhNode &node = tlas_nodes_[node_idx];
        ++hit.node_visits;

        if (node.tri_count > 0u) {
            for (uint32_t i = 0u; i < node.tri_count; ++i) {
                const TlasInstance &inst = tlas_instances_[tlas_inst_indices_[node.left_first + i]];
                if ((inst.ray_mask & cull_mask) == 0u) {
                    continue;
                }
                float inst_near = 0.0f;
                if (!intersect_aabb(inst.world_bounds, ray.origin, inv_dir,
                                    ray.t_min, closest_t, inst_near)) {
                    continue;
                }
                const BlasRecord *blas = find_blas(inst.blas_id);
                if (!blas) continue;
                if (intersect_blas(*blas, inst, ray, true, closest_t, hit)) {
                    if (out_hit) *out_hit = hit;
                    return true;
                }
            }
        } else {
            const uint32_t l = node.left_first;
            const uint32_t r = l + 1u;
            float tl = 0.0f, tr = 0.0f;
            const bool hl = intersect_aabb(tlas_nodes_[l].bounds, ray.origin, inv_dir,
                                           ray.t_min, closest_t, tl);
            const bool hr = intersect_aabb(tlas_nodes_[r].bounds, ray.origin, inv_dir,
                                           ray.t_min, closest_t, tr);
            if (hl && hr) {
                if (tl < tr) {
                    if (sp < 64u) stack[sp++] = r;
                    if (sp < 64u) stack[sp++] = l;
                } else {
                    if (sp < 64u) stack[sp++] = l;
                    if (sp < 64u) stack[sp++] = r;
                }
            } else if (hl) {
                if (sp < 64u) stack[sp++] = l;
            } else if (hr) {
                if (sp < 64u) stack[sp++] = r;
            }
        }
    }
    if (out_hit) *out_hit = hit;
    return false;
}

/* =========================================================================
 * 6. Area-Light Shadow Evaluator (Mirrors tk_rt_shadows.comp)
 * ========================================================================= */

ShadowResult RtSceneManager::evaluate_area_shadow(const SurfaceSample &surface,
                                                  const AreaLight &light,
                                                  uint32_t pixel_x,
                                                  uint32_t pixel_y,
                                                  uint32_t frame_index,
                                                  const ShadowConfig &cfg,
                                                  ShadowHistoryPixel *history) const noexcept {
    ShadowResult out{};
    const Vec3 gn = normalize_safe(surface.geom_normal, {0.0f, 1.0f, 0.0f});

    if (!negotiation_.rt_enabled) {
        /* Raster fallback: no ray queries executed; visibility defaults to analytic N.L gate. */
        const Vec3 to_l = (light.kind == AreaLightKind::Directional)
                              ? normalize_safe(light.direction * -1.0f)
                              : normalize_safe(light.position - surface.world_pos);
        const float vis = (dot(gn, to_l) > 0.0f) ? 1.0f : 0.0f;
        out.used_rt             = false;
        out.raw_visibility      = vis;
        out.filtered_visibility = vis;
        out.history_was_reset   = true;
        out.history_len         = 1.0f;
        return out;
    }

    out.used_rt = true;
    const Vec3 ray_origin = offset_ray_origin(surface.world_pos, gn);

    Vec3 center_dir{};
    float center_dist = light.max_distance;
    float angular_radius = 0.0f;
    if (light.kind == AreaLightKind::Directional) {
        center_dir     = normalize_safe(light.direction * -1.0f);
        center_dist    = light.max_distance;
        angular_radius = clampf(light.radius, 0.0f, 0.5f);
    } else {
        const Vec3 to_light = light.position - ray_origin;
        center_dist = length(to_light);
        if (center_dist <= 1e-4f || center_dist > light.max_distance) {
            out.raw_visibility = (center_dist <= 1e-4f) ? 1.0f : 0.0f;
            out.filtered_visibility = out.raw_visibility;
            return out;
        }
        center_dir     = to_light * (1.0f / center_dist);
        angular_radius = std::atan2(light.radius, center_dist);
    }

    /* Back-facing surfaces with respect to entire area light cone are self-shadowed. */
    const float ndotl = dot(gn, center_dir);
    if (ndotl < -std::sin(angular_radius)) {
        out.raw_visibility      = 0.0f;
        out.filtered_visibility = 0.0f;
        out.samples_taken       = 0u;
        return out;
    }

    Vec3 light_t{}, light_b{};
    build_onb(center_dir, light_t, light_b);

    const uint32_t base_n = std::max(1u, cfg.base_samples);
    uint32_t target_n = base_n;
    if (surface.is_high_detail_region) {
        target_n += cfg.detail_extra_samples;
    }

    uint32_t lit_count            = 0u;
    uint32_t occ_count            = 0u;
    uint32_t blocker_hit_count    = 0u;
    float    blocker_dist_sum     = 0.0f;
    bool     hit_moving_blocker   = false;
    bool     hit_high_detail      = false;
    uint64_t nearest_blocker_id   = 0ull;
    float    nearest_blocker_dist = 1e30f;

    const uint8_t masked_shadow =
        static_cast<uint8_t>(light.shadow_mask & (kRayMaskShadow | kRayMaskHighDetailShadow));
    const uint8_t shadow_cull_mask = (masked_shadow != 0u) ? masked_shadow : kRayMaskShadow;

    auto cast_sample = [&](uint32_t s_idx) {
        const Vec2 xi   = r2_stratified_sample(pixel_x, pixel_y, frame_index, s_idx);
        const Vec2 disk = concentric_sample_disk(xi);

        Vec3 sample_dir{};
        float sample_tmax = center_dist;
        if (light.kind == AreaLightKind::Directional) {
            const float sin_r = clampf(light.radius, 0.0f, 0.5f);
            sample_dir = normalize_safe(
                center_dir + light_t * (disk.x * sin_r) + light_b * (disk.y * sin_r),
                center_dir);
            sample_tmax = light.max_distance;
        } else {
            const Vec3 light_pt =
                light.position + light_t * (disk.x * light.radius) +
                light_b * (disk.y * light.radius);
            const Vec3 diff = light_pt - ray_origin;
            sample_tmax = length(diff);
            sample_dir  = (sample_tmax > 1e-5f) ? (diff * (1.0f / sample_tmax)) : center_dir;
        }

        if (dot(sample_dir, gn) <= 0.0f) {
            ++occ_count;
            return;
        }

        Ray r{};
        r.origin = ray_origin;
        r.dir    = sample_dir;
        r.t_min  = 0.0f;
        r.t_max  = std::max(0.0f, sample_tmax - 1e-4f);

        /* Use closest hit for blocker distance + penumbra + high-detail detection. */
        const RayHit hit = trace_closest(r, shadow_cull_mask);
        out.cutout_tests += hit.cutout_alpha_tests;
        if (hit.hit) {
            ++occ_count;
            ++blocker_hit_count;
            blocker_dist_sum += hit.t;
            if (hit.is_moving_instance) hit_moving_blocker = true;
            if (hit.is_high_detail_hit) hit_high_detail = true;
            if (hit.t < nearest_blocker_dist) {
                nearest_blocker_dist = hit.t;
                nearest_blocker_id   = hit.instance_id;
            }
        } else {
            ++lit_count;
        }
    };

    for (uint32_t s = 0u; s < target_n; ++s) {
        cast_sample(s);
    }

    /* Adaptive extra samples on bars/hands/feet or partial penumbra edges (M7 item 3). */
    const bool partial_penumbra = (lit_count > 0u && occ_count > 0u);
    if (!surface.is_high_detail_region && (hit_high_detail || partial_penumbra) &&
        cfg.detail_extra_samples > 0u) {
        const uint32_t extra_end = target_n + cfg.detail_extra_samples;
        for (uint32_t s = target_n; s < extra_end; ++s) {
            cast_sample(s);
        }
        target_n = extra_end;
    }

    out.samples_taken           = target_n;
    out.raw_visibility          = static_cast<float>(lit_count) / static_cast<float>(target_n);
    out.primary_blocker_id      = nearest_blocker_id;
    out.moving_blocker_detected = hit_moving_blocker;
    if (blocker_hit_count > 0u) {
        out.mean_blocker_dist = blocker_dist_sum / static_cast<float>(blocker_hit_count);
        out.blocker_distance  = out.mean_blocker_dist;
        /* Penumbra grows proportionally with blocker separation from receiver (NRD SIGMA). */
        out.penumbra_radius   = out.blocker_distance * std::tan(angular_radius);
    } else {
        out.mean_blocker_dist = 0.0f;
        out.blocker_distance  = 0.0f;
        out.penumbra_radius   = 0.0f;
    }

    /* Short-history per-light temporal filtering with moving-blocker & cut rejection. */
    if (!history) {
        out.filtered_visibility = out.raw_visibility;
        out.history_len         = 1.0f;
        return out;
    }

    const float pos_delta = length(surface.world_pos - history->world_pos);
    const bool hard_reset =
        !history->valid ||
        history->scene_epoch != current_scene_epoch_ ||
        history->cut_epoch != current_cut_epoch_ ||
        history->visible_parts_hash != current_visible_parts_hash_ ||
        history->surface_instance_id != surface.instance_id ||
        pos_delta > cfg.reproj_pos_tolerance;

    if (hard_reset) {
        out.history_was_reset   = true;
        out.disoccluded         = true;
        out.filtered_visibility = out.raw_visibility;
        out.history_len         = 1.0f;

        history->valid               = true;
        history->visibility_mean     = out.raw_visibility;
        history->visibility_m2       = out.raw_visibility * out.raw_visibility;
        history->blocker_distance    = out.blocker_distance;
        history->penumbra_radius     = out.penumbra_radius;
        history->history_len         = 1.0f;
        history->surface_instance_id = surface.instance_id;
        history->blocker_instance_id = nearest_blocker_id;
        history->blocker_was_moving  = hit_moving_blocker;
        history->world_pos           = surface.world_pos;
        history->scene_epoch         = current_scene_epoch_;
        history->cut_epoch           = current_cut_epoch_;
        history->visible_parts_hash  = current_visible_parts_hash_;
        return out;
    }

    /* Reject history when a moving blocker crosses or vacates a stationary surface. */
    const float prev_var =
        (history->history_len > 1.0f)
            ? std::max(0.0f, history->visibility_m2 - history->visibility_mean * history->visibility_mean)
            : 0.0f;
    const float prev_sigma = std::sqrt(prev_var + 1e-4f);
    const float vis_diff   = std::fabs(out.raw_visibility - history->visibility_mean);
    const float dist_diff  = std::fabs(out.blocker_distance - history->blocker_distance);
    const bool stationary_receiver = (pos_delta < 1e-3f);
    const bool blocker_switched    = (history->blocker_instance_id != nearest_blocker_id);
    const bool moving_detected =
        hit_moving_blocker ||
        history->blocker_was_moving ||
        (stationary_receiver && blocker_switched && vis_diff > 0.10f);
    out.moving_blocker_detected = moving_detected;

    const bool dist_jump =
        moving_detected &&
        (dist_diff > std::max(0.15f, 0.25f * std::max(out.blocker_distance, history->blocker_distance)));
    const bool moving_reject =
        (blocker_switched && vis_diff > 0.12f) ||
        (moving_detected && vis_diff > std::max(0.12f, cfg.variance_reject_scale * prev_sigma)) ||
        dist_jump ||
        (vis_diff > std::max(0.35f, cfg.variance_reject_scale * prev_sigma * 1.5f));

    if (moving_reject) {
        out.moving_blocker_rej  = true;
        out.disoccluded         = true;
        out.filtered_visibility = out.raw_visibility;
        out.history_len         = 1.0f;

        history->visibility_mean     = out.raw_visibility;
        history->visibility_m2       = out.raw_visibility * out.raw_visibility;
        history->blocker_distance    = out.blocker_distance;
        history->penumbra_radius     = out.penumbra_radius;
        history->history_len         = 1.0f;
        history->blocker_instance_id = nearest_blocker_id;
        history->blocker_was_moving  = hit_moving_blocker;
        history->world_pos           = surface.world_pos;
        return out;
    }

    /* Aggressively clamp temporal history to <= 2 frames whenever a moving blocker is active. */
    const float max_hist = moving_detected
                               ? std::min(cfg.max_history_moving, 2.0f)
                               : cfg.max_history_static;
    const float new_len  = std::min(history->history_len + 1.0f, std::max(1.0f, max_hist));
    const float alpha    = 1.0f / new_len;

    const float filtered = history->visibility_mean * (1.0f - alpha) + out.raw_visibility * alpha;
    const float m2       = history->visibility_m2 * (1.0f - alpha) +
                           (out.raw_visibility * out.raw_visibility) * alpha;

    out.filtered_visibility = filtered;
    out.history_len         = new_len;

    history->visibility_mean     = filtered;
    history->visibility_m2       = m2;
    history->blocker_distance    = history->blocker_distance * (1.0f - alpha) +
                                   out.blocker_distance * alpha;
    history->penumbra_radius     = history->penumbra_radius * (1.0f - alpha) +
                                   out.penumbra_radius * alpha;
    history->history_len         = new_len;
    history->blocker_instance_id = nearest_blocker_id;
    history->blocker_was_moving  = hit_moving_blocker;
    history->world_pos           = surface.world_pos;
    return out;
}

/* =========================================================================
 * 7. Selective Rough Reflections Evaluator (Mirrors tk_rt_reflections.comp)
 * ========================================================================= */

ReflectionResult RtSceneManager::evaluate_reflection(const SurfaceSample &surface,
                                                     const AreaLight *lights,
                                                     uint32_t light_count,
                                                     const ReflectionProbe &probe,
                                                     uint32_t pixel_x,
                                                     uint32_t pixel_y,
                                                     uint32_t frame_index,
                                                     const ReflectionConfig &cfg,
                                                     ReflectionHistoryPixel *history) const noexcept {
    ReflectionResult out{};
    const Vec3 gn = normalize_safe(surface.geom_normal, {0.0f, 1.0f, 0.0f});
    const Vec3 sn = normalize_safe(surface.shading_normal, gn);
    const Vec3 v  = normalize_safe(surface.view_dir, {0.0f, 0.0f, 1.0f});

    const float eff_rough = compute_effective_roughness(surface.roughness, surface.wetness);
    out.effective_roughness = eff_rough;

    /* Dielectric F0 boosted slightly on fresh blood/wetness; metallic uses albedo. */
    const float dielectric_f0 = 0.04f + 0.03f * clampf(surface.wetness, 0.0f, 1.0f);
    const Vec3 f0 = mix_vec3({dielectric_f0, dielectric_f0, dielectric_f0},
                             surface.albedo,
                             clampf(surface.metallic, 0.0f, 1.0f));
    const Vec3 refl_mirror = normalize_safe(reflect_vec(v * -1.0f, sn), sn);
    const float ndotv = std::max(dot(sn, v), 0.001f);
    const Vec3 fresnel = fresnel_schlick(ndotv, f0);

    /* Raster fallback OR broad matte surface above roughness cutoff -> skip RT trace cleanly! */
    if (!negotiation_.rt_enabled || eff_rough > cfg.roughness_cutoff) {
        out.used_rt             = false;
        out.skipped_matte       = (negotiation_.rt_enabled && eff_rough > cfg.roughness_cutoff);
        out.used_probe_fallback = true;
        const Vec3 probe_col    = probe.evaluate(refl_mirror, eff_rough);
        /* Rough matte surfaces receive low grazing-weighted probe specular. */
        const float rough_atten = (1.0f - 0.7f * eff_rough);
        out.raw_radiance        = probe_col * fresnel * rough_atten;
        out.filtered_radiance   = out.raw_radiance;
        out.history_len         = 1.0f;
        out.history_was_reset   = true;
        if (history) {
            history->valid               = true;
            history->radiance            = out.filtered_radiance;
            history->hit_distance        = 0.0f;
            history->history_len         = 1.0f;
            history->surface_instance_id = surface.instance_id;
            history->hit_instance_id     = 0ull;
            history->world_pos           = surface.world_pos;
            history->scene_epoch         = current_scene_epoch_;
            history->cut_epoch           = current_cut_epoch_;
            history->visible_parts_hash  = current_visible_parts_hash_;
        }
        return out;
    }

    out.used_rt = true;
    const Vec3 ray_origin = offset_ray_origin(surface.world_pos, gn);
    const uint32_t spp    = std::max(1u, cfg.samples_per_pixel);

    Vec3 accum_rad{};
    float accum_dist = 0.0f;
    float accum_mip  = 0.0f;
    uint32_t hit_cnt = 0u;
    bool hit_moving  = false;
    uint64_t primary_hit_inst = 0ull;
    uint32_t primary_hit_mat  = kInvalidId;

    for (uint32_t s = 0u; s < spp; ++s) {
        const Vec2 xi = r2_stratified_sample(pixel_x, pixel_y, frame_index + 31u, s);
        const Vec3 h  = (eff_rough <= 0.045f) ? sn : sample_ggx_vndf_world(v, sn, eff_rough, xi);
        Vec3 r_dir    = normalize_safe(reflect_vec(v * -1.0f, h), refl_mirror);
        if (dot(r_dir, gn) <= 0.0f) {
            r_dir = refl_mirror;
        }

        Ray ray{};
        ray.origin = ray_origin;
        ray.dir    = r_dir;
        ray.t_min  = 0.0f;
        ray.t_max  = cfg.max_reflection_distance;

        const RayHit hit = trace_closest(ray, kRayMaskReflection);
        const Vec3 probe_col = probe.evaluate(r_dir, eff_rough);

        if (hit.hit) {
            ++hit_cnt;
            accum_dist += hit.t;
            if (hit.is_moving_instance) hit_moving = true;
            if (primary_hit_inst == 0ull) {
                primary_hit_inst = hit.instance_id;
                primary_hit_mat  = hit.material_id;
            }

            /* Ray-cone mip selection (M7 item 4): grows with distance & surface roughness. */
            const float cone_spread = surface.pixel_cone_spread_rad + eff_rough * 0.45f;
            const float cone_width  = 0.002f + hit.t * cone_spread;
            const Material *hmat    = find_material(hit.material_id);
            const Texture2D *htex   = hmat ? find_texture(hmat->texture_id) : nullptr;

            float mip = 0.0f;
            Vec3 hit_albedo   = hmat ? hmat->base_color : Vec3{0.5f, 0.5f, 0.5f};
            Vec3 hit_emission = hmat ? hmat->emission : Vec3{0.0f, 0.0f, 0.0f};
            if (htex && !htex->mips.empty()) {
                const float abs_ndotr = std::fabs(dot(hit.shading_normal, r_dir));
                mip = compute_ray_cone_mip(cone_width, abs_ndotr,
                                           hit.tri_world_area, hit.tri_uv_area,
                                           htex->width, htex->height,
                                           static_cast<uint32_t>(htex->mips.size()));
                const Vec4 texel = htex->sample_lod(hit.uv.x, hit.uv.y, mip);
                hit_albedo = hit_albedo * Vec3{texel.x, texel.y, texel.z};
            }
            accum_mip += mip;

            /* Shade reflected hit with ambient + direct area lights. */
            Vec3 direct = hit_albedo * 0.18f + hit_emission;
            for (uint32_t li = 0u; li < light_count && lights != nullptr; ++li) {
                const AreaLight &L = lights[li];
                Vec3 to_l{};
                float atten = 1.0f;
                if (L.kind == AreaLightKind::Directional) {
                    to_l = normalize_safe(L.direction * -1.0f);
                } else {
                    const Vec3 diff = L.position - hit.world_pos;
                    const float d = std::max(length(diff), 0.25f);
                    to_l = diff * (1.0f / d);
                    atten = 1.0f / (1.0f + 0.08f * d * d);
                }
                const float ndl = std::max(dot(hit.shading_normal, to_l), 0.0f);
                direct = direct + hit_albedo * L.color * (L.intensity * ndl * atten);
            }

            /* Smooth bounded reflection distance fade into local reflection probe. */
            const float fade_start = cfg.max_reflection_distance * 0.80f;
            const float fade = clampf(
                (hit.t - fade_start) / std::max(cfg.max_reflection_distance - fade_start, 1e-4f),
                0.0f, 1.0f);
            const Vec3 sample_rad = mix_vec3(direct, probe_col, fade) * fresnel;
            accum_rad = accum_rad + sample_rad;
        } else {
            out.used_probe_fallback = true;
            accum_rad = accum_rad + probe_col * fresnel;
        }
    }

    const float inv_spp = 1.0f / static_cast<float>(spp);
    out.raw_radiance       = accum_rad * inv_spp;
    out.hit_geometry       = (hit_cnt > 0u);
    out.hit_distance       = (hit_cnt > 0u) ? (accum_dist / static_cast<float>(hit_cnt)) : 0.0f;
    out.selected_mip_level = (hit_cnt > 0u) ? (accum_mip / static_cast<float>(hit_cnt)) : 0.0f;
    out.hit_instance_id    = primary_hit_inst;
    out.hit_material_id    = primary_hit_mat;

    if (!history) {
        out.filtered_radiance = out.raw_radiance;
        out.history_len       = 1.0f;
        return out;
    }

    const float pos_delta = length(surface.world_pos - history->world_pos);
    const bool hard_reset =
        !history->valid ||
        history->scene_epoch != current_scene_epoch_ ||
        history->cut_epoch != current_cut_epoch_ ||
        history->visible_parts_hash != current_visible_parts_hash_ ||
        history->surface_instance_id != surface.instance_id ||
        pos_delta > cfg.reproj_pos_tolerance;

    /* Also reset immediately when reflected object identity disappears or changes abruptly. */
    const bool refl_id_changed = (history->hit_instance_id != primary_hit_inst);
    const float rad_delta = length(out.raw_radiance - history->radiance);

    if (hard_reset || (refl_id_changed && rad_delta > 0.02f)) {
        out.history_was_reset = true;
        out.filtered_radiance = out.raw_radiance;
        out.history_len       = 1.0f;

        history->valid               = true;
        history->radiance            = out.raw_radiance;
        history->hit_distance        = out.hit_distance;
        history->history_len         = 1.0f;
        history->surface_instance_id = surface.instance_id;
        history->hit_instance_id     = primary_hit_inst;
        history->world_pos           = surface.world_pos;
        history->scene_epoch         = current_scene_epoch_;
        history->cut_epoch           = current_cut_epoch_;
        history->visible_parts_hash  = current_visible_parts_hash_;
        return out;
    }

    const float max_hist = hit_moving ? cfg.max_history_moving : cfg.max_history_static;
    const float new_len  = std::min(history->history_len + 1.0f, std::max(1.0f, max_hist));
    const float alpha    = 1.0f / new_len;

    out.filtered_radiance = mix_vec3(history->radiance, out.raw_radiance, alpha);
    out.history_len       = new_len;

    history->radiance            = out.filtered_radiance;
    history->hit_distance        = history->hit_distance * (1.0f - alpha) + out.hit_distance * alpha;
    history->history_len         = new_len;
    history->hit_instance_id     = primary_hit_inst;
    history->world_pos           = surface.world_pos;
    return out;
}

} /* namespace tk_rt */
