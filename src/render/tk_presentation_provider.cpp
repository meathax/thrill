/*
 * tk_presentation_provider.cpp — Thrill Kill (1998-10-13 USA Full Uncensored,
 *                                tk-us-19981013-uncensored) Live Runtime
 *                                Motion & Uncapped Presentation Provider
 */

#include "../remaster/tk_effects_live.h"
#include "../remaster/tk_light_live.h"
#include "../remaster/tk_frame_tag.h"
#include "../title/tk_match_profile.h"
#include "../remaster/tk_gore_live.h"
#include "tk_presentation_provider.h"
#include "tk_screen_list.h"
#include "tk_wide_walls.h"

#include "cpu_state.h"
#include "gpu.h"
#include "gpu_gl_renderer.h"
#include "gpu_render.h"
#include "mdec.h"
#include "mod_plugins.h"
#include "pgxp.h"
#include "../title/psx_title_shadow.h"
#include "../../psxrecomp/runtime/src/gpu_uv.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

extern "C" int gte_precision_load_word(uint32_t addr, uint32_t packed, int32_t *x, int32_t *y, uint16_t *sz);

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kVramW = 1024;
constexpr int kVramH = 512;
constexpr uint32_t kHitStopMaxVBlanks = 12u;

inline uint64_t steady_now_ns() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

inline double clamp01(double v) {
    if (!std::isfinite(v) || v <= 0.0) return 0.0;
    if (v >= 1.0) return 1.0;
    return v;
}

inline uint64_t fnv1a_init() { return 14695981039346656037ull; }

inline void fnv1a_mix_bytes(uint64_t &h, const void *data, size_t len) {
    const auto *p = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint64_t>(p[i]);
        h *= 1099511628211ull;
    }
}

template <typename T>
inline void fnv1a_mix(uint64_t &h, const T &val) {
    if constexpr (sizeof(T) <= 8u) {      /* thousands a frame, only ever compared here: a word at a time */
        uint64_t w = 0;
        std::memcpy(&w, &val, sizeof(T));
        h = (h ^ w) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 32;
    } else {
        fnv1a_mix_bytes(h, &val, sizeof(T));
    }
}

inline void fnv1a_mix_double(uint64_t &h, double v) {
    /* Normalize -0.0 to +0.0 and quantize sub-1e-6 noise for stable hashing. */
    const double q = std::isfinite(v) ? v * 1024.0 : 0.0;
    const int64_t iv = static_cast<int64_t>(q < 0 ? q - .5 : q + .5);
    fnv1a_mix(h, iv);
}

inline uint16_t sanitize_texpage(uint16_t tp) {
    tp = static_cast<uint16_t>(tp & 0x1FFu);
    if (((tp >> 7) & 3u) == 3u) {
        tp = static_cast<uint16_t>((tp & ~0x180u) | 0x100u);
    }
    return tp;
}

inline int16_t clamp_i16(int v, int lo, int hi) {
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return static_cast<int16_t>(v);
}

inline bool is_kill_overlay(uint32_t ovl_id) {
    return ovl_id >= TK_OVERLAY_ID_KILL_MIN && ovl_id <= TK_OVERLAY_ID_KILL_MAX;
}

inline bool valid_ram_addr(uint32_t addr, uint32_t bytes, uint32_t align) {
    if (align > 1u && (addr & (align - 1u)) != 0u) return false;
    const uint32_t p = addr & 0x1FFFFFFFu;
    return (p < 0x200000u && bytes <= 0x200000u - p) ||
           (p >= 0x1F800000u && p < 0x1F800400u && bytes <= 0x1F800400u - p);
}

/* =========================================================================
 * 3x3 Matrix, Polar Decomposition & Quaternion Helpers
 * ========================================================================= */

double mat3_det(const double m[9]) {
    return m[0] * (m[4] * m[8] - m[5] * m[7]) -
           m[1] * (m[3] * m[8] - m[5] * m[6]) +
           m[2] * (m[3] * m[7] - m[4] * m[6]);
}

bool mat3_invert(const double m[9], double inv[9]) {
    const double c00 = m[4] * m[8] - m[5] * m[7];
    const double c01 = m[5] * m[6] - m[3] * m[8];
    const double c02 = m[3] * m[7] - m[4] * m[6];
    const double det = m[0] * c00 + m[1] * c01 + m[2] * c02;
    if (!std::isfinite(det) || std::fabs(det) < 1e-12) return false;
    const double inv_det = 1.0 / det;
    inv[0] = c00 * inv_det;
    inv[1] = (m[2] * m[7] - m[1] * m[8]) * inv_det;
    inv[2] = (m[1] * m[5] - m[2] * m[4]) * inv_det;
    inv[3] = c01 * inv_det;
    inv[4] = (m[0] * m[8] - m[2] * m[6]) * inv_det;
    inv[5] = (m[2] * m[3] - m[0] * m[5]) * inv_det;
    inv[6] = c02 * inv_det;
    inv[7] = (m[1] * m[6] - m[0] * m[7]) * inv_det;
    inv[8] = (m[0] * m[4] - m[1] * m[3]) * inv_det;
    for (int i = 0; i < 9; ++i) {
        if (!std::isfinite(inv[i])) return false;
    }
    return true;
}

void mat3_mul(const double a[9], const double b[9], double out[9]) {
    double tmp[9];
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            tmp[r * 3 + c] = a[r * 3 + 0] * b[0 * 3 + c] +
                             a[r * 3 + 1] * b[1 * 3 + c] +
                             a[r * 3 + 2] * b[2 * 3 + c];
        }
    }
    std::memcpy(out, tmp, sizeof(tmp));
}

void mat3_transpose(const double m[9], double out[9]) {
    double tmp[9] = {
        m[0], m[3], m[6],
        m[1], m[4], m[7],
        m[2], m[5], m[8]
    };
    std::memcpy(out, tmp, sizeof(tmp));
}

/* Polar decomposition via Newton-Schulz iteration: extracts nearest proper
 * orthonormal rotation Q (det = +1) from a well-conditioned 3x3 matrix. */
bool mat3_polar_ortho(const double m[9], double q_out[9]) {
    for (int i = 0; i < 9; ++i) {
        if (!std::isfinite(m[i])) return false;
    }
    double q[9];
    /* Pre-normalize columns to bring spectral radius near 1. */
    for (int col = 0; col < 3; ++col) {
        const double len = std::hypot(std::hypot(m[col], m[3 + col]), m[6 + col]);
        if (!std::isfinite(len) || len < 1e-9) return false;
        q[0 + col] = m[0 + col] / len;
        q[3 + col] = m[3 + col] / len;
        q[6 + col] = m[6 + col] / len;
    }
    if (mat3_det(q) <= 1e-6) return false;

    for (int iter = 0; iter < 12; ++iter) {
        double qt[9], qtq[9], corr[9], next[9];
        mat3_transpose(q, qt);
        mat3_mul(qt, q, qtq);
        double max_err = 0.0;
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) {
                const double eye = (r == c) ? 1.0 : 0.0;
                const double err = std::fabs(qtq[r * 3 + c] - eye);
                if (err > max_err) max_err = err;
                corr[r * 3 + c] = 0.5 * (3.0 * eye - qtq[r * 3 + c]);
            }
        }
        if (max_err < 1e-12) break;
        mat3_mul(q, corr, next);
        std::memcpy(q, next, sizeof(q));
    }

    const double det = mat3_det(q);
    if (!std::isfinite(det) || det < 0.99 || det > 1.01) return false;
    std::memcpy(q_out, q, sizeof(q));
    return true;
}

inline TkQuat quat_from_pose(const PsxPresentationPose &pose) {
    TkQuat q{pose.rotation[0], pose.rotation[1], pose.rotation[2], pose.rotation[3]};
    TkQuat u{};
    return tk_quat_normalize(q, &u) ? u : tk_quat_identity();
}

inline void pose_set_quat(PsxPresentationPose &pose, const TkQuat &q) {
    TkQuat u{};
    if (!tk_quat_normalize(q, &u)) u = tk_quat_identity();
    pose.rotation[0] = u.w;
    pose.rotation[1] = u.x;
    pose.rotation[2] = u.y;
    pose.rotation[3] = u.z;
}

PsxPresentationPose pose_identity() {
    PsxPresentationPose p{};
    p.rotation[0] = 1.0;
    p.scale[0] = p.scale[1] = p.scale[2] = 1.0;
    return p;
}

PsxPresentationPose pose_mix_slerp(const PsxPresentationPose &a,
                                   const PsxPresentationPose &b,
                                   double alpha) {
    if (alpha <= 0.0) return a;
    if (alpha >= 1.0) return b;
    PsxPresentationPose out{};
    const double inv = 1.0 - alpha;
    for (int i = 0; i < 3; ++i) {
        out.position[i] = a.position[i] * inv + b.position[i] * alpha;
        out.scale[i] = a.scale[i] * inv + b.scale[i] * alpha;
    }
    const TkQuat qa = quat_from_pose(a);
    const TkQuat qb = quat_from_pose(b);
    pose_set_quat(out, tk_quat_slerp(qa, qb, alpha));
    return out;
}

void pose_transform_local_to_world(const PsxPresentationPose &pose,
                                   const double local[3],
                                   double world[3]) {
    const TkVec3 scaled{
        local[0] * pose.scale[0],
        local[1] * pose.scale[1],
        local[2] * pose.scale[2]
    };
    const TkVec3 rot = tk_quat_rotate_vec3(quat_from_pose(pose), scaled);
    world[0] = rot.x + pose.position[0];
    world[1] = rot.y + pose.position[1];
    world[2] = rot.z + pose.position[2];
}

void camera_transform_world_to_view(const PsxPresentationCamera &cam,
                                    const double world[3],
                                    double view_out[3]) {
    const TkVec3 rel{
        world[0] - cam.pose.position[0],
        world[1] - cam.pose.position[1],
        world[2] - cam.pose.position[2]
    };
    TkQuat q = quat_from_pose(cam.pose);
    /* Inverse of unit quaternion is conjugate (w, -x, -y, -z). */
    TkQuat q_inv{q.w, -q.x, -q.y, -q.z};
    const TkVec3 rotated = tk_quat_rotate_vec3(q_inv, rel);
    if (cam.flags & PSX_PRESENTATION_CAMERA_VIEW_LINEAR) {
        view_out[0] = cam.view_linear[0] * rotated.x + cam.view_linear[1] * rotated.y + cam.view_linear[2] * rotated.z;
        view_out[1] = cam.view_linear[3] * rotated.x + cam.view_linear[4] * rotated.y + cam.view_linear[5] * rotated.z;
        view_out[2] = cam.view_linear[6] * rotated.x + cam.view_linear[7] * rotated.y + cam.view_linear[8] * rotated.z;
    } else {
        view_out[0] = rotated.x;
        view_out[1] = rotated.y;
        view_out[2] = rotated.z;
    }
}

bool pose_is_valid(const PsxPresentationPose &pose) {
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(pose.position[i]) || !std::isfinite(pose.scale[i]) ||
            pose.scale[i] == 0.0) {
            return false;
        }
    }
    TkQuat q{pose.rotation[0], pose.rotation[1], pose.rotation[2], pose.rotation[3]};
    TkQuat u{};
    return tk_quat_normalize(q, &u);
}

bool camera_is_valid(const PsxPresentationCamera &cam) {
    if (!pose_is_valid(cam.pose)) return false;
    if (!std::isfinite(cam.focal_x) || !std::isfinite(cam.focal_y) ||
        !std::isfinite(cam.center_x) || !std::isfinite(cam.center_y) ||
        !std::isfinite(cam.near_z) || cam.focal_x <= 0.0 || cam.focal_y <= 0.0 ||
        cam.near_z <= 0.0) {
        return false;
    }
    if (cam.flags & PSX_PRESENTATION_CAMERA_VIEW_LINEAR) {
        for (int i = 0; i < 9; ++i) {
            if (!std::isfinite(cam.view_linear[i])) return false;
        }
        if (mat3_det(cam.view_linear) <= 1e-12) return false;
    }
    return true;
}

bool camera_zoom_small(const PsxPresentationCamera &a, double a_rel_cx, double a_rel_cy,
                       const PsxPresentationCamera &b, double b_rel_cx, double b_rel_cy) {
    const double fx = std::fabs(a.focal_x - b.focal_x);
    const double fy = std::fabs(a.focal_y - b.focal_y);
    const double mx = std::max(std::fabs(a.focal_x), std::fabs(b.focal_x));
    const double my = std::max(std::fabs(a.focal_y), std::fabs(b.focal_y));
    return std::isfinite(fx) && std::isfinite(fy) &&
           fx <= 0.10 * mx && fy <= 0.10 * my &&
           std::fabs(a_rel_cx - b_rel_cx) <= 4.0 &&
           std::fabs(a_rel_cy - b_rel_cy) <= 4.0 &&
           std::fabs(a.near_z - b.near_z) <= 0.10 * std::max(std::fabs(a.near_z), std::fabs(b.near_z)) + 1.0;
}

/* =========================================================================
 * Fixed-Capacity Rolling Metric Ring (Zero Heap Allocation in Hot Path)
 * ========================================================================= */

struct MetricRing {
    std::array<double, TK_PRES_METRIC_WINDOW> values{};
    uint32_t head = 0;
    uint32_t count = 0;

    void reset() {
        head = 0;
        count = 0;
    }

    void push(double v) {
        if (!std::isfinite(v) || v < 0.0) return;
        values[head] = v;
        head = (head + 1u) % TK_PRES_METRIC_WINDOW;
        if (count < TK_PRES_METRIC_WINDOW) ++count;
    }

    double percentile(double p) const {
        if (count == 0u) return 0.0;
        std::array<double, TK_PRES_METRIC_WINDOW> sorted{};
        std::copy_n(values.begin(), count, sorted.begin());
        std::sort(sorted.begin(), sorted.begin() + count);
        if (p <= 0.0) return sorted[0];
        if (p >= 100.0) return sorted[count - 1u];
        const double rank = (p / 100.0) * static_cast<double>(count - 1u);
        const uint32_t lo = static_cast<uint32_t>(std::floor(rank));
        const uint32_t hi = std::min(lo + 1u, count - 1u);
        const double frac = rank - static_cast<double>(lo);
        return sorted[lo] * (1.0 - frac) + sorted[hi] * frac;
    }

    double mean() const {
        if (count == 0u) return 0.0;
        double sum = 0.0;
        for (uint32_t i = 0; i < count; ++i) sum += values[i];
        return sum / static_cast<double>(count);
    }
};

/* =========================================================================
 * Cadence Measurement & Classification Engine
 * ========================================================================= */

struct RateChannel {
    uint64_t last_ns = 0;
    bool has_last = false;
    MetricRing intervals_ms;

    void reset() {
        last_ns = 0;
        has_last = false;
        intervals_ms.reset();
    }

    void note(uint64_t now_ns) {
        if (has_last && now_ns > last_ns) {
            const double dt_ms = static_cast<double>(now_ns - last_ns) * 1e-6;
            if (dt_ms > 0.05 && dt_ms < 2000.0) {
                intervals_ms.push(dt_ms);
            }
        }
        last_ns = now_ns;
        has_last = true;
    }

    double hz() const {
        const double m = intervals_ms.percentile(50.0);
        return (m > 1e-6) ? (1000.0 / m) : 0.0;
    }
};

struct CadenceTracker {
    RateChannel vblank;
    RateChannel controller_poll;
    RateChannel camera_update;
    RateChannel mesh_update;
    RateChannel display_flip;
    RateChannel unique_world;

    static constexpr uint32_t kGapWindow = 16u;
    std::array<uint32_t, kGapWindow> world_vbl_gaps{};
    uint32_t gap_head = 0;
    uint32_t gap_count = 0;

    bool has_last_world = false;
    uint64_t last_world_vblank = 0;
    uint64_t last_camera_hash = 0;
    uint64_t last_mesh_hash = 0;
    uint64_t last_world_hash = 0;

    uint32_t consecutive_fresh_1vbl = 0;
    uint32_t consecutive_identical_world = 0;
    uint32_t active_overlay_id = 0;
    bool prev_active_3d = false;
    bool prev_was_60hz = false;
    bool mdec_active = false;
    bool has_3d_world = false;
    TkPresCadenceKind kind = TK_PRES_CADENCE_UNKNOWN;

    void reset() {
        vblank.reset();
        controller_poll.reset();
        camera_update.reset();
        mesh_update.reset();
        display_flip.reset();
        unique_world.reset();
        world_vbl_gaps.fill(0u);
        gap_head = 0;
        gap_count = 0;
        has_last_world = false;
        last_world_vblank = 0;
        last_camera_hash = 0;
        last_mesh_hash = 0;
        last_world_hash = 0;
        consecutive_fresh_1vbl = 0;
        consecutive_identical_world = 0;
        active_overlay_id = 0;
        prev_active_3d = false;
        prev_was_60hz = false;
        mdec_active = false;
        has_3d_world = false;
        kind = TK_PRES_CADENCE_UNKNOWN;
    }

    uint32_t median_vblank_gap() const {
        if (gap_count == 0u) return 0u;
        std::array<uint32_t, kGapWindow> tmp{};
        std::copy_n(world_vbl_gaps.begin(), gap_count, tmp.begin());
        std::sort(tmp.begin(), tmp.begin() + gap_count);
        return tmp[gap_count / 2u];
    }

    void push_gap(uint32_t g) {
        if (g == 0u || g > 60u) return;
        world_vbl_gaps[gap_head] = g;
        gap_head = (gap_head + 1u) % kGapWindow;
        if (gap_count < kGapWindow) ++gap_count;
    }

    void on_vblank(uint64_t host_now_ns) {
        vblank.note(host_now_ns);
    }

    void on_controller_poll(uint64_t host_now_ns) {
        controller_poll.note(host_now_ns);
    }

    void on_frame_submitted(uint64_t guest_vblank,
                            uint64_t host_now_ns,
                            uint64_t camera_hash,
                            uint64_t mesh_hash,
                            uint64_t world_hash,
                            bool frame_mdec,
                            bool frame_has_3d,
                            bool hit_stop_hint,
                            uint32_t overlay_id) {
        display_flip.note(host_now_ns);
        mdec_active = frame_mdec;
        has_3d_world = frame_has_3d;
        active_overlay_id = overlay_id;

        if (frame_mdec) {
            consecutive_fresh_1vbl = 0u;
            consecutive_identical_world = 0u;
            prev_active_3d = false;
            prev_was_60hz = false;
            kind = TK_PRES_CADENCE_MDEC_MOVIE;
            return;
        }

        if (!frame_has_3d) {
            consecutive_fresh_1vbl = 0u;
            consecutive_identical_world = 0u;
            prev_active_3d = false;
            prev_was_60hz = false;
            kind = TK_PRES_CADENCE_MENU_STILL;
            return;
        }

        const bool cam_changed = !has_last_world || (camera_hash != last_camera_hash);
        const bool mesh_changed = !has_last_world || (mesh_hash != last_mesh_hash);
        const bool world_changed = !has_last_world || (world_hash != last_world_hash) ||
                                   cam_changed || mesh_changed;

        if (cam_changed) camera_update.note(host_now_ns);
        if (mesh_changed) mesh_update.note(host_now_ns);

        if (hit_stop_hint) {
            ++consecutive_identical_world;
            consecutive_fresh_1vbl = 0u;
            kind = TK_PRES_CADENCE_HIT_STOP;
            last_camera_hash = camera_hash;
            last_mesh_hash = mesh_hash;
            last_world_hash = world_hash;
            has_last_world = true;
            prev_active_3d = true;
            return;
        }

        if (world_changed) {
            unique_world.note(host_now_ns);
            const uint32_t gap = (has_last_world && guest_vblank > last_world_vblank)
                ? static_cast<uint32_t>(guest_vblank - last_world_vblank)
                : 0u;
            if (gap > 0u) push_gap(gap);

            if (gap == 1u) {
                ++consecutive_fresh_1vbl;
            } else if (has_last_world) {
                consecutive_fresh_1vbl = 0u;
            }
            consecutive_identical_world = 0u;
            last_world_vblank = guest_vblank;
            last_camera_hash = camera_hash;
            last_mesh_hash = mesh_hash;
            last_world_hash = world_hash;
            has_last_world = true;
        } else {
            ++consecutive_identical_world;
            consecutive_fresh_1vbl = 0u;
        }

        const uint32_t med_gap = median_vblank_gap();
        const bool kill_ovl = is_kill_overlay(overlay_id);

        if (kill_ovl && (med_gap >= 3u || consecutive_identical_world >= 2u)) {
            kind = TK_PRES_CADENCE_SLOWMO_FINISHER;
            prev_was_60hz = false;
        } else if (!world_changed && prev_active_3d &&
                   ((prev_was_60hz && consecutive_identical_world >= 1u &&
                     consecutive_identical_world <= kHitStopMaxVBlanks) ||
                    (!prev_was_60hz && consecutive_identical_world >= 3u &&
                     consecutive_identical_world <= kHitStopMaxVBlanks))) {
            kind = TK_PRES_CADENCE_HIT_STOP;
        } else if (consecutive_fresh_1vbl >= 2u && med_gap == 1u) {
            kind = TK_PRES_CADENCE_NATIVE_60HZ;
            prev_was_60hz = true;
        } else if (med_gap == 2u) {
            kind = TK_PRES_CADENCE_NATIVE_30HZ;
            prev_was_60hz = false;
        } else if (med_gap >= 3u) {
            kind = kill_ovl ? TK_PRES_CADENCE_SLOWMO_FINISHER
                            : TK_PRES_CADENCE_VARIABLE_SLOWDOWN;
            prev_was_60hz = false;
        } else if (consecutive_identical_world > kHitStopMaxVBlanks) {
            kind = TK_PRES_CADENCE_MENU_STILL;
            prev_was_60hz = false;
        } else {
            kind = (gap_count == 0u) ? TK_PRES_CADENCE_UNKNOWN : TK_PRES_CADENCE_NATIVE_60HZ;
        }
        prev_active_3d = true;
    }

    TkPresCadenceStats snapshot() const {
        TkPresCadenceStats s{};
        s.kind = kind;
        s.vblank_hz = vblank.hz();
        s.controller_poll_hz = controller_poll.hz();
        s.camera_update_hz = camera_update.hz();
        s.mesh_update_hz = mesh_update.hz();
        s.flip_hz = display_flip.hz();
        s.unique_world_hz = unique_world.hz();
        s.median_world_vblank_gap = median_vblank_gap();
        s.consecutive_fresh_1vbl = consecutive_fresh_1vbl;
        s.consecutive_identical_world = consecutive_identical_world;
        s.active_overlay_id = active_overlay_id;
        s.native_draws_fresh = (kind == TK_PRES_CADENCE_NATIVE_60HZ &&
                                consecutive_fresh_1vbl >= 2u &&
                                !mdec_active && has_3d_world);
        s.mdec_active = mdec_active;
        s.has_3d_world = has_3d_world;
        return s;
    }
};

/* =========================================================================
 * Immutable Double-Buffered Snapshot Storage (ZERO Guest RAM Pointers)
 * ========================================================================= */

struct CapturedObject {
    TkPresObjectDesc desc{};
    uint32_t first_prim = 0;
    uint32_t prim_count = 0;
};

struct SnapshotRecord {
    uint64_t serial = 0;
    uint32_t flip = 0;              /* tk_frame_tag.h */
    uint64_t scene_epoch = 0;
    uint64_t guest_vblank = 0;
    uint64_t capture_time_ns = 0;
    uint64_t present_time_ns = 0;

    uint32_t scene_id = 0;
    uint32_t active_image_id = 0;
    uint32_t overlay_id = 0;
    uint32_t overlay_generation = 0;

    int32_t display_x = 0;
    int32_t display_y = 0;
    int32_t display_w = 512;
    int32_t display_h = 240;
    int32_t screen_w_guest = 512;
    int32_t draw_clip[4] = {0, 0, 511, 239};
    int32_t draw_ofs_x = 0;
    int32_t draw_ofs_y = 0;
    uint32_t draw_e1 = 0;
    uint32_t draw_e2 = 0;
    bool clear_bg = false;
    uint32_t bg_rgb = 0;

    PsxPresentationWideLayout wide_layout{};
    bool wide_complete = false;

