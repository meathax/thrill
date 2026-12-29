#ifndef TK_UI_MENU_PROVIDER_H
#define TK_UI_MENU_PROVIDER_H

#include "tk_settings.h"
#include "tk_theme.h"
#include "tk_window_cursor.h"
#include "../input/tk_hotkey_chord.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Forward declaration from psxrecomp/runtime/include/psx_menu_host.h. */
struct PsxMenuProvider;
struct PsxMenuHost;

/* ============================================================================
 * Thrill Kill PC — Custom PsxMenuProvider (ABI v2) & PC SETTINGS Overlay
 *
 * Implements Section 07 of THRILL_KILL_PC_PLAN.md:
 *  - Registers via psx_menu_set_provider() BEFORE recomp_overlay_setup()
 *    so g_menu_host.default_selection == 0 and single-disc OpenGL attaches
 *    cleanly while preserving software fallback when GL fails.
 *  - Keeps the rows, the input and the settings of PC SETTINGS on 5 pages and hands
 *    them as plain data (tk_menu_view.h) to whatever draws them; until a drawing of
 *    its own is registered there, the ImGui one in this file does:
 *      1. Video    (Original / Remaster, effects quality; picture, detail, lighting,
 *                   screen and motion in groups)
 *      2. Audio    (volumes, output device, menu sounds)
 *      3. Controls (players, feel, the sixteen buttons with pad button and key;
 *                   pad test on Y / Triangle)
 *      4. System   (3 PC saves, menu and reading, game, resets, restart, quit)
 *  - A change applies at once and is written half a second after the last one, and
 *    whenever the menu closes, the window loses the focus or the program ends.
 *  - Unifies P3 SDL event sink with tk_hotkey_chord (F1 non-repeat + same-pad
 *    L3+R3 edge detector) BEFORE guest mapping, consuming down+up events,
 *    queueing pause safely across active CD loads & memory card writes,
 *    zeroing rumble on pause/focus-loss, and draining close releases so zero
 *    guest actions leak on resume.
 * ============================================================================ */

#define TK_MENU_PROVIDER_NAME "thrill-kill-pc-settings"

/* Seat status view supplied by optional runtime Controls hook (or built-in SDL3). */
typedef struct TkMenuSeatStatus {
    bool     occupied;
    bool     reserved_disconnected;
    bool     keyboard_active;
    uint32_t device_id;
    char     device_name[64];
    char     device_guid[TK_SETTINGS_GUID_MAX];
    bool     has_stick_clicks;
    uint32_t raw_buttons_held;
    float    left_x;
    float    left_y;
    float    left_radius;
    uint8_t  stick_dpad_mask;   /* bit0=U, bit1=R, bit2=D, bit3=L */
    float    lt_value;          /* 0..1 */
    float    rt_value;          /* 0..1 */
    bool     lt_digital;
    bool     rt_digital;
    uint16_t mapped_ps1_word;   /* 16-bit active-low PS1 pad word */
} TkMenuSeatStatus;

/* Memory card slot summary for the System page. */
typedef struct TkMenuCardStatus {
    bool     present;
    bool     valid;
    bool     read_only;
    bool     corrupt;
    uint32_t used_blocks;
    uint32_t total_blocks;
    int32_t  available_backups;
    char     label[96];
} TkMenuCardStatus;

/* Live frame-time & motion telemetry for the FPS/Frame-Time HUD & Motion page. */
typedef struct TkMenuPerfStats {
    bool   valid;
    double fps;
    double frame_time_ms;
    double p95_frame_time_ms;
    double monitor_refresh_hz;
    bool   vsync_effective;
} TkMenuPerfStats;

/* Read-only effective lighting path reported by Remaster renderer (NEVER a player preset!). */
typedef enum TkMenuLightingPath {
    TK_MENU_LIGHTING_ORIGINAL       = 0, /* "Original" */
    TK_MENU_LIGHTING_RASTER_SHADOWS = 1, /* "Raster Shadows" */
    TK_MENU_LIGHTING_HYBRID_RT      = 2, /* "Hybrid RT" */
    TK_MENU_LIGHTING_PATH_TRACED    = 3  /* "Path Traced" */
} TkMenuLightingPath;

