/* src/render/tk_motion_interp.h
 *
 * Original Authoritative Guest Clock, Immutable Scene Snapshots,
 * Shortest-Arc Pose Interpolation, and Uncapped/Fixed-Cap Presentation Scheduler
 * for Thrill Kill (USA NTSC 1998-10-13 Full Uncensored SLUS-00752).
 *
 * Design invariants:
 *   1. Guest simulation, input polling, RNG, timers, CD, audio, and MDEC run
 *      strictly on the rational authoritative guest clock. Repeated host
 *      presents NEVER advance guest state.
 *   2. Scene snapshots are self-contained value structs with ZERO live guest
 *      RAM pointers. Resources are referenced only by opaque immutable version
 *      IDs / indices.
 *   3. Interpolation brackets two complete sealed snapshots [prev, curr] with
 *      alpha in [0, 1] (never extrapolates) using shortest-arc quaternion SLERP.
 *   4. Any scene/camera/overlay/topology/teleport/context discontinuity snaps
 *      cleanly to the newest complete native snapshot and increments a
 *      reason-specific diagnostic counter.
 *   5. Discrete gameplay/HUD/STR items step at exact native timestamps and are
 *      never interpolated.
 *   6. Presentation policy is an explicit enum completely separate from numeric
 *      FPS targets (TK_POLICY_UNCAPPED != target_fps == 0). Imminent guest
 *      VBlank deadlines always take priority over optional extra samples.
 */

#ifndef TK_MOTION_INTERP_H
#define TK_MOTION_INTERP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Capacity constants (bounded, static-footprint snapshot values)
 * ========================================================================= */

#define TK_MOTION_MAX_OBJECTS      256u
#define TK_MOTION_MAX_LOCAL_VERTS  4096u
#define TK_MOTION_MAX_BONES        512u
#define TK_MOTION_MAX_DISCRETE     128u
#define TK_PRESENT_MAX_QUEUE       4u
#define TK_PRESENT_HIST_CAP        256u

/* =========================================================================
 * Math primitives (double-precision pose math, row-major 3x3 / 4x4)
 * ========================================================================= */

typedef struct TkVec3 {
    double x;
    double y;
    double z;
} TkVec3;

/* Unit quaternion [w, x, y, z]; identity is {1, 0, 0, 0}. */
typedef struct TkQuat {
    double w;
    double x;
    double y;
    double z;
} TkQuat;

TkQuat tk_quat_identity(void);
bool   tk_quat_normalize(TkQuat q, TkQuat *out);
double tk_quat_dot(TkQuat a, TkQuat b);
/* Shortest-arc rotation angle between unit quaternions in [0, pi] radians. */
double tk_quat_angle_rad(TkQuat a, TkQuat b);
/* Shortest-arc SLERP (negates b when dot < 0 to prevent long-way spin). */
TkQuat tk_quat_slerp(TkQuat a, TkQuat b, double alpha);
TkQuat tk_quat_from_axis_angle(TkVec3 axis, double angle_rad);
void   tk_quat_to_mat3(TkQuat q, double out_m[9]);
TkVec3 tk_quat_rotate_vec3(TkQuat q, TkVec3 v);

/* Decompose row-major 3x3 linear matrix into unit quaternion and optional scale.
 * If out_scale == NULL, requires a proper unit-scale rigid rotation (det > 0,
 * column lengths within PS1 Q12 tolerance). Rejects NaN/Inf, singular, or
 * sheared matrices. */
bool tk_mat3_to_quat(const double m[9], TkQuat *out_q, TkVec3 *out_scale);

/* Convenience helper for PS1 GTE Q12 signed 16-bit 3x3 rotation matrices. */
bool tk_gte_mat3_to_quat(const int16_t gte_m[9], TkQuat *out_q, TkVec3 *out_scale);

/* =========================================================================
 * 1. Rational Authoritative Guest Clock (TkGuestClock)
 * ========================================================================= */

typedef enum TkClockPreset {
    /* NTSC broadcast 60000 / 1001 Hz = 59.94005994... Hz (50,050,000 / 3 ns) */
    TK_CLOCK_NTSC_BROADCAST         = 0,
    /* PS1 NTSC non-interlaced hardware: 53,693,175 Hz / (263 * 3412.5 dots)
     * = 4,295,454 / 71,799 Hz = 59.8260978565... Hz */
    TK_CLOCK_NTSC_PS1_NONINTERLACED = 1,
    /* PSXRecomp cycle-derived NTSC: 33,868,800 / 564,480 = 60 / 1 Hz */
    TK_CLOCK_NTSC_PSXRECOMP_60      = 2,
    /* Exact rational GPU-clock period ratio: 53,203,425 / 3,188,730 ms */
    TK_CLOCK_NTSC_GPU_RATIONAL_MS   = 3,
    /* PS1 PAL hardware: 53,203,425 Hz / (314 * 3406 dots) = 49.746817... Hz */
    TK_CLOCK_PAL_PS1_HW             = 4
} TkClockPreset;

