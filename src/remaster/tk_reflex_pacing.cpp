/* src/remaster/tk_reflex_pacing.cpp
 *
 * Implementation of Thrill Kill Remaster (M5) NVIDIA Reflex / PCL /
 * VK_NV_low_latency2 Latency Pacing & Portable Short-Queue Fallback.
 */

#include "tk_reflex_pacing.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

/* Clean-room Khronos VK_NV_low_latency2 ABI structs (standard Vulkan 1.x ABI). */
using VkBool32 = uint32_t;
using VkResult = int32_t;
using VkStructureType = uint32_t;
using VkLatencyMarkerNV = int32_t;
using VkOutOfBandQueueTypeNV = int32_t;

struct TkVkLatencySleepModeInfoNV {
    VkStructureType sType;
    const void     *pNext;
    VkBool32        lowLatencyMode;
    VkBool32        lowLatencyBoost;
    uint32_t        minimumIntervalUs;
};

struct TkVkLatencySleepInfoNV {
    VkStructureType sType;
    const void     *pNext;
    void           *signalSemaphore;
    uint64_t        value;
};

struct TkVkSetLatencyMarkerInfoNV {
    VkStructureType   sType;
    const void       *pNext;
    uint64_t          presentID;
    VkLatencyMarkerNV marker;
};

struct TkVkOutOfBandQueueTypeInfoNV {
    VkStructureType        sType;
    const void            *pNext;
    VkOutOfBandQueueTypeNV queueType;
};

#if defined(_WIN32) && defined(__i386__)
#define TK_VK_CALL __stdcall
#else
#define TK_VK_CALL
#endif

using PfnVkSetLatencySleepModeNV =
    VkResult(TK_VK_CALL *)(void *device, void *swapchain,
                           const TkVkLatencySleepModeInfoNV *pSleepModeInfo);
using PfnVkLatencySleepNV =
    VkResult(TK_VK_CALL *)(void *device, void *swapchain,
                           const TkVkLatencySleepInfoNV *pSleepInfo);
using PfnVkSetLatencyMarkerNV =
    void(TK_VK_CALL *)(void *device, void *swapchain,
                       const TkVkSetLatencyMarkerInfoNV *pLatencyMarkerInfo);
using PfnVkQueueNotifyOutOfBandNV =
    void(TK_VK_CALL *)(void *queue, const TkVkOutOfBandQueueTypeInfoNV *pQueueTypeInfo);

void copy_cstr(char *dst, size_t dst_size, const char *src) {
    if (!dst || dst_size == 0u) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    std::snprintf(dst, dst_size, "%s", src);
}

uint64_t host_steady_now_ns() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

uint64_t pacer_now_ns(const TkReflexPacer *pacer) {
    if (pacer && pacer->ops.now_ns) {
        return pacer->ops.now_ns(pacer->ops.user_data);
    }
    return host_steady_now_ns();
}

bool probe_loaded_streamline_dll() {
#ifdef _WIN32
    /* Non-intrusive check: detects if sl.interposer.dll is already loaded in
     * process without ever forcing a load from an untrusted directory. */
    HMODULE mod = GetModuleHandleA("sl.interposer.dll");
    return mod != nullptr;
#else
    return false;
#endif
}

uint32_t marker_bit(TkLatencyMarkerKind m) {
    const unsigned idx = static_cast<unsigned>(m);
    if (idx >= 31u) {
        return 0u;
    }
    return 1u << idx;
}

bool has_marker(const TkLatencyFrameToken &tok, TkLatencyMarkerKind m) {
    return (tok.markers_emitted_mask & marker_bit(m)) != 0u;
}

void append_marker_log(TkReflexPacer *pacer,
                       uint64_t present_id,
                       TkLatencyMarkerKind marker,
                       uint64_t timestamp_ns,
                       bool is_interp_only) {
    TkRecordedMarker rec{};
    rec.present_id = present_id;
    rec.marker = marker;
    rec.timestamp_ns = timestamp_ns;
    rec.is_interpolation_only = is_interp_only;

    pacer->marker_log[pacer->marker_log_head] = rec;
    pacer->marker_log_head = (pacer->marker_log_head + 1u) % TK_REFLEX_MARKER_LOG_CAP;
    if (pacer->marker_log_count < TK_REFLEX_MARKER_LOG_CAP) {
        ++pacer->marker_log_count;
    }
}

void compute_percentiles(const uint64_t *ring,
                         uint32_t count,
                         TkLatencyPercentiles *out) {
    std::memset(out, 0, sizeof(*out));
    if (!ring || count == 0u) {
        return;
    }
    const uint32_t n = (count > TK_REFLEX_LATENCY_HIST_CAP)
                           ? TK_REFLEX_LATENCY_HIST_CAP
                           : count;
    uint64_t sorted[TK_REFLEX_LATENCY_HIST_CAP];
    uint64_t sum = 0u;
    for (uint32_t i = 0u; i < n; ++i) {
        sorted[i] = ring[i];
        sum += ring[i];
    }
    std::sort(sorted, sorted + n);

    auto pick_pct = [&](double pct) -> uint64_t {
        if (n == 1u) {
            return sorted[0];
        }
        const double rank = pct * static_cast<double>(n - 1u);
        const uint32_t idx = static_cast<uint32_t>(std::ceil(rank));
        return sorted[idx < n ? idx : (n - 1u)];
    };

    out->sample_count = n;
    out->min_ns = sorted[0];
    out->p50_ns = pick_pct(0.50);
    out->p95_ns = pick_pct(0.95);
    out->p99_ns = pick_pct(0.99);
    out->max_ns = sorted[n - 1u];
    out->mean_ns = sum / n;
    out->p50_ms = static_cast<double>(out->p50_ns) / 1e6;
    out->p95_ms = static_cast<double>(out->p95_ns) / 1e6;
    out->p99_ms = static_cast<double>(out->p99_ns) / 1e6;
    out->mean_ms = static_cast<double>(out->mean_ns) / 1e6;
}