    bool camera_valid = false;
    double camera_raw_linear[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    double camera_raw_translation[3] = {0, 0, 0};
    PsxPresentationCamera camera{};

    bool mdec_active = false;
    bool hit_stop_hint = false;
    bool refused = false;
    TkPresDiscontinuityReason refuse_reason = TK_PRES_DISC_NONE;
    bool sealed = false;

    uint64_t camera_hash = 0;
    uint64_t world_mesh_hash = 0;
    uint64_t world_image_hash = 0;

    std::vector<CapturedObject> objects;
    std::vector<TkPresPrim3D> prims_3d;
    std::vector<TkPresDiscrete2D> discrete_2d;

    /* The game's complete draw list. A live frame without it is never redrawn. */
    bool live = false;
    bool screen_ready = false;
    std::vector<TkScreenPrim> screen;
    std::vector<TkScreenPrim> overlay;  /* text drawn over the picture now on display */

    SnapshotRecord() {
        objects.reserve(64);
        prims_3d.reserve(1024);
        discrete_2d.reserve(256);
    }

    void clear(uint64_t new_serial, uint64_t epoch) {
        serial = new_serial;
        scene_epoch = epoch;
        guest_vblank = 0;
        capture_time_ns = 0;
        present_time_ns = 0;
        scene_id = 0;
        active_image_id = 0;
        overlay_id = 0;
        overlay_generation = 0;
        display_x = 0;
        display_y = 0;
        display_w = 512;
        display_h = 240;
        screen_w_guest = 512;
        draw_clip[0] = 0;
        draw_clip[1] = 0;
        draw_clip[2] = 511;
        draw_clip[3] = 239;
        draw_ofs_x = 0;
        draw_ofs_y = 0;
        draw_e1 = 0;
        draw_e2 = 0;
        clear_bg = false;
        bg_rgb = 0;
        wide_layout = {};
        wide_complete = false;
        camera_valid = false;
        camera_raw_linear[0] = camera_raw_linear[4] = camera_raw_linear[8] = 1.0;
        camera_raw_linear[1] = camera_raw_linear[2] = camera_raw_linear[3] = 0.0;
        camera_raw_linear[5] = camera_raw_linear[6] = camera_raw_linear[7] = 0.0;
        camera_raw_translation[0] = camera_raw_translation[1] = camera_raw_translation[2] = 0.0;
        camera = {};
        mdec_active = false;
        hit_stop_hint = false;
        refused = false;
        refuse_reason = TK_PRES_DISC_NONE;
        sealed = false;
        camera_hash = 0;
        world_mesh_hash = 0;
        world_image_hash = 0;
        objects.clear();
        prims_3d.clear();
        discrete_2d.clear();
        live = false;
        screen_ready = false;
        screen.clear();
        overlay.clear();
    }

    void compute_hashes() {
        uint64_t hc = fnv1a_init();
        if (camera_valid) {
            for (int i = 0; i < 3; ++i) fnv1a_mix_double(hc, camera.pose.position[i]);
            for (int i = 0; i < 4; ++i) fnv1a_mix_double(hc, camera.pose.rotation[i]);
            fnv1a_mix_double(hc, camera.focal_x);
            fnv1a_mix_double(hc, camera.focal_y);
            fnv1a_mix_double(hc, camera.center_x);
            fnv1a_mix_double(hc, camera.center_y);
        }
        camera_hash = hc;

        uint64_t hm = fnv1a_init();
        const uint32_t obj_n = static_cast<uint32_t>(objects.size());
        fnv1a_mix(hm, obj_n);
        for (const auto &obj : objects) {
            fnv1a_mix(hm, obj.desc.object_id);
            fnv1a_mix(hm, obj.desc.lifetime_gen);
            fnv1a_mix(hm, obj.desc.topology_hash);
            for (int i = 0; i < 3; ++i) fnv1a_mix_double(hm, obj.desc.world_pose.position[i]);
            for (int i = 0; i < 4; ++i) fnv1a_mix_double(hm, obj.desc.world_pose.rotation[i]);
            for (int i = 0; i < 3; ++i) fnv1a_mix_double(hm, obj.desc.world_pose.scale[i]);
        }
        const uint32_t prim_n = static_cast<uint32_t>(prims_3d.size());
        fnv1a_mix(hm, prim_n);
        for (const auto &p : prims_3d) {
            fnv1a_mix(hm, p.object_index);
            fnv1a_mix(hm, p.vertex_count);
            for (uint8_t v = 0; v < p.vertex_count && v < 4u; ++v) {
                for (int k = 0; k < 3; ++k) fnv1a_mix_double(hm, p.local_pos[v][k]);
            }
        }
        world_mesh_hash = hm;

        uint64_t hw = fnv1a_init();
        fnv1a_mix(hw, camera_hash);
        fnv1a_mix(hw, world_mesh_hash);
        fnv1a_mix(hw, overlay_id);
        fnv1a_mix(hw, scene_id);
        fnv1a_mix(hw, wide_layout.view_shift);
        for (const auto &p : prims_3d) {
            fnv1a_mix(hw, p.texpage);
            fnv1a_mix(hw, p.clut_version);
        }
        world_image_hash = hw;
    }
};

enum SlotState {
    SLOT_FREE = 0,
    SLOT_BUILDING = 1,
    SLOT_SUBMITTED = 2,
    SLOT_READY = 3
};

struct SnapshotSlot {
    std::atomic<int> state{SLOT_FREE};
    uint64_t texture_version = 0; /* Render-thread owned retained GPU VRAM version */
    bool pinned = false;          /* Render-thread owned latch pin */
    SnapshotRecord snap;
};

/* =========================================================================
 * Provider Singleton State
 * ========================================================================= */

struct ProviderState {
    std::atomic<bool> active{false};
    std::atomic<uint64_t> scene_epoch{1};
    std::atomic<uint32_t> active_overlay_id{0};
    std::atomic<uint32_t> overlay_generation{0};

    /* Configuration (guarded by config_mutex for live updates). */
    mutable std::mutex config_mutex;
    TkPresProviderConfig cfg{};
    TkPresProviderConfig saved_settings_cfg{};
    bool has_explicit_config = false;
    int effective_target_fps = 0;
    bool runtime_uncapped_native = false;
    bool native_display_rate_active = false;
    bool wide_display_rate_active = false;
    std::atomic<bool> capture_geometry{false};
    std::atomic<bool> perspective_uv{true};
    std::atomic<bool> allow_dither{false};
    std::atomic<bool> cli_override_synced{false};
    std::atomic<bool> direct_hooks_installed{false};

    /* Optional external alpha sampler callback (e.g. tk_motion_interp). */
    TkPresAlphaSamplerFn alpha_sampler_fn = nullptr;
    void *alpha_sampler_user = nullptr;

    /* Emulation-thread capture state. */
    SnapshotSlot slots[TK_PRES_SNAPSHOT_SLOTS];
    int building_slot = -1;
    uint64_t next_serial = 1;
    uint64_t last_guest_vblank = 0;
    uint32_t last_game_mode = 0;
    int32_t last_active_killer_slot = -1;
    uint32_t last_active_kill_move_id = 0;
    uint32_t last_kill_loader_state = 0;
    uint64_t last_overlay_fp = 0;
    uint32_t hook_current_actor_ptr = 0;
    int32_t hook_current_actor_idx = -1;
    int32_t hook_current_actor_slot = -1;
    int32_t hook_current_model_id = -1;
    int16_t hook_current_char_id = -1;
    uint32_t hook_draw_order = 0;
    bool hook_frame_open = false;
    bool hook_camera_dirty = false;
    uint32_t hook_list_head = 0;            /* DrawOTag seen, waiting for its DMA kick */
    std::unordered_map<uint32_t, std::array<uint64_t, 3>> hook_corners;
    TkScreenMotion screen_motion;
    /* The fighters' limbs as last drawn, to see who was thrown into another pose (tkgore::pose_jumps). */
    struct Limb { uint64_t serial = 0; double r[9]{}, t[3]{}; } limbs[4][32];
    int limbs_turned[4]{};
    std::vector<TkScreenPrim> hook_overlay;  /* DrawPrim packets since the last list */
    bool hook_overlay_ok = true;
    uint64_t screen_motion_serial = 0;
    std::atomic<uint32_t> list_prims{0}, list_moved{0}, list_held_3d{0}, list_refused{0};
    std::atomic<uint32_t> list_held_area{0};  /* tenths of a percent of the 3D area */

    /* Cadence & tk_motion_interp scheduler bridge (protected by telemetry_mutex). */
    mutable std::mutex telemetry_mutex;
    CadenceTracker cadence;
    TkPresentScheduler scheduler{};
    bool scheduler_initialized = false;

    /* Render-thread state (serialized on GL/VK owner or acquire()). */
    int latch_old = -1;
    int latch_new = -1;
    int latch_display_x = 0;
    int latch_display_y = 0;
    int latch_display_w = 512;
    int latch_display_h = 240;
    uint64_t midpoint_output_version = 0;
    uint64_t midpoint_source_serial = 0;
    int midpoint_crop[4] = {0, 0, 0, 0};

    PsxPresentationDraw *draw_ctx = nullptr;
    std::vector<PsxPresentationTriangle> out_triangles;
    std::vector<PsxPresentationMaterial> out_materials;
    std::vector<PsxPresentationSample> scratch_samples;

    /* What out_triangles and out_materials were made from by emit_screen_list. From one
     * in-between picture to the next only corners move; everything else is kept. */
    struct ListKey {
        const SnapshotRecord *rec = nullptr;
        uint64_t serial = 0, captured_ns = 0, tex_ver = 0;
        int display_x = 0, display_y = 0;
        uint8_t filter = 0;
        bool wide = false, persp = false, dither = false;
        bool operator==(const ListKey &o) const {
            return rec == o.rec && serial == o.serial && captured_ns == o.captured_ns && tex_ver == o.tex_ver &&
                   display_x == o.display_x && display_y == o.display_y && filter == o.filter &&
                   wide == o.wide && persp == o.persp && dither == o.dither;
        }
    } list_key;                         /* rec is null when they hold something else */
    std::vector<uint8_t> list_cover;    /* per primitive: drawn as a full-width cover */

    /* Last emitted sample deduplication (prevents counting identical samples as unique). */
    uint64_t last_emitted_pair_serial = 0;
    int64_t last_emitted_alpha_q = -1;
    uint64_t last_emitted_version = 0;
    double last_alpha = 0.0;
    uint32_t last_triangle_count = 0;
    uint32_t last_discrete_2d_count = 0;

    /* Telemetry counters & rolling latency/frame-time rings. */
    uint64_t unique_samples = 0;
    uint64_t repeated_samples = 0;
    uint64_t dropped_samples = 0;
    TkPresDiscontinuityCounts disc{};
    RateChannel present_rate;
    MetricRing prepare_cost_ms;
    MetricRing added_latency_ms;

    ProviderState() {
        tk_presentation_config_default(&cfg);
        saved_settings_cfg = cfg;
        out_triangles.reserve(4096);
        out_materials.reserve(1024);
        scratch_samples.reserve(6);
    }

