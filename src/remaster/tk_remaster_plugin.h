/*
 * src/remaster/tk_remaster_plugin.h
 *
 * Thrill Kill Remaster (M2-M10) — Master Runtime Orchestrator Plugin
 *
 * Unified runtime coordinator (`tk.remaster`, package `tk.enhancement.remaster`)
 * registered via PSX_MOD_CONSTRUCTOR(tk_register_remaster_plugin):
 *   1. Hardware capability probing & read-only TkEffectiveLightingPath selection
 *      (Original -> Raster Shadows -> Hybrid RT -> Full Path Traced) across
 *      Vulkan (M2/M3), Hardware Ray Queries (M7), Full Path Tracing + SVGF/NRD/
 *      DLSS-RR (M8), NVIDIA Reflex / VK_NV_low_latency2 (M5), and HDR10/scRGB
 *      (M9).
 *   2. All 6 M10 GPU pass budgets with sustained-load hysteresis (never
 *      downgrading on a single spike, strictly respecting locked 100% render
 *      scale, and recovering cleanly under sustained headroom):
 *        - capture_skin_as_ms <= 1.50 ms
 *        - primary_gbuf_ms    <= 2.00 ms
 *        - transport_ms       <= 6.00 ms
 *        - denoise_ms         <= 3.00 ms
 *        - atmo_blood_ms      <= 1.50 ms
 *        - final_ui_ms        <= 1.00 ms
 *        - Total target: <= 8.33 ms @ 120 Hz (Raster / Hybrid RT) or
 *                        <= 16.67 ms @ 60 Hz (Full Path Traced)
 *   3. Strictly two-choice presentation contract (`presentation = "original"`
 *      or `"remaster"`), clean complete-frame-boundary hot-switching, history
 *      invalidation, verified round-event preservation (zero double-hit replay,
 *      zero stale-round marks), guest `BLOOD = OFF` propagation, data-driven
 *      arena lighting pack loading (`profiles/tk-us-19981013-uncensored/
 *      remaster/arenas/<arena_id>.json`), overlay ownership sync, and graceful fallback
 *      to Original on any enhanced-backend error.
 *   4. TCP debug/diagnostic commands strictly gated behind `PSX_HAS_TCP_DEBUG`
 *      for automated M10 verification:
 *        - `tk_remaster_status`
 *        - `tk_remaster_switch`
 *        - `tk_remaster_perf`
 */

#ifndef TK_REMASTER_PLUGIN_H
#define TK_REMASTER_PLUGIN_H

#include "tk_blood_gore.h"
#include "tk_pathtrace.h"
#include "tk_presentation_mode.h"
#include "tk_reflex_pacing.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * Plugin, Package & Command Identifiers
 * ========================================================================= */

#define TK_REMASTER_PLUGIN_ID              "tk.remaster"
#define TK_REMASTER_PACKAGE_ID             "tk.enhancement.remaster"
#define TK_REMASTER_FEATURE_ID             "remaster"
#define TK_REMASTER_REVISION_KEY           "tk-us-19981013-uncensored"
#define TK_REMASTER_DEFAULT_PACK_ROOT      "profiles/tk-us-19981013-uncensored/remaster"

#define TK_REMASTER_CMD_STATUS             "tk_remaster_status"
#define TK_REMASTER_CMD_SWITCH             "tk_remaster_switch"
#define TK_REMASTER_CMD_PERF               "tk_remaster_perf"

/* =========================================================================
 * M10 GPU Pass Budgets & Frame-Time Targets (remaster.md M10)
 * ========================================================================= */

#define TK_M10_BUDGET_CAPTURE_SKIN_AS_MS   1.50
#define TK_M10_BUDGET_PRIMARY_GBUF_MS      2.00
#define TK_M10_BUDGET_TRANSPORT_MS         6.00
#define TK_M10_BUDGET_DENOISE_MS           3.00
#define TK_M10_BUDGET_ATMO_BLOOD_MS        1.50
#define TK_M10_BUDGET_FINAL_UI_MS          1.00
#define TK_M10_BUDGET_PT_HEADROOM_MS       1.67
#define TK_M10_TARGET_120HZ_MS             8.33
#define TK_M10_TARGET_60HZ_PT_MS           16.67