void load_vk_low_latency2_dispatch(const TkReflexProbeInput *input,
                                   TkVkLowLatency2Dispatch *out_disp) {
    std::memset(out_disp, 0, sizeof(*out_disp));
    if (!input || !input->vk_nv_low_latency2_ext ||
        !input->vk_device || !input->vk_get_device_proc_addr) {
        return;
    }
    void *fn_mode = reinterpret_cast<void *>(
        input->vk_get_device_proc_addr(input->vk_device, "vkSetLatencySleepModeNV"));
    void *fn_sleep = reinterpret_cast<void *>(
        input->vk_get_device_proc_addr(input->vk_device, "vkLatencySleepNV"));
    void *fn_marker = reinterpret_cast<void *>(
        input->vk_get_device_proc_addr(input->vk_device, "vkSetLatencyMarkerNV"));
    void *fn_timings = reinterpret_cast<void *>(
        input->vk_get_device_proc_addr(input->vk_device, "vkGetLatencyTimingsNV"));
    void *fn_oob = reinterpret_cast<void *>(
        input->vk_get_device_proc_addr(input->vk_device, "vkQueueNotifyOutOfBandNV"));

    if (fn_mode && fn_sleep && fn_marker) {
        out_disp->loaded = true;
        out_disp->vk_device = input->vk_device;
        out_disp->vk_swapchain = input->vk_swapchain;
        out_disp->pfn_set_sleep_mode = fn_mode;
        out_disp->pfn_latency_sleep = fn_sleep;
        out_disp->pfn_set_marker = fn_marker;
        out_disp->pfn_get_timings = fn_timings;
        out_disp->pfn_notify_oob = fn_oob;
    }
}

void push_sleep_mode_to_backend(TkReflexPacer *pacer) {
    if (!pacer || !pacer->caps.low_latency_available) {
        return;
    }
    /* Per NVIDIA Reflex guide: set sleep options EVEN FOR OFF mode! */
    const bool ll_mode = pacer->plan.driver_low_latency_mode;
    const bool ll_boost = pacer->plan.driver_low_latency_boost;
    const uint32_t min_us = pacer->plan.reflex_min_interval_us;

    if (pacer->ops.set_sleep_mode) {
        pacer->ops.set_sleep_mode(pacer->ops.user_data, ll_mode, ll_boost, min_us);
    } else if (pacer->vk_dispatch.loaded && pacer->vk_dispatch.vk_swapchain &&
               pacer->vk_dispatch.pfn_set_sleep_mode) {
        TkVkLatencySleepModeInfoNV info{};
        info.sType = TK_VK_STYPE_LATENCY_SLEEP_MODE_INFO_NV;
        info.pNext = nullptr;
        info.lowLatencyMode = ll_mode ? 1u : 0u;
        info.lowLatencyBoost = ll_boost ? 1u : 0u;
        info.minimumIntervalUs = min_us;
        auto fn = reinterpret_cast<PfnVkSetLatencySleepModeNV>(
            pacer->vk_dispatch.pfn_set_sleep_mode);
        fn(pacer->vk_dispatch.vk_device, pacer->vk_dispatch.vk_swapchain, &info);
    }
    pacer->options_applied = true;
    ++pacer->options_apply_count;
}

bool validate_marker_order(const TkLatencyFrameToken &tok,
                           TkLatencyMarkerKind marker) {
    /* Interpolation-only frames NEVER perform a fresh guest input poll. */
    if (tok.is_interpolation_only && marker == TK_MARKER_INPUT_SAMPLE) {
        return false;
    }

    switch (marker) {
        case TK_MARKER_SIMULATION_START:
            return !has_marker(tok, TK_MARKER_SIMULATION_END) &&
                   !has_marker(tok, TK_MARKER_RENDERSUBMIT_START) &&
                   !has_marker(tok, TK_MARKER_PRESENT_START);

        case TK_MARKER_INPUT_SAMPLE:
            /* Input sample must occur before simulation ends and before submit. */
            return !has_marker(tok, TK_MARKER_SIMULATION_END) &&
                   !has_marker(tok, TK_MARKER_RENDERSUBMIT_START) &&
                   !has_marker(tok, TK_MARKER_PRESENT_START);

        case TK_MARKER_SIMULATION_END:
            return has_marker(tok, TK_MARKER_SIMULATION_START) &&
                   !has_marker(tok, TK_MARKER_PRESENT_END);

        case TK_MARKER_RENDERSUBMIT_START:
            if (!tok.is_interpolation_only &&
                has_marker(tok, TK_MARKER_SIMULATION_START) &&
                !has_marker(tok, TK_MARKER_SIMULATION_END)) {
                return false;
            }
            return !has_marker(tok, TK_MARKER_RENDERSUBMIT_END) &&
                   !has_marker(tok, TK_MARKER_PRESENT_END);

        case TK_MARKER_RENDERSUBMIT_END:
            return has_marker(tok, TK_MARKER_RENDERSUBMIT_START) &&
                   !has_marker(tok, TK_MARKER_PRESENT_END);

        case TK_MARKER_PRESENT_START:
            if (has_marker(tok, TK_MARKER_RENDERSUBMIT_START) &&
                !has_marker(tok, TK_MARKER_RENDERSUBMIT_END)) {
                return false;
            }
            return !has_marker(tok, TK_MARKER_PRESENT_END);

        case TK_MARKER_PRESENT_END:
            return has_marker(tok, TK_MARKER_PRESENT_START);

        case TK_MARKER_OUT_OF_BAND_RENDERSUBMIT_START:
            return !has_marker(tok, TK_MARKER_OUT_OF_BAND_RENDERSUBMIT_END);

        case TK_MARKER_OUT_OF_BAND_RENDERSUBMIT_END:
            return has_marker(tok, TK_MARKER_OUT_OF_BAND_RENDERSUBMIT_START);

        case TK_MARKER_OUT_OF_BAND_PRESENT_START:
            if (has_marker(tok, TK_MARKER_OUT_OF_BAND_RENDERSUBMIT_START) &&
                !has_marker(tok, TK_MARKER_OUT_OF_BAND_RENDERSUBMIT_END)) {
                return false;
            }
            return !has_marker(tok, TK_MARKER_OUT_OF_BAND_PRESENT_END);

        case TK_MARKER_OUT_OF_BAND_PRESENT_END:
            return has_marker(tok, TK_MARKER_OUT_OF_BAND_PRESENT_START);

        case TK_MARKER_INTERP_ONLY_START:
            return tok.is_interpolation_only &&
                   !has_marker(tok, TK_MARKER_INTERP_ONLY_END);

        case TK_MARKER_INTERP_ONLY_END:
            return tok.is_interpolation_only &&
                   has_marker(tok, TK_MARKER_INTERP_ONLY_START);

        case TK_MARKER_LATENCY_PING:
        case TK_MARKER_FLASH_INDICATOR:
            return true;

        default:
            return false;
    }
}

} // namespace

