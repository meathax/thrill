/*
 * tk_photo_inspector.cpp — Thrill Kill Remaster (M3 / M6 / M8 / M9)
 *                          Paused Photo Mode & Developer-Only Frozen-Scene
 *                          Lighting & Seam Inspector Implementation
 */

#include "tk_photo_inspector.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>

namespace tk::remaster {

namespace {

float clampf(float v, float lo, float hi) noexcept {
    return std::max(lo, std::min(hi, v));
}

uint8_t float_to_u8(float x) noexcept {
    const float c = clampf(x, 0.0f, 1.0f);
    return static_cast<uint8_t>(std::lround(c * 255.0f));
}

TkPtVec3 pt_v3(float x, float y, float z) noexcept {
    return TkPtVec3{x, y, z};
}

TkPtVec3 pt_add(TkPtVec3 a, TkPtVec3 b) noexcept {
    return TkPtVec3{a.x + b.x, a.y + b.y, a.z + b.z};
}

TkPtVec3 pt_scale(TkPtVec3 a, float s) noexcept {
    return TkPtVec3{a.x * s, a.y * s, a.z * s};
}

TkPtVec3 pt_lerp(TkPtVec3 a, TkPtVec3 b, float t) noexcept {
    const float u = clampf(t, 0.0f, 1.0f);
    return pt_add(pt_scale(a, 1.0f - u), pt_scale(b, u));
}

float pt_luma(TkPtVec3 c) noexcept {
    return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}

uint64_t fnv1a_update(uint64_t h, const void *data, size_t len) noexcept {
    const auto *p = static_cast<const uint8_t *>(data);
    for (size_t i = 0u; i < len; ++i) {
        h ^= static_cast<uint64_t>(p[i]);
        h *= 1099511628211ull;
    }
    return h;
}

std::string trim_lower_ascii(const char *s) {
    if (!s) return {};
    const char *b = s;
    while (*b && std::isspace(static_cast<unsigned char>(*b))) ++b;
    const char *e = b + std::strlen(b);
    while (e > b && std::isspace(static_cast<unsigned char>(*(e - 1)))) --e;
    std::string out;
    out.reserve(static_cast<size_t>(e - b));
    for (const char *p = b; p < e; ++p) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(*p))));
    }
    return out;
}

std::string trim_lower_str(const std::string &s) {
    return trim_lower_ascii(s.c_str());
}

/* Soft-knee HDR tone-map helpers matching tk_pathtrace.cpp grading contract. */
float photo_tonemap_sdr_ch(float x, float shadow_toe, float contrast) noexcept {
    const float v = std::max(0.0f, x);
    const float lifted = (v > 0.0f) ? (v + shadow_toe * (v / (v + 0.1f))) : 0.0f;
    const float mapped = (lifted * (2.51f * lifted + 0.03f)) /
                         (lifted * (2.43f * lifted + 0.59f) + 0.14f);
    const float clamped = clampf(mapped, 0.0f, 1.0f);
    if (std::fabs(contrast - 1.0f) > 1e-4f && clamped > 0.0f) {
        const float mid = 0.18f;
        const float scaled = std::pow(clamped / mid, contrast) * mid;
        return clampf(scaled, 0.0f, 1.0f);
    }
    return clamped;
}

float photo_tonemap_hdr_ch(float x, float peak_ratio, float shadow_toe, float contrast) noexcept {
    const float v = std::max(0.0f, x);
    const float lifted = (v > 0.0f) ? (v + shadow_toe * (v / (v + 0.1f))) : 0.0f;
    const float p = std::max(peak_ratio, 1.0f);
    const float mapped = (lifted * (1.0f + lifted / (p * p))) / (1.0f + lifted / p);
    const float clamped = clampf(mapped, 0.0f, p);
    if (std::fabs(contrast - 1.0f) > 1e-4f && clamped > 0.0f && clamped < 1.0f) {
        const float mid = 0.18f;
        return clampf(std::pow(clamped / mid, contrast) * mid, 0.0f, p);
    }
    return clamped;
}

TkPtVec3 photo_apply_saturation(TkPtVec3 rgb, float sat) noexcept {
    const float l = pt_luma(rgb);
    return pt_v3(std::max(0.0f, l + (rgb.x - l) * sat),
                 std::max(0.0f, l + (rgb.y - l) * sat),
                 std::max(0.0f, l + (rgb.z - l) * sat));
}

TkPtVec3 photo_soft_knee_bloom(TkPtVec3 hdr, float threshold, float strength) noexcept {
    if (strength <= 0.0f) return pt_v3(0.0f, 0.0f, 0.0f);
    const float lum = pt_luma(hdr);
    const float knee = std::max(threshold * 0.25f, 0.1f);
    const float soft = clampf(lum - threshold + knee, 0.0f, 2.0f * knee);
    const float contrib = std::max(lum - threshold, (soft * soft) / (4.0f * knee));
    if (contrib <= 0.0f || lum <= 1e-6f) return pt_v3(0.0f, 0.0f, 0.0f);
    const float scale = (contrib / lum) * strength;
    return pt_scale(hdr, scale);
}

/* =========================================================================
 * Zero-Dependency PNG (RFC 2083) & Radiance RGBE HDR Encoding Helpers
 * ========================================================================= */

uint32_t crc32_ieee(const uint8_t *data, size_t len, uint32_t init = 0xFFFFFFFFu) noexcept {
    uint32_t c = init;
    for (size_t i = 0u; i < len; ++i) {
        c ^= static_cast<uint32_t>(data[i]);
        for (int b = 0; b < 8; ++b) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1u)) : (c >> 1u);
        }
    }
    return c;
}

uint32_t adler32_compute(const uint8_t *data, size_t len) noexcept {
    uint32_t s1 = 1u;
    uint32_t s2 = 0u;
    constexpr uint32_t kMod = 65521u;
    for (size_t i = 0u; i < len; ++i) {
        s1 = (s1 + data[i]) % kMod;
        s2 = (s2 + s1) % kMod;
    }
    return (s2 << 16u) | s1;
}

void push_be32(std::vector<uint8_t> &buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>((v >> 24u) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 16u) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8u) & 0xFFu));
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void append_png_chunk(std::vector<uint8_t> &out,
                      const char type[4],
                      const uint8_t *payload,
                      size_t payload_len) {
    push_be32(out, static_cast<uint32_t>(payload_len));
    const uint8_t type_bytes[4] = {
        static_cast<uint8_t>(type[0]),
        static_cast<uint8_t>(type[1]),
        static_cast<uint8_t>(type[2]),
        static_cast<uint8_t>(type[3])
    };
    out.insert(out.end(), type_bytes, type_bytes + 4);
    if (payload && payload_len > 0u) {
        out.insert(out.end(), payload, payload + payload_len);
    }
    uint32_t crc = crc32_ieee(type_bytes, 4u);
    if (payload && payload_len > 0u) {
        crc = crc32_ieee(payload, payload_len, crc);
    }
    push_be32(out, crc ^ 0xFFFFFFFFu);
}

void float_rgb_to_rgbe(TkPtVec3 c, uint8_t out[4]) noexcept {
    const float r = (std::isfinite(c.x) && c.x > 0.0f) ? c.x : 0.0f;
    const float g = (std::isfinite(c.y) && c.y > 0.0f) ? c.y : 0.0f;
    const float b = (std::isfinite(c.z) && c.z > 0.0f) ? c.z : 0.0f;
    const float v = std::max(r, std::max(g, b));
    if (v < 1e-32f) {
        out[0] = 0u;
        out[1] = 0u;
        out[2] = 0u;
        out[3] = 0u;
        return;
    }
    int exp_val = 0;
    const float scale = std::frexp(v, &exp_val) * 256.0f / v;
    const auto to_byte = [](float x) noexcept -> uint8_t {
        const float clamped = clampf(x, 0.0f, 255.0f);
        return static_cast<uint8_t>(clamped);
    };
    out[0] = to_byte(r * scale);
    out[1] = to_byte(g * scale);
    out[2] = to_byte(b * scale);
    const int biased = std::max(1, std::min(255, exp_val + 128));
    out[3] = static_cast<uint8_t>(biased);
}

void write_hdr_rle_channel(std::vector<uint8_t> &out, const uint8_t *chan, uint32_t width) {
    uint32_t pos = 0u;
    while (pos < width) {
        /* Detect run of >= 4 identical bytes */
        uint32_t run = 1u;
        while (pos + run < width && run < 127u && chan[pos + run] == chan[pos]) {
            ++run;
        }
        if (run >= 4u) {
            out.push_back(static_cast<uint8_t>(128u + run));
            out.push_back(chan[pos]);
            pos += run;
        } else {
            /* Emit literal run up to 128 bytes stopping before a >=4 repeat run */
            uint32_t lit = 1u;
            while (pos + lit < width && lit < 128u) {
                uint32_t peek = 1u;
                while (pos + lit + peek < width && peek < 4u &&
                       chan[pos + lit + peek] == chan[pos + lit]) {
                    ++peek;
                }
                if (peek >= 4u) break;
                ++lit;
            }
            out.push_back(static_cast<uint8_t>(lit));
            out.insert(out.end(), chan + pos, chan + pos + lit);
            pos += lit;
        }
    }
}

bool ensure_parent_dir(const std::string &file_path, std::string *out_error) {
    std::error_code ec;
    const std::filesystem::path p(file_path);
    const std::filesystem::path parent = p.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            if (out_error) {
                *out_error = "failed to create parent directory '" + parent.string() +
                             "': " + ec.message();
            }
            return false;
        }
    }
    return true;
}

std::string sanitize_filename_token(const std::string &raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '-' || c == '_') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ' || c == '.') {
            out.push_back('_');
        }
    }
    return out.empty() ? std::string("capture") : out;
}

/* Forbidden player preset / developer diagnostic tokens */
const char *const kForbiddenPlayerPresetTokens[] = {
    /* M6/M8/M9 Developer solo views */
    "direct_only", "indirect_only", "specular_only", "visibility_only",
    "normals", "albedo", "roughness", "wireframe", "id_mask", "raw_no_denoise",
    /* M5/M6/M8 Developer diagnostic views */
    "geometry_only", "lighting_only", "one_bounce", "progressive_ref",
    "wipe_split", "material_only", "painted_base_only", "free_camera",
    "dev_inspector", "photo_mode",
    /* M3 Seam-isolation toggles */
    "disable_filtering", "disable_perspective", "disable_position_correction",
    "impossible_bg_color", "flat_solid_color",
    /* Rejected 3rd player presets */
    "clean", "hybrid", "hybrid_rt", "hybrid_gi", "rt", "ray_traced",
    "pt", "path_traced", "raster_shadows", "enhanced", "hd", "modern",
    "remastered", "auto"
};

const char *const kForbiddenSettingsSections[] = {
    "dev", "dev_inspector", "inspector", "seam_debug", "seam_isolation",
    "free_camera", "photo_mode", "lighting_editor", "diagnostics"
};

const char *const kForbiddenSettingsKeys[] = {
    "solo_view", "dev_view", "dev_inspector", "free_camera", "free_cam",
    "disable_filtering", "disable_perspective", "disable_position_correction",
    "impossible_bg_color", "flat_solid_color", "exposure_lock",
    "wipe_mode", "wipe_pos", "photo_hide_hud", "progressive_spp",
    "material_override"
};

bool matches_any_str(const std::string &needle, const char *const *table, size_t count) noexcept {
    for (size_t i = 0u; i < count; ++i) {
        if (needle == table[i]) return true;
    }
    return false;
}

#if TK_DEV_INSPECTOR

inline constexpr float kPi = 3.14159265358979323846f;

TkPtVec3 pt_sub(TkPtVec3 a, TkPtVec3 b) noexcept {
    return TkPtVec3{a.x - b.x, a.y - b.y, a.z - b.z};
}