#define TK_M10_PASS_CAPTURE_SKIN_AS        0u
#define TK_M10_PASS_PRIMARY_GBUF           1u
#define TK_M10_PASS_TRANSPORT              2u
#define TK_M10_PASS_DENOISE                3u
#define TK_M10_PASS_ATMO_BLOOD             4u
#define TK_M10_PASS_FINAL_UI               5u
#define TK_M10_PASS_COUNT                  6u

#define TK_M10_OVER_BUDGET_CAPTURE_SKIN_AS (1u << 0)
#define TK_M10_OVER_BUDGET_PRIMARY_GBUF    (1u << 1)
#define TK_M10_OVER_BUDGET_TRANSPORT       (1u << 2)
#define TK_M10_OVER_BUDGET_DENOISE         (1u << 3)
#define TK_M10_OVER_BUDGET_ATMO_BLOOD      (1u << 4)
#define TK_M10_OVER_BUDGET_FINAL_UI        (1u << 5)
#define TK_M10_OVER_BUDGET_TOTAL           (1u << 6)

#define TK_REMASTER_DEFAULT_COLD_FRAMES    30u
#define TK_REMASTER_ARENA_ID_MAX           64u
#define TK_REMASTER_OVERLAY_ID_MAX         32u
#define TK_REMASTER_PACK_ROOT_MAX          260u

/* =========================================================================
 * Decoupled Aspect, Pass Timing, Budget & Hardware Capability Contracts
 * ========================================================================= */

typedef enum TkRemasterAspectMode {
    TK_REMASTER_ASPECT_4_3  = 0,
    TK_REMASTER_ASPECT_16_9 = 1,
    TK_REMASTER_ASPECT_21_9 = 2,
    TK_REMASTER_ASPECT_32_9 = 3,
    TK_REMASTER_ASPECT_FIT  = 4
} TkRemasterAspectMode;

typedef struct TkRemasterPassTimings {
    double   capture_skin_as_ms; /* M10 budget <= 1.50 ms */
    double   primary_gbuf_ms;    /* M10 budget <= 2.00 ms */
    double   transport_ms;       /* M10 budget <= 6.00 ms */
    double   denoise_ms;         /* M10 budget <= 3.00 ms */
    double   atmo_blood_ms;      /* M10 budget <= 1.50 ms */
    double   final_ui_ms;        /* M10 budget <= 1.00 ms */
    /* Auxiliary CPU/host critical-path timing metrics */
    double   cpu_guest_ms;
    double   snapshot_copy_ms;
    double   queue_wait_ms;
    double   shader_compile_ms;
    uint32_t dropped_extra_frames;
} TkRemasterPassTimings;

typedef struct TkRemasterBudgetEval {
    double   total_gpu_ms;
    double   active_target_ms;      /* 8.33 ms (120Hz) or 16.67 ms (60Hz PT) or override */
    double   headroom_ms;           /* active_target_ms - total_gpu_ms */
    uint32_t over_budget_pass_mask; /* TK_M10_OVER_BUDGET_* bits */
    bool     all_passes_ok;
    bool     total_ok;
    bool     budget_ok;
} TkRemasterBudgetEval;

typedef struct TkRemasterHardwareCaps {
    /* M2/M3 Vulkan core */
    bool     vulkan_available;
    bool     vulkan_device_healthy;
    uint32_t gpu_vendor_id;
    uint32_t gpu_device_id;
    char     gpu_name[128];

    /* M7 Hardware Ray Queries */
    bool     rt_ray_query_supported;
    bool     rt_accel_struct_supported;
    bool     rt_bda_supported;
    bool     rt_disabled_by_policy;
    uint64_t rt_memory_budget_bytes;

    /* M8 Full Path Tracing + Denoiser */
    bool                rt_full_pt_supported;
    TkPtDenoiserBackend preferred_denoiser;

    /* M5 NVIDIA Reflex / VK_NV_low_latency2 */
    bool     reflex_low_latency_available;
    bool     reflex_boost_supported;
    bool     reflex_vk_nv_low_latency2;
    bool     reflex_streamline_present;

    /* M9 HDR Display & Surface */
    TkHdrDisplayCaps hdr_caps;
} TkRemasterHardwareCaps;

typedef struct TkRemasterRayCounts {
    uint64_t primary_rays;
    uint64_t visibility_rays;
    uint64_t continuation_rays;
    uint64_t shadow_rays;
    uint64_t reflection_rays;
} TkRemasterRayCounts;