/* =========================================================================
 * 1. Mode & Marker String Helpers
 * ========================================================================= */

const char *tk_reflex_mode_to_token(TkReflexMode mode) {
    switch (mode) {
        case TK_REFLEX_OFF:      return "off";
        case TK_REFLEX_ON:       return "on";
        case TK_REFLEX_ON_BOOST: return "on_boost";
        default:                 return "off";
    }
}

const char *tk_reflex_mode_to_label(TkReflexMode mode) {
    switch (mode) {
        case TK_REFLEX_OFF:      return "Off";
        case TK_REFLEX_ON:       return "On";
        case TK_REFLEX_ON_BOOST: return "On + Boost";
        default:                 return "Off";
    }
}

bool tk_reflex_mode_parse(const char *token, TkReflexMode *out_mode) {
    if (!token) {
        return false;
    }
    char clean[32];
    size_t len = 0u;
    while (*token != '\0' && std::isspace(static_cast<unsigned char>(*token))) {
        ++token;
    }
    while (token[len] != '\0' && len < sizeof(clean) - 1u) {
        clean[len] = static_cast<char>(
            std::tolower(static_cast<unsigned char>(token[len])));
        ++len;
    }
    while (len > 0u && std::isspace(static_cast<unsigned char>(clean[len - 1u]))) {
        --len;
    }
    clean[len] = '\0';

    if (std::strcmp(clean, "off") == 0) {
        if (out_mode) *out_mode = TK_REFLEX_OFF;
        return true;
    }
    if (std::strcmp(clean, "on") == 0) {
        if (out_mode) *out_mode = TK_REFLEX_ON;
        return true;
    }
    if (std::strcmp(clean, "on_boost") == 0 ||
        std::strcmp(clean, "on+boost") == 0 ||
        std::strcmp(clean, "on + boost") == 0 ||
        std::strcmp(clean, "boost") == 0) {
        if (out_mode) *out_mode = TK_REFLEX_ON_BOOST;
        return true;
    }
    return false;
}

/* =========================================================================
 * 2. Dynamic Runtime Capability Probe
 * ========================================================================= */

void tk_reflex_probe_capabilities(const TkReflexProbeInput *input,
                                  TkReflexCapabilities *out_caps) {
    if (!out_caps) {
        return;
    }
    std::memset(out_caps, 0, sizeof(*out_caps));
    out_caps->backend = TK_REFLEX_BACKEND_PORTABLE_SHORT_QUEUE;
    out_caps->using_portable_fallback = true;

    if (!input) {
        copy_cstr(out_caps->gpu_name, sizeof(out_caps->gpu_name), "Unknown GPU");
        copy_cstr(out_caps->status_detail, sizeof(out_caps->status_detail),
                  "No GPU probe provided; using portable short-queue pacing.");
        return;
    }

    out_caps->gpu_vendor_id = input->gpu_vendor_id;
    out_caps->is_nvidia_gpu = (input->gpu_vendor_id == TK_REFLEX_NVIDIA_VENDOR_ID);
    copy_cstr(out_caps->gpu_name, sizeof(out_caps->gpu_name),
              (input->gpu_name && input->gpu_name[0]) ? input->gpu_name : "Unknown GPU");

    bool vk_ll2_ok = false;
    if (out_caps->is_nvidia_gpu && input->vk_nv_low_latency2_ext) {
        if (input->vk_get_device_proc_addr && input->vk_device) {
            TkVkLowLatency2Dispatch disp{};
            load_vk_low_latency2_dispatch(input, &disp);
            vk_ll2_ok = disp.loaded;
        } else {
            /* Extension advertised by physical device (device procs bound via ops/later). */
            vk_ll2_ok = true;
        }
    }

    bool sl_present = input->streamline_dll_present;
    if (!sl_present && input->probe_os_streamline_dll) {
        sl_present = probe_loaded_streamline_dll();
    }

    out_caps->vk_nv_low_latency2_available = vk_ll2_ok;
    out_caps->streamline_interposer_present = sl_present;
    out_caps->streamline_initialized_before_device = input->streamline_preinit_done;
    out_caps->vk_device_registered = (input->vk_device != nullptr) || vk_ll2_ok;

    if (out_caps->is_nvidia_gpu && vk_ll2_ok) {
        out_caps->low_latency_available = true;
        out_caps->boost_supported = input->driver_boost_supported;
        out_caps->pcl_stats_available = true;
        out_caps->using_portable_fallback = false;
        out_caps->backend = TK_REFLEX_BACKEND_VK_NV_LOW_LATENCY2;
        std::snprintf(out_caps->status_detail, sizeof(out_caps->status_detail),
                      "NVIDIA %s: VK_NV_low_latency2 active%s%s.",
                      out_caps->gpu_name,
                      out_caps->boost_supported ? " (On + Boost supported)" : " (On supported)",
                      sl_present ? " with Streamline PCL" : "");
    } else if (out_caps->is_nvidia_gpu && sl_present && input->streamline_preinit_done) {
        out_caps->low_latency_available = true;
        out_caps->boost_supported = input->driver_boost_supported;
        out_caps->pcl_stats_available = true;
        out_caps->using_portable_fallback = false;
        out_caps->backend = TK_REFLEX_BACKEND_STREAMLINE_PCL;
        std::snprintf(out_caps->status_detail, sizeof(out_caps->status_detail),
                      "NVIDIA %s: Streamline Reflex/PCL active%s.",
                      out_caps->gpu_name,
                      out_caps->boost_supported ? " (On + Boost supported)" : "");
    } else {
        out_caps->low_latency_available = false;
        out_caps->boost_supported = false;
        out_caps->pcl_stats_available = input->pcl_ping_supported;
        out_caps->using_portable_fallback = true;
        out_caps->backend = TK_REFLEX_BACKEND_PORTABLE_SHORT_QUEUE;
        if (!out_caps->is_nvidia_gpu) {
            std::snprintf(out_caps->status_detail, sizeof(out_caps->status_detail),
                          "%s (vendor 0x%04X): Reflex unavailable; portable short-queue pacing active.",
                          out_caps->gpu_name, out_caps->gpu_vendor_id);
        } else {
            std::snprintf(out_caps->status_detail, sizeof(out_caps->status_detail),
                          "NVIDIA %s: VK_NV_low_latency2 and Streamline absent; portable short-queue pacing active.",
                          out_caps->gpu_name);
        }
    }
}

