/* src/remaster/tk_presentation_mode.cpp
 *
 * Implementation of Thrill Kill Remaster (M5) Two-Presentation Controller.
 */

#include "tk_presentation_mode.h"

#include <cctype>
#include <cstdio>
#include <cstring>

namespace {

static const TkPresentationChoiceInfo k_player_choices[TK_PRESENTATION_CHOICE_COUNT] = {
    {
        TK_PRESENTATION_ORIGINAL,
        "original",
        "Original",
        "Original 4:3 PS1 picture, timing, native draw list, stock blood and shadows."
    },
    {
        TK_PRESENTATION_REMASTER,
        "remaster",
        "Remaster",
        "Native-resolution 3D, corrected geometry, dynamic shadows, lighting and enhanced blood."
    }
};

static const char *const k_rejected_third_presets[] = {
    "clean",
    "hybrid",
    "rt",
    "pt",
    "ray_traced",
    "raytraced",
    "raytrace",
    "ray_tracing",
    "path_traced",
    "pathtraced",
    "pathtrace",
    "path_tracing",
    "raster",
    "raster_shadows",
    "hybrid_rt",
    "full_path_traced",
    "full_pt",
    "clean_4_3",
    "remaster_raster",
    "remaster_rt",
    "remaster_pt",
    "ultra",
    "high",
    "medium",
    "low"
};

static const char *const k_dev_view_tokens[] = {
    "dev_normal",
    "geometry_only",
    "lighting_only",
    "direct_only",
    "one_bounce",
    "progressive_ref",
    "raw_no_denoise",
    "wipe_split",
    "wireframe",
    "albedo_only",
    "normals_only",
    "roughness_only",
    "progressive_reference"
};

struct LegacyAlias {
    const char        *token;
    TkPresentationMode target;
};

static const LegacyAlias k_legacy_aliases[] = {
    { "4:3_orig",      TK_PRESENTATION_ORIGINAL },
    { "stock",         TK_PRESENTATION_ORIGINAL },
    { "classic",       TK_PRESENTATION_ORIGINAL },
    { "ps1",           TK_PRESENTATION_ORIGINAL },
    { "native",        TK_PRESENTATION_ORIGINAL },
    { "legacy",        TK_PRESENTATION_ORIGINAL },
    { "16:9_orig",     TK_PRESENTATION_REMASTER },
    { "16:9_uncapped", TK_PRESENTATION_REMASTER },
    { "enhanced",      TK_PRESENTATION_REMASTER },
    { "hd",            TK_PRESENTATION_REMASTER }
};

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

bool trim_token(const char *raw, char *out, size_t out_size) {
    if (!raw || !out || out_size < 2u) {
        return false;
    }
    while (*raw != '\0' && std::isspace(static_cast<unsigned char>(*raw))) {
        ++raw;
    }
    const size_t len_full = std::strlen(raw);
    size_t end = len_full;
    while (end > 0u && std::isspace(static_cast<unsigned char>(raw[end - 1u]))) {
        --end;
    }
    if (end == 0u || end >= out_size) {
        return false;
    }
    for (size_t i = 0u; i < end; ++i) {
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(raw[i])));
    }
    out[end] = '\0';
    return true;
}

bool matches_any_ci(const char *lower_tok, const char *const *table, size_t count) {
    for (size_t i = 0u; i < count; ++i) {
        if (std::strcmp(lower_tok, table[i]) == 0) {
            return true;
        }
    }
    return false;
}

void set_lighting_status(TkEffectiveLightingStatus *st,
                         TkEffectiveLightingPath path,
                         bool stepped_down,
                         const char *reason) {
    if (!st) {
        return;
    }
    std::memset(st, 0, sizeof(*st));
    st->path = path;
    st->token = tk_light_path_to_token(path);
    st->label = tk_light_path_to_label(path);
    st->is_read_only = true;
    st->rt_hardware_used = (path == TK_LIGHT_PATH_HYBRID_RT ||
                            path == TK_LIGHT_PATH_FULL_PATH_TRACED);
    st->stepped_down_for_budget = stepped_down;
    st->suppress_blob_static_shadows = (path == TK_LIGHT_PATH_FULL_PATH_TRACED);
    copy_cstr(st->reason, sizeof(st->reason), reason);
}

void record_fallback_reason(TkPresentationController *ctrl,
                            TkBackendFailureKind kind,
                            const char *detail_reason) {
    ctrl->fallback_active = true;
    ctrl->last_failure_kind = kind;
    ++ctrl->fallback_count;

    const char *prefix = "Enhanced backend failure";
    switch (kind) {
        case TK_BACKEND_FAIL_VULKAN_UNAVAILABLE:
            prefix = "Vulkan backend unavailable";
            break;
        case TK_BACKEND_FAIL_DEVICE_CREATION:
            prefix = "Vulkan device creation failed";
            break;
        case TK_BACKEND_FAIL_DEVICE_LOST:
            prefix = "Vulkan device lost (VK_ERROR_DEVICE_LOST)";
            break;
        case TK_BACKEND_FAIL_SWAPCHAIN_ERROR:
            prefix = "Vulkan swapchain failed";
            break;
        case TK_BACKEND_FAIL_SHADER_OR_PIPELINE:
            prefix = "Remaster shader/pipeline initialization failed";
            break;
        case TK_BACKEND_FAIL_VALIDATION_ERROR:
            prefix = "Vulkan validation error triggered safe recovery";
            break;
        case TK_BACKEND_FAIL_OUT_OF_MEMORY:
            prefix = "Enhanced backend ran out of GPU memory";
            break;
        case TK_BACKEND_FAIL_RT_UNSUPPORTED:
            prefix = "Hardware ray tracing unavailable";
            break;
        case TK_BACKEND_FAIL_NONE:
        default:
            break;
    }

    if (detail_reason && detail_reason[0] != '\0') {
        std::snprintf(ctrl->fallback_reason, sizeof(ctrl->fallback_reason),
                      "%s: %s (returned to Original)", prefix, detail_reason);
    } else {
        std::snprintf(ctrl->fallback_reason, sizeof(ctrl->fallback_reason),
                      "%s (returned to Original)", prefix);
    }
}

