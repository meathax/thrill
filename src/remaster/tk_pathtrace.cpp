/*
 * tk_pathtrace.cpp — Thrill Kill Remaster (M8 + M9 Presentation)
 *                    CPU Reference Integrator, Progressive Reference Controller,
 *                    SVGF / A-trous Denoiser, NRD/DLSS-RR Guide Packing &
 *                    HDR10/scRGB/SDR Grading Implementation
 */

#include "tk_pathtrace.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <vector>

namespace {

constexpr float kPi       = 3.14159265358979323846f;
constexpr float kInvPi    = 0.31830988618379067154f;
constexpr float kTwoPi    = 6.28318530717958647692f;
constexpr float kMaxU01   = 0.99999994f; /* Largest float strictly < 1.0f */

inline float clampf(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

inline float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

inline TkPtVec3 v3(float x, float y, float z) {
    return TkPtVec3{x, y, z};
}

inline TkPtVec3 v3_add(TkPtVec3 a, TkPtVec3 b) {
    return v3(a.x + b.x, a.y + b.y, a.z + b.z);
}

inline TkPtVec3 v3_sub(TkPtVec3 a, TkPtVec3 b) {
    return v3(a.x - b.x, a.y - b.y, a.z - b.z);
}

inline TkPtVec3 v3_mul(TkPtVec3 a, TkPtVec3 b) {
    return v3(a.x * b.x, a.y * b.y, a.z * b.z);
}

inline TkPtVec3 v3_scale(TkPtVec3 a, float s) {
    return v3(a.x * s, a.y * s, a.z * s);
}

inline TkPtVec3 v3_neg(TkPtVec3 a) {
    return v3(-a.x, -a.y, -a.z);
}

inline float v3_dot(TkPtVec3 a, TkPtVec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline TkPtVec3 v3_cross(TkPtVec3 a, TkPtVec3 b) {
    return v3(a.y * b.z - a.z * b.y,
              a.z * b.x - a.x * b.z,
              a.x * b.y - a.y * b.x);
}

inline float v3_len_sq(TkPtVec3 a) {
    return v3_dot(a, a);
}

inline float v3_len(TkPtVec3 a) {
    return std::sqrt(v3_len_sq(a));
}

inline TkPtVec3 v3_norm(TkPtVec3 a) {
    const float l = v3_len(a);
    return (l > 1e-12f) ? v3_scale(a, 1.0f / l) : v3(0.0f, 1.0f, 0.0f);
}

inline TkPtVec3 v3_lerp(TkPtVec3 a, TkPtVec3 b, float t) {
    return v3(lerpf(a.x, b.x, t), lerpf(a.y, b.y, t), lerpf(a.z, b.z, t));
}

inline TkPtVec3 v3_clamp(TkPtVec3 a, TkPtVec3 lo, TkPtVec3 hi) {
    return v3(clampf(a.x, lo.x, hi.x),
              clampf(a.y, lo.y, hi.y),
              clampf(a.z, lo.z, hi.z));
}

inline float v3_max_comp(TkPtVec3 a) {
    return std::max(a.x, std::max(a.y, a.z));
}

inline float v3_luma(TkPtVec3 c) {
    return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}

inline bool v3_is_nonzero(TkPtVec3 c) {
    return (c.x > 0.0f) || (c.y > 0.0f) || (c.z > 0.0f);
}

/* Branchless Duff et al. (2017) orthonormal basis from unit normal n. */
inline void build_onb(TkPtVec3 n, TkPtVec3 &t, TkPtVec3 &b) {
    const float sign = (n.z >= 0.0f) ? 1.0f : -1.0f;
    const float a = -1.0f / (sign + n.z);
    const float bb = n.x * n.y * a;
    t = v3(1.0f + sign * n.x * n.x * a, sign * bb, -sign * n.x);
    b = v3(bb, sign + n.y * n.y * a, -n.y);
}

inline TkPtVec3 world_to_local(TkPtVec3 w, TkPtVec3 t, TkPtVec3 b, TkPtVec3 n) {
    return v3(v3_dot(w, t), v3_dot(w, b), v3_dot(w, n));
}

inline TkPtVec3 local_to_world(TkPtVec3 l, TkPtVec3 t, TkPtVec3 b, TkPtVec3 n) {
    return v3_add(v3_add(v3_scale(t, l.x), v3_scale(b, l.y)), v3_scale(n, l.z));
}

/* Precision-scaled ray origin offset (avoids universal large bias erasing foot contact). */
inline TkPtVec3 offset_ray_origin(TkPtVec3 p, TkPtVec3 ng) {
    const float scale = 1e-4f * (1.0f + std::max(std::fabs(p.x),
                                        std::max(std::fabs(p.y), std::fabs(p.z))));
    return v3_add(p, v3_scale(ng, scale));
}

/* =========================================================================
 * Hash & Owen-Scrambled (0,2)-Sequence Sobol Helpers (Burley 2020)
 * ========================================================================= */

inline uint32_t reverse_bits32(uint32_t x) {
    x = ((x & 0x55555555u) << 1u) | ((x >> 1u) & 0x55555555u);
    x = ((x & 0x33333333u) << 2u) | ((x >> 2u) & 0x33333333u);
    x = ((x & 0x0F0F0F0Fu) << 4u) | ((x >> 4u) & 0x0F0F0F0Fu);
    x = ((x & 0x00FF00FFu) << 8u) | ((x >> 8u) & 0x00FF00FFu);
    return (x << 16u) | (x >> 16u);
}

inline uint32_t laine_karras_permutation(uint32_t x, uint32_t seed) {
    x += seed;
    x ^= x * 0x6c50b47cu;
    x ^= x * 0xb82f1e52u;
    x ^= x * 0xc7afe638u;
    x ^= x * 0x8d22f6e6u;
    return x;
}

inline uint32_t owen_scramble_u32(uint32_t x, uint32_t seed) {
    return reverse_bits32(laine_karras_permutation(reverse_bits32(x), seed));
}

inline uint32_t sobol_dim1_u32(uint32_t idx) {
    uint32_t v = 0u;
    for (uint32_t d = 0x80000000u; idx != 0u; idx >>= 1u) {
        if (idx & 1u) {
            v ^= d;
        }
        d ^= d >> 1u;
    }
    return v;
}

inline float u32_to_unit_float(uint32_t x) {
    /* Map full 32-bit integer to [0, 1) without bias. */
    const float f = static_cast<float>(x) * (1.0f / 4294967296.0f);
    return clampf(f, 0.0f, kMaxU01);
}

/* =========================================================================
 * GGX Microfacet BSDF Helpers (Heitz 2018 VNDF + Smith Height-Correlated G2)
 * ========================================================================= */

inline TkPtVec3 fresnel_schlick(float cos_theta, TkPtVec3 f0) {
    const float m = clampf(1.0f - cos_theta, 0.0f, 1.0f);
    const float m2 = m * m;
    const float m5 = m2 * m2 * m;
    return v3(f0.x + (1.0f - f0.x) * m5,
              f0.y + (1.0f - f0.y) * m5,
              f0.z + (1.0f - f0.z) * m5);
}

inline float ggx_d(float ndoth, float alpha) {
    if (ndoth <= 0.0f) return 0.0f;
    const float a2 = alpha * alpha;
    const float d = ndoth * ndoth * (a2 - 1.0f) + 1.0f;
    return a2 / std::max(kPi * d * d, 1e-12f);
}

inline float ggx_lambda(float cos_theta, float alpha) {
    const float c = std::max(cos_theta, 1e-5f);
    const float tan2 = std::max(0.0f, 1.0f - c * c) / (c * c);
    return 0.5f * (std::sqrt(1.0f + alpha * alpha * tan2) - 1.0f);
}

inline float ggx_g1(float cos_theta, float alpha) {
    if (cos_theta <= 0.0f) return 0.0f;
    return 1.0f / (1.0f + ggx_lambda(cos_theta, alpha));
}

inline float ggx_g2(float ndotv, float ndotl, float alpha) {
    if (ndotv <= 0.0f || ndotl <= 0.0f) return 0.0f;
    return 1.0f / (1.0f + ggx_lambda(ndotv, alpha) + ggx_lambda(ndotl, alpha));
}

inline float compute_spec_lobe_prob(TkPtVec3 albedo, float metallic, TkPtVec3 f0, float ndotv) {
    const float f0_max = v3_max_comp(f0);
    if (f0_max <= 1e-7f && metallic <= 1e-7f) {
        return 0.0f; /* Pure Lambertian: 100% diffuse cosine sampling */
    }
    const TkPtVec3 fv = fresnel_schlick(ndotv, f0);
    const float w_spec = v3_luma(fv);
    const float w_diff = v3_luma(albedo) * (1.0f - metallic) * std::max(0.0f, 1.0f - w_spec);
    if (w_diff <= 1e-7f) {
        return 1.0f;
    }
    if (w_spec <= 1e-7f) {
        return 0.0f;
    }
    return clampf(w_spec / (w_spec + w_diff), 0.05f, 0.95f);
}

/* =========================================================================
 * Triangle Intersection & Emitter Distribution (CPU Reference)
 * ========================================================================= */

struct Ray {
    TkPtVec3 origin;
    TkPtVec3 dir;
};

struct HitInfo {
    bool     hit = false;
    float    t = std::numeric_limits<float>::infinity();
    float    u = 0.0f;
    float    v = 0.0f;
    uint32_t tri_idx = 0u;
    TkPtVec3 position{0.0f, 0.0f, 0.0f};
    TkPtVec3 geom_normal{0.0f, 1.0f, 0.0f};
    TkPtVec3 shading_normal{0.0f, 1.0f, 0.0f};
};

inline bool intersect_triangle(const Ray &ray,
                               const TkPtTriangle &tri,
                               float t_min,
                               float t_max,
                               float &out_t,
                               float &out_u,
                               float &out_v) {
    const TkPtVec3 e1 = v3_sub(tri.v1, tri.v0);
    const TkPtVec3 e2 = v3_sub(tri.v2, tri.v0);
    const TkPtVec3 pvec = v3_cross(ray.dir, e2);
    const float det = v3_dot(e1, pvec);
    if (std::fabs(det) < 1e-9f) {
        return false;
    }
    const float inv_det = 1.0f / det;
    const TkPtVec3 tvec = v3_sub(ray.origin, tri.v0);
    const float u = v3_dot(tvec, pvec) * inv_det;
    if (u < 0.0f || u > 1.0f) {
        return false;
    }
    const TkPtVec3 qvec = v3_cross(tvec, e1);
    const float v = v3_dot(ray.dir, qvec) * inv_det;
    if (v < 0.0f || (u + v) > 1.0f) {
        return false;
    }
    const float t = v3_dot(e2, qvec) * inv_det;
    if (t < t_min || t > t_max) {
        return false;
    }
    out_t = t;
    out_u = u;
    out_v = v;
    return true;
}

inline TkPtVec3 triangle_geom_normal_and_area(const TkPtTriangle &tri, float &out_area) {
    const TkPtVec3 e1 = v3_sub(tri.v1, tri.v0);
    const TkPtVec3 e2 = v3_sub(tri.v2, tri.v0);
    const TkPtVec3 cr = v3_cross(e1, e2);
    const float len = v3_len(cr);
    out_area = 0.5f * len;
    return (len > 1e-12f) ? v3_scale(cr, 1.0f / len) : v3(0.0f, 1.0f, 0.0f);
}

inline bool is_excluded_shadow_material(const TkPtMaterial &mat) {
    return (mat.flags & TK_PT_MAT_EXCLUDED_SHADOW_MASK) != 0u;
}

inline bool is_excluded_shadow_triangle(const TkPtScene &scene, const TkPtTriangle &tri) {
    if (tri.material_id >= scene.material_count || !scene.materials) {
        return false;
    }
    return is_excluded_shadow_material(scene.materials[tri.material_id]);
}

inline bool passes_alpha_cutout(const TkPtScene &scene,
                                const TkPtTriangle &tri,
                                float u,
                                float v) {
    if (tri.material_id >= scene.material_count || !scene.materials) {
        return true;
    }
    const TkPtMaterial &mat = scene.materials[tri.material_id];
    if ((mat.flags & TK_PT_MAT_ALPHA_CUTOUT) == 0u || mat.cutout_mask_8x8 == 0ull) {
        return true;
    }
    const float w = 1.0f - u - v;
    const float uv_x = w * tri.uv0.x + u * tri.uv1.x + v * tri.uv2.x;
    const float uv_y = w * tri.uv0.y + u * tri.uv1.y + v * tri.uv2.y;
    const float tu = uv_x - std::floor(uv_x);
    const float tv = uv_y - std::floor(uv_y);
    const uint32_t ix = std::min(7u, static_cast<uint32_t>(clampf(tu * 8.0f, 0.0f, 7.9999f)));
    const uint32_t iy = std::min(7u, static_cast<uint32_t>(clampf(tv * 8.0f, 0.0f, 7.9999f)));
    const uint64_t bit = (mat.cutout_mask_8x8 >> (iy * 8u + ix)) & 1ull;
    const float alpha = (bit != 0ull) ? 1.0f : 0.0f;
    const float cutoff = (mat.alpha_cutoff > 0.0f) ? mat.alpha_cutoff : 0.5f;
    return alpha >= cutoff;
}

inline HitInfo trace_closest(const TkPtScene &scene,
                             const Ray &ray,
                             float t_max,
                             uint64_t *cutout_rejects = nullptr) {
    HitInfo best{};
    best.t = t_max;
    for (uint32_t i = 0u; i < scene.triangle_count; ++i) {
        if (is_excluded_shadow_triangle(scene, scene.triangles[i])) {
            continue;
        }
        float t = 0.0f, u = 0.0f, v = 0.0f;
        if (intersect_triangle(ray, scene.triangles[i], 1e-4f, best.t, t, u, v)) {
            if (!passes_alpha_cutout(scene, scene.triangles[i], u, v)) {
                if (cutout_rejects) {
                    ++(*cutout_rejects);
                }
                continue;
            }
            best.hit = true;
            best.t = t;
            best.u = u;
            best.v = v;
            best.tri_idx = i;
        }
    }
    if (best.hit) {
        const TkPtTriangle &tri = scene.triangles[best.tri_idx];
        best.position = v3_add(ray.origin, v3_scale(ray.dir, best.t));
        float area = 0.0f;
        const TkPtVec3 ng = triangle_geom_normal_and_area(tri, area);
        best.geom_normal = ng;

        const float w = 1.0f - best.u - best.v;
        const bool has_sn = (v3_len_sq(tri.n0) > 1e-6f) &&
                            (v3_len_sq(tri.n1) > 1e-6f) &&
                            (v3_len_sq(tri.n2) > 1e-6f);
        if (has_sn) {
            best.shading_normal = v3_norm(v3_add(
                v3_add(v3_scale(tri.n0, w), v3_scale(tri.n1, best.u)),
                v3_scale(tri.n2, best.v)));
        } else {
            best.shading_normal = ng;
        }
    }
    return best;
}

inline bool trace_occluded(const TkPtScene &scene,
                           const Ray &ray,
                           float max_dist,
                           uint32_t ignore_target_tri,
                           uint64_t *cutout_rejects = nullptr) {
    for (uint32_t i = 0u; i < scene.triangle_count; ++i) {
        if (i == ignore_target_tri || is_excluded_shadow_triangle(scene, scene.triangles[i])) {
            continue;
        }
        float t = 0.0f, u = 0.0f, v = 0.0f;
        if (intersect_triangle(ray, scene.triangles[i], 1e-4f, max_dist, t, u, v)) {
            if (!passes_alpha_cutout(scene, scene.triangles[i], u, v)) {
                if (cutout_rejects) {
                    ++(*cutout_rejects);
                }
                continue;
            }
            return true;
        }
    }
    return false;
}

struct EmissiveTri {
    uint32_t tri_idx;
    float    area;
    float    pmf;
    float    cdf;
    TkPtVec3 geom_normal;
    TkPtVec3 emission;
    bool     two_sided;
};

struct EmitterTable {
    std::vector<EmissiveTri> emitters;
    std::vector<float>       tri_pmf;
    std::vector<float>       tri_area;
};

static EmitterTable build_emitter_table(const TkPtScene &scene) {
    EmitterTable tbl{};
    tbl.tri_pmf.assign(scene.triangle_count, 0.0f);
    tbl.tri_area.assign(scene.triangle_count, 0.0f);

    double total_weight = 0.0;
    for (uint32_t i = 0u; i < scene.triangle_count; ++i) {
        const TkPtTriangle &tri = scene.triangles[i];
        float area = 0.0f;
        const TkPtVec3 ng = triangle_geom_normal_and_area(tri, area);
        tbl.tri_area[i] = area;
        if (tri.material_id >= scene.material_count || area <= 1e-10f) {
            continue;
        }
        const TkPtMaterial &mat = scene.materials[tri.material_id];
        if (is_excluded_shadow_material(mat) || !v3_is_nonzero(mat.emission)) {
            continue;
        }
        const double lum = static_cast<double>(v3_luma(mat.emission));
        const double w = std::max(lum, 1e-6) * static_cast<double>(area);
        EmissiveTri et{};
        et.tri_idx = i;
        et.area = area;
        et.pmf = static_cast<float>(w);
        et.cdf = 0.0f;
        et.geom_normal = ng;
        et.emission = mat.emission;
        et.two_sided = (mat.flags & TK_PT_MAT_TWO_SIDED) != 0u;
        tbl.emitters.push_back(et);
        total_weight += w;
    }

    if (total_weight > 0.0) {
        double running = 0.0;
        for (size_t i = 0u; i < tbl.emitters.size(); ++i) {
            const double p = static_cast<double>(tbl.emitters[i].pmf) / total_weight;
            tbl.emitters[i].pmf = static_cast<float>(p);
            tbl.tri_pmf[tbl.emitters[i].tri_idx] = static_cast<float>(p);
            running += p;
            tbl.emitters[i].cdf = (i + 1u == tbl.emitters.size()) ? 1.0f
                                                                  : static_cast<float>(running);
        }
    }
    return tbl;
}

inline const EmissiveTri *sample_emitter(const EmitterTable &tbl, float u) {
    if (tbl.emitters.empty()) return nullptr;
    const float uc = clampf(u, 0.0f, kMaxU01);
    size_t lo = 0u;
    size_t hi = tbl.emitters.size() - 1u;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2u;
        if (uc <= tbl.emitters[mid].cdf) {
            hi = mid;
        } else {
            lo = mid + 1u;
        }
    }
    return &tbl.emitters[lo];
}

inline Ray generate_camera_ray(const TkPtCamera &cam,
                               uint32_t px,
                               uint32_t py,
                               uint32_t width,
                               uint32_t height,
                               TkPtVec2 jitter) {
    const float ndc_x = ((static_cast<float>(px) + jitter.x) / static_cast<float>(width)) * 2.0f - 1.0f;
    const float ndc_y = 1.0f - ((static_cast<float>(py) + jitter.y) / static_cast<float>(height)) * 2.0f;
    const float tan_half_y = std::tan(0.5f * cam.vfov_radians);
    const float tan_half_x = tan_half_y * cam.aspect;
    const TkPtVec3 dir = v3_norm(v3_add(
        v3_add(cam.forward, v3_scale(cam.right, ndc_x * tan_half_x)),
        v3_scale(cam.up, ndc_y * tan_half_y)));
    return Ray{cam.position, dir};
}

inline TkPtVec3 evaluate_miss_radiance(const TkPtScene &scene) {
    /* Strict sealed-room preservation: NEVER brighten a sealed room with generic sky! */
    if (scene.sealed_room || !scene.allow_sky_env) {
        return v3(0.0f, 0.0f, 0.0f);
    }
    return v3(std::max(0.0f, scene.env_radiance.x),
              std::max(0.0f, scene.env_radiance.y),
              std::max(0.0f, scene.env_radiance.z));
}

inline TkPtVec3 clamp_radiance_if_enabled(TkPtVec3 c, float clamp_limit) {
    if (clamp_limit <= 0.0f) {
        return c;
    }
    const float m = v3_max_comp(c);
    if (m > clamp_limit && m > 1e-12f) {
        return v3_scale(c, clamp_limit / m);
    }
    return c;
}

/* =========================================================================
 * HDR / Tone Mapping Internal Helpers
 * ========================================================================= */

/* Calibrated SDR filmic curve (neutral midtones, preserved darks, soft highlight rolloff). */
inline float tonemap_sdr_channel(float x, float shadow_toe, float contrast) {
    x = std::max(0.0f, x);
    /* Mild contrast around 0.18 middle gray without crushing darks. */
    if (x > 1e-6f && std::fabs(contrast - 1.0f) > 1e-4f) {
        x = 0.18f * std::pow(x / 0.18f, contrast);
    }
    /* Soft toe lift preserves near-black shadow steps (remaster.md M9.4). */
    const float toe = shadow_toe * (x / (x + 0.08f));
    const float y = x + toe;
    /* Khronos PBR-Neutral-inspired shoulder: linear below 0.80, smooth compression to 1.0. */
    const float start_compress = 0.80f;
    if (y < start_compress) {
        return y;
    }
    const float d = 1.0f - start_compress;
    const float new_y = 1.0f - (d * d) / (y + d - start_compress);
    return clampf(new_y, 0.0f, 1.0f);
}

/* HDR highlight rolloff: linear up to 80% of peak/paper_white, asymptotic to peak_ratio. */
inline float tonemap_hdr_channel(float x, float peak_ratio, float shadow_toe, float contrast) {
    x = std::max(0.0f, x);
    if (x > 1e-6f && std::fabs(contrast - 1.0f) > 1e-4f) {
        x = 0.18f * std::pow(x / 0.18f, contrast);
    }
    const float y = x + shadow_toe * (x / (x + 0.08f));
    const float p = std::max(peak_ratio, 1.0f);
    const float shoulder = 0.80f * p;
    if (y <= shoulder) {
        return y;
    }
    const float d = p - shoulder;
    return p - (d * d) / (y + d - shoulder);
}

inline TkPtVec3 apply_saturation(TkPtVec3 c, float sat) {
    const float l = v3_luma(c);
    return v3(std::max(0.0f, lerpf(l, c.x, sat)),
              std::max(0.0f, lerpf(l, c.y, sat)),
              std::max(0.0f, lerpf(l, c.z, sat)));
}

inline TkPtVec3 soft_knee_bloom(TkPtVec3 bloom_hdr, float threshold, float strength) {
    if (strength <= 0.0f) return v3(0.0f, 0.0f, 0.0f);
    const float l = v3_luma(bloom_hdr);
    if (l <= 1e-7f) return v3(0.0f, 0.0f, 0.0f);
    const float knee = std::max(threshold * 0.25f, 1e-4f);
    const float soft = clampf(l - threshold + knee, 0.0f, 2.0f * knee);
    const float contrib = std::max(l - threshold, (soft * soft) / (4.0f * knee));
    const float scale = (contrib / l) * strength;
    return v3_scale(bloom_hdr, std::max(0.0f, scale));
}

} // namespace

/* =========================================================================
 * Public API Implementation
 * ========================================================================= */

extern "C" {

/* ---- Policy & Defaults ---- */

void tk_pt_config_default(TkPtConfig *cfg, TkPtLightingMode mode) {
    if (!cfg) return;
    std::memset(cfg, 0, sizeof(*cfg));
    cfg->mode = mode;
    cfg->mis_heuristic = TK_PT_MIS_POWER2;
    cfg->sample_offset = 0u;
    cfg->enable_nee = true;
    cfg->enable_bsdf_emitter = true;
    cfg->use_russian_roulette = true;
    cfg->enable_ris_di = false;
    cfg->ris_candidates = 1u;
    cfg->contact_nee_samples = 1u;
    cfg->rr_min_survival = 0.05f;

    switch (mode) {
    case TK_PT_MODE_HYBRID_GI:
        cfg->denoiser = TK_PT_DENOISER_SVGF_PORTABLE;
        cfg->spp = 1u;
        cfg->max_bounces = TK_PT_DEFAULT_REALTIME_BOUNCES;
        cfg->rr_start_bounce = 2u;
        cfg->radiance_clamp = 24.0f;
        cfg->requested_transports = TK_PT_TRANSPORT_DIRECT_RT |
                                    TK_PT_TRANSPORT_TRACED_GI |
                                    TK_PT_TRANSPORT_RT_SPEC;
        break;
    case TK_PT_MODE_FULL_PT:
        cfg->denoiser = TK_PT_DENOISER_SVGF_PORTABLE;
        cfg->spp = 1u;
        cfg->max_bounces = TK_PT_DEFAULT_REALTIME_BOUNCES;
        cfg->rr_start_bounce = 2u;
        cfg->radiance_clamp = 32.0f;
        cfg->enable_ris_di = true;
        cfg->ris_candidates = 4u;
        cfg->contact_nee_samples = 2u;
        cfg->requested_transports = TK_PT_TRANSPORT_DIRECT_RT |
                                    TK_PT_TRANSPORT_TRACED_GI |
                                    TK_PT_TRANSPORT_RT_SPEC;
        break;
    case TK_PT_MODE_PROGRESSIVE_REF:
    default:
        /* Progressive reference: ZERO denoiser, ZERO aggressive clamps, deep bounces. */
        cfg->denoiser = TK_PT_DENOISER_NONE;
        cfg->spp = TK_PT_PROGRESSIVE_BASE_SPP;
        cfg->max_bounces = TK_PT_DEFAULT_PROGRESSIVE_BOUNCES;
        cfg->rr_start_bounce = 3u;
        cfg->radiance_clamp = 0.0f; /* Unclamped linear HDR */
        cfg->requested_transports = TK_PT_TRANSPORT_DIRECT_RT |
                                    TK_PT_TRANSPORT_TRACED_GI |
                                    TK_PT_TRANSPORT_RT_SPEC;
        break;
    }
}

void tk_pt_resolve_transport_policy(TkPtLightingMode mode,
                                    uint32_t requested_transports,
                                    TkPtDenoiserBackend requested_denoiser,
                                    TkPtTransportPolicy *out_policy) {
    if (!out_policy) return;
    std::memset(out_policy, 0, sizeof(*out_policy));
    out_policy->requested_mask = requested_transports;
    out_policy->requested_denoiser = requested_denoiser;
    out_policy->player_visible_mode = (mode != TK_PT_MODE_PROGRESSIVE_REF);

    uint32_t effective = requested_transports;
    uint32_t suppressed = 0u;

    /* Enforce M8 invariant: NEVER stack AO + probe GI + traced GI on same transport,
     * and strip all blob/static shadows so path-traced lighting casts all shadows. */
    if ((effective & TK_PT_TRANSPORT_TRACED_GI) != 0u ||
        mode == TK_PT_MODE_HYBRID_GI ||
        mode == TK_PT_MODE_FULL_PT ||
        mode == TK_PT_MODE_PROGRESSIVE_REF) {
        effective |= TK_PT_TRANSPORT_TRACED_GI;
        if ((effective & TK_PT_TRANSPORT_SSAO) != 0u) {
            effective &= ~TK_PT_TRANSPORT_SSAO;
            suppressed |= TK_PT_TRANSPORT_SSAO;
        }
        if ((effective & TK_PT_TRANSPORT_PROBE_GI) != 0u) {
            effective &= ~TK_PT_TRANSPORT_PROBE_GI;
            suppressed |= TK_PT_TRANSPORT_PROBE_GI;
        }
        if ((effective & TK_PT_TRANSPORT_BLOB_SHADOWS) != 0u) {
            effective &= ~TK_PT_TRANSPORT_BLOB_SHADOWS;
            suppressed |= TK_PT_TRANSPORT_BLOB_SHADOWS;
        }
        if ((effective & TK_PT_TRANSPORT_STATIC_SHADOWS) != 0u) {
            effective &= ~TK_PT_TRANSPORT_STATIC_SHADOWS;
            suppressed |= TK_PT_TRANSPORT_STATIC_SHADOWS;
        }
        out_policy->suppress_blob_static_shadows = true;
    }
    if ((effective & TK_PT_TRANSPORT_RT_SPEC) != 0u &&
        (effective & TK_PT_TRANSPORT_PROBES_REF) != 0u) {
        effective &= ~TK_PT_TRANSPORT_PROBES_REF;
        suppressed |= TK_PT_TRANSPORT_PROBES_REF;
    }

    out_policy->effective_mask = effective;
    out_policy->suppressed_mask = suppressed;

    /* Progressive reference NEVER runs a denoiser or temporal reconstruction. */
    if (mode == TK_PT_MODE_PROGRESSIVE_REF) {
        out_policy->effective_denoiser = TK_PT_DENOISER_NONE;
        out_policy->denoiser_stacking_prevented = (requested_denoiser != TK_PT_DENOISER_NONE);
    } else {
        /* Single mutually exclusive denoiser/RR backend (DLSS-RR replaces SVGF/NRD). */
        out_policy->effective_denoiser = requested_denoiser;
        out_policy->denoiser_stacking_prevented = (requested_denoiser == TK_PT_DENOISER_DLSS_RR);
    }
}

bool tk_pt_is_player_presentation_valid(TkPtPresentationChoice choice) {
    return choice == TK_PT_PRESENTATION_ORIGINAL ||
           choice == TK_PT_PRESENTATION_REMASTER;
}

TkPtPresentationChoice tk_pt_presentation_for_mode(TkPtLightingMode mode) {
    (void)mode;
    /* All M8 checkpoints & progressive ref exist inside the single Remaster presentation. */
    return TK_PT_PRESENTATION_REMASTER;
}

/* ---- Low-Discrepancy Sampler (Owen-Scrambled Sobol + R2) ---- */

uint32_t tk_pt_hash_pixel(uint32_t pixel_x, uint32_t pixel_y, uint32_t salt) {
    uint32_t h = (pixel_x * 1597334677u) ^ (pixel_y * 3812015801u) ^ (salt * 2798796415u);
    h ^= h >> 16u;
    h *= 0x7feb352du;
    h ^= h >> 15u;
    h *= 0x846ca68bu;
    h ^= h >> 16u;
    return h;
}

TkPtVec2 tk_pt_sample_sobol_2d(uint32_t pixel_x,
                               uint32_t pixel_y,
                               uint32_t sample_index,
                               uint32_t dim_pair) {
    const uint32_t seed_idx = tk_pt_hash_pixel(pixel_x, pixel_y, dim_pair * 3u + 1u);
    const uint32_t seed_x   = tk_pt_hash_pixel(pixel_x, pixel_y, dim_pair * 3u + 2u);
    const uint32_t seed_y   = tk_pt_hash_pixel(pixel_x, pixel_y, dim_pair * 3u + 3u);

    const uint32_t idx = owen_scramble_u32(sample_index, seed_idx);
    const uint32_t sx  = owen_scramble_u32(reverse_bits32(idx), seed_x);
    const uint32_t sy  = owen_scramble_u32(sobol_dim1_u32(idx), seed_y);
    return TkPtVec2{u32_to_unit_float(sx), u32_to_unit_float(sy)};
}

TkPtVec2 tk_pt_sample_r2(uint32_t pixel_x, uint32_t pixel_y, uint32_t sample_index) {
    /* Roberts R2 sequence: phi2 = 1.32471795724474602596... */
    constexpr double kAlpha1 = 0.75487766624669276005;
    constexpr double kAlpha2 = 0.56984029099805326591;

    const double shift_x = static_cast<double>(tk_pt_hash_pixel(pixel_x, pixel_y, 0x9E3779B9u)) / 4294967296.0;
    const double shift_y = static_cast<double>(tk_pt_hash_pixel(pixel_x, pixel_y, 0x85EBCA6Bu)) / 4294967296.0;
    const double n = static_cast<double>(sample_index + 1u);

    const double ux = std::fmod(shift_x + n * kAlpha1, 1.0);
    const double uy = std::fmod(shift_y + n * kAlpha2, 1.0);
    return TkPtVec2{
        clampf(static_cast<float>(ux), 0.0f, kMaxU01),
        clampf(static_cast<float>(uy), 0.0f, kMaxU01)
    };
}

/* ---- MIS & Physically-Based Material / Fresh-Blood Wetness BSDF ---- */

float tk_pt_mis_weight(TkPtMisHeuristic heuristic, float pdf_a, float pdf_b) {
    if (pdf_a <= 0.0f) return 0.0f;
    if (pdf_b <= 0.0f) return 1.0f;
    if (heuristic == TK_PT_MIS_BALANCE) {
        return pdf_a / (pdf_a + pdf_b);
    }
    const double a = static_cast<double>(pdf_a);
    const double b = static_cast<double>(pdf_b);
    const double a2 = a * a;
    const double b2 = b * b;
    return static_cast<float>(a2 / (a2 + b2));
}

void tk_pt_eval_effective_material(const TkPtMaterial *mat,
                                   float surface_blood_coverage,
                                   TkPtVec3 *out_albedo,
                                   float *out_roughness,
                                   float *out_metallic,
                                   TkPtVec3 *out_f0) {
    if (!mat) return;
    TkPtVec3 albedo = v3(clampf(mat->albedo.x, 0.0f, 1.0f),
                         clampf(mat->albedo.y, 0.0f, 1.0f),
                         clampf(mat->albedo.z, 0.0f, 1.0f));
    float roughness = clampf(mat->roughness, 0.04f, 1.0f);
    float metallic  = clampf(mat->metallic, 0.0f, 1.0f);
    const float ior = (mat->ior >= 1.0f) ? mat->ior : 1.5f;

    const float cov   = clampf(surface_blood_coverage, 0.0f, 1.0f);
    const float wet   = clampf(std::max(mat->blood_wetness, cov), 0.0f, 1.0f);
    const float thick = clampf(std::max(mat->blood_thickness, cov * 0.85f), 0.0f, 1.0f);

    float dielec_f0 = 0.0f;
    if ((mat->flags & TK_PT_MAT_PURE_LAMBERT) != 0u && wet <= 0.0f && thick <= 0.0f) {
        metallic = 0.0f;
        dielec_f0 = 0.0f;
    } else {
        const float r0 = (ior - 1.0f) / (ior + 1.0f);
        dielec_f0 = r0 * r0;
    }

    /* Fresh blood modulation (remaster.md M9.2):
     * - Thickness-dependent Beer-Lambert absorption heavily absorbs green/blue,
     *   yielding dark oxblood body color that never glows under green light.
     * - Wet film lowers roughness for sharp narrow specular glints and shifts F0
     *   toward liquid blood IOR (~1.37 -> F0 = 0.0244) while conserving energy. */
    if (thick > 0.0f) {
        const float t_scale = thick * 2.4f;
        const TkPtVec3 transmit = v3(std::exp(-1.40f * t_scale),
                                     std::exp(-7.60f * t_scale),
                                     std::exp(-8.80f * t_scale));
        const TkPtVec3 absorbed_base = v3_mul(albedo, transmit);
        const TkPtVec3 oxblood_body = v3(0.105f, 0.007f, 0.007f);
        const float body_mix = clampf(1.0f - std::exp(-2.2f * thick), 0.0f, 0.92f);
        albedo = v3_lerp(absorbed_base, oxblood_body, body_mix);
        metallic *= (1.0f - 0.85f * thick);
    }

    if (wet > 0.0f) {
        roughness = clampf(lerpf(roughness, 0.08f, wet * 0.88f), 0.04f, 1.0f);
        const float blood_f0 = 0.0244f; /* IOR ~ 1.37 */
        dielec_f0 = lerpf(dielec_f0, blood_f0, wet);
    }

    const TkPtVec3 f0 = v3_lerp(v3(dielec_f0, dielec_f0, dielec_f0), albedo, metallic);

    if (out_albedo)    *out_albedo = albedo;
    if (out_roughness) *out_roughness = roughness;
    if (out_metallic)  *out_metallic = metallic;
    if (out_f0)        *out_f0 = f0;
}

static void bsdf_eval_split(const TkPtMaterial *mat,
                            float surface_blood_coverage,
                            TkPtVec3 n,
                            TkPtVec3 v,
                            TkPtVec3 l,
                            TkPtVec3 &out_diff,
                            TkPtVec3 &out_spec) {
    out_diff = v3(0.0f, 0.0f, 0.0f);
    out_spec = v3(0.0f, 0.0f, 0.0f);
    if (!mat) return;
    const float ndotv = v3_dot(n, v);
    const float ndotl = v3_dot(n, l);
    if (ndotv <= 1e-6f || ndotl <= 1e-6f) return;

    TkPtVec3 albedo{};
    TkPtVec3 f0{};
    float roughness = 0.5f;
    float metallic = 0.0f;
    tk_pt_eval_effective_material(mat, surface_blood_coverage,
                                  &albedo, &roughness, &metallic, &f0);

    if (v3_max_comp(f0) <= 1e-7f && metallic <= 1e-7f) {
        out_diff = v3_scale(albedo, kInvPi);
        return;
    }

    const TkPtVec3 h_sum = v3_add(v, l);
    if (v3_len_sq(h_sum) <= 1e-12f) return;
    const TkPtVec3 h = v3_norm(h_sum);
    const float ndoth = std::max(0.0f, v3_dot(n, h));
    const float vdoth = std::max(0.0f, v3_dot(v, h));

    const float alpha = clampf(roughness * roughness, 0.0016f, 1.0f);
    const TkPtVec3 F = fresnel_schlick(vdoth, f0);
    const float D = ggx_d(ndoth, alpha);
    const float G2 = ggx_g2(ndotv, ndotl, alpha);

    const float spec_denom = std::max(4.0f * ndotv * ndotl, 1e-7f);
    out_spec = v3_scale(F, (D * G2) / spec_denom);

    const TkPtVec3 k_d = v3((1.0f - F.x) * (1.0f - metallic),
                            (1.0f - F.y) * (1.0f - metallic),
                            (1.0f - F.z) * (1.0f - metallic));
    out_diff = v3_scale(v3_mul(k_d, albedo), kInvPi);
}

TkPtVec3 tk_pt_bsdf_eval(const TkPtMaterial *mat,
                         float surface_blood_coverage,
                         TkPtVec3 n,
                         TkPtVec3 v,
                         TkPtVec3 l) {
    TkPtVec3 f_diff{}, f_spec{};
    bsdf_eval_split(mat, surface_blood_coverage, n, v, l, f_diff, f_spec);
    return v3_add(f_diff, f_spec);
}

float tk_pt_bsdf_pdf(const TkPtMaterial *mat,
                     float surface_blood_coverage,
                     TkPtVec3 n,
                     TkPtVec3 v,
                     TkPtVec3 l) {
    if (!mat) return 0.0f;
    const float ndotv = v3_dot(n, v);
    const float ndotl = v3_dot(n, l);
    if (ndotv <= 1e-6f || ndotl <= 1e-6f) {
        return 0.0f;
    }

    TkPtVec3 albedo{};
    TkPtVec3 f0{};
    float roughness = 0.5f;
    float metallic = 0.0f;
    tk_pt_eval_effective_material(mat, surface_blood_coverage,
                                  &albedo, &roughness, &metallic, &f0);

    const float p_spec = compute_spec_lobe_prob(albedo, metallic, f0, ndotv);
    const float pdf_diff = ndotl * kInvPi;
    if (p_spec <= 0.0f) {
        return pdf_diff;
    }

    const TkPtVec3 h_sum = v3_add(v, l);
    if (v3_len_sq(h_sum) <= 1e-12f) {
        return (1.0f - p_spec) * pdf_diff;
    }
    const TkPtVec3 h = v3_norm(h_sum);
    const float ndoth = std::max(0.0f, v3_dot(n, h));
    const float alpha = clampf(roughness * roughness, 0.0016f, 1.0f);

    /* Exact Heitz VNDF reflection solid-angle PDF: G1(V) * D(H) / (4 * NdotV). */
    const float pdf_spec = (ggx_g1(ndotv, alpha) * ggx_d(ndoth, alpha)) /
                           std::max(4.0f * ndotv, 1e-7f);
    return (1.0f - p_spec) * pdf_diff + p_spec * pdf_spec;
}

bool tk_pt_bsdf_sample(const TkPtMaterial *mat,
                       float surface_blood_coverage,
                       TkPtVec3 n,
                       TkPtVec3 v,
                       float u_lobe,
                       TkPtVec2 u_dir,
                       TkPtVec3 *out_l,
                       TkPtVec3 *out_f,
                       float *out_pdf,
                       bool *out_is_specular) {
    if (!mat || !out_l || !out_f || !out_pdf) return false;
    const float ndotv = v3_dot(n, v);
    if (ndotv <= 1e-6f) return false;

    TkPtVec3 albedo{};
    TkPtVec3 f0{};
    float roughness = 0.5f;
    float metallic = 0.0f;
    tk_pt_eval_effective_material(mat, surface_blood_coverage,
                                  &albedo, &roughness, &metallic, &f0);

    const float p_spec = compute_spec_lobe_prob(albedo, metallic, f0, ndotv);
    const bool sample_spec = (u_lobe < p_spec);

    TkPtVec3 t{}, b{};
    build_onb(n, t, b);

    TkPtVec3 l_world{};
    if (!sample_spec) {
        /* Cosine-weighted hemisphere sampling. */
        const float r = std::sqrt(clampf(u_dir.x, 0.0f, kMaxU01));
        const float phi = kTwoPi * u_dir.y;
        const float lx = r * std::cos(phi);
        const float ly = r * std::sin(phi);
        const float lz = std::sqrt(std::max(0.0f, 1.0f - lx * lx - ly * ly));
        l_world = v3_norm(local_to_world(v3(lx, ly, lz), t, b, n));
    } else {
        /* Heitz (2018) GGX VNDF sampling. */
        const float alpha = clampf(roughness * roughness, 0.0016f, 1.0f);
        const TkPtVec3 ve = world_to_local(v, t, b, n);
        const TkPtVec3 vh = v3_norm(v3(alpha * ve.x, alpha * ve.y, std::max(ve.z, 1e-6f)));
        const float lensq = vh.x * vh.x + vh.y * vh.y;
        const TkPtVec3 t1 = (lensq > 1e-12f)
                                ? v3(-vh.y / std::sqrt(lensq), vh.x / std::sqrt(lensq), 0.0f)
                                : v3(1.0f, 0.0f, 0.0f);
        const TkPtVec3 t2 = v3_cross(vh, t1);
        const float r = std::sqrt(clampf(u_dir.x, 0.0f, kMaxU01));
        const float phi = kTwoPi * u_dir.y;
        const float pt1 = r * std::cos(phi);
        float pt2 = r * std::sin(phi);
        const float s = 0.5f * (1.0f + vh.z);
        pt2 = (1.0f - s) * std::sqrt(std::max(0.0f, 1.0f - pt1 * pt1)) + s * pt2;
        const float pz = std::sqrt(std::max(0.0f, 1.0f - pt1 * pt1 - pt2 * pt2));
        const TkPtVec3 nh = v3_add(v3_add(v3_scale(t1, pt1), v3_scale(t2, pt2)),
                                   v3_scale(vh, pz));
        const TkPtVec3 ne = v3_norm(v3(alpha * nh.x, alpha * nh.y, std::max(0.0f, nh.z)));
        const float vdotn = v3_dot(ve, ne);
        const TkPtVec3 le = v3_sub(v3_scale(ne, 2.0f * vdotn), ve);
        if (le.z <= 1e-6f) {
            return false;
        }
        l_world = v3_norm(local_to_world(le, t, b, n));
    }

    if (v3_dot(n, l_world) <= 1e-6f) {
        return false;
    }

    const float pdf = tk_pt_bsdf_pdf(mat, surface_blood_coverage, n, v, l_world);
    if (pdf <= 1e-9f) {
        return false;
    }
    const TkPtVec3 f = tk_pt_bsdf_eval(mat, surface_blood_coverage, n, v, l_world);
    *out_l = l_world;
    *out_f = f;
    *out_pdf = pdf;
    if (out_is_specular) *out_is_specular = sample_spec;
    return true;
}

/* ---- Multi-Bounce Path Tracer (Hybrid GI, Full PT & Progressive Reference) ---- */

bool tk_pt_render_frame(const TkPtScene *scene,
                        const TkPtCamera *camera,
                        const TkPtConfig *cfg,
                        uint32_t width,
                        uint32_t height,
                        const TkPtPrimaryHitInput *hybrid_gbuffer,
                        TkPtPixelOutput *out_pixels,
                        TkPtTelemetry *out_telemetry) {
    if (!scene || !cfg || !out_pixels || width == 0u || height == 0u) {
        return false;
    }
    if (cfg->mode == TK_PT_MODE_HYBRID_GI && !hybrid_gbuffer) {
        return false;
    }
    if (cfg->mode != TK_PT_MODE_HYBRID_GI && !camera) {
        return false;
    }
    if (scene->triangle_count > 0u && (!scene->triangles || !scene->materials)) {
        return false;
    }

    TkPtTransportPolicy policy{};
    tk_pt_resolve_transport_policy(cfg->mode, cfg->requested_transports, cfg->denoiser, &policy);

    const uint32_t spp = std::max(1u, cfg->spp);
    const uint32_t max_bounces = std::min(cfg->max_bounces, TK_PT_MAX_BOUNCES);
    const float clamp_limit = (cfg->mode == TK_PT_MODE_PROGRESSIVE_REF) ? 0.0f : cfg->radiance_clamp;

    const EmitterTable emitters = build_emitter_table(*scene);

    uint32_t excluded_shadow_triangles = 0u;
    for (uint32_t i = 0u; i < scene->triangle_count; ++i) {
        if (is_excluded_shadow_triangle(*scene, scene->triangles[i])) {
            ++excluded_shadow_triangles;
        }
    }

    uint64_t primary_rays = 0u;
    uint64_t visibility_rays = 0u;
    uint64_t continuation_rays = 0u;
    uint64_t cutout_alpha_rejects = 0u;
    uint64_t nee_samples_traced = 0u;
    double sum_direct_lum = 0.0;
    double sum_bounce_lum = 0.0;
    double sum_total_lum = 0.0;
    double sum_direct_rgb[3] = {0.0, 0.0, 0.0};
    double sum_bounce_rgb[3] = {0.0, 0.0, 0.0};
    double sum_pixel_var = 0.0;

    const uint64_t pixel_count = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);

    for (uint32_t py = 0u; py < height; ++py) {
        for (uint32_t px = 0u; px < width; ++px) {
            const uint32_t idx = py * width + px;
            TkPtPixelOutput &pix = out_pixels[idx];
            std::memset(&pix, 0, sizeof(pix));

            double acc_direct[3] = {0.0, 0.0, 0.0};
            double acc_indirect[3] = {0.0, 0.0, 0.0};
            double acc_diff_demod[3] = {0.0, 0.0, 0.0};
            double acc_spec_demod[3] = {0.0, 0.0, 0.0};
            double acc_diff_hitdist = 0.0;
            double acc_spec_hitdist = 0.0;
            uint32_t diff_dist_cnt = 0u;
            uint32_t spec_dist_cnt = 0u;
            double lum_m1 = 0.0;
            double lum_m2 = 0.0;

            for (uint32_t s = 0u; s < spp; ++s) {
                const uint32_t sample_idx = cfg->sample_offset + s;
                TkPtVec3 sample_direct = v3(0.0f, 0.0f, 0.0f);
                TkPtVec3 sample_indirect = v3(0.0f, 0.0f, 0.0f);
                TkPtVec3 sample_diff_path = v3(0.0f, 0.0f, 0.0f);
                TkPtVec3 sample_spec_path = v3(0.0f, 0.0f, 0.0f);

                bool hit_valid = false;
                TkPtVec3 pos{};
                TkPtVec3 ng{};
                TkPtVec3 ns{};
                TkPtVec3 view_dir{};
                uint32_t mat_id = 0u;
                uint32_t inst_id = 0u;
                uint32_t face_id = 0u;
                uint32_t hit_tri_idx = UINT32_MAX;
                float blood_cov = 0.0f;
                float primary_depth = 0.0f;

                if (cfg->mode == TK_PT_MODE_HYBRID_GI) {
                    const TkPtPrimaryHitInput &g = hybrid_gbuffer[idx];
                    hit_valid = g.valid && (g.material_id < scene->material_count) &&
                                !is_excluded_shadow_material(scene->materials[g.material_id]);
                    if (hit_valid) {
                        pos = g.position;
                        ng = v3_norm(g.geom_normal);
                        ns = v3_norm(g.shading_normal);
                        view_dir = v3_norm(g.view_dir);
                        mat_id = g.material_id;
                        inst_id = g.instance_id;
                        face_id = g.face_id;
                        blood_cov = g.blood_coverage;
                        primary_depth = g.linear_depth;
                    } else if (g.valid && g.material_id < scene->material_count &&
                               is_excluded_shadow_material(scene->materials[g.material_id]) &&
                               camera != nullptr) {
                        const TkPtVec2 jitter = (spp > 1u)
                                                    ? tk_pt_sample_r2(px, py, sample_idx)
                                                    : TkPtVec2{0.5f, 0.5f};
                        const Ray primary_ray = generate_camera_ray(*camera, px, py, width, height, jitter);
                        ++primary_rays;
                        const HitInfo h = trace_closest(*scene, primary_ray, camera->far_z, &cutout_alpha_rejects);
                        if (h.hit && scene->triangles[h.tri_idx].material_id < scene->material_count) {
                            const TkPtTriangle &tri = scene->triangles[h.tri_idx];
                            hit_valid = true;
                            pos = h.position;
                            ng = h.geom_normal;
                            ns = h.shading_normal;
                            view_dir = v3_neg(primary_ray.dir);
                            mat_id = tri.material_id;
                            inst_id = tri.instance_id;
                            face_id = tri.face_id;
                            hit_tri_idx = h.tri_idx;
                            blood_cov = tri.blood_coverage;
                            primary_depth = h.t * std::max(0.0f, v3_dot(primary_ray.dir, camera->forward));
                        }
                    }
                } else {
                    const TkPtVec2 jitter = (spp > 1u || cfg->mode == TK_PT_MODE_PROGRESSIVE_REF)
                                                ? tk_pt_sample_r2(px, py, sample_idx)
                                                : TkPtVec2{0.5f, 0.5f};
                    const Ray primary_ray = generate_camera_ray(*camera, px, py, width, height, jitter);
                    ++primary_rays;
                    const HitInfo h = trace_closest(*scene, primary_ray, camera->far_z, &cutout_alpha_rejects);
                    if (h.hit && scene->triangles[h.tri_idx].material_id < scene->material_count) {
                        const TkPtTriangle &tri = scene->triangles[h.tri_idx];
                        hit_valid = true;
                        pos = h.position;
                        ng = h.geom_normal;
                        ns = h.shading_normal;
                        view_dir = v3_neg(primary_ray.dir);
                        mat_id = tri.material_id;
                        inst_id = tri.instance_id;
                        face_id = tri.face_id;
                        hit_tri_idx = h.tri_idx;
                        blood_cov = tri.blood_coverage;
                        primary_depth = h.t * std::max(0.0f, v3_dot(primary_ray.dir, camera->forward));
                    }
                }

                if (!hit_valid) {
                    sample_direct = evaluate_miss_radiance(*scene);
                    const double l = static_cast<double>(v3_luma(sample_direct));
                    lum_m1 += l;
                    lum_m2 += l * l;
                    acc_direct[0] += sample_direct.x;
                    acc_direct[1] += sample_direct.y;
                    acc_direct[2] += sample_direct.z;
                    continue;
                }

                /* Flip normals to front-facing hemisphere if two-sided or grazing. */
                if (v3_dot(ng, view_dir) < 0.0f) {
                    ng = v3_neg(ng);
                }
                if (v3_dot(ns, ng) < 0.0f) {
                    ns = v3_neg(ns);
                }

                /* Populate guide outputs from the first hitting sample. */
                TkPtVec3 primary_albedo{};
                TkPtVec3 primary_f0{};
                float primary_rough = 0.5f;
                float primary_metal = 0.0f;
                tk_pt_eval_effective_material(&scene->materials[mat_id], blood_cov,
                                              &primary_albedo, &primary_rough,
                                              &primary_metal, &primary_f0);
                const bool record_guide = (pix.hit_valid == 0u);
                if (record_guide) {
                    pix.hit_valid = 1u;
                    pix.albedo_diffuse = v3_scale(primary_albedo, 1.0f - primary_metal);
                    pix.albedo_specular = primary_f0;
                    pix.normal = ns;
                    pix.roughness = primary_rough;
                    pix.linear_depth = primary_depth;
                    pix.instance_id = inst_id;
                    pix.face_id = face_id;
                    pix.material_id = mat_id;
                    pix.blood_coverage = blood_cov;
                }

                TkPtVec3 throughput = v3(1.0f, 1.0f, 1.0f);
                float prev_bsdf_pdf = 0.0f;
                bool first_bounce_is_spec = false;

                for (uint32_t bounce = 0u; bounce <= max_bounces; ++bounce) {
                    const TkPtMaterial &mat = scene->materials[mat_id];

                    /* 1. Accumulate hit emission (MIS-weighted for bounce >= 1 to prevent double-counting). */
                    if (v3_is_nonzero(mat.emission)) {
                        float tri_area = 0.0f;
                        TkPtVec3 tri_ng = ng;
                        if (hit_tri_idx < scene->triangle_count) {
                            tri_ng = triangle_geom_normal_and_area(scene->triangles[hit_tri_idx], tri_area);
                        }
                        const bool two_sided = (mat.flags & TK_PT_MAT_TWO_SIDED) != 0u;
                        const float emit_cos = two_sided ? std::fabs(v3_dot(tri_ng, view_dir))
                                                         : v3_dot(tri_ng, view_dir);
                        if (emit_cos > 1e-6f) {
                            if (bounce == 0u) {
                                sample_direct = v3_add(sample_direct, v3_mul(throughput, mat.emission));
                            } else if (cfg->enable_bsdf_emitter) {
                                float w_bsdf = 1.0f;
                                if (cfg->enable_nee &&
                                    hit_tri_idx < scene->triangle_count &&
                                    emitters.tri_pmf[hit_tri_idx] > 0.0f &&
                                    tri_area > 1e-10f) {
                                    /* Solid angle PDF of having sampled this exact hit point via NEE. */
                                    const float pdf_area = emitters.tri_pmf[hit_tri_idx] / tri_area;
                                    const float pdf_nee_omega = (pdf_area * primary_depth * primary_depth) / emit_cos;
                                    w_bsdf = tk_pt_mis_weight(cfg->mis_heuristic, prev_bsdf_pdf, pdf_nee_omega);
                                }
                                TkPtVec3 contrib = v3_scale(v3_mul(throughput, mat.emission), w_bsdf);
                                if (bounce >= 2u) {
                                    contrib = clamp_radiance_if_enabled(contrib, clamp_limit);
                                    sample_indirect = v3_add(sample_indirect, contrib);
                                } else {
                                    /* Bounce 1 BSDF emitter hit is the MIS partner of bounce 0 NEE (direct). */
                                    sample_direct = v3_add(sample_direct, contrib);
                                }
                                if (first_bounce_is_spec) {
                                    sample_spec_path = v3_add(sample_spec_path, contrib);
                                } else {
                                    sample_diff_path = v3_add(sample_diff_path, contrib);
                                }
                            }
                        }
                    }

                    /* 2. Explicit Next-Event Estimation (NEE) toward emissive area lights
                     *    with unbiased RIS emitter resampling & adaptive bounce-0 contact/detail NEE. */
                    const bool will_continue = (bounce < max_bounces);
                    if (cfg->enable_nee && !emitters.emitters.empty()) {
                        const bool is_contact_or_detail =
                            (bounce == 0u) &&
                            (((mat.flags & (TK_PT_MAT_HIGH_DETAIL_CASTER | TK_PT_MAT_ALPHA_CUTOUT)) != 0u) ||
                             (primary_depth < 2.5f));
                        const uint32_t nee_samples =
                            (is_contact_or_detail && cfg->contact_nee_samples > 1u)
                                ? std::min(cfg->contact_nee_samples, 8u)
                                : 1u;
                        const bool use_ris =
                            cfg->enable_ris_di &&
                            (emitters.emitters.size() > 1u) &&
                            (cfg->ris_candidates > 1u);
                        const uint32_t ris_m = use_ris ? std::min(cfg->ris_candidates, 16u) : 1u;
                        const float inv_nee_samples = 1.0f / static_cast<float>(nee_samples);

                        for (uint32_t ns_idx = 0u; ns_idx < nee_samples; ++ns_idx) {
                            ++nee_samples_traced;

                            const EmissiveTri *chosen_em = nullptr;
                            TkPtVec3 chosen_l_dir{};
                            float chosen_dist = 0.0f;
                            float chosen_ndotl = 0.0f;
                            float chosen_pdf_nee_omega = 0.0f;
                            TkPtVec3 chosen_f_diff{};
                            TkPtVec3 chosen_f_spec{};
                            float ris_inv_pdf_omega = 0.0f;
                            bool has_candidate = false;

                            if (!use_ris) {
                                const uint32_t dim_sel = (ns_idx == 0u)
                                                             ? (1u + bounce * 5u)
                                                             : (100u + bounce * 64u + ns_idx * 32u);
                                const uint32_t dim_tri = (ns_idx == 0u)
                                                             ? (2u + bounce * 5u)
                                                             : (101u + bounce * 64u + ns_idx * 32u);
                                const TkPtVec2 u_sel = tk_pt_sample_sobol_2d(px, py, sample_idx, dim_sel);
                                const TkPtVec2 u_tri = tk_pt_sample_sobol_2d(px, py, sample_idx, dim_tri);
                                const EmissiveTri *em = sample_emitter(emitters, u_sel.x);
                                if (em && em->tri_idx != hit_tri_idx) {
                                    const TkPtTriangle &ltri = scene->triangles[em->tri_idx];
                                    const float su0 = std::sqrt(clampf(u_tri.x, 0.0f, kMaxU01));
                                    const float b0 = 1.0f - su0;
                                    const float b1 = u_tri.y * su0;
                                    const float b2 = 1.0f - b0 - b1;
                                    const TkPtVec3 lp = v3_add(
                                        v3_add(v3_scale(ltri.v0, b0), v3_scale(ltri.v1, b1)),
                                        v3_scale(ltri.v2, b2));
                                    const TkPtVec3 to_l = v3_sub(lp, pos);
                                    const float dist2 = v3_len_sq(to_l);
                                    const float dist = std::sqrt(dist2);
                                    if (dist > 1e-4f) {
                                        const TkPtVec3 l_dir = v3_scale(to_l, 1.0f / dist);
                                        const float ndotl = v3_dot(ns, l_dir);
                                        const float ndotl_g = v3_dot(ng, l_dir);
                                        const float cos_l = em->two_sided
                                                                ? std::fabs(v3_dot(em->geom_normal, v3_neg(l_dir)))
                                                                : v3_dot(em->geom_normal, v3_neg(l_dir));
                                        if (ndotl > 1e-6f && ndotl_g > 1e-6f && cos_l > 1e-6f) {
                                            const float pdf_area = em->pmf / em->area;
                                            const float pdf_nee_omega = (pdf_area * dist2) / cos_l;
                                            bsdf_eval_split(&mat, blood_cov, ns, view_dir, l_dir,
                                                            chosen_f_diff, chosen_f_spec);
                                            chosen_em = em;
                                            chosen_l_dir = l_dir;
                                            chosen_dist = dist;
                                            chosen_ndotl = ndotl;
                                            chosen_pdf_nee_omega = pdf_nee_omega;
                                            ris_inv_pdf_omega = 1.0f / std::max(pdf_nee_omega, 1e-12f);
                                            has_candidate = true;
                                        }
                                    }
                                }
                            } else {
                                float w_sum = 0.0f;
                                float chosen_p_hat = 0.0f;
                                for (uint32_t c = 0u; c < ris_m; ++c) {
                                    const uint32_t dim_sel = (ns_idx == 0u && c == 0u)
                                                                 ? (1u + bounce * 5u)
                                                                 : (100u + bounce * 64u + ns_idx * 32u + c * 2u);
                                    const uint32_t dim_tri = (ns_idx == 0u && c == 0u)
                                                                 ? (2u + bounce * 5u)
                                                                 : (101u + bounce * 64u + ns_idx * 32u + c * 2u);
                                    const TkPtVec2 u_sel = tk_pt_sample_sobol_2d(px, py, sample_idx, dim_sel);
                                    const TkPtVec2 u_tri = tk_pt_sample_sobol_2d(px, py, sample_idx, dim_tri);
                                    const EmissiveTri *em = sample_emitter(emitters, u_sel.x);
                                    if (!em || em->tri_idx == hit_tri_idx) {
                                        continue;
                                    }
                                    const TkPtTriangle &ltri = scene->triangles[em->tri_idx];
                                    const float su0 = std::sqrt(clampf(u_tri.x, 0.0f, kMaxU01));
                                    const float b0 = 1.0f - su0;
                                    const float b1 = u_tri.y * su0;
                                    const float b2 = 1.0f - b0 - b1;
                                    const TkPtVec3 lp = v3_add(
                                        v3_add(v3_scale(ltri.v0, b0), v3_scale(ltri.v1, b1)),
                                        v3_scale(ltri.v2, b2));
                                    const TkPtVec3 to_l = v3_sub(lp, pos);
                                    const float dist2 = v3_len_sq(to_l);
                                    const float dist = std::sqrt(dist2);
                                    if (dist <= 1e-4f) {
                                        continue;
                                    }
                                    const TkPtVec3 l_dir = v3_scale(to_l, 1.0f / dist);
                                    const float ndotl = v3_dot(ns, l_dir);
                                    const float ndotl_g = v3_dot(ng, l_dir);
                                    const float cos_l = em->two_sided
                                                            ? std::fabs(v3_dot(em->geom_normal, v3_neg(l_dir)))
                                                            : v3_dot(em->geom_normal, v3_neg(l_dir));
                                    if (ndotl <= 1e-6f || ndotl_g <= 1e-6f || cos_l <= 1e-6f) {
                                        continue;
                                    }
                                    const float pdf_area = em->pmf / em->area;
                                    const float pdf_nee_omega = (pdf_area * dist2) / cos_l;
                                    TkPtVec3 f_diff{}, f_spec{};
                                    bsdf_eval_split(&mat, blood_cov, ns, view_dir, l_dir, f_diff, f_spec);
                                    const TkPtVec3 f_tot = v3_add(f_diff, f_spec);
                                    const float p_hat = v3_luma(v3_mul(f_tot, em->emission)) * ndotl;
                                    if (p_hat <= 0.0f || pdf_nee_omega <= 1e-12f) {
                                        continue;
                                    }
                                    const float w_i = p_hat / pdf_nee_omega;
                                    w_sum += w_i;
                                    if (!has_candidate || (u_sel.y * w_sum < w_i)) {
                                        chosen_em = em;
                                        chosen_l_dir = l_dir;
                                        chosen_dist = dist;
                                        chosen_ndotl = ndotl;
                                        chosen_pdf_nee_omega = pdf_nee_omega;
                                        chosen_f_diff = f_diff;
                                        chosen_f_spec = f_spec;
                                        chosen_p_hat = p_hat;
                                        has_candidate = true;
                                    }
                                }
                                if (has_candidate && chosen_p_hat > 0.0f) {
                                    ris_inv_pdf_omega = w_sum / (static_cast<float>(ris_m) * chosen_p_hat);
                                } else {
                                    has_candidate = false;
                                }
                            }

                            if (has_candidate && chosen_em != nullptr) {
                                const Ray vis_ray{offset_ray_origin(pos, ng), chosen_l_dir};
                                ++visibility_rays;
                                const bool occluded = trace_occluded(*scene, vis_ray,
                                                                     chosen_dist - 2e-4f,
                                                                     chosen_em->tri_idx,
                                                                     &cutout_alpha_rejects);
                                if (!occluded) {
                                    if (bounce == 0u && record_guide) {
                                        pix.visibility_bits |= 1u;
                                    }
                                    const TkPtVec3 f = v3_add(chosen_f_diff, chosen_f_spec);
                                    const float pdf_bsdf = tk_pt_bsdf_pdf(&mat, blood_cov, ns, view_dir, chosen_l_dir);
                                    const float w_nee = (will_continue && cfg->enable_bsdf_emitter)
                                                            ? tk_pt_mis_weight(cfg->mis_heuristic, chosen_pdf_nee_omega, pdf_bsdf)
                                                            : 1.0f;
                                    const float geom_factor = w_nee * chosen_ndotl * ris_inv_pdf_omega * inv_nee_samples;
                                    TkPtVec3 contrib = v3_scale(v3_mul(v3_mul(throughput, f), chosen_em->emission), geom_factor);
                                    if (bounce == 0u) {
                                        sample_direct = v3_add(sample_direct, contrib);
                                        sample_diff_path = v3_add(sample_diff_path,
                                            v3_scale(v3_mul(v3_mul(throughput, chosen_f_diff), chosen_em->emission), geom_factor));
                                        sample_spec_path = v3_add(sample_spec_path,
                                            v3_scale(v3_mul(v3_mul(throughput, chosen_f_spec), chosen_em->emission), geom_factor));
                                    } else {
                                        contrib = clamp_radiance_if_enabled(contrib, clamp_limit);
                                        sample_indirect = v3_add(sample_indirect, contrib);
                                        if (first_bounce_is_spec) {
                                            sample_spec_path = v3_add(sample_spec_path, contrib);
                                        } else {
                                            sample_diff_path = v3_add(sample_diff_path, contrib);
                                        }
                                    }
                                }
                            }
                        }
                    }

                    if (!will_continue) {
                        break;
                    }

                    /* 3. Compensated Russian Roulette (uncorrelated Sobol dimension pair). */
                    if (cfg->use_russian_roulette && bounce >= cfg->rr_start_bounce) {
                        const float p_survive = clampf(v3_max_comp(throughput),
                                                       clampf(cfg->rr_min_survival, 0.01f, 0.99f),
                                                       0.98f);
                        const TkPtVec2 u_rr = tk_pt_sample_sobol_2d(px, py, sample_idx, 5u + bounce * 5u);
                        if (u_rr.x >= p_survive) {
                            break;
                        }
                        throughput = v3_scale(throughput, 1.0f / p_survive);
                    }

                    /* 4. BSDF continuation sampling. */
                    const TkPtVec2 u_lobe = tk_pt_sample_sobol_2d(px, py, sample_idx, 3u + bounce * 5u);
                    const TkPtVec2 u_dir  = tk_pt_sample_sobol_2d(px, py, sample_idx, 4u + bounce * 5u);
                    TkPtVec3 next_dir{};
                    TkPtVec3 f_val{};
                    float pdf_bsdf = 0.0f;
                    bool is_spec = false;
                    if (!tk_pt_bsdf_sample(&mat, blood_cov, ns, view_dir,
                                           u_lobe.x, u_dir,
                                           &next_dir, &f_val, &pdf_bsdf, &is_spec)) {
                        break;
                    }
                    const float ndotl = v3_dot(ns, next_dir);
                    if (ndotl <= 1e-6f || pdf_bsdf <= 1e-10f) {
                        break;
                    }
                    if (bounce == 0u) {
                        first_bounce_is_spec = is_spec;
                    }
                    throughput = v3_mul(throughput, v3_scale(f_val, ndotl / pdf_bsdf));
                    if (v3_max_comp(throughput) <= 1e-8f) {
                        break;
                    }
                    prev_bsdf_pdf = pdf_bsdf;

                    /* 5. Trace continuation ray. */
                    const Ray cont_ray{offset_ray_origin(pos, ng), next_dir};
                    ++continuation_rays;
                    const HitInfo nh = trace_closest(*scene, cont_ray, 1e6f, &cutout_alpha_rejects);
                    if (!nh.hit || scene->triangles[nh.tri_idx].material_id >= scene->material_count) {
                        const TkPtVec3 env = evaluate_miss_radiance(*scene);
                        if (v3_is_nonzero(env)) {
                            const TkPtVec3 contrib = clamp_radiance_if_enabled(
                                v3_mul(throughput, env), clamp_limit);
                            sample_indirect = v3_add(sample_indirect, contrib);
                        }
                        break;
                    }

                    if (bounce == 0u) {
                        if (is_spec) {
                            acc_spec_hitdist += static_cast<double>(nh.t);
                            ++spec_dist_cnt;
                        } else {
                            acc_diff_hitdist += static_cast<double>(nh.t);
                            ++diff_dist_cnt;
                        }
                    }

                    const TkPtTriangle &ntri = scene->triangles[nh.tri_idx];
                    pos = nh.position;
                    ng = nh.geom_normal;
                    ns = nh.shading_normal;
                    view_dir = v3_neg(cont_ray.dir);
                    if (v3_dot(ng, view_dir) < 0.0f) ng = v3_neg(ng);
                    if (v3_dot(ns, ng) < 0.0f) ns = v3_neg(ns);
                    mat_id = ntri.material_id;
                    hit_tri_idx = nh.tri_idx;
                    blood_cov = ntri.blood_coverage;
                    primary_depth = nh.t; /* Reused as segment length for bounce>=1 MIS solid-angle conversion */
                }

                acc_direct[0]   += static_cast<double>(sample_direct.x);
                acc_direct[1]   += static_cast<double>(sample_direct.y);
                acc_direct[2]   += static_cast<double>(sample_direct.z);
                acc_indirect[0] += static_cast<double>(sample_indirect.x);
                acc_indirect[1] += static_cast<double>(sample_indirect.y);
                acc_indirect[2] += static_cast<double>(sample_indirect.z);

                /* Demodulate diffuse & specular channels safely (min floor 0.03 per NRD/SVGF). */
                const TkPtVec3 d_alb = v3(std::max(pix.albedo_diffuse.x, 0.03f),
                                          std::max(pix.albedo_diffuse.y, 0.03f),
                                          std::max(pix.albedo_diffuse.z, 0.03f));
                const TkPtVec3 s_alb = v3(std::max(pix.albedo_specular.x, 0.03f),
                                          std::max(pix.albedo_specular.y, 0.03f),
                                          std::max(pix.albedo_specular.z, 0.03f));
                acc_diff_demod[0] += static_cast<double>(sample_diff_path.x / d_alb.x);
                acc_diff_demod[1] += static_cast<double>(sample_diff_path.y / d_alb.y);
                acc_diff_demod[2] += static_cast<double>(sample_diff_path.z / d_alb.z);
                acc_spec_demod[0] += static_cast<double>(sample_spec_path.x / s_alb.x);
                acc_spec_demod[1] += static_cast<double>(sample_spec_path.y / s_alb.y);
                acc_spec_demod[2] += static_cast<double>(sample_spec_path.z / s_alb.z);

                const TkPtVec3 sample_total = v3_add(sample_direct, sample_indirect);
                const double sl = static_cast<double>(v3_luma(sample_total));
                lum_m1 += sl;
                lum_m2 += sl * sl;
            }

            const double inv_spp = 1.0 / static_cast<double>(spp);
            pix.direct_radiance = v3(static_cast<float>(acc_direct[0] * inv_spp),
                                     static_cast<float>(acc_direct[1] * inv_spp),
                                     static_cast<float>(acc_direct[2] * inv_spp));
            pix.indirect_radiance = v3(static_cast<float>(acc_indirect[0] * inv_spp),
                                       static_cast<float>(acc_indirect[1] * inv_spp),
                                       static_cast<float>(acc_indirect[2] * inv_spp));
            pix.total_radiance = v3_add(pix.direct_radiance, pix.indirect_radiance);
            pix.demod_diffuse = v3(static_cast<float>(acc_diff_demod[0] * inv_spp),
                                   static_cast<float>(acc_diff_demod[1] * inv_spp),
                                   static_cast<float>(acc_diff_demod[2] * inv_spp));
            pix.demod_specular = v3(static_cast<float>(acc_spec_demod[0] * inv_spp),
                                    static_cast<float>(acc_spec_demod[1] * inv_spp),
                                    static_cast<float>(acc_spec_demod[2] * inv_spp));
            pix.diffuse_hit_dist = (diff_dist_cnt > 0u)
                                       ? static_cast<float>(acc_diff_hitdist / static_cast<double>(diff_dist_cnt))
                                       : 0.0f;
            pix.specular_hit_dist = (spec_dist_cnt > 0u)
                                        ? static_cast<float>(acc_spec_hitdist / static_cast<double>(spec_dist_cnt))
                                        : 0.0f;

            const double mean_l = lum_m1 * inv_spp;
            const double sample_var = std::max(0.0, lum_m2 * inv_spp - mean_l * mean_l);
            /* Variance of the mean estimator (decreases as 1/N with SPP). */
            sum_pixel_var += sample_var * inv_spp;

            sum_direct_lum += static_cast<double>(v3_luma(pix.direct_radiance));
            sum_bounce_lum += static_cast<double>(v3_luma(pix.indirect_radiance));
            sum_total_lum  += static_cast<double>(v3_luma(pix.total_radiance));
            sum_direct_rgb[0] += static_cast<double>(pix.direct_radiance.x);
            sum_direct_rgb[1] += static_cast<double>(pix.direct_radiance.y);
            sum_direct_rgb[2] += static_cast<double>(pix.direct_radiance.z);
            sum_bounce_rgb[0] += static_cast<double>(pix.indirect_radiance.x);
            sum_bounce_rgb[1] += static_cast<double>(pix.indirect_radiance.y);
            sum_bounce_rgb[2] += static_cast<double>(pix.indirect_radiance.z);
        }
    }

    if (out_telemetry) {
        const double inv_px = 1.0 / static_cast<double>(pixel_count);
        out_telemetry->primary_rays = primary_rays;
        out_telemetry->visibility_rays = visibility_rays;
        out_telemetry->continuation_rays = continuation_rays;
        out_telemetry->total_rays = primary_rays + visibility_rays + continuation_rays;
        out_telemetry->pixels_shaded = pixel_count;
        out_telemetry->cutout_alpha_rejects = cutout_alpha_rejects;
        out_telemetry->nee_samples_traced = nee_samples_traced;
        out_telemetry->direct_contribution_lum = sum_direct_lum * inv_px;
        out_telemetry->bounce_contribution_lum = sum_bounce_lum * inv_px;
        out_telemetry->total_contribution_lum  = sum_total_lum * inv_px;
        for (int c = 0; c < 3; ++c) {
            out_telemetry->direct_rgb_mean[c] = sum_direct_rgb[c] * inv_px;
            out_telemetry->bounce_rgb_mean[c] = sum_bounce_rgb[c] * inv_px;
        }
        out_telemetry->active_spp = spp;
        out_telemetry->convergence_delta = 0.0;
        out_telemetry->mean_pixel_variance = sum_pixel_var * inv_px;
        out_telemetry->active_mode = cfg->mode;
        out_telemetry->active_denoiser = policy.effective_denoiser;
        out_telemetry->suppressed_transport_mask = policy.suppressed_mask;
        out_telemetry->effective_max_bounces = max_bounces;
        out_telemetry->excluded_shadow_triangles = excluded_shadow_triangles;
        out_telemetry->suppress_blob_static_shadows = policy.suppress_blob_static_shadows;
    }

    return true;
}

/* ---- Progressive Frozen Reference Controller ---- */

bool tk_pt_progressive_init(TkPtProgressiveRef *ref,
                            uint32_t width,
                            uint32_t height,
                            uint32_t max_bounces,
                            double target_convergence_tol) {
    if (!ref || width == 0u || height == 0u) return false;
    std::memset(ref, 0, sizeof(*ref));
    const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);
    ref->pixels = static_cast<TkPtProgressiveAccumPixel *>(
        std::calloc(count, sizeof(TkPtProgressiveAccumPixel)));
    if (!ref->pixels) return false;
    ref->width = width;
    ref->height = height;
    ref->accum_spp = 0u;
    ref->next_checkpoint_spp = TK_PT_PROGRESSIVE_BASE_SPP;
    ref->last_checkpoint_spp = 0u;
    ref->max_bounces = std::min(std::max(max_bounces, 1u), TK_PT_MAX_BOUNCES);
    ref->convergence_delta = 1.0;
    ref->mean_pixel_variance = 0.0;
    ref->target_convergence_tol = (target_convergence_tol > 0.0) ? target_convergence_tol : 0.005;
    ref->converged = false;
    ref->signature_valid = false;
    return true;
}