float pt_dot(TkPtVec3 a, TkPtVec3 b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

TkPtVec3 pt_cross(TkPtVec3 a, TkPtVec3 b) noexcept {
    return TkPtVec3{
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

float pt_len(TkPtVec3 a) noexcept {
    return std::sqrt(pt_dot(a, a));
}

TkPtVec3 pt_norm(TkPtVec3 a) noexcept {
    const float l = pt_len(a);
    return (l > 1e-8f) ? pt_scale(a, 1.0f / l) : pt_v3(0.0f, 1.0f, 0.0f);
}

TkPtVec3 pt_mul(TkPtVec3 a, TkPtVec3 b) noexcept {
    return TkPtVec3{a.x * b.x, a.y * b.y, a.z * b.z};
}

void build_ortho_basis(TkPtVec3 n, TkPtVec3 &u, TkPtVec3 &v) noexcept {
    const TkPtVec3 ref = (std::fabs(n.y) < 0.9f) ? pt_v3(0.0f, 1.0f, 0.0f) : pt_v3(1.0f, 0.0f, 0.0f);
    u = pt_norm(pt_cross(ref, n));
    v = pt_cross(n, u);
}

struct RayTriHit {
    bool     hit         = false;
    float    t           = std::numeric_limits<float>::max();
    float    bary_u      = 0.0f;
    float    bary_v      = 0.0f;
    uint32_t tri_index   = 0u;
    TkPtVec3 world_pos   = {};
    TkPtVec3 geom_normal = {};
    TkPtVec3 shade_normal = {};
};

TkPtVec3 make_camera_ray_dir(const TkPtCamera &cam,
                             uint32_t px, uint32_t py,
                             uint32_t width, uint32_t height) noexcept {
    const float u = (static_cast<float>(px) + 0.5f) / static_cast<float>(width);
    const float v = (static_cast<float>(py) + 0.5f) / static_cast<float>(height);
    const float ndc_x = 2.0f * u - 1.0f;
    const float ndc_y = 1.0f - 2.0f * v;
    const float half_h = std::tan(0.5f * std::max(0.05f, cam.vfov_radians));
    const float half_w = half_h * std::max(0.1f, cam.aspect);
    const TkPtVec3 dir = pt_add(
        cam.forward,
        pt_add(pt_scale(cam.right, ndc_x * half_w),
               pt_scale(cam.up, ndc_y * half_h)));
    return pt_norm(dir);
}

RayTriHit trace_closest_mesh_ray(const std::vector<TkPtTriangle> &tris,
                                 const std::vector<TkPtMaterial> &mats,
                                 TkPtVec3 origin,
                                 TkPtVec3 dir) noexcept {
    RayTriHit best{};
    for (uint32_t i = 0u; i < tris.size(); ++i) {
        const TkPtTriangle &tri = tris[i];
        const TkPtVec3 e1 = pt_sub(tri.v1, tri.v0);
        const TkPtVec3 e2 = pt_sub(tri.v2, tri.v0);
        const TkPtVec3 pvec = pt_cross(dir, e2);
        const float det = pt_dot(e1, pvec);
        const bool two_sided = (tri.material_id < mats.size())
                                   ? ((mats[tri.material_id].flags & TK_PT_MAT_TWO_SIDED) != 0u)
                                   : true;
        if (two_sided) {
            if (std::fabs(det) < 1e-8f) continue;
        } else {
            if (det < 1e-8f) continue;
        }
        const float inv_det = 1.0f / det;
        const TkPtVec3 tvec = pt_sub(origin, tri.v0);
        const float u = pt_dot(tvec, pvec) * inv_det;
        if (u < -1e-6f || u > 1.0f + 1e-6f) continue;
        const TkPtVec3 qvec = pt_cross(tvec, e1);
        const float v = pt_dot(dir, qvec) * inv_det;
        if (v < -1e-6f || u + v > 1.0f + 1e-6f) continue;
        const float t = pt_dot(e2, qvec) * inv_det;
        if (t <= 1e-5f || t >= best.t) continue;

        best.hit = true;
        best.t = t;
        best.bary_u = clampf(u, 0.0f, 1.0f);
        best.bary_v = clampf(v, 0.0f, 1.0f);
        best.tri_index = i;
        best.world_pos = pt_add(origin, pt_scale(dir, t));
        TkPtVec3 gn = pt_norm(pt_cross(e1, e2));
        if (pt_dot(gn, dir) > 0.0f) gn = pt_scale(gn, -1.0f);
        best.geom_normal = gn;

        const float b0 = std::max(0.0f, 1.0f - best.bary_u - best.bary_v);
        const TkPtVec3 interp_n = pt_add(
            pt_scale(tri.n0, b0),
            pt_add(pt_scale(tri.n1, best.bary_u), pt_scale(tri.n2, best.bary_v)));
        best.shade_normal = (pt_len(interp_n) > 1e-5f) ? pt_norm(interp_n) : gn;
        if (pt_dot(best.shade_normal, gn) < 0.0f) {
            best.shade_normal = pt_scale(best.shade_normal, -1.0f);
        }
    }
    return best;
}

TkPtVec3 sample_frozen_texture(const TkFrozenTexture &tex,
                               float u, float v,
                               bool nearest_only) noexcept {
    if (tex.width == 0u || tex.height == 0u ||
        tex.texels_linear.size() < static_cast<size_t>(tex.width) * tex.height) {
        return pt_v3(0.5f, 0.5f, 0.5f);
    }
    const float fu = clampf(u, 0.0f, 1.0f) * static_cast<float>(tex.width);
    const float fv = clampf(v, 0.0f, 1.0f) * static_cast<float>(tex.height);

    auto fetch = [&](int32_t tx, int32_t ty) noexcept -> TkPtVec3 {
        const int32_t cx = std::max<int32_t>(0, std::min<int32_t>(static_cast<int32_t>(tex.width) - 1, tx));
        const int32_t cy = std::max<int32_t>(0, std::min<int32_t>(static_cast<int32_t>(tex.height) - 1, ty));
        const auto &c = tex.texels_linear[static_cast<size_t>(cy) * tex.width + static_cast<size_t>(cx)];
        return pt_v3(c[0], c[1], c[2]);
    };

    if (nearest_only) {
        const int32_t ix = static_cast<int32_t>(std::floor(fu));
        const int32_t iy = static_cast<int32_t>(std::floor(fv));
        return fetch(ix, iy);
    }

    const float sx = fu - 0.5f;
    const float sy = fv - 0.5f;
    const int32_t x0 = static_cast<int32_t>(std::floor(sx));
    const int32_t y0 = static_cast<int32_t>(std::floor(sy));
    const float tx = clampf(sx - static_cast<float>(x0), 0.0f, 1.0f);
    const float ty = clampf(sy - static_cast<float>(y0), 0.0f, 1.0f);

    const TkPtVec3 c00 = fetch(x0, y0);
    const TkPtVec3 c10 = fetch(x0 + 1, y0);
    const TkPtVec3 c01 = fetch(x0, y0 + 1);
    const TkPtVec3 c11 = fetch(x0 + 1, y0 + 1);
    const TkPtVec3 top = pt_lerp(c00, c10, tx);
    const TkPtVec3 bot = pt_lerp(c01, c11, tx);
    return pt_lerp(top, bot, ty);
}

TkPtVec3 hash_id_to_vivid_rgb(uint64_t key) noexcept {
    uint64_t h = key * 0x9E3779B97F4A7C15ull;
    h ^= (h >> 30u);
    h *= 0xBF58476D1CE4E5B9ull;
    h ^= (h >> 27u);
    h *= 0x94D049BB133111EBull;
    h ^= (h >> 31u);
    const float r = 0.20f + 0.75f * (static_cast<float>(h & 0xFFu) / 255.0f);
    const float g = 0.20f + 0.75f * (static_cast<float>((h >> 8u) & 0xFFu) / 255.0f);
    const float b = 0.20f + 0.75f * (static_cast<float>((h >> 16u) & 0xFFu) / 255.0f);
    return pt_v3(r, g, b);
}

std::string fmt_float_short(float v) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.4f", static_cast<double>(v));
    return std::string(buf);
}

std::string fmt_vec3_short(const TkVec3 &v) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "(%.3f, %.3f, %.3f)",
                  static_cast<double>(v.x),
                  static_cast<double>(v.y),
                  static_cast<double>(v.z));
    return std::string(buf);
}

std::vector<TkInspectorDiffEntry> compute_pack_diff(const TkArenaLightingPack &ref_pack,
                                                    const TkArenaLightingPack &cur_pack) {
    std::vector<TkInspectorDiffEntry> diff;
    if (ref_pack.exposure.locked != cur_pack.exposure.locked) {
        diff.push_back({"exposure", "locked",
                        ref_pack.exposure.locked ? "true" : "false",
                        cur_pack.exposure.locked ? "true" : "false"});
    }
    if (std::fabs(ref_pack.exposure.ev100 - cur_pack.exposure.ev100) > 1e-4f) {
        diff.push_back({"exposure", "ev100",
                        fmt_float_short(ref_pack.exposure.ev100),
                        fmt_float_short(cur_pack.exposure.ev100)});
    }

    std::unordered_map<std::string, const TkEmitterDesc *> ref_map;
    for (const auto &e : ref_pack.emitters) ref_map[e.id] = &e;
    std::unordered_map<std::string, const TkEmitterDesc *> cur_map;
    for (const auto &e : cur_pack.emitters) cur_map[e.id] = &e;

    for (const auto &w : cur_pack.emitters) {
        auto it = ref_map.find(w.id);
        if (it == ref_map.end()) {
            diff.push_back({w.id, "emitter", "<absent>", "added"});
            continue;
        }
        const TkEmitterDesc &b = *it->second;
        if (vec3_length(b.position - w.position) > 1e-4f) {
            diff.push_back({w.id, "position", fmt_vec3_short(b.position), fmt_vec3_short(w.position)});
        }
        if (vec3_length(b.direction - w.direction) > 1e-4f) {
            diff.push_back({w.id, "direction", fmt_vec3_short(b.direction), fmt_vec3_short(w.direction)});
        }
        if (vec3_length(b.color_rgb - w.color_rgb) > 1e-4f) {
            diff.push_back({w.id, "color_rgb", fmt_vec3_short(b.color_rgb), fmt_vec3_short(w.color_rgb)});
        }
        if (std::fabs(b.intensity - w.intensity) > 1e-4f) {
            diff.push_back({w.id, "intensity", fmt_float_short(b.intensity), fmt_float_short(w.intensity)});
        }
        if (b.casts_shadows != w.casts_shadows) {
            diff.push_back({w.id, "casts_shadows",
                            b.casts_shadows ? "true" : "false",
                            w.casts_shadows ? "true" : "false"});
        }
        if (b.type != w.type) {
            diff.push_back({w.id, "type",
                            std::to_string(static_cast<uint32_t>(b.type)),
                            std::to_string(static_cast<uint32_t>(w.type))});
        }
        if (b.bone_attachment != w.bone_attachment) {
            diff.push_back({w.id, "bone_attachment", b.bone_attachment, w.bone_attachment});
        }
    }

    for (const auto &b : ref_pack.emitters) {
        if (cur_map.find(b.id) == cur_map.end()) {
            diff.push_back({b.id, "emitter", "present", "<removed>"});
        }
    }

    return diff;
}

struct RasterHitPixel {
    bool     covered       = false;
    float    depth_w       = std::numeric_limits<float>::max();
    uint32_t tri_index     = 0u;
    uint64_t instance_id   = 0u;
    uint32_t face_id       = 0u;
    uint32_t material_id   = 0u;
    float    min_bary      = 1.0f;
    float    u_tex         = 0.0f;
    float    v_tex         = 0.0f;
    TkPtVec3 shade_normal  = {0.0f, 1.0f, 0.0f};
    TkPtVec3 albedo        = {0.5f, 0.5f, 0.5f};
    float    roughness     = 0.5f;
};

struct ClipVert3D {
    float    vx = 0.0f;
    float    vy = 0.0f;
    float    vz = 0.0f; /* View-space depth along cam.forward */
    float    u  = 0.0f;
    float    v  = 0.0f;
    TkPtVec3 n  = {0.0f, 1.0f, 0.0f};
    float    orig_bary[3] = {0.0f, 0.0f, 0.0f};
};

ClipVert3D lerp_clip_vert(const ClipVert3D &a, const ClipVert3D &b, float t) noexcept {
    ClipVert3D o{};
    o.vx = a.vx + (b.vx - a.vx) * t;
    o.vy = a.vy + (b.vy - a.vy) * t;
    o.vz = a.vz + (b.vz - a.vz) * t;
    o.u  = a.u  + (b.u  - a.u)  * t;
    o.v  = a.v  + (b.v  - a.v)  * t;
    o.n  = pt_lerp(a.n, b.n, t);
    for (int k = 0; k < 3; ++k) {
        o.orig_bary[k] = a.orig_bary[k] + (b.orig_bary[k] - a.orig_bary[k]) * t;
    }
    return o;
}

uint32_t clip_tri_near_plane(const ClipVert3D in[3], float near_z, ClipVert3D out[4]) noexcept {
    uint32_t out_n = 0u;
    for (uint32_t i = 0u; i < 3u; ++i) {
        const ClipVert3D &a = in[i];
        const ClipVert3D &b = in[(i + 1u) % 3u];
        const bool a_in = (a.vz >= near_z);
        const bool b_in = (b.vz >= near_z);
        if (a_in && b_in) {
            if (out_n < 4u) out[out_n++] = b;
        } else if (a_in && !b_in) {
            const float denom = a.vz - b.vz;
            const float t = (std::fabs(denom) > 1e-8f) ? clampf((a.vz - near_z) / denom, 0.0f, 1.0f) : 0.0f;
            if (out_n < 4u) out[out_n++] = lerp_clip_vert(a, b, t);
        } else if (!a_in && b_in) {
            const float denom = b.vz - a.vz;
            const float t = (std::fabs(denom) > 1e-8f) ? clampf((near_z - a.vz) / denom, 0.0f, 1.0f) : 0.0f;
            if (out_n < 4u) out[out_n++] = lerp_clip_vert(a, b, t);
            if (out_n < 4u) out[out_n++] = b;
        }
    }
    return out_n;
}

struct ProjectedVert {
    float      sx = 0.0f;
    float      sy = 0.0f;
    ClipVert3D cv;
};

ProjectedVert project_clipped_vert(const TkPtCamera &cam,
                                   const ClipVert3D &cv,
                                   uint32_t width,
                                   uint32_t height,
                                   bool snap_integer_pos) noexcept {
    const float half_h = std::tan(0.5f * std::max(0.05f, cam.vfov_radians));
    const float half_w = half_h * std::max(0.1f, cam.aspect);
    const float wz = std::max(cv.vz, 1e-4f);
    const float ndc_x = cv.vx / (wz * half_w);
    const float ndc_y = cv.vy / (wz * half_h);
    float sx = (0.5f * ndc_x + 0.5f) * static_cast<float>(width);
    float sy = (0.5f - 0.5f * ndc_y) * static_cast<float>(height);
    if (snap_integer_pos) {
        /* Emulate PS1 GTE integer screen coordinate truncation (exposes wobble/seams). */
        sx = std::floor(sx);
        sy = std::floor(sy);
    }
    ProjectedVert out{};
    out.sx = sx;
    out.sy = sy;
    out.cv = cv;
    return out;
}