/* =========================================================================
 * 3. Anti-Double-Limiting Pacing Coordination
 * ========================================================================= */

void tk_reflex_coordinate_pacing(const TkReflexPacingInput *input,
                                 TkReflexPacingPlan *out_plan) {
    if (!out_plan) {
        return;
    }
    std::memset(out_plan, 0, sizeof(*out_plan));

    if (!input) {
        out_plan->effective_mode = TK_REFLEX_OFF;
        out_plan->max_in_flight_frames = 1u;
        copy_cstr(out_plan->detail, sizeof(out_plan->detail), "Default portable short-queue pacing.");
        return;
    }

    TkReflexMode eff = TK_REFLEX_OFF;
    if (input->low_latency_available) {
        if (input->requested_mode == TK_REFLEX_ON_BOOST) {
            eff = input->boost_supported ? TK_REFLEX_ON_BOOST : TK_REFLEX_ON;
        } else if (input->requested_mode == TK_REFLEX_ON) {
            eff = TK_REFLEX_ON;
        } else {
            eff = TK_REFLEX_OFF;
        }
    }

    out_plan->effective_mode = eff;
    out_plan->driver_low_latency_mode = (eff == TK_REFLEX_ON || eff == TK_REFLEX_ON_BOOST);
    out_plan->driver_low_latency_boost = (eff == TK_REFLEX_ON_BOOST);
    /* Required by NVIDIA Reflex guide: keep sleep & markers active even in Off! */
    out_plan->keep_sleep_and_markers_active = input->low_latency_available;

    /* Uncapped policy ALWAYS forces VSync off and disables numeric caps. */
    out_plan->effective_vsync = input->uncapped_policy ? false : input->vsync_requested;

    const bool has_fixed_cap = (!input->uncapped_policy && input->fixed_cap_fps > 0u);

    if (out_plan->driver_low_latency_mode) {
        /* Reflex On / On + Boost owns frame-rate pacing; never stack a second
         * app-side sleep cap on top of Reflex sleep (prevents double-limiting). */
        out_plan->max_in_flight_frames = 1u;
        out_plan->app_sleep_cap_enabled = false;
        out_plan->app_cap_interval_ns = 0u;

        if (has_fixed_cap) {
            const uint32_t us = static_cast<uint32_t>(
                std::llround(1000000.0 / static_cast<double>(input->fixed_cap_fps)));
            out_plan->reflex_min_interval_us = (us > 0u) ? us : 1u;
            out_plan->active_limiter_count = 1u;
            out_plan->double_limit_prevented = true;
            std::snprintf(out_plan->detail, sizeof(out_plan->detail),
                          "Reflex %s owns %u FPS cap (app cap disabled to prevent double-limiting).",
                          tk_reflex_mode_to_label(eff), input->fixed_cap_fps);
        } else if (out_plan->effective_vsync) {
            /* With VSync (especially on VRR), Reflex lowLatencyMode prevents
             * swapchain backpressure without stacking an extra app limiter. */
            out_plan->reflex_min_interval_us = 0u;
            out_plan->active_limiter_count = 1u;
            out_plan->double_limit_prevented = true;
            std::snprintf(out_plan->detail, sizeof(out_plan->detail),
                          "Reflex %s coordinated with %s (single limiter, no app cap).",
                          tk_reflex_mode_to_label(eff),
                          input->vrr_active ? "VRR + VSync" : "VSync");
        } else {
            out_plan->reflex_min_interval_us = 0u;
            out_plan->active_limiter_count = 0u;
            out_plan->double_limit_prevented = false;
            std::snprintf(out_plan->detail, sizeof(out_plan->detail),
                          "Reflex %s uncapped (VSync off, zero artificial frame cap).",
                          tk_reflex_mode_to_label(eff));
        }
    } else {
        /* Reflex Off or non-NVIDIA portable fallback: short-queue pacing,
         * at most ONE active limiter (either VSync OR app fixed cap). */
        out_plan->reflex_min_interval_us = 0u;
        out_plan->max_in_flight_frames = input->low_latency_available ? 2u : 1u;

        if (has_fixed_cap && !out_plan->effective_vsync) {
            out_plan->app_sleep_cap_enabled = true;
            out_plan->app_cap_interval_ns = static_cast<uint64_t>(
                std::llround(1e9 / static_cast<double>(input->fixed_cap_fps)));
            out_plan->active_limiter_count = 1u;
            out_plan->double_limit_prevented = false;
            std::snprintf(out_plan->detail, sizeof(out_plan->detail),
                          "%s with single app-side %u FPS cap.",
                          input->low_latency_available
                              ? "Reflex Off (markers/sleep active)"
                              : "Portable short-queue pacing",
                          input->fixed_cap_fps);
        } else if (has_fixed_cap && out_plan->effective_vsync) {
            /* When VSync is active AND fixed cap is requested, pick app cap only
             * if strictly below display refresh; otherwise let VSync pace alone
             * to avoid double-limiting beats. */
            const bool cap_below_refresh =
                (input->display_refresh_hz > 1.0 &&
                 static_cast<double>(input->fixed_cap_fps) < input->display_refresh_hz - 0.5);
            if (cap_below_refresh) {
                out_plan->app_sleep_cap_enabled = true;
                out_plan->app_cap_interval_ns = static_cast<uint64_t>(
                    std::llround(1e9 / static_cast<double>(input->fixed_cap_fps)));
                out_plan->active_limiter_count = 1u;
                out_plan->double_limit_prevented = true;
                std::snprintf(out_plan->detail, sizeof(out_plan->detail),
                              "App cap (%u FPS < %.1f Hz) paces below VSync (no double-limit).",
                              input->fixed_cap_fps, input->display_refresh_hz);
            } else {
                out_plan->app_sleep_cap_enabled = false;
                out_plan->app_cap_interval_ns = 0u;
                out_plan->active_limiter_count = 1u;
                out_plan->double_limit_prevented = true;
                std::snprintf(out_plan->detail, sizeof(out_plan->detail),
                              "VSync paces alone at %.1f Hz (redundant app cap suppressed).",
                              input->display_refresh_hz);
            }
        } else if (out_plan->effective_vsync) {
            out_plan->app_sleep_cap_enabled = false;
            out_plan->active_limiter_count = 1u;
            out_plan->double_limit_prevented = false;
            copy_cstr(out_plan->detail, sizeof(out_plan->detail),
                      input->low_latency_available
                          ? "Reflex Off with VSync (markers/sleep active)."
                          : "Portable short-queue pacing with VSync.");
        } else {
            out_plan->app_sleep_cap_enabled = false;
            out_plan->active_limiter_count = 0u;
            out_plan->double_limit_prevented = false;
            copy_cstr(out_plan->detail, sizeof(out_plan->detail),
                      input->low_latency_available
                          ? "Reflex Off uncapped (markers/sleep active)."
                          : "Portable short-queue pacing uncapped (max 1 in-flight frame).");
        }
    }
}