uint32_t collect_current_round_stains(TkPresentationController *ctrl,
                                      uint32_t match_epoch,
                                      uint64_t guest_vblank,
                                      TkVerifiedCombatEvent *out_list,
                                      uint32_t max_out,
                                      uint32_t *out_stale_pruned) {
    uint32_t write_idx = 0u;
    uint32_t stain_count = 0u;
    uint32_t stale_pruned = 0u;

    for (uint32_t i = 0u; i < ctrl->round_event_count; ++i) {
        TkVerifiedCombatEvent ev = ctrl->round_events[i];
        if (ev.match_epoch != match_epoch) {
            ++stale_pruned;
            ++ctrl->purged_stale_round_events;
            continue;
        }
        /* Past and current-tick events have already occurred in combat;
         * mark their transient spray burst consumed so switching into Remaster
         * can never replay a hit twice. */
        if (ev.guest_tick <= guest_vblank) {
            ev.transient_burst_consumed = true;
        }
        if (ctrl->guest_blood_enabled &&
            ev.creates_persistent_stain &&
            ev.guest_tick <= guest_vblank) {
            ev.stain_active_in_remaster = true;
            if (out_list && stain_count < max_out) {
                out_list[stain_count] = ev;
            }
            ++stain_count;
        } else {
            ev.stain_active_in_remaster = false;
        }
        ctrl->round_events[write_idx++] = ev;
    }
    ctrl->round_event_count = write_idx;
    if (out_stale_pruned) {
        *out_stale_pruned = stale_pruned;
    }
    return stain_count;
}

bool extract_toml_key_value(const char *line_start,
                            size_t line_len,
                            char *key_out,
                            size_t key_cap,
                            char *val_out,
                            size_t val_cap) {
    /* Strip leading whitespace and ignore comments / section headers / empty lines. */
    size_t i = 0u;
    while (i < line_len && std::isspace(static_cast<unsigned char>(line_start[i]))) {
        ++i;
    }
    if (i >= line_len || line_start[i] == '#' || line_start[i] == '[') {
        return false;
    }

    size_t eq = i;
    while (eq < line_len && line_start[eq] != '=') {
        if (line_start[eq] == '#') {
            return false;
        }
        ++eq;
    }
    if (eq >= line_len) {
        return false;
    }

    /* Key */
    size_t k_end = eq;
    while (k_end > i && std::isspace(static_cast<unsigned char>(line_start[k_end - 1u]))) {
        --k_end;
    }
    const size_t k_len = k_end - i;
    if (k_len == 0u || k_len >= key_cap) {
        return false;
    }
    for (size_t k = 0u; k < k_len; ++k) {
        key_out[k] = static_cast<char>(
            std::tolower(static_cast<unsigned char>(line_start[i + k])));
    }
    key_out[k_len] = '\0';

    /* Value */
    size_t v_start = eq + 1u;
    while (v_start < line_len && std::isspace(static_cast<unsigned char>(line_start[v_start]))) {
        ++v_start;
    }
    if (v_start >= line_len) {
        return false;
    }

    if (line_start[v_start] == '"' || line_start[v_start] == '\'') {
        const char quote = line_start[v_start++];
        size_t v_end = v_start;
        while (v_end < line_len && line_start[v_end] != quote) {
            ++v_end;
        }
        if (v_end >= line_len) {
            return false; /* Unterminated string */
        }
        const size_t v_len = v_end - v_start;
        if (v_len >= val_cap) {
            return false;
        }
        std::memcpy(val_out, line_start + v_start, v_len);
        val_out[v_len] = '\0';
        return true;
    }

    /* Unquoted value up to '#' or end-of-line */
    size_t v_end = v_start;
    while (v_end < line_len && line_start[v_end] != '#') {
        ++v_end;
    }
    while (v_end > v_start &&
           std::isspace(static_cast<unsigned char>(line_start[v_end - 1u]))) {
        --v_end;
    }
    const size_t v_len = v_end - v_start;
    if (v_len == 0u || v_len >= val_cap) {
        return false;
    }
    std::memcpy(val_out, line_start + v_start, v_len);
    val_out[v_len] = '\0';
    return true;
}

} // namespace

/* =========================================================================
 * 1. Strictly Two-Choice Player Presentation Contract
 * ========================================================================= */

const TkPresentationChoiceInfo *tk_pres_mode_choices(size_t *out_count) {
    if (out_count) {
        *out_count = TK_PRESENTATION_CHOICE_COUNT;
    }
    return k_player_choices;
}

bool tk_pres_mode_is_valid(TkPresentationMode mode) {
    return mode == TK_PRESENTATION_ORIGINAL || mode == TK_PRESENTATION_REMASTER;
}

const char *tk_pres_mode_to_token(TkPresentationMode mode) {
    if (mode == TK_PRESENTATION_ORIGINAL) {
        return "original";
    }
    if (mode == TK_PRESENTATION_REMASTER) {
        return "remaster";
    }
    return nullptr;
}

const char *tk_pres_mode_to_label(TkPresentationMode mode) {
    if (mode == TK_PRESENTATION_ORIGINAL) {
        return "Original";
    }
    if (mode == TK_PRESENTATION_REMASTER) {
        return "Remaster";
    }
    return nullptr;
}

TkPresentationMode tk_pres_mode_toggled(TkPresentationMode mode) {
    if (mode == TK_PRESENTATION_ORIGINAL) {
        return TK_PRESENTATION_REMASTER;
    }
    return TK_PRESENTATION_ORIGINAL;
}

bool tk_pres_mode_parse(const char *token,
                        TkPresentationMode *out_mode,
                        TkPresParseStatus *out_status) {
    char clean[64];
    if (!trim_token(token, clean, sizeof(clean))) {
        if (out_status) {
            *out_status = TK_PRES_PARSE_INVALID;
        }
        return false;
    }

    if (std::strcmp(clean, "original") == 0) {
        if (out_mode) {
            *out_mode = TK_PRESENTATION_ORIGINAL;
        }
        if (out_status) {
            *out_status = TK_PRES_PARSE_OK;
        }
        return true;
    }
    if (std::strcmp(clean, "remaster") == 0) {
        if (out_mode) {
            *out_mode = TK_PRESENTATION_REMASTER;
        }
        if (out_status) {
            *out_status = TK_PRES_PARSE_OK;
        }
        return true;
    }

    if (matches_any_ci(clean, k_dev_view_tokens,
                       sizeof(k_dev_view_tokens) / sizeof(k_dev_view_tokens[0]))) {
        if (out_status) {
            *out_status = TK_PRES_PARSE_REJECTED_DEV_VIEW;
        }
        return false;
    }

    if (matches_any_ci(clean, k_rejected_third_presets,
                       sizeof(k_rejected_third_presets) / sizeof(k_rejected_third_presets[0]))) {
        if (out_status) {
            *out_status = TK_PRES_PARSE_REJECTED_THIRD_PRESET;
        }
        return false;
    }

    if (out_status) {
        *out_status = TK_PRES_PARSE_INVALID;
    }
    return false;
}

