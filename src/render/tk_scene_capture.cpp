/*
 * tk_scene_capture.cpp — Thrill Kill Remaster M1
 *                        World Scene Capture, Immutable 6-Slot Ring & Bounded OT Walker
 */

#include "tk_scene_capture.h"
#include "../title/psx_title_shadow.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {

constexpr double kPi = 3.14159265358979323846;

/* =========================================================================
 * Portable Little-Endian Memory Readers & Hashing
 * ========================================================================= */

inline uint16_t read_u16(const uint8_t *p) {
    return static_cast<uint16_t>(p[0]) |
           static_cast<uint16_t>(static_cast<uint16_t>(p[1]) << 8);
}

inline int16_t read_i16(const uint8_t *p) {
    return static_cast<int16_t>(read_u16(p));
}

inline uint32_t read_u32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline int32_t read_i32(const uint8_t *p) {
    return static_cast<int32_t>(read_u32(p));
}

inline uint64_t fnv1a_init() { return 14695981039346656037ull; }

inline void fnv1a_bytes(uint64_t &h, const void *data, size_t len) {
    const auto *p = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint64_t>(p[i]);
        h *= 1099511628211ull;
    }
}

template <typename T>
inline void fnv1a_mix(uint64_t &h, const T &v) {
    fnv1a_bytes(h, &v, sizeof(T));
}

inline uint16_t sanitize_tpage(uint16_t tp) {
    tp = static_cast<uint16_t>(tp & 0x01FFu);
    if (((tp >> 7) & 3u) == 3u) {
        tp = static_cast<uint16_t>((tp & ~0x0180u) | 0x0100u);
    }
    return tp;
}

inline int16_t sign_extend_11(uint32_t v) {
    v &= 0x7FFu;
    if (v & 0x400u) v |= 0xFFFFF800u;
    return static_cast<int16_t>(v);
}

inline int gp0_command_word_count(uint8_t opcode) {
    if (opcode == 0x00u || opcode == 0x01u || opcode == 0x02u) {
        return (opcode == 0x02u) ? 3 : 1;
    }
    if (opcode >= 0xE1u && opcode <= 0xE6u) return 1;
    /* Polygons (0x20..0x3F) */
    if (opcode >= 0x20u && opcode <= 0x3Fu) {
        const bool quad = (opcode & 0x08u) != 0u;
        const bool textured = (opcode & 0x04u) != 0u;
        const bool gouraud = (opcode & 0x10u) != 0u;
        const int verts = quad ? 4 : 3;
        int words = 1 + verts; /* cmd/color0 + verts xy */
        if (textured) words += verts;
        if (gouraud) words += (verts - 1);
        return words;
    }
    /* Lines (0x40..0x5F) */
    if (opcode >= 0x40u && opcode <= 0x5Fu) {
        const bool poly = (opcode & 0x08u) != 0u;
        const bool gouraud = (opcode & 0x10u) != 0u;
        if (poly) return -1; /* 0x55555555 terminated */
        return gouraud ? 4 : 3;
    }
    /* Rectangles / Sprites (0x60..0x7F) */
    if (opcode >= 0x60u && opcode <= 0x7Fu) {
        const bool textured = (opcode & 0x04u) != 0u;
        const uint8_t size_code = static_cast<uint8_t>((opcode >> 3) & 3u);
        int words = 2; /* cmd/color + xy */
        if (textured) ++words;
        if (size_code == 0u) ++words; /* variable w/h */
        return words;
    }
    /* VRAM copy commands */
    if (opcode >= 0x80u && opcode <= 0x9Fu) return 4;
    if (opcode >= 0xA0u && opcode <= 0xDFu) return 3;
    return 0;
}

/* =========================================================================
 * 3x3 Matrix, Polar Decomposition & Quaternion Helpers
 * ========================================================================= */

inline double mat3_det(const double m[9]) {
    return m[0] * (m[4] * m[8] - m[5] * m[7]) -
           m[1] * (m[3] * m[8] - m[5] * m[6]) +
           m[2] * (m[3] * m[7] - m[4] * m[6]);
}

inline void mat3_mul(const double a[9], const double b[9], double out[9]) {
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

inline void mat3_transpose(const double m[9], double out[9]) {
    double tmp[9] = {
        m[0], m[3], m[6],
        m[1], m[4], m[7],
        m[2], m[5], m[8]
    };
    std::memcpy(out, tmp, sizeof(tmp));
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

bool mat3_polar_ortho(const double m[9], double q_out[9], double scale_out[3]) {
    for (int i = 0; i < 9; ++i) {
        if (!std::isfinite(m[i])) return false;
    }
    double q[9];
    for (int c = 0; c < 3; ++c) {
        const double len = std::hypot(std::hypot(m[c], m[3 + c]), m[6 + c]);
        if (!std::isfinite(len) || len < 1e-9) return false;
        if (scale_out) scale_out[c] = len;
        q[0 + c] = m[0 + c] / len;
        q[3 + c] = m[3 + c] / len;
        q[6 + c] = m[6 + c] / len;
    }
    const double init_det = mat3_det(q);
    if (!std::isfinite(init_det) || std::fabs(init_det) < 1e-6) return false;
    if (init_det < 0.0) {
        /* Flip axis 0 into scale if mirrored so Q remains proper SO(3). */
        if (scale_out) scale_out[0] = -scale_out[0];
        q[0] = -q[0]; q[3] = -q[3]; q[6] = -q[6];
    }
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

bool ortho_mat3_to_quat(const double q[9], double out_quat[4]) {
    const double trace = q[0] + q[4] + q[8];
    double w = 1.0, x = 0.0, y = 0.0, z = 0.0;
    if (trace > 0.0) {
        const double s = std::sqrt(trace + 1.0) * 2.0;
        w = 0.25 * s;
        x = (q[7] - q[5]) / s;
        y = (q[2] - q[6]) / s;
        z = (q[3] - q[1]) / s;
    } else if (q[0] > q[4] && q[0] > q[8]) {
        const double s = std::sqrt(1.0 + q[0] - q[4] - q[8]) * 2.0;
        w = (q[7] - q[5]) / s;
        x = 0.25 * s;
        y = (q[1] + q[3]) / s;
        z = (q[2] + q[6]) / s;
    } else if (q[4] > q[8]) {
        const double s = std::sqrt(1.0 + q[4] - q[0] - q[8]) * 2.0;
        w = (q[2] - q[6]) / s;
        x = (q[1] + q[3]) / s;
        y = 0.25 * s;
        z = (q[5] + q[7]) / s;
    } else {
        const double s = std::sqrt(1.0 + q[8] - q[0] - q[4]) * 2.0;
        w = (q[3] - q[1]) / s;
        x = (q[2] + q[6]) / s;
        y = (q[5] + q[7]) / s;
        z = 0.25 * s;
    }
    const double len = std::sqrt(w * w + x * x + y * y + z * z);
    if (!std::isfinite(len) || len < 1e-12) return false;
    out_quat[0] = w / len;
    out_quat[1] = x / len;
    out_quat[2] = y / len;
    out_quat[3] = z / len;
    return true;
}

TkCapturePose pose_identity() {
    TkCapturePose p{};
    p.rotation[0] = 1.0;
    p.scale[0] = p.scale[1] = p.scale[2] = 1.0;
    p.linear3x3[0] = p.linear3x3[4] = p.linear3x3[8] = 1.0;
    p.valid = true;
    return p;
}

TkCapturePose pose_from_euler_ps1(const int16_t pos[3],
                                  const int16_t rot[3],
                                  const int16_t scale[3]) {
    TkCapturePose p = pose_identity();
    for (int i = 0; i < 3; ++i) {
        p.position[i] = static_cast<double>(pos[i]);
        p.scale[i] = (scale[i] != 0) ? (static_cast<double>(scale[i]) / 4096.0) : 1.0;
    }
    const double to_rad = (2.0 * kPi) / 4096.0;
    const double rx = static_cast<double>(rot[0]) * to_rad;
    const double ry = static_cast<double>(rot[1]) * to_rad;
    const double rz = static_cast<double>(rot[2]) * to_rad;
    const double cx = std::cos(rx), sx = std::sin(rx);
    const double cy = std::cos(ry), sy = std::sin(ry);
    const double cz = std::cos(rz), sz = std::sin(rz);

    const double mx[9] = {1, 0, 0, 0, cx, -sx, 0, sx, cx};
    const double my[9] = {cy, 0, sy, 0, 1, 0, -sy, 0, cy};
    const double mz[9] = {cz, -sz, 0, sz, cz, 0, 0, 0, 1};
    double mxy[9], rmat[9];
    mat3_mul(mx, my, mxy);
    mat3_mul(mxy, mz, rmat);

    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            p.linear3x3[r * 3 + c] = rmat[r * 3 + c] * p.scale[c];
        }
    }
    if (!ortho_mat3_to_quat(rmat, p.rotation)) {
        p.rotation[0] = 1.0;
        p.rotation[1] = p.rotation[2] = p.rotation[3] = 0.0;
    }
    p.valid = true;
    return p;
}

uint64_t compute_material_key(const TkCaptureMaterial &m) {
    uint64_t h = fnv1a_init();
    fnv1a_mix(h, m.image_version);
    fnv1a_mix(h, m.palette_version);
    fnv1a_mix(h, m.tpage);
    fnv1a_mix(h, m.clut_x);
    fnv1a_mix(h, m.clut_y);
    fnv1a_mix(h, m.window);
    fnv1a_bytes(h, m.uv_domain, sizeof(m.uv_domain));
    fnv1a_mix(h, m.draw_flags);
    fnv1a_mix(h, m.blend);
    fnv1a_mix(h, m.mask);
    fnv1a_mix(h, m.texture_role);
    fnv1a_mix(h, m.surface_profile);
    fnv1a_mix(h, m.replacement_generation);
    return h;
}

uint64_t compute_stable_face_key(uint64_t mesh_key,
                                 uint32_t limb,
                                 uint32_t batch,
                                 uint32_t source_face,
                                 const uint64_t vertex_keys[3]) {
    uint64_t h = fnv1a_init();
    fnv1a_mix(h, mesh_key);
    fnv1a_mix(h, limb);
    fnv1a_mix(h, batch);
    fnv1a_mix(h, source_face);
    fnv1a_mix(h, vertex_keys[0]);
    fnv1a_mix(h, vertex_keys[1]);
    fnv1a_mix(h, vertex_keys[2]);
    return h;
}

struct FaceIdentityTuple {
    uint64_t mesh_key;
    uint32_t limb;
    uint32_t batch;
    uint32_t source_face;

    bool operator==(const FaceIdentityTuple &o) const {
        return mesh_key == o.mesh_key &&
               limb == o.limb &&
               batch == o.batch &&
               source_face == o.source_face;
    }
};

struct FaceIdentityHash {
    size_t operator()(const FaceIdentityTuple &k) const noexcept {
        uint64_t h = fnv1a_init();
        fnv1a_mix(h, k.mesh_key);
        fnv1a_mix(h, k.limb);
        fnv1a_mix(h, k.batch);
        fnv1a_mix(h, k.source_face);
        return static_cast<size_t>(h);
    }
};

/* =========================================================================
 * Immutable Ring Slot Backing Storage (Owned Exclusively by Host Slot)
 * ========================================================================= */

enum RingSlotState {
    RING_SLOT_FREE      = 0,
    RING_SLOT_BUILDING  = 1,
    RING_SLOT_PUBLISHED = 2
};

struct CaptureSlot {
    std::atomic<int>      state{RING_SLOT_FREE};
    std::atomic<uint32_t> reader_pins{0};
    uint64_t              handle_token = 0;

    TkCaptureFrame        meta{};
    std::vector<TkOrderedDraw>     ordered_draws;
    std::vector<TkCaptureInstance> instances;
    std::vector<TkCapturePose>     local_poses;
    std::vector<TkCapturePose>     world_poses;
    std::vector<TkCaptureFace>     faces;
    std::vector<TkCaptureMaterial> materials;
    std::vector<TkImpactEvent>     events;

    /* Scratch per-frame lookup maps (cleared on begin_frame, never exposed). */
    std::unordered_map<uint64_t, uint32_t> material_map;
    std::unordered_map<uint32_t, uint32_t> packet_to_face;

    void reset_for_build(uint32_t revision,
                         uint64_t scene_epoch,
                         uint64_t cut_epoch,
                         uint64_t serial) {
        std::memset(&meta, 0, sizeof(meta));
        meta.revision = revision;
        meta.scene_epoch = scene_epoch;
        meta.cut_epoch = cut_epoch;
        meta.buffer_serial = serial;
        meta.active_killer_slot = -1;
        meta.active_victim_slot = -1;
        meta.sealed = false;
        meta.refused = false;
        meta.refuse_reason = TK_CAP_REFUSE_NONE;

        ordered_draws.clear();
        instances.clear();
        local_poses.clear();
        world_poses.clear();
        faces.clear();
        materials.clear();
        events.clear();
        material_map.clear();
        packet_to_face.clear();
    }

    void bind_immutable_views() {
        /* Bind host-owned immutable slice pointers inside each instance & meta.
         * Vectors are NEVER mutated again until all reader_pins reach 0! */
        for (auto &inst : instances) {
            if (inst.pose_count > 0u &&
                inst.pose_offset + inst.pose_count <= local_poses.size() &&
                inst.pose_offset + inst.pose_count <= world_poses.size()) {
                inst.local_pose = local_poses.data() + inst.pose_offset;
                inst.world_pose = world_poses.data() + inst.pose_offset;
            } else {
                inst.local_pose = nullptr;
                inst.world_pose = nullptr;
            }
        }
        meta.ordered_draws = ordered_draws.empty() ? nullptr : ordered_draws.data();
        meta.ordered_draw_count = static_cast<uint32_t>(ordered_draws.size());
        meta.instances = instances.empty() ? nullptr : instances.data();
        meta.instance_count = static_cast<uint32_t>(instances.size());
        meta.local_poses = local_poses.empty() ? nullptr : local_poses.data();
        meta.local_pose_count = static_cast<uint32_t>(local_poses.size());
        meta.world_poses = world_poses.empty() ? nullptr : world_poses.data();
        meta.world_pose_count = static_cast<uint32_t>(world_poses.size());
        meta.faces = faces.empty() ? nullptr : faces.data();
        meta.face_count = static_cast<uint32_t>(faces.size());
        meta.materials = materials.empty() ? nullptr : materials.data();
        meta.material_count = static_cast<uint32_t>(materials.size());
        meta.events = events.empty() ? nullptr : events.data();
        meta.event_count = static_cast<uint32_t>(events.size());
    }
};

struct SlotSpawnTracker {
    int32_t  last_model_id = -1;
    int16_t  last_character_id = -1;
    uint64_t spawn_generation = 0u;
    bool     was_active = false;
};

} // namespace

