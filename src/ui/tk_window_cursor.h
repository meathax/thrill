#ifndef TK_UI_WINDOW_CURSOR_H
#define TK_UI_WINDOW_CURSOR_H

#include "tk_settings.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Thrill Kill PC — Main-Thread SDL3 Cursor Controller & High-DPI Window Manager
 *
 * Implements Section 07 (Window behavior & Cursor policy):
 *  1. Main-thread-only OS cursor visibility state machine:
 *     - Hides the OS system cursor whenever focused & inside the game client
 *       (including paused game and PC SETTINGS).
 *     - Immediately restores OS cursor on pointer leave, focus loss, minimize,
 *       OS file dialogs, and exit/error shutdown.
 *     - Reconciles after every fullscreen toggle (overriding window_fullscreen.h
 *       SDL_ShowCursor() side effects on return to windowed mode).
 *     - Never traps, grabs, or warps the mouse.
 *     - Optional themed software cursor draw state ONLY on real mouse motion
 *       inside PC SETTINGS when controls.mouse_ui_nav is enabled; immediately
 *       hides on keyboard/pad use and is ALWAYS hidden in gameplay.
 *  2. High-DPI SDL3 Windowed / Borderless Fullscreen manager:
 *     - Reconciles with psxrecomp's single s_window_fullscreen via host bridge
 *       (never duplicating PsxWindowFullscreen state).
 *     - Handles the Windows one-row DWM workaround (desktop.h + 1) by clamping
 *       the resolved visible/HUD/UI viewport to desktop pixel height so the
 *       bottom row is never cropped.
 *     - Monitor enumeration, unavailable-monitor fallback, display hotplug,
 *       Alt+Enter, Alt+Tab, minimize/restore, DPI change, and restored
 *       windowed size/position/maximized persistence.
 * ============================================================================ */

#define TK_WINDOW_MAX_MONITORS 16u

/* ---- Cursor Controller ---- */

typedef struct TkCursorOps {
    bool     (*hide_cursor)(void *user_data);
    bool     (*show_cursor)(void *user_data);
    bool     (*is_cursor_visible)(void *user_data);
    uint64_t (*current_thread_id)(void *user_data);
    void     *user_data;
} TkCursorOps;

typedef struct TkCursorController {
    TkCursorOps ops;
    uint64_t main_thread_id;

    bool initialized;
    bool has_focus;
    bool pointer_in_client;
    bool minimized;
    int32_t dialog_depth;
    bool shutting_down;
    bool setup_mode;

    bool menu_open;
    bool mouse_ui_nav;
    bool sw_cursor_visible;
    float sw_cursor_x;
    float sw_cursor_y;
    bool has_last_motion;
    float last_motion_x;
    float last_motion_y;
    float client_w;
    float client_h;

    bool os_cursor_hidden;
    uint32_t hide_call_count;
    uint32_t show_call_count;
    uint32_t wrong_thread_rejects;
} TkCursorController;

/* Initializes the cursor controller on the main thread.
 * Pass `ops == NULL` to use the real SDL3 main-thread cursor APIs. */
void tk_cursor_init(TkCursorController *c,
                    const TkCursorOps *ops,
                    bool initial_focus,
                    bool initial_in_client);

/* Core cursor state-machine transitions (main thread only). */
void tk_cursor_on_enter(TkCursorController *c);
void tk_cursor_on_leave(TkCursorController *c);
void tk_cursor_on_focus(TkCursorController *c, bool focused);
void tk_cursor_on_minimize(TkCursorController *c, bool minimized);
void tk_cursor_on_dialog_begin(TkCursorController *c);
void tk_cursor_on_dialog_end(TkCursorController *c);
void tk_cursor_on_fullscreen_toggle(TkCursorController *c);
void tk_cursor_on_mouse_motion(TkCursorController *c, float x, float y, float dx, float dy);
void tk_cursor_on_pad_or_key(TkCursorController *c);
void tk_cursor_shutdown(TkCursorController *c);

/* Context toggles (main thread only). */
void tk_cursor_set_menu_open(TkCursorController *c, bool open);
void tk_cursor_set_mouse_ui_nav(TkCursorController *c, bool enabled);
void tk_cursor_set_setup_mode(TkCursorController *c, bool setup_mode);

/* Queries (safe after initialization). */
bool tk_cursor_is_os_hidden(const TkCursorController *c);

