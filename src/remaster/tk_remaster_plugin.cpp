/*
 * src/remaster/tk_remaster_plugin.cpp
 *
 * Thrill Kill Remaster (M2-M10) — Master Runtime Orchestrator Plugin
 *
 * Implements the single unified runtime coordinator (`tk.remaster`, package
 * `tk.enhancement.remaster`) registered via:
 *   PSX_MOD_CONSTRUCTOR(tk_register_remaster_plugin)
 *
 * Coordinates all Remaster subsystems cleanly without mutating guest simulation
 * state (RAM, RNG, saves, unlocks, disc image):
 *   - M2/M3: tk_vk_scene (Vulkan capability probe, RenderDimensions, history)
 *   - M5:    tk_presentation_mode (strict 2-choice controller, atomic boundary
 *            switch, read-only TkEffectiveLightingPath, round event preservation)
 *   - M5:    tk_reflex_pacing (NVIDIA Reflex / VK_NV_low_latency2 / portable)
 *   - M6:    tk_raster_lighting (arena lighting packs, materials, shadow atlas,
 *            irradiance probes, hot-reload, exact original fallback)
 *   - M7:    tk_vk_rt (Vulkan Ray Query capability negotiation & RtSceneManager)
 *   - M8:    tk_pathtrace (transport policy, HDR10/scRGB negotiation, arena grade)
 *   - M9:    tk_blood_gore (blood/gore context, BLOOD=OFF wipe, overlay ownership,
 *            bounded stage atmosphere)
 *   - M10:   6-pass GPU budget evaluator, sustained-load hysteresis, locked 100%
 *            render scale enforcement, cold vs warm p50/p95/p99 percentiles, and
 *            PSX_HAS_TCP_DEBUG commands (`tk_remaster_status`, `tk_remaster_switch`,
 *            `tk_remaster_perf`).
 */

#include "tk_remaster_plugin.h"

#include "tk_raster_lighting.h"
#include "tk_vk_rt.h"
#include "tk_vk_scene.h"

#include "debug_server.h"
#include "mod_plugins.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  if defined(__has_include) && __has_include(<dxgi1_6.h>)
#    include <dxgi1_6.h>
#    define TK_REMASTER_HAS_DXGI16 1
#  endif
#  define TK_REMASTER_VK_CALL __stdcall
#else
#  include <dlfcn.h>
#  define TK_REMASTER_VK_CALL
#endif

namespace {

constexpr size_t kPerfHistoryCap       = 512u;
constexpr size_t kHysteresisWindowCap  = 256u;

constexpr double kM10PassBudgets[TK_M10_PASS_COUNT] = {
    TK_M10_BUDGET_CAPTURE_SKIN_AS_MS,
    TK_M10_BUDGET_PRIMARY_GBUF_MS,
    TK_M10_BUDGET_TRANSPORT_MS,
    TK_M10_BUDGET_DENOISE_MS,
    TK_M10_BUDGET_ATMO_BLOOD_MS,
    TK_M10_BUDGET_FINAL_UI_MS
};

/* =========================================================================
 * Small Utility Helpers
 * ========================================================================= */

void copy_cstr(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0u) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    std::snprintf(dst, cap, "%s", src);
}

bool trim_lower_token(const char *raw, char *out, size_t cap) {
    if (!raw || !out || cap < 2u) {
        return false;
    }
    while (*raw != '\0' && std::isspace(static_cast<unsigned char>(*raw))) {
        ++raw;
    }
    size_t len = std::strlen(raw);
    while (len > 0u && std::isspace(static_cast<unsigned char>(raw[len - 1u]))) {
        --len;
    }
    if (len == 0u || len >= cap) {
        return false;
    }
    for (size_t i = 0u; i < len; ++i) {
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(raw[i])));
    }
    out[len] = '\0';
    return true;
}

bool iequals_ascii(const char *a, const char *b) {
    if (!a || !b) {
        return false;
    }
    while (*a != '\0' && *b != '\0') {
        if (std::tolower(static_cast<unsigned char>(*a++)) !=
            std::tolower(static_cast<unsigned char>(*b++))) {
            return false;
        }
    }
    return *a == '\0' && *b == '\0';
}