/* =========================================================================
 * 4. Pacer Lifecycle, Monotonic Frame Token & Marker Pipeline
 * ========================================================================= */

void tk_reflex_pacer_init(TkReflexPacer *pacer,
                          const TkReflexProbeInput *probe,
                          const TkReflexDriverOps *ops,
                          TkReflexMode initial_mode) {
    if (!pacer) {
        return;
    }
    std::memset(pacer, 0, sizeof(*pacer));
    pacer->next_present_id = 1u;
    pacer->next_sleep_signal_value = 1u;

    if (ops) {
        pacer->ops = *ops;
    }
    if (probe) {
        load_vk_low_latency2_dispatch(probe, &pacer->vk_dispatch);
    }
    tk_reflex_probe_capabilities(probe, &pacer->caps);

    TkReflexPacingInput pi{};
    pi.requested_mode = initial_mode;
    pi.low_latency_available = pacer->caps.low_latency_available;
    pi.boost_supported = pacer->caps.boost_supported;
    pi.vsync_requested = false;
    pi.vrr_active = false;
    pi.uncapped_policy = true;
    pi.fixed_cap_fps = 0u;
    pi.display_refresh_hz = 60.0;
    tk_reflex_pacer_configure(pacer, &pi, nullptr);
}

void tk_reflex_pacer_configure(TkReflexPacer *pacer,
                               const TkReflexPacingInput *input,
                               TkReflexPacingPlan *out_plan) {
    if (!pacer || !input) {
        return;
    }
    TkReflexPacingInput normalized = *input;
    normalized.low_latency_available = pacer->caps.low_latency_available;
    normalized.boost_supported = pacer->caps.boost_supported;

    pacer->requested_mode = normalized.requested_mode;
    tk_reflex_coordinate_pacing(&normalized, &pacer->plan);
    push_sleep_mode_to_backend(pacer);

    if (out_plan) {
        *out_plan = pacer->plan;
    }
}

const TkLatencyFrameToken *tk_reflex_begin_frame(TkReflexPacer *pacer,
                                                 TkLatencyFrameKind frame_kind,
                                                 uint64_t input_poll_seq,
                                                 uint64_t input_poll_host_ns,
                                                 uint64_t guest_tick_prev,
                                                 uint64_t guest_tick_curr,
                                                 double interpolation_alpha,
                                                 bool has_fresh_input_poll,
                                                 uint32_t buffered_pose_count,
                                                 uint64_t extra_buffered_pose_ns) {
    if (!pacer) {
        return nullptr;
    }

    TkLatencyFrameToken tok{};
    tok.present_id = pacer->next_present_id++;
    tok.frame_kind = frame_kind;
    tok.is_interpolation_only = (frame_kind == TK_FRAME_KIND_INTERPOLATION_ONLY);
    tok.mode_at_frame = pacer->plan.effective_mode;
    tok.input_poll_seq = input_poll_seq;
    tok.input_poll_host_ns = input_poll_host_ns;
    tok.contributing_guest_tick_prev = guest_tick_prev;
    tok.contributing_guest_tick_curr = guest_tick_curr;
    if (interpolation_alpha < 0.0) interpolation_alpha = 0.0;
    if (interpolation_alpha > 1.0) interpolation_alpha = 1.0;
    tok.interpolation_alpha = tok.is_interpolation_only ? interpolation_alpha : 1.0;
    tok.has_fresh_input_poll = tok.is_interpolation_only ? false : has_fresh_input_poll;
    tok.buffered_pose_count = buffered_pose_count;
    tok.extra_buffered_pose_ns = extra_buffered_pose_ns;
    tok.marker_order_valid = true;
    tok.completed = false;

    pacer->active_token = tok;
    pacer->frame_active = true;
    return &pacer->active_token;
}

