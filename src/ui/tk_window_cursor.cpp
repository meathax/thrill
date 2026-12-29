#include "tk_window_cursor.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>

#if defined(TK_USE_SDL3)
#define TK_WC_HAS_SDL3 1
#elif defined(__has_include)
#if __has_include(<SDL3/SDL.h>)
#define TK_WC_HAS_SDL3 1
#endif
#endif

#if defined(TK_WC_HAS_SDL3)
#include <SDL3/SDL.h>
#endif

#if __has_include("window_return.h")
#include "window_return.h"
#define TK_WC_HAS_WINDOW_RETURN 1
#endif

namespace {

int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    if (hi < lo) return lo;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

float clamp_f32(float v, float lo, float hi) {
    if (!std::isfinite(v)) return lo;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

#if !defined(TK_WC_HAS_SDL3)
uint64_t fallback_thread_id() {
    static thread_local uint64_t s_tid = 0;
    if (s_tid == 0) {
        const auto h = std::hash<std::thread::id>{}(std::this_thread::get_id());
        s_tid = static_cast<uint64_t>(h);
        if (s_tid == 0) s_tid = 1u;
    }
    return s_tid;
}
#endif

/* ---- Default SDL3 Cursor Backend ---- */

#if defined(TK_WC_HAS_SDL3)

bool sdl_hide_cursor(void *) {
    return SDL_HideCursor();
}

bool sdl_show_cursor(void *) {
    return SDL_ShowCursor();
}

bool sdl_is_cursor_visible(void *) {
    return SDL_CursorVisible();
}

uint64_t sdl_current_thread_id(void *) {
    return static_cast<uint64_t>(SDL_GetCurrentThreadID());
}

#else

bool stub_hide_cursor(void *) { return true; }
bool stub_show_cursor(void *) { return true; }
bool stub_is_cursor_visible(void *) { return true; }
uint64_t stub_current_thread_id(void *) { return fallback_thread_id(); }

#endif

TkCursorOps default_cursor_ops() {
    TkCursorOps ops{};
#if defined(TK_WC_HAS_SDL3)
    ops.hide_cursor = sdl_hide_cursor;
    ops.show_cursor = sdl_show_cursor;
    ops.is_cursor_visible = sdl_is_cursor_visible;
    ops.current_thread_id = sdl_current_thread_id;
#else
    ops.hide_cursor = stub_hide_cursor;
    ops.show_cursor = stub_show_cursor;
    ops.is_cursor_visible = stub_is_cursor_visible;
    ops.current_thread_id = stub_current_thread_id;
#endif
    ops.user_data = nullptr;
    return ops;
}

uint64_t cursor_thread_id(const TkCursorController *c) {
    if (c && c->ops.current_thread_id) {
        return c->ops.current_thread_id(c->ops.user_data);
    }
#if defined(TK_WC_HAS_SDL3)
    return static_cast<uint64_t>(SDL_GetCurrentThreadID());
#else
    return fallback_thread_id();
#endif
}

bool cursor_check_main_thread(TkCursorController *c) {
    if (!c || !c->initialized) return false;
    const uint64_t tid = cursor_thread_id(c);
    if (tid != c->main_thread_id) {
        c->wrong_thread_rejects++;
        return false;
    }
    return true;
}

bool cursor_compute_want_hidden(const TkCursorController *c) {
    if (!c || !c->initialized) return false;
    if (c->shutting_down) return false;
    if (c->setup_mode) return false;
    if (!c->has_focus) return false;
    if (!c->pointer_in_client) return false;
    if (c->minimized) return false;
    if (c->dialog_depth > 0) return false;
    return true;
}

bool cursor_can_show_software_pointer(const TkCursorController *c) {
    if (!c || !c->initialized) return false;
    if (c->shutting_down || c->setup_mode) return false;
    if (!c->menu_open || !c->mouse_ui_nav) return false;
    if (!c->has_focus || !c->pointer_in_client || c->minimized || c->dialog_depth > 0) return false;
    return true;
}

void cursor_reconcile(TkCursorController *c, bool force_reapply) {
    if (!c || !c->initialized) return;

    const bool want_hidden = cursor_compute_want_hidden(c);
    if (!cursor_can_show_software_pointer(c)) {
        c->sw_cursor_visible = false;
    }

    bool needs_apply = force_reapply || (want_hidden != c->os_cursor_hidden);
    if (!needs_apply && c->ops.is_cursor_visible) {
        const bool actually_visible = c->ops.is_cursor_visible(c->ops.user_data);
        if (want_hidden == actually_visible) {
            needs_apply = true;
        }
    }

    if (!needs_apply) return;

    if (want_hidden) {
        if (c->ops.hide_cursor) {
            (void)c->ops.hide_cursor(c->ops.user_data);
        }
        c->os_cursor_hidden = true;
        c->hide_call_count++;
    } else {
        if (c->ops.show_cursor) {
            (void)c->ops.show_cursor(c->ops.user_data);
        }
        c->os_cursor_hidden = false;
        c->show_call_count++;
    }
}

/* ---- Default SDL3 Window Backend ---- */

#if defined(TK_WC_HAS_SDL3)

int32_t sdl_enumerate_monitors(void *, TkMonitorInfo *out_monitors, int32_t max_monitors) {
    if (!out_monitors || max_monitors <= 0) return 0;
    int count = 0;
    SDL_DisplayID *ids = SDL_GetDisplays(&count);
    if (!ids || count <= 0) {
        if (ids) SDL_free(ids);
        return 0;
    }
    const SDL_DisplayID primary = SDL_GetPrimaryDisplay();
    int32_t written = 0;
    for (int i = 0; i < count && written < max_monitors; ++i) {
        const SDL_DisplayID id = ids[i];
        TkMonitorInfo info{};
        info.display_id = static_cast<uint32_t>(id);
        info.index = written;
        const char *name = SDL_GetDisplayName(id);
        std::snprintf(info.name, sizeof(info.name), "%s",
                      (name && name[0]) ? name : "Display");

        SDL_Rect b{};
        if (SDL_GetDisplayBounds(id, &b)) {
            info.bounds = { b.x, b.y, b.w, b.h };
        }
        SDL_Rect u{};
        if (SDL_GetDisplayUsableBounds(id, &u)) {
            info.usable_bounds = { u.x, u.y, u.w, u.h };
        } else {
            info.usable_bounds = info.bounds;
        }

        const float scale = SDL_GetDisplayContentScale(id);
        info.content_scale = (scale > 0.0f) ? scale : 1.0f;

        const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(id);
        if (mode && mode->w > 0 && mode->h > 0) {
            const double density = (mode->pixel_density > 0.0f)
                                       ? static_cast<double>(mode->pixel_density)
                                       : 1.0;
            info.pixel_w = static_cast<int32_t>(std::lround(static_cast<double>(mode->w) * density));
            info.pixel_h = static_cast<int32_t>(std::lround(static_cast<double>(mode->h) * density));
            info.refresh_hz = (mode->refresh_rate > 0.0f) ? mode->refresh_rate : 60.0f;
        } else {
            info.pixel_w = info.bounds.w;
            info.pixel_h = info.bounds.h;
            info.refresh_hz = 60.0f;
        }
        info.is_primary = (id == primary) || (primary == 0 && written == 0);
        out_monitors[written++] = info;
    }
    SDL_free(ids);
    return written;
}

uint32_t sdl_get_window_display_id(void *, void *sdl_window) {
    if (!sdl_window) return static_cast<uint32_t>(SDL_GetPrimaryDisplay());
    const SDL_DisplayID id = SDL_GetDisplayForWindow(static_cast<SDL_Window *>(sdl_window));
    return static_cast<uint32_t>(id ? id : SDL_GetPrimaryDisplay());
}

bool sdl_get_window_rect(void *, void *sdl_window, TkIntRect *out_rect) {
    if (!sdl_window || !out_rect) return false;
    int x = 0, y = 0, w = 0, h = 0;
    SDL_Window *win = static_cast<SDL_Window *>(sdl_window);
    if (!SDL_GetWindowPosition(win, &x, &y)) return false;
    if (!SDL_GetWindowSize(win, &w, &h)) return false;
    *out_rect = { x, y, w, h };
    return true;
}

bool sdl_get_window_drawable_size(void *, void *sdl_window, int32_t *out_w, int32_t *out_h) {
    if (!sdl_window || !out_w || !out_h) return false;
    int w = 0, h = 0;
    if (!SDL_GetWindowSizeInPixels(static_cast<SDL_Window *>(sdl_window), &w, &h)) return false;
    *out_w = w;
    *out_h = h;
    return true;
}

float sdl_get_window_display_scale(void *, void *sdl_window) {
    if (!sdl_window) return 1.0f;
    const float s = SDL_GetWindowDisplayScale(static_cast<SDL_Window *>(sdl_window));
    return (s > 0.0f) ? s : 1.0f;
}

bool sdl_get_window_maximized(void *, void *sdl_window) {
    if (!sdl_window) return false;
    return (SDL_GetWindowFlags(static_cast<SDL_Window *>(sdl_window)) & SDL_WINDOW_MAXIMIZED) != 0;
}

bool sdl_get_window_minimized(void *, void *sdl_window) {
    if (!sdl_window) return false;
    const SDL_WindowFlags f = SDL_GetWindowFlags(static_cast<SDL_Window *>(sdl_window));
    return (f & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) != 0;
}

bool sdl_set_window_bordered(void *, void *sdl_window, bool bordered) {
    if (!sdl_window) return false;
    return SDL_SetWindowBordered(static_cast<SDL_Window *>(sdl_window), bordered);
}

bool sdl_set_window_resizable(void *, void *sdl_window, bool resizable) {
    if (!sdl_window) return false;
    return SDL_SetWindowResizable(static_cast<SDL_Window *>(sdl_window), resizable);
}

bool sdl_set_window_rect(void *, void *sdl_window, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (!sdl_window) return false;
    SDL_Window *win = static_cast<SDL_Window *>(sdl_window);
    const bool ok_pos = SDL_SetWindowPosition(win, x, y);
    const bool ok_sz = SDL_SetWindowSize(win, w, h);
    return ok_pos && ok_sz;
}

bool sdl_maximize_window(void *, void *sdl_window) {
    if (!sdl_window) return false;
    return SDL_MaximizeWindow(static_cast<SDL_Window *>(sdl_window));
}

bool sdl_restore_window(void *, void *sdl_window) {
    if (!sdl_window) return false;
    return SDL_RestoreWindow(static_cast<SDL_Window *>(sdl_window));
}

bool sdl_set_fullscreen_desktop(void *, void *sdl_window, bool fullscreen) {
    if (!sdl_window) return false;
    SDL_Window *win = static_cast<SDL_Window *>(sdl_window);
    if (!SDL_SetWindowFullscreenMode(win, nullptr)) return false;
    return SDL_SetWindowFullscreen(win, fullscreen);
}

bool sdl_sync_window(void *, void *sdl_window) {
    if (!sdl_window) return false;
    return SDL_SyncWindow(static_cast<SDL_Window *>(sdl_window));
}

#endif

TkWindowOps default_window_ops() {
    TkWindowOps ops{};
#if defined(TK_WC_HAS_SDL3)
    ops.enumerate_monitors = sdl_enumerate_monitors;
    ops.get_window_display_id = sdl_get_window_display_id;
    ops.get_window_rect = sdl_get_window_rect;
    ops.get_window_drawable_size = sdl_get_window_drawable_size;
    ops.get_window_display_scale = sdl_get_window_display_scale;
    ops.get_window_maximized = sdl_get_window_maximized;
    ops.get_window_minimized = sdl_get_window_minimized;
    ops.set_window_bordered = sdl_set_window_bordered;
    ops.set_window_resizable = sdl_set_window_resizable;
    ops.set_window_rect = sdl_set_window_rect;
    ops.maximize_window = sdl_maximize_window;
    ops.restore_window = sdl_restore_window;
    ops.set_fullscreen_desktop = sdl_set_fullscreen_desktop;
    ops.sync_window = sdl_sync_window;
#endif
    return ops;
}

int32_t find_monitor_by_display_id(const TkWindowManager *wm, uint32_t display_id) {
    if (!wm || display_id == 0) return -1;
    for (int32_t i = 0; i < wm->monitor_count; ++i) {
        if (wm->monitors[i].display_id == display_id) return i;
    }
    return -1;
}

int32_t find_primary_monitor_index(const TkWindowManager *wm) {
    if (!wm || wm->monitor_count <= 0) return 0;
    for (int32_t i = 0; i < wm->monitor_count; ++i) {
        if (wm->monitors[i].is_primary) return i;
    }
    return 0;
}

/* A borderless host window can outlive the desktop layout it covered.
 * Reapplying the same fullscreen mode alone leaves its old rectangle intact. */
void fit_borderless_window(TkWindowManager *wm, const TkIntRect &bounds) {
    if (!wm->sdl_window || !wm->ops.set_window_rect) return;
    const int32_t height = bounds.h + (wm->win32_dwm_one_row_mode ? 1 : 0);
    TkIntRect r{};
    if (wm->ops.get_window_rect && wm->ops.get_window_rect(wm->ops.user_data, wm->sdl_window, &r) &&
        r.x == bounds.x && r.y == bounds.y && r.w == bounds.w && r.h == height) return;
    (void)wm->ops.set_window_rect(wm->ops.user_data, wm->sdl_window, bounds.x, bounds.y, bounds.w, height);
    if (wm->ops.sync_window) (void)wm->ops.sync_window(wm->ops.user_data, wm->sdl_window);
}

}  // namespace

/* ============================================================================
 * Cursor Controller Implementation
 * ============================================================================ */

extern "C" void tk_cursor_init(TkCursorController *c,
                               const TkCursorOps *ops,
                               bool initial_focus,
                               bool initial_in_client) {
    if (!c) return;
    std::memset(c, 0, sizeof(*c));
    c->ops = ops ? *ops : default_cursor_ops();
    c->main_thread_id = cursor_thread_id(c);
    c->initialized = true;
    c->has_focus = initial_focus;
    c->pointer_in_client = initial_in_client;
    c->minimized = false;
    c->dialog_depth = 0;
    c->shutting_down = false;
    c->setup_mode = false;
    c->menu_open = false;
    c->mouse_ui_nav = false;
    c->sw_cursor_visible = false;
    c->os_cursor_hidden = false;

    /* Force initial reconciliation so OS cursor matches policy immediately. */
    cursor_reconcile(c, true);
}

extern "C" void tk_cursor_on_enter(TkCursorController *c) {
    if (!cursor_check_main_thread(c)) return;
    c->pointer_in_client = true;
    cursor_reconcile(c, false);
}

extern "C" void tk_cursor_on_leave(TkCursorController *c) {
    if (!cursor_check_main_thread(c)) return;
    c->pointer_in_client = false;
    c->sw_cursor_visible = false;
    cursor_reconcile(c, false);
}

extern "C" void tk_cursor_on_focus(TkCursorController *c, bool focused) {
    if (!cursor_check_main_thread(c)) return;
    c->has_focus = focused;
    if (!focused) {
        c->sw_cursor_visible = false;
    }
    cursor_reconcile(c, false);
}

extern "C" void tk_cursor_on_minimize(TkCursorController *c, bool minimized) {
    if (!cursor_check_main_thread(c)) return;
    c->minimized = minimized;
    if (minimized) {
        c->sw_cursor_visible = false;
    }
    cursor_reconcile(c, false);
}

extern "C" void tk_cursor_on_dialog_begin(TkCursorController *c) {
    if (!cursor_check_main_thread(c)) return;
    c->dialog_depth++;
    c->sw_cursor_visible = false;
    cursor_reconcile(c, false);
}

extern "C" void tk_cursor_on_dialog_end(TkCursorController *c) {
    if (!cursor_check_main_thread(c)) return;
    if (c->dialog_depth > 0) {
        c->dialog_depth--;
    }
    /* Force reapply on dialog exit because native OS dialogs frequently reset
     * cursor visibility state independently of SDL's cached state. */
    cursor_reconcile(c, c->dialog_depth == 0);
}

extern "C" void tk_cursor_on_fullscreen_toggle(TkCursorController *c) {
    if (!cursor_check_main_thread(c)) return;
    /* window_fullscreen.h unconditionally calls SDL_ShowCursor() when returning
     * to windowed mode; force-reapply our policy unconditionally. */
    cursor_reconcile(c, true);
}

extern "C" void tk_cursor_on_mouse_motion(TkCursorController *c,
                                          float x, float y,
                                          float dx, float dy) {
    if (!cursor_check_main_thread(c)) return;

    const bool moved = (std::fabs(dx) > 0.0f) || (std::fabs(dy) > 0.0f) ||
                       (c->has_last_motion &&
                        (std::fabs(x - c->last_motion_x) > 0.0f ||
                         std::fabs(y - c->last_motion_y) > 0.0f));

    c->sw_cursor_x = x;
    c->sw_cursor_y = y;
    c->last_motion_x = x;
    c->last_motion_y = y;
    c->has_last_motion = true;

    const bool in_bounds = (x >= 0.0f && y >= 0.0f) &&
                           (c->client_w <= 0.0f || x < c->client_w) &&
                           (c->client_h <= 0.0f || y < c->client_h);
    if (!c->pointer_in_client && moved && in_bounds) {
        c->pointer_in_client = true;
    }

    if (moved && cursor_can_show_software_pointer(c)) {
        c->sw_cursor_visible = true;
    } else if (!cursor_can_show_software_pointer(c)) {
        c->sw_cursor_visible = false;
    }

    /* Keep OS cursor strictly obeying policy (hidden over client). */
    cursor_reconcile(c, false);
}

extern "C" void tk_cursor_on_pad_or_key(TkCursorController *c) {
    if (!cursor_check_main_thread(c)) return;
    c->sw_cursor_visible = false;
}

extern "C" void tk_cursor_shutdown(TkCursorController *c) {
    if (!c || !c->initialized) return;
    if (!cursor_check_main_thread(c)) return;
    c->shutting_down = true;
    c->sw_cursor_visible = false;
    /* Unconditionally restore OS cursor on exit/error shutdown. */
    cursor_reconcile(c, true);
}

extern "C" void tk_cursor_set_menu_open(TkCursorController *c, bool open) {
    if (!cursor_check_main_thread(c)) return;
    c->menu_open = open;
    /* Always hide software cursor on gameplay transition or menu reopen until
     * actual mouse motion occurs inside PC SETTINGS. */
    c->sw_cursor_visible = false;
    cursor_reconcile(c, false);
}

extern "C" void tk_cursor_set_mouse_ui_nav(TkCursorController *c, bool enabled) {
    if (!cursor_check_main_thread(c)) return;
    c->mouse_ui_nav = enabled;
    if (!enabled) {
        c->sw_cursor_visible = false;
    }
    cursor_reconcile(c, false);
}

extern "C" void tk_cursor_set_setup_mode(TkCursorController *c, bool setup_mode) {
    if (!cursor_check_main_thread(c)) return;
    c->setup_mode = setup_mode;
    if (setup_mode) {
        c->sw_cursor_visible = false;
    }
    cursor_reconcile(c, false);
}

extern "C" bool tk_cursor_is_os_hidden(const TkCursorController *c) {
    return c && c->initialized && c->os_cursor_hidden;
}

extern "C" bool tk_cursor_get_software_pointer(const TkCursorController *c,
                                               float *out_x,
                                               float *out_y) {
    if (!c || !c->initialized) return false;
    if (!c->sw_cursor_visible || !cursor_can_show_software_pointer(c)) {
        return false;
    }
    if (out_x) *out_x = c->sw_cursor_x;
    if (out_y) *out_y = c->sw_cursor_y;
    return true;
}

/* ============================================================================
 * High-DPI Window & Borderless Fullscreen Manager Implementation
 * ============================================================================ */

extern "C" void tk_window_init(TkWindowManager *wm,
                               void *sdl_window,
                               const TkWindowOps *ops,
                               TkCursorController *cursor,
                               bool win32_dwm_one_row_mode) {
    if (!wm) return;
    std::memset(wm, 0, sizeof(*wm));
    wm->sdl_window = sdl_window;
    wm->ops = ops ? *ops : default_window_ops();
    wm->cursor = cursor;
    wm->initialized = true;
    wm->win32_dwm_one_row_mode = win32_dwm_one_row_mode;
    wm->has_focus = true;
    wm->minimized = false;
    wm->current_mode = TK_WINDOW_WINDOWED;
    wm->dpi_scale = 1.0f;
    wm->pixel_density = 1.0f;

    if (wm->ops.host_get_fullscreen_mode) {
        const int32_t m = wm->ops.host_get_fullscreen_mode(wm->ops.user_data);
        wm->current_mode = (m != 0) ? TK_WINDOW_BORDERLESS : TK_WINDOW_WINDOWED;
    }

    (void)tk_window_refresh_monitors(wm);
    tk_window_on_dpi_changed(wm);

    if (wm->current_mode == TK_WINDOW_WINDOWED && wm->ops.get_window_rect && wm->sdl_window) {
        const bool is_max = wm->ops.get_window_maximized
                                ? wm->ops.get_window_maximized(wm->ops.user_data, wm->sdl_window)
                                : false;
        const bool is_min = wm->ops.get_window_minimized
                                ? wm->ops.get_window_minimized(wm->ops.user_data, wm->sdl_window)
                                : false;
        wm->minimized = is_min;
        wm->restored_maximized = is_max;
        if (!is_max && !is_min) {
            TkIntRect r{};
            if (wm->ops.get_window_rect(wm->ops.user_data, wm->sdl_window, &r) &&
                r.w > 0 && r.h > 0) {
                wm->restored_rect = r;
                wm->restored_valid = true;
            }
        }
    }
}

extern "C" int32_t tk_window_refresh_monitors(TkWindowManager *wm) {
    if (!wm || !wm->initialized) return 0;

    wm->monitor_count = 0;
    if (wm->ops.enumerate_monitors) {
        wm->monitor_count = wm->ops.enumerate_monitors(
            wm->ops.user_data, wm->monitors, static_cast<int32_t>(TK_WINDOW_MAX_MONITORS));
        if (wm->monitor_count < 0) wm->monitor_count = 0;
        if (wm->monitor_count > static_cast<int32_t>(TK_WINDOW_MAX_MONITORS)) {
            wm->monitor_count = static_cast<int32_t>(TK_WINDOW_MAX_MONITORS);
        }
    }

    if (wm->ops.get_window_display_id && wm->sdl_window) {
        const uint32_t id = wm->ops.get_window_display_id(wm->ops.user_data, wm->sdl_window);
        const int32_t idx = find_monitor_by_display_id(wm, id);
        if (idx >= 0) {
            wm->active_monitor_index = idx;
            wm->active_display_id = id;
        } else if (wm->monitor_count > 0) {
            wm->active_monitor_index = find_primary_monitor_index(wm);
            wm->active_display_id = wm->monitors[wm->active_monitor_index].display_id;
        } else {
            wm->active_monitor_index = 0;
            wm->active_display_id = 0;
        }
    } else if (wm->monitor_count > 0) {
        const int32_t active = wm->active_display_id ? find_monitor_by_display_id(wm, wm->active_display_id)
                                                     : wm->active_monitor_index;
        wm->active_monitor_index = tk_window_resolve_monitor_index(wm, active);
        wm->active_display_id = wm->monitors[wm->active_monitor_index].display_id;
    }

    return wm->monitor_count;
}

extern "C" int32_t tk_window_resolve_monitor_index(const TkWindowManager *wm,
                                                   int32_t requested_index) {
    if (!wm || wm->monitor_count <= 0) return 0;
    if (requested_index >= 0 && requested_index < wm->monitor_count) {
        return requested_index;
    }
    return find_primary_monitor_index(wm);
}

extern "C" const TkMonitorInfo *tk_window_get_monitor(const TkWindowManager *wm,
                                                      int32_t index) {
    if (!wm || wm->monitor_count <= 0) return nullptr;
    const int32_t resolved = tk_window_resolve_monitor_index(wm, index);
    return &wm->monitors[resolved];
}

extern "C" TkIntRect tk_window_compute_safe_windowed_rect(const TkMonitorInfo *mon,
                                                          int32_t req_x,
                                                          int32_t req_y,
                                                          int32_t req_w,
                                                          int32_t req_h,
                                                          TkAspectMode aspect) {
    TkIntRect usable = { 0, 0, 1280, 720 };
    if (mon) {
        if (mon->usable_bounds.w > 0 && mon->usable_bounds.h > 0) {
            usable = mon->usable_bounds;
        } else if (mon->bounds.w > 0 && mon->bounds.h > 0) {
            usable = mon->bounds;
        }
    }

    const int32_t min_w = (usable.w >= 640) ? 640 : 320;
    const int32_t min_h = (usable.h >= 360) ? 360 : 240;

    int32_t w = req_w;
    int32_t h = req_h;
    if (w <= 0 || h <= 0) {
        /* First-launch safe desktop fit (~75% of usable height at selected aspect). */
        int32_t num = 4;
        int32_t den = 3;
        switch (aspect) {
        case TK_ASPECT_ENHANCED_16_9: num = 16; den = 9; break;
        case TK_ASPECT_21_9:          num = 64; den = 27; break;
        case TK_ASPECT_32_9:          num = 32; den = 9; break;
        case TK_ASPECT_FIT:           num = usable.w; den = usable.h; break;
        case TK_ASPECT_ORIGINAL_4_3:
        default:                      num = 4; den = 3; break;
        }
        h = (usable.h * 3) / 4;
        w = static_cast<int32_t>((static_cast<int64_t>(h) * num) / den);
        if (w > usable.w) {
            w = usable.w;
            h = static_cast<int32_t>((static_cast<int64_t>(w) * den) / num);
        }
    }

    w = clamp_i32(w, min_w, usable.w);
    h = clamp_i32(h, min_h, usable.h);

    int32_t x = req_x;
    int32_t y = req_y;
    const bool auto_pos = (req_x == TK_WINDOW_POS_AUTO) || (req_y == TK_WINDOW_POS_AUTO);
    if (auto_pos) {
        x = usable.x + (usable.w - w) / 2;
        y = usable.y + (usable.h - h) / 2;
    } else {
        /* Keep entire client window inside the monitor's usable work area so it
         * never overlaps the taskbar or strands off-screen after DPI/monitor changes. */
        const int32_t max_x = usable.x + usable.w - w;
        const int32_t max_y = usable.y + usable.h - h;
        x = clamp_i32(x, usable.x, max_x);
        y = clamp_i32(y, usable.y, max_y);
    }

    TkIntRect out = { x, y, w, h };
    return out;
}

extern "C" void tk_window_capture_restored_bounds(TkWindowManager *wm,
                                                  TkDisplaySettings *display) {
    if (!wm || !wm->initialized || !display || wm->applying_display) return;

    if (wm->ops.host_get_fullscreen_mode) {
        const int32_t host_mode = wm->ops.host_get_fullscreen_mode(wm->ops.user_data);
        wm->current_mode = (host_mode != 0) ? TK_WINDOW_BORDERLESS : TK_WINDOW_WINDOWED;
    }

    if (wm->current_mode != TK_WINDOW_WINDOWED || !wm->sdl_window) {
        return;
    }

    const bool is_min = wm->ops.get_window_minimized
                            ? wm->ops.get_window_minimized(wm->ops.user_data, wm->sdl_window)
                            : wm->minimized;
    if (is_min) {
        /* Never overwrite restored size/pos with minimized dimensions. */
        return;
    }

    const bool is_max = wm->ops.get_window_maximized
                            ? wm->ops.get_window_maximized(wm->ops.user_data, wm->sdl_window)
                            : false;
    wm->restored_maximized = is_max;
    display->window_maximized = is_max;

    if (!is_max && wm->ops.get_window_rect) {
        TkIntRect r{};
        if (wm->ops.get_window_rect(wm->ops.user_data, wm->sdl_window, &r) &&
            r.w >= 320 && r.h >= 240) {
            wm->restored_rect = r;
            wm->restored_valid = true;
            display->window_x = r.x;
            display->window_y = r.y;
            display->window_width = r.w;
            display->window_height = r.h;
        }
    }

    if (wm->ops.get_window_display_id) {
        const uint32_t id = wm->ops.get_window_display_id(wm->ops.user_data, wm->sdl_window);
        const int32_t idx = find_monitor_by_display_id(wm, id);
        if (idx >= 0) {
            wm->active_monitor_index = idx;
            wm->active_display_id = id;
            display->monitor_index = idx;
        }
    }
}

extern "C" bool tk_window_apply_display_settings(TkWindowManager *wm,
                                                 TkDisplaySettings *display) {
    if (!wm || !wm->initialized || !display) return false;

    (void)tk_window_refresh_monitors(wm);
    const int32_t target_idx = tk_window_resolve_monitor_index(wm, display->monitor_index);
    display->monitor_index = target_idx;
    const TkMonitorInfo *mon = tk_window_get_monitor(wm, target_idx);

    if (wm->ops.host_get_fullscreen_mode) {
        const int32_t host_mode = wm->ops.host_get_fullscreen_mode(wm->ops.user_data);
        wm->current_mode = (host_mode != 0) ? TK_WINDOW_BORDERLESS : TK_WINDOW_WINDOWED;
    }

    /* Before leaving Windowed mode, capture current restored geometry without
     * overwriting the newly requested target monitor_index. */
    if (wm->current_mode == TK_WINDOW_WINDOWED && display->window_mode == TK_WINDOW_BORDERLESS) {
        const int32_t requested_mon = display->monitor_index;
        tk_window_capture_restored_bounds(wm, display);
        display->monitor_index = requested_mon;
    }

    wm->applying_display = true;
    bool ok = true;

    if (display->window_mode == TK_WINDOW_BORDERLESS) {
        const bool monitor_changed = (mon && mon->display_id != 0 &&
                                      mon->display_id != wm->active_display_id);

        if (wm->ops.host_set_fullscreen_mode) {
            /* Runtime path: reconcile with main.cpp's single s_window_fullscreen.
             * From windowed, move onto the target monitor first so
             * SDL_GetDisplayForWindow picks it. */
            const bool already = wm->current_mode == TK_WINDOW_BORDERLESS;
            if (already && mon && (monitor_changed || wm->win32_dwm_one_row_mode)) {
                fit_borderless_window(wm, mon->bounds);
            }
            if (!already && mon && wm->sdl_window && wm->ops.set_window_rect) {
                const TkIntRect place = tk_window_compute_safe_windowed_rect(
                    mon, TK_WINDOW_POS_AUTO, TK_WINDOW_POS_AUTO,
                    display->window_width, display->window_height, display->aspect_mode);
                if (wm->ops.restore_window) {
                    (void)wm->ops.restore_window(wm->ops.user_data, wm->sdl_window);
                }
                (void)wm->ops.set_window_rect(wm->ops.user_data, wm->sdl_window,
                                              place.x, place.y, place.w, place.h);
                if (wm->ops.sync_window) {
                    (void)wm->ops.sync_window(wm->ops.user_data, wm->sdl_window);
                }
            }
            ok = wm->ops.host_set_fullscreen_mode(wm->ops.user_data, 1);
        } else if (wm->sdl_window) {
            /* Standalone SDL3 host / test path. */
            if (wm->ops.set_fullscreen_desktop) {
                (void)wm->ops.set_fullscreen_desktop(wm->ops.user_data, wm->sdl_window, false);
            }
            if (wm->ops.restore_window) {
                (void)wm->ops.restore_window(wm->ops.user_data, wm->sdl_window);
            }
            if (wm->ops.sync_window) {
                (void)wm->ops.sync_window(wm->ops.user_data, wm->sdl_window);
            }

            if (wm->win32_dwm_one_row_mode && mon) {
                /* Mirrors window_fullscreen.h:81-94 on Windows to prevent DWM
                 * direct-flip freeze under threaded OpenGL presentation. */
                if (wm->ops.set_window_bordered) {
                    (void)wm->ops.set_window_bordered(wm->ops.user_data, wm->sdl_window, false);
                }
                if (wm->ops.set_window_resizable) {
                    (void)wm->ops.set_window_resizable(wm->ops.user_data, wm->sdl_window, false);
                }
                if (wm->ops.set_window_rect) {
                    ok = wm->ops.set_window_rect(wm->ops.user_data, wm->sdl_window,
                                                 mon->bounds.x, mon->bounds.y,
                                                 mon->bounds.w, mon->bounds.h + 1);
                }
                if (wm->ops.sync_window) {
                    (void)wm->ops.sync_window(wm->ops.user_data, wm->sdl_window);
                }
            } else {
                /* Native SDL3 borderless desktop fullscreen: clear exclusive mode
                 * and request desktop fullscreen on the chosen display. */
                if (mon && wm->ops.set_window_rect) {
                    const TkIntRect place = tk_window_compute_safe_windowed_rect(
                        mon, TK_WINDOW_POS_AUTO, TK_WINDOW_POS_AUTO,
                        display->window_width, display->window_height, display->aspect_mode);
                    (void)wm->ops.set_window_rect(wm->ops.user_data, wm->sdl_window,
                                                  place.x, place.y, place.w, place.h);
                    if (wm->ops.sync_window) {
                        (void)wm->ops.sync_window(wm->ops.user_data, wm->sdl_window);
                    }
                }
                if (wm->ops.set_fullscreen_desktop) {
                    ok = wm->ops.set_fullscreen_desktop(wm->ops.user_data, wm->sdl_window, true);
                }
                if (wm->ops.sync_window) {
                    (void)wm->ops.sync_window(wm->ops.user_data, wm->sdl_window);
                }
            }
        }

        if (ok) {
            wm->current_mode = TK_WINDOW_BORDERLESS;
            wm->active_monitor_index = target_idx;
            if (mon) wm->active_display_id = mon->display_id;
        }
    } else {
        /* Target: Windowed mode */
        const bool was_fullscreen = (wm->current_mode != TK_WINDOW_WINDOWED);
        TkIntRect safe = tk_window_compute_safe_windowed_rect(
            mon,
            display->window_x,
            display->window_y,
            display->window_width,
            display->window_height,
            display->aspect_mode);
#if defined(TK_WC_HAS_SDL3)
        /* Keep the decorated OS titlebar inside usable_bounds when SDL3 knows border sizes. */
        if (mon && wm->sdl_window && !wm->ops.set_fullscreen_desktop) {
            int bt = 0, bl = 0, bb = 0, br = 0;
            if (SDL_GetWindowBordersSize(static_cast<SDL_Window *>(wm->sdl_window), &bt, &bl, &bb, &br) &&
                bt > 0) {
                const TkIntRect &u = (mon->usable_bounds.w > 0 && mon->usable_bounds.h > 0)
                                         ? mon->usable_bounds : mon->bounds;
                const int32_t max_h = u.h - bt - bb;
                const int32_t max_w = u.w - bl - br;
                if (max_h >= 240 && safe.h > max_h) safe.h = max_h;
                if (max_w >= 320 && safe.w > max_w) safe.w = max_w;
                if (safe.y < u.y + bt) safe.y = u.y + bt;
                if (safe.x < u.x + bl) safe.x = u.x + bl;
            }
        }
#endif
#if defined(TK_WC_HAS_WINDOW_RETURN)
        /* The host leaves borderless later, and would put the window where it was made: this is where it belongs. */
        if (was_fullscreen && wm->ops.host_set_fullscreen_mode)
            psx_window_fullscreen_return_to() = { true, safe.x, safe.y, safe.w, safe.h, display->window_maximized };
#endif
        if (was_fullscreen) {
            if (wm->ops.host_set_fullscreen_mode) {
                ok = wm->ops.host_set_fullscreen_mode(wm->ops.user_data, 0);
            } else if (wm->sdl_window && wm->ops.set_fullscreen_desktop) {
                ok = wm->ops.set_fullscreen_desktop(wm->ops.user_data, wm->sdl_window, false);
            }
        }

        if (ok && wm->sdl_window) {
            if (wm->ops.restore_window) {
                (void)wm->ops.restore_window(wm->ops.user_data, wm->sdl_window);
            }
            if (wm->ops.set_window_bordered) {
                (void)wm->ops.set_window_bordered(wm->ops.user_data, wm->sdl_window, true);
            }
            if (wm->ops.set_window_resizable) {
                (void)wm->ops.set_window_resizable(wm->ops.user_data, wm->sdl_window, true);
            }

            if (wm->ops.set_window_rect) {
                (void)wm->ops.set_window_rect(wm->ops.user_data, wm->sdl_window,
                                              safe.x, safe.y, safe.w, safe.h);
            }
            if (wm->ops.sync_window) {
                (void)wm->ops.sync_window(wm->ops.user_data, wm->sdl_window);
            }

            display->window_x = safe.x;
            display->window_y = safe.y;
            display->window_width = safe.w;
            display->window_height = safe.h;
            wm->restored_rect = safe;
            wm->restored_valid = true;
            wm->restored_maximized = display->window_maximized;

            if (display->window_maximized && wm->ops.maximize_window) {
                (void)wm->ops.maximize_window(wm->ops.user_data, wm->sdl_window);
                if (wm->ops.sync_window) {
                    (void)wm->ops.sync_window(wm->ops.user_data, wm->sdl_window);
                }
            }
        }

        if (ok) {
            wm->current_mode = TK_WINDOW_WINDOWED;
            wm->active_monitor_index = target_idx;
            if (mon) wm->active_display_id = mon->display_id;
        }
    }

    wm->applying_display = false;
    tk_window_on_dpi_changed(wm);

    /* Always reconcile OS cursor after window mode changes (overrides
     * window_fullscreen.h:118 SDL_ShowCursor() side effect). */
    if (wm->cursor) {
        tk_cursor_on_fullscreen_toggle(wm->cursor);
    }

    return ok;
}

extern "C" bool tk_window_toggle_fullscreen(TkWindowManager *wm,
                                            TkDisplaySettings *display) {
    if (!wm || !wm->initialized || !display) return false;
    if (wm->ops.host_get_fullscreen_mode) {
        const int32_t m = wm->ops.host_get_fullscreen_mode(wm->ops.user_data);
        wm->current_mode = (m != 0) ? TK_WINDOW_BORDERLESS : TK_WINDOW_WINDOWED;
    }
    display->window_mode = (wm->current_mode == TK_WINDOW_WINDOWED)
                               ? TK_WINDOW_BORDERLESS
                               : TK_WINDOW_WINDOWED;
    return tk_window_apply_display_settings(wm, display);
}

extern "C" void tk_window_on_display_hotplug(TkWindowManager *wm,
                                             TkDisplaySettings *display) {
    if (!wm || !wm->initialized) return;

    const uint32_t prev_id = wm->active_display_id;
    (void)tk_window_refresh_monitors(wm);

    /* Indices can change or be reused as soon as the list is refreshed. */
    const int32_t previous = find_monitor_by_display_id(wm, prev_id);
    if (previous >= 0 && wm->current_mode == TK_WINDOW_BORDERLESS && wm->win32_dwm_one_row_mode) {
        fit_borderless_window(wm, wm->monitors[previous].bounds);
        wm->active_monitor_index = previous;
        wm->active_display_id = prev_id;
    }
    if (!display || previous >= 0) {
        if (display) display->monitor_index = wm->active_monitor_index;
        tk_window_on_dpi_changed(wm);
        return;
    }

    const bool vanished = prev_id != 0;
    const int32_t resolved = vanished ? find_primary_monitor_index(wm)
                                      : tk_window_resolve_monitor_index(wm, display->monitor_index);
    if (vanished || resolved != display->monitor_index) {
        display->monitor_index = resolved;
        if (display->window_mode == TK_WINDOW_WINDOWED) {
            /* Reset to auto-center on fallback monitor so the window is never stranded. */
            display->window_x = TK_WINDOW_POS_AUTO;
            display->window_y = TK_WINDOW_POS_AUTO;
        }
        (void)tk_window_apply_display_settings(wm, display);
    } else {
        tk_window_on_dpi_changed(wm);
    }
}

extern "C" void tk_window_on_dpi_changed(TkWindowManager *wm) {
    if (!wm || !wm->initialized) return;

    float scale = 1.0f;
    if (wm->ops.get_window_display_scale && wm->sdl_window) {
        scale = wm->ops.get_window_display_scale(wm->ops.user_data, wm->sdl_window);
    } else if (const TkMonitorInfo *mon = tk_window_get_monitor(wm, wm->active_monitor_index)) {
        scale = mon->content_scale;
    }
    wm->dpi_scale = clamp_f32(scale, 0.5f, 4.0f);

    float density = 1.0f;
    if (wm->ops.get_window_rect && wm->ops.get_window_drawable_size && wm->sdl_window) {
        TkIntRect wr{};
        int32_t fb_w = 0, fb_h = 0;
        if (wm->ops.get_window_rect(wm->ops.user_data, wm->sdl_window, &wr) &&
            wm->ops.get_window_drawable_size(wm->ops.user_data, wm->sdl_window, &fb_w, &fb_h) &&
            wr.w > 0 && fb_w > 0) {
            density = static_cast<float>(fb_w) / static_cast<float>(wr.w);
        }
    }
    wm->pixel_density = clamp_f32(density, 0.5f, 4.0f);
}

extern "C" void tk_window_on_focus_changed(TkWindowManager *wm, bool focused) {
    if (!wm || !wm->initialized) return;
    wm->has_focus = focused;
    if (wm->cursor) {
        tk_cursor_on_focus(wm->cursor, focused);
    }
}

extern "C" void tk_window_on_minimized(TkWindowManager *wm, bool minimized) {
    if (!wm || !wm->initialized) return;
    wm->minimized = minimized;
    if (wm->cursor) {
        tk_cursor_on_minimize(wm->cursor, minimized);
    }
}

extern "C" bool tk_window_handle_sdl_event(TkWindowManager *wm,
                                           const void *sdl_event,
                                           TkDisplaySettings *display,
                                           bool handle_alt_enter) {
    if (!wm || !wm->initialized || !sdl_event) return false;
#if defined(TK_WC_HAS_SDL3)
    const SDL_Event &ev = *static_cast<const SDL_Event *>(sdl_event);

    /* Observe pointer enter/leave & motion for cursor visibility. */
    if (wm->cursor) {
        switch (ev.type) {
        case SDL_EVENT_WINDOW_MOUSE_ENTER:
            tk_cursor_on_enter(wm->cursor);
            break;
        case SDL_EVENT_WINDOW_MOUSE_LEAVE:
            tk_cursor_on_leave(wm->cursor);
            break;
        case SDL_EVENT_MOUSE_MOTION:
            if (wm->ops.get_window_rect && wm->sdl_window) {
                TkIntRect wr{};
                if (wm->ops.get_window_rect(wm->ops.user_data, wm->sdl_window, &wr) &&
                    wr.w > 0 && wr.h > 0) {
                    wm->cursor->client_w = static_cast<float>(wr.w);
                    wm->cursor->client_h = static_cast<float>(wr.h);
                }
            }
            tk_cursor_on_mouse_motion(wm->cursor, ev.motion.x, ev.motion.y,
                                      ev.motion.xrel, ev.motion.yrel);
            break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            tk_cursor_on_pad_or_key(wm->cursor);
            break;
        default:
            break;
        }
    }

    switch (ev.type) {
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        tk_window_on_focus_changed(wm, true);
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        tk_window_on_focus_changed(wm, false);
        break;
    case SDL_EVENT_WINDOW_MINIMIZED:
    case SDL_EVENT_WINDOW_HIDDEN:
        tk_window_on_minimized(wm, true);
        break;
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_WINDOW_SHOWN:
        tk_window_on_minimized(wm, false);
        if (display) tk_window_capture_restored_bounds(wm, display);
        break;
    case SDL_EVENT_WINDOW_MOVED:
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_MAXIMIZED:
        if (display) tk_window_capture_restored_bounds(wm, display);
        tk_window_on_dpi_changed(wm);
        break;
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        (void)tk_window_refresh_monitors(wm);
        tk_window_on_dpi_changed(wm);
        if (display && wm->current_mode == TK_WINDOW_WINDOWED) {
            display->monitor_index = wm->active_monitor_index;
        }
        break;
    case SDL_EVENT_DISPLAY_ADDED:
    case SDL_EVENT_DISPLAY_REMOVED:
    case SDL_EVENT_DISPLAY_MOVED:
    case SDL_EVENT_DISPLAY_CONTENT_SCALE_CHANGED:
        tk_window_on_display_hotplug(wm, display);
        break;
    case SDL_EVENT_KEY_DOWN:
        if (handle_alt_enter && display && !ev.key.repeat &&
            (ev.key.key == SDLK_RETURN || ev.key.key == SDLK_KP_ENTER) &&
            ((ev.key.mod & SDL_KMOD_ALT) != 0) &&
            ((ev.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) == 0)) {
            (void)tk_window_toggle_fullscreen(wm, display);
            return true;
        }
        break;
    default:
        break;
    }
#else
    (void)display;
    (void)handle_alt_enter;
#endif
    return false;
}

extern "C" TkResolvedViewport tk_window_clamp_borderless_viewport(TkWindowMode mode,
                                                                  int32_t fb_w,
                                                                  int32_t fb_h,
                                                                  int32_t win_w,
                                                                  int32_t win_h,
                                                                  const TkMonitorInfo *mon,
                                                                  float dpi_scale) {
    TkResolvedViewport vp{};
    vp.fb_w = (fb_w > 0) ? fb_w : 1;
    vp.fb_h = (fb_h > 0) ? fb_h : 1;
    vp.ui_x = 0;
    vp.ui_y = 0;
    vp.ui_w = vp.fb_w;
    vp.ui_h = vp.fb_h;
    vp.dpi_scale = clamp_f32(dpi_scale, 0.5f, 4.0f);
    vp.pixel_density = (win_w > 0 && fb_w > 0)
                           ? clamp_f32(static_cast<float>(fb_w) / static_cast<float>(win_w), 0.5f, 4.0f)
                           : 1.0f;
    vp.cropped_bottom_px = 0;
    vp.dwm_one_row_active = false;

    if (mode == TK_WINDOW_BORDERLESS && mon) {
        int32_t mon_px_w = mon->pixel_w;
        int32_t mon_px_h = mon->pixel_h;
        if (mon_px_w <= 0 && mon->bounds.w > 0) {
            mon_px_w = static_cast<int32_t>(
                std::lround(static_cast<double>(mon->bounds.w) * static_cast<double>(vp.pixel_density)));
        }
        if (mon_px_h <= 0 && mon->bounds.h > 0) {
            mon_px_h = static_cast<int32_t>(
                std::lround(static_cast<double>(mon->bounds.h) * static_cast<double>(vp.pixel_density)));
        }

        /* Detect Windows one-row DWM borderless workaround:
         *  (a) logical window is exactly desktop.w x (desktop.h + 1), OR
         *  (b) drawable width matches monitor pixel width while drawable height
         *      exceeds monitor pixel height by 1..ceil(2 * pixel_density) rows. */
        const bool logical_plus_one =
            (mon->bounds.w > 0 && mon->bounds.h > 0 &&
             win_w == mon->bounds.w && win_h == mon->bounds.h + 1);

        const int32_t max_scaled_row =
            static_cast<int32_t>(std::ceil(static_cast<double>(vp.pixel_density) * 2.0));
        const int32_t overhang_tolerance = (max_scaled_row > 4) ? max_scaled_row : 4;
        const bool pixel_overhang =
            (mon_px_w > 0 && mon_px_h > 0 &&
             vp.fb_w == mon_px_w &&
             vp.fb_h > mon_px_h &&
             (vp.fb_h - mon_px_h) <= overhang_tolerance);

        if (logical_plus_one || pixel_overhang) {
            int32_t visible_h = mon_px_h;
            if (visible_h <= 0 && win_h > 1 && mon->bounds.h > 0) {
                visible_h = static_cast<int32_t>(
                    std::lround(static_cast<double>(mon->bounds.h) *
                                (static_cast<double>(vp.fb_h) / static_cast<double>(win_h))));
            }
            if (visible_h > 0 && visible_h < vp.fb_h) {
                vp.ui_h = visible_h;
                vp.cropped_bottom_px = vp.fb_h - visible_h;
                vp.dwm_one_row_active = true;
            }
        }

        if (mon_px_w > 0 && vp.ui_w > mon_px_w && vp.dwm_one_row_active) {
            vp.ui_w = mon_px_w;
        }
    }

    /* OpenGL viewport has origin at bottom-left, so trimming `cropped_bottom_px`
     * off the bottom shifts gl_y upward by `fb_h - ui_h`. */
    vp.gl_x = vp.ui_x;
    vp.gl_y = vp.fb_h - vp.ui_h;
    vp.gl_w = vp.ui_w;
    vp.gl_h = vp.ui_h;
    return vp;
}

extern "C" TkResolvedViewport tk_window_resolve_viewport(const TkWindowManager *wm,
                                                         int32_t fb_w,
                                                         int32_t fb_h) {
    if (!wm || !wm->initialized) {
        return tk_window_clamp_borderless_viewport(
            TK_WINDOW_WINDOWED, fb_w, fb_h, fb_w, fb_h, nullptr, 1.0f);
    }

    TkWindowMode mode = wm->current_mode;
    if (wm->ops.host_get_fullscreen_mode) {
        const int32_t hm = wm->ops.host_get_fullscreen_mode(wm->ops.user_data);
        mode = (hm != 0) ? TK_WINDOW_BORDERLESS : TK_WINDOW_WINDOWED;
    }

    int32_t win_w = fb_w;
    int32_t win_h = fb_h;
    if (wm->ops.get_window_rect && wm->sdl_window) {
        TkIntRect wr{};
        if (wm->ops.get_window_rect(wm->ops.user_data, wm->sdl_window, &wr) &&
            wr.w > 0 && wr.h > 0) {
            win_w = wr.w;
            win_h = wr.h;
        }
    }

    const TkMonitorInfo *mon = tk_window_get_monitor(wm, wm->active_monitor_index);
    return tk_window_clamp_borderless_viewport(
        mode, fb_w, fb_h, win_w, win_h, mon, wm->dpi_scale);
}
