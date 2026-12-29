/* src/remaster/tk_presentation_mode.h
 *
 * Thrill Kill Remaster (M5) — Strict Two-Presentation Controller,
 * Read-Only Effective Lighting Status, Developer-Only Diagnostic Isolation,
 * and Prewarm + Complete-Frame Atomic Switch State Machine.
 *
 * Design invariants (per remaster.md "What players should get" & M10):
 *   1. Players get EXACTLY TWO presentation choices:
 *        - TK_PRESENTATION_ORIGINAL ("original", "Original")
 *        - TK_PRESENTATION_REMASTER ("remaster", "Remaster")
 *      No 3rd player preset ("clean", "hybrid", "rt", "pt", etc.) may ever be
 *      parsed as valid, saved to config, exposed in menus, or registered as a
 *      hotkey stop.
 *   2. Remaster automatically selects the best supported lighting path within
 *      hardware capability and sustained frame budget, exposed ONLY as
 *      read-only status (TkEffectiveLightingPath). Stepping down lighting tier
 *      for budget never mutates the saved "presentation" setting.
 *   3. Developer diagnostic views (GEOMETRY_ONLY, LIGHTING_ONLY, DIRECT_ONLY,
 *      ONE_BOUNCE, PROGRESSIVE_REF, RAW_NO_DENOISE, WIPE_SPLIT) are gated by
 *      both compile-time #if TK_DEV_INSPECTOR and a runtime dev flag, and are
 *      mathematically impossible to save into `presentation` or register as
 *      quick-switch hotkey stops.
 *   4. Switching presentations prewarms destination resources without stalling
 *      the active presentation, commits atomically ONLY on a complete frame
 *      boundary, invalidates incompatible temporal/denoiser histories, NEVER
 *      modifies guest RAM/RNG/saves/unlocks/disc state, immediately restores
 *      native draw/blood/shadow packets when switching to Original, and
 *      preserves the current round's verified persistent event state when
 *      switching back to Remaster without replaying past hit bursts or showing
 *      stale marks from previous rounds.
 *   5. Quick-switch toggle strictly alternates Original <-> Remaster (toggling
 *      twice always returns to the original presentation).
 *   6. Enhanced-backend startup failure, device loss, OOM, or validation fault
 *      automatically falls back to Original with a human-readable reason.
 */

#ifndef TK_REMASTER_PRESENTATION_MODE_H
#define TK_REMASTER_PRESENTATION_MODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Compile-time gate for developer-only diagnostic views (0 in release builds). */
#ifndef TK_DEV_INSPECTOR
#define TK_DEV_INSPECTOR 0
#endif

#define TK_PRESENTATION_CHOICE_COUNT         2u
#define TK_PRESENTATION_CONFIG_KEY           "presentation"
#define TK_PRES_MAX_ROUND_EVENTS             512u
#define TK_PRES_REASON_MAX                   192u
#define TK_PRES_DEFAULT_DOWNGRADE_FRAMES     30u
#define TK_PRES_DEFAULT_UPGRADE_FRAMES       90u

/* =========================================================================
 * 1. Strictly Two-Choice Player Presentation Contract
 * ========================================================================= */

typedef enum TkPresentationMode {
    TK_PRESENTATION_ORIGINAL = 0,
    TK_PRESENTATION_REMASTER = 1
} TkPresentationMode;

typedef struct TkPresentationChoiceInfo {
    TkPresentationMode mode;
    const char        *token;   /* Canonical TOML / CLI / runtime token */
    const char        *label;   /* Human-readable F1 / L3+R3 menu label */
    const char        *summary; /* Short description */
} TkPresentationChoiceInfo;

typedef enum TkPresParseStatus {
    TK_PRES_PARSE_OK                    = 0,
    TK_PRES_PARSE_MIGRATED_LEGACY       = 1,
    TK_PRES_PARSE_REJECTED_THIRD_PRESET = 2,
    TK_PRES_PARSE_REJECTED_DEV_VIEW     = 3,
    TK_PRES_PARSE_INVALID               = 4
} TkPresParseStatus;

/* Returns the immutable 2-element player choice table (Original, Remaster). */
const TkPresentationChoiceInfo *tk_pres_mode_choices(size_t *out_count);