    ~ProviderState() {
        if (draw_ctx) {
            psx_presentation_draw_destroy(draw_ctx);
            draw_ctx = nullptr;
        }
    }
};

ProviderState &state() {
    static ProviderState s;
    return s;
}

void note_discontinuity_locked(ProviderState &st, TkPresDiscontinuityReason reason) {
    switch (reason) {
    case TK_PRES_DISC_NONE: break;
    case TK_PRES_DISC_MISSING_PAIR:        ++st.disc.missing_pair; break;
    case TK_PRES_DISC_SCENE_CUT:           ++st.disc.scene_cut; break;
    case TK_PRES_DISC_CAMERA_JUMP:         ++st.disc.camera_jump; break;
    case TK_PRES_DISC_OBJECT_TELEPORT:     ++st.disc.object_teleport; break;
    case TK_PRES_DISC_OVERLAY_SWAP:        ++st.disc.overlay_swap; break;
    case TK_PRES_DISC_HIT_STOP:            ++st.disc.hit_stop; break;
    case TK_PRES_DISC_MDEC_ACTIVE:         ++st.disc.mdec_active; break;
    case TK_PRES_DISC_TOPOLOGY_MISMATCH:   ++st.disc.topology_mismatch; break;
    case TK_PRES_DISC_LIFETIME_MISMATCH:   ++st.disc.lifetime_mismatch; break;
    case TK_PRES_DISC_DISPLAY_MODE_CHANGE: ++st.disc.display_mode_change; break;
    case TK_PRES_DISC_PROJECTION_CHANGE:   ++st.disc.projection_change; break;
    case TK_PRES_DISC_LOST_GL_CONTEXT:     ++st.disc.lost_gl_context; break;
    case TK_PRES_DISC_OVERFLOW_OR_REFUSED: ++st.disc.overflow_or_refused; break;
    }
}

void note_discontinuity(ProviderState &st, TkPresDiscontinuityReason reason) {
    if (reason == TK_PRES_DISC_NONE) return;
    std::lock_guard<std::mutex> lock(st.telemetry_mutex);
    note_discontinuity_locked(st, reason);
}

/* Forward declarations for psxrecomp GPU callbacks. */
void tk_pres_on_snapshot_ready(void *user, uint64_t version);
int tk_pres_on_present(void *user, int display_x, int display_y,
                       int width, int height, int repeated, int output_crop[4]);
uint64_t tk_pres_on_prepare(void *user, double slot_alpha);

void unlatch_pair(ProviderState &st) {
    if (st.latch_old >= 0) st.slots[st.latch_old].pinned = false;
    if (st.latch_new >= 0) st.slots[st.latch_new].pinned = false;
    st.latch_old = -1;
    st.latch_new = -1;
}

void prune_ready_slots(ProviderState &st) {
    /* 1. Immediately free any unpinned READY slot strictly older than the
     *    currently latched newest slot (it can never participate in a future
     *    consecutive (N-1, N) pair). */
    const uint64_t latched_new_serial =
        (st.latch_new >= 0 &&
         st.slots[st.latch_new].state.load(std::memory_order_acquire) == SLOT_READY)
            ? st.slots[st.latch_new].snap.serial
            : 0u;
    if (latched_new_serial != 0u) {
        for (int i = 0; i < static_cast<int>(TK_PRES_SNAPSHOT_SLOTS); ++i) {
            if (st.slots[i].state.load(std::memory_order_acquire) != SLOT_READY) continue;
            if (st.slots[i].pinned) continue;
            if (st.slots[i].snap.serial < latched_new_serial) {
                if (st.slots[i].texture_version != 0u) {
                    psx_presentation_gpu_release(st.slots[i].texture_version);
                    st.slots[i].texture_version = 0u;
                }
                st.slots[i].state.store(SLOT_FREE, std::memory_order_release);
            }
        }
    }

    /* 2. Keep up to 2 newest unpinned READY slots while a pair is pinned
     *    (2 pinned + 2 unpinned = 4 <= 6, leaving >=2 free slots for active
     *    capture + async snapshot), or 3 unpinned READY slots before latching.
     *    Guarantees the newest consecutive (N-1, N) pair survives bursts. */
    for (;;) {
        int pinned_count = 0;
        int unpinned_ready = 0;
        int oldest_unpinned = -1;
        for (int i = 0; i < static_cast<int>(TK_PRES_SNAPSHOT_SLOTS); ++i) {
            if (st.slots[i].state.load(std::memory_order_acquire) != SLOT_READY) continue;
            if (st.slots[i].pinned) {
                ++pinned_count;
                continue;
            }
            ++unpinned_ready;
            if (oldest_unpinned < 0 ||
                st.slots[i].snap.serial < st.slots[oldest_unpinned].snap.serial) {
                oldest_unpinned = i;
            }
        }
        const int max_unpinned = (pinned_count > 0) ? 2 : 3;
        if (unpinned_ready <= max_unpinned || oldest_unpinned < 0) return;
        if (st.slots[oldest_unpinned].texture_version != 0u) {
            psx_presentation_gpu_release(st.slots[oldest_unpinned].texture_version);
            st.slots[oldest_unpinned].texture_version = 0u;
        }
        st.slots[oldest_unpinned].state.store(SLOT_FREE, std::memory_order_release);
    }
}

/* Pictures in between are not made in a match, so nothing is copied for them. */
bool captures(const ProviderState &st) { return st.capture_geometry.load(std::memory_order_acquire) && !tk_match_active(); }

int acquire_free_slot(ProviderState &st) {
    for (int i = 0; i < static_cast<int>(TK_PRES_SNAPSHOT_SLOTS); ++i) {
        int expected = SLOT_FREE;
        if (st.slots[i].state.compare_exchange_strong(
                expected, SLOT_BUILDING, std::memory_order_acq_rel)) {
            return i;
        }
    }
    return -1;
}

void apply_motion_policy_to_gpu(ProviderState &st, const TkPresProviderConfig &cfg) {
    psx_presentation_scene_set_zoom(cfg.allow_small_zoom_blend ? 1 : 0);
    st.capture_geometry.store(cfg.policy != TK_POLICY_ORIGINAL, std::memory_order_release);

    TkPresentConfig sched_cfg{};
    tk_present_config_default(&sched_cfg);
    sched_cfg.policy = cfg.policy;
    sched_cfg.fixed_cap_fps = (cfg.target_fps > 0) ? static_cast<uint32_t>(cfg.target_fps) : 60u;
    sched_cfg.guest_deadline_reserve_ns = cfg.uncapped_native_reserve_ns;
    sched_cfg.vsync_requested = (cfg.policy == TK_POLICY_UNCAPPED) ? false : cfg.vsync_requested;

    {
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        if (!st.scheduler_initialized) {
            tk_present_scheduler_init(&st.scheduler, &sched_cfg);
            st.scheduler_initialized = true;
        } else {
            tk_present_scheduler_set_config(&st.scheduler, &sched_cfg);
        }
    }

    if (cfg.policy == TK_POLICY_ORIGINAL) {
        psx_presentation_gpu_set_wide_display_rate(0);
        psx_presentation_gpu_set_native_display_rate(0);
        psx_presentation_gpu_set_display_rate(nullptr);
        gl_renderer_set_swap_interval(cfg.vsync_requested ? 1 : 0);
        std::lock_guard<std::mutex> lock(st.config_mutex);
        st.native_display_rate_active = false;
        st.wide_display_rate_active = false;
        st.effective_target_fps = 0;
        st.runtime_uncapped_native = false;
        return;
    }

    psx_presentation_gpu_set_display_rate(tk_pres_on_prepare);

    if (cfg.policy == TK_POLICY_FIXED_CAP) {
        int fps = cfg.target_fps;
        if (fps < 1) fps = 60;
        if (fps > 1000) fps = 1000;
        (void)psx_presentation_gpu_set_target_fps(fps);
        const int eff = psx_presentation_gpu_target_fps();
        gl_renderer_set_swap_interval(cfg.vsync_requested ? 1 : 0);
        std::lock_guard<std::mutex> lock(st.config_mutex);
        st.effective_target_fps = eff;
        st.runtime_uncapped_native = false;
    } else {
        /* TK_POLICY_UNCAPPED: true native uncapped policy via psxrecomp's
         * Wave 3A PSX_PRESENTATION_FPS_UNCAPPED (-1) sentinel and live
         * psx_presentation_gpu_is_uncapped() verification. If running on an
         * older runtime that rejects -1, fall back honestly to
         * TK_PRES_UNCAPPED_FALLBACK_FPS and report runtime_uncapped_native=false. */
        bool native_uncapped = false;
        int eff = TK_PRES_UNCAPPED_FALLBACK_FPS;
        if (psx_presentation_gpu_set_target_fps(PSX_PRESENTATION_FPS_UNCAPPED) &&
            psx_presentation_gpu_is_uncapped()) {
            native_uncapped = true;
            eff = PSX_PRESENTATION_FPS_UNCAPPED;
        } else {
            (void)psx_presentation_gpu_set_target_fps(TK_PRES_UNCAPPED_FALLBACK_FPS);
            eff = psx_presentation_gpu_target_fps();
        }
        /* True Uncapped always requests VSync off (swap interval 0). */
        gl_renderer_set_swap_interval(0);
        std::lock_guard<std::mutex> lock(st.config_mutex);
        st.runtime_uncapped_native = native_uncapped;
        st.effective_target_fps = eff;
    }
}

void update_display_rate_gates(ProviderState &st, const SnapshotRecord &newest,
                               const TkPresCadenceStats &cad) {
    bool policy_allows = false;
    {
        std::lock_guard<std::mutex> lock(st.config_mutex);
        policy_allows = st.active.load(std::memory_order_acquire) &&
                        (st.cfg.policy != TK_POLICY_ORIGINAL);
    }

    const bool wide_snapshot_complete =
        newest.wide_complete &&
        newest.wide_layout.active != 0 &&
        newest.wide_layout.native_width > 0 &&
        newest.wide_layout.width > 0 &&
        newest.wide_layout.width <= kVramW;

    /* Fights draw every second vblank, slow scenes and kill moves in slow motion more
     * rarely still. Their pair (shown, next) is known for all of that time, and the
     * in-betweens are spread over it (psx_presentation_gpu_set_pair_vblanks). 4:3 does
     * the same once the threads run; without them it keeps the midpoint picture on the
     * repeated vblank. */
    const bool slow_scene =
        policy_allows &&
        (cad.kind == TK_PRES_CADENCE_NATIVE_30HZ || cad.kind == TK_PRES_CADENCE_SLOWMO_FINISHER ||
         cad.kind == TK_PRES_CADENCE_VARIABLE_SLOWDOWN) &&
        cad.has_3d_world &&
        !cad.mdec_active &&
        !newest.prims_3d.empty();
    /* Uncapped, a scene that stands still (hit-stop, a held pose) keeps its extra
     * pictures: blood, fire and words over it go on. */
    const bool standing = policy_allows && psx_presentation_gpu_is_uncapped() && cad.has_3d_world && !cad.mdec_active &&
                          !newest.prims_3d.empty();
    if (slow_scene || standing || (policy_allows && cad.native_draws_fresh)) psx_presentation_gpu_want_threads();
    const bool slow_eligible = (slow_scene || standing) && (wide_snapshot_complete ||
        (newest.wide_layout.active == 0 && gl_renderer_render_thread_active()));

    const bool want_native = policy_allows &&
                             (cad.native_draws_fresh || slow_eligible) &&
                             !newest.refused && !newest.mdec_active &&
                             (standing || !newest.hit_stop_hint) && !newest.objects.empty();

    const bool want_wide = want_native && wide_snapshot_complete;

    bool changed_native = false;
    bool changed_wide = false;
    {
        std::lock_guard<std::mutex> lock(st.config_mutex);
        if (st.native_display_rate_active != want_native) {
            st.native_display_rate_active = want_native;
            changed_native = true;
        }
        if (st.wide_display_rate_active != want_wide) {
            st.wide_display_rate_active = want_wide;
            changed_wide = true;
        }
    }
    if (changed_native) psx_presentation_gpu_set_native_display_rate(want_native ? 1 : 0);
    if (changed_wide) psx_presentation_gpu_set_wide_display_rate(want_wide ? 1 : 0);
}

/* =========================================================================
 * Pair Discontinuity Validation & Scene Recomposition
 * ========================================================================= */

TkPresDiscontinuityReason validate_pair(const SnapshotSlot *old_slot,
                                        const SnapshotSlot *new_slot,
                                        const TkPresProviderConfig &cfg,
                                        TkPresCadenceKind cadence_kind) {
    if (!new_slot || !new_slot->snap.sealed) return TK_PRES_DISC_MISSING_PAIR;
    const SnapshotRecord &ns = new_slot->snap;
    if (ns.refused) {
        return ns.refuse_reason != TK_PRES_DISC_NONE
            ? ns.refuse_reason : TK_PRES_DISC_OVERFLOW_OR_REFUSED;
    }
    if (new_slot->texture_version == 0u) return TK_PRES_DISC_LOST_GL_CONTEXT;
    if (ns.mdec_active) return TK_PRES_DISC_MDEC_ACTIVE;

    if (!old_slot || !old_slot->snap.sealed) return TK_PRES_DISC_MISSING_PAIR;
    const SnapshotRecord &os = old_slot->snap;
    if (os.refused) {
        return os.refuse_reason != TK_PRES_DISC_NONE
            ? os.refuse_reason : TK_PRES_DISC_OVERFLOW_OR_REFUSED;
    }
    if (old_slot->texture_version == 0u) return TK_PRES_DISC_LOST_GL_CONTEXT;
    if (os.mdec_active) return TK_PRES_DISC_MDEC_ACTIVE;

    if (os.overlay_id != ns.overlay_id || os.overlay_generation != ns.overlay_generation) {
        return TK_PRES_DISC_OVERLAY_SWAP;
    }
    if (os.scene_epoch != ns.scene_epoch || os.scene_id != ns.scene_id ||
        os.active_image_id != ns.active_image_id || ns.serial != os.serial + 1u) {
        return TK_PRES_DISC_SCENE_CUT;
    }

    const int ow = os.draw_clip[2] - os.draw_clip[0];
    const int oh = os.draw_clip[3] - os.draw_clip[1];
    const int nw = ns.draw_clip[2] - ns.draw_clip[0];
    const int nh = ns.draw_clip[3] - ns.draw_clip[1];
    if (ow != nw || oh != nh || os.screen_w_guest != ns.screen_w_guest ||
        !psx_presentation_wide_compatible(&os.wide_layout, &ns.wide_layout) ||
        (os.wide_layout.active && (!os.wide_complete || !ns.wide_complete ||
                                   os.wide_layout.width <= 0 || os.wide_layout.width > kVramW))) {
        return TK_PRES_DISC_DISPLAY_MODE_CHANGE;
    }

    if (!os.camera_valid || !ns.camera_valid) return TK_PRES_DISC_SCENE_CUT;

    const PsxPresentationCamera &ca = os.camera;
    const PsxPresentationCamera &cb = ns.camera;
    /* Compare buffer-relative projection centers so double-buffered VRAM
     * pages (e.g. Thrill Kill buf 0 at y=0 vs buf 1 at y=256) pair cleanly. */
    const double ca_rel_cx = ca.center_x - static_cast<double>(os.draw_clip[0]);
    const double ca_rel_cy = ca.center_y - static_cast<double>(os.draw_clip[1]);
    const double cb_rel_cx = cb.center_x - static_cast<double>(ns.draw_clip[0]);
    const double cb_rel_cy = cb.center_y - static_cast<double>(ns.draw_clip[1]);
    const bool proj_diff = (ca.focal_x != cb.focal_x || ca.focal_y != cb.focal_y ||
                            ca_rel_cx != cb_rel_cx || ca_rel_cy != cb_rel_cy ||
                            ca.near_z != cb.near_z);
    if (proj_diff) {
        if (!cfg.allow_small_zoom_blend ||
            !camera_zoom_small(ca, ca_rel_cx, ca_rel_cy, cb, cb_rel_cx, cb_rel_cy)) {
            return TK_PRES_DISC_PROJECTION_CHANGE;
        }
    }

    const double dx = cb.pose.position[0] - ca.pose.position[0];
    const double dy = cb.pose.position[1] - ca.pose.position[1];
    const double dz = cb.pose.position[2] - ca.pose.position[2];
    const double cam_dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    const double cam_ang = tk_quat_angle_rad(quat_from_pose(ca.pose), quat_from_pose(cb.pose));
    if (!std::isfinite(cam_dist) || !std::isfinite(cam_ang) ||
        cam_dist > cfg.camera_jump_dist || cam_ang > cfg.camera_jump_rad) {
        return TK_PRES_DISC_CAMERA_JUMP;
    }

    if (ns.hit_stop_hint || cadence_kind == TK_PRES_CADENCE_HIT_STOP ||
        (!ns.objects.empty() && os.world_image_hash == ns.world_image_hash &&
         os.world_mesh_hash == ns.world_mesh_hash && os.camera_hash == ns.camera_hash)) {
        return TK_PRES_DISC_HIT_STOP;
    }

    return TK_PRES_DISC_NONE;
}

uint32_t push_material_dedup(std::vector<PsxPresentationMaterial> &mats,
                             const PsxPresentationMaterial &m) {
    if (!mats.empty() && std::memcmp(&mats.back(), &m, sizeof(m)) == 0) {
        return static_cast<uint32_t>(mats.size() - 1u);
    }
    if (mats.size() >= TK_PRES_MAX_MATERIALS) return UINT32_MAX;
    mats.push_back(m);
    return static_cast<uint32_t>(mats.size() - 1u);
}

void sanitize_material(PsxPresentationMaterial &m,
                       uint64_t texture_version,
                       uint8_t filter,
                       const PsxPresentationWideLayout &wide,
                       bool wide_cover) {
    m.texture_version = texture_version;
    m.flags &= 31u;
    m.texture_window &= 0xFFFFFu;
    if (m.semi < -1 || m.semi > 3) m.semi = -1;
    m.filter = (filter > 3u) ? 0u : filter;
    if (!(m.flags & PSX_PRESENTATION_TEXTURED)) {
        m.filter = 0u;
    } else {
        m.texpage = sanitize_texpage(m.texpage);
        if (m.clut_x >= kVramW) m.clut_x = static_cast<uint16_t>(m.clut_x % kVramW);
        if (m.clut_y >= kVramH) m.clut_y = static_cast<uint16_t>(m.clut_y % kVramH);
    }

    int clip[4] = {m.clip[0], m.clip[1], m.clip[2], m.clip[3]};
    if (wide.active) {
        if (wide_cover) {
            clip[0] = 0;
            clip[2] = wide.width - 1;
        } else {
            psx_presentation_wide_clip(&wide, clip);
        }
    }
    m.clip[0] = clamp_i16(clip[0], 0, kVramW - 1);
    m.clip[1] = clamp_i16(clip[1], 0, kVramH - 1);
    m.clip[2] = clamp_i16(clip[2], m.clip[0], kVramW - 1);
    m.clip[3] = clamp_i16(clip[3], m.clip[1], kVramH - 1);

    for (int i = 0; i < 4; ++i) {
        if (m.uv_limits[i] > 255u) m.uv_limits[i] = 255u;
    }
    if (m.uv_limits[0] == 0u && m.uv_limits[1] == 0u &&
        m.uv_limits[2] == 0u && m.uv_limits[3] == 0u) {
        m.uv_limits[2] = 255u;
        m.uv_limits[3] = 255u;
    }
}

void unpack_rgba(uint32_t rgba, float out[4]) {
    out[0] = static_cast<float>(rgba & 0xFFu) / 255.0f;
    out[1] = static_cast<float>((rgba >> 8) & 0xFFu) / 255.0f;
    out[2] = static_cast<float>((rgba >> 16) & 0xFFu) / 255.0f;
    out[3] = static_cast<float>((rgba >> 24) & 0xFFu) / 255.0f;
    if (out[3] == 0.0f && (rgba >> 24) == 0u) out[3] = 1.0f;
}

bool append_triangle_checked(std::vector<PsxPresentationTriangle> &tris,
                             const PsxPresentationTriangle &tri) {
    if (tris.size() >= TK_PRES_MAX_TRIANGLES) return false;
    for (int j = 0; j < 3; ++j) {
        const auto &v = tri.vertices[j];
        if (!std::isfinite(v.x) || !std::isfinite(v.y) ||
            std::fabs(v.x) > 1e7 || std::fabs(v.y) > 1e7 ||
            !std::isfinite(v.reciprocal_z) || v.reciprocal_z < 0.0 || v.reciprocal_z > 1e7 ||
            !std::isfinite(v.uv[0]) || !std::isfinite(v.uv[1])) {
            return false;
        }
        for (int k = 0; k < 4; ++k) {
            if (!std::isfinite(v.color[k])) return false;
        }
    }
    tris.push_back(tri);
    return true;
}

bool emit_bg_fill(ProviderState &st,
                  const SnapshotRecord &ns,
                  const PsxPresentationWideLayout &wide,
                  int shift_x,
                  int shift_y,
                  uint64_t tex_ver,
                  uint8_t basis31) {
    if (!ns.clear_bg) return true;
    const int x0 = wide.active ? 0 : (ns.draw_clip[0] + shift_x);
    const int y0 = ns.draw_clip[1] + shift_y;
    const int w = wide.active ? wide.width : (ns.draw_clip[2] - ns.draw_clip[0] + 1);
    const int h = ns.draw_clip[3] - ns.draw_clip[1] + 1;
    if (w <= 0 || h <= 0) return true;

    PsxPresentationMaterial m{};
    m.semi = -1;
    m.clip[0] = clamp_i16(x0, 0, kVramW - 1);
    m.clip[1] = clamp_i16(y0, 0, kVramH - 1);
    m.clip[2] = clamp_i16(x0 + w - 1, 0, kVramW - 1);
    m.clip[3] = clamp_i16(y0 + h - 1, 0, kVramH - 1);
    sanitize_material(m, tex_ver, 0u, wide, wide.active != 0);
    const uint32_t mat_idx = push_material_dedup(st.out_materials, m);
    if (mat_idx == UINT32_MAX) return false;

    float c[4];
    for (int ch = 0; ch < 3; ++ch) {
        const unsigned k = ((ns.bg_rgb >> (ch * 8)) & 0xFFu) >> 3;
        c[ch] = basis31 ? static_cast<float>(k) / 31.0f : static_cast<float>(k << 3) / 255.0f;
    }
    c[3] = 1.0f;

    PsxPresentationDrawVertex q[4]{};
    const double xs[4] = {static_cast<double>(x0), static_cast<double>(x0 + w),
                          static_cast<double>(x0), static_cast<double>(x0 + w)};
    const double ys[4] = {static_cast<double>(y0), static_cast<double>(y0),
                          static_cast<double>(y0 + h), static_cast<double>(y0 + h)};
    for (int i = 0; i < 4; ++i) {
        q[i].x = xs[i];
        q[i].y = ys[i];
        q[i].reciprocal_z = 1.0;
        std::memcpy(q[i].color, c, sizeof(c));
    }

    PsxPresentationTriangle t0{}, t1{};
    t0.identity = st.out_triangles.size() + 1u;
    t0.resource = mat_idx;
    t0.flags = PSX_PRESENTATION_AFFINE_UV;
    t0.vertices[0] = q[0]; t0.vertices[1] = q[1]; t0.vertices[2] = q[2];

    t1.identity = st.out_triangles.size() + 2u;
    t1.resource = mat_idx;
    t1.flags = PSX_PRESENTATION_AFFINE_UV;
    t1.vertices[0] = q[1]; t1.vertices[1] = q[2]; t1.vertices[2] = q[3];

    return append_triangle_checked(st.out_triangles, t0) &&
           append_triangle_checked(st.out_triangles, t1);
}

bool emit_discrete_2d_packet(ProviderState &st,
                             const TkPresDiscrete2D &pkt,
                             const PsxPresentationWideLayout &wide,
                             int shift_x,
                             int shift_y,
                             uint64_t tex_ver,
                             int &wide_phase,
                             uint8_t filter) {
    if (pkt.vertex_count < 2u || pkt.vertex_count > 4u) return true;
    psx_presentation_wide_phase_note(&wide_phase, pkt.gp0_opcode);
    const int backdrop = psx_presentation_wide_backdrop(&wide, &pkt.wide_prim,
                                                        wide_phase, pkt.gp0_opcode);

    double xs[4]{}, ys[4]{};
    for (uint8_t i = 0; i < pkt.vertex_count; ++i) {
        /* Snap discrete 2D / HUD coordinates to integer PS1 pixel grid so
         * UI/text/sprites never shimmer or ghost. */
        xs[i] = static_cast<double>(std::lround(pkt.screen_x[i] + shift_x));
        ys[i] = static_cast<double>(std::lround(pkt.screen_y[i] + shift_y));
    }

    bool wide_cover = false;
    double cover_left = 0.0, cover_width = 1.0;
    if (wide.active && pkt.kind == TK_PRES_2D_FADE_COVER && pkt.vertex_count == 4u) {
        double min_x = xs[0], max_x = xs[0];
        for (int i = 1; i < 4; ++i) {
            if (xs[i] < min_x) min_x = xs[i];
            if (xs[i] > max_x) max_x = xs[i];
        }
        const double w = max_x - min_x;
        if (psx_presentation_wide_flat_cover(min_x, w, wide.native_x, wide.native_width)) {
            wide_cover = true;
            cover_left = min_x;
            cover_width = w;
        }
    }

    PsxPresentationMaterial m{};
    m.flags = pkt.material_flags;
    m.texture_window = pkt.texture_window;
    m.texpage = pkt.texpage;
    m.clut_x = pkt.clut_x;
    m.clut_y = pkt.clut_y;
    m.semi = pkt.semi_mode;
    m.clip[0] = clamp_i16(pkt.clip[0] + shift_x, 0, kVramW - 1);
    m.clip[1] = clamp_i16(pkt.clip[1] + shift_y, 0, kVramH - 1);
    m.clip[2] = clamp_i16(pkt.clip[2] + shift_x, 0, kVramW - 1);
    m.clip[3] = clamp_i16(pkt.clip[3] + shift_y, 0, kVramH - 1);
    for (int i = 0; i < 4; ++i) m.uv_limits[i] = pkt.uv_limits[i];
    /* Untracked 2D UI/HUD stays sharp (nearest) when stable filter (2) is set. */
    const uint8_t ui_filter = (filter == 2u) ? 0u : filter;
    sanitize_material(m, tex_ver, ui_filter, wide, wide_cover);
    const uint32_t mat_idx = push_material_dedup(st.out_materials, m);
    if (mat_idx == UINT32_MAX) return false;

    auto map_wide_x = [&](double x) -> double {
        if (!wide.active) return x;
        if (wide_cover) {
            return (x - cover_left) * static_cast<double>(wide.width) / cover_width;
        }
        return psx_presentation_wide_x(&wide, &pkt.wide_prim, backdrop, x);
    };

    if (pkt.vertex_count == 2u) {
        const double x0 = map_wide_x(xs[0]), y0 = ys[0];
        const double x1 = map_wide_x(xs[1]), y1 = ys[1];
        const bool horiz = std::fabs(x1 - x0) >= std::fabs(y1 - y0);
        const double ex = horiz ? 0.0 : 1.0;
        const double ey = horiz ? 1.0 : 0.0;
        PsxPresentationDrawVertex q[4]{};
        const double qx[4] = {x0, x1, x0 + ex, x1 + ex};
        const double qy[4] = {y0, y1, y0 + ey, y1 + ey};
        const uint32_t qc[4] = {pkt.rgba[0], pkt.rgba[1], pkt.rgba[0], pkt.rgba[1]};
        for (int i = 0; i < 4; ++i) {
            q[i].x = qx[i];
            q[i].y = qy[i];
            q[i].reciprocal_z = 1.0;
            unpack_rgba(qc[i], q[i].color);
        }
        PsxPresentationTriangle t0{}, t1{};
        t0.identity = st.out_triangles.size() + 1u;
        t0.resource = mat_idx;
        t0.flags = PSX_PRESENTATION_AFFINE_UV;
        t0.vertices[0] = q[0]; t0.vertices[1] = q[1]; t0.vertices[2] = q[2];
        t1.identity = st.out_triangles.size() + 2u;
        t1.resource = mat_idx;
        t1.flags = PSX_PRESENTATION_AFFINE_UV;
        t1.vertices[0] = q[1]; t1.vertices[1] = q[2]; t1.vertices[2] = q[3];
        return append_triangle_checked(st.out_triangles, t0) &&
               append_triangle_checked(st.out_triangles, t1);
    }

    PsxPresentationDrawVertex dv[4]{};
    for (uint8_t i = 0; i < pkt.vertex_count; ++i) {
        dv[i].x = map_wide_x(xs[i]);
        dv[i].y = ys[i];
        dv[i].reciprocal_z = 1.0;
        dv[i].uv[0] = pkt.uv[i][0];
        dv[i].uv[1] = pkt.uv[i][1];
        unpack_rgba(pkt.rgba[i], dv[i].color);
    }

    const uint8_t tri_count = (pkt.vertex_count == 4u) ? 2u : 1u;
    for (uint8_t t = 0; t < tri_count; ++t) {
        PsxPresentationTriangle tri{};
        tri.identity = st.out_triangles.size() + 1u;
        tri.resource = mat_idx;
        tri.flags = PSX_PRESENTATION_AFFINE_UV;
        tri.vertices[0] = dv[t + 0u];
        tri.vertices[1] = dv[t + 1u];
        tri.vertices[2] = dv[t + 2u];
        if (!append_triangle_checked(st.out_triangles, tri)) return false;
    }
    return true;
}

/* Redraws the newest game frame's own draw list, corners eased from where they
 * were one game frame earlier. Order, HUD, floor and effects are the game's. */
bool emit_screen_list(ProviderState &st, const SnapshotRecord &ns, const SnapshotRecord *os, double alpha,
                      bool wide_active, int display_x, int display_y, uint64_t tex_ver, uint8_t filter,
                      bool may_keep = true) {
    PsxPresentationWideLayout wide = ns.wide_layout;
    if (!wide_active) wide = {};
    const int base_x = wide_active ? wide.native_x : display_x;
    const double shift_x = wide_active && os ? (os->wide_layout.view_shift - ns.wide_layout.view_shift) * (1.0 - alpha) : 0.0;
    const bool allow_persp = st.perspective_uv.load(std::memory_order_acquire);
    const bool allow_dither = st.allow_dither.load(std::memory_order_acquire);
    ProviderState::ListKey key;
    key.rec = &ns; key.serial = ns.serial; key.captured_ns = ns.capture_time_ns; key.tex_ver = tex_ver;
    key.display_x = display_x; key.display_y = display_y; key.filter = filter;
    key.wide = wide_active; key.persp = allow_persp; key.dither = allow_dither;
    const size_t prims = ns.screen.size() + ns.overlay.size();
    const bool keep = may_keep && st.list_key.rec && st.list_key == key && st.list_cover.size() == prims;
    if (!keep) {
        st.list_key = {};
        st.out_triangles.clear();
        st.out_materials.clear();
        st.list_cover.assign(prims, 0u);
    }
    size_t at = 0;                      /* keep: the triangle whose corners come next */
    int phase = 0;
    for (size_t i = 0; i < prims; ++i) {
        const TkScreenPrim &p = i < ns.screen.size() ? ns.screen[i] : ns.overlay[i - ns.screen.size()];
        psx_presentation_wide_phase_note(&phase, p.op);
        const int backdrop = psx_presentation_wide_backdrop(&wide, &p.wide, phase, p.op);
        const bool textured = (p.flags & PSX_PRESENTATION_TEXTURED) != 0u;
        const bool persp = textured && allow_persp && p.persp;
        double x[4], y[4], z[4];
        for (int c = 0; c < p.n; ++c) {
            const bool ease = p.moved && alpha < 1.0;
            x[c] = (ease ? p.px[c] + (p.x[c] - p.px[c]) * alpha : p.x[c]) + base_x;
            y[c] = (ease ? p.py[c] + (p.y[c] - p.py[c]) * alpha : p.y[c]) + display_y;
            z[c] = ease && p.pz[c] > 0 ? p.pz[c] + (p.z[c] - p.pz[c]) * alpha : p.z[c];
        }
        bool cover = false;
        double cover_left = 0, cover_width = 1;
        if (wide_active && !textured && p.n == 4) {
            double lo = x[0], hi = x[0];
            for (int c = 1; c < 4; ++c) { lo = std::min(lo, x[c]); hi = std::max(hi, x[c]); }
            cover = psx_presentation_wide_flat_cover(lo, hi - lo, wide.native_x, wide.native_width) != 0;
            cover_left = lo; cover_width = hi - lo;
        }
        if (wide_active) for (int c = 0; c < p.n; ++c)
            x[c] = cover ? (x[c] - cover_left) * wide.width / cover_width
                         : psx_presentation_wide_x(&wide, &p.wide, backdrop, x[c]) + (p.wide.cancel_view_shift ? 0.0 : shift_x);
        if (p.clip[2] < p.clip[0] || p.clip[3] < p.clip[1]) continue;
        if (p.n == 2) {
            const bool steep = std::fabs(y[1] - y[0]) > std::fabs(x[1] - x[0]);
            x[2] = x[0] + steep; x[3] = x[1] + steep;
            y[2] = y[0] + !steep; y[3] = y[1] + !steep;
        }
        const int tris = p.n == 3 ? 1 : 2;

        if (keep) {
            bool same = cover == (st.list_cover[i] != 0u) && at + tris <= st.out_triangles.size();
            for (int k = 0; same && k < tris + 2; ++k)
                same = std::fabs(x[k]) <= 1e7 && std::fabs(y[k]) <= 1e7 && (!p.persp || std::isfinite(z[k]));
            if (!same)                  /* another material, or not drawable: from the start */
                return emit_screen_list(st, ns, os, alpha, wide_active, display_x, display_y, tex_ver, filter, false);
            for (int t = 0; t < tris; ++t, ++at)
                for (int c = 0; c < 3; ++c) {
                    PsxPresentationDrawVertex &v = st.out_triangles[at].vertices[c];
                    v.x = x[t + c];
                    v.y = y[t + c];
                    if (p.persp) v.reciprocal_z = 1.0 / std::max(1.0, z[t + c]);
                }
            continue;
        }
        st.list_cover[i] = cover;

        PsxPresentationMaterial m{};
        m.flags = allow_dither ? p.flags : (p.flags & ~static_cast<uint32_t>(PSX_PRESENTATION_DITHER));
        m.texture_window = p.window;
        m.texpage = p.texpage;
        m.clut_x = p.clut_x;
        m.clut_y = p.clut_y;
        m.semi = p.semi;
        m.clip[0] = clamp_i16(p.clip[0] + base_x, 0, kVramW - 1);
        m.clip[1] = clamp_i16(p.clip[1] + display_y, 0, kVramH - 1);
        m.clip[2] = clamp_i16(p.clip[2] + base_x, 0, kVramW - 1);
        m.clip[3] = clamp_i16(p.clip[3] + display_y, 0, kVramH - 1);
        /* Sprites, HUD and untracked packets stay sharp under the stable filter. */
        const uint8_t use_filter = filter == 2u && !p.persp && !p.precise ? 0u : filter;

        for (int t = 0; t < tris; ++t) {
            int us[3], vs[3], xs[3], ys[3], lim[4] = {0, 0, 255, 255};
            for (int c = 0; c < 3; ++c) {
                us[c] = p.u[t + c]; vs[c] = p.v[t + c];
                /* Texel rules follow the real frame's corners, so they cannot flip in between. */
                xs[c] = static_cast<int>(std::lround(p.x[t + c])); ys[c] = static_cast<int>(std::lround(p.y[t + c]));
            }
            if (textured) {
                if (p.rect) psx_uv_rect_limits(p.u[0], p.v[0], p.u[3], p.v[3], lim);
                else psx_uv_tri_center_sample(xs, ys, us, vs, persp ? 1 : 0, lim);
            }
            for (int k = 0; k < 4; ++k) m.uv_limits[k] = static_cast<uint16_t>(lim[k]);
            PsxPresentationMaterial use = m;
            sanitize_material(use, tex_ver, use_filter, wide, cover);
            /* A real one-texel range at 0,0 must not be widened to the page. */
            if (textured) for (int k = 0; k < 4; ++k) use.uv_limits[k] = static_cast<uint16_t>(lim[k]);
            const uint32_t mat = push_material_dedup(st.out_materials, use);
            if (mat == UINT32_MAX) return false;
            PsxPresentationTriangle tri{};
            tri.identity = st.out_triangles.size() + 1u;
            tri.resource = mat;
            tri.flags = (persp ? 0u : PSX_PRESENTATION_AFFINE_UV) | (p.persp ? PSX_PRESENTATION_SCENE_DEPTH : 0u);
            for (int c = 0; c < 3; ++c) {
                PsxPresentationDrawVertex &v = tri.vertices[c];
                const int k = t + c;
                v.x = x[k];
                v.y = y[k];
                v.reciprocal_z = p.persp ? 1.0 / std::max(1.0, z[k]) : 1.0;
                v.uv[0] = static_cast<float>(us[c]);
                v.uv[1] = static_cast<float>(vs[c]);
                uint32_t rgb = p.rgb[p.n == 2 ? (k & 1) : k];
                if (!textured) rgb &= 0xF8F8F8u;   /* flat colours reach VRAM as 5 bits */
                unpack_rgba(rgb | 0xFF000000u, v.color);
            }
            if (!append_triangle_checked(st.out_triangles, tri)) return false;
        }
    }
    st.list_key = key;
    return true;
}

bool build_sample_internal(ProviderState &st,
                           const SnapshotSlot *old_slot,
                           const SnapshotSlot *new_slot,
                           double pair_alpha,
                           int display_x,
                           int display_y,
                           int display_w,
                           int display_h,
                           TkPresBuildResult &res) {
    res = {};

    if (!std::isfinite(pair_alpha)) pair_alpha = 1.0;
    pair_alpha = clamp01(pair_alpha);

    TkPresProviderConfig cfg{};
    {
        std::lock_guard<std::mutex> lock(st.config_mutex);
        cfg = st.cfg;
    }
    TkPresCadenceKind cadence_kind = TK_PRES_CADENCE_UNKNOWN;
    {
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        cadence_kind = st.cadence.kind;
    }

    const TkPresDiscontinuityReason disc = validate_pair(old_slot, new_slot, cfg, cadence_kind);
    res.discontinuity = disc;

    if (disc != TK_PRES_DISC_NONE) {
        note_discontinuity(st, disc);
    }

    /* Check whether newest snapshot is usable for a clean native snap. */
    if (!new_slot || !new_slot->snap.sealed || new_slot->snap.refused ||
        new_slot->texture_version == 0u || new_slot->snap.mdec_active) {
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        ++st.dropped_samples;
        return false;
    }

    const SnapshotRecord &ns = new_slot->snap;
    if (!ns.live) {                     /* a live one is cleared, or kept, by emit_screen_list */
        st.list_key = {};
        st.out_triangles.clear();
        st.out_materials.clear();
    }
    const SnapshotRecord *os = (disc == TK_PRES_DISC_NONE && old_slot) ? &old_slot->snap : nullptr;
    const bool snapped = (disc != TK_PRES_DISC_NONE) || (os == nullptr);
    const double eff_alpha = snapped ? 1.0 : pair_alpha;

    res.snapped_to_newest = snapped;
    res.interpolated = !snapped;
    res.effective_alpha = eff_alpha;

    const PsxPresentationWideLayout &active_wide = snapped ? ns.wide_layout : os->wide_layout;
    const bool wide_active = active_wide.active != 0 &&
                             active_wide.width > 0 && active_wide.width <= kVramW &&
                             active_wide.native_width > 0 &&
                             ns.wide_complete && (!os || os->wide_complete);
    res.wide_applied = wide_active;

    const int shift_x = wide_active ? 0 : (display_x - ns.draw_clip[0]);
    const int shift_y = display_y - ns.draw_clip[1];
    const int out_w = wide_active ? active_wide.width
                                  : (display_w > 0 ? display_w : (ns.draw_clip[2] - ns.draw_clip[0] + 1));
    const int out_h = (display_h > 0) ? display_h : (ns.draw_clip[3] - ns.draw_clip[1] + 1);
    res.output_crop[0] = wide_active ? 0 : display_x;
    res.output_crop[1] = display_y;
    res.output_crop[2] = out_w;
    res.output_crop[3] = out_h;

    /* Sample camera (SLERP rotation, lerp position & residual view_linear). */
    PsxPresentationCamera sampled_cam = ns.camera;
    double rel_cx = ns.camera.center_x - static_cast<double>(ns.draw_clip[0]);
    double rel_cy = ns.camera.center_y - static_cast<double>(ns.draw_clip[1]);
    if (!snapped && os && os->camera_valid && ns.camera_valid) {
        sampled_cam.pose = pose_mix_slerp(os->camera.pose, ns.camera.pose, eff_alpha);
        const double inv = 1.0 - eff_alpha;
        for (int i = 0; i < 9; ++i) {
            sampled_cam.view_linear[i] = os->camera.view_linear[i] * inv +
                                         ns.camera.view_linear[i] * eff_alpha;
        }
        sampled_cam.flags = PSX_PRESENTATION_CAMERA_VIEW_LINEAR;
        if (cfg.allow_small_zoom_blend) {
            const double old_rel_cx = os->camera.center_x - static_cast<double>(os->draw_clip[0]);
            const double old_rel_cy = os->camera.center_y - static_cast<double>(os->draw_clip[1]);
            sampled_cam.focal_x = os->camera.focal_x * inv + ns.camera.focal_x * eff_alpha;
            sampled_cam.focal_y = os->camera.focal_y * inv + ns.camera.focal_y * eff_alpha;
            rel_cx = old_rel_cx * inv + rel_cx * eff_alpha;
            rel_cy = old_rel_cy * inv + rel_cy * eff_alpha;
            sampled_cam.near_z = os->camera.near_z * inv + ns.camera.near_z * eff_alpha;
        }
    }
    sampled_cam.center_x = rel_cx + static_cast<double>(wide_active ? active_wide.native_x : display_x);
    sampled_cam.center_y = rel_cy + static_cast<double>(display_y);
    res.sampled_camera = sampled_cam;

    /* draw_cam is already placed into displayed buffer coordinates. */
    PsxPresentationCamera draw_cam = sampled_cam;

    /* Ensure the shared psx_presentation_draw 5-plane homogeneous clipper exists. */
    if (!st.draw_ctx) {
        st.draw_ctx = psx_presentation_draw_create(6u, 36u);
        if (!st.draw_ctx) return false;
    }

    const uint8_t filter = static_cast<uint8_t>(std::clamp(gr_texture_filter(), 0, 3));
    if (ns.live) {
        if (!ns.screen_ready ||
            !emit_screen_list(st, ns, os, eff_alpha, wide_active, display_x, display_y, new_slot->texture_version, filter)) {
            std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
            ++st.dropped_samples;
            return false;
        }
        res.triangle_count = static_cast<uint32_t>(st.out_triangles.size());
        res.material_count = static_cast<uint32_t>(st.out_materials.size());
        res.ok = true;
        return true;
    }
    const uint8_t basis31 = gl_renderer_accurate_blending() ? 0u : 1u;

    if (!emit_bg_fill(st, ns, active_wide, shift_x, shift_y, new_slot->texture_version, basis31)) {
        return false;
    }

    /* Build O(1) object_id lookup into older snapshot when interpolating. */
    std::unordered_map<uint64_t, uint32_t> old_obj_map;
    if (!snapped && os) {
        old_obj_map.reserve(os->objects.size() * 2u + 1u);
        for (uint32_t i = 0; i < os->objects.size(); ++i) {
            old_obj_map.emplace(os->objects[i].desc.object_id, i);
        }
    }

    /* Resolve per-object interpolation poses & discontinuities. */
    struct ResolvedObject {
        bool matched = false;
        uint32_t old_obj_index = UINT32_MAX;
        PsxPresentationPose pose{};
    };
    std::vector<ResolvedObject> resolved_objs(ns.objects.size());

    for (uint32_t i = 0; i < ns.objects.size(); ++i) {
        const CapturedObject &no = ns.objects[i];
        ResolvedObject &ro = resolved_objs[i];
        ro.pose = no.desc.world_pose;
        ro.matched = false;

        if (snapped || !os ||
            (no.desc.flags & (TK_PRES_OBJ_CUT | TK_PRES_OBJ_NATIVE_ONLY)) != 0u) {
            ++res.snapped_objects;
            continue;
        }

        auto it = old_obj_map.find(no.desc.object_id);
        if (it == old_obj_map.end()) {
            ++res.snapped_objects;
            continue;
        }

        const CapturedObject &oo = os->objects[it->second];
        if (oo.desc.lifetime_gen != no.desc.lifetime_gen) {
            note_discontinuity(st, TK_PRES_DISC_LIFETIME_MISMATCH);
            ++res.snapped_objects;
            continue;
        }
        if (oo.desc.topology_hash != no.desc.topology_hash ||
            oo.prim_count != no.prim_count ||
            (oo.desc.flags & TK_PRES_OBJ_NATIVE_ONLY) != 0u) {
            note_discontinuity(st, TK_PRES_DISC_TOPOLOGY_MISMATCH);
            ++res.snapped_objects;
            continue;
        }

        bool scale_flip = false;
        for (int k = 0; k < 3; ++k) {
            if ((oo.desc.world_pose.scale[k] < 0.0) != (no.desc.world_pose.scale[k] < 0.0)) {
                scale_flip = true;
            }
        }
        if (scale_flip) {
            note_discontinuity(st, TK_PRES_DISC_TOPOLOGY_MISMATCH);
            ++res.snapped_objects;
            continue;
        }

        const double odx = no.desc.world_pose.position[0] - oo.desc.world_pose.position[0];
        const double ody = no.desc.world_pose.position[1] - oo.desc.world_pose.position[1];
        const double odz = no.desc.world_pose.position[2] - oo.desc.world_pose.position[2];
        const double odist = std::sqrt(odx * odx + ody * ody + odz * odz);
        if ((no.desc.flags & TK_PRES_OBJ_TELEPORT) != 0u ||
            !std::isfinite(odist) || odist > cfg.object_teleport_dist) {
            note_discontinuity(st, TK_PRES_DISC_OBJECT_TELEPORT);
            ++res.snapped_objects;
            continue;
        }

        ro.matched = true;
        ro.old_obj_index = it->second;
        ro.pose = pose_mix_slerp(oo.desc.world_pose, no.desc.world_pose, eff_alpha);
        ++res.interpolated_objects;
    }

    /* Compute 5-plane clipping viewport (widened in X when native-wide is active
     * so revealed 16:9 side geometry is preserved before psx_presentation_wide_x). */
    const double wide_shift_delta =
        (wide_active && os)
            ? static_cast<double>(ns.wide_layout.view_shift - os->wide_layout.view_shift) * eff_alpha
            : 0.0;

    PsxPresentationViewport clip_vp{};
    clip_vp.top = static_cast<double>(ns.draw_clip[1] + shift_y);
    clip_vp.bottom = static_cast<double>(ns.draw_clip[3] + shift_y + 1);
    if (wide_active) {
        const double tx = static_cast<double>(psx_presentation_wide_translation(
                              active_wide.offset, active_wide.view_shift, active_wide.native_x)) +
                          wide_shift_delta;
        clip_vp.left = static_cast<double>(active_wide.pad_left) - tx;
        clip_vp.right = static_cast<double>(active_wide.width - active_wide.pad_right) - tx;
    } else {
        clip_vp.left = static_cast<double>(ns.draw_clip[0] + shift_x);
        clip_vp.right = static_cast<double>(ns.draw_clip[2] + shift_x + 1);
    }

    /* Choose discrete 2D stream: strictly zero-order hold, NEVER interpolated! */
    const bool use_older_discrete =
        (!snapped && os && cfg.discrete_hold_older_before_t1 &&
         eff_alpha < 1.0 && !os->discrete_2d.empty());
    const SnapshotRecord &disc_snap = use_older_discrete ? *os : ns;
    const std::vector<TkPresDiscrete2D> &disc_stream = disc_snap.discrete_2d;
    const uint64_t disc_tex_ver =
        use_older_discrete ? old_slot->texture_version : new_slot->texture_version;
    const int disc_shift_x = wide_active
        ? (active_wide.native_x - disc_snap.draw_clip[0])
        : (display_x - disc_snap.draw_clip[0]);
    const int disc_shift_y = display_y - disc_snap.draw_clip[1];

    /* Track per-object primitive emission ordinals for 1:1 local vertex matching. */
    std::vector<uint32_t> obj_prim_ordinal(ns.objects.size(), 0u);

    /* Merge 3D primitives and discrete 2D packets in exact draw_order. */
    size_t i3 = 0;
    size_t i2 = 0;
    int wide_phase = 0;
    const double inv_alpha = 1.0 - eff_alpha;
    const bool allow_perspective_uv = st.perspective_uv.load(std::memory_order_acquire);
    const bool allow_dither = st.allow_dither.load(std::memory_order_acquire);

    while (i3 < ns.prims_3d.size() || i2 < disc_stream.size()) {
        const bool take_3d =
            (i3 < ns.prims_3d.size()) &&
            (i2 >= disc_stream.size() || ns.prims_3d[i3].draw_order <= disc_stream[i2].draw_order);

        if (!take_3d) {
            if (!emit_discrete_2d_packet(st, disc_stream[i2], active_wide,
                                         disc_shift_x, disc_shift_y, disc_tex_ver,
                                         wide_phase, filter)) {
                return false;
            }
            ++res.discrete_2d_prims;
            ++i2;
            continue;
        }

        const TkPresPrim3D &np = ns.prims_3d[i3++];
        if (np.vertex_count != 3u && np.vertex_count != 4u) continue;
        if (np.object_index >= ns.objects.size()) return false;

        psx_presentation_wide_phase_note(&wide_phase, np.gp0_opcode);
        const int backdrop = psx_presentation_wide_backdrop(&active_wide, &np.wide_prim,
                                                            wide_phase, np.gp0_opcode);

        const uint32_t ord = obj_prim_ordinal[np.object_index]++;
        const ResolvedObject &ro = resolved_objs[np.object_index];

        const TkPresPrim3D *op = nullptr;
        if (ro.matched && os) {
            const CapturedObject &oo = os->objects[ro.old_obj_index];
            if (ord < oo.prim_count && (oo.first_prim + ord) < os->prims_3d.size()) {
                const TkPresPrim3D &cand = os->prims_3d[oo.first_prim + ord];
                if (cand.vertex_count == np.vertex_count) {
                    op = &cand;
                } else {
                    note_discontinuity(st, TK_PRES_DISC_TOPOLOGY_MISMATCH);
                }
            }
        }

        /* Prepare material (newest CLUT version / texture page — never blended). */
        PsxPresentationMaterial mat{};
        mat.flags = np.material_flags;
        if (!allow_dither) {
            mat.flags &= ~PSX_PRESENTATION_DITHER;
        }
        mat.texture_window = np.texture_window;
        mat.texpage = np.texpage;
        mat.clut_x = np.clut_x;
        mat.clut_y = np.clut_y;
        mat.semi = np.semi_mode;
        mat.clip[0] = clamp_i16(np.clip[0] + shift_x, 0, kVramW - 1);
        mat.clip[1] = clamp_i16(np.clip[1] + shift_y, 0, kVramH - 1);
        mat.clip[2] = clamp_i16(np.clip[2] + shift_x, 0, kVramW - 1);
        mat.clip[3] = clamp_i16(np.clip[3] + shift_y, 0, kVramH - 1);
        for (int k = 0; k < 4; ++k) mat.uv_limits[k] = np.uv_limits[k];
        sanitize_material(mat, new_slot->texture_version, filter, active_wide, false);
        const uint32_t mat_idx = push_material_dedup(st.out_materials, mat);
        if (mat_idx == UINT32_MAX) return false;

        /* Compute interpolated local -> world -> view coordinates for corners. */
        double view_corners[4][3]{};
        for (uint8_t v = 0; v < np.vertex_count; ++v) {
            double local[3];
            if (op) {
                for (int k = 0; k < 3; ++k) {
                    local[k] = op->local_pos[v][k] * inv_alpha + np.local_pos[v][k] * eff_alpha;
                }
            } else {
                for (int k = 0; k < 3; ++k) local[k] = np.local_pos[v][k];
            }
            double world[3];
            pose_transform_local_to_world(ro.pose, local, world);
            camera_transform_world_to_view(draw_cam, world, view_corners[v]);
        }

        const uint32_t tri_sub = (np.vertex_count == 4u) ? 2u : 1u;
        st.scratch_samples.resize(tri_sub * 3u);
        const uint64_t prim_ident = ns.objects[np.object_index].desc.object_id
                                        ? ns.objects[np.object_index].desc.object_id
                                        : (static_cast<uint64_t>(np.object_index) + 1u);
        const uint32_t s_flags = (!allow_perspective_uv || np.affine_uv) ? PSX_PRESENTATION_AFFINE_UV : 0u;

        for (uint32_t t = 0; t < tri_sub; ++t) {
            for (uint32_t c = 0; c < 3u; ++c) {
                const uint32_t corner = t + c;
                PsxPresentationSample &s = st.scratch_samples[t * 3u + c];
                s.identity = prim_ident;
                s.vertex_index = corner;
                s.resource = mat_idx;
                s.view[0] = view_corners[corner][0];
                s.view[1] = view_corners[corner][1];
                s.view[2] = view_corners[corner][2];
                s.uv[0] = np.uv[corner][0];
                s.uv[1] = np.uv[corner][1];
                s.rgba = np.rgba[corner];
                s.flags = s_flags;
                s.interpolated = ro.matched ? 1 : 0;
            }
        }

        /* Recompose through psxrecomp's exact 5-plane homogeneous projection & clipper. */
        if (!psx_presentation_draw_samples(st.draw_ctx,
                                           st.scratch_samples.data(),
                                           static_cast<uint32_t>(st.scratch_samples.size()),
                                           &draw_cam,
                                           &clip_vp)) {
            return false;
        }

        uint32_t clipped_count = 0u;
        const PsxPresentationTriangle *clipped =
            psx_presentation_draw_triangles(st.draw_ctx, &clipped_count);
        for (uint32_t ci = 0; ci < clipped_count; ++ci) {
            PsxPresentationTriangle tri = clipped[ci];
            if (wide_active) {
                for (int v = 0; v < 3; ++v) {
                    tri.vertices[v].x = psx_presentation_wide_x(&active_wide, &np.wide_prim,
                                                                backdrop, tri.vertices[v].x);
                    if (!np.wide_prim.cancel_view_shift) {
                        tri.vertices[v].x += wide_shift_delta;
                    }
                }
            }
            if (!append_triangle_checked(st.out_triangles, tri)) return false;
        }
    }

    res.triangle_count = static_cast<uint32_t>(st.out_triangles.size());
    res.material_count = static_cast<uint32_t>(st.out_materials.size());
    res.ok = true;
    return true;
}

/* =========================================================================
 * psxrecomp Presentation GPU Callbacks (GL/VK Owner Thread)
 * ========================================================================= */

void tk_pres_on_snapshot_ready(void *user, uint64_t version) {
    auto *slot = static_cast<SnapshotSlot *>(user);
    ProviderState &st = state();
    if (!slot) return;

    if (version == 0u) {
        note_discontinuity(st, TK_PRES_DISC_LOST_GL_CONTEXT);
        {
            std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
            ++st.dropped_samples;
        }
        slot->texture_version = 0u;
        slot->pinned = false;
        slot->state.store(SLOT_FREE, std::memory_order_release);
        return;
    }

    slot->texture_version = version;
    slot->pinned = false;
    slot->state.store(SLOT_READY, std::memory_order_release);
    prune_ready_slots(st);

    /* For 30 Hz repeated-buffer cadence, pre-render the alpha=0.5 midpoint so
     * tk_pres_on_present(..., repeated=1, ...) can select it nonblockingly. */
    bool should_pre_midpoint = false;
    {
        std::lock_guard<std::mutex> clock(st.config_mutex);
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        should_pre_midpoint = st.active.load(std::memory_order_acquire) &&
                              st.cfg.policy != TK_POLICY_ORIGINAL &&
                              !st.native_display_rate_active &&
                              st.cadence.kind == TK_PRES_CADENCE_NATIVE_30HZ;
    }

    if (should_pre_midpoint) {
        int best_new = -1;
        int best_old = -1;
        for (int i = 0; i < static_cast<int>(TK_PRES_SNAPSHOT_SLOTS); ++i) {
            if (st.slots[i].state.load(std::memory_order_acquire) != SLOT_READY) continue;
            if (best_new < 0 || st.slots[i].snap.serial > st.slots[best_new].snap.serial) {
                best_new = i;
            }
        }
        for (int i = 0; best_new >= 0 && i < static_cast<int>(TK_PRES_SNAPSHOT_SLOTS); ++i) {
            if (i == best_new ||
                st.slots[i].state.load(std::memory_order_acquire) != SLOT_READY) {
                continue;
            }
            if (st.slots[i].snap.serial + 1u == st.slots[best_new].snap.serial) {
                best_old = i;
                break;
            }
        }
        if (best_old >= 0 && best_new >= 0) {
            const SnapshotRecord &os = st.slots[best_old].snap;
            const int mid_w = os.wide_complete ? os.wide_layout.width : os.display_w;
            TkPresBuildResult res{};
            if (build_sample_internal(st, &st.slots[best_old], &st.slots[best_new], 0.5,
                                      os.display_x, os.display_y, mid_w, os.display_h,
                                      res) &&
                res.ok && res.interpolated) {
                if (psx_presentation_gpu_render(st.out_triangles.data(),
                                                static_cast<uint32_t>(st.out_triangles.size()),
                                                st.out_materials.data(),
                                                static_cast<uint32_t>(st.out_materials.size()))) {
                    st.midpoint_output_version = psx_presentation_gpu_output_version();
                    tk_frame_set_picture(os.flip, st.slots[best_new].snap.flip, .5f);
                    st.midpoint_source_serial = st.slots[best_new].snap.serial;
                    std::memcpy(st.midpoint_crop, res.output_crop, sizeof(st.midpoint_crop));
                }
            }
        }
    }
}

int tk_pres_on_present(void *user, int display_x, int display_y,
                       int width, int height, int repeated, int output_crop[4]) {
    (void)user;
    return tk_presentation_provider_present_boundary(
        display_x, display_y, width, height, repeated, output_crop);
}

/* psx_presentation_gpu_set_pair_check: the latched pair can be shown from its start,
 * without the native image. */
int tk_pres_on_pair_check(void *user) {
    (void)user;
    ProviderState &st = state();
    if (!st.active.load(std::memory_order_acquire) || st.latch_old < 0 || st.latch_new < 0) return 0;
    TkPresProviderConfig cfg{};
    {
        std::lock_guard<std::mutex> lock(st.config_mutex);
        if (!st.native_display_rate_active || st.alpha_sampler_fn) return 0;
        cfg = st.cfg;
    }
    TkPresCadenceKind kind = TK_PRES_CADENCE_UNKNOWN;
    {
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        kind = st.cadence.kind;
    }
    const SnapshotSlot *o = &st.slots[st.latch_old], *n = &st.slots[st.latch_new];
    if (o->state.load(std::memory_order_acquire) != SLOT_READY || n->state.load(std::memory_order_acquire) != SLOT_READY ||
        (n->snap.live && !n->snap.screen_ready)) return 0;
    const TkPresDiscontinuityReason why = validate_pair(o, n, cfg, kind);
    return why == TK_PRES_DISC_NONE || why == TK_PRES_DISC_HIT_STOP;
}

uint64_t tk_pres_on_prepare(void *user, double slot_alpha) {
    (void)user;
    ProviderState &st = state();
    double pair_alpha = slot_alpha;

    TkPresAlphaSamplerFn sampler = nullptr;
    void *sampler_user = nullptr;
    bool full_rate_mode = false;
    {
        std::lock_guard<std::mutex> lock(st.config_mutex);
        sampler = st.alpha_sampler_fn;
        sampler_user = st.alpha_sampler_user;
        full_rate_mode = st.native_display_rate_active;
    }

    if (sampler && st.latch_old >= 0 && st.latch_new >= 0) {
        const uint64_t t0 = st.slots[st.latch_old].snap.capture_time_ns;
        const uint64_t t1 = st.slots[st.latch_new].snap.capture_time_ns;
        double sampled = 0.0;
        if (sampler(sampler_user, t0, t1, steady_now_ns(), &sampled) && std::isfinite(sampled)) {
            pair_alpha = clamp01(sampled);
        }
    } else if (full_rate_mode) {
        /* presentation_gpu.h contract: native display-rate alpha spans 0.5..1.0. */
        pair_alpha = clamp01(2.0 * slot_alpha - 1.0);
    } else {
        pair_alpha = clamp01(slot_alpha);
    }

    return tk_presentation_provider_prepare_sample(pair_alpha, nullptr);
}

/* =========================================================================
 * Live GAME.EXE Hook Adapters (1998-10-13 Full Uncensored Verified Addresses)
 * ========================================================================= */

double tk_aspect_scale_q12_for_mode(uint32_t res_mode_idx) {
    static constexpr double kTable[4] = {4096.0, 4915.0, 6553.0, 8192.0};
    return (res_mode_idx < 4u) ? kTable[res_mode_idx] : 6553.0;
}

PsxPresentationPose tk_pose_from_game_object(uint32_t obj_va) {
    PsxPresentationPose pose = pose_identity();
    if (!valid_ram_addr(obj_va, 0x20u, 2u)) return pose;

    /* Verified G_Objects[] transform header (+0x08 pos, +0x0E rot, +0x14 scale). */
    pose.position[0] = static_cast<double>(
        static_cast<int16_t>(psx_mod_read_half(obj_va + TK_GAME_G_OBJECT_OFF_POS + 0u)));
    pose.position[1] = static_cast<double>(
        static_cast<int16_t>(psx_mod_read_half(obj_va + TK_GAME_G_OBJECT_OFF_POS + 2u)));
    pose.position[2] = static_cast<double>(
        static_cast<int16_t>(psx_mod_read_half(obj_va + TK_GAME_G_OBJECT_OFF_POS + 4u)));

    const double to_rad = (2.0 * kPi) / 4096.0;
    const double rx = static_cast<double>(
        static_cast<int16_t>(psx_mod_read_half(obj_va + TK_GAME_G_OBJECT_OFF_ROT + 0u))) * to_rad;
    const double ry = static_cast<double>(
        static_cast<int16_t>(psx_mod_read_half(obj_va + TK_GAME_G_OBJECT_OFF_ROT + 2u))) * to_rad;
    const double rz = static_cast<double>(
        static_cast<int16_t>(psx_mod_read_half(obj_va + TK_GAME_G_OBJECT_OFF_ROT + 4u))) * to_rad;

    /* Compose Euler XYZ into unit quaternion (qx * qy * qz). */
    const TkQuat qx = tk_quat_from_axis_angle(TkVec3{1.0, 0.0, 0.0}, rx);
    const TkQuat qy = tk_quat_from_axis_angle(TkVec3{0.0, 1.0, 0.0}, ry);
    const TkQuat qz = tk_quat_from_axis_angle(TkVec3{0.0, 0.0, 1.0}, rz);
    auto qmul = [](TkQuat a, TkQuat b) -> TkQuat {
        return TkQuat{
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
            a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w
        };
    };
    pose_set_quat(pose, qmul(qmul(qx, qy), qz));

    const int16_t sx = static_cast<int16_t>(psx_mod_read_half(obj_va + TK_GAME_G_OBJECT_OFF_SCALE + 0u));
    const int16_t sy = static_cast<int16_t>(psx_mod_read_half(obj_va + TK_GAME_G_OBJECT_OFF_SCALE + 2u));
    const int16_t sz = static_cast<int16_t>(psx_mod_read_half(obj_va + TK_GAME_G_OBJECT_OFF_SCALE + 4u));
    pose.scale[0] = (sx != 0) ? (static_cast<double>(sx) / 4096.0) : 1.0;
    pose.scale[1] = (sy != 0) ? (static_cast<double>(sy) / 4096.0) : 1.0;
    pose.scale[2] = (sz != 0) ? (static_cast<double>(sz) / 4096.0) : 1.0;
    return pose;
}

void tk_sample_guest_state_globals(ProviderState &st) {
    /* Thrill Kill NEVER calls BIOS FlushCache after loading raw .rdata/.text
     * overlays into 0x800EEC90 (1998-10-13 Full Uncensored static RE). Monitor
     * mode/killer/loader globals AND a 16-byte fingerprint of 0x800EEC90..0x800EEC9F. */
    if (valid_ram_addr(TK_GAME_ADDR_GAME_MODE, 4u, 4u)) {
        const uint32_t gm = psx_mod_read_word(TK_GAME_ADDR_GAME_MODE);
        if (gm != st.last_game_mode) {
            st.last_game_mode = gm;
            st.scene_epoch.fetch_add(1u, std::memory_order_acq_rel);
        }
    }
    if (valid_ram_addr(TK_GAME_ADDR_ACTIVE_KILLER_SLOT, 4u, 4u)) {
        const int32_t killer = static_cast<int32_t>(psx_mod_read_word(TK_GAME_ADDR_ACTIVE_KILLER_SLOT));
        if (killer != st.last_active_killer_slot) {
            st.last_active_killer_slot = killer;
            st.scene_epoch.fetch_add(1u, std::memory_order_acq_rel);
        }
    }
    if (valid_ram_addr(TK_GAME_ADDR_ACTIVE_KILL_MOVE_ID, 4u, 4u)) {
        st.last_active_kill_move_id = psx_mod_read_word(TK_GAME_ADDR_ACTIVE_KILL_MOVE_ID);
    }

    bool loader_bumped = false;
    if (valid_ram_addr(TK_GAME_ADDR_KILL_LOADER_STATE, 4u, 4u)) {
        const uint32_t kstate = psx_mod_read_word(TK_GAME_ADDR_KILL_LOADER_STATE);
        if (kstate != st.last_kill_loader_state && (kstate == 2u || kstate == 3u)) {
            /* Kill overlay memcpy lands in state 2 -> bump overlay generation. */
            st.overlay_generation.fetch_add(1u, std::memory_order_acq_rel);
            loader_bumped = true;
        }
        st.last_kill_loader_state = kstate;
    }

    if (valid_ram_addr(TK_GAME_ADDR_OVERLAY_BASE, 16u, 4u)) {
        const uint32_t w0 = psx_mod_read_word(TK_GAME_ADDR_OVERLAY_BASE + 0u);
        const uint32_t w1 = psx_mod_read_word(TK_GAME_ADDR_OVERLAY_BASE + 4u);
        const uint32_t w2 = psx_mod_read_word(TK_GAME_ADDR_OVERLAY_BASE + 8u);
        const uint32_t w3 = psx_mod_read_word(TK_GAME_ADDR_OVERLAY_BASE + 12u);
        const bool non_zero = (w0 | w1 | w2 | w3) != 0u;

        uint64_t fp = fnv1a_init();
        fnv1a_mix(fp, w0);
        fnv1a_mix(fp, w1);
        fnv1a_mix(fp, w2);
        fnv1a_mix(fp, w3);
        const bool fp_changed = (st.last_overlay_fp != 0u && fp != st.last_overlay_fp);
        st.last_overlay_fp = fp;

        uint32_t inferred_ovl = st.active_overlay_id.load(std::memory_order_acquire);
        if (w0 >= TK_OVERLAY_ID_KILL_MIN && w0 <= TK_OVERLAY_ID_PRACTICE) {
            inferred_ovl = w0;
        } else if (!non_zero) {
            inferred_ovl = 0u;
        } else if (st.last_game_mode == 3u) {
            inferred_ovl = TK_OVERLAY_ID_PRACTICE;
        } else if (st.last_active_killer_slot >= 0 && st.last_active_killer_slot < 4 &&
                   st.last_kill_loader_state >= 2u) {
            const uint32_t killer_va =
                TK_GAME_ADDR_G_OBJECTS +
                static_cast<uint32_t>(st.last_active_killer_slot + 1) * TK_GAME_G_OBJECT_STRIDE;
            if (valid_ram_addr(killer_va + TK_GAME_G_OBJECT_OFF_CHAR_ID, 2u, 2u)) {
                const int16_t char_id = static_cast<int16_t>(
                    psx_mod_read_half(killer_va + TK_GAME_G_OBJECT_OFF_CHAR_ID));
                if (char_id >= 0 && char_id <= 10) {
                    inferred_ovl = TK_OVERLAY_ID_KILL_MIN + static_cast<uint32_t>(char_id);
                }
            }
        }

        const uint32_t gen_before = st.overlay_generation.load(std::memory_order_acquire);
        tk_presentation_provider_note_overlay(inferred_ovl);
        if (fp_changed && !loader_bumped &&
            st.overlay_generation.load(std::memory_order_acquire) == gen_before) {
            st.overlay_generation.fetch_add(1u, std::memory_order_acq_rel);
        }
    }
}

void tk_ensure_hook_frame_open(ProviderState &st) {
    if (st.hook_frame_open) return;
    TkPresFrameBeginInfo info{};
    GpuDisplayInfo di{};
    GpuDrawingEnvironment env{};
    gpu_get_display_info(&di);
    gpu_get_drawing_environment(&env);
    info.guest_vblank = st.last_guest_vblank;
    info.capture_time_ns = steady_now_ns();
    info.scene_id = st.last_game_mode;
    info.active_image_id = 3u; /* GAME.EXE */
    info.overlay_id = st.active_overlay_id.load(std::memory_order_acquire);
    info.display_x = static_cast<int32_t>(di.display_x);
    info.display_y = static_cast<int32_t>(di.display_y);
    info.display_w = static_cast<int32_t>(di.width ? di.width : 512u);
    info.display_h = static_cast<int32_t>(di.height ? di.height : 240u);
    info.screen_w_guest = valid_ram_addr(TK_GAME_ADDR_SCREEN_WIDTH, 4u, 4u)
        ? static_cast<int32_t>(psx_mod_read_word(TK_GAME_ADDR_SCREEN_WIDTH))
        : info.display_w;
    info.draw_clip[0] = static_cast<int32_t>(env.area.left);
    info.draw_clip[1] = static_cast<int32_t>(env.area.top);
    info.draw_clip[2] = static_cast<int32_t>(env.area.right);
    info.draw_clip[3] = static_cast<int32_t>(env.area.bottom);
    info.draw_ofs_x = env.area.offset_x;
    info.draw_ofs_y = env.area.offset_y;
    info.draw_e1 = env.mode;
    info.draw_e2 = env.texture_window;
    info.mdec_active = (mdec_recently_active(4u) != 0) || (gpu_display_is_depth24() != 0);
    gpu_ws_presentation_layout(info.draw_clip[0],
                               info.draw_clip[2] - info.draw_clip[0] + 1,
                               &info.wide_layout);
    info.wide_complete = (info.wide_layout.active != 0 &&
                          info.wide_layout.width > 0 &&
                          info.wide_layout.width <= kVramW);
    if (tk_presentation_provider_begin_frame(&info)) {
        st.hook_frame_open = true;
        st.hook_camera_dirty = false;
        st.hook_draw_order = 0u;
        st.hook_list_head = 0u;
        st.hook_corners.clear();
        for (int &n : st.limbs_turned) n = 0;
        st.slots[st.building_slot].snap.live = true;
    }
}

void tk_capture_camera_from_guest_ram(ProviderState &st, const CPUState *cpu) {
    if (!st.hook_frame_open || st.building_slot < 0) return;
    if (st.slots[st.building_slot].snap.camera_valid && !st.hook_camera_dirty) return;

    /* Prefer g_camera_view_mtx (0x800A1C30, built by game_camera_setup_proj 0x8006AC10)
     * with aspect un-scaling from g_aspect_scale_table[g_res_mode_idx] (0x800977F4);
     * fall back to 0x800BE6C8 if 0x800A1C30 is zeroed. */
    uint32_t mtx_va = TK_GAME_ADDR_CAMERA_VIEW_MTX;
    bool aspect_scaled = true;
    int16_t r_q12[9]{};
    int32_t t[3]{};

    auto read_mtx = [&](uint32_t va) -> bool {
        if (!valid_ram_addr(va, 32u, 4u)) return false;
        int32_t norm = 0;
        for (uint32_t i = 0; i < 9u; ++i) {
            r_q12[i] = static_cast<int16_t>(psx_mod_read_half(va + i * 2u));
            norm += std::abs(static_cast<int32_t>(r_q12[i]));
        }
        for (uint32_t i = 0; i < 3u; ++i) {
            t[i] = static_cast<int32_t>(psx_mod_read_word(va + 0x14u + i * 4u));
        }
        return norm > 0;
    };

    if (!read_mtx(mtx_va)) {
        /* TK_GAME_ADDR_CAMERA_MATRIX (0x800BE6C8) is a 32-byte verbatim copy
         * of aspect-scaled g_camera_view_mtx (0x800A1C30) written by
         * game_camera_setup_proj (0x8006AE14..0x8006AE5C). */
        mtx_va = TK_GAME_ADDR_CAMERA_MATRIX;
        aspect_scaled = true;
        if (!read_mtx(mtx_va)) return;
    }

    double h = 350.0;
    if (valid_ram_addr(TK_GAME_ADDR_GEOM_SCREEN_H, 4u, 4u)) {
        const uint32_t h_mem = psx_mod_read_word(TK_GAME_ADDR_GEOM_SCREEN_H);
        if (h_mem > 0u && h_mem < 65536u) h = static_cast<double>(h_mem);
    } else if (cpu && (cpu->gte_ctrl[26] & 0xFFFFu) > 0u) {
        h = static_cast<double>(cpu->gte_ctrl[26] & 0xFFFFu);
    }

    const double ofx = cpu ? (static_cast<double>(static_cast<int32_t>(cpu->gte_ctrl[24])) / 65536.0) : 0.0;
    const double ofy = cpu ? (static_cast<double>(static_cast<int32_t>(cpu->gte_ctrl[25])) / 65536.0) : 0.0;
    const SnapshotRecord &b = st.slots[st.building_slot].snap;
    const double cx = ofx + static_cast<double>(b.draw_ofs_x);
    const double cy = ofy + static_cast<double>(b.draw_ofs_y);

    int32_t aspect_x_q12 = 4096;
    if (aspect_scaled) {
        uint32_t mode = 2u; /* Default 512x240 combat mode */
        if (valid_ram_addr(TK_GAME_ADDR_RES_MODE_IDX, 4u, 4u)) {
            mode = psx_mod_read_word(TK_GAME_ADDR_RES_MODE_IDX);
        }
        if (mode < 4u && valid_ram_addr(TK_GAME_ADDR_ASPECT_SCALE_TABLE + mode * 4u, 4u, 4u)) {
            const int32_t s = static_cast<int32_t>(
                psx_mod_read_word(TK_GAME_ADDR_ASPECT_SCALE_TABLE + mode * 4u));
            aspect_x_q12 = (s > 0) ? s : static_cast<int32_t>(tk_aspect_scale_q12_for_mode(mode));
        } else {
            aspect_x_q12 = static_cast<int32_t>(tk_aspect_scale_q12_for_mode(mode));
        }
    }

    PsxPresentationCamera cam{};
    if (tk_presentation_decompose_tk_camera(r_q12, t, aspect_x_q12, h, cx, cy, 1.0, &cam)) {
        double lin[9], tr[3];
        for (int i = 0; i < 9; ++i) lin[i] = static_cast<double>(r_q12[i]) / 4096.0;
        for (int i = 0; i < 3; ++i) tr[i] = static_cast<double>(t[i]);
        if (tk_presentation_provider_set_camera(&cam, lin, tr)) {
            st.hook_camera_dirty = false;
        }
    }
}

void tk_hook_on_vblank(void) {
    ProviderState &st = state();
    if (!st.active.load(std::memory_order_acquire)) return;
    const uint64_t vbl = ++st.last_guest_vblank;
    const uint64_t now_ns = steady_now_ns();
    tk_presentation_provider_note_vblank(vbl, now_ns);
    tk_sample_guest_state_globals(st);
}

void tk_hook_on_game_vsync_cb(CPUState *cpu, uint32_t address) {
    (void)cpu;
    (void)address;
    /* Guest VSyncCallback (0x8006A0A0) increments g_vblank_counter (0x8009F54C). */
    ProviderState &st = state();
    if (!st.active.load(std::memory_order_acquire)) return;
    tk_sample_guest_state_globals(st);
}

void tk_hook_on_joydrv_poll(CPUState *cpu, uint32_t address) {
    (void)cpu;
    (void)address;
    ProviderState &st = state();
    if (!st.active.load(std::memory_order_acquire)) return;
    tk_presentation_provider_note_controller_poll(st.last_guest_vblank, steady_now_ns(), 0u);
}

void tk_hook_on_frame_begin(CPUState *cpu, uint32_t address) {
    (void)cpu;
    (void)address;
    ProviderState &st = state();
    if (!st.active.load(std::memory_order_acquire)) return;
    tk_sample_guest_state_globals(st);
    tk_ensure_hook_frame_open(st);
}

void tk_hook_on_camera_setup(CPUState *cpu, uint32_t address) {
    (void)cpu;
    (void)address;
    ProviderState &st = state();
    if (!st.active.load(std::memory_order_acquire)) return;
    /* Function entry runs BEFORE game_camera_setup_proj writes 0x800A1C30;
     * open the frame here and mark camera dirty so the next post-setup mesh
     * submission (0x800787C4) or frame present (0x80069A90) refreshes it
     * even when game_camera_setup_proj is invoked again mid-frame. */
    tk_ensure_hook_frame_open(st);
    st.hook_camera_dirty = true;
}

void tk_hook_on_set_video_mode(CPUState *cpu, uint32_t address) {
    (void)address;
    ProviderState &st = state();
    if (!st.active.load(std::memory_order_acquire) || !cpu) return;
    st.scene_epoch.fetch_add(1u, std::memory_order_acq_rel);
    note_discontinuity(st, TK_PRES_DISC_DISPLAY_MODE_CHANGE);
}

void tk_hook_on_draw_actor(CPUState *cpu, uint32_t address) {
    (void)address;
    ProviderState &st = state();
    if (!st.active.load(std::memory_order_acquire) || !cpu) return;
    const uint32_t actor_ptr = cpu->gpr[4];
    st.hook_current_actor_ptr = actor_ptr;
    if (valid_ram_addr(actor_ptr, 8u, 2u)) {
        st.hook_current_actor_idx = static_cast<int16_t>(
            psx_mod_read_half(actor_ptr + TK_GAME_G_OBJECT_OFF_MODEL_ID));
    } else {
        st.hook_current_actor_idx = -1;
    }
}

#if defined(PSX_HAS_GAME_DISPATCH)
extern "C" bool tk_ws_picture_is_wide(void);      /* tk_widescreen_plugin.c; its header would pull the whole plugin into this file's test */
static bool s_set_drawn = false;      /* the arena since the last flip */
void tk_pres_correct_walls(void) {
    if (!s_set_drawn) return;
    s_set_drawn = false;
    if (tk_ws_picture_is_wide() && !tk_match_active()) {
        const int n = tkwide::correct();
        if (n) psx_mod_counter_add("tk.ws.walls_corrected", (uint32_t)n);
    }
}
#endif

void tk_hook_on_mesh_master(CPUState *cpu, uint32_t address) {
    (void)address;
    ProviderState &st = state();
    if (!st.active.load(std::memory_order_acquire) || !cpu) return;

    tk_ensure_hook_frame_open(st);
    if (!st.hook_frame_open || st.building_slot < 0) return;
    tk_capture_camera_from_guest_ram(st, cpu);

    /* Attribute this mesh submission by dynamic G_Objects[] slot (bounded by
     * g_num_objects @ 0x8009F768, stride 0x278; never hardcoded to 6), model_id,
     * char_id (+0x15C), and limb_hide_mask (+0x68) copied strictly by value. */
    const int32_t model_id = static_cast<int32_t>(cpu->gpr[4]);
    const uint32_t actor_va = st.hook_current_actor_ptr;
    int32_t actor_slot = -1;
    uint32_t limb_hide_mask = 0u;
    int16_t char_id = -1;
    PsxPresentationPose obj_pose = pose_identity();

    uint32_t max_objects = TK_GAME_G_OBJECTS_MIN_COUNT;
    if (valid_ram_addr(TK_GAME_ADDR_G_OBJECTS_COUNT, 4u, 4u)) {
        const uint32_t live_count = psx_mod_read_word(TK_GAME_ADDR_G_OBJECTS_COUNT);
        if (live_count > max_objects) {
            max_objects = std::min(live_count, TK_GAME_G_OBJECTS_MAX_COUNT);
        }
    }

    if (actor_va >= TK_GAME_ADDR_G_OBJECTS &&
        actor_va < TK_GAME_ADDR_G_OBJECTS + max_objects * TK_GAME_G_OBJECT_STRIDE &&
        ((actor_va - TK_GAME_ADDR_G_OBJECTS) % TK_GAME_G_OBJECT_STRIDE) == 0u &&
        valid_ram_addr(actor_va, TK_GAME_G_OBJECT_STRIDE, 4u)) {
        actor_slot = static_cast<int32_t>(
            (actor_va - TK_GAME_ADDR_G_OBJECTS) / TK_GAME_G_OBJECT_STRIDE);
        obj_pose = tk_pose_from_game_object(actor_va);
        if (valid_ram_addr(actor_va + TK_GAME_G_OBJECT_OFF_LIMB_MASK, 4u, 4u)) {
            limb_hide_mask = psx_mod_read_word(actor_va + TK_GAME_G_OBJECT_OFF_LIMB_MASK);
        }
        if (actor_slot >= 1 && actor_slot <= 4 &&
            valid_ram_addr(actor_va + TK_GAME_G_OBJECT_OFF_CHAR_ID, 2u, 2u)) {
            char_id = static_cast<int16_t>(
                psx_mod_read_half(actor_va + TK_GAME_G_OBJECT_OFF_CHAR_ID));
        }
    }

    uint64_t topo = fnv1a_init();
    fnv1a_mix(topo, model_id);
    fnv1a_mix(topo, char_id);
    fnv1a_mix(topo, limb_hide_mask);
    if (model_id >= 0) {
        const uint32_t model_va = TK_GAME_ADDR_G_MODELS +
                                  static_cast<uint32_t>(model_id) * TK_GAME_G_MODEL_STRIDE;
        if (valid_ram_addr(model_va + TK_GAME_G_MODEL_OFF_SUBOBJS, 4u, 4u)) {
            const uint32_t num_subobjs = psx_mod_read_word(model_va + TK_GAME_G_MODEL_OFF_SUBOBJS);
            fnv1a_mix(topo, num_subobjs);
        }
    }

    TkPresObjectDesc desc{};
    desc.object_id = (static_cast<uint64_t>(0x544Bu) << 48) |
                     (static_cast<uint64_t>(static_cast<uint32_t>(actor_slot + 1)) << 32) |
                     (static_cast<uint64_t>(static_cast<uint32_t>(model_id)) << 16) |
                     static_cast<uint64_t>(static_cast<uint16_t>(char_id));
    desc.lifetime_gen = st.overlay_generation.load(std::memory_order_acquire);
    desc.topology_hash = topo;
    desc.actor_index = (actor_slot >= 0) ? actor_slot : model_id;
    desc.bone_index = -1;
    desc.world_pose = obj_pose;
    if (model_id == 0 || actor_slot == 0) {
        desc.flags = TK_PRES_OBJ_ARENA;
    } else if (actor_slot >= 5) {
        desc.flags = TK_PRES_OBJ_RIGID;
    } else {
        desc.flags = TK_PRES_OBJ_SKELETAL;
    }
    uint32_t obj_idx = 0u;
    (void)tk_presentation_provider_add_object(&desc, &obj_idx);
    st.hook_current_actor_slot = actor_slot;
    st.hook_current_model_id = model_id;
    st.hook_current_char_id = char_id;
#if defined(PSX_HAS_GAME_DISPATCH)
    tk_gore_live_on_mesh_master(cpu, cpu->gpr[4]);
    tk_light_live_on_mesh_master(cpu->gpr[4]);
    if (cpu->gpr[4] == 0) s_set_drawn = true;
#endif
}

#if defined(PSX_HAS_GAME_DISPATCH)
/* Live GAME.EXE pre-cull 3D triangle batch capture (0x80076954 G3,
 * 0x80076C78 FT3, 0x800784A0 GT3). Read-only observation: NEVER mutates
 * guest RAM, GTE, or cycles, and skips immediately in Original policy. */
void tk_hook_on_tri_emitter(CPUState *cpu, uint32_t address, int prim_type) {
    (void)address;
    ProviderState &st = state();
    if (!st.active.load(std::memory_order_acquire) ||
        !captures(st) || !cpu) {
        return;
    }
    if (!st.hook_frame_open || st.building_slot < 0) return;

    SnapshotRecord &rec = st.slots[st.building_slot].snap;
    if (rec.refused || !rec.camera_valid) return;

    const uint32_t block_va = cpu->gpr[4];
    const int32_t face_count = static_cast<int32_t>(cpu->gpr[5]);
    if (face_count <= 0 || face_count > 4096) return;
    if ((block_va & 3u) != 0u) return;

    uint32_t stride = 0u, pkt0_ofs = 0u, pkt1_ofs = 0u, pkt_bytes = 0u, vptr_ofs = 0u;
    if (prim_type == 0) { /* POLY_G3 @ 0x80076954 */
        stride = 0x44u; pkt0_ofs = 0x04u; pkt1_ofs = 0x20u; pkt_bytes = 0x1Cu; vptr_ofs = 0x3Cu;
    } else if (prim_type == 1) { /* POLY_FT3 @ 0x80076C78 */
        stride = 0x4Cu; pkt0_ofs = 0x04u; pkt1_ofs = 0x24u; pkt_bytes = 0x20u; vptr_ofs = 0x44u;
    } else { /* POLY_GT3 @ 0x800784A0 */
        stride = 0x5Cu; pkt0_ofs = 0x04u; pkt1_ofs = 0x2Cu; pkt_bytes = 0x28u; vptr_ofs = 0x54u;
    }

    const uint32_t ucount = static_cast<uint32_t>(face_count);
    const uint64_t total_bytes = static_cast<uint64_t>(ucount) * stride + 4ull;
    if (total_bytes > 0x200000ull ||
        !valid_ram_addr(block_va, static_cast<uint32_t>(total_bytes), 4u)) {
        return;
    }

    /* Check bounded snapshot capacity before touching snapshot vectors so we
     * never poison/refuse a live frame on high-density arenas. */
    if (rec.objects.size() >= TK_PRES_MAX_OBJECTS ||
        rec.prims_3d.size() + ucount > TK_PRES_MAX_PRIMS_3D) {
        return;
    }

    /* Recover limb world transform (R_w, T_w).
     * Disassembly-verified render_mesh_master (0x800787C4) is the sole caller
     * of 0x80076954/0x80076C78/0x800784A0 (return PCs 0x8007910C/24/3C), keeps
     * the active limb index in $s5 (gpr[21]) and s5*0x20 at 0x34($sp), loads
     * g_bone_view_matrices[s5] (0x800C2788) into GTE ctrl[0..7], and leaves the
     * un-distorted world matrix in g_bone_world_matrices[s5] (0x800BDB38).
     * Read g_bone_world_matrices[s5] directly ONLY when all live proofs match
     * (call-site $ra, $s5/stack stride, exact view-matrix GTE match, and
     * R_c * M_w consistency); otherwise fall back to double-precision R_c^{-1} * R_v. */
    const double rv[9] = {
        static_cast<double>(static_cast<int16_t>(cpu->gte_ctrl[0] & 0xFFFFu)) / 4096.0,
        static_cast<double>(static_cast<int16_t>((cpu->gte_ctrl[0] >> 16) & 0xFFFFu)) / 4096.0,
        static_cast<double>(static_cast<int16_t>(cpu->gte_ctrl[1] & 0xFFFFu)) / 4096.0,
        static_cast<double>(static_cast<int16_t>((cpu->gte_ctrl[1] >> 16) & 0xFFFFu)) / 4096.0,
        static_cast<double>(static_cast<int16_t>(cpu->gte_ctrl[2] & 0xFFFFu)) / 4096.0,
        static_cast<double>(static_cast<int16_t>((cpu->gte_ctrl[2] >> 16) & 0xFFFFu)) / 4096.0,
        static_cast<double>(static_cast<int16_t>(cpu->gte_ctrl[3] & 0xFFFFu)) / 4096.0,
        static_cast<double>(static_cast<int16_t>((cpu->gte_ctrl[3] >> 16) & 0xFFFFu)) / 4096.0,
        static_cast<double>(static_cast<int16_t>(cpu->gte_ctrl[4] & 0xFFFFu)) / 4096.0
    };
    const double tv[3] = {
        static_cast<double>(static_cast<int32_t>(cpu->gte_ctrl[5])),
        static_cast<double>(static_cast<int32_t>(cpu->gte_ctrl[6])),
        static_cast<double>(static_cast<int32_t>(cpu->gte_ctrl[7]))
    };

    double rw[9]{};
    double tw[3]{};
    bool have_direct_world = false;
    uint32_t direct_limb_idx = 0u;
    const uint32_t expected_ra = (prim_type == 0) ? 0x8007910Cu
                               : (prim_type == 1) ? 0x80079124u
                                                  : 0x8007913Cu;
    const uint32_t cand_limb = cpu->gpr[21]; /* $s5 limb index in render_mesh_master */
    /* g_bone_world_matrices (0x800BDB38) spans 0xB90 bytes before 0x800BE6C8 (<92 entries). */
    if (cpu->gpr[31] == expected_ra && cand_limb < 92u &&
        valid_ram_addr(cpu->gpr[29] + 0x34u, 4u, 4u) &&
        psx_mod_read_word(cpu->gpr[29] + 0x34u) == cand_limb * 0x20u) {
        const uint32_t view_va = TK_GAME_ADDR_BONE_VIEW_MATRICES + cand_limb * 0x20u;
        const uint32_t world_va = TK_GAME_ADDR_BONE_WORLD_MATRICES + cand_limb * 0x20u;
        if (valid_ram_addr(view_va, 32u, 4u) && valid_ram_addr(world_va, 32u, 4u) &&
            psx_mod_read_word(view_va + 0x00u) == cpu->gte_ctrl[0] &&
            psx_mod_read_word(view_va + 0x04u) == cpu->gte_ctrl[1] &&
            psx_mod_read_word(view_va + 0x08u) == cpu->gte_ctrl[2] &&
            psx_mod_read_word(view_va + 0x0Cu) == cpu->gte_ctrl[3] &&
            (psx_mod_read_word(view_va + 0x10u) & 0xFFFFu) == (cpu->gte_ctrl[4] & 0xFFFFu) &&
            psx_mod_read_word(view_va + 0x14u) == cpu->gte_ctrl[5] &&
            psx_mod_read_word(view_va + 0x18u) == cpu->gte_ctrl[6] &&
            psx_mod_read_word(view_va + 0x1Cu) == cpu->gte_ctrl[7]) {
            double cand_rw[9]{};
            double cand_tw[3]{};
            for (uint32_t i = 0; i < 9u; ++i) {
                cand_rw[i] = static_cast<double>(
                    static_cast<int16_t>(psx_mod_read_half(world_va + i * 2u))) / 4096.0;
            }
            for (uint32_t i = 0; i < 3u; ++i) {
                cand_tw[i] = static_cast<double>(
                    static_cast<int32_t>(psx_mod_read_word(world_va + 0x14u + i * 4u)));
            }
            double pred_rv[9]{};
            mat3_mul(rec.camera_raw_linear, cand_rw, pred_rv);
            bool consistent = true;
            for (int i = 0; i < 9; ++i) {
                if (!std::isfinite(pred_rv[i]) || std::fabs(pred_rv[i] - rv[i]) > 0.02) {
                    consistent = false;
                    break;
                }
            }
            for (int r = 0; consistent && r < 3; ++r) {
                const double pred_t = rec.camera_raw_linear[r * 3 + 0] * cand_tw[0] +
                                      rec.camera_raw_linear[r * 3 + 1] * cand_tw[1] +
                                      rec.camera_raw_linear[r * 3 + 2] * cand_tw[2] +
                                      rec.camera_raw_translation[r];
                if (!std::isfinite(pred_t) || std::fabs(pred_t - tv[r]) > 8.0) {
                    consistent = false;
                }
            }
            if (consistent) {
                std::memcpy(rw, cand_rw, sizeof(rw));
                std::memcpy(tw, cand_tw, sizeof(tw));
                have_direct_world = true;
                direct_limb_idx = cand_limb;
            }
        }
    }

    if (!have_direct_world) {
        double rc_inv[9]{};
        if (!mat3_invert(rec.camera_raw_linear, rc_inv)) return;
        mat3_mul(rc_inv, rv, rw);
        const double dt[3] = {
            tv[0] - rec.camera_raw_translation[0],
            tv[1] - rec.camera_raw_translation[1],
            tv[2] - rec.camera_raw_translation[2]
        };
        for (int r = 0; r < 3; ++r) {
            tw[r] = rc_inv[r * 3 + 0] * dt[0] +
                    rc_inv[r * 3 + 1] * dt[1] +
                    rc_inv[r * 3 + 2] * dt[2];
            if (!std::isfinite(tw[r])) return;
        }
    }

    double scales[3]{};
    double rw_norm[9]{};
    for (int col = 0; col < 3; ++col) {
        const double len = std::hypot(std::hypot(rw[col], rw[3 + col]), rw[6 + col]);
        if (!std::isfinite(len) || len < 1e-6) return;
        scales[col] = len;
        rw_norm[0 + col] = rw[0 + col] / len;
        rw_norm[3 + col] = rw[3 + col] / len;
        rw_norm[6 + col] = rw[6 + col] / len;
    }
    const double det_norm = mat3_det(rw_norm);
    if (!std::isfinite(det_norm) || std::fabs(det_norm) < 1e-4) return;
    if (det_norm < -1e-4) {
        scales[0] = -scales[0];
        rw_norm[0] = -rw_norm[0];
        rw_norm[3] = -rw_norm[3];
        rw_norm[6] = -rw_norm[6];
    }
    double qw_mat[9]{};
    if (!mat3_polar_ortho(rw_norm, qw_mat)) return;
    TkQuat qw{};
    if (!tk_mat3_to_quat(qw_mat, &qw, nullptr)) return;

    PsxPresentationPose limb_pose{};
    limb_pose.position[0] = tw[0];
    limb_pose.position[1] = tw[1];
    limb_pose.position[2] = tw[2];
    pose_set_quat(limb_pose, qw);
    limb_pose.scale[0] = scales[0];
    limb_pose.scale[1] = scales[1];
    limb_pose.scale[2] = scales[2];
    if (!pose_is_valid(limb_pose)) return;

    uint64_t limb_id = fnv1a_init();
    fnv1a_mix(limb_id, st.hook_current_actor_slot);
    fnv1a_mix(limb_id, st.hook_current_model_id);
    fnv1a_mix(limb_id, st.hook_current_char_id);
    fnv1a_mix(limb_id, prim_type);
    fnv1a_mix(limb_id, static_cast<uint32_t>(block_va & 0x1FFFFFu));
    limb_id = (static_cast<uint64_t>(0x544Cu) << 48) | (limb_id & 0x0000FFFFFFFFFFFFull);

    uint64_t topo = fnv1a_init();
    fnv1a_mix(topo, st.hook_current_model_id);
    fnv1a_mix(topo, st.hook_current_char_id);
    fnv1a_mix(topo, prim_type);
    fnv1a_mix(topo, ucount);

    TkPresObjectDesc desc{};
    desc.object_id = limb_id;
    desc.lifetime_gen = st.overlay_generation.load(std::memory_order_acquire);
    desc.topology_hash = topo;
    desc.actor_index = (st.hook_current_actor_slot >= 0) ? st.hook_current_actor_slot
                                                         : st.hook_current_model_id;
    desc.bone_index = have_direct_world ? static_cast<int32_t>(direct_limb_idx)
                                        : static_cast<int32_t>(block_va & 0xFFFFu);
    desc.world_pose = limb_pose;
    if (st.hook_current_model_id == 0 || st.hook_current_actor_slot == 0) {
        desc.flags = TK_PRES_OBJ_ARENA;
    } else if (st.hook_current_actor_slot >= 5) {
        desc.flags = TK_PRES_OBJ_RIGID;
    } else {
        desc.flags = TK_PRES_OBJ_SKELETAL;
    }

    uint32_t obj_idx = 0u;
    if (!tk_presentation_provider_add_object(&desc, &obj_idx)) return;

    /* A model corner seen through one limb matrix: the same key every frame. */
    uint64_t limb_key = tk_screen_hash(static_cast<uint32_t>(st.hook_current_actor_slot + 1), static_cast<uint32_t>(st.hook_current_model_id));
    limb_key = tk_screen_hash(limb_key, cpu->gpr[31] == expected_ra ? cand_limb : 0xFFFFu);
    const uint32_t actor = st.hook_current_actor_slot >= 1 && st.hook_current_actor_slot <= 4 ? static_cast<uint32_t>(st.hook_current_actor_slot) : 0u;
    if (actor && have_direct_world && direct_limb_idx < 32u) {
        ProviderState::Limb &l = st.limbs[actor - 1u][direct_limb_idx];
        if (l.serial != rec.serial) {
            double turn = 0, way = 0;
            for (int i = 0; i < 9; ++i) turn += l.r[i] * rw[i];
            for (int i = 0; i < 3; ++i) way += (tw[i] - l.t[i]) * (tw[i] - l.t[i]);
            if (l.serial + 1u == rec.serial && (turn < 1.0 || way > 512.0 * 512.0)) ++st.limbs_turned[actor - 1u];
            l.serial = rec.serial;
            std::memcpy(l.r, rw, sizeof(l.r));
            std::memcpy(l.t, tw, sizeof(l.t));
        }
    }

    uint32_t buf_sel = 0u;
    if (valid_ram_addr(TK_GAME_ADDR_FB_INDEX, 4u, 4u)) {
        buf_sel = (psx_mod_read_word(TK_GAME_ADDR_FB_INDEX) != 0u) ? 1u : 0u;
    }
    const uint32_t pkt_ofs = buf_sel ? pkt1_ofs : pkt0_ofs;
    const uint32_t draw_e1 = rec.draw_e1;
    const uint32_t draw_e2 = rec.draw_e2;

    for (uint32_t f = 0u; f < ucount; ++f) {
        const uint32_t rec_va = block_va + f * stride;
        const uint32_t pkt_va = rec_va + pkt_ofs;
        const uint32_t vptr_va = rec_va + vptr_ofs;
        if (!valid_ram_addr(pkt_va, pkt_bytes, 4u) || !valid_ram_addr(vptr_va, 12u, 4u)) {
            continue;
        }

        TkPresPrim3D prim{};
        prim.object_index = obj_idx;
        prim.draw_order = ++st.hook_draw_order;
        prim.otz = 256u;
        prim.vertex_count = 3u;
        prim.texture_window = draw_e2 & 0x000FFFFFu;
        prim.affine_uv = st.perspective_uv.load(std::memory_order_acquire) ? 0u : 1u;
        prim.clip[0] = clamp_i16(rec.draw_clip[0], 0, kVramW - 1);
        prim.clip[1] = clamp_i16(rec.draw_clip[1], 0, kVramH - 1);
        prim.clip[2] = clamp_i16(rec.draw_clip[2], prim.clip[0], kVramW - 1);
        prim.clip[3] = clamp_i16(rec.draw_clip[3], prim.clip[1], kVramH - 1);
        prim.wide_prim.world = 1u;

        bool verts_ok = true;
        std::array<uint64_t, 3> corner{};
        for (uint32_t c = 0u; c < 3u; ++c) {
            const uint32_t v_va = psx_mod_read_word(vptr_va + c * 4u);
            if (v_va == 0u || !valid_ram_addr(v_va, 8u, 4u)) {
                verts_ok = false;
                break;
            }
            corner[c] = (tk_screen_hash(limb_key, v_va) & ~uint64_t{7}) | actor;
            prim.local_pos[c][0] = static_cast<double>(static_cast<int16_t>(psx_mod_read_half(v_va + 0u)));
            prim.local_pos[c][1] = static_cast<double>(static_cast<int16_t>(psx_mod_read_half(v_va + 2u)));
            prim.local_pos[c][2] = static_cast<double>(static_cast<int16_t>(psx_mod_read_half(v_va + 4u)));
        }
        if (!verts_ok) continue;
        st.hook_corners[pkt_va & 0x1FFFFCu] = corner;

        const uint32_t w1 = psx_mod_read_word(pkt_va + 4u);
        const uint8_t op = static_cast<uint8_t>((w1 >> 24) & 0xFFu);
        prim.gp0_opcode = op ? op : ((prim_type == 0) ? 0x30u : (prim_type == 1 ? 0x24u : 0x34u));
        const bool semi = (prim.gp0_opcode & 0x02u) != 0u;
        const bool raw_tex = (prim.gp0_opcode & 0x01u) != 0u;
        uint32_t mflags = (st.allow_dither.load(std::memory_order_acquire) && ((draw_e1 & (1u << 9)) != 0u))
                              ? PSX_PRESENTATION_DITHER
                              : 0u;

        if (prim_type == 0) { /* POLY_G3 */
            prim.rgba[0] = (w1 & 0x00FFFFFFu) | 0xFF000000u;
            prim.rgba[1] = (psx_mod_read_word(pkt_va + 12u) & 0x00FFFFFFu) | 0xFF000000u;
            prim.rgba[2] = (psx_mod_read_word(pkt_va + 20u) & 0x00FFFFFFu) | 0xFF000000u;
            prim.texpage = sanitize_texpage(static_cast<uint16_t>(draw_e1 & 0x1FFu));
            prim.semi_mode = semi ? static_cast<int16_t>((draw_e1 >> 5) & 3u) : static_cast<int16_t>(-1);
        } else if (prim_type == 1) { /* POLY_FT3 */
            const uint32_t flat_rgb = (w1 & 0x00FFFFFFu) | 0xFF000000u;
            prim.rgba[0] = prim.rgba[1] = prim.rgba[2] = flat_rgb;
            const uint32_t uv0_clut = psx_mod_read_word(pkt_va + 12u);
            const uint32_t uv1_tp = psx_mod_read_word(pkt_va + 20u);
            const uint32_t uv2_pad = psx_mod_read_word(pkt_va + 28u);
            prim.uv[0][0] = static_cast<float>(uv0_clut & 0xFFu);
            prim.uv[0][1] = static_cast<float>((uv0_clut >> 8) & 0xFFu);
            prim.uv[1][0] = static_cast<float>(uv1_tp & 0xFFu);
            prim.uv[1][1] = static_cast<float>((uv1_tp >> 8) & 0xFFu);
            prim.uv[2][0] = static_cast<float>(uv2_pad & 0xFFu);
            prim.uv[2][1] = static_cast<float>((uv2_pad >> 8) & 0xFFu);
            const uint16_t clut = static_cast<uint16_t>(uv0_clut >> 16);
            const uint16_t tp = static_cast<uint16_t>(uv1_tp >> 16);
            prim.clut_x = static_cast<uint16_t>((clut & 0x3Fu) * 16u);
            prim.clut_y = static_cast<uint16_t>((clut >> 6) & 0x1FFu);
            prim.texpage = sanitize_texpage(tp);
            mflags |= PSX_PRESENTATION_TEXTURED;
            if (raw_tex) mflags |= PSX_PRESENTATION_RAW_TEXTURE;
            prim.semi_mode = semi ? static_cast<int16_t>((tp >> 5) & 3u) : static_cast<int16_t>(-1);
        } else { /* POLY_GT3 */
            prim.rgba[0] = (w1 & 0x00FFFFFFu) | 0xFF000000u;
            prim.rgba[1] = (psx_mod_read_word(pkt_va + 16u) & 0x00FFFFFFu) | 0xFF000000u;
            prim.rgba[2] = (psx_mod_read_word(pkt_va + 28u) & 0x00FFFFFFu) | 0xFF000000u;
            const uint32_t uv0_clut = psx_mod_read_word(pkt_va + 12u);
            const uint32_t uv1_tp = psx_mod_read_word(pkt_va + 24u);
            const uint32_t uv2_pad = psx_mod_read_word(pkt_va + 36u);
            prim.uv[0][0] = static_cast<float>(uv0_clut & 0xFFu);
            prim.uv[0][1] = static_cast<float>((uv0_clut >> 8) & 0xFFu);
            prim.uv[1][0] = static_cast<float>(uv1_tp & 0xFFu);
            prim.uv[1][1] = static_cast<float>((uv1_tp >> 8) & 0xFFu);
            prim.uv[2][0] = static_cast<float>(uv2_pad & 0xFFu);
            prim.uv[2][1] = static_cast<float>((uv2_pad >> 8) & 0xFFu);
            const uint16_t clut = static_cast<uint16_t>(uv0_clut >> 16);
            const uint16_t tp = static_cast<uint16_t>(uv1_tp >> 16);
            prim.clut_x = static_cast<uint16_t>((clut & 0x3Fu) * 16u);
            prim.clut_y = static_cast<uint16_t>((clut >> 6) & 0x1FFu);
            prim.texpage = sanitize_texpage(tp);
            mflags |= PSX_PRESENTATION_TEXTURED;
            if (raw_tex) mflags |= PSX_PRESENTATION_RAW_TEXTURE;
            prim.semi_mode = semi ? static_cast<int16_t>((tp >> 5) & 3u) : static_cast<int16_t>(-1);
        }

        prim.material_flags = mflags;
        if (mflags & PSX_PRESENTATION_TEXTURED) {
            uint16_t umin = 255u, vmin = 255u, umax = 0u, vmax = 0u;
            for (int c = 0; c < 3; ++c) {
                const uint16_t u = static_cast<uint16_t>(std::clamp(prim.uv[c][0], 0.0f, 255.0f));
                const uint16_t v = static_cast<uint16_t>(std::clamp(prim.uv[c][1], 0.0f, 255.0f));
                if (u < umin) umin = u;
                if (v < vmin) vmin = v;
                if (u > umax) umax = u;
                if (v > vmax) vmax = v;
            }
            prim.uv_limits[0] = umin;
            prim.uv_limits[1] = vmin;
            prim.uv_limits[2] = umax;
            prim.uv_limits[3] = vmax;
        }
        (void)tk_presentation_provider_add_prim_3d(&prim);
    }
}
#endif /* PSX_HAS_GAME_DISPATCH */

uint32_t tk_list_word(void *, uint32_t addr) { return psx_mod_read_word(addr); }
bool tk_list_precise(void *, uint32_t addr, uint32_t word, int x, int y, double *px, double *py, double *z) {
    if (!gte_geometry_correction_enabled()) return false;
    int32_t x16 = x * 65536, y16 = y * 65536;
    uint16_t sz = 0;
    if (pgxp_probe_precise_vertex(addr, word, x, y) == PGXP_SRC_NATIVE ||
        pgxp_get_precise_vertex(addr, word, x, y, &x16, &y16, &sz) == PGXP_SRC_NATIVE) return false;
    *px = x16 / 65536.0;
    *py = y16 / 65536.0;
    if (gte_precision_load_word(addr, word, nullptr, nullptr, &sz) && sz) {
        *z = sz;
        if (sz == 65535u) {
            const float full = pgxp_get_unclamped_depth(addr, word);
            if (full > 0.0f) *z = full;
        }
    }
    return true;
}
const uint64_t *tk_list_corners(void *user, uint32_t packet) {
    const auto &map = static_cast<ProviderState *>(user)->hook_corners;
    const auto it = map.find(packet);
    return it == map.end() ? nullptr : it->second.data();
}
bool tk_list_skip(void *, uint32_t, const uint32_t *w) {
    return (w[0] >> 24) == 0x2Eu && psx_title_is_fighter_blob(w[0], w[2], w[4], w[6], w[8]) &&
           psx_title_suppress_fighter_blobs();
}
void tk_list_wide(void *, uint32_t addr, const uint32_t *w, uint32_t n, PsxPresentationWidePrimitive *out) {
    gpu_ws_presentation_primitive(addr, w, n, out);
}

TkScreenEnv tk_list_env() {
    GpuDrawingEnvironment env{};
    gpu_get_drawing_environment(&env);
    TkScreenEnv e;
    e.left = static_cast<int>(env.area.left);
    e.top = static_cast<int>(env.area.top);
    e.right = static_cast<int>(env.area.right);
    e.bottom = static_cast<int>(env.area.bottom);
    e.ofs_x = env.area.offset_x;
    e.ofs_y = env.area.offset_y;
    e.e1 = env.mode;
    e.e2 = env.texture_window;
    return e;
}
TkScreenListIo tk_list_io(ProviderState &st, bool wide) {
    TkScreenListIo io;
    io.user = &st;
    io.word = tk_list_word;
    io.command_words = [](uint8_t op) { return gpu_gp0_command_word_count(op); };
    io.precise = tk_list_precise;
    io.corners = tk_list_corners;
    io.skip = tk_list_skip;
    if (wide) io.wide = tk_list_wide;
    return io;
}

/* The game prints text straight to the GPU after its list, over the finished
 * page. It is on display while the in-between picture is shown. */
void tk_hook_on_draw_prim(CPUState *cpu, uint32_t address) {
    (void)address;
    ProviderState &st = state();
    if (!cpu || !st.active.load(std::memory_order_acquire) || !captures(st)) {
        st.hook_overlay.clear();        /* no list takes it now: the first one after a match would show it */
        st.hook_overlay_ok = true;
        return;
    }
    const size_t from = st.hook_overlay.size();
    if (!tk_screen_list_decode(tk_list_io(st, false), cpu->gpr[4], tk_list_env(), TK_PRES_MAX_DISCRETE_2D, st.hook_overlay, true)) st.hook_overlay_ok = false;
    /* Same placement the renderer gives packets without a list address. */
    for (size_t i = from; i < st.hook_overlay.size(); ++i) st.hook_overlay[i].wide.hud_delta = gpu_ws_get_direct_hud_delta();
}

/* The frame's own list at its DMA kick: the draw environment is set, and the
 * widescreen plugin has already placed the HUD. */
void tk_capture_screen_list(ProviderState &st, uint32_t head) {
    SnapshotRecord &rec = st.slots[st.building_slot].snap;
    const TkScreenEnv e = tk_list_env();
    rec.overlay.swap(st.hook_overlay);
    const bool overlay_ok = st.hook_overlay_ok;
    st.hook_overlay.clear();
    st.hook_overlay_ok = true;
    if (rec.wide_layout.active) gpu_ws_presentation_layout(e.left, e.right - e.left + 1, &rec.wide_layout);
    const TkScreenListIo io = tk_list_io(st, rec.wide_layout.active != 0);
    if (!overlay_ok || !tk_screen_list_decode(io, head, e, TK_PRES_MAX_TRIANGLES / 2u, rec.screen)) {
        st.list_refused.fetch_add(1u, std::memory_order_relaxed);
        st.screen_motion.clear();
        return;
    }
    uint32_t held = 0;
    for (uint32_t i = 0; i < 4u; ++i) if (st.limbs_turned[i] >= 4) held |= 2u << i;
    const TkScreenListStats got = st.screen_motion.pair(rec.screen, rec.serial == st.screen_motion_serial + 1u, held);
    st.screen_motion_serial = rec.serial;
    st.list_prims.store(got.prims, std::memory_order_relaxed);
    st.list_moved.store(got.moved, std::memory_order_relaxed);
    st.list_held_3d.store(got.held_3d, std::memory_order_relaxed);
    st.list_held_area.store(got.area_3d > 0 ? static_cast<uint32_t>(1000.0 * got.held_area_3d / got.area_3d) : 0u, std::memory_order_relaxed);
    rec.screen_ready = true;
}

void tk_hook_on_draw_otag(CPUState *cpu, uint32_t address) {
    (void)address;
    ProviderState &st = state();
    if (!st.active.load(std::memory_order_acquire) || !st.hook_frame_open) return;
    st.hook_list_head = cpu ? cpu->gpr[4] : 0u;
#if !defined(PSX_HAS_GAME_DISPATCH)
    tk_presentation_provider_on_list_kick(st.hook_list_head);
#endif
}

void tk_hook_on_flip_frame(CPUState *cpu, uint32_t address) {
    (void)address;
    ProviderState &st = state();
    if (st.active.load(std::memory_order_acquire)) {
        /* Clean capture boundary right at game_frame_present (0x80069A90) after
         * arena (0x8002A7C8), fighters (0x8002A804), and props (0x8002A8D0) finished. */
        tk_sample_guest_state_globals(st);
        if (st.hook_frame_open) {
            tk_capture_camera_from_guest_ram(st, cpu);
        }
        st.hook_current_actor_ptr = 0u;
        st.hook_current_actor_idx = -1;
        st.hook_current_actor_slot = -1;
        st.hook_current_model_id = -1;
        st.hook_current_char_id = -1;
    }
#if defined(PSX_HAS_GAME_DISPATCH)
    tk_frame_on_flip();
    tk_gore_live_on_flip(cpu);
    tk_light_live_on_flip();
    tk_pres_correct_walls();
#endif
}

/* =========================================================================
 * Plugin Lifecycle, Self-Activation, CLI Override & Debug Command Bridge
 * ========================================================================= */

bool parse_motion_option(const char *value, TkPresProviderConfig &cfg) {
    if (!value || !value[0]) return false;
    if (std::strcmp(value, "original") == 0) {
        cfg.policy = TK_POLICY_ORIGINAL;
        cfg.target_fps = 0;
        return true;
    }
    if (std::strcmp(value, "uncapped") == 0) {
        cfg.policy = TK_POLICY_UNCAPPED;
        cfg.target_fps = 0;
        cfg.vsync_requested = false;
        return true;
    }
    char *end = nullptr;
    const long fps = std::strtol(value, &end, 10);
    if (end && end != value && *end == '\0') {
        if (fps == PSX_PRESENTATION_FPS_UNCAPPED) {
            cfg.policy = TK_POLICY_UNCAPPED;
            cfg.target_fps = 0;
            cfg.vsync_requested = false;
            return true;
        }
        if (fps >= 1 && fps <= 1000) {
            cfg.policy = TK_POLICY_FIXED_CAP;
            cfg.target_fps = static_cast<int>(fps);
            return true;
        }
    }
    return false;
}

/* Honor CLI --motion-mode / --target-fps (PSX_MOTION_MODE, PSX_TARGET_FPS, or
 * an explicit psx_presentation_gpu_target_fps() set by main.cpp:23336) over
 * the default policy. */
bool apply_cli_motion_override(TkPresProviderConfig &cfg) {
    if (const char *env_mm = std::getenv("PSX_MOTION_MODE")) {
        if (env_mm[0] && parse_motion_option(env_mm, cfg)) {
            return true;
        }
    }
    if (const char *env_tf = std::getenv("PSX_TARGET_FPS")) {
        if (env_tf[0] && parse_motion_option(env_tf, cfg)) {
            return true;
        }
    }
    const int gpu_fps = psx_presentation_gpu_target_fps();
    if (gpu_fps == PSX_PRESENTATION_FPS_UNCAPPED) {
        cfg.policy = TK_POLICY_UNCAPPED;
        cfg.target_fps = 0;
        cfg.vsync_requested = false;
        return true;
    }
    if (gpu_fps >= 1 && gpu_fps <= 1000) {
        cfg.policy = TK_POLICY_FIXED_CAP;
        cfg.target_fps = gpu_fps;
        return true;
    }
    return false;
}

void resolve_effective_startup_config(TkPresProviderConfig &cfg, bool include_saved_settings) {
    ProviderState &st = state();
    tk_presentation_config_default(&cfg);
    if (include_saved_settings) {
        std::lock_guard<std::mutex> lock(st.config_mutex);
        if (st.has_explicit_config) {
            cfg = st.saved_settings_cfg;
        }
    }
    char opt[32]{};
    if (psx_mod_option_value(TK_PRES_PACKAGE_ID, TK_PRES_FEATURE_ID,
                             "motion-mode", opt, sizeof(opt))) {
        (void)parse_motion_option(opt, cfg);
    }
    (void)apply_cli_motion_override(cfg);
}

#if defined(PSX_HAS_GAME_DISPATCH)
/* Always-on guarded direct pre-hooks for full runtime builds where title.toml
 * sets preloaded_mods = "NONE" (survives mod_runtime_activate_plugins() and
 * skips cleanly when a mod plan already armed psx_mod_function_entry). */
static constexpr uint32_t kTkSlusVsyncCbAddr = 0x801AD014u;
static constexpr uint32_t kGuardSlusVsyncCb[4] = {
    0x27BDFFE8u, 0xAFBF0010u, 0x0C068C1Fu, 0x00000000u
};
static constexpr uint32_t kGuardGameVsyncCb[4] = {
    0x3C03800Cu, 0x2463FCF8u, 0x8F8204FCu, 0x24040056u
};
static constexpr uint32_t kGuardGameJoydrvPoll[4] = {
    0x27BDFFE0u, 0xAFB20018u, 0x00809021u, 0x3242001Cu
};
static constexpr uint32_t kGuardGameFrameBegin[4] = {
    0x8F8208D8u, 0x27BDFFE8u, 0xAFBF0014u, 0xAFB00010u
};
static constexpr uint32_t kGuardGameFlipFrame[4] = {
    0x27BDFFE8u, 0xAFBF0014u, 0x0C019AA4u, 0xAFB00010u
};
static constexpr uint32_t kGuardGameCameraSetup[4] = {
    0x27BDFFB8u, 0xAFB5003Cu, 0x3C15800Au, 0x3C028009u
};
static constexpr uint32_t kGuardGameDrawOtag[4] = {
    0x3C028009u, 0x90427986u, 0x27BDFFE8u, 0xAFB00010u
};
static constexpr uint32_t kGuardGameDrawPrim[4] = {
    0x27BDFFE0u, 0xAFB00010u, 0x00808021u, 0x3C028009u
};
static constexpr uint32_t kGuardGameDrawActor[4] = {
    0x27BDFFE0u, 0xAFB10014u, 0x00808821u, 0xAFBF0018u
};
static constexpr uint32_t kGuardGameMeshMaster[4] = {
    0x27BDFFA0u, 0xAFBE0058u, 0x0080F021u, 0x3C02800Au
};
static constexpr uint32_t kGuardGameSetVideoMode[4] = {
    0x27BDFFD8u, 0xAFB00018u, 0x00808021u, 0xAFB1001Cu
};
static constexpr uint32_t kGuardGameTriG3[4] = {
    0x27BDFFE8u, 0x24890004u, 0x248B003Cu, 0x3C1900FFu
};
static constexpr uint32_t kGuardGameTriFt3[4] = {
    0x27BDFFE8u, 0x24890004u, 0x248B0044u, 0x3C1900FFu
};
static constexpr uint32_t kGuardGameTriGt3[4] = {
    0x27BDFFE8u, 0x24890004u, 0x248B0054u, 0x3C1900FFu
};

void tk_pres_ensure_direct_active(void) {
    ProviderState &st = state();
    if (st.active.load(std::memory_order_acquire) &&
        st.cli_override_synced.load(std::memory_order_acquire)) {
        return;
    }
    TkPresProviderConfig cfg{};
    resolve_effective_startup_config(cfg, /*include_saved_settings=*/true);
    (void)tk_presentation_provider_activate(&cfg);
    st.cli_override_synced.store(true, std::memory_order_release);
}

int tk_pres_ov_slus_vsync(CPUState *cpu) {
    (void)cpu;
    tk_pres_ensure_direct_active();
    return 0;
}
int tk_pres_ov_game_vsync(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_GAME_ADDR_VSYNC_CALLBACK)) return 0;
    tk_pres_ensure_direct_active();
    tk_hook_on_vblank();
    tk_hook_on_game_vsync_cb(cpu, TK_GAME_ADDR_VSYNC_CALLBACK);
    return 0;
}
int tk_pres_ov_joydrv_poll(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_GAME_ADDR_JOYDRV_POLL_COMBAT)) return 0;
    tk_pres_ensure_direct_active();
    tk_hook_on_joydrv_poll(cpu, TK_GAME_ADDR_JOYDRV_POLL_COMBAT);
    return 0;
}
int tk_pres_ov_frame_begin(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_GAME_ADDR_FRAME_BEGIN)) return 0;
    tk_pres_ensure_direct_active();
    tk_hook_on_frame_begin(cpu, TK_GAME_ADDR_FRAME_BEGIN);
    return 0;
}
int tk_pres_ov_flip_frame(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_GAME_ADDR_FLIP_FRAME)) return 0;
    tk_pres_ensure_direct_active();
    tk_hook_on_flip_frame(cpu, TK_GAME_ADDR_FLIP_FRAME);
    return 0;
}
int tk_pres_ov_camera_setup(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_GAME_ADDR_CAMERA_SETUP_PROJ)) return 0;
    tk_pres_ensure_direct_active();
    tk_hook_on_camera_setup(cpu, TK_GAME_ADDR_CAMERA_SETUP_PROJ);
    return 0;
}
int tk_pres_ov_draw_otag(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_GAME_ADDR_DRAW_OTAG)) return 0;
    tk_pres_ensure_direct_active();
    tk_hook_on_draw_otag(cpu, TK_GAME_ADDR_DRAW_OTAG);
    return 0;
}
int tk_pres_ov_draw_prim(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_GAME_ADDR_DRAW_PRIM)) return 0;
    tk_pres_ensure_direct_active();
    tk_hook_on_draw_prim(cpu, TK_GAME_ADDR_DRAW_PRIM);
    return 0;
}