/* Hardware capability & read-only lighting status probe for Display/Motion/Graphics pages. */
typedef struct TkMenuRemasterStatus {
    TkMenuLightingPath active_lighting_path;
    bool               hdr_display_supported; /* Gates HDR Output row (HDR10/scRGB) */
    bool               hdr10_supported;       /* Specific HDR10 surface support */
    bool               scrgb_supported;       /* Specific scRGB surface support */
    bool               low_latency_available; /* Gates NVIDIA Reflex row */
    char               fallback_reason[128];  /* Optional read-only fallback explanation */
    bool               faithful_mode;         /* Native rendering forced: hide Remaster-only choices */
    char               gore_reason[96];       /* Ultra Gore saved but not active: why (empty = fine) */
    /* DLSS and FSR (tk_light_upscale.h) */
    bool               upscalers_known;       /* the card has been asked: the next four hold */
    bool               dlss_available, fsr_available;
    char               dlss_reason[160], fsr_reason[160];
    bool               upscaler_on, upscaler_starting;
    char               upscaler_name[64];     /* what is at work, e.g. "DLSS 310.9.16" */
    char               upscaler_reason[160];  /* why the player's choice is not */
    int32_t            upscaler_in_w, upscaler_in_h, upscaler_out_w, upscaler_out_h;
} TkMenuRemasterStatus;

/* What the renderer does with the picture now: for real pixel numbers, and to grey out what cannot act. */
typedef struct TkMenuVideoInfo {
    int32_t guest_w, guest_h;       /* the game's own picture, e.g. 512 x 240 */
    int32_t shown_w;                /* its width with the wings of a wide picture; 0 = guest_w */
    int32_t scale_now, scale_max;   /* internal resolution at work, and the largest this GPU can hold */
    int32_t window_w, window_h;     /* pixels of the window */
    bool    scale_live;             /* another internal resolution needs no restart */
    bool    hd_pack;                /* a texture pack is loaded and can be switched on */
    /* What the picture behind the open menu cannot show before the game goes on: */
    bool    scale_waits;            /* another internal resolution was chosen, or Original with its coarse pixels */
    bool    light_waits;            /* the full light: it was off in the meantime */
    bool    picture_waits;          /* anything: the last picture with that light stands there */
} TkMenuVideoInfo;

/* Read-only snapshot of a rendered PC SETTINGS row (for automated tests & diagnostics). */
typedef struct TkMenuRowInfo {
    int32_t row_id;
    char    label[64];
    char    value[128];
    char    description[320];
    bool    is_action;
    bool    enabled;
    bool    read_only;
    bool    requires_restart;
    bool    requires_preview;
} TkMenuRowInfo;

/* Optional callbacks connecting the UI provider to title runtime subsystems
 * (TkInputRouter, TkAudioMixer, TkPresentScheduler, TkMemcardSlot, CD/MC busy
 * probes, and host importer actions) without creating header/ODR coupling. */