void tk_pt_progressive_destroy(TkPtProgressiveRef *ref) {
    if (!ref) return;
    std::free(ref->pixels);
    std::memset(ref, 0, sizeof(*ref));
}

uint32_t tk_pt_progressive_check_reset(TkPtProgressiveRef *ref,
                                       const TkPtSceneSignature *sig) {
    if (!ref || !sig) return TK_PT_RESET_NONE;
    if (!ref->signature_valid) {
        ref->frozen_signature = *sig;
        ref->signature_valid = true;
        return TK_PT_RESET_NONE;
    }

    uint32_t reason = TK_PT_RESET_NONE;
    if (sig->snapshot_epoch != ref->frozen_signature.snapshot_epoch) reason |= TK_PT_RESET_SNAPSHOT;
    if (sig->pose_hash      != ref->frozen_signature.pose_hash)      reason |= TK_PT_RESET_POSE;
    if (sig->lighting_hash  != ref->frozen_signature.lighting_hash)  reason |= TK_PT_RESET_LIGHTING;
    if (sig->particle_hash  != ref->frozen_signature.particle_hash)  reason |= TK_PT_RESET_PARTICLES;
    if (sig->material_hash  != ref->frozen_signature.material_hash)  reason |= TK_PT_RESET_MATERIALS;
    if (sig->camera_hash    != ref->frozen_signature.camera_hash)    reason |= TK_PT_RESET_CAMERA;
    if (std::fabs(sig->exposure_ev - ref->frozen_signature.exposure_ev) > 1e-6f) {
        reason |= TK_PT_RESET_EXPOSURE;
    }

    if (reason != TK_PT_RESET_NONE) {
        const size_t count = static_cast<size_t>(ref->width) * static_cast<size_t>(ref->height);
        if (ref->pixels) {
            std::memset(ref->pixels, 0, count * sizeof(TkPtProgressiveAccumPixel));
        }
        ref->accum_spp = 0u;
        ref->next_checkpoint_spp = TK_PT_PROGRESSIVE_BASE_SPP;
        ref->last_checkpoint_spp = 0u;
        ref->convergence_delta = 1.0;
        ref->mean_pixel_variance = 0.0;
        ref->converged = false;
        ref->frozen_signature = *sig;
        ++ref->reset_count;
        ref->last_reset_reason = reason;
    }
    return reason;
}