typedef struct TkRemasterPoolSnapshot {
    uint32_t active_objects;
    uint32_t active_faces;
    uint32_t active_2d;
    uint32_t active_ordered_draws;
    uint32_t active_materials;
    uint32_t active_tlas_instances;
    uint32_t active_blas_count;
} TkRemasterPoolSnapshot;

typedef struct TkRemasterMemorySnapshot {
    uint64_t committed_bytes;
    uint64_t transient_bytes;
    uint64_t staging_used_bytes;
    uint64_t rt_as_bytes;
    uint64_t vram_snapshot_bytes;
} TkRemasterMemorySnapshot;

typedef struct TkRemasterFrameInput {
    TkPresFrameBoundary      boundary;
    uint64_t                 sampled_guest_time_ns;
    uint64_t                 host_now_ns;
    uint64_t                 next_guest_deadline_ns;
    bool                     hit_stop_or_paused;
    bool                     camera_cut;
    uint64_t                 cut_epoch;
    bool                     has_pass_timings;
    TkRemasterPassTimings    pass_timings;
    bool                     has_ray_counts;
    TkRemasterRayCounts      ray_counts;
    bool                     has_pool_snapshot;
    TkRemasterPoolSnapshot   pools;
    bool                     has_memory_snapshot;
    TkRemasterMemorySnapshot memory;
} TkRemasterFrameInput;

typedef struct TkRemasterFrameResult {
    TkPresentationMode       active_presentation;
    TkEffectiveLightingPath  effective_lighting_path;
    TkPresSwitchOutcome      switch_outcome;
    TkRemasterBudgetEval     budget;
    bool                     lighting_tier_changed;
    TkEffectiveLightingPath  previous_lighting_path;
    bool                     fallback_active;
    bool                     used_remaster_pipeline;
    bool                     suppress_blob_static_shadows;
    bool                     history_invalidated;
    bool                     render_scale_preserved_100;
    uint32_t                 world_w;
    uint32_t                 world_h;
    uint32_t                 gi_w;
    uint32_t                 gi_h;
    uint32_t                 output_w;
    uint32_t                 output_h;
} TkRemasterFrameResult;

/* =========================================================================
 * Cold vs Warm Performance Percentiles & Runtime Status Snapshots
 * ========================================================================= */

typedef struct TkRemasterPercentiles {
    uint32_t sample_count;
    double   min_ms;
    double   p50_ms;
    double   p95_ms;
    double   p99_ms;
    double   max_ms;
    double   mean_ms;
} TkRemasterPercentiles;

typedef struct TkRemasterPhasePerf {
    uint32_t              frame_count;
    TkRemasterPercentiles total_gpu;
    TkRemasterPercentiles passes[TK_M10_PASS_COUNT];
} TkRemasterPhasePerf;

typedef struct TkRemasterPerfReport {
    bool                in_warm_phase;
    uint32_t            cold_frame_threshold;
    TkRemasterPhasePerf cold;
    TkRemasterPhasePerf warm;
    /* Ray counters */
    uint64_t            total_primary_rays;
    uint64_t            total_visibility_rays;
    uint64_t            total_continuation_rays;
    uint64_t            total_shadow_rays;
    uint64_t            total_reflection_rays;
    uint64_t            total_rays;
    /* Pool peaks */
    uint32_t            peak_objects;
    uint32_t            peak_faces;
    uint32_t            peak_2d;
    uint32_t            peak_ordered_draws;
    uint32_t            peak_materials;
    uint32_t            peak_blood_drops;
    uint32_t            peak_blood_ribbons;
    uint32_t            peak_blood_fragments;
    uint32_t            active_stain_tiles;
    uint32_t            peak_tlas_instances;
    uint32_t            peak_blas_count;
    uint32_t            tlas_droplet_count; /* Invariant: ALWAYS 0 */
    /* Memory usage */
    uint64_t            committed_bytes;
    uint64_t            peak_transient_bytes;
    uint64_t            staging_ring_peak_bytes;
    uint64_t            actor_damage_map_bytes;
    uint64_t            rt_as_bytes;
    uint64_t            vram_snapshot_bytes;
    /* Hysteresis & host stats */
    uint64_t            lighting_tier_downgrades;
    uint64_t            lighting_tier_upgrades;
    uint64_t            total_dropped_extra_frames;
} TkRemasterPerfReport;