/* Exact integer quotient + remainder rational time representation:
 *   exact_ns = whole_ns + rem_ns / den, with 0 <= rem_ns < den.
 * Accumulates zero floating-point drift over arbitrary durations. */
typedef struct TkGuestClock {
    /* Period per guest VBlank tick: period_quot_ns + period_rem_ns / period_den */
    uint64_t period_quot_ns;
    uint64_t period_rem_ns;
    uint64_t period_den;

    /* Authoritative guest timeline (advances ONLY on committed guest ticks). */
    uint64_t vblank_count;
    uint64_t guest_time_ns;
    uint64_t guest_time_rem;

    /* Host monotonic timeline for scheduling the next guest tick. */
    uint64_t start_host_ns;
    uint64_t last_host_ns;
    uint64_t next_tick_host_ns;
    uint64_t next_tick_host_rem;

    /* Pause/resume bookkeeping (never causes catch-up burst on resume). */
    bool     paused;
    uint64_t pause_start_host_ns;
    uint64_t total_paused_ns;

    /* Telemetry counter: repeated host presents never advance guest state. */
    uint64_t host_present_polls;
} TkGuestClock;

/* Initialize from an exact preset. Returns false only if clk == NULL. */
bool tk_guest_clock_init_preset(TkGuestClock *clk,
                                TkClockPreset preset,
                                uint64_t start_host_ns);

/* Initialize from exact frequency rational (freq_num / freq_den Hz). */
bool tk_guest_clock_init_rational_hz(TkGuestClock *clk,
                                     uint64_t freq_num,
                                     uint64_t freq_den,
                                     uint64_t start_host_ns);

/* Initialize from exact period rational in milliseconds (period_num_ms / period_den ms). */
bool tk_guest_clock_init_rational_period_ms(TkGuestClock *clk,
                                            uint64_t period_num_ms,
                                            uint64_t period_den,
                                            uint64_t start_host_ns);

/* Advance due guest VBlank ticks up to host_now_ns.
 * - While paused, returns 0 and accumulates zero timing debt.
 * - max_ticks == 0 means unlimited (for deterministic offline stepping).
 * - If drop_excess_debt is true and more than max_ticks are due, resets
 *   remaining host debt cleanly to host_now_ns + 1 period without burst.
 * Returns the exact number of guest VBlank ticks committed. */
uint32_t tk_guest_clock_step_due(TkGuestClock *clk,
                                 uint64_t host_now_ns,
                                 uint32_t max_ticks,
                                 bool drop_excess_debt);

/* Advance exactly one guest VBlank tick deterministically (for lockstep/replay). */
void tk_guest_clock_step_one_exact(TkGuestClock *clk);

/* Pause and resume without catch-up burst. Resume resets accumulated host
 * debt so the next guest tick is scheduled one full period after resume_host_ns. */
void tk_guest_clock_pause(TkGuestClock *clk, uint64_t host_now_ns);
void tk_guest_clock_resume(TkGuestClock *clk, uint64_t host_now_ns);

/* Record a host presentation poll (strictly read-only wrt guest timeline:
 * NEVER advances vblank_count or guest_time_ns). */
void tk_guest_clock_note_host_present(TkGuestClock *clk);

/* Query helpers. */
uint64_t tk_guest_clock_next_deadline_ns(const TkGuestClock *clk);
/* Compute exact timestamp for an arbitrary tick_index using 128-bit integer math. */
uint64_t tk_guest_clock_exact_tick_ns(const TkGuestClock *clk,
                                      uint64_t tick_index,
                                      uint64_t *out_rem);
double   tk_guest_clock_period_ns_f64(const TkGuestClock *clk);
double   tk_guest_clock_exact_guest_ns_f64(const TkGuestClock *clk);

/* =========================================================================
 * 2. Immutable Scene Snapshot System (TkSceneSnapshot, ZERO guest pointers)
 * ========================================================================= */