void rasterize_frozen_primary(const TkFrozenSceneSnapshot &snap,
                              const std::vector<TkPtTriangle> &tris,
                              const std::vector<TkPtMaterial> &mats,
                              const TkPtCamera &cam,
                              const TkDevSeamToggles &toggles,
                              std::vector<RasterHitPixel> &out_buf) {
    const uint32_t w = snap.width;
    const uint32_t h = snap.height;
    out_buf.assign(static_cast<size_t>(w) * h, RasterHitPixel{});

    const bool has_meta = (snap.triangle_meta.size() == snap.triangles.size());
    const float near_z = std::max(cam.near_z, 1e-3f);

    auto edge_fn = [](float ax, float ay, float bx, float by, float cx, float cy) noexcept {
        return (cx - ax) * (by - ay) - (cy - ay) * (bx - ax);
    };

    for (uint32_t ti = 0u; ti < tris.size(); ++ti) {
        const TkPtTriangle &tri = tris[ti];
        const TkPtVec3 verts[3] = {tri.v0, tri.v1, tri.v2};
        const TkPtVec3 norms[3] = {tri.n0, tri.n1, tri.n2};

        ClipVert3D in_cv[3];
        for (int k = 0; k < 3; ++k) {
            const TkPtVec3 d = pt_sub(verts[k], cam.position);
            in_cv[k].vx = pt_dot(d, cam.right);
            in_cv[k].vy = pt_dot(d, cam.up);
            in_cv[k].vz = pt_dot(d, cam.forward);
            in_cv[k].n  = norms[k];
            in_cv[k].orig_bary[0] = (k == 0) ? 1.0f : 0.0f;
            in_cv[k].orig_bary[1] = (k == 1) ? 1.0f : 0.0f;
            in_cv[k].orig_bary[2] = (k == 2) ? 1.0f : 0.0f;
        }
        if (has_meta && ti < snap.triangle_meta.size()) {
            const TkFrozenTriangleMeta &meta = snap.triangle_meta[ti];
            for (int k = 0; k < 3; ++k) {
                in_cv[k].u = meta.uv[k][0];
                in_cv[k].v = meta.uv[k][1];
            }
        } else {
            in_cv[0].u = 0.0f; in_cv[0].v = 0.0f;
            in_cv[1].u = 1.0f; in_cv[1].v = 0.0f;
            in_cv[2].u = 0.0f; in_cv[2].v = 1.0f;
        }

        /* Homogeneous/view-space near-plane clip BEFORE perspective division (M3). */
        ClipVert3D clipped[4];
        const uint32_t clipped_n = clip_tri_near_plane(in_cv, near_z, clipped);
        if (clipped_n < 3u) continue;

        const TkPtVec3 e1 = pt_sub(tri.v1, tri.v0);
        const TkPtVec3 e2 = pt_sub(tri.v2, tri.v0);
        TkPtVec3 face_n = pt_norm(pt_cross(e1, e2));
        if (pt_dot(face_n, pt_sub(cam.position, tri.v0)) < 0.0f) {
            face_n = pt_scale(face_n, -1.0f);
        }

        const TkPtMaterial *mat_ptr = (tri.material_id < mats.size()) ? &mats[tri.material_id] : nullptr;
        const TkFrozenTexture *tex_ptr = nullptr;
        if (has_meta && ti < snap.triangle_meta.size() && snap.triangle_meta[ti].texture_id != 0u) {
            auto tit = snap.textures.find(snap.triangle_meta[ti].texture_id);
            if (tit != snap.textures.end()) tex_ptr = &tit->second;
        }

        for (uint32_t fan = 1u; fan + 1u < clipped_n; ++fan) {
            const ProjectedVert pv[3] = {
                project_clipped_vert(cam, clipped[0],       w, h, toggles.disable_position_correction),
                project_clipped_vert(cam, clipped[fan],     w, h, toggles.disable_position_correction),
                project_clipped_vert(cam, clipped[fan + 1], w, h, toggles.disable_position_correction)
            };

            const float area = edge_fn(pv[0].sx, pv[0].sy, pv[1].sx, pv[1].sy, pv[2].sx, pv[2].sy);
            if (std::fabs(area) < 1e-6f) continue;

            const int32_t min_x = std::max<int32_t>(
                0, static_cast<int32_t>(std::floor(std::min(pv[0].sx, std::min(pv[1].sx, pv[2].sx)))));
            const int32_t max_x = std::min<int32_t>(
                static_cast<int32_t>(w) - 1,
                static_cast<int32_t>(std::ceil(std::max(pv[0].sx, std::max(pv[1].sx, pv[2].sx)))));
            const int32_t min_y = std::max<int32_t>(
                0, static_cast<int32_t>(std::floor(std::min(pv[0].sy, std::min(pv[1].sy, pv[2].sy)))));
            const int32_t max_y = std::min<int32_t>(
                static_cast<int32_t>(h) - 1,
                static_cast<int32_t>(std::ceil(std::max(pv[0].sy, std::max(pv[1].sy, pv[2].sy)))));

            const float inv_area = 1.0f / area;
            const float inv_w0 = 1.0f / pv[0].cv.vz;
            const float inv_w1 = 1.0f / pv[1].cv.vz;
            const float inv_w2 = 1.0f / pv[2].cv.vz;

            for (int32_t py = min_y; py <= max_y; ++py) {
                for (int32_t px = min_x; px <= max_x; ++px) {
                    const float cx = static_cast<float>(px) + 0.5f;
                    const float cy = static_cast<float>(py) + 0.5f;
                    const float l0 = edge_fn(pv[1].sx, pv[1].sy, pv[2].sx, pv[2].sy, cx, cy) * inv_area;
                    const float l1 = edge_fn(pv[2].sx, pv[2].sy, pv[0].sx, pv[0].sy, cx, cy) * inv_area;
                    const float l2 = edge_fn(pv[0].sx, pv[0].sy, pv[1].sx, pv[1].sy, cx, cy) * inv_area;
                    if (l0 < -1e-6f || l1 < -1e-6f || l2 < -1e-6f) continue;

                    const float denom_inv_w = l0 * inv_w0 + l1 * inv_w1 + l2 * inv_w2;
                    if (denom_inv_w <= 1e-8f) continue;
                    const float depth_w = 1.0f / denom_inv_w;

                    RasterHitPixel &dst = out_buf[static_cast<size_t>(py) * w + static_cast<size_t>(px)];
                    if (depth_w >= dst.depth_w) continue;

                    float u_sample = 0.0f;
                    float v_sample = 0.0f;
                    if (toggles.disable_perspective) {
                        /* M3 diagnostic: affine UV interpolation without 1/W correction. */
                        u_sample = l0 * pv[0].cv.u + l1 * pv[1].cv.u + l2 * pv[2].cv.u;
                        v_sample = l0 * pv[0].cv.v + l1 * pv[1].cv.v + l2 * pv[2].cv.v;
                    } else {
                        /* Exact perspective-correct barycentric interpolation. */
                        u_sample = (l0 * pv[0].cv.u * inv_w0 +
                                    l1 * pv[1].cv.u * inv_w1 +
                                    l2 * pv[2].cv.u * inv_w2) * depth_w;
                        v_sample = (l0 * pv[0].cv.v * inv_w0 +
                                    l1 * pv[1].cv.v * inv_w1 +
                                    l2 * pv[2].cv.v * inv_w2) * depth_w;
                    }

                    TkPtVec3 eff_albedo = mat_ptr ? mat_ptr->albedo : pt_v3(0.5f, 0.5f, 0.5f);
                    float eff_rough = mat_ptr ? mat_ptr->roughness : 0.5f;
                    if (mat_ptr) {
                        float eff_metal = 0.0f;
                        TkPtVec3 eff_f0{};
                        tk_pt_eval_effective_material(mat_ptr, tri.blood_coverage,
                                                      &eff_albedo, &eff_rough, &eff_metal, &eff_f0);
                    }
                    if (toggles.flat_solid_color) {
                        eff_albedo = pt_v3(0.5f, 0.5f, 0.5f);
                    } else if (tex_ptr) {
                        const TkPtVec3 tex_rgb = sample_frozen_texture(
                            *tex_ptr, u_sample, v_sample, toggles.disable_filtering);
                        eff_albedo = pt_mul(eff_albedo, tex_rgb);
                    }

                    const float w0p = l0 * inv_w0 * depth_w;
                    const float w1p = l1 * inv_w1 * depth_w;
                    const float w2p = l2 * inv_w2 * depth_w;
                    TkPtVec3 sn = pt_add(pt_scale(pv[0].cv.n, w0p),
                                         pt_add(pt_scale(pv[1].cv.n, w1p), pt_scale(pv[2].cv.n, w2p)));
                    sn = (pt_len(sn) > 1e-5f) ? pt_norm(sn) : face_n;
                    if (pt_dot(sn, face_n) < 0.0f) sn = pt_scale(sn, -1.0f);

                    float ob[3];
                    for (int k = 0; k < 3; ++k) {
                        ob[k] = pv[0].cv.orig_bary[k] * w0p +
                                pv[1].cv.orig_bary[k] * w1p +
                                pv[2].cv.orig_bary[k] * w2p;
                    }

                    dst.covered = true;
                    dst.depth_w = depth_w;
                    dst.tri_index = ti;
                    dst.instance_id = tri.instance_id;
                    dst.face_id = tri.face_id;
                    dst.material_id = tri.material_id;
                    dst.min_bary = std::min(std::max(0.0f, ob[0]),
                                            std::min(std::max(0.0f, ob[1]), std::max(0.0f, ob[2])));
                    dst.u_tex = u_sample;
                    dst.v_tex = v_sample;
                    dst.shade_normal = sn;
                    dst.albedo = eff_albedo;
                    dst.roughness = eff_rough;
                }
            }
        }
    }
}

#endif /* TK_DEV_INSPECTOR */

} // namespace

/* =========================================================================
 * Compile-Time Status & Strict Player-Preset / settings.toml Leak Guards
 * ========================================================================= */

bool dev_inspector_compiled_in() noexcept {
    return kDevInspectorCompiledIn;
}

bool is_valid_player_presentation_token(const char *token) noexcept {
    const std::string t = trim_lower_ascii(token);
    return t == "original" || t == "remaster";
}

bool is_forbidden_player_preset_token(const char *token) noexcept {
    const std::string t = trim_lower_ascii(token);
    if (t.empty()) return false;
    if (t == "original" || t == "remaster") return false;
    return matches_any_str(t, kForbiddenPlayerPresetTokens,
                           sizeof(kForbiddenPlayerPresetTokens) / sizeof(kForbiddenPlayerPresetTokens[0]));
}

bool verify_settings_toml_clean(const char *toml_text,
                                size_t length,
                                std::string *out_violation) {
    if (out_violation) out_violation->clear();
    if (!toml_text) return true;
    const size_t n = (length > 0u) ? length : std::strlen(toml_text);
    const std::string text(toml_text, n);

    std::istringstream iss(text);
    std::string raw_line;
    size_t line_no = 0u;
    while (std::getline(iss, raw_line)) {
        ++line_no;
        const size_t hash_pos = raw_line.find('#');
        std::string line = (hash_pos != std::string::npos) ? raw_line.substr(0u, hash_pos) : raw_line;
        line = trim_lower_str(line);
        if (line.empty()) continue;

        if (line.front() == '[' && line.back() == ']') {
            const std::string sec = trim_lower_str(line.substr(1u, line.size() - 2u));
            if (matches_any_str(sec, kForbiddenSettingsSections,
                                sizeof(kForbiddenSettingsSections) / sizeof(kForbiddenSettingsSections[0]))) {
                if (out_violation) {
                    *out_violation = "line " + std::to_string(line_no) +
                                     ": forbidden developer section [" + sec + "]";
                }
                return false;
            }
            continue;
        }

        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim_lower_str(line.substr(0u, eq));
        std::string val = trim_lower_str(line.substr(eq + 1u));
        if (val.size() >= 2u &&
            ((val.front() == '"' && val.back() == '"') ||
             (val.front() == '\'' && val.back() == '\''))) {
            val = trim_lower_str(val.substr(1u, val.size() - 2u));
        }

        if (matches_any_str(key, kForbiddenSettingsKeys,
                            sizeof(kForbiddenSettingsKeys) / sizeof(kForbiddenSettingsKeys[0]))) {
            if (out_violation) {
                *out_violation = "line " + std::to_string(line_no) +
                                 ": forbidden developer key '" + key + "'";
            }
            return false;
        }

        if (key == "presentation") {
            if (!is_valid_player_presentation_token(val.c_str())) {
                if (out_violation) {
                    *out_violation = "line " + std::to_string(line_no) +
                                     ": invalid presentation value '" + val +
                                     "' (only 'original' or 'remaster' allowed)";
                }
                return false;
            }
        } else if (is_forbidden_player_preset_token(val.c_str())) {
            /* Guard against dev solo view tokens leaking into any other preset key */
            if (key.find("preset") != std::string::npos ||
                key.find("mode") != std::string::npos ||
                key.find("view") != std::string::npos ||
                key.find("profile") != std::string::npos) {
                if (out_violation) {
                    *out_violation = "line " + std::to_string(line_no) +
                                     ": developer/forbidden token '" + val +
                                     "' leaked into key '" + key + "'";
                }
                return false;
            }
        }
    }
    return true;
}

bool is_safe_ignored_capture_dir(const std::string &dir_path) noexcept {
    if (dir_path.empty()) return false;
    std::string norm = dir_path;
    for (char &c : norm) {
        if (c == '\\') c = '/';
    }

    /* Split path into lowercase components */
    std::vector<std::string> parts;
    size_t pos = 0u;
    while (pos < norm.size()) {
        while (pos < norm.size() && norm[pos] == '/') ++pos;
        if (pos >= norm.size()) break;
        const size_t next = norm.find('/', pos);
        const std::string seg = norm.substr(pos, (next == std::string::npos) ? (norm.size() - pos) : (next - pos));
        pos = (next == std::string::npos) ? norm.size() : (next + 1u);

        if (seg == "..") return false; /* Reject parent traversal unconditionally */
        if (seg == ".") continue;
        std::string low;
        low.reserve(seg.size());
        for (unsigned char ch : seg) {
            low.push_back(static_cast<char>(std::tolower(ch)));
        }
        if (low == "settings.toml") return false;
        parts.push_back(std::move(low));
    }

    if (parts.empty()) return false;

    /* Reject tracked repository roots */
    static const char *const kTrackedRoots[] = {
        "src", "tests", "profiles", "docs", "host", "packaging",
        "seeds", "patches", "aot", "tools"
    };
    static const char *const kIgnoredRoots[] = {
        "captures", "work", "private", "out", "cache", "traces"
    };

    /* Check if first non-drive component is a tracked root */
    size_t start_idx = 0u;
    if (parts[0].size() == 2u && parts[0][1] == ':') {
        start_idx = 1u;
    }
    if (start_idx < parts.size() &&
        matches_any_str(parts[start_idx], kTrackedRoots,
                        sizeof(kTrackedRoots) / sizeof(kTrackedRoots[0]))) {
        return false;
    }

    /* Require at least one local ignored root segment (captures/work/private/out/...) */
    for (size_t i = start_idx; i < parts.size(); ++i) {
        if (matches_any_str(parts[i], kIgnoredRoots,
                            sizeof(kIgnoredRoots) / sizeof(kIgnoredRoots[0]))) {
            return true;
        }
    }
    return false;
}

uint64_t compute_immutability_hash(const void *data, size_t byte_len) noexcept {
    if (!data || byte_len == 0u) return 0u;
    return fnv1a_update(14695981039346656037ull, data, byte_len);
}

/* =========================================================================
 * Guest Immutability Receipt & Verification
 * ========================================================================= */

TkGuestImmutabilityReceipt capture_guest_immutability_receipt(const TkGuestStateView &view) noexcept {
    TkGuestImmutabilityReceipt r{};
    r.valid = true;
    r.guest_ram_hash   = compute_immutability_hash(view.guest_ram, view.guest_ram_bytes);
    r.saves_hash       = compute_immutability_hash(view.save_memcard, view.save_bytes);
    r.unlocks_hash     = compute_immutability_hash(view.unlocks_state, view.unlocks_bytes);
    r.combat_cam_hash  = compute_immutability_hash(view.combat_camera, view.combat_cam_bytes);
    r.input_queue_hash = compute_immutability_hash(view.input_queue, view.input_queue_bytes);
    return r;
}

TkGuestImmutabilityReport verify_guest_immutability(const TkGuestImmutabilityReceipt &before,
                                                    const TkGuestStateView &after) noexcept {
    TkGuestImmutabilityReport rep{};
    if (!before.valid) {
        rep.all_untouched = true;
        return rep;
    }
    const TkGuestImmutabilityReceipt now = capture_guest_immutability_receipt(after);
    rep.guest_ram_untouched   = (before.guest_ram_hash == now.guest_ram_hash);
    rep.saves_untouched       = (before.saves_hash == now.saves_hash);
    rep.unlocks_untouched     = (before.unlocks_hash == now.unlocks_hash);
    rep.combat_cam_untouched  = (before.combat_cam_hash == now.combat_cam_hash);
    rep.input_queue_untouched = (before.input_queue_hash == now.input_queue_hash);
    rep.all_untouched = rep.guest_ram_untouched &&
                        rep.saves_untouched &&
                        rep.unlocks_untouched &&
                        rep.combat_cam_untouched &&
                        rep.input_queue_untouched;
    return rep;
}

/* =========================================================================
 * Frozen Immutable Snapshot Validation
 * ========================================================================= */

bool TkFrozenSceneSnapshot::is_valid() const noexcept {
    if (width == 0u || height == 0u) return false;
    if (triangles.empty() || materials.empty()) return false;
    const size_t px_count = static_cast<size_t>(width) * static_cast<size_t>(height);
    if (!original_srgb.empty() && original_srgb.size() != px_count) return false;
    if (!ui_linear_rgba.empty() && ui_linear_rgba.size() != px_count) return false;
    if (!bloom_hdr.empty() && bloom_hdr.size() != px_count) return false;
    if (!surface_pixels.empty() && surface_pixels.size() != px_count) return false;
    if (!triangle_meta.empty() && triangle_meta.size() != triangles.size()) return false;
    return true;
}

/* =========================================================================
 * Zero-Dependency Clean PNG & Radiance RGBE HDR Capture Writers
 * ========================================================================= */