bool tk_pt_progressive_accumulate_batch(TkPtProgressiveRef *ref,
                                        const TkPtScene *scene,
                                        const TkPtCamera *camera,
                                        const TkPtSceneSignature *sig,
                                        uint32_t batch_spp,
                                        TkPtPixelOutput *out_resolved_pixels,
                                        TkPtTelemetry *out_telemetry) {
    if (!ref || !ref->pixels || !scene || !camera || !sig || batch_spp == 0u) {
        return false;
    }

    tk_pt_progressive_check_reset(ref, sig);

    const size_t count = static_cast<size_t>(ref->width) * static_cast<size_t>(ref->height);
    std::vector<TkPtPixelOutput> batch_buf(count);

    TkPtConfig cfg{};
    tk_pt_config_default(&cfg, TK_PT_MODE_PROGRESSIVE_REF);
    cfg.spp = batch_spp;
    cfg.sample_offset = ref->accum_spp;
    cfg.max_bounces = ref->max_bounces;
    cfg.radiance_clamp = 0.0f; /* Zero aggressive clamps */
    cfg.denoiser = TK_PT_DENOISER_NONE;

    TkPtTelemetry batch_tel{};
    if (!tk_pt_render_frame(scene, camera, &cfg, ref->width, ref->height,
                            nullptr, batch_buf.data(), &batch_tel)) {
        return false;
    }

    const uint32_t prev_spp = ref->accum_spp;
    const uint32_t new_spp = prev_spp + batch_spp;
    ref->accum_spp = new_spp;

    /* Accumulate linear HDR sums and batch-mean squared luminance for estimator variance. */
    const double inv_new_spp = 1.0 / static_cast<double>(new_spp);
    const double batch_w = static_cast<double>(batch_spp);
    double sum_var = 0.0;

    for (size_t i = 0u; i < count; ++i) {
        TkPtProgressiveAccumPixel &acc = ref->pixels[i];
        const TkPtPixelOutput &bp = batch_buf[i];
        acc.sum_rgb[0] += static_cast<double>(bp.total_radiance.x) * batch_w;
        acc.sum_rgb[1] += static_cast<double>(bp.total_radiance.y) * batch_w;
        acc.sum_rgb[2] += static_cast<double>(bp.total_radiance.z) * batch_w;
        const double b_lum = static_cast<double>(v3_luma(bp.total_radiance));
        /* Track per-sample luminance variance estimate across batches. */
        acc.sum_sq_lum += (b_lum * b_lum + batch_tel.mean_pixel_variance * batch_w) * batch_w;

        const double mean_r = acc.sum_rgb[0] * inv_new_spp;
        const double mean_g = acc.sum_rgb[1] * inv_new_spp;
        const double mean_b = acc.sum_rgb[2] * inv_new_spp;
        const double mean_l = 0.2126 * mean_r + 0.7152 * mean_g + 0.0722 * mean_b;
        const double single_sample_var = std::max(0.0, acc.sum_sq_lum * inv_new_spp - mean_l * mean_l);
        /* Estimator variance of the running mean scales as sigma^2 / N. */
        sum_var += single_sample_var * inv_new_spp;

        if (out_resolved_pixels) {
            out_resolved_pixels[i] = bp;
            out_resolved_pixels[i].total_radiance = v3(static_cast<float>(mean_r),
                                                       static_cast<float>(mean_g),
                                                       static_cast<float>(mean_b));
        }
    }

    ref->mean_pixel_variance = sum_var / static_cast<double>(count);

    /* Doubling checkpoint convergence check (256 -> 512 -> 1024 -> ...). */
    while (ref->accum_spp >= ref->next_checkpoint_spp) {
        if (ref->last_checkpoint_spp > 0u) {
            double num = 0.0;
            double den = 0.0;
            for (size_t i = 0u; i < count; ++i) {
                const TkPtProgressiveAccumPixel &acc = ref->pixels[i];
                const double cur_l = 0.2126 * (acc.sum_rgb[0] * inv_new_spp) +
                                     0.7152 * (acc.sum_rgb[1] * inv_new_spp) +
                                     0.0722 * (acc.sum_rgb[2] * inv_new_spp);
                const double prv_l = 0.2126 * acc.prev_checkpoint_rgb[0] +
                                     0.7152 * acc.prev_checkpoint_rgb[1] +
                                     0.0722 * acc.prev_checkpoint_rgb[2];
                num += std::fabs(cur_l - prv_l);
                den += std::max(cur_l, 1e-4);
            }
            ref->convergence_delta = (den > 0.0) ? (num / den) : 0.0;
            ref->converged = (ref->convergence_delta <= ref->target_convergence_tol);
        }
        for (size_t i = 0u; i < count; ++i) {
            TkPtProgressiveAccumPixel &acc = ref->pixels[i];
            acc.prev_checkpoint_rgb[0] = acc.sum_rgb[0] * inv_new_spp;
            acc.prev_checkpoint_rgb[1] = acc.sum_rgb[1] * inv_new_spp;
            acc.prev_checkpoint_rgb[2] = acc.sum_rgb[2] * inv_new_spp;
        }
        ref->last_checkpoint_spp = ref->next_checkpoint_spp;
        ref->next_checkpoint_spp *= 2u;
    }

    if (out_telemetry) {
        *out_telemetry = batch_tel;
        out_telemetry->active_spp = ref->accum_spp;
        out_telemetry->convergence_delta = ref->convergence_delta;
        out_telemetry->mean_pixel_variance = ref->mean_pixel_variance;
        out_telemetry->active_mode = TK_PT_MODE_PROGRESSIVE_REF;
        out_telemetry->active_denoiser = TK_PT_DENOISER_NONE;
    }

    return true;
}