/* Returns true if the themed software cursor should be rendered inside PC SETTINGS.
 * Always returns false during gameplay, when mouse_ui_nav is disabled, or after
 * pad/keyboard activity, focus loss, pointer leave, minimize, dialog, or shutdown. */
bool tk_cursor_get_software_pointer(const TkCursorController *c,
                                    float *out_x,
                                    float *out_y);

/* ---- High-DPI Window & Borderless Fullscreen Manager ---- */

typedef struct TkIntRect {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
} TkIntRect;

typedef struct TkMonitorInfo {
    uint32_t display_id;
    int32_t index;
    char name[128];
    TkIntRect bounds;           /* Full monitor rect in desktop coordinates */
    TkIntRect usable_bounds;    /* Monitor usable rect excluding OS taskbar/docks */
    int32_t pixel_w;            /* Physical monitor pixel width */
    int32_t pixel_h;            /* Physical monitor pixel height */
    float refresh_hz;
    float content_scale;        /* OS DPI scale (e.g. 1.0, 1.25, 1.5, 2.0) */
    bool is_primary;
} TkMonitorInfo;

typedef struct TkResolvedViewport {
    int32_t fb_w;               /* Raw drawable pixel width */
    int32_t fb_h;               /* Raw drawable pixel height */
    int32_t ui_x;               /* Top-down UI/HUD visible origin X */
    int32_t ui_y;               /* Top-down UI/HUD visible origin Y */
    int32_t ui_w;               /* Visible width after borderless clamping */
    int32_t ui_h;               /* Visible height after 1-row DWM clamping */
    int32_t gl_x;               /* OpenGL bottom-up viewport X */
    int32_t gl_y;               /* OpenGL bottom-up viewport Y (fb_h - ui_h) */
    int32_t gl_w;               /* OpenGL viewport width */
    int32_t gl_h;               /* OpenGL viewport height */
    int32_t cropped_bottom_px;  /* Off-screen bottom rows trimmed (0 or >=1) */
    float dpi_scale;            /* Effective display content scale */
    float pixel_density;        /* Drawable pixels per logical window unit */
    bool dwm_one_row_active;    /* True when Windows +1 DWM row was clamped */
} TkResolvedViewport;

typedef struct TkWindowOps {
    int32_t  (*enumerate_monitors)(void *user_data, TkMonitorInfo *out_monitors, int32_t max_monitors);
    uint32_t (*get_window_display_id)(void *user_data, void *sdl_window);
    bool     (*get_window_rect)(void *user_data, void *sdl_window, TkIntRect *out_rect);
    bool     (*get_window_drawable_size)(void *user_data, void *sdl_window, int32_t *out_w, int32_t *out_h);
    float    (*get_window_display_scale)(void *user_data, void *sdl_window);
    bool     (*get_window_maximized)(void *user_data, void *sdl_window);
    bool     (*get_window_minimized)(void *user_data, void *sdl_window);
    bool     (*set_window_bordered)(void *user_data, void *sdl_window, bool bordered);
    bool     (*set_window_resizable)(void *user_data, void *sdl_window, bool resizable);
    bool     (*set_window_rect)(void *user_data, void *sdl_window,
                                int32_t x, int32_t y, int32_t w, int32_t h);
    bool     (*maximize_window)(void *user_data, void *sdl_window);
    bool     (*restore_window)(void *user_data, void *sdl_window);
    bool     (*set_fullscreen_desktop)(void *user_data, void *sdl_window, bool fullscreen);
    bool     (*sync_window)(void *user_data, void *sdl_window);

    /* Optional bridge to psxrecomp's authoritative s_window_fullscreen via
     * PsxMenuHost::video_apply / video_get so we never duplicate PsxWindowFullscreen. */
    bool     (*host_set_fullscreen_mode)(void *user_data, int32_t mode);
    int32_t  (*host_get_fullscreen_mode)(void *user_data);

    void     *user_data;
} TkWindowOps;