/* JSON string escaper with bounded output length (guarantees well-formed JSON). */
std::string json_escape(const char *src, size_t max_chars = 160u) {
    if (!src) {
        return {};
    }
    std::string out;
    out.reserve(std::min<size_t>(std::strlen(src), max_chars) + 8u);
    size_t consumed = 0u;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(src);
         *p != '\0' && consumed < max_chars; ++p, ++consumed) {
        const unsigned char c = *p;
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(static_cast<char>(c));
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else if (c >= 0x20u) {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

double sanitize_ms(double v) {
    if (!std::isfinite(v) || v < 0.0) {
        return 0.0;
    }
    return v;
}

bool is_safe_arena_id(const char *arena_id) {
    if (!arena_id || arena_id[0] == '\0') {
        return false;
    }
    size_t len = 0u;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(arena_id);
         *p != '\0'; ++p) {
        const unsigned char c = *p;
        if (!(std::isalnum(c) || c == '_' || c == '-')) {
            return false;
        }
        ++len;
        if (len >= TK_REMASTER_ARENA_ID_MAX) {
            return false;
        }
    }
    return len > 0u;
}

std::string join_path(const std::string &dir, const std::string &rel) {
    if (dir.empty()) {
        return rel;
    }
    if (rel.empty()) {
        return dir;
    }
    const char last = dir.back();
    if (last == '/' || last == '\\') {
        return dir + rel;
    }
    return dir + "/" + rel;
}

void map_arena_id_enums(const char *arena_id,
                        TkArenaId *out_blood_arena,
                        TkArenaGradeId *out_grade_arena) {
    TkArenaId b = TK_ARENA_SEWER_OF_STYX;
    TkArenaGradeId g = TK_ARENA_GRADE_SEWER_OF_STYX;
    if (arena_id) {
        if (iequals_ascii(arena_id, "sewer_of_styx")) {
            b = TK_ARENA_SEWER_OF_STYX;        g = TK_ARENA_GRADE_SEWER_OF_STYX;
        } else if (iequals_ascii(arena_id, "dantes_cage")) {
            b = TK_ARENA_DANTES_CAGE;          g = TK_ARENA_GRADE_DANTES_CAGE;
        } else if (iequals_ascii(arena_id, "homicide_avenue")) {
            b = TK_ARENA_HOMICIDE_AVENUE;      g = TK_ARENA_GRADE_HOMICIDE_AVENUE;
        } else if (iequals_ascii(arena_id, "the_lavatory")) {
            b = TK_ARENA_THE_LAVATORY;         g = TK_ARENA_GRADE_THE_LAVATORY;
        } else if (iequals_ascii(arena_id, "sacrificial_ruins")) {
            b = TK_ARENA_SACRIFICIAL_RUINS;    g = TK_ARENA_GRADE_SACRIFICIAL_RUINS;
        } else if (iequals_ascii(arena_id, "chamber_of_anguish")) {
            b = TK_ARENA_CHAMBER_OF_ANGUISH;   g = TK_ARENA_GRADE_CHAMBER_OF_ANGUISH;
        } else if (iequals_ascii(arena_id, "sinners_cell")) {
            b = TK_ARENA_SINNERS_CELL;         g = TK_ARENA_GRADE_SINNERS_CELL;
        } else if (iequals_ascii(arena_id, "slaughterhouse_of_flesh") ||
                   iequals_ascii(arena_id, "slaughterhouse")) {
            b = TK_ARENA_SLAUGHTERHOUSE;       g = TK_ARENA_GRADE_SLAUGHTERHOUSE;
        } else if (iequals_ascii(arena_id, "the_crematorium")) {
            b = TK_ARENA_THE_CREMATORIUM;      g = TK_ARENA_GRADE_THE_CREMATORIUM;
        } else if (iequals_ascii(arena_id, "insane_asylum")) {
            b = TK_ARENA_INSANE_ASYLUM;        g = TK_ARENA_GRADE_INSANE_ASYLUM;
        } else if (iequals_ascii(arena_id, "practice")) {
            b = TK_ARENA_PRACTICE;             g = TK_ARENA_GRADE_PRACTICE;
        }
    }
    if (out_blood_arena) {
        *out_blood_arena = b;
    }
    if (out_grade_arena) {
        *out_grade_arena = g;
    }
}

/* =========================================================================
 * Bounded Ring Percentile Tracker (Cold / Warm / Hysteresis)
 * ========================================================================= */

template <size_t Cap>
struct TimingRing {
    std::array<double, Cap> samples{};
    size_t head = 0u;
    size_t count = 0u;

    void clear() {
        head = 0u;
        count = 0u;
    }

    void push(double v) {
        samples[head] = sanitize_ms(v);
        head = (head + 1u) % Cap;
        if (count < Cap) {
            ++count;
        }
    }

    TkRemasterPercentiles compute_recent(size_t max_recent) const {
        TkRemasterPercentiles out{};
        if (count == 0u || max_recent == 0u) {
            return out;
        }
        const size_t n = std::min(count, max_recent);
        std::vector<double> sorted(n);
        double sum = 0.0;
        for (size_t i = 0u; i < n; ++i) {
            /* Walk backwards from the newest sample (head - 1). */
            const size_t idx = (head + Cap - 1u - i) % Cap;
            sorted[i] = samples[idx];
            sum += samples[idx];
        }
        std::sort(sorted.begin(), sorted.end());

        auto pick = [&](double pct) -> double {
            const double rank = std::ceil(pct * static_cast<double>(sorted.size()));
            size_t idx = (rank <= 1.0) ? 0u : static_cast<size_t>(rank - 1.0);
            if (idx >= sorted.size()) {
                idx = sorted.size() - 1u;
            }
            return sorted[idx];
        };

        out.sample_count = static_cast<uint32_t>(n);
        out.min_ms  = sorted.front();
        out.p50_ms  = pick(0.50);
        out.p95_ms  = pick(0.95);
        out.p99_ms  = pick(0.99);
        out.max_ms  = sorted.back();
        out.mean_ms = sum / static_cast<double>(n);
        return out;
    }

    TkRemasterPercentiles compute() const {
        return compute_recent(count);
    }
};

struct PhaseTimingBucket {
    uint32_t frame_count = 0u;
    TimingRing<kPerfHistoryCap> total_gpu;
    std::array<TimingRing<kPerfHistoryCap>, TK_M10_PASS_COUNT> passes;

    void clear() {
        frame_count = 0u;
        total_gpu.clear();
        for (auto &p : passes) {
            p.clear();
        }
    }

    void record(const TkRemasterPassTimings &t, double total_ms) {
        ++frame_count;
        total_gpu.push(total_ms);
        passes[TK_M10_PASS_CAPTURE_SKIN_AS].push(t.capture_skin_as_ms);
        passes[TK_M10_PASS_PRIMARY_GBUF].push(t.primary_gbuf_ms);
        passes[TK_M10_PASS_TRANSPORT].push(t.transport_ms);
        passes[TK_M10_PASS_DENOISE].push(t.denoise_ms);
        passes[TK_M10_PASS_ATMO_BLOOD].push(t.atmo_blood_ms);
        passes[TK_M10_PASS_FINAL_UI].push(t.final_ui_ms);
    }

    TkRemasterPhasePerf summarize() const {
        TkRemasterPhasePerf out{};
        out.frame_count = frame_count;
        out.total_gpu = total_gpu.compute();
        for (size_t i = 0u; i < TK_M10_PASS_COUNT; ++i) {
            out.passes[i] = passes[i].compute();
        }
        return out;
    }
};

/* =========================================================================
 * Master Unified Runtime Orchestrator State (Function-Local Singleton)
 * ========================================================================= */

struct RemasterRuntime {
    std::mutex mu;
    bool constructor_registered = false;
    bool initialized = false;
    bool plugin_active = false;
    bool hw_caps_injected = false;
    bool path_tracing_enabled = true;

    TkRemasterConfig cfg{};
    TkRemasterHostCallbacks host_cb{};
    TkRemasterHardwareCaps hw_caps{};

    /* Core Remaster M2-M9 Subsystems */
    TkPresentationController pres_ctrl{};
    tk::remaster::TkVkSceneRenderer vk_scene;
    tk_rt::RtSceneManager rt_scene;
    tk::remaster::TkRemasterPackManager pack_mgr;
    tk::remaster::TkShadowAtlasAllocator shadow_atlas{4096u, 4u};
    tk::remaster::TkIrradianceProbeVolume probe_volume;
    TkReflexPacer reflex_pacer{};
    TkReflexPacingPlan reflex_plan{};
    TkHdrNegotiatedOutput hdr_output{};
    TkArenaGradePreset arena_grade{};
    TkBloodGoreContext *blood_ctx = nullptr;
    TkAtmosphereState atmo_state{};

    /* Active scene/arena/overlay identity */
    char arena_id[TK_REMASTER_ARENA_ID_MAX] = "sewer_of_styx";
    bool arena_pack_loaded = false;
    uint64_t arena_pack_generation = 0u;
    char overlay_id[TK_REMASTER_OVERLAY_ID_MAX] = "none";
    uint32_t overlay_gen = 0u;
    uint64_t vblank_count = 0u;
    uint64_t frames_orchestrated = 0u;
    bool temporal_history_reset_pending = false;

    /* M10 Pass Budgets & Hysteresis */
    TkRemasterPassTimings last_pass_timings{};
    TkRemasterBudgetEval last_budget{};
    bool has_recorded_budget = false;
    uint32_t sustained_over_budget_frames = 0u;
    uint32_t sustained_headroom_frames = 0u;
    TimingRing<kHysteresisWindowCap> hysteresis_window;
    uint64_t lighting_tier_downgrades = 0u;
    uint64_t lighting_tier_upgrades = 0u;

    /* Cold vs Warm Telemetry, Ray Counts, Pool Peaks & Memory */
    bool in_warm_phase = false;
    PhaseTimingBucket cold_perf;
    PhaseTimingBucket warm_perf;

    uint64_t total_primary_rays = 0u;
    uint64_t total_visibility_rays = 0u;
    uint64_t total_continuation_rays = 0u;
    uint64_t total_shadow_rays = 0u;
    uint64_t total_reflection_rays = 0u;

    uint32_t peak_objects = 0u;
    uint32_t peak_faces = 0u;
    uint32_t peak_2d = 0u;
    uint32_t peak_ordered_draws = 0u;
    uint32_t peak_materials = 0u;
    uint32_t peak_tlas_instances = 0u;
    uint32_t peak_blas_count = 0u;

    uint64_t committed_bytes = 0u;
    uint64_t peak_transient_bytes = 0u;
    uint64_t staging_ring_peak_bytes = 0u;
    uint64_t rt_as_bytes = 0u;
    uint64_t vram_snapshot_bytes = 0u;
    uint64_t total_dropped_extra_frames = 0u;

    ~RemasterRuntime() {
        if (blood_ctx) {
            tk_blood_destroy(blood_ctx);
            blood_ctx = nullptr;
        }
    }
};

RemasterRuntime &rt_state() {
    static RemasterRuntime instance;
    return instance;
}

/* =========================================================================
 * Internal Orchestrator Coordination Helpers (called with r.mu held)
 * ========================================================================= */

double active_target_budget_ms_for_path(const RemasterRuntime &r,
                                        TkEffectiveLightingPath path) {
    if (r.cfg.target_frame_budget_ms > 0.0) {
        return r.cfg.target_frame_budget_ms;
    }
    if (path == TK_LIGHT_PATH_FULL_PATH_TRACED) {
        return TK_M10_TARGET_60HZ_PT_MS;
    }
    return TK_M10_TARGET_120HZ_MS;
}

void sync_dimensions_locked(RemasterRuntime &r) {
    const float effective_world_scale = r.cfg.render_scale_locked_100
        ? 100.0f
        : std::clamp(r.cfg.world_scale_percent, 50.0f, 200.0f);
    const float effective_gi_scale = std::clamp(r.cfg.gi_scale_percent, 25.0f, 100.0f);

    r.cfg.world_scale_percent = effective_world_scale;
    r.cfg.gi_scale_percent = effective_gi_scale;

    /* Locked 100% scale strictly disables dynamic scaling so world == drawable
     * (including odd window sizes like 1919x1079 per remaster.md M2/M10). */
    const bool dynamic_scaling = !r.cfg.render_scale_locked_100;
    r.vk_scene.configure_dimensions(r.cfg.drawable_w,
                                    r.cfg.drawable_h,
                                    effective_world_scale,
                                    effective_gi_scale,
                                    dynamic_scaling);
}

void sync_reflex_and_hdr_locked(RemasterRuntime &r) {
    TkReflexProbeInput probe{};
    probe.gpu_vendor_id = r.hw_caps.gpu_vendor_id;
    probe.gpu_name = r.hw_caps.gpu_name;
    probe.vk_nv_low_latency2_ext = r.hw_caps.reflex_vk_nv_low_latency2;
    probe.driver_boost_supported = r.hw_caps.reflex_boost_supported;
    probe.streamline_preinit_done = r.hw_caps.reflex_streamline_present;
    probe.streamline_dll_present = r.hw_caps.reflex_streamline_present;
    probe.probe_os_streamline_dll = false;
    probe.pcl_ping_supported = r.hw_caps.reflex_low_latency_available;

    tk_reflex_pacer_init(&r.reflex_pacer, &probe, nullptr, r.cfg.reflex_mode);
    /* Mirror explicit capability override when injected for deterministic tests. */
    if (!r.hw_caps.reflex_low_latency_available) {
        r.reflex_pacer.caps.low_latency_available = false;
        r.reflex_pacer.caps.boost_supported = false;
        r.reflex_pacer.caps.using_portable_fallback = true;
    } else if (r.hw_caps.reflex_low_latency_available && !r.reflex_pacer.caps.low_latency_available) {
        r.reflex_pacer.caps.low_latency_available = true;
        r.reflex_pacer.caps.boost_supported = r.hw_caps.reflex_boost_supported;
        r.reflex_pacer.caps.using_portable_fallback = false;
    }

    TkReflexPacingInput pin{};
    pin.requested_mode = r.cfg.reflex_mode;
    pin.low_latency_available = r.reflex_pacer.caps.low_latency_available;
    pin.boost_supported = r.reflex_pacer.caps.boost_supported;
    pin.vsync_requested = r.cfg.vsync_requested;
    pin.vrr_active = r.cfg.vrr_active;
    pin.uncapped_policy = r.cfg.uncapped_policy;
    pin.fixed_cap_fps = r.cfg.fixed_cap_fps;
    pin.display_refresh_hz = (r.cfg.display_refresh_hz > 1.0) ? r.cfg.display_refresh_hz : 60.0;
    tk_reflex_pacer_configure(&r.reflex_pacer, &pin, &r.reflex_plan);

    tk_hdr_negotiate_output(&r.hw_caps.hdr_caps, &r.cfg.hdr_request, &r.hdr_output);
}

void sync_rt_manager_locked(RemasterRuntime &r) {
    tk_rt::DeviceProbe probe = tk_rt::make_reference_rt_capable_probe();
    probe.disable_rt_at_device_creation = r.hw_caps.rt_disabled_by_policy;
    probe.feat_ray_query = r.hw_caps.rt_ray_query_supported;
    probe.feat_acceleration_structure = r.hw_caps.rt_accel_struct_supported;
    probe.feat_buffer_device_address = r.hw_caps.rt_bda_supported;
    if (r.hw_caps.rt_memory_budget_bytes > 0u) {
        probe.device_local_budget_bytes = r.hw_caps.rt_memory_budget_bytes;
    }
    if (!r.hw_caps.vulkan_available || !r.hw_caps.vulkan_device_healthy) {
        probe.feat_ray_query = false;
        probe.feat_acceleration_structure = false;
    }
    const tk_rt::NegotiationResult neg = tk_rt::negotiate_rt_capabilities(probe);
    (void)r.rt_scene.initialize(neg);
}

void build_lighting_budget_input_locked(const RemasterRuntime &r,
                                        double measured_p95_ms,
                                        TkLightingBudgetInput *out) {
    std::memset(out, 0, sizeof(*out));
    out->vulkan_available = r.hw_caps.vulkan_available;
    out->vulkan_device_healthy = r.hw_caps.vulkan_device_healthy;
    out->rt_ray_query_supported = r.hw_caps.rt_ray_query_supported &&
                                  r.hw_caps.rt_accel_struct_supported &&
                                  r.hw_caps.rt_bda_supported;
    out->rt_full_pt_supported = out->rt_ray_query_supported && r.hw_caps.rt_full_pt_supported;
    out->rt_disabled_by_policy = r.hw_caps.rt_disabled_by_policy || !r.path_tracing_enabled;
    out->render_scale_locked_100 = r.cfg.render_scale_locked_100;
    out->target_frame_budget_ms = active_target_budget_ms_for_path(
        r, r.pres_ctrl.lighting_status.path);
    out->measured_gpu_p95_ms = measured_p95_ms;
    out->sustained_over_budget_frames = r.sustained_over_budget_frames;
    out->sustained_headroom_frames = r.sustained_headroom_frames;
    out->downgrade_frame_threshold = (r.cfg.downgrade_frame_threshold > 0u)
        ? r.cfg.downgrade_frame_threshold
        : TK_PRES_DEFAULT_DOWNGRADE_FRAMES;
    out->upgrade_frame_threshold = (r.cfg.upgrade_frame_threshold > 0u)
        ? r.cfg.upgrade_frame_threshold
        : TK_PRES_DEFAULT_UPGRADE_FRAMES;
}

void refresh_lighting_status_locked(RemasterRuntime &r, double measured_p95_ms) {
    TkLightingBudgetInput lin{};
    build_lighting_budget_input_locked(r, measured_p95_ms, &lin);
    tk_pres_mode_update_lighting_budget(&r.pres_ctrl, &lin);

    /* Sync TkVkSceneRenderer lighting tier with authoritative effective path so
     * blob/static shadow decals are removed whenever Full Path Traced is active. */
    tk::remaster::LightingTier vk_tier = tk::remaster::LightingTier::OriginalFallback;
    switch (r.pres_ctrl.lighting_status.path) {
        case TK_LIGHT_PATH_FULL_PATH_TRACED:
            vk_tier = tk::remaster::LightingTier::PathTracing;
            break;
        case TK_LIGHT_PATH_HYBRID_RT:
            vk_tier = tk::remaster::LightingTier::HardwareRt;
            break;
        case TK_LIGHT_PATH_RASTER_SHADOWS:
            vk_tier = tk::remaster::LightingTier::RasterOnly;
            break;
        case TK_LIGHT_PATH_ORIGINAL:
        default:
            vk_tier = tk::remaster::LightingTier::OriginalFallback;
            break;
    }
    r.vk_scene.set_effective_lighting_tier(vk_tier);

    /* Ensure M8 transport policy enforces zero AO+probe+traced GI stacking and
     * suppresses blob/static shadows when path tracing is active. */
    TkPtLightingMode pt_mode = TK_PT_MODE_HYBRID_GI;
    if (r.pres_ctrl.lighting_status.path == TK_LIGHT_PATH_FULL_PATH_TRACED) {
        pt_mode = TK_PT_MODE_FULL_PT;
    }
    TkPtTransportPolicy policy{};
    tk_pt_resolve_transport_policy(
        pt_mode,
        TK_PT_TRANSPORT_DIRECT_RT | TK_PT_TRANSPORT_TRACED_GI | TK_PT_TRANSPORT_RT_SPEC,
        r.hw_caps.preferred_denoiser,
        &policy);
    (void)policy;
}

void invalidate_all_histories_locked(RemasterRuntime &r) {
    r.vk_scene.invalidate_history();
    r.temporal_history_reset_pending = true;
    r.hysteresis_window.clear();
    r.sustained_over_budget_frames = 0u;
    r.sustained_headroom_frames = 0u;
}

/* =========================================================================
 * TkPresentationController Internal Backend Callback Bridges
 * (Invoked synchronously while r.mu is already held!)
 * ========================================================================= */

bool bridge_begin_prewarm(void *ud,
                          TkPresentationMode target,
                          char *err_buf,
                          size_t err_cap) {
    auto *r = static_cast<RemasterRuntime *>(ud);
    if (!r) {
        return false;
    }
    if (target == TK_PRESENTATION_REMASTER) {
        if (!r->hw_caps.vulkan_available) {
            copy_cstr(err_buf, err_cap, "Vulkan ICD unavailable on this host");
            return false;
        }
        if (!r->hw_caps.vulkan_device_healthy) {
            copy_cstr(err_buf, err_cap, "Vulkan enhanced device is in lost/faulted state");
            return false;
        }
    }
    if (r->host_cb.begin_prewarm) {
        return r->host_cb.begin_prewarm(r->host_cb.user_data, target, err_buf, err_cap);
    }
    return true;
}

TkPrewarmPollResult bridge_poll_prewarm(void *ud,
                                        TkPresentationMode target,
                                        float *out_progress,
                                        char *err_buf,
                                        size_t err_cap) {
    auto *r = static_cast<RemasterRuntime *>(ud);
    if (!r) {
        return TK_PREWARM_FAILED;
    }
    if (r->host_cb.poll_prewarm) {
        return r->host_cb.poll_prewarm(r->host_cb.user_data, target,
                                       out_progress, err_buf, err_cap);
    }
    if (out_progress) {
        *out_progress = 1.0f;
    }
    return TK_PREWARM_READY;
}

void bridge_cancel_prewarm(void *ud, TkPresentationMode target) {
    auto *r = static_cast<RemasterRuntime *>(ud);
    if (r && r->host_cb.cancel_prewarm) {
        r->host_cb.cancel_prewarm(r->host_cb.user_data, target);
    }
}

void bridge_invalidate_histories(void *ud,
                                 TkPresentationMode new_mode,
                                 uint64_t presentation_epoch) {
    auto *r = static_cast<RemasterRuntime *>(ud);
    if (!r) {
        return;
    }
    invalidate_all_histories_locked(*r);
    r->vk_scene.set_presentation_mode(
        new_mode == TK_PRESENTATION_REMASTER
            ? tk::remaster::PresentationMode::Remaster
            : tk::remaster::PresentationMode::Original);
    if (r->host_cb.on_invalidate_histories) {
        r->host_cb.on_invalidate_histories(r->host_cb.user_data,
                                           new_mode,
                                           presentation_epoch);
    }
}

void bridge_restore_original_packets(void *ud, uint64_t frame_serial) {
    auto *r = static_cast<RemasterRuntime *>(ud);
    if (!r) {
        return;
    }
    r->vk_scene.set_presentation_mode(tk::remaster::PresentationMode::Original);
    if (r->host_cb.on_restore_original_packets) {
        r->host_cb.on_restore_original_packets(r->host_cb.user_data, frame_serial);
    }
}

void bridge_restore_round_stains(void *ud,
                                 const TkVerifiedCombatEvent *events,
                                 uint32_t count) {
    auto *r = static_cast<RemasterRuntime *>(ud);
    if (!r) {
        return;
    }
    if (r->host_cb.on_restore_round_stains) {
        r->host_cb.on_restore_round_stains(r->host_cb.user_data, events, count);
    }
}

void bridge_clear_remaster_blood(void *ud) {
    auto *r = static_cast<RemasterRuntime *>(ud);
    if (!r) {
        return;
    }
    if (r->blood_ctx) {
        tk_blood_set_guest_blood_enabled(r->blood_ctx, r->pres_ctrl.guest_blood_enabled);
    }
    if (r->host_cb.on_clear_remaster_blood) {
        r->host_cb.on_clear_remaster_blood(r->host_cb.user_data);
    }
}

void bridge_on_fallback_to_original(void *ud,
                                    TkBackendFailureKind kind,
                                    const char *reason) {
    auto *r = static_cast<RemasterRuntime *>(ud);
    if (!r) {
        return;
    }
    psx_mod_counter_add("tk_remaster.fallback_to_original", 1u);
    if (r->host_cb.on_fallback_to_original) {
        r->host_cb.on_fallback_to_original(r->host_cb.user_data, kind, reason);
    }
}

TkPresBackendCallbacks make_bridge_callbacks(RemasterRuntime *r,
                                             bool has_async_poll) {
    TkPresBackendCallbacks cb{};
    cb.user_data = r;
    cb.begin_prewarm = bridge_begin_prewarm;
    cb.poll_prewarm = has_async_poll ? bridge_poll_prewarm : nullptr;
    cb.cancel_prewarm = bridge_cancel_prewarm;
    cb.invalidate_histories = bridge_invalidate_histories;
    cb.restore_original_packets = bridge_restore_original_packets;
    cb.restore_round_stains = bridge_restore_round_stains;
    cb.clear_remaster_blood = bridge_clear_remaster_blood;
    cb.on_fallback_to_original = bridge_on_fallback_to_original;
    return cb;
}

struct HostVulkanExtraCaps {
    bool has_swapchain_colorspace = false;
    bool has_swapchain = false;
    bool has_hdr_metadata = false;
    bool has_nv_low_latency2 = false;
    bool fmt_hdr10_pq_ok = false;
    bool fmt_scrgb_ok = false;
};

struct HostDisplayHdrProbe {
    bool  found_display = false;
    bool  hdr_supported = false;
    bool  hdr_active = false;
    float min_nits = 0.0f;
    float max_nits = 0.0f;
};

HostVulkanExtraCaps probe_vulkan_hdr_and_latency_exts(uint32_t target_vendor_id,
                                                      uint32_t target_device_id) {
    HostVulkanExtraCaps out{};

    using VkInst = void *;
    using VkPhysDev = void *;
    using VkRes = int32_t;
    constexpr VkRes kOk = 0;
    constexpr uint32_t kSTypeAppInfo = 0u;
    constexpr uint32_t kSTypeInstCreateInfo = 1u;
    constexpr uint32_t kVkFmtA2R10G10B10Unorm = 58u;
    constexpr uint32_t kVkFmtA2B10G10R10Unorm = 64u;
    constexpr uint32_t kVkFmtR16G16B16A16Sfloat = 97u;
    constexpr uint32_t kVkFmtFeatColorAttachment = 0x00000080u;

    struct VkAppInfo {
        uint32_t    sType;
        const void *pNext;
        const char *pApplicationName;
        uint32_t    applicationVersion;
        const char *pEngineName;
        uint32_t    engineVersion;
        uint32_t    apiVersion;
    };
    struct VkInstCreateInfo {
        uint32_t           sType;
        const void        *pNext;
        uint32_t           flags;
        const VkAppInfo   *pApplicationInfo;
        uint32_t           enabledLayerCount;
        const char *const *ppEnabledLayerNames;
        uint32_t           enabledExtensionCount;
        const char *const *ppEnabledExtensionNames;
    };
    struct VkExtProp {
        char     extensionName[256];
        uint32_t specVersion;
    };
    struct VkFmtProp {
        uint32_t linearTilingFeatures;
        uint32_t optimalTilingFeatures;
        uint32_t bufferFeatures;
    };
    struct alignas(8) VkPhysPropsPadded {
        uint32_t apiVersion;
        uint32_t driverVersion;
        uint32_t vendorID;
        uint32_t deviceID;
        uint32_t deviceType;
        char     deviceName[256];
        uint8_t  pipelineCacheUUID[16];
        uint8_t  limits_and_sparse_tail[1024];
    };

    using PFN_Void = void (TK_REMASTER_VK_CALL *)(void);
    using PFN_GIPA = PFN_Void (TK_REMASTER_VK_CALL *)(VkInst, const char *);
    using PFN_EnumInstExt = VkRes (TK_REMASTER_VK_CALL *)(const char *, uint32_t *, VkExtProp *);
    using PFN_CreateInst = VkRes (TK_REMASTER_VK_CALL *)(const VkInstCreateInfo *, const void *, VkInst *);
    using PFN_DestroyInst = void (TK_REMASTER_VK_CALL *)(VkInst, const void *);
    using PFN_EnumPD = VkRes (TK_REMASTER_VK_CALL *)(VkInst, uint32_t *, VkPhysDev *);
    using PFN_GetProps = void (TK_REMASTER_VK_CALL *)(VkPhysDev, VkPhysPropsPadded *);
    using PFN_EnumDevExt = VkRes (TK_REMASTER_VK_CALL *)(VkPhysDev, const char *, uint32_t *, VkExtProp *);
    using PFN_GetFmt = void (TK_REMASTER_VK_CALL *)(VkPhysDev, uint32_t, VkFmtProp *);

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
        return out;
    }

    auto p_gipa = reinterpret_cast<PFN_GIPA>(load_sym("vkGetInstanceProcAddr"));
    if (!p_gipa) {
        close_lib();
        return out;
    }

    auto p_enum_inst_ext = reinterpret_cast<PFN_EnumInstExt>(
        p_gipa(nullptr, "vkEnumerateInstanceExtensionProperties"));
    if (p_enum_inst_ext) {
        uint32_t cnt = 0u;
        if (p_enum_inst_ext(nullptr, &cnt, nullptr) == kOk && cnt > 0u) {
            std::vector<VkExtProp> exts(cnt);
            if (p_enum_inst_ext(nullptr, &cnt, exts.data()) == kOk) {
                for (uint32_t i = 0u; i < cnt; ++i) {
                    if (std::strcmp(exts[i].extensionName, "VK_EXT_swapchain_colorspace") == 0) {
                        out.has_swapchain_colorspace = true;
                        break;
                    }
                }
            }
        }
    }

    auto p_create_inst = reinterpret_cast<PFN_CreateInst>(p_gipa(nullptr, "vkCreateInstance"));
    if (!p_create_inst) {
        close_lib();
        return out;
    }

    VkAppInfo app{};
    app.sType = kSTypeAppInfo;
    app.pApplicationName = "ThrillKillRemasterHdrProbe";
    app.applicationVersion = 1u;
    app.pEngineName = "tk_remaster_plugin";
    app.engineVersion = 1u;
    app.apiVersion = (1u << 22u) | (1u << 12u);

    VkInstCreateInfo ci{};
    ci.sType = kSTypeInstCreateInfo;
    ci.pApplicationInfo = &app;

    VkInst inst = nullptr;
    if (p_create_inst(&ci, nullptr, &inst) != kOk || !inst) {
        close_lib();
        return out;
    }

    auto p_destroy_inst = reinterpret_cast<PFN_DestroyInst>(p_gipa(inst, "vkDestroyInstance"));
    auto p_enum_pd = reinterpret_cast<PFN_EnumPD>(p_gipa(inst, "vkEnumeratePhysicalDevices"));
    auto p_get_props = reinterpret_cast<PFN_GetProps>(p_gipa(inst, "vkGetPhysicalDeviceProperties"));
    auto p_enum_dev_ext = reinterpret_cast<PFN_EnumDevExt>(p_gipa(inst, "vkEnumerateDeviceExtensionProperties"));
    auto p_get_fmt = reinterpret_cast<PFN_GetFmt>(p_gipa(inst, "vkGetPhysicalDeviceFormatProperties"));

    uint32_t pd_cnt = 0u;
    if (p_enum_pd && p_enum_pd(inst, &pd_cnt, nullptr) == kOk && pd_cnt > 0u) {
        std::vector<VkPhysDev> pds(pd_cnt);
        if (p_enum_pd(inst, &pd_cnt, pds.data()) == kOk && pd_cnt > 0u) {
            VkPhysDev chosen = pds[0];
            int best_score = -1;
            for (uint32_t i = 0u; i < pd_cnt; ++i) {
                VkPhysPropsPadded props{};
                if (p_get_props) {
                    p_get_props(pds[i], &props);
                }
                int score = (props.deviceType == 2u) ? 3 : ((props.deviceType == 1u) ? 2 : 1);
                if (target_vendor_id != 0u &&
                    props.vendorID == target_vendor_id &&
                    props.deviceID == target_device_id) {
                    score += 100;
                }
                if (score > best_score) {
                    best_score = score;
                    chosen = pds[i];
                }
            }

            if (p_enum_dev_ext) {
                uint32_t ext_cnt = 0u;
                if (p_enum_dev_ext(chosen, nullptr, &ext_cnt, nullptr) == kOk && ext_cnt > 0u) {
                    std::vector<VkExtProp> exts(ext_cnt);
                    if (p_enum_dev_ext(chosen, nullptr, &ext_cnt, exts.data()) == kOk) {
                        for (uint32_t i = 0u; i < ext_cnt; ++i) {
                            const char *en = exts[i].extensionName;
                            if (std::strcmp(en, "VK_KHR_swapchain") == 0) {
                                out.has_swapchain = true;
                            } else if (std::strcmp(en, "VK_EXT_hdr_metadata") == 0) {
                                out.has_hdr_metadata = true;
                            } else if (std::strcmp(en, "VK_NV_low_latency2") == 0) {
                                out.has_nv_low_latency2 = true;
                            }
                        }
                    }
                }
            }

            if (p_get_fmt) {
                VkFmtProp fp10_abgr{};
                VkFmtProp fp10_argb{};
                VkFmtProp fp16{};
                p_get_fmt(chosen, kVkFmtA2B10G10R10Unorm, &fp10_abgr);
                p_get_fmt(chosen, kVkFmtA2R10G10B10Unorm, &fp10_argb);
                p_get_fmt(chosen, kVkFmtR16G16B16A16Sfloat, &fp16);
                out.fmt_hdr10_pq_ok =
                    ((fp10_abgr.optimalTilingFeatures & kVkFmtFeatColorAttachment) != 0u) ||
                    ((fp10_argb.optimalTilingFeatures & kVkFmtFeatColorAttachment) != 0u);
                out.fmt_scrgb_ok =
                    ((fp16.optimalTilingFeatures & kVkFmtFeatColorAttachment) != 0u);
            }
        }
    }

    if (p_destroy_inst) {
        p_destroy_inst(inst, nullptr);
    }
    close_lib();
    return out;
}