bool               tk_pres_mode_is_valid(TkPresentationMode mode);
const char        *tk_pres_mode_to_token(TkPresentationMode mode);
const char        *tk_pres_mode_to_label(TkPresentationMode mode);
TkPresentationMode tk_pres_mode_toggled(TkPresentationMode mode);

/* Strict two-choice parser: accepts ONLY "original" and "remaster" (trimmed,
 * ASCII case-insensitive). Cleanly rejects 3rd presets ("clean", "hybrid",
 * "rt", "pt", etc.), developer diagnostic names, legacy names, and garbage.
 * On failure, returns false and leaves *out_mode unmodified. */
bool tk_pres_mode_parse(const char *token,
                        TkPresentationMode *out_mode,
                        TkPresParseStatus *out_status);

/* Legacy-migration parser: accepts "original"/"remaster" and migrates
 * documented pre-remaster tokens ("4:3_orig", "stock", "classic", "ps1",
 * "native", "legacy" -> ORIGINAL; "16:9_orig", "16:9_uncapped", "enhanced",
 * "hd" -> REMASTER). Still STRICTLY REJECTS 3rd player presets ("clean",
 * "hybrid", "rt", "pt", etc.) and ALL developer diagnostic views. */
bool tk_pres_mode_parse_legacy(const char *token,
                               TkPresentationMode *out_mode,
                               TkPresParseStatus *out_status,
                               char *note,
                               size_t note_size);

/* Serializes strictly `presentation = "original"\n` or `presentation = "remaster"\n`.
 * Rejects any invalid mode enum value (returns 0). Pass buf == NULL or
 * buf_size == 0 to query required length (excluding NUL). */
size_t tk_pres_mode_serialize_toml(TkPresentationMode mode,
                                   char *buf,
                                   size_t buf_size);

/* Parses `presentation = "..."` (or legacy `visual_profile = "..."` when
 * allow_legacy_migration is true and `presentation` is absent) from a TOML
 * snippet. Rejects 3rd presets and developer views cleanly. */
bool tk_pres_mode_deserialize_toml(const char *toml_text,
                                   size_t length,
                                   bool allow_legacy_migration,
                                   TkPresentationMode *out_mode,
                                   TkPresParseStatus *out_status,
                                   char *reason,
                                   size_t reason_size);

/* Hotkey stop guard: returns true ONLY for "original" and "remaster". */
bool tk_pres_hotkey_can_register_stop(const char *token);
TkPresentationMode tk_pres_hotkey_next_stop(TkPresentationMode current);

/* =========================================================================
 * 2. Read-Only Effective Lighting Path (Auto-Selected Within Hardware/Budget)
 * ========================================================================= */

typedef enum TkEffectiveLightingPath {
    TK_LIGHT_PATH_ORIGINAL         = 0,
    TK_LIGHT_PATH_RASTER_SHADOWS   = 1,
    TK_LIGHT_PATH_HYBRID_RT        = 2,
    TK_LIGHT_PATH_FULL_PATH_TRACED = 3
} TkEffectiveLightingPath;

typedef struct TkLightingBudgetInput {
    bool     vulkan_available;
    bool     vulkan_device_healthy;
    bool     rt_ray_query_supported;       /* VK_KHR_ray_query + AS + BDA */
    bool     rt_full_pt_supported;         /* Full multi-bounce PT + denoiser ready */
    bool     rt_disabled_by_policy;        /* e.g. non-RT verification adapter */
    bool     render_scale_locked_100;      /* Respect locked 100% native scale */
    double   target_frame_budget_ms;       /* e.g. 8.33 ms (120Hz) or 16.67 ms (60Hz) */
    double   measured_gpu_p95_ms;          /* 0.0 if not yet measured */
    double   estimated_hybrid_rt_ms;       /* Optional static budget estimate (0 = ignore) */
    double   estimated_full_pt_ms;         /* Optional static budget estimate (0 = ignore) */
    uint32_t sustained_over_budget_frames; /* Consecutive over-budget frames */
    uint32_t sustained_headroom_frames;    /* Consecutive well-under-budget frames */
    uint32_t downgrade_frame_threshold;    /* 0 -> TK_PRES_DEFAULT_DOWNGRADE_FRAMES */
    uint32_t upgrade_frame_threshold;      /* 0 -> TK_PRES_DEFAULT_UPGRADE_FRAMES */
} TkLightingBudgetInput;