bool tk_pres_mode_parse_legacy(const char *token,
                               TkPresentationMode *out_mode,
                               TkPresParseStatus *out_status,
                               char *note,
                               size_t note_size) {
    if (note && note_size > 0u) {
        note[0] = '\0';
    }

    TkPresParseStatus strict_st = TK_PRES_PARSE_INVALID;
    if (tk_pres_mode_parse(token, out_mode, &strict_st)) {
        if (out_status) {
            *out_status = TK_PRES_PARSE_OK;
        }
        return true;
    }

    /* Third presets and dev diagnostic views are NEVER migrated into choices. */
    if (strict_st == TK_PRES_PARSE_REJECTED_THIRD_PRESET) {
        if (out_status) {
            *out_status = TK_PRES_PARSE_REJECTED_THIRD_PRESET;
        }
        copy_cstr(note, note_size,
                  "Rejected unsupported 3rd presentation preset; only 'original' and 'remaster' exist.");
        return false;
    }
    if (strict_st == TK_PRES_PARSE_REJECTED_DEV_VIEW) {
        if (out_status) {
            *out_status = TK_PRES_PARSE_REJECTED_DEV_VIEW;
        }
        copy_cstr(note, note_size,
                  "Rejected developer diagnostic view; dev views cannot be saved as presentation.");
        return false;
    }

    char clean[64];
    if (!trim_token(token, clean, sizeof(clean))) {
        if (out_status) {
            *out_status = TK_PRES_PARSE_INVALID;
        }
        copy_cstr(note, note_size, "Empty or invalid presentation token.");
        return false;
    }

    for (size_t i = 0u; i < sizeof(k_legacy_aliases) / sizeof(k_legacy_aliases[0]); ++i) {
        if (std::strcmp(clean, k_legacy_aliases[i].token) == 0) {
            if (out_mode) {
                *out_mode = k_legacy_aliases[i].target;
            }
            if (out_status) {
                *out_status = TK_PRES_PARSE_MIGRATED_LEGACY;
            }
            if (note && note_size > 0u) {
                std::snprintf(note, note_size,
                              "Migrated legacy value '%s' to presentation = \"%s\".",
                              clean, tk_pres_mode_to_token(k_legacy_aliases[i].target));
            }
            return true;
        }
    }

    if (out_status) {
        *out_status = TK_PRES_PARSE_INVALID;
    }
    copy_cstr(note, note_size, "Unknown presentation value rejected.");
    return false;
}

size_t tk_pres_mode_serialize_toml(TkPresentationMode mode,
                                   char *buf,
                                   size_t buf_size) {
    const char *tok = tk_pres_mode_to_token(mode);
    if (!tok) {
        return 0u;
    }
    char line[64];
    const int needed = std::snprintf(line, sizeof(line), "%s = \"%s\"\n",
                                     TK_PRESENTATION_CONFIG_KEY, tok);
    if (needed <= 0) {
        return 0u;
    }
    const size_t len = static_cast<size_t>(needed);
    if (buf && buf_size > 0u) {
        if (buf_size <= len) {
            return 0u;
        }
        std::memcpy(buf, line, len + 1u);
    }
    return len;
}

bool tk_pres_mode_deserialize_toml(const char *toml_text,
                                   size_t length,
                                   bool allow_legacy_migration,
                                   TkPresentationMode *out_mode,
                                   TkPresParseStatus *out_status,
                                   char *reason,
                                   size_t reason_size) {
    if (reason && reason_size > 0u) {
        reason[0] = '\0';
    }
    if (!toml_text || length == 0u) {
        if (out_status) {
            *out_status = TK_PRES_PARSE_INVALID;
        }
        copy_cstr(reason, reason_size, "Empty presentation configuration.");
        return false;
    }

    bool found_presentation = false;
    char pres_val[64] = {0};
    bool found_legacy_profile = false;
    char legacy_val[64] = {0};

    size_t pos = 0u;
    while (pos < length) {
        size_t line_end = pos;
        while (line_end < length && toml_text[line_end] != '\n' && toml_text[line_end] != '\r') {
            ++line_end;
        }
        char key[64];
        char val[64];
        if (extract_toml_key_value(toml_text + pos, line_end - pos,
                                   key, sizeof(key), val, sizeof(val))) {
            if (std::strcmp(key, TK_PRESENTATION_CONFIG_KEY) == 0) {
                found_presentation = true;
                copy_cstr(pres_val, sizeof(pres_val), val);
            } else if (std::strcmp(key, "visual_profile") == 0) {
                found_legacy_profile = true;
                copy_cstr(legacy_val, sizeof(legacy_val), val);
            }
        }
        pos = line_end;
        while (pos < length && (toml_text[pos] == '\n' || toml_text[pos] == '\r')) {
            ++pos;
        }
    }

    if (found_presentation) {
        if (allow_legacy_migration) {
            return tk_pres_mode_parse_legacy(pres_val, out_mode, out_status, reason, reason_size);
        }
        TkPresParseStatus st = TK_PRES_PARSE_INVALID;
        const bool ok = tk_pres_mode_parse(pres_val, out_mode, &st);
        if (out_status) {
            *out_status = st;
        }
        if (!ok) {
            if (st == TK_PRES_PARSE_REJECTED_THIRD_PRESET) {
                copy_cstr(reason, reason_size,
                          "Rejected 3rd presentation preset in config; only 'original' or 'remaster' allowed.");
            } else if (st == TK_PRES_PARSE_REJECTED_DEV_VIEW) {
                copy_cstr(reason, reason_size,
                          "Rejected developer diagnostic view in 'presentation' config key.");
            } else {
                copy_cstr(reason, reason_size, "Invalid 'presentation' config value.");
            }
        }
        return ok;
    }

    if (allow_legacy_migration && found_legacy_profile) {
        return tk_pres_mode_parse_legacy(legacy_val, out_mode, out_status, reason, reason_size);
    }

    if (out_status) {
        *out_status = TK_PRES_PARSE_INVALID;
    }
    copy_cstr(reason, reason_size, "Missing 'presentation' key in configuration.");
    return false;
}