/* ---- Portable SVGF / A-trous Denoiser & NRD / DLSS-RR Guide Packing ---- */

void tk_svgf_config_default(TkSvgfConfig *cfg) {
    if (!cfg) return;
    std::memset(cfg, 0, sizeof(*cfg));
    cfg->depth_rel_thresh          = 0.05f;
    cfg->normal_cos_thresh         = 0.90f;
    cfg->roughness_thresh          = 0.15f;
    cfg->blood_mask_thresh         = 0.05f;
    cfg->newly_lit_dark_eps        = 0.01f;
    cfg->newly_lit_bright_thresh   = 0.15f;
    cfg->newly_lit_ratio_thresh    = 6.0f;
    cfg->temporal_alpha_min        = 0.05f;
    cfg->moments_alpha_min         = 0.20f;
    cfg->neighborhood_clamp_sigma  = 1.75f;
    cfg->max_history_len           = TK_PT_DEFAULT_MAX_HISTORY;
    cfg->moving_shadow_max_history = TK_PT_DEFAULT_MOVING_SHADOW_HIST;
    cfg->atrous_iterations         = 3u;
    cfg->phi_depth                 = 1.0f;
    cfg->phi_normal                = 128.0f;
    cfg->phi_luminance             = 4.0f;
    cfg->raw_debug_view            = false;
}