typedef struct TkEffectiveLightingStatus {
    TkEffectiveLightingPath path;
    const char             *token;
    const char             *label;
    bool                    is_read_only;                 /* Always true */
    bool                    rt_hardware_used;
    bool                    stepped_down_for_budget;
    bool                    suppress_blob_static_shadows; /* True when Full Path Traced casts all shadows */
    char                    reason[TK_PRES_REASON_MAX];
} TkEffectiveLightingStatus;

const char *tk_light_path_to_token(TkEffectiveLightingPath path);
const char *tk_light_path_to_label(TkEffectiveLightingPath path);

/* Computes read-only effective lighting path given active presentation,
 * previous lighting path (for hysteresis), and hardware/frame budget inputs. */
void tk_pres_select_effective_lighting_path(TkPresentationMode active_mode,
                                            TkEffectiveLightingPath previous_path,
                                            const TkLightingBudgetInput *input,
                                            TkEffectiveLightingStatus *out_status);

/* =========================================================================
 * 3. Developer-Only Diagnostic Views (Compile + Runtime Gated, Never Saved)
 * ========================================================================= */

typedef enum TkDevDiagnosticView {
    TK_DEV_VIEW_NORMAL          = 0,
    TK_DEV_VIEW_GEOMETRY_ONLY   = 1,
    TK_DEV_VIEW_LIGHTING_ONLY   = 2,
    TK_DEV_VIEW_DIRECT_ONLY     = 3,
    TK_DEV_VIEW_ONE_BOUNCE      = 4,
    TK_DEV_VIEW_PROGRESSIVE_REF = 5,
    TK_DEV_VIEW_RAW_NO_DENOISE  = 6,
    TK_DEV_VIEW_WIPE_SPLIT      = 7
} TkDevDiagnosticView;

const char *tk_dev_view_to_token(TkDevDiagnosticView view);
bool        tk_dev_view_is_compiled_in(void);

/* =========================================================================
 * 4. Verified Round Event Ledger & Atomic Switch State Machine
 * ========================================================================= */

typedef enum TkPresSwitchState {
    TK_PRES_SWITCH_IDLE                = 0,
    TK_PRES_SWITCH_PREWARMING          = 1,
    TK_PRES_SWITCH_READY_FOR_BOUNDARY  = 2,
    TK_PRES_SWITCH_FALLBACK_PENDING    = 3
} TkPresSwitchState;

typedef enum TkPrewarmPollResult {
    TK_PREWARM_IN_PROGRESS = 0,
    TK_PREWARM_READY       = 1,
    TK_PREWARM_FAILED      = 2
} TkPrewarmPollResult;

typedef enum TkBackendFailureKind {
    TK_BACKEND_FAIL_NONE               = 0,
    TK_BACKEND_FAIL_VULKAN_UNAVAILABLE = 1,
    TK_BACKEND_FAIL_DEVICE_CREATION    = 2,
    TK_BACKEND_FAIL_DEVICE_LOST        = 3,
    TK_BACKEND_FAIL_SWAPCHAIN_ERROR    = 4,
    TK_BACKEND_FAIL_SHADER_OR_PIPELINE = 5,
    TK_BACKEND_FAIL_VALIDATION_ERROR   = 6,
    TK_BACKEND_FAIL_OUT_OF_MEMORY      = 7,
    TK_BACKEND_FAIL_RT_UNSUPPORTED     = 8 /* Keeps Remaster on raster fallback */
} TkBackendFailureKind;

/* Committed combat/gore event verified against authoritative guest simulation. */
typedef struct TkVerifiedCombatEvent {
    uint32_t match_epoch;
    uint64_t guest_tick;
    uint32_t sequence;
    uint64_t event_id;
    uint32_t attacker_lifetime;
    uint32_t victim_lifetime;
    uint32_t move_id;
    uint32_t surface_id;
    float    pos[3];
    float    normal[3];
    float    severity;
    bool     creates_persistent_stain;
    bool     transient_burst_consumed;
    bool     stain_active_in_remaster;
} TkVerifiedCombatEvent;