typedef struct TkRemasterStatusSnapshot {
    bool                    initialized;
    bool                    plugin_active;
    TkPresentationMode      presentation;
    TkPresentationMode      saved_presentation;
    TkPresSwitchState       switch_state;
    uint64_t                presentation_epoch;
    TkEffectiveLightingPath effective_lighting_path;
    bool                    lighting_path_read_only;
    bool                    lighting_stepped_down;
    bool                    suppress_blob_static_shadows;
    bool                    fallback_active;
    TkBackendFailureKind    last_failure_kind;
    char                    fallback_reason[TK_PRES_REASON_MAX];
    TkRemasterAspectMode    aspect_mode;
    bool                    render_scale_locked_100;
    float                   world_scale_percent;
    float                   gi_scale_percent;
    uint32_t                world_w;
    uint32_t                world_h;
    uint32_t                gi_w;
    uint32_t                gi_h;
    uint32_t                output_w;
    uint32_t                output_h;
    TkReflexMode            reflex_mode;
    bool                    reflex_available;
    bool                    reflex_boost_supported;
    bool                    hdr_active;
    TkHdrOutputFormat       hdr_format;
    char                    arena_id[TK_REMASTER_ARENA_ID_MAX];
    bool                    arena_pack_loaded;
    uint64_t                arena_pack_generation;
    char                    overlay_id[TK_REMASTER_OVERLAY_ID_MAX];
    uint32_t                overlay_gen;
    bool                    blood_enabled;
    TkRemasterPassTimings   last_pass_timings;
    TkRemasterBudgetEval    last_budget;
    uint32_t                sustained_over_budget_frames;
    uint32_t                sustained_headroom_frames;
    uint64_t                frames_orchestrated;
    uint64_t                history_invalidations;
    uint64_t                switch_commits;
    uint32_t                active_round_events;
} TkRemasterStatusSnapshot;

typedef struct TkRemasterConfig {
    TkPresentationMode   initial_presentation;
    TkRemasterAspectMode aspect_mode;
    uint32_t             drawable_w;
    uint32_t             drawable_h;
    bool                 render_scale_locked_100;    /* Default true (M2/M10) */
    float                world_scale_percent;        /* Enforced 100.0 when locked_100 == true */
    float                gi_scale_percent;           /* Default 50.0 */
    double               target_frame_budget_ms;     /* 0.0 => M10 auto (16.67 PT, 8.33 Hybrid/Raster) */
    uint32_t             downgrade_frame_threshold;  /* 0 => TK_PRES_DEFAULT_DOWNGRADE_FRAMES (30) */
    uint32_t             upgrade_frame_threshold;    /* 0 => TK_PRES_DEFAULT_UPGRADE_FRAMES (90) */
    uint32_t             cold_frame_threshold;       /* 0 => TK_REMASTER_DEFAULT_COLD_FRAMES (30) */
    TkReflexMode         reflex_mode;
    bool                 vsync_requested;
    bool                 vrr_active;
    bool                 uncapped_policy;
    uint32_t             fixed_cap_fps;
    double               display_refresh_hz;
    TkHdrRequest         hdr_request;
    bool                 guest_blood_enabled;
    bool                 probe_host_vulkan_on_init;
    char                 pack_root[TK_REMASTER_PACK_ROOT_MAX];
} TkRemasterConfig;

/* Optional external observer / presenter callbacks (all fields may be NULL). */
typedef struct TkRemasterHostCallbacks {
    void *user_data;

    /* Optional async prewarm overrides (NULL uses built-in Vulkan readiness check). */
    bool (*begin_prewarm)(void *user_data,
                          TkPresentationMode target,
                          char *err_buf,
                          size_t err_cap);
    TkPrewarmPollResult (*poll_prewarm)(void *user_data,
                                        TkPresentationMode target,
                                        float *out_progress_0_to_1,
                                        char *err_buf,
                                        size_t err_cap);
    void (*cancel_prewarm)(void *user_data, TkPresentationMode target);

    /* Lifecycle notifications emitted on frame-boundary commits and fallbacks. */
    void (*on_invalidate_histories)(void *user_data,
                                    TkPresentationMode new_mode,
                                    uint64_t presentation_epoch);
    void (*on_restore_original_packets)(void *user_data, uint64_t frame_serial);
    void (*on_restore_round_stains)(void *user_data,
                                    const TkVerifiedCombatEvent *events,
                                    uint32_t count);
    void (*on_clear_remaster_blood)(void *user_data);
    void (*on_fallback_to_original)(void *user_data,
                                    TkBackendFailureKind kind,
                                    const char *reason);
} TkRemasterHostCallbacks;