bool tk_pres_hotkey_can_register_stop(const char *token) {
    TkPresentationMode parsed = TK_PRESENTATION_ORIGINAL;
    TkPresParseStatus st = TK_PRES_PARSE_INVALID;
    return tk_pres_mode_parse(token, &parsed, &st) && st == TK_PRES_PARSE_OK;
}

TkPresentationMode tk_pres_hotkey_next_stop(TkPresentationMode current) {
    return tk_pres_mode_toggled(current);
}

/* =========================================================================
 * 2. Read-Only Effective Lighting Path Selection
 * ========================================================================= */

const char *tk_light_path_to_token(TkEffectiveLightingPath path) {
    switch (path) {
        case TK_LIGHT_PATH_ORIGINAL:         return "original";
        case TK_LIGHT_PATH_RASTER_SHADOWS:   return "raster_shadows";
        case TK_LIGHT_PATH_HYBRID_RT:        return "hybrid_rt";
        case TK_LIGHT_PATH_FULL_PATH_TRACED: return "full_path_traced";
        default:                             return "original";
    }
}

const char *tk_light_path_to_label(TkEffectiveLightingPath path) {
    switch (path) {
        case TK_LIGHT_PATH_ORIGINAL:         return "Original (PS1 Native)";
        case TK_LIGHT_PATH_RASTER_SHADOWS:   return "Raster Shadows";
        case TK_LIGHT_PATH_HYBRID_RT:        return "Hybrid Ray Tracing";
        case TK_LIGHT_PATH_FULL_PATH_TRACED: return "Full Path Traced";
        default:                             return "Original (PS1 Native)";
    }
}

void tk_pres_select_effective_lighting_path(TkPresentationMode active_mode,
                                            TkEffectiveLightingPath previous_path,
                                            const TkLightingBudgetInput *input,
                                            TkEffectiveLightingStatus *out_status) {
    if (!out_status) {
        return;
    }

    if (active_mode != TK_PRESENTATION_REMASTER) {
        set_lighting_status(out_status, TK_LIGHT_PATH_ORIGINAL, false,
                            "Original presentation active (native PS1 lighting and draw list).");
        return;
    }

    if (!input || !input->vulkan_available || !input->vulkan_device_healthy) {
        set_lighting_status(out_status, TK_LIGHT_PATH_ORIGINAL, false,
                            "Vulkan enhanced backend unavailable; Original fallback required.");
        return;
    }

    /* Hardware ceiling inside Remaster */
    TkEffectiveLightingPath hw_ceiling = TK_LIGHT_PATH_RASTER_SHADOWS;
    if (!input->rt_disabled_by_policy && input->rt_ray_query_supported) {
        hw_ceiling = input->rt_full_pt_supported
                         ? TK_LIGHT_PATH_FULL_PATH_TRACED
                         : TK_LIGHT_PATH_HYBRID_RT;
    }

    /* Start from clamped previous Remaster tier (or hw_ceiling if entering Remaster). */
    TkEffectiveLightingPath chosen = hw_ceiling;
    bool stepped_down = false;

    const bool had_remaster_tier =
        (previous_path == TK_LIGHT_PATH_RASTER_SHADOWS ||
         previous_path == TK_LIGHT_PATH_HYBRID_RT ||
         previous_path == TK_LIGHT_PATH_FULL_PATH_TRACED);

    if (had_remaster_tier) {
        chosen = (previous_path > hw_ceiling) ? hw_ceiling : previous_path;
        stepped_down = (chosen < hw_ceiling);
    } else if (input->target_frame_budget_ms > 0.0) {
        /* Cold-start static estimate selection within budget (without mutating presentation). */
        if (chosen == TK_LIGHT_PATH_FULL_PATH_TRACED &&
            input->estimated_full_pt_ms > 0.0 &&
            input->estimated_full_pt_ms > input->target_frame_budget_ms) {
            chosen = TK_LIGHT_PATH_HYBRID_RT;
            stepped_down = true;
        }
        if (chosen == TK_LIGHT_PATH_HYBRID_RT &&
            input->estimated_hybrid_rt_ms > 0.0 &&
            input->estimated_hybrid_rt_ms > input->target_frame_budget_ms) {
            chosen = TK_LIGHT_PATH_RASTER_SHADOWS;
            stepped_down = true;
        }
    }

    const uint32_t down_thresh = (input->downgrade_frame_threshold > 0u)
                                     ? input->downgrade_frame_threshold
                                     : TK_PRES_DEFAULT_DOWNGRADE_FRAMES;
    const uint32_t up_thresh = (input->upgrade_frame_threshold > 0u)
                                   ? input->upgrade_frame_threshold
                                   : TK_PRES_DEFAULT_UPGRADE_FRAMES;

    /* Change internal quality only after sustained load / sustained headroom. */
    if (input->target_frame_budget_ms > 0.0 && input->measured_gpu_p95_ms > 0.0) {
        if (input->measured_gpu_p95_ms > input->target_frame_budget_ms &&
            input->sustained_over_budget_frames >= down_thresh &&
            chosen > TK_LIGHT_PATH_RASTER_SHADOWS) {
            chosen = static_cast<TkEffectiveLightingPath>(static_cast<int>(chosen) - 1);
            stepped_down = true;
        } else if (input->measured_gpu_p95_ms <= input->target_frame_budget_ms * 0.75 &&
                   input->sustained_headroom_frames >= up_thresh &&
                   chosen < hw_ceiling) {
            chosen = static_cast<TkEffectiveLightingPath>(static_cast<int>(chosen) + 1);
            stepped_down = (chosen < hw_ceiling);
        }
    }

    char reason[TK_PRES_REASON_MAX];
    if (chosen == TK_LIGHT_PATH_FULL_PATH_TRACED) {
        std::snprintf(reason, sizeof(reason),
                      "Full path-traced lighting active within %.2f ms frame budget.",
                      input->target_frame_budget_ms > 0.0 ? input->target_frame_budget_ms : 16.67);
    } else if (chosen == TK_LIGHT_PATH_HYBRID_RT) {
        if (stepped_down) {
            std::snprintf(reason, sizeof(reason),
                          "Hybrid RT active (stepped down from full path tracing for %.2f ms budget%s).",
                          input->target_frame_budget_ms,
                          input->render_scale_locked_100 ? "; locked 100% scale preserved" : "");
        } else {
            copy_cstr(reason, sizeof(reason),
                      "Hybrid hardware ray tracing active (full path tracing not supported).");
        }
    } else {
        if (input->rt_disabled_by_policy) {
            copy_cstr(reason, sizeof(reason),
                      "Raster shadows active (hardware RT disabled by device/policy).");
        } else if (!input->rt_ray_query_supported) {
            copy_cstr(reason, sizeof(reason),
                      "Raster shadows active (GPU lacks VK_KHR_ray_query / acceleration structures).");
        } else if (stepped_down) {
            std::snprintf(reason, sizeof(reason),
                          "Raster shadows active (stepped down from RT for sustained %.2f ms budget).",
                          input->target_frame_budget_ms);
        } else {
            copy_cstr(reason, sizeof(reason), "Raster shadows active.");
        }
    }

    set_lighting_status(out_status, chosen, stepped_down, reason);
}