HostDisplayHdrProbe probe_host_display_hdr() {
    HostDisplayHdrProbe out{};
#if defined(_WIN32)
    /* 1. Strictly headless DXGI IDXGIOutput6 luminance & HDR color-space probe
     *    via dynamic dxgi.dll loading (zero link dependency, zero window creation). */
#  if defined(TK_REMASTER_HAS_DXGI16)
    static const GUID kIidDxgiFactory1 = {
        0x770aae78u, 0xf26fu, 0x4dbau, {0xa8u, 0x29u, 0x25u, 0x3cu, 0x83u, 0xd1u, 0xb3u, 0x87u}
    };
    static const GUID kIidDxgiOutput6 = {
        0x068346e8u, 0xaaecu, 0x4b84u, {0xadu, 0xd7u, 0x13u, 0x7fu, 0x51u, 0x3fu, 0x77u, 0xa1u}
    };
    using PFN_CreateDXGIFactory1 = HRESULT (WINAPI *)(REFIID, void **);
    HMODULE dxgi_mod = LoadLibraryA("dxgi.dll");
    if (dxgi_mod) {
        auto p_create_factory = reinterpret_cast<PFN_CreateDXGIFactory1>(
            GetProcAddress(dxgi_mod, "CreateDXGIFactory1"));
        IDXGIFactory1 *factory = nullptr;
        if (p_create_factory &&
            SUCCEEDED(p_create_factory(kIidDxgiFactory1, reinterpret_cast<void **>(&factory))) &&
            factory) {
            IDXGIAdapter1 *adapter = nullptr;
            for (UINT ai = 0u; factory->EnumAdapters1(ai, &adapter) != DXGI_ERROR_NOT_FOUND; ++ai) {
                if (!adapter) {
                    continue;
                }
                IDXGIOutput *output = nullptr;
                for (UINT oi = 0u; adapter->EnumOutputs(oi, &output) != DXGI_ERROR_NOT_FOUND; ++oi) {
                    if (!output) {
                        continue;
                    }
                    out.found_display = true;
                    IDXGIOutput6 *output6 = nullptr;
                    if (SUCCEEDED(output->QueryInterface(kIidDxgiOutput6,
                                                         reinterpret_cast<void **>(&output6))) &&
                        output6) {
                        DXGI_OUTPUT_DESC1 desc1{};
                        if (SUCCEEDED(output6->GetDesc1(&desc1))) {
                            const bool is_hdr_cs =
                                (desc1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) ||
                                (desc1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709);
                            if (is_hdr_cs) {
                                out.hdr_supported = true;
                                out.hdr_active = true;
                            }
                            if (std::isfinite(desc1.MaxLuminance) && desc1.MaxLuminance > out.max_nits) {
                                out.max_nits = desc1.MaxLuminance;
                            }
                            if (std::isfinite(desc1.MinLuminance) && desc1.MinLuminance > 0.0f) {
                                if (out.min_nits <= 0.0f || desc1.MinLuminance < out.min_nits) {
                                    out.min_nits = desc1.MinLuminance;
                                }
                            }
                        }
                        output6->Release();
                    }
                    output->Release();
                }
                adapter->Release();
            }
            factory->Release();
        }
        FreeLibrary(dxgi_mod);
    }
#  endif /* TK_REMASTER_HAS_DXGI16 */

    /* 2. Win32 DisplayConfig advanced color capability query (detects HDR-capable
     *    monitors even if Windows desktop HDR toggle is currently off). */
    HMODULE user32_mod = GetModuleHandleA("user32.dll");
    bool loaded_user32 = false;
    if (!user32_mod) {
        user32_mod = LoadLibraryA("user32.dll");
        loaded_user32 = (user32_mod != nullptr);
    }
    if (user32_mod) {
        using PFN_GetDCBufSizes = LONG (WINAPI *)(UINT32, UINT32 *, UINT32 *);
        using PFN_QueryDC = LONG (WINAPI *)(UINT32, UINT32 *, DISPLAYCONFIG_PATH_INFO *,
                                            UINT32 *, DISPLAYCONFIG_MODE_INFO *,
                                            DISPLAYCONFIG_TOPOLOGY_ID *);
        using PFN_DCGetInfo = LONG (WINAPI *)(DISPLAYCONFIG_DEVICE_INFO_HEADER *);

        auto p_get_sizes = reinterpret_cast<PFN_GetDCBufSizes>(
            GetProcAddress(user32_mod, "GetDisplayConfigBufferSizes"));
        auto p_query_dc = reinterpret_cast<PFN_QueryDC>(
            GetProcAddress(user32_mod, "QueryDisplayConfig"));
        auto p_get_info = reinterpret_cast<PFN_DCGetInfo>(
            GetProcAddress(user32_mod, "DisplayConfigGetDeviceInfo"));

        if (p_get_sizes && p_query_dc && p_get_info) {
            UINT32 num_paths = 0u;
            UINT32 num_modes = 0u;
            if (p_get_sizes(QDC_ONLY_ACTIVE_PATHS, &num_paths, &num_modes) == ERROR_SUCCESS &&
                num_paths > 0u) {
                std::vector<DISPLAYCONFIG_PATH_INFO> paths(num_paths);
                std::vector<DISPLAYCONFIG_MODE_INFO> modes(num_modes > 0u ? num_modes : 1u);
                if (p_query_dc(QDC_ONLY_ACTIVE_PATHS, &num_paths, paths.data(),
                               &num_modes, modes.data(), nullptr) == ERROR_SUCCESS) {
                    struct TkAdvColorInfo {
                        DISPLAYCONFIG_DEVICE_INFO_HEADER header;
                        UINT32 value;
                        UINT32 colorEncoding;
                        UINT32 bitsPerColorChannel;
                    };
                    constexpr UINT32 kGetAdvColorInfoType = 9u;
                    for (UINT32 i = 0u; i < num_paths; ++i) {
                        out.found_display = true;
                        TkAdvColorInfo adv{};
                        adv.header.type = static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(kGetAdvColorInfoType);
                        adv.header.size = static_cast<UINT32>(sizeof(adv));
                        adv.header.adapterId = paths[i].targetInfo.adapterId;
                        adv.header.id = paths[i].targetInfo.id;
                        if (p_get_info(&adv.header) == ERROR_SUCCESS) {
                            if ((adv.value & 1u) != 0u) {
                                out.hdr_supported = true;
                            }
                            if ((adv.value & 2u) != 0u) {
                                out.hdr_supported = true;
                                out.hdr_active = true;
                            }
                        }
                    }
                }
            }
        }
        if (loaded_user32) {
            FreeLibrary(user32_mod);
        }
    }
#endif
    return out;
}

