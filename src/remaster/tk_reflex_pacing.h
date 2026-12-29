/* src/remaster/tk_reflex_pacing.h
 *
 * Thrill Kill Remaster (M5) — NVIDIA Reflex / PCL / Vulkan VK_NV_low_latency2
 * Latency Pacing, Monotonic Frame Token Correlation & Portable Fallback.
 *
 * Design invariants (per remaster.md M5 & NVIDIA Reflex / PCL guides):
 *   1. Zero hard-linked proprietary SDK DLLs: dynamically probes NVIDIA GPU +
 *      VK_NV_low_latency2 (via vkGetDeviceProcAddr) and/or optional runtime
 *      sl.interposer.dll, staying 100% clean-room and redistributable.
 *   2. Gates UI availability strictly on `low_latency_available` (and Boost on
 *      `boost_supported`). Non-NVIDIA / unsupported GPUs transparently run
 *      portable short-queue pacing with identical frame-token telemetry.
 *   3. When `low_latency_available` is true, configures Reflex sleep options,
 *      keeps sleep calls and latency markers active EVEN IN TK_REFLEX_OFF mode
 *      so Off / On / On + Boost measurements are strictly comparable.
 *   4. Uses a single strictly monotonic 64-bit `present_id` frame token across
 *      SIMULATION_START/END, INPUT_SAMPLE, RENDERSUBMIT_START/END,
 *      PRESENT_START/END, OUT_OF_BAND_RENDERSUBMIT/PRESENT, LATENCY_PING, and
 *      FLASH_INDICATOR for each host frame.
 *   5. Correlates every host frame with its true input poll timestamp and
 *      contributing guest ticks. Explicitly tags interpolation-only frames
 *      (never emitting false INPUT_SAMPLE markers or pretending a fresh guest
 *      simulation occurred) and accounts for extra buffered poses in true
 *      controller-to-present latency telemetry.
 *   6. Places latency sleep BEFORE input/sample work, away from guest VBlank
 *      deadlines (clamping or yielding if a guest deadline is imminent), and
 *      prevents double-limiting across VSync / VRR / fixed FPS caps / Reflex.
 */

#ifndef TK_REMASTER_REFLEX_PACING_H
#define TK_REMASTER_REFLEX_PACING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TK_REFLEX_NVIDIA_VENDOR_ID         0x10DEu
#define TK_REFLEX_VK_EXT_NAME              "VK_NV_low_latency2"
#define TK_REFLEX_LATENCY_HIST_CAP         512u
#define TK_REFLEX_MARKER_LOG_CAP           64u
#define TK_REFLEX_MODE_COUNT               3u
#define TK_REFLEX_DEFAULT_GUEST_RESERVE_NS 1500000ull /* 1.5 ms */

/* Clean-room Khronos VK_NV_low_latency2 specification constants (open Vulkan spec). */
#define TK_VK_STYPE_LATENCY_SLEEP_MODE_INFO_NV          1000505000u
#define TK_VK_STYPE_LATENCY_SLEEP_INFO_NV               1000505001u
#define TK_VK_STYPE_SET_LATENCY_MARKER_INFO_NV          1000505002u
#define TK_VK_STYPE_GET_LATENCY_MARKER_INFO_NV          1000505003u
#define TK_VK_STYPE_LATENCY_TIMINGS_FRAME_REPORT_NV     1000505004u
#define TK_VK_STYPE_LATENCY_SUBMISSION_PRESENT_ID_NV    1000505005u
#define TK_VK_STYPE_OUT_OF_BAND_QUEUE_TYPE_INFO_NV      1000505006u
#define TK_VK_STYPE_SWAPCHAIN_LATENCY_CREATE_INFO_NV    1000505007u

/* =========================================================================
 * 1. Reflex Modes & Backend Enumeration
 * ========================================================================= */

typedef enum TkReflexMode {
    TK_REFLEX_OFF      = 0,
    TK_REFLEX_ON       = 1,
    TK_REFLEX_ON_BOOST = 2
} TkReflexMode;

typedef enum TkReflexBackendKind {
    TK_REFLEX_BACKEND_PORTABLE_SHORT_QUEUE = 0,
    TK_REFLEX_BACKEND_VK_NV_LOW_LATENCY2   = 1,
    TK_REFLEX_BACKEND_STREAMLINE_PCL       = 2
} TkReflexBackendKind;