bool tk_svgf_init(TkSvgfState *state, uint32_t width, uint32_t height) {
    if (!state || width == 0u || height == 0u) return false;
    std::memset(state, 0, sizeof(*state));
    const size_t n = static_cast<size_t>(width) * static_cast<size_t>(height);
    state->prev_pixels  = static_cast<TkSvgfHistoryPixel *>(std::calloc(n, sizeof(TkSvgfHistoryPixel)));
    state->curr_pixels  = static_cast<TkSvgfHistoryPixel *>(std::calloc(n, sizeof(TkSvgfHistoryPixel)));
    state->scratch_a    = static_cast<TkPtVec3 *>(std::calloc(n, sizeof(TkPtVec3)));
    state->scratch_b    = static_cast<TkPtVec3 *>(std::calloc(n, sizeof(TkPtVec3)));
    state->variance_buf = static_cast<float *>(std::calloc(n, sizeof(float)));
    if (!state->prev_pixels || !state->curr_pixels ||
        !state->scratch_a || !state->scratch_b || !state->variance_buf) {
        tk_svgf_destroy(state);
        return false;
    }
    state->width = width;
    state->height = height;
    return true;
}

void tk_svgf_destroy(TkSvgfState *state) {
    if (!state) return;
    std::free(state->prev_pixels);
    std::free(state->curr_pixels);
    std::free(state->scratch_a);
    std::free(state->scratch_b);
    std::free(state->variance_buf);
    std::memset(state, 0, sizeof(*state));
}