bool write_png_rgba8(const std::string &file_path,
                     uint32_t width,
                     uint32_t height,
                     const uint8_t *rgba8,
                     const std::string &metadata_comment,
                     size_t *out_bytes_written,
                     std::string *out_error) {
    if (out_bytes_written) *out_bytes_written = 0u;
    if (out_error) out_error->clear();
    if (file_path.empty() || width == 0u || height == 0u || !rgba8) {
        if (out_error) *out_error = "invalid arguments to write_png_rgba8";
        return false;
    }
    if (!ensure_parent_dir(file_path, out_error)) {
        return false;
    }

    const size_t row_stride = static_cast<size_t>(width) * 4u;
    const size_t raw_size = static_cast<size_t>(height) * (1u + row_stride);
    std::vector<uint8_t> raw;
    raw.reserve(raw_size);
    for (uint32_t y = 0u; y < height; ++y) {
        raw.push_back(0u); /* Filter type 0: None */
        const uint8_t *row = rgba8 + static_cast<size_t>(y) * row_stride;
        raw.insert(raw.end(), row, row + row_stride);
    }

    /* Zlib stream using uncompressed DEFLATE stored blocks (100% RFC-1950/1951 valid). */
    std::vector<uint8_t> zstream;
    zstream.reserve(raw.size() + (raw.size() / 65535u + 1u) * 5u + 6u);
    zstream.push_back(0x78u); /* CMF: deflate, 32K window */
    zstream.push_back(0x01u); /* FLG: no preset dict, check bits (0x7801 % 31 == 0) */

    size_t offset = 0u;
    while (offset < raw.size()) {
        const size_t remain = raw.size() - offset;
        const uint16_t chunk_len = static_cast<uint16_t>(std::min<size_t>(remain, 65535u));
        const bool is_final = (offset + chunk_len >= raw.size());
        zstream.push_back(is_final ? 0x01u : 0x00u);
        zstream.push_back(static_cast<uint8_t>(chunk_len & 0xFFu));
        zstream.push_back(static_cast<uint8_t>((chunk_len >> 8u) & 0xFFu));
        const uint16_t nlen = static_cast<uint16_t>(~chunk_len);
        zstream.push_back(static_cast<uint8_t>(nlen & 0xFFu));
        zstream.push_back(static_cast<uint8_t>((nlen >> 8u) & 0xFFu));
        zstream.insert(zstream.end(), raw.begin() + static_cast<std::ptrdiff_t>(offset),
                       raw.begin() + static_cast<std::ptrdiff_t>(offset + chunk_len));
        offset += chunk_len;
    }
    push_be32(zstream, adler32_compute(raw.data(), raw.size()));

    std::vector<uint8_t> png;
    png.reserve(zstream.size() + 128u);
    static const uint8_t kPngSig[8] = {137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
    png.insert(png.end(), kPngSig, kPngSig + 8);

    std::vector<uint8_t> ihdr;
    ihdr.reserve(13u);
    push_be32(ihdr, width);
    push_be32(ihdr, height);
    ihdr.push_back(8u); /* bit depth */
    ihdr.push_back(6u); /* RGBA */
    ihdr.push_back(0u); /* compression */
    ihdr.push_back(0u); /* filter */
    ihdr.push_back(0u); /* interlace */
    append_png_chunk(png, "IHDR", ihdr.data(), ihdr.size());

    if (!metadata_comment.empty()) {
        std::vector<uint8_t> text_chunk;
        const std::string kw = "Comment";
        text_chunk.insert(text_chunk.end(), kw.begin(), kw.end());
        text_chunk.push_back(0u);
        text_chunk.insert(text_chunk.end(), metadata_comment.begin(), metadata_comment.end());
        append_png_chunk(png, "tEXt", text_chunk.data(), text_chunk.size());
    }

    append_png_chunk(png, "IDAT", zstream.data(), zstream.size());
    append_png_chunk(png, "IEND", nullptr, 0u);

    std::ofstream ofs(file_path, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        if (out_error) *out_error = "failed to open PNG for writing: " + file_path;
        return false;
    }
    ofs.write(reinterpret_cast<const char *>(png.data()), static_cast<std::streamsize>(png.size()));
    ofs.flush();
    if (!ofs.good()) {
        if (out_error) *out_error = "failed writing PNG payload: " + file_path;
        return false;
    }
    if (out_bytes_written) *out_bytes_written = png.size();
    return true;
}

bool write_radiance_hdr(const std::string &file_path,
                        uint32_t width,
                        uint32_t height,
                        const TkPtVec3 *linear_rgb,
                        float exposure_scale,
                        const std::string &metadata_comment,
                        size_t *out_bytes_written,
                        std::string *out_error) {
    if (out_bytes_written) *out_bytes_written = 0u;
    if (out_error) out_error->clear();
    if (file_path.empty() || width == 0u || height == 0u || !linear_rgb) {
        if (out_error) *out_error = "invalid arguments to write_radiance_hdr";
        return false;
    }
    if (!ensure_parent_dir(file_path, out_error)) {
        return false;
    }

    const float exp_val = (std::isfinite(exposure_scale) && exposure_scale > 0.0f)
                              ? exposure_scale
                              : 1.0f;

    std::ostringstream hdr;
    hdr << "#?RADIANCE\n";
    hdr << "# Thrill Kill Remaster Linear HDR Capture\n";
    if (!metadata_comment.empty()) {
        std::string safe_comment = metadata_comment;
        for (char &c : safe_comment) {
            if (c == '\r' || c == '\n') c = ' ';
        }
        hdr << "# " << safe_comment << "\n";
    }
    hdr << "FORMAT=32-bit_rle_rgbe\n";
    char exp_buf[64];
    std::snprintf(exp_buf, sizeof(exp_buf), "EXPOSURE=%.6f\n", static_cast<double>(exp_val));
    hdr << exp_buf;
    hdr << "\n";
    hdr << "-Y " << height << " +X " << width << "\n";

    const std::string header_str = hdr.str();
    std::vector<uint8_t> bytes;
    bytes.reserve(header_str.size() + static_cast<size_t>(width) * height * 4u);
    bytes.insert(bytes.end(), header_str.begin(), header_str.end());

    const bool use_rle = (width >= 8u && width <= 32767u);
    std::vector<uint8_t> chan_r(width), chan_g(width), chan_b(width), chan_e(width);

    for (uint32_t y = 0u; y < height; ++y) {
        const TkPtVec3 *row = linear_rgb + static_cast<size_t>(y) * width;
        if (!use_rle) {
            for (uint32_t x = 0u; x < width; ++x) {
                uint8_t rgbe[4];
                float_rgb_to_rgbe(row[x], rgbe);
                bytes.insert(bytes.end(), rgbe, rgbe + 4);
            }
        } else {
            for (uint32_t x = 0u; x < width; ++x) {
                uint8_t rgbe[4];
                float_rgb_to_rgbe(row[x], rgbe);
                chan_r[x] = rgbe[0];
                chan_g[x] = rgbe[1];
                chan_b[x] = rgbe[2];
                chan_e[x] = rgbe[3];
            }
            bytes.push_back(2u);
            bytes.push_back(2u);
            bytes.push_back(static_cast<uint8_t>((width >> 8u) & 0xFFu));
            bytes.push_back(static_cast<uint8_t>(width & 0xFFu));
            write_hdr_rle_channel(bytes, chan_r.data(), width);
            write_hdr_rle_channel(bytes, chan_g.data(), width);
            write_hdr_rle_channel(bytes, chan_b.data(), width);
            write_hdr_rle_channel(bytes, chan_e.data(), width);
        }
    }

    std::ofstream ofs(file_path, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        if (out_error) *out_error = "failed to open HDR for writing: " + file_path;
        return false;
    }
    ofs.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    ofs.flush();
    if (!ofs.good()) {
        if (out_error) *out_error = "failed writing HDR payload: " + file_path;
        return false;
    }
    if (out_bytes_written) *out_bytes_written = bytes.size();
    return true;
}

/* =========================================================================
 * Part 1: Player Paused Photo Mode (TkPhotoMode)
 * ========================================================================= */

TkPhotoMode::~TkPhotoMode() {
    if (progressive_init_) {
        tk_pt_progressive_destroy(&progressive_);
        progressive_init_ = false;
    }
}

bool TkPhotoMode::enter(const TkFrozenSceneSnapshot &snapshot,
                        uint32_t max_bounces,
                        double target_convergence_tol,
                        const TkGuestStateView *guest_verify) {
    if (!snapshot.is_valid()) return false;
    if (active_) {
        exit(nullptr, nullptr);
    }

    /* Deep copy into immutable internal frozen snapshot (zero guest pointers). */
    snapshot_ = snapshot;
    if (snapshot_.revision_key.empty()) {
        snapshot_.revision_key = kCanonicalRevisionKey;
    }
    if (snapshot_.arena_id.empty()) {
        snapshot_.arena_id = "sewer_of_styx";
    }
    snapshot_.accessibility.hud_inset_pct = clampf(snapshot_.accessibility.hud_inset_pct, 0.0f, 10.0f);
    if (snapshot_.accessibility.max_flash_luma <= 0.05f) {
        snapshot_.accessibility.max_flash_luma = 0.85f;
    }
    if (snapshot_.accessibility.min_hud_contrast_ratio < 1.0f) {
        snapshot_.accessibility.min_hud_contrast_ratio = 4.5f;
    }

    if (guest_verify) {
        guest_receipt_ = capture_guest_immutability_receipt(*guest_verify);
    } else {
        guest_receipt_ = {};
    }

    tk_hdr_negotiate_output(&snapshot_.display_caps, &snapshot_.hdr_request, &hdr_output_);

    max_bounces_ = std::min(std::max(max_bounces, 1u), TK_PT_MAX_BOUNCES);
    target_tol_ = (target_convergence_tol > 0.0) ? target_convergence_tol : 0.01;

    if (!tk_pt_progressive_init(&progressive_, snapshot_.width, snapshot_.height,
                                max_bounces_, target_tol_)) {
        snapshot_ = {};
        return false;
    }
    progressive_init_ = true;

    wipe_mode_ = TkPhotoWipeMode::Off;
    prev_non_sbs_wipe_ = TkPhotoWipeMode::VerticalSplit;
    wipe_pos_ = 0.5f;
    show_wipe_divider_ = true;
    hide_hud_ = false;
    requested_exposure_ev_ = clampf(snapshot_.arena_grade.exposure_ev, -4.0f, 4.0f);

    checkpoints_reached_ = 0u;
    photo_reset_count_ = 0u;
    last_reset_reason_ = TK_PHOTO_RESET_ENTER;
    total_primary_rays_ = 0u;
    total_visibility_rays_ = 0u;
    total_cont_rays_ = 0u;
    resolved_pixels_.assign(static_cast<size_t>(snapshot_.width) * snapshot_.height, TkPtPixelOutput{});
    active_ = true;
    return true;
}

bool TkPhotoMode::exit(const TkGuestStateView *guest_verify,
                       TkGuestImmutabilityReport *out_report) {
    TkGuestImmutabilityReport rep{};
    if (guest_verify && guest_receipt_.valid) {
        rep = verify_guest_immutability(guest_receipt_, *guest_verify);
    }
    if (out_report) {
        *out_report = rep;
    }

    if (progressive_init_) {
        tk_pt_progressive_destroy(&progressive_);
        progressive_init_ = false;
    }
    resolved_pixels_.clear();
    snapshot_ = {};
    guest_receipt_ = {};
    active_ = false;
    wipe_mode_ = TkPhotoWipeMode::Off;
    hide_hud_ = false;
    checkpoints_reached_ = 0u;
    return rep.all_untouched;
}

void TkPhotoMode::reset_progressive_accumulation(uint32_t reason_bits) {
    if (!active_ || !progressive_init_) return;
    tk_pt_progressive_destroy(&progressive_);
    progressive_init_ = tk_pt_progressive_init(&progressive_,
                                               snapshot_.width,
                                               snapshot_.height,
                                               max_bounces_,
                                               target_tol_);
    checkpoints_reached_ = 0u;
    ++photo_reset_count_;
    last_reset_reason_ = reason_bits;
    total_primary_rays_ = 0u;
    total_visibility_rays_ = 0u;
    total_cont_rays_ = 0u;
    resolved_pixels_.assign(static_cast<size_t>(snapshot_.width) * snapshot_.height, TkPtPixelOutput{});
}

bool TkPhotoMode::set_wipe_mode(TkPhotoWipeMode mode) {
    if (!active_) return false;
    if (mode == wipe_mode_) return true;
    if (wipe_mode_ != TkPhotoWipeMode::SideBySide) {
        prev_non_sbs_wipe_ = wipe_mode_;
    }
    wipe_mode_ = mode;
    reset_progressive_accumulation(TK_PHOTO_RESET_WIPE_MODE);
    return true;
}

bool TkPhotoMode::set_wipe_pos(float pos_0_to_1) {
    if (!active_ || !std::isfinite(pos_0_to_1)) return false;
    const float clamped = clampf(pos_0_to_1, 0.0f, 1.0f);
    if (std::fabs(clamped - wipe_pos_) <= 1e-6f) return true;
    wipe_pos_ = clamped;
    reset_progressive_accumulation(TK_PHOTO_RESET_WIPE_POS);
    return true;
}

bool TkPhotoMode::toggle_side_by_side() {
    if (!active_) return false;
    if (wipe_mode_ == TkPhotoWipeMode::SideBySide) {
        return set_wipe_mode(prev_non_sbs_wipe_);
    }
    prev_non_sbs_wipe_ = wipe_mode_;
    wipe_mode_ = TkPhotoWipeMode::SideBySide;
    if (wipe_pos_ <= 0.05f || wipe_pos_ >= 0.95f) {
        wipe_pos_ = 0.5f;
    }
    reset_progressive_accumulation(TK_PHOTO_RESET_WIPE_MODE);
    return true;
}

bool TkPhotoMode::set_show_wipe_divider(bool show) {
    if (!active_) return false;
    show_wipe_divider_ = show;
    return true;
}

bool TkPhotoMode::set_hide_hud(bool hide) {
    if (!active_) return false;
    hide_hud_ = hide;
    return true;
}

bool TkPhotoMode::toggle_hide_hud() {
    if (!active_) return false;
    hide_hud_ = !hide_hud_;
    return true;
}

bool TkPhotoMode::set_exposure_ev(float ev100) {
    if (!active_ || !std::isfinite(ev100)) return false;
    const float clamped = clampf(ev100, -4.0f, 4.0f);
    if (std::fabs(clamped - requested_exposure_ev_) <= 1e-6f) return true;
    requested_exposure_ev_ = clamped;
    reset_progressive_accumulation(TK_PHOTO_RESET_EXPOSURE);
    return true;
}

bool TkPhotoMode::reset_exposure() {
    if (!active_) return false;
    return set_exposure_ev(snapshot_.arena_grade.exposure_ev);
}

float TkPhotoMode::effective_exposure_ev() const noexcept {
    if (!active_) return 0.0f;
    float ev = requested_exposure_ev_;
    if (snapshot_.accessibility.reduce_flashes) {
        const float max_allowed = snapshot_.arena_grade.exposure_ev +
                                  std::max(0.0f, snapshot_.accessibility.max_flash_exposure_boost);
        ev = std::min(ev, max_allowed);
    }
    return ev;
}

TkPtSceneSignature TkPhotoMode::build_scene_signature() const noexcept {
    TkPtSceneSignature sig{};
    uint64_t wipe_sig = 14695981039346656037ull;
    const uint32_t wm = static_cast<uint32_t>(wipe_mode_);
    wipe_sig = fnv1a_update(wipe_sig, &wm, sizeof(wm));
    wipe_sig = fnv1a_update(wipe_sig, &wipe_pos_, sizeof(wipe_pos_));

    sig.snapshot_epoch = snapshot_.snapshot_epoch ^ wipe_sig;
    sig.pose_hash      = snapshot_.pose_hash;
    sig.lighting_hash  = snapshot_.lighting_pack.content_hash ^ snapshot_.lighting_pack.generation;
    sig.particle_hash  = snapshot_.particle_hash;
    sig.material_hash  = compute_immutability_hash(snapshot_.materials.data(),
                                                   snapshot_.materials.size() * sizeof(TkPtMaterial));
    sig.camera_hash    = compute_immutability_hash(&snapshot_.combat_camera, sizeof(snapshot_.combat_camera));
    sig.exposure_ev    = effective_exposure_ev();
    return sig;
}

TkPtScene TkPhotoMode::build_pt_scene_view() const noexcept {
    TkPtScene sc{};
    sc.triangles      = snapshot_.triangles.data();
    sc.triangle_count = static_cast<uint32_t>(snapshot_.triangles.size());
    sc.materials      = snapshot_.materials.data();
    sc.material_count = static_cast<uint32_t>(snapshot_.materials.size());
    sc.sealed_room    = snapshot_.sealed_room;
    sc.allow_sky_env  = snapshot_.allow_sky_env;
    sc.env_radiance   = snapshot_.env_radiance;
    return sc;
}

bool TkPhotoMode::accumulate_samples(uint32_t batch_spp,
                                     TkPhotoConvergenceMetrics *out_metrics) {
    if (!active_ || !progressive_init_ || batch_spp == 0u) return false;

    const TkPtScene pt_scene = build_pt_scene_view();
    const TkPtSceneSignature sig = build_scene_signature();
    const uint32_t prev_ckpt = progressive_.last_checkpoint_spp;

    TkPtTelemetry batch_tel{};
    if (!tk_pt_progressive_accumulate_batch(&progressive_,
                                            &pt_scene,
                                            &snapshot_.combat_camera,
                                            &sig,
                                            batch_spp,
                                            resolved_pixels_.data(),
                                            &batch_tel)) {
        return false;
    }

    total_primary_rays_ += batch_tel.primary_rays;
    total_visibility_rays_ += batch_tel.visibility_rays;
    total_cont_rays_ += batch_tel.continuation_rays;

    if (progressive_.last_checkpoint_spp > prev_ckpt) {
        uint32_t c = std::max(prev_ckpt, kPhotoDefaultMinSpp / 2u);
        while (c * 2u <= progressive_.last_checkpoint_spp) {
            c *= 2u;
            ++checkpoints_reached_;
        }
    }

    if (out_metrics) {
        *out_metrics = convergence_metrics();
    }
    return true;
}

bool TkPhotoMode::accumulate_to_spp(uint32_t target_spp,
                                    uint32_t batch_size,
                                    TkPhotoConvergenceMetrics *out_metrics) {
    if (!active_ || !progressive_init_ || target_spp == 0u) return false;
    const uint32_t step = (batch_size > 0u) ? batch_size : 64u;
    while (progressive_.accum_spp < target_spp) {
        const uint32_t rem = target_spp - progressive_.accum_spp;
        const uint32_t cur_batch = std::min(rem, step);
        if (!accumulate_samples(cur_batch, nullptr)) {
            return false;
        }
    }
    if (out_metrics) {
        *out_metrics = convergence_metrics();
    }
    return true;
}

TkPhotoConvergenceMetrics TkPhotoMode::convergence_metrics() const noexcept {
    TkPhotoConvergenceMetrics m{};
    if (!active_ || !progressive_init_) return m;
    m.accum_spp               = progressive_.accum_spp;
    m.last_checkpoint_spp     = progressive_.last_checkpoint_spp;
    m.next_checkpoint_spp     = progressive_.next_checkpoint_spp;
    m.checkpoints_reached     = checkpoints_reached_;
    m.convergence_delta       = progressive_.convergence_delta;
    m.mean_pixel_variance     = progressive_.mean_pixel_variance;
    m.target_convergence_tol  = progressive_.target_convergence_tol;
    m.converged               = progressive_.converged;
    m.reset_count             = photo_reset_count_;
    m.last_reset_reason       = last_reset_reason_;
    m.total_primary_rays      = total_primary_rays_;
    m.total_visibility_rays   = total_visibility_rays_;
    m.total_continuation_rays = total_cont_rays_;

    if (!resolved_pixels_.empty()) {
        double sum_l = 0.0;
        for (const auto &p : resolved_pixels_) {
            sum_l += static_cast<double>(pt_luma(p.total_radiance));
        }
        m.mean_hdr_luminance = sum_l / static_cast<double>(resolved_pixels_.size());
    }
    return m;
}

bool TkPhotoMode::compose_display_frame(TkPhotoComposedFrame *out_frame,
                                        bool override_hide_divider) const {
    if (!active_ || !out_frame) return false;
    const uint32_t w = snapshot_.width;
    const uint32_t h = snapshot_.height;
    const size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);

    out_frame->width = w;
    out_frame->height = h;
    out_frame->linear_hdr_rgb.assign(count, pt_v3(0.0f, 0.0f, 0.0f));
    out_frame->tonemapped.assign(count, TkTonemapOutputPixel{});
    out_frame->rgba8_srgb.assign(count * 4u, 0u);
    out_frame->hdr_output = hdr_output_;
    out_frame->stats = TkPhotoComposeStats{};
    out_frame->stats.width = w;
    out_frame->stats.height = h;
    out_frame->stats.hud_hidden = hide_hud_;
    out_frame->stats.flash_guard_active = snapshot_.accessibility.reduce_flashes;
    out_frame->stats.preserved_hud_inset_pct = snapshot_.accessibility.hud_inset_pct;

    TkArenaGradePreset grade = snapshot_.arena_grade;
    if (grade.contrast <= 0.0f) grade.contrast = 1.0f;
    if (grade.saturation <= 0.0f) grade.saturation = 1.0f;
    if (grade.tint[0] == 0.0f && grade.tint[1] == 0.0f && grade.tint[2] == 0.0f) {
        grade.tint[0] = 1.0f; grade.tint[1] = 1.0f; grade.tint[2] = 1.0f;
    }
    grade.exposure_ev = effective_exposure_ev();
    out_frame->stats.effective_exposure_ev = grade.exposure_ev;

    const float exp_scale = std::exp2(grade.exposure_ev);
    const bool is_hdr = (hdr_output_.format != TK_OUTPUT_SDR_SRGB);
    const float pw_nits = std::max(hdr_output_.paper_white_nits, 80.0f);
    const float peak_ratio = std::max(hdr_output_.peak_nits / pw_nits, 1.0f);
    const float ui_scale = is_hdr ? (hdr_output_.ui_nits / pw_nits) : 1.0f;
    const float bloom_strength = snapshot_.accessibility.reduce_flashes
                                     ? std::min(grade.bloom_strength, 0.015f)
                                     : grade.bloom_strength;

    const bool draw_divider = show_wipe_divider_ && !override_hide_divider &&
                              wipe_mode_ != TkPhotoWipeMode::Off &&
                              wipe_pos_ > 0.0f && wipe_pos_ < 1.0f;
    const uint32_t div_x = static_cast<uint32_t>(std::lround(wipe_pos_ * static_cast<float>(w)));
    const uint32_t div_y = static_cast<uint32_t>(std::lround(wipe_pos_ * static_cast<float>(h)));
    const uint32_t sbs_split_x = std::max<uint32_t>(
        1u, std::min<uint32_t>(w > 1u ? w - 1u : 1u, div_x));

    auto fetch_original_srgb = [&](uint32_t sx, uint32_t sy) noexcept -> std::array<float, 3> {
        if (snapshot_.original_srgb.empty()) return {0.0f, 0.0f, 0.0f};
        const uint32_t cx = std::min(sx, w - 1u);
        const uint32_t cy = std::min(sy, h - 1u);
        return snapshot_.original_srgb[static_cast<size_t>(cy) * w + cx];
    };

    auto fetch_remaster_hdr = [&](uint32_t sx, uint32_t sy) noexcept -> TkPtVec3 {
        if (resolved_pixels_.empty()) return pt_v3(0.0f, 0.0f, 0.0f);
        const uint32_t cx = std::min(sx, w - 1u);
        const uint32_t cy = std::min(sy, h - 1u);
        return resolved_pixels_[static_cast<size_t>(cy) * w + cx].total_radiance;
    };

    auto fetch_bloom_hdr = [&](uint32_t sx, uint32_t sy) noexcept -> TkPtVec3 {
        if (snapshot_.bloom_hdr.empty()) return pt_v3(0.0f, 0.0f, 0.0f);
        const uint32_t cx = std::min(sx, w - 1u);
        const uint32_t cy = std::min(sy, h - 1u);
        return snapshot_.bloom_hdr[static_cast<size_t>(cy) * w + cx];
    };

    for (uint32_t y = 0u; y < h; ++y) {
        for (uint32_t x = 0u; x < w; ++x) {
            const size_t idx = static_cast<size_t>(y) * w + x;
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(w);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(h);

            bool is_original_side = false;
            bool is_divider_pixel = false;
            uint32_t src_x = x;
            uint32_t src_y = y;

            switch (wipe_mode_) {
                case TkPhotoWipeMode::Off:
                    is_original_side = false;
                    break;
                case TkPhotoWipeMode::VerticalSplit:
                    is_original_side = (u < wipe_pos_);
                    is_divider_pixel = draw_divider && (x == div_x);
                    break;
                case TkPhotoWipeMode::HorizontalSplit:
                    is_original_side = (v < wipe_pos_);
                    is_divider_pixel = draw_divider && (y == div_y);
                    break;
                case TkPhotoWipeMode::SideBySide:
                    if (w <= 1u) {
                        is_original_side = false;
                        src_x = 0u;
                        is_divider_pixel = false;
                    } else if (x < sbs_split_x) {
                        is_original_side = true;
                        const float pane_u = (static_cast<float>(x) + 0.5f) /
                                             static_cast<float>(sbs_split_x);
                        src_x = std::min(w - 1u, static_cast<uint32_t>(std::floor(pane_u * static_cast<float>(w))));
                        is_divider_pixel = draw_divider && (x == sbs_split_x);
                    } else {
                        is_original_side = false;
                        const uint32_t right_w = std::max<uint32_t>(1u, w - sbs_split_x);
                        const float pane_u = (static_cast<float>(x - sbs_split_x) + 0.5f) /
                                             static_cast<float>(right_w);
                        src_x = std::min(w - 1u, static_cast<uint32_t>(std::floor(pane_u * static_cast<float>(w))));
                        is_divider_pixel = draw_divider && (x == sbs_split_x);
                    }
                    break;
            }

            TkTonemapOutputPixel &out = out_frame->tonemapped[idx];
            TkPtVec3 display_lin{};
            TkPtVec3 linear_hdr_out{};

            if (is_original_side) {
                const auto orig = fetch_original_srgb(src_x, src_y);
                display_lin = pt_v3(tk_hdr_srgb_to_linear(orig[0]),
                                    tk_hdr_srgb_to_linear(orig[1]),
                                    tk_hdr_srgb_to_linear(orig[2]));
                linear_hdr_out = display_lin;
                out.from_original_wipe = 1u;
                ++out_frame->stats.original_wipe_pixels;
            } else {
                const TkPtVec3 raw_hdr = fetch_remaster_hdr(src_x, src_y);
                const TkPtVec3 raw_bloom = fetch_bloom_hdr(src_x, src_y);
                TkPtVec3 hdr = pt_v3(std::max(0.0f, raw_hdr.x) * exp_scale * grade.tint[0],
                                     std::max(0.0f, raw_hdr.y) * exp_scale * grade.tint[1],
                                     std::max(0.0f, raw_hdr.z) * exp_scale * grade.tint[2]);
                const TkPtVec3 bloom = photo_soft_knee_bloom(
                    pt_scale(raw_bloom, exp_scale),
                    grade.bloom_threshold,
                    bloom_strength);
                hdr = pt_add(hdr, bloom);

                /* Accessibility flash guard: clamp extreme flash spikes cleanly. */
                bool pixel_flash_clamped = false;
                if (snapshot_.accessibility.reduce_flashes) {
                    const float max_hdr_lum = std::max(snapshot_.accessibility.max_flash_luma * 2.5f, 1.0f);
                    const float cur_lum = pt_luma(hdr);
                    if (cur_lum > max_hdr_lum) {
                        hdr = pt_scale(hdr, max_hdr_lum / cur_lum);
                        pixel_flash_clamped = true;
                    }
                }
                linear_hdr_out = hdr;

                if (!is_hdr) {
                    display_lin = pt_v3(
                        photo_tonemap_sdr_ch(hdr.x, grade.shadow_toe, grade.contrast),
                        photo_tonemap_sdr_ch(hdr.y, grade.shadow_toe, grade.contrast),
                        photo_tonemap_sdr_ch(hdr.z, grade.shadow_toe, grade.contrast));
                } else {
                    display_lin = pt_v3(
                        photo_tonemap_hdr_ch(hdr.x, peak_ratio, grade.shadow_toe, grade.contrast),
                        photo_tonemap_hdr_ch(hdr.y, peak_ratio, grade.shadow_toe, grade.contrast),
                        photo_tonemap_hdr_ch(hdr.z, peak_ratio, grade.shadow_toe, grade.contrast));
                }
                display_lin = photo_apply_saturation(display_lin, grade.saturation);

                if (snapshot_.accessibility.reduce_flashes) {
                    const float cap_luma = snapshot_.accessibility.max_flash_luma;
                    const float dl = pt_luma(display_lin);
                    if (dl > cap_luma && dl > 1e-6f) {
                        display_lin = pt_scale(display_lin, cap_luma / dl);
                        pixel_flash_clamped = true;
                    }
                }
                if (pixel_flash_clamped) {
                    ++out_frame->stats.flash_guard_clamped_pixels;
                }
                ++out_frame->stats.remaster_pixels;
            }

            /* Display-linear HUD compositing (strictly hidden when hide_hud_ == true). */
            if (!hide_hud_ && !snapshot_.ui_linear_rgba.empty()) {
                const auto &ui = snapshot_.ui_linear_rgba[idx];
                const float ui_a = clampf(ui[3], 0.0f, 1.0f);
                if (ui_a > 0.0f) {
                    if (snapshot_.accessibility.high_contrast) {
                        /* Dark contrast backing scrim to protect four-player HUD legibility. */
                        display_lin = pt_scale(display_lin, 0.20f);
                        ++out_frame->stats.high_contrast_boost_pixels;
                    }
                    const TkPtVec3 ui_lin = pt_v3(
                        std::max(0.0f, ui[0]) * ui_scale,
                        std::max(0.0f, ui[1]) * ui_scale,
                        std::max(0.0f, ui[2]) * ui_scale);
                    display_lin = pt_lerp(display_lin, ui_lin, ui_a);
                    out.ui_composited = 1u;
                    ++out_frame->stats.hud_composited_pixels;
                }
            }

            if (is_divider_pixel) {
                display_lin = pt_v3(0.85f * ui_scale, 0.85f * ui_scale, 0.85f * ui_scale);
                ++out_frame->stats.divider_pixels;
            }

            out_frame->linear_hdr_rgb[idx] = linear_hdr_out;
            out.display_linear_rgb[0] = display_lin.x;
            out.display_linear_rgb[1] = display_lin.y;
            out.display_linear_rgb[2] = display_lin.z;

            if (hdr_output_.format == TK_OUTPUT_SDR_SRGB) {
                out.encoded_rgb[0] = tk_hdr_linear_to_srgb(display_lin.x);
                out.encoded_rgb[1] = tk_hdr_linear_to_srgb(display_lin.y);
                out.encoded_rgb[2] = tk_hdr_linear_to_srgb(display_lin.z);
            } else if (hdr_output_.format == TK_OUTPUT_HDR10_PQ) {
                const float lin709_nits[3] = {
                    std::max(0.0f, display_lin.x) * pw_nits + hdr_output_.black_level_nits,
                    std::max(0.0f, display_lin.y) * pw_nits + hdr_output_.black_level_nits,
                    std::max(0.0f, display_lin.z) * pw_nits + hdr_output_.black_level_nits
                };
                float lin2020_nits[3] = {0.0f, 0.0f, 0.0f};
                tk_hdr_rec709_to_rec2020(lin709_nits, lin2020_nits);
                out.encoded_rgb[0] = tk_hdr_linear_to_pq(std::max(0.0f, lin2020_nits[0]));
                out.encoded_rgb[1] = tk_hdr_linear_to_pq(std::max(0.0f, lin2020_nits[1]));
                out.encoded_rgb[2] = tk_hdr_linear_to_pq(std::max(0.0f, lin2020_nits[2]));
            } else {
                const float scrgb_scale = pw_nits / TK_PT_SCRGB_UNIT_NITS;
                out.encoded_rgb[0] = std::max(0.0f, display_lin.x) * scrgb_scale;
                out.encoded_rgb[1] = std::max(0.0f, display_lin.y) * scrgb_scale;
                out.encoded_rgb[2] = std::max(0.0f, display_lin.z) * scrgb_scale;
            }

            /* sRGB RGBA8 representation for PNG capture export. */
            const size_t p4 = idx * 4u;
            out_frame->rgba8_srgb[p4 + 0u] = float_to_u8(tk_hdr_linear_to_srgb(display_lin.x));
            out_frame->rgba8_srgb[p4 + 1u] = float_to_u8(tk_hdr_linear_to_srgb(display_lin.y));
            out_frame->rgba8_srgb[p4 + 2u] = float_to_u8(tk_hdr_linear_to_srgb(display_lin.z));
            out_frame->rgba8_srgb[p4 + 3u] = 255u;
        }
    }

    return true;
}

