#ifndef TK_TITLE_GLUE_H
#define TK_TITLE_GLUE_H

#include "../input/tk_input_router.h"
#include "../ui/tk_menu_provider.h"
#include "../ui/tk_settings.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Thrill Kill (1998-10-13 USA Full Uncensored — tk-us-19981013-uncensored)
 * Unified Runtime Glue & Wiring Hub
 *
 * Single authoritative runtime coordinator registered via
 * PSX_MOD_CONSTRUCTOR(tk_title_glue_init) that connects:
 *   - SDL_GameControllerDB loading via SDL_AddGamepadMappingsFromFile() BEFORE
 *     gamepad enumeration (preserving built-in & user env overrides)
 *   - External cursor policy registration with psxrecomp's window_fullscreen
 *     seam (psx_window_fullscreen_set_external_cursor_policy(1)) so
 *     tk_window_cursor remains the sole OS cursor authority in full runtime mode
 *   - TkSettings loading from TK_SETTINGS_PATH / profile dir (respecting
 *     TK_SAFE_START, TK_MONITOR_INDEX, TK_WINDOW_MODE, TK_DATA_DIR, TK_PROFILE)
 *   - Live settings fan-out to:
 *       * tk_audio_plugin (master/SPU/CD-DA/movie gains, mute, limiter, focus)
 *       * tk_widescreen_plugin (4:3 vs 16:9, HUD inset, faithful mode)
 *       * tk_presentation_provider (motion mode, fixed cap, true uncapped, VSync)
 *       * tk_prompt_vram_plugin (prompt style, high-contrast, live seat remaps)
 *       * tk_input_router (4 seats, bindings, deadzone/hysteresis, rumble, chord)
 *       * tk_window_cursor (mouse UI nav, monitor, borderless / windowed)
 *   - tk_menu_provider's TkMenuRuntimeHooks wired directly to all subsystems
 *     (including CD/memcard safe-boundary probes, 4-seat Identify/Join/Swap/
 *      Remove/Reconnect/Live Test, Slot 1/2 memcard status/Restore/Format,
 *      and real-time FPS/p95 presentation telemetry).
 * ============================================================================ */

#define TK_TITLE_GLUE_REVISION_KEY "tk-us-19981013-uncensored"
#define TK_PLUGIN_ID_TITLE_GLUE    "thrillkill.title-glue"
#define TK_CMD_TITLE_GLUE_STATUS   "tk_glue"
#define TK_GLUE_PATH_MAX           512u

typedef struct TkTitleGlueStatus {
    bool     initialized;
    bool     safe_start_active;
    bool     faithful_mode;
    bool     gamepad_db_loaded;
    int32_t  gamepad_db_mappings_added;
    char     gamepad_db_path[TK_GLUE_PATH_MAX];
    char     settings_path[TK_GLUE_PATH_MAX];
    char     profile_name[TK_SETTINGS_PROFILE_MAX];
    char     data_dir[TK_GLUE_PATH_MAX];
    bool     settings_loaded_from_disk;
    bool     memcards_bound;
    uint64_t settings_apply_count;
    uint64_t vblank_sync_count;
    bool     verify_reimport_requested;
    bool     rebuild_cache_requested;
} TkTitleGlueStatus;

/* Idempotent bootstrap entry point (called automatically by PSX_MOD_CONSTRUCTOR). */
bool tk_title_glue_bootstrap(void);

/* Clean shutdown & test reset helpers. */
void tk_title_glue_reset_for_test(void);

/* Load gamecontrollerdb.txt via SDL_AddGamepadMappingsFromFile() before gamepad
 * enumeration while preserving SDL built-in and user env overrides.
 * Returns number of mappings added (>= 0), or -1 if unavailable/not found. */
int tk_title_glue_load_gamepad_db(const char *opt_explicit_path);

/* Load settings from explicit path, TK_SETTINGS_PATH, or profile dir; apply
 * safe-start if requested (or TK_SAFE_START=1); and fan out to all subsystems. */
bool tk_title_glue_reload_settings(const char *opt_settings_path, bool safe_start);

/* Push a TkSettings snapshot live to all runtime subsystems. */
void tk_title_glue_apply_settings(const TkSettings *settings);

/* Atomic Faithful Mode toggle across tk_mod_registry, tk_widescreen_plugin,
 * and tk_presentation_provider. */
void tk_title_glue_set_faithful_mode(bool faithful);
bool tk_title_glue_is_faithful_mode(void);

/* VBlank sync hook (advances identify rumble timers & syncs active scene to prompts). */
void tk_title_glue_on_vblank(void);

/* Populate a TkMenuRuntimeHooks struct wired to the unified glue hub. */
void tk_title_glue_fill_menu_hooks(TkMenuRuntimeHooks *out_hooks);

/* The player's own HUD size (PC SETTINGS > HUD Size): .8 to 1.4, 1 = as designed. The Remastered
 * HUD multiplies its layout by it. Any thread, no lock. */
float tk_hud_user_scale(void);

/* Active title revision key ("tk-us-19981013-uncensored"). */
const char *tk_title_glue_revision_key(void);

/* Accessors for diagnostics, runtime integration & automated tests. */
TkInputRouter    *tk_title_glue_input_router(void);
const TkSettings *tk_title_glue_settings(void);
void              tk_title_glue_get_status(TkTitleGlueStatus *out_status);
bool              tk_title_glue_format_status_json(char *buf,
                                                   size_t buf_cap,
                                                   size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* TK_TITLE_GLUE_H */