typedef enum TkLatencyFrameKind {
    TK_FRAME_KIND_GUEST_SIMULATED    = 0,
    TK_FRAME_KIND_INTERPOLATION_ONLY = 1
} TkLatencyFrameKind;

/* Markers 0..11 match Khronos VkLatencyMarkerNV values 1-to-1. */
typedef enum TkLatencyMarkerKind {
    TK_MARKER_SIMULATION_START               = 0,
    TK_MARKER_SIMULATION_END                 = 1,
    TK_MARKER_RENDERSUBMIT_START             = 2,
    TK_MARKER_RENDERSUBMIT_END               = 3,
    TK_MARKER_PRESENT_START                  = 4,
    TK_MARKER_PRESENT_END                    = 5,
    TK_MARKER_INPUT_SAMPLE                   = 6,
    TK_MARKER_FLASH_INDICATOR                = 7,
    TK_MARKER_OUT_OF_BAND_RENDERSUBMIT_START = 8,
    TK_MARKER_OUT_OF_BAND_RENDERSUBMIT_END   = 9,
    TK_MARKER_OUT_OF_BAND_PRESENT_START      = 10,
    TK_MARKER_OUT_OF_BAND_PRESENT_END        = 11,
    TK_MARKER_LATENCY_PING                   = 12,
    TK_MARKER_INTERP_ONLY_START              = 13,
    TK_MARKER_INTERP_ONLY_END                = 14
} TkLatencyMarkerKind;

const char *tk_reflex_mode_to_token(TkReflexMode mode);
const char *tk_reflex_mode_to_label(TkReflexMode mode);
bool        tk_reflex_mode_parse(const char *token, TkReflexMode *out_mode);

/* =========================================================================
 * 2. Dynamic Runtime Capability Probe & Driver VTable
 * ========================================================================= */

typedef void (*TkVkVoidFunction)(void);
typedef TkVkVoidFunction (*TkVkGetDeviceProcAddrFn)(void *vk_device, const char *proc_name);

typedef struct TkReflexProbeInput {
    uint32_t                 gpu_vendor_id;             /* 0x10DE for NVIDIA */
    const char              *gpu_name;
    bool                     vk_nv_low_latency2_ext;    /* Extension advertised by physical device */
    void                    *vk_device;                 /* Optional VkDevice handle */
    void                    *vk_swapchain;              /* Optional VkSwapchainKHR handle */
    TkVkGetDeviceProcAddrFn  vk_get_device_proc_addr;   /* Optional dynamic Vulkan loader */
    bool                     driver_boost_supported;    /* Driver supports lowLatencyBoost */
    bool                     streamline_preinit_done;   /* Streamline init called pre-VkDevice */
    bool                     streamline_dll_present;    /* Explicit hint or test override */
    bool                     probe_os_streamline_dll;   /* If true, probe loaded sl.interposer.dll */
    bool                     pcl_ping_supported;        /* PCL ping/flash available */
} TkReflexProbeInput;

typedef struct TkReflexCapabilities {
    bool                low_latency_available;         /* Gates UI Reflex selector */
    bool                boost_supported;               /* Gates On + Boost option */
    bool                is_nvidia_gpu;
    bool                vk_nv_low_latency2_available;
    bool                streamline_interposer_present;
    bool                streamline_initialized_before_device;
    bool                vk_device_registered;
    bool                pcl_stats_available;
    bool                using_portable_fallback;
    TkReflexBackendKind backend;
    uint32_t            gpu_vendor_id;
    char                gpu_name[128];
    char                status_detail[192];
} TkReflexCapabilities;

/* Driver/timing report mirroring VkLatencyTimingsFrameReportNV fields (microseconds). */
typedef struct TkReflexDriverTimingReport {
    uint64_t present_id;
    uint64_t input_sample_time_us;
    uint64_t sim_start_time_us;
    uint64_t sim_end_time_us;
    uint64_t render_submit_start_time_us;
    uint64_t render_submit_end_time_us;
    uint64_t present_start_time_us;
    uint64_t present_end_time_us;
    uint64_t driver_start_time_us;
    uint64_t driver_end_time_us;
    uint64_t os_render_queue_start_time_us;
    uint64_t os_render_queue_end_time_us;
    uint64_t gpu_render_start_time_us;
    uint64_t gpu_render_end_time_us;
} TkReflexDriverTimingReport;

/* Injectable backend ops (used for real VK_NV_low_latency2 / Streamline adapters
 * AND deterministic unit tests without hard-linking proprietary DLLs). */