bool tk_svgf_denoise_frame(TkSvgfState *state,
                           const TkSvgfConfig *cfg,
                           const TkSvgfFrameControl *ctrl,
                           const TkSvgfInputPixel *inputs,
                           TkPtVec3 *out_filtered_rgb) {
    if (!state || !state->prev_pixels || !state->curr_pixels ||
        !cfg || !ctrl || !inputs || !out_filtered_rgb) {
        return false;
    }
    const uint32_t w = state->width;
    const uint32_t h = state->height;
    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);

    /* Held-frame zero-boil invariant (remaster.md M8):
     * Advance real-time history ONLY for distinct samples! */
    if (!ctrl->is_distinct_sample && !ctrl->global_reset && state->has_prev_frame) {
        ++state->held_frames_skipped;
        for (size_t i = 0u; i < n; ++i) {
            out_filtered_rgb[i] = state->prev_pixels[i].filtered_out;
        }
        return true;
    }

    if (ctrl->global_reset) {
        ++state->global_reset_count;
    }
    ++state->distinct_frames_accumulated;
    state->last_pose_hash = ctrl->frame_pose_hash;

    /* Stage 1: Strict reprojection + rejection gates + conservative neighborhood clamp. */
    for (uint32_t y = 0u; y < h; ++y) {
        for (uint32_t x = 0u; x < w; ++x) {
            const uint32_t idx = y * w + x;
            const TkSvgfInputPixel &in = inputs[idx];
            TkSvgfHistoryPixel &cur = state->curr_pixels[idx];
            std::memset(&cur, 0, sizeof(cur));

            /* Strict HUD/UI exemption: never filter HUD text/meters through SVGF. */
            if ((in.flags & TK_SVGF_PIX_HUD_UI) != 0u) {
                cur.valid = 0u;
                cur.history_len = 0u;
                const TkPtVec3 raw = v3_add(v3_mul(in.demod_diffuse, in.albedo_diffuse),
                                            v3_mul(in.demod_specular, in.albedo_specular));
                cur.filtered_out = raw;
                state->scratch_a[idx] = in.demod_diffuse;
                state->variance_buf[idx] = 0.0f;
                continue;
            }

            uint32_t reject = TK_SVGF_REJECT_NONE;
            if (ctrl->global_reset || !state->has_prev_frame) {
                reject |= TK_SVGF_REJECT_CUT_OR_RESET;
            }
            if ((in.flags & TK_SVGF_PIX_DISOCCLUDED) != 0u) {
                reject |= TK_SVGF_REJECT_DISOCCLUSION;
            }
            if ((in.flags & TK_SVGF_PIX_BLOCKER_MOTION) != 0u) {
                reject |= TK_SVGF_REJECT_MOVING_BLOCKER;
            }

            const int32_t px = static_cast<int32_t>(std::lround(static_cast<double>(x) + static_cast<double>(in.motion_px[0])));
            const int32_t py = static_cast<int32_t>(std::lround(static_cast<double>(y) + static_cast<double>(in.motion_px[1])));
            const TkSvgfHistoryPixel *prev_ptr = nullptr;
            if (px < 0 || py < 0 || px >= static_cast<int32_t>(w) || py >= static_cast<int32_t>(h)) {
                reject |= TK_SVGF_REJECT_OUT_OF_BOUNDS;
            } else {
                const TkSvgfHistoryPixel &cand = state->prev_pixels[static_cast<uint32_t>(py) * w + static_cast<uint32_t>(px)];
                if (!cand.valid) {
                    reject |= TK_SVGF_REJECT_OUT_OF_BOUNDS;
                } else {
                    prev_ptr = &cand;
                }
            }

            const float lum_cur = v3_luma(in.demod_diffuse);

            if (prev_ptr != nullptr && (reject & TK_SVGF_REJECT_CUT_OR_RESET) == 0u) {
                const TkSvgfHistoryPixel &prev = *prev_ptr;
                const float z_rel = std::fabs(in.linear_depth - prev.linear_depth) /
                                    std::max(std::fabs(in.linear_depth), 1e-4f);
                if (z_rel > cfg->depth_rel_thresh) {
                    reject |= TK_SVGF_REJECT_DEPTH;
                }
                if (v3_dot(v3_norm(in.normal), v3_norm(prev.normal)) < cfg->normal_cos_thresh) {
                    reject |= TK_SVGF_REJECT_NORMAL;
                }
                if (std::fabs(in.roughness - prev.roughness) > cfg->roughness_thresh) {
                    reject |= TK_SVGF_REJECT_ROUGHNESS;
                }
                if (in.instance_id != prev.instance_id ||
                    in.face_id     != prev.face_id ||
                    in.material_id != prev.material_id) {
                    reject |= TK_SVGF_REJECT_IDENTITY;
                }
                if (in.visibility_bits != prev.visibility_bits) {
                    reject |= TK_SVGF_REJECT_VISIBILITY;
                }
                if (std::fabs(in.blood_coverage - prev.blood_coverage) > cfg->blood_mask_thresh) {
                    reject |= TK_SVGF_REJECT_BLOOD_MASK;
                }
                const float lum_prev = v3_luma(prev.diff_accum);
                const bool newly_lit =
                    (lum_prev < cfg->newly_lit_dark_eps && lum_cur > cfg->newly_lit_bright_thresh) ||
                    (lum_prev >= cfg->newly_lit_dark_eps &&
                     lum_cur > lum_prev * cfg->newly_lit_ratio_thresh &&
                     (lum_cur - lum_prev) > cfg->newly_lit_bright_thresh);
                if (newly_lit) {
                    reject |= TK_SVGF_REJECT_NEWLY_LIT;
                }
                const bool stationary_surface = (std::fabs(in.motion_px[0]) <= 0.5f &&
                                                 std::fabs(in.motion_px[1]) <= 0.5f);
                const float vis_delta = std::fabs(in.curr_visibility_mean - in.prev_visibility_mean);
                if (stationary_surface && vis_delta > 0.35f) {
                    reject |= TK_SVGF_REJECT_MOVING_BLOCKER;
                }
            }

            cur.last_reject_mask = reject;
            cur.normal           = v3_norm(in.normal);
            cur.linear_depth     = in.linear_depth;
            cur.roughness        = in.roughness;
            cur.blood_coverage   = in.blood_coverage;
            cur.instance_id      = in.instance_id;
            cur.face_id          = in.face_id;
            cur.material_id      = in.material_id;
            cur.visibility_bits  = in.visibility_bits;
            cur.valid            = 1u;

            if (reject != TK_SVGF_REJECT_NONE || prev_ptr == nullptr) {
                cur.history_len = 1u;
                cur.diff_accum  = in.demod_diffuse;
                cur.spec_accum  = in.demod_specular;
                cur.moments[0]  = lum_cur;
                cur.moments[1]  = lum_cur * lum_cur;
            } else {
                const TkSvgfHistoryPixel &prev = *prev_ptr;

                /* Conservative 3x3 neighborhood variance clip on matching-instance pixels. */
                TkPtVec3 d_m1 = v3(0.0f, 0.0f, 0.0f);
                TkPtVec3 d_m2 = v3(0.0f, 0.0f, 0.0f);
                TkPtVec3 s_m1 = v3(0.0f, 0.0f, 0.0f);
                TkPtVec3 s_m2 = v3(0.0f, 0.0f, 0.0f);
                float nb_cnt = 0.0f;
                for (int dy = -1; dy <= 1; ++dy) {
                    const int ny = static_cast<int>(y) + dy;
                    if (ny < 0 || ny >= static_cast<int>(h)) continue;
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = static_cast<int>(x) + dx;
                        if (nx < 0 || nx >= static_cast<int>(w)) continue;
                        const TkSvgfInputPixel &nb = inputs[static_cast<uint32_t>(ny) * w + static_cast<uint32_t>(nx)];
                        if ((nb.flags & TK_SVGF_PIX_HUD_UI) != 0u) continue;
                        if (nb.instance_id != in.instance_id) continue;
                        d_m1 = v3_add(d_m1, nb.demod_diffuse);
                        d_m2 = v3_add(d_m2, v3_mul(nb.demod_diffuse, nb.demod_diffuse));
                        s_m1 = v3_add(s_m1, nb.demod_specular);
                        s_m2 = v3_add(s_m2, v3_mul(nb.demod_specular, nb.demod_specular));
                        nb_cnt += 1.0f;
                    }
                }
                TkPtVec3 hist_diff = prev.diff_accum;
                TkPtVec3 hist_spec = prev.spec_accum;
                if (nb_cnt >= 2.0f && cfg->neighborhood_clamp_sigma > 0.0f) {
                    const float inv_n = 1.0f / nb_cnt;
                    const TkPtVec3 d_mu = v3_scale(d_m1, inv_n);
                    const TkPtVec3 d_sig = v3(
                        std::sqrt(std::max(0.0f, d_m2.x * inv_n - d_mu.x * d_mu.x)) + 1e-4f,
                        std::sqrt(std::max(0.0f, d_m2.y * inv_n - d_mu.y * d_mu.y)) + 1e-4f,
                        std::sqrt(std::max(0.0f, d_m2.z * inv_n - d_mu.z * d_mu.z)) + 1e-4f);
                    const TkPtVec3 s_mu = v3_scale(s_m1, inv_n);
                    const TkPtVec3 s_sig = v3(
                        std::sqrt(std::max(0.0f, s_m2.x * inv_n - s_mu.x * s_mu.x)) + 1e-4f,
                        std::sqrt(std::max(0.0f, s_m2.y * inv_n - s_mu.y * s_mu.y)) + 1e-4f,
                        std::sqrt(std::max(0.0f, s_m2.z * inv_n - s_mu.z * s_mu.z)) + 1e-4f);
                    const float k = cfg->neighborhood_clamp_sigma;
                    hist_diff = v3_clamp(hist_diff,
                                         v3_sub(d_mu, v3_scale(d_sig, k)),
                                         v3_add(d_mu, v3_scale(d_sig, k)));
                    hist_spec = v3_clamp(hist_spec,
                                         v3_sub(s_mu, v3_scale(s_sig, k)),
                                         v3_add(s_mu, v3_scale(s_sig, k)));
                }

                uint32_t max_hist = std::max(1u, cfg->max_history_len);
                const uint32_t short_flags = TK_SVGF_PIX_MOVING_SHADOW |
                                             TK_SVGF_PIX_COMBAT_FLASH |
                                             TK_SVGF_PIX_CONTACT_EDGE;
                if ((in.flags & short_flags) != 0u) {
                    max_hist = std::min(max_hist, std::max(1u, cfg->moving_shadow_max_history));
                }

                cur.history_len = std::min(prev.history_len + 1u, max_hist);
                const float alpha   = std::max(cfg->temporal_alpha_min, 1.0f / static_cast<float>(cur.history_len));
                const float alpha_m = std::max(cfg->moments_alpha_min,  1.0f / static_cast<float>(cur.history_len));
                cur.diff_accum  = v3_lerp(hist_diff, in.demod_diffuse, alpha);
                cur.spec_accum  = v3_lerp(hist_spec, in.demod_specular, alpha);
                cur.moments[0]  = lerpf(prev.moments[0], lum_cur, alpha_m);
                cur.moments[1]  = lerpf(prev.moments[1], lum_cur * lum_cur, alpha_m);
            }

            state->scratch_a[idx] = cur.diff_accum;
            state->variance_buf[idx] = std::max(0.0f, cur.moments[1] - cur.moments[0] * cur.moments[0]);
        }
    }

    /* Stage 2: Variance-guided A-trous wavelet spatial filter (B3-spline 5x5). */
    const uint32_t iters = cfg->raw_debug_view
                               ? 0u
                               : std::min(cfg->atrous_iterations, TK_PT_MAX_ATROUS_ITERATIONS);
    constexpr float kKernel[5] = {1.0f / 16.0f, 1.0f / 4.0f, 3.0f / 8.0f, 1.0f / 4.0f, 1.0f / 16.0f};

    TkPtVec3 *src_buf = state->scratch_a;
    TkPtVec3 *dst_buf = state->scratch_b;

    for (uint32_t iter = 0u; iter < iters; ++iter) {
        const int step = 1 << iter;
        for (uint32_t y = 0u; y < h; ++y) {
            for (uint32_t x = 0u; x < w; ++x) {
                const uint32_t idx = y * w + x;
                const TkSvgfInputPixel &in_p = inputs[idx];
                if ((in_p.flags & TK_SVGF_PIX_HUD_UI) != 0u) {
                    dst_buf[idx] = src_buf[idx];
                    continue;
                }
                const TkSvgfHistoryPixel &p = state->curr_pixels[idx];
                const TkPtVec3 col_p = src_buf[idx];
                const float lum_p = v3_luma(col_p);
                const float std_p = std::sqrt(std::max(0.0f, state->variance_buf[idx]));

                TkPtVec3 sum_c = v3(0.0f, 0.0f, 0.0f);
                float sum_w = 0.0f;

                for (int ky = -2; ky <= 2; ++ky) {
                    const int ny = static_cast<int>(y) + ky * step;
                    if (ny < 0 || ny >= static_cast<int>(h)) continue;
                    for (int kx = -2; kx <= 2; ++kx) {
                        const int nx = static_cast<int>(x) + kx * step;
                        if (nx < 0 || nx >= static_cast<int>(w)) continue;
                        const uint32_t nidx = static_cast<uint32_t>(ny) * w + static_cast<uint32_t>(nx);
                        const TkSvgfInputPixel &in_q = inputs[nidx];
                        if ((in_q.flags & TK_SVGF_PIX_HUD_UI) != 0u) continue;

                        const TkSvgfHistoryPixel &q = state->curr_pixels[nidx];
                        if (q.instance_id != p.instance_id) continue;
                        if (std::fabs(q.blood_coverage - p.blood_coverage) > cfg->blood_mask_thresh) continue;

                        const float kw = kKernel[kx + 2] * kKernel[ky + 2];
                        const float dz = std::fabs(p.linear_depth - q.linear_depth) /
                                         std::max(std::fabs(p.linear_depth) * cfg->phi_depth, 1e-4f);
                        const float wz = std::exp(-dz * 16.0f);
                        const float ndot = std::max(0.0f, v3_dot(p.normal, q.normal));
                        const float wn = std::pow(ndot, cfg->phi_normal);
                        const float lum_q = v3_luma(src_buf[nidx]);
                        const float wl = std::exp(-std::fabs(lum_p - lum_q) /
                                                  (cfg->phi_luminance * std_p + 1e-4f));
                        const float w_tot = kw * wz * wn * wl;
                        sum_c = v3_add(sum_c, v3_scale(src_buf[nidx], w_tot));
                        sum_w += w_tot;
                    }
                }
                dst_buf[idx] = (sum_w > 1e-8f) ? v3_scale(sum_c, 1.0f / sum_w) : col_p;
            }
        }
        std::swap(src_buf, dst_buf);
    }

    /* Stage 3: Remodulate albedo + specular recombine (or raw debug view). */
    for (size_t i = 0u; i < n; ++i) {
        const TkSvgfInputPixel &in = inputs[i];
        TkSvgfHistoryPixel &cur = state->curr_pixels[i];
        TkPtVec3 final_rgb{};
        if ((in.flags & TK_SVGF_PIX_HUD_UI) != 0u || cfg->raw_debug_view) {
            final_rgb = v3_add(v3_mul(in.demod_diffuse, in.albedo_diffuse),
                               v3_mul(in.demod_specular, in.albedo_specular));
        } else {
            final_rgb = v3_add(v3_mul(src_buf[i], in.albedo_diffuse),
                               v3_mul(cur.spec_accum, in.albedo_specular));
        }
        cur.filtered_out = final_rgb;
        out_filtered_rgb[i] = final_rgb;
    }

    std::swap(state->prev_pixels, state->curr_pixels);
    state->has_prev_frame = true;
    return true;
}