/* Boundary descriptor supplied by the frame loop before present. */
typedef struct TkPresFrameBoundary {
    uint64_t frame_serial;
    uint64_t guest_vblank;
    uint32_t match_epoch;
    uint32_t scene_epoch;
    bool     frame_complete;       /* MUST be true for switch commit */
    bool     guest_state_sealed;   /* Snapshot sealed; guest RAM untouched */
} TkPresFrameBoundary;

/* Side-effect report produced atomically when a boundary commit occurs. */
typedef struct TkPresSwitchOutcome {
    bool               switched;
    TkPresentationMode previous_mode;
    TkPresentationMode active_mode;
    uint64_t           presentation_epoch;
    bool               invalidated_temporal_history;
    bool               invalidated_denoiser_history;
    bool               invalidated_motion_vectors;
    bool               invalidated_gi_history;
    bool               restored_stock_draw_list;
    bool               restored_stock_blood_packets;
    bool               restored_stock_shadow_packets;
    bool               removed_remaster_layers;
    bool               guest_state_untouched; /* Invariant: always true */
    bool               was_error_fallback;
    uint32_t           restored_round_stain_count;
    uint32_t           skipped_stale_round_events;
    uint32_t           replayed_hit_burst_count; /* Invariant: always 0 */
    char               reason[TK_PRES_REASON_MAX];
} TkPresSwitchOutcome;

/* Optional backend integration hooks (NULL defaults to synchronous-ready no-ops). */
typedef struct TkPresBackendCallbacks {
    void *user_data;

    /* Start asynchronous prewarming of destination backend resources.
     * Return false to signal immediate startup failure and fill err_buf. */
    bool (*begin_prewarm)(void *user_data,
                          TkPresentationMode target,
                          char *err_buf,
                          size_t err_cap);

    /* Poll prewarm completion without blocking the active presentation. */
    TkPrewarmPollResult (*poll_prewarm)(void *user_data,
                                        TkPresentationMode target,
                                        float *out_progress_0_to_1,
                                        char *err_buf,
                                        size_t err_cap);

    /* Cancel an in-flight prewarm when toggled back before commit. */
    void (*cancel_prewarm)(void *user_data, TkPresentationMode target);

    /* Invalidate temporal/denoiser/GI/motion histories on presentation switch. */
    void (*invalidate_histories)(void *user_data,
                                 TkPresentationMode new_mode,
                                 uint64_t presentation_epoch);

    /* Immediately restore PS1 native draw list, stock blood & shadow packets,
     * and strip all Remaster layers when switching to Original. */
    void (*restore_original_packets)(void *user_data, uint64_t frame_serial);

    /* Restore persistent surface/character stains for verified current-round
     * events on switch back to Remaster (NEVER replays transient hit bursts). */
    void (*restore_round_stains)(void *user_data,
                                 const TkVerifiedCombatEvent *events,
                                 uint32_t count);

    /* Clear Remaster blood/wound layers (e.g. round reset or guest BLOOD=OFF). */
    void (*clear_remaster_blood)(void *user_data);

    /* Notification when automatic fallback to Original triggers. */
    void (*on_fallback_to_original)(void *user_data,
                                    TkBackendFailureKind kind,
                                    const char *reason);
} TkPresBackendCallbacks;

typedef struct TkPresentationController {
    /* Player-facing two-choice state (saved_mode is what persists to config). */
    TkPresentationMode        saved_mode;
    TkPresentationMode        active_mode;
    TkPresentationMode        pending_target;
    TkPresSwitchState         switch_state;
    float                     prewarm_progress;
    uint64_t                  presentation_epoch;
    uint64_t                  switch_commit_count;
    uint64_t                  history_invalidation_count;

    /* Read-only effective lighting path inside Remaster. */
    TkEffectiveLightingStatus lighting_status;
    bool                      lighting_probed;

    /* Automatic fallback diagnostics. */
    bool                      fallback_active;
    TkBackendFailureKind      last_failure_kind;
    uint64_t                  fallback_count;
    char                      fallback_reason[TK_PRES_REASON_MAX];

    /* Developer diagnostic view (strictly gated; NEVER serialized or toggled). */
    bool                      dev_inspector_enabled;
    TkDevDiagnosticView       dev_view;

    /* Guest blood option & current-round verified event ledger. */
    bool                      guest_blood_enabled;
    uint32_t                  current_match_epoch;
    TkVerifiedCombatEvent     round_events[TK_PRES_MAX_ROUND_EVENTS];
    uint32_t                  round_event_count;
    uint64_t                  dropped_duplicate_events;
    uint64_t                  purged_stale_round_events;

    /* Backend callbacks. */
    TkPresBackendCallbacks    callbacks;
} TkPresentationController;