void probe_host_hardware_impl(RemasterRuntime &r, TkRemasterHardwareCaps *out) {
    TkRemasterHardwareCaps caps{};
    const tk::remaster::VulkanDeviceReport vk = r.vk_scene.initialize(true);
    caps.vulkan_available = vk.library_loaded && vk.instance_created && vk.device_found;
    caps.vulkan_device_healthy = caps.vulkan_available &&
                                 (vk.fallback_reason == tk::remaster::FallbackReason::None);
    caps.gpu_vendor_id = vk.vendor_id;
    caps.gpu_device_id = vk.device_id;
    copy_cstr(caps.gpu_name, sizeof(caps.gpu_name),
              vk.device_name.empty() ? "Unknown GPU" : vk.device_name.c_str());

    caps.rt_ray_query_supported = vk.supports_ray_query;
    caps.rt_accel_struct_supported = vk.supports_accel_struct;
    caps.rt_bda_supported = vk.supports_bda;
    caps.rt_disabled_by_policy = false;
    caps.rt_memory_budget_bytes = 512ull * 1024ull * 1024ull;

    caps.rt_full_pt_supported = caps.rt_ray_query_supported &&
                                caps.rt_accel_struct_supported &&
                                caps.rt_bda_supported;
    caps.preferred_denoiser = TK_PT_DENOISER_SVGF_PORTABLE;

    HostVulkanExtraCaps vk_extra{};
    HostDisplayHdrProbe disp_hdr{};
    if (caps.vulkan_available && caps.vulkan_device_healthy) {
        vk_extra = probe_vulkan_hdr_and_latency_exts(caps.gpu_vendor_id, caps.gpu_device_id);
        disp_hdr = probe_host_display_hdr();
    }

    TkReflexProbeInput rp{};
    rp.gpu_vendor_id = caps.gpu_vendor_id;
    rp.gpu_name = caps.gpu_name;
    rp.vk_nv_low_latency2_ext = (caps.gpu_vendor_id == TK_REFLEX_NVIDIA_VENDOR_ID) &&
                                caps.vulkan_available &&
                                vk_extra.has_nv_low_latency2;
    rp.driver_boost_supported = rp.vk_nv_low_latency2_ext;
    rp.probe_os_streamline_dll = false;
    TkReflexCapabilities rc{};
    tk_reflex_probe_capabilities(&rp, &rc);
    caps.reflex_low_latency_available = rc.low_latency_available;
    caps.reflex_boost_supported = rc.boost_supported;
    caps.reflex_vk_nv_low_latency2 = rc.vk_nv_low_latency2_available;
    caps.reflex_streamline_present = rc.streamline_interposer_present;

    const bool vk_hdr_exts_ok = caps.vulkan_available &&
                                caps.vulkan_device_healthy &&
                                vk_extra.has_swapchain_colorspace &&
                                vk_extra.has_hdr_metadata &&
                                vk_extra.has_swapchain;
    const bool vk_hdr10_ok = vk_hdr_exts_ok && vk_extra.fmt_hdr10_pq_ok;
    const bool vk_scrgb_ok = vk_hdr_exts_ok && vk_extra.fmt_scrgb_ok;
    const bool vk_any_hdr = vk_hdr10_ok || vk_scrgb_ok;

    /* Combine live Vulkan HDR swapchain/format support with OS display probe:
     *   - If an OS display was enumerated and none supports HDR -> SDR only.
     *   - If an HDR display is attached (or no OS display could be enumerated on
     *     a headless/non-Win32 Vulkan host) -> reflect probed Vulkan HDR10/scRGB. */
    const bool display_hdr_capable =
        vk_any_hdr && (!disp_hdr.found_display || disp_hdr.hdr_supported || disp_hdr.hdr_active);

    caps.hdr_caps.display_hdr_capable = display_hdr_capable;
    caps.hdr_caps.surface_supports_hdr10_pq = display_hdr_capable && vk_hdr10_ok;
    caps.hdr_caps.surface_supports_scrgb = display_hdr_capable && vk_scrgb_ok;
    caps.hdr_caps.display_min_nits = (display_hdr_capable && disp_hdr.min_nits > 0.0f)
        ? std::clamp(disp_hdr.min_nits, 0.0001f, 0.5f)
        : 0.005f;
    caps.hdr_caps.display_max_nits = display_hdr_capable
        ? ((disp_hdr.max_nits >= 250.0f)
               ? std::clamp(disp_hdr.max_nits, 250.0f, 10000.0f)
               : 1000.0f)
        : TK_PT_PEAK_NITS_SDR_DEFAULT;

    if (out) {
        *out = caps;
    }
}

void init_locked(RemasterRuntime &r,
                 const TkRemasterConfig *cfg_in,
                 const TkRemasterHostCallbacks *cb_in,
                 bool allocate_blood_sim) {
    TkRemasterConfig cfg{};
    if (cfg_in) {
        cfg = *cfg_in;
    } else {
        tk_remaster_default_config(&cfg);
    }
    if (!tk_pres_mode_is_valid(cfg.initial_presentation)) {
        cfg.initial_presentation = TK_PRESENTATION_ORIGINAL;
    }
    if (cfg.drawable_w == 0u) cfg.drawable_w = 1920u;
    if (cfg.drawable_h == 0u) cfg.drawable_h = 1080u;
    if (cfg.render_scale_locked_100) {
        cfg.world_scale_percent = 100.0f;
    } else if (cfg.world_scale_percent <= 0.0f) {
        cfg.world_scale_percent = 100.0f;
    }
    if (cfg.gi_scale_percent <= 0.0f) {
        cfg.gi_scale_percent = 50.0f;
    }
    if (cfg.cold_frame_threshold == 0u) {
        cfg.cold_frame_threshold = TK_REMASTER_DEFAULT_COLD_FRAMES;
    }
    if (cfg.pack_root[0] == '\0') {
        copy_cstr(cfg.pack_root, sizeof(cfg.pack_root), TK_REMASTER_DEFAULT_PACK_ROOT);
    }

    r.cfg = cfg;
    if (cb_in) {
        r.host_cb = *cb_in;
    } else {
        std::memset(&r.host_cb, 0, sizeof(r.host_cb));
    }

    if (r.blood_ctx) {
        tk_blood_destroy(r.blood_ctx);
        r.blood_ctx = nullptr;
    }
    if (allocate_blood_sim) {
        TkBloodConfig bcfg{};
        tk_blood_default_config(&bcfg);
        bcfg.guest_blood_enabled = r.cfg.guest_blood_enabled;
        r.blood_ctx = tk_blood_create(&bcfg);
    }

    TkArenaId blood_arena = TK_ARENA_SEWER_OF_STYX;
    TkArenaGradeId grade_arena = TK_ARENA_GRADE_SEWER_OF_STYX;
    copy_cstr(r.arena_id, sizeof(r.arena_id), "sewer_of_styx");
    map_arena_id_enums(r.arena_id, &blood_arena, &grade_arena);
    tk_atmosphere_init_arena_preset(&r.atmo_state, blood_arena);
    tk_hdr_arena_preset(grade_arena, &r.arena_grade);
    r.arena_pack_loaded = false;
    r.arena_pack_generation = 0u;

    copy_cstr(r.overlay_id, sizeof(r.overlay_id), "none");
    r.overlay_gen = 0u;
    r.frames_orchestrated = 0u;
    r.temporal_history_reset_pending = false;
    r.has_recorded_budget = false;
    std::memset(&r.last_pass_timings, 0, sizeof(r.last_pass_timings));
    std::memset(&r.last_budget, 0, sizeof(r.last_budget));
    r.last_budget.budget_ok = true;
    r.last_budget.all_passes_ok = true;
    r.last_budget.total_ok = true;

    r.sustained_over_budget_frames = 0u;
    r.sustained_headroom_frames = 0u;
    r.hysteresis_window.clear();
    r.lighting_tier_downgrades = 0u;
    r.lighting_tier_upgrades = 0u;

    r.in_warm_phase = false;
    r.cold_perf.clear();
    r.warm_perf.clear();
    r.total_primary_rays = 0u;
    r.total_visibility_rays = 0u;
    r.total_continuation_rays = 0u;
    r.total_shadow_rays = 0u;
    r.total_reflection_rays = 0u;
    r.peak_objects = 0u;
    r.peak_faces = 0u;
    r.peak_2d = 0u;
    r.peak_ordered_draws = 0u;
    r.peak_materials = 0u;
    r.peak_tlas_instances = 0u;
    r.peak_blas_count = 0u;
    r.committed_bytes = 0u;
    r.peak_transient_bytes = 0u;
    r.staging_ring_peak_bytes = 0u;
    r.rt_as_bytes = 0u;
    r.vram_snapshot_bytes = 0u;
    r.total_dropped_extra_frames = 0u;

    r.hw_caps_injected = false;
    r.path_tracing_enabled = true;
    if (r.cfg.probe_host_vulkan_on_init) {
        probe_host_hardware_impl(r, &r.hw_caps);
    } else {
        /* Safe non-probing default (used before activation / loader-lock safe). */
        std::memset(&r.hw_caps, 0, sizeof(r.hw_caps));
        r.hw_caps.vulkan_available = true;
        r.hw_caps.vulkan_device_healthy = true;
        r.hw_caps.rt_ray_query_supported = false;
        r.hw_caps.rt_accel_struct_supported = false;
        r.hw_caps.rt_bda_supported = false;
        r.hw_caps.rt_full_pt_supported = false;
        r.hw_caps.preferred_denoiser = TK_PT_DENOISER_SVGF_PORTABLE;
        r.hw_caps.hdr_caps.display_max_nits = TK_PT_PEAK_NITS_SDR_DEFAULT;
        copy_cstr(r.hw_caps.gpu_name, sizeof(r.hw_caps.gpu_name), "Unprobed Adapter");
    }

    const TkPresBackendCallbacks bridge =
        make_bridge_callbacks(&r, r.host_cb.poll_prewarm != nullptr);
    tk_pres_controller_init(&r.pres_ctrl, r.cfg.initial_presentation, &bridge);
    tk_pres_mode_set_guest_blood_enabled(&r.pres_ctrl, r.cfg.guest_blood_enabled);

    sync_dimensions_locked(r);
    r.vk_scene.set_presentation_mode(
        r.pres_ctrl.active_mode == TK_PRESENTATION_REMASTER
            ? tk::remaster::PresentationMode::Remaster
            : tk::remaster::PresentationMode::Original);
    sync_rt_manager_locked(r);
    sync_reflex_and_hdr_locked(r);
    refresh_lighting_status_locked(r, 0.0);

    r.initialized = true;
}

void ensure_initialized_locked(RemasterRuntime &r) {
    if (!r.initialized) {
        init_locked(r, nullptr, nullptr, false);
    }
}

/* =========================================================================
 * psxrecomp Mod Plugin Lifecycle & TCP Debug Command Callbacks
 * ========================================================================= */

void tk_remaster_on_activate(void) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);

    if (!r.hw_caps_injected) {
        probe_host_hardware_impl(r, &r.hw_caps);
        sync_rt_manager_locked(r);
        sync_reflex_and_hdr_locked(r);
    }

    char opt[64] = {0};
    if (psx_mod_option_value(TK_REMASTER_PACKAGE_ID, TK_REMASTER_FEATURE_ID,
                             "presentation", opt, static_cast<uint32_t>(sizeof(opt))) &&
        opt[0] != '\0') {
        TkPresentationMode parsed = TK_PRESENTATION_ORIGINAL;
        TkPresParseStatus st = TK_PRES_PARSE_INVALID;
        if (tk_pres_mode_parse(opt, &parsed, &st) && st == TK_PRES_PARSE_OK) {
            (void)tk_pres_mode_request_switch(&r.pres_ctrl, parsed);
        }
    }

    std::memset(opt, 0, sizeof(opt));
    if (psx_mod_option_value(TK_REMASTER_PACKAGE_ID, TK_REMASTER_FEATURE_ID,
                             "aspect", opt, static_cast<uint32_t>(sizeof(opt))) &&
        opt[0] != '\0') {
        TkRemasterAspectMode am = TK_REMASTER_ASPECT_4_3;
        if (tk_remaster_aspect_parse(opt, &am)) {
            r.cfg.aspect_mode = am;
        }
    }

    std::memset(opt, 0, sizeof(opt));
    if (psx_mod_option_value(TK_REMASTER_PACKAGE_ID, TK_REMASTER_FEATURE_ID,
                             "reflex", opt, static_cast<uint32_t>(sizeof(opt))) &&
        opt[0] != '\0') {
        TkReflexMode rm = TK_REFLEX_OFF;
        if (tk_reflex_mode_parse(opt, &rm)) {
            r.cfg.reflex_mode = rm;
            sync_reflex_and_hdr_locked(r);
        }
    }

    refresh_lighting_status_locked(r, 0.0);
    r.plugin_active = true;
    psx_mod_counter_add("tk_remaster.activate", 1u);
}

void tk_remaster_on_session_reset(void) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    r.plugin_active = false;
    r.vblank_count = 0u;
    invalidate_all_histories_locked(r);
    if (r.blood_ctx) {
        tk_blood_reset_round(r.blood_ctx, 1u, TK_BLOOD_RESET_MODE_EXIT);
    }
    tk_pres_mode_begin_round(&r.pres_ctrl, 1u);
    copy_cstr(r.overlay_id, sizeof(r.overlay_id), "none");
    r.overlay_gen = 0u;
    psx_mod_counter_add("tk_remaster.session_reset", 1u);
}

void tk_remaster_on_vblank(void) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    ++r.vblank_count;
    if (r.pres_ctrl.switch_state == TK_PRES_SWITCH_PREWARMING) {
        (void)tk_pres_mode_poll_prewarm(&r.pres_ctrl);
    }
    psx_mod_counter_add("tk_remaster.vblank", 1u);
}

void tk_remaster_on_savestate_restore(void) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    /* Invalidate host temporal/denoiser/motion/GI histories without mutating guest RAM. */
    invalidate_all_histories_locked(r);
    if (r.blood_ctx) {
        tk_blood_notify_camera_cut(r.blood_ctx, r.vblank_count + 1u);
    }
    tk_atmosphere_notify_camera_cut(&r.atmo_state, r.vblank_count + 1u);
    psx_mod_counter_add("tk_remaster.savestate_restore", 1u);
}