/* =========================================================================
 * 3. Developer-Only Diagnostic Views
 * ========================================================================= */

const char *tk_dev_view_to_token(TkDevDiagnosticView view) {
    switch (view) {
        case TK_DEV_VIEW_NORMAL:          return "dev_normal";
        case TK_DEV_VIEW_GEOMETRY_ONLY:   return "geometry_only";
        case TK_DEV_VIEW_LIGHTING_ONLY:   return "lighting_only";
        case TK_DEV_VIEW_DIRECT_ONLY:     return "direct_only";
        case TK_DEV_VIEW_ONE_BOUNCE:      return "one_bounce";
        case TK_DEV_VIEW_PROGRESSIVE_REF: return "progressive_ref";
        case TK_DEV_VIEW_RAW_NO_DENOISE:  return "raw_no_denoise";
        case TK_DEV_VIEW_WIPE_SPLIT:      return "wipe_split";
        default:                          return "dev_normal";
    }
}

bool tk_dev_view_is_compiled_in(void) {
#if TK_DEV_INSPECTOR
    return true;
#else
    return false;
#endif
}

/* =========================================================================
 * 4. Controller State Machine & Verified Round Event Ledger
 * ========================================================================= */

void tk_pres_controller_init(TkPresentationController *ctrl,
                             TkPresentationMode initial_mode,
                             const TkPresBackendCallbacks *callbacks) {
    if (!ctrl) {
        return;
    }
    std::memset(ctrl, 0, sizeof(*ctrl));
    const TkPresentationMode valid_mode = tk_pres_mode_is_valid(initial_mode)
                                              ? initial_mode
                                              : TK_PRESENTATION_ORIGINAL;
    ctrl->saved_mode = valid_mode;
    ctrl->active_mode = valid_mode;
    ctrl->pending_target = valid_mode;
    ctrl->switch_state = TK_PRES_SWITCH_IDLE;
    ctrl->presentation_epoch = 1u;
    ctrl->dev_inspector_enabled = false;
    ctrl->dev_view = TK_DEV_VIEW_NORMAL;
    ctrl->guest_blood_enabled = true;
    ctrl->current_match_epoch = 1u;

    if (callbacks) {
        ctrl->callbacks = *callbacks;
    }

    if (valid_mode == TK_PRESENTATION_ORIGINAL) {
        set_lighting_status(&ctrl->lighting_status, TK_LIGHT_PATH_ORIGINAL, false,
                            "Original presentation active (native PS1 lighting and draw list).");
    } else {
        set_lighting_status(&ctrl->lighting_status, TK_LIGHT_PATH_RASTER_SHADOWS, false,
                            "Remaster initialized (awaiting hardware RT/budget probe).");
    }
}

bool tk_pres_mode_request_switch(TkPresentationController *ctrl,
                                 TkPresentationMode target) {
    if (!ctrl || !tk_pres_mode_is_valid(target)) {
        return false;
    }

    const TkPresentationMode prev_saved = ctrl->saved_mode;
    ctrl->saved_mode = target;

    /* Toggling back to currently active mode cancels any in-flight prewarm. */
    if (target == ctrl->active_mode) {
        if (ctrl->switch_state == TK_PRES_SWITCH_PREWARMING ||
            ctrl->switch_state == TK_PRES_SWITCH_READY_FOR_BOUNDARY) {
            if (ctrl->callbacks.cancel_prewarm) {
                ctrl->callbacks.cancel_prewarm(ctrl->callbacks.user_data, ctrl->pending_target);
            }
        }
        ctrl->pending_target = ctrl->active_mode;
        ctrl->switch_state = TK_PRES_SWITCH_IDLE;
        ctrl->prewarm_progress = 0.0f;
        return true;
    }

    /* If already prewarming or ready for the same target, stay idempotent. */
    if ((ctrl->switch_state == TK_PRES_SWITCH_PREWARMING ||
         ctrl->switch_state == TK_PRES_SWITCH_READY_FOR_BOUNDARY) &&
        ctrl->pending_target == target) {
        return true;
    }

    /* Begin non-stuttering prewarm for destination backend. */
    ctrl->pending_target = target;
    ctrl->prewarm_progress = 0.0f;

    if (ctrl->callbacks.begin_prewarm) {
        char err[TK_PRES_REASON_MAX] = {0};
        if (!ctrl->callbacks.begin_prewarm(ctrl->callbacks.user_data, target,
                                           err, sizeof(err))) {
            if (target == TK_PRESENTATION_REMASTER) {
                record_fallback_reason(ctrl, TK_BACKEND_FAIL_VULKAN_UNAVAILABLE,
                                       err[0] ? err : "failed to start enhanced backend");
                ctrl->saved_mode = (ctrl->active_mode == TK_PRESENTATION_ORIGINAL)
                                       ? TK_PRESENTATION_ORIGINAL
                                       : prev_saved;
                ctrl->pending_target = TK_PRESENTATION_ORIGINAL;
                ctrl->switch_state = TK_PRES_SWITCH_IDLE;
                ctrl->active_mode = TK_PRESENTATION_ORIGINAL;
                set_lighting_status(&ctrl->lighting_status, TK_LIGHT_PATH_ORIGINAL, false,
                                    ctrl->fallback_reason);
                if (ctrl->callbacks.on_fallback_to_original) {
                    ctrl->callbacks.on_fallback_to_original(ctrl->callbacks.user_data,
                                                            ctrl->last_failure_kind,
                                                            ctrl->fallback_reason);
                }
            } else {
                ctrl->saved_mode = prev_saved;
                ctrl->pending_target = ctrl->active_mode;
            }
            return false;
        }
    }

    if (ctrl->callbacks.poll_prewarm) {
        ctrl->switch_state = TK_PRES_SWITCH_PREWARMING;
    } else {
        /* Synchronous no-hook default: prewarm complete, awaiting frame boundary. */
        ctrl->prewarm_progress = 1.0f;
        ctrl->switch_state = TK_PRES_SWITCH_READY_FOR_BOUNDARY;
    }
    return true;
}