void tk_pt_pack_nrd_guides(const TkSvgfInputPixel *inputs,
                           uint32_t count,
                           TkPtDenoiserBackend backend,
                           TkPtNrdGuidePixel *out_guides) {
    if (!inputs || !out_guides) return;
    for (uint32_t i = 0u; i < count; ++i) {
        const TkSvgfInputPixel &in = inputs[i];
        TkPtNrdGuidePixel &g = out_guides[i];
        std::memset(&g, 0, sizeof(g));
        if ((in.flags & TK_SVGF_PIX_HUD_UI) != 0u) {
            g.ui_exempt = 1u;
            continue;
        }
        const TkPtVec3 n = v3_norm(in.normal);
        const float norm_diff_hit = clampf(in.diffuse_hit_dist / std::max(in.linear_depth + 1.0f, 1.0f), 0.0f, 1.0f);
        const float norm_spec_hit = clampf(in.specular_hit_dist / std::max(in.linear_depth + 1.0f, 1.0f), 0.0f, 1.0f);
        g.diff_radiance_hitdist[0] = in.demod_diffuse.x;
        g.diff_radiance_hitdist[1] = in.demod_diffuse.y;
        g.diff_radiance_hitdist[2] = in.demod_diffuse.z;
        g.diff_radiance_hitdist[3] = norm_diff_hit;

        g.spec_radiance_hitdist[0] = in.demod_specular.x;
        g.spec_radiance_hitdist[1] = in.demod_specular.y;
        g.spec_radiance_hitdist[2] = in.demod_specular.z;
        g.spec_radiance_hitdist[3] = norm_spec_hit;

        g.normal_roughness[0] = n.x;
        g.normal_roughness[1] = n.y;
        g.normal_roughness[2] = n.z;
        g.normal_roughness[3] = clampf(in.roughness, 0.02f, 1.0f);

        g.linear_view_z = in.linear_depth;
        g.motion_vec[0] = in.motion_px[0];
        g.motion_vec[1] = in.motion_px[1];
        g.motion_vec[2] = 0.0f;
        const bool moving_blocker =
            ((in.flags & TK_SVGF_PIX_BLOCKER_MOTION) != 0u) ||
            (std::fabs(in.curr_visibility_mean - in.prev_visibility_mean) > 0.35f);
        const float blocker_dist = (in.shadow_blocker_dist > 0.0f) ? in.shadow_blocker_dist : in.diffuse_hit_dist;
        if (backend == TK_PT_DENOISER_NRD_SIGMA) {
            /* Populate penumbra from blocker hit distance; shorten confidence on moving blockers. */
            g.sigma_penumbra = moving_blocker ? (blocker_dist * 0.25f) : blocker_dist;
        } else {
            g.sigma_penumbra = 0.0f;
        }
        g.disocclusion_threshold_mix =
            (((in.flags & (TK_SVGF_PIX_MOVING_SHADOW | TK_SVGF_PIX_BLOCKER_MOTION)) != 0u) || moving_blocker)
                ? 1.0f
                : 0.0f;
        g.ui_exempt = 0u;
    }
}

void tk_pt_pack_dlss_rr_guides(const TkSvgfInputPixel *inputs,
                               uint32_t count,
                               float jitter_x,
                               float jitter_y,
                               float exposure,
                               bool global_reset,
                               TkPtDlssRrGuidePixel *out_guides) {
    if (!inputs || !out_guides) return;
    for (uint32_t i = 0u; i < count; ++i) {
        const TkSvgfInputPixel &in = inputs[i];
        TkPtDlssRrGuidePixel &g = out_guides[i];
        std::memset(&g, 0, sizeof(g));
        if ((in.flags & TK_SVGF_PIX_HUD_UI) != 0u) {
            g.ui_exempt = 1u;
            continue;
        }
        const TkPtVec3 n = v3_norm(in.normal);
        g.diffuse_albedo[0] = in.albedo_diffuse.x;
        g.diffuse_albedo[1] = in.albedo_diffuse.y;
        g.diffuse_albedo[2] = in.albedo_diffuse.z;

        g.specular_albedo[0] = in.albedo_specular.x;
        g.specular_albedo[1] = in.albedo_specular.y;
        g.specular_albedo[2] = in.albedo_specular.z;

        g.normal_roughness[0] = n.x;
        g.normal_roughness[1] = n.y;
        g.normal_roughness[2] = n.z;
        g.normal_roughness[3] = clampf(in.roughness, 0.02f, 1.0f);

        g.linear_depth = in.linear_depth;
        g.motion_vec[0] = in.motion_px[0];
        g.motion_vec[1] = in.motion_px[1];
        g.jitter_offset[0] = jitter_x;
        g.jitter_offset[1] = jitter_y;
        g.exposure = (exposure > 0.0f) ? exposure : 1.0f;
        g.specular_hit_dist = in.specular_hit_dist;
        g.reset_flag = global_reset ? 1u : 0u;
        g.ui_exempt = 0u;
    }
}

bool tk_pt_verify_ui_exemption(const TkSvgfInputPixel *inputs,
                               const TkPtNrdGuidePixel *nrd_guides,
                               const TkPtDlssRrGuidePixel *rr_guides,
                               uint32_t count) {
    if (!inputs) return false;
    for (uint32_t i = 0u; i < count; ++i) {
        const bool is_ui = (inputs[i].flags & TK_SVGF_PIX_HUD_UI) != 0u;
        if (nrd_guides) {
            if (is_ui) {
                if (nrd_guides[i].ui_exempt != 1u ||
                    nrd_guides[i].diff_radiance_hitdist[0] != 0.0f ||
                    nrd_guides[i].diff_radiance_hitdist[1] != 0.0f ||
                    nrd_guides[i].diff_radiance_hitdist[2] != 0.0f ||
                    nrd_guides[i].spec_radiance_hitdist[0] != 0.0f) {
                    return false;
                }
            } else if (nrd_guides[i].ui_exempt != 0u) {
                return false;
            }
        }
        if (rr_guides) {
            if (is_ui) {
                if (rr_guides[i].ui_exempt != 1u ||
                    rr_guides[i].diffuse_albedo[0] != 0.0f ||
                    rr_guides[i].diffuse_albedo[1] != 0.0f ||
                    rr_guides[i].diffuse_albedo[2] != 0.0f ||
                    rr_guides[i].specular_albedo[0] != 0.0f) {
                    return false;
                }
            } else if (rr_guides[i].ui_exempt != 0u) {
                return false;
            }
        }
    }
    return true;
}