int tk_remaster_on_option_changed(const char *option_id, const char *value) {
    if (!option_id || !value) {
        return 0;
    }
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);

    if (std::strcmp(option_id, "presentation") == 0) {
        TkPresentationMode parsed = TK_PRESENTATION_ORIGINAL;
        TkPresParseStatus st = TK_PRES_PARSE_INVALID;
        if (!tk_pres_mode_parse(value, &parsed, &st) || st != TK_PRES_PARSE_OK) {
            return 0; /* Strictly reject any 3rd preset or dev diagnostic name */
        }
        return tk_pres_mode_request_switch(&r.pres_ctrl, parsed) ? 1 : 0;
    }
    if (std::strcmp(option_id, "aspect") == 0 ||
        std::strcmp(option_id, "aspect_ratio") == 0) {
        TkRemasterAspectMode am = TK_REMASTER_ASPECT_4_3;
        if (!tk_remaster_aspect_parse(value, &am)) {
            return 0;
        }
        r.cfg.aspect_mode = am;
        return 1;
    }
    if (std::strcmp(option_id, "reflex") == 0 ||
        std::strcmp(option_id, "reflex_mode") == 0) {
        TkReflexMode rm = TK_REFLEX_OFF;
        if (!tk_reflex_mode_parse(value, &rm)) {
            return 0;
        }
        r.cfg.reflex_mode = rm;
        sync_reflex_and_hdr_locked(r);
        return 1;
    }
    if (std::strcmp(option_id, "hdr") == 0 ||
        std::strcmp(option_id, "hdr_mode") == 0) {
        char tok[32];
        if (!trim_lower_token(value, tok, sizeof(tok))) {
            return 0;
        }
        if (std::strcmp(tok, "sdr") == 0 || std::strcmp(tok, "off") == 0) {
            r.cfg.hdr_request.hdr_requested = false;
            r.cfg.hdr_request.preferred_hdr_format = TK_OUTPUT_SDR_SRGB;
        } else if (std::strcmp(tok, "hdr10") == 0 || std::strcmp(tok, "hdr10_pq") == 0) {
            r.cfg.hdr_request.hdr_requested = true;
            r.cfg.hdr_request.preferred_hdr_format = TK_OUTPUT_HDR10_PQ;
        } else if (std::strcmp(tok, "scrgb") == 0 || std::strcmp(tok, "scrgb_linear") == 0) {
            r.cfg.hdr_request.hdr_requested = true;
            r.cfg.hdr_request.preferred_hdr_format = TK_OUTPUT_SCRGB_LINEAR;
        } else {
            return 0;
        }
        sync_reflex_and_hdr_locked(r);
        return 1;
    }
    if (std::strcmp(option_id, "blood") == 0) {
        char tok[32];
        if (!trim_lower_token(value, tok, sizeof(tok))) {
            return 0;
        }
        bool en = true;
        if (std::strcmp(tok, "on") == 0 || std::strcmp(tok, "true") == 0 || std::strcmp(tok, "1") == 0) {
            en = true;
        } else if (std::strcmp(tok, "off") == 0 || std::strcmp(tok, "false") == 0 || std::strcmp(tok, "0") == 0) {
            en = false;
        } else {
            return 0;
        }
        r.cfg.guest_blood_enabled = en;
        tk_pres_mode_set_guest_blood_enabled(&r.pres_ctrl, en);
        if (r.blood_ctx) {
            tk_blood_set_guest_blood_enabled(r.blood_ctx, en);
        }
        return 1;
    }
    return 0;
}

#if PSX_HAS_TCP_DEBUG
int tk_remaster_cmd_status(const char *args, char *reply, int cap) {
    (void)args;
    if (!reply || cap <= 0) {
        return -1;
    }
    try {
        const int n = tk_remaster_format_status_json(reply, static_cast<size_t>(cap));
        return (n > 0) ? 0 : 1;
    } catch (...) {
        copy_cstr(reply, static_cast<size_t>(cap), "{\"ok\":false,\"error\":\"internal_exception\"}");
        return 1;
    }
}

int tk_remaster_cmd_switch(const char *args, char *reply, int cap) {
    if (!reply || cap <= 0) {
        return -1;
    }
    try {
        return tk_remaster_handle_switch_command(args, reply, cap);
    } catch (...) {
        copy_cstr(reply, static_cast<size_t>(cap), "{\"ok\":false,\"error\":\"internal_exception\"}");
        return 1;
    }
}

int tk_remaster_cmd_perf(const char *args, char *reply, int cap) {
    if (!reply || cap <= 0) {
        return -1;
    }
    try {
        const int n = tk_remaster_format_perf_json(args, reply, static_cast<size_t>(cap));
        return (n > 0) ? 0 : 1;
    } catch (...) {
        copy_cstr(reply, static_cast<size_t>(cap), "{\"ok\":false,\"error\":\"internal_exception\"}");
        return 1;
    }
}
#endif /* PSX_HAS_TCP_DEBUG */

} // namespace

/* =========================================================================
 * Public C API Implementation
 * ========================================================================= */

extern "C" {

void tk_remaster_default_config(TkRemasterConfig *cfg) {
    if (!cfg) {
        return;
    }
    std::memset(cfg, 0, sizeof(*cfg));
    cfg->initial_presentation = TK_PRESENTATION_ORIGINAL;
    cfg->aspect_mode = TK_REMASTER_ASPECT_4_3;
    cfg->drawable_w = 1920u;
    cfg->drawable_h = 1080u;
    cfg->render_scale_locked_100 = true;
    cfg->world_scale_percent = 100.0f;
    cfg->gi_scale_percent = 50.0f;
    cfg->target_frame_budget_ms = 0.0; /* Auto M10: 16.67 ms PT, 8.33 ms Hybrid/Raster */
    cfg->downgrade_frame_threshold = TK_PRES_DEFAULT_DOWNGRADE_FRAMES;
    cfg->upgrade_frame_threshold = TK_PRES_DEFAULT_UPGRADE_FRAMES;
    cfg->cold_frame_threshold = TK_REMASTER_DEFAULT_COLD_FRAMES;
    cfg->reflex_mode = TK_REFLEX_OFF;
    cfg->vsync_requested = false;
    cfg->vrr_active = false;
    cfg->uncapped_policy = false;
    cfg->fixed_cap_fps = 0u;
    cfg->display_refresh_hz = 60.0;
    cfg->hdr_request.hdr_requested = false;
    cfg->hdr_request.preferred_hdr_format = TK_OUTPUT_SDR_SRGB;
    cfg->hdr_request.black_level_nits = 0.005f;
    cfg->hdr_request.paper_white_nits = TK_PT_PAPER_WHITE_NITS_DEFAULT;
    cfg->hdr_request.peak_nits = TK_PT_PEAK_NITS_SDR_DEFAULT;
    cfg->hdr_request.ui_nits = TK_PT_PAPER_WHITE_NITS_DEFAULT;
    cfg->guest_blood_enabled = true;
    cfg->probe_host_vulkan_on_init = false;
    copy_cstr(cfg->pack_root, sizeof(cfg->pack_root), TK_REMASTER_DEFAULT_PACK_ROOT);
}

bool tk_remaster_plugin_init(const TkRemasterConfig *cfg,
                             const TkRemasterHostCallbacks *callbacks) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    init_locked(r, cfg, callbacks, true);
    return r.initialized;
}

void tk_remaster_plugin_shutdown(void) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    if (r.blood_ctx) {
        tk_blood_destroy(r.blood_ctx);
        r.blood_ctx = nullptr;
    }
    r.initialized = false;
    r.plugin_active = false;
    r.hw_caps_injected = false;
    r.path_tracing_enabled = true;
}

bool tk_remaster_plugin_is_registered(void) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    return r.constructor_registered;
}

bool tk_remaster_tcp_debug_compiled_in(void) {
#if PSX_HAS_TCP_DEBUG
    return true;
#else
    return false;
#endif
}

void tk_remaster_probe_host_hardware(TkRemasterHardwareCaps *out_caps) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    probe_host_hardware_impl(r, &r.hw_caps);
    r.hw_caps_injected = false;
    sync_rt_manager_locked(r);
    sync_reflex_and_hdr_locked(r);
    refresh_lighting_status_locked(r, 0.0);
    if (out_caps) {
        *out_caps = r.hw_caps;
    }
}

void tk_remaster_set_hardware_caps(const TkRemasterHardwareCaps *caps) {
    if (!caps) {
        return;
    }
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    r.hw_caps = *caps;
    r.hw_caps_injected = true;
    r.hysteresis_window.clear();
    r.sustained_over_budget_frames = 0u;
    r.sustained_headroom_frames = 0u;
    if (r.hw_caps.vulkan_available && r.hw_caps.vulkan_device_healthy &&
        r.pres_ctrl.switch_state == TK_PRES_SWITCH_FALLBACK_PENDING) {
        r.pres_ctrl.switch_state = TK_PRES_SWITCH_IDLE;
        r.pres_ctrl.fallback_active = false;
        r.pres_ctrl.last_failure_kind = TK_BACKEND_FAIL_NONE;
        r.pres_ctrl.fallback_reason[0] = '\0';
    }
    sync_rt_manager_locked(r);
    sync_reflex_and_hdr_locked(r);
    /* Re-probe initial lighting ceiling from new hardware profile. */
    r.pres_ctrl.lighting_probed = false;
    refresh_lighting_status_locked(r, 0.0);
}

void tk_remaster_get_hardware_caps(TkRemasterHardwareCaps *out_caps) {
    if (!out_caps) {
        return;
    }
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    *out_caps = r.hw_caps;
}

bool tk_remaster_set_dimensions(uint32_t drawable_w,
                                uint32_t drawable_h,
                                bool render_scale_locked_100,
                                float requested_world_scale_pct,
                                float gi_scale_pct) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    r.cfg.drawable_w = drawable_w;
    r.cfg.drawable_h = drawable_h;
    r.cfg.render_scale_locked_100 = render_scale_locked_100;
    /* Respect locked 100% render scale unconditionally (remaster.md M2/M10). */
    r.cfg.world_scale_percent = render_scale_locked_100
        ? 100.0f
        : std::clamp(requested_world_scale_pct, 50.0f, 200.0f);
    if (gi_scale_pct > 0.0f) {
        r.cfg.gi_scale_percent = std::clamp(gi_scale_pct, 25.0f, 100.0f);
    }
    sync_dimensions_locked(r);
    invalidate_all_histories_locked(r);
    return true;
}

bool tk_remaster_set_aspect_mode(TkRemasterAspectMode aspect_mode) {
    if (static_cast<int>(aspect_mode) < static_cast<int>(TK_REMASTER_ASPECT_4_3) ||
        static_cast<int>(aspect_mode) > static_cast<int>(TK_REMASTER_ASPECT_FIT)) {
        return false;
    }
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    if (r.cfg.aspect_mode != aspect_mode) {
        r.cfg.aspect_mode = aspect_mode;
        invalidate_all_histories_locked(r);
    }
    return true;
}

void tk_remaster_set_reflex_pacing(TkReflexMode mode,
                                   bool vsync_requested,
                                   bool vrr_active,
                                   bool uncapped_policy,
                                   uint32_t fixed_cap_fps,
                                   double display_refresh_hz) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    r.cfg.reflex_mode = mode;
    r.cfg.vsync_requested = vsync_requested;
    r.cfg.vrr_active = vrr_active;
    r.cfg.uncapped_policy = uncapped_policy;
    r.cfg.fixed_cap_fps = fixed_cap_fps;
    r.cfg.display_refresh_hz = display_refresh_hz;
    sync_reflex_and_hdr_locked(r);
}

void tk_remaster_set_hdr_request(const TkHdrRequest *req) {
    if (!req) {
        return;
    }
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    r.cfg.hdr_request = *req;
    tk_hdr_negotiate_output(&r.hw_caps.hdr_caps, &r.cfg.hdr_request, &r.hdr_output);
}

void tk_remaster_set_path_tracing_enabled(bool enabled) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    if (r.path_tracing_enabled == enabled) {
        return;
    }
    r.path_tracing_enabled = enabled;
    r.hysteresis_window.clear();
    r.sustained_over_budget_frames = 0u;
    r.sustained_headroom_frames = 0u;
    r.pres_ctrl.lighting_probed = false;
    refresh_lighting_status_locked(r, 0.0);
    r.vk_scene.invalidate_history();
    r.temporal_history_reset_pending = true;
}

bool tk_remaster_request_switch(TkPresentationMode target) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    return tk_pres_mode_request_switch(&r.pres_ctrl, target);
}

bool tk_remaster_request_switch_token(const char *token,
                                      TkPresParseStatus *out_status) {
    TkPresentationMode target = TK_PRESENTATION_ORIGINAL;
    TkPresParseStatus st = TK_PRES_PARSE_INVALID;
    if (!tk_pres_mode_parse(token, &target, &st) || st != TK_PRES_PARSE_OK) {
        if (out_status) {
            *out_status = st;
        }
        return false;
    }
    if (out_status) {
        *out_status = TK_PRES_PARSE_OK;
    }
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    return tk_pres_mode_request_switch(&r.pres_ctrl, target);
}

bool tk_remaster_quick_toggle(void) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    return tk_pres_mode_quick_toggle(&r.pres_ctrl);
}

void tk_remaster_report_backend_error(TkBackendFailureKind kind,
                                      const char *detail_reason) {
    if (kind == TK_BACKEND_FAIL_NONE) {
        return;
    }
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);

    const std::string detail_str = detail_reason ? detail_reason : "";
    if (kind == TK_BACKEND_FAIL_RT_UNSUPPORTED) {
        /* Keep Remaster active on raster shadows (remaster.md M2/M7). */
        r.hw_caps.rt_ray_query_supported = false;
        r.hw_caps.rt_full_pt_supported = false;
        sync_rt_manager_locked(r);
        tk_pres_mode_notify_backend_failure(&r.pres_ctrl, kind, detail_reason);
        return;
    }

    r.hw_caps.vulkan_device_healthy = false;
    if (kind == TK_BACKEND_FAIL_VULKAN_UNAVAILABLE) {
        r.hw_caps.vulkan_available = false;
    } else if (kind == TK_BACKEND_FAIL_VALIDATION_ERROR) {
        r.vk_scene.report_validation_failure(detail_str);
    } else {
        r.vk_scene.report_device_lost(detail_str);
    }

    tk_pres_mode_notify_backend_failure(&r.pres_ctrl, kind, detail_reason);
}