bool tk_pres_mode_quick_toggle(TkPresentationController *ctrl) {
    if (!ctrl) {
        return false;
    }
    /* Base toggle on pending target if a switch is already in flight, so
     * pressing quick-toggle twice ALWAYS returns to the starting mode! */
    const TkPresentationMode basis =
        (ctrl->switch_state == TK_PRES_SWITCH_PREWARMING ||
         ctrl->switch_state == TK_PRES_SWITCH_READY_FOR_BOUNDARY)
            ? ctrl->pending_target
            : ctrl->active_mode;
    const TkPresentationMode next = tk_pres_mode_toggled(basis);
    return tk_pres_mode_request_switch(ctrl, next);
}

TkPrewarmPollResult tk_pres_mode_poll_prewarm(TkPresentationController *ctrl) {
    if (!ctrl) {
        return TK_PREWARM_FAILED;
    }
    if (ctrl->switch_state == TK_PRES_SWITCH_READY_FOR_BOUNDARY) {
        return TK_PREWARM_READY;
    }
    if (ctrl->switch_state != TK_PRES_SWITCH_PREWARMING) {
        return TK_PREWARM_READY;
    }

    if (!ctrl->callbacks.poll_prewarm) {
        ctrl->prewarm_progress = 1.0f;
        ctrl->switch_state = TK_PRES_SWITCH_READY_FOR_BOUNDARY;
        return TK_PREWARM_READY;
    }

    float progress = ctrl->prewarm_progress;
    char err[TK_PRES_REASON_MAX] = {0};
    const TkPrewarmPollResult res = ctrl->callbacks.poll_prewarm(
        ctrl->callbacks.user_data, ctrl->pending_target, &progress, err, sizeof(err));
    if (progress < 0.0f) progress = 0.0f;
    if (progress > 1.0f) progress = 1.0f;
    ctrl->prewarm_progress = progress;

    if (res == TK_PREWARM_READY) {
        ctrl->prewarm_progress = 1.0f;
        ctrl->switch_state = TK_PRES_SWITCH_READY_FOR_BOUNDARY;
        return TK_PREWARM_READY;
    }
    if (res == TK_PREWARM_FAILED) {
        if (ctrl->pending_target == TK_PRESENTATION_REMASTER) {
            record_fallback_reason(ctrl, TK_BACKEND_FAIL_SHADER_OR_PIPELINE,
                                   err[0] ? err : "prewarm failed");
            ctrl->saved_mode = TK_PRESENTATION_ORIGINAL;
            ctrl->pending_target = TK_PRESENTATION_ORIGINAL;
            ctrl->switch_state = (ctrl->active_mode == TK_PRESENTATION_ORIGINAL)
                                     ? TK_PRES_SWITCH_IDLE
                                     : TK_PRES_SWITCH_FALLBACK_PENDING;
            set_lighting_status(&ctrl->lighting_status, TK_LIGHT_PATH_ORIGINAL, false,
                                ctrl->fallback_reason);
            if (ctrl->callbacks.on_fallback_to_original) {
                ctrl->callbacks.on_fallback_to_original(ctrl->callbacks.user_data,
                                                        ctrl->last_failure_kind,
                                                        ctrl->fallback_reason);
            }
        } else {
            ctrl->saved_mode = ctrl->active_mode;
            ctrl->switch_state = TK_PRES_SWITCH_IDLE;
            ctrl->pending_target = ctrl->active_mode;
        }
        return TK_PREWARM_FAILED;
    }
    return TK_PREWARM_IN_PROGRESS;
}