int tk_pres_ov_draw_actor(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_GAME_ADDR_DRAW_ACTOR)) return 0;
    tk_pres_ensure_direct_active();
    tk_hook_on_draw_actor(cpu, TK_GAME_ADDR_DRAW_ACTOR);
    return 0;
}
int tk_pres_ov_mesh_master(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_GAME_ADDR_MESH_RENDER_MASTER)) return 0;
    tk_pres_ensure_direct_active();
    tk_hook_on_mesh_master(cpu, TK_GAME_ADDR_MESH_RENDER_MASTER);
    return 0;
}
int tk_pres_ov_set_video_mode(CPUState *cpu) {
    if (psx_mod_function_entry_has_hook(TK_GAME_ADDR_SET_VIDEO_MODE)) return 0;
    tk_pres_ensure_direct_active();
    tk_hook_on_set_video_mode(cpu, TK_GAME_ADDR_SET_VIDEO_MODE);
    return 0;
}
int tk_pres_ov_tri_g3(CPUState *cpu) {
    tk_pres_ensure_direct_active();
    tk_hook_on_tri_emitter(cpu, TK_GAME_ADDR_TRI_POLY_G3, 0);
    return 0;
}
int tk_pres_ov_tri_ft3(CPUState *cpu) {
    tk_pres_ensure_direct_active();
    tk_hook_on_tri_emitter(cpu, TK_GAME_ADDR_TRI_POLY_FT3, 1);
    return 0;
}
int tk_pres_ov_tri_gt3(CPUState *cpu) {
    tk_pres_ensure_direct_active();
    tk_hook_on_tri_emitter(cpu, TK_GAME_ADDR_TRI_POLY_GT3, 2);
    return 0;
}