TkPhotoCaptureResult TkPhotoMode::save_capture(const TkPhotoCaptureRequest &req) const {
    TkPhotoCaptureResult res{};
    if (!active_) {
        res.error_message = "Photo Mode is not active";
        return res;
    }
    if (!req.save_png && !req.save_hdr) {
        res.error_message = "at least one of save_png or save_hdr must be true";
        return res;
    }
    if (!is_safe_ignored_capture_dir(req.captures_root_dir)) {
        res.error_message = "capture directory must be inside a local ignored path (captures/, work/, private/, out/)";
        return res;
    }

    TkPhotoComposedFrame composed;
    if (!compose_display_frame(&composed, !req.include_divider)) {
        res.error_message = "failed to compose Photo Mode frame";
        return res;
    }

    const TkPhotoConvergenceMetrics metrics = convergence_metrics();
    res.captured_spp = metrics.accum_spp;
    res.convergence_delta = metrics.convergence_delta;

    const std::string rev_dir = sanitize_filename_token(snapshot_.revision_key);
    const std::string arena_tok = sanitize_filename_token(snapshot_.arena_id);
    std::string stem = req.filename_stem.empty()
                           ? (arena_tok + "_tick" + std::to_string(snapshot_.guest_tick) +
                              "_spp" + std::to_string(metrics.accum_spp))
                           : sanitize_filename_token(req.filename_stem);

    const std::filesystem::path base_dir = std::filesystem::path(req.captures_root_dir) / rev_dir;
    std::ostringstream meta;
    meta << "revision=" << snapshot_.revision_key
         << " arena=" << snapshot_.arena_id
         << " tick=" << snapshot_.guest_tick
         << " spp=" << metrics.accum_spp
         << " delta=" << metrics.convergence_delta
         << " hide_hud=" << (hide_hud_ ? 1 : 0);

    if (req.save_png) {
        const std::string png_file = (base_dir / (stem + ".png")).string();
        std::string err;
        if (!write_png_rgba8(png_file, composed.width, composed.height,
                             composed.rgba8_srgb.data(), meta.str(),
                             &res.png_bytes_written, &err)) {
            res.error_message = err;
            return res;
        }
        res.png_path = png_file;
    }

    if (req.save_hdr) {
        const std::string hdr_file = (base_dir / (stem + ".hdr")).string();
        std::string err;
        if (!write_radiance_hdr(hdr_file, composed.width, composed.height,
                                composed.linear_hdr_rgb.data(),
                                std::exp2(composed.stats.effective_exposure_ev),
                                meta.str(),
                                &res.hdr_bytes_written, &err)) {
            res.error_message = err;
            return res;
        }
        res.hdr_path = hdr_file;
    }

    res.ok = true;
    return res;
}