bool tk_pres_mode_commit_at_frame_boundary(TkPresentationController *ctrl,
                                           const TkPresFrameBoundary *boundary,
                                           TkPresSwitchOutcome *out_outcome) {
    TkPresSwitchOutcome local_out{};
    local_out.guest_state_untouched = true;

    if (!ctrl || !boundary) {
        if (out_outcome) {
            *out_outcome = local_out;
        }
        return false;
    }

    local_out.previous_mode = ctrl->active_mode;
    local_out.active_mode = ctrl->active_mode;
    local_out.presentation_epoch = ctrl->presentation_epoch;

    /* NEVER switch mid-frame! Wait strictly for a complete frame boundary. */
    if (!boundary->frame_complete) {
        copy_cstr(local_out.reason, sizeof(local_out.reason),
                  "Deferred switch until complete frame boundary.");
        if (out_outcome) {
            *out_outcome = local_out;
        }
        return false;
    }

    if (ctrl->switch_state != TK_PRES_SWITCH_READY_FOR_BOUNDARY &&
        ctrl->switch_state != TK_PRES_SWITCH_FALLBACK_PENDING) {
        if (out_outcome) {
            *out_outcome = local_out;
        }
        return false;
    }

    const bool is_fallback = (ctrl->switch_state == TK_PRES_SWITCH_FALLBACK_PENDING);
    const TkPresentationMode prev = ctrl->active_mode;
    const TkPresentationMode next = is_fallback ? TK_PRESENTATION_ORIGINAL : ctrl->pending_target;

    ctrl->active_mode = next;
    ctrl->pending_target = next;
    ctrl->switch_state = TK_PRES_SWITCH_IDLE;
    ctrl->prewarm_progress = 0.0f;
    ++ctrl->presentation_epoch;
    ++ctrl->switch_commit_count;
    ++ctrl->history_invalidation_count;

    /* Invalidate incompatible temporal / denoiser / motion / GI histories
     * without touching guest RAM, RNG, saves, or unlocks. */
    local_out.switched = true;
    local_out.previous_mode = prev;
    local_out.active_mode = next;
    local_out.presentation_epoch = ctrl->presentation_epoch;
    local_out.invalidated_temporal_history = true;
    local_out.invalidated_denoiser_history = true;
    local_out.invalidated_motion_vectors = true;
    local_out.invalidated_gi_history = true;
    local_out.guest_state_untouched = true;
    local_out.was_error_fallback = is_fallback;
    local_out.replayed_hit_burst_count = 0u;

    if (ctrl->callbacks.invalidate_histories) {
        ctrl->callbacks.invalidate_histories(ctrl->callbacks.user_data, next,
                                             ctrl->presentation_epoch);
    }

    if (next == TK_PRESENTATION_ORIGINAL) {
        /* Immediately restore native PS1 draw list + stock blood & shadow
         * packets and remove all Remaster layers on this exact frame. */
        local_out.restored_stock_draw_list = true;
        local_out.restored_stock_blood_packets = true;
        local_out.restored_stock_shadow_packets = true;
        local_out.removed_remaster_layers = true;

        /* Developer remaster diagnostic passes cannot remain active in Original. */
        ctrl->dev_view = TK_DEV_VIEW_NORMAL;
        ctrl->lighting_probed = false;
        set_lighting_status(&ctrl->lighting_status, TK_LIGHT_PATH_ORIGINAL, false,
                            is_fallback ? ctrl->fallback_reason
                                        : "Original presentation active (native PS1 draw list restored).");

        if (ctrl->callbacks.restore_original_packets) {
            ctrl->callbacks.restore_original_packets(ctrl->callbacks.user_data,
                                                     boundary->frame_serial);
        }
        copy_cstr(local_out.reason, sizeof(local_out.reason),
                  is_fallback ? ctrl->fallback_reason
                              : "Committed atomic switch to Original at frame boundary.");
    } else {
        /* Switching to Remaster: clear fallback flag, preserve verified
         * current-round persistent stains, purge stale rounds, and NEVER replay
         * any transient hit burst twice. */
        ctrl->fallback_active = false;
        ctrl->last_failure_kind = TK_BACKEND_FAIL_NONE;
        ctrl->fallback_reason[0] = '\0';

        if (ctrl->lighting_status.path == TK_LIGHT_PATH_ORIGINAL) {
            ctrl->lighting_probed = false;
            set_lighting_status(&ctrl->lighting_status, TK_LIGHT_PATH_RASTER_SHADOWS, false,
                                "Remaster active (awaiting lighting budget update).");
        }

        TkVerifiedCombatEvent restored_buf[TK_PRES_MAX_ROUND_EVENTS];
        uint32_t stale_pruned = 0u;
        const uint32_t stain_count = collect_current_round_stains(
            ctrl, boundary->match_epoch, boundary->guest_vblank,
            restored_buf, TK_PRES_MAX_ROUND_EVENTS, &stale_pruned);

        local_out.restored_round_stain_count = stain_count;
        local_out.skipped_stale_round_events = stale_pruned;
        local_out.replayed_hit_burst_count = 0u;

        if (!ctrl->guest_blood_enabled) {
            if (ctrl->callbacks.clear_remaster_blood) {
                ctrl->callbacks.clear_remaster_blood(ctrl->callbacks.user_data);
            }
        } else if (stain_count > 0u && ctrl->callbacks.restore_round_stains) {
            ctrl->callbacks.restore_round_stains(ctrl->callbacks.user_data,
                                                 restored_buf, stain_count);
        }

        copy_cstr(local_out.reason, sizeof(local_out.reason),
                  "Committed atomic switch to Remaster at frame boundary.");
    }

    if (out_outcome) {
        *out_outcome = local_out;
    }
    return true;
}

void tk_pres_mode_update_lighting_budget(TkPresentationController *ctrl,
                                         const TkLightingBudgetInput *input) {
    if (!ctrl || !input) {
        return;
    }
    if (ctrl->active_mode == TK_PRESENTATION_REMASTER &&
        (!input->vulkan_available || !input->vulkan_device_healthy)) {
        tk_pres_mode_notify_backend_failure(
            ctrl,
            !input->vulkan_available ? TK_BACKEND_FAIL_VULKAN_UNAVAILABLE
                                     : TK_BACKEND_FAIL_DEVICE_LOST,
            !input->vulkan_available ? "Vulkan ICD unavailable" : "Vulkan device unhealthy");
        return;
    }
    const TkEffectiveLightingPath prev_path =
        ctrl->lighting_probed ? ctrl->lighting_status.path : TK_LIGHT_PATH_ORIGINAL;
    tk_pres_select_effective_lighting_path(ctrl->active_mode,
                                           prev_path,
                                           input,
                                           &ctrl->lighting_status);
    if (ctrl->active_mode == TK_PRESENTATION_REMASTER) {
        ctrl->lighting_probed = true;
    }
}

void tk_pres_mode_notify_backend_failure(TkPresentationController *ctrl,
                                         TkBackendFailureKind kind,
                                         const char *detail_reason) {
    if (!ctrl || kind == TK_BACKEND_FAIL_NONE) {
        return;
    }

    /* Missing RT support stays in Remaster on raster shadows (per remaster.md M2). */
    if (kind == TK_BACKEND_FAIL_RT_UNSUPPORTED) {
        if (ctrl->active_mode == TK_PRESENTATION_REMASTER) {
            char msg[TK_PRES_REASON_MAX];
            if (detail_reason && detail_reason[0] != '\0') {
                std::snprintf(msg, sizeof(msg),
                              "Raster shadows active (hardware RT unsupported: %s).",
                              detail_reason);
            } else {
                copy_cstr(msg, sizeof(msg),
                          "Raster shadows active (hardware RT unsupported on this adapter).");
            }
            set_lighting_status(&ctrl->lighting_status, TK_LIGHT_PATH_RASTER_SHADOWS, false, msg);
        }
        return;
    }

    /* Fatal enhanced-backend failure: cancel any Remaster prewarm and recover to Original. */
    if (ctrl->switch_state == TK_PRES_SWITCH_PREWARMING ||
        ctrl->switch_state == TK_PRES_SWITCH_READY_FOR_BOUNDARY) {
        if (ctrl->callbacks.cancel_prewarm) {
            ctrl->callbacks.cancel_prewarm(ctrl->callbacks.user_data, ctrl->pending_target);
        }
    }

    record_fallback_reason(ctrl, kind, detail_reason);
    ctrl->pending_target = TK_PRESENTATION_ORIGINAL;
    ctrl->prewarm_progress = 0.0f;

    if (ctrl->active_mode == TK_PRESENTATION_REMASTER) {
        ctrl->switch_state = TK_PRES_SWITCH_FALLBACK_PENDING;
    } else {
        ctrl->switch_state = TK_PRES_SWITCH_IDLE;
        set_lighting_status(&ctrl->lighting_status, TK_LIGHT_PATH_ORIGINAL, false,
                            ctrl->fallback_reason);
    }

    if (ctrl->callbacks.on_fallback_to_original) {
        ctrl->callbacks.on_fallback_to_original(ctrl->callbacks.user_data,
                                                kind,
                                                ctrl->fallback_reason);
    }
}