/* ---- HDR10 / scRGB Negotiation, Calibrated SDR Grading & Photo Mode Wipe ---- */

void tk_hdr_negotiate_output(const TkHdrDisplayCaps *caps,
                             const TkHdrRequest *req,
                             TkHdrNegotiatedOutput *out) {
    if (!out) return;
    std::memset(out, 0, sizeof(*out));
    out->format = TK_OUTPUT_SDR_SRGB;
    out->black_level_nits = 0.0f;
    out->paper_white_nits = TK_PT_PEAK_NITS_SDR_DEFAULT;
    out->peak_nits = TK_PT_PEAK_NITS_SDR_DEFAULT;
    out->ui_nits = TK_PT_PEAK_NITS_SDR_DEFAULT;

    if (!req || !req->hdr_requested) {
        out->fallback_reason = TK_HDR_FALLBACK_USER_DISABLED;
        return;
    }
    if (!caps || !caps->display_hdr_capable) {
        out->fallback_reason = TK_HDR_FALLBACK_DISPLAY_UNSUPPORTED;
        return;
    }

    TkHdrOutputFormat chosen = TK_OUTPUT_SDR_SRGB;
    if (req->preferred_hdr_format == TK_OUTPUT_HDR10_PQ && caps->surface_supports_hdr10_pq) {
        chosen = TK_OUTPUT_HDR10_PQ;
    } else if (req->preferred_hdr_format == TK_OUTPUT_SCRGB_LINEAR && caps->surface_supports_scrgb) {
        chosen = TK_OUTPUT_SCRGB_LINEAR;
    } else if (caps->surface_supports_hdr10_pq) {
        chosen = TK_OUTPUT_HDR10_PQ;
    } else if (caps->surface_supports_scrgb) {
        chosen = TK_OUTPUT_SCRGB_LINEAR;
    } else {
        out->fallback_reason = TK_HDR_FALLBACK_SURFACE_UNSUPPORTED;
        return;
    }

    const float disp_max = std::max(caps->display_max_nits, 250.0f);
    const float peak = clampf((req->peak_nits > 0.0f) ? req->peak_nits : disp_max, 250.0f, disp_max);
    const float pw = clampf((req->paper_white_nits > 0.0f) ? req->paper_white_nits : TK_PT_PAPER_WHITE_NITS_DEFAULT,
                            80.0f, std::min(500.0f, peak * 0.75f));
    const float ui = clampf((req->ui_nits > 0.0f) ? req->ui_nits : pw, 80.0f, std::min(500.0f, peak));
    const float blk = clampf(req->black_level_nits, 0.0f, 0.5f);

    out->format = chosen;
    out->fallback_reason = TK_HDR_FALLBACK_NONE;
    out->black_level_nits = blk;
    out->paper_white_nits = pw;
    out->peak_nits = peak;
    out->ui_nits = ui;
}

void tk_hdr_arena_preset(TkArenaGradeId arena_id, TkArenaGradePreset *out) {
    if (!out) return;
    std::memset(out, 0, sizeof(*out));
    out->arena_id = arena_id;
    out->exposure_ev = 0.0f;
    out->bloom_threshold = 1.60f;
    out->bloom_strength = 0.08f;
    out->shadow_toe = 0.008f;
    out->contrast = 1.04f;
    out->saturation = 1.00f;
    out->tint[0] = 1.0f;
    out->tint[1] = 1.0f;
    out->tint[2] = 1.0f;

    switch (arena_id) {
    case TK_ARENA_GRADE_SEWER_OF_STYX:
        /* Near-black drain, sickly green spill, warm dirty tiles, restrained wet glints. */
        out->exposure_ev = -0.15f;
        out->bloom_threshold = 1.80f;
        out->bloom_strength = 0.06f;
        out->shadow_toe = 0.006f;
        out->contrast = 1.06f;
        out->saturation = 0.98f;
        out->tint[0] = 0.98f; out->tint[1] = 1.02f; out->tint[2] = 0.95f;
        break;
    case TK_ARENA_GRADE_DANTES_CAGE:
        /* Broken orange floor emission; reject bloom hiding boot contact or grid. */
        out->exposure_ev = -0.25f;
        out->bloom_threshold = 2.40f;
        out->bloom_strength = 0.05f;
        out->shadow_toe = 0.005f;
        out->contrast = 1.08f;
        out->saturation = 1.02f;
        out->tint[0] = 1.03f; out->tint[1] = 0.98f; out->tint[2] = 0.94f;
        break;
    case TK_ARENA_GRADE_HOMICIDE_AVENUE:
        out->exposure_ev = -0.20f;
        out->bloom_threshold = 1.90f;
        out->bloom_strength = 0.07f;
        out->tint[0] = 0.95f; out->tint[1] = 0.98f; out->tint[2] = 1.04f;
        break;
    case TK_ARENA_GRADE_THE_LAVATORY:
        out->exposure_ev = -0.10f;
        out->bloom_threshold = 1.75f;
        out->bloom_strength = 0.06f;
        out->tint[0] = 0.96f; out->tint[1] = 1.03f; out->tint[2] = 0.94f;
        break;
    case TK_ARENA_GRADE_PRACTICE:
        /* Neutral reference for contact, meter and hit tests. */
        out->exposure_ev = 0.0f;
        out->bloom_threshold = 2.00f;
        out->bloom_strength = 0.04f;
        out->shadow_toe = 0.005f;
        out->contrast = 1.00f;
        out->saturation = 1.00f;
        break;
    default:
        break;
    }
}

float tk_hdr_linear_to_srgb(float x) {
    const float c = clampf(x, 0.0f, 1.0f);
    if (c <= 0.0031308f) {
        return 12.92f * c;
    }
    return 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

float tk_hdr_srgb_to_linear(float x) {
    const float c = clampf(x, 0.0f, 1.0f);
    if (c <= 0.04045f) {
        return c / 12.92f;
    }
    return std::pow((c + 0.055f) / 1.055f, 2.4f);
}

float tk_hdr_linear_to_pq(float nits) {
    /* SMPTE ST 2084 OETF (exact constants). */
    constexpr double kM1 = 2610.0 / 16384.0;
    constexpr double kM2 = (2523.0 / 4096.0) * 128.0;
    constexpr double kC1 = 3424.0 / 4096.0;
    constexpr double kC2 = (2413.0 / 4096.0) * 32.0;
    constexpr double kC3 = (2392.0 / 4096.0) * 32.0;

    const double y = clampf(nits / TK_PT_PQ_MAX_NITS, 0.0f, 1.0f);
    if (y <= 0.0) return 0.0f;
    const double ym1 = std::pow(y, kM1);
    const double pq = std::pow((kC1 + kC2 * ym1) / (1.0 + kC3 * ym1), kM2);
    return clampf(static_cast<float>(pq), 0.0f, 1.0f);
}

float tk_hdr_pq_to_linear(float pq) {
    constexpr double kM1 = 2610.0 / 16384.0;
    constexpr double kM2 = (2523.0 / 4096.0) * 128.0;
    constexpr double kC1 = 3424.0 / 4096.0;
    constexpr double kC2 = (2413.0 / 4096.0) * 32.0;
    constexpr double kC3 = (2392.0 / 4096.0) * 32.0;

    const double e = clampf(pq, 0.0f, 1.0f);
    if (e <= 0.0) return 0.0f;
    const double ep = std::pow(e, 1.0 / kM2);
    const double num = std::max(ep - kC1, 0.0);
    const double den = std::max(kC2 - kC3 * ep, 1e-12);
    const double y = std::pow(num / den, 1.0 / kM1);
    return static_cast<float>(y * static_cast<double>(TK_PT_PQ_MAX_NITS));
}

void tk_hdr_rec709_to_rec2020(const float rgb709[3], float out_rgb2020[3]) {
    const float r = rgb709[0], g = rgb709[1], b = rgb709[2];
    out_rgb2020[0] = 0.6274040f * r + 0.3292820f * g + 0.0433136f * b;
    out_rgb2020[1] = 0.0690970f * r + 0.9195400f * g + 0.0113612f * b;
    out_rgb2020[2] = 0.0163916f * r + 0.0880132f * g + 0.8955950f * b;
}

void tk_hdr_rec2020_to_rec709(const float rgb2020[3], float out_rgb709[3]) {
    const float r = rgb2020[0], g = rgb2020[1], b = rgb2020[2];
    out_rgb709[0] =  1.6604910f * r - 0.5876411f * g - 0.0728499f * b;
    out_rgb709[1] = -0.1245505f * r + 1.1328999f * g - 0.0083494f * b;
    out_rgb709[2] = -0.0181508f * r - 0.1005789f * g + 1.1187297f * b;
}

void tk_hdr_tonemap_and_composite(const TkTonemapInputPixel *inputs,
                                  uint32_t width,
                                  uint32_t height,
                                  const TkArenaGradePreset *grade,
                                  const TkHdrNegotiatedOutput *output_cfg,
                                  const TkPhotoModeConfig *photo_cfg,
                                  TkTonemapOutputPixel *outputs) {
    if (!inputs || !outputs || !grade || !output_cfg || width == 0u || height == 0u) {
        return;
    }

    const float exp_scale = std::exp2(grade->exposure_ev);
    const bool is_hdr = (output_cfg->format != TK_OUTPUT_SDR_SRGB);
    const float pw_nits = std::max(output_cfg->paper_white_nits, 80.0f);
    const float peak_ratio = std::max(output_cfg->peak_nits / pw_nits, 1.0f);
    const float ui_scale = is_hdr ? (output_cfg->ui_nits / pw_nits) : 1.0f;

    const bool wipe_active = photo_cfg && photo_cfg->paused_photo_mode && photo_cfg->wipe_enabled;
    const bool hide_hud    = photo_cfg && photo_cfg->paused_photo_mode && photo_cfg->hide_hud;
    const float wipe_pos   = wipe_active ? clampf(photo_cfg->wipe_position, 0.0f, 1.0f) : 0.0f;
    const uint32_t divider_x = wipe_active
                                   ? static_cast<uint32_t>(std::lround(wipe_pos * static_cast<float>(width)))
                                   : UINT32_MAX;

    for (uint32_t y = 0u; y < height; ++y) {
        for (uint32_t x = 0u; x < width; ++x) {
            const uint32_t idx = y * width + x;
            const TkTonemapInputPixel &in = inputs[idx];
            TkTonemapOutputPixel &out = outputs[idx];
            std::memset(&out, 0, sizeof(out));

            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(width);
            TkPtVec3 display_lin{};

            if (wipe_active && u < wipe_pos) {
                /* Left side of paused Photo Mode wipe: Original presentation in display-linear. */
                display_lin = v3(tk_hdr_srgb_to_linear(in.original_srgb[0]),
                                 tk_hdr_srgb_to_linear(in.original_srgb[1]),
                                 tk_hdr_srgb_to_linear(in.original_srgb[2]));
                out.from_original_wipe = 1u;
            } else {
                /* 1. Locked per-arena exposure + subtle authored tint. */
                TkPtVec3 hdr = v3(std::max(0.0f, in.scene_hdr.x) * exp_scale * grade->tint[0],
                                  std::max(0.0f, in.scene_hdr.y) * exp_scale * grade->tint[1],
                                  std::max(0.0f, in.scene_hdr.z) * exp_scale * grade->tint[2]);

                /* 2. Restrained highlight bloom (soft knee, never smears dark silhouettes). */
                const TkPtVec3 bloom = soft_knee_bloom(
                    v3_scale(in.bloom_hdr, exp_scale),
                    grade->bloom_threshold,
                    grade->bloom_strength);
                hdr = v3_add(hdr, bloom);

                /* 3. Tone map to display-linear (preserving palette & shadow detail). */
                if (!is_hdr) {
                    display_lin = v3(
                        tonemap_sdr_channel(hdr.x, grade->shadow_toe, grade->contrast),
                        tonemap_sdr_channel(hdr.y, grade->shadow_toe, grade->contrast),
                        tonemap_sdr_channel(hdr.z, grade->shadow_toe, grade->contrast));
                } else {
                    display_lin = v3(
                        tonemap_hdr_channel(hdr.x, peak_ratio, grade->shadow_toe, grade->contrast),
                        tonemap_hdr_channel(hdr.y, peak_ratio, grade->shadow_toe, grade->contrast),
                        tonemap_hdr_channel(hdr.z, peak_ratio, grade->shadow_toe, grade->contrast));
                }
                display_lin = apply_saturation(display_lin, grade->saturation);
            }

            /* 4. Composite UI/HUD in display-linear space BEFORE final encoding! */
            const float ui_a = hide_hud ? 0.0f : clampf(in.ui_linear_rgba[3], 0.0f, 1.0f);
            if (ui_a > 0.0f) {
                const TkPtVec3 ui_lin = v3(
                    std::max(0.0f, in.ui_linear_rgba[0]) * ui_scale,
                    std::max(0.0f, in.ui_linear_rgba[1]) * ui_scale,
                    std::max(0.0f, in.ui_linear_rgba[2]) * ui_scale);
                display_lin = v3_lerp(display_lin, ui_lin, ui_a);
                out.ui_composited = 1u;
            }

            /* Optional crisp wipe divider line in Photo Mode. */
            if (wipe_active && photo_cfg->show_wipe_divider && x == divider_x) {
                display_lin = v3(0.85f * ui_scale, 0.85f * ui_scale, 0.85f * ui_scale);
            }

            out.display_linear_rgb[0] = display_lin.x;
            out.display_linear_rgb[1] = display_lin.y;
            out.display_linear_rgb[2] = display_lin.z;

            /* 5. Final display encoding (SDR sRGB / HDR10 PQ Rec.2020 / scRGB FP16). */
            if (output_cfg->format == TK_OUTPUT_SDR_SRGB) {
                out.encoded_rgb[0] = tk_hdr_linear_to_srgb(display_lin.x);
                out.encoded_rgb[1] = tk_hdr_linear_to_srgb(display_lin.y);
                out.encoded_rgb[2] = tk_hdr_linear_to_srgb(display_lin.z);
            } else if (output_cfg->format == TK_OUTPUT_HDR10_PQ) {
                const float lin709_nits[3] = {
                    std::max(0.0f, display_lin.x) * pw_nits + output_cfg->black_level_nits,
                    std::max(0.0f, display_lin.y) * pw_nits + output_cfg->black_level_nits,
                    std::max(0.0f, display_lin.z) * pw_nits + output_cfg->black_level_nits
                };
                float lin2020_nits[3] = {0.0f, 0.0f, 0.0f};
                tk_hdr_rec709_to_rec2020(lin709_nits, lin2020_nits);
                out.encoded_rgb[0] = tk_hdr_linear_to_pq(std::max(0.0f, lin2020_nits[0]));
                out.encoded_rgb[1] = tk_hdr_linear_to_pq(std::max(0.0f, lin2020_nits[1]));
                out.encoded_rgb[2] = tk_hdr_linear_to_pq(std::max(0.0f, lin2020_nits[2]));
            } else { /* TK_OUTPUT_SCRGB_LINEAR: 1.0 = 80 nits */
                const float scrgb_scale = pw_nits / TK_PT_SCRGB_UNIT_NITS;
                out.encoded_rgb[0] = std::max(0.0f, display_lin.x) * scrgb_scale;
                out.encoded_rgb[1] = std::max(0.0f, display_lin.y) * scrgb_scale;
                out.encoded_rgb[2] = std::max(0.0f, display_lin.z) * scrgb_scale;
            }
        }
    }
}

} /* extern "C" */