void tk_pres_install_direct_prehooks(void) {
    ProviderState &st = state();
    if (st.direct_hooks_installed.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    (void)func_override_add_guarded("tk.pres.slus.vsync", kTkSlusVsyncCbAddr,
                                    tk_pres_ov_slus_vsync, kGuardSlusVsyncCb, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.pres.game.vsync", TK_GAME_ADDR_VSYNC_CALLBACK,
                                    tk_pres_ov_game_vsync, kGuardGameVsyncCb, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.pres.game.joydrv", TK_GAME_ADDR_JOYDRV_POLL_COMBAT,
                                    tk_pres_ov_joydrv_poll, kGuardGameJoydrvPoll, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.pres.game.frame_begin", TK_GAME_ADDR_FRAME_BEGIN,
                                    tk_pres_ov_frame_begin, kGuardGameFrameBegin, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.pres.game.flip_frame", TK_GAME_ADDR_FLIP_FRAME,
                                    tk_pres_ov_flip_frame, kGuardGameFlipFrame, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.pres.game.camera_setup", TK_GAME_ADDR_CAMERA_SETUP_PROJ,
                                    tk_pres_ov_camera_setup, kGuardGameCameraSetup, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.pres.game.draw_otag", TK_GAME_ADDR_DRAW_OTAG,
                                    tk_pres_ov_draw_otag, kGuardGameDrawOtag, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.pres.game.draw_prim", TK_GAME_ADDR_DRAW_PRIM,
                                    tk_pres_ov_draw_prim, kGuardGameDrawPrim, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.pres.game.draw_actor", TK_GAME_ADDR_DRAW_ACTOR,
                                    tk_pres_ov_draw_actor, kGuardGameDrawActor, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.pres.game.mesh_master", TK_GAME_ADDR_MESH_RENDER_MASTER,
                                    tk_pres_ov_mesh_master, kGuardGameMeshMaster, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.pres.game.set_video_mode", TK_GAME_ADDR_SET_VIDEO_MODE,
                                    tk_pres_ov_set_video_mode, kGuardGameSetVideoMode, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.pres.game.tri_g3", TK_GAME_ADDR_TRI_POLY_G3,
                                    tk_pres_ov_tri_g3, kGuardGameTriG3, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.pres.game.tri_ft3", TK_GAME_ADDR_TRI_POLY_FT3,
                                    tk_pres_ov_tri_ft3, kGuardGameTriFt3, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.pres.game.tri_gt3", TK_GAME_ADDR_TRI_POLY_GT3,
                                    tk_pres_ov_tri_gt3, kGuardGameTriGt3, 4, FO_CREDIT_SELF);
    func_override_install();
}
#endif /* PSX_HAS_GAME_DISPATCH */

void tk_pres_mod_init(void) {
#if defined(PSX_HAS_GAME_DISPATCH)
    tk_pres_install_direct_prehooks();
#endif
    ProviderState &st = state();
    if (!st.active.load(std::memory_order_acquire)) {
        TkPresProviderConfig cfg{};
        resolve_effective_startup_config(cfg, /*include_saved_settings=*/true);
        (void)tk_presentation_provider_activate(&cfg);
    }
}

void tk_pres_mod_activate(void) {
#if defined(PSX_HAS_GAME_DISPATCH)
    tk_pres_install_direct_prehooks();
#endif
    TkPresProviderConfig cfg{};
    resolve_effective_startup_config(cfg, /*include_saved_settings=*/false);
    (void)tk_presentation_provider_activate(&cfg);
    state().cli_override_synced.store(true, std::memory_order_release);
}

void tk_pres_mod_deactivate(void) {
    state().cli_override_synced.store(false, std::memory_order_release);
    tk_presentation_provider_deactivate();
}

void tk_pres_mod_savestate_restore(void) {
    tk_presentation_provider_reset(TK_PRES_DISC_SCENE_CUT);
}

int tk_pres_mod_option_changed(const char *option_id, const char *value) {
    ProviderState &st = state();
    if (!st.active.load(std::memory_order_acquire) || !option_id) return 0;
    if (std::strcmp(option_id, "motion-mode") != 0 &&
        std::strcmp(option_id, "frame-rate") != 0) {
        return 0;
    }
    TkPresProviderConfig cfg{};
    {
        std::lock_guard<std::mutex> lock(st.config_mutex);
        cfg = st.cfg;
    }
    if (!parse_motion_option(value, cfg)) return 0;
    tk_presentation_provider_set_config(&cfg);
    return 1;
}

int tk_pres_mod_telemetry_command(const char *args, char *reply, int cap) {
    (void)args;
    if (!reply || cap <= 0) return -1;
#if defined(PSX_HAS_GAME_DISPATCH)
    tk_pres_ensure_direct_active();
#endif
    const int written = tk_presentation_telemetry_json(reply, static_cast<size_t>(cap));
    return (written >= 0) ? 0 : -1;
}

} // namespace