typedef struct TkReflexDriverOps {
    void *user_data;

    bool (*set_sleep_mode)(void *user_data,
                           bool low_latency_mode,
                           bool low_latency_boost,
                           uint32_t minimum_interval_us);

    bool (*latency_sleep)(void *user_data,
                          uint64_t signal_value,
                          uint64_t *out_slept_ns);

    bool (*set_marker)(void *user_data,
                       uint64_t present_id,
                       TkLatencyMarkerKind marker,
                       uint64_t timestamp_ns,
                       bool is_interpolation_only);

    bool (*notify_out_of_band)(void *user_data, bool is_present_queue);

    bool (*trigger_pcl_ping)(void *user_data,
                             uint64_t present_id,
                             uint64_t timestamp_ns);

    bool (*get_timings)(void *user_data, TkReflexDriverTimingReport *out_report);

    /* Portable wait callback (for non-NVIDIA fallback or deterministic tests). */
    void (*sleep_portable_ns)(void *user_data, uint64_t sleep_ns);

    /* Optional monotonic clock in nanoseconds (NULL -> host steady clock). */
    uint64_t (*now_ns)(void *user_data);
} TkReflexDriverOps;

/* Probes runtime capabilities cleanly without hard-linking proprietary SDKs. */
void tk_reflex_probe_capabilities(const TkReflexProbeInput *input,
                                  TkReflexCapabilities *out_caps);

/* =========================================================================
 * 3. Anti-Double-Limiting Pacing Coordination
 * ========================================================================= */

typedef struct TkReflexPacingInput {
    TkReflexMode requested_mode;
    bool         low_latency_available;
    bool         boost_supported;
    bool         vsync_requested;
    bool         vrr_active;
    bool         uncapped_policy;    /* True when TK_POLICY_UNCAPPED */
    uint32_t     fixed_cap_fps;      /* 0 when no fixed cap is active */
    double       display_refresh_hz; /* Monitor refresh rate in Hz */
} TkReflexPacingInput;

typedef struct TkReflexPacingPlan {
    TkReflexMode effective_mode;
    bool         driver_low_latency_mode;
    bool         driver_low_latency_boost;
    bool         keep_sleep_and_markers_active; /* True whenever low_latency_available */
    uint32_t     reflex_min_interval_us;        /* Passed to VkLatencySleepModeInfoNV */
    bool         effective_vsync;
    bool         app_sleep_cap_enabled;         /* Never true alongside Reflex interval cap */
    uint64_t     app_cap_interval_ns;
    uint32_t     max_in_flight_frames;          /* Short queue (1) in low-latency/portable */
    uint32_t     active_limiter_count;          /* Invariant: <= 1 (no double limiting) */
    bool         double_limit_prevented;
    char         detail[160];
} TkReflexPacingPlan;

void tk_reflex_coordinate_pacing(const TkReflexPacingInput *input,
                                 TkReflexPacingPlan *out_plan);

/* =========================================================================
 * 4. Monotonic Per-Frame Token Correlation & Marker State Machine
 * ========================================================================= */

typedef struct TkRecordedMarker {
    uint64_t            present_id;
    TkLatencyMarkerKind marker;
    uint64_t            timestamp_ns;
    bool                is_interpolation_only;
} TkRecordedMarker;

typedef struct TkLatencyFrameToken {
    uint64_t           present_id;                  /* Strictly monotonic (1, 2, 3...) */
    TkLatencyFrameKind frame_kind;
    bool               is_interpolation_only;
    TkReflexMode       mode_at_frame;

    /* True controller input poll & contributing authoritative guest ticks. */
    uint64_t           input_poll_seq;
    uint64_t           input_poll_host_ns;
    uint64_t           contributing_guest_tick_prev;
    uint64_t           contributing_guest_tick_curr;
    double             interpolation_alpha;
    bool               has_fresh_input_poll;
    uint32_t           buffered_pose_count;         /* Extra poses buffered for bracketing */
    uint64_t           extra_buffered_pose_ns;      /* Explicit latency not visible to driver */

    /* Pacing timestamps */
    bool               paced_before_input;
    bool               skipped_for_guest_deadline;
    bool               clamped_for_guest_deadline;
    uint64_t           sleep_start_ns;
    uint64_t           sleep_end_ns;
    uint64_t           slept_ns;

    /* Marker bitmask & per-stage timestamps */
    uint32_t           markers_emitted_mask;
    uint64_t           sim_start_ns;
    uint64_t           sim_end_ns;
    uint64_t           input_sample_ns;
    uint64_t           submit_start_ns;
    uint64_t           submit_end_ns;
    uint64_t           present_start_ns;
    uint64_t           present_end_ns;
    uint64_t           oob_submit_start_ns;
    uint64_t           oob_submit_end_ns;
    uint64_t           oob_present_start_ns;
    uint64_t           oob_present_end_ns;
    uint64_t           latency_ping_ns;
    uint64_t           flash_indicator_ns;
    bool               latency_ping_emitted;
    bool               flash_indicator_emitted;

    /* Computed end-to-end latencies on frame completion */
    uint64_t           controller_to_present_ns;
    uint64_t           sim_to_present_ns;
    bool               marker_order_valid;
    bool               completed;
} TkLatencyFrameToken;