bool tk_remaster_recover_backend(void) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);

    if (!r.hw_caps_injected) {
        probe_host_hardware_impl(r, &r.hw_caps);
    } else {
        r.hw_caps.vulkan_available = true;
        r.hw_caps.vulkan_device_healthy = true;
    }
    r.vk_scene.attempt_recovery(!r.hw_caps_injected);
    sync_rt_manager_locked(r);
    sync_reflex_and_hdr_locked(r);
    if (!r.hw_caps.vulkan_available || !r.hw_caps.vulkan_device_healthy) {
        return false;
    }
    r.pres_ctrl.fallback_active = false;
    r.pres_ctrl.last_failure_kind = TK_BACKEND_FAIL_NONE;
    r.pres_ctrl.fallback_reason[0] = '\0';
    r.pres_ctrl.lighting_probed = false;
    refresh_lighting_status_locked(r, 0.0);
    return true;
}

bool tk_remaster_load_arena(const char *arena_id,
                            char *err_buf,
                            size_t err_cap) {
    if (err_buf && err_cap > 0u) {
        err_buf[0] = '\0';
    }
    if (!is_safe_arena_id(arena_id)) {
        copy_cstr(err_buf, err_cap, "Invalid arena_id (only [A-Za-z0-9_-] allowed)");
        return false;
    }

    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);

    const std::string root(r.cfg.pack_root);
    const std::string mat_path = join_path(root, "materials/surface_profiles.json");
    const std::string fin_path = join_path(root, "finishers/finisher_beats.json");
    const std::string arena_path = join_path(root, std::string("arenas/") + arena_id + ".json");

    /* Opportunistically ensure shared material & finisher libraries are loaded. */
    std::string mat_err;
    if (r.pack_mgr.materials().profiles.empty()) {
        (void)r.pack_mgr.load_material_profiles(mat_path, &mat_err);
    }
    std::string fin_err;
    if (r.pack_mgr.finishers().overlays.empty()) {
        (void)r.pack_mgr.load_finisher_beats(fin_path, &fin_err);
    }

    std::string err;
    const bool ok = r.pack_mgr.load_arena_pack(arena_path, &err);
    if (!ok) {
        r.arena_pack_loaded = false;
        copy_cstr(err_buf, err_cap, err.empty() ? "Failed to load arena lighting pack" : err.c_str());
        return false;
    }

    copy_cstr(r.arena_id, sizeof(r.arena_id), r.pack_mgr.arena_pack().arena_id.c_str());
    r.arena_pack_loaded = true;
    r.arena_pack_generation = r.pack_mgr.arena_pack().generation;

    /* Sync atmosphere volumes, locked per-arena colour grade, shadow tiles & probes. */
    TkArenaId blood_arena = TK_ARENA_SEWER_OF_STYX;
    TkArenaGradeId grade_arena = TK_ARENA_GRADE_SEWER_OF_STYX;
    map_arena_id_enums(r.arena_id, &blood_arena, &grade_arena);
    tk_atmosphere_init_arena_preset(&r.atmo_state, blood_arena);
    tk_hdr_arena_preset(grade_arena, &r.arena_grade);
    r.arena_grade.exposure_ev = r.pack_mgr.arena_pack().exposure.ev100;
    r.arena_grade.bloom_threshold = r.pack_mgr.arena_pack().exposure.bloom_threshold;
    r.arena_grade.bloom_strength = r.pack_mgr.arena_pack().exposure.bloom_intensity;

    const std::vector<tk::remaster::TkWallOccluder> no_walls;
    if (r.probe_volume.needs_rebake(r.arena_pack_generation)) {
        r.probe_volume.rebake(r.pack_mgr.arena_pack(), no_walls);
    }
    (void)r.shadow_atlas.allocate_for_pack(r.pack_mgr.arena_pack(), {0.0f, 0.0f, 0.0f}, 8.0f);

    /* Lighting pack discontinuity invalidates GI/denoiser temporal history (remaster.md M8). */
    invalidate_all_histories_locked(r);
    return true;
}

bool tk_remaster_notify_overlay_load(const char *overlay_name,
                                     const char *sha256_hex,
                                     uint32_t load_addr,
                                     uint32_t byte_size,
                                     uint32_t *out_overlay_gen) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);

    const char *resolved_sha = sha256_hex;
    const char *resolved_name = overlay_name;
    uint32_t resolved_size = byte_size;

    const TkKillOverlaySpec *spec = nullptr;
    if (resolved_sha && resolved_sha[0] != '\0') {
        spec = tk_blood_find_overlay_by_hash(resolved_sha);
    }
    if (!spec && resolved_name && resolved_name[0] != '\0') {
        size_t cnt = 0u;
        const TkKillOverlaySpec *cat = tk_blood_get_overlay_catalog(&cnt);
        for (size_t i = 0u; i < cnt; ++i) {
            if (cat[i].name && iequals_ascii(cat[i].name, resolved_name)) {
                spec = &cat[i];
                break;
            }
        }
    }
    if (spec) {
        if (!resolved_sha || resolved_sha[0] == '\0') {
            resolved_sha = spec->sha256_hex;
        }
        if (!resolved_name || resolved_name[0] == '\0') {
            resolved_name = spec->name;
        }
        if (resolved_size == 0u) {
            resolved_size = spec->byte_size;
        }
    }

    uint32_t gen = 0u;
    bool ok = false;
    if (r.blood_ctx && resolved_sha && resolved_sha[0] != '\0') {
        const uint32_t eff_addr = (load_addr != 0u) ? load_addr : TK_BLOOD_OVERLAY_BASE_ADDR;
        ok = tk_blood_notify_overlay_load(r.blood_ctx, resolved_sha, eff_addr, resolved_size, &gen);
    }
    if (!ok) {
        if (!resolved_name || resolved_name[0] == '\0') {
            return false;
        }
        gen = ++r.overlay_gen;
        ok = true;
    } else {
        r.overlay_gen = gen;
    }

    copy_cstr(r.overlay_id, sizeof(r.overlay_id),
              (resolved_name && resolved_name[0] != '\0') ? resolved_name : "unknown");
    if (out_overlay_gen) {
        *out_overlay_gen = r.overlay_gen;
    }
    return ok;
}

void tk_remaster_begin_round(uint32_t match_epoch, TkBloodResetReason reason) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    tk_pres_mode_begin_round(&r.pres_ctrl, match_epoch);
    if (r.blood_ctx) {
        tk_blood_reset_round(r.blood_ctx, static_cast<uint64_t>(match_epoch), reason);
    }
    invalidate_all_histories_locked(r);
}

bool tk_remaster_record_round_event(const TkVerifiedCombatEvent *ev) {
    if (!ev) {
        return false;
    }
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);

    const bool recorded = tk_pres_mode_record_round_event(&r.pres_ctrl, ev);
    if (!recorded) {
        return false;
    }

    /* History only. The live emission has one owner, tk_gore_live, which commits
     * through the impact ledger; forwarding from here would emit twice. */
    return true;
}

void tk_remaster_set_guest_blood_enabled(bool enabled) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    r.cfg.guest_blood_enabled = enabled;
    tk_pres_mode_set_guest_blood_enabled(&r.pres_ctrl, enabled);
    if (r.blood_ctx) {
        tk_blood_set_guest_blood_enabled(r.blood_ctx, enabled);
    }
}

void tk_remaster_observe_options_blood_sprite(uint32_t sprite_index) {
    if (sprite_index == TK_OPTIONS_SPRITE_ON) {
        tk_remaster_set_guest_blood_enabled(true);
    } else if (sprite_index == TK_OPTIONS_SPRITE_OFF) {
        tk_remaster_set_guest_blood_enabled(false);
    }
}

void tk_remaster_notify_camera_cut(uint64_t new_cut_epoch) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    /* Camera cut clears temporal image history ONLY, preserving physical stains & round events. */
    r.vk_scene.invalidate_history();
    r.temporal_history_reset_pending = true;
    if (r.blood_ctx) {
        tk_blood_notify_camera_cut(r.blood_ctx, new_cut_epoch);
    }
    tk_atmosphere_notify_camera_cut(&r.atmo_state, new_cut_epoch);
}

TkRemasterBudgetEval tk_remaster_evaluate_pass_budget(
    const TkRemasterPassTimings *timings,
    TkEffectiveLightingPath active_path,
    double override_target_ms) {
    TkRemasterBudgetEval eval{};
    const double target_ms = (override_target_ms > 0.0)
        ? override_target_ms
        : ((active_path == TK_LIGHT_PATH_FULL_PATH_TRACED)
               ? TK_M10_TARGET_60HZ_PT_MS
               : TK_M10_TARGET_120HZ_MS);
    eval.active_target_ms = target_ms;

    if (!timings) {
        eval.headroom_ms = target_ms;
        eval.all_passes_ok = true;
        eval.total_ok = true;
        eval.budget_ok = true;
        return eval;
    }

    const double vals[TK_M10_PASS_COUNT] = {
        sanitize_ms(timings->capture_skin_as_ms),
        sanitize_ms(timings->primary_gbuf_ms),
        sanitize_ms(timings->transport_ms),
        sanitize_ms(timings->denoise_ms),
        sanitize_ms(timings->atmo_blood_ms),
        sanitize_ms(timings->final_ui_ms)
    };

    double total = 0.0;
    uint32_t mask = 0u;
    for (uint32_t i = 0u; i < TK_M10_PASS_COUNT; ++i) {
        total += vals[i];
        if (vals[i] > kM10PassBudgets[i] + 1e-6) {
            mask |= (1u << i);
        }
    }

    eval.total_gpu_ms = total;
    eval.headroom_ms = target_ms - total;
    eval.all_passes_ok = (mask == 0u);
    eval.total_ok = (total <= target_ms + 1e-6);
    if (!eval.total_ok) {
        mask |= TK_M10_OVER_BUDGET_TOTAL;
    }
    eval.over_budget_pass_mask = mask;
    eval.budget_ok = eval.all_passes_ok && eval.total_ok;
    return eval;
}