/* =========================================================================
 * Part 2: Developer-Only Frozen-Scene Lighting & Seam Inspector
 *         STRICTLY COMPILED ONLY WHEN TK_DEV_INSPECTOR != 0
 * ========================================================================= */

#if TK_DEV_INSPECTOR

const char *dev_solo_view_token(TkDevSoloView view) noexcept {
    switch (view) {
        case TkDevSoloView::None:           return "none";
        case TkDevSoloView::DirectOnly:     return "direct_only";
        case TkDevSoloView::IndirectOnly:   return "indirect_only";
        case TkDevSoloView::SpecularOnly:   return "specular_only";
        case TkDevSoloView::VisibilityOnly: return "visibility_only";
        case TkDevSoloView::Normals:        return "normals";
        case TkDevSoloView::Albedo:         return "albedo";
        case TkDevSoloView::Roughness:      return "roughness";
        case TkDevSoloView::Wireframe:      return "wireframe";
        case TkDevSoloView::IdMask:         return "id_mask";
        case TkDevSoloView::RawNoDenoise:   return "raw_no_denoise";
    }
    return "unknown";
}

bool TkDevInspector::begin_frozen_session(const TkFrozenSceneSnapshot &snapshot,
                                          const TkArenaLightingPack *reviewed_override,
                                          const TkGuestStateView *guest_verify) {
    if (!snapshot.is_valid()) return false;

    snapshot_ = snapshot;
    extracted_base_pack_ = snapshot.lighting_pack;
    reviewed_override_pack_ = reviewed_override ? *reviewed_override : snapshot.lighting_pack;
    working_pack_ = reviewed_override_pack_;

    material_overrides_.clear();
    undo_stack_.clear();
    redo_stack_.clear();
    selected_emitter_id_ = working_pack_.emitters.empty() ? std::string() : working_pack_.emitters[0].id;

    free_camera_enabled_ = false;
    free_camera_ = snapshot_.combat_camera;
    solo_view_ = TkDevSoloView::None;
    id_mask_channel_ = TkDevIdMaskChannel::Combined;
    seam_toggles_ = TkDevSeamToggles{};
    scene_generation_ = 1u;

    if (guest_verify) {
        guest_receipt_ = capture_guest_immutability_receipt(*guest_verify);
    } else {
        guest_receipt_ = {};
    }

    active_ = true;
    return true;
}

bool TkDevInspector::end_frozen_session(const TkGuestStateView *guest_verify,
                                        TkGuestImmutabilityReport *out_report) {
    TkGuestImmutabilityReport rep{};
    if (guest_verify && guest_receipt_.valid) {
        rep = verify_guest_immutability(guest_receipt_, *guest_verify);
    }
    if (out_report) *out_report = rep;

    active_ = false;
    free_camera_enabled_ = false;
    solo_view_ = TkDevSoloView::None;
    seam_toggles_ = TkDevSeamToggles{};
    undo_stack_.clear();
    redo_stack_.clear();
    material_overrides_.clear();
    snapshot_ = {};
    guest_receipt_ = {};
    return rep.all_untouched;
}

/* ---- Frozen-Copy Free Camera ---- */

bool TkDevInspector::set_free_camera_enabled(bool enabled) {
    if (!active_) return false;
    if (free_camera_enabled_ == enabled) return true;
    free_camera_enabled_ = enabled;
    ++scene_generation_;
    return true;
}

bool TkDevInspector::set_free_camera_pose(const TkPtVec3 &position,
                                          float yaw_rad,
                                          float pitch_rad,
                                          float vfov_radians) {
    if (!active_) return false;
    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z) ||
        !std::isfinite(yaw_rad) || !std::isfinite(pitch_rad)) {
        return false;
    }
    const float clamped_pitch = clampf(pitch_rad, -0.49f * kPi, 0.49f * kPi);
    const float cp = std::cos(clamped_pitch);
    const float sp = std::sin(clamped_pitch);
    const float cy = std::cos(yaw_rad);
    const float sy = std::sin(yaw_rad);

    TkPtCamera cam = free_camera_;
    cam.position = position;
    cam.forward = pt_norm(pt_v3(sy * cp, sp, -cy * cp));
    const TkPtVec3 world_up = pt_v3(0.0f, 1.0f, 0.0f);
    cam.right = pt_norm(pt_cross(cam.forward, world_up));
    cam.up = pt_norm(pt_cross(cam.right, cam.forward));
    if (std::isfinite(vfov_radians) && vfov_radians > 0.05f && vfov_radians < 3.0f) {
        cam.vfov_radians = vfov_radians;
    }
    free_camera_ = cam;
    free_camera_enabled_ = true;
    ++scene_generation_;
    return true;
}

bool TkDevInspector::move_free_camera_local(float forward_delta,
                                            float right_delta,
                                            float up_delta) {
    if (!active_) return false;
    if (!std::isfinite(forward_delta) || !std::isfinite(right_delta) || !std::isfinite(up_delta)) {
        return false;
    }
    free_camera_.position = pt_add(
        free_camera_.position,
        pt_add(pt_scale(free_camera_.forward, forward_delta),
               pt_add(pt_scale(free_camera_.right, right_delta),
                      pt_scale(free_camera_.up, up_delta))));
    free_camera_enabled_ = true;
    ++scene_generation_;
    return true;
}

bool TkDevInspector::reset_free_camera_to_combat() {
    if (!active_) return false;
    free_camera_ = snapshot_.combat_camera;
    free_camera_enabled_ = false;
    ++scene_generation_;
    return true;
}

TkPtCamera TkDevInspector::active_camera() const noexcept {
    return free_camera_enabled_ ? free_camera_ : snapshot_.combat_camera;
}

/* ---- Undo / Redo Stack & Light Editing ---- */

void TkDevInspector::push_undo_state(const std::string &label) {
    if (undo_stack_.size() >= kMaxUndoDepth) {
        undo_stack_.erase(undo_stack_.begin());
    }
    UndoSnapshot snap{};
    snap.label = label;
    snap.pack = working_pack_;
    snap.material_overrides = material_overrides_;
    snap.selected_emitter_id = selected_emitter_id_;
    undo_stack_.push_back(std::move(snap));
    redo_stack_.clear();
    working_pack_.generation += 1u;
    ++scene_generation_;
}

TkEmitterDesc *TkDevInspector::find_emitter_mut(const std::string &emitter_id) {
    if (!active_ || emitter_id.empty()) return nullptr;
    for (auto &e : working_pack_.emitters) {
        if (e.id == emitter_id) return &e;
    }
    return nullptr;
}

bool TkDevInspector::add_emitter(const TkEmitterDesc &emitter) {
    if (!active_ || emitter.id.empty()) return false;
    if (!std::isfinite(emitter.intensity) || emitter.intensity < 0.0f) return false;
    if (!std::isfinite(emitter.position.x) || !std::isfinite(emitter.position.y) ||
        !std::isfinite(emitter.position.z)) {
        return false;
    }
    if (find_emitter_mut(emitter.id) != nullptr) return false; /* Unique stable emitter ID */
    push_undo_state("add_emitter:" + emitter.id);
    working_pack_.emitters.push_back(emitter);
    selected_emitter_id_ = emitter.id;
    return true;
}

bool TkDevInspector::remove_emitter(const std::string &emitter_id) {
    if (!active_ || emitter_id.empty()) return false;
    auto it = std::find_if(working_pack_.emitters.begin(), working_pack_.emitters.end(),
                           [&](const TkEmitterDesc &e) { return e.id == emitter_id; });
    if (it == working_pack_.emitters.end()) return false;
    push_undo_state("remove_emitter:" + emitter_id);
    it = std::find_if(working_pack_.emitters.begin(), working_pack_.emitters.end(),
                      [&](const TkEmitterDesc &e) { return e.id == emitter_id; });
    working_pack_.emitters.erase(it);
    if (selected_emitter_id_ == emitter_id) {
        selected_emitter_id_ = working_pack_.emitters.empty()
                                   ? std::string()
                                   : working_pack_.emitters[0].id;
    }
    return true;
}

bool TkDevInspector::select_emitter(const std::string &emitter_id) {
    if (!active_ || !find_emitter_mut(emitter_id)) return false;
    selected_emitter_id_ = emitter_id;
    return true;
}

bool TkDevInspector::move_emitter(const std::string &emitter_id, const TkVec3 &new_position) {
    if (!std::isfinite(new_position.x) || !std::isfinite(new_position.y) ||
        !std::isfinite(new_position.z)) {
        return false;
    }
    if (!find_emitter_mut(emitter_id)) return false;
    push_undo_state("move_emitter:" + emitter_id);
    find_emitter_mut(emitter_id)->position = new_position;
    return true;
}

bool TkDevInspector::set_emitter_direction(const std::string &emitter_id, const TkVec3 &new_direction) {
    if (!std::isfinite(new_direction.x) || !std::isfinite(new_direction.y) ||
        !std::isfinite(new_direction.z)) {
        return false;
    }
    if (!find_emitter_mut(emitter_id)) return false;
    push_undo_state("direction:" + emitter_id);
    find_emitter_mut(emitter_id)->direction = vec3_normalize(new_direction);
    return true;
}

bool TkDevInspector::set_emitter_color(const std::string &emitter_id, const TkVec3 &new_color_rgb) {
    if (!std::isfinite(new_color_rgb.x) || !std::isfinite(new_color_rgb.y) ||
        !std::isfinite(new_color_rgb.z)) {
        return false;
    }
    if (!find_emitter_mut(emitter_id)) return false;
    push_undo_state("color:" + emitter_id);
    find_emitter_mut(emitter_id)->color_rgb = {
        std::max(0.0f, new_color_rgb.x),
        std::max(0.0f, new_color_rgb.y),
        std::max(0.0f, new_color_rgb.z)
    };
    return true;
}