typedef enum TkObjectFlags {
    TK_OBJ_FLAG_NONE        = 0u,
    TK_OBJ_FLAG_TELEPORT    = 1u << 0, /* Explicit teleport / respawn flag */
    TK_OBJ_FLAG_DISCRETE    = 1u << 1, /* Discrete object: step only, never lerp */
    TK_OBJ_FLAG_VALID_SCALE = 1u << 2, /* Scale is valid for interpolation */
    TK_OBJ_FLAG_RIGID       = 1u << 3  /* Rigid body (unit scale) */
} TkObjectFlags;

typedef enum TkDiscreteKind {
    TK_DISCRETE_DAMAGE     = 0,
    TK_DISCRETE_HITBOX     = 1,
    TK_DISCRETE_HUD_NUMBER = 2,
    TK_DISCRETE_GAUGE      = 3,
    TK_DISCRETE_TEXT       = 4,
    TK_DISCRETE_PROMPT     = 5,
    TK_DISCRETE_STR_FRAME  = 6,
    TK_DISCRETE_EFFECT     = 7
} TkDiscreteKind;

typedef struct TkCameraSnapshot {
    TkVec3 pos;
    TkQuat rot_quat;       /* Camera-to-world unit quaternion */
    double fov_y_deg;      /* Vertical FOV in degrees (> 0) */
    double aspect_ratio;   /* Width / Height (> 0) */
    double focal_x;        /* PS1 GTE horizontal focal scale */
    double focal_y;        /* PS1 GTE vertical focal scale */
    double center_x;       /* PS1 GTE screen offset X */
    double center_y;       /* PS1 GTE screen offset Y */
    double near_z;
    double far_z;
    double proj[16];       /* Row-major 4x4 projection matrix */
    bool   has_proj_matrix;
    bool   cut_flag;       /* Explicit camera cut marker */
} TkCameraSnapshot;

typedef struct TkLocalVertex {
    double   x;
    double   y;
    double   z;
    float    u;
    float    v;
    uint32_t rgba;
} TkLocalVertex;

typedef struct TkBoneTransform {
    TkVec3 pos;
    TkQuat rot_quat;
    TkVec3 scale;
} TkBoneTransform;

typedef struct TkObjectSnapshot {
    uint64_t object_id;        /* Stable semantic identity (never array index) */
    uint64_t topology_hash;    /* Mesh / primitive topology fingerprint */
    uint32_t lifetime_gen;     /* Bumped whenever an actor slot is recycled */
    uint32_t clut_version;     /* Immutable retained CLUT / VRAM version ID */
    uint16_t tpage;            /* PS1 texture page word */
    uint16_t draw_group_index; /* Ordered draw group index */
    uint32_t flags;            /* Bitmask of TkObjectFlags */
    TkVec3   pos;
    TkQuat   rot_quat;
    TkVec3   scale;
    /* Indices into parent TkSceneSnapshot's owned arrays (ZERO pointers). */
    uint32_t vertex_offset;
    uint32_t vertex_count;
    uint32_t bone_offset;
    uint32_t bone_count;
} TkObjectSnapshot;

typedef struct TkDiscreteItem {
    uint64_t       item_id;
    TkDiscreteKind kind;
    uint32_t       draw_group_index;
    int64_t        value_i64;   /* Exact integer (damage, HP, timer, STR frame #) */
    double         value_f64;   /* Exact discrete scalar (gauge fill, etc.) */
    TkVec3         bounds_min;  /* Exact hitbox / HUD rect min (never lerped) */
    TkVec3         bounds_max;  /* Exact hitbox / HUD rect max (never lerped) */
    uint32_t       clut_version;
    uint16_t       tpage;
    uint16_t       flags;
} TkDiscreteItem;

typedef struct TkSceneSnapshot {
    uint64_t         epoch;
    uint64_t         guest_vblank;
    uint64_t         guest_timestamp_ns;
    uint32_t         scene_id;
    uint32_t         overlay_gen;
    uint32_t         context_gen;
    TkCameraSnapshot camera;

    TkObjectSnapshot objects[TK_MOTION_MAX_OBJECTS];
    uint32_t         object_count;

    TkLocalVertex    local_verts[TK_MOTION_MAX_LOCAL_VERTS];
    uint32_t         local_vert_count;

    TkBoneTransform  bones[TK_MOTION_MAX_BONES];
    uint32_t         bone_count;

    TkDiscreteItem   discrete_items[TK_MOTION_MAX_DISCRETE];
    uint32_t         discrete_count;

    bool             is_hitstop;
    bool             is_discrete_only;
    bool             wide_extent_valid;
    bool             valid;
    bool             sealed;
    bool             poisoned;
} TkSceneSnapshot;