/* =========================================================================
 * Public C API Implementation
 * ========================================================================= */

extern "C" {

void tk_presentation_config_default(TkPresProviderConfig *cfg) {
    if (!cfg) return;
    std::memset(cfg, 0, sizeof(*cfg));
    cfg->policy = TK_POLICY_UNCAPPED;
    cfg->target_fps = 0;
    cfg->vsync_requested = true;
    cfg->camera_jump_dist = 512.0; /* light and gore take the same step for a cut: tkgore::between */
    cfg->camera_jump_rad = 0.348;
    cfg->object_teleport_dist = 768.0;
    cfg->allow_small_zoom_blend = false;
    cfg->uncapped_native_reserve_ns = 1500000ull; /* 1.5 ms guard before next native VBlank */
    cfg->discrete_hold_older_before_t1 = true;
}

int tk_presentation_decompose_camera_matrix(const double view_linear[9],
                                            const double view_translation[3],
                                            double focal_x,
                                            double focal_y,
                                            double center_x,
                                            double center_y,
                                            double near_z,
                                            PsxPresentationCamera *out_camera) {
    if (!view_linear || !view_translation || !out_camera) return 0;
    if (!std::isfinite(focal_x) || !std::isfinite(focal_y) ||
        !std::isfinite(center_x) || !std::isfinite(center_y) ||
        !std::isfinite(near_z) || focal_x <= 0.0 || focal_y <= 0.0 || near_z <= 0.0) {
        return 0;
    }
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(view_translation[i])) return 0;
    }

    double q_w2v[9]{};
    if (!mat3_polar_ortho(view_linear, q_w2v)) return 0;

    double r_inv[9]{};
    if (!mat3_invert(view_linear, r_inv)) return 0;

    /* Camera-to-world rotation is Q^T; camera-to-world position is -R^{-1} * T. */
    double r_c2w[9]{};
    mat3_transpose(q_w2v, r_c2w);

    double cam_pos[3];
    for (int r = 0; r < 3; ++r) {
        cam_pos[r] = -(r_inv[r * 3 + 0] * view_translation[0] +
                       r_inv[r * 3 + 1] * view_translation[1] +
                       r_inv[r * 3 + 2] * view_translation[2]);
        if (!std::isfinite(cam_pos[r])) return 0;
    }

    PsxPresentationPose c2w_pose{};
    if (!psx_presentation_pose_from_matrix(&c2w_pose, r_c2w, cam_pos, 1)) {
        TkQuat q{};
        if (!tk_mat3_to_quat(r_c2w, &q, nullptr)) return 0;
        c2w_pose.position[0] = cam_pos[0];
        c2w_pose.position[1] = cam_pos[1];
        c2w_pose.position[2] = cam_pos[2];
        pose_set_quat(c2w_pose, q);
        c2w_pose.scale[0] = c2w_pose.scale[1] = c2w_pose.scale[2] = 1.0;
    }

    /* Residual view_linear = R_cam * Q^T preserves exact alpha=0/1 endpoints. */
    double residual[9]{};
    mat3_mul(view_linear, r_c2w, residual);
    if (mat3_det(residual) <= 1e-12) return 0;

    std::memset(out_camera, 0, sizeof(*out_camera));
    out_camera->pose = c2w_pose;
    out_camera->focal_x = focal_x;
    out_camera->focal_y = focal_y;
    out_camera->center_x = center_x;
    out_camera->center_y = center_y;
    out_camera->near_z = near_z;
    std::memcpy(out_camera->view_linear, residual, sizeof(residual));
    out_camera->flags = PSX_PRESENTATION_CAMERA_VIEW_LINEAR;
    return camera_is_valid(*out_camera) ? 1 : 0;
}