bool TkDevInspector::set_emitter_intensity(const std::string &emitter_id, float new_intensity) {
    if (!std::isfinite(new_intensity) || new_intensity < 0.0f) return false;
    if (!find_emitter_mut(emitter_id)) return false;
    push_undo_state("intensity:" + emitter_id);
    find_emitter_mut(emitter_id)->intensity = new_intensity;
    return true;
}

bool TkDevInspector::set_emitter_extent(const std::string &emitter_id, const TkVec2 &new_extent) {
    if (!std::isfinite(new_extent.x) || !std::isfinite(new_extent.y) ||
        new_extent.x <= 0.0f || new_extent.y <= 0.0f) {
        return false;
    }
    if (!find_emitter_mut(emitter_id)) return false;
    push_undo_state("extent:" + emitter_id);
    find_emitter_mut(emitter_id)->extent = new_extent;
    return true;
}

bool TkDevInspector::set_emitter_falloff(const std::string &emitter_id, float radius, float exponent) {
    if (!std::isfinite(radius) || !std::isfinite(exponent) || radius <= 0.0f || exponent <= 0.0f) {
        return false;
    }
    if (!find_emitter_mut(emitter_id)) return false;
    push_undo_state("falloff:" + emitter_id);
    auto *e = find_emitter_mut(emitter_id);
    e->falloff_radius = radius;
    e->falloff_exponent = exponent;
    return true;
}

bool TkDevInspector::set_emitter_shape(const std::string &emitter_id, TkEmitterType shape) {
    if (!find_emitter_mut(emitter_id)) return false;
    push_undo_state("shape:" + emitter_id);
    find_emitter_mut(emitter_id)->type = shape;
    return true;
}

bool TkDevInspector::set_emitter_bone_attachment(const std::string &emitter_id,
                                                 const std::string &bone_name) {
    if (!find_emitter_mut(emitter_id)) return false;
    push_undo_state("bone_attach:" + emitter_id);
    find_emitter_mut(emitter_id)->bone_attachment = bone_name;
    return true;
}

bool TkDevInspector::set_emitter_affected_layers(const std::string &emitter_id,
                                                 uint32_t layer_mask) {
    if (!find_emitter_mut(emitter_id)) return false;
    push_undo_state("layers:" + emitter_id);
    find_emitter_mut(emitter_id)->affected_layers = layer_mask;
    return true;
}

bool TkDevInspector::set_emitter_casts_shadows(const std::string &emitter_id, bool casts_shadows) {
    if (!find_emitter_mut(emitter_id)) return false;
    push_undo_state("shadows:" + emitter_id);
    find_emitter_mut(emitter_id)->casts_shadows = casts_shadows;
    return true;
}

bool TkDevInspector::set_emitter_time_signal(const std::string &emitter_id,
                                             const TkTimeSignal &signal) {
    if (!find_emitter_mut(emitter_id)) return false;
    push_undo_state("time_signal:" + emitter_id);
    find_emitter_mut(emitter_id)->time_signal = signal;
    return true;
}

bool TkDevInspector::upsert_fog_volume(const TkFogVolumeDesc &fog) {
    if (!active_ || fog.id.empty()) return false;
    push_undo_state("fog:" + fog.id);
    for (auto &f : working_pack_.fog_volumes) {
        if (f.id == fog.id) {
            f = fog;
            return true;
        }
    }
    working_pack_.fog_volumes.push_back(fog);
    return true;
}

bool TkDevInspector::set_colour_grade(const TkColourGradeConfig &grade) {
    if (!active_) return false;
    push_undo_state("colour_grade");
    working_pack_.colour_grade = grade;
    return true;
}

bool TkDevInspector::set_exposure_lock(bool locked) {
    if (!active_) return false;
    push_undo_state(locked ? "exposure_lock:on" : "exposure_lock:off");
    working_pack_.exposure.locked = locked;
    return true;
}

bool TkDevInspector::set_exposure_ev(float ev100) {
    if (!active_ || !std::isfinite(ev100)) return false;
    push_undo_state("exposure_ev");
    const float lo = std::min(working_pack_.exposure.min_ev, -4.0f);
    const float hi = std::max(working_pack_.exposure.max_ev, 4.0f);
    working_pack_.exposure.ev100 = clampf(ev100, lo, hi);
    return true;
}

float TkDevInspector::resolve_effective_exposure(float proposed_auto_ev) const noexcept {
    if (!active_) return proposed_auto_ev;
    if (working_pack_.exposure.locked) {
        return working_pack_.exposure.ev100;
    }
    return clampf(proposed_auto_ev, working_pack_.exposure.min_ev, working_pack_.exposure.max_ev);
}

/* ---- Surface Material Picker & Live Material Overrides ---- */

TkDevSurfacePick TkDevInspector::pick_surface(uint32_t pixel_x, uint32_t pixel_y) const {
    TkDevSurfacePick pick{};
    pick.pixel_x = pixel_x;
    pick.pixel_y = pixel_y;
    if (!active_ || pixel_x >= snapshot_.width || pixel_y >= snapshot_.height) {
        return pick;
    }

    /* Use frozen G-buffer surface record when combat camera is active and provided. */
    if (!free_camera_enabled_ && !snapshot_.surface_pixels.empty()) {
        const size_t idx = static_cast<size_t>(pixel_y) * snapshot_.width + pixel_x;
        const TkFrozenSurfacePixel &sp = snapshot_.surface_pixels[idx];
        if (!sp.covered) {
            return pick;
        }
        pick.hit = true;
        pick.instance_id = sp.instance_id;
        pick.face_id = sp.face_id;
        pick.material_id = sp.material_id;
        pick.limb_id = sp.limb_id;
        pick.vertex_keys[0] = sp.vertex_keys[0];
        pick.vertex_keys[1] = sp.vertex_keys[1];
        pick.vertex_keys[2] = sp.vertex_keys[2];
        pick.world_pos = sp.world_pos;
        pick.geom_normal = sp.geom_normal;
        pick.shading_normal = sp.shading_normal;
        pick.effective_albedo = seam_toggles_.disable_filtering ? sp.albedo_nearest : sp.albedo_filtered;
        pick.effective_roughness = sp.roughness;
        pick.effective_metallic = sp.metallic;
        pick.linear_depth = sp.linear_depth;
        pick.has_valid_pgxp_w = sp.has_valid_pgxp_w;
    } else {
        /* Trace exact geometric ray through active camera against frozen triangles. */
        const TkPtCamera cam = active_camera();
        const TkPtVec3 dir = make_camera_ray_dir(cam, pixel_x, pixel_y,
                                                 snapshot_.width, snapshot_.height);
        const RayTriHit rh = trace_closest_mesh_ray(snapshot_.triangles, snapshot_.materials,
                                                    cam.position, dir);
        if (!rh.hit) {
            return pick;
        }
        const TkPtTriangle &tri = snapshot_.triangles[rh.tri_index];
        pick.hit = true;
        pick.instance_id = tri.instance_id;
        pick.face_id = tri.face_id;
        pick.material_id = tri.material_id;
        pick.world_pos = rh.world_pos;
        pick.geom_normal = rh.geom_normal;
        pick.shading_normal = rh.shade_normal;
        pick.linear_depth = pt_dot(pt_sub(rh.world_pos, cam.position), cam.forward);

        if (snapshot_.triangle_meta.size() == snapshot_.triangles.size()) {
            const TkFrozenTriangleMeta &meta = snapshot_.triangle_meta[rh.tri_index];
            pick.limb_id = meta.limb_id;
            pick.vertex_keys[0] = meta.vertex_keys[0];
            pick.vertex_keys[1] = meta.vertex_keys[1];
            pick.vertex_keys[2] = meta.vertex_keys[2];
            pick.has_valid_pgxp_w = meta.has_valid_pgxp_w;
        }
        if (tri.material_id < snapshot_.materials.size()) {
            const TkPtMaterial &m = snapshot_.materials[tri.material_id];
            pick.effective_albedo = m.albedo;
            pick.effective_roughness = m.roughness;
            pick.effective_metallic = m.metallic;
        }
    }

    if (const TkDevMaterialOverride *ov = find_material_override(pick.material_id)) {
        pick.has_material_override = true;
        if (ov->override_albedo) pick.effective_albedo = ov->albedo;
        if (ov->override_roughness) pick.effective_roughness = ov->roughness;
        if (ov->override_metallic) pick.effective_metallic = ov->metallic;
    }
    return pick;
}

TkDevSeamEdgeComparison TkDevInspector::compare_adjacent_pixels(uint32_t x0, uint32_t y0,
                                                                uint32_t x1, uint32_t y1) const {
    TkDevSeamEdgeComparison cmp{};
    cmp.pixel_a = pick_surface(x0, y0);
    cmp.pixel_b = pick_surface(x1, y1);

    if (!cmp.pixel_a.hit || !cmp.pixel_b.hit) {
        cmp.uncovered_crack_detected = (cmp.pixel_a.hit != cmp.pixel_b.hit);
        cmp.diagnosis = cmp.uncovered_crack_detected
                            ? "uncovered_background_crack_or_silhouette_gap"
                            : "both_pixels_uncovered_background";
        return cmp;
    }

    cmp.different_instances = (cmp.pixel_a.instance_id != cmp.pixel_b.instance_id);
    cmp.different_faces = cmp.different_instances || (cmp.pixel_a.face_id != cmp.pixel_b.face_id);
    cmp.missing_pgxp_w_provenance = (!cmp.pixel_a.has_valid_pgxp_w || !cmp.pixel_b.has_valid_pgxp_w);

    uint32_t shared = 0u;
    for (int i = 0; i < 3; ++i) {
        const uint64_t ka = cmp.pixel_a.vertex_keys[i];
        if (ka == 0u) continue;
        for (int j = 0; j < 3; ++j) {
            if (ka == cmp.pixel_b.vertex_keys[j]) {
                ++shared;
                break;
            }
        }
    }
    cmp.shared_vertex_key_count = shared;

    if (!cmp.different_faces) {
        cmp.diagnosis = "same_face_interior";
    } else if (cmp.missing_pgxp_w_provenance) {
        cmp.diagnosis = "mixed_precision_missing_pgxp_w";
    } else if (cmp.different_instances) {
        cmp.diagnosis = "distinct_instances_silhouette_or_joint";
    } else if (shared >= 2u) {
        cmp.diagnosis = "shared_edge_endpoints_check_uv_filtering_or_palette";
    } else {
        cmp.diagnosis = "unshared_vertex_endpoints_possible_crack_or_t_junction";
    }
    return cmp;
}

bool TkDevInspector::set_material_override(uint32_t material_id,
                                           const TkDevMaterialOverride &override_desc) {
    if (!active_ || material_id >= snapshot_.materials.size()) return false;
    push_undo_state("material_override:" + std::to_string(material_id));
    TkDevMaterialOverride clean = override_desc;
    clean.albedo.x = clampf(clean.albedo.x, 0.0f, 1.0f);
    clean.albedo.y = clampf(clean.albedo.y, 0.0f, 1.0f);
    clean.albedo.z = clampf(clean.albedo.z, 0.0f, 1.0f);
    clean.roughness = clampf(clean.roughness, 0.02f, 1.0f);
    clean.metallic = clampf(clean.metallic, 0.0f, 1.0f);
    clean.blood_wetness = clampf(clean.blood_wetness, 0.0f, 1.0f);
    clean.emission.x = std::max(0.0f, clean.emission.x);
    clean.emission.y = std::max(0.0f, clean.emission.y);
    clean.emission.z = std::max(0.0f, clean.emission.z);
    material_overrides_[material_id] = clean;
    return true;
}

bool TkDevInspector::clear_material_override(uint32_t material_id) {
    if (!active_ || material_overrides_.find(material_id) == material_overrides_.end()) {
        return false;
    }
    push_undo_state("clear_material_override:" + std::to_string(material_id));
    material_overrides_.erase(material_id);
    return true;
}

const TkDevMaterialOverride *TkDevInspector::find_material_override(
    uint32_t material_id) const noexcept {
    auto it = material_overrides_.find(material_id);
    return (it != material_overrides_.end()) ? &it->second : nullptr;
}

std::string TkDevInspector::peek_undo_label() const {
    return undo_stack_.empty() ? std::string() : undo_stack_.back().label;
}

std::string TkDevInspector::peek_redo_label() const {
    return redo_stack_.empty() ? std::string() : redo_stack_.back().label;
}

bool TkDevInspector::undo() {
    if (!active_ || undo_stack_.empty()) return false;
    const uint64_t next_pack_gen = working_pack_.generation + 1u;
    UndoSnapshot cur{};
    cur.label = undo_stack_.back().label;
    cur.pack = working_pack_;
    cur.material_overrides = material_overrides_;
    cur.selected_emitter_id = selected_emitter_id_;
    redo_stack_.push_back(std::move(cur));

    const UndoSnapshot &prev = undo_stack_.back();
    working_pack_ = prev.pack;
    material_overrides_ = prev.material_overrides;
    selected_emitter_id_ = prev.selected_emitter_id;
    undo_stack_.pop_back();

    working_pack_.generation = next_pack_gen;
    ++scene_generation_;
    return true;
}

bool TkDevInspector::redo() {
    if (!active_ || redo_stack_.empty()) return false;
    const uint64_t next_pack_gen = working_pack_.generation + 1u;
    UndoSnapshot cur{};
    cur.label = redo_stack_.back().label;
    cur.pack = working_pack_;
    cur.material_overrides = material_overrides_;
    cur.selected_emitter_id = selected_emitter_id_;
    undo_stack_.push_back(std::move(cur));

    const UndoSnapshot &next = redo_stack_.back();
    working_pack_ = next.pack;
    material_overrides_ = next.material_overrides;
    selected_emitter_id_ = next.selected_emitter_id;
    redo_stack_.pop_back();

    working_pack_.generation = next_pack_gen;
    ++scene_generation_;
    return true;
}

/* ---- Solo Views & M3 Seam-Isolation Toggles ---- */

bool TkDevInspector::set_solo_view(TkDevSoloView view) {
    if (!active_) return false;
    if (solo_view_ != view) {
        solo_view_ = view;
        ++scene_generation_;
    }
    return true;
}

bool TkDevInspector::set_id_mask_channel(TkDevIdMaskChannel ch) {
    if (!active_) return false;
    if (id_mask_channel_ != ch) {
        id_mask_channel_ = ch;
        ++scene_generation_;
    }
    return true;
}

bool TkDevInspector::set_seam_toggles(const TkDevSeamToggles &toggles) {
    if (!active_) return false;
    seam_toggles_ = toggles;
    ++scene_generation_;
    return true;
}

bool TkDevInspector::set_disable_filtering(bool disable) {
    if (!active_) return false;
    seam_toggles_.disable_filtering = disable;
    ++scene_generation_;
    return true;
}

bool TkDevInspector::set_disable_perspective(bool disable) {
    if (!active_) return false;
    seam_toggles_.disable_perspective = disable;
    ++scene_generation_;
    return true;
}

bool TkDevInspector::set_disable_position_correction(bool disable) {
    if (!active_) return false;
    seam_toggles_.disable_position_correction = disable;
    ++scene_generation_;
    return true;
}

bool TkDevInspector::set_impossible_bg_color(bool enable) {
    if (!active_) return false;
    seam_toggles_.impossible_bg_color = enable;
    ++scene_generation_;
    return true;
}