/* Snapshot builder API (value-only copy into snapshot, poisons on overflow/NaN). */
void tk_snapshot_begin(TkSceneSnapshot *snap,
                       uint64_t epoch,
                       uint64_t guest_vblank,
                       uint64_t guest_timestamp_ns,
                       uint32_t scene_id,
                       uint32_t overlay_gen,
                       uint32_t context_gen,
                       const TkCameraSnapshot *camera);

/* Appends an object and copies optional local_verts / bones by value. */
bool tk_snapshot_add_object(TkSceneSnapshot *snap,
                            const TkObjectSnapshot *obj,
                            const TkLocalVertex *verts,
                            uint32_t vert_count,
                            const TkBoneTransform *bones,
                            uint32_t bone_count);

bool tk_snapshot_add_discrete(TkSceneSnapshot *snap, const TkDiscreteItem *item);
bool tk_snapshot_seal(TkSceneSnapshot *snap);

/* Double-buffered prev/curr snapshot pair with monotonic validity checks. */
typedef struct TkSnapshotPair {
    TkSceneSnapshot slots[2];
    uint32_t        prev_idx;
    uint32_t        curr_idx;
    bool            has_prev;
    bool            has_curr;
} TkSnapshotPair;

TkSnapshotPair *tk_snapshot_pair_create(void);
void            tk_snapshot_pair_destroy(TkSnapshotPair *pair);
void            tk_snapshot_pair_init(TkSnapshotPair *pair);

/* Commit a sealed snapshot into the double buffer.
 * Validates sealed && !poisoned. Within the same epoch/context, enforces
 * strictly monotonic guest_vblank and guest_timestamp_ns (returns false on
 * out-of-order / duplicate push without corrupting the stored pair). */
bool tk_snapshot_pair_push(TkSnapshotPair *pair, const TkSceneSnapshot *snap);

const TkSceneSnapshot *tk_snapshot_pair_prev(const TkSnapshotPair *pair);
const TkSceneSnapshot *tk_snapshot_pair_curr(const TkSnapshotPair *pair);
bool                   tk_snapshot_pair_has_bracket(const TkSnapshotPair *pair);

/* =========================================================================
 * 3. Quaternion & Pose Sampler + Discontinuity Detection (tk_motion_sample)
 * ========================================================================= */

typedef enum TkCutReason {
    TK_CUT_NONE              = 0,
    TK_CUT_SCENE_CHANGE      = 1,
    TK_CUT_OVERLAY_REUSE     = 2,
    TK_CUT_CAMERA_JUMP       = 3,
    TK_CUT_TELEPORT          = 4,
    TK_CUT_TOPOLOGY_MISMATCH = 5,
    TK_CUT_HITSTOP_HOLD      = 6,
    TK_CUT_DISCRETE_SCREEN   = 7,
    TK_CUT_STALE_PAIR        = 8,
    TK_CUT_CONTEXT_LOST      = 9
} TkCutReason;

typedef struct TkMotionCounters {
    uint64_t cut_scene_change;
    uint64_t cut_overlay_reuse;
    uint64_t cut_camera_jump;
    uint64_t cut_teleport;
    uint64_t cut_topology_mismatch;
    uint64_t cut_hitstop_hold;
    uint64_t cut_discrete_screen;
    uint64_t cut_stale_pair;
    uint64_t cut_context_lost;
    uint64_t total_samples;
    uint64_t interpolated_samples;
    uint64_t snapped_samples;
} TkMotionCounters;

typedef struct TkSamplerConfig {
    double   camera_jump_pos_threshold; /* World units per frame (default 512.0) */
    double   camera_jump_angle_rad;     /* Radians per frame (default 0.7854 = 45 deg) */
    double   camera_jump_fov_deg;       /* Degrees per frame (default 5.0) */
    double   object_teleport_threshold; /* World units per frame (default 256.0) */
    uint64_t max_pair_span_ns;          /* Max [t0, t1] span before stale (default 200ms) */
    uint64_t max_staleness_ns;          /* Max (t_ns - t1) before stale (default 200ms) */
} TkSamplerConfig;

void tk_sampler_config_default(TkSamplerConfig *cfg);

