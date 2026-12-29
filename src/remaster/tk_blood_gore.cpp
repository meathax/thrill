/*
 * tk_blood_gore.cpp — Thrill Kill Remaster (M9) Implementation
 *
 * Implements:
 *   - Deterministic committed TkBloodImpactEvent sync & deduplication ledger
 *   - Immediate guest BLOOD = OFF stop & 100% full cleanup
 *   - Fixed 1/120 s guest-timeline simulation with freeze (hit-stop/pause),
 *     high-FPS/uncapped pose interpolation, camera cut history clear, round
 *     reset recycling, and compact event checkpoint export/restore
 *   - First-hit zero-latency contact pulse + breakup + tapering mesh ribbons +
 *     rigid fragments + strict relevance-budgeted pools (16384 / 256 / 64 /
 *     4x1024^2 RGBA8 = 16 MiB) with per-fighter & finisher reservations
 *   - Swept segment collision against arena triangles, perforated grate gaps,
 *     and moving limb capsules
 *   - Sparse floor/wall stain atlas with receiver/normal/face-group clipping
 *     and exact mass-conserving thin-film flow, grout bias, thin-edge pinning,
 *     ledge drip spawning, boot/hand transfer, and gloss-before-pigment drying
 *   - Per-actor disjoint auxiliary damage UV charts + bone-local wound anchors
 *   - Finisher choreography across all 11 K*.BIN overlays + PRACTICE.BIN at
 *     0x800EEC90 with atomic sever/cut-cap/mask/BLAS transitions
 *   - Integrated wet light response (raster/RT/PT shared)
 *   - Bounded per-arena volumetric atmosphere + depth-aware bilateral upsample
 */

#include "tk_blood_gore.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

/* Verify GPU ABI struct alignments match GLSL 460 std140/std430 expectations. */
static_assert(sizeof(TkGpuBloodSimParams) == 64u, "TkGpuBloodSimParams must be 64 bytes (4x vec4/uvec4)");
static_assert(sizeof(TkGpuBloodFlowParams) == 64u, "TkGpuBloodFlowParams must be 64 bytes (4x vec4/uvec4)");
static_assert(TK_BLOOD_TOTAL_ACTOR_MAP_BYTES == 16u * 1024u * 1024u, "Actor damage atlas must be exactly 16 MiB");
static_assert(TK_BLOOD_RESERVE_DROPS_PER_FIGHTER * TK_BLOOD_MAX_ACTOR_SLOTS + TK_BLOOD_RESERVE_DROPS_FINISHER <= TK_BLOOD_MAX_DROPS,
              "Drop reservations must fit within TK_BLOOD_MAX_DROPS");
static_assert(TK_BLOOD_RESERVE_RIBBONS_PER_FIGHTER * TK_BLOOD_MAX_ACTOR_SLOTS + TK_BLOOD_RESERVE_RIBBONS_FINISHER <= TK_BLOOD_MAX_RIBBONS,
              "Ribbon reservations must fit within TK_BLOOD_MAX_RIBBONS");
static_assert(TK_BLOOD_RESERVE_FRAGS_PER_FIGHTER * TK_BLOOD_MAX_ACTOR_SLOTS + TK_BLOOD_RESERVE_FRAGS_FINISHER <= TK_BLOOD_MAX_FRAGMENTS,
              "Fragment reservations must fit within TK_BLOOD_MAX_FRAGMENTS");

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kGravityY = -9.81f;
constexpr float kDropDragCoeff = 0.65f;
constexpr float kLedgeDripVolume = 0.08f;
constexpr float kTileSizeM = static_cast<float>(TK_BLOOD_TILE_DIM) * TK_BLOOD_TILE_TEXEL_SIZE_M;
constexpr uint64_t kNsPerSec = 1000000000ULL;

/* =========================================================================
 * Deterministic SplitMix64 PRNG & 64-bit FNV-1a Hashing
 * ========================================================================= */

inline uint64_t splitmix64_next(uint64_t &state) {
    uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

inline float rng_unit(uint64_t &state) {
    const uint32_t bits = static_cast<uint32_t>(splitmix64_next(state) >> 40);
    return static_cast<float>(bits) * (1.0f / 16777216.0f);
}

inline float rng_signed(uint64_t &state) {
    return rng_unit(state) * 2.0f - 1.0f;
}

inline uint64_t fnv1a_init() { return 14695981039346656037ULL; }

inline void fnv1a_mix_u64(uint64_t &h, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        h ^= (v & 0xFFULL);
        h *= 1099511628211ULL;
        v >>= 8;
    }
}

inline void fnv1a_mix_u32(uint64_t &h, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        h ^= (v & 0xFFu);
        h *= 1099511628211ULL;
        v >>= 8;
    }
}

inline void fnv1a_mix_bytes(uint64_t &h, const void *data, size_t len) {
    const auto *p = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint64_t>(p[i]);
        h *= 1099511628211ULL;
    }
}

/* =========================================================================
 * Vector & Quaternion Math Helpers
 * ========================================================================= */

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

inline Vec3 make_v3(const float a[3]) { return Vec3{a[0], a[1], a[2]}; }
inline void store_v3(const Vec3 &v, float out[3]) { out[0] = v.x; out[1] = v.y; out[2] = v.z; }