/* =========================================================================
 * Public Master Orchestrator API
 * ========================================================================= */

/* Defaults & Lifecycle */
void tk_remaster_default_config(TkRemasterConfig *cfg);
bool tk_remaster_plugin_init(const TkRemasterConfig *cfg,
                             const TkRemasterHostCallbacks *callbacks);
void tk_remaster_plugin_shutdown(void);
bool tk_remaster_plugin_is_registered(void);
bool tk_remaster_tcp_debug_compiled_in(void);

/* Hardware Capability Probing & Runtime Configuration */
void tk_remaster_probe_host_hardware(TkRemasterHardwareCaps *out_caps);
void tk_remaster_set_hardware_caps(const TkRemasterHardwareCaps *caps);
void tk_remaster_get_hardware_caps(TkRemasterHardwareCaps *out_caps);

bool tk_remaster_set_dimensions(uint32_t drawable_w,
                                uint32_t drawable_h,
                                bool render_scale_locked_100,
                                float requested_world_scale_pct,
                                float gi_scale_pct);
bool tk_remaster_set_aspect_mode(TkRemasterAspectMode aspect_mode);
void tk_remaster_set_reflex_pacing(TkReflexMode mode,
                                   bool vsync_requested,
                                   bool vrr_active,
                                   bool uncapped_policy,
                                   uint32_t fixed_cap_fps,
                                   double display_refresh_hz);
void tk_remaster_set_hdr_request(const TkHdrRequest *req);
void tk_remaster_set_path_tracing_enabled(bool enabled);

/* Strictly Two-Choice Presentation Switching & Backend Fallback / Recovery */
bool tk_remaster_request_switch(TkPresentationMode target);
bool tk_remaster_request_switch_token(const char *token,
                                      TkPresParseStatus *out_status);
bool tk_remaster_quick_toggle(void);
void tk_remaster_report_backend_error(TkBackendFailureKind kind,
                                      const char *detail_reason);
bool tk_remaster_recover_backend(void);

/* Arena Lighting Packs, Overlay Ownership, Rounds, Events & BLOOD=OFF Gate */
bool tk_remaster_load_arena(const char *arena_id,
                            char *err_buf,
                            size_t err_cap);
bool tk_remaster_notify_overlay_load(const char *overlay_name,
                                     const char *sha256_hex,
                                     uint32_t load_addr,
                                     uint32_t byte_size,
                                     uint32_t *out_overlay_gen);
void tk_remaster_begin_round(uint32_t match_epoch, TkBloodResetReason reason);
bool tk_remaster_record_round_event(const TkVerifiedCombatEvent *ev);
void tk_remaster_set_guest_blood_enabled(bool enabled);
void tk_remaster_observe_options_blood_sprite(uint32_t sprite_index);
void tk_remaster_notify_camera_cut(uint64_t new_cut_epoch);

/* Per-Frame Orchestration & M10 Pass Budget Evaluator */
TkRemasterBudgetEval tk_remaster_evaluate_pass_budget(
    const TkRemasterPassTimings *timings,
    TkEffectiveLightingPath active_path,
    double override_target_ms);

bool tk_remaster_orchestrate_frame(const TkRemasterFrameInput *input,
                                   TkRemasterFrameResult *out_result);

/* Perf Phase Control & Read-Only Telemetry Queries */
void tk_remaster_reset_perf(bool start_in_cold_phase);
void tk_remaster_mark_warm_phase(void);
void tk_remaster_get_status(TkRemasterStatusSnapshot *out_status);
void tk_remaster_get_perf_report(TkRemasterPerfReport *out_report);
void tk_remaster_get_blood_stats(TkBloodStats *out_stats);

/* JSON Diagnostic Command Handlers (also invoked via PSX_HAS_TCP_DEBUG mod_cmd) */
int tk_remaster_format_status_json(char *buf, size_t cap);
int tk_remaster_handle_switch_command(const char *args, char *reply, int cap);
int tk_remaster_format_perf_json(const char *args, char *buf, size_t cap);

/* Token & Metadata Helpers */
const char *tk_remaster_aspect_to_token(TkRemasterAspectMode mode);
bool        tk_remaster_aspect_parse(const char *token,
                                     TkRemasterAspectMode *out_mode);
const char *tk_remaster_switch_state_to_token(TkPresSwitchState state);

#ifdef __cplusplus
}
#endif

#endif /* TK_REMASTER_PLUGIN_H */