typedef struct TkSampledObject {
    uint64_t    object_id;
    uint64_t    topology_hash;
    uint32_t    lifetime_gen;
    uint32_t    clut_version;
    uint16_t    tpage;
    uint16_t    draw_group_index;
    uint32_t    flags;
    TkVec3      pos;
    TkQuat      rot_quat;
    TkVec3      scale;
    uint32_t    vertex_offset;
    uint32_t    vertex_count;
    uint32_t    bone_offset;
    uint32_t    bone_count;
    bool        interpolated;
    TkCutReason cut_reason;
} TkSampledObject;

typedef struct TkSampledScene {
    uint64_t         target_time_ns;
    uint64_t         source_vblank_prev;
    uint64_t         source_vblank_curr;
    double           alpha;             /* Clamped [0, 1]; 1.0 when snapped */
    bool             interpolated;      /* True if scene pair interpolated */
    bool             snapped;           /* True if snapped to newest native frame */
    bool             wide_extent_valid;
    TkCutReason      cut_reason;

    TkCameraSnapshot camera;

    TkSampledObject  objects[TK_MOTION_MAX_OBJECTS];
    uint32_t         object_count;

    TkLocalVertex    local_verts[TK_MOTION_MAX_LOCAL_VERTS];
    uint32_t         local_vert_count;

    TkBoneTransform  bones[TK_MOTION_MAX_BONES];
    uint32_t         bone_count;

    /* Discrete items: strictly stepped at native timestamps, NEVER lerped. */
    TkDiscreteItem   discrete_items[TK_MOTION_MAX_DISCRETE];
    uint32_t         discrete_count;
} TkSampledScene;

/* Sample an interpolated (or discontinuity-snapped) scene at target_time_ns.
 * - prev may be NULL (triggers TK_CUT_STALE_PAIR snap to curr).
 * - cfg may be NULL (uses tk_sampler_config_default).
 * - counters may be NULL.
 * Returns false only if curr is NULL/unsealed/poisoned or out is NULL. */
bool tk_motion_sample(const TkSceneSnapshot *prev,
                      const TkSceneSnapshot *curr,
                      uint64_t target_time_ns,
                      const TkSamplerConfig *cfg,
                      TkSampledScene *out,
                      TkMotionCounters *counters);

/* Convenience wrapper sampling directly from a double-buffered TkSnapshotPair. */
bool tk_motion_sample_pair(const TkSnapshotPair *pair,
                           uint64_t target_time_ns,
                           const TkSamplerConfig *cfg,
                           TkSampledScene *out,
                           TkMotionCounters *counters);

/* =========================================================================
 * 4. True Uncapped & Fixed-Cap Presentation Scheduler (TkPresentScheduler)
 * ========================================================================= */

/* Explicit motion policy, completely separate from numeric FPS values. */
typedef enum TkMotionPolicy {
    TK_POLICY_ORIGINAL     = 0, /* Native cadence only; zero synthetic frames */
    TK_POLICY_FIXED_CAP    = 2, /* Explicit cap: 60/90/120/144/165/240/custom */
    TK_POLICY_UNCAPPED     = 3  /* True uncapped: VSync off, no numeric ceiling */
} TkMotionPolicy;

typedef enum TkPresentAction {
    TK_PRESENT_IDLE                 = 0, /* Nothing due (same timestamp or before cap) */
    TK_PRESENT_YIELD_GUEST_DEADLINE = 1, /* Guest VBlank deadline takes priority */
    TK_PRESENT_WAIT_GPU_FENCE       = 2, /* GPU fence busy or bounded queue full */
    TK_PRESENT_NATIVE_FRAME         = 3, /* Present native frame without extra blend */
    TK_PRESENT_INTERPOLATED_SAMPLE  = 4, /* Present fresh interpolated sample */
    TK_PRESENT_DROPPED_OVERLOAD     = 5  /* Overload: dropped extra sample to protect guest */
} TkPresentAction;

typedef struct TkPresentConfig {
    TkMotionPolicy policy;
    uint32_t       fixed_cap_fps;             /* Used ONLY for TK_POLICY_FIXED_CAP */
    uint32_t       max_queue_depth;           /* Bounded [1, TK_PRESENT_MAX_QUEUE] */
    uint64_t       guest_deadline_reserve_ns; /* Headroom reserved before guest VBlank */
    uint64_t       sample_expiry_ns;          /* Max age of a queued optional job */
    bool           vsync_requested;           /* Ignored (always false) for UNCAPPED */
} TkPresentConfig;

void tk_present_config_default(TkPresentConfig *cfg);
/* Returns 0 when VSync off is requested (always 0 for TK_POLICY_UNCAPPED), else 1. */
int  tk_present_config_swap_interval(const TkPresentConfig *cfg);