bool tk_reflex_pace_before_input(TkReflexPacer *pacer,
                                 uint64_t present_id,
                                 uint64_t host_now_ns,
                                 uint64_t next_guest_deadline_ns,
                                 uint64_t guest_deadline_reserve_ns,
                                 TkReflexPaceResult *out_result) {
    TkReflexPaceResult res{};
    if (!pacer || !pacer->frame_active) {
        if (out_result) *out_result = res;
        return false;
    }
    TkLatencyFrameToken &tok = pacer->active_token;
    TkReflexModeHistory &hist = pacer->mode_hist[static_cast<unsigned>(tok.mode_at_frame)];

    if (tok.present_id != present_id) {
        ++hist.token_mismatch_errors;
        tok.marker_order_valid = false;
        if (out_result) *out_result = res;
        return false;
    }

    /* Pacing MUST occur BEFORE SIMULATION_START and INPUT_SAMPLE! */
    if (has_marker(tok, TK_MARKER_SIMULATION_START) ||
        has_marker(tok, TK_MARKER_INPUT_SAMPLE) ||
        has_marker(tok, TK_MARKER_RENDERSUBMIT_START)) {
        ++hist.marker_order_violations;
        tok.marker_order_valid = false;
        if (out_result) *out_result = res;
        return false;
    }

    const uint64_t reserve = (guest_deadline_reserve_ns > 0u)
                                 ? guest_deadline_reserve_ns
                                 : TK_REFLEX_DEFAULT_GUEST_RESERVE_NS;

    bool has_deadline = (next_guest_deadline_ns > 0u);
    uint64_t time_to_deadline = 0u;
    uint64_t max_safe_sleep = UINT64_MAX;
    if (has_deadline) {
        time_to_deadline = (next_guest_deadline_ns > host_now_ns)
                               ? (next_guest_deadline_ns - host_now_ns)
                               : 0u;
        res.remaining_to_guest_deadline_ns = time_to_deadline;
        max_safe_sleep = (time_to_deadline > reserve)
                             ? (time_to_deadline - reserve)
                             : 0u;
    }

    tok.sleep_start_ns = host_now_ns;
    tok.paced_before_input = true;

    /* Protect imminent guest VBlank deadline: skip sleeping if within reserve. */
    if (has_deadline && max_safe_sleep == 0u) {
        res.skipped_for_guest_deadline = true;
        tok.skipped_for_guest_deadline = true;
        tok.sleep_end_ns = host_now_ns;
        tok.slept_ns = 0u;
        ++hist.guest_deadlines_protected;
        if (out_result) *out_result = res;
        return true;
    }

    uint64_t slept_ns = 0u;

    if (pacer->caps.low_latency_available && pacer->plan.keep_sleep_and_markers_active) {
        /* Required even in TK_REFLEX_OFF when low_latency_available! */
        res.called_driver_sleep = true;
        const uint64_t sig_val = pacer->next_sleep_signal_value++;
        if (pacer->ops.latency_sleep) {
            pacer->ops.latency_sleep(pacer->ops.user_data, sig_val, &slept_ns);
        } else if (pacer->vk_dispatch.loaded && pacer->vk_dispatch.vk_swapchain &&
                   pacer->vk_dispatch.pfn_latency_sleep) {
            TkVkLatencySleepInfoNV info{};
            info.sType = TK_VK_STYPE_LATENCY_SLEEP_INFO_NV;
            info.pNext = nullptr;
            info.signalSemaphore = nullptr;
            info.value = sig_val;
            auto fn = reinterpret_cast<PfnVkLatencySleepNV>(
                pacer->vk_dispatch.pfn_latency_sleep);
            const uint64_t t0 = pacer_now_ns(pacer);
            fn(pacer->vk_dispatch.vk_device, pacer->vk_dispatch.vk_swapchain, &info);
            const uint64_t t1 = pacer_now_ns(pacer);
            slept_ns = (t1 > t0) ? (t1 - t0) : 0u;
        }
        ++hist.sleep_calls;
        hist.total_slept_ns += slept_ns;
    } else {
        /* Portable short-queue pacing for non-NVIDIA / unsupported GPUs. */
        uint64_t desired_sleep_ns = 0u;

        /* 1) Short-queue drain: if GPU already has max_in_flight_frames queued,
         * wait a bounded slice rather than building a 3-frame render queue. */
        if (pacer->in_flight_gpu_frames >= pacer->plan.max_in_flight_frames) {
            res.waited_for_gpu_queue = true;
            if (pacer->ewma_gpu_time_ns > pacer->ewma_cpu_build_ns) {
                desired_sleep_ns = pacer->ewma_gpu_time_ns - pacer->ewma_cpu_build_ns;
            }
        }

        /* 2) Single app-side fixed cap (only when active & never double-limiting). */
        if (pacer->plan.app_sleep_cap_enabled &&
            pacer->plan.app_cap_interval_ns > 0u &&
            pacer->has_last_present) {
            const uint64_t target_ns = pacer->last_present_host_ns + pacer->plan.app_cap_interval_ns;
            if (target_ns > host_now_ns) {
                const uint64_t cap_wait = target_ns - host_now_ns;
                if (cap_wait > desired_sleep_ns) {
                    desired_sleep_ns = cap_wait;
                }
            }
        }

        if (desired_sleep_ns > 0u) {
            if (has_deadline && desired_sleep_ns > max_safe_sleep) {
                desired_sleep_ns = max_safe_sleep;
                res.clamped_for_guest_deadline = true;
                tok.clamped_for_guest_deadline = true;
                ++hist.guest_deadlines_protected;
            }
            if (desired_sleep_ns > 0u && pacer->ops.sleep_portable_ns) {
                res.called_portable_sleep = true;
                pacer->ops.sleep_portable_ns(pacer->ops.user_data, desired_sleep_ns);
                slept_ns = desired_sleep_ns;
                ++hist.sleep_calls;
                hist.total_slept_ns += slept_ns;
            }
        }
    }

    tok.slept_ns = slept_ns;
    tok.sleep_end_ns = host_now_ns + slept_ns;
    res.slept_ns = slept_ns;

    if (out_result) {
        *out_result = res;
    }
    return true;
}