struct TkPadLayout;
typedef struct TkMenuRuntimeHooks {
    void *user_data;

    /* Safe-boundary pause probes: return true while a CD data load or memory
     * card write is mid-flight so PC SETTINGS queues opening until safe. */
    bool (*is_cd_load_busy)(void *user_data);
    bool (*is_memcard_write_busy)(void *user_data);

    /* Audio fade envelope & rumble neutralization hooks. The first only when the game really stands
     * behind the menu; online it goes on, and the second says so instead. Always in pairs. */
    void (*on_pause_audio_fade)(void *user_data, bool pausing);
    void (*on_menu_over_game)(void *user_data, bool open);
    void (*on_zero_all_rumble)(void *user_data);
    /* Always report focus loss. The audio mixer decides whether to mute. */
    void (*on_focus_mute)(void *user_data, bool focus_lost);

    /* Settings persistence path & live subsystem notifications. */
    const char *settings_file_path;
    TkSettingContext context;
    int32_t max_gpu_internal_scale; /* 0 => default 8x */

    void (*on_settings_applied)(void *user_data, const TkSettings *settings);
    void (*on_audio_output_changed)(void *user_data, const char *device_id);
    void (*on_motion_changed)(void *user_data, const TkMotionSettings *motion);
    void (*on_controls_changed)(void *user_data, const TkControlsSettings *controls);
    void (*on_interface_changed)(void *user_data, const TkInterfaceSettings *ui);

    /* 4-Seat Controls page operations (NULL falls back to built-in SDL3 pad manager). */
    bool (*get_seat_status)(void *user_data, uint32_t seat_index, TkMenuSeatStatus *out);
    bool (*seat_identify)(void *user_data, uint32_t seat_index, uint32_t duration_ms);
    bool (*seat_join)(void *user_data, uint32_t seat_index);
    bool (*seat_swap)(void *user_data, uint32_t seat_a, uint32_t seat_b);
    bool (*seat_remove)(void *user_data, uint32_t seat_index);
    bool (*seat_reconnect)(void *user_data, uint32_t seat_index);
    bool (*seat_reset_keyboard_recovery)(void *user_data);

    /* System page operations (Card/Profile, Verify/Reimport, Rebuild Cache). */
    bool (*get_card_status)(void *user_data, int32_t slot_index, TkMenuCardStatus *out);
    bool (*card_format)(void *user_data, int32_t slot_index, bool confirmed);
    bool (*card_restore_backup)(void *user_data, int32_t slot_index, bool confirmed);
    bool (*request_verify_reimport)(void *user_data);
    bool (*request_rebuild_cache)(void *user_data);

    /* Optional performance telemetry source for FPS/Frame-Time HUD. */
    bool (*get_perf_stats)(void *user_data, TkMenuPerfStats *out);

    /* Optional test/platform overrides for cursor & window controllers. */
    const TkCursorOps *cursor_ops_override;
    const TkWindowOps *window_ops_override;

    /* Remaster status & hardware capability probe (HDR display, NVIDIA Reflex,
     * read-only active lighting path & fallback reason). */
    bool (*get_remaster_status)(void *user_data, TkMenuRemasterStatus *out);

    /* Quick-switch presentation callback: strictly alternates Original <-> Remaster. */
    void (*on_quick_switch_presentation)(void *user_data, TkPresentationChoice new_presentation);

    /* The title's PCM mixer owns master volume independently of host gain. */
    bool title_mixes_audio;

    /* NULL or false: not known. Asked when the menu opens, after a change and once a second. */
    bool (*get_video_info)(void *user_data, TkMenuVideoInfo *out);

    /* The game's picture stands still while the menu fades over it or a message comes and goes:
     * show it again (the engine leaves out a picture that has not changed). Main thread, only
     * then, up to once a tick. NULL: what was drawn last stays until the game moves. */
    void (*request_present)(void *user_data);
    /* The picture of the standing game is not finished yet: an upscaler is starting or collecting. */
    bool (*picture_unsettled)(void *user_data);

    /* An ordinary key went down while this menu was closed, bound to something or not (an SDL
     * scancode): the prompts of the game's pages change to keys. Main thread, no lock held. */
    void (*on_key_used)(void *user_data, int32_t scancode);

    /* The game's own button layout of a player (tk_pad_layout.h: get, set, tick). NULL: the page says nothing of it. */
    bool (*get_pad_layout)(void *user_data, uint32_t seat_index, struct TkPadLayout *out);
    bool (*set_pad_layout)(void *user_data, uint32_t seat_index, int kind);
    bool (*pad_layout_news)(void *user_data, int32_t *told, char *out, size_t cap);
} TkMenuRuntimeHooks;

/* Returns Thrill Kill's singleton PsxMenuProvider (ABI v2). */
const struct PsxMenuProvider *tk_menu_provider_get(void);