int tk_presentation_decompose_gte_camera(const int16_t r_q12[9],
                                         const int32_t t[3],
                                         double focal_x,
                                         double focal_y,
                                         double center_x,
                                         double center_y,
                                         double near_z,
                                         PsxPresentationCamera *out_camera) {
    if (!r_q12 || !t || !out_camera) return 0;
    double lin[9];
    double tr[3];
    for (int i = 0; i < 9; ++i) lin[i] = static_cast<double>(r_q12[i]) / 4096.0;
    for (int i = 0; i < 3; ++i) tr[i] = static_cast<double>(t[i]);
    return tk_presentation_decompose_camera_matrix(lin, tr, focal_x, focal_y,
                                                   center_x, center_y, near_z, out_camera);
}

int tk_presentation_decompose_tk_camera(const int16_t r_q12[9],
                                        const int32_t t[3],
                                        int32_t aspect_x_q12,
                                        double geom_screen_h,
                                        double center_x,
                                        double center_y,
                                        double near_z,
                                        PsxPresentationCamera *out_camera) {
    if (!r_q12 || !t || !out_camera || aspect_x_q12 <= 0 ||
        !std::isfinite(geom_screen_h) || geom_screen_h <= 0.0) {
        return 0;
    }
    const double aspect_x = static_cast<double>(aspect_x_q12) / 4096.0;
    double lin[9];
    double tr[3];
    /* Un-scale row 0 of g_camera_view_mtx (0x800A1C30) and absorb aspect_x
     * into focal_x = H * aspect_x so rotation Q is pure, shear-free SO(3). */
    for (int c = 0; c < 3; ++c) {
        lin[0 * 3 + c] = (static_cast<double>(r_q12[0 * 3 + c]) / 4096.0) / aspect_x;
        lin[1 * 3 + c] = static_cast<double>(r_q12[1 * 3 + c]) / 4096.0;
        lin[2 * 3 + c] = static_cast<double>(r_q12[2 * 3 + c]) / 4096.0;
    }
    tr[0] = static_cast<double>(t[0]) / aspect_x;
    tr[1] = static_cast<double>(t[1]);
    tr[2] = static_cast<double>(t[2]);
    return tk_presentation_decompose_camera_matrix(
        lin, tr, geom_screen_h * aspect_x, geom_screen_h,
        center_x, center_y, near_z, out_camera);
}

const char *tk_presentation_cadence_name(TkPresCadenceKind kind) {
    switch (kind) {
    case TK_PRES_CADENCE_UNKNOWN:           return "unknown";
    case TK_PRES_CADENCE_NATIVE_60HZ:       return "native_60hz";
    case TK_PRES_CADENCE_NATIVE_30HZ:       return "native_30hz";
    case TK_PRES_CADENCE_HIT_STOP:          return "hit_stop";
    case TK_PRES_CADENCE_SLOWMO_FINISHER:   return "slowmo_finisher";
    case TK_PRES_CADENCE_MENU_STILL:        return "menu_still";
    case TK_PRES_CADENCE_MDEC_MOVIE:        return "mdec_movie";
    case TK_PRES_CADENCE_VARIABLE_SLOWDOWN: return "variable_slowdown";
    }
    return "unknown";
}

int tk_presentation_provider_activate(const TkPresProviderConfig *cfg) {
    ProviderState &st = state();
    psx_presentation_gpu_acquire();

    TkPresProviderConfig effective{};
    if (cfg) {
        effective = *cfg;
    } else {
        tk_presentation_config_default(&effective);
    }

    unlatch_pair(st);
    for (uint32_t i = 0; i < TK_PRES_SNAPSHOT_SLOTS; ++i) {
        if (st.slots[i].state.load(std::memory_order_acquire) == SLOT_READY &&
            st.slots[i].texture_version != 0u) {
            psx_presentation_gpu_release(st.slots[i].texture_version);
        }
        st.slots[i].texture_version = 0u;
        st.slots[i].pinned = false;
        st.slots[i].state.store(SLOT_FREE, std::memory_order_release);
    }
    st.building_slot = -1;
    st.hook_frame_open = false;
    st.hook_camera_dirty = false;
    st.hook_list_head = 0u;
    st.hook_corners.clear();
    st.hook_overlay.clear();
    st.hook_overlay_ok = true;
    st.screen_motion.clear();
    st.screen_motion_serial = 0u;
    st.last_overlay_fp = 0u;
    st.midpoint_output_version = 0u;
    st.midpoint_source_serial = 0u;
    st.last_emitted_pair_serial = 0u;
    st.last_emitted_alpha_q = -1;
    st.last_alpha = 0.0;
    st.last_triangle_count = 0u;
    st.last_discrete_2d_count = 0u;
    st.scene_epoch.fetch_add(1u, std::memory_order_acq_rel);

    {
        std::lock_guard<std::mutex> lock(st.config_mutex);
        st.cfg = effective;
        st.native_display_rate_active = false;
        st.wide_display_rate_active = false;
    }
    {
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        st.cadence.reset();
        st.present_rate.reset();
        st.prepare_cost_ms.reset();
        st.added_latency_ms.reset();
        st.unique_samples = 0u;
        st.repeated_samples = 0u;
        st.dropped_samples = 0u;
        st.disc = {};
    }

    st.active.store(true, std::memory_order_release);
    psx_presentation_gpu_set_provider(tk_pres_on_present, &st);
    psx_presentation_gpu_set_pair_check(tk_pres_on_pair_check);
    psx_presentation_gpu_set_native_display_rate(0);
    psx_presentation_gpu_set_wide_display_rate(0);
    apply_motion_policy_to_gpu(st, effective);
    return 1;
}

void tk_presentation_provider_deactivate(void) {
    ProviderState &st = state();
    psx_presentation_gpu_acquire();
    st.active.store(false, std::memory_order_release);

    psx_presentation_gpu_set_wide_display_rate(0);
    psx_presentation_gpu_set_native_display_rate(0);
    psx_presentation_gpu_set_display_rate(nullptr);
    psx_presentation_gpu_set_pair_check(nullptr);
    psx_presentation_gpu_set_provider(nullptr, nullptr);

    unlatch_pair(st);
    for (uint32_t i = 0; i < TK_PRES_SNAPSHOT_SLOTS; ++i) {
        if (st.slots[i].state.load(std::memory_order_acquire) == SLOT_READY &&
            st.slots[i].texture_version != 0u) {
            psx_presentation_gpu_release(st.slots[i].texture_version);
        }
        st.slots[i].texture_version = 0u;
        st.slots[i].pinned = false;
        st.slots[i].state.store(SLOT_FREE, std::memory_order_release);
    }
    st.building_slot = -1;
    st.hook_frame_open = false;
    st.hook_camera_dirty = false;
    st.hook_list_head = 0u;
    st.hook_corners.clear();
    st.hook_overlay.clear();
    st.hook_overlay_ok = true;
    st.screen_motion.clear();
    st.screen_motion_serial = 0u;
    st.last_overlay_fp = 0u;
    st.midpoint_output_version = 0u;
    st.midpoint_source_serial = 0u;

    {
        std::lock_guard<std::mutex> lock(st.config_mutex);
        st.native_display_rate_active = false;
        st.wide_display_rate_active = false;
        st.effective_target_fps = 0;
        st.runtime_uncapped_native = false;
    }
}

void tk_presentation_provider_reset(TkPresDiscontinuityReason reason) {
    ProviderState &st = state();
    psx_presentation_gpu_acquire();

    st.scene_epoch.fetch_add(1u, std::memory_order_acq_rel);
    st.next_serial += 2u; /* Break consecutive serial pairing cleanly */
    unlatch_pair(st);
    for (uint32_t i = 0; i < TK_PRES_SNAPSHOT_SLOTS; ++i) {
        if (st.slots[i].state.load(std::memory_order_acquire) == SLOT_READY &&
            st.slots[i].texture_version != 0u) {
            psx_presentation_gpu_release(st.slots[i].texture_version);
        }
        st.slots[i].texture_version = 0u;
        st.slots[i].pinned = false;
        st.slots[i].state.store(SLOT_FREE, std::memory_order_release);
    }
    st.building_slot = -1;
    st.hook_frame_open = false;
    st.hook_camera_dirty = false;
    st.hook_list_head = 0u;
    st.hook_corners.clear();
    st.hook_overlay.clear();
    st.hook_overlay_ok = true;
    st.screen_motion.clear();
    st.screen_motion_serial = 0u;
    st.last_overlay_fp = 0u;
    st.midpoint_output_version = 0u;
    st.midpoint_source_serial = 0u;
    st.last_emitted_pair_serial = 0u;
    st.last_emitted_alpha_q = -1;

    {
        std::lock_guard<std::mutex> lock(st.config_mutex);
        st.native_display_rate_active = false;
        st.wide_display_rate_active = false;
    }
    psx_presentation_gpu_set_wide_display_rate(0);
    psx_presentation_gpu_set_native_display_rate(0);

    {
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        st.cadence.reset();
        if (reason != TK_PRES_DISC_NONE) {
            note_discontinuity_locked(st, reason);
        }
    }
}

void tk_presentation_provider_set_config(const TkPresProviderConfig *cfg) {
    if (!cfg) return;
    ProviderState &st = state();
    {
        std::lock_guard<std::mutex> lock(st.config_mutex);
        st.cfg = *cfg;
        st.saved_settings_cfg = *cfg;
        st.has_explicit_config = true;
    }
    if (!st.active.load(std::memory_order_acquire)) {
        (void)tk_presentation_provider_activate(cfg);
    } else {
        apply_motion_policy_to_gpu(st, *cfg);
    }
}

void tk_presentation_provider_on_list_kick(uint32_t head) {
    ProviderState &st = state();
    tk_effects_live_on_kick();
    tk_frame_on_kick();
    if (!st.active.load(std::memory_order_acquire) || !st.hook_frame_open || !st.hook_list_head ||
        ((head ^ st.hook_list_head) & 0x1FFFFFu)) return;
    if (st.building_slot >= 0) st.slots[st.building_slot].snap.flip = tk_frame_now();
    if (st.building_slot >= 0 && captures(st)) tk_capture_screen_list(st, head);
    (void)tk_presentation_provider_end_frame(steady_now_ns());
    st.hook_frame_open = false;
    st.hook_camera_dirty = false;
    st.hook_list_head = 0u;
}

void tk_presentation_provider_set_render_flags(bool perspective_uv, bool allow_dither) {
    ProviderState &st = state();
    st.perspective_uv.store(perspective_uv, std::memory_order_release);
    st.allow_dither.store(allow_dither, std::memory_order_release);
}

void tk_presentation_provider_notify_context_lost(void) {
    tk_presentation_provider_reset(TK_PRES_DISC_LOST_GL_CONTEXT);
}

void tk_presentation_set_alpha_sampler(TkPresAlphaSamplerFn fn, void *user) {
    ProviderState &st = state();
    std::lock_guard<std::mutex> lock(st.config_mutex);
    st.alpha_sampler_fn = fn;
    st.alpha_sampler_user = user;
}

void tk_presentation_provider_note_vblank(uint64_t guest_vblank, uint64_t host_now_ns) {
    ProviderState &st = state();
    st.last_guest_vblank = guest_vblank;
    std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
    st.cadence.on_vblank(host_now_ns ? host_now_ns : steady_now_ns());
}

void tk_presentation_provider_note_controller_poll(uint64_t guest_vblank,
                                                   uint64_t host_now_ns,
                                                   uint32_t pad_mask) {
    (void)guest_vblank;
    (void)pad_mask;
    ProviderState &st = state();
    std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
    st.cadence.on_controller_poll(host_now_ns ? host_now_ns : steady_now_ns());
}

void tk_presentation_provider_note_overlay(uint32_t overlay_id) {
    ProviderState &st = state();
    const uint32_t prev = st.active_overlay_id.exchange(overlay_id, std::memory_order_acq_rel);
    if (prev != overlay_id) {
        st.overlay_generation.fetch_add(1u, std::memory_order_acq_rel);
    }
}

int tk_presentation_provider_begin_frame(const TkPresFrameBeginInfo *info) {
    ProviderState &st = state();
    if (!info || !st.active.load(std::memory_order_acquire)) return 0;

    if (st.building_slot >= 0) {
        st.slots[st.building_slot].state.store(SLOT_FREE, std::memory_order_release);
        st.building_slot = -1;
    }

    const int slot = acquire_free_slot(st);
    if (slot < 0) {
        note_discontinuity(st, TK_PRES_DISC_OVERFLOW_OR_REFUSED);
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        ++st.dropped_samples;
        return 0;
    }

    tk_presentation_provider_note_overlay(info->overlay_id);

    SnapshotRecord &rec = st.slots[slot].snap;
    rec.clear(st.next_serial++, st.scene_epoch.load(std::memory_order_acquire));
    rec.guest_vblank = info->guest_vblank;
    rec.capture_time_ns = info->capture_time_ns ? info->capture_time_ns : steady_now_ns();
    rec.scene_id = info->scene_id;
    rec.active_image_id = info->active_image_id;
    rec.overlay_id = info->overlay_id;
    rec.overlay_generation = st.overlay_generation.load(std::memory_order_acquire);
    rec.display_x = info->display_x;
    rec.display_y = info->display_y;
    rec.display_w = info->display_w > 0 ? info->display_w : 512;
    rec.display_h = info->display_h > 0 ? info->display_h : 240;
    rec.screen_w_guest = info->screen_w_guest > 0 ? info->screen_w_guest : rec.display_w;
    for (int i = 0; i < 4; ++i) rec.draw_clip[i] = info->draw_clip[i];
    if (rec.draw_clip[2] < rec.draw_clip[0]) {
        rec.draw_clip[0] = rec.display_x;
        rec.draw_clip[2] = rec.display_x + rec.display_w - 1;
    }
    if (rec.draw_clip[3] < rec.draw_clip[1]) {
        rec.draw_clip[1] = rec.display_y;
        rec.draw_clip[3] = rec.display_y + rec.display_h - 1;
    }
    rec.draw_ofs_x = info->draw_ofs_x;
    rec.draw_ofs_y = info->draw_ofs_y;
    rec.draw_e1 = info->draw_e1;
    rec.draw_e2 = info->draw_e2;
    rec.clear_bg = info->clear_bg;
    rec.bg_rgb = info->bg_rgb;
    rec.mdec_active = info->mdec_active;
    rec.hit_stop_hint = info->hit_stop_hint;
    rec.wide_layout = info->wide_layout;
    rec.wide_complete = info->wide_complete &&
                        info->wide_layout.active != 0 &&
                        info->wide_layout.width > 0 &&
                        info->wide_layout.width <= kVramW &&
                        info->wide_layout.native_width > 0;

    st.building_slot = slot;
    return 1;
}

int tk_presentation_provider_set_camera(const PsxPresentationCamera *cam,
                                        const double raw_linear[9],
                                        const double raw_translation[3]) {
    ProviderState &st = state();
    if (!cam || st.building_slot < 0) return 0;
    SnapshotRecord &rec = st.slots[st.building_slot].snap;
    if (rec.refused || !camera_is_valid(*cam)) {
        rec.refused = true;
        rec.refuse_reason = TK_PRES_DISC_OVERFLOW_OR_REFUSED;
        return 0;
    }
    rec.camera = *cam;
    if (!(rec.camera.flags & PSX_PRESENTATION_CAMERA_VIEW_LINEAR)) {
        std::memset(rec.camera.view_linear, 0, sizeof(rec.camera.view_linear));
        rec.camera.view_linear[0] = rec.camera.view_linear[4] = rec.camera.view_linear[8] = 1.0;
        rec.camera.flags = PSX_PRESENTATION_CAMERA_VIEW_LINEAR;
    }
    if (raw_linear) std::memcpy(rec.camera_raw_linear, raw_linear, sizeof(rec.camera_raw_linear));
    if (raw_translation) {
        std::memcpy(rec.camera_raw_translation, raw_translation,
                    sizeof(rec.camera_raw_translation));
    }
    rec.camera_valid = true;
    return 1;
}

int tk_presentation_provider_add_object(const TkPresObjectDesc *desc,
                                        uint32_t *out_object_index) {
    ProviderState &st = state();
    if (!desc || st.building_slot < 0) return 0;
    SnapshotRecord &rec = st.slots[st.building_slot].snap;
    if (rec.refused || rec.objects.size() >= TK_PRES_MAX_OBJECTS ||
        !pose_is_valid(desc->world_pose)) {
        rec.refused = true;
        rec.refuse_reason = TK_PRES_DISC_OVERFLOW_OR_REFUSED;
        return 0;
    }

    CapturedObject obj{};
    obj.desc = *desc;
    pose_set_quat(obj.desc.world_pose, quat_from_pose(desc->world_pose));
    obj.first_prim = static_cast<uint32_t>(rec.prims_3d.size());
    obj.prim_count = 0u;
    const uint32_t idx = static_cast<uint32_t>(rec.objects.size());
    rec.objects.push_back(obj);
    if (out_object_index) *out_object_index = idx;
    return 1;
}