inline Vec3 operator+(const Vec3 &a, const Vec3 &b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(const Vec3 &a, const Vec3 &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(const Vec3 &a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline Vec3 operator*(float s, const Vec3 &a) { return {a.x * s, a.y * s, a.z * s}; }

inline float vdot(const Vec3 &a, const Vec3 &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

inline Vec3 vcross(const Vec3 &a, const Vec3 &b) {
    return {a.y * b.z - a.z * b.y,
            a.z * b.x - a.x * b.z,
            a.x * b.y - a.y * b.x};
}

inline float vlen_sq(const Vec3 &a) { return vdot(a, a); }
inline float vlen(const Vec3 &a) { return std::sqrt(vlen_sq(a)); }

inline Vec3 vnorm(const Vec3 &a, const Vec3 &fallback = {0.0f, 1.0f, 0.0f}) {
    const float l = vlen(a);
    if (l <= 1e-7f) return fallback;
    const float inv = 1.0f / l;
    return {a.x * inv, a.y * inv, a.z * inv};
}

inline Vec3 vlerp(const Vec3 &a, const Vec3 &b, float t) {
    return a + (b - a) * t;
}

inline float clampf(float v, float lo, float hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

inline float mixf(float a, float b, float t) {
    return a + (b - a) * t;
}

struct Quat {
    float w = 1.0f;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

inline Quat make_quat(const float q[4]) {
    const float n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (n <= 1e-7f) return {1.0f, 0.0f, 0.0f, 0.0f};
    const float inv = 1.0f / n;
    return {q[0] * inv, q[1] * inv, q[2] * inv, q[3] * inv};
}

inline Quat quat_conj(const Quat &q) { return {q.w, -q.x, -q.y, -q.z}; }

inline Quat quat_mul(const Quat &a, const Quat &b) {
    return {
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w
    };
}

inline Quat quat_norm(const Quat &q) {
    const float n = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    if (n <= 1e-7f) return {1.0f, 0.0f, 0.0f, 0.0f};
    const float inv = 1.0f / n;
    return {q.w * inv, q.x * inv, q.y * inv, q.z * inv};
}

inline Vec3 quat_rotate(const Quat &q, const Vec3 &v) {
    const Vec3 u{q.x, q.y, q.z};
    const Vec3 t = 2.0f * vcross(u, v);
    return v + q.w * t + vcross(u, t);
}

inline Vec3 transform_point(const TkTransform3D &xf, const Vec3 &local_p) {
    const Vec3 scaled{local_p.x * xf.scale[0], local_p.y * xf.scale[1], local_p.z * xf.scale[2]};
    const Quat q = make_quat(xf.rotation_quat);
    return quat_rotate(q, scaled) + make_v3(xf.position);
}

inline Vec3 transform_normal(const TkTransform3D &xf, const Vec3 &local_n) {
    const Quat q = make_quat(xf.rotation_quat);
    return vnorm(quat_rotate(q, local_n));
}

inline Vec3 inverse_transform_point(const TkTransform3D &xf, const Vec3 &world_p) {
    const Quat q_inv = quat_conj(make_quat(xf.rotation_quat));
    const Vec3 unrotated = quat_rotate(q_inv, world_p - make_v3(xf.position));
    const float sx = (std::fabs(xf.scale[0]) > 1e-6f) ? xf.scale[0] : 1.0f;
    const float sy = (std::fabs(xf.scale[1]) > 1e-6f) ? xf.scale[1] : 1.0f;
    const float sz = (std::fabs(xf.scale[2]) > 1e-6f) ? xf.scale[2] : 1.0f;
    return {unrotated.x / sx, unrotated.y / sy, unrotated.z / sz};
}

inline Vec3 inverse_transform_normal(const TkTransform3D &xf, const Vec3 &world_n) {
    const Quat q_inv = quat_conj(make_quat(xf.rotation_quat));
    return vnorm(quat_rotate(q_inv, world_n));
}

/* Deterministic surface tangent basis strictly from surface normal N.
 * For vertical walls/bars (|N.y| < 0.9), +V points uphill (+Y projected onto plane),
 * so gravity (0,-9.81,0) always projects strongly along -V (downhill!). */
inline void build_surface_basis(const Vec3 &normal, Vec3 &out_u, Vec3 &out_v) {
    const Vec3 n = vnorm(normal);
    if (std::fabs(n.y) < 0.9f) {
        const Vec3 up{0.0f, 1.0f, 0.0f};
        out_v = vnorm(up - n * vdot(up, n), {0.0f, 1.0f, 0.0f});
        out_u = vnorm(vcross(out_v, n), {1.0f, 0.0f, 0.0f});
    } else {
        const Vec3 ref_x{1.0f, 0.0f, 0.0f};
        out_u = vnorm(ref_x - n * vdot(ref_x, n), {1.0f, 0.0f, 0.0f});
        out_v = vnorm(vcross(n, out_u), {0.0f, 0.0f, 1.0f});
    }
}

inline void build_orthonormal_basis(const Vec3 &dir, Vec3 &out_t, Vec3 &out_b) {
    const Vec3 d = vnorm(dir);
    const Vec3 ref = (std::fabs(d.y) < 0.9f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    out_t = vnorm(vcross(ref, d), {1.0f, 0.0f, 0.0f});
    out_b = vnorm(vcross(d, out_t), {0.0f, 0.0f, 1.0f});
}

inline uint64_t guest_time_ns_to_step(uint64_t time_ns, float *out_alpha) {
    const uint64_t sec = time_ns / kNsPerSec;
    const uint64_t rem_ns = time_ns % kNsPerSec;
    const uint64_t scaled = rem_ns * static_cast<uint64_t>(TK_BLOOD_SIM_HZ);
    const uint64_t step = sec * static_cast<uint64_t>(TK_BLOOD_SIM_HZ) + (scaled / kNsPerSec);
    if (out_alpha) {
        *out_alpha = static_cast<float>(scaled % kNsPerSec) / static_cast<float>(kNsPerSec);
    }
    return step;
}

inline bool hex_equals_ci(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (std::tolower(static_cast<unsigned char>(*a)) !=
            std::tolower(static_cast<unsigned char>(*b))) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

/* =========================================================================
 * Verified Overlay Catalog: All 11 K*.BIN + PRACTICE.BIN @ 0x800EEC90
 * (tk-us-19981013-uncensored / SLUS-00752, matching tk_image_registry.c &
 *  aot/overlays.json verbatim)
 * ========================================================================= */

static const TkKillOverlaySpec kOverlayCatalog[TK_BLOOD_OVERLAY_CATALOG_COUNT] = {
    {
        TK_KILL_OVL_PRACTICE, "PRACTICE", "PSXDATA/PRACTICE.BIN",
        TK_BLOOD_OVERLAY_BASE_ADDR, 13800u, TK_BLOOD_OVERLAY_BASE_ADDR + 13800u,
        0x0000000Fu, 0x800EF634u,
        "229237f56a80e775c34e6a0b428726e90766b5b50a04443a0ecbcd08bfed3446",
        false
    },
    {
        TK_KILL_OVL_KTOR, "KTOR", "PSXDATA/KILLS/TORTURE/KTOR.BIN",
        TK_BLOOD_OVERLAY_BASE_ADDR, 18136u, TK_BLOOD_OVERLAY_BASE_ADDR + 18136u,
        0x00000004u, 0x800EEC94u,
        "f371abb77835520b2771a4d0ce068199c0c5162cce4e289dd8a1425cea8b0491",
        true
    },
    {
        TK_KILL_OVL_KJES, "KJES", "PSXDATA/KILLS/JESTER/KJES.BIN",
        TK_BLOOD_OVERLAY_BASE_ADDR, 11952u, TK_BLOOD_OVERLAY_BASE_ADDR + 11952u,
        0x00000005u, 0x800EEC94u,
        "21e75b0e0a5df4645a3e6b07252b65da5d06afcbcf79f88b07e541a1e4f14abc",
        true
    },
    {
        TK_KILL_OVL_KDOM, "KDOM", "PSXDATA/KILLS/DOMINA/KDOM.BIN",
        TK_BLOOD_OVERLAY_BASE_ADDR, 14520u, TK_BLOOD_OVERLAY_BASE_ADDR + 14520u,
        0x00000006u, 0x800EED84u, /* verified char-ID-3 call from 0x8005939C */
        "931738740dceb2630ea8d3cb3f9a6615a2276c98ecafbfcb6b6c65b7caf92ccb",
        true
    },
    {
        TK_KILL_OVL_KDOC, "KDOC", "PSXDATA/KILLS/DOCTOR/KDOC.BIN",
        TK_BLOOD_OVERLAY_BASE_ADDR, 17452u, TK_BLOOD_OVERLAY_BASE_ADDR + 17452u,
        0x00000007u, 0x800EECC0u,
        "972ab222b4d36660c1ce10a1705c63a9def4e57f52cf778192eb707d3f28d922",
        true
    },
    {
        TK_KILL_OVL_KAPE, "KAPE", "PSXDATA/KILLS/APE/KAPE.BIN",
        TK_BLOOD_OVERLAY_BASE_ADDR, 22576u, 0x800F44C0u, /* exact end exclusive */
        0x00000008u, 0x800EEC94u,
        "c6037f9a55abfb49f4b69c8472aa17f46b7827f6d70c9c46806a747ac0b1b4fc",
        true
    },
    {
        TK_KILL_OVL_KIMP, "KIMP", "PSXDATA/KILLS/IMP/KIMP.BIN",
        TK_BLOOD_OVERLAY_BASE_ADDR, 8844u, TK_BLOOD_OVERLAY_BASE_ADDR + 8844u,
        0x00000009u, 0x800EEC94u,
        "6e4536b1a6dd402311d42a765ac296212887e9c1c638b5b8d1e427ce48b78895",
        true
    },
    {
        TK_KILL_OVL_KCNT, "KCNT", "PSXDATA/KILLS/CONTORT/KCNT.BIN",
        TK_BLOOD_OVERLAY_BASE_ADDR, 6860u, TK_BLOOD_OVERLAY_BASE_ADDR + 6860u,
        0x0000000Au, 0x800EEC94u,
        "33d951de68260302bcad5f064d0a1925326fb49a242ff5bb81a13720be4ae5e3",
        true
    },
    {
        TK_KILL_OVL_KCAN, "KCAN", "PSXDATA/KILLS/CANIBAL/KCAN.BIN",
        TK_BLOOD_OVERLAY_BASE_ADDR, 9780u, TK_BLOOD_OVERLAY_BASE_ADDR + 9780u,
        0x0000000Bu, 0x800EEC94u,
        "bfaa0f3f4de88137b6f57402a87311685ccef02bb2d83862a839c599ab04be11",
        true
    },
    {
        TK_KILL_OVL_KDMN, "KDMN", "PSXDATA/KILLS/DEMON/KDMN.BIN",
        TK_BLOOD_OVERLAY_BASE_ADDR, 11948u, TK_BLOOD_OVERLAY_BASE_ADDR + 11948u,
        0x0000000Cu, 0x800EEC94u,
        "63d6fca2b65e6e9abfae70c1ad004700b07da5dda4c607c6c725982ebae463b8",
        true
    },
    {
        TK_KILL_OVL_KHAF, "KHAF", "PSXDATA/KILLS/HAFFHAFF/KHAF.BIN",
        TK_BLOOD_OVERLAY_BASE_ADDR, 16752u, TK_BLOOD_OVERLAY_BASE_ADDR + 16752u,
        0x0000000Du, 0x800EEC94u,
        "9bb2cc5e9ef98eb84abc334b8f775bba5445fcc60b587e9584edb92338a455a5",
        true
    },
    {
        TK_KILL_OVL_KFIR, "KFIR", "PSXDATA/KILLS/FIRE/KFIR.BIN",
        TK_BLOOD_OVERLAY_BASE_ADDR, 18160u, TK_BLOOD_OVERLAY_BASE_ADDR + 18160u,
        0x0000000Eu, 0x800EEE10u,
        "7c714def40e62165a67e6da4ba1ca1909e8997486a695b04ae48d273b01efc42",
        true
    }
};

/* =========================================================================
 * Internal Simulation Pool Types (Fixed-Capacity, Zero Per-Frame Allocs)
 * ========================================================================= */

struct InternalDrop {
    Vec3       pos;
    Vec3       prev_pos;
    Vec3       vel;
    float      radius = 0.008f;
    float      stretch = 1.0f;
    float      spin_angle = 0.0f;
    float      spin_vel = 0.0f;
    float      volume = 0.04f;
    float      age = 0.0f;
    float      max_age = 2.0f;
    TkDropKind kind = TK_DROP_KIND_STRETCHED_DROP;
    uint32_t   owner_slot = 0u;
    uint64_t   seed = 0u;
    bool       from_finisher = false;
    bool       active = false;
};

struct InternalRibbon {
    Vec3     nodes[TK_BLOOD_RIBBON_NODES];
    Vec3     prev_nodes[TK_BLOOD_RIBBON_NODES];
    Vec3     vel[TK_BLOOD_RIBBON_NODES];
    uint32_t node_count = 0u;
    float    head_radius = 0.024f;
    float    tail_radius = 0.004f;
    float    rest_seg_len = 0.06f;
    float    tension_ratio = 1.0f;
    float    tension_limit = 2.15f;
    float    age = 0.0f;
    float    max_age = 0.48f;
    uint32_t owner_slot = 0u;
    uint64_t seed = 0u;
    bool     from_finisher = false;
    bool     active = false;
};

struct InternalFragment {
    Vec3     pos;
    Vec3     prev_pos;
    Vec3     vel;
    Quat     rot;
    Quat     prev_rot;
    Vec3     ang_vel;
    float    radius = 0.09f;
    float    mass = 1.2f;
    float    age = 0.0f;
    float    max_age = 12.0f;
    uint32_t source_actor_slot = 0u;
    uint32_t source_part_id = 0u;
    uint32_t owner_slot = 0u;
    uint64_t seed = 0u;
    bool     from_finisher = false;
    bool     sleeping = false;
    bool     casts_contact_shadow = true;
    bool     active = false;
};

struct InternalCollisionTri {
    TkCollisionTriangle tri;
    Vec3                normal;
    Vec3                grate_u_axis;
    Vec3                tri_origin;
};

struct ThinFilmCell {
    float thickness = 0.0f;     /* mobile liquid volume in this cell */
    float dried_mass = 0.0f;    /* absorbed/dried mass (conserved!) */
    float vx = 0.0f;
    float vy = 0.0f;
    float age = 0.0f;
    float pigment = 0.0f;       /* [0..1] dark-red pigment */
    float wetness_gloss = 0.0f; /* [0..1] wet gloss factor (dries fast) */
    float roughness = 0.72f;    /* effective roughness [0.075..0.72] */
};

struct TileKey {
    uint32_t receiver_id;
    uint32_t face_group_id;
    int32_t  tile_x;
    int32_t  tile_y;
    int8_t   nx_q;
    int8_t   ny_q;
    int8_t   nz_q;

    bool operator==(const TileKey &o) const {
        return receiver_id == o.receiver_id &&
               face_group_id == o.face_group_id &&
               tile_x == o.tile_x &&
               tile_y == o.tile_y &&
               nx_q == o.nx_q &&
               ny_q == o.ny_q &&
               nz_q == o.nz_q;
    }
};

struct TileKeyHash {
    size_t operator()(const TileKey &k) const {
        uint64_t h = fnv1a_init();
        fnv1a_mix_u32(h, k.receiver_id);
        fnv1a_mix_u32(h, k.face_group_id);
        fnv1a_mix_u32(h, static_cast<uint32_t>(k.tile_x));
        fnv1a_mix_u32(h, static_cast<uint32_t>(k.tile_y));
        const uint32_t nq = (static_cast<uint32_t>(static_cast<uint8_t>(k.nx_q)) << 16) |
                            (static_cast<uint32_t>(static_cast<uint8_t>(k.ny_q)) << 8) |
                            static_cast<uint32_t>(static_cast<uint8_t>(k.nz_q));
        fnv1a_mix_u32(h, nq);
        return static_cast<size_t>(h);
    }
};

struct InternalStainTile {
    TileKey       key{};
    TkSurfaceKind surface_kind = TK_SURFACE_FLOOR_TILE;
    Vec3          origin;
    Vec3          tangent_u;
    Vec3          tangent_v;
    Vec3          normal;
    float         plane_d = 0.0f;
    float         grout_spacing_u = 0.0f;
    float         grout_spacing_v = 0.0f;
    uint32_t      ledge_mask = 0u;
    float         ledge_meniscus[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    bool          is_active_wet = false;
    bool          in_use = false;
    std::array<ThinFilmCell, TK_BLOOD_TILE_CELLS> cells{};
    std::array<ThinFilmCell, TK_BLOOD_TILE_CELLS> scratch{};
};

struct ActorLimbCarry {
    float carried_volume = 0.0f;
};

struct InternalActorState {
    bool                 registered = false;
    uint32_t             actor_slot = 0u;
    uint32_t             spawn_gen = 0u;
    uint64_t             model_digest = 0u;
    uint32_t             costume_id = 0u;
    TkTransform3D        bone_poses[TK_BLOOD_ACTOR_PART_COUNT];
    ActorLimbCarry       limb_carry[TK_BLOOD_ACTOR_PART_COUNT];
    TkActorFinisherMasks masks{};
    std::vector<TkWoundAnchor> wounds;
};

struct PendingEventEntry {
    uint64_t      sim_step;
    uint64_t      event_id;
    TkBloodImpactEvent ev;
};

struct FinisherBeatKeyHash {
    size_t operator()(const std::pair<uint32_t, uint32_t> &p) const {
        return (static_cast<size_t>(p.first) << 16) ^ static_cast<size_t>(p.second);
    }
};

/* Surface-specific thin-film fluid behavior parameters. */
struct SurfaceFluidParams {
    float pin_thickness;
    float friction;
    float soak_tau_sec;
    float dry_roughness;
    float grout_channel_bias;
};

inline SurfaceFluidParams get_surface_fluid_params(TkSurfaceKind kind) {
    switch (kind) {
        case TK_SURFACE_GRATE_BAR:
        case TK_SURFACE_PERFORATED_GRATE:
            return {0.012f, 1.35f, 45.0f, 0.56f, 0.90f};
        case TK_SURFACE_STEEL:
            return {0.015f, 1.50f, 55.0f, 0.45f, 0.25f};
        case TK_SURFACE_FLOOR_TILE:
            return {0.025f, 2.10f, 32.0f, 0.64f, 0.70f};
        case TK_SURFACE_WALL_MASONRY:
            return {0.020f, 2.20f, 28.0f, 0.74f, 0.60f};
        case TK_SURFACE_FABRIC:
            return {0.095f, 4.80f, 12.0f, 0.86f, 0.10f};
        case TK_SURFACE_WATER_DRAIN:
            return {0.008f, 0.90f, 90.0f, 0.16f, 0.30f};
        default:
            return {0.025f, 2.10f, 32.0f, 0.70f, 0.50f};
    }
}

/* Connected part seam adjacency for posed actor wound drips. */
inline int get_downstream_part_id(uint32_t part_id) {
    switch (part_id) {
        case TK_PART_HEAD:        return TK_PART_TORSO_FRONT;
        case TK_PART_TORSO_FRONT: return TK_PART_PELVIS;
        case TK_PART_TORSO_BACK:  return TK_PART_PELVIS;
        case TK_PART_L_UPPER_ARM: return TK_PART_L_FOREARM;
        case TK_PART_L_FOREARM:   return TK_PART_L_HAND;
        case TK_PART_R_UPPER_ARM: return TK_PART_R_FOREARM;
        case TK_PART_R_FOREARM:   return TK_PART_R_HAND;
        case TK_PART_L_THIGH:     return TK_PART_L_SHIN;
        case TK_PART_L_SHIN:      return TK_PART_L_FOOT;
        case TK_PART_R_THIGH:     return TK_PART_R_SHIN;
        case TK_PART_R_SHIN:      return TK_PART_R_FOOT;
        default:                  return -1;
    }
}

inline TkTransform3D make_identity_transform() {
    TkTransform3D xf{};
    xf.position[0] = 0.0f; xf.position[1] = 0.0f; xf.position[2] = 0.0f;
    xf.rotation_quat[0] = 1.0f; xf.rotation_quat[1] = 0.0f; xf.rotation_quat[2] = 0.0f; xf.rotation_quat[3] = 0.0f;
    xf.scale[0] = 1.0f; xf.scale[1] = 1.0f; xf.scale[2] = 1.0f;
    return xf;
}

inline TileKey make_tile_key(uint32_t receiver_id,
                             uint32_t face_group_id,
                             int32_t tile_x,
                             int32_t tile_y,
                             const Vec3 &normal) {
    const Vec3 n = vnorm(normal);
    TileKey k{};
    k.receiver_id = receiver_id;
    k.face_group_id = face_group_id;
    k.tile_x = tile_x;
    k.tile_y = tile_y;
    k.nx_q = static_cast<int8_t>(std::lround(clampf(n.x, -1.0f, 1.0f) * 64.0f));
    k.ny_q = static_cast<int8_t>(std::lround(clampf(n.y, -1.0f, 1.0f) * 64.0f));
    k.nz_q = static_cast<int8_t>(std::lround(clampf(n.z, -1.0f, 1.0f) * 64.0f));
    return k;
}

/* Moller-Trumbore swept segment intersection p(t) = p0 + t * d, t in [0, 1]. */
bool intersect_segment_triangle(const Vec3 &p0,
                                const Vec3 &p1,
                                const InternalCollisionTri &ct,
                                float &out_t,
                                Vec3 &out_pos,
                                Vec3 &out_normal,
                                bool &out_grate_gap) {
    out_grate_gap = false;
    const Vec3 v0 = make_v3(ct.tri.v0);
    const Vec3 v1 = make_v3(ct.tri.v1);
    const Vec3 v2 = make_v3(ct.tri.v2);
    const Vec3 dir = p1 - p0;
    const Vec3 e1 = v1 - v0;
    const Vec3 e2 = v2 - v0;

    const float ndotd = vdot(ct.normal, dir);
    if (!ct.tri.two_sided && ndotd >= -1e-7f) {
        return false;
    }

    const Vec3 pvec = vcross(dir, e2);
    const float det = vdot(e1, pvec);
    if (std::fabs(det) < 1e-8f) {
        return false;
    }
    const float inv_det = 1.0f / det;
    const Vec3 tvec = p0 - v0;
    const float u = vdot(tvec, pvec) * inv_det;
    if (u < -1e-5f || u > 1.00001f) {
        return false;
    }
    const Vec3 qvec = vcross(tvec, e1);
    const float v = vdot(dir, qvec) * inv_det;
    if (v < -1e-5f || (u + v) > 1.00001f) {
        return false;
    }
    const float t = vdot(e2, qvec) * inv_det;
    if (t < 0.0f || t > 1.0f) {
        return false;
    }

    const Vec3 hit_p = p0 + dir * t;

    /* Perforated grate opening check: bars sit at integer multiples of pitch along grate_u_axis. */
    if (ct.tri.surface_kind == TK_SURFACE_PERFORATED_GRATE &&
        ct.tri.grate_bar_pitch > 1e-4f &&
        ct.tri.grate_bar_width > 0.0f &&
        ct.tri.grate_bar_width < ct.tri.grate_bar_pitch) {
        const float u_coord = vdot(hit_p - ct.tri_origin, ct.grate_u_axis);
        const float nearest_bar = std::round(u_coord / ct.tri.grate_bar_pitch) * ct.tri.grate_bar_pitch;
        const float dist_to_bar = std::fabs(u_coord - nearest_bar);
        if (dist_to_bar > 0.5f * ct.tri.grate_bar_width) {
            out_grate_gap = true;
            return false; /* Drop passes cleanly through the grate gap! */
        }
    }

    out_t = t;
    out_pos = hit_p;
    out_normal = (ndotd <= 0.0f) ? ct.normal : (ct.normal * -1.0f);
    return true;
}

/* Distance from swept segment p0->p1 to capsule (a, b, r) via 5-sample swept check + closest-point. */
bool intersect_segment_capsule(const Vec3 &p0,
                               const Vec3 &p1,
                               const TkLimbProxy &cap,
                               float &out_t,
                               Vec3 &out_hit_pos,
                               Vec3 &out_hit_normal) {
    const Vec3 a = make_v3(cap.p_a);
    const Vec3 b = make_v3(cap.p_b);
    const Vec3 ab = b - a;
    const float ab_len2 = std::max(vlen_sq(ab), 1e-7f);
    const float r = std::max(cap.radius, 0.01f);
    const float r2 = r * r;

    constexpr int kSteps = 8;
    for (int i = 0; i <= kSteps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSteps);
        const Vec3 p = vlerp(p0, p1, t);
        const float s = clampf(vdot(p - a, ab) / ab_len2, 0.0f, 1.0f);
        const Vec3 closest = a + ab * s;
        const Vec3 diff = p - closest;
        if (vlen_sq(diff) <= r2) {
            out_t = t;
            out_hit_pos = p;
            out_hit_normal = vnorm(diff, {0.0f, 1.0f, 0.0f});
            return true;
        }
    }
    return false;
}

} /* namespace */

/* =========================================================================
 * Opaque Context Definition
 * ========================================================================= */

struct TkBloodGoreContext {
    TkBloodConfig cfg{};

    /* Timeline & sync state. */
    uint64_t match_epoch = 1u;
    uint64_t cut_epoch = 0u;
    uint64_t sim_step = 0u;
    uint64_t last_guest_time_ns = 0u;
    float    interp_alpha = 0.0f;
    bool     hit_stop = false;
    bool     paused = false;
    bool     temporal_history_reset_pending = false;

    /* Event deduplication & queue (sorted deterministically by step, seq, id). */
    std::unordered_set<uint64_t> committed_event_ids;
    std::vector<PendingEventEntry> pending_events;
    std::vector<TkBloodImpactEvent> checkpoint_event_log;

    /* Fixed-capacity pools (preallocated once at creation -> 0 memory growth!). */
    std::vector<InternalDrop>         drops;
    std::vector<InternalRibbon>       ribbons;
    std::vector<InternalFragment>     fragments;
    std::vector<TkImpactPulseSnapshot> pulses;
    std::vector<InternalStainTile>    stain_tiles;
    std::unordered_map<TileKey, uint32_t, TileKeyHash> tile_lookup;

    /* Exact 16 MiB (4 x 1024^2 RGBA8) actor damage atlas, preallocated once! */
    std::vector<uint8_t> actor_damage_rgba8;
    InternalActorState   actors[TK_BLOOD_MAX_ACTOR_SLOTS];

    /* Collision scene & limb proxies. */
    std::vector<InternalCollisionTri> collision_tris;
    std::vector<TkLimbProxy>          limb_proxies;

    /* Active overlay & finisher choreography state. */
    TkKillOverlayId active_overlay_id = TK_KILL_OVL_NONE;
    char            active_overlay_hash[TK_BLOOD_SHA256_HEX_LEN] = {};
    uint32_t        active_overlay_gen = 0u;
    uint32_t        active_overlay_size = 0u;
    std::unordered_map<std::pair<uint32_t, uint32_t>, TkFinisherBeatDesc, FinisherBeatKeyHash> finisher_beats;
    std::unordered_set<uint64_t> triggered_finisher_beats;

    /* Fluid mass conservation accounting. */
    double total_deposited_volume = 0.0;
    double total_ledge_dripped_volume = 0.0;
    double total_limb_transferred_volume = 0.0;

    /* Telemetry counters. */
    TkBloodStats stats{};
};

namespace {

/* =========================================================================
 * Internal Helpers on TkBloodGoreContext
 * ========================================================================= */

void init_default_finisher_beats(TkBloodGoreContext *ctx) {
    /* Register canonical observed finisher beats across all 11 K*.BIN overlays.
     * Unregistered beat IDs remain TK_FINISHER_IGNORED_UNOBSERVED (safe native fallback). */
    struct SeedBeat {
        TkKillOverlayId ovl;
        uint32_t        beat_id;
        uint32_t        attach_part;
        uint32_t        sever_mask;
        uint32_t        cap_mask;
        uint32_t        frags;
        float           severity;
    };
    static const SeedBeat kSeeds[] = {
        {TK_KILL_OVL_KTOR, 1u, TK_PART_TORSO_FRONT, (1u << TK_PART_HEAD),       (1u << TK_PART_HEAD),       4u, 1.85f},
        {TK_KILL_OVL_KJES, 1u, TK_PART_HEAD,        (1u << TK_PART_HEAD),       (1u << TK_PART_HEAD),       3u, 1.70f},
        {TK_KILL_OVL_KDOM, 1u, TK_PART_HEAD,        (1u << TK_PART_HEAD),       (1u << TK_PART_HEAD),       4u, 1.80f},
        {TK_KILL_OVL_KDOC, 1u, TK_PART_L_FOREARM,   (1u << TK_PART_L_FOREARM) | (1u << TK_PART_L_HAND),
                                                    (1u << TK_PART_L_FOREARM),                              5u, 1.90f},
        {TK_KILL_OVL_KAPE, 1u, TK_PART_R_UPPER_ARM, (1u << TK_PART_R_UPPER_ARM) | (1u << TK_PART_R_FOREARM) | (1u << TK_PART_R_HAND),
                                                    (1u << TK_PART_R_UPPER_ARM),                            6u, 2.00f},
        {TK_KILL_OVL_KIMP, 1u, TK_PART_TORSO_FRONT, (1u << TK_PART_HEAD),       (1u << TK_PART_HEAD),       3u, 1.75f},
        {TK_KILL_OVL_KCNT, 1u, TK_PART_PELVIS,      (1u << TK_PART_L_THIGH) | (1u << TK_PART_L_SHIN) | (1u << TK_PART_L_FOOT),
                                                    (1u << TK_PART_L_THIGH),                                4u, 1.75f},
        {TK_KILL_OVL_KCAN, 1u, TK_PART_HEAD,        (1u << TK_PART_HEAD),       (1u << TK_PART_HEAD),       5u, 1.95f},
        {TK_KILL_OVL_KDMN, 1u, TK_PART_TORSO_FRONT, (1u << TK_PART_HEAD),       (1u << TK_PART_HEAD),       5u, 1.90f},
        {TK_KILL_OVL_KHAF, 1u, TK_PART_TORSO_FRONT, (1u << TK_PART_TORSO_BACK), (1u << TK_PART_TORSO_BACK), 5u, 1.85f},
        {TK_KILL_OVL_KFIR, 1u, TK_PART_TORSO_FRONT, 0u,                         0u,                         3u, 1.65f}
    };
    for (const auto &s : kSeeds) {
        TkFinisherBeatDesc d{};
        d.overlay_id = s.ovl;
        d.beat_id = s.beat_id;
        d.attach_part_id = s.attach_part;
        d.sever_part_mask = s.sever_mask;
        d.cut_cap_mask = s.cap_mask;
        d.visible_frame_start = 10u;
        d.visible_frame_end = 90u;
        d.release_speed = 4.5f;
        d.burst_severity = s.severity;
        d.fragment_count = s.frags;
        d.camera_safe_density = 0.85f;
        d.observed_verified = true;
        ctx->finisher_beats[{static_cast<uint32_t>(d.overlay_id), d.beat_id}] = d;
    }
}

void clear_actor_damage_slot(TkBloodGoreContext *ctx, uint32_t slot) {
    if (slot >= TK_BLOOD_MAX_ACTOR_SLOTS) return;
    const size_t offset = static_cast<size_t>(slot) * TK_BLOOD_ACTOR_MAP_BYTES;
    std::memset(ctx->actor_damage_rgba8.data() + offset, 0, TK_BLOOD_ACTOR_MAP_BYTES);
    auto &a = ctx->actors[slot];
    a.wounds.clear();
    for (uint32_t p = 0; p < TK_BLOOD_ACTOR_PART_COUNT; ++p) {
        a.limb_carry[p].carried_volume = 0.0f;
    }
    a.masks.actor_slot = slot;
    a.masks.spawn_gen = a.spawn_gen;
    a.masks.visible_part_mask = (1u << TK_BLOOD_ACTOR_PART_COUNT) - 1u;
    a.masks.cut_cap_mask = 0u;
    a.masks.shadow_cast_mask = a.masks.visible_part_mask;
    a.masks.ray_receive_mask = a.masks.visible_part_mask;
    a.masks.camera_hidden_mask = 0u;
    a.masks.blas_rebuild_pending = false;
    a.masks.last_transition_beat = 0u;
    a.masks.last_transition_step = 0u;
}

void clear_all_visual_blood(TkBloodGoreContext *ctx) {
    for (auto &d : ctx->drops) d.active = false;
    for (auto &r : ctx->ribbons) r.active = false;
    for (auto &f : ctx->fragments) f.active = false;
    for (auto &p : ctx->pulses) p.active = false;
    for (auto &t : ctx->stain_tiles) {
        t.in_use = false;
        t.is_active_wet = false;
        t.ledge_meniscus[0] = t.ledge_meniscus[1] = t.ledge_meniscus[2] = t.ledge_meniscus[3] = 0.0f;
        t.cells.fill(ThinFilmCell{});
    }
    ctx->tile_lookup.clear();
    for (uint32_t s = 0; s < TK_BLOOD_MAX_ACTOR_SLOTS; ++s) {
        clear_actor_damage_slot(ctx, s);
    }
    ctx->total_deposited_volume = 0.0;
    ctx->total_ledge_dripped_volume = 0.0;
    ctx->total_limb_transferred_volume = 0.0;
    ctx->stats.active_drops = 0u;
    ctx->stats.active_ribbons = 0u;
    ctx->stats.active_fragments = 0u;
    ctx->stats.active_impact_pulses = 0u;
    ctx->stats.total_stain_tiles = 0u;
    ctx->stats.active_wet_tiles = 0u;
    ctx->stats.total_actor_wounds = 0u;
    ctx->stats.pressure_level = TK_PRESSURE_NOMINAL;
}

TkBloodPressureLevel compute_pressure_level(const TkBloodGoreContext *ctx) {
    const float drop_ratio = static_cast<float>(ctx->stats.active_drops) /
                             static_cast<float>(std::max(1u, ctx->cfg.max_drops));
    const float rib_ratio = static_cast<float>(ctx->stats.active_ribbons) /
                            static_cast<float>(std::max(1u, ctx->cfg.max_ribbons));
    const float r = std::max(drop_ratio, rib_ratio);
    if (r >= 0.95f) return TK_PRESSURE_REDUCE_OFFSCREEN_DETAIL;
    if (r >= 0.88f) return TK_PRESSURE_REDUCE_OLD_GLOSS;
    if (r >= 0.75f) return TK_PRESSURE_REDUCE_SATELLITES;
    if (r >= 0.60f) return TK_PRESSURE_REDUCE_MIST;
    return TK_PRESSURE_NOMINAL;
}

/* Relevance-budgeted drop slot allocator enforcing per-fighter & finisher reservations.
 * Never allocates beyond cfg.max_drops; evicts oldest low-relevance drop (preferring
 * mist/satellite/same-owner oldest) only when a higher-priority or reserved drop needs room. */
int allocate_drop_slot(TkBloodGoreContext *ctx,
                       uint32_t owner_slot,
                       bool from_finisher,
                       TkDropKind kind) {
    const uint32_t cap = ctx->cfg.max_drops;
    if (cap == 0u) return -1;

    /* Pressure degradation: drop fine mist first, then satellite specks under pressure. */
    const TkBloodPressureLevel pressure = compute_pressure_level(ctx);
    ctx->stats.pressure_level = pressure;
    if (kind == TK_DROP_KIND_FINE_MIST && pressure >= TK_PRESSURE_REDUCE_MIST) {
        ctx->stats.pool_drop_degradations++;
        return -1;
    }
    if (kind == TK_DROP_KIND_SATELLITE_SPECK && pressure >= TK_PRESSURE_REDUCE_SATELLITES) {
        ctx->stats.pool_drop_degradations++;
        return -1;
    }

    /* Count current owner/finisher usage and locate first free slot. */
    int free_idx = -1;
    uint32_t owner_count = 0u;
    uint32_t finisher_count = 0u;
    int victim_idx = -1;
    float best_evict_score = -1.0f;

    for (uint32_t i = 0; i < cap; ++i) {
        const auto &d = ctx->drops[i];
        if (!d.active) {
            if (free_idx < 0) free_idx = static_cast<int>(i);
            continue;
        }
        if (d.from_finisher) finisher_count++;
        else if (d.owner_slot == owner_slot) owner_count++;

        /* Eviction candidate score: higher = more disposable (mist > satellite > old > non-finisher). */
        float score = d.age;
        if (d.kind == TK_DROP_KIND_FINE_MIST) score += 100.0f;
        else if (d.kind == TK_DROP_KIND_SATELLITE_SPECK) score += 50.0f;
        if (!d.from_finisher && from_finisher) score += 25.0f;
        if (d.owner_slot == owner_slot && !from_finisher) score += 5.0f;
        if (score > best_evict_score) {
            best_evict_score = score;
            victim_idx = static_cast<int>(i);
        }
    }

    if (free_idx >= 0) {
        return free_idx;
    }

    /* Pool is saturated! Check reservation guarantees before evicting. */
    ctx->stats.pool_drop_degradations++;
    const bool under_reservation =
        (from_finisher && finisher_count < TK_BLOOD_RESERVE_DROPS_FINISHER) ||
        (!from_finisher && owner_slot < TK_BLOOD_MAX_ACTOR_SLOTS && owner_count < TK_BLOOD_RESERVE_DROPS_PER_FIGHTER) ||
        (kind == TK_DROP_KIND_CORE_BEAD || kind == TK_DROP_KIND_LEDGE_DRIP);

    if (under_reservation && victim_idx >= 0) {
        ctx->drops[static_cast<size_t>(victim_idx)].active = false;
        if (ctx->stats.active_drops > 0u) ctx->stats.active_drops--;
        return victim_idx;
    }
    return -1;
}

int allocate_ribbon_slot(TkBloodGoreContext *ctx, uint32_t owner_slot, bool from_finisher) {
    const uint32_t cap = ctx->cfg.max_ribbons;
    if (cap == 0u) return -1;

    int free_idx = -1;
    uint32_t owner_count = 0u;
    uint32_t finisher_count = 0u;
    int victim_idx = -1;
    float best_age = -1.0f;

    for (uint32_t i = 0; i < cap; ++i) {
        const auto &r = ctx->ribbons[i];
        if (!r.active) {
            if (free_idx < 0) free_idx = static_cast<int>(i);
            continue;
        }
        if (r.from_finisher) finisher_count++;
        else if (r.owner_slot == owner_slot) owner_count++;

        float score = r.age + (r.from_finisher ? 0.0f : 10.0f);
        if (score > best_age) {
            best_age = score;
            victim_idx = static_cast<int>(i);
        }
    }
    if (free_idx >= 0) return free_idx;

    ctx->stats.pool_ribbon_degradations++;
    const bool under_reservation =
        (from_finisher && finisher_count < TK_BLOOD_RESERVE_RIBBONS_FINISHER) ||
        (!from_finisher && owner_slot < TK_BLOOD_MAX_ACTOR_SLOTS && owner_count < TK_BLOOD_RESERVE_RIBBONS_PER_FIGHTER);
    if (under_reservation && victim_idx >= 0) {
        ctx->ribbons[static_cast<size_t>(victim_idx)].active = false;
        if (ctx->stats.active_ribbons > 0u) ctx->stats.active_ribbons--;
        return victim_idx;
    }
    return -1;
}

int allocate_fragment_slot(TkBloodGoreContext *ctx, uint32_t owner_slot, bool from_finisher) {
    const uint32_t cap = ctx->cfg.max_fragments;
    if (cap == 0u) return -1;

    int free_idx = -1;
    uint32_t owner_count = 0u;
    uint32_t finisher_count = 0u;
    int victim_idx = -1;
    float best_score = -1.0f;

    for (uint32_t i = 0; i < cap; ++i) {
        const auto &f = ctx->fragments[i];
        if (!f.active) {
            if (free_idx < 0) free_idx = static_cast<int>(i);
            continue;
        }
        if (f.from_finisher) finisher_count++;
        else if (f.owner_slot == owner_slot) owner_count++;

        float score = f.age + (f.sleeping ? 50.0f : 0.0f) + (f.from_finisher ? 0.0f : 10.0f);
        if (score > best_score) {
            best_score = score;
            victim_idx = static_cast<int>(i);
        }
    }
    if (free_idx >= 0) return free_idx;

    ctx->stats.pool_fragment_degradations++;
    const bool under_reservation =
        (from_finisher && finisher_count < TK_BLOOD_RESERVE_FRAGS_FINISHER) ||
        (!from_finisher && owner_slot < TK_BLOOD_MAX_ACTOR_SLOTS && owner_count < TK_BLOOD_RESERVE_FRAGS_PER_FIGHTER);
    if (under_reservation && victim_idx >= 0) {
        ctx->fragments[static_cast<size_t>(victim_idx)].active = false;
        if (ctx->stats.active_fragments > 0u) ctx->stats.active_fragments--;
        return victim_idx;
    }
    return -1;
}

bool spawn_drop(TkBloodGoreContext *ctx,
                const Vec3 &pos,
                const Vec3 &vel,
                float radius,
                float volume,
                TkDropKind kind,
                uint32_t owner_slot,
                bool from_finisher,
                uint64_t seed) {
    if (!ctx->cfg.guest_blood_enabled) return false;
    const int idx = allocate_drop_slot(ctx, owner_slot, from_finisher, kind);
    if (idx < 0) return false;

    auto &d = ctx->drops[static_cast<size_t>(idx)];
    d.pos = pos;
    d.prev_pos = pos;
    d.vel = vel;
    d.radius = clampf(radius, 0.002f, 0.045f);
    d.stretch = 1.0f + clampf(vlen(vel) * 0.35f, 0.0f, 3.5f);
    uint64_t st = seed;
    d.spin_angle = rng_unit(st) * 2.0f * kPi;
    d.spin_vel = rng_signed(st) * 14.0f;
    d.volume = std::max(volume, 0.005f);
    d.age = 0.0f;
    d.max_age = (kind == TK_DROP_KIND_FINE_MIST) ? 0.45f : 3.5f;
    d.kind = kind;
    d.owner_slot = owner_slot;
    d.seed = seed;
    d.from_finisher = from_finisher;
    d.active = true;

    ctx->stats.active_drops++;
    if (ctx->stats.active_drops > ctx->stats.peak_drops) {
        ctx->stats.peak_drops = ctx->stats.active_drops;
    }
    return true;
}

bool spawn_ribbon(TkBloodGoreContext *ctx,
                  const Vec3 &pos,
                  const Vec3 &vel,
                  float head_radius,
                  float tension_limit,
                  uint32_t owner_slot,
                  bool from_finisher,
                  uint64_t seed) {
    if (!ctx->cfg.guest_blood_enabled) return false;
    const int idx = allocate_ribbon_slot(ctx, owner_slot, from_finisher);
    if (idx < 0) return false;

    auto &r = ctx->ribbons[static_cast<size_t>(idx)];
    r.node_count = TK_BLOOD_RIBBON_NODES;
    r.head_radius = head_radius;
    r.tail_radius = head_radius * 0.18f;
    r.rest_seg_len = 0.045f;
    r.tension_ratio = 1.0f;
    r.tension_limit = tension_limit;
    r.age = 0.0f;
    r.max_age = 0.55f;
    r.owner_slot = owner_slot;
    r.seed = seed;
    r.from_finisher = from_finisher;
    r.active = true;

    const Vec3 dir = vnorm(vel, {1.0f, 0.2f, 0.0f});
    for (uint32_t n = 0; n < r.node_count; ++n) {
        const float frac = static_cast<float>(n) / static_cast<float>(r.node_count - 1u);
        const Vec3 p = pos - dir * (frac * r.rest_seg_len * 0.5f);
        r.nodes[n] = p;
        r.prev_nodes[n] = p;
        /* Velocity gradient along spine creates natural aerodynamic stretching & tension breakup. */
        r.vel[n] = vel * (1.0f - 0.55f * frac);
    }

    ctx->stats.active_ribbons++;
    if (ctx->stats.active_ribbons > ctx->stats.peak_ribbons) {
        ctx->stats.peak_ribbons = ctx->stats.active_ribbons;
    }
    return true;
}

bool spawn_fragment(TkBloodGoreContext *ctx,
                    const Vec3 &pos,
                    const Vec3 &vel,
                    float radius,
                    uint32_t source_actor_slot,
                    uint32_t source_part_id,
                    uint32_t owner_slot,
                    bool from_finisher,
                    uint64_t seed) {
    if (!ctx->cfg.guest_blood_enabled) return false;
    const int idx = allocate_fragment_slot(ctx, owner_slot, from_finisher);
    if (idx < 0) return false;

    uint64_t st = seed;
    auto &f = ctx->fragments[static_cast<size_t>(idx)];
    f.pos = pos;
    f.prev_pos = pos;
    f.vel = vel;
    f.rot = {1.0f, 0.0f, 0.0f, 0.0f};
    f.prev_rot = f.rot;
    f.ang_vel = {rng_signed(st) * 9.0f, rng_signed(st) * 9.0f, rng_signed(st) * 9.0f};
    f.radius = clampf(radius, 0.04f, 0.22f);
    f.mass = 0.8f + rng_unit(st) * 1.4f;
    f.age = 0.0f;
    f.max_age = 14.0f;
    f.source_actor_slot = source_actor_slot;
    f.source_part_id = source_part_id;
    f.owner_slot = owner_slot;
    f.seed = seed;
    f.from_finisher = from_finisher;
    f.sleeping = false;
    f.casts_contact_shadow = true;
    f.active = true;

    ctx->stats.active_fragments++;
    if (ctx->stats.active_fragments > ctx->stats.peak_fragments) {
        ctx->stats.peak_fragments = ctx->stats.active_fragments;
    }
    return true;
}

/* =========================================================================
 * Sparse Arena Stain Atlas: Lookup, Creation & Organic Clipped Stamping
 * ========================================================================= */

InternalStainTile *find_or_create_tile(TkBloodGoreContext *ctx,
                                       uint32_t receiver_id,
                                       uint32_t face_group_id,
                                       TkSurfaceKind surface_kind,
                                       const Vec3 &world_pos,
                                       const Vec3 &hit_normal,
                                       float grout_u,
                                       float grout_v,
                                       uint32_t ledge_mask,
                                       bool create_if_missing) {
    const Vec3 n = vnorm(hit_normal);
    Vec3 tu, tv;
    build_surface_basis(n, tu, tv);

    const float u_m = vdot(world_pos, tu);
    const float v_m = vdot(world_pos, tv);
    const int32_t tx = static_cast<int32_t>(std::floor(u_m / kTileSizeM));
    const int32_t ty = static_cast<int32_t>(std::floor(v_m / kTileSizeM));
    const TileKey key = make_tile_key(receiver_id, face_group_id, tx, ty, n);

    auto it = ctx->tile_lookup.find(key);
    if (it != ctx->tile_lookup.end()) {
        InternalStainTile *tile = &ctx->stain_tiles[it->second];
        /* Strict normal angle & receiver clipping: never stamp onto opposite face! */
        if (vdot(tile->normal, n) < 0.5f) {
            ctx->stats.wall_bleed_rejections++;
            return nullptr;
        }
        return tile;
    }
    if (!create_if_missing) {
        return nullptr;
    }

    /* Find free tile slot or merge/recycle oldest dried tile if atlas full. */
    int slot = -1;
    int recycle_slot = -1;
    float oldest_dry_age = -1.0f;
    for (uint32_t i = 0; i < TK_BLOOD_MAX_STAIN_TILES; ++i) {
        if (!ctx->stain_tiles[i].in_use) {
            slot = static_cast<int>(i);
            break;
        }
        if (!ctx->stain_tiles[i].is_active_wet) {
            float max_a = 0.0f;
            for (const auto &c : ctx->stain_tiles[i].cells) max_a = std::max(max_a, c.age);
            if (max_a > oldest_dry_age) {
                oldest_dry_age = max_a;
                recycle_slot = static_cast<int>(i);
            }
        }
    }
    if (slot < 0) {
        if (recycle_slot < 0) return nullptr;
        slot = recycle_slot;
        ctx->tile_lookup.erase(ctx->stain_tiles[static_cast<size_t>(slot)].key);
        /* Subtract recycled dried mass from accounting baseline cleanly if recycled. */
        double recycled_vol = 0.0;
        for (const auto &c : ctx->stain_tiles[static_cast<size_t>(slot)].cells) {
            recycled_vol += static_cast<double>(c.thickness) + static_cast<double>(c.dried_mass);
        }
        ctx->total_deposited_volume = std::max(0.0, ctx->total_deposited_volume - recycled_vol);
    }

    auto &t = ctx->stain_tiles[static_cast<size_t>(slot)];
    t.key = key;
    t.surface_kind = surface_kind;
    t.tangent_u = tu;
    t.tangent_v = tv;
    t.normal = n;
    t.plane_d = vdot(world_pos, n);
    t.origin = tu * (static_cast<float>(tx) * kTileSizeM) +
               tv * (static_cast<float>(ty) * kTileSizeM) +
               n * t.plane_d;
    t.grout_spacing_u = grout_u;
    t.grout_spacing_v = grout_v;
    t.ledge_mask = ledge_mask;
    t.ledge_meniscus[0] = t.ledge_meniscus[1] = t.ledge_meniscus[2] = t.ledge_meniscus[3] = 0.0f;
    t.is_active_wet = true;
    t.in_use = true;
    const SurfaceFluidParams fp = get_surface_fluid_params(surface_kind);
    ThinFilmCell init_cell{};
    init_cell.roughness = fp.dry_roughness;
    t.cells.fill(init_cell);

    ctx->tile_lookup[key] = static_cast<uint32_t>(slot);
    ctx->stats.total_stain_tiles = static_cast<uint32_t>(ctx->tile_lookup.size());
    return &t;
}

/* Stamp an organic, irregular splatter into a receiver-clipped tile.
 * Conserves exact deposited liquid volume in ctx->total_deposited_volume. */
void stamp_surface_splatter(TkBloodGoreContext *ctx,
                            uint32_t receiver_id,
                            uint32_t face_group_id,
                            TkSurfaceKind surface_kind,
                            const Vec3 &hit_pos,
                            const Vec3 &hit_normal,
                            const Vec3 &incoming_vel,
                            float volume,
                            float grout_u,
                            float grout_v,
                            uint32_t ledge_mask,
                            uint64_t seed) {
    if (!ctx->cfg.guest_blood_enabled || volume <= 1e-6f) return;

    InternalStainTile *tile = find_or_create_tile(
        ctx, receiver_id, face_group_id, surface_kind,
        hit_pos, hit_normal, grout_u, grout_v, ledge_mask, true);
    if (!tile) return;

    const float local_u = vdot(hit_pos - tile->origin, tile->tangent_u);
    const float local_v = vdot(hit_pos - tile->origin, tile->tangent_v);
    const float cx = local_u / TK_BLOOD_TILE_TEXEL_SIZE_M;
    const float cy = local_v / TK_BLOOD_TILE_TEXEL_SIZE_M;

    /* Tangential velocity elongation for grazing impacts. */
    const Vec3 vel_tan = incoming_vel - tile->normal * vdot(incoming_vel, tile->normal);
    const float tan_speed = vlen(vel_tan);
    const float vel_u = vdot(vel_tan, tile->tangent_u);
    const float vel_v = vdot(vel_tan, tile->tangent_v);
    const float dir_len = std::sqrt(vel_u * vel_u + vel_v * vel_v);
    const float dir_x = (dir_len > 1e-4f) ? (vel_u / dir_len) : 1.0f;
    const float dir_y = (dir_len > 1e-4f) ? (vel_v / dir_len) : 0.0f;
    const float elongation = 1.0f + clampf(tan_speed * 0.25f, 0.0f, 1.8f);

    uint64_t st = seed;
    const float phase_a = rng_unit(st) * 2.0f * kPi;
    const float phase_b = rng_unit(st) * 2.0f * kPi;
    const float base_rad_cells = clampf(1.4f + std::sqrt(volume) * 2.2f, 1.2f, 4.2f);

    /* Compute organic multi-lobe weights first so we distribute EXACT `volume`! */
    float weights[TK_BLOOD_TILE_CELLS];
    float weight_sum = 0.0f;
    for (uint32_t y = 0; y < TK_BLOOD_TILE_DIM; ++y) {
        for (uint32_t x = 0; x < TK_BLOOD_TILE_DIM; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f) - cx;
            const float dy = (static_cast<float>(y) + 0.5f) - cy;
            /* Rotate into impact streak direction for directional anisotropy. */
            const float along = dx * dir_x + dy * dir_y;
            const float perp = -dx * dir_y + dy * dir_x;
            const float ex = along / elongation;
            const float ey = perp;
            const float r = std::sqrt(ex * ex + ey * ey);
            const float theta = std::atan2(ey, ex);
            /* Multi-lobe irregular edge -> zero rectangular borders! */
            const float lobe = 1.0f + 0.24f * std::sin(3.0f * theta + phase_a)
                                    + 0.16f * std::cos(5.0f * theta + phase_b);
            const float eff_rad = base_rad_cells * lobe;
            float w = 0.0f;
            if (r < eff_rad) {
                const float norm_r = r / std::max(eff_rad, 1e-4f);
                /* Smooth bell with slightly broken outer edge. */
                w = (1.0f - norm_r * norm_r);
                w = w * w;
            }
            weights[y * TK_BLOOD_TILE_DIM + x] = w;
            weight_sum += w;
        }
    }

    if (weight_sum <= 1e-6f) {
        /* Clamp impact onto nearest cell inside tile so volume is never silently lost. */
        const int ix = static_cast<int>(clampf(std::floor(cx), 0.0f, static_cast<float>(TK_BLOOD_TILE_DIM - 1u)));
        const int iy = static_cast<int>(clampf(std::floor(cy), 0.0f, static_cast<float>(TK_BLOOD_TILE_DIM - 1u)));
        weights[static_cast<uint32_t>(iy) * TK_BLOOD_TILE_DIM + static_cast<uint32_t>(ix)] = 1.0f;
        weight_sum = 1.0f;
    }

    const float inv_w = volume / weight_sum;
    double deposited_this_stamp = 0.0;
    for (uint32_t i = 0; i < TK_BLOOD_TILE_CELLS; ++i) {
        if (weights[i] <= 0.0f) continue;
        const float dv = weights[i] * inv_w;
        auto &c = tile->cells[i];
        c.thickness += dv;
        deposited_this_stamp += static_cast<double>(dv);
        c.vx += vel_u * 0.15f;
        c.vy += vel_v * 0.15f;
        c.age = 0.0f;
        c.wetness_gloss = std::min(1.0f, c.wetness_gloss + clampf(dv * 18.0f, 0.25f, 1.0f));
        c.pigment = std::min(1.0f, std::max(c.pigment, clampf((c.thickness + c.dried_mass) * 6.0f, 0.0f, 1.0f)));
        const SurfaceFluidParams fp = get_surface_fluid_params(tile->surface_kind);
        c.roughness = mixf(fp.dry_roughness, 0.075f, c.wetness_gloss);
    }

    tile->is_active_wet = true;
    ctx->total_deposited_volume += deposited_this_stamp;
}

/* =========================================================================
 * Actor Disjoint Auxiliary Damage UV Chart & Bone-Local Wound Stamping
 * ========================================================================= */

void paint_actor_damage_disk(TkBloodGoreContext *ctx,
                             uint32_t actor_slot,
                             uint32_t part_id,
                             float aux_u,
                             float aux_v,
                             float radius_uv,
                             float pigment_add,
                             float wetness_add,
                             float depth_add,
                             uint64_t seed) {
    if (actor_slot >= TK_BLOOD_MAX_ACTOR_SLOTS || part_id >= TK_BLOOD_ACTOR_PART_COUNT) return;
    TkPartUvRect rect{};
    if (!tk_blood_get_part_uv_rect(part_id, &rect)) return;

    uint8_t *base = ctx->actor_damage_rgba8.data() + static_cast<size_t>(actor_slot) * TK_BLOOD_ACTOR_MAP_BYTES;
    const float cx = aux_u * static_cast<float>(TK_BLOOD_ACTOR_MAP_DIM);
    const float cy = aux_v * static_cast<float>(TK_BLOOD_ACTOR_MAP_DIM);
    const float rad_px = std::max(2.0f, radius_uv * static_cast<float>(TK_BLOOD_ACTOR_MAP_DIM));

    /* Strictly clamp raster loop to this part's disjoint padded sub-chart! */
    const uint32_t x0 = std::max(rect.px_x, static_cast<uint32_t>(std::max(0.0f, std::floor(cx - rad_px - 2.0f))));
    const uint32_t x1 = std::min(rect.px_x + rect.px_w, static_cast<uint32_t>(std::ceil(cx + rad_px + 2.0f)));
    const uint32_t y0 = std::max(rect.px_y, static_cast<uint32_t>(std::max(0.0f, std::floor(cy - rad_px - 2.0f))));
    const uint32_t y1 = std::min(rect.px_y + rect.px_h, static_cast<uint32_t>(std::ceil(cy + rad_px + 2.0f)));

    uint64_t st = seed;
    const float ph = rng_unit(st) * 2.0f * kPi;

    for (uint32_t y = y0; y < y1; ++y) {
        for (uint32_t x = x0; x < x1; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f) - cx;
            const float dy = (static_cast<float>(y) + 0.5f) - cy;
            const float r = std::sqrt(dx * dx + dy * dy);
            const float ang = std::atan2(dy, dx);
            const float eff_r = rad_px * (1.0f + 0.22f * std::sin(3.0f * ang + ph));
            if (r >= eff_r) continue;

            const float w = 1.0f - (r / std::max(eff_r, 1e-4f));
            const float soft = w * w;
            uint8_t *px = base + (static_cast<size_t>(y) * TK_BLOOD_ACTOR_MAP_DIM + static_cast<size_t>(x)) * 4u;

            const float cur_p = static_cast<float>(px[0]) / 255.0f;
            const float cur_w = static_cast<float>(px[1]) / 255.0f;
            const float cur_d = static_cast<float>(px[2]) / 255.0f;

            const float new_p = clampf(cur_p + pigment_add * soft, 0.0f, 1.0f);
            const float new_w = clampf(std::max(cur_w, wetness_add * soft), 0.0f, 1.0f);
            const float new_d = clampf(std::max(cur_d, depth_add * soft), 0.0f, 1.0f);

            px[0] = static_cast<uint8_t>(std::lround(new_p * 255.0f));
            px[1] = static_cast<uint8_t>(std::lround(new_w * 255.0f));
            px[2] = static_cast<uint8_t>(std::lround(new_d * 255.0f));
            px[3] = 0u; /* fresh wound age */
        }
    }
}

void attach_actor_wound(TkBloodGoreContext *ctx,
                        uint32_t actor_slot,
                        uint32_t spawn_gen,
                        uint32_t part_id,
                        uint32_t triangle_index,
                        const float bary[3],
                        const Vec3 &world_pos,
                        const Vec3 &world_normal,
                        float severity,
                        uint64_t event_id,
                        uint64_t seed) {
    if (!ctx->cfg.guest_blood_enabled) return;
    if (actor_slot >= TK_BLOOD_MAX_ACTOR_SLOTS || part_id >= TK_BLOOD_ACTOR_PART_COUNT) return;

    auto &actor = ctx->actors[actor_slot];
    if (!actor.registered || actor.spawn_gen != spawn_gen) {
        /* Auto-register default identity pose if caller didn't pre-register, matching spawn_gen. */
        if (!actor.registered) {
            tk_blood_register_actor(ctx, actor_slot, spawn_gen, 0u, 0u);
        } else {
            return; /* Stale spawn_gen wound rejected! */
        }
    }

    const TkTransform3D &bone_xf = actor.bone_poses[part_id];
    const Vec3 local_p = inverse_transform_point(bone_xf, world_pos);
    const Vec3 local_n = inverse_transform_normal(bone_xf, world_normal);

    float lp[3], ln[3], uv[2];
    store_v3(local_p, lp);
    store_v3(local_n, ln);
    if (!tk_blood_project_bone_local_to_aux_uv(part_id, lp, ln, uv)) return;

    TkWoundAnchor w{};
    w.actor_slot = actor_slot;
    w.spawn_gen = spawn_gen;
    w.part_id = part_id;
    w.triangle_index = triangle_index;
    w.barycentrics[0] = bary[0];
    w.barycentrics[1] = bary[1];
    w.barycentrics[2] = bary[2];
    store_v3(local_p, w.bone_local_pos);
    store_v3(local_n, w.bone_local_normal);
    w.aux_uv[0] = uv[0];
    w.aux_uv[1] = uv[1];
    w.radius = clampf(0.012f + severity * 0.014f, 0.008f, 0.045f);
    w.pigment = clampf(0.55f + severity * 0.35f, 0.3f, 1.0f);
    w.wetness = 1.0f;
    w.depth = clampf(0.35f + severity * 0.45f, 0.1f, 1.0f);
    w.age_sec = 0.0f;
    w.source_event_id = event_id;

    if (actor.wounds.size() < 128u) {
        actor.wounds.push_back(w);
    } else {
        actor.wounds[0] = w;
    }

    paint_actor_damage_disk(ctx, actor_slot, part_id, uv[0], uv[1],
                            w.radius, w.pigment, w.wetness, w.depth, seed);

    uint32_t total_w = 0u;
    for (uint32_t s = 0; s < TK_BLOOD_MAX_ACTOR_SLOTS; ++s) {
        total_w += static_cast<uint32_t>(ctx->actors[s].wounds.size());
    }
    ctx->stats.total_actor_wounds = total_w;
}

/* =========================================================================
 * Consume a Single Committed Event on Its Exact Fixed Step
 * ========================================================================= */

void emit_impact_pulse(TkBloodGoreContext *ctx, const TkBloodImpactEvent &ev, uint64_t seed) {
    /* Find inactive pulse slot or replace oldest pulse. */
    size_t slot = 0u;
    float oldest_age = -1.0f;
    bool found_free = false;
    for (size_t i = 0; i < ctx->pulses.size(); ++i) {
        if (!ctx->pulses[i].active) {
            slot = i;
            found_free = true;
            break;
        }
        if (ctx->pulses[i].age_sec > oldest_age) {
            oldest_age = ctx->pulses[i].age_sec;
            slot = i;
        }
    }
    (void)found_free;

    const Vec3 n = vnorm(make_v3(ev.normal), {0.0f, 1.0f, 0.0f});
    const Vec3 vel = make_v3(ev.relative_velocity);
    const Vec3 vel_dir = vnorm(vel, n);
    Vec3 t, b;
    build_orthonormal_basis(vel_dir, t, b);

    TkImpactPulseSnapshot &p = ctx->pulses[slot];
    p.event_id = ev.event_id;
    p.seed = seed;
    p.profile = ev.profile;
    store_v3(make_v3(ev.position), p.position);
    store_v3(n, p.normal);
    store_v3(t, p.tangent);
    p.age_sec = 0.0f;
    p.active = true;

    switch (ev.profile) {
        case TK_BLOOD_IMPACT_PROFILE_TANGENTIAL_FAN:
            p.fan_angle_rad = 0.96f; /* ~55 deg decisive directional fan */
            p.core_opacity = 0.88f;
            p.sheet_length = 0.42f * clampf(ev.severity, 0.4f, 2.0f);
            break;
        case TK_BLOOD_IMPACT_PROFILE_COMPACT_HEAVY:
            p.fan_angle_rad = 0.42f; /* ~24 deg compact dense burst */
            p.core_opacity = 0.98f;
            p.sheet_length = 0.24f * clampf(ev.severity, 0.4f, 2.0f);
            break;
        case TK_BLOOD_IMPACT_PROFILE_THIN_DRAG_STREAK:
            p.fan_angle_rad = 0.21f; /* ~12 deg slender dragging streak */
            p.core_opacity = 0.82f;
            p.sheet_length = 0.58f * clampf(ev.severity, 0.4f, 2.0f);
            break;
        case TK_BLOOD_IMPACT_PROFILE_FINISHER_GUSH:
            p.fan_angle_rad = 0.72f;
            p.core_opacity = 1.0f;
            p.sheet_length = 0.65f * clampf(ev.severity, 0.6f, 2.0f);
            break;
        default:
            p.fan_angle_rad = 0.55f;
            p.core_opacity = 0.85f;
            p.sheet_length = 0.30f;
            break;
    }
}

void consume_committed_event(TkBloodGoreContext *ctx, const TkBloodImpactEvent &ev) {
    if (!ctx->cfg.guest_blood_enabled) return;

    const uint64_t seed = (ev.seed != 0u) ? ev.seed : tk_blood_derive_event_seed(&ev);
    uint64_t rng = seed;
    const float sev = clampf(ev.severity, 0.15f, 2.0f);
    const Vec3 pos = make_v3(ev.position);
    const Vec3 norm = vnorm(make_v3(ev.normal), {0.0f, 1.0f, 0.0f});
    const Vec3 rel_vel = make_v3(ev.relative_velocity);
    const float rel_speed = vlen(rel_vel);
    const Vec3 main_dir = (rel_speed > 0.25f) ? vnorm(rel_vel * 0.75f + norm * (0.25f * rel_speed)) : norm;
    Vec3 tan_a, tan_b;
    build_orthonormal_basis(main_dir, tan_a, tan_b);

    /* 1. Immediate zero-latency contact pulse (opaque core + translucent fan sheet). */
    emit_impact_pulse(ctx, ev, seed);

    /* 2. Attach victim wound on confirmed hurt / finisher hits. */
    if (ev.victim_slot < TK_BLOOD_MAX_ACTOR_SLOTS &&
        ev.surface_part < TK_BLOOD_ACTOR_PART_COUNT &&
        (ev.confirmed_phase == TK_BLOOD_IMPACT_PHASE_CONFIRMED_HURT ||
         ev.confirmed_phase == TK_BLOOD_IMPACT_PHASE_CONFIRMED_FINISHER)) {
        attach_actor_wound(ctx, ev.victim_slot, ev.victim_spawn_gen,
                           ev.surface_part, ev.triangle_index, ev.barycentrics,
                           pos, norm, sev, ev.event_id, splitmix64_next(rng));
    }

    /* 3. Profile-specific spray emission (ribbons + core beads + stretched drops + mist). */
    uint32_t ribbon_count = 3u;
    uint32_t drop_count = 32u;
    uint32_t mist_count = 8u;
    float spread = 0.45f;
    float speed_base = std::max(2.6f, rel_speed * 0.95f);

    switch (ev.profile) {
        case TK_BLOOD_IMPACT_PROFILE_TANGENTIAL_FAN:
            ribbon_count = static_cast<uint32_t>(std::lround(4.0f * sev));
            drop_count = static_cast<uint32_t>(std::lround(44.0f * sev));
            mist_count = static_cast<uint32_t>(std::lround(10.0f * sev));
            spread = 0.62f;
            speed_base = std::max(3.6f, rel_speed * 1.15f);
            break;
        case TK_BLOOD_IMPACT_PROFILE_COMPACT_HEAVY:
            ribbon_count = static_cast<uint32_t>(std::lround(3.0f * sev));
            drop_count = static_cast<uint32_t>(std::lround(38.0f * sev));
            mist_count = static_cast<uint32_t>(std::lround(6.0f * sev));
            spread = 0.28f;
            speed_base = std::max(2.2f, rel_speed * 0.85f);
            break;
        case TK_BLOOD_IMPACT_PROFILE_THIN_DRAG_STREAK:
            ribbon_count = static_cast<uint32_t>(std::lround(2.0f * sev));
            drop_count = static_cast<uint32_t>(std::lround(24.0f * sev));
            mist_count = 4u;
            spread = 0.14f;
            speed_base = std::max(4.0f, rel_speed * 1.25f);
            break;
        case TK_BLOOD_IMPACT_PROFILE_FINISHER_GUSH:
            ribbon_count = static_cast<uint32_t>(std::lround(10.0f * sev));
            drop_count = static_cast<uint32_t>(std::lround(160.0f * sev));
            mist_count = static_cast<uint32_t>(std::lround(32.0f * sev));
            spread = 0.55f;
            speed_base = std::max(4.4f, rel_speed * 1.20f);
            break;
        default:
            ribbon_count = 1u;
            drop_count = 12u;
            mist_count = 2u;
            spread = 0.35f;
            break;
    }

    const uint32_t owner_slot = (ev.victim_slot < TK_BLOOD_MAX_ACTOR_SLOTS) ? ev.victim_slot : 0u;
    const bool from_fin = ev.is_finisher || (ev.confirmed_phase == TK_BLOOD_IMPACT_PHASE_CONFIRMED_FINISHER);

    for (uint32_t i = 0; i < ribbon_count; ++i) {
        const float a = rng_signed(rng) * spread;
        const float b = rng_signed(rng) * spread * 0.7f;
        const Vec3 dir = vnorm(main_dir + tan_a * a + tan_b * b);
        const float spd = speed_base * (0.75f + 0.55f * rng_unit(rng));
        const float head_r = 0.016f + 0.014f * sev * rng_unit(rng);
        spawn_ribbon(ctx, pos, dir * spd, head_r, 1.9f + 0.6f * rng_unit(rng),
                     owner_slot, from_fin, splitmix64_next(rng));
    }

    for (uint32_t i = 0; i < drop_count; ++i) {
        const float a = rng_signed(rng) * spread;
        const float b = rng_signed(rng) * spread;
        const Vec3 dir = vnorm(main_dir + tan_a * a + tan_b * b);
        const float spd = speed_base * (0.45f + 0.95f * rng_unit(rng));
        const TkDropKind kind = (i % 6u == 0u) ? TK_DROP_KIND_CORE_BEAD
                              : ((i % 4u == 0u) ? TK_DROP_KIND_SATELLITE_SPECK : TK_DROP_KIND_STRETCHED_DROP);
        const float rad = (kind == TK_DROP_KIND_CORE_BEAD) ? (0.014f + 0.008f * rng_unit(rng))
                        : ((kind == TK_DROP_KIND_SATELLITE_SPECK) ? (0.004f + 0.003f * rng_unit(rng))
                                                                  : (0.008f + 0.006f * rng_unit(rng)));
        const float vol = (kind == TK_DROP_KIND_CORE_BEAD) ? 0.075f
                        : ((kind == TK_DROP_KIND_SATELLITE_SPECK) ? 0.018f : 0.040f);
        spawn_drop(ctx, pos, dir * spd, rad, vol, kind, owner_slot, from_fin, splitmix64_next(rng));
    }

    for (uint32_t i = 0; i < mist_count; ++i) {
        const float a = rng_signed(rng) * spread * 1.4f;
        const float b = rng_signed(rng) * spread * 1.4f;
        const Vec3 dir = vnorm(main_dir + tan_a * a + tan_b * b);
        const float spd = speed_base * (0.20f + 0.35f * rng_unit(rng));
        spawn_drop(ctx, pos, dir * spd, 0.022f, 0.006f, TK_DROP_KIND_FINE_MIST,
                   owner_slot, from_fin, splitmix64_next(rng));
    }

    ctx->stats.events_consumed++;
}

/* =========================================================================
 * Fixed-Step Simulation Subsystems (1/120 s)
 * ========================================================================= */

void step_pulses(TkBloodGoreContext *ctx, float dt) {
    uint32_t live = 0u;
    for (auto &p : ctx->pulses) {
        if (!p.active) continue;
        p.age_sec += dt;
        if (p.age_sec >= 0.085f) {
            p.active = false;
        } else {
            live++;
        }
    }
    ctx->stats.active_impact_pulses = live;
}

void step_ribbons(TkBloodGoreContext *ctx, float dt) {
    uint32_t live = 0u;
    for (auto &r : ctx->ribbons) {
        if (!r.active) continue;
        r.age += dt;

        float total_len = 0.0f;
        for (uint32_t n = 0; n < r.node_count; ++n) {
            r.prev_nodes[n] = r.nodes[n];
            r.vel[n].y += kGravityY * dt;
            r.vel[n] = r.vel[n] * std::max(0.0f, 1.0f - kDropDragCoeff * 0.8f * dt);
            r.nodes[n] = r.nodes[n] + r.vel[n] * dt;
            if (n > 0u) {
                total_len += vlen(r.nodes[n] - r.nodes[n - 1u]);
            }
        }
        const float rest_total = std::max(1e-4f, r.rest_seg_len * static_cast<float>(r.node_count - 1u));
        r.tension_ratio = total_len / rest_total;

        if (r.tension_ratio >= r.tension_limit || r.age >= r.max_age) {
            /* Tension / lifetime breakup into stretched droplets along the ribbon spine! */
            uint64_t rng = r.seed ^ (ctx->sim_step * 0x9E3779B97F4A7C15ULL);
            for (uint32_t n = 0; n < r.node_count; n += 2u) {
                const Vec3 jitter{rng_signed(rng) * 0.35f, rng_signed(rng) * 0.25f, rng_signed(rng) * 0.35f};
                spawn_drop(ctx, r.nodes[n], r.vel[n] + jitter,
                           mixf(r.head_radius, r.tail_radius, static_cast<float>(n) / static_cast<float>(r.node_count)),
                           0.035f, TK_DROP_KIND_STRETCHED_DROP, r.owner_slot, r.from_finisher, splitmix64_next(rng));
            }
            r.active = false;
            ctx->stats.ribbons_broken_by_tension++;
            continue;
        }
        live++;
    }
    ctx->stats.active_ribbons = live;
}

void step_drops(TkBloodGoreContext *ctx, float dt) {
    uint32_t live = 0u;
    const uint32_t cap = ctx->stats.active_drops ? ctx->cfg.max_drops : 0u;      /* with none in the air the pool is not walked: a megabyte, twice a picture */
    struct PendingRicochet {
        Vec3 pos;
        Vec3 vel;
        float volume;
        uint32_t owner_slot;
        bool from_finisher;
        uint64_t seed;
    };
    std::vector<PendingRicochet> ricochets;

    for (uint32_t i = 0; i < cap; ++i) {
        auto &d = ctx->drops[i];
        if (!d.active) continue;

        d.age += dt;
        if (d.age >= d.max_age) {
            d.active = false;
            continue;
        }

        const Vec3 p0 = d.pos;
        d.prev_pos = p0;

        /* Integrate velocity (gravity + drag) & proposed position p1. */
        if (d.kind == TK_DROP_KIND_FINE_MIST) {
            d.vel.y += kGravityY * 0.12f * dt;
            d.vel = d.vel * std::max(0.0f, 1.0f - 4.2f * dt);
        } else {
            d.vel.y += kGravityY * dt;
            d.vel = d.vel * std::max(0.0f, 1.0f - kDropDragCoeff * dt);
        }
        const Vec3 p1 = p0 + d.vel * dt;
        d.spin_angle += d.spin_vel * dt;
        d.stretch = 1.0f + clampf(vlen(d.vel) * 0.35f, 0.0f, 3.8f);

        /* Swept segment collision against arena triangles (skipping grate openings!) + limb proxies. */
        float best_t = 2.0f;
        bool hit_world = false;
        bool hit_limb = false;
        size_t best_tri_idx = 0u;
        size_t best_limb_idx = 0u;
        Vec3 best_pos{};
        Vec3 best_norm{0.0f, 1.0f, 0.0f};

        for (size_t ti = 0; ti < ctx->collision_tris.size(); ++ti) {
            float t = 0.0f;
            Vec3 hp, hn;
            bool grate_gap = false;
            if (intersect_segment_triangle(p0, p1, ctx->collision_tris[ti], t, hp, hn, grate_gap)) {
                if (t < best_t) {
                    best_t = t;
                    best_pos = hp;
                    best_norm = hn;
                    best_tri_idx = ti;
                    hit_world = true;
                    hit_limb = false;
                }
            } else if (grate_gap) {
                ctx->stats.grate_openings_passed++;
            }
        }

        if (d.kind != TK_DROP_KIND_FINE_MIST) {
            for (size_t li = 0; li < ctx->limb_proxies.size(); ++li) {
                float t = 0.0f;
                Vec3 hp, hn;
                if (intersect_segment_capsule(p0, p1, ctx->limb_proxies[li], t, hp, hn)) {
                    if (t < best_t) {
                        best_t = t;
                        best_pos = hp;
                        best_norm = hn;
                        best_limb_idx = li;
                        hit_limb = true;
                        hit_world = false;
                    }
                }
            }
        }

        if (hit_limb) {
            const auto &lp = ctx->limb_proxies[best_limb_idx];
            const float bary[3] = {0.34f, 0.33f, 0.33f};
            attach_actor_wound(ctx, lp.actor_slot, lp.spawn_gen, lp.part_id, 0u, bary,
                               best_pos, best_norm, 0.45f, 0u, d.seed ^ 0xA5A5u);
            d.active = false;
            continue;
        }

        if (hit_world) {
            if (d.kind != TK_DROP_KIND_FINE_MIST) {
                const auto &ct = ctx->collision_tris[best_tri_idx];
                const float speed = vlen(d.vel);
                const float cos_inc = std::fabs(vdot(vnorm(d.vel, best_norm), best_norm));

                /* Stamp receiver/normal/face-group clipped surface mark. */
                stamp_surface_splatter(ctx, ct.tri.receiver_id, ct.tri.face_group_id,
                                       ct.tri.surface_kind, best_pos, best_norm, d.vel,
                                       d.volume, ct.tri.grout_spacing_u, ct.tri.grout_spacing_v,
                                       ct.tri.ledge_mask, d.seed);

                /* High-speed impact emits 1-2 secondary satellite ricochet specks (only if not under pressure). */
                if (d.kind == TK_DROP_KIND_CORE_BEAD && speed > 3.2f &&
                    ctx->stats.pressure_level < TK_PRESSURE_REDUCE_SATELLITES) {
                    uint64_t rng = d.seed ^ 0x55AA1234ULL;
                    const Vec3 refl = d.vel - best_norm * (2.0f * vdot(d.vel, best_norm));
                    const Vec3 sec_v = (refl * (0.28f + 0.18f * (1.0f - cos_inc))) +
                                       best_norm * (0.45f * speed * 0.2f);
                    ricochets.push_back({best_pos + best_norm * 0.008f, sec_v, d.volume * 0.25f,
                                         d.owner_slot, d.from_finisher, splitmix64_next(rng)});
                }
            }
            d.active = false;
            continue;
        }

        d.pos = p1;
        live++;
    }

    ctx->stats.active_drops = live;
    for (const auto &rc : ricochets) {
        spawn_drop(ctx, rc.pos, rc.vel, 0.0045f, rc.volume,
                   TK_DROP_KIND_SATELLITE_SPECK, rc.owner_slot, rc.from_finisher, rc.seed);
    }
    ctx->stats.tlas_droplet_count = 0u; /* Hard invariant: airborne drops NEVER enter TLAS! */
}

void step_fragments(TkBloodGoreContext *ctx, float dt) {
    uint32_t live = 0u;
    const uint32_t cap = ctx->cfg.max_fragments;

    for (uint32_t i = 0; i < cap; ++i) {
        auto &f = ctx->fragments[i];
        if (!f.active) continue;

        f.age += dt;
        if (f.age >= f.max_age) {
            f.active = false;
            continue;
        }

        f.prev_pos = f.pos;
        f.prev_rot = f.rot;

        if (!f.sleeping) {
            f.vel.y += kGravityY * dt;
            const Vec3 p0 = f.pos;
            const Vec3 p1 = p0 + f.vel * dt;

            /* Integrate quaternion tumble from angular velocity. */
            const Quat omega{0.0f, f.ang_vel.x, f.ang_vel.y, f.ang_vel.z};
            const Quat dq = quat_mul(omega, f.rot);
            f.rot = quat_norm({f.rot.w + 0.5f * dt * dq.w,
                               f.rot.x + 0.5f * dt * dq.x,
                               f.rot.y + 0.5f * dt * dq.y,
                               f.rot.z + 0.5f * dt * dq.z});

            /* Swept arena floor/wall bounce with damping and sleep threshold. */
            float best_t = 2.0f;
            Vec3 hp{}, hn{0.0f, 1.0f, 0.0f};
            size_t best_tri = 0u;
            bool hit = false;
            for (size_t ti = 0; ti < ctx->collision_tris.size(); ++ti) {
                float t = 0.0f;
                Vec3 thp, thn;
                bool grate_gap = false;
                if (intersect_segment_triangle(p0, p1, ctx->collision_tris[ti], t, thp, thn, grate_gap)) {
                    if (t < best_t) {
                        best_t = t;
                        hp = thp;
                        hn = thn;
                        best_tri = ti;
                        hit = true;
                    }
                }
            }

            if (hit) {
                f.pos = hp + hn * (f.radius * 0.5f);
                const float vn = vdot(f.vel, hn);
                if (vn < 0.0f) {
                    const Vec3 vt = f.vel - hn * vn;
                    f.vel = vt * 0.58f - hn * (vn * 0.25f);
                    f.ang_vel = f.ang_vel * 0.55f;
                    const auto &ct = ctx->collision_tris[best_tri];
                    stamp_surface_splatter(ctx, ct.tri.receiver_id, ct.tri.face_group_id,
                                           ct.tri.surface_kind, hp, hn, f.vel, 0.06f,
                                           ct.tri.grout_spacing_u, ct.tri.grout_spacing_v,
                                           ct.tri.ledge_mask, f.seed ^ ctx->sim_step);
                }
                if (vlen(f.vel) < 0.18f && vlen(f.ang_vel) < 0.35f) {
                    f.vel = {0.0f, 0.0f, 0.0f};
                    f.ang_vel = {0.0f, 0.0f, 0.0f};
                    f.sleeping = true;
                }
            } else {
                f.pos = p1;
            }
        }
        live++;
    }
    ctx->stats.active_fragments = live;
}

/* =========================================================================
 * Sparse Active-Tile Thin-Film Fluid Update (Mass-Conserving Finite Volume)
 * ========================================================================= */

void step_thin_film_tiles(TkBloodGoreContext *ctx, float dt) {
    const float gloss_mult = (ctx->stats.pressure_level >= TK_PRESSURE_REDUCE_OLD_GLOSS) ? 2.5f : 1.0f;
    const float gloss_decay = std::exp(-dt * gloss_mult / std::max(0.25f, ctx->cfg.gloss_dry_tau_sec));
    const float pigment_decay = std::exp(-dt / std::max(10.0f, ctx->cfg.pigment_fade_tau_sec));
    uint32_t wet_count = 0u;

    for (uint32_t ti = 0; ti < TK_BLOOD_MAX_STAIN_TILES; ++ti) {
        auto &tile = ctx->stain_tiles[ti];
        if (!tile.in_use || !tile.is_active_wet) continue;

        const SurfaceFluidParams fp = get_surface_fluid_params(tile.surface_kind);
        const Vec3 g_world{0.0f, kGravityY, 0.0f};
        const float g_u = vdot(g_world, tile.tangent_u);
        const float g_v = vdot(g_world, tile.tangent_v);

        /* Prepare double-buffered cells preserving exact thickness before flux exchange. */
        for (uint32_t i = 0; i < TK_BLOOD_TILE_CELLS; ++i) {
            tile.scratch[i] = tile.cells[i];
        }

        /* Step 1: Compute conservative finite-volume fluxes from each cell. */
        float flux_l[TK_BLOOD_TILE_CELLS] = {};
        float flux_r[TK_BLOOD_TILE_CELLS] = {};
        float flux_d[TK_BLOOD_TILE_CELLS] = {};
        float flux_u[TK_BLOOD_TILE_CELLS] = {};

        for (uint32_t y = 0; y < TK_BLOOD_TILE_DIM; ++y) {
            for (uint32_t x = 0; x < TK_BLOOD_TILE_DIM; ++x) {
                const uint32_t idx = y * TK_BLOOD_TILE_DIM + x;
                const auto &c = tile.cells[idx];
                const float h = c.thickness;

                /* Capillary thin-edge pinning: fluid below pin_thickness stops flowing! */
                const float excess = h - fp.pin_thickness;
                if (excess <= 1e-6f) {
                    tile.scratch[idx].vx = 0.0f;
                    tile.scratch[idx].vy = 0.0f;
                    continue;
                }

                /* Grout / bar seam channel bias. */
                float bias_u = 1.0f;
                float bias_v = 1.0f;
                if (tile.grout_spacing_u > 1e-3f) {
                    const float pos_u = (static_cast<float>(x) + 0.5f) * TK_BLOOD_TILE_TEXEL_SIZE_M;
                    const float rem = std::fabs(pos_u - std::round(pos_u / tile.grout_spacing_u) * tile.grout_spacing_u);
                    if (rem <= TK_BLOOD_TILE_TEXEL_SIZE_M * 0.55f) {
                        /* Inside a vertical grout groove -> accelerates V flow, dampens cross-groove U. */
                        bias_v += fp.grout_channel_bias;
                        bias_u *= 0.45f;
                    }
                }
                if (tile.grout_spacing_v > 1e-3f) {
                    const float pos_v = (static_cast<float>(y) + 0.5f) * TK_BLOOD_TILE_TEXEL_SIZE_M;
                    const float rem = std::fabs(pos_v - std::round(pos_v / tile.grout_spacing_v) * tile.grout_spacing_v);
                    if (rem <= TK_BLOOD_TILE_TEXEL_SIZE_M * 0.55f) {
                        bias_u += fp.grout_channel_bias;
                        bias_v *= 0.45f;
                    }
                }
                if (tile.surface_kind == TK_SURFACE_GRATE_BAR ||
                    tile.surface_kind == TK_SURFACE_PERFORATED_GRATE) {
                    bias_u *= 0.25f;
                    bias_v *= 1.45f;
                }

                /* Update tangent-space velocity under projected gravity & viscous drag. */
                const float damp = std::exp(-fp.friction * dt);
                const float vx = clampf((c.vx + g_u * 0.55f * bias_u * dt) * damp, -1.8f, 1.8f);
                const float vy = clampf((c.vy + g_v * 0.55f * bias_v * dt) * damp, -1.8f, 1.8f);
                tile.scratch[idx].vx = vx;
                tile.scratch[idx].vy = vy;

                /* Advective + hydrostatic height-gradient outgoing fluxes (non-negative). */
                const float inv_dx = dt / TK_BLOOD_TILE_TEXEL_SIZE_M;
                const float k_hydro = 0.08f * dt;

                const float h_l = (x > 0u) ? tile.cells[idx - 1u].thickness : h;
                const float h_r = (x + 1u < TK_BLOOD_TILE_DIM) ? tile.cells[idx + 1u].thickness : h;
                const float h_d = (y > 0u) ? tile.cells[idx - TK_BLOOD_TILE_DIM].thickness : h;
                const float h_u = (y + 1u < TK_BLOOD_TILE_DIM) ? tile.cells[idx + TK_BLOOD_TILE_DIM].thickness : h;

                float fl = (std::max(0.0f, -vx) * inv_dx + k_hydro * std::max(0.0f, h - h_l)) * excess * bias_u;
                float fr = (std::max(0.0f,  vx) * inv_dx + k_hydro * std::max(0.0f, h - h_r)) * excess * bias_u;
                float fd = (std::max(0.0f, -vy) * inv_dx + k_hydro * std::max(0.0f, h - h_d)) * excess * bias_v;
                float fu = (std::max(0.0f,  vy) * inv_dx + k_hydro * std::max(0.0f, h - h_u)) * excess * bias_v;

                /* Boundary condition: no-flux unless edge is an open ledge! */
                if (x == 0u && ((tile.ledge_mask & 1u) == 0u)) fl = 0.0f;
                if (x + 1u == TK_BLOOD_TILE_DIM && ((tile.ledge_mask & 2u) == 0u)) fr = 0.0f;
                if (y == 0u && ((tile.ledge_mask & 4u) == 0u)) fd = 0.0f;
                if (y + 1u == TK_BLOOD_TILE_DIM && ((tile.ledge_mask & 8u) == 0u)) fu = 0.0f;

                /* Conservative flux clamp: outgoing volume can NEVER exceed available excess! */
                const float sum_out = fl + fr + fd + fu;
                const float max_out = excess * 0.75f;
                if (sum_out > max_out && sum_out > 1e-8f) {
                    const float scale = max_out / sum_out;
                    fl *= scale;
                    fr *= scale;
                    fd *= scale;
                    fu *= scale;
                }

                flux_l[idx] = fl;
                flux_r[idx] = fr;
                flux_d[idx] = fd;
                flux_u[idx] = fu;
            }
        }

        /* Step 2: Apply exact conservative mass exchange + open ledge drip detachment + dual-rate drying. */
        bool still_active = false;
        for (uint32_t y = 0; y < TK_BLOOD_TILE_DIM; ++y) {
            for (uint32_t x = 0; x < TK_BLOOD_TILE_DIM; ++x) {
                const uint32_t idx = y * TK_BLOOD_TILE_DIM + x;
                const float out_total = flux_l[idx] + flux_r[idx] + flux_d[idx] + flux_u[idx];
                float in_total = 0.0f;

                if (x + 1u < TK_BLOOD_TILE_DIM) in_total += flux_l[idx + 1u];
                if (x > 0u)                     in_total += flux_r[idx - 1u];
                if (y + 1u < TK_BLOOD_TILE_DIM) in_total += flux_d[idx + TK_BLOOD_TILE_DIM];
                if (y > 0u)                     in_total += flux_u[idx - TK_BLOOD_TILE_DIM];

                /* Accumulate open-ledge outflow into meniscus buffers (exact conservation!). */
                if (x == 0u && flux_l[idx] > 0.0f) tile.ledge_meniscus[0] += flux_l[idx];
                if (x + 1u == TK_BLOOD_TILE_DIM && flux_r[idx] > 0.0f) tile.ledge_meniscus[1] += flux_r[idx];
                if (y == 0u && flux_d[idx] > 0.0f) tile.ledge_meniscus[2] += flux_d[idx];
                if (y + 1u == TK_BLOOD_TILE_DIM && flux_u[idx] > 0.0f) tile.ledge_meniscus[3] += flux_u[idx];

                auto &dst = tile.scratch[idx];
                dst.thickness = std::max(0.0f, tile.cells[idx].thickness - out_total + in_total);

                /* Advect wetness into newly wetted cells. */
                if (in_total > 1e-6f) {
                    dst.wetness_gloss = std::min(1.0f, std::max(dst.wetness_gloss, clampf(in_total * 24.0f, 0.35f, 1.0f)));
                    dst.age *= 0.7f;
                }

                /* Convert mobile thickness into dried film mass slowly (conserves mobile + dried EXACTLY!). */
                if (dst.thickness > 1e-6f) {
                    const float dry_delta = std::min(dst.thickness, dst.thickness * (dt / fp.soak_tau_sec));
                    dst.thickness -= dry_delta;
                    dst.dried_mass += dry_delta;
                }

                const float total_mass = dst.thickness + dst.dried_mass;
                if (total_mass > 1e-6f) {
                    dst.age += dt;
                    /* Gloss dries FAST (exp(-dt/tau_gloss)), while dark-red pigment persists LONG! */
                    dst.wetness_gloss *= gloss_decay;
                    const float target_pigment = clampf(total_mass * 6.0f, 0.0f, 1.0f);
                    dst.pigment = std::max(dst.pigment * pigment_decay, target_pigment);
                    dst.roughness = mixf(fp.dry_roughness, 0.075f, clampf(dst.wetness_gloss, 0.0f, 1.0f));
                }

                if (dst.thickness > fp.pin_thickness * 0.25f || dst.wetness_gloss > 0.015f) {
                    still_active = true;
                }
            }
        }

        tile.cells = tile.scratch;

        /* Detach airborne ledge drips whenever meniscus reaches droplet detachment threshold. */
        for (int e = 0; e < 4; ++e) {
            while (tile.ledge_meniscus[e] >= kLedgeDripVolume) {
                tile.ledge_meniscus[e] -= kLedgeDripVolume;
                ctx->total_ledge_dripped_volume += static_cast<double>(kLedgeDripVolume);

                float u_off = 0.5f * kTileSizeM;
                float v_off = 0.5f * kTileSizeM;
                if (e == 0) u_off = 0.0f;
                else if (e == 1) u_off = kTileSizeM;
                else if (e == 2) v_off = 0.0f;
                else v_off = kTileSizeM;

                const Vec3 drip_pos = tile.origin + tile.tangent_u * u_off + tile.tangent_v * v_off + tile.normal * 0.01f;
                const uint64_t drip_seed = (ctx->sim_step << 16) ^ (static_cast<uint64_t>(ti) << 4) ^ static_cast<uint64_t>(e);
                spawn_drop(ctx, drip_pos, {0.0f, -0.35f, 0.0f}, 0.007f, kLedgeDripVolume,
                           TK_DROP_KIND_LEDGE_DRIP, 0u, false, drip_seed);
                ctx->stats.ledge_drips_spawned++;
                still_active = true;
            }
        }

        tile.is_active_wet = still_active;
        if (still_active) wet_count++;
    }

    ctx->stats.active_wet_tiles = wet_count;
}

/* Advect actor wound drips in posed space and decay wound gloss ahead of pigment. */
void step_actor_wounds(TkBloodGoreContext *ctx, float dt) {
    const float gloss_decay = std::exp(-dt / std::max(0.25f, ctx->cfg.gloss_dry_tau_sec));
    const Vec3 g_world{0.0f, -1.0f, 0.0f};

    for (uint32_t s = 0; s < TK_BLOOD_MAX_ACTOR_SLOTS; ++s) {
        auto &actor = ctx->actors[s];
        if (!actor.registered || actor.wounds.empty()) continue;

        for (auto &w : actor.wounds) {
            w.age_sec += dt;
            w.wetness *= gloss_decay;

            /* Posed-space drip advection for fresh wet wounds. */
            if (w.wetness > 0.25f && w.part_id < TK_BLOOD_ACTOR_PART_COUNT && (ctx->sim_step % 6u == 0u)) {
                const TkTransform3D &bone_xf = actor.bone_poses[w.part_id];
                const Vec3 g_local = inverse_transform_normal(bone_xf, g_world);
                const float drip_v = clampf(w.aux_uv[1] + g_local.y * 0.0018f * w.wetness, 0.0f, 1.0f);
                TkPartUvRect rect{};
                if (tk_blood_get_part_uv_rect(w.part_id, &rect)) {
                    if (drip_v >= rect.v_min && drip_v <= rect.v_max) {
                        paint_actor_damage_disk(ctx, s, w.part_id, w.aux_uv[0], drip_v,
                                                w.radius * 0.35f, w.pigment * 0.25f, w.wetness * 0.8f,
                                                w.depth * 0.1f, w.source_event_id ^ ctx->sim_step);
                    } else if (drip_v < rect.v_min) {
                        /* Seam adjacency transfer to downstream connected limb! */
                        const int next_part = get_downstream_part_id(w.part_id);
                        if (next_part >= 0) {
                            TkPartUvRect next_rect{};
                            if (tk_blood_get_part_uv_rect(static_cast<uint32_t>(next_part), &next_rect)) {
                                const float nu = mixf(next_rect.u_min, next_rect.u_max, 0.5f);
                                const float nv = next_rect.v_max - 0.008f;
                                paint_actor_damage_disk(ctx, s, static_cast<uint32_t>(next_part), nu, nv,
                                                        w.radius * 0.30f, w.pigment * 0.18f, w.wetness * 0.6f,
                                                        0.05f, w.source_event_id ^ ctx->sim_step);
                            }
                        }
                    }
                }
            }
        }
    }
}

void consume_events_up_to_step(TkBloodGoreContext *ctx, uint64_t step) {
    if (ctx->pending_events.empty()) return;

    /* Sort pending queue deterministically by (sim_step, sequence, event_id). */
    std::stable_sort(ctx->pending_events.begin(), ctx->pending_events.end(),
                     [](const PendingEventEntry &a, const PendingEventEntry &b) {
                         if (a.sim_step != b.sim_step) return a.sim_step < b.sim_step;
                         if (a.ev.sequence != b.ev.sequence) return a.ev.sequence < b.ev.sequence;
                         return a.event_id < b.event_id;
                     });

    size_t consumed = 0u;
    while (consumed < ctx->pending_events.size() &&
           ctx->pending_events[consumed].sim_step <= step) {
        consume_committed_event(ctx, ctx->pending_events[consumed].ev);
        consumed++;
    }
    if (consumed > 0u) {
        ctx->pending_events.erase(ctx->pending_events.begin(),
                                  ctx->pending_events.begin() + static_cast<ptrdiff_t>(consumed));
    }
}

void execute_one_fixed_step(TkBloodGoreContext *ctx) {
    constexpr float dt = TK_BLOOD_SIM_DT_SEC;
    step_pulses(ctx, dt);
    step_ribbons(ctx, dt);
    step_drops(ctx, dt);
    step_fragments(ctx, dt);
    step_thin_film_tiles(ctx, dt);
    step_actor_wounds(ctx, dt);

    ctx->sim_step++;
    ctx->stats.sim_step = ctx->sim_step;
    consume_events_up_to_step(ctx, ctx->sim_step);
}

uint64_t compute_checkpoint_checksum(const TkBloodCheckpoint *cp) {
    uint64_t h = fnv1a_init();
    fnv1a_mix_u32(h, cp->magic);
    fnv1a_mix_u32(h, cp->version);
    fnv1a_mix_u64(h, cp->match_epoch);
    fnv1a_mix_u64(h, cp->sim_step);
    fnv1a_mix_u64(h, cp->last_guest_time_ns);
    fnv1a_mix_u32(h, cp->guest_blood_enabled ? 1u : 0u);
    fnv1a_mix_u32(h, cp->event_count);
    const uint32_t cnt = std::min(cp->event_count, TK_BLOOD_CHECKPOINT_MAX_EVENTS);
    for (uint32_t i = 0; i < cnt; ++i) {
        fnv1a_mix_bytes(h, &cp->events[i], sizeof(TkBloodImpactEvent));
    }
    return h;
}

} /* namespace */

/* =========================================================================
 * Public API Implementation
 * ========================================================================= */

extern "C" {

void tk_blood_default_config(TkBloodConfig *cfg) {
    if (!cfg) return;
    cfg->guest_blood_enabled = true;
    cfg->reduced_flashes = false;
    cfg->lens_splatter_enabled = false; /* Strictly OFF by default (remaster.md M9.1) */
    cfg->max_drops = TK_BLOOD_MAX_DROPS;
    cfg->max_ribbons = TK_BLOOD_MAX_RIBBONS;
    cfg->max_fragments = TK_BLOOD_MAX_FRAGMENTS;
    cfg->gloss_dry_tau_sec = 5.5f;
    cfg->pigment_fade_tau_sec = 600.0f;
}

TkBloodGoreContext *tk_blood_create(const TkBloodConfig *cfg) {
    auto *ctx = new TkBloodGoreContext();
    tk_blood_default_config(&ctx->cfg);
    if (cfg) {
        ctx->cfg = *cfg;
        ctx->cfg.max_drops = std::min(ctx->cfg.max_drops, TK_BLOOD_MAX_DROPS);
        ctx->cfg.max_ribbons = std::min(ctx->cfg.max_ribbons, TK_BLOOD_MAX_RIBBONS);
        ctx->cfg.max_fragments = std::min(ctx->cfg.max_fragments, TK_BLOOD_MAX_FRAGMENTS);
        if (ctx->cfg.gloss_dry_tau_sec < 0.25f) ctx->cfg.gloss_dry_tau_sec = 5.5f;
        if (ctx->cfg.pigment_fade_tau_sec < 10.0f) ctx->cfg.pigment_fade_tau_sec = 600.0f;
    }

    /* Preallocate all fixed-budget pools once (0 dynamic growth under stress!). */
    ctx->drops.resize(TK_BLOOD_MAX_DROPS);
    ctx->ribbons.resize(TK_BLOOD_MAX_RIBBONS);
    ctx->fragments.resize(TK_BLOOD_MAX_FRAGMENTS);
    ctx->pulses.resize(TK_BLOOD_MAX_IMPACT_PULSES);
    ctx->stain_tiles.resize(TK_BLOOD_MAX_STAIN_TILES);
    ctx->actor_damage_rgba8.assign(TK_BLOOD_TOTAL_ACTOR_MAP_BYTES, 0u);

    for (uint32_t s = 0; s < TK_BLOOD_MAX_ACTOR_SLOTS; ++s) {
        ctx->actors[s].actor_slot = s;
        for (uint32_t p = 0; p < TK_BLOOD_ACTOR_PART_COUNT; ++p) {
            ctx->actors[s].bone_poses[p] = make_identity_transform();
        }
        clear_actor_damage_slot(ctx, s);
    }

    init_default_finisher_beats(ctx);

    ctx->stats.match_epoch = ctx->match_epoch;
    ctx->stats.guest_blood_enabled = ctx->cfg.guest_blood_enabled;
    ctx->stats.actor_damage_map_bytes = ctx->actor_damage_rgba8.size();
    ctx->stats.fixed_pool_bytes_allocated =
        ctx->drops.size() * sizeof(InternalDrop) +
        ctx->ribbons.size() * sizeof(InternalRibbon) +
        ctx->fragments.size() * sizeof(InternalFragment) +
        ctx->pulses.size() * sizeof(TkImpactPulseSnapshot) +
        ctx->stain_tiles.size() * sizeof(InternalStainTile) +
        ctx->actor_damage_rgba8.size();

    return ctx;
}

void tk_blood_destroy(TkBloodGoreContext *ctx) {
    delete ctx;
}

void tk_blood_set_guest_blood_enabled(TkBloodGoreContext *ctx, bool enabled) {
    if (!ctx) return;
    ctx->cfg.guest_blood_enabled = enabled;
    ctx->stats.guest_blood_enabled = enabled;
    if (!enabled) {
        /* Immediately stop emission and clear 100% of added wounds, spray, stains, trails, reflections. */
        ctx->pending_events.clear();
        clear_all_visual_blood(ctx);
        ctx->temporal_history_reset_pending = true;
    }
}

bool tk_blood_is_guest_blood_enabled(const TkBloodGoreContext *ctx) {
    return ctx ? ctx->cfg.guest_blood_enabled : false;
}

void tk_blood_set_frozen(TkBloodGoreContext *ctx, bool hit_stop, bool paused) {
    if (!ctx) return;
    ctx->hit_stop = hit_stop;
    ctx->paused = paused;
    ctx->stats.frozen = (hit_stop || paused);
}

uint64_t tk_blood_derive_event_id(const TkBloodImpactEvent *ev) {
    if (!ev) return 0u;
    uint64_t h = fnv1a_init();
    fnv1a_mix_u64(h, ev->match_epoch);
    fnv1a_mix_u64(h, ev->guest_tick);
    fnv1a_mix_u64(h, guest_time_ns_to_step(ev->guest_time_ns, nullptr));
    fnv1a_mix_u32(h, ev->sequence);
    fnv1a_mix_u32(h, ev->victim_slot);
    fnv1a_mix_u32(h, ev->victim_spawn_gen);
    fnv1a_mix_u32(h, ev->move_id);
    fnv1a_mix_u32(h, static_cast<uint32_t>(ev->confirmed_phase));
    fnv1a_mix_u32(h, ev->is_finisher ? 1u : 0u);
    fnv1a_mix_u32(h, ev->overlay_gen);
    fnv1a_mix_u32(h, ev->finisher_beat_id);
    return (h == 0u) ? 1u : h;
}

uint64_t tk_blood_derive_event_seed(const TkBloodImpactEvent *ev) {
    if (!ev) return 0u;
    uint64_t h = tk_blood_derive_event_id(ev);
    fnv1a_mix_u32(h, ev->attacker_slot);
    fnv1a_mix_u32(h, ev->attacker_spawn_gen);
    fnv1a_mix_u32(h, ev->surface_part);
    fnv1a_mix_u32(h, ev->triangle_index);
    fnv1a_mix_u32(h, static_cast<uint32_t>(std::lround(ev->position[0] * 1000.0f)));
    fnv1a_mix_u32(h, static_cast<uint32_t>(std::lround(ev->position[1] * 1000.0f)));
    fnv1a_mix_u32(h, static_cast<uint32_t>(std::lround(ev->position[2] * 1000.0f)));
    return splitmix64_next(h);
}

TkEventSubmitResult tk_blood_submit_impact(TkBloodGoreContext *ctx, const TkBloodImpactEvent *ev) {
    if (!ctx || !ev) return TK_EVENT_REJECTED_INVALID_ARG;

    /* 1. Strict guest BLOOD = OFF gate. */
    if (!ctx->cfg.guest_blood_enabled) {
        ctx->stats.events_rejected_blood_off++;
        return TK_EVENT_REJECTED_BLOOD_OFF;
    }

    /* 2. Stale match epoch rejection (never carry over marks from previous round). */
    if (ev->match_epoch != ctx->match_epoch) {
        return TK_EVENT_REJECTED_STALE_EPOCH;
    }

    /* 3. Strict eligibility gate: never triggered by whiffs, blocks, or unproven contacts! */
    const bool phase_eligible =
        ev->confirmed_phase == TK_BLOOD_IMPACT_PHASE_CONFIRMED_HURT ||
        ev->confirmed_phase == TK_BLOOD_IMPACT_PHASE_CONFIRMED_FINISHER ||
        ev->confirmed_phase == TK_BLOOD_IMPACT_PHASE_CONFIRMED_FALL_POOL ||
        ev->confirmed_phase == TK_BLOOD_IMPACT_PHASE_CONFIRMED_STEP;

    if (!ev->eligibility_proven || !phase_eligible) {
        ctx->stats.events_rejected_ineligible++;
        if (!ev->eligibility_proven || ev->confirmed_phase == TK_BLOOD_IMPACT_PHASE_UNKNOWN) {
            ctx->stats.events_kept_native++;
        }
        return TK_EVENT_REJECTED_INELIGIBLE;
    }

    /* 4. Canonical event ID & seed derivation + deduplication ledger. */
    TkBloodImpactEvent copy = *ev;
    if (copy.event_id == 0u) copy.event_id = tk_blood_derive_event_id(&copy);
    if (copy.seed == 0u) copy.seed = tk_blood_derive_event_seed(&copy);

    if (ctx->committed_event_ids.find(copy.event_id) != ctx->committed_event_ids.end()) {
        ctx->stats.events_rejected_duplicate++;
        return TK_EVENT_REJECTED_DUPLICATE;
    }

    ctx->committed_event_ids.insert(copy.event_id);
    if (ctx->checkpoint_event_log.size() < TK_BLOOD_CHECKPOINT_MAX_EVENTS) {
        ctx->checkpoint_event_log.push_back(copy);
    }

    const uint64_t ev_step = guest_time_ns_to_step(copy.guest_time_ns, nullptr);
    ctx->pending_events.push_back(PendingEventEntry{ev_step, copy.event_id, copy});
    ctx->stats.committed_events_accepted++;

    /* If we are not frozen and the event belongs to the current already-reached step,
     * consume immediately on this contact tick (zero simulation latency!). */
    if (!ctx->hit_stop && !ctx->paused && ev_step <= ctx->sim_step) {
        consume_events_up_to_step(ctx, ctx->sim_step);
    }

    return TK_EVENT_ACCEPTED;
}

void tk_blood_advance_to_guest_time(TkBloodGoreContext *ctx, uint64_t sampled_guest_time_ns) {
    if (!ctx) return;
    ctx->stats.frozen = (ctx->hit_stop || ctx->paused);

    /* Freeze strictly on hit-stop and pause (zero stepping, zero extra drops!). */
    if (ctx->hit_stop || ctx->paused) {
        return;
    }

    /* Guard against non-monotonic timestamps without reset. */
    if (sampled_guest_time_ns < ctx->last_guest_time_ns) {
        return;
    }
    ctx->last_guest_time_ns = sampled_guest_time_ns;

    float alpha = 0.0f;
    const uint64_t target_step = guest_time_ns_to_step(sampled_guest_time_ns, &alpha);

    /* Consume any events scheduled at or before current sim_step (e.g. step 0). */
    consume_events_up_to_step(ctx, ctx->sim_step);

    /* Advance fixed 1/120 s steps up to target_step (0 steps for extra 240Hz/Uncapped presents!). */
    while (ctx->sim_step < target_step) {
        execute_one_fixed_step(ctx);
    }

    ctx->interp_alpha = clampf(alpha, 0.0f, 1.0f);
    ctx->stats.interp_alpha = ctx->interp_alpha;
    ctx->stats.sim_step = ctx->sim_step;
}

void tk_blood_notify_camera_cut(TkBloodGoreContext *ctx, uint64_t new_cut_epoch) {
    if (!ctx) return;
    ctx->cut_epoch = new_cut_epoch;
    ctx->stats.cut_epoch = new_cut_epoch;
    /* Clear image/temporal history ONLY; preserve 100% of physical stains, wounds & particles! */
    ctx->temporal_history_reset_pending = true;
    ctx->stats.temporal_history_reset_pending = true;
}

void tk_blood_reset_round(TkBloodGoreContext *ctx, uint64_t new_match_epoch, TkBloodResetReason reason) {
    (void)reason;
    if (!ctx) return;
    ctx->match_epoch = new_match_epoch;
    ctx->sim_step = 0u;
    ctx->last_guest_time_ns = 0u;
    ctx->interp_alpha = 0.0f;
    ctx->hit_stop = false;
    ctx->paused = false;
    ctx->temporal_history_reset_pending = true;

    ctx->committed_event_ids.clear();
    ctx->pending_events.clear();
    ctx->checkpoint_event_log.clear();
    ctx->triggered_finisher_beats.clear();
    clear_all_visual_blood(ctx);

    ctx->stats.match_epoch = new_match_epoch;
    ctx->stats.sim_step = 0u;
    ctx->stats.interp_alpha = 0.0f;
    ctx->stats.frozen = false;
    ctx->stats.temporal_history_reset_pending = true;
    ctx->stats.peak_drops = 0u;
    ctx->stats.peak_ribbons = 0u;
    ctx->stats.peak_fragments = 0u;
    ctx->stats.committed_events_accepted = 0u;
    ctx->stats.events_consumed = 0u;
    ctx->stats.events_rejected_ineligible = 0u;
    ctx->stats.events_rejected_duplicate = 0u;
    ctx->stats.events_rejected_blood_off = 0u;
    ctx->stats.events_kept_native = 0u;
    ctx->stats.ribbons_broken_by_tension = 0u;
    ctx->stats.ledge_drips_spawned = 0u;
    ctx->stats.grate_openings_passed = 0u;
    ctx->stats.wall_bleed_rejections = 0u;
    ctx->stats.boot_transfers_picked_up = 0u;
    ctx->stats.boot_prints_stamped = 0u;
    ctx->stats.pool_drop_degradations = 0u;
    ctx->stats.pool_ribbon_degradations = 0u;
    ctx->stats.pool_fragment_degradations = 0u;
}

bool tk_blood_export_checkpoint(const TkBloodGoreContext *ctx, TkBloodCheckpoint *out_cp) {
    if (!ctx || !out_cp) return false;
    std::memset(out_cp, 0, sizeof(*out_cp));
    out_cp->magic = TK_BLOOD_CHECKPOINT_MAGIC;
    out_cp->version = TK_BLOOD_CHECKPOINT_VERSION;
    out_cp->match_epoch = ctx->match_epoch;
    out_cp->sim_step = ctx->sim_step;
    out_cp->last_guest_time_ns = ctx->last_guest_time_ns;
    out_cp->guest_blood_enabled = ctx->cfg.guest_blood_enabled;
    const uint32_t cnt = static_cast<uint32_t>(
        std::min<size_t>(ctx->checkpoint_event_log.size(), TK_BLOOD_CHECKPOINT_MAX_EVENTS));
    out_cp->event_count = cnt;
    for (uint32_t i = 0; i < cnt; ++i) {
        out_cp->events[i] = ctx->checkpoint_event_log[i];
    }
    out_cp->checksum = compute_checkpoint_checksum(out_cp);
    return true;
}

bool tk_blood_restore_checkpoint(TkBloodGoreContext *ctx, const TkBloodCheckpoint *cp) {
    if (!ctx || !cp) return false;
    if (cp->magic != TK_BLOOD_CHECKPOINT_MAGIC ||
        cp->version != TK_BLOOD_CHECKPOINT_VERSION ||
        cp->event_count > TK_BLOOD_CHECKPOINT_MAX_EVENTS ||
        cp->checksum != compute_checkpoint_checksum(cp)) {
        /* Invalid/corrupt checkpoint: clear safely with zero residue! */
        tk_blood_reset_round(ctx, ctx->match_epoch + 1u, TK_BLOOD_RESET_CHECKPOINT_INVALID);
        return false;
    }

    tk_blood_reset_round(ctx, cp->match_epoch, TK_BLOOD_RESET_ROUND_START);
    tk_blood_set_guest_blood_enabled(ctx, cp->guest_blood_enabled);
    if (!cp->guest_blood_enabled) {
        ctx->sim_step = cp->sim_step;
        ctx->last_guest_time_ns = cp->last_guest_time_ns;
        ctx->stats.sim_step = ctx->sim_step;
        return true;
    }

    for (uint32_t i = 0; i < cp->event_count; ++i) {
        tk_blood_submit_impact(ctx, &cp->events[i]);
    }
    tk_blood_advance_to_guest_time(ctx, cp->last_guest_time_ns);
    return true;
}

/* =========================================================================
 * Arena Collision Geometry & Boot/Hand Contact Transfer
 * ========================================================================= */

void tk_blood_clear_collision_geometry(TkBloodGoreContext *ctx) {
    if (!ctx) return;
    ctx->collision_tris.clear();
}

bool tk_blood_add_collision_triangle(TkBloodGoreContext *ctx, const TkCollisionTriangle *tri) {
    if (!ctx || !tri) return false;
    const Vec3 v0 = make_v3(tri->v0);
    const Vec3 v1 = make_v3(tri->v1);
    const Vec3 v2 = make_v3(tri->v2);
    const Vec3 e1 = v1 - v0;
    const Vec3 e2 = v2 - v0;
    const Vec3 n = vcross(e1, e2);
    if (vlen_sq(n) <= 1e-10f) return false;

    InternalCollisionTri ct{};
    ct.tri = *tri;
    ct.normal = vnorm(n);
    ct.grate_u_axis = vnorm(e1, {1.0f, 0.0f, 0.0f});
    ct.tri_origin = v0;
    ctx->collision_tris.push_back(ct);
    return true;
}

bool tk_blood_set_limb_proxy(TkBloodGoreContext *ctx, const TkLimbProxy *proxy) {
    if (!ctx || !proxy) return false;
    for (auto &lp : ctx->limb_proxies) {
        if (lp.actor_slot == proxy->actor_slot && lp.part_id == proxy->part_id) {
            lp = *proxy;
            return true;
        }
    }
    ctx->limb_proxies.push_back(*proxy);
    return true;
}

bool tk_blood_notify_limb_contact(TkBloodGoreContext *ctx,
                                  uint32_t actor_slot,
                                  uint32_t spawn_gen,
                                  uint32_t part_id,
                                  const float world_pos[3],
                                  const float world_vel[3],
                                  float contact_radius,
                                  bool is_foot) {
    if (!ctx || !world_pos || !world_vel || !ctx->cfg.guest_blood_enabled) return false;
    if (actor_slot >= TK_BLOOD_MAX_ACTOR_SLOTS || part_id >= TK_BLOOD_ACTOR_PART_COUNT) return false;

    auto &actor = ctx->actors[actor_slot];
    if (!actor.registered || actor.spawn_gen != spawn_gen) return false;

    const Vec3 pos = make_v3(world_pos);
    const Vec3 vel = make_v3(world_vel);
    auto &carry = actor.limb_carry[part_id];
    const float max_carry = is_foot ? 0.14f : 0.09f;

    /* Locate any existing wet floor tile near contact point to pick up a bounded fraction. */
    float picked_up = 0.0f;
    for (uint32_t ti = 0; ti < TK_BLOOD_MAX_STAIN_TILES; ++ti) {
        auto &tile = ctx->stain_tiles[ti];
        if (!tile.in_use || tile.normal.y < 0.7f) continue;
        if (std::fabs(vdot(pos - tile.origin, tile.normal)) > 0.15f) continue;

        const float lu = vdot(pos - tile.origin, tile.tangent_u);
        const float lv = vdot(pos - tile.origin, tile.tangent_v);
        if (lu < 0.0f || lu >= kTileSizeM || lv < 0.0f || lv >= kTileSizeM) continue;

        const int cx = static_cast<int>(std::floor(lu / TK_BLOOD_TILE_TEXEL_SIZE_M));
        const int cy = static_cast<int>(std::floor(lv / TK_BLOOD_TILE_TEXEL_SIZE_M));
        const int rad = std::max(1, static_cast<int>(std::ceil(contact_radius / TK_BLOOD_TILE_TEXEL_SIZE_M)));

        for (int dy = -rad; dy <= rad; ++dy) {
            for (int dx = -rad; dx <= rad; ++dx) {
                const int x = cx + dx;
                const int y = cy + dy;
                if (x < 0 || x >= static_cast<int>(TK_BLOOD_TILE_DIM) ||
                    y < 0 || y >= static_cast<int>(TK_BLOOD_TILE_DIM)) continue;
                auto &c = tile.cells[static_cast<uint32_t>(y) * TK_BLOOD_TILE_DIM + static_cast<uint32_t>(x)];
                if (c.thickness > 0.02f && carry.carried_volume < max_carry) {
                    const float take = std::min(c.thickness * 0.25f, max_carry - carry.carried_volume);
                    c.thickness -= take;
                    carry.carried_volume += take;
                    picked_up += take;
                }
            }
        }
    }

    if (picked_up > 1e-5f) {
        ctx->total_limb_transferred_volume += static_cast<double>(picked_up);
        ctx->stats.boot_transfers_picked_up++;
        return true;
    }

    /* Otherwise, if limb carries blood, deposit a diminishing footprint / handprint onto clean floor! */
    if (carry.carried_volume > 0.008f) {
        const float deposit = carry.carried_volume * 0.42f;
        /* Find floor triangle below contact point. */
        const Vec3 p_hi = pos + Vec3{0.0f, 0.12f, 0.0f};
        const Vec3 p_lo = pos - Vec3{0.0f, 0.20f, 0.0f};
        for (const auto &ct : ctx->collision_tris) {
            float t = 0.0f;
            Vec3 hp, hn;
            bool grate_gap = false;
            if (intersect_segment_triangle(p_hi, p_lo, ct, t, hp, hn, grate_gap) && hn.y > 0.7f) {
                carry.carried_volume -= deposit;
                /* Net mass stays conserved: deduct from limb_transferred as it returns to tile! */
                ctx->total_limb_transferred_volume = std::max(0.0, ctx->total_limb_transferred_volume - static_cast<double>(deposit));
                ctx->total_deposited_volume -= static_cast<double>(deposit); /* stamp adds deposit back */
                const uint64_t pseed = (ctx->sim_step << 12) ^ (actor_slot << 6) ^ part_id;
                stamp_surface_splatter(ctx, ct.tri.receiver_id, ct.tri.face_group_id,
                                       ct.tri.surface_kind, hp, hn, vel, deposit,
                                       ct.tri.grout_spacing_u, ct.tri.grout_spacing_v,
                                       ct.tri.ledge_mask, pseed);
                ctx->stats.boot_prints_stamped++;
                return true;
            }
        }
    }
    return false;
}

/* =========================================================================
 * Per-Actor Disjoint UV Charts, Poses & Visibility Reporting
 * ========================================================================= */

bool tk_blood_register_actor(TkBloodGoreContext *ctx,
                             uint32_t actor_slot,
                             uint32_t spawn_gen,
                             uint64_t model_digest,
                             uint32_t costume_id) {
    if (!ctx || actor_slot >= TK_BLOOD_MAX_ACTOR_SLOTS) return false;
    auto &a = ctx->actors[actor_slot];
    const bool new_generation = (!a.registered || a.spawn_gen != spawn_gen);
    a.registered = true;
    a.actor_slot = actor_slot;
    a.spawn_gen = spawn_gen;
    a.model_digest = model_digest;
    a.costume_id = costume_id; /* Costume swap preserves existing wounds for same spawn_gen! */
    if (new_generation) {
        for (uint32_t p = 0; p < TK_BLOOD_ACTOR_PART_COUNT; ++p) {
            a.bone_poses[p] = make_identity_transform();
        }
        clear_actor_damage_slot(ctx, actor_slot);
    }
    return true;
}

bool tk_blood_update_actor_bone_pose(TkBloodGoreContext *ctx,
                                     uint32_t actor_slot,
                                     uint32_t spawn_gen,
                                     uint32_t part_id,
                                     const TkTransform3D *world_pose) {
    if (!ctx || !world_pose || actor_slot >= TK_BLOOD_MAX_ACTOR_SLOTS || part_id >= TK_BLOOD_ACTOR_PART_COUNT) {
        return false;
    }
    auto &a = ctx->actors[actor_slot];
    if (!a.registered || a.spawn_gen != spawn_gen) return false;
    a.bone_poses[part_id] = *world_pose;
    return true;
}

bool tk_blood_report_limb_visibility(TkBloodGoreContext *ctx,
                                     uint32_t actor_slot,
                                     uint32_t spawn_gen,
                                     uint32_t part_id,
                                     bool camera_hidden) {
    if (!ctx || actor_slot >= TK_BLOOD_MAX_ACTOR_SLOTS || part_id >= TK_BLOOD_ACTOR_PART_COUNT) {
        return false;
    }
    auto &a = ctx->actors[actor_slot];
    if (!a.registered || a.spawn_gen != spawn_gen) return false;

    /* Record camera culling hint ONLY.
     * HARD RULE (remaster.md M9.3.2): NEVER infer severing, cut caps, or fragment spawns
     * from a temporarily camera-hidden limb! visible_part_mask & cut_cap_mask stay UNCHANGED! */
    const uint32_t bit = 1u << part_id;
    if (camera_hidden) {
        a.masks.camera_hidden_mask |= bit;
    } else {
        a.masks.camera_hidden_mask &= ~bit;
    }
    return true;
}

bool tk_blood_get_part_uv_rect(uint32_t part_id, TkPartUvRect *out_rect) {
    if (!out_rect || part_id >= TK_BLOOD_ACTOR_PART_COUNT) return false;
    const uint32_t col = part_id % TK_BLOOD_PART_CHART_COLS;
    const uint32_t row = part_id / TK_BLOOD_PART_CHART_COLS;
    const uint32_t cell = TK_BLOOD_PART_CHART_CELL_PX;
    const uint32_t pad = TK_BLOOD_PART_CHART_GUTTER_PX;

    out_rect->part_id = part_id;
    out_rect->px_x = col * cell + pad;
    out_rect->px_y = row * cell + pad;
    out_rect->px_w = cell - 2u * pad;
    out_rect->px_h = cell - 2u * pad;
    const float inv_dim = 1.0f / static_cast<float>(TK_BLOOD_ACTOR_MAP_DIM);
    out_rect->u_min = static_cast<float>(out_rect->px_x) * inv_dim;
    out_rect->v_min = static_cast<float>(out_rect->px_y) * inv_dim;
    out_rect->u_max = static_cast<float>(out_rect->px_x + out_rect->px_w) * inv_dim;
    out_rect->v_max = static_cast<float>(out_rect->px_y + out_rect->px_h) * inv_dim;
    return true;
}

bool tk_blood_project_bone_local_to_aux_uv(uint32_t part_id,
                                           const float bone_local_pos[3],
                                           const float bone_local_normal[3],
                                           float out_uv[2]) {
    if (!bone_local_pos || !bone_local_normal || !out_uv) return false;
    TkPartUvRect rect{};
    if (!tk_blood_get_part_uv_rect(part_id, &rect)) return false;

    const float nx = bone_local_normal[0];
    const float nz = bone_local_normal[2];
    const float angle = (std::fabs(nx) + std::fabs(nz) > 1e-5f)
                        ? std::atan2(nz, nx)
                        : std::atan2(bone_local_pos[2], bone_local_pos[0]);
    const float lu = clampf((angle + kPi) / (2.0f * kPi), 0.04f, 0.96f);
    const float lv = clampf(bone_local_pos[1] * 0.5f + 0.5f, 0.04f, 0.96f);

    out_uv[0] = mixf(rect.u_min, rect.u_max, lu);
    out_uv[1] = mixf(rect.v_min, rect.v_max, lv);
    return true;
}

bool tk_blood_sample_actor_damage_map(const TkBloodGoreContext *ctx,
                                      uint32_t actor_slot,
                                      float u,
                                      float v,
                                      TkActorDamageTexel *out_texel) {
    if (!ctx || !out_texel || actor_slot >= TK_BLOOD_MAX_ACTOR_SLOTS) return false;
    const float uc = clampf(u, 0.0f, 0.99999f);
    const float vc = clampf(v, 0.0f, 0.99999f);
    const uint32_t x = static_cast<uint32_t>(uc * static_cast<float>(TK_BLOOD_ACTOR_MAP_DIM));
    const uint32_t y = static_cast<uint32_t>(vc * static_cast<float>(TK_BLOOD_ACTOR_MAP_DIM));

    const uint8_t *base = ctx->actor_damage_rgba8.data() +
                          static_cast<size_t>(actor_slot) * TK_BLOOD_ACTOR_MAP_BYTES;
    const uint8_t *px = base + (static_cast<size_t>(y) * TK_BLOOD_ACTOR_MAP_DIM + static_cast<size_t>(x)) * 4u;
    out_texel->pigment = static_cast<float>(px[0]) / 255.0f;
    out_texel->wetness = static_cast<float>(px[1]) / 255.0f;
    out_texel->depth = static_cast<float>(px[2]) / 255.0f;
    out_texel->age = static_cast<float>(px[3]) / 255.0f;
    return true;
}

size_t tk_blood_get_actor_wounds(const TkBloodGoreContext *ctx,
                                 uint32_t actor_slot,
                                 TkWoundAnchor *out_wounds,
                                 size_t max_wounds) {
    if (!ctx || actor_slot >= TK_BLOOD_MAX_ACTOR_SLOTS) return 0u;
    const auto &w = ctx->actors[actor_slot].wounds;
    if (!out_wounds || max_wounds == 0u) return w.size();
    const size_t n = std::min(w.size(), max_wounds);
    for (size_t i = 0; i < n; ++i) out_wounds[i] = w[i];
    return n;
}

bool tk_blood_eval_wound_world_pose(const TkBloodGoreContext *ctx,
                                    const TkWoundAnchor *wound,
                                    float out_world_pos[3],
                                    float out_world_normal[3]) {
    if (!ctx || !wound || !out_world_pos || !out_world_normal) return false;
    if (wound->actor_slot >= TK_BLOOD_MAX_ACTOR_SLOTS || wound->part_id >= TK_BLOOD_ACTOR_PART_COUNT) {
        return false;
    }
    const auto &actor = ctx->actors[wound->actor_slot];
    if (!actor.registered || actor.spawn_gen != wound->spawn_gen) return false;

    const TkTransform3D &bone_xf = actor.bone_poses[wound->part_id];
    const Vec3 wp = transform_point(bone_xf, make_v3(wound->bone_local_pos));
    const Vec3 wn = transform_normal(bone_xf, make_v3(wound->bone_local_normal));
    store_v3(wp, out_world_pos);
    store_v3(wn, out_world_normal);
    return true;
}

const uint8_t *tk_blood_get_actor_damage_rgba8(const TkBloodGoreContext *ctx,
                                               uint32_t actor_slot,
                                               uint32_t *out_width,
                                               uint32_t *out_height) {
    if (!ctx || actor_slot >= TK_BLOOD_MAX_ACTOR_SLOTS) return nullptr;
    if (out_width) *out_width = TK_BLOOD_ACTOR_MAP_DIM;
    if (out_height) *out_height = TK_BLOOD_ACTOR_MAP_DIM;
    return ctx->actor_damage_rgba8.data() + static_cast<size_t>(actor_slot) * TK_BLOOD_ACTOR_MAP_BYTES;
}

/* =========================================================================
 * Finisher Choreography Controller (11 K*.BIN + PRACTICE.BIN @ 0x800EEC90)
 * ========================================================================= */

const TkKillOverlaySpec *tk_blood_get_overlay_catalog(size_t *out_count) {
    if (out_count) *out_count = TK_BLOOD_OVERLAY_CATALOG_COUNT;
    return kOverlayCatalog;
}

const TkKillOverlaySpec *tk_blood_find_overlay_by_hash(const char *sha256_hex) {
    if (!sha256_hex || !sha256_hex[0]) return nullptr;
    for (size_t i = 0; i < TK_BLOOD_OVERLAY_CATALOG_COUNT; ++i) {
        if (hex_equals_ci(sha256_hex, kOverlayCatalog[i].sha256_hex)) {
            return &kOverlayCatalog[i];
        }
    }
    return nullptr;
}

bool tk_blood_notify_overlay_load(TkBloodGoreContext *ctx,
                                  const char *sha256_hex,
                                  uint32_t load_addr,
                                  uint32_t byte_size,
                                  uint32_t *out_overlay_gen) {
    if (!ctx || !sha256_hex) return false;
    if (load_addr != TK_BLOOD_OVERLAY_BASE_ADDR) return false;

    const TkKillOverlaySpec *spec = tk_blood_find_overlay_by_hash(sha256_hex);
    if (!spec) return false;
    /* Verify exact per-file bounds at 0x800EEC90! */
    if (byte_size != spec->byte_size || (load_addr + byte_size) > TK_BLOOD_OVERLAY_MAX_END_ADDR) {
        return false;
    }

    ctx->active_overlay_id = spec->overlay_id;
    std::strncpy(ctx->active_overlay_hash, spec->sha256_hex, TK_BLOOD_SHA256_HEX_LEN - 1u);
    ctx->active_overlay_hash[TK_BLOOD_SHA256_HEX_LEN - 1u] = '\0';
    ctx->active_overlay_gen++;
    ctx->active_overlay_size = byte_size;

    /* Invalidate prior overlay's finisher triggers while PRESERVING surviving actor stains! */
    ctx->triggered_finisher_beats.clear();
    for (uint32_t s = 0; s < TK_BLOOD_MAX_ACTOR_SLOTS; ++s) {
        ctx->actors[s].masks.blas_rebuild_pending = false;
    }

    if (out_overlay_gen) *out_overlay_gen = ctx->active_overlay_gen;
    return true;
}

bool tk_blood_register_finisher_beat(TkBloodGoreContext *ctx, const TkFinisherBeatDesc *beat) {
    if (!ctx || !beat || beat->overlay_id == TK_KILL_OVL_NONE || beat->overlay_id == TK_KILL_OVL_PRACTICE) {
        return false;
    }
    ctx->finisher_beats[{static_cast<uint32_t>(beat->overlay_id), beat->beat_id}] = *beat;
    return true;
}

TkFinisherTriggerResult tk_blood_trigger_finisher_beat(TkBloodGoreContext *ctx,
                                                       const TkFinisherKey *key,
                                                       uint64_t guest_time_ns,
                                                       const float world_pos[3],
                                                       const float world_dir[3]) {
    if (!ctx || !key || !world_pos || !world_dir) return TK_FINISHER_IGNORED_INVALID_ARG;
    if (!ctx->cfg.guest_blood_enabled) return TK_FINISHER_IGNORED_BLOOD_OFF;
    if (key->victim_slot >= TK_BLOOD_MAX_ACTOR_SLOTS) return TK_FINISHER_IGNORED_INVALID_ARG;

    /* Verify active overlay ownership at 0x800EEC90 (overlay_hash + overlay_gen). */
    if (ctx->active_overlay_id == TK_KILL_OVL_PRACTICE) {
        return TK_FINISHER_IGNORED_PRACTICE_OVERLAY;
    }
    if (ctx->active_overlay_id == TK_KILL_OVL_NONE ||
        key->overlay_gen != ctx->active_overlay_gen ||
        !hex_equals_ci(key->overlay_hash, ctx->active_overlay_hash)) {
        return TK_FINISHER_IGNORED_OWNERSHIP_MISMATCH;
    }

    /* Deduplicate exact (overlay_gen, killer, victim, beat_id) key. */
    uint64_t bh = fnv1a_init();
    fnv1a_mix_u32(bh, key->overlay_gen);
    fnv1a_mix_u32(bh, key->killer_slot);
    fnv1a_mix_u32(bh, key->victim_slot);
    fnv1a_mix_u32(bh, key->beat_id);
    if (ctx->triggered_finisher_beats.find(bh) != ctx->triggered_finisher_beats.end()) {
        return TK_FINISHER_IGNORED_DUPLICATE_BEAT;
    }

    auto it = ctx->finisher_beats.find({static_cast<uint32_t>(ctx->active_overlay_id), key->beat_id});
    if (it == ctx->finisher_beats.end() || !it->second.observed_verified) {
        ctx->stats.events_kept_native++;
        return TK_FINISHER_IGNORED_UNOBSERVED;
    }

    const TkFinisherBeatDesc &beat = it->second;
    ctx->triggered_finisher_beats.insert(bh);

    /* ATOMIC transition on exact beat: visible geometry, cut caps, shadow/ray masks & BLAS flag! */
    auto &victim = ctx->actors[key->victim_slot];
    if (!victim.registered) {
        tk_blood_register_actor(ctx, key->victim_slot, 1u, 0u, 0u);
    }

    if (beat.sever_part_mask != 0u) {
        victim.masks.visible_part_mask &= ~beat.sever_part_mask;
        victim.masks.shadow_cast_mask = victim.masks.visible_part_mask;
        victim.masks.ray_receive_mask = victim.masks.visible_part_mask;
        victim.masks.cut_cap_mask |= beat.cut_cap_mask;
        victim.masks.blas_rebuild_pending = true;
        victim.masks.last_transition_beat = beat.beat_id;
        victim.masks.last_transition_step = guest_time_ns_to_step(guest_time_ns, nullptr);
    }

    /* Submit corresponding committed finisher impact event for arterial gush + wound. */
    TkBloodImpactEvent ev{};
    ev.match_epoch = ctx->match_epoch;
    ev.guest_tick = guest_time_ns_to_step(guest_time_ns, nullptr) / 2u;
    ev.guest_time_ns = guest_time_ns;
    ev.sequence = 1000u + beat.beat_id;
    ev.attacker_slot = key->killer_slot;
    ev.attacker_spawn_gen = (key->killer_slot < TK_BLOOD_MAX_ACTOR_SLOTS) ? ctx->actors[key->killer_slot].spawn_gen : 0u;
    ev.victim_slot = key->victim_slot;
    ev.victim_spawn_gen = victim.spawn_gen;
    ev.move_id = 0xF000u | (static_cast<uint32_t>(ctx->active_overlay_id) << 8) | (beat.beat_id & 0xFFu);
    ev.confirmed_phase = TK_BLOOD_IMPACT_PHASE_CONFIRMED_FINISHER;
    ev.surface_part = beat.attach_part_id;
    ev.barycentrics[0] = 0.34f; ev.barycentrics[1] = 0.33f; ev.barycentrics[2] = 0.33f;
    ev.position[0] = world_pos[0]; ev.position[1] = world_pos[1]; ev.position[2] = world_pos[2];
    const Vec3 dir = vnorm(make_v3(world_dir), {0.0f, 1.0f, 0.0f});
    store_v3(dir, ev.normal);
    store_v3(dir * beat.release_speed, ev.relative_velocity);
    ev.severity = beat.burst_severity * beat.camera_safe_density;
    ev.profile = TK_BLOOD_IMPACT_PROFILE_FINISHER_GUSH;
    ev.eligibility_proven = true;
    ev.is_finisher = true;
    ev.overlay_gen = key->overlay_gen;
    ev.finisher_beat_id = beat.beat_id;

    tk_blood_submit_impact(ctx, &ev);

    /* Spawn detached rigid fragments (respecting 64-fragment hard cap & finisher reservation). */
    uint64_t rng = tk_blood_derive_event_seed(&ev) ^ 0xF1F2F3F4ULL;
    Vec3 t, b;
    build_orthonormal_basis(dir, t, b);
    for (uint32_t f = 0; f < beat.fragment_count; ++f) {
        const Vec3 fdir = vnorm(dir + t * (rng_signed(rng) * 0.55f) + b * (rng_signed(rng) * 0.55f) + Vec3{0.0f, 0.45f, 0.0f});
        const float spd = beat.release_speed * (0.6f + 0.6f * rng_unit(rng));
        spawn_fragment(ctx, make_v3(world_pos), fdir * spd, 0.07f + 0.05f * rng_unit(rng),
                       key->victim_slot, beat.attach_part_id, key->victim_slot, true, splitmix64_next(rng));
    }

    return TK_FINISHER_TRIGGERED;
}

bool tk_blood_get_actor_finisher_masks(const TkBloodGoreContext *ctx,
                                       uint32_t actor_slot,
                                       TkActorFinisherMasks *out_masks) {
    if (!ctx || !out_masks || actor_slot >= TK_BLOOD_MAX_ACTOR_SLOTS) return false;
    *out_masks = ctx->actors[actor_slot].masks;
    return true;
}

/* =========================================================================
 * Stain Atlas Queries, Mass Conservation, Interpolated Readouts & GPU Params
 * ========================================================================= */

size_t tk_blood_get_stain_tile_count(const TkBloodGoreContext *ctx) {
    if (!ctx) return 0u;
    return ctx->tile_lookup.size();
}

bool tk_blood_get_stain_tile_summary(const TkBloodGoreContext *ctx,
                                     size_t index,
                                     TkStainTileSummary *out_summary) {
    if (!ctx || !out_summary) return false;
    size_t seen = 0u;
    for (uint32_t ti = 0; ti < TK_BLOOD_MAX_STAIN_TILES; ++ti) {
        const auto &tile = ctx->stain_tiles[ti];
        if (!tile.in_use) continue;
        if (seen == index) {
            std::memset(out_summary, 0, sizeof(*out_summary));
            out_summary->receiver_id = tile.key.receiver_id;
            out_summary->face_group_id = tile.key.face_group_id;
            out_summary->tile_coord_x = tile.key.tile_x;
            out_summary->tile_coord_y = tile.key.tile_y;
            out_summary->surface_kind = tile.surface_kind;
            store_v3(tile.origin, out_summary->origin);
            store_v3(tile.normal, out_summary->normal);
            out_summary->is_active_wet = tile.is_active_wet;

            double sum_mob = 0.0;
            double sum_dry = 0.0;
            double sum_v_weighted = 0.0;
            double sum_wet = 0.0;
            double sum_rough = 0.0;
            float peak_p = 0.0f;
            uint32_t stained = 0u;

            for (uint32_t y = 0; y < TK_BLOOD_TILE_DIM; ++y) {
                for (uint32_t x = 0; x < TK_BLOOD_TILE_DIM; ++x) {
                    const auto &c = tile.cells[y * TK_BLOOD_TILE_DIM + x];
                    sum_mob += static_cast<double>(c.thickness);
                    sum_dry += static_cast<double>(c.dried_mass);
                    const double m = static_cast<double>(c.thickness) + static_cast<double>(c.dried_mass);
                    const double v_m = (static_cast<double>(y) + 0.5) * static_cast<double>(TK_BLOOD_TILE_TEXEL_SIZE_M);
                    sum_v_weighted += m * v_m;
                    if (c.pigment > 0.01f || m > 1e-5) {
                        stained++;
                        sum_wet += static_cast<double>(c.wetness_gloss);
                        sum_rough += static_cast<double>(c.roughness);
                        peak_p = std::max(peak_p, c.pigment);
                    }
                }
            }

            out_summary->total_mobile_volume = static_cast<float>(sum_mob);
            out_summary->total_dried_volume = static_cast<float>(sum_dry);
            out_summary->peak_pigment = peak_p;
            out_summary->stained_cells = stained;
            if (stained > 0u) {
                out_summary->mean_wetness = static_cast<float>(sum_wet / static_cast<double>(stained));
                out_summary->mean_roughness = static_cast<float>(sum_rough / static_cast<double>(stained));
            }
            const double tot_m = sum_mob + sum_dry;
            if (tot_m > 1e-9) {
                out_summary->center_of_mass_v = static_cast<float>(sum_v_weighted / tot_m);
            }
            return true;
        }
        seen++;
    }
    return false;
}

bool tk_blood_sample_surface_stain(const TkBloodGoreContext *ctx,
                                   uint32_t receiver_id,
                                   uint32_t face_group_id,
                                   const float world_pos[3],
                                   const float query_normal[3],
                                   TkThinFilmSample *out_sample) {
    if (!ctx || !world_pos || !query_normal || !out_sample) return false;
    std::memset(out_sample, 0, sizeof(*out_sample));
    out_sample->roughness = 0.72f;
    out_sample->hit_valid = false;

    const Vec3 pos = make_v3(world_pos);
    const Vec3 n = vnorm(make_v3(query_normal));
    Vec3 tu, tv;
    build_surface_basis(n, tu, tv);
    const int32_t tx = static_cast<int32_t>(std::floor(vdot(pos, tu) / kTileSizeM));
    const int32_t ty = static_cast<int32_t>(std::floor(vdot(pos, tv) / kTileSizeM));
    const TileKey key = make_tile_key(receiver_id, face_group_id, tx, ty, n);

    auto it = ctx->tile_lookup.find(key);
    if (it == ctx->tile_lookup.end()) {
        return false;
    }
    const auto &tile = ctx->stain_tiles[it->second];
    if (vdot(tile.normal, n) < 0.5f) {
        return false;
    }

    const float lu = vdot(pos - tile.origin, tile.tangent_u);
    const float lv = vdot(pos - tile.origin, tile.tangent_v);
    const int x = static_cast<int>(clampf(std::floor(lu / TK_BLOOD_TILE_TEXEL_SIZE_M), 0.0f, static_cast<float>(TK_BLOOD_TILE_DIM - 1u)));
    const int y = static_cast<int>(clampf(std::floor(lv / TK_BLOOD_TILE_TEXEL_SIZE_M), 0.0f, static_cast<float>(TK_BLOOD_TILE_DIM - 1u)));
    const auto &c = tile.cells[static_cast<uint32_t>(y) * TK_BLOOD_TILE_DIM + static_cast<uint32_t>(x)];

    out_sample->thickness = c.thickness;
    out_sample->dried_mass = c.dried_mass;
    out_sample->pigment = c.pigment;
    out_sample->wetness_gloss = c.wetness_gloss;
    out_sample->roughness = c.roughness;
    out_sample->vx = c.vx;
    out_sample->vy = c.vy;
    out_sample->age_sec = c.age;
    out_sample->hit_valid = true;
    return true;
}

void tk_blood_compute_mass_budget(const TkBloodGoreContext *ctx, TkFluidMassAccounting *out_mass) {
    if (!ctx || !out_mass) return;
    double mob = 0.0;
    double dry = 0.0;
    for (uint32_t ti = 0; ti < TK_BLOOD_MAX_STAIN_TILES; ++ti) {
        const auto &tile = ctx->stain_tiles[ti];
        if (!tile.in_use) continue;
        for (const auto &c : tile.cells) {
            mob += static_cast<double>(c.thickness);
            dry += static_cast<double>(c.dried_mass);
        }
        for (int e = 0; e < 4; ++e) {
            mob += static_cast<double>(tile.ledge_meniscus[e]);
        }
    }
    out_mass->total_deposited_volume = ctx->total_deposited_volume;
    out_mass->tile_mobile_volume = mob;
    out_mass->tile_dried_volume = dry;
    out_mass->ledge_dripped_volume = ctx->total_ledge_dripped_volume;
    out_mass->limb_transferred_volume = ctx->total_limb_transferred_volume;
    out_mass->accounted_volume = mob + dry + ctx->total_ledge_dripped_volume + ctx->total_limb_transferred_volume;
    if (ctx->total_deposited_volume > 1e-9) {
        out_mass->relative_conservation_error =
            std::fabs(out_mass->accounted_volume - ctx->total_deposited_volume) / ctx->total_deposited_volume;
    } else {
        out_mass->relative_conservation_error = 0.0;
    }
}

size_t tk_blood_get_interpolated_drops(const TkBloodGoreContext *ctx,
                                       TkInterpolatedDrop *out_drops,
                                       size_t max_drops) {
    if (!ctx) return 0u;
    size_t written = 0u;
    const float alpha = ctx->interp_alpha;
    for (uint32_t i = 0; i < ctx->cfg.max_drops; ++i) {
        const auto &d = ctx->drops[i];
        if (!d.active) continue;
        if (out_drops && written < max_drops) {
            auto &dst = out_drops[written];
            store_v3(vlerp(d.prev_pos, d.pos, alpha), dst.position);
            store_v3(d.vel, dst.velocity);
            dst.radius = d.radius;
            dst.stretch = d.stretch;
            dst.spin_angle = d.spin_angle;
            dst.kind = d.kind;
            dst.owner_slot = d.owner_slot;
            dst.seed = d.seed;
            dst.tlas_eligible = false; /* STRICTLY excluded from TLAS! */
        }
        written++;
    }
    return (out_drops && max_drops < written) ? max_drops : written;
}

size_t tk_blood_get_impact_pulses(const TkBloodGoreContext *ctx,
                                  TkImpactPulseSnapshot *out_pulses,
                                  size_t max_pulses) {
    if (!ctx) return 0u;
    size_t written = 0u;
    for (const auto &p : ctx->pulses) {
        if (!p.active) continue;
        if (out_pulses && written < max_pulses) {
            out_pulses[written] = p;
        }
        written++;
    }
    return (out_pulses && max_pulses < written) ? max_pulses : written;
}

void tk_blood_get_stats(const TkBloodGoreContext *ctx, TkBloodStats *out_stats) {
    if (!ctx || !out_stats) return;
    *out_stats = ctx->stats;
}

void tk_blood_build_gpu_sim_params(const TkBloodGoreContext *ctx, TkGpuBloodSimParams *out_params) {
    if (!ctx || !out_params) return;
    std::memset(out_params, 0, sizeof(*out_params));
    out_params->dt = TK_BLOOD_SIM_DT_SEC;
    out_params->gravity_y = kGravityY;
    out_params->drag_coeff = kDropDragCoeff;
    out_params->pin_thickness = 0.025f;
    out_params->sim_step = static_cast<uint32_t>(ctx->sim_step & 0xFFFFFFFFu);
    out_params->guest_blood_enabled = ctx->cfg.guest_blood_enabled ? 1u : 0u;
    out_params->max_drops = ctx->cfg.max_drops;
    out_params->max_ribbons = ctx->cfg.max_ribbons;
    out_params->max_fragments = ctx->cfg.max_fragments;
    out_params->tri_count = static_cast<uint32_t>(ctx->collision_tris.size());
    out_params->limb_count = static_cast<uint32_t>(ctx->limb_proxies.size());
    out_params->pressure_level = static_cast<uint32_t>(ctx->stats.pressure_level);
    out_params->pass_mode = 0u;
}

void tk_blood_build_gpu_flow_params(const TkBloodGoreContext *ctx, TkGpuBloodFlowParams *out_params) {
    if (!ctx || !out_params) return;
    std::memset(out_params, 0, sizeof(*out_params));
    out_params->dt = TK_BLOOD_SIM_DT_SEC;
    out_params->gravity_y = kGravityY;
    out_params->gloss_dry_tau = ctx->cfg.gloss_dry_tau_sec;
    out_params->pigment_fade_tau = ctx->cfg.pigment_fade_tau_sec;
    out_params->pin_thickness = 0.025f;
    out_params->ledge_drip_threshold = kLedgeDripVolume;
    out_params->grout_bias_strength = 0.70f;
    out_params->texel_size_m = TK_BLOOD_TILE_TEXEL_SIZE_M;
    out_params->tile_count = ctx->stats.total_stain_tiles;
    out_params->hit_count = 0u;
    out_params->actor_wound_count = ctx->stats.total_actor_wounds;
    out_params->guest_blood_enabled = ctx->cfg.guest_blood_enabled ? 1u : 0u;
    out_params->pass_mode = 1u;
    out_params->sim_step = static_cast<uint32_t>(ctx->sim_step & 0xFFFFFFFFu);
}

/* =========================================================================
 * Integrated Wet Light Response (Shared Across Raster, RT & PT Shaders)
 * ========================================================================= */

void tk_blood_eval_wet_material(const TkWetMaterialInput *in, TkWetMaterialOutput *out) {
    if (!in || !out) return;
    std::memset(out, 0, sizeof(*out));

    /* When guest BLOOD = OFF or no blood present, return unmodified base material. */
    const float coverage = in->guest_blood_enabled
        ? clampf(std::max(in->blood_pigment, in->blood_thickness * 5.0f), 0.0f, 1.0f)
        : 0.0f;

    if (coverage <= 1e-5f) {
        out->albedo[0] = in->base_albedo[0];
        out->albedo[1] = in->base_albedo[1];
        out->albedo[2] = in->base_albedo[2];
        out->roughness = clampf(in->base_roughness, 0.04f, 1.0f);
        out->f0 = 0.04f;
        out->absorption_rgb[0] = 1.0f;
        out->absorption_rgb[1] = 1.0f;
        out->absorption_rgb[2] = 1.0f;
        out->diffuse_lit_rgb[0] = out->albedo[0] * in->incident_light[0];
        out->diffuse_lit_rgb[1] = out->albedo[1] * in->incident_light[1];
        out->diffuse_lit_rgb[2] = out->albedo[2] * in->incident_light[2];
        return;
    }

    const float wetness = clampf(in->blood_wetness_gloss, 0.0f, 1.0f);
    const float optical_depth = std::max(in->blood_thickness * 3.2f, in->blood_pigment * 1.65f);

    /* Beer-Lambert hemoglobin-inspired dark-red absorption: strongly absorbs G & B!
     * Under Sewer green light (0.15, 0.85, 0.25), green diffuse is heavily absorbed so
     * blood remains deep dark red rather than turning fluorescent green or glowing! */
    const float trans_r = std::exp(-0.55f * optical_depth);
    const float trans_g = std::exp(-4.80f * optical_depth);
    const float trans_b = std::exp(-5.40f * optical_depth);
    out->absorption_rgb[0] = trans_r;
    out->absorption_rgb[1] = trans_g;
    out->absorption_rgb[2] = trans_b;

    /* Porous substrate darkening when wet + deep oxblood body color (no neon red). */
    const float wet_darken = mixf(1.0f, 0.58f, wetness * coverage);
    constexpr float kBodyR = 0.145f;
    constexpr float kBodyG = 0.007f;
    constexpr float kBodyB = 0.008f;

    const float sub_r = in->base_albedo[0] * wet_darken * mixf(1.0f, trans_r, coverage);
    const float sub_g = in->base_albedo[1] * wet_darken * mixf(1.0f, trans_g, coverage);
    const float sub_b = in->base_albedo[2] * wet_darken * mixf(1.0f, trans_b, coverage);

    out->albedo[0] = clampf(mixf(sub_r, kBodyR, coverage * (1.0f - trans_r * 0.45f)), 0.0f, 1.0f);
    out->albedo[1] = clampf(mixf(sub_g, kBodyG, coverage * (1.0f - trans_g * 0.15f)), 0.0f, 1.0f);
    out->albedo[2] = clampf(mixf(sub_b, kBodyB, coverage * (1.0f - trans_b * 0.15f)), 0.0f, 1.0f);

    /* Roughness drop while wet (fresh blood ~0.075 glossy, dries back toward ~0.68 matte). */
    const float dry_blood_rough = mixf(clampf(in->base_roughness, 0.04f, 1.0f), 0.68f, coverage);
    out->roughness = mixf(dry_blood_rough, 0.075f, wetness * coverage);

    /* Wet blood film dielectric IOR ~ 1.39 -> F0 ~ 0.027. */
    out->f0 = mixf(0.04f, 0.027f, wetness * coverage);

    /* Grazing Fresnel thin bright wet rim catching room lights without self-emission. */
    const Vec3 v = vnorm(make_v3(in->view_dir), {0.0f, 0.0f, 1.0f});
    const Vec3 n = vnorm(make_v3(in->surface_normal), {0.0f, 1.0f, 0.0f});
    const float ndotv = clampf(vdot(n, v), 0.0f, 1.0f);
    const float fresnel = out->f0 + (1.0f - out->f0) * std::pow(1.0f - ndotv, 5.0f);
    out->wet_rim_factor = fresnel * wetness * coverage;

    out->diffuse_lit_rgb[0] = out->albedo[0] * in->incident_light[0];
    out->diffuse_lit_rgb[1] = out->albedo[1] * in->incident_light[1];
    out->diffuse_lit_rgb[2] = out->albedo[2] * in->incident_light[2];

    /* Narrow specular rim tinting: clean dielectric highlight (energy-conserving, bounded). */
    const float spec_gain = out->wet_rim_factor * mixf(0.25f, 1.0f, 1.0f - out->roughness);
    out->specular_rim_rgb[0] = in->incident_light[0] * spec_gain;
    out->specular_rim_rgb[1] = in->incident_light[1] * spec_gain;
    out->specular_rim_rgb[2] = in->incident_light[2] * spec_gain;

    /* STRICT INVARIANT: blood NEVER emits light on its own! */
    out->emissive_rgb[0] = 0.0f;
    out->emissive_rgb[1] = 0.0f;
    out->emissive_rgb[2] = 0.0f;
}

/* =========================================================================
 * Bounded Per-Arena Volumetric Atmosphere & Depth-Aware Bilateral Upsample
 * ========================================================================= */

void tk_atmosphere_init_arena_preset(TkAtmosphereState *state, TkArenaId arena_id) {
    if (!state) return;
    std::memset(state, 0, sizeof(*state));
    state->arena_id = arena_id;
    state->bilateral_depth_sigma = 0.35f;
    state->max_scatter_distance_m = 18.0f;
    state->temporal_history_valid = false;
    state->reduced_res_divisor = 2u; /* Half-resolution volumetric integration */

    /* Strictly OFF by default per remaster.md M9.4! */
    state->post_flags.lens_dirt_enabled = false;
    state->post_flags.chromatic_aberration_enabled = false;
    state->post_flags.gameplay_dof_enabled = false;
    state->post_flags.motion_blur_enabled = false;
    state->post_flags.lens_splatter_enabled = false;

    auto add_vol = [&](TkAtmosphereVolumeKind kind,
                       float x0, float y0, float z0,
                       float x1, float y1, float z1,
                       float sr, float sg, float sb,
                       float ext, float g,
                       float er, float eg, float eb,
                       float heat, float vx, float vy, float vz) {
        if (state->volume_count >= TK_ATMO_MAX_VOLUMES) return;
        auto &v = state->volumes[state->volume_count++];
        v.kind = kind;
        v.aabb_min[0] = x0; v.aabb_min[1] = y0; v.aabb_min[2] = z0;
        v.aabb_max[0] = x1; v.aabb_max[1] = y1; v.aabb_max[2] = z1;
        v.scattering_rgb[0] = sr; v.scattering_rgb[1] = sg; v.scattering_rgb[2] = sb;
        v.extinction_density = ext;
        v.anisotropy_g = g;
        v.ember_emission_rgb[0] = er; v.ember_emission_rgb[1] = eg; v.ember_emission_rgb[2] = eb;
        v.heat_distortion_strength = heat;
        v.velocity[0] = vx; v.velocity[1] = vy; v.velocity[2] = vz;
        v.enabled = true;
    };

    switch (arena_id) {
        case TK_ARENA_SEWER_OF_STYX:
            /* Bounded low-lying drain mist confined to grate recess + sickly green vent shaft. */
            add_vol(TK_ATMO_VOL_DRAIN_MIST, -4.5f, -0.8f, -4.5f, 4.5f, 0.35f, 4.5f,
                    0.07f, 0.22f, 0.10f, 0.14f, 0.45f, 0.0f, 0.0f, 0.0f, 0.0f, 0.12f, 0.04f, 0.06f);
            add_vol(TK_ATMO_VOL_VENT_SHAFT, -1.6f, 0.2f, -3.8f, 1.6f, 4.2f, -1.2f,
                    0.10f, 0.30f, 0.14f, 0.08f, 0.68f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -0.05f, 0.0f);
            break;

        case TK_ARENA_DANTES_CAGE:
            /* Bounded under-floor fire embers & low rising heat haze (zero upper silhouette haze!). */
            add_vol(TK_ATMO_VOL_FIRE_EMBERS, -4.0f, -0.6f, -4.0f, 4.0f, 1.6f, 4.0f,
                    0.32f, 0.12f, 0.03f, 0.07f, 0.55f, 0.45f, 0.16f, 0.02f, 0.0f, 0.05f, 0.85f, -0.04f);
            add_vol(TK_ATMO_VOL_HEAT_HAZE, -3.8f, -0.2f, -3.8f, 3.8f, 0.85f, 3.8f,
                    0.12f, 0.05f, 0.01f, 0.03f, 0.25f, 0.08f, 0.03f, 0.0f, 0.008f, 0.0f, 1.20f, 0.0f);
            break;

        case TK_ARENA_THE_CREMATORIUM:
            add_vol(TK_ATMO_VOL_HEAT_HAZE, -3.0f, 0.0f, -4.5f, 3.0f, 1.2f, -1.5f,
                    0.18f, 0.08f, 0.03f, 0.05f, 0.35f, 0.12f, 0.04f, 0.01f, 0.006f, 0.0f, 0.70f, 0.0f);
            break;

        case TK_ARENA_SINNERS_CELL:
            add_vol(TK_ATMO_VOL_VENT_SHAFT, -2.5f, 0.4f, -3.2f, 2.5f, 3.8f, 0.8f,
                    0.14f, 0.17f, 0.22f, 0.05f, 0.62f, 0.0f, 0.0f, 0.0f, 0.0f, 0.03f, -0.02f, 0.01f);
            break;

        case TK_ARENA_PRACTICE:
            /* Neutral diagnostic reference: zero fog/haze volumes! */
            break;

        default:
            /* Restrained local dust volume strictly inside room bounds. */
            add_vol(TK_ATMO_VOL_DUST_MOTES, -4.0f, 0.2f, -4.0f, 4.0f, 3.0f, 4.0f,
                    0.08f, 0.08f, 0.09f, 0.025f, 0.40f, 0.0f, 0.0f, 0.0f, 0.0f, 0.02f, 0.01f, 0.02f);
            break;
    }
}

void tk_atmosphere_step(TkAtmosphereState *state, float dt_sec, bool frozen) {
    if (!state || frozen || dt_sec <= 0.0f) return;
    state->sim_time_sec += dt_sec;
}

void tk_atmosphere_notify_camera_cut(TkAtmosphereState *state, uint64_t new_cut_epoch) {
    if (!state) return;
    state->cut_epoch = new_cut_epoch;
    state->temporal_history_valid = false;
}

void tk_atmosphere_eval_ray(const TkAtmosphereState *state,
                            const float ray_origin[3],
                            const float ray_dir[3],
                            float scene_depth,
                            TkAtmosphereSample *out_sample) {
    if (!state || !ray_origin || !ray_dir || !out_sample) return;
    out_sample->scatter_rgb[0] = 0.0f;
    out_sample->scatter_rgb[1] = 0.0f;
    out_sample->scatter_rgb[2] = 0.0f;
    out_sample->transmittance = 1.0f;
    out_sample->heat_distortion_strength = 0.0f;
    out_sample->intersected_any_volume = false;

    const Vec3 ro = make_v3(ray_origin);
    const Vec3 rd = vnorm(make_v3(ray_dir), {0.0f, 0.0f, -1.0f});
    const float max_t = std::min(std::max(0.0f, scene_depth), state->max_scatter_distance_m);

    for (uint32_t i = 0; i < state->volume_count; ++i) {
        const auto &v = state->volumes[i];
        if (!v.enabled) continue;

        /* Slab AABB intersection strictly bounding this local volume! */
        float tmin = 0.0f;
        float tmax = max_t;
        const float ro_a[3] = {ro.x, ro.y, ro.z};
        const float rd_a[3] = {rd.x, rd.y, rd.z};
        bool hit = true;
        for (int axis = 0; axis < 3; ++axis) {
            if (std::fabs(rd_a[axis]) < 1e-7f) {
                if (ro_a[axis] < v.aabb_min[axis] || ro_a[axis] > v.aabb_max[axis]) {
                    hit = false;
                    break;
                }
            } else {
                const float inv_d = 1.0f / rd_a[axis];
                float t0 = (v.aabb_min[axis] - ro_a[axis]) * inv_d;
                float t1 = (v.aabb_max[axis] - ro_a[axis]) * inv_d;
                if (t0 > t1) std::swap(t0, t1);
                tmin = std::max(tmin, t0);
                tmax = std::min(tmax, t1);
                if (tmin >= tmax) {
                    hit = false;
                    break;
                }
            }
        }
        if (!hit || tmax <= tmin) continue;

        out_sample->intersected_any_volume = true;
        const float seg_len = tmax - tmin;
        const float optical_depth = v.extinction_density * seg_len;
        const float seg_trans = std::exp(-optical_depth);
        const float in_scatter_weight = out_sample->transmittance * (1.0f - seg_trans);

        out_sample->scatter_rgb[0] += (v.scattering_rgb[0] + v.ember_emission_rgb[0]) * in_scatter_weight;
        out_sample->scatter_rgb[1] += (v.scattering_rgb[1] + v.ember_emission_rgb[1]) * in_scatter_weight;
        out_sample->scatter_rgb[2] += (v.scattering_rgb[2] + v.ember_emission_rgb[2]) * in_scatter_weight;
        out_sample->transmittance *= seg_trans;

        if (v.heat_distortion_strength > 0.0f) {
            out_sample->heat_distortion_strength += v.heat_distortion_strength * clampf(seg_len * 0.45f, 0.0f, 1.0f);
        }
    }
}

void tk_atmosphere_bilateral_upsample_pixel(const TkAtmosphereState *state,
                                            const TkAtmosphereLowResTap taps[4],
                                            float full_depth,
                                            uint32_t full_mask,
                                            const float scene_rgb[3],
                                            float out_rgb[3],
                                            float out_distortion_uv[2]) {
    if (!state || !taps || !scene_rgb || !out_rgb || !out_distortion_uv) return;

    /* STRICT HUD ISOLATION: zero atmospheric scatter, zero extinction, zero distortion over HUD! */
    if ((full_mask & TK_ATMO_MASK_HUD) != 0u) {
        out_rgb[0] = scene_rgb[0];
        out_rgb[1] = scene_rgb[1];
        out_rgb[2] = scene_rgb[2];
        out_distortion_uv[0] = 0.0f;
        out_distortion_uv[1] = 0.0f;
        return;
    }

    const float sigma = std::max(0.02f, state->bilateral_depth_sigma);
    const bool full_is_fighter = ((full_mask & TK_ATMO_MASK_FIGHTER_SILHOUETTE) != 0u);

    float w_sum = 0.0f;
    float sc_r = 0.0f, sc_g = 0.0f, sc_b = 0.0f;
    float trans_acc = 0.0f;
    float dist_u = 0.0f, dist_v = 0.0f;

    for (int i = 0; i < 4; ++i) {
        const auto &t = taps[i];
        /* Reject HUD taps & cross-silhouette taps so background mist/heat NEVER bleeds across fighters! */
        if ((t.mask & TK_ATMO_MASK_HUD) != 0u) continue;
        const bool tap_is_fighter = ((t.mask & TK_ATMO_MASK_FIGHTER_SILHOUETTE) != 0u);
        if (tap_is_fighter != full_is_fighter) continue;

        const float dz = std::fabs(full_depth - t.depth);
        const float w_depth = std::exp(-dz / sigma);
        const float w = std::max(0.0f, t.bilinear_weight) * w_depth;
        if (w <= 1e-6f) continue;

        sc_r += t.scatter_rgb[0] * w;
        sc_g += t.scatter_rgb[1] * w;
        sc_b += t.scatter_rgb[2] * w;
        trans_acc += t.transmittance * w;
        if (!full_is_fighter) {
            dist_u += t.heat_offset_uv[0] * w;
            dist_v += t.heat_offset_uv[1] * w;
        }
        w_sum += w;
    }

    if (w_sum <= 1e-6f) {
        /* Fallback: if all low-res taps were across a hard silhouette edge, keep pixel crisp & unpolluted! */
        out_rgb[0] = scene_rgb[0];
        out_rgb[1] = scene_rgb[1];
        out_rgb[2] = scene_rgb[2];
        out_distortion_uv[0] = 0.0f;
        out_distortion_uv[1] = 0.0f;
        return;
    }

    const float inv_w = 1.0f / w_sum;
    const float T = clampf(trans_acc * inv_w, 0.0f, 1.0f);
    out_rgb[0] = scene_rgb[0] * T + sc_r * inv_w;
    out_rgb[1] = scene_rgb[1] * T + sc_g * inv_w;
    out_rgb[2] = scene_rgb[2] * T + sc_b * inv_w;

    /* STRICT SILHOUETTE GUARD: never distort across fighter silhouettes! */
    if (full_is_fighter) {
        out_distortion_uv[0] = 0.0f;
        out_distortion_uv[1] = 0.0f;
    } else {
        out_distortion_uv[0] = dist_u * inv_w;
        out_distortion_uv[1] = dist_v * inv_w;
    }
}

} /* extern "C" */