typedef struct TkReflexPaceResult {
    bool     called_driver_sleep;
    bool     called_portable_sleep;
    bool     skipped_for_guest_deadline;
    bool     clamped_for_guest_deadline;
    bool     waited_for_gpu_queue;
    uint64_t slept_ns;
    uint64_t remaining_to_guest_deadline_ns;
} TkReflexPaceResult;

/* =========================================================================
 * 5. Per-Mode Latency Percentile Telemetry (Off / On / On + Boost)
 * ========================================================================= */

typedef struct TkLatencyPercentiles {
    uint32_t sample_count;
    uint64_t min_ns;
    uint64_t p50_ns;
    uint64_t p95_ns;
    uint64_t p99_ns;
    uint64_t max_ns;
    uint64_t mean_ns;
    double   p50_ms;
    double   p95_ms;
    double   p99_ms;
    double   mean_ms;
} TkLatencyPercentiles;

typedef struct TkReflexModeTelemetry {
    TkReflexMode         mode;
    TkLatencyPercentiles controller_to_present;
    TkLatencyPercentiles sim_to_present;
    uint64_t             total_frames;
    uint64_t             guest_simulated_frames;
    uint64_t             interpolation_only_frames;
    uint64_t             sleep_calls;
    uint64_t             total_slept_ns;
    uint64_t             guest_deadlines_protected;
    uint64_t             latency_pings;
    uint64_t             flash_indicators;
    uint64_t             marker_order_violations;
    uint64_t             token_mismatch_errors;
} TkReflexModeTelemetry;

typedef struct TkReflexModeHistory {
    uint64_t c2p_ns[TK_REFLEX_LATENCY_HIST_CAP];
    uint64_t s2p_ns[TK_REFLEX_LATENCY_HIST_CAP];
    uint32_t head;
    uint32_t count;
    uint64_t total_frames;
    uint64_t guest_simulated_frames;
    uint64_t interpolation_only_frames;
    uint64_t sleep_calls;
    uint64_t total_slept_ns;
    uint64_t guest_deadlines_protected;
    uint64_t latency_pings;
    uint64_t flash_indicators;
    uint64_t marker_order_violations;
    uint64_t token_mismatch_errors;
} TkReflexModeHistory;

/* Clean-room dynamic VK_NV_low_latency2 function pointer table (optional). */
typedef struct TkVkLowLatency2Dispatch {
    bool  loaded;
    void *vk_device;
    void *vk_swapchain;
    void *pfn_set_sleep_mode;
    void *pfn_latency_sleep;
    void *pfn_set_marker;
    void *pfn_get_timings;
    void *pfn_notify_oob;
} TkVkLowLatency2Dispatch;

typedef struct TkReflexPacer {
    TkReflexCapabilities   caps;
    TkReflexDriverOps      ops;
    TkVkLowLatency2Dispatch vk_dispatch;

    TkReflexMode           requested_mode;
    TkReflexPacingPlan     plan;
    bool                   options_applied;
    uint64_t               options_apply_count;

    /* Monotonic frame token & sleep signal sequence */
    uint64_t               next_present_id;
    uint64_t               next_sleep_signal_value;
    bool                   frame_active;
    TkLatencyFrameToken    active_token;
    TkLatencyFrameToken    last_completed_token;
    bool                   has_completed_token;

    /* Portable short-queue tracking */
    uint32_t               in_flight_gpu_frames;
    uint64_t               ewma_gpu_time_ns;
    uint64_t               ewma_cpu_build_ns;
    uint64_t               last_present_host_ns;
    bool                   has_last_present;

    /* Recent marker ring buffer for verification & Reflex inspection */
    TkRecordedMarker       marker_log[TK_REFLEX_MARKER_LOG_CAP];
    uint32_t               marker_log_head;
    uint32_t               marker_log_count;

    /* Per-mode latency telemetry histories (Off / On / On + Boost) */
    TkReflexModeHistory    mode_hist[TK_REFLEX_MODE_COUNT];
} TkReflexPacer;