int tk_presentation_provider_add_prim_3d(const TkPresPrim3D *prim) {
    ProviderState &st = state();
    if (!prim || st.building_slot < 0) return 0;
    SnapshotRecord &rec = st.slots[st.building_slot].snap;
    if (rec.refused || rec.prims_3d.size() >= TK_PRES_MAX_PRIMS_3D ||
        prim->object_index >= rec.objects.size() ||
        (prim->vertex_count != 3u && prim->vertex_count != 4u)) {
        rec.refused = true;
        rec.refuse_reason = TK_PRES_DISC_OVERFLOW_OR_REFUSED;
        return 0;
    }

    for (uint8_t v = 0; v < prim->vertex_count; ++v) {
        for (int k = 0; k < 3; ++k) {
            if (!std::isfinite(prim->local_pos[v][k])) {
                rec.refused = true;
                rec.refuse_reason = TK_PRES_DISC_OVERFLOW_OR_REFUSED;
                return 0;
            }
        }
        if (!std::isfinite(prim->uv[v][0]) || !std::isfinite(prim->uv[v][1])) {
            rec.refused = true;
            rec.refuse_reason = TK_PRES_DISC_OVERFLOW_OR_REFUSED;
            return 0;
        }
    }

    CapturedObject &owner = rec.objects[prim->object_index];
    if (owner.prim_count == 0u) {
        owner.first_prim = static_cast<uint32_t>(rec.prims_3d.size());
    }
    ++owner.prim_count;
    rec.prims_3d.push_back(*prim);
    return 1;
}

int tk_presentation_provider_add_discrete_2d(const TkPresDiscrete2D *pkt) {
    ProviderState &st = state();
    if (!pkt || st.building_slot < 0) return 0;
    SnapshotRecord &rec = st.slots[st.building_slot].snap;
    if (rec.refused || rec.discrete_2d.size() >= TK_PRES_MAX_DISCRETE_2D ||
        pkt->vertex_count < 2u || pkt->vertex_count > 4u) {
        rec.refused = true;
        rec.refuse_reason = TK_PRES_DISC_OVERFLOW_OR_REFUSED;
        return 0;
    }
    for (uint8_t v = 0; v < pkt->vertex_count; ++v) {
        if (!std::isfinite(pkt->screen_x[v]) || !std::isfinite(pkt->screen_y[v]) ||
            !std::isfinite(pkt->uv[v][0]) || !std::isfinite(pkt->uv[v][1])) {
            rec.refused = true;
            rec.refuse_reason = TK_PRES_DISC_OVERFLOW_OR_REFUSED;
            return 0;
        }
    }
    rec.discrete_2d.push_back(*pkt);
    return 1;
}

int tk_presentation_provider_end_frame(uint64_t host_now_ns) {
    ProviderState &st = state();
    if (st.building_slot < 0) return 0;

    const int slot = st.building_slot;
    st.building_slot = -1;
    SnapshotRecord &rec = st.slots[slot].snap;
    const uint64_t now_ns = host_now_ns ? host_now_ns : steady_now_ns();
    if (rec.capture_time_ns == 0u) rec.capture_time_ns = now_ns;

    rec.compute_hashes();
    rec.sealed = !rec.refused;

    const bool has_3d = !rec.objects.empty() && !rec.prims_3d.empty() && rec.camera_valid;

    TkPresCadenceStats cad_stats{};
    {
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        st.cadence.on_frame_submitted(rec.guest_vblank, now_ns,
                                      rec.camera_hash, rec.world_mesh_hash, rec.world_image_hash,
                                      rec.mdec_active, has_3d, rec.hit_stop_hint, rec.overlay_id);
        cad_stats = st.cadence.snapshot();
        if (st.scheduler_initialized) {
            tk_present_scheduler_on_guest_frame(&st.scheduler, now_ns,
                                                rec.guest_vblank, rec.capture_time_ns);
        }
    }

    update_display_rate_gates(st, rec, cad_stats);

    /* Even refused snapshots advance through snapshot_async in command order
     * so stale pairs can never keep flickering across a refused frame. */
    st.slots[slot].state.store(SLOT_SUBMITTED, std::memory_order_release);
    if (!psx_presentation_gpu_snapshot_async(tk_pres_on_snapshot_ready, &st.slots[slot])) {
        st.slots[slot].state.store(SLOT_FREE, std::memory_order_release);
        note_discontinuity(st, TK_PRES_DISC_LOST_GL_CONTEXT);
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        ++st.dropped_samples;
        return 0;
    }
    if (psx_presentation_gpu_is_uncapped()) psx_presentation_gpu_pair_sent();
    return 1;
}

int tk_presentation_provider_present_boundary(int display_x,
                                              int display_y,
                                              int width,
                                              int height,
                                              int repeated,
                                              int output_crop[4]) {
    ProviderState &st = state();
    const uint64_t now_ns = steady_now_ns();
    {
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        st.present_rate.note(now_ns);
    }

    unlatch_pair(st);

    /* Find newest ready snapshot and its immediate predecessor. */
    int best_new = -1;
    int best_old = -1;
    for (int i = 0; i < static_cast<int>(TK_PRES_SNAPSHOT_SLOTS); ++i) {
        if (st.slots[i].state.load(std::memory_order_acquire) != SLOT_READY) continue;
        if (best_new < 0 || st.slots[i].snap.serial > st.slots[best_new].snap.serial) {
            best_new = i;
        }
    }
    for (int i = 0; best_new >= 0 && i < static_cast<int>(TK_PRES_SNAPSHOT_SLOTS); ++i) {
        if (i == best_new ||
            st.slots[i].state.load(std::memory_order_acquire) != SLOT_READY) {
            continue;
        }
        if (st.slots[i].snap.serial + 1u == st.slots[best_new].snap.serial) {
            best_old = i;
            break;
        }
    }

    st.latch_display_x = display_x;
    st.latch_display_y = display_y;
    st.latch_display_w = width;
    st.latch_display_h = height;

    if (best_new >= 0) {
        st.slots[best_new].snap.present_time_ns = now_ns;
        st.latch_new = best_new;
        st.slots[best_new].pinned = true;
    }
    if (best_old >= 0) {
        st.latch_old = best_old;
        st.slots[best_old].pinned = true;
    }
    /* The pair is (shown, next) from the flip on, so its in-betweens have all the
     * time until the next flip: as many vblanks as the one before took. */
    {
        const uint64_t took = best_old >= 0 && best_new >= 0 ? st.slots[best_new].snap.guest_vblank - st.slots[best_old].snap.guest_vblank : 1u;
        /* A slow picture (5 to 8) takes the longest pair there is; anything longer was a pause. */
        psx_presentation_gpu_set_pair_vblanks(took >= 1u && took <= 8u ? static_cast<int>(took < 4u ? took : 4u) : 1);
        psx_presentation_gpu_set_pair_id(best_old >= 0 && best_new >= 0 ? st.slots[best_new].snap.serial : 0u);
    }

    prune_ready_slots(st);

    /* 30 Hz repeated-buffer midpoint path: if the native display region repeated
     * and a pre-rendered GPU-ready midpoint output matches our newest pair,
     * return 1 with its output_crop so the renderer displays the midpoint. */
    if (repeated && best_old >= 0 && best_new >= 0 && output_crop) {
        bool allow_midpoint = false;
        {
            std::lock_guard<std::mutex> lock(st.config_mutex);
            allow_midpoint = st.active.load(std::memory_order_acquire) &&
                             st.cfg.policy != TK_POLICY_ORIGINAL &&
                             !st.native_display_rate_active;
        }
        if (allow_midpoint &&
            st.midpoint_output_version != 0u &&
            st.midpoint_source_serial == st.slots[best_new].snap.serial &&
            st.midpoint_crop[2] == width && st.midpoint_crop[3] == height &&
            psx_presentation_gpu_output_ready(st.midpoint_output_version)) {
            std::memcpy(output_crop, st.midpoint_crop, 4 * sizeof(int));
            std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
            ++st.unique_samples;
            return 1;
        }
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        ++st.repeated_samples;
    }

    /* Full-rate 60 Hz or unready midpoint: keep ordinary native present intact. */
    return 0;
}

uint64_t tk_presentation_provider_prepare_sample(double pair_alpha,
                                                 TkPresBuildResult *out_result) {
    ProviderState &st = state();
    const uint64_t t0 = steady_now_ns();

    TkPresBuildResult local_res{};
    TkPresBuildResult &res = out_result ? *out_result : local_res;
    res = {};

    if (!st.active.load(std::memory_order_acquire)) {
        return 0u;
    }

    const SnapshotSlot *old_slot =
        (st.latch_old >= 0 &&
         st.slots[st.latch_old].state.load(std::memory_order_acquire) == SLOT_READY)
            ? &st.slots[st.latch_old]
            : nullptr;
    const SnapshotSlot *new_slot =
        (st.latch_new >= 0 &&
         st.slots[st.latch_new].state.load(std::memory_order_acquire) == SLOT_READY)
            ? &st.slots[st.latch_new]
            : nullptr;

    if (!build_sample_internal(st, old_slot, new_slot, pair_alpha,
                               st.latch_display_x, st.latch_display_y,
                               st.latch_display_w, st.latch_display_h, res)) {
        return 0u;
    }

    /* On whole-frame discontinuity (scene cut, camera jump, overlay swap, hit-stop):
     * res already holds the cleanly snapped newest scene for inspection, while
     * the live display-rate callback returns 0 so the presenter cleanly holds
     * the newest complete native image without phantom motion or wasted GPU work. */
    if (res.snapped_to_newest && !(res.discontinuity == TK_PRES_DISC_HIT_STOP && psx_presentation_gpu_is_uncapped())) {
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        if (res.discontinuity == TK_PRES_DISC_HIT_STOP) {
            ++st.repeated_samples;
        } else {
            ++st.dropped_samples;
        }
        st.last_alpha = res.effective_alpha;
        st.last_triangle_count = res.triangle_count;
        st.last_discrete_2d_count = res.discrete_2d_prims;
        return 0u;
    }

    /* Guard against spinning on identical timestamps / quantized alpha. */
    const int64_t alpha_q = static_cast<int64_t>(std::llround(res.effective_alpha * 65536.0));
    const uint64_t pair_serial = new_slot->snap.serial;
    if (pair_serial == st.last_emitted_pair_serial && alpha_q == st.last_emitted_alpha_q) {
        /* The picture is there; what lies over it may have moved. */
        if (psx_presentation_gpu_is_uncapped() && st.last_emitted_version != 0u &&
            psx_presentation_gpu_output_version() == st.last_emitted_version) return st.last_emitted_version;
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        ++st.repeated_samples;
        return 0u;
    }

    if (!psx_presentation_gpu_render(st.out_triangles.data(),
                                     static_cast<uint32_t>(st.out_triangles.size()),
                                     st.out_materials.data(),
                                     static_cast<uint32_t>(st.out_materials.size()))) {
        note_discontinuity(st, TK_PRES_DISC_LOST_GL_CONTEXT);
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        ++st.dropped_samples;
        res.ok = false;
        res.discontinuity = TK_PRES_DISC_LOST_GL_CONTEXT;
        return 0u;
    }

    const uint64_t out_ver = psx_presentation_gpu_output_version();
    if (out_ver == 0u) {
        note_discontinuity(st, TK_PRES_DISC_LOST_GL_CONTEXT);
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        ++st.dropped_samples;
        res.ok = false;
        res.discontinuity = TK_PRES_DISC_LOST_GL_CONTEXT;
        return 0u;
    }

    tk_frame_set_picture(old_slot ? old_slot->snap.flip : 0u, new_slot->snap.flip, static_cast<float>(res.effective_alpha));
    const uint64_t t1 = steady_now_ns();
    st.last_emitted_pair_serial = pair_serial;
    st.last_emitted_alpha_q = alpha_q;
    st.last_emitted_version = out_ver;

    {
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        st.present_rate.note(t1);
        st.prepare_cost_ms.push(static_cast<double>(t1 - t0) * 1e-6);
        if (old_slot && new_slot->snap.capture_time_ns > old_slot->snap.capture_time_ns) {
            const double span_ms =
                static_cast<double>(new_slot->snap.capture_time_ns -
                                    old_slot->snap.capture_time_ns) * 1e-6;
            /* Added latency relative to Original: bounded to one bracketing span
             * (0 ms when paired against an already queued future buffer). */
            const double est_added_ms = std::min(span_ms * (1.0 - res.effective_alpha), 16.7);
            st.added_latency_ms.push(est_added_ms);
        }
        if (res.effective_alpha > 1e-6 && res.effective_alpha < 1.0 - 1e-6) {
            ++st.unique_samples;
        } else {
            ++st.repeated_samples;
        }
        st.last_alpha = res.effective_alpha;
        st.last_triangle_count = res.triangle_count;
        st.last_discrete_2d_count = res.discrete_2d_prims;
    }

    return out_ver;
}

const PsxPresentationTriangle *tk_presentation_provider_last_triangles(uint32_t *out_count) {
    ProviderState &st = state();
    if (out_count) *out_count = static_cast<uint32_t>(st.out_triangles.size());
    return st.out_triangles.empty() ? nullptr : st.out_triangles.data();
}

const PsxPresentationMaterial *tk_presentation_provider_last_materials(uint32_t *out_count) {
    ProviderState &st = state();
    if (out_count) *out_count = static_cast<uint32_t>(st.out_materials.size());
    return st.out_materials.empty() ? nullptr : st.out_materials.data();
}

void tk_presentation_get_telemetry(TkPresTelemetry *out) {
    if (!out) return;
    std::memset(out, 0, sizeof(*out));
    ProviderState &st = state();

    out->revision = TK_PRES_REVISION_TAG;
    psx_presentation_gpu_uncapped_stats(&out->runtime_uncapped_stats);
    const bool rt_is_uncapped = (psx_presentation_gpu_is_uncapped() != 0);

    {
        std::lock_guard<std::mutex> clock(st.config_mutex);
        out->motion_policy = st.cfg.policy;
        out->effective_target_fps = st.effective_target_fps;
        out->runtime_uncapped_native =
            st.runtime_uncapped_native &&
            (st.cfg.policy == TK_POLICY_UNCAPPED) &&
            rt_is_uncapped;
        out->native_display_rate_active = st.native_display_rate_active;
        out->wide_display_rate_active = st.wide_display_rate_active;
    }

    out->scene_epoch = st.scene_epoch.load(std::memory_order_acquire);
    out->active_overlay_id = st.active_overlay_id.load(std::memory_order_acquire);
    out->overlay_generation = st.overlay_generation.load(std::memory_order_acquire);
    out->game_mode = st.last_game_mode;
    out->active_killer_slot = st.last_active_killer_slot;
    out->active_kill_move_id = st.last_active_kill_move_id;
    out->kill_loader_state = st.last_kill_loader_state;

    {
        std::lock_guard<std::mutex> tlock(st.telemetry_mutex);
        out->cadence = st.cadence.snapshot();
        out->native_hz = (out->cadence.unique_world_hz > 0.0)
                             ? out->cadence.unique_world_hz
                             : out->cadence.flip_hz;
        out->present_hz = st.present_rate.hz();
        out->unique_samples = st.unique_samples;
        out->repeated_samples = st.repeated_samples;
        out->dropped_samples = st.dropped_samples;
        out->discontinuity_counts = st.disc;
        out->p50_ms = st.present_rate.intervals_ms.percentile(50.0);
        out->p95_ms = st.present_rate.intervals_ms.percentile(95.0);
        out->p99_ms = st.present_rate.intervals_ms.percentile(99.0);
        out->added_latency_ms = st.added_latency_ms.percentile(50.0);
        out->added_latency_p95_ms = st.added_latency_ms.percentile(95.0);
        out->prepare_p50_ms = st.prepare_cost_ms.percentile(50.0);
        out->prepare_p95_ms = st.prepare_cost_ms.percentile(95.0);
        out->prepare_p99_ms = st.prepare_cost_ms.percentile(99.0);
        out->last_alpha = st.last_alpha;
        out->last_triangle_count = st.last_triangle_count;
        out->last_discrete_2d_count = st.last_discrete_2d_count;
    }
}

int tk_presentation_telemetry_json(char *out, size_t capacity) {
    if (!out || capacity == 0u) return -1;
    TkPresTelemetry t{};
    tk_presentation_get_telemetry(&t);

    const char *policy_name = "original";
    switch (t.motion_policy) {
    case TK_POLICY_ORIGINAL:     policy_name = "original"; break;
    case TK_POLICY_FIXED_CAP:    policy_name = "fixed_cap"; break;
    case TK_POLICY_UNCAPPED:     policy_name = "uncapped"; break;
    }

    const int n = std::snprintf(
        out, capacity,
        "{"
        "\"revision\":\"%s\","
        "\"native_hz\":%.3f,"
        "\"present_hz\":%.3f,"
        "\"unique_samples\":%llu,"
        "\"repeated_samples\":%llu,"
        "\"dropped_samples\":%llu,"
        "\"discontinuity_counts\":{"
          "\"missing_pair\":%llu,"
          "\"scene_cut\":%llu,"
          "\"camera_jump\":%llu,"
          "\"object_teleport\":%llu,"
          "\"overlay_swap\":%llu,"
          "\"hit_stop\":%llu,"
          "\"mdec_active\":%llu,"
          "\"topology_mismatch\":%llu,"
          "\"lifetime_mismatch\":%llu,"
          "\"display_mode_change\":%llu,"
          "\"projection_change\":%llu,"
          "\"lost_gl_context\":%llu,"
          "\"overflow_or_refused\":%llu"
        "},"
        "\"p50_ms\":%.3f,"
        "\"p95_ms\":%.3f,"
        "\"p99_ms\":%.3f,"
        "\"added_latency_ms\":%.3f,"
        "\"added_latency_p95_ms\":%.3f,"
        "\"prepare_p50_ms\":%.3f,"
        "\"prepare_p95_ms\":%.3f,"
        "\"prepare_p99_ms\":%.3f,"
        "\"cadence_kind\":\"%s\","
        "\"motion_policy\":\"%s\","
        "\"effective_target_fps\":%d,"
        "\"runtime_uncapped_native\":%s,"
        "\"runtime_uncapped\":{"
          "\"active\":%s,"
          "\"target_fps\":%d,"
          "\"samples\":%llu,"
          "\"unique_samples\":%llu,"
          "\"yield_records\":%llu,"
          "\"deadline_guard\":%llu,"
          "\"stale_dropped\":%llu"
        "},"
        "\"native_display_rate_active\":%s,"
        "\"wide_display_rate_active\":%s,"
        "\"vblank_hz\":%.3f,"
        "\"controller_poll_hz\":%.3f,"
        "\"camera_update_hz\":%.3f,"
        "\"mesh_update_hz\":%.3f,"
        "\"flip_hz\":%.3f,"
        "\"scene_epoch\":%llu,"
        "\"active_overlay_id\":%u,"
        "\"overlay_generation\":%u,"
        "\"game_mode\":%u,"
        "\"active_killer_slot\":%d,"
        "\"active_kill_move_id\":%u,"
        "\"kill_loader_state\":%u,"
        "\"last_alpha\":%.6f,"
        "\"last_triangle_count\":%u,"
        "\"last_discrete_2d_count\":%u,"
        "\"draw_list\":{\"prims\":%u,\"moved\":%u,\"held_3d\":%u,\"held_area\":%u,\"refused\":%u}"
        "}",
        t.revision ? t.revision : TK_PRES_REVISION_TAG,
        t.native_hz,
        t.present_hz,
        static_cast<unsigned long long>(t.unique_samples),
        static_cast<unsigned long long>(t.repeated_samples),
        static_cast<unsigned long long>(t.dropped_samples),
        static_cast<unsigned long long>(t.discontinuity_counts.missing_pair),
        static_cast<unsigned long long>(t.discontinuity_counts.scene_cut),
        static_cast<unsigned long long>(t.discontinuity_counts.camera_jump),
        static_cast<unsigned long long>(t.discontinuity_counts.object_teleport),
        static_cast<unsigned long long>(t.discontinuity_counts.overlay_swap),
        static_cast<unsigned long long>(t.discontinuity_counts.hit_stop),
        static_cast<unsigned long long>(t.discontinuity_counts.mdec_active),
        static_cast<unsigned long long>(t.discontinuity_counts.topology_mismatch),
        static_cast<unsigned long long>(t.discontinuity_counts.lifetime_mismatch),
        static_cast<unsigned long long>(t.discontinuity_counts.display_mode_change),
        static_cast<unsigned long long>(t.discontinuity_counts.projection_change),
        static_cast<unsigned long long>(t.discontinuity_counts.lost_gl_context),
        static_cast<unsigned long long>(t.discontinuity_counts.overflow_or_refused),
        t.p50_ms,
        t.p95_ms,
        t.p99_ms,
        t.added_latency_ms,
        t.added_latency_p95_ms,
        t.prepare_p50_ms,
        t.prepare_p95_ms,
        t.prepare_p99_ms,
        tk_presentation_cadence_name(t.cadence.kind),
        policy_name,
        t.effective_target_fps,
        t.runtime_uncapped_native ? "true" : "false",
        t.runtime_uncapped_stats.active ? "true" : "false",
        t.runtime_uncapped_stats.target_fps,
        static_cast<unsigned long long>(t.runtime_uncapped_stats.samples),
        static_cast<unsigned long long>(t.runtime_uncapped_stats.unique_samples),
        static_cast<unsigned long long>(t.runtime_uncapped_stats.yield_records),
        static_cast<unsigned long long>(t.runtime_uncapped_stats.deadline_guard),
        static_cast<unsigned long long>(t.runtime_uncapped_stats.stale_dropped),
        t.native_display_rate_active ? "true" : "false",
        t.wide_display_rate_active ? "true" : "false",
        t.cadence.vblank_hz,
        t.cadence.controller_poll_hz,
        t.cadence.camera_update_hz,
        t.cadence.mesh_update_hz,
        t.cadence.flip_hz,
        static_cast<unsigned long long>(t.scene_epoch),
        t.active_overlay_id,
        t.overlay_generation,
        t.game_mode,
        t.active_killer_slot,
        t.active_kill_move_id,
        t.kill_loader_state,
        t.last_alpha,
        t.last_triangle_count,
        t.last_discrete_2d_count,
        state().list_prims.load(), state().list_moved.load(), state().list_held_3d.load(),
        state().list_held_area.load(), state().list_refused.load());

    if (n < 0) {
        out[0] = '\0';
        return -1;
    }
    return n;
}

} /* extern "C" */

/* =========================================================================
 * Static Constructor Registration with psxrecomp Mod Plugin Registry
 * ========================================================================= */

PSX_MOD_CONSTRUCTOR(tk_register_presentation_provider) {
    (void)psx_mod_register_activation_plugin(TK_PRES_PLUGIN_ID, tk_pres_mod_activate);
    (void)psx_mod_register_session_reset_plugin(TK_PRES_PLUGIN_ID, tk_pres_mod_deactivate);
    (void)psx_mod_register_savestate_plugin(TK_PRES_PLUGIN_ID, tk_pres_mod_savestate_restore);
    (void)psx_mod_register_vblank_plugin(TK_PRES_PLUGIN_ID, tk_hook_on_vblank);
    (void)psx_mod_register_option_changed_plugin(TK_PRES_PLUGIN_ID, tk_pres_mod_option_changed);
    (void)psx_mod_register_command(TK_PRES_TELEMETRY_CMD, tk_pres_mod_telemetry_command);

    /* Verified GAME.EXE (1998-10-13 Full Uncensored) capture & frame-boundary hooks. */
    (void)psx_mod_register_function_entry_plugin(TK_PRES_PLUGIN_ID,
                                                 TK_GAME_ADDR_VSYNC_CALLBACK,
                                                 tk_hook_on_game_vsync_cb);
    (void)psx_mod_register_function_entry_plugin(TK_PRES_PLUGIN_ID,
                                                 TK_GAME_ADDR_JOYDRV_POLL_COMBAT,
                                                 tk_hook_on_joydrv_poll);
    (void)psx_mod_register_function_entry_plugin(TK_PRES_PLUGIN_ID,
                                                 TK_GAME_ADDR_FRAME_BEGIN,
                                                 tk_hook_on_frame_begin);
    (void)psx_mod_register_function_entry_plugin(TK_PRES_PLUGIN_ID,
                                                 TK_GAME_ADDR_FLIP_FRAME,
                                                 tk_hook_on_flip_frame);
    (void)psx_mod_register_function_entry_plugin(TK_PRES_PLUGIN_ID,
                                                 TK_GAME_ADDR_CAMERA_SETUP_PROJ,
                                                 tk_hook_on_camera_setup);
    (void)psx_mod_register_function_entry_plugin(TK_PRES_PLUGIN_ID,
                                                 TK_GAME_ADDR_DRAW_OTAG,
                                                 tk_hook_on_draw_otag);
    (void)psx_mod_register_function_entry_plugin(TK_PRES_PLUGIN_ID,
                                                 TK_GAME_ADDR_DRAW_PRIM,
                                                 tk_hook_on_draw_prim);
    (void)psx_mod_register_function_entry_plugin(TK_PRES_PLUGIN_ID,
                                                 TK_GAME_ADDR_DRAW_ACTOR,
                                                 tk_hook_on_draw_actor);
    (void)psx_mod_register_function_entry_plugin(TK_PRES_PLUGIN_ID,
                                                 TK_GAME_ADDR_MESH_RENDER_MASTER,
                                                 tk_hook_on_mesh_master);
    (void)psx_mod_register_function_entry_plugin(TK_PRES_PLUGIN_ID,
                                                 TK_GAME_ADDR_SET_VIDEO_MODE,
                                                 tk_hook_on_set_video_mode);

    /* Self-activate cleanly so preloaded_mods = "NONE" builds still arm the
     * guarded GAME.EXE hooks, register the presentation GPU provider, and apply
     * CLI / settings motion policy immediately. */
    tk_pres_mod_init();
}