bool tk_reflex_mark(TkReflexPacer *pacer,
                    uint64_t present_id,
                    TkLatencyMarkerKind marker,
                    uint64_t timestamp_ns) {
    if (!pacer || !pacer->frame_active) {
        return false;
    }

    TkLatencyFrameToken &tok = pacer->active_token;
    TkReflexModeHistory &hist = pacer->mode_hist[static_cast<unsigned>(tok.mode_at_frame)];

    if (tok.present_id != present_id) {
        ++hist.token_mismatch_errors;
        tok.marker_order_valid = false;
        return false;
    }

    if (!validate_marker_order(tok, marker)) {
        ++hist.marker_order_violations;
        tok.marker_order_valid = false;
        return false;
    }

    const uint64_t ts = (timestamp_ns > 0u) ? timestamp_ns : pacer_now_ns(pacer);
    tok.markers_emitted_mask |= marker_bit(marker);

    switch (marker) {
        case TK_MARKER_SIMULATION_START:
            tok.sim_start_ns = ts;
            break;
        case TK_MARKER_SIMULATION_END:
            tok.sim_end_ns = ts;
            break;
        case TK_MARKER_INPUT_SAMPLE:
            tok.input_sample_ns = ts;
            break;
        case TK_MARKER_RENDERSUBMIT_START:
            tok.submit_start_ns = ts;
            break;
        case TK_MARKER_RENDERSUBMIT_END:
            tok.submit_end_ns = ts;
            break;
        case TK_MARKER_PRESENT_START:
            tok.present_start_ns = ts;
            break;
        case TK_MARKER_PRESENT_END:
            tok.present_end_ns = ts;
            break;
        case TK_MARKER_OUT_OF_BAND_RENDERSUBMIT_START:
            tok.oob_submit_start_ns = ts;
            break;
        case TK_MARKER_OUT_OF_BAND_RENDERSUBMIT_END:
            tok.oob_submit_end_ns = ts;
            break;
        case TK_MARKER_OUT_OF_BAND_PRESENT_START:
            tok.oob_present_start_ns = ts;
            break;
        case TK_MARKER_OUT_OF_BAND_PRESENT_END:
            tok.oob_present_end_ns = ts;
            break;
        case TK_MARKER_LATENCY_PING:
            tok.latency_ping_ns = ts;
            tok.latency_ping_emitted = true;
            ++hist.latency_pings;
            break;
        case TK_MARKER_FLASH_INDICATOR:
            tok.flash_indicator_ns = ts;
            tok.flash_indicator_emitted = true;
            ++hist.flash_indicators;
            break;
        case TK_MARKER_INTERP_ONLY_START:
        case TK_MARKER_INTERP_ONLY_END:
            break;
    }

    append_marker_log(pacer, present_id, marker, ts, tok.is_interpolation_only);

    /* Forward to Reflex / VK_NV_low_latency2 driver even in TK_REFLEX_OFF mode! */
    if (pacer->caps.low_latency_available && pacer->plan.keep_sleep_and_markers_active) {
        if (marker == TK_MARKER_LATENCY_PING) {
            if (pacer->ops.trigger_pcl_ping) {
                pacer->ops.trigger_pcl_ping(pacer->ops.user_data, present_id, ts);
            }
            if (pacer->ops.set_marker) {
                pacer->ops.set_marker(pacer->ops.user_data, present_id, marker, ts,
                                      tok.is_interpolation_only);
            }
        } else if (pacer->ops.set_marker) {
            pacer->ops.set_marker(pacer->ops.user_data, present_id, marker, ts,
                                  tok.is_interpolation_only);
        } else if (pacer->vk_dispatch.loaded && pacer->vk_dispatch.vk_swapchain &&
                   pacer->vk_dispatch.pfn_set_marker &&
                   static_cast<int>(marker) <= static_cast<int>(TK_MARKER_OUT_OF_BAND_PRESENT_END)) {
            TkVkSetLatencyMarkerInfoNV info{};
            info.sType = TK_VK_STYPE_SET_LATENCY_MARKER_INFO_NV;
            info.pNext = nullptr;
            info.presentID = present_id;
            info.marker = static_cast<VkLatencyMarkerNV>(marker);
            auto fn = reinterpret_cast<PfnVkSetLatencyMarkerNV>(
                pacer->vk_dispatch.pfn_set_marker);
            fn(pacer->vk_dispatch.vk_device, pacer->vk_dispatch.vk_swapchain, &info);
        }
    }

    return true;
}

bool tk_reflex_trigger_ping_and_flash(TkReflexPacer *pacer,
                                      uint64_t present_id,
                                      uint64_t timestamp_ns,
                                      bool trigger_flash_indicator) {
    if (!tk_reflex_mark(pacer, present_id, TK_MARKER_LATENCY_PING, timestamp_ns)) {
        return false;
    }
    if (trigger_flash_indicator) {
        return tk_reflex_mark(pacer, present_id, TK_MARKER_FLASH_INDICATOR, timestamp_ns);
    }
    return true;
}