bool TkDevInspector::set_flat_solid_color(bool enable) {
    if (!active_) return false;
    seam_toggles_.flat_solid_color = enable;
    ++scene_generation_;
    return true;
}

/* ---- Effective Frozen Scene Assembly & Diagnostic Render ---- */

void TkDevInspector::build_effective_scene(std::vector<TkPtTriangle> &out_tris,
                                           std::vector<TkPtMaterial> &out_mats) const {
    out_tris = snapshot_.triangles;
    out_mats = snapshot_.materials;

    for (const auto &kv : material_overrides_) {
        if (kv.first >= out_mats.size()) continue;
        TkPtMaterial &m = out_mats[kv.first];
        const TkDevMaterialOverride &ov = kv.second;
        if (ov.override_albedo) m.albedo = ov.albedo;
        if (ov.override_roughness) m.roughness = ov.roughness;
        if (ov.override_metallic) m.metallic = ov.metallic;
        if (ov.override_wetness) m.blood_wetness = ov.blood_wetness;
        if (ov.override_emission) m.emission = ov.emission;
    }

    if (seam_toggles_.flat_solid_color) {
        for (auto &m : out_mats) {
            if (pt_luma(m.emission) <= 1e-6f) {
                m.albedo = pt_v3(0.5f, 0.5f, 0.5f);
            }
        }
    }

    /* Materialize authored local-experiment emitters as area-light quads in the frozen PT copy. */
    uint32_t emitter_face_base = 900000u;
    for (uint32_t i = 0u; i < working_pack_.emitters.size(); ++i) {
        const TkEmitterDesc &em = working_pack_.emitters[i];
        if (em.intensity <= 0.0f) continue;

        TkPtMaterial em_mat{};
        em_mat.albedo = pt_v3(0.0f, 0.0f, 0.0f);
        em_mat.emission = pt_v3(em.color_rgb.x * em.intensity,
                                em.color_rgb.y * em.intensity,
                                em.color_rgb.z * em.intensity);
        em_mat.roughness = 1.0f;
        em_mat.metallic = 0.0f;
        em_mat.ior = 1.5f;
        em_mat.flags = TK_PT_MAT_TWO_SIDED;

        const uint32_t mat_id = static_cast<uint32_t>(out_mats.size());
        out_mats.push_back(em_mat);

        const TkPtVec3 center = pt_v3(em.position.x, em.position.y, em.position.z);
        const TkPtVec3 dir = pt_norm(pt_v3(em.direction.x, em.direction.y, em.direction.z));
        TkPtVec3 u_axis{}, v_axis{};
        build_ortho_basis(dir, u_axis, v_axis);
        const float hx = 0.5f * std::max(em.extent.x, 0.15f);
        const float hy = 0.5f * std::max(em.extent.y, 0.15f);

        const TkPtVec3 p0 = pt_add(center, pt_add(pt_scale(u_axis, -hx), pt_scale(v_axis, -hy)));
        const TkPtVec3 p1 = pt_add(center, pt_add(pt_scale(u_axis,  hx), pt_scale(v_axis, -hy)));
        const TkPtVec3 p2 = pt_add(center, pt_add(pt_scale(u_axis,  hx), pt_scale(v_axis,  hy)));
        const TkPtVec3 p3 = pt_add(center, pt_add(pt_scale(u_axis, -hx), pt_scale(v_axis,  hy)));

        TkPtTriangle t0{};
        t0.v0 = p0; t0.v1 = p1; t0.v2 = p2;
        t0.n0 = dir; t0.n1 = dir; t0.n2 = dir;
        t0.material_id = mat_id;
        t0.instance_id = 0xE0000000u + i;
        t0.face_id = emitter_face_base++;

        TkPtTriangle t1{};
        t1.v0 = p0; t1.v1 = p2; t1.v2 = p3;
        t1.n0 = dir; t1.n1 = dir; t1.n2 = dir;
        t1.material_id = mat_id;
        t1.instance_id = 0xE0000000u + i;
        t1.face_id = emitter_face_base++;

        out_tris.push_back(t0);
        out_tris.push_back(t1);
    }
}

bool TkDevInspector::render_diagnostic_frame(TkDevRenderOutput *out_frame, uint32_t spp) const {
    if (!active_ || !out_frame) return false;
    const uint32_t w = snapshot_.width;
    const uint32_t h = snapshot_.height;
    const size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);

    out_frame->width = w;
    out_frame->height = h;
    out_frame->solo_view = solo_view_;
    out_frame->seam_toggles = seam_toggles_;
    out_frame->free_camera_used = free_camera_enabled_;
    out_frame->denoiser_bypassed = (solo_view_ == TkDevSoloView::RawNoDenoise);
    out_frame->active_filter_is_nearest = seam_toggles_.disable_filtering;
    out_frame->perspective_correction_active = !seam_toggles_.disable_perspective;
    out_frame->position_correction_active = !seam_toggles_.disable_position_correction;
    out_frame->effective_exposure_ev = resolve_effective_exposure(snapshot_.arena_grade.exposure_ev);
    out_frame->uncovered_pixel_count = 0u;
    out_frame->wireframe_edge_pixel_count = 0u;
    out_frame->scene_generation = scene_generation_;
    out_frame->linear_rgb.assign(count, pt_v3(0.0f, 0.0f, 0.0f));
    out_frame->rgba8_srgb.assign(count * 4u, 0u);

    std::vector<TkPtTriangle> eff_tris;
    std::vector<TkPtMaterial> eff_mats;
    build_effective_scene(eff_tris, eff_mats);

    const TkPtCamera cam = active_camera();
    const TkPtVec3 bg_rgb = seam_toggles_.impossible_bg_color
                                ? seam_toggles_.impossible_bg_rgb
                                : pt_v3(0.0f, 0.0f, 0.0f);

    const bool is_geom_solo =
        (solo_view_ == TkDevSoloView::Normals ||
         solo_view_ == TkDevSoloView::Albedo ||
         solo_view_ == TkDevSoloView::Roughness ||
         solo_view_ == TkDevSoloView::Wireframe ||
         solo_view_ == TkDevSoloView::IdMask);

    std::vector<RasterHitPixel> raster_hits;
    const bool need_raster = is_geom_solo ||
                             seam_toggles_.disable_filtering ||
                             seam_toggles_.disable_perspective ||
                             seam_toggles_.disable_position_correction ||
                             seam_toggles_.flat_solid_color;
    if (need_raster) {
        rasterize_frozen_primary(snapshot_, snapshot_.triangles, eff_mats, cam, seam_toggles_, raster_hits);
    }

    std::vector<TkPtPixelOutput> pt_pixels;
    if (!is_geom_solo) {
        TkPtScene pt_scene{};
        pt_scene.triangles = eff_tris.data();
        pt_scene.triangle_count = static_cast<uint32_t>(eff_tris.size());
        pt_scene.materials = eff_mats.data();
        pt_scene.material_count = static_cast<uint32_t>(eff_mats.size());
        pt_scene.sealed_room = snapshot_.sealed_room;
        pt_scene.allow_sky_env = snapshot_.allow_sky_env;
        pt_scene.env_radiance = snapshot_.env_radiance;

        TkPtConfig cfg{};
        tk_pt_config_default(&cfg,
                             (solo_view_ == TkDevSoloView::RawNoDenoise)
                                 ? TK_PT_MODE_PROGRESSIVE_REF
                                 : TK_PT_MODE_FULL_PT);
        cfg.spp = std::max(spp, 1u);
        cfg.denoiser = TK_PT_DENOISER_NONE;
        if (solo_view_ == TkDevSoloView::RawNoDenoise) {
            cfg.radiance_clamp = 0.0f;
            cfg.max_bounces = 4u;
        } else if (solo_view_ == TkDevSoloView::DirectOnly ||
                   solo_view_ == TkDevSoloView::VisibilityOnly) {
            cfg.max_bounces = 1u;
        } else {
            cfg.max_bounces = 3u;
        }

        pt_pixels.resize(count);
        if (!tk_pt_render_frame(&pt_scene, &cam, &cfg, w, h, nullptr, pt_pixels.data(), nullptr)) {
            return false;
        }
    }

    const float exp_scale = std::exp2(out_frame->effective_exposure_ev);

    for (size_t i = 0u; i < count; ++i) {
        TkPtVec3 rgb = bg_rgb;
        bool covered = false;

        if (is_geom_solo) {
            const RasterHitPixel &rh = raster_hits[i];
            covered = rh.covered;
            if (!covered) {
                ++out_frame->uncovered_pixel_count;
                rgb = bg_rgb;
            } else {
                switch (solo_view_) {
                    case TkDevSoloView::Normals:
                        rgb = pt_v3(0.5f * rh.shade_normal.x + 0.5f,
                                    0.5f * rh.shade_normal.y + 0.5f,
                                    0.5f * rh.shade_normal.z + 0.5f);
                        break;
                    case TkDevSoloView::Albedo:
                        rgb = rh.albedo;
                        break;
                    case TkDevSoloView::Roughness:
                        rgb = pt_v3(rh.roughness, rh.roughness, rh.roughness);
                        break;
                    case TkDevSoloView::Wireframe:
                        if (rh.min_bary < 0.08f) {
                            rgb = pt_v3(0.0f, 1.0f, 1.0f);
                            ++out_frame->wireframe_edge_pixel_count;
                        } else {
                            rgb = pt_v3(0.10f, 0.10f, 0.12f);
                        }
                        break;
                    case TkDevSoloView::IdMask: {
                        uint64_t key = 0u;
                        switch (id_mask_channel_) {
                            case TkDevIdMaskChannel::InstanceId:
                                key = rh.instance_id + 1u;
                                break;
                            case TkDevIdMaskChannel::FaceId:
                                key = static_cast<uint64_t>(rh.face_id) + 1u;
                                break;
                            case TkDevIdMaskChannel::MaterialId:
                                key = static_cast<uint64_t>(rh.material_id) + 1u;
                                break;
                            case TkDevIdMaskChannel::Combined:
                            default:
                                key = (rh.instance_id * 1000003ull) ^
                                      (static_cast<uint64_t>(rh.face_id) * 9176ull) ^
                                      (static_cast<uint64_t>(rh.material_id) + 17ull);
                                break;
                        }
                        rgb = hash_id_to_vivid_rgb(key);
                        break;
                    }
                    default:
                        break;
                }
            }
        } else {
            const TkPtPixelOutput &px = pt_pixels[i];
            covered = (px.hit_valid != 0u);
            if (need_raster && seam_toggles_.disable_position_correction) {
                covered = raster_hits[i].covered;
            }
            if (!covered) {
                ++out_frame->uncovered_pixel_count;
                rgb = bg_rgb;
            } else {
                switch (solo_view_) {
                    case TkDevSoloView::DirectOnly:
                        rgb = px.direct_radiance;
                        break;
                    case TkDevSoloView::IndirectOnly:
                        rgb = px.indirect_radiance;
                        break;
                    case TkDevSoloView::SpecularOnly:
                        rgb = pt_mul(px.demod_specular, px.albedo_specular);
                        break;
                    case TkDevSoloView::VisibilityOnly: {
                        const float vis = ((px.visibility_bits & 1u) != 0u) ? 1.0f : 0.0f;
                        rgb = pt_v3(vis, vis, vis);
                        break;
                    }
                    case TkDevSoloView::RawNoDenoise:
                        rgb = px.total_radiance;
                        break;
                    case TkDevSoloView::None:
                    default:
                        rgb = px.total_radiance;
                        if (need_raster && raster_hits[i].covered) {
                            /* Reflect texture filter / perspective / flat-color seam toggle in shaded view. */
                            const TkPtVec3 base_a = pt_v3(
                                std::max(px.albedo_diffuse.x, 0.03f),
                                std::max(px.albedo_diffuse.y, 0.03f),
                                std::max(px.albedo_diffuse.z, 0.03f));
                            const TkPtVec3 scale = pt_v3(
                                raster_hits[i].albedo.x / base_a.x,
                                raster_hits[i].albedo.y / base_a.y,
                                raster_hits[i].albedo.z / base_a.z);
                            rgb = pt_mul(rgb, scale);
                        }
                        break;
                }
            }
        }

        out_frame->linear_rgb[i] = rgb;

        /* Display-encoded sRGB8 preview (preserve diagnostic views un-tonemapped when normalized). */
        TkPtVec3 enc = rgb;
        if (!is_geom_solo && solo_view_ != TkDevSoloView::VisibilityOnly && covered) {
            enc = pt_v3(photo_tonemap_sdr_ch(rgb.x * exp_scale, 0.0f, 1.0f),
                        photo_tonemap_sdr_ch(rgb.y * exp_scale, 0.0f, 1.0f),
                        photo_tonemap_sdr_ch(rgb.z * exp_scale, 0.0f, 1.0f));
        }
        const size_t p4 = i * 4u;
        out_frame->rgba8_srgb[p4 + 0u] = float_to_u8(tk_hdr_linear_to_srgb(enc.x));
        out_frame->rgba8_srgb[p4 + 1u] = float_to_u8(tk_hdr_linear_to_srgb(enc.y));
        out_frame->rgba8_srgb[p4 + 2u] = float_to_u8(tk_hdr_linear_to_srgb(enc.z));
        out_frame->rgba8_srgb[p4 + 3u] = 255u;
    }

    return true;
}

std::vector<TkInspectorDiffEntry> TkDevInspector::compute_diff_vs_base() const {
    if (!active_) return {};
    return compute_pack_diff(extracted_base_pack_, working_pack_);
}

std::vector<TkInspectorDiffEntry> TkDevInspector::compute_diff_vs_reviewed() const {
    if (!active_) return {};
    return compute_pack_diff(reviewed_override_pack_, working_pack_);
}

bool TkDevInspector::export_local_experiment_summary(const std::string &output_path,
                                                     std::string *out_error) const {
    if (out_error) out_error->clear();
    if (!active_) {
        if (out_error) *out_error = "developer inspector session is not active";
        return false;
    }
    const std::filesystem::path p(output_path);
    const std::string fname = trim_lower_str(p.filename().string());
    if (fname == "settings.toml" || !is_safe_ignored_capture_dir(p.parent_path().string())) {
        if (out_error) {
            *out_error = "developer experiments must NEVER write to settings.toml or tracked directories";
        }
        return false;
    }
    if (!ensure_parent_dir(output_path, out_error)) {
        return false;
    }

    std::ofstream ofs(output_path, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        if (out_error) *out_error = "failed to open experiment output: " + output_path;
        return false;
    }
    const auto diffs = compute_diff_vs_base();
    ofs << "{\n";
    ofs << "  \"developer_experiment_only\": true,\n";
    ofs << "  \"revision_key\": \"" << snapshot_.revision_key << "\",\n";
    ofs << "  \"arena_id\": \"" << snapshot_.arena_id << "\",\n";
    ofs << "  \"emitter_count\": " << working_pack_.emitters.size() << ",\n";
    ofs << "  \"exposure_locked\": " << (working_pack_.exposure.locked ? "true" : "false") << ",\n";
    ofs << "  \"exposure_ev100\": " << fmt_float_short(working_pack_.exposure.ev100) << ",\n";
    ofs << "  \"diff_count\": " << diffs.size() << "\n";
    ofs << "}\n";
    ofs.flush();
    return ofs.good();
}

#endif /* TK_DEV_INSPECTOR */

} // namespace tk::remaster