/* Initializes pacer, probes capabilities, and sets initial driver sleep options
 * even when initial_mode == TK_REFLEX_OFF (per NVIDIA Reflex programming guide). */
void tk_reflex_pacer_init(TkReflexPacer *pacer,
                          const TkReflexProbeInput *probe,
                          const TkReflexDriverOps *ops,
                          TkReflexMode initial_mode);

/* Updates mode + VSync/VRR/cap coordination (prevents double-limiting) and
 * pushes options to the driver even for TK_REFLEX_OFF when supported. */
void tk_reflex_pacer_configure(TkReflexPacer *pacer,
                               const TkReflexPacingInput *input,
                               TkReflexPacingPlan *out_plan);

/* Allocates the next strictly monotonic TkLatencyFrameToken for a host frame.
 * Links the frame to its true controller input poll and contributing guest ticks.
 * Returns pointer to active token (NULL on error). */
const TkLatencyFrameToken *tk_reflex_begin_frame(TkReflexPacer *pacer,
                                                 TkLatencyFrameKind frame_kind,
                                                 uint64_t input_poll_seq,
                                                 uint64_t input_poll_host_ns,
                                                 uint64_t guest_tick_prev,
                                                 uint64_t guest_tick_curr,
                                                 double interpolation_alpha,
                                                 bool has_fresh_input_poll,
                                                 uint32_t buffered_pose_count,
                                                 uint64_t extra_buffered_pose_ns);

/* Performs Reflex sleep (active even in Off when low_latency_available) or
 * portable short-queue pacing BEFORE input/sample work, clamped/yielded to
 * protect next_guest_deadline_ns. */
bool tk_reflex_pace_before_input(TkReflexPacer *pacer,
                                 uint64_t present_id,
                                 uint64_t host_now_ns,
                                 uint64_t next_guest_deadline_ns,
                                 uint64_t guest_deadline_reserve_ns,
                                 TkReflexPaceResult *out_result);

/* Emits a latency marker bound to `present_id`. Enforces single-token correlation
 * and strict stage ordering (SIMULATION -> RENDERSUBMIT -> PRESENT, rejecting
 * INPUT_SAMPLE on interpolation-only frames and mismatched tokens). */
bool tk_reflex_mark(TkReflexPacer *pacer,
                    uint64_t present_id,
                    TkLatencyMarkerKind marker,
                    uint64_t timestamp_ns);

/* Convenience helper for PCL latency ping + optional visible flash indicator. */
bool tk_reflex_trigger_ping_and_flash(TkReflexPacer *pacer,
                                      uint64_t present_id,
                                      uint64_t timestamp_ns,
                                      bool trigger_flash_indicator);

/* Completes the active frame token, updates portable short-queue state, and
 * records controller-to-present & sim-to-present telemetry for the active mode. */
bool tk_reflex_end_frame(TkReflexPacer *pacer,
                         uint64_t present_id,
                         uint64_t gpu_frame_time_ns,
                         TkLatencyFrameToken *out_completed);

/* Signals GPU completion of an in-flight frame (for portable short-queue pacing). */
void tk_reflex_retire_gpu_frame(TkReflexPacer *pacer, uint64_t gpu_time_ns);

/* Notifies driver of an out-of-band render/present queue (for decoupled /
 * interpolation-only submission queues). */
bool tk_reflex_notify_out_of_band_queue(TkReflexPacer *pacer,
                                        void *vk_queue,
                                        bool is_present_queue);

/* Telemetry & verification queries */
bool tk_reflex_get_mode_telemetry(const TkReflexPacer *pacer,
                                  TkReflexMode mode,
                                  TkReflexModeTelemetry *out);

uint32_t tk_reflex_copy_recent_markers(const TkReflexPacer *pacer,
                                       TkRecordedMarker *out_markers,
                                       uint32_t max_count);

#ifdef __cplusplus
}
#endif

#endif /* TK_REMASTER_REFLEX_PACING_H */