/* Explicitly registers Thrill Kill's provider with psx_menu_set_provider().
 * Must be called on the main thread before recomp_overlay_setup().
 * Returns 1 on success, 0 on failure. */
int tk_menu_provider_register(void);

/* Configures optional runtime hooks (safe to call before or after attach). */
void tk_menu_provider_set_hooks(const TkMenuRuntimeHooks *hooks);

/* Main-thread safe-boundary & 15-second preview tick.
 * Automatically called inside is_open() (which main.cpp polls every VBlank
 * and every 8 ms while paused) and may also be called directly in tests. */
void tk_menu_provider_tick(double dt_sec);

/* Queries for diagnostics & automated tests. */
bool tk_menu_provider_is_open(void);
bool tk_menu_provider_is_open_queued(void);
bool tk_menu_provider_is_preview_active(void);
double tk_menu_provider_preview_remaining_sec(void);
TkSettingPage tk_menu_provider_current_page(void);
const TkSettings *tk_menu_provider_settings(void);
TkCursorController *tk_menu_provider_cursor(void);
TkWindowManager *tk_menu_provider_window_manager(void);
TkHotkeyContext *tk_menu_provider_hotkey(void);

/* Direct synthetic toggle / close helpers (main thread, e.g. host UI button or tests). */
void tk_menu_provider_request_close(TkMenuCloseReason reason, uint32_t closing_device_id);

/* Begin a Display 15-second preview directly (used by UI and tests). */
bool tk_menu_provider_begin_display_preview(const TkDisplaySettings *candidate);

/* Quick-switch presentation action: strictly alternates Original <-> Remaster,
 * fires hooks.on_quick_switch_presentation & on_settings_applied, persists,
 * and returns the resulting presentation choice. */
TkPresentationChoice tk_menu_provider_quick_switch_presentation(void);

/* Snapshot current rows for `page` (for automated UI verification & diagnostics).
 * Returns total row count on `page` (copies up to `max_rows` into `out_rows`). */
size_t tk_menu_provider_get_page_rows(TkSettingPage page,
                                      TkMenuRowInfo *out_rows,
                                      size_t max_rows);

/* Read-only effective lighting path status displayed inside the Video -> Presentation
 * hero card (never an editable preset or dead focus stop). */
bool tk_menu_provider_get_lighting_status(char *out_buf,
                                          size_t out_cap,
                                          TkMenuLightingPath *out_path);

/* Native Thrill Kill-styled Save / Load panel (triggered by in-game OPTIONS -> SAVE / LOAD
 * SID 29 or directly in tests) and non-blocking timed quick toast overlay. */
void tk_menu_provider_open_save_load_panel(void);
bool tk_menu_provider_is_save_load_panel_open(void);
void tk_menu_provider_show_toast(const char *message, double duration_sec);
bool tk_menu_provider_get_active_toast(char *out_buf, size_t out_cap, double *out_remaining_sec);

/* Leaves the program for the desktop, as Quit Thrill Kill on the System page does: progress and settings
 * are saved first. Where something would be lost (Auto-Save is off, or the save fails) that page opens
 * with its question. Main thread. */
void tk_menu_provider_quit_game(void);

/* A second menu that lives in the same window and lies below this one (MULTIPLAYER). It
 * gets the window's events first, a tick with every picture, and a picture is drawn while
 * it shows. The table stays the caller's. NULL: there is none. */
typedef struct TkMenuBelow {
    bool (*event)(const void *sdl_event);   /* main thread; true: it was for that menu */
    void (*tick)(void);                     /* main thread */
    bool (*shows)(void);                    /* any thread */
    void (*draw)(void *kit, double now);    /* render thread; a tkkit::Kit between begin() and end() */
} TkMenuBelow;
void tk_menu_provider_set_below(const TkMenuBelow *below);
const TkMenuBelow *tk_menu_provider_below(void);

#ifdef __cplusplus
}
#endif

#endif /* TK_UI_MENU_PROVIDER_H */