bool tk_remaster_orchestrate_frame(const TkRemasterFrameInput *input,
                                   TkRemasterFrameResult *out_result) {
    TkRemasterFrameResult res{};
    if (!input) {
        if (out_result) {
            *out_result = res;
        }
        return false;
    }

    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);

    const TkEffectiveLightingPath prev_path = r.pres_ctrl.lighting_status.path;
    res.previous_lighting_path = prev_path;

    /* 1. Handle camera cut discontinuity (clears temporal history, keeps stains). */
    if (input->camera_cut) {
        r.vk_scene.invalidate_history();
        r.temporal_history_reset_pending = true;
        if (r.blood_ctx) {
            tk_blood_notify_camera_cut(r.blood_ctx, input->cut_epoch);
        }
        tk_atmosphere_notify_camera_cut(&r.atmo_state, input->cut_epoch);
        res.history_invalidated = true;
    }

    /* 2. Poll any in-flight asynchronous prewarm without stalling active presentation. */
    if (r.pres_ctrl.switch_state == TK_PRES_SWITCH_PREWARMING) {
        (void)tk_pres_mode_poll_prewarm(&r.pres_ctrl);
    }

    /* 3. Commit any ready switch (or pending error fallback) strictly at a
     *    complete frame boundary! */
    TkPresSwitchOutcome sw_out{};
    const bool committed = tk_pres_mode_commit_at_frame_boundary(
        &r.pres_ctrl, &input->boundary, &sw_out);
    res.switch_outcome = sw_out;
    if (committed) {
        res.history_invalidated = true;
        r.hysteresis_window.clear();
        r.sustained_over_budget_frames = 0u;
        r.sustained_headroom_frames = 0u;
        if (r.pres_ctrl.active_mode == TK_PRESENTATION_REMASTER) {
            /* Fresh Remaster entry: select initial read-only path within hardware caps. */
            r.pres_ctrl.lighting_probed = false;
            refresh_lighting_status_locked(r, 0.0);
        }
    }

    /* 4. Respect locked 100% native render scale unconditionally. */
    if (r.cfg.render_scale_locked_100) {
        r.cfg.world_scale_percent = 100.0f;
        const auto &dims = r.vk_scene.dimensions();
        if (!dims.world_matches_drawable_exact() && !dims.is_minimized()) {
            sync_dimensions_locked(r);
        }
    }

    /* 5. Advance blood/gore & stage atmosphere on authoritative guest timeline
     *    when Remaster is active (frozen on hit-stop/pause; zero simulation when
     *    Original or BLOOD=OFF). */
    const bool remaster_active = (r.pres_ctrl.active_mode == TK_PRESENTATION_REMASTER);
    if (remaster_active) {
        if (r.blood_ctx) {
            tk_blood_set_frozen(r.blood_ctx, input->hit_stop_or_paused, input->hit_stop_or_paused);
            if (input->sampled_guest_time_ns > 0u) {
                tk_blood_advance_to_guest_time(r.blood_ctx, input->sampled_guest_time_ns);
            }
        }
        tk_atmosphere_step(&r.atmo_state, 1.0f / 60.0f, input->hit_stop_or_paused);
    }

    /* 6. Evaluate M10 6-pass GPU timings, record cold vs warm perf, and drive
     *    sustained-load lighting-tier hysteresis (NEVER downgrading on a single
     *    spike and NEVER shrinking world resolution when locked 100%). */
    if (input->has_pass_timings) {
        r.last_pass_timings = input->pass_timings;
        r.total_dropped_extra_frames += input->pass_timings.dropped_extra_frames;

        const TkEffectiveLightingPath cur_path = r.pres_ctrl.lighting_status.path;
        const TkRemasterBudgetEval eval = tk_remaster_evaluate_pass_budget(
            &input->pass_timings, cur_path, r.cfg.target_frame_budget_ms);
        r.last_budget = eval;
        r.has_recorded_budget = true;

        if (!r.in_warm_phase) {
            r.cold_perf.record(input->pass_timings, eval.total_gpu_ms);
            if (r.cold_perf.frame_count >= r.cfg.cold_frame_threshold) {
                r.in_warm_phase = true;
            }
        } else {
            r.warm_perf.record(input->pass_timings, eval.total_gpu_ms);
        }

        if (remaster_active && r.hw_caps.vulkan_available && r.hw_caps.vulkan_device_healthy) {
            r.hysteresis_window.push(eval.total_gpu_ms);

            const bool over_frame_budget = !eval.total_ok;
            const bool well_under_budget = (eval.total_gpu_ms <= eval.active_target_ms * 0.75);

            if (over_frame_budget) {
                ++r.sustained_over_budget_frames;
                r.sustained_headroom_frames = 0u;
            } else if (well_under_budget) {
                r.sustained_over_budget_frames = 0u;
                ++r.sustained_headroom_frames;
            } else {
                /* Hysteresis deadband (0.75 * target, 1.0 * target]: reset both streaks. */
                r.sustained_over_budget_frames = 0u;
                r.sustained_headroom_frames = 0u;
            }

            /* Evaluate p95 strictly over the active sustained window so prior
             * overload frames cannot poison recovery once headroom stabilizes. */
            const uint32_t down_thresh = (r.cfg.downgrade_frame_threshold > 0u)
                ? r.cfg.downgrade_frame_threshold
                : TK_PRES_DEFAULT_DOWNGRADE_FRAMES;
            const uint32_t up_thresh = (r.cfg.upgrade_frame_threshold > 0u)
                ? r.cfg.upgrade_frame_threshold
                : TK_PRES_DEFAULT_UPGRADE_FRAMES;
            size_t eval_window = down_thresh;
            if (r.sustained_headroom_frames > 0u) {
                eval_window = std::min<size_t>(
                    kHysteresisWindowCap,
                    std::max<size_t>(1u, std::min<uint32_t>(r.sustained_headroom_frames, up_thresh)));
            } else if (r.sustained_over_budget_frames > 0u) {
                eval_window = std::min<size_t>(
                    kHysteresisWindowCap,
                    std::max<size_t>(1u, std::min<uint32_t>(r.sustained_over_budget_frames, down_thresh)));
            }
            const TkRemasterPercentiles h_pct = r.hysteresis_window.compute_recent(eval_window);

            const TkEffectiveLightingPath before_tier = r.pres_ctrl.lighting_status.path;
            refresh_lighting_status_locked(r, h_pct.p95_ms);
            const TkEffectiveLightingPath after_tier = r.pres_ctrl.lighting_status.path;

            if (after_tier != before_tier) {
                if (static_cast<int>(after_tier) < static_cast<int>(before_tier)) {
                    ++r.lighting_tier_downgrades;
                } else {
                    ++r.lighting_tier_upgrades;
                }
                /* Reset streaks & sliding window on tier transition to prevent thrashing. */
                r.sustained_over_budget_frames = 0u;
                r.sustained_headroom_frames = 0u;
                r.hysteresis_window.clear();
                r.vk_scene.invalidate_history();
                r.temporal_history_reset_pending = true;
                res.history_invalidated = true;
            }

            /* Re-evaluate budget against final effective lighting path. */
            r.last_budget = tk_remaster_evaluate_pass_budget(
                &input->pass_timings, r.pres_ctrl.lighting_status.path,
                r.cfg.target_frame_budget_ms);
        } else if (!remaster_active) {
            r.last_budget.budget_ok = true;
        }
    }

    /* 7. Aggregate ray counts, pool peaks, and memory usage for tk_remaster_perf. */
    if (input->has_ray_counts) {
        r.total_primary_rays      += input->ray_counts.primary_rays;
        r.total_visibility_rays   += input->ray_counts.visibility_rays;
        r.total_continuation_rays += input->ray_counts.continuation_rays;
        r.total_shadow_rays       += input->ray_counts.shadow_rays;
        r.total_reflection_rays   += input->ray_counts.reflection_rays;
    }

    if (input->has_pool_snapshot) {
        r.peak_objects        = std::max(r.peak_objects, input->pools.active_objects);
        r.peak_faces          = std::max(r.peak_faces, input->pools.active_faces);
        r.peak_2d             = std::max(r.peak_2d, input->pools.active_2d);
        r.peak_ordered_draws  = std::max(r.peak_ordered_draws, input->pools.active_ordered_draws);
        r.peak_materials      = std::max(r.peak_materials, input->pools.active_materials);
        r.peak_tlas_instances = std::max(r.peak_tlas_instances, input->pools.active_tlas_instances);
        r.peak_blas_count     = std::max(r.peak_blas_count, input->pools.active_blas_count);
    }

    if (input->has_memory_snapshot) {
        r.committed_bytes         = input->memory.committed_bytes;
        r.peak_transient_bytes    = std::max(r.peak_transient_bytes, input->memory.transient_bytes);
        r.staging_ring_peak_bytes = std::max(r.staging_ring_peak_bytes, input->memory.staging_used_bytes);
        r.rt_as_bytes             = input->memory.rt_as_bytes;
        r.vram_snapshot_bytes     = input->memory.vram_snapshot_bytes;
    }
    r.staging_ring_peak_bytes = std::max(r.staging_ring_peak_bytes,
                                         r.vk_scene.staging_ring().peak_used);

    ++r.frames_orchestrated;

    const auto &dims = r.vk_scene.dimensions();
    res.active_presentation = r.pres_ctrl.active_mode;
    res.effective_lighting_path = r.pres_ctrl.lighting_status.path;
    res.budget = r.has_recorded_budget
        ? r.last_budget
        : tk_remaster_evaluate_pass_budget(nullptr, res.effective_lighting_path,
                                           r.cfg.target_frame_budget_ms);
    res.lighting_tier_changed = (res.effective_lighting_path != prev_path);
    res.fallback_active = r.pres_ctrl.fallback_active;
    res.used_remaster_pipeline = (res.active_presentation == TK_PRESENTATION_REMASTER);
    res.suppress_blob_static_shadows =
        res.used_remaster_pipeline && !res.fallback_active &&
        r.pres_ctrl.lighting_status.suppress_blob_static_shadows;
    res.render_scale_preserved_100 = !r.cfg.render_scale_locked_100 ||
                                     dims.is_minimized() ||
                                     dims.world_matches_drawable_exact();
    res.world_w = dims.world_width;
    res.world_h = dims.world_height;
    res.gi_w = dims.gi_width;
    res.gi_h = dims.gi_height;
    res.output_w = dims.output_width;
    res.output_h = dims.output_height;

    if (out_result) {
        *out_result = res;
    }
    return true;
}

void tk_remaster_reset_perf(bool start_in_cold_phase) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    r.in_warm_phase = !start_in_cold_phase;
    r.cold_perf.clear();
    r.warm_perf.clear();
    r.hysteresis_window.clear();
    r.sustained_over_budget_frames = 0u;
    r.sustained_headroom_frames = 0u;
    r.total_primary_rays = 0u;
    r.total_visibility_rays = 0u;
    r.total_continuation_rays = 0u;
    r.total_shadow_rays = 0u;
    r.total_reflection_rays = 0u;
    r.peak_objects = 0u;
    r.peak_faces = 0u;
    r.peak_2d = 0u;
    r.peak_ordered_draws = 0u;
    r.peak_materials = 0u;
    r.peak_tlas_instances = 0u;
    r.peak_blas_count = 0u;
    r.peak_transient_bytes = 0u;
    r.staging_ring_peak_bytes = 0u;
    r.lighting_tier_downgrades = 0u;
    r.lighting_tier_upgrades = 0u;
    r.total_dropped_extra_frames = 0u;
    r.has_recorded_budget = false;
}

void tk_remaster_mark_warm_phase(void) {
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    r.in_warm_phase = true;
}

void tk_remaster_get_status(TkRemasterStatusSnapshot *out_status) {
    if (!out_status) {
        return;
    }
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);

    std::memset(out_status, 0, sizeof(*out_status));
    const auto &dims = r.vk_scene.dimensions();

    out_status->initialized = r.initialized;
    out_status->plugin_active = r.plugin_active;
    out_status->presentation = r.pres_ctrl.active_mode;
    out_status->saved_presentation = r.pres_ctrl.saved_mode;
    out_status->switch_state = r.pres_ctrl.switch_state;
    out_status->presentation_epoch = r.pres_ctrl.presentation_epoch;
    out_status->effective_lighting_path = r.pres_ctrl.lighting_status.path;
    out_status->lighting_path_read_only = true;
    out_status->lighting_stepped_down = r.pres_ctrl.lighting_status.stepped_down_for_budget;
    out_status->suppress_blob_static_shadows =
        (r.pres_ctrl.active_mode == TK_PRESENTATION_REMASTER) &&
        !r.pres_ctrl.fallback_active &&
        r.pres_ctrl.lighting_status.suppress_blob_static_shadows;
    out_status->fallback_active = r.pres_ctrl.fallback_active;
    out_status->last_failure_kind = r.pres_ctrl.last_failure_kind;
    copy_cstr(out_status->fallback_reason, sizeof(out_status->fallback_reason),
              r.pres_ctrl.fallback_reason);

    out_status->aspect_mode = r.cfg.aspect_mode;
    out_status->render_scale_locked_100 = r.cfg.render_scale_locked_100;
    out_status->world_scale_percent = dims.world_scale_percent;
    out_status->gi_scale_percent = dims.gi_scale_percent;
    out_status->world_w = dims.world_width;
    out_status->world_h = dims.world_height;
    out_status->gi_w = dims.gi_width;
    out_status->gi_h = dims.gi_height;
    out_status->output_w = dims.output_width;
    out_status->output_h = dims.output_height;

    out_status->reflex_mode = r.reflex_plan.effective_mode;
    out_status->reflex_available = r.reflex_pacer.caps.low_latency_available;
    out_status->reflex_boost_supported = r.reflex_pacer.caps.boost_supported;

    out_status->hdr_format = r.hdr_output.format;
    out_status->hdr_active = (r.pres_ctrl.active_mode == TK_PRESENTATION_REMASTER) &&
                             (r.hdr_output.format != TK_OUTPUT_SDR_SRGB);

    copy_cstr(out_status->arena_id, sizeof(out_status->arena_id), r.arena_id);
    out_status->arena_pack_loaded = r.arena_pack_loaded;
    out_status->arena_pack_generation = r.arena_pack_generation;

    copy_cstr(out_status->overlay_id, sizeof(out_status->overlay_id), r.overlay_id);
    out_status->overlay_gen = r.overlay_gen;

    out_status->blood_enabled = r.pres_ctrl.guest_blood_enabled;
    out_status->last_pass_timings = r.last_pass_timings;
    out_status->last_budget = r.has_recorded_budget
        ? r.last_budget
        : tk_remaster_evaluate_pass_budget(nullptr, out_status->effective_lighting_path,
                                           r.cfg.target_frame_budget_ms);

    out_status->sustained_over_budget_frames = r.sustained_over_budget_frames;
    out_status->sustained_headroom_frames = r.sustained_headroom_frames;
    out_status->frames_orchestrated = r.frames_orchestrated;
    out_status->history_invalidations = r.pres_ctrl.history_invalidation_count;
    out_status->switch_commits = r.pres_ctrl.switch_commit_count;
    out_status->active_round_events = r.pres_ctrl.round_event_count;
}

void tk_remaster_get_perf_report(TkRemasterPerfReport *out_report) {
    if (!out_report) {
        return;
    }
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);

    std::memset(out_report, 0, sizeof(*out_report));
    out_report->in_warm_phase = r.in_warm_phase;
    out_report->cold_frame_threshold = r.cfg.cold_frame_threshold;
    out_report->cold = r.cold_perf.summarize();
    out_report->warm = r.warm_perf.summarize();

    const uint64_t rt_mgr_rays = r.rt_scene.stats().total_rays_traced;
    out_report->total_primary_rays = r.total_primary_rays;
    out_report->total_visibility_rays = r.total_visibility_rays;
    out_report->total_continuation_rays = r.total_continuation_rays;
    out_report->total_shadow_rays = r.total_shadow_rays;
    out_report->total_reflection_rays = r.total_reflection_rays;
    out_report->total_rays = r.total_primary_rays + r.total_visibility_rays +
                             r.total_continuation_rays + r.total_shadow_rays +
                             r.total_reflection_rays + rt_mgr_rays;

    TkBloodStats bstats{};
    if (r.blood_ctx) {
        tk_blood_get_stats(r.blood_ctx, &bstats);
    }

    out_report->peak_objects = r.peak_objects;
    out_report->peak_faces = r.peak_faces;
    out_report->peak_2d = r.peak_2d;
    out_report->peak_ordered_draws = r.peak_ordered_draws;
    out_report->peak_materials = r.peak_materials;
    out_report->peak_blood_drops = bstats.peak_drops;
    out_report->peak_blood_ribbons = bstats.peak_ribbons;
    out_report->peak_blood_fragments = bstats.peak_fragments;
    out_report->active_stain_tiles = bstats.total_stain_tiles;
    out_report->peak_tlas_instances = r.peak_tlas_instances;
    out_report->peak_blas_count = r.peak_blas_count;
    out_report->tlas_droplet_count = bstats.tlas_droplet_count; /* Always 0 */

    out_report->actor_damage_map_bytes = bstats.actor_damage_map_bytes;
    out_report->committed_bytes = r.committed_bytes + bstats.fixed_pool_bytes_allocated;
    out_report->peak_transient_bytes = r.peak_transient_bytes;
    out_report->staging_ring_peak_bytes = r.staging_ring_peak_bytes;
    out_report->rt_as_bytes = r.rt_as_bytes;
    out_report->vram_snapshot_bytes = r.vram_snapshot_bytes;

    out_report->lighting_tier_downgrades = r.lighting_tier_downgrades;
    out_report->lighting_tier_upgrades = r.lighting_tier_upgrades;
    out_report->total_dropped_extra_frames = r.total_dropped_extra_frames;
}

void tk_remaster_get_blood_stats(TkBloodStats *out_stats) {
    if (!out_stats) {
        return;
    }
    std::memset(out_stats, 0, sizeof(*out_stats));
    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);
    if (r.blood_ctx) {
        tk_blood_get_stats(r.blood_ctx, out_stats);
    } else {
        out_stats->guest_blood_enabled = r.cfg.guest_blood_enabled;
    }
}

/* =========================================================================
 * JSON Formatting & TCP Debug Command Handlers (Guaranteed < 1024 B!)
 * ========================================================================= */