/* Lifecycle */
void tk_pres_controller_init(TkPresentationController *ctrl,
                             TkPresentationMode initial_mode,
                             const TkPresBackendCallbacks *callbacks);

/* Requests a non-stuttering prewarm + frame-boundary switch to `target`.
 * Rejects any invalid mode value. */
bool tk_pres_mode_request_switch(TkPresentationController *ctrl,
                                 TkPresentationMode target);

/* Quick-switch hotkey action: strictly alternates Original <-> Remaster.
 * Calling twice always returns to the original presentation. */
bool tk_pres_mode_quick_toggle(TkPresentationController *ctrl);

/* Advances async prewarm without stalling active rendering. */
TkPrewarmPollResult tk_pres_mode_poll_prewarm(TkPresentationController *ctrl);

/* Commits a ready switch (or pending fallback) atomically ONLY when
 * boundary->frame_complete == true. Returns true iff a switch committed. */
bool tk_pres_mode_commit_at_frame_boundary(TkPresentationController *ctrl,
                                           const TkPresFrameBoundary *boundary,
                                           TkPresSwitchOutcome *out_outcome);

/* Updates read-only effective lighting path from current hardware & budget.
 * Never alters `saved_mode`. If Remaster cannot run on Vulkan at all, triggers
 * graceful fallback to Original with an explicit reason. */
void tk_pres_mode_update_lighting_budget(TkPresentationController *ctrl,
                                         const TkLightingBudgetInput *input);

/* Reports a runtime enhanced-backend failure (startup failure, device loss,
 * OOM, validation fault, or unsupported RT). Fatal failures fall back to
 * Original with a human-readable reason; RT_UNSUPPORTED stays on Remaster
 * raster shadows. */
void tk_pres_mode_notify_backend_failure(TkPresentationController *ctrl,
                                         TkBackendFailureKind kind,
                                         const char *detail_reason);

/* Round / match event history management. */
void tk_pres_mode_begin_round(TkPresentationController *ctrl,
                              uint32_t new_match_epoch);

/* Records a verified combat hit event for the active round. Deduplicates by
 * (match_epoch, guest_tick, sequence) and event_id. Marks transient burst as
 * consumed on the active tick so switching presentations never replays a hit
 * twice. Rejects events from a different match_epoch. */
bool tk_pres_mode_record_round_event(TkPresentationController *ctrl,
                                     const TkVerifiedCombatEvent *ev);

/* Mirrors guest OPTIONS BLOOD ON/OFF gate (remaster.md M9). */
void tk_pres_mode_set_guest_blood_enabled(TkPresentationController *ctrl,
                                          bool enabled);

/* Developer diagnostic controls (strictly compile+runtime gated).
 * Returns false whenever TK_DEV_INSPECTOR == 0 or dev_inspector_enabled == false. */
bool tk_pres_controller_set_dev_inspector_flag(TkPresentationController *ctrl,
                                               bool enabled);
bool tk_pres_controller_set_dev_view(TkPresentationController *ctrl,
                                     TkDevDiagnosticView view);
TkDevDiagnosticView tk_pres_controller_effective_dev_view(
    const TkPresentationController *ctrl);

/* Config serialization from controller: GUARANTEED to emit ONLY
 * `presentation = "original"` or `presentation = "remaster"`, never any dev
 * view or internal lighting path. */
size_t tk_pres_controller_serialize_toml(const TkPresentationController *ctrl,
                                         char *buf,
                                         size_t buf_size);

/* Read-only queries. */
TkPresentationMode tk_pres_controller_active_mode(const TkPresentationController *ctrl);
TkPresentationMode tk_pres_controller_saved_mode(const TkPresentationController *ctrl);
const TkEffectiveLightingStatus *tk_pres_controller_lighting_status(
    const TkPresentationController *ctrl);

#ifdef __cplusplus
}
#endif

#endif /* TK_REMASTER_PRESENTATION_MODE_H */