typedef struct TkWindowManager {
    void *sdl_window;
    TkWindowOps ops;
    TkCursorController *cursor;

    bool initialized;
    bool win32_dwm_one_row_mode;
    bool has_focus;
    bool minimized;
    bool applying_display;

    TkWindowMode current_mode;
    int32_t active_monitor_index;
    uint32_t active_display_id;
    float dpi_scale;
    float pixel_density;

    /* Last valid non-maximized, non-minimized windowed geometry for persistence. */
    TkIntRect restored_rect;
    bool restored_valid;
    bool restored_maximized;

    int32_t monitor_count;
    TkMonitorInfo monitors[TK_WINDOW_MAX_MONITORS];
} TkWindowManager;

/* Initializes the window manager on the main thread.
 * Pass `ops == NULL` to use the real SDL3 backend. */
void tk_window_init(TkWindowManager *wm,
                    void *sdl_window,
                    const TkWindowOps *ops,
                    TkCursorController *cursor,
                    bool win32_dwm_one_row_mode);

/* Refreshes the cached monitor list and active monitor/DPI telemetry. */
int32_t tk_window_refresh_monitors(TkWindowManager *wm);

/* Maps a requested monitor index to an available monitor, falling back to the
 * primary monitor (or index 0) if the requested monitor is unavailable. */
int32_t tk_window_resolve_monitor_index(const TkWindowManager *wm, int32_t requested_index);

/* Returns pointer to monitor info for `index` (or primary fallback / NULL if none). */
const TkMonitorInfo *tk_window_get_monitor(const TkWindowManager *wm, int32_t index);

/* Computes a safe windowed client rect inside `mon->usable_bounds` without
 * taskbar overlap or off-screen placement. Handles TK_WINDOW_POS_AUTO. */
TkIntRect tk_window_compute_safe_windowed_rect(const TkMonitorInfo *mon,
                                               int32_t req_x,
                                               int32_t req_y,
                                               int32_t req_w,
                                               int32_t req_h,
                                               TkAspectMode aspect);

/* Applies `display` settings (monitor, window mode, windowed geometry, maximized).
 * Updates `display->monitor_index` if fallback occurred and reconciles cursor state. */
bool tk_window_apply_display_settings(TkWindowManager *wm, TkDisplaySettings *display);

/* Toggles between Windowed and Borderless Fullscreen (Alt+Enter path),
 * persisting restored windowed bounds and reconciling cursor visibility. */
bool tk_window_toggle_fullscreen(TkWindowManager *wm, TkDisplaySettings *display);

/* Captures current windowed geometry & maximized flag into `display` without
 * clobbering restored bounds while maximized, minimized, or borderless. */
void tk_window_capture_restored_bounds(TkWindowManager *wm, TkDisplaySettings *display);

/* Handles display hotplug (monitor added/removed): falls back cleanly to primary
 * monitor when the current display disappears. */
void tk_window_on_display_hotplug(TkWindowManager *wm, TkDisplaySettings *display);

/* Refreshes DPI scale and pixel density after display/scale change events. */
void tk_window_on_dpi_changed(TkWindowManager *wm);

/* Tracks focus / minimize changes and propagates to the attached cursor controller. */
void tk_window_on_focus_changed(TkWindowManager *wm, bool focused);
void tk_window_on_minimized(TkWindowManager *wm, bool minimized);

/* Observes an SDL_Event* on the main thread for window/display/cursor lifecycle.
 * Does NOT consume normal events (returns true only if it handled an internal
 * Alt+Enter toggle when `handle_alt_enter` is true). */
bool tk_window_handle_sdl_event(TkWindowManager *wm,
                                const void *sdl_event,
                                TkDisplaySettings *display,
                                bool handle_alt_enter);

/* Pure clamping math for Windows +1 row borderless DWM workaround.
 * Given raw drawable `(fb_w, fb_h)`, logical window `(win_w, win_h)`,
 * and the active monitor's desktop bounds & pixel dimensions, computes a
 * visible viewport that never crops the bottom HUD/UI row. */
TkResolvedViewport tk_window_clamp_borderless_viewport(TkWindowMode mode,
                                                       int32_t fb_w,
                                                       int32_t fb_h,
                                                       int32_t win_w,
                                                       int32_t win_h,
                                                       const TkMonitorInfo *mon,
                                                       float dpi_scale);

/* Queries current window & monitor metrics and returns the resolved viewport. */
TkResolvedViewport tk_window_resolve_viewport(const TkWindowManager *wm,
                                              int32_t fb_w,
                                              int32_t fb_h);

#ifdef __cplusplus
}
#endif

#endif /* TK_UI_WINDOW_CURSOR_H */