bool tk_reflex_end_frame(TkReflexPacer *pacer,
                         uint64_t present_id,
                         uint64_t gpu_frame_time_ns,
                         TkLatencyFrameToken *out_completed) {
    if (!pacer || !pacer->frame_active) {
        return false;
    }

    TkLatencyFrameToken &tok = pacer->active_token;
    TkReflexModeHistory &hist = pacer->mode_hist[static_cast<unsigned>(tok.mode_at_frame)];

    if (tok.present_id != present_id) {
        ++hist.token_mismatch_errors;
        tok.marker_order_valid = false;
        return false;
    }

    const uint64_t present_done_ns =
        (tok.present_end_ns > 0u) ? tok.present_end_ns
        : (tok.oob_present_end_ns > 0u) ? tok.oob_present_end_ns
        : pacer_now_ns(pacer);

    /* Compute true controller-to-present latency (including any extra buffered
     * pose latency that a driver marker alone cannot see). */
    uint64_t base_c2p = 0u;
    if (tok.input_poll_host_ns > 0u && present_done_ns >= tok.input_poll_host_ns) {
        base_c2p = present_done_ns - tok.input_poll_host_ns;
    } else if (tok.sim_start_ns > 0u && present_done_ns >= tok.sim_start_ns) {
        base_c2p = present_done_ns - tok.sim_start_ns;
    }
    tok.controller_to_present_ns = base_c2p + tok.extra_buffered_pose_ns;

    const uint64_t work_start_ns =
        (tok.sim_start_ns > 0u) ? tok.sim_start_ns
        : (tok.submit_start_ns > 0u) ? tok.submit_start_ns
        : tok.oob_submit_start_ns;
    tok.sim_to_present_ns =
        (work_start_ns > 0u && present_done_ns >= work_start_ns)
            ? (present_done_ns - work_start_ns)
            : 0u;

    tok.completed = true;

    /* Update portable short-queue EWMA estimates. */
    const uint64_t cpu_start = work_start_ns;
    const uint64_t cpu_end =
        (tok.submit_end_ns > 0u) ? tok.submit_end_ns
        : (tok.oob_submit_end_ns > 0u) ? tok.oob_submit_end_ns
        : present_done_ns;
    if (cpu_start > 0u && cpu_end >= cpu_start) {
        const uint64_t cpu_ns = cpu_end - cpu_start;
        pacer->ewma_cpu_build_ns = (pacer->ewma_cpu_build_ns == 0u)
                                       ? cpu_ns
                                       : ((pacer->ewma_cpu_build_ns * 7u + cpu_ns) / 8u);
    }
    if (gpu_frame_time_ns > 0u) {
        pacer->ewma_gpu_time_ns = (pacer->ewma_gpu_time_ns == 0u)
                                      ? gpu_frame_time_ns
                                      : ((pacer->ewma_gpu_time_ns * 7u + gpu_frame_time_ns) / 8u);
    }
    ++pacer->in_flight_gpu_frames;
    pacer->last_present_host_ns = present_done_ns;
    pacer->has_last_present = true;

    /* Record telemetry in per-mode ring buffer. */
    hist.c2p_ns[hist.head] = tok.controller_to_present_ns;
    hist.s2p_ns[hist.head] = tok.sim_to_present_ns;
    hist.head = (hist.head + 1u) % TK_REFLEX_LATENCY_HIST_CAP;
    if (hist.count < TK_REFLEX_LATENCY_HIST_CAP) {
        ++hist.count;
    }
    ++hist.total_frames;
    if (tok.is_interpolation_only) {
        ++hist.interpolation_only_frames;
    } else {
        ++hist.guest_simulated_frames;
    }

    pacer->last_completed_token = tok;
    pacer->has_completed_token = true;
    pacer->frame_active = false;

    if (out_completed) {
        *out_completed = tok;
    }
    return true;
}

void tk_reflex_retire_gpu_frame(TkReflexPacer *pacer, uint64_t gpu_time_ns) {
    if (!pacer) {
        return;
    }
    if (pacer->in_flight_gpu_frames > 0u) {
        --pacer->in_flight_gpu_frames;
    }
    if (gpu_time_ns > 0u) {
        pacer->ewma_gpu_time_ns = (pacer->ewma_gpu_time_ns == 0u)
                                      ? gpu_time_ns
                                      : ((pacer->ewma_gpu_time_ns * 7u + gpu_time_ns) / 8u);
    }
}

bool tk_reflex_notify_out_of_band_queue(TkReflexPacer *pacer,
                                        void *vk_queue,
                                        bool is_present_queue) {
    if (!pacer || !pacer->caps.low_latency_available) {
        return false;
    }
    if (pacer->ops.notify_out_of_band) {
        return pacer->ops.notify_out_of_band(pacer->ops.user_data, is_present_queue);
    }
    if (pacer->vk_dispatch.loaded && vk_queue && pacer->vk_dispatch.pfn_notify_oob) {
        TkVkOutOfBandQueueTypeInfoNV info{};
        info.sType = TK_VK_STYPE_OUT_OF_BAND_QUEUE_TYPE_INFO_NV;
        info.pNext = nullptr;
        info.queueType = is_present_queue ? 1 : 0; /* RENDER=0, PRESENT=1 */
        auto fn = reinterpret_cast<PfnVkQueueNotifyOutOfBandNV>(
            pacer->vk_dispatch.pfn_notify_oob);
        fn(vk_queue, &info);
        return true;
    }
    return false;
}

/* =========================================================================
 * 5. Telemetry & Verification Queries
 * ========================================================================= */

bool tk_reflex_get_mode_telemetry(const TkReflexPacer *pacer,
                                  TkReflexMode mode,
                                  TkReflexModeTelemetry *out) {
    if (!pacer || !out) {
        return false;
    }
    const unsigned idx = static_cast<unsigned>(mode);
    if (idx >= TK_REFLEX_MODE_COUNT) {
        return false;
    }
    const TkReflexModeHistory &hist = pacer->mode_hist[idx];
    std::memset(out, 0, sizeof(*out));
    out->mode = mode;
    compute_percentiles(hist.c2p_ns, hist.count, &out->controller_to_present);
    compute_percentiles(hist.s2p_ns, hist.count, &out->sim_to_present);
    out->total_frames = hist.total_frames;
    out->guest_simulated_frames = hist.guest_simulated_frames;
    out->interpolation_only_frames = hist.interpolation_only_frames;
    out->sleep_calls = hist.sleep_calls;
    out->total_slept_ns = hist.total_slept_ns;
    out->guest_deadlines_protected = hist.guest_deadlines_protected;
    out->latency_pings = hist.latency_pings;
    out->flash_indicators = hist.flash_indicators;
    out->marker_order_violations = hist.marker_order_violations;
    out->token_mismatch_errors = hist.token_mismatch_errors;
    return true;
}

uint32_t tk_reflex_copy_recent_markers(const TkReflexPacer *pacer,
                                       TkRecordedMarker *out_markers,
                                       uint32_t max_count) {
    if (!pacer || !out_markers || max_count == 0u || pacer->marker_log_count == 0u) {
        return 0u;
    }
    const uint32_t to_copy = (pacer->marker_log_count < max_count)
                                 ? pacer->marker_log_count
                                 : max_count;
    const uint32_t oldest =
        (pacer->marker_log_head + TK_REFLEX_MARKER_LOG_CAP - pacer->marker_log_count) %
        TK_REFLEX_MARKER_LOG_CAP;
    const uint32_t start_offset = pacer->marker_log_count - to_copy;

    for (uint32_t i = 0u; i < to_copy; ++i) {
        const uint32_t slot = (oldest + start_offset + i) % TK_REFLEX_MARKER_LOG_CAP;
        out_markers[i] = pacer->marker_log[slot];
    }
    return to_copy;
}