typedef struct TkPresentJob {
    uint64_t job_id;
    uint64_t submit_host_ns;
    uint64_t expires_host_ns;
    uint64_t sample_guest_ns;
    bool     is_native;
    bool     active;
} TkPresentJob;

typedef struct TkPresentDecision {
    TkPresentAction action;
    uint64_t        job_id;
    uint64_t        present_host_ns;
    uint64_t        sample_guest_ns;
    double          estimated_alpha;
    uint64_t        next_wakeup_ns;
    uint32_t        dropped_stale_jobs;
} TkPresentDecision;

typedef struct TkPresentTelemetry {
    uint64_t native_frames;
    uint64_t presented_frames;
    uint64_t unique_interpolated_samples;
    uint64_t dropped_samples;
    uint32_t queue_depth;
    uint32_t peak_queue_depth;
    uint64_t last_present_interval_ns;
    uint64_t avg_gpu_cost_ns;
    uint64_t added_latency_estimate_ns;
} TkPresentTelemetry;

typedef struct TkFrameTimePercentiles {
    uint64_t min_ns;
    uint64_t p50_ns;
    uint64_t p95_ns;
    uint64_t p99_ns;
    uint64_t max_ns;
    uint64_t mean_ns;
    double   measured_fps;
    uint32_t sample_count;
} TkFrameTimePercentiles;

typedef struct TkPresentScheduler {
    TkPresentConfig    cfg;
    TkPresentTelemetry telemetry;

    /* Rational pacing interval for fixed caps. */
    uint64_t cap_quot_ns;
    uint64_t cap_rem_ns;
    uint64_t cap_den;
    uint64_t next_cap_host_ns;
    uint64_t next_cap_host_rem;
    bool     cap_armed;

    /* Native frame bracket timing. */
    bool     has_prev_native;
    bool     has_curr_native;
    bool     has_unpresented_native;
    uint64_t prev_guest_ts_ns;
    uint64_t curr_guest_ts_ns;
    uint64_t curr_native_host_ns;
    uint64_t curr_native_vblank;
    uint64_t last_native_interval_ns;

    /* Last present tracking (prevents spinning on identical timestamps). */
    bool     has_presented_once;
    uint64_t last_present_host_ns;
    uint64_t last_sampled_guest_ns;
    bool     has_sampled_guest;

    /* Bounded in-flight GPU job queue. */
    TkPresentJob queue[TK_PRESENT_MAX_QUEUE];
    uint64_t     next_job_id;

    /* Pause state. */
    bool     paused;

    /* Rolling present-to-present frame time ring buffer. */
    uint64_t hist_ns[TK_PRESENT_HIST_CAP];
    uint32_t hist_head;
    uint32_t hist_count;
} TkPresentScheduler;

void tk_present_scheduler_init(TkPresentScheduler *sched, const TkPresentConfig *cfg);
void tk_present_scheduler_set_config(TkPresentScheduler *sched, const TkPresentConfig *cfg);

/* Pause/resume resets pacing schedule and drops stale optional jobs without burst. */
void tk_present_scheduler_pause(TkPresentScheduler *sched);
void tk_present_scheduler_resume(TkPresentScheduler *sched, uint64_t host_now_ns);

/* Inform scheduler that a new sealed native guest frame has been published. */
void tk_present_scheduler_on_guest_frame(TkPresentScheduler *sched,
                                         uint64_t host_now_ns,
                                         uint64_t guest_vblank,
                                         uint64_t guest_timestamp_ns);

/* Retire a completed GPU job by job_id (or retire oldest active job if job_id == 0). */
bool tk_present_scheduler_retire_job(TkPresentScheduler *sched,
                                     uint64_t job_id,
                                     uint64_t gpu_cost_ns);

/* Poll scheduler for next presentation action.
 * Never advances guest state; always yields to imminent next_guest_deadline_ns. */
void tk_present_scheduler_poll(TkPresentScheduler *sched,
                               uint64_t host_now_ns,
                               uint64_t next_guest_deadline_ns,
                               bool gpu_fence_ready,
                               TkPresentDecision *out_decision);

/* Compute rolling frame-time percentiles (p50/p95/p99) from recorded presents. */
bool tk_present_scheduler_get_percentiles(const TkPresentScheduler *sched,
                                          TkFrameTimePercentiles *out);

#ifdef __cplusplus
}
#endif

#endif /* TK_MOTION_INTERP_H */