struct TkSceneCaptureRing {
    TkCapturePoolLimits limits{};
    mutable std::mutex  ring_mutex;

    std::array<CaptureSlot, TK_CAPTURE_RING_SLOTS> slots{};
    int      building_slot = -1;
    int      latest_slot = -1;
    int      prev_slot = -1;
    uint32_t revision_counter = 1u;
    uint64_t scene_epoch = 1u;
    uint64_t cut_epoch = 1u;
    uint64_t next_serial = 1u;
    uint64_t next_handle_token = 1u;

    /* Dynamic actor slot spawn generation tracking (supports unbounded slots, NO 6-cap). */
    std::unordered_map<uint32_t, SlotSpawnTracker> actor_lifetimes;

    TkCapturePoolStats stats{};

    explicit TkSceneCaptureRing(const TkCapturePoolLimits *in_limits) {
        if (in_limits) {
            limits = *in_limits;
        } else {
            tk_capture_pool_limits_default(&limits);
        }
        stats.max_objects = limits.max_objects;
        stats.max_faces = limits.max_faces;
        stats.max_2d = limits.max_2d;
        stats.max_ordered_draws = limits.max_ordered_draws;
        stats.max_materials = limits.max_materials;
        stats.max_poses = limits.max_poses;
        stats.max_events = limits.max_events;
    }

    CaptureSlot *active_build_slot() {
        if (building_slot < 0 || building_slot >= static_cast<int>(TK_CAPTURE_RING_SLOTS)) {
            return nullptr;
        }
        return &slots[static_cast<size_t>(building_slot)];
    }

    void poison_build(CaptureSlot &slot, TkCaptureRefuseReason reason) {
        if (!slot.meta.refused) {
            slot.meta.refused = true;
            slot.meta.refuse_reason = reason;
        }
        switch (reason) {
        case TK_CAP_REFUSE_POOL_OBJECTS:
        case TK_CAP_REFUSE_POOL_FACES:
        case TK_CAP_REFUSE_POOL_2D:
        case TK_CAP_REFUSE_POOL_DRAWS:
        case TK_CAP_REFUSE_POOL_MATERIALS:
        case TK_CAP_REFUSE_POOL_POSES:
        case TK_CAP_REFUSE_POOL_EVENTS:
            ++stats.overflow_rejections;
            break;
        case TK_CAP_REFUSE_BOUNDS_ERROR:
        case TK_CAP_REFUSE_OVERFLOW_ARITH:
        case TK_CAP_REFUSE_OT_BOUNDS:
            ++stats.bounds_rejections;
            break;
        case TK_CAP_REFUSE_ALIGNMENT_ERROR:
            ++stats.alignment_rejections;
            break;
        case TK_CAP_REFUSE_OT_CYCLE:
            ++stats.cycle_rejections;
            break;
        default:
            break;
        }
    }

    uint32_t get_or_add_material(CaptureSlot &slot, const TkCaptureMaterial &mat_in, bool *ok_out) {
        TkCaptureMaterial mat = mat_in;
        mat.tpage = sanitize_tpage(mat.tpage);
        mat.window &= 0x000FFFFFu;
        mat.material_key = compute_material_key(mat);

        auto it = slot.material_map.find(mat.material_key);
        if (it != slot.material_map.end()) {
            if (ok_out) *ok_out = true;
            return it->second;
        }
        if (slot.materials.size() >= limits.max_materials) {
            poison_build(slot, TK_CAP_REFUSE_POOL_MATERIALS);
            if (ok_out) *ok_out = false;
            return UINT32_MAX;
        }
        const uint32_t idx = static_cast<uint32_t>(slot.materials.size());
        slot.materials.push_back(mat);
        slot.material_map.emplace(mat.material_key, idx);
        if (slot.materials.size() > stats.peak_materials) {
            stats.peak_materials = static_cast<uint32_t>(slot.materials.size());
        }
        if (ok_out) *ok_out = true;
        return idx;
    }

    uint64_t resolve_actor_spawn_gen(uint32_t actor_slot,
                                     int32_t model_id,
                                     int16_t character_id,
                                     bool active) {
        auto &tr = actor_lifetimes[actor_slot];
        if (!active) {
            tr.was_active = false;
            tr.last_model_id = -1;
            return tr.spawn_generation;
        }
        if (!tr.was_active ||
            tr.last_model_id != model_id ||
            tr.last_character_id != character_id ||
            tr.spawn_generation == 0u) {
            ++tr.spawn_generation;
            tr.last_model_id = model_id;
            tr.last_character_id = character_id;
            tr.was_active = true;
        }
        return tr.spawn_generation;
    }
};

/* =========================================================================
 * Public C API Implementation
 * ========================================================================= */