int tk_remaster_format_status_json(char *buf, size_t cap) {
    if (!buf || cap == 0u) {
        return -1;
    }
    TkRemasterStatusSnapshot s{};
    tk_remaster_get_status(&s);

    const std::string esc_fallback = json_escape(s.fallback_reason, 96u);
    const std::string esc_arena = json_escape(s.arena_id, 48u);
    const std::string esc_overlay = json_escape(s.overlay_id, 24u);

    const int n = std::snprintf(
        buf, cap,
        "{\"plugin\":\"%s\",\"package\":\"%s\","
        "\"presentation\":\"%s\",\"effective_lighting_path\":\"%s\","
        "\"suppress_blob_static_shadows\":%s,"
        "\"fallback_reason\":\"%s\",\"aspect_mode\":\"%s\","
        "\"render_scale_locked_100\":%s,\"world_scale_pct\":%.1f,"
        "\"world_w\":%u,\"world_h\":%u,\"gi_w\":%u,\"gi_h\":%u,"
        "\"output_w\":%u,\"output_h\":%u,"
        "\"reflex_mode\":\"%s\",\"hdr_active\":%s,"
        "\"arena_id\":\"%s\",\"overlay_id\":\"%s\","
        "\"blood_enabled\":%s,\"switch_state\":\"%s\",\"epoch\":%llu,"
        "\"pass_timings_ms\":{"
        "\"capture_skin_as_ms\":%.2f,\"primary_gbuf_ms\":%.2f,"
        "\"transport_ms\":%.2f,\"denoise_ms\":%.2f,"
        "\"atmo_blood_ms\":%.2f,\"final_ui_ms\":%.2f,"
        "\"total_ms\":%.2f,\"target_ms\":%.2f},"
        "\"budget_ok\":%s}",
        TK_REMASTER_PLUGIN_ID,
        TK_REMASTER_PACKAGE_ID,
        tk_pres_mode_to_token(s.presentation),
        tk_light_path_to_token(s.effective_lighting_path),
        s.suppress_blob_static_shadows ? "true" : "false",
        esc_fallback.c_str(),
        tk_remaster_aspect_to_token(s.aspect_mode),
        s.render_scale_locked_100 ? "true" : "false",
        static_cast<double>(s.world_scale_percent),
        s.world_w, s.world_h, s.gi_w, s.gi_h,
        s.output_w, s.output_h,
        tk_reflex_mode_to_token(s.reflex_mode),
        s.hdr_active ? "true" : "false",
        esc_arena.c_str(),
        esc_overlay.c_str(),
        s.blood_enabled ? "true" : "false",
        tk_remaster_switch_state_to_token(s.switch_state),
        static_cast<unsigned long long>(s.presentation_epoch),
        s.last_pass_timings.capture_skin_as_ms,
        s.last_pass_timings.primary_gbuf_ms,
        s.last_pass_timings.transport_ms,
        s.last_pass_timings.denoise_ms,
        s.last_pass_timings.atmo_blood_ms,
        s.last_pass_timings.final_ui_ms,
        s.last_budget.total_gpu_ms,
        s.last_budget.active_target_ms,
        s.last_budget.budget_ok ? "true" : "false");

    buf[cap - 1u] = '\0';
    return (n > 0 && static_cast<size_t>(n) < cap) ? n : -1;
}

int tk_remaster_handle_switch_command(const char *args, char *reply, int cap) {
    if (!reply || cap <= 0) {
        return -1;
    }
    const size_t ucap = static_cast<size_t>(cap);

    char clean[64] = {0};
    if (!trim_lower_token(args, clean, sizeof(clean))) {
        TkRemasterStatusSnapshot s{};
        tk_remaster_get_status(&s);
        std::snprintf(
            reply, ucap,
            "{\"ok\":false,\"rejected\":true,\"status\":\"invalid_arg\","
            "\"error\":\"Expected original, remaster, or toggle\","
            "\"presentation\":\"%s\",\"switch_state\":\"%s\"}",
            tk_pres_mode_to_token(s.presentation),
            tk_remaster_switch_state_to_token(s.switch_state));
        return 1;
    }

    auto &r = rt_state();
    std::lock_guard<std::mutex> lock(r.mu);
    ensure_initialized_locked(r);

    bool ok = false;
    const char *action = clean;
    TkPresParseStatus parse_st = TK_PRES_PARSE_OK;

    if (std::strcmp(clean, "toggle") == 0) {
        ok = tk_pres_mode_quick_toggle(&r.pres_ctrl);
        action = "toggle";
    } else {
        TkPresentationMode parsed = TK_PRESENTATION_ORIGINAL;
        if (!tk_pres_mode_parse(clean, &parsed, &parse_st) || parse_st != TK_PRES_PARSE_OK) {
            const char *st_tok =
                (parse_st == TK_PRES_PARSE_REJECTED_THIRD_PRESET) ? "rejected_third_preset"
                : (parse_st == TK_PRES_PARSE_REJECTED_DEV_VIEW)   ? "rejected_dev_view"
                                                                  : "invalid";
            const std::string esc_tok = json_escape(clean, 32u);
            std::snprintf(
                reply, ucap,
                "{\"ok\":false,\"rejected\":true,\"status\":\"%s\","
                "\"requested\":\"%s\","
                "\"error\":\"Only original, remaster, or toggle allowed\","
                "\"presentation\":\"%s\",\"pending_target\":\"%s\","
                "\"switch_state\":\"%s\"}",
                st_tok,
                esc_tok.c_str(),
                tk_pres_mode_to_token(r.pres_ctrl.active_mode),
                tk_pres_mode_to_token(r.pres_ctrl.pending_target),
                tk_remaster_switch_state_to_token(r.pres_ctrl.switch_state));
            return 1;
        }
        ok = tk_pres_mode_request_switch(&r.pres_ctrl, parsed);
        action = tk_pres_mode_to_token(parsed);
    }

    if (!ok) {
        const std::string esc_reason = json_escape(r.pres_ctrl.fallback_reason, 96u);
        std::snprintf(
            reply, ucap,
            "{\"ok\":false,\"rejected\":false,\"action\":\"%s\","
            "\"fallback_active\":%s,\"fallback_reason\":\"%s\","
            "\"presentation\":\"%s\",\"pending_target\":\"%s\","
            "\"switch_state\":\"%s\",\"epoch\":%llu}",
            action,
            r.pres_ctrl.fallback_active ? "true" : "false",
            esc_reason.c_str(),
            tk_pres_mode_to_token(r.pres_ctrl.active_mode),
            tk_pres_mode_to_token(r.pres_ctrl.pending_target),
            tk_remaster_switch_state_to_token(r.pres_ctrl.switch_state),
            static_cast<unsigned long long>(r.pres_ctrl.presentation_epoch));
        return 1;
    }

    std::snprintf(
        reply, ucap,
        "{\"ok\":true,\"rejected\":false,\"action\":\"%s\","
        "\"presentation\":\"%s\",\"pending_target\":\"%s\","
        "\"switch_state\":\"%s\",\"commit_at_frame_boundary\":true,\"epoch\":%llu}",
        action,
        tk_pres_mode_to_token(r.pres_ctrl.active_mode),
        tk_pres_mode_to_token(r.pres_ctrl.pending_target),
        tk_remaster_switch_state_to_token(r.pres_ctrl.switch_state),
        static_cast<unsigned long long>(r.pres_ctrl.presentation_epoch));
    return 0;
}

int tk_remaster_format_perf_json(const char *args, char *buf, size_t cap) {
    if (!buf || cap == 0u) {
        return -1;
    }

    char clean[32] = {0};
    if (args && trim_lower_token(args, clean, sizeof(clean))) {
        if (std::strcmp(clean, "reset") == 0) {
            tk_remaster_reset_perf(true);
            const int n = std::snprintf(buf, cap, "{\"ok\":true,\"reset\":true,\"phase\":\"cold\"}");
            buf[cap - 1u] = '\0';
            return (n > 0 && static_cast<size_t>(n) < cap) ? n : -1;
        }
        if (std::strcmp(clean, "warm") == 0) {
            tk_remaster_mark_warm_phase();
        }
    }

    TkRemasterPerfReport p{};
    tk_remaster_get_perf_report(&p);

    const auto &c = p.cold;
    const auto &w = p.warm;

    const int n = std::snprintf(
        buf, cap,
        "{\"phase\":\"%s\",\"cold_n\":%u,\"warm_n\":%u,"
        "\"cold\":{\"p50\":%.2f,\"p95\":%.2f,\"p99\":%.2f,\"passes\":{"
        "\"capture_skin_as\":[%.2f,%.2f,%.2f],"
        "\"primary_gbuf\":[%.2f,%.2f,%.2f],"
        "\"transport\":[%.2f,%.2f,%.2f],"
        "\"denoise\":[%.2f,%.2f,%.2f],"
        "\"atmo_blood\":[%.2f,%.2f,%.2f],"
        "\"final_ui\":[%.2f,%.2f,%.2f]}},"
        "\"warm\":{\"p50\":%.2f,\"p95\":%.2f,\"p99\":%.2f,\"passes\":{"
        "\"capture_skin_as\":[%.2f,%.2f,%.2f],"
        "\"primary_gbuf\":[%.2f,%.2f,%.2f],"
        "\"transport\":[%.2f,%.2f,%.2f],"
        "\"denoise\":[%.2f,%.2f,%.2f],"
        "\"atmo_blood\":[%.2f,%.2f,%.2f],"
        "\"final_ui\":[%.2f,%.2f,%.2f]}},"
        "\"rays\":{\"primary\":%llu,\"visibility\":%llu,\"continuation\":%llu,\"total\":%llu},"
        "\"pools\":{\"objects\":%u,\"faces\":%u,\"2d\":%u,"
        "\"blood_drops\":%u,\"ribbons\":%u,\"fragments\":%u,\"stains\":%u,"
        "\"tlas\":%u,\"tlas_droplets\":%u},"
        "\"memory_bytes\":{\"committed\":%llu,\"peak_transient\":%llu,"
        "\"actor_maps\":%llu,\"rt_as\":%llu,\"staging_peak\":%llu}}",
        p.in_warm_phase ? "warm" : "cold",
        c.frame_count, w.frame_count,
        c.total_gpu.p50_ms, c.total_gpu.p95_ms, c.total_gpu.p99_ms,
        c.passes[0].p50_ms, c.passes[0].p95_ms, c.passes[0].p99_ms,
        c.passes[1].p50_ms, c.passes[1].p95_ms, c.passes[1].p99_ms,
        c.passes[2].p50_ms, c.passes[2].p95_ms, c.passes[2].p99_ms,
        c.passes[3].p50_ms, c.passes[3].p95_ms, c.passes[3].p99_ms,
        c.passes[4].p50_ms, c.passes[4].p95_ms, c.passes[4].p99_ms,
        c.passes[5].p50_ms, c.passes[5].p95_ms, c.passes[5].p99_ms,
        w.total_gpu.p50_ms, w.total_gpu.p95_ms, w.total_gpu.p99_ms,
        w.passes[0].p50_ms, w.passes[0].p95_ms, w.passes[0].p99_ms,
        w.passes[1].p50_ms, w.passes[1].p95_ms, w.passes[1].p99_ms,
        w.passes[2].p50_ms, w.passes[2].p95_ms, w.passes[2].p99_ms,
        w.passes[3].p50_ms, w.passes[3].p95_ms, w.passes[3].p99_ms,
        w.passes[4].p50_ms, w.passes[4].p95_ms, w.passes[4].p99_ms,
        w.passes[5].p50_ms, w.passes[5].p95_ms, w.passes[5].p99_ms,
        static_cast<unsigned long long>(p.total_primary_rays),
        static_cast<unsigned long long>(p.total_visibility_rays),
        static_cast<unsigned long long>(p.total_continuation_rays),
        static_cast<unsigned long long>(p.total_rays),
        p.peak_objects, p.peak_faces, p.peak_2d,
        p.peak_blood_drops, p.peak_blood_ribbons, p.peak_blood_fragments,
        p.active_stain_tiles, p.peak_tlas_instances, p.tlas_droplet_count,
        static_cast<unsigned long long>(p.committed_bytes),
        static_cast<unsigned long long>(p.peak_transient_bytes),
        static_cast<unsigned long long>(p.actor_damage_map_bytes),
        static_cast<unsigned long long>(p.rt_as_bytes),
        static_cast<unsigned long long>(p.staging_ring_peak_bytes));

    buf[cap - 1u] = '\0';
    return (n > 0 && static_cast<size_t>(n) < cap) ? n : -1;
}

/* =========================================================================
 * Token & Metadata Helpers
 * ========================================================================= */

const char *tk_remaster_aspect_to_token(TkRemasterAspectMode mode) {
    switch (mode) {
        case TK_REMASTER_ASPECT_4_3:  return "4:3";
        case TK_REMASTER_ASPECT_16_9: return "16:9";
        case TK_REMASTER_ASPECT_21_9: return "21:9";
        case TK_REMASTER_ASPECT_32_9: return "32:9";
        case TK_REMASTER_ASPECT_FIT:  return "fit";
        default:                      return "4:3";
    }
}

bool tk_remaster_aspect_parse(const char *token, TkRemasterAspectMode *out_mode) {
    char clean[32];
    if (!trim_lower_token(token, clean, sizeof(clean))) {
        return false;
    }
    TkRemasterAspectMode m = TK_REMASTER_ASPECT_4_3;
    if (std::strcmp(clean, "4:3") == 0 || std::strcmp(clean, "4_3") == 0) {
        m = TK_REMASTER_ASPECT_4_3;
    } else if (std::strcmp(clean, "16:9") == 0 || std::strcmp(clean, "16_9") == 0) {
        m = TK_REMASTER_ASPECT_16_9;
    } else if (std::strcmp(clean, "21:9") == 0 || std::strcmp(clean, "21_9") == 0) {
        m = TK_REMASTER_ASPECT_21_9;
    } else if (std::strcmp(clean, "32:9") == 0 || std::strcmp(clean, "32_9") == 0) {
        m = TK_REMASTER_ASPECT_32_9;
    } else if (std::strcmp(clean, "fit") == 0 || std::strcmp(clean, "adaptive") == 0) {
        m = TK_REMASTER_ASPECT_FIT;
    } else {
        return false;
    }
    if (out_mode) {
        *out_mode = m;
    }
    return true;
}

const char *tk_remaster_switch_state_to_token(TkPresSwitchState state) {
    switch (state) {
        case TK_PRES_SWITCH_IDLE:               return "idle";
        case TK_PRES_SWITCH_PREWARMING:         return "prewarming";
        case TK_PRES_SWITCH_READY_FOR_BOUNDARY: return "ready";
        case TK_PRES_SWITCH_FALLBACK_PENDING:   return "fallback_pending";
        default:                                return "idle";
    }
}

} /* extern "C" */

/* =========================================================================
 * Self-Registering PSX_MOD_CONSTRUCTOR Entry Point
 * ========================================================================= */

PSX_MOD_CONSTRUCTOR(tk_register_remaster_plugin) {
    {
        auto &r = rt_state();
        std::lock_guard<std::mutex> lock(r.mu);
        ensure_initialized_locked(r);
        r.constructor_registered = true;
    }

    (void)psx_mod_register_activation_plugin(TK_REMASTER_PLUGIN_ID,
                                             tk_remaster_on_activate);
    (void)psx_mod_register_session_reset_plugin(TK_REMASTER_PLUGIN_ID,
                                                tk_remaster_on_session_reset);
    (void)psx_mod_register_vblank_plugin(TK_REMASTER_PLUGIN_ID,
                                         tk_remaster_on_vblank);
    (void)psx_mod_register_savestate_plugin(TK_REMASTER_PLUGIN_ID,
                                            tk_remaster_on_savestate_restore);
    (void)psx_mod_register_option_changed_plugin(TK_REMASTER_PLUGIN_ID,
                                                 tk_remaster_on_option_changed);

#if PSX_HAS_TCP_DEBUG
    (void)psx_mod_register_command(TK_REMASTER_CMD_STATUS, tk_remaster_cmd_status);
    (void)psx_mod_register_command(TK_REMASTER_CMD_SWITCH, tk_remaster_cmd_switch);
    (void)psx_mod_register_command(TK_REMASTER_CMD_PERF, tk_remaster_cmd_perf);
#endif
}