void tk_pres_mode_begin_round(TkPresentationController *ctrl,
                              uint32_t new_match_epoch) {
    if (!ctrl) {
        return;
    }
    if (ctrl->round_event_count > 0u) {
        ctrl->purged_stale_round_events += ctrl->round_event_count;
    }
    ctrl->round_event_count = 0u;
    ctrl->current_match_epoch = new_match_epoch;
    if (ctrl->callbacks.clear_remaster_blood) {
        ctrl->callbacks.clear_remaster_blood(ctrl->callbacks.user_data);
    }
}

bool tk_pres_mode_record_round_event(TkPresentationController *ctrl,
                                     const TkVerifiedCombatEvent *ev) {
    if (!ctrl || !ev) {
        return false;
    }
    /* Reject events belonging to an older/mismatched round. */
    if (ev->match_epoch != ctrl->current_match_epoch) {
        ++ctrl->purged_stale_round_events;
        return false;
    }

    /* Deduplicate by event_id or (match_epoch, guest_tick, sequence). */
    for (uint32_t i = 0u; i < ctrl->round_event_count; ++i) {
        const TkVerifiedCombatEvent &existing = ctrl->round_events[i];
        const bool same_key = (existing.match_epoch == ev->match_epoch &&
                               existing.guest_tick == ev->guest_tick &&
                               existing.sequence == ev->sequence);
        const bool same_id = (ev->event_id != 0u && existing.event_id == ev->event_id);
        if (same_key || same_id) {
            ++ctrl->dropped_duplicate_events;
            return false;
        }
    }

    if (ctrl->round_event_count >= TK_PRES_MAX_ROUND_EVENTS) {
        /* Evict oldest event when pool reaches capacity (bounded static memory). */
        std::memmove(&ctrl->round_events[0], &ctrl->round_events[1],
                     (TK_PRES_MAX_ROUND_EVENTS - 1u) * sizeof(TkVerifiedCombatEvent));
        ctrl->round_event_count = TK_PRES_MAX_ROUND_EVENTS - 1u;
    }

    TkVerifiedCombatEvent stored = *ev;
    /* The event has just occurred at its authoritative guest tick — mark its
     * transient hit burst consumed so a later mode switch never replays it. */
    stored.transient_burst_consumed = true;
    if (!ctrl->guest_blood_enabled) {
        stored.creates_persistent_stain = false;
    }
    stored.stain_active_in_remaster =
        (ctrl->active_mode == TK_PRESENTATION_REMASTER &&
         ctrl->guest_blood_enabled &&
         stored.creates_persistent_stain);

    ctrl->round_events[ctrl->round_event_count++] = stored;
    return true;
}

void tk_pres_mode_set_guest_blood_enabled(TkPresentationController *ctrl,
                                          bool enabled) {
    if (!ctrl) {
        return;
    }
    ctrl->guest_blood_enabled = enabled;
    if (!enabled) {
        for (uint32_t i = 0u; i < ctrl->round_event_count; ++i) {
            ctrl->round_events[i].creates_persistent_stain = false;
            ctrl->round_events[i].stain_active_in_remaster = false;
        }
        if (ctrl->callbacks.clear_remaster_blood) {
            ctrl->callbacks.clear_remaster_blood(ctrl->callbacks.user_data);
        }
    }
}

bool tk_pres_controller_set_dev_inspector_flag(TkPresentationController *ctrl,
                                               bool enabled) {
    if (!ctrl) {
        return false;
    }
#if TK_DEV_INSPECTOR
    ctrl->dev_inspector_enabled = enabled;
    if (!enabled) {
        ctrl->dev_view = TK_DEV_VIEW_NORMAL;
    }
    return true;
#else
    (void)enabled;
    ctrl->dev_inspector_enabled = false;
    ctrl->dev_view = TK_DEV_VIEW_NORMAL;
    return false;
#endif
}

bool tk_pres_controller_set_dev_view(TkPresentationController *ctrl,
                                     TkDevDiagnosticView view) {
    if (!ctrl) {
        return false;
    }
    if (view == TK_DEV_VIEW_NORMAL) {
        ctrl->dev_view = TK_DEV_VIEW_NORMAL;
        return true;
    }
#if TK_DEV_INSPECTOR
    if (!ctrl->dev_inspector_enabled) {
        return false;
    }
    if (static_cast<int>(view) < static_cast<int>(TK_DEV_VIEW_NORMAL) ||
        static_cast<int>(view) > static_cast<int>(TK_DEV_VIEW_WIPE_SPLIT)) {
        return false;
    }
    /* Diagnostic views inspect Remaster passes and cannot run on Original. */
    if (ctrl->active_mode != TK_PRESENTATION_REMASTER &&
        view != TK_DEV_VIEW_WIPE_SPLIT) {
        return false;
    }
    ctrl->dev_view = view;
    return true;
#else
    (void)view;
    ctrl->dev_view = TK_DEV_VIEW_NORMAL;
    return false;
#endif
}

TkDevDiagnosticView tk_pres_controller_effective_dev_view(
    const TkPresentationController *ctrl) {
#if TK_DEV_INSPECTOR
    if (!ctrl || !ctrl->dev_inspector_enabled) {
        return TK_DEV_VIEW_NORMAL;
    }
    return ctrl->dev_view;
#else
    (void)ctrl;
    return TK_DEV_VIEW_NORMAL;
#endif
}

size_t tk_pres_controller_serialize_toml(const TkPresentationController *ctrl,
                                         char *buf,
                                         size_t buf_size) {
    if (!ctrl) {
        return 0u;
    }
    /* Mathematically guaranteed: ONLY saved_mode ("original" or "remaster")
     * is ever written. Dev view and effective lighting path are NEVER written. */
    return tk_pres_mode_serialize_toml(ctrl->saved_mode, buf, buf_size);
}

TkPresentationMode tk_pres_controller_active_mode(const TkPresentationController *ctrl) {
    return ctrl ? ctrl->active_mode : TK_PRESENTATION_ORIGINAL;
}

TkPresentationMode tk_pres_controller_saved_mode(const TkPresentationController *ctrl) {
    return ctrl ? ctrl->saved_mode : TK_PRESENTATION_ORIGINAL;
}

const TkEffectiveLightingStatus *tk_pres_controller_lighting_status(
    const TkPresentationController *ctrl) {
    return ctrl ? &ctrl->lighting_status : nullptr;
}