extern "C" {

void tk_capture_pool_limits_default(TkCapturePoolLimits *out_limits) {
    if (!out_limits) return;
    out_limits->max_objects = TK_CAP_DEFAULT_MAX_OBJECTS;
    out_limits->max_faces = TK_CAP_DEFAULT_MAX_FACES;
    out_limits->max_2d = TK_CAP_DEFAULT_MAX_2D;
    out_limits->max_ordered_draws = TK_CAP_DEFAULT_MAX_ORDERED_DRAWS;
    out_limits->max_materials = TK_CAP_DEFAULT_MAX_MATERIALS;
    out_limits->max_poses = TK_CAP_DEFAULT_MAX_POSES;
    out_limits->max_events = TK_CAP_DEFAULT_MAX_EVENTS;
}

void tk_capture_ot_limits_default(TkCaptureOtLimits *out_limits) {
    if (!out_limits) return;
    out_limits->max_nodes = 32768u;
    out_limits->max_packets = 16384u;
    out_limits->max_commands = 32768u;
}

bool tk_capture_validate_ram_span(uint32_t guest_va,
                                  size_t byte_len,
                                  uint32_t align,
                                  size_t ram_size,
                                  uint32_t *out_phys) {
    /* Reject KSEG2 (>= 0xC0000000) and invalid RAM size. */
    if (guest_va >= 0xC0000000u || ram_size == 0u) return false;
    if (align > 1u && (guest_va & (align - 1u)) != 0u) return false;

    const size_t effective_ram = std::min<size_t>(ram_size, TK_OCT98_PS1_RAM_SIZE);
    const uint32_t phys = (guest_va < 0x80000000u) ? guest_va : (guest_va & 0x1FFFFFFFu);
    if (static_cast<size_t>(phys) < effective_ram) {
        if (byte_len > effective_ram - static_cast<size_t>(phys)) return false;
        if (out_phys) *out_phys = phys;
        return true;
    }

    /* Accept valid PS1 Scratchpad RAM spans (1 KiB @ 0x1F800000..0x1F800400).
     * GAME.EXE render_mesh_master copies vertices 0..127 into scratchpad. */
    constexpr uint32_t kScratchpadBase = 0x1F800000u;
    constexpr uint32_t kScratchpadEnd  = 0x1F800400u;
    if (phys >= kScratchpadBase && phys < kScratchpadEnd &&
        byte_len <= static_cast<size_t>(kScratchpadEnd - phys)) {
        if (out_phys) *out_phys = phys;
        return true;
    }

    return false;
}

bool tk_capture_validate_tri_block(TkCapturePrimType prim_type,
                                   uint32_t block_va,
                                   int32_t face_count,
                                   size_t ram_size,
                                   uint32_t *out_phys,
                                   size_t *out_last_byte_exclusive) {
    if (face_count <= 0) return false;
    uint32_t stride = 0u;
    uint32_t vptr_ofs = 0u;
    switch (prim_type) {
    case TK_CAP_PRIM_G3:
        stride = TK_OCT98_STRIDE_G3;
        vptr_ofs = TK_OCT98_VPTR_OFS_G3;
        break;
    case TK_CAP_PRIM_FT3:
        stride = TK_OCT98_STRIDE_FT3;
        vptr_ofs = TK_OCT98_VPTR_OFS_FT3;
        break;
    case TK_CAP_PRIM_GT3:
        stride = TK_OCT98_STRIDE_GT3;
        vptr_ofs = TK_OCT98_VPTR_OFS_GT3;
        break;
    default:
        return false;
    }

    /* Checked 64-bit multiplication + last referenced word (+4 overhang for v2_ptr!). */
    const uint64_t ucount = static_cast<uint64_t>(face_count);
    const uint64_t nominal_span = ucount * static_cast<uint64_t>(stride);
    const uint64_t last_rec_v2_end =
        (ucount - 1ull) * static_cast<uint64_t>(stride) + static_cast<uint64_t>(vptr_ofs) + 12ull;
    const uint64_t required_bytes = std::max(nominal_span + TK_OCT98_TRI_BOUNDARY_OVERHANG,
                                             last_rec_v2_end);

    if (required_bytes > TK_OCT98_PS1_RAM_SIZE) return false;

    uint32_t phys = 0u;
    const size_t effective_ram = std::min<size_t>(ram_size, TK_OCT98_PS1_RAM_SIZE);
    if (!tk_capture_validate_ram_span(block_va, static_cast<size_t>(required_bytes),
                                      4u, ram_size, &phys) ||
        static_cast<size_t>(phys) >= effective_ram) {
        return false;
    }
    if (out_phys) *out_phys = phys;
    if (out_last_byte_exclusive) {
        *out_last_byte_exclusive = static_cast<size_t>(phys) + static_cast<size_t>(required_bytes);
    }
    return true;
}

bool tk_capture_pose_from_ps1_matrix(const int16_t r_q12[9],
                                     const int32_t t[3],
                                     TkCapturePose *out_pose) {
    if (!r_q12 || !t || !out_pose) return false;
    std::memset(out_pose, 0, sizeof(*out_pose));
    double lin[9];
    for (int i = 0; i < 9; ++i) {
        lin[i] = static_cast<double>(r_q12[i]) / 4096.0;
    }
    double ortho[9]{};
    double scale[3] = {1.0, 1.0, 1.0};
    if (!mat3_polar_ortho(lin, ortho, scale)) return false;
    if (!ortho_mat3_to_quat(ortho, out_pose->rotation)) return false;
    for (int i = 0; i < 3; ++i) {
        out_pose->position[i] = static_cast<double>(t[i]);
        out_pose->scale[i] = scale[i];
    }
    std::memcpy(out_pose->linear3x3, lin, sizeof(lin));
    out_pose->valid = true;
    return true;
}

bool tk_capture_decompose_camera_oct98(const int16_t r_q12[9],
                                       const int32_t t[3],
                                       int32_t aspect_scale_q12,
                                       double geom_screen_h,
                                       double center_x,
                                       double center_y,
                                       double near_z,
                                       TkCaptureCamera *out_camera,
                                       TkCaptureLens *out_lens) {
    if (!r_q12 || !t || !out_camera || !out_lens) return false;
    if (aspect_scale_q12 <= 0 ||
        !std::isfinite(geom_screen_h) || geom_screen_h <= 0.0 ||
        !std::isfinite(center_x) || !std::isfinite(center_y) ||
        !std::isfinite(near_z) || near_z <= 0.0) {
        return false;
    }

    const double aspect_x = static_cast<double>(aspect_scale_q12) / 4096.0;
    double unscaled_lin[9];
    double unscaled_t[3];
    for (int c = 0; c < 3; ++c) {
        unscaled_lin[0 * 3 + c] = (static_cast<double>(r_q12[0 * 3 + c]) / 4096.0) / aspect_x;
        unscaled_lin[1 * 3 + c] = static_cast<double>(r_q12[1 * 3 + c]) / 4096.0;
        unscaled_lin[2 * 3 + c] = static_cast<double>(r_q12[2 * 3 + c]) / 4096.0;
    }
    unscaled_t[0] = static_cast<double>(t[0]) / aspect_x;
    unscaled_t[1] = static_cast<double>(t[1]);
    unscaled_t[2] = static_cast<double>(t[2]);

    double q_w2v[9]{};
    double scale_w2v[3] = {1.0, 1.0, 1.0};
    if (!mat3_polar_ortho(unscaled_lin, q_w2v, scale_w2v)) return false;

    double r_inv[9]{};
    if (!mat3_invert(unscaled_lin, r_inv)) return false;

    double q_c2w[9]{};
    mat3_transpose(q_w2v, q_c2w);

    double cam_pos[3];
    for (int r = 0; r < 3; ++r) {
        cam_pos[r] = -(r_inv[r * 3 + 0] * unscaled_t[0] +
                       r_inv[r * 3 + 1] * unscaled_t[1] +
                       r_inv[r * 3 + 2] * unscaled_t[2]);
        if (!std::isfinite(cam_pos[r])) return false;
    }

    double residual[9]{};
    mat3_mul(unscaled_lin, q_c2w, residual);
    if (mat3_det(residual) <= 1e-12) return false;

    std::memset(out_camera, 0, sizeof(*out_camera));
    if (!ortho_mat3_to_quat(q_w2v, out_camera->world_to_view.rotation)) return false;
    if (!ortho_mat3_to_quat(q_c2w, out_camera->camera_to_world.rotation)) return false;

    for (int i = 0; i < 3; ++i) {
        out_camera->world_to_view.position[i] = unscaled_t[i];
        out_camera->world_to_view.scale[i] = scale_w2v[i];
        out_camera->camera_to_world.position[i] = cam_pos[i];
        out_camera->camera_to_world.scale[i] = 1.0;
        out_camera->raw_translation[i] = static_cast<double>(t[i]);
    }
    for (int i = 0; i < 9; ++i) {
        out_camera->raw_linear[i] = static_cast<double>(r_q12[i]) / 4096.0;
    }
    std::memcpy(out_camera->world_to_view.linear3x3, unscaled_lin, sizeof(unscaled_lin));
    std::memcpy(out_camera->camera_to_world.linear3x3, q_c2w, sizeof(q_c2w));
    std::memcpy(out_camera->view_linear_residual, residual, sizeof(residual));
    out_camera->world_to_view.valid = true;
    out_camera->camera_to_world.valid = true;
    out_camera->valid = true;

    out_lens->geom_screen_h = geom_screen_h;
    out_lens->aspect_scale_q12 = aspect_scale_q12;
    out_lens->focal_x = geom_screen_h * aspect_x;
    out_lens->focal_y = geom_screen_h;
    out_lens->center_x = center_x;
    out_lens->center_y = center_y;
    out_lens->near_z = near_z;
    out_lens->far_z = 65536.0;
    return true;
}

TkSceneCaptureRing *tk_capture_ring_create(const TkCapturePoolLimits *limits) {
    return new TkSceneCaptureRing(limits);
}

void tk_capture_ring_destroy(TkSceneCaptureRing *ring) {
    delete ring;
}

void tk_capture_ring_reset(TkSceneCaptureRing *ring, bool bump_cut_epoch) {
    if (!ring) return;
    std::lock_guard<std::mutex> lock(ring->ring_mutex);
    ++ring->scene_epoch;
    if (bump_cut_epoch) {
        ++ring->cut_epoch;
    }
    ring->next_serial += 2u;
    ring->building_slot = -1;
    ring->latest_slot = -1;
    ring->prev_slot = -1;
    ring->actor_lifetimes.clear();
    for (auto &slot : ring->slots) {
        if (slot.reader_pins.load(std::memory_order_acquire) == 0u) {
            slot.state.store(RING_SLOT_FREE, std::memory_order_release);
        }
    }
}

bool tk_capture_ring_begin_frame(TkSceneCaptureRing *ring,
                                 const TkCaptureFrameBegin *begin_info) {
    if (!ring || !begin_info) return false;
    std::lock_guard<std::mutex> lock(ring->ring_mutex);

    if (ring->building_slot >= 0) {
        ring->slots[static_cast<size_t>(ring->building_slot)].state.store(
            RING_SLOT_FREE, std::memory_order_release);
        ring->building_slot = -1;
    }

    /* Acquire an unpinned slot from the 6-slot ring, preferring FREE slots and
     * never evicting latest_slot, prev_slot, or any reader-pinned slot! */
    int chosen = -1;
    for (int i = 0; i < static_cast<int>(TK_CAPTURE_RING_SLOTS); ++i) {
        auto &s = ring->slots[static_cast<size_t>(i)];
        if (s.reader_pins.load(std::memory_order_acquire) > 0u) continue;
        if (s.state.load(std::memory_order_acquire) == RING_SLOT_FREE) {
            chosen = i;
            break;
        }
    }
    if (chosen < 0) {
        uint64_t oldest_serial = UINT64_MAX;
        for (int i = 0; i < static_cast<int>(TK_CAPTURE_RING_SLOTS); ++i) {
            if (i == ring->latest_slot || i == ring->prev_slot) continue;
            auto &s = ring->slots[static_cast<size_t>(i)];
            if (s.reader_pins.load(std::memory_order_acquire) > 0u) continue;
            if (s.meta.buffer_serial < oldest_serial) {
                oldest_serial = s.meta.buffer_serial;
                chosen = i;
            }
        }
    }
    if (chosen < 0) {
        /* Last resort if prev_slot is unpinned and all other 5 slots are pinned. */
        if (ring->prev_slot >= 0 &&
            ring->slots[static_cast<size_t>(ring->prev_slot)].reader_pins.load(
                std::memory_order_acquire) == 0u) {
            chosen = ring->prev_slot;
            ring->prev_slot = -1;
        }
    }
    if (chosen < 0) {
        ++ring->stats.frames_refused;
        ++ring->stats.overflow_rejections;
        return false;
    }

    if (begin_info->scene_cut) {
        ++ring->cut_epoch;
    }

    auto &slot = ring->slots[static_cast<size_t>(chosen)];
    slot.state.store(RING_SLOT_BUILDING, std::memory_order_release);
    slot.reset_for_build(ring->revision_counter++,
                         ring->scene_epoch,
                         ring->cut_epoch,
                         ring->next_serial++);
    slot.meta.guest_tick = begin_info->guest_tick;
    slot.meta.display_time_ns = begin_info->display_time_ns;
    slot.meta.vblank_count = begin_info->vblank_count;
    slot.meta.active_buffer_idx = begin_info->active_buffer_idx;
    slot.meta.visible_rect = begin_info->visible_rect;
    slot.meta.draw_clip = begin_info->draw_clip;
    slot.meta.game_mode = begin_info->game_mode;
    slot.meta.active_killer_slot = begin_info->active_killer_slot;
    slot.meta.active_victim_slot = begin_info->active_victim_slot;
    slot.meta.kill_loader_state = begin_info->kill_loader_state;

    ring->building_slot = chosen;
    ++ring->stats.frames_begun;
    return true;
}

bool tk_capture_read_camera_oct98(TkSceneCaptureRing *ring,
                                  const uint8_t *ram,
                                  size_t ram_size,
                                  double draw_ofs_x,
                                  double draw_ofs_y,
                                  double near_z) {
    if (!ring || !ram) return false;
    CaptureSlot *slot = ring->active_build_slot();
    if (!slot || slot->meta.refused) return false;

    uint32_t cam_mtx_phys = 0u;
    if (!tk_capture_validate_ram_span(TK_OCT98_ADDR_CAMERA_VIEW_MTX, 32u, 4u, ram_size, &cam_mtx_phys)) {
        ring->poison_build(*slot, TK_CAP_REFUSE_BOUNDS_ERROR);
        return false;
    }

    int16_t r_q12[9]{};
    int32_t t[3]{};
    for (uint32_t i = 0; i < 9u; ++i) {
        r_q12[i] = read_i16(ram + cam_mtx_phys + i * 2u);
    }
    for (uint32_t i = 0; i < 3u; ++i) {
        t[i] = read_i32(ram + cam_mtx_phys + 0x14u + i * 4u);
    }

    double geom_h = 350.0;
    uint32_t h_phys = 0u;
    if (tk_capture_validate_ram_span(TK_OCT98_ADDR_GEOM_SCREEN_H, 4u, 4u, ram_size, &h_phys)) {
        const uint32_t h_raw = read_u32(ram + h_phys);
        if (h_raw > 0u && h_raw < 65536u) geom_h = static_cast<double>(h_raw);
    }

    uint32_t res_mode = 2u;
    uint32_t rm_phys = 0u;
    if (tk_capture_validate_ram_span(TK_OCT98_ADDR_RES_MODE_IDX, 4u, 4u, ram_size, &rm_phys)) {
        const uint32_t rm_raw = read_u32(ram + rm_phys);
        if (rm_raw < 4u) res_mode = rm_raw;
    }

    static constexpr int32_t kDefaultScales[4] = {
        TK_OCT98_SCALE_Q12_0, TK_OCT98_SCALE_Q12_1,
        TK_OCT98_SCALE_Q12_2, TK_OCT98_SCALE_Q12_3
    };
    int32_t scale_q12 = kDefaultScales[res_mode];
    uint32_t st_phys = 0u;
    if (tk_capture_validate_ram_span(TK_OCT98_ADDR_ASPECT_SCALE_TABLE + res_mode * 4u,
                                     4u, 4u, ram_size, &st_phys)) {
        const int32_t s_raw = read_i32(ram + st_phys);
        if (s_raw > 0) scale_q12 = s_raw;
    }

    int32_t guest_w = slot->meta.visible_rect.w > 0 ? slot->meta.visible_rect.w : 512;
    uint32_t sw_phys = 0u;
    if (tk_capture_validate_ram_span(TK_OCT98_ADDR_SCREEN_WIDTH, 4u, 4u, ram_size, &sw_phys)) {
        const int32_t sw = read_i32(ram + sw_phys);
        if (sw > 0 && sw <= 1024) guest_w = sw;
    }

    TkCaptureCamera cam{};
    TkCaptureLens lens{};
    if (!tk_capture_decompose_camera_oct98(r_q12, t, scale_q12, geom_h,
                                           draw_ofs_x, draw_ofs_y,
                                           near_z > 0.0 ? near_z : 1.0,
                                           &cam, &lens)) {
        ring->poison_build(*slot, TK_CAP_REFUSE_BAD_CAMERA);
        return false;
    }

    /* Copy raw camera object transform from 0x800CFD00 (+0x08 pos, +0x0E rot, +0x14 scale). */
    uint32_t cam_obj_phys = 0u;
    if (tk_capture_validate_ram_span(TK_OCT98_ADDR_CAMERA_OBJ, 0x1Au, 2u, ram_size, &cam_obj_phys)) {
        for (uint32_t i = 0; i < 3u; ++i) {
            cam.raw_obj_pos[i] = read_i16(ram + cam_obj_phys + 0x08u + i * 2u);
            cam.raw_obj_rot[i] = read_i16(ram + cam_obj_phys + 0x0Eu + i * 2u);
            cam.raw_obj_scale[i] = read_i16(ram + cam_obj_phys + 0x14u + i * 2u);
        }
    }

    lens.res_mode_idx = res_mode;
    lens.draw_ofs_x = draw_ofs_x;
    lens.draw_ofs_y = draw_ofs_y;
    lens.guest_screen_w = guest_w;
    lens.guest_screen_h = slot->meta.visible_rect.h > 0 ? slot->meta.visible_rect.h : 240;

    /* Also refresh vblank_count / buffer_sel / overlay globals from Oct-1998 RAM if valid. */
    uint32_t vbl_phys = 0u;
    if (tk_capture_validate_ram_span(TK_OCT98_ADDR_VBLANK_COUNT, 4u, 4u, ram_size, &vbl_phys)) {
        slot->meta.vblank_count = read_u32(ram + vbl_phys);
    }
    uint32_t bsel_phys = 0u;
    if (tk_capture_validate_ram_span(TK_OCT98_ADDR_BUFFER_SEL, 4u, 4u, ram_size, &bsel_phys)) {
        slot->meta.active_buffer_idx = (read_u32(ram + bsel_phys) != 0u) ? 1u : 0u;
    }

    slot->meta.camera = cam;
    slot->meta.lens = lens;
    return true;
}

bool tk_capture_read_actors_oct98(TkSceneCaptureRing *ring,
                                  const uint8_t *ram,
                                  size_t ram_size,
                                  uint32_t *out_instances_added) {
    if (out_instances_added) *out_instances_added = 0u;
    if (!ring || !ram) return false;
    CaptureSlot *slot = ring->active_build_slot();
    if (!slot || slot->meta.refused) return false;

    /* Read dynamic object/model bound from 0x8009F768 — NO hardcoded 6-object limit! */
    uint32_t bound_phys = 0u;
    if (!tk_capture_validate_ram_span(TK_OCT98_ADDR_OBJECT_BOUND, 4u, 4u, ram_size, &bound_phys)) {
        ring->poison_build(*slot, TK_CAP_REFUSE_BOUNDS_ERROR);
        return false;
    }
    const int32_t raw_bound = read_i32(ram + bound_phys);
    if (raw_bound < 0) {
        ring->poison_build(*slot, TK_CAP_REFUSE_BOUNDS_ERROR);
        return false;
    }
    const uint32_t obj_count = static_cast<uint32_t>(raw_bound);
    if (obj_count == 0u) return true;

    /* Checked multiplication for G_Objects[obj_count] * 0x278. */
    const uint64_t total_obj_bytes =
        static_cast<uint64_t>(obj_count) * static_cast<uint64_t>(TK_OCT98_G_OBJECT_STRIDE);
    uint32_t objs_phys = 0u;
    if (total_obj_bytes > TK_OCT98_PS1_RAM_SIZE ||
        !tk_capture_validate_ram_span(TK_OCT98_ADDR_G_OBJECTS,
                                      static_cast<size_t>(total_obj_bytes),
                                      4u, ram_size, &objs_phys)) {
        ring->poison_build(*slot, TK_CAP_REFUSE_BOUNDS_ERROR);
        return false;
    }

    uint32_t added = 0u;
    for (uint32_t s = 0u; s < obj_count; ++s) {
        if (slot->instances.size() >= ring->limits.max_objects) {
            ring->poison_build(*slot, TK_CAP_REFUSE_POOL_OBJECTS);
            return false;
        }

        const uint8_t *obj = ram + objs_phys + s * TK_OCT98_G_OBJECT_STRIDE;
        const int16_t model_id = read_i16(obj + TK_OCT98_OBJ_OFS_MODEL_ID);
        const uint8_t hidden_flag = obj[TK_OCT98_OBJ_OFS_HIDDEN];
        const uint32_t obj_limb_mask = read_u32(obj + TK_OCT98_OBJ_OFS_MASK);
        const int16_t char_id = read_i16(obj + TK_OCT98_OBJ_OFS_CHARACTER);
        const uint16_t skip_flag = read_u16(obj + TK_OCT98_OBJ_OFS_SKIP);

        int16_t pos[3], rot[3], scl[3];
        for (uint32_t k = 0; k < 3u; ++k) {
            pos[k] = read_i16(obj + TK_OCT98_OBJ_OFS_POS + k * 2u);
            rot[k] = read_i16(obj + TK_OCT98_OBJ_OFS_ROT + k * 2u);
            scl[k] = read_i16(obj + TK_OCT98_OBJ_OFS_SCALE + k * 2u);
        }

        TkCaptureVisibilityReason vis = TK_VIS_ACTIVE_VISIBLE;
        if (model_id < 0) {
            vis = TK_VIS_DELETED_OBJECT;
        } else if (hidden_flag == 1u) {
            vis = TK_VIS_HIDDEN_BY_OBJECT;
        } else if (skip_flag != 0u) {
            vis = TK_VIS_SKIPPED_OBJECT;
        }

        uint32_t subobj_count = 0u;
        uint32_t model_limb_mask = 0u;
        if (model_id >= 0) {
            const uint64_t m_off =
                static_cast<uint64_t>(model_id) * static_cast<uint64_t>(TK_OCT98_G_MODEL_STRIDE);
            uint32_t model_phys = 0u;
            if (m_off + TK_OCT98_G_MODEL_STRIDE <= TK_OCT98_PS1_RAM_SIZE &&
                tk_capture_validate_ram_span(
                    TK_OCT98_ADDR_G_MODELS + static_cast<uint32_t>(m_off),
                    TK_OCT98_G_MODEL_STRIDE, 4u, ram_size, &model_phys)) {
                const uint32_t raw_sub = read_u32(ram + model_phys + TK_OCT98_MODEL_OFS_SUBOBJ_COUNT);
                subobj_count = std::min<uint32_t>(raw_sub, TK_CAP_MAX_LIMBS_PER_INSTANCE);
                model_limb_mask = read_u32(ram + model_phys + TK_OCT98_MODEL_OFS_MASK);
            }
        }

        /* Combine actor (+0x68) and model (+0x2B8) hide masks — any bit set is
         * an intentionally hidden limb that MUST NEVER cast shadows. */
        const uint32_t effective_hide_mask = obj_limb_mask | model_limb_mask;
        const bool object_alive = (vis == TK_VIS_ACTIVE_VISIBLE);
        const uint64_t spawn_gen =
            ring->resolve_actor_spawn_gen(s, static_cast<int32_t>(model_id), char_id, object_alive);

        uint64_t model_digest = fnv1a_init();
        fnv1a_mix(model_digest, model_id);
        fnv1a_mix(model_digest, char_id);
        fnv1a_mix(model_digest, subobj_count);

        uint64_t topo = fnv1a_init();
        fnv1a_mix(topo, model_digest);
        fnv1a_mix(topo, effective_hide_mask);
        fnv1a_mix(topo, static_cast<uint32_t>(vis));

        TkCaptureInstance inst{};
        inst.slot = s;
        inst.spawn_generation = spawn_gen;
        inst.model_digest = model_digest;
        inst.model_id = static_cast<int32_t>(model_id);
        inst.character_id = char_id;
        inst.part = UINT32_MAX;
        inst.topology_version = topo;
        inst.limb_count = subobj_count;
        inst.root_local_pose = pose_from_euler_ps1(pos, rot, scl);
        inst.root_world_pose = inst.root_local_pose;
        inst.visibility_reason = vis;

        if (!object_alive) {
            /* Deleted, hidden (+0x04), or skipped (+0x25E): ZERO pass masks! */
            inst.pass_masks = TK_PASS_NONE;
            inst.visible_parts = 0u;
            inst.hidden_parts = (subobj_count >= 64u) ? UINT64_MAX
                                : ((subobj_count > 0u) ? ((1ull << subobj_count) - 1ull) : 0ull);
            for (uint32_t l = 0u; l < TK_CAP_MAX_LIMBS_PER_INSTANCE; ++l) {
                inst.limb_pass_masks[l] = TK_PASS_NONE;
                inst.limb_visibility[l] = vis;
            }
        } else {
            inst.pass_masks = TK_PASS_ALL_WORLD;
            for (uint32_t l = 0u; l < subobj_count; ++l) {
                const bool limb_hidden = (l < 32u) && (((effective_hide_mask >> l) & 1u) != 0u);
                if (limb_hidden) {
                    inst.hidden_parts |= (1ull << l);
                    inst.limb_pass_masks[l] = TK_PASS_NONE;
                    inst.limb_visibility[l] = TK_VIS_HIDDEN_BY_LIMB_MASK;
                } else {
                    inst.visible_parts |= (1ull << l);
                    inst.limb_pass_masks[l] = TK_PASS_ALL_WORLD;
                    inst.limb_visibility[l] = TK_VIS_ACTIVE_VISIBLE;
                }
            }
            /* If all limbs are hidden by mask on a multi-limb model, object casts nothing. */
            if (subobj_count > 0u && inst.visible_parts == 0u) {
                inst.pass_masks = TK_PASS_NONE;
            }
        }

        slot->instances.push_back(inst);
        ++added;
    }

    if (slot->instances.size() > ring->stats.peak_objects) {
        ring->stats.peak_objects = static_cast<uint32_t>(slot->instances.size());
    }
    if (out_instances_added) *out_instances_added = added;
    return true;
}

bool tk_capture_read_limb_matrices_oct98(TkSceneCaptureRing *ring,
                                         uint32_t instance_index,
                                         const uint8_t *ram,
                                         size_t ram_size,
                                         uint32_t limb_count) {
    if (!ring || !ram) return false;
    CaptureSlot *slot = ring->active_build_slot();
    if (!slot || slot->meta.refused) return false;
    if (instance_index >= slot->instances.size()) {
        ring->poison_build(*slot, TK_CAP_REFUSE_INVALID_ARGS);
        return false;
    }
    if (limb_count == 0u) return true;
    if (limb_count > TK_CAP_MAX_LIMBS_PER_INSTANCE) {
        ring->poison_build(*slot, TK_CAP_REFUSE_BOUNDS_ERROR);
        return false;
    }

    const size_t mtx_bytes = static_cast<size_t>(limb_count) * TK_OCT98_LIMB_MTX_STRIDE;
    uint32_t world_phys = 0u;
    uint32_t view_phys = 0u;
    if (!tk_capture_validate_ram_span(TK_OCT98_ADDR_LIMB_WORLD_MTX, mtx_bytes, 4u, ram_size, &world_phys) ||
        !tk_capture_validate_ram_span(TK_OCT98_ADDR_LIMB_VIEW_MTX, mtx_bytes, 4u, ram_size, &view_phys)) {
        ring->poison_build(*slot, TK_CAP_REFUSE_BOUNDS_ERROR);
        return false;
    }

    if (slot->local_poses.size() + limb_count > ring->limits.max_poses ||
        slot->world_poses.size() + limb_count > ring->limits.max_poses) {
        ring->poison_build(*slot, TK_CAP_REFUSE_POOL_POSES);
        return false;
    }

    auto &inst = slot->instances[instance_index];
    const bool is_arena = (inst.model_id == 0);
    uint32_t skip_phys = 0u;
    const bool have_skip_table =
        is_arena &&
        tk_capture_validate_ram_span(TK_OCT98_ADDR_LIMB_SKIP_TABLE, limb_count, 1u, ram_size, &skip_phys);

    const uint32_t pose_offset = static_cast<uint32_t>(slot->world_poses.size());
    inst.pose_offset = pose_offset;
    inst.pose_count = limb_count;
    if (inst.limb_count < limb_count) inst.limb_count = limb_count;

    for (uint32_t l = 0u; l < limb_count; ++l) {
        const uint8_t *wm = ram + world_phys + l * TK_OCT98_LIMB_MTX_STRIDE;
        const uint8_t *vm = ram + view_phys + l * TK_OCT98_LIMB_MTX_STRIDE;

        int16_t wr[9], vr[9];
        int32_t wt[3], vt[3];
        for (uint32_t i = 0; i < 9u; ++i) {
            wr[i] = read_i16(wm + i * 2u);
            vr[i] = read_i16(vm + i * 2u);
        }
        for (uint32_t i = 0; i < 3u; ++i) {
            wt[i] = read_i32(wm + 0x14u + i * 4u);
            vt[i] = read_i32(vm + 0x14u + i * 4u);
        }

        TkCapturePose wpose{};
        TkCapturePose vpose{};
        if (!tk_capture_pose_from_ps1_matrix(wr, wt, &wpose)) {
            wpose = pose_identity();
            wpose.valid = false;
        }
        if (!tk_capture_pose_from_ps1_matrix(vr, vt, &vpose)) {
            vpose = pose_identity();
            vpose.valid = false;
        }
        slot->world_poses.push_back(wpose);
        slot->local_poses.push_back(vpose);

        /* Respect arena skip table (0x800E2DF0) ONLY for model_id == 0 (verified at
         * 0x800788C4: bne fp, zero, skip_table_bypass). Never override an intentionally
         * hidden fighter limb (+0x68/+0x2B8)! */
        if (have_skip_table && ram[skip_phys + l] != 0u &&
            inst.limb_visibility[l] == TK_VIS_ACTIVE_VISIBLE) {
            inst.limb_visibility[l] = TK_VIS_ARENA_SKIP_TABLE;
            inst.limb_pass_masks[l] = TK_PASS_NONE;
            inst.visible_parts &= ~(1ull << l);
            inst.hidden_parts |= (1ull << l);
        }
    }

    if (slot->world_poses.size() > ring->stats.peak_poses) {
        ring->stats.peak_poses = static_cast<uint32_t>(slot->world_poses.size());
    }
    return true;
}

bool tk_capture_ingest_tri_batch_oct98(TkSceneCaptureRing *ring,
                                       TkCapturePrimType prim_type,
                                       uint32_t instance_index,
                                       uint32_t limb_index,
                                       uint32_t batch_index,
                                       const uint8_t *ram,
                                       size_t ram_size,
                                       uint32_t block_va,
                                       int32_t face_count,
                                       uint32_t vertex_base_va,
                                       uint64_t image_version,
                                       uint64_t palette_version,
                                       uint32_t tex_window,
                                       uint32_t draw_e1,
                                       uint8_t mask_bits,
                                       TkTextureRole texture_role,
                                       TkSurfaceProfile surface_profile,
                                       uint64_t replacement_generation,
                                       uint32_t *out_faces_added) {
    if (out_faces_added) *out_faces_added = 0u;
    if (!ring || !ram) return false;
    CaptureSlot *slot = ring->active_build_slot();
    if (!slot || slot->meta.refused) return false;
    if (instance_index >= slot->instances.size() || limb_index >= TK_CAP_MAX_LIMBS_PER_INSTANCE) {
        ++ring->stats.tri_batches_rejected;
        ring->poison_build(*slot, TK_CAP_REFUSE_INVALID_ARGS);
        return false;
    }

    /* Validate record block alignment, count > 0, count*stride overflow, AND the
     * +4 byte vertex-triplet overhang word past the nominal stride! */
    uint32_t block_phys = 0u;
    size_t last_byte_excl = 0u;
    if (!tk_capture_validate_tri_block(prim_type, block_va, face_count, ram_size,
                                       &block_phys, &last_byte_excl)) {
        ++ring->stats.tri_batches_rejected;
        const bool bad_align = (block_va & 3u) != 0u;
        ring->poison_build(*slot, bad_align ? TK_CAP_REFUSE_ALIGNMENT_ERROR
                                            : TK_CAP_REFUSE_BOUNDS_ERROR);
        return false;
    }
    (void)last_byte_excl;

    /* Read active double-buffer selector at 0x8009F550. */
    uint32_t buf_sel = slot->meta.active_buffer_idx;
    uint32_t bsel_phys = 0u;
    if (tk_capture_validate_ram_span(TK_OCT98_ADDR_BUFFER_SEL, 4u, 4u, ram_size, &bsel_phys)) {
        buf_sel = (read_u32(ram + bsel_phys) != 0u) ? 1u : 0u;
    }

    uint32_t stride = 0u, pkt_ofs = 0u, pkt_bytes = 0u, vptr_ofs = 0u;
    switch (prim_type) {
    case TK_CAP_PRIM_G3:
        stride = TK_OCT98_STRIDE_G3;
        pkt_ofs = buf_sel ? TK_OCT98_PKT1_OFS_G3 : TK_OCT98_PKT0_OFS_G3;
        pkt_bytes = TK_OCT98_PKT_BYTES_G3;
        vptr_ofs = TK_OCT98_VPTR_OFS_G3;
        break;
    case TK_CAP_PRIM_FT3:
        stride = TK_OCT98_STRIDE_FT3;
        pkt_ofs = buf_sel ? TK_OCT98_PKT1_OFS_FT3 : TK_OCT98_PKT0_OFS_FT3;
        pkt_bytes = TK_OCT98_PKT_BYTES_FT3;
        vptr_ofs = TK_OCT98_VPTR_OFS_FT3;
        break;
    case TK_CAP_PRIM_GT3:
        stride = TK_OCT98_STRIDE_GT3;
        pkt_ofs = buf_sel ? TK_OCT98_PKT1_OFS_GT3 : TK_OCT98_PKT0_OFS_GT3;
        pkt_bytes = TK_OCT98_PKT_BYTES_GT3;
        vptr_ofs = TK_OCT98_VPTR_OFS_GT3;
        break;
    default:
        ++ring->stats.tri_batches_rejected;
        ring->poison_build(*slot, TK_CAP_REFUSE_INVALID_ARGS);
        return false;
    }

    const auto &inst = slot->instances[instance_index];

    /* NEVER emit geometry or shadow casters for intentionally hidden/deleted
     * objects or limbs masked off via +0x68 / +0x2B8! */
    const bool obj_hidden_or_deleted =
        (inst.visibility_reason == TK_VIS_HIDDEN_BY_OBJECT) ||
        (inst.visibility_reason == TK_VIS_DELETED_OBJECT) ||
        (inst.visibility_reason == TK_VIS_SKIPPED_OBJECT);
    const bool limb_intentionally_hidden =
        (((inst.hidden_parts >> limb_index) & 1ull) != 0ull) ||
        (inst.limb_visibility[limb_index] == TK_VIS_HIDDEN_BY_LIMB_MASK) ||
        (inst.limb_visibility[limb_index] == TK_VIS_ARENA_SKIP_TABLE);

    if (obj_hidden_or_deleted || limb_intentionally_hidden) {
        /* Still validate vertex pointers below? No, intentionally hidden limbs are
         * skipped by mesh master before emitter entry; return clean 0 faces added. */
        ++ring->stats.tri_batches_ingested;
        return true;
    }

    /* Check face pool capacity cleanly BEFORE appending (reject-as-a-unit). */
    const uint32_t ucount = static_cast<uint32_t>(face_count);
    if (slot->faces.size() + ucount > ring->limits.max_faces) {
        ++ring->stats.tri_batches_rejected;
        ring->poison_build(*slot, TK_CAP_REFUSE_POOL_FACES);
        return false;
    }

    /* Compute stable mesh_key strictly from semantic identity (NEVER RAM pointer!). */
    uint64_t mesh_key = fnv1a_init();
    fnv1a_mix(mesh_key, inst.slot);
    fnv1a_mix(mesh_key, inst.spawn_generation);
    fnv1a_mix(mesh_key, inst.model_digest);

    const size_t effective_ram = std::min<size_t>(ram_size, TK_OCT98_PS1_RAM_SIZE);
    constexpr uint32_t kScratchpadBase = 0x1F800000u;
    constexpr uint32_t kScratchpadEnd  = 0x1F800400u;

    uint32_t vbase_phys = 0u;
    const bool has_vbase = (vertex_base_va != 0u) &&
                           tk_capture_validate_ram_span(vertex_base_va, 4u, 4u, ram_size, &vbase_phys);
    const bool has_main_vbase = has_vbase && (static_cast<size_t>(vbase_phys) < effective_ram);

    /* First pass: validate EVERY face's packet span & 3 vertex pointers before
     * committing any face from the batch (atomic batch rejection on corruption!). */
    for (uint32_t f = 0u; f < ucount; ++f) {
        const uint32_t rec_phys = block_phys + f * stride;
        const uint32_t pkt_phys = rec_phys + pkt_ofs;
        if ((pkt_phys & 3u) != 0u || pkt_phys + pkt_bytes > std::min<size_t>(ram_size, TK_OCT98_PS1_RAM_SIZE)) {
            ++ring->stats.tri_batches_rejected;
            ring->poison_build(*slot, TK_CAP_REFUSE_BOUNDS_ERROR);
            return false;
        }
        const uint8_t *vptr_base = ram + rec_phys + vptr_ofs;
        for (uint32_t c = 0u; c < 3u; ++c) {
            const uint32_t v_va = read_u32(vptr_base + c * 4u);
            uint32_t v_phys = 0u;
            /* Reject NULL vertex pointers and verify GTE lwc2 8-byte SVECTOR alignment & bounds. */
            if (v_va == 0u || !tk_capture_validate_ram_span(v_va, 8u, 4u, ram_size, &v_phys)) {
                ++ring->stats.tri_batches_rejected;
                ring->poison_build(*slot, ((v_va & 3u) != 0u) ? TK_CAP_REFUSE_ALIGNMENT_ERROR
                                                              : TK_CAP_REFUSE_BOUNDS_ERROR);
                return false;
            }
        }
    }

    /* Second pass: decode verified local vertices, UVs, colours, material & packet_ref. */
    uint32_t added = 0u;
    for (uint32_t f = 0u; f < ucount; ++f) {
        const uint32_t rec_phys = block_phys + f * stride;
        const uint32_t pkt_phys = rec_phys + pkt_ofs;
        const uint8_t *pkt = ram + pkt_phys;
        const uint8_t *vptr_base = ram + rec_phys + vptr_ofs;

        TkCaptureFace face{};
        face.mesh_key = mesh_key;
        face.limb = limb_index;
        face.batch = batch_index;
        face.source_face = f;
        face.instance_index = instance_index;
        face.prim_type = prim_type;
        face.packet_ref_this_frame = pkt_phys & 0x00FFFFFFu;
        face.ot_order = TK_CAP_OT_UNSUBMITTED;
        face.ot_bucket = TK_CAP_OT_UNSUBMITTED;
        face.was_submitted = false;
        face.pass_masks = inst.limb_pass_masks[limb_index];

        for (uint32_t c = 0u; c < 3u; ++c) {
            const uint32_t v_va = read_u32(vptr_base + c * 4u);
            uint32_t v_phys = 0u;
            (void)tk_capture_validate_ram_span(v_va, 8u, 4u, ram_size, &v_phys);
            const uint8_t *sv = nullptr;
            uint32_t rel_v = v_phys;
            if (static_cast<size_t>(v_phys) < effective_ram) {
                sv = ram + v_phys;
                rel_v = (has_main_vbase && v_phys >= vbase_phys)
                    ? (v_phys - vbase_phys)
                    : v_phys;
            } else if (v_phys >= kScratchpadBase && v_phys < kScratchpadEnd) {
                /* render_mesh_master copies vertices 0..127 from vertex_base_va
                 * into scratchpad 0x1F800000..0x1F8003FF. Resolve safely against
                 * main-RAM vertex_base_va without indexing past ram_size. */
                const uint32_t scratch_ofs = v_phys - kScratchpadBase;
                rel_v = scratch_ofs;
                if (has_main_vbase &&
                    static_cast<size_t>(vbase_phys) + static_cast<size_t>(scratch_ofs) + 8u <= effective_ram) {
                    sv = ram + vbase_phys + scratch_ofs;
                } else if (static_cast<size_t>(v_phys) + 8u <= ram_size) {
                    sv = ram + v_phys;
                }
            }
            if (sv) {
                face.local_positions[c][0] = static_cast<double>(read_i16(sv + 0u));
                face.local_positions[c][1] = static_cast<double>(read_i16(sv + 2u));
                face.local_positions[c][2] = static_cast<double>(read_i16(sv + 4u));
            } else {
                face.local_positions[c][0] = 0.0;
                face.local_positions[c][1] = 0.0;
                face.local_positions[c][2] = 0.0;
            }

            /* Shared semantic vertex key: vertices at the exact same SVECTOR
             * offset within the same (mesh_key, limb) share one vertex_key! */
            uint64_t vk = fnv1a_init();
            fnv1a_mix(vk, mesh_key);
            fnv1a_mix(vk, limb_index);
            fnv1a_mix(vk, rel_v);
            face.vertex_keys[c] = vk;
        }
        face.stable_face_key = compute_stable_face_key(
            face.mesh_key, face.limb, face.batch, face.source_face, face.vertex_keys);

        /* Decode GP0 packet header (rgb/opcode/uv/clut/tpage) from the active buffer slot. */
        const uint32_t w1 = read_u32(pkt + 4u);
        const uint8_t op = static_cast<uint8_t>((w1 >> 24) & 0xFFu);
        face.gp0_opcode = op;
        const bool semi = (op & 0x02u) != 0u;
        const bool raw_tex = (op & 0x01u) != 0u;

        TkCaptureMaterial mat{};
        mat.image_version = image_version;
        mat.palette_version = palette_version;
        mat.window = tex_window & 0x000FFFFFu;
        mat.mask = mask_bits & 0x03u;
        mat.texture_role = texture_role;
        mat.surface_profile = surface_profile;
        mat.replacement_generation = replacement_generation;
        mat.draw_flags = TK_MAT_FLAG_NONE;
        if ((draw_e1 & (1u << 9)) != 0u) mat.draw_flags |= TK_MAT_FLAG_DITHER;
        if ((mask_bits & 1u) != 0u) mat.draw_flags |= TK_MAT_FLAG_MASK_SET;
        if ((mask_bits & 2u) != 0u) mat.draw_flags |= TK_MAT_FLAG_MASK_CHECK;

        if (prim_type == TK_CAP_PRIM_G3) {
            face.colours[0] = (w1 & 0x00FFFFFFu) | 0xFF000000u;
            face.colours[1] = (read_u32(pkt + 12u) & 0x00FFFFFFu) | 0xFF000000u;
            face.colours[2] = (read_u32(pkt + 20u) & 0x00FFFFFFu) | 0xFF000000u;
            mat.tpage = sanitize_tpage(static_cast<uint16_t>(draw_e1 & 0x1FFu));
            mat.draw_flags |= TK_MAT_FLAG_GOURAUD;
            mat.blend = semi ? static_cast<int16_t>((draw_e1 >> 5) & 3u) : static_cast<int16_t>(-1);
        } else if (prim_type == TK_CAP_PRIM_FT3) {
            const uint32_t flat_rgb = (w1 & 0x00FFFFFFu) | 0xFF000000u;
            face.colours[0] = face.colours[1] = face.colours[2] = flat_rgb;
            const uint32_t uv0_clut = read_u32(pkt + 12u);
            const uint32_t uv1_tp = read_u32(pkt + 20u);
            const uint32_t uv2_pad = read_u32(pkt + 28u);
            face.uv_texels[0][0] = static_cast<float>(uv0_clut & 0xFFu);
            face.uv_texels[0][1] = static_cast<float>((uv0_clut >> 8) & 0xFFu);
            face.uv_texels[1][0] = static_cast<float>(uv1_tp & 0xFFu);
            face.uv_texels[1][1] = static_cast<float>((uv1_tp >> 8) & 0xFFu);
            face.uv_texels[2][0] = static_cast<float>(uv2_pad & 0xFFu);
            face.uv_texels[2][1] = static_cast<float>((uv2_pad >> 8) & 0xFFu);
            const uint16_t clut = static_cast<uint16_t>(uv0_clut >> 16);
            const uint16_t tp = static_cast<uint16_t>(uv1_tp >> 16);
            mat.clut_x = static_cast<uint16_t>((clut & 0x3Fu) * 16u);
            mat.clut_y = static_cast<uint16_t>((clut >> 6) & 0x1FFu);
            mat.tpage = sanitize_tpage(tp);
            mat.draw_flags |= TK_MAT_FLAG_TEXTURED;
            if (raw_tex) mat.draw_flags |= TK_MAT_FLAG_RAW_TEXTURE;
            mat.blend = semi ? static_cast<int16_t>((tp >> 5) & 3u) : static_cast<int16_t>(-1);
        } else { /* TK_CAP_PRIM_GT3 */
            face.colours[0] = (w1 & 0x00FFFFFFu) | 0xFF000000u;
            face.colours[1] = (read_u32(pkt + 16u) & 0x00FFFFFFu) | 0xFF000000u;
            face.colours[2] = (read_u32(pkt + 28u) & 0x00FFFFFFu) | 0xFF000000u;
            const uint32_t uv0_clut = read_u32(pkt + 12u);
            const uint32_t uv1_tp = read_u32(pkt + 24u);
            const uint32_t uv2_pad = read_u32(pkt + 36u);
            face.uv_texels[0][0] = static_cast<float>(uv0_clut & 0xFFu);
            face.uv_texels[0][1] = static_cast<float>((uv0_clut >> 8) & 0xFFu);
            face.uv_texels[1][0] = static_cast<float>(uv1_tp & 0xFFu);
            face.uv_texels[1][1] = static_cast<float>((uv1_tp >> 8) & 0xFFu);
            face.uv_texels[2][0] = static_cast<float>(uv2_pad & 0xFFu);
            face.uv_texels[2][1] = static_cast<float>((uv2_pad >> 8) & 0xFFu);
            const uint16_t clut = static_cast<uint16_t>(uv0_clut >> 16);
            const uint16_t tp = static_cast<uint16_t>(uv1_tp >> 16);
            mat.clut_x = static_cast<uint16_t>((clut & 0x3Fu) * 16u);
            mat.clut_y = static_cast<uint16_t>((clut >> 6) & 0x1FFu);
            mat.tpage = sanitize_tpage(tp);
            mat.draw_flags |= TK_MAT_FLAG_TEXTURED | TK_MAT_FLAG_GOURAUD;
            if (raw_tex) mat.draw_flags |= TK_MAT_FLAG_RAW_TEXTURE;
            mat.blend = semi ? static_cast<int16_t>((tp >> 5) & 3u) : static_cast<int16_t>(-1);
        }

        if (semi) mat.draw_flags |= TK_MAT_FLAG_SEMI_TRANSPARENT;

        if ((mat.draw_flags & TK_MAT_FLAG_TEXTURED) != 0u) {
            uint16_t umin = 255u, vmin = 255u, umax = 0u, vmax = 0u;
            for (int c = 0; c < 3; ++c) {
                const uint16_t u = static_cast<uint16_t>(std::clamp(face.uv_texels[c][0], 0.0f, 255.0f));
                const uint16_t v = static_cast<uint16_t>(std::clamp(face.uv_texels[c][1], 0.0f, 255.0f));
                if (u < umin) umin = u;
                if (v < vmin) vmin = v;
                if (u > umax) umax = u;
                if (v > vmax) vmax = v;
            }
            mat.uv_domain[0] = umin;
            mat.uv_domain[1] = vmin;
            mat.uv_domain[2] = umax;
            mat.uv_domain[3] = vmax;
        }

        if (texture_role == TK_TEX_ROLE_WORLD_CUTOUT || texture_role == TK_TEX_ROLE_ARENA_GRATE) {
            face.pass_masks |= TK_PASS_CUTOUT_ALPHA;
        }
        if (texture_role == TK_TEX_ROLE_SHADOW_BLOB) {
            /* Blob shadow decals must never participate as RT shadow/GI/reflection casters. */
            face.pass_masks &= ~(TK_PASS_SHADOW_CASTER | TK_PASS_REFLECTION |
                                 TK_PASS_GI_BOUNCE | TK_PASS_BLOOD_COLLISION);
        }

        bool mat_ok = false;
        const uint32_t mat_idx = ring->get_or_add_material(*slot, mat, &mat_ok);
        if (!mat_ok) {
            ++ring->stats.tri_batches_rejected;
            return false;
        }
        face.material_index = mat_idx;
        face.material_key = slot->materials[mat_idx].material_key;

        const uint32_t face_idx = static_cast<uint32_t>(slot->faces.size());
        slot->faces.push_back(face);
        slot->packet_to_face[face.packet_ref_this_frame] = face_idx;
        ++added;
    }

    if (slot->faces.size() > ring->stats.peak_faces) {
        ring->stats.peak_faces = static_cast<uint32_t>(slot->faces.size());
    }
    ++ring->stats.tri_batches_ingested;
    if (out_faces_added) *out_faces_added = added;
    return true;
}

bool tk_capture_walk_ot_and_correlate(TkSceneCaptureRing *ring,
                                      const uint8_t *ram,
                                      size_t ram_size,
                                      uint32_t ot_head_va,
                                      const TkCaptureOtLimits *limits_in,
                                      TkCaptureOtStats *out_stats) {
    TkCaptureOtStats st{};
    if (out_stats) std::memset(out_stats, 0, sizeof(*out_stats));
    if (!ring || !ram || ram_size == 0u) {
        st.status = TK_OT_WALK_INVALID_ARGS;
        if (out_stats) *out_stats = st;
        return false;
    }
    CaptureSlot *slot = ring->active_build_slot();
    if (!slot || slot->meta.refused) {
        st.status = TK_OT_WALK_INVALID_ARGS;
        if (out_stats) *out_stats = st;
        return false;
    }

    TkCaptureOtLimits lim{};
    if (limits_in) {
        lim = *limits_in;
    } else {
        tk_capture_ot_limits_default(&lim);
    }

    const size_t eff_ram = std::min<size_t>(ram_size, TK_OCT98_PS1_RAM_SIZE);
    /* O(1) exact visited-word bitmap across 2 MiB PS1 RAM (524,288 words = 64 KiB). */
    std::vector<uint8_t> visited((eff_ram / 4u + 7u) / 8u, 0u);

    uint32_t cur_tpage = 0u;
    uint32_t cur_tex_window = 0u;
    int16_t cur_clip[4] = {
        static_cast<int16_t>(slot->meta.draw_clip.x),
        static_cast<int16_t>(slot->meta.draw_clip.y),
        static_cast<int16_t>(slot->meta.draw_clip.x + std::max(0, slot->meta.draw_clip.w - 1)),
        static_cast<int16_t>(slot->meta.draw_clip.y + std::max(0, slot->meta.draw_clip.h - 1))
    };
    int16_t cur_ofs[2] = {
        static_cast<int16_t>(slot->meta.lens.draw_ofs_x),
        static_cast<int16_t>(slot->meta.lens.draw_ofs_y)
    };
    uint8_t cur_mask = 0u;

    uint32_t addr = ot_head_va;
    while ((addr & 0x00FFFFFFu) != TK_CAP_OT_TERMINATOR) {
        if (st.nodes_visited >= lim.max_nodes) {
            st.status = TK_OT_WALK_NODE_LIMIT;
            st.fault_addr = addr;
            ring->poison_build(*slot, TK_CAP_REFUSE_OT_CYCLE);
            if (out_stats) *out_stats = st;
            return false;
        }
        if ((addr & 3u) != 0u) {
            st.status = TK_OT_WALK_MISALIGNED;
            st.fault_addr = addr;
            ring->poison_build(*slot, TK_CAP_REFUSE_ALIGNMENT_ERROR);
            if (out_stats) *out_stats = st;
            return false;
        }
        uint32_t phys = 0u;
        if (!tk_capture_validate_ram_span(addr, 4u, 4u, eff_ram, &phys) ||
            static_cast<size_t>(phys) >= eff_ram) {
            st.status = TK_OT_WALK_OUT_OF_BOUNDS;
            st.fault_addr = addr;
            ring->poison_build(*slot, TK_CAP_REFUSE_OT_BOUNDS);
            if (out_stats) *out_stats = st;
            return false;
        }

        const uint32_t word_idx = phys >> 2;
        const uint8_t bit_mask = static_cast<uint8_t>(1u << (word_idx & 7u));
        if ((visited[word_idx >> 3] & bit_mask) != 0u) {
            st.status = TK_OT_WALK_CYCLE;
            st.fault_addr = phys;
            ring->poison_build(*slot, TK_CAP_REFUSE_OT_CYCLE);
            if (out_stats) *out_stats = st;
            return false;
        }
        visited[word_idx >> 3] |= bit_mask;

        const uint32_t node_index = st.nodes_visited++;
        const uint32_t tag = read_u32(ram + phys);
        const uint32_t next_addr = tag & 0x00FFFFFFu;
        const uint32_t payload_words = (tag >> 24) & 0xFFu;

        if (payload_words > 0u) {
            if (st.packets_visited >= lim.max_packets) {
                st.status = TK_OT_WALK_PACKET_LIMIT;
                st.fault_addr = phys;
                ring->poison_build(*slot, TK_CAP_REFUSE_POOL_DRAWS);
                if (out_stats) *out_stats = st;
                return false;
            }
            const size_t payload_bytes = static_cast<size_t>(payload_words) * 4u;
            if (static_cast<size_t>(phys) + 4u + payload_bytes > eff_ram) {
                st.status = TK_OT_WALK_PAYLOAD_OOB;
                st.fault_addr = phys;
                ring->poison_build(*slot, TK_CAP_REFUSE_OT_BOUNDS);
                if (out_stats) *out_stats = st;
                return false;
            }
            ++st.packets_visited;

            uint32_t wpos = 0u;
            while (wpos < payload_words) {
                if (st.commands_decoded >= lim.max_commands) {
                    st.status = TK_OT_WALK_COMMAND_LIMIT;
                    st.fault_addr = phys + 4u + wpos * 4u;
                    ring->poison_build(*slot, TK_CAP_REFUSE_POOL_DRAWS);
                    if (out_stats) *out_stats = st;
                    return false;
                }
                const uint32_t cmd_phys = phys + 4u + wpos * 4u;
                const uint32_t cmd0 = read_u32(ram + cmd_phys);
                const uint8_t op = static_cast<uint8_t>((cmd0 >> 24) & 0xFFu);

                /* Track GP0 draw environment commands inline. */
                if (op == 0xE1u) {
                    cur_tpage = cmd0 & 0x00003FFFu;
                    ++wpos;
                    ++st.commands_decoded;
                    continue;
                }
                if (op == 0xE2u) {
                    cur_tex_window = cmd0 & 0x000FFFFFu;
                    ++wpos;
                    ++st.commands_decoded;
                    continue;
                }
                if (op == 0xE3u) {
                    cur_clip[0] = static_cast<int16_t>(cmd0 & 0x3FFu);
                    cur_clip[1] = static_cast<int16_t>((cmd0 >> 10) & 0x1FFu);
                    ++wpos;
                    ++st.commands_decoded;
                    continue;
                }
                if (op == 0xE4u) {
                    cur_clip[2] = static_cast<int16_t>(cmd0 & 0x3FFu);
                    cur_clip[3] = static_cast<int16_t>((cmd0 >> 10) & 0x1FFu);
                    ++wpos;
                    ++st.commands_decoded;
                    continue;
                }
                if (op == 0xE5u) {
                    cur_ofs[0] = sign_extend_11(cmd0 & 0x7FFu);
                    cur_ofs[1] = sign_extend_11((cmd0 >> 11) & 0x7FFu);
                    ++wpos;
                    ++st.commands_decoded;
                    continue;
                }
                if (op == 0xE6u) {
                    cur_mask = static_cast<uint8_t>(cmd0 & 0x03u);
                    ++wpos;
                    ++st.commands_decoded;
                    continue;
                }
                if (op == 0x00u || op == 0x01u) {
                    ++wpos;
                    ++st.commands_decoded;
                    continue;
                }

                int cmd_words = gp0_command_word_count(op);
                if (cmd_words < 0) {
                    /* Terminated polyline: scan until 0x55555555 or payload end. */
                    uint32_t k = 1u;
                    while (wpos + k < payload_words) {
                        const uint32_t w = read_u32(ram + phys + 4u + (wpos + k) * 4u);
                        ++k;
                        if ((w & 0xF000F000u) == 0x50005000u) break;
                    }
                    cmd_words = static_cast<int>(k);
                } else if (cmd_words == 0 || wpos + static_cast<uint32_t>(cmd_words) > payload_words) {
                    cmd_words = static_cast<int>(payload_words - wpos);
                }

                if (slot->ordered_draws.size() >= ring->limits.max_ordered_draws) {
                    st.status = TK_OT_WALK_POOL_OVERFLOW;
                    st.fault_addr = cmd_phys;
                    ring->poison_build(*slot, TK_CAP_REFUSE_POOL_DRAWS);
                    if (out_stats) *out_stats = st;
                    return false;
                }

                TkOrderedDraw draw{};
                draw.ot_order = static_cast<uint32_t>(slot->ordered_draws.size());
                draw.ot_node_index = node_index;
                draw.packet_ref = phys & 0x00FFFFFFu;
                draw.cmd_offset = 4u + wpos * 4u;
                draw.face_index = UINT32_MAX;
                draw.material_index = UINT32_MAX;
                draw.gp0_opcode = op;
                draw.word_count = static_cast<uint8_t>(cmd_words);
                draw.is_semi_transparent = ((op & 0x02u) != 0u) ? 1u : 0u;
                const bool is_tex_poly = (op >= 0x20u && op <= 0x3Fu) && ((op & 0x04u) != 0u);
                if (is_tex_poly) {
                    const int stride = 1 + 1 + (((op & 0x10u) != 0u) ? 1 : 0);
                    const int tpage_idx = 2 + stride;
                    if (cmd_words > tpage_idx) {
                        const uint32_t tp_word = read_u32(ram + cmd_phys + static_cast<uint32_t>(tpage_idx) * 4u);
                        cur_tpage = (cur_tpage & ~0x1FFu) | ((tp_word >> 16) & 0x1FFu);
                    }
                }
                draw.tpage = sanitize_tpage(static_cast<uint16_t>(cur_tpage & 0x1FFu));
                draw.tex_window = cur_tex_window;
                std::memcpy(draw.clip, cur_clip, sizeof(cur_clip));
                std::memcpy(draw.draw_ofs, cur_ofs, sizeof(cur_ofs));
                draw.mask_bits = cur_mask;

                /* Attempt exact packet_ref correlation against pre-cull 3D faces! */
                auto fit = (wpos == 0u) ? slot->packet_to_face.find(draw.packet_ref)
                                        : slot->packet_to_face.end();
                if (fit != slot->packet_to_face.end()) {
                    const uint32_t fidx = fit->second;
                    auto &face = slot->faces[fidx];
                    face.was_submitted = true;
                    face.ot_order = draw.ot_order;
                    face.ot_bucket = node_index;

                    /* Extract quantized PS1 screen XY from the submitted packet. */
                    const uint8_t *p = ram + cmd_phys;
                    if (face.prim_type == TK_CAP_PRIM_G3 && cmd_words >= 6) {
                        const uint32_t xy0 = read_u32(p + 4u);
                        const uint32_t xy1 = read_u32(p + 12u);
                        const uint32_t xy2 = read_u32(p + 20u);
                        face.screen_xy[0][0] = static_cast<int16_t>(xy0 & 0xFFFFu);
                        face.screen_xy[0][1] = static_cast<int16_t>(xy0 >> 16);
                        face.screen_xy[1][0] = static_cast<int16_t>(xy1 & 0xFFFFu);
                        face.screen_xy[1][1] = static_cast<int16_t>(xy1 >> 16);
                        face.screen_xy[2][0] = static_cast<int16_t>(xy2 & 0xFFFFu);
                        face.screen_xy[2][1] = static_cast<int16_t>(xy2 >> 16);
                    } else if (face.prim_type == TK_CAP_PRIM_FT3 && cmd_words >= 7) {
                        const uint32_t xy0 = read_u32(p + 4u);
                        const uint32_t xy1 = read_u32(p + 12u);
                        const uint32_t xy2 = read_u32(p + 20u);
                        face.screen_xy[0][0] = static_cast<int16_t>(xy0 & 0xFFFFu);
                        face.screen_xy[0][1] = static_cast<int16_t>(xy0 >> 16);
                        face.screen_xy[1][0] = static_cast<int16_t>(xy1 & 0xFFFFu);
                        face.screen_xy[1][1] = static_cast<int16_t>(xy1 >> 16);
                        face.screen_xy[2][0] = static_cast<int16_t>(xy2 & 0xFFFFu);
                        face.screen_xy[2][1] = static_cast<int16_t>(xy2 >> 16);
                    } else if (face.prim_type == TK_CAP_PRIM_GT3 && cmd_words >= 9) {
                        const uint32_t xy0 = read_u32(p + 4u);
                        const uint32_t xy1 = read_u32(p + 16u);
                        const uint32_t xy2 = read_u32(p + 28u);
                        face.screen_xy[0][0] = static_cast<int16_t>(xy0 & 0xFFFFu);
                        face.screen_xy[0][1] = static_cast<int16_t>(xy0 >> 16);
                        face.screen_xy[1][0] = static_cast<int16_t>(xy1 & 0xFFFFu);
                        face.screen_xy[1][1] = static_cast<int16_t>(xy1 >> 16);
                        face.screen_xy[2][0] = static_cast<int16_t>(xy2 & 0xFFFFu);
                        face.screen_xy[2][1] = static_cast<int16_t>(xy2 >> 16);
                    }

                    draw.draw_class = TK_DRAW_CLASS_WORLD_FACE;
                    draw.face_index = fidx;
                    draw.material_index = face.material_index;
                    draw.vertex_count = 3u;
                    for (int c = 0; c < 3; ++c) {
                        draw.screen_xy[c][0] = face.screen_xy[c][0];
                        draw.screen_xy[c][1] = face.screen_xy[c][1];
                        draw.uv[c][0] = face.uv_texels[c][0];
                        draw.uv[c][1] = face.uv_texels[c][1];
                        draw.rgba[c] = face.colours[c];
                    }
                    ++st.faces_correlated;
                } else {
                    /* Independent non-mesh classification (HUD, fade, blood, shadow,
                     * billboard, effect, background, feedback, or legacy unmapped). */
                    const uint32_t rgb = cmd0 & 0x00FFFFFFu;
                    const uint8_t r = static_cast<uint8_t>(rgb & 0xFFu);
                    const uint8_t g = static_cast<uint8_t>((rgb >> 8) & 0xFFu);
                    const uint8_t b = static_cast<uint8_t>((rgb >> 16) & 0xFFu);
                    draw.rgba[0] = rgb | 0xFF000000u;

                    if (op == 0x02u) {
                        draw.draw_class = TK_DRAW_CLASS_BACKGROUND;
                        draw.vertex_count = 4u;
                    } else if (op >= 0x80u && op <= 0x9Fu) {
                        draw.draw_class = TK_DRAW_CLASS_FEEDBACK;
                        draw.vertex_count = 4u;
                    } else if (op >= 0x60u && op <= 0x7Fu) {
                        /* Sprites / rectangles: HUD, fade cover, or stock blood particle. */
                        draw.vertex_count = 4u;
                        const uint32_t xy = (cmd_words >= 2) ? read_u32(ram + cmd_phys + 4u) : 0u;
                        const int16_t rx = static_cast<int16_t>(xy & 0xFFFFu);
                        const int16_t ry = static_cast<int16_t>(xy >> 16);
                        int16_t rw = 1, rh = 1;
                        const uint8_t sc = static_cast<uint8_t>((op >> 3) & 3u);
                        const bool tex = (op & 0x04u) != 0u;
                        if (sc == 0u) {
                            const int wh_idx = tex ? 3 : 2;
                            if (cmd_words > wh_idx) {
                                const uint32_t wh = read_u32(ram + cmd_phys + wh_idx * 4u);
                                rw = static_cast<int16_t>(wh & 0xFFFFu);
                                rh = static_cast<int16_t>(wh >> 16);
                            }
                        } else if (sc == 1u) {
                            rw = rh = 1;
                        } else if (sc == 2u) {
                            rw = rh = 8;
                        } else {
                            rw = rh = 16;
                        }
                        draw.screen_xy[0][0] = rx;      draw.screen_xy[0][1] = ry;
                        draw.screen_xy[1][0] = static_cast<int16_t>(rx + rw); draw.screen_xy[1][1] = ry;
                        draw.screen_xy[2][0] = rx;      draw.screen_xy[2][1] = static_cast<int16_t>(ry + rh);
                        draw.screen_xy[3][0] = static_cast<int16_t>(rx + rw); draw.screen_xy[3][1] = static_cast<int16_t>(ry + rh);

                        const int32_t vis_w = slot->meta.visible_rect.w > 0 ? slot->meta.visible_rect.w : 512;
                        const int32_t vis_h = slot->meta.visible_rect.h > 0 ? slot->meta.visible_rect.h : 240;
                        if (!tex && draw.is_semi_transparent && rw >= vis_w - 8 && rh >= vis_h - 8) {
                            draw.draw_class = TK_DRAW_CLASS_FADE;
                        } else if (!tex && r >= 96u && g <= 32u && b <= 32u && rw <= 16 && rh <= 16) {
                            draw.draw_class = TK_DRAW_CLASS_STOCK_BLOOD;
                        } else {
                            draw.draw_class = TK_DRAW_CLASS_HUD;
                        }
                    } else if (op >= 0x20u && op <= 0x3Fu) {
                        const bool quad = (op & 0x08u) != 0u;
                        const bool semi = (op & 0x02u) != 0u;
                        const bool tex = (op & 0x04u) != 0u;
                        const bool gouraud = (op & 0x10u) != 0u;
                        draw.vertex_count = quad ? 4u : 3u;
                        const uint8_t *p = ram + cmd_phys;
                        const int stride = 1 + (tex ? 1 : 0) + (gouraud ? 1 : 0);
                        for (uint8_t c = 0u; c < draw.vertex_count; ++c) {
                            const int xy_idx = 1 + static_cast<int>(c) * stride;
                            if (gouraud && c > 0u && xy_idx - 1 < cmd_words) {
                                draw.rgba[c] = (read_u32(p + static_cast<uint32_t>(xy_idx - 1) * 4u) & 0x00FFFFFFu) | 0xFF000000u;
                            } else {
                                draw.rgba[c] = draw.rgba[0];
                            }
                            if (xy_idx < cmd_words) {
                                const uint32_t xy = read_u32(p + static_cast<uint32_t>(xy_idx) * 4u);
                                draw.screen_xy[c][0] = sign_extend_11(xy & 0x7FFu);
                                draw.screen_xy[c][1] = sign_extend_11((xy >> 16) & 0x7FFu);
                            }
                            if (tex && xy_idx + 1 < cmd_words) {
                                const uint32_t uv_word = read_u32(p + static_cast<uint32_t>(xy_idx + 1) * 4u);
                                draw.uv[c][0] = static_cast<float>(uv_word & 0xFFu);
                                draw.uv[c][1] = static_cast<float>((uv_word >> 8) & 0xFFu);
                                if (c == 0u) {
                                    const uint16_t clut = static_cast<uint16_t>((uv_word >> 16) & 0xFFFFu);
                                    draw.clut_x = static_cast<uint16_t>((clut & 0x3Fu) * 16u);
                                    draw.clut_y = static_cast<uint16_t>((clut >> 6) & 0x1FFu);
                                }
                            }
                        }
                        const bool fighter_blob = op == 0x2eu && cmd_words == 9 &&
                            psx_title_is_fighter_blob(cmd0, read_u32(p + 8), read_u32(p + 16),
                                                      read_u32(p + 24), read_u32(p + 32));
                        if (fighter_blob || (semi && r <= 48u && g <= 48u && b <= 48u)) {
                            draw.draw_class = TK_DRAW_CLASS_STOCK_SHADOW;
                            ++st.stock_shadow_draws;
                        } else if (semi && r >= 100u && g <= 40u && b <= 40u) {
                            draw.draw_class = TK_DRAW_CLASS_STOCK_BLOOD;
                        } else if (quad && (op & 0x04u) != 0u) {
                            draw.draw_class = TK_DRAW_CLASS_BILLBOARD;
                        } else {
                            draw.draw_class = TK_DRAW_CLASS_NON_MESH_EFFECT;
                        }
                    } else {
                        draw.draw_class = TK_DRAW_CLASS_LEGACY_UNMAPPED;
                    }

                    ++st.non_mesh_draws;
                    if (draw.draw_class == TK_DRAW_CLASS_HUD ||
                        draw.draw_class == TK_DRAW_CLASS_FADE ||
                        draw.draw_class == TK_DRAW_CLASS_BACKGROUND ||
                        draw.draw_class == TK_DRAW_CLASS_FEEDBACK) {
                        if (slot->meta.discrete_2d_count >= ring->limits.max_2d) {
                            st.status = TK_OT_WALK_POOL_OVERFLOW;
                            st.fault_addr = cmd_phys;
                            ring->poison_build(*slot, TK_CAP_REFUSE_POOL_2D);
                            if (out_stats) *out_stats = st;
                            return false;
                        }
                        ++slot->meta.discrete_2d_count;
                        ++st.discrete_2d_draws;
                    }
                }

                slot->ordered_draws.push_back(draw);
                wpos += static_cast<uint32_t>(cmd_words);
                ++st.commands_decoded;
            }
        }

        addr = next_addr;
    }

    /* Finalize dual-view pass masks:
     *   - Submitted faces: keep TK_PASS_PRIMARY_VISIBILITY + world caster bits.
     *   - Pre-cull faces on active visible limbs with was_submitted==false:
     *     classified as camera-culled off-camera casters (TK_PASS_OFF_CAMERA_CASTER:
     *     wide + shadow + reflection + GI + blood collision, primary cleared).
     *   - Intentionally hidden limbs / deleted objects ALWAYS stay TK_PASS_NONE! */
    for (auto &inst : slot->instances) {
        inst.submitted_parts = 0u;
        inst.camera_culled_parts = 0u;
    }

    uint32_t submitted_faces = 0u;
    uint32_t culled_caster_faces = 0u;
    for (auto &face : slot->faces) {
        if (face.instance_index >= slot->instances.size() ||
            face.limb >= TK_CAP_MAX_LIMBS_PER_INSTANCE) {
            continue;
        }
        auto &inst = slot->instances[face.instance_index];
        const bool limb_hidden =
            (inst.visibility_reason == TK_VIS_HIDDEN_BY_OBJECT) ||
            (inst.visibility_reason == TK_VIS_DELETED_OBJECT) ||
            (inst.visibility_reason == TK_VIS_SKIPPED_OBJECT) ||
            (((inst.hidden_parts >> face.limb) & 1ull) != 0ull) ||
            (inst.limb_visibility[face.limb] == TK_VIS_HIDDEN_BY_LIMB_MASK) ||
            (inst.limb_visibility[face.limb] == TK_VIS_ARENA_SKIP_TABLE);

        if (limb_hidden) {
            face.pass_masks = TK_PASS_NONE;
            continue;
        }
        if (face.was_submitted) {
            face.pass_masks |= TK_PASS_ALL_WORLD;
            inst.submitted_parts |= (1ull << face.limb);
            ++submitted_faces;
        } else {
            face.pass_masks = (face.pass_masks & ~TK_PASS_PRIMARY_VISIBILITY) |
                              TK_PASS_OFF_CAMERA_CASTER;
            ++culled_caster_faces;
        }
    }

    for (auto &inst : slot->instances) {
        if (inst.visibility_reason != TK_VIS_ACTIVE_VISIBLE) {
            inst.pass_masks = TK_PASS_NONE;
            continue;
        }
        uint32_t agg_mask = TK_PASS_NONE;
        for (uint32_t l = 0u; l < inst.limb_count && l < TK_CAP_MAX_LIMBS_PER_INSTANCE; ++l) {
            if (((inst.hidden_parts >> l) & 1ull) != 0ull ||
                inst.limb_visibility[l] == TK_VIS_HIDDEN_BY_LIMB_MASK ||
                inst.limb_visibility[l] == TK_VIS_ARENA_SKIP_TABLE) {
                inst.limb_pass_masks[l] = TK_PASS_NONE;
                continue;
            }
            if (((inst.submitted_parts >> l) & 1ull) != 0ull) {
                inst.limb_visibility[l] = TK_VIS_ACTIVE_VISIBLE;
                inst.limb_pass_masks[l] = TK_PASS_ALL_WORLD;
            } else if (((inst.visible_parts >> l) & 1ull) != 0ull) {
                /* Active visible limb with zero OT-submitted faces => camera-culled
                 * off-camera caster! Keeps shadow, reflection, GI & wide visibility! */
                inst.camera_culled_parts |= (1ull << l);
                inst.limb_visibility[l] = TK_VIS_CAMERA_CULLED_OFFSCREEN;
                inst.limb_pass_masks[l] = TK_PASS_OFF_CAMERA_CASTER;
            }
            agg_mask |= inst.limb_pass_masks[l];
        }
        if (inst.limb_count > 0u) {
            inst.pass_masks = agg_mask;
            if (inst.submitted_parts == 0u && inst.camera_culled_parts != 0u) {
                inst.visibility_reason = TK_VIS_CAMERA_CULLED_OFFSCREEN;
            }
        }
    }

    slot->meta.submitted_face_count = submitted_faces;
    slot->meta.culled_caster_face_count = culled_caster_faces;

    if (slot->ordered_draws.size() > ring->stats.peak_ordered_draws) {
        ring->stats.peak_ordered_draws = static_cast<uint32_t>(slot->ordered_draws.size());
    }
    if (slot->meta.discrete_2d_count > ring->stats.peak_2d) {
        ring->stats.peak_2d = slot->meta.discrete_2d_count;
    }

    st.status = TK_OT_WALK_OK;
    if (out_stats) *out_stats = st;
    return true;
}

bool tk_capture_attach_impact_ledger(TkSceneCaptureRing *ring,
                                     const TkImpactLedger *ledger,
                                     bool current_tick_only) {
    if (!ring || !ledger) return false;
    CaptureSlot *slot = ring->active_build_slot();
    if (!slot || slot->meta.refused) return false;

    tk_impact_ledger_get_overlay(ledger, &slot->meta.overlay);

    uint32_t count = 0u;
    const TkImpactEvent *evs = tk_impact_ledger_events(ledger, &count);
    slot->events.clear();
    for (uint32_t i = 0u; i < count; ++i) {
        if (current_tick_only && evs[i].tick != slot->meta.guest_tick) continue;
        if (slot->events.size() >= ring->limits.max_events) {
            ring->poison_build(*slot, TK_CAP_REFUSE_POOL_EVENTS);
            return false;
        }
        slot->events.push_back(evs[i]);
    }
    if (slot->events.size() > ring->stats.peak_events) {
        ring->stats.peak_events = static_cast<uint32_t>(slot->events.size());
    }
    return true;
}

bool tk_capture_ring_end_frame(TkSceneCaptureRing *ring, uint64_t *out_buffer_serial) {
    if (out_buffer_serial) *out_buffer_serial = 0u;
    if (!ring) return false;

    std::lock_guard<std::mutex> lock(ring->ring_mutex);
    if (ring->building_slot < 0) return false;

    const int idx = ring->building_slot;
    ring->building_slot = -1;
    auto &slot = ring->slots[static_cast<size_t>(idx)];

    /* Clean overflow / corruption rejection-as-a-unit: never publish partial or
     * refused geometry; keep the prior valid sealed snapshot undisturbed! */
    if (slot.meta.refused) {
        slot.meta.sealed = false;
        slot.state.store(RING_SLOT_FREE, std::memory_order_release);
        ++ring->stats.frames_refused;
        return false;
    }

    slot.bind_immutable_views();
    slot.meta.sealed = true;
    slot.handle_token = ring->next_handle_token++;
    slot.state.store(RING_SLOT_PUBLISHED, std::memory_order_release);

    ring->prev_slot = ring->latest_slot;
    ring->latest_slot = idx;
    ++ring->stats.frames_sealed;

    if (out_buffer_serial) *out_buffer_serial = slot.meta.buffer_serial;
    return true;
}

bool tk_capture_ring_acquire_latest(TkSceneCaptureRing *ring,
                                    TkCaptureSlotHandle *out_handle,
                                    TkCaptureFrame *out_frame) {
    if (out_handle) *out_handle = TK_CAPTURE_INVALID_HANDLE;
    if (out_frame) std::memset(out_frame, 0, sizeof(*out_frame));
    if (!ring || !out_handle || !out_frame) return false;

    std::lock_guard<std::mutex> lock(ring->ring_mutex);
    if (ring->latest_slot < 0) return false;
    auto &slot = ring->slots[static_cast<size_t>(ring->latest_slot)];
    if (slot.state.load(std::memory_order_acquire) != RING_SLOT_PUBLISHED || !slot.meta.sealed) {
        return false;
    }
    slot.reader_pins.fetch_add(1u, std::memory_order_acq_rel);
    *out_handle = (static_cast<uint64_t>(static_cast<uint32_t>(ring->latest_slot)) << 56) |
                  (slot.handle_token & 0x00FFFFFFFFFFFFFFull);
    *out_frame = slot.meta;
    return true;
}

bool tk_capture_ring_acquire_pair(TkSceneCaptureRing *ring,
                                  TkCaptureSlotHandle *out_prev_handle,
                                  TkCaptureFrame *out_prev_frame,
                                  TkCaptureSlotHandle *out_curr_handle,
                                  TkCaptureFrame *out_curr_frame) {
    if (out_prev_handle) *out_prev_handle = TK_CAPTURE_INVALID_HANDLE;
    if (out_curr_handle) *out_curr_handle = TK_CAPTURE_INVALID_HANDLE;
    if (out_prev_frame) std::memset(out_prev_frame, 0, sizeof(*out_prev_frame));
    if (out_curr_frame) std::memset(out_curr_frame, 0, sizeof(*out_curr_frame));
    if (!ring || !out_prev_handle || !out_prev_frame || !out_curr_handle || !out_curr_frame) {
        return false;
    }

    std::lock_guard<std::mutex> lock(ring->ring_mutex);
    if (ring->prev_slot < 0 || ring->latest_slot < 0 || ring->prev_slot == ring->latest_slot) {
        return false;
    }
    auto &ps = ring->slots[static_cast<size_t>(ring->prev_slot)];
    auto &cs = ring->slots[static_cast<size_t>(ring->latest_slot)];
    if (ps.state.load(std::memory_order_acquire) != RING_SLOT_PUBLISHED || !ps.meta.sealed ||
        cs.state.load(std::memory_order_acquire) != RING_SLOT_PUBLISHED || !cs.meta.sealed) {
        return false;
    }

    ps.reader_pins.fetch_add(1u, std::memory_order_acq_rel);
    cs.reader_pins.fetch_add(1u, std::memory_order_acq_rel);
    *out_prev_handle = (static_cast<uint64_t>(static_cast<uint32_t>(ring->prev_slot)) << 56) |
                       (ps.handle_token & 0x00FFFFFFFFFFFFFFull);
    *out_curr_handle = (static_cast<uint64_t>(static_cast<uint32_t>(ring->latest_slot)) << 56) |
                       (cs.handle_token & 0x00FFFFFFFFFFFFFFull);
    *out_prev_frame = ps.meta;
    *out_curr_frame = cs.meta;
    return true;
}

void tk_capture_ring_release(TkSceneCaptureRing *ring, TkCaptureSlotHandle handle) {
    if (!ring || handle == TK_CAPTURE_INVALID_HANDLE) return;
    const uint32_t slot_idx = static_cast<uint32_t>(handle >> 56);
    if (slot_idx >= TK_CAPTURE_RING_SLOTS) return;
    const uint64_t token = handle & 0x00FFFFFFFFFFFFFFull;
    std::lock_guard<std::mutex> lock(ring->ring_mutex);
    auto &slot = ring->slots[slot_idx];
    if ((slot.handle_token & 0x00FFFFFFFFFFFFFFull) != token) return;
    uint32_t cur = slot.reader_pins.load(std::memory_order_acquire);
    while (cur > 0u) {
        if (slot.reader_pins.compare_exchange_weak(cur, cur - 1u, std::memory_order_acq_rel)) {
            break;
        }
    }
}

void tk_capture_ring_get_stats(const TkSceneCaptureRing *ring, TkCapturePoolStats *out_stats) {
    if (!out_stats) return;
    std::memset(out_stats, 0, sizeof(*out_stats));
    if (!ring) return;
    std::lock_guard<std::mutex> lock(ring->ring_mutex);
    *out_stats = ring->stats;
}

uint32_t tk_capture_pair_faces(const TkCaptureFrame *prev_frame,
                               const TkCaptureFrame *curr_frame,
                               TkCaptureFacePair *out_pairs,
                               uint32_t max_pairs,
                               TkCapturePairStats *out_stats) {
    TkCapturePairStats st{};
    if (out_stats) std::memset(out_stats, 0, sizeof(*out_stats));
    if (!prev_frame || !curr_frame || !prev_frame->sealed || !curr_frame->sealed) {
        return 0u;
    }

    /* Index previous frame faces STRICTLY by (mesh_key, limb, batch, source_face)
     * — NEVER by ot_order, packet_ref_this_frame, or face array index! */
    std::unordered_map<FaceIdentityTuple, uint32_t, FaceIdentityHash> prev_index;
    prev_index.reserve(prev_frame->face_count);
    for (uint32_t i = 0u; i < prev_frame->face_count; ++i) {
        const auto &pf = prev_frame->faces[i];
        FaceIdentityTuple key{pf.mesh_key, pf.limb, pf.batch, pf.source_face};
        prev_index.emplace(key, i);
    }

    uint32_t matched_prev_count = 0u;
    for (uint32_t ci = 0u; ci < curr_frame->face_count; ++ci) {
        const auto &cf = curr_frame->faces[ci];
        FaceIdentityTuple key{cf.mesh_key, cf.limb, cf.batch, cf.source_face};
        auto it = prev_index.find(key);
        if (it == prev_index.end()) {
            ++st.unmatched_curr;
            continue;
        }
        const uint32_t pi = it->second;
        const auto &pf = prev_frame->faces[pi];

        /* Verify vertex identity across both endpoints. */
        if (pf.vertex_keys[0] != cf.vertex_keys[0] ||
            pf.vertex_keys[1] != cf.vertex_keys[1] ||
            pf.vertex_keys[2] != cf.vertex_keys[2]) {
            ++st.rejected_vertex_mismatch;
            continue;
        }

        /* Verify instance lifetime, topology, and limb visibility at both endpoints. */
        if (pf.instance_index >= prev_frame->instance_count ||
            cf.instance_index >= curr_frame->instance_count) {
            ++st.rejected_topology_mismatch;
            continue;
        }
        const auto &pinst = prev_frame->instances[pf.instance_index];
        const auto &cinst = curr_frame->instances[cf.instance_index];
        if (pinst.spawn_generation != cinst.spawn_generation) {
            ++st.rejected_spawn_mismatch;
            continue;
        }
        if (pinst.topology_version != cinst.topology_version) {
            ++st.rejected_topology_mismatch;
            continue;
        }
        if (pf.pass_masks == TK_PASS_NONE || cf.pass_masks == TK_PASS_NONE) {
            ++st.rejected_hidden;
            continue;
        }

        if (out_pairs && st.paired_count < max_pairs) {
            TkCaptureFacePair &pair = out_pairs[st.paired_count];
            pair.prev_face_index = pi;
            pair.curr_face_index = ci;
            pair.mesh_key = cf.mesh_key;
            pair.limb = cf.limb;
            pair.batch = cf.batch;
            pair.source_face = cf.source_face;
            pair.prev_submitted = pf.was_submitted;
            pair.curr_submitted = cf.was_submitted;
        }
        ++st.paired_count;
        ++matched_prev_count;
    }

    st.unmatched_prev = (prev_frame->face_count >= matched_prev_count)
        ? (prev_frame->face_count - matched_prev_count) : 0u;
    if (out_stats) *out_stats = st;
    return st.paired_count;
}

bool tk_capture_is_blob_or_static_shadow_draw(const TkOrderedDraw *draw,
                                              const TkCaptureMaterial *mat) {
    if (!draw) return false;
    if (draw->draw_class == TK_DRAW_CLASS_STOCK_SHADOW) return true;
    if (mat && mat->texture_role == TK_TEX_ROLE_SHADOW_BLOB) return true;
    return false;
}

uint32_t tk_capture_filter_ordered_draws_for_path_tracing(
    const TkOrderedDraw *in_draws,
    uint32_t in_count,
    const TkCaptureMaterial *mats,
    uint32_t mat_count,
    bool suppress_blob_static_shadows,
    TkOrderedDraw *out_draws,
    uint32_t out_cap,
    uint32_t *out_suppressed_count) {
    if (out_suppressed_count) *out_suppressed_count = 0u;
    if (!in_draws || in_count == 0u) return 0u;

    uint32_t kept = 0u;
    uint32_t suppressed = 0u;
    for (uint32_t i = 0u; i < in_count; ++i) {
        const TkOrderedDraw &d = in_draws[i];
        const TkCaptureMaterial *mat =
            (mats && d.material_index < mat_count) ? &mats[d.material_index] : nullptr;
        if (suppress_blob_static_shadows && tk_capture_is_blob_or_static_shadow_draw(&d, mat)) {
            ++suppressed;
            continue;
        }
        if (out_draws && kept < out_cap) {
            out_draws[kept] = d;
        }
        ++kept;
    }

    if (out_suppressed_count) *out_suppressed_count = suppressed;
    return (out_draws && kept > out_cap) ? out_cap : kept;
}

} /* extern "C" */
