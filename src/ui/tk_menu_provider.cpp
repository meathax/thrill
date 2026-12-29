#include "tk_menu_provider.h"
#include "tk_menu_sound.h"
#include "tk_menu_view.h"
#include "../input/tk_prompt_layer.h"
#include "../title/tk_pc_save.h"
#include "../title/tk_pad_layout_kinds.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#if defined(__has_include)
#if __has_include("psx_menu_host.h")
#include "psx_menu_host.h"
#define TK_MP_HAS_MENU_HOST 1
#endif
#if __has_include("mod_plugins.h")
#include "mod_plugins.h"
#define TK_MP_HAS_MOD_PLUGINS 1
#endif
#if __has_include("cdrom.h")
#include "cdrom.h"
#include "gpu_gl_renderer.h"
#include "host_osd.h"
#define TK_MP_HAS_CDROM_HEADER 1
#endif
#if __has_include(<SDL3/SDL.h>)
#include <SDL3/SDL.h>
#define TK_MP_HAS_SDL3 1
#endif
#if __has_include("imgui.h")
#include "imgui.h"
#define TK_MP_HAS_IMGUI 1
#endif
#if __has_include("imgui_impl_opengl3.h")
#include "imgui_impl_opengl3.h"
#define TK_MP_HAS_IMGUI_GL3 1
#endif
#endif

#if !defined(TK_MP_HAS_MENU_HOST)
#include "../../psxrecomp/runtime/include/psx_menu_host.h"
#define TK_MP_HAS_MENU_HOST 1
#endif

namespace {

constexpr uint32_t kNumPages = static_cast<uint32_t>(TK_PAGE_COUNT);
constexpr double kNavRepeatDelaySec = 0.34;
constexpr double kNavRepeatIntervalSec = 0.085;

struct ResolutionPreset {
    int32_t w;
    int32_t h;
    const char *label;
};

constexpr ResolutionPreset kResPresets[] = {
    {  960,  720, "960 x 720 (4:3)" },
    { 1280,  720, "1280 x 720 (720p)" },
    { 1280,  960, "1280 x 960 (4:3)" },
    { 1600,  900, "1600 x 900 (16:9)" },
    { 1920, 1080, "1920 x 1080 (1080p)" },
    { 1920, 1200, "1920 x 1200 (16:10)" },
    { 2560, 1080, "2560 x 1080 (21:9)" },
    { 2560, 1440, "2560 x 1440 (1440p)" },
    { 3440, 1440, "3440 x 1440 (21:9)" },
    { 3840, 2160, "3840 x 2160 (4K)" },
    { 5120, 1440, "5120 x 1440 (32:9)" },
};
constexpr size_t kResPresetCount = sizeof(kResPresets) / sizeof(kResPresets[0]);

using namespace tkmenu;

struct ProviderState;

/* A row as the picture sees it, and what its presses do. */
struct Item {
    Row v;
    std::function<void(ProviderState &, int)> pick;             /* Choice, Toggle, Hero: take option i */
    std::function<void(ProviderState &, double)> slide;         /* Slider: take a value within lo..hi */
    std::function<void(ProviderState &, uint32_t)> run;         /* Action, Binding: do it; the device that confirmed */
    double grain = 0;                                           /* Slider: the finest step a drag takes */
    std::string yes;                                            /* kConfirm: the answer that goes on */
    std::vector<std::string> lines;                             /* kConfirm: what will happen */

    Item &says(std::string about, std::string effect = "") { v.about = std::move(about); v.effect = std::move(effect); return *this; }
    Item &costs(Cost c) { v.cost = c; return *this; }
    Item &off(bool when, std::string why) { if (when && v.enabled) { v.enabled = false; v.why = std::move(why); } return *this; }
    Item &flag(unsigned f, bool when = true) { if (when) v.flags |= f; return *this; }
    Item &asks(std::string answer, std::vector<std::string> will) { v.flags |= kConfirm; yes = std::move(answer); lines = std::move(will); return *this; }
};

/* The rows of one page, in order, in groups. */
struct Rows {
    std::vector<Item> item;
    std::vector<Group> group;

    void under(const char *title, std::string note = "") {
        if (!group.empty() && group.back().count == 0) group.pop_back();
        Group g; g.title = title; g.note = std::move(note); g.first = static_cast<int>(item.size()); group.push_back(std::move(g));
    }
    Item &add(int id, Widget w, const char *label) {
        if (group.empty()) under("");
        item.emplace_back();
        Item &i = item.back();
        i.v.id = id; i.v.widget = w; i.v.label = label; i.v.group = static_cast<int>(group.size()) - 1;
        ++group.back().count;
        return i;
    }
    Item &choice(int id, const char *label, const std::vector<std::string> &names, int now, int standard,
                 std::function<void(ProviderState &, int)> pick, Widget w = Widget::Choice) {
        Item &i = add(id, w, label);
        const int n = static_cast<int>(names.size());
        for (int k = 0; k < n; ++k) {
            Option o; o.text = names[static_cast<size_t>(k)]; o.current = k == now; o.standard = k == standard;
            i.v.options.push_back(std::move(o));
        }
        i.v.option = now >= 0 && now < n ? now : -1;
        i.v.standard = standard >= 0 && standard < n ? standard : -1;
        if (i.v.option >= 0) i.v.value = names[static_cast<size_t>(now)];
        if (i.v.standard >= 0) { i.v.standard_text = names[static_cast<size_t>(standard)]; if (now != standard) i.v.flags |= kChanged; }
        i.pick = std::move(pick);
        return i;
    }
    Item &toggle(int id, const char *label, bool now, int standard, std::function<void(ProviderState &, bool)> pick,
                 const char *on = "On", const char *off = "Off") {
        Item &i = choice(id, label, { off, on }, now ? 1 : 0, standard,
                         [pick](ProviderState &s, int k) { pick(s, k == 1); }, Widget::Toggle);
        i.v.on = now;
        return i;
    }
    /* words: a value as the player reads it. */
    Item &slider(int id, const char *label, double now, double lo, double hi, double step, double standard, const char *unit,
                 const std::function<std::string(double)> &words, std::function<void(ProviderState &, double)> slide) {
        Item &i = add(id, Widget::Slider, label);
        const auto part = [&](double x) { return static_cast<float>(std::max(0.0, std::min(1.0, (x - lo) / (hi - lo)))); };
        i.v.number = now; i.v.lo = lo; i.v.hi = hi; i.v.step = step; i.v.standard_number = standard;
        i.v.fraction = part(now); i.v.standard_fraction = part(standard);
        i.v.unit = unit; i.v.value = words(now); i.v.lo_text = words(lo); i.v.hi_text = words(hi); i.v.standard_text = words(standard);
        if (std::fabs(now - standard) > step * 0.02) i.v.flags |= kChanged;
        i.grain = step / 5;
        i.slide = std::move(slide);
        return i;
    }
    Item &action(int id, const char *label, std::string value, std::function<void(ProviderState &, uint32_t)> run) {
        Item &i = add(id, Widget::Action, label);
        i.v.value = std::move(value);
        i.run = std::move(run);
        return i;
    }
    const Item *find(int id) const { for (const Item &i : item) if (i.v.id == id) return &i; return nullptr; }
};

std::string percent(double v) { char b[24]; std::snprintf(b, sizeof(b), "%.0f %%", v); return b; }

struct AudioDeviceEntry {
    std::string id;
    std::string name;
};

struct BuiltinPadSlot {
    bool connected = false;
    uint32_t instance_id = 0;
    char name[64]{};
    char guid[TK_SETTINGS_GUID_MAX]{};
    uint32_t buttons_held = 0;
    int16_t lx = 0;
    int16_t ly = 0;
    int16_t lt = 0;
    int16_t rt = 0;
    bool lt_digital = false;
    bool rt_digital = false;
    uint8_t stick_dpad_mask = 0;
};

struct ProviderState {
    std::recursive_mutex mu;

    /* Host & SDL handles */
    const PsxMenuHost *host = nullptr;
    void *sdl_window = nullptr;
    void *placed_window = nullptr;      /* the window that already stands where the settings want it */
    void *gl_context = nullptr;
    bool attached = false;

    /* Runtime hooks */
    TkMenuRuntimeHooks hooks{};
    bool has_hooks = false;
    std::string settings_path;

    /* Core subsystems */
    TkSettings settings{};
    TkDisplayPreview preview{};
    TkCursorController cursor{};
    TkWindowManager window_mgr{};
    TkHotkeyContext hotkey{};

    /* Menu open / safe-boundary pause / restart state */
    std::atomic<bool> open{ false };           /* read without the lock by tk_menu_provider_is_open() */
    bool paused_by_menu = false;               /* the game stands behind the menu ... */
    bool over_game = false;                    /* ... or goes on, online */
    bool focus_paused = false;
    bool open_queued = false;
    uint32_t queued_initiator = TK_DEVICE_ID_NONE;
    unsigned pending_restart_bits = 0;
    bool session_restart_pending = false;
    PsxHostVideoSettings host_video{};
    bool has_host_video = false;
    bool host_fullscreen_pending = false;
    int32_t host_fullscreen_wanted = 0;

    /* Navigation & interaction state */
    TkSettingPage page = TK_PAGE_VIDEO;
    int focus_id[TK_PAGE_COUNT + 1]{};         /* the chosen row of every page and of the save panel, */
    int focus_at[TK_PAGE_COUNT + 1]{};         /* and where it stood, for a row that has gone */
    bool save_load_panel_mode = false;
    uint32_t selected_seat = 0;
    bool show_live_input_test = false; /* Toggled cleanly on demand via Y / Triangle */
    Ask ask;
    enum Catching { CATCH_NOTHING, CATCH_BUTTON, CATCH_SWITCH_KEY } catching = CATCH_NOTHING;
    int catch_button = 0;                      /* TkPs1Button */
    bool catch_pad = true, catch_key = true;
    double catch_left_sec = 0.0;
    bool quick_switch_key_held = false;
    TkThemePromptStyle last_auto_prompt = TK_THEME_PROMPT_XBOX;

    /* One step back after a reset. */
    struct Undo { bool on = false; int row = 0; double left_sec = 0.0; TkSettings before{}; std::array<int, TK_SETTINGS_MAX_SEATS> layouts{-1, -1, -1, -1}; } undo;

    /* The settings file: written a little after the last change. */
    bool save_due = false;
    double save_left_sec = 0.0;
    int save_tries = 0;

    /* Controller analog & hold-to-repeat navigation state */
    int stick_nav_x = 0;
    int stick_nav_y = 0;
    bool lt_nav_held = false;
    bool rt_nav_held = false;
    /* The pad each of them belongs to, and the one the repeating direction does (keyboard and mouse: 0): only it lets go. */
    uint32_t stick_x_pad = 0, stick_y_pad = 0, lt_pad = 0, rt_pad = 0, repeat_pad = 0;
    int repeat_dx = 0;
    int repeat_dy = 0;
    double repeat_timer_sec = 0.0;
    double repeat_held_sec = 0.0;
    bool repeat_active = false;

    /* Status banner & non-blocking quick toast */
    Note status;
    double status_left_sec = 0.0;
    std::string toast_text;
    std::string layout_news;     /* the last message about the layout of the buttons */
    double toast_remaining_sec = 0.0;
    double toast_total_sec = 2.5;
    double toast_since = 0.0;

    /* Whether pictures still come (keep_pictures_coming_locked) */
    uint32_t pictures_seen = 0;
    int ticks_without = 0;
    double sec_without = 0.0;
    bool standing_still = false;

    /* What the picture gets (tk_menu_view.h) */
    Rows rows;                                 /* the present page */
    bool rows_stale = true, view_stale = true;
    bool quit_anyway = false;                  /* the question is about leaving without a save */
    bool leaving = false;                      /* the player has chosen to quit: closing the window asks no more */
    double view_age_sec = 0.0;
    unsigned view_serial = 0;
    Phase phase = Phase::Closed;
    double phase_age_sec = 0.0;
    double phase_since = 0.0, page_since = 0.0, selected_since = 0.0, moved_since = 0.0, refused_since = 0.0;
    int page_dir = 0, moved_row = 0, moved_dir = 0, refused_row = 0;
    bool follow = true;
    float wheel = 0.0f;
    TkMenuVideoInfo video{};
    bool has_video = false;
    double video_age_sec = 0.0;

    /* Audio output devices cache */
    std::vector<AudioDeviceEntry> audio_devices;

    /* Built-in SDL3 gamepad tracking (when external Controls hook is NULL) */
    BuiltinPadSlot builtin_pads[TK_SETTINGS_MAX_SEATS]{};
    double identify_rumble_remaining_sec = 0.0;
    uint32_t identify_rumble_device_id = 0;

    /* Monotonic timing */
    bool has_last_tick_tp = false;
    std::chrono::steady_clock::time_point last_tick_tp{};

    /* The mouse: the picture says what lies under it, the tick does what that means. */
    unsigned pointer_serial = 1, hover_serial = 1;     /* another number whenever something else may lie under it */
    bool mouse_down = false;
    struct Press { bool on = false; unsigned serial = 0; double age_sec = 0.0; } press;
    int grab_row = 0;                                  /* a slider that is held */
    bool grab_ends = false;
    double grab_end_sec = 0.0, drag_sound_at = 0.0;
    unsigned grab_end_serial = 0;
    std::string trial_text;                            /* what the 15 seconds are about */

};

ProviderState &state() {
    static ProviderState s;
    return s;
}

/* ---- Helpers ---- */

double tk_now_sec() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/* The model travels to the drawing under its own small lock, so that a picture never waits for the menu. */
struct ViewStore {
    std::mutex mu;
    std::shared_ptr<const Model> model = std::make_shared<Model>();
    TkResolvedViewport viewport{};                     /* the part of the frame buffer that is on the monitor */
    unsigned pointer_serial = 0;                       /* the pointer's place in `model` */
    unsigned drawn_serial = 0;                         /* and in the one the drawing took last */
    struct { Hit kind = Hit::None; int row = 0, option = 0; float fraction = 0; unsigned serial = 0; } hit;
};
ViewStore &view_store() {
    static ViewStore v;
    return v;
}
std::atomic<const Renderer *> g_renderer{ nullptr };

/* What the drawing measures and the tick wants to know. */
struct PictureClock {
    std::atomic<float> fps{ 60.0f }, ms{ 16.67f }, worst_ms{ 16.67f };
    std::atomic<int> w{ 0 }, h{ 0 };
};
PictureClock &picture_clock() {
    static PictureClock c;
    return c;
}

void touch_locked(ProviderState &s) { s.rows_stale = true; s.view_stale = true; }

void sound_locked(const ProviderState &s, TkMenuSound id) {
    if (s.settings.audio.menu_sounds) tk_menu_sound_play(id);
}

void sound_volume_locked(const ProviderState &s) {
    tk_menu_sound_gain(s.settings.audio.mute ? 0.0f : static_cast<float>(s.settings.audio.master_volume) / 100.0f);
}

void clear_nav_repeat_locked(ProviderState &s) {
    s.repeat_pad = 0;
    s.repeat_dx = 0;
    s.repeat_dy = 0;
    s.repeat_timer_sec = 0.0;
    s.repeat_held_sec = 0.0;
    s.repeat_active = false;
}

void set_nav_repeat_locked(ProviderState &s, int dx, int dy, uint32_t pad = 0u) {
    if (s.repeat_dx == dx && s.repeat_dy == dy && s.repeat_pad == pad) return;
    clear_nav_repeat_locked(s);
    s.repeat_pad = pad;
    s.repeat_dx = dx;
    s.repeat_dy = dy;
}

/* Lost focus can swallow every release. Unplugging a pad only loses its own. */
void release_navigation_locked(ProviderState &s, uint32_t pad = 0u) {
    if (!pad || s.repeat_pad == pad) clear_nav_repeat_locked(s);
    if (!pad || s.stick_x_pad == pad) s.stick_nav_x = 0;
    if (!pad || s.stick_y_pad == pad) s.stick_nav_y = 0;
    if (!pad || s.lt_pad == pad) s.lt_nav_held = false;
    if (!pad || s.rt_pad == pad) s.rt_nav_held = false;
}

/* A line that says what happened, and goes away again. */
void set_status_locked(ProviderState &s, const char *msg, bool is_warn = false) {
    s.status.text = msg ? msg : "";
    s.status.tone = is_warn ? Tone::Warn : Tone::Plain;
    s.status_left_sec = s.status.text.empty() ? 0.0 : is_warn ? 7.0 : 4.0;
    s.status.since = tk_now_sec();
    s.status.until = s.status.since + s.status_left_sec;
    s.view_stale = true;
}

void set_toast_locked(ProviderState &s, const char *msg, double duration_sec) {
    s.view_stale = true;
    if (!msg || !msg[0]) {
        s.toast_text.clear();
        s.toast_remaining_sec = 0.0;
        return;
    }
    const double dur = (duration_sec > 0.2 && std::isfinite(duration_sec)) ? duration_sec : 2.5;
    s.toast_text = msg;
    s.toast_total_sec = dur;
    s.toast_remaining_sec = dur;
    s.toast_since = tk_now_sec();
}

/* A press that cannot do anything says so. */
void refuse_locked(ProviderState &s, int row_id, const char *why) {
    s.refused_row = row_id;
    s.refused_since = tk_now_sec();
    s.view_stale = true;
    if (why && why[0]) set_status_locked(s, why, true);
    sound_locked(s, TK_MENU_SND_REFUSE);
}

/* What belongs to the drawing alone. */
struct Picture {
    void *window = nullptr, *context = nullptr;        /* set before the first picture, cleared after the last */
    bool attached = false;
    std::string assets;
    const Renderer *renderer = nullptr, *refused = nullptr;     /* the one that is open; the one that could not be */
    std::chrono::steady_clock::time_point last{};
    bool has_last = false;
    double ring_ms[120]{}, smooth_ms = 16.67;
    size_t ring_at = 0, ring_n = 0;
    std::atomic<uint32_t> drawn{ 0 };                  /* pictures so far */
    std::atomic<bool> covered{ false };                /* the last one has the menu or a message in it */
    std::mutex shot_mu;
    std::string shot_path;                             /* tk_settings_menu shot: the next finished picture goes there */
#if defined(TK_MP_HAS_IMGUI)
    ImGuiContext *imgui = nullptr;
    bool gl_ready = false;
    ImFont *font_title = nullptr;
    ImFont *font_body = nullptr;
    ImFont *font_body_bold = nullptr;
    ImFont *font_caption = nullptr;
    ImFont *font_caption_bold = nullptr;
    int loaded_body_px = 0;
    bool fonts_loaded = false;
    std::string cap[2];                                /* the buttons beside the tabs */
    int place = -1;                                    /* what the scrolling belongs to */
    double opened = 0.0;
    float scroll = 0.0f, scroll_to = 0.0f, wheel = 0.0f;
#endif
};
Picture &picture() {
    static Picture p;
    return p;
}

void sync_pc_save_settings_locked(const ProviderState &s) {
    tk_pc_save_set_enabled(s.settings.system.native_pc_saves);
    tk_pc_save_set_auto_save(s.settings.system.auto_save);
    (void)tk_pc_save_set_active_slot(s.settings.system.active_save_slot);
}

bool is_netplay_locked(const ProviderState &s) {
    return s.host && s.host->netplay_active && s.host->netplay_active() != 0;
}

bool has_session_locked(const ProviderState &s) {
    return s.host && s.host->session_get && s.host->session_set && s.host->session_enabled;
}

TkSettingContext current_context_locked(const ProviderState &s) {
    if (s.has_hooks) return s.hooks.context;
    return TK_CONTEXT_RUNTIME_GAME;
}

int32_t max_gpu_scale_locked(const ProviderState &s) {
    if (s.has_hooks && s.hooks.max_gpu_internal_scale >= 1 &&
        s.hooks.max_gpu_internal_scale <= 8) {
        return s.hooks.max_gpu_internal_scale;
    }
    return 8;
}

/* What Effects Quality sets together. Everything else on the page stays as the player has it. */
struct Fx {
    int light, contact, reflect, fog, bloom, sharpen;
    bool operator==(const Fx &o) const {
        return light == o.light && contact == o.contact && reflect == o.reflect && fog == o.fog && bloom == o.bloom && sharpen == o.sharpen;
    }
};
constexpr Fx kFxPresets[] = {
    { TK_DYN_LIGHT_OFF,         TK_AO_OFF,    TK_REFL_OFF,       TK_VOL_FOG_OFF,          0,  0 },
    { TK_DYN_LIGHT_ENHANCED,    TK_AO_MEDIUM, TK_REFL_WET_SHEEN, TK_VOL_FOG_SUBTLE,      25, 35 },
    { TK_DYN_LIGHT_NEXTGEN_PBR, TK_AO_HIGH,   TK_REFL_SSR_FULL,  TK_VOL_FOG_ATMOSPHERIC, 40, 35 },
    { TK_DYN_LIGHT_NEXTGEN_PBR, TK_AO_ULTRA,  TK_REFL_SSR_FULL,  TK_VOL_FOG_ATMOSPHERIC, 40, 35 },   /* the defaults */
};
constexpr int kFxCustom = 4, kFxStandard = 3;

Fx fx_of(const TkGraphicsSettings &g) {
    return { static_cast<int>(g.dynamic_lighting), static_cast<int>(g.ambient_occlusion), static_cast<int>(g.reflections),
             static_cast<int>(g.volumetric_fog), g.bloom_intensity, g.sharpening };
}
void fx_put(TkGraphicsSettings &g, const Fx &f) {
    g.dynamic_lighting = static_cast<TkDynamicLightingMode>(f.light);
    g.ambient_occlusion = static_cast<TkAoQuality>(f.contact);
    g.reflections = static_cast<TkReflectionsMode>(f.reflect);
    g.volumetric_fog = static_cast<TkVolumetricFogMode>(f.fog);
    g.bloom_intensity = f.bloom;
    g.sharpening = f.sharpen;
}
int fx_level(const TkGraphicsSettings &g) {
    const Fx now = fx_of(g);
    for (int i = 0; i < kFxCustom; ++i) if (now == kFxPresets[i]) return i;
    return kFxCustom;
}
/* The player's own mix, kept in the settings file while a preset is on. */
bool fx_kept(const TkGraphicsSettings &g, Fx *out) {
    Fx f{};
    if (std::sscanf(g.custom_effects, "%d,%d,%d,%d,%d,%d", &f.light, &f.contact, &f.reflect, &f.fog, &f.bloom, &f.sharpen) != 6) return false;
    if (f.light < 0 || f.light > 2 || f.contact < 0 || f.contact > 3 || f.reflect < 0 || f.reflect > 2 || f.fog < 0 || f.fog > 2 ||
        f.bloom < 0 || f.bloom > 100 || f.sharpen < 0 || f.sharpen > 100) return false;
    if (out) *out = f;
    return true;
}
void fx_choose(TkGraphicsSettings &g, int level) {
    if (level == fx_level(g)) return;
    if (level == kFxCustom) {
        Fx own{};
        if (fx_kept(g, &own)) fx_put(g, own);
        return;
    }
    if (fx_level(g) == kFxCustom) {
        const Fx own = fx_of(g);
        std::snprintf(g.custom_effects, sizeof(g.custom_effects), "%d,%d,%d,%d,%d,%d",
                      own.light, own.contact, own.reflect, own.fog, own.bloom, own.sharpen);
    }
    fx_put(g, kFxPresets[level]);
}
/* Colour grade and bloom need one of the light effects at work (tk_nextgen_gfx.cpp, the post chain). */
bool fx_any(const TkGraphicsSettings &g) {
    return g.path_tracing || g.dynamic_lighting != TK_DYN_LIGHT_OFF || g.ambient_occlusion != TK_AO_OFF ||
           g.reflections != TK_REFL_OFF || g.volumetric_fog != TK_VOL_FOG_OFF || g.bloom_intensity > 0;
}

/* Builds the effective runtime settings snapshot:
 *  - Original: authentic native PS1 graphics (1x, Nearest, AA Off, PGXP Off,
 *    PS1 Dithering On, all Remaster post-FX Off) while preserving the player's
 *    saved Remaster preferences inside s.settings.graphics!
 *  - Remaster: applies the player's customized Remaster enhancements. */
TkSettings build_effective_settings_locked(const ProviderState &s) {
    TkSettings eff = s.settings;
    if (eff.presentation == TK_PRESENTATION_ORIGINAL) {
        eff.graphics.internal_scale        = 1;
        eff.graphics.texture_filter        = TK_TEX_FILTER_NEAREST;
        eff.graphics.anisotropic_filtering = 1;
        eff.graphics.anti_aliasing         = TK_AA_OFF;
        eff.graphics.pgxp_stabilize        = false;
        eff.graphics.perspective_correct   = false;
        eff.graphics.pgxp_depth_buffer     = false;
        eff.graphics.dithering             = true;
        eff.graphics.upscaler              = TK_UPSCALER_OFF;
        eff.graphics.sharpening            = 0;
        eff.graphics.ambient_occlusion     = TK_AO_OFF;
        eff.graphics.dynamic_lighting      = TK_DYN_LIGHT_OFF;
        eff.graphics.path_tracing          = false;
        /* graphics.gore passes through: the title hides it in this presentation and
         * needs to tell that apart from the player choosing Original gore. */
        eff.graphics.reflections           = TK_REFL_OFF;
        eff.graphics.volumetric_fog        = TK_VOL_FOG_OFF;
        eff.graphics.bloom_intensity       = 0;
        eff.graphics.tonemap_mode          = TK_TONEMAP_NEUTRAL_PBR;
        eff.graphics.film_filter           = TK_FILM_NEAREST;
        eff.graphics.hd_pack_enabled       = false;
    } else {
        /* Remaster always outputs clean true-color shading: never allow PS1
         * 15-bit ordered dithering even if an older profile settings.toml had it on. */
        eff.graphics.dithering             = false;
    }
    return eff;
}

TkThemePromptStyle resolve_prompt_style_locked(const ProviderState &s) {
    switch (s.settings.controls.prompt_set) {
    case TK_PROMPT_XBOX:        return TK_THEME_PROMPT_XBOX;
    case TK_PROMPT_PLAYSTATION: return TK_THEME_PROMPT_PLAYSTATION;
    case TK_PROMPT_NINTENDO:    return TK_THEME_PROMPT_NINTENDO;
    case TK_PROMPT_KEYBOARD:    return TK_THEME_PROMPT_KEYBOARD;
    case TK_PROMPT_AUTO:
    default:                    return s.last_auto_prompt;
    }
}

/* Frame Rate, Original first so that LEFT from it is Uncapped. */
struct RateChoice { TkMotionMode mode; const char *name; };
constexpr RateChoice kRates[] = {
    { TK_MOTION_ORIGINAL, "Original (PS1)" }, { TK_MOTION_FIXED_60, "60 FPS" },
    { TK_MOTION_FIXED_90, "90 FPS" }, { TK_MOTION_FIXED_120, "120 FPS" }, { TK_MOTION_FIXED_144, "144 FPS" },
    { TK_MOTION_FIXED_165, "165 FPS" }, { TK_MOTION_FIXED_240, "240 FPS" }, { TK_MOTION_CUSTOM, "Custom" },
    { TK_MOTION_UNCAPPED, "Uncapped" },
};
constexpr int kScales[] = { 1, 2, 3, 4, 5, 6, 8 };             /* what the renderer can draw with */
constexpr TkHudSafeWidth kBands[] = { TK_HUD_SAFE_4_3, TK_HUD_SAFE_16_9, TK_HUD_SAFE_21_9, TK_HUD_SAFE_FULL };
constexpr int kAniso[] = { 1, 2, 4, 8, 16 };
/* The buttons in the order a player thinks of them. */
constexpr int kButtonOrder[TK_PS1_BUTTON_COUNT] = {
    TK_BTN_CROSS, TK_BTN_CIRCLE, TK_BTN_SQUARE, TK_BTN_TRIANGLE, TK_BTN_L1, TK_BTN_R1, TK_BTN_L2, TK_BTN_R2,
    TK_BTN_UP, TK_BTN_DOWN, TK_BTN_LEFT, TK_BTN_RIGHT, TK_BTN_START, TK_BTN_SELECT, TK_BTN_L3, TK_BTN_R3,
};

template <size_t N, class T> int index_of(const T (&list)[N], T what) {
    for (size_t i = 0; i < N; ++i) if (list[i] == what) return static_cast<int>(i);
    return -1;
}

const char *lighting_path_label(TkMenuLightingPath path) {
    switch (path) {
    case TK_MENU_LIGHTING_ORIGINAL:       return "Original";
    case TK_MENU_LIGHTING_RASTER_SHADOWS: return "Raster Shadows";
    case TK_MENU_LIGHTING_HYBRID_RT:      return "Hybrid RT";
    case TK_MENU_LIGHTING_PATH_TRACED:    return "Path Traced";
    default:                              return "Original";
    }
}

TkMenuRemasterStatus query_remaster_status_locked(const ProviderState &s) {
    TkMenuRemasterStatus rs{};
    bool queried = false;
    if (s.has_hooks && s.hooks.get_remaster_status) {
        queried = s.hooks.get_remaster_status(s.hooks.user_data, &rs);
    }
    if (!queried) {
        rs = TkMenuRemasterStatus{};
        rs.active_lighting_path = (s.settings.presentation == TK_PRESENTATION_REMASTER)
                                      ? (s.settings.graphics.path_tracing
                                             ? TK_MENU_LIGHTING_PATH_TRACED
                                         : s.settings.graphics.dynamic_lighting == TK_DYN_LIGHT_NEXTGEN_PBR &&
                                               s.settings.graphics.pgxp_stabilize && s.settings.graphics.pgxp_depth_buffer
                                             ? TK_MENU_LIGHTING_HYBRID_RT
                                             : TK_MENU_LIGHTING_RASTER_SHADOWS)
                                      : TK_MENU_LIGHTING_ORIGINAL;
        rs.hdr_display_supported = false;
        rs.hdr10_supported = false;
        rs.scrgb_supported = false;
        rs.low_latency_available = false;
        rs.fallback_reason[0] = '\0';
    } else {
        rs.fallback_reason[sizeof(rs.fallback_reason) - 1u] = '\0';
        if (rs.hdr10_supported || rs.scrgb_supported) {
            rs.hdr_display_supported = true;
        } else if (rs.hdr_display_supported) {
            rs.hdr10_supported = true;
            rs.scrgb_supported = true;
        }
    }

    if (s.settings.presentation == TK_PRESENTATION_ORIGINAL) {
        rs.active_lighting_path = TK_MENU_LIGHTING_ORIGINAL;
        rs.fallback_reason[0] = '\0';
    }
    return rs;
}

std::string format_lighting_status_locked(const ProviderState &s, TkMenuLightingPath *out_path = nullptr) {
    const TkMenuRemasterStatus rs = query_remaster_status_locked(s);
    if (out_path) *out_path = rs.active_lighting_path;
    std::string val = lighting_path_label(rs.active_lighting_path);
    if (s.settings.presentation == TK_PRESENTATION_REMASTER && rs.fallback_reason[0] != '\0') {
        val += " (Fallback: ";
        val += rs.fallback_reason;
        val += ")";
    }
    return val;
}

/* The same in the words of the rows it stands beside. */
std::string lighting_words_locked(const ProviderState &s) {
    const TkMenuRemasterStatus rs = query_remaster_status_locked(s);
    if (rs.active_lighting_path == TK_MENU_LIGHTING_ORIGINAL) return "Original";
    if (rs.active_lighting_path == TK_MENU_LIGHTING_PATH_TRACED) return "Path Tracing";
    if (rs.active_lighting_path == TK_MENU_LIGHTING_HYBRID_RT) return "Full";
    const std::string plain = s.settings.graphics.dynamic_lighting == TK_DYN_LIGHT_OFF ? "Off" : "Simple";
    return rs.fallback_reason[0] ? plain + ": " + rs.fallback_reason : plain;
}

bool ascii_ieq(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        unsigned char ca = static_cast<unsigned char>(*a);
        unsigned char cb = static_cast<unsigned char>(*b);
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb + ('a' - 'A'));
        if (ca != cb) return false;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

#if defined(TK_MP_HAS_SDL3)
SDL_Scancode resolve_quick_switch_scancode(const char *key_name) {
    if (!key_name || !key_name[0] || ascii_ieq(key_name, "F1")) {
        return SDL_SCANCODE_UNKNOWN;
    }
    if (ascii_ieq(key_name, "F2"))  return SDL_SCANCODE_F2;
    if (ascii_ieq(key_name, "F3"))  return SDL_SCANCODE_F3;
    if (ascii_ieq(key_name, "F4"))  return SDL_SCANCODE_F4;
    if (ascii_ieq(key_name, "F5"))  return SDL_SCANCODE_F5;
    if (ascii_ieq(key_name, "F6"))  return SDL_SCANCODE_F6;
    if (ascii_ieq(key_name, "F7"))  return SDL_SCANCODE_F7;
    if (ascii_ieq(key_name, "F8"))  return SDL_SCANCODE_F8;
    if (ascii_ieq(key_name, "F9"))  return SDL_SCANCODE_F9;
    if (ascii_ieq(key_name, "F10")) return SDL_SCANCODE_F10;
    if (ascii_ieq(key_name, "F11")) return SDL_SCANCODE_F11;
    if (ascii_ieq(key_name, "F12")) return SDL_SCANCODE_F12;
    if (ascii_ieq(key_name, "Tab")) return SDL_SCANCODE_TAB;
    if (ascii_ieq(key_name, "Grave") || ascii_ieq(key_name, "`")) return SDL_SCANCODE_GRAVE;
    const SDL_Scancode sc = SDL_GetScancodeFromName(key_name);
    return (sc == SDL_SCANCODE_F1) ? SDL_SCANCODE_UNKNOWN : sc;
}

TkThemePromptStyle detect_gamepad_prompt_style(SDL_JoystickID which) {
    const SDL_GamepadType t = SDL_GetGamepadTypeForID(which);
    if (t == SDL_GAMEPAD_TYPE_PS3 || t == SDL_GAMEPAD_TYPE_PS4 || t == SDL_GAMEPAD_TYPE_PS5) {
        return TK_THEME_PROMPT_PLAYSTATION;
    }
    if (t == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO ||
        t == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT ||
        t == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT ||
        t == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR) {
        return TK_THEME_PROMPT_NINTENDO;
    }
    return TK_THEME_PROMPT_XBOX;
}
#endif

const char *pad_button_name(TkPadButton b) {
    switch (b) {
    case TK_PAD_BTN_SOUTH:          return "south";
    case TK_PAD_BTN_EAST:           return "east";
    case TK_PAD_BTN_WEST:           return "west";
    case TK_PAD_BTN_NORTH:          return "north";
    case TK_PAD_BTN_BACK:           return "back";
    case TK_PAD_BTN_GUIDE:          return "guide";
    case TK_PAD_BTN_START:          return "start";
    case TK_PAD_BTN_LEFT_STICK:     return "l3";
    case TK_PAD_BTN_RIGHT_STICK:    return "r3";
    case TK_PAD_BTN_LEFT_SHOULDER:  return "lb";
    case TK_PAD_BTN_RIGHT_SHOULDER: return "rb";
    case TK_PAD_BTN_DPAD_UP:        return "dpup";
    case TK_PAD_BTN_DPAD_DOWN:      return "dpdown";
    case TK_PAD_BTN_DPAD_LEFT:      return "dpleft";
    case TK_PAD_BTN_DPAD_RIGHT:     return "dpright";
    case TK_PAD_BTN_MISC1:          return "misc1";
    case TK_PAD_BTN_TOUCHPAD:       return "touchpad";
    default:
#if defined(TK_MP_HAS_SDL3)
        return SDL_GetGamepadStringForButton(static_cast<SDL_GamepadButton>(b));
#else
        return nullptr;
#endif
    }
}

uint32_t parse_alt_chord_single(const char *tok, size_t len) {
    if (!tok || len == 0u) return 0u;
    auto eq = [&](const char *lit) {
        return std::strlen(lit) == len && std::strncmp(tok, lit, len) == 0;
    };
    if (eq("back")) return TK_PAD_BTN_BIT(TK_PAD_BTN_BACK);
    if (eq("start")) return TK_PAD_BTN_BIT(TK_PAD_BTN_START);
    if (eq("misc1")) return TK_PAD_BTN_BIT(TK_PAD_BTN_MISC1);
    if (eq("guide")) return TK_PAD_BTN_BIT(TK_PAD_BTN_GUIDE);
    if (eq("lb")) return TK_PAD_BTN_BIT(TK_PAD_BTN_LEFT_SHOULDER);
    if (eq("rb")) return TK_PAD_BTN_BIT(TK_PAD_BTN_RIGHT_SHOULDER);
    if (eq("l3")) return TK_PAD_BTN_BIT(TK_PAD_BTN_LEFT_STICK);
    if (eq("r3")) return TK_PAD_BTN_BIT(TK_PAD_BTN_RIGHT_STICK);
    if (eq("touchpad")) return TK_PAD_BTN_BIT(TK_PAD_BTN_TOUCHPAD);
    return 0u;
}

uint32_t parse_alt_chord_button_mask(const char *token) {
    if (!token || !token[0]) return 0u;
    uint32_t mask = 0u;
    const char *p = token;
    while (*p) {
        while (*p == '+' || *p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        const char *q = p;
        while (*q && *q != '+' && *q != ' ' && *q != '\t') ++q;
        const uint32_t bit = parse_alt_chord_single(p, static_cast<size_t>(q - p));
        if (bit == 0u) return 0u;
        mask |= bit;
        p = q;
    }
    return mask;
}

/* ---- Host fullscreen bridge (keeps main.cpp's s_window_fullscreen authoritative) ---- */

bool host_bridge_set_fullscreen(void *, int32_t mode) {
    ProviderState &s = state();
    if (!s.host || !s.host->video_apply) return false;
    PsxHostVideoSettings next = s.host_video;
    if (s.host->video_get) s.host->video_get(&next);
    const int32_t wanted = (mode != 0) ? 1 : 0;
    next.fullscreen = wanted;
    s.host_video = next;
    s.has_host_video = true;
    s.host_fullscreen_pending = true;
    s.host_fullscreen_wanted = wanted;
    (void)s.host->video_apply(&next);
    return true;
}

int32_t host_bridge_get_fullscreen(void *) {
    ProviderState &s = state();
    if (!s.host) return 0;
    if (s.host->video_get) {
        PsxHostVideoSettings cur{};
        s.host->video_get(&cur);
        s.host_video = cur;
        s.has_host_video = true;
        if (s.host_fullscreen_pending) {
            if (cur.fullscreen == s.host_fullscreen_wanted) {
                s.host_fullscreen_pending = false;
                return cur.fullscreen;
            }
            return s.host_fullscreen_wanted;
        }
        return cur.fullscreen;
    }
    return s.has_host_video ? s.host_video.fullscreen : 0;
}

/* ---- Audio device & rumble helpers (main thread only) ---- */

void refresh_audio_devices_locked(ProviderState &s) {
    s.audio_devices.clear();
    s.audio_devices.push_back({ "", "System Default" });
#if defined(TK_MP_HAS_SDL3)
    int count = 0;
    SDL_AudioDeviceID *devs = SDL_GetAudioPlaybackDevices(&count);
    if (devs) {
        for (int i = 0; i < count; ++i) {
            const char *name = SDL_GetAudioDeviceName(devs[i]);
            if (name && name[0]) {
                s.audio_devices.push_back({ name, name });
            }
        }
        SDL_free(devs);
    }
#endif
}

void zero_all_rumble_locked(ProviderState &s) {
    s.identify_rumble_remaining_sec = 0.0;
    s.identify_rumble_device_id = 0;
    if (s.has_hooks && s.hooks.on_zero_all_rumble) {
        s.hooks.on_zero_all_rumble(s.hooks.user_data);
    }
#if defined(TK_MP_HAS_SDL3)
    int count = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&count);
    if (ids) {
        for (int i = 0; i < count; ++i) {
            SDL_Gamepad *gp = SDL_GetGamepadFromID(ids[i]);
            if (gp) {
                (void)SDL_RumbleGamepad(gp, 0, 0, 0);
            }
        }
        SDL_free(ids);
    }
#endif
}

void pulse_pad_rumble_locked(ProviderState &s, uint32_t instance_id, uint32_t duration_ms) {
    if (instance_id == 0) return;
#if defined(TK_MP_HAS_SDL3)
    SDL_Gamepad *gp = SDL_GetGamepadFromID(static_cast<SDL_JoystickID>(instance_id));
    if (gp) {
        const uint16_t mag = static_cast<uint16_t>(
            std::max(0, std::min(100, s.settings.controls.seats[s.selected_seat].rumble_strength)) * 655);
        (void)SDL_RumbleGamepad(gp, mag ? mag : 32000, mag ? mag : 32000, duration_ms);
        s.identify_rumble_device_id = instance_id;
        s.identify_rumble_remaining_sec = static_cast<double>(duration_ms) / 1000.0;
    }
#else
    (void)s;
    (void)duration_ms;
#endif
}

void refresh_builtin_pads_locked(ProviderState &s) {
#if defined(TK_MP_HAS_SDL3)
    int count = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&count);
    for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) {
        BuiltinPadSlot &slot = s.builtin_pads[i];
        if (!slot.connected) continue;
        bool still_present = false;
        if (ids) {
            for (int k = 0; k < count; ++k) {
                if (static_cast<uint32_t>(ids[k]) == slot.instance_id) {
                    still_present = true;
                    break;
                }
            }
        }
        if (!still_present) {
            slot.connected = false;
            slot.buttons_held = 0;
            slot.lx = slot.ly = slot.lt = slot.rt = 0;
            slot.lt_digital = slot.rt_digital = false;
            slot.stick_dpad_mask = 0;
        }
    }
    if (ids) {
        for (int k = 0; k < count; ++k) {
            const uint32_t id = static_cast<uint32_t>(ids[k]);
            bool already = false;
            for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) {
                if (s.builtin_pads[i].connected && s.builtin_pads[i].instance_id == id) {
                    already = true;
                    break;
                }
            }
            if (already) continue;
            for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) {
                if (!s.builtin_pads[i].connected) {
                    BuiltinPadSlot &slot = s.builtin_pads[i];
                    slot = BuiltinPadSlot{};
                    slot.connected = true;
                    slot.instance_id = id;
                    const char *name = SDL_GetGamepadNameForID(ids[k]);
                    std::snprintf(slot.name, sizeof(slot.name), "%s",
                                  (name && name[0]) ? name : "Gamepad");
                    SDL_GUID guid = SDL_GetGamepadGUIDForID(ids[k]);
                    SDL_GUIDToString(guid, slot.guid, sizeof(slot.guid));
                    break;
                }
            }
        }
        SDL_free(ids);
    }
#else
    (void)s;
#endif
}

TkMenuSeatStatus query_seat_status_locked(const ProviderState &s, uint32_t seat) {
    TkMenuSeatStatus st{};
    if (seat >= TK_SETTINGS_MAX_SEATS) seat = 0u;
    if (s.has_hooks && s.hooks.get_seat_status) {
        (void)s.hooks.get_seat_status(s.hooks.user_data, seat, &st);
    } else if (s.builtin_pads[seat].connected) {
        const BuiltinPadSlot &bp = s.builtin_pads[seat];
        st.occupied = true;
        st.device_id = bp.instance_id;
        std::snprintf(st.device_name, sizeof(st.device_name), "%s", bp.name);
        st.raw_buttons_held = bp.buttons_held;
        st.left_x = static_cast<float>(bp.lx) / 32767.0f;
        st.left_y = static_cast<float>(bp.ly) / 32767.0f;
        st.left_radius = std::sqrt(st.left_x * st.left_x + st.left_y * st.left_y);
        st.stick_dpad_mask = bp.stick_dpad_mask;
        st.lt_value = std::max(0.0f, static_cast<float>(bp.lt) / 32767.0f);
        st.rt_value = std::max(0.0f, static_cast<float>(bp.rt) / 32767.0f);
        st.lt_digital = bp.lt_digital;
        st.rt_digital = bp.rt_digital;
        st.mapped_ps1_word = 0xFFFFu;
    } else if (tk_settings_seat_keyboard(&s.settings.controls, seat)) {
        st.keyboard_active = true;
        std::snprintf(st.device_name, sizeof(st.device_name), "Keyboard");
    } else {
        std::snprintf(st.device_name, sizeof(st.device_name), "Empty");
    }
    return st;
}

/* ---- What a binding is called, and the button that stands for it ---- */

struct PadToken { const char *token; TkPhysicalPadControl control; const char *name[3]; };       /* Xbox, PlayStation, Nintendo */
constexpr PadToken kPadTokens[] = {
    { "south", TK_PHYS_PAD_SOUTH, { "A", "Cross", "B" } },         { "east", TK_PHYS_PAD_EAST, { "B", "Circle", "A" } },
    { "west", TK_PHYS_PAD_WEST, { "X", "Square", "Y" } },          { "north", TK_PHYS_PAD_NORTH, { "Y", "Triangle", "X" } },
    { "lb", TK_PHYS_PAD_LB, { "LB", "L1", "L" } },                 { "rb", TK_PHYS_PAD_RB, { "RB", "R1", "R" } },
    { "lt", TK_PHYS_PAD_LT, { "LT", "L2", "ZL" } },                { "rt", TK_PHYS_PAD_RT, { "RT", "R2", "ZR" } },
    { "start", TK_PHYS_PAD_MENU, { "Menu", "Options", "Plus" } },  { "back", TK_PHYS_PAD_VIEW, { "View", "Create", "Minus" } },
    { "l3", TK_PHYS_PAD_LS, { "LS", "L3", "LS" } },                { "r3", TK_PHYS_PAD_RS, { "RS", "R3", "RS" } },
    { "dpup", TK_PHYS_PAD_DPAD_UP, { "D-Pad Up", "D-Pad Up", "D-Pad Up" } },
    { "dpdown", TK_PHYS_PAD_DPAD_DOWN, { "D-Pad Down", "D-Pad Down", "D-Pad Down" } },
    { "dpleft", TK_PHYS_PAD_DPAD_LEFT, { "D-Pad Left", "D-Pad Left", "D-Pad Left" } },
    { "dpright", TK_PHYS_PAD_DPAD_RIGHT, { "D-Pad Right", "D-Pad Right", "D-Pad Right" } },
    { "guide", TK_PHYS_PAD_NONE, { "Guide", "PS", "Home" } },      { "misc1", TK_PHYS_PAD_NONE, { "Share", "Mute", "Capture" } },
    { "touchpad", TK_PHYS_PAD_NONE, { "Touchpad", "Touchpad", "Touchpad" } },
};
const PadToken *pad_token(const char *token) {
    for (const PadToken &t : kPadTokens) if (ascii_ieq(token, t.token)) return &t;
    return nullptr;
}
/* Which family of buttons a seat's pad has: 0 Xbox, 1 PlayStation, 2 Nintendo. */
int pad_family_locked(const ProviderState &s, uint32_t seat) {
    switch (s.settings.controls.prompt_set) {
    case TK_PROMPT_XBOX:        return 0;
    case TK_PROMPT_PLAYSTATION: return 1;
    case TK_PROMPT_NINTENDO:    return 2;
    default:                    break;
    }
    TkThemePromptStyle st = s.last_auto_prompt;
#if defined(TK_MP_HAS_SDL3)
    const uint32_t id = query_seat_status_locked(s, seat).device_id;
    if (id != TK_DEVICE_ID_NONE) st = detect_gamepad_prompt_style(static_cast<SDL_JoystickID>(id));
#else
    (void)seat;
#endif
    return st == TK_THEME_PROMPT_PLAYSTATION ? 1 : st == TK_THEME_PROMPT_NINTENDO ? 2 : 0;
}
std::string pad_words(const char *token, int family) {
    if (!token || !token[0]) return "";
    const PadToken *t = pad_token(token);
    return t ? t->name[family] : token;
}
std::string key_words(const char *name) {
    if (!name || !name[0]) return "";
    if (std::strcmp(name, "Return") == 0) return "Enter";
    if (std::strncmp(name, "Keypad ", 7) == 0) return std::string("Num ") + (name + 7);
    return name;
}
Prompt pad_prompt(const char *token, int family, bool contrast) {
    Prompt p;
    if (!token || !token[0]) return p;
    const PadToken *t = pad_token(token);
    if (t && t->control != TK_PHYS_PAD_NONE)
        p.cell = static_cast<int>(tk_prompt_glyph_for_pad_control(contrast ? TK_PROMPT_SET_HIGH_CONTRAST : static_cast<TkPromptAtlasSet>(family), t->control));
    else p.label = pad_words(token, family);
    return p;
}
Prompt key_prompt(int scancode) {
    Prompt p;
    if (scancode <= 0) return p;
    const int cell = static_cast<int>(tk_prompt_glyph_for_scancode(scancode));
    if (cell >= 0 && cell < TK_GLYPH_COUNT) { p.cell = cell; return p; }
    char cap[TK_PROMPT_KEY_NAME];
    p.label = tk_prompt_key_name(scancode, cap);
    return p;
}
/* The buttons of this menu, on the device it was used with last. */
Prompt menu_prompt(TkPromptHostButton b) {
    char label[TK_PROMPT_LABEL] = "";
    Prompt p;
    p.cell = tk_prompt_layer_host(b, label);
    if (p.cell < 0) p.label = label;
    return p;
}
bool has_prompt(const Prompt &p) { return p.cell >= 0 || !p.label.empty(); }

void used_device_locked(ProviderState &s, TkThemePromptStyle st) {
    if (s.last_auto_prompt != st) touch_locked(s);
    s.last_auto_prompt = st;
    tk_prompt_layer_host_used(st == TK_THEME_PROMPT_KEYBOARD ? TK_INPUT_DEVICE_KEYBOARD : st == TK_THEME_PROMPT_PLAYSTATION ? TK_INPUT_DEVICE_PLAYSTATION
                              : st == TK_THEME_PROMPT_NINTENDO ? TK_INPUT_DEVICE_NINTENDO : TK_INPUT_DEVICE_XBOX);
}

/* Who else has the pad button or the key of a game button: a sentence, or "". */
std::string shared_binding_locked(const TkSettings &set, uint32_t seat, int button, bool *pad_too = nullptr, bool *key_too = nullptr) {
    const TkSeatConfig &c = set.controls.seats[seat];
    const bool keyboard = tk_settings_seat_keyboard(&set.controls, seat);
    std::string words;
    for (int k = 0; k < static_cast<int>(TK_PS1_BUTTON_COUNT); ++k) {
        if (k == button) continue;
        const bool pad = c.pad_bindings[button][0] && ascii_ieq(c.pad_bindings[k], c.pad_bindings[button]);
        const bool key = keyboard && c.key_bindings[button][0] && ascii_ieq(c.key_bindings[k], c.key_bindings[button]);
        if (pad && pad_too) *pad_too = true;
        if (key && key_too) *key_too = true;
        if ((pad || key) && words.empty()) words = std::string("Also set for ") + tk_settings_ps1_button_name(static_cast<TkPs1Button>(k)) + ".";
    }
    if (!keyboard || !c.key_bindings[button][0]) return words;
    for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) {
        const TkSeatConfig &o = set.controls.seats[i];
        if (i == seat || !tk_settings_seat_keyboard(&set.controls, i)) continue;
        for (int k = 0; k < static_cast<int>(TK_PS1_BUTTON_COUNT); ++k) {
            if (!ascii_ieq(o.key_bindings[k], c.key_bindings[button])) continue;
            if (key_too) *key_too = true;
            if (words.empty()) words = "Player " + std::to_string(i + 1u) + " uses the key " + key_words(c.key_bindings[button]) + ", too.";
        }
    }
    return words;
}

/* ---- Safe-boundary check ---- */

bool is_safe_to_pause_locked(const ProviderState &s) {
    if (s.has_hooks && s.hooks.is_cd_load_busy &&
        s.hooks.is_cd_load_busy(s.hooks.user_data)) {
        return false;
    }
    if (s.has_hooks && s.hooks.is_memcard_write_busy &&
        s.hooks.is_memcard_write_busy(s.hooks.user_data)) {
        return false;
    }
    return true;
}

/* ---- Settings <-> Host synchronization ----
 * tell_*: one part of the program hears about its settings. apply_*: that, and everybody else, and the file. */

void notify_settings_applied_locked(const ProviderState &s) {
    if (s.has_hooks && s.hooks.on_settings_applied) {
        const TkSettings eff = build_effective_settings_locked(s);
        s.hooks.on_settings_applied(s.hooks.user_data, &eff);
    }
}

/* The settings file is written half a second after the last change, so that a held slider writes it once, */
constexpr double kSaveDelaySec = 0.5;
void save_committed_settings_locked(ProviderState &s) {
    touch_locked(s);
    s.save_due = !s.settings_path.empty();
    s.save_left_sec = kSaveDelaySec;
}
/* and at once when the menu closes, the window loses the focus or the program ends (last). Somebody else may be reading
 * the file just then, a virus scanner or a backup: it is tried again before anything is said. */
void flush_save_locked(ProviderState &s, bool last = false) {
    for (int i = 0; s.save_due; ++i) {
        TkSettingsIoResult res{};
        const bool done = tk_settings_save_committed(s.settings_path.c_str(), &s.settings, &s.preview, &res);
        if (!done && last && i < 5) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); continue; }
        if (!done && !last && ++s.save_tries < 5) { s.save_left_sec = 1.0; return; }
        s.save_due = false;
        s.save_tries = 0;
        if (!done) set_status_locked(s, "The settings file could not be written. What you changed lasts until you quit.", true);
    }
}
void applied_locked(ProviderState &s) {
    notify_settings_applied_locked(s);
    save_committed_settings_locked(s);
}

/* The picture's numbers, for the rows. They come from the thread that draws the game, so they are asked for seldom. */
void refresh_video_info_locked(ProviderState &s) {
    TkMenuVideoInfo v{};
    const bool known = s.has_hooks && s.hooks.get_video_info && s.hooks.get_video_info(s.hooks.user_data, &v);
    s.video_age_sec = 0.0;
    if (known == s.has_video && std::memcmp(&v, &s.video, sizeof(v)) == 0) return;
    s.video = v;
    s.has_video = known;
    touch_locked(s);
}

int scale_choice(int32_t scale) { return scale <= 1 ? 0 : scale <= 6 ? static_cast<int>(scale) - 1 : 6; }      /* 1-6 and 8 */
int edges_choice(TkAntiAliasing aa) { return aa == TK_AA_OFF ? 0 : aa == TK_AA_FXAA ? 1 : 2; }

void push_effective_graphics_session_locked(ProviderState &s) {
    if (!has_session_locked(s)) return;
    const TkSettings eff = build_effective_settings_locked(s);
    int rc1 = s.host->session_set(PSX_MENU_SESSION_INTERNAL_RESOLUTION, scale_choice(eff.graphics.internal_scale));
    int rc2 = s.host->session_set(PSX_MENU_SESSION_ANTIALIASING, edges_choice(eff.graphics.anti_aliasing));
    int rc3 = s.host->session_set(PSX_MENU_SESSION_DITHERING, eff.graphics.dithering ? 1 : 0);
    if (rc1 == PSX_MENU_SESSION_AT_RESTART ||
        rc2 == PSX_MENU_SESSION_AT_RESTART ||
        rc3 == PSX_MENU_SESSION_AT_RESTART) {
        s.session_restart_pending = true;
    }
}

/* starting: the host still shows its own defaults, not what the player chose. */
void sync_from_host_locked(ProviderState &s, bool starting = false) {
    if (!s.host) return;
    if (s.host->video_get) {
        s.host->video_get(&s.host_video);
        s.has_host_video = true;
        if (!starting) s.settings.display.window_mode =
            (s.host_video.fullscreen != 0) ? TK_WINDOW_BORDERLESS : TK_WINDOW_WINDOWED;
        if (!starting && s.settings.motion.motion_mode != TK_MOTION_UNCAPPED) {
            s.settings.motion.vsync = (s.host_video.vsync != 0);
        }
    }
    if (has_session_locked(s)) {
        int val = 0;
        if (!(s.has_hooks && s.hooks.title_mixes_audio) && !s.settings.audio.mute &&
            s.host->session_get(PSX_MENU_SESSION_VOLUME, &val)) {
            s.settings.audio.master_volume = std::max(0, std::min(100, val));
        }
        /* Only pull live graphics session state into s.settings.graphics while in
         * Remaster mode; in Original mode, native PS1 overrides are enforced
         * without clobbering the player's saved Remaster preferences. */
        if (s.settings.presentation == TK_PRESENTATION_REMASTER) {
            /* In an online match the host keeps what it began with, and is not asked. */
            if (!is_netplay_locked(s) && s.host->session_get(PSX_MENU_SESSION_INTERNAL_RESOLUTION, &val) && val >= 0 && val < 7) {
                s.settings.graphics.internal_scale = kScales[val];
            }
            if (s.host->session_get(PSX_MENU_SESSION_ANTIALIASING, &val)) {
                if (val == 0) {
                    s.settings.graphics.anti_aliasing = TK_AA_OFF;
                } else if (val == 1) {
                    s.settings.graphics.anti_aliasing = TK_AA_FXAA;
                } else if (s.settings.graphics.anti_aliasing != TK_AA_MSAA_4X) {
                    s.settings.graphics.anti_aliasing = TK_AA_MSAA_2X;
                }
            }
            /* Remaster never enables PS1 15-bit ordered dithering: never let a
             * host session default overwrite s.settings.graphics.dithering to true. */
            s.settings.graphics.dithering = false;
        }
    }
    tk_settings_clamp_gpu_limits(&s.settings, max_gpu_scale_locked(s));
    tk_cursor_set_mouse_ui_nav(&s.cursor, s.settings.controls.mouse_ui_nav);
    touch_locked(s);
}

void tell_video_locked(ProviderState &s) {
    if (!s.host || !s.host->video_apply) return;
    PsxHostVideoSettings next = s.host_video;
    if (s.host->video_get) s.host->video_get(&next);
    next.fullscreen = (s.settings.display.window_mode == TK_WINDOW_BORDERLESS) ? 1 : 0;
    next.vsync = tk_settings_effective_vsync(&s.settings) ? 1 : 0;
    s.host_video = next;
    s.has_host_video = true;
    const unsigned bits = s.host->video_apply(&next);
    if (bits & PSX_MENU_RESTART_AFTER_MATCH) {
        set_status_locked(s, "Applies after the match.");
    } else {
        s.pending_restart_bits |= bits & (PSX_VIDEO_RESTART_RENDERER |
                                          PSX_VIDEO_RESTART_RESOLUTION |
                                          PSX_VIDEO_RESTART_THREADS);
    }
}

void tell_audio_locked(ProviderState &s) {
    /* The engine applies host volume after the PCM hook. Writing the same
     * percentage to both stages would square the player's chosen gain. */
    if (!(s.has_hooks && s.hooks.title_mixes_audio) && has_session_locked(s)) {
        const int vol = s.settings.audio.mute ? 0 : s.settings.audio.master_volume;
        (void)s.host->session_set(PSX_MENU_SESSION_VOLUME, vol);
    }
    sound_volume_locked(s);
}

void tell_audio_device_locked(ProviderState &s) {
    if (s.has_hooks && s.hooks.on_audio_output_changed) {
        s.hooks.on_audio_output_changed(s.hooks.user_data, s.settings.audio.output_device_id);
    }
    if (s.open) (void)tk_menu_sound_open(s.settings.audio.output_device_id);
}

void tell_motion_locked(ProviderState &s) {
    tell_video_locked(s);
    if (s.has_hooks && s.hooks.on_motion_changed) {
        s.hooks.on_motion_changed(s.hooks.user_data, &s.settings.motion);
    }
}

void sync_alt_chords_locked(ProviderState &s) {
    for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) {
        const TkMenuSeatStatus st = query_seat_status_locked(s, i);
        const uint32_t dev_id = (st.occupied && st.device_id != 0u) ? st.device_id
                                                                    : (s.builtin_pads[i].connected ? s.builtin_pads[i].instance_id : 0u);
        if (dev_id == 0u) continue;
        const uint32_t mask = parse_alt_chord_button_mask(
            s.settings.controls.seats[i].alt_menu_chord_button);
        if (mask != 0u) {
            (void)tk_hotkey_set_device_alt_bind(&s.hotkey, dev_id, mask, false);
        } else {
            tk_hotkey_clear_device_alt_bind(&s.hotkey, dev_id);
        }
    }
}

/* bindings: buttons, keys or the seats' devices are others now, not only a strength or a threshold. */
void tell_controls_locked(ProviderState &s, bool bindings) {
    tk_cursor_set_mouse_ui_nav(&s.cursor, s.settings.controls.mouse_ui_nav);
    if (bindings) {
        sync_alt_chords_locked(s);
    }
    if (bindings && s.host && s.host->reload_bindings) {
        s.host->reload_bindings();
    }
    if (s.has_hooks && s.hooks.on_controls_changed) {
        s.hooks.on_controls_changed(s.hooks.user_data, &s.settings.controls);
    }
}

void tell_interface_locked(ProviderState &s) {
    if (s.has_hooks && s.hooks.on_interface_changed) {
        s.hooks.on_interface_changed(s.hooks.user_data, &s.settings.ui);
    }
}

void apply_display_live_locked(ProviderState &s) {
    (void)tk_window_apply_display_settings(&s.window_mgr, &s.settings.display);
    notify_settings_applied_locked(s);
    refresh_video_info_locked(s);
    touch_locked(s);
}

/* The engine opens its window at a size of its own, in the middle of the first monitor: put it where the player left it.
 * Once per window, as a match over the network attaches again to the same one. Hidden and capture windows stay. */
void place_window_locked(ProviderState &s) {
#if defined(TK_MP_HAS_SDL3)
    if (!s.sdl_window || s.placed_window == s.sdl_window) return;
    const SDL_WindowFlags f = SDL_GetWindowFlags(static_cast<SDL_Window *>(s.sdl_window));
    if ((f & SDL_WINDOW_HIDDEN) || !(f & (SDL_WINDOW_RESIZABLE | SDL_WINDOW_BORDERLESS))) return;
    s.placed_window = s.sdl_window;
    (void)tk_window_apply_display_settings(&s.window_mgr, &s.settings.display);
#else
    (void)s;
#endif
}

void apply_graphics_row_to_host_locked(ProviderState &s, int row_id) {
    if (has_session_locked(s) && s.settings.presentation == TK_PRESENTATION_REMASTER) {
        int rc = 1;
        if (row_id == ROW_VID_SCALE)
            rc = s.host->session_set(PSX_MENU_SESSION_INTERNAL_RESOLUTION, scale_choice(s.settings.graphics.internal_scale));
        else if (row_id == ROW_VID_EDGES)
            rc = s.host->session_set(PSX_MENU_SESSION_ANTIALIASING, edges_choice(s.settings.graphics.anti_aliasing));
        if (rc == PSX_MENU_SESSION_AT_RESTART) s.session_restart_pending = true;
        else if (rc == 0 && is_netplay_locked(s)) set_status_locked(s, "Not during an online match.", true);
    }
    applied_locked(s);
    if (row_id == ROW_VID_SCALE || row_id == ROW_VID_HD || row_id == ROW_VID_PATH || row_id == ROW_VID_PRESET || row_id == ROW_VID_LIGHT ||
        row_id == ROW_VID_UPSCALER || row_id == ROW_VID_UPQUALITY ||
        row_id == ROW_VID_GEOMETRY) refresh_video_info_locked(s);
}

void apply_audio_to_host_locked(ProviderState &s) { tell_audio_locked(s); applied_locked(s); }
void apply_motion_to_host_locked(ProviderState &s) { tell_motion_locked(s); applied_locked(s); }
void apply_controls_to_host_locked(ProviderState &s, bool bindings = true) { tell_controls_locked(s, bindings); applied_locked(s); }
void apply_interface_to_host_locked(ProviderState &s) { tell_interface_locked(s); applied_locked(s); }

TkPresentationChoice set_presentation_locked(ProviderState &s, TkPresentationChoice next_pres) {
    s.settings.presentation = (next_pres == TK_PRESENTATION_REMASTER) ? TK_PRESENTATION_REMASTER : TK_PRESENTATION_ORIGINAL;
    push_effective_graphics_session_locked(s);
    save_committed_settings_locked(s);
    if (s.has_hooks && s.hooks.on_quick_switch_presentation) {
        s.hooks.on_quick_switch_presentation(s.hooks.user_data, s.settings.presentation);
    }
    notify_settings_applied_locked(s);
    refresh_video_info_locked(s);
    ++s.pointer_serial;                         /* other rows lie under the mouse now */
    return s.settings.presentation;
}

TkPresentationChoice quick_switch_presentation_locked(ProviderState &s) {
    return set_presentation_locked(s, tk_presentation_toggle(s.settings.presentation));
}

/* Makes `next` the settings and tells everybody whose part of them changed. Without `window` the monitor, the window
 * and the aspect ratio stay as they are: those want the 15 seconds. */
void put_settings_locked(ProviderState &s, TkSettings next, bool window) {
    const TkSettings was = s.settings;
    if (!window) {
        const TkDisplaySettings d = next.display;
        next.display = was.display;
        next.display.hud_safe_width = d.hud_safe_width; next.display.hud_inset = d.hud_inset;
        next.display.brightness = d.brightness; next.display.gamma = d.gamma; next.display.ui_scale = d.ui_scale;
    }
    tk_settings_clamp_gpu_limits(&next, max_gpu_scale_locked(s));
    s.settings = next;
    const auto differs = [](const auto &a, const auto &b) { return std::memcmp(&a, &b, sizeof(a)) != 0; };
    if (differs(was.system, next.system)) sync_pc_save_settings_locked(s);
    if (was.presentation != next.presentation || differs(was.graphics, next.graphics)) push_effective_graphics_session_locked(s);
    if (was.presentation != next.presentation && s.has_hooks && s.hooks.on_quick_switch_presentation)
        s.hooks.on_quick_switch_presentation(s.hooks.user_data, next.presentation);
    if (window && differs(was.display, next.display)) (void)tk_window_apply_display_settings(&s.window_mgr, &s.settings.display);
    if (differs(was.motion, next.motion)) tell_motion_locked(s);
    if (std::strcmp(was.audio.output_device_id, next.audio.output_device_id) != 0) tell_audio_device_locked(s);
    if (differs(was.audio, next.audio)) tell_audio_locked(s);
    if (differs(was.controls, next.controls)) tell_controls_locked(s, true);
    if (differs(was.ui, next.ui)) tell_interface_locked(s);
    applied_locked(s);
    refresh_video_info_locked(s);
}

/* ---- What the presses do: further down, after the rows that name them ---- */
bool begin_display_preview_locked(ProviderState &s, const TkDisplaySettings &candidate);
void set_audio_device_locked(ProviderState &s, const char *id);
TkSeatConfig &seat_config(ProviderState &s);
void select_seat_locked(ProviderState &s, int seat);
void identify_seat_locked(ProviderState &s);
void swap_seats_locked(ProviderState &s);
void catch_binding_locked(ProviderState &s, int button, bool pad, bool key);
void catch_switch_key_locked(ProviderState &s);
void select_save_slot_locked(ProviderState &s, int slot);
void save_game_locked(ProviderState &s);
void load_game_locked(ProviderState &s);
void delete_slot_locked(ProviderState &s);
void card_action_locked(ProviderState &s, int slot, bool format);
void reset_page_locked(ProviderState &s, int page);
void reset_all_locked(ProviderState &s);
void restart_game_locked(ProviderState &s, uint32_t device);
void quit_game_locked(ProviderState &s, uint32_t device, bool save_checked = false, TkPcSaveResult checked_res = TK_PC_SAVE_OK);
void ask_locked(ProviderState &s, const Item &item);
int row_at_locked(ProviderState &s, int id);
void close_menu_now_locked(ProviderState &s, TkMenuCloseReason reason, uint32_t closing_device_id);
Rows page_rows_locked(const ProviderState &s, const TkSettings &set, int page, bool whole);
constexpr int kResetRow[TK_PAGE_COUNT] = { ROW_VID_RESET, ROW_AUD_RESET, ROW_CTL_RESET, ROW_SYS_RESET_PAGE, ROW_CHT_RESET };

/* ---- The rows of a page ----
 * `set` is what the values are read from: the settings as they are, or as they would be (that is how a
 * reset can say beforehand what it changes). What a row does, it does to the ProviderState it is handed. */

const TkSettings &standard_settings() {
    static const TkSettings d = [] { TkSettings x{}; tk_settings_init_defaults(&x); return x; }();
    return d;
}

template <class F> std::function<void(ProviderState &, int)> graphics_option(int id, F put) {
    return [id, put](ProviderState &s, int i) { put(s.settings.graphics, i); apply_graphics_row_to_host_locked(s, id); };
}
template <class F> std::function<void(ProviderState &, bool)> graphics_switch(int id, F put) {
    return [id, put](ProviderState &s, bool on) { put(s.settings.graphics, on); apply_graphics_row_to_host_locked(s, id); };
}
template <class F> std::function<void(ProviderState &, int)> tried_option(F put) {
    return [put](ProviderState &s, int i) { TkDisplaySettings d = s.settings.display; put(d, i); (void)begin_display_preview_locked(s, d); };
}
template <class F> std::function<void(ProviderState &, double)> display_number(F put) {
    return [put](ProviderState &s, double v) { put(s.settings.display, static_cast<float>(v)); applied_locked(s); };
}

/* Width over height of the picture in the window. */
double picture_aspect(const TkDisplaySettings &d, const TkMenuVideoInfo &v) {
    switch (d.aspect_mode) {
    case TK_ASPECT_16_9: return 16.0 / 9.0;
    case TK_ASPECT_21_9: return 64.0 / 27.0;
    case TK_ASPECT_32_9: return 32.0 / 9.0;
    case TK_ASPECT_FIT:  return v.window_h > 0 ? std::max(4.0 / 3.0, static_cast<double>(v.window_w) / v.window_h) : 16.0 / 9.0;
    default:             return 4.0 / 3.0;
    }
}

void video_rows_locked(const ProviderState &s, const TkSettings &set, Rows &r) {
    const TkSettings &def = standard_settings();
    const TkGraphicsSettings &g = set.graphics, &g0 = def.graphics;
    const TkDisplaySettings &d = set.display, &d0 = def.display;
    const TkMenuRemasterStatus rs = query_remaster_status_locked(s);
    const TkMenuVideoInfo &v = s.video;
    const bool remaster = set.presentation == TK_PRESENTATION_REMASTER, traced = g.path_tracing, effects = fx_any(g);
    const bool full_light = g.dynamic_lighting == TK_DYN_LIGHT_NEXTGEN_PBR;
    const bool lit = (traced || (full_light && g.pgxp_stabilize)) && rs.active_lighting_path != TK_MENU_LIGHTING_RASTER_SHADOWS;      /* tk_light_render.cpp draws the fight */
    const bool pack = !s.has_video || v.hd_pack, sharp = pack && g.hd_pack_enabled, forged = remaster && !rs.faithful_mode && sharp && g.hud_remaster;
    const int fight_h = v.guest_h > 256 ? v.guest_h / 2 : v.guest_h;       /* menus are drawn with twice the lines */
    const int fight_w = std::max(v.guest_w, v.shown_w);                    /* a wide picture is drawn wider, not stretched */
    const char *const light_late = v.picture_waits ? "The light was off: from now on changes show when the game goes on." : "Its full light comes when the game goes on.";
    char b[160];

    r.under("Presentation");
    Item &hero = r.choice(ROW_VID_PRESENTATION, "Presentation", { "Original", "Remaster" }, remaster ? 1 : 0,
        def.presentation == TK_PRESENTATION_REMASTER ? 1 : 0,
        [](ProviderState &p, int i) { (void)set_presentation_locked(p, i ? TK_PRESENTATION_REMASTER : TK_PRESENTATION_ORIGINAL); }, Widget::Hero);
    hero.v.on = remaster;
    hero.says("Original is the game as the PlayStation drew it. Remaster adds new light, steady geometry and sharp textures. "
              "What you choose for Remaster is kept while you look at Original.",
              remaster && v.light_waits ? light_late :
              remaster ? "The rebuilt picture." :
              v.scale_waits ? "For now only the effects are gone: the coarse pixels are back when the game goes on." :
              "512 x 240 pixels, coarse textures, the PlayStation's own dithering.");

    if (remaster) {
        const int level = fx_level(g);
        static const char *const does[] = { "No added light or effects at all.", "Simple light, short shadows, wet surfaces shine.",
            "Full light, all polished surfaces reflect.", "As High, with shadows that reach further.", "Your own mix of the settings below." };
        static const Cost costs[] = { Cost::None, Cost::Low, Cost::Medium, Cost::High, Cost::Medium };
        Item &quality = r.choice(ROW_VID_PRESET, "Effects Quality", { "Off", "Low", "High", "Ultra", "Custom" }, level, kFxStandard,
            graphics_option(ROW_VID_PRESET, [](TkGraphicsSettings &x, int i) { fx_choose(x, i); }));
        quality.v.options[kFxCustom].enabled = level == kFxCustom || fx_kept(g, nullptr);
        quality.says("Sets lighting, contact shadows, reflections, fog, bloom and sharpening together. "
                     "If you change one of them yourself, your mix is kept under Custom.",
                     traced ? "Path Tracing does the light, shadows and reflections; the rest follows this." : v.light_waits ? light_late : does[level])
            .costs(traced ? Cost::Low : costs[level]);

        r.toggle(ROW_VID_HD, "HD Textures", sharp, pack && g0.hd_pack_enabled,
            graphics_switch(ROW_VID_HD, [](TkGraphicsSettings &x, bool on) { x.hd_pack_enabled = on; }))
            .says("Repainted high-resolution textures, and with them the new menus, life bars and lettering.",
                  lit ? "The full lighting uses the sharp skin, cloth, walls and floors either way." : "Sharp skin, cloth, walls and floors. Needs more graphics memory.")
            .costs(sharp ? Cost::Low : Cost::None).flag(kAfterClosing)
            .off(!pack, "No HD texture pack is installed.");

        if (!rs.faithful_mode) {
            r.toggle(ROW_VID_HUD, "Remastered HUD", g.hud_remaster, g0.hud_remaster,
                graphics_switch(ROW_VID_HUD, [](TkGraphicsSettings &x, bool on) { x.hud_remaster = on; }), "On", "Off (1998)")
                .says("Forged iron life bars, new lettering and redrawn menus, as sharp as your window. Off shows the ones of 1998.")
                .costs(g.hud_remaster && sharp ? Cost::Low : Cost::None).flag(kAfterClosing)
                .off(!sharp, pack ? "Needs HD Textures." : "Needs an HD texture pack, and none is installed.");
        }

        r.toggle(ROW_VID_PATH, "Path Tracing", traced, g0.path_tracing,
            graphics_switch(ROW_VID_PATH, [](TkGraphicsSettings &x, bool on) { x.path_tracing = on; }))
            .says("Adds bounced light, softer shadows and reflections. This is the most demanding lighting mode.",
                  "For a higher frame rate, lower the internal resolution or switch Path Tracing off.")
            .costs(traced ? Cost::High : Cost::None).flag(kAfterClosing, traced && v.light_waits);

        if (!rs.faithful_mode) {
            const bool ultra = g.gore == TK_GORE_ULTRA;
            r.choice(ROW_VID_GORE, "Gore", { tk_gore_mode_label(TK_GORE_ORIGINAL), tk_gore_mode_label(TK_GORE_ULTRA) }, ultra ? 1 : 0, g0.gore == TK_GORE_ULTRA ? 1 : 0,
                graphics_option(ROW_VID_GORE, [](TkGraphicsSettings &x, int i) { x.gore = i ? TK_GORE_ULTRA : TK_GORE_ORIGINAL; }))
                .says("Original is the blood and sound of 1998. Ultra Gore adds spray with a direction, wet surfaces and sound in space. "
                      "The BLOOD option of the game still decides over both.",
                      ultra && rs.gore_reason[0] ? rs.gore_reason : "")
                .costs(ultra ? Cost::Low : Cost::None);
        }
    }

    r.under("Picture");
    r.slider(ROW_VID_BRIGHTNESS, "Brightness", std::round(d.brightness * 100.0), 50, 150, 5, 100, "%", percent,
        display_number([](TkDisplaySettings &x, float n) { x.brightness = n / 100.0f; }))
        .says("How light the whole picture is, movies and menus included.");
    r.slider(ROW_VID_GAMMA, "Gamma", std::round(d.gamma * 100.0) / 100.0, 0.70, 1.40, 0.05, 1.0, "",
        [](double n) { char t[16]; std::snprintf(t, sizeof(t), "%.2f", n); return std::string(t); },
        display_number([](TkDisplaySettings &x, float n) { x.gamma = n; }))
        .says("Lifts or deepens the dark tones and leaves black and white where they are.", "Higher shows more in the shadows.");
    if (remaster) {
        r.choice(ROW_VID_GRADE, "Color Grade", { "Filmic", "Neutral", "Noir", "Vivid" }, static_cast<int>(g.tonemap_mode), static_cast<int>(g0.tonemap_mode),
            graphics_option(ROW_VID_GRADE, [](TkGraphicsSettings &x, int i) { x.tonemap_mode = static_cast<TkTonemapMode>(i); }))
            .says("The mood of the colors: Filmic is deep and warm, Neutral stays close to the textures, Noir is drained and hard, Vivid is strong.")
            .off(!effects, "Needs one of the effects: all of them are off.");
        r.slider(ROW_VID_BLOOM, "Bloom", g.bloom_intensity, 0, 100, 5, g0.bloom_intensity, "%", percent,
            [](ProviderState &p, double n) { p.settings.graphics.bloom_intensity = static_cast<int32_t>(std::lround(n)); apply_graphics_row_to_host_locked(p, ROW_VID_BLOOM); })
            .says("The glow around lamps, fire and sparks.").costs(g.bloom_intensity > 0 ? Cost::Low : Cost::None);
        r.slider(ROW_VID_SHARPEN, "Sharpening", g.sharpening, 0, 100, 5, g0.sharpening, "%", percent,
            [](ProviderState &p, double n) { p.settings.graphics.sharpening = static_cast<int32_t>(std::lround(n)); apply_graphics_row_to_host_locked(p, ROW_VID_SHARPEN); })
            .says("Brings out fine detail after everything else is drawn.", "Too much of it makes edges ring.").costs(g.sharpening > 0 ? Cost::Low : Cost::None)
            .off(!effects && g.upscaler == TK_UPSCALER_OFF, "Needs one of the effects or the upscaler.");
        r.choice(ROW_VID_FILM, "Movie Filter", { "Pixels (1998)", "Smooth", "Sharp", "Finest" }, static_cast<int>(g.film_filter), static_cast<int>(g0.film_filter),
            graphics_option(ROW_VID_FILM, [](TkGraphicsSettings &x, int i) { x.film_filter = static_cast<TkFilmFilter>(i); }))
            .says("How the game's movies are enlarged. All but Pixels also smooth their coarse colors.").flag(kAfterClosing);
    }
    r.choice(ROW_VID_CRT, "CRT / Scanlines", { "Off", "Scanlines", "Aperture Grille" }, static_cast<int>(g.crt_filter), static_cast<int>(g0.crt_filter),
        graphics_option(ROW_VID_CRT, [](TkGraphicsSettings &x, int i) { x.crt_filter = static_cast<TkCrtFilter>(i); }))
        .says("The lines, or the fine colored stripes, of a television of its time.").costs(g.crt_filter != TK_CRT_OFF ? Cost::Low : Cost::None)
        .off(rs.faithful_mode, "Faithful mode shows the picture untouched.");

    if (remaster) {
        r.under("Detail");
        const int cap = std::min<int>(max_gpu_scale_locked(s), s.has_video && v.scale_max > 0 ? v.scale_max : 8);
        std::vector<std::string> scales;
        for (const int k : kScales) {
            if (fight_w > 0 && fight_h > 0) std::snprintf(b, sizeof(b), "%dx (%d x %d)", k, fight_w * k, fight_h * k);
            else std::snprintf(b, sizeof(b), "%dx", k);
            scales.push_back(b);
        }
        Item &scale = r.choice(ROW_VID_SCALE, "Internal Resolution", scales, index_of(kScales, static_cast<int>(g.internal_scale)), index_of(kScales, static_cast<int>(g0.internal_scale)),
            graphics_option(ROW_VID_SCALE, [](TkGraphicsSettings &x, int i) { x.internal_scale = kScales[i]; }));
        for (size_t i = 0; i < scale.v.options.size(); ++i) scale.v.options[i].enabled = kScales[i] <= cap;
        b[0] = '\0';
        if (s.has_video && v.scale_now > 0 && v.scale_now < g.internal_scale && s.settings.graphics.internal_scale == g.internal_scale && v.scale_live && !v.scale_waits)
            std::snprintf(b, sizeof(b), "Drawn at %dx for now: the graphics card has no room for more.", v.scale_now);
        else if (lit && g.upscaler >= TK_UPSCALER_DLSS) std::snprintf(b, sizeof(b), "How large a fight is drawn is up to the upscaler in the full lighting. Low steps save work.");
        else if (lit) std::snprintf(b, sizeof(b), "The full lighting draws a fight as fine as your window at any step. Low ones save work.");
        else if (cap < 8) std::snprintf(b, sizeof(b), "This graphics card holds up to %dx.", cap);
        scale.says("How many pixels the 3D scene is drawn with. The original is 1x.", b)
            .costs(g.internal_scale <= 2 ? Cost::Low : g.internal_scale <= 4 ? Cost::Medium : Cost::High)
            .flag(kAfterClosing).flag(kRestart, s.has_video && !v.scale_live).off(is_netplay_locked(s), "Not during an online match.");

        Item &steady = r.toggle(ROW_VID_GEOMETRY, "Geometry Fix", g.pgxp_stabilize || traced, g0.pgxp_stabilize,
            graphics_switch(ROW_VID_GEOMETRY, [](TkGraphicsSettings &x, bool on) { x.pgxp_stabilize = x.perspective_correct = x.pgxp_depth_buffer = on; }));
        steady.says("Keeps full precision where the PlayStation rounded: walls and bodies no longer wobble, textures no longer bend.",
                    full_light ? "The full lighting needs it, too." : "").flag(kAfterClosing).off(traced, "Path Tracing needs it.");

        static const char *const own_filters = "The full lighting has filters of its own: this changes nothing in a fight.";
        r.choice(ROW_VID_FILTER, "Texture Filtering", { "Nearest (PS1)", "Bilinear", "Sharp 3D", "xBR HD" }, static_cast<int>(g.texture_filter), static_cast<int>(g0.texture_filter),
            graphics_option(ROW_VID_FILTER, [](TkGraphicsSettings &x, int i) { x.texture_filter = static_cast<TkTextureFilter>(i); }))
            .says("How textures look close up. Nearest keeps hard pixels, Bilinear blurs them, Sharp 3D smooths only their steps, xBR redraws their outlines.",
                  lit ? own_filters : sharp ? "The repainted textures have a filter of their own." : "").flag(kAfterClosing);
        r.choice(ROW_VID_ANISO, "Anisotropic Filtering", { "Off", "2x", "4x", "8x", "16x" }, index_of(kAniso, static_cast<int>(g.anisotropic_filtering)), index_of(kAniso, static_cast<int>(g0.anisotropic_filtering)),
            graphics_option(ROW_VID_ANISO, [](TkGraphicsSettings &x, int i) { x.anisotropic_filtering = kAniso[i]; }))
            .says("Keeps floors and walls clear where you see them at a flat angle.", lit ? own_filters : "").costs(g.anisotropic_filtering > 1 && !lit ? Cost::Low : Cost::None).flag(kAfterClosing);
        r.choice(ROW_VID_EDGES, "Edge Smoothing", { "Off", "FXAA", "FXAA High" }, std::min(2, static_cast<int>(g.anti_aliasing)), std::min(2, static_cast<int>(g0.anti_aliasing)),
            graphics_option(ROW_VID_EDGES, [](TkGraphicsSettings &x, int i) { x.anti_aliasing = i == 0 ? TK_AA_OFF : i == 1 ? TK_AA_FXAA : TK_AA_MSAA_2X; }))
            .says(std::string("Finds the stair steps along edges in the finished picture and smooths them.") + (lit && g.upscaler >= TK_UPSCALER_DLSS ? " The upscaler has done it already in a fight." : lit ? "" : " A higher internal resolution does it better, for more work."))
            .costs(g.anti_aliasing != TK_AA_OFF ? Cost::Low : Cost::None);

        /* It enlarges: with as many lines inside as the window has there is nothing to do (gpu_gl_renderer.c, EASU). */
        const int inside = fight_h * g.internal_scale;
        const int shown = v.window_h > 0 ? static_cast<int>(std::min<double>(v.window_h, v.window_w / picture_aspect(d, v))) : 0;
        const int inside_w = fight_w * g.internal_scale, shown_w = static_cast<int>(shown * picture_aspect(d, v) + 0.5);
        const bool lines = inside > 0 && shown > 0 && inside >= shown, enough = lines || (shown > 0 && inside_w > shown_w);
        if (enough && !lines) std::snprintf(b, sizeof(b), "The picture is drawn %d pixels wide and shown with %d: nothing to enlarge.", inside_w, shown_w);
        else if (enough) std::snprintf(b, sizeof(b), "The picture is drawn with %d lines and shown with %d: nothing to enlarge.", inside, shown);
        /* DLSS, DLAA and FSR put a fight together from several pictures: only the full lighting has what they need. */
        const bool dlss = g.upscaler == TK_UPSCALER_DLSS || g.upscaler == TK_UPSCALER_DLAA, several = dlss || g.upscaler == TK_UPSCALER_FSR;
        static const char *const maker[] = { "", "", "NVIDIA DLSS", "NVIDIA DLAA", "AMD FSR" };
        std::string does;
        if (several && rs.upscaler_reason[0]) does = std::string("Not at work: ") + rs.upscaler_reason;
        else if (several && rs.upscalers_known && !(dlss ? rs.dlss_available : rs.fsr_available)) does = std::string("Not at work: ") + (dlss ? rs.dlss_reason : rs.fsr_reason);
        else if (several && !lit) does = "Needs the full lighting: Path Tracing, or Dynamic Lighting on Full with the Geometry Fix. Until then AMD FSR 1.0 does the work.";
        else if (several && rs.upscaler_on) {
            char t[160]; std::snprintf(t, sizeof(t), "At work in fights: %s%s, drawn with %d x %d, shown with %d x %d.", dlss ? "NVIDIA " : "AMD ", rs.upscaler_name, (int)rs.upscaler_in_w, (int)rs.upscaler_in_h, (int)rs.upscaler_out_w, (int)rs.upscaler_out_h);
            does = t;
        } else if (several) does = rs.upscaler_starting ? std::string(maker[g.upscaler]) + " is starting." : "Menus and movies keep AMD FSR 1.0.";
        else if (rs.upscalers_known && (!rs.dlss_available || !rs.fsr_available)) does = rs.dlss_available ? std::string("AMD FSR: ") + rs.fsr_reason : std::string("NVIDIA DLSS and DLAA: ") + rs.dlss_reason;
        else if (g.upscaler == TK_UPSCALER_FSR1) does = lit ? "The full lighting draws a fight for your window already: AMD FSR 1.0 changes nothing there." : enough ? b : "Acts when the internal resolution is below the window's.";
        Item &up = r.choice(ROW_VID_UPSCALER, "Upscaler", { "Off", "AMD FSR 1.0", "NVIDIA DLSS", "NVIDIA DLAA", "AMD FSR" }, static_cast<int>(g.upscaler), static_cast<int>(g0.upscaler),
            graphics_option(ROW_VID_UPSCALER, [](TkGraphicsSettings &x, int i) { x.upscaler = static_cast<TkUpscalerMode>(i); }));
        up.v.options[TK_UPSCALER_DLSS].enabled = up.v.options[TK_UPSCALER_DLAA].enabled = !rs.upscalers_known || rs.dlss_available;
        up.v.options[TK_UPSCALER_FSR].enabled = !rs.upscalers_known || rs.fsr_available;
        up.says("DLSS and FSR draw a fight smaller and put it together from several pictures: faster, and as sharp as your window. "
                "DLAA does it at full size for the smoothest edges. FSR 1.0 only enlarges the finished picture.", does)
            .costs((g.upscaler == TK_UPSCALER_FSR1 && !enough && !lit) || (several && lit) ? Cost::Low : Cost::None);

        static const double kParts[] = { 1.0, 1.5, 1.7, 2.0, 3.0 };
        std::vector<std::string> sizes{ "Native AA", "Quality", "Balanced", "Performance", "Ultra Performance" };
        for (size_t i = 0; i < sizes.size() && shown > 0; ++i) {
            char t[64]; std::snprintf(t, sizeof(t), " (%d x %d)", static_cast<int>(std::lround(shown_w / kParts[i])), static_cast<int>(std::lround(shown / kParts[i])));
            sizes[i] += t;
        }
        const int part = g.upscaler == TK_UPSCALER_DLAA ? TK_UPSCALER_NATIVE : g.upscaler == TK_UPSCALER_DLSS ? std::max<int>(TK_UPSCALER_QUALITY, g.upscaler_quality) : static_cast<int>(g.upscaler_quality);
        Item &finer = r.choice(ROW_VID_UPQUALITY, "Upscaling Quality", sizes, part, static_cast<int>(g0.upscaler_quality),
            graphics_option(ROW_VID_UPQUALITY, [](TkGraphicsSettings &x, int i) { x.upscaler_quality = static_cast<TkUpscalerQuality>(i); }));
        finer.v.options[TK_UPSCALER_NATIVE].enabled = g.upscaler != TK_UPSCALER_DLSS;
        finer.says("How large DLSS and FSR have the world drawn. Smaller is faster, larger keeps more fine detail.",
                   several && !lit ? "Acts in the full lighting." : g.upscaler == TK_UPSCALER_DLSS ? "Native AA is not for DLSS: at full size it is DLAA, a choice of its own." : g.upscaler == TK_UPSCALER_FSR ? "Native AA does not enlarge, it only smooths." : "")
            .off(!several, "Needs NVIDIA DLSS or AMD FSR as the upscaler.").off(g.upscaler == TK_UPSCALER_DLAA, "DLAA always works at full size.");

        r.under("Lighting");
        static const char *const own = "Path Tracing works this out itself.";
        r.choice(ROW_VID_LIGHT, "Dynamic Lighting", { "Off", "Simple", "Full" }, static_cast<int>(g.dynamic_lighting), static_cast<int>(g0.dynamic_lighting),
            graphics_option(ROW_VID_LIGHT, [](TkGraphicsSettings &x, int i) { x.dynamic_lighting = static_cast<TkDynamicLightingMode>(i); }))
            .says("New light from the lamps, fires and windows of each arena. Full follows it to every surface with short rays, Simple paints it on.",
                  full_light && !g.pgxp_stabilize ? "Runs as Simple for now: Full needs the Geometry Fix." : "")
            .costs(full_light ? Cost::Medium : g.dynamic_lighting == TK_DYN_LIGHT_ENHANCED ? Cost::Low : Cost::None).off(traced, own)
            .flag(kAfterClosing, full_light && !traced && v.light_waits);
        r.choice(ROW_VID_CONTACT, "Contact Shadows", { "Off", "Medium", "High", "Ultra" }, static_cast<int>(g.ambient_occlusion), static_cast<int>(g0.ambient_occlusion),
            graphics_option(ROW_VID_CONTACT, [](TkGraphicsSettings &x, int i) { x.ambient_occlusion = static_cast<TkAoQuality>(i); }))
            .says("The soft darkness where bodies, walls and floor meet. Each step reaches further.")
            .costs(g.ambient_occlusion == TK_AO_OFF ? Cost::None : g.ambient_occlusion == TK_AO_ULTRA ? Cost::Medium : Cost::Low).off(traced, own);
        r.choice(ROW_VID_REFLECT, "Reflections", { "Off", "Wet Surfaces", "Full" }, static_cast<int>(g.reflections), static_cast<int>(g0.reflections),
            graphics_option(ROW_VID_REFLECT, [](TkGraphicsSettings &x, int i) { x.reflections = static_cast<TkReflectionsMode>(i); }))
            .says("Mirrors the room in blood and water, or in everything that is polished.")
            .costs(g.reflections == TK_REFL_OFF ? Cost::None : Cost::Low).off(traced, own);
        r.choice(ROW_VID_FOG, "Fog", { "Off", "Light", "Full" }, static_cast<int>(g.volumetric_fog), static_cast<int>(g0.volumetric_fog),
            graphics_option(ROW_VID_FOG, [](TkGraphicsSettings &x, int i) { x.volumetric_fog = static_cast<TkVolumetricFogMode>(i); }))
            .says("Dust and haze in the air that catch the light of the lamps.", g.volumetric_fog == TK_VOL_FOG_OFF && (traced || full_light) ? "The full lighting keeps a trace of it." : "").costs(g.volumetric_fog == TK_VOL_FOG_OFF ? Cost::None : Cost::Low);
        if (v.picture_waits) for (Item &i : r.item) if (i.v.id != ROW_VID_PRESENTATION) i.flag(kAfterClosing);
    }

    r.under("Screen");
    const TkMonitorInfo *mon = tk_window_get_monitor(&s.window_mgr, d.monitor_index);
    const bool windowed = d.window_mode == TK_WINDOW_WINDOWED;
    r.choice(ROW_DISP_WINDOW, "Window Mode", { "Windowed", "Borderless Fullscreen" }, windowed ? 0 : 1, d0.window_mode == TK_WINDOW_WINDOWED ? 0 : 1,
        tried_option([](TkDisplaySettings &x, int i) { x.window_mode = i ? TK_WINDOW_BORDERLESS : TK_WINDOW_WINDOWED; }))
        .says("A window you can move and size, or the whole monitor at its own resolution. Alt+Enter switches at any time.").flag(kPreview);
    {
        std::vector<std::string> sizes;
        int now = -1, standard = -1;
        for (size_t i = 0; i < kResPresetCount; ++i) {
            sizes.push_back(kResPresets[i].label);
            if (kResPresets[i].w == d.window_width && kResPresets[i].h == d.window_height) now = static_cast<int>(i);
            if (kResPresets[i].w == d0.window_width && kResPresets[i].h == d0.window_height) standard = static_cast<int>(i);
        }
        if (now < 0) {                                          /* pulled to this size by hand */
            std::snprintf(b, sizeof(b), "%d x %d (Your Own)", d.window_width, d.window_height);
            now = static_cast<int>(sizes.size());
            sizes.push_back(b);
        }
        Item &size = r.choice(ROW_DISP_SIZE, "Window Size", sizes, now, standard,
            tried_option([](TkDisplaySettings &x, int i) {
                if (i >= static_cast<int>(kResPresetCount)) return;
                x.window_width = kResPresets[i].w; x.window_height = kResPresets[i].h; x.window_maximized = false;
            }));
        for (size_t i = 0; mon && mon->pixel_w > 0 && i < kResPresetCount; ++i)
            size.v.options[i].enabled = kResPresets[i].w <= mon->pixel_w && kResPresets[i].h <= mon->pixel_h;
        size.says("The size of the window. You can also pull at its edges.").flag(kPreview).off(!windowed, "Fullscreen always uses the whole monitor.");
    }
    if (s.window_mgr.monitor_count > 1) {
        std::vector<std::string> names;
        for (int32_t i = 0; i < s.window_mgr.monitor_count; ++i) {
            const TkMonitorInfo &m = s.window_mgr.monitors[i];
            std::snprintf(b, sizeof(b), "%d: %s (%d x %d)", i + 1, m.name[0] ? m.name : "Monitor", m.pixel_w, m.pixel_h);
            names.push_back(b);
        }
        r.choice(ROW_DISP_MONITOR, "Monitor", names, d.monitor_index, d0.monitor_index, tried_option([](TkDisplaySettings &x, int i) { x.monitor_index = i; }))
            .says("Which monitor the game is on.").flag(kPreview);
    }
    {
        std::vector<std::string> names;
        for (int i = 0; i < static_cast<int>(TK_ASPECT_COUNT); ++i) names.push_back(tk_aspect_mode_label(static_cast<TkAspectMode>(i)));
        r.choice(ROW_DISP_ASPECT, "Aspect Ratio", names, static_cast<int>(d.aspect_mode), static_cast<int>(d0.aspect_mode),
            tried_option([](TkDisplaySettings &x, int i) { x.aspect_mode = static_cast<TkAspectMode>(i); }))
            .says("4:3 is the picture of 1998. The wide ones show more of the arena at the sides; Fit takes the shape of your window.").flag(kPreview);
    }
    const bool wide = d.aspect_mode != TK_ASPECT_4_3;
    r.choice(ROW_DISP_HUD_BAND, "HUD Position", { "Middle (4:3)", "16:9", "21:9", "Screen Edges" }, index_of(kBands, d.hud_safe_width), index_of(kBands, d0.hud_safe_width),
        [](ProviderState &p, int i) { p.settings.display.hud_safe_width = kBands[i]; applied_locked(p); })
        .says("How far out the life bars go in a wide picture.").flag(kAfterClosing).off(!wide, "The picture is 4:3: there is no room beside it.");
    if (remaster && !rs.faithful_mode)
        r.slider(ROW_DISP_HUD_SIZE, "HUD Size", std::round(set.ui.hud_scale * 100.0), 80, 140, 5, 100, "%", percent,
            [](ProviderState &p, double n) { p.settings.ui.hud_scale = static_cast<float>(n / 100.0); apply_interface_to_host_locked(p); })
            .says("Makes the life bars and their lettering larger or smaller.", "Three or four of them fill the width already: those can only get smaller.").flag(kAfterClosing)
            .off(!sharp || !g.hud_remaster, "Only the Remastered HUD can change its size.");
    const auto tenth = [](double n) { char t[16]; std::snprintf(t, sizeof(t), "%.1f %%", n); return std::string(t); };
    const char *const reach = !forged ? "The life bars of 1998 only move sideways, in a wide picture." : !wide ? "In a 4:3 picture the life bars only move down." : "";
    r.slider(ROW_DISP_HUD_INSET, "HUD Inset", std::round(d.hud_inset * 10.0) / 10.0, 0, 10, 0.5, d0.hud_inset, "%", tenth,
        display_number([](TkDisplaySettings &x, float n) { x.hud_inset = n; }))
        .says("Moves the life bars in from the edges.", reach).flag(kAfterClosing).off(!wide && !forged, "The picture is 4:3: there is no room beside it.");
    r.slider(ROW_DISP_SAFE_AREA, "Safe Area", std::round(set.ui.safe_area_pct * 10.0) / 10.0, 0, 10, 0.5, def.ui.safe_area_pct, "%", tenth,
        [](ProviderState &p, double n) { p.settings.ui.safe_area_pct = static_cast<float>(n); apply_interface_to_host_locked(p); })
        .says("Keeps the life bars and this menu away from the edges. For televisions that cut them off.", reach);
    if (rs.hdr_display_supported) {
        std::vector<TkHdrMode> modes{ TK_HDR_SDR };
        if (rs.hdr10_supported) modes.push_back(TK_HDR_HDR10);
        if (rs.scrgb_supported) modes.push_back(TK_HDR_SCRGB);
        std::vector<std::string> names;
        int now = 0;
        for (size_t i = 0; i < modes.size(); ++i) { names.push_back(tk_hdr_mode_label(modes[i])); if (modes[i] == d.hdr_mode) now = static_cast<int>(i); }
        r.choice(ROW_DISP_HDR, "HDR Output", names, now, 0, tried_option([modes](TkDisplaySettings &x, int i) { x.hdr_mode = modes[static_cast<size_t>(i)]; }))
            .says("Uses the brighter range of your display.").flag(kPreview);
        if (d.hdr_mode != TK_HDR_SDR) {
            const auto nits = [](double n) { char t[24]; std::snprintf(t, sizeof(t), "%.0f nits", n); return std::string(t); };
            const auto tried = [](void (*put)(TkDisplaySettings &, float)) {
                return [put](ProviderState &p, double n) { TkDisplaySettings x = p.settings.display; put(x, static_cast<float>(n)); (void)begin_display_preview_locked(p, x); };
            };
            r.slider(ROW_DISP_HDR_PEAK, "HDR Peak Brightness", d.hdr_peak_nits, 200, 4000, 50, d0.hdr_peak_nits, "nits", nits,
                tried([](TkDisplaySettings &x, float n) { x.hdr_peak_nits = std::max(n, x.hdr_paper_white_nits); }))
                .says("The brightest your display can show.").flag(kPreview);
            r.slider(ROW_DISP_HDR_WHITE, "HDR Paper White", d.hdr_paper_white_nits, 80, 500, 10, d0.hdr_paper_white_nits, "nits", nits,
                tried([](TkDisplaySettings &x, float n) { x.hdr_paper_white_nits = n; x.hdr_peak_nits = std::max(x.hdr_peak_nits, n); }))
                .says("How bright plain white is.").flag(kPreview);
        }
    }

    r.under("Motion");
    {
        const TkMotionSettings &m = set.motion, &m0 = def.motion;
        int now = 0, standard = 0;
        std::vector<std::string> names;
        for (size_t i = 0; i < sizeof(kRates) / sizeof(kRates[0]); ++i) {
            names.push_back(kRates[i].name);
            if (kRates[i].mode == m.motion_mode) now = static_cast<int>(i);
            if (kRates[i].mode == m0.motion_mode) standard = static_cast<int>(i);
        }
        const bool too_wide = picture_aspect(set.display, s.video) > 8.0 / 3.0 + .01;      /* the provider makes in-betweens up to 1024 dots across, twice the 512 of 4:3 */
        r.choice(ROW_MOT_RATE, "Frame Rate", names, now, standard,
            [](ProviderState &p, int i) { p.settings.motion.motion_mode = kRates[i].mode; apply_motion_to_host_locked(p); })
            .says("Higher frame rates smooth out motion without changing the speed of the game.",
                  m.motion_mode == TK_MOTION_ORIGINAL ? "Every picture of the PlayStation, none added."
                  : too_wide ? "No steps are added at this aspect ratio: it is too wide for them. 21:9 has them." : "Smoother motion.")
            .costs(m.motion_mode == TK_MOTION_ORIGINAL ? Cost::None : Cost::Medium).flag(kAfterClosing);
        if (m.motion_mode == TK_MOTION_CUSTOM)
            r.slider(ROW_MOT_CAP, "Frame Rate Limit", m.custom_fps_cap, 30, 1000, 5, m0.custom_fps_cap, "FPS",
                [](double n) { char t[24]; std::snprintf(t, sizeof(t), "%.0f FPS", n); return std::string(t); },
                [](ProviderState &p, double n) { p.settings.motion.custom_fps_cap = static_cast<int32_t>(std::lround(n)); apply_motion_to_host_locked(p); })
                .says("The most pictures a second that are drawn.").flag(kAfterClosing);
        const bool uncapped = m.motion_mode == TK_MOTION_UNCAPPED;
        r.toggle(ROW_MOT_VSYNC, "VSync", tk_settings_effective_vsync(&set), tk_settings_effective_vsync(&def),
            [](ProviderState &p, bool on) { p.settings.motion.vsync = on; apply_motion_to_host_locked(p); })
            .says("Shows a new picture only when the monitor is ready for it.", "No torn pictures, for a little more delay.").off(uncapped, "Uncapped runs without it.");
        if (rs.low_latency_available)
            r.choice(ROW_MOT_REFLEX, "NVIDIA Reflex", { "Off", "On", "On + Boost" }, static_cast<int>(m.reflex_mode), static_cast<int>(m0.reflex_mode),
                [](ProviderState &p, int i) { p.settings.motion.reflex_mode = static_cast<TkReflexMode>(i); apply_motion_to_host_locked(p); })
                .says("Shortens the way from your button to the picture.");
    }
}

/* A device the settings name but Windows does not have now stays in the list. */
void audio_rows_locked(const ProviderState &s, const TkSettings &set, Rows &r) {
    const TkAudioSettings &a = set.audio, &a0 = standard_settings().audio;
    const bool own_mixer = s.has_hooks && s.hooks.title_mixes_audio;
    const auto volume = [&](int id, const char *label, int32_t TkAudioSettings::*which, const char *about) -> Item & {
        return r.slider(id, label, a.*which, 0, 100, 5, a0.*which, "%", percent,
            [which](ProviderState &p, double n) { p.settings.audio.*which = static_cast<int32_t>(std::lround(n)); apply_audio_to_host_locked(p); })
            .says(about, a.mute ? "Mute Audio is on." : "");
    };
    const auto flip = [&](int id, const char *label, bool TkAudioSettings::*which, const char *about, const char *on = "On") -> Item & {
        return r.toggle(id, label, a.*which, a0.*which,
            [which](ProviderState &p, bool x) { p.settings.audio.*which = x; apply_audio_to_host_locked(p); }, on).says(about);
    };
    r.under("Volume");
    volume(ROW_AUD_MASTER, "Master Volume", &TkAudioSettings::master_volume, "How loud everything is together, this menu included.");
    if (own_mixer) {
        volume(ROW_AUD_MUSIC, "Music", &TkAudioSettings::cdda_volume, "The music from the disc.").off(!a.enhanced, "Works with Enhanced Sound.");
        volume(ROW_AUD_EFFECTS, "Effects", &TkAudioSettings::spu_volume, "Blows, voices, screams and the sounds of the arenas.").off(!a.enhanced, "Works with Enhanced Sound.");
        volume(ROW_AUD_FILMS, "Movies", &TkAudioSettings::movie_volume, "The sound of the movies.").off(!a.enhanced, "Works with Enhanced Sound.");
    }
    flip(ROW_AUD_MUTE, "Mute Audio", &TkAudioSettings::mute, "Turns off every sound of the program.", "Muted");
    r.under("Output");
    {
        std::vector<std::string> names, ids;
        int now = -1;
        for (const AudioDeviceEntry &e : s.audio_devices) {
            if (e.id == a.output_device_id) now = static_cast<int>(names.size());
            names.push_back(e.name); ids.push_back(e.id);
        }
        if (names.empty()) { names.push_back("System Default"); ids.push_back(""); if (!a.output_device_id[0]) now = 0; }
        if (now < 0) { now = static_cast<int>(names.size()); names.push_back(std::string(a.output_device_id) + " (Not Connected)"); ids.push_back(a.output_device_id); }
        r.choice(ROW_AUD_DEVICE, "Output Device", names, now, 0, [ids](ProviderState &p, int i) { set_audio_device_locked(p, ids[static_cast<size_t>(i)].c_str()); })
            .says("Where the sound goes. If the device is not there, the default of Windows is used.");
    }
    flip(ROW_AUD_FOCUS_MUTE, "Mute When Unfocused", &TkAudioSettings::mute_on_focus_loss, "Silent while you use another window.");
    if (own_mixer) flip(ROW_AUD_ENHANCED, "Enhanced Sound", &TkAudioSettings::enhanced, "The game's own sounds, clearer and without clipping. Off sounds like the console.");
    if (own_mixer) flip(ROW_AUD_LIMITER, "Output Limiter", &TkAudioSettings::limiter, "Holds back the loudest peaks, so that many blows at once do not distort.")
        .off(a.enhanced, "Enhanced Sound already does this.");
    flip(ROW_AUD_MENU, "Menu Sounds", &TkAudioSettings::menu_sounds, "The metal ticks and clanks of this menu.");
}

/* The game's own table between its buttons and the moves (tk_pad_layout.h). -1: the game is not there to be asked. */
int pad_layout_locked(const ProviderState &s, uint32_t seat, TkPadLayout *out = nullptr) {
    TkPadLayout l{};
    if (!s.has_hooks || !s.hooks.get_pad_layout || !s.hooks.get_pad_layout(s.hooks.user_data, seat, &l)) return -1;
    if (out) *out = l;
    return l.kind;
}
bool set_pad_layout_locked(ProviderState &s, uint32_t seat, int kind) {
    if (!s.has_hooks || !s.hooks.set_pad_layout || !s.hooks.set_pad_layout(s.hooks.user_data, seat, kind)) return false;
    s.settings.controls.layouts_told = tk_pad_layout_tell(s.settings.controls.layouts_told, seat, kind);      /* he chose it here: nothing to tell */
    touch_locked(s);
    save_committed_settings_locked(s);
    return true;
}
std::array<int, TK_SETTINGS_MAX_SEATS> pad_layouts_locked(const ProviderState &s) {
    std::array<int, TK_SETTINGS_MAX_SEATS> k{};
    for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) k[i] = pad_layout_locked(s, i);
    return k;
}

void controls_rows_locked(const ProviderState &s, const TkSettings &set, Rows &r) {
    const uint32_t seat = s.selected_seat < TK_SETTINGS_MAX_SEATS ? s.selected_seat : 0u, next = (seat + 1u) % TK_SETTINGS_MAX_SEATS;
    const TkSeatConfig &c = set.controls.seats[seat], &c0 = standard_settings().controls.seats[seat];
    const TkMenuSeatStatus st = query_seat_status_locked(s, seat), other = query_seat_status_locked(s, next);
    const auto pad_here = [](const TkMenuSeatStatus &x) { return x.occupied && !x.reserved_disconnected; };
    char b[160];

    r.under("Player");
    r.choice(ROW_CTL_SEAT, "Player Seat", { "Player 1", "Player 2", "Player 3", "Player 4" }, static_cast<int>(seat), -1,
        [](ProviderState &p, int i) { select_seat_locked(p, i); })
        .says("Whose controls are shown and changed on this page.",
              std::string(st.device_name[0] ? st.device_name : "Empty") + (st.reserved_disconnected ? " (disconnected)" : ""));
    std::snprintf(b, sizeof(b), "The keys below play for Player %u, beside the controller or without one.", seat + 1u);
    bool others = false;                        /* somebody else has the keyboard: then player 1 may do without */
    for (uint32_t i = 1; i < TK_SETTINGS_MAX_SEATS; ++i) others |= set.controls.seats[i].keyboard_fallback;
    r.toggle(ROW_CTL_KEYBOARD, "Keyboard", tk_settings_seat_keyboard(&set.controls, seat), c0.keyboard_fallback,
        [](ProviderState &p, bool on) { seat_config(p).keyboard_fallback = on; apply_controls_to_host_locked(p); }).says(b)
        .off(seat == 0u && !others, "Always on for Player 1 until another player takes the keyboard.");
    r.action(ROW_CTL_IDENTIFY, "Find This Controller", "Vibrate", [](ProviderState &p, uint32_t) { identify_seat_locked(p); })
        .says("Lets the controller of this seat vibrate for a moment.").off(!pad_here(st), "No controller is connected to this seat.");
    /* As hook_seat_swap decides: one controller is enough, it goes over to the other player. */
    const bool none = !pad_here(st) && !pad_here(other), alone = !tk_settings_seat_keyboard(&set.controls, 0u) && ((seat == 0u && !pad_here(other)) || (next == 0u && !pad_here(st)));
    const bool can_swap = !none && !alone;
    const char *const swap_no = none ? "Neither of the two players has a controller." : "Player 1 would have no controls left. Turn on the keyboard for Player 1 first.";
    std::snprintf(b, sizeof(b), "Players %u and %u", seat + 1u, next + 1u);
    r.action(ROW_CTL_SWAP, "Swap Player Order", b, [](ProviderState &p, uint32_t) { swap_seats_locked(p); })
        .says("The two players trade their controllers. Buttons and keys stay with the seat.")
        .off(!can_swap, swap_no);

    r.under("Feel");
    r.slider(ROW_CTL_RUMBLE, "Vibration", c.rumble_strength, 0, 100, 5, c0.rumble_strength, "%", percent,
        [](ProviderState &p, double n) { seat_config(p).rumble_strength = static_cast<int32_t>(std::lround(n)); apply_controls_to_host_locked(p, false); })
        .says("How strongly the controller shakes when a blow lands.");
    r.slider(ROW_CTL_DEADZONE, "Stick Deadzone", std::round(c.stick_deadzone * 100.0), 5, 60, 5, std::round(c0.stick_deadzone * 100.0), "%", percent,
        [](ProviderState &p, double n) {
            TkSeatConfig &x = seat_config(p);
            const float dz = static_cast<float>(n / 100.0);
            x.stick_deadzone = dz;          /* and where a direction begins and ends, a fixed way further out */
            x.stick_enter_threshold = std::max(dz, std::min(0.90f, dz + 0.25f));
            x.stick_exit_threshold = std::max(0.05f, std::min(x.stick_enter_threshold - 0.05f, dz + 0.10f));
            (void)tk_settings_validate(&p.settings);
            apply_controls_to_host_locked(p, false);
        }).says("How far the stick moves before it counts. Raise it if a worn stick walks on its own.");
    r.slider(ROW_CTL_TRIGGER, "Trigger Point", std::round(c.trigger_enter_threshold * 100.0), 10, 95, 5, std::round(c0.trigger_enter_threshold * 100.0), "%", percent,
        [](ProviderState &p, double n) {
            TkSeatConfig &x = seat_config(p);
            x.trigger_enter_threshold = static_cast<float>(n / 100.0);
            x.trigger_exit_threshold = std::max(0.05f, x.trigger_enter_threshold - 0.20f);
            (void)tk_settings_validate(&p.settings);
            apply_controls_to_host_locked(p, false);
        }).says("How far a trigger is pulled before it counts as pressed.");

    r.under("Fight Layout");
    TkPadLayout moves{};
    const int layout = pad_layout_locked(s, seat, &moves);
    std::string does;
    for (const int k : { TK_BTN_SQUARE, TK_BTN_TRIANGLE, TK_BTN_CROSS, TK_BTN_CIRCLE }) {
        const char *const a = tk_pad_action_name(moves.act[k]);
        does += (does.empty() ? "" : ", ") + std::string(tk_settings_ps1_button_name(static_cast<TkPs1Button>(k))) + ": " + (*a ? a : "not used");
    }
    r.choice(ROW_CTL_LAYOUT, "Punches and Kicks", { "Preset 1 (Standard)", "Preset 2", "Preset 3", "Preset 4", "Custom" }, layout < 0 ? 0 : (layout + TK_PAD_LAYOUTS - 1) % TK_PAD_LAYOUTS, 0,
        [seat](ProviderState &p, int i) { (void)set_pad_layout_locked(p, seat, (i + 1) % TK_PAD_LAYOUTS); })
        .says("Which button does which move in a fight. The same as Controller Config in the game's own options, where Custom is put together.", layout < 0 ? "" : does)
        .off(is_netplay_locked(s), "Not during an online match.").off(layout < 0, "Available once the game is running.");

    r.under("Buttons", "Choose one, then press the new button or key.");
    const int family = pad_family_locked(s, seat);
    for (const int k : kButtonOrder) {
        const std::string pad = pad_words(c.pad_bindings[k], family), key = key_words(c.key_bindings[k]);
        Item &i = r.add(ROW_CTL_BIND + k, Widget::Binding, tk_settings_ps1_button_name(static_cast<TkPs1Button>(k)));
        i.v.options = { { pad.empty() ? "-" : pad, false, false, true }, { key.empty() ? "-" : key, false, false, true } };
        i.v.value = i.v.options[0].text + " / " + i.v.options[1].text;
        i.v.standard_text = pad_words(c0.pad_bindings[k], family) + " / " + (c0.key_bindings[k][0] ? key_words(c0.key_bindings[k]) : "-");
        i.flag(kChanged, std::strcmp(c.pad_bindings[k], c0.pad_bindings[k]) != 0 || std::strcmp(c.key_bindings[k], c0.key_bindings[k]) != 0);
        i.pick = [k](ProviderState &p, int o) { catch_binding_locked(p, k, o == 0, o == 1); };
        i.run = [k](ProviderState &p, uint32_t) { catch_binding_locked(p, k, true, true); };
        std::string also = shared_binding_locked(set, seat, k);
        const char *const move = layout < 0 ? "" : tk_pad_action_name(moves.act[k]);
        std::snprintf(b, sizeof(b), "What Player %u presses for %s%s%s%s. If another button has it already, the two trade places.", seat + 1u, i.v.label.c_str(),
                      *move ? " (" : "", move, *move ? " in a fight)" : "");
        i.says(b, std::move(also));
    }

    r.under("Menus");
    r.choice(ROW_CTL_PROMPTS, "Button Prompts", { "Xbox", "Match the Controller", "PlayStation", "Nintendo", "Keyboard" }, static_cast<int>(set.controls.prompt_set),
        static_cast<int>(standard_settings().controls.prompt_set),
        [](ProviderState &p, int i) { p.settings.controls.prompt_set = static_cast<TkPromptSet>(i); apply_controls_to_host_locked(p, false); })
        .says("Which buttons the menus of the game and of this program show.");
    r.toggle(ROW_CTL_MOUSE, "Mouse in This Menu", set.controls.mouse_ui_nav, standard_settings().controls.mouse_ui_nav,
        [](ProviderState &p, bool on) { p.settings.controls.mouse_ui_nav = on; apply_controls_to_host_locked(p, false); })
        .says("Point, click, drag and scroll. The pointer goes away as soon as you use a key or a button.");
}

/* 2026-12-23 17:11, where the player is. */
std::string when_words(const TkPcSaveSlotInfo &i) {
    if (!i.occupied) return "";
    const std::time_t t = static_cast<std::time_t>(i.timestamp_utc);
    std::tm tm{};
#ifdef _WIN32
    const bool ok = i.timestamp_utc > 0 && localtime_s(&tm, &t) == 0;
#else
    const bool ok = i.timestamp_utc > 0 && localtime_r(&t, &tm) != nullptr;
#endif
    char b[32];
    return ok && std::strftime(b, sizeof(b), "%Y-%m-%d %H:%M", &tm) ? std::string(b) : std::string(i.timestamp_str);
}

/* Slot 1: what is in it, in a few words. */
std::string slot_words(const TkPcSaveSlotInfo &i) {
    if (i.corrupt) return i.unreadable ? "cannot be read now" : "damaged";
    if (!i.occupied) return "empty";
    return i.summary[0] ? when_words(i) + ", " + i.summary : when_words(i);
}

void save_rows_locked(const TkSettings &set, Rows &r, bool online) {
    const int slot = std::max(1, std::min<int>(TK_PC_SAVE_SLOT_COUNT, set.system.active_save_slot));
    TkPcSaveSlotInfo info{};
    (void)tk_pc_save_peek_slot(slot, &info);
    const std::string number = "Slot " + std::to_string(slot), inside = slot_words(info);
    r.choice(ROW_SYS_SLOT, "Active Save Slot", { "Slot 1", "Slot 2", "Slot 3" }, slot - 1, -1, [](ProviderState &p, int i) { select_save_slot_locked(p, i + 1); })
        .says("Where the game is saved and loaded. Every slot keeps a backup of its last good save.", number + ": " + inside + ".");
    r.action(ROW_SYS_SAVE, "Save Game", "Save to " + number, [](ProviderState &p, uint32_t) { save_game_locked(p); })
        .says("Writes unlocked fighters, records and the options of the game to the slot.").off(online, "Not during an online match.");
    r.action(ROW_SYS_LOAD, "Load Game", info.occupied ? "Load " + number : "Empty", [](ProviderState &p, uint32_t) { load_game_locked(p); })
        .says("Brings back unlocked fighters, records and options from the slot.").off(online || !info.occupied, online ? "Not during an online match." : info.corrupt ? "This slot is damaged." : "This slot is empty.");
    r.toggle(ROW_SYS_AUTOSAVE, "Auto-Save", set.system.auto_save, standard_settings().system.auto_save,
        [](ProviderState &p, bool on) { p.settings.system.auto_save = on; sync_pc_save_settings_locked(p); save_committed_settings_locked(p); })
        .says("Saves to the slot after a match, after a change of the game's options and when you quit.");
    const bool something = info.occupied || info.corrupt;
    r.action(ROW_SYS_DELETE, "Delete Slot", something ? "Delete " + number : "Empty", [](ProviderState &p, uint32_t) { delete_slot_locked(p); })
        .says("Removes the save and its backup.").flag(kDanger).off(!something, "This slot is empty.")
        .asks("Delete", { number + ": " + inside + ".", "This cannot be undone." });
    if (info.corrupt && info.unreadable)
        for (Item &i : r.item) if (i.v.id == ROW_SYS_LOAD) i.v.why = "Another program is using this slot. Try again in a moment.";
}

void system_rows_locked(const ProviderState &s, const TkSettings &set, Rows &r) {
    const TkSettings &def = standard_settings();
    const bool online = is_netplay_locked(s);
    r.under("Saves");
    if (tk_pc_save_is_enabled()) {
        save_rows_locked(set, r, online);
    } else {
        for (int slot = 0; slot < 2; ++slot) {
            const std::string card = slot == 0 ? "Card 1" : "Card 2";
            r.action(slot == 0 ? ROW_SYS_CARD1_RESTORE : ROW_SYS_CARD2_RESTORE, slot == 0 ? "Card 1: Restore Backup" : "Card 2: Restore Backup", "Restore",
                [slot](ProviderState &p, uint32_t) { card_action_locked(p, slot, false); })
                .says("Puts back the newest good copy of this card.").flag(kDanger).asks("Restore", { card + " as it is now is replaced by its newest backup." });
            r.action(slot == 0 ? ROW_SYS_CARD1_FORMAT : ROW_SYS_CARD2_FORMAT, slot == 0 ? "Card 1: Format" : "Card 2: Format", "Format",
                [slot](ProviderState &p, uint32_t) { card_action_locked(p, slot, true); })
                .says("Makes this card empty.").flag(kDanger).asks("Format", { "Everything on " + card + " is erased." });
        }
    }

    r.under("Reading");
    r.slider(ROW_SYS_MENU_SIZE, "Menu Size", std::round(set.display.ui_scale * 100.0), 75, 150, 5, std::round(def.display.ui_scale * 100.0), "%", percent,
        [](ProviderState &p, double n) { p.settings.display.ui_scale = static_cast<float>(n / 100.0); save_committed_settings_locked(p); })
        .says("How large this menu is drawn.");
    r.slider(ROW_SYS_TEXT_SIZE, "Text Size", std::round(set.ui.text_scale * 100.0), 75, 150, 5, std::round(def.ui.text_scale * 100.0), "%", percent,
        [](ProviderState &p, double n) { p.settings.ui.text_scale = static_cast<float>(n / 100.0); apply_interface_to_host_locked(p); })
        .says("The lettering of this menu alone, for a television across the room.");
    const auto flip = [&](int id, const char *label, bool TkInterfaceSettings::*which, const char *about) -> Item & {
        return r.toggle(id, label, set.ui.*which, def.ui.*which,
            [which](ProviderState &p, bool on) { p.settings.ui.*which = on; apply_interface_to_host_locked(p); }).says(about);
    };
    flip(ROW_SYS_CONTRAST, "High Contrast", &TkInterfaceSettings::high_contrast, "Plain dark ground, bright letters and strong marks in this menu, and clear button prompts.");
    flip(ROW_SYS_CALM, "Reduce Flashes", &TkInterfaceSettings::reduce_flashes, "Holds back bright flashes, flicker and lightning.");

    r.under("Game");
    r.toggle(ROW_SYS_FPS, "FPS Overlay", set.system.show_fps_overlay, def.system.show_fps_overlay,
        [](ProviderState &p, bool on) { p.settings.system.show_fps_overlay = on; save_committed_settings_locked(p); })
        .says("Shows how many pictures a second are drawn, in the lower right corner.");
    r.toggle(ROW_SYS_FAST_LOADING, "Fast Loading", set.system.fast_loading, def.system.fast_loading,
        [](ProviderState &p, bool on) { p.settings.system.fast_loading = on; applied_locked(p); }, "Instant", "Original")
        .says("Reads the disc from memory instead of at the speed of a PlayStation. Movies and music are not touched.").off(online, "Not during an online match.");
    {
        const TkSettingMeta *m = tk_settings_find_meta("ui.pause_on_focus_loss");
        const TkSettingContext ctx = current_context_locked(s);
        const bool there = !m || tk_settings_is_available(m, ctx);
        flip(ROW_SYS_FOCUS_PAUSE, "Pause When Unfocused", &TkInterfaceSettings::pause_on_focus_loss, "Holds the game while you use another window. Never online.")
            .off(!there, there ? "" : tk_settings_unavailable_reason(m, ctx));
    }
    r.action(ROW_SYS_SWITCH_KEY, "Quick Switch Key", key_words(set.graphics.quick_switch_key), [](ProviderState &p, uint32_t) { catch_switch_key_locked(p); })
        .says("The key that changes between Original and Remaster while you play.");
    if (std::strcmp(set.graphics.quick_switch_key, def.graphics.quick_switch_key) != 0) r.item.back().v.flags |= kChanged;
    r.item.back().v.standard_text = key_words(def.graphics.quick_switch_key);
}

constexpr const char *kCheatsRest = "Cheats rest during an online match. Your choice is kept for afterwards.";
void cheats_rows_locked(const ProviderState &s, const TkSettings &set, Rows &r) {
    const bool online = is_netplay_locked(s);
    const auto flip = [&](int id, const char *label, bool TkCheatSettings::*which, const char *about, const char *on, const char *off) {
        r.toggle(id, label, set.cheats.*which, standard_settings().cheats.*which,
            [which](ProviderState &p, bool x) { p.settings.cheats.*which = x; applied_locked(p); })
            .says(about, set.cheats.*which ? on : off).off(online, kCheatsRest);
    };
    r.under("Unlock");
    flip(ROW_CHT_COSTUMES, "Unlock All Costumes", &TkCheatSettings::unlock_costumes,
        "Every costume of every fighter can be chosen, the secret ones too. Your saved progress is not changed.",
        "On the select screens at once. Switched off, the secret costumes are locked again.", "The secret costumes stay locked.");
    flip(ROW_CHT_CHARACTERS, "Unlock All Characters", &TkCheatSettings::unlock_characters,
        "The hidden fighters Cain, Judas and Marukka can be chosen in every mode, Arcade included. Your saved progress is not changed.",
        "On the select screens at once. Switched off, only the fighters you have won stay.", "Only the fighters you have won can be chosen, and never Marukka in Arcade.");
    r.under("Fight");
    flip(ROW_CHT_AI_KILLS, "AI Thrill Kills", &TkCheatSettings::ai_thrill_kills,
        "Computer fighters end the match with one of their Thrill Kills, picked at random, instead of their usual finisher. With three or more fighters alive the short kill stays.",
        "From the next finisher on, also in a running match.", "Computer fighters use their usual finisher.");
}

/* What `after` would change on a page, one line for each row that reads differently. */
std::vector<std::string> changes_locked(const ProviderState &s, const TkSettings &after, int page, size_t most) {
    const Rows now = page_rows_locked(s, s.settings, page, false), then = page_rows_locked(s, after, page, false);
    std::vector<std::string> lines;
    size_t more = 0;
    for (const Item &i : now.item) {
        if (i.v.widget == Widget::Action && i.v.standard_text.empty()) continue;
        const Item *t = then.find(i.v.id);
        if (!t || t->v.value == i.v.value) continue;
        if (lines.size() < most) lines.push_back(i.v.label + ": " + i.v.value + " to " + t->v.value);
        else ++more;
    }
    if (more) lines.push_back("and " + std::to_string(more) + " more");
    return lines;
}

/* The settings with one page at its defaults. What picture you chose, and where it is shown, stays. */
TkSettings page_at_standard_locked(const ProviderState &s, int page) {
    const TkSettings &def = standard_settings();
    TkSettings t = s.settings;
    if (page == TK_PAGE_VIDEO) {
        const TkGraphicsSettings was = t.graphics;
        t.graphics = def.graphics;
        std::memcpy(t.graphics.quick_switch_key, was.quick_switch_key, sizeof(was.quick_switch_key));
        std::memcpy(t.graphics.custom_effects, was.custom_effects, sizeof(was.custom_effects));
        if (fx_level(was) == kFxCustom) { TkGraphicsSettings keep = was; fx_choose(keep, kFxStandard); std::memcpy(t.graphics.custom_effects, keep.custom_effects, sizeof(keep.custom_effects)); }
        t.motion = def.motion;
        t.display.brightness = def.display.brightness; t.display.gamma = def.display.gamma;
        t.display.hud_safe_width = def.display.hud_safe_width; t.display.hud_inset = def.display.hud_inset;
        t.ui.hud_scale = def.ui.hud_scale; t.ui.safe_area_pct = def.ui.safe_area_pct;
    } else if (page == TK_PAGE_AUDIO) {
        t.audio = def.audio;
        t.audio.buffer_ms = s.settings.audio.buffer_ms;
    } else if (page == TK_PAGE_CONTROLS) {
        const uint32_t seat = s.selected_seat < TK_SETTINGS_MAX_SEATS ? s.selected_seat : 0u;
        const TkSeatConfig was = t.controls.seats[seat];
        TkSeatConfig &c = t.controls.seats[seat];
        c = def.controls.seats[seat];
        std::memcpy(c.preferred_device_guid, was.preferred_device_guid, sizeof(was.preferred_device_guid));
        std::memcpy(c.preferred_device_serial, was.preferred_device_serial, sizeof(was.preferred_device_serial));
        t.controls.prompt_set = def.controls.prompt_set; t.controls.mouse_ui_nav = def.controls.mouse_ui_nav;
    } else if (page == TK_PAGE_SYSTEM) {
        t.display.ui_scale = def.display.ui_scale; t.ui.text_scale = def.ui.text_scale;
        t.ui.high_contrast = def.ui.high_contrast; t.ui.reduce_flashes = def.ui.reduce_flashes; t.ui.pause_on_focus_loss = def.ui.pause_on_focus_loss;
        t.system.show_fps_overlay = def.system.show_fps_overlay; t.system.fast_loading = def.system.fast_loading;
        std::memcpy(t.graphics.quick_switch_key, def.graphics.quick_switch_key, sizeof(def.graphics.quick_switch_key));
    } else if (page == TK_PAGE_CHEATS) {
        t.cheats = def.cheats;
    }
    return t;
}

Rows page_rows_locked(const ProviderState &s, const TkSettings &set, int page, bool whole) {
    Rows r;
    if (page == TK_PAGE_COUNT) {
        r.under("");
        save_rows_locked(set, r, is_netplay_locked(s));
        r.action(ROW_SYS_BACK_TO_OPTIONS, "Return to Options", "Back", [](ProviderState &p, uint32_t device) { close_menu_now_locked(p, TK_MENU_CLOSE_RESUME, device); })
            .says("Back to the options of the game.");
        return r;
    }
    if (page == TK_PAGE_VIDEO) video_rows_locked(s, set, r);
    else if (page == TK_PAGE_AUDIO) audio_rows_locked(s, set, r);
    else if (page == TK_PAGE_CONTROLS) controls_rows_locked(s, set, r);
    else if (page == TK_PAGE_SYSTEM) system_rows_locked(s, set, r);
    else if (page == TK_PAGE_CHEATS) cheats_rows_locked(s, set, r);
    if (!whole) return r;

    r.under("Defaults");
    static const char *const keeps[TK_PAGE_COUNT] = { "Original or Remaster, the window and the aspect ratio stay.", "", "The other players stay as they are.", "Saves and the active slot stay.", "Your saved progress stays." };
    std::vector<std::string> will = changes_locked(s, page_at_standard_locked(s, page), page, 6);
    if (page == TK_PAGE_CONTROLS)
        if (const int layout = pad_layout_locked(s, std::min<uint32_t>(s.selected_seat, TK_SETTINGS_MAX_SEATS - 1)); layout >= 0 && layout != TK_PAD_LAYOUT_STANDARD)
            will.insert(will.begin(), std::string("Punches and Kicks: ") + tk_pad_layout_name(layout) + " to Preset 1");
    const bool nothing = will.empty();
    if (keeps[page][0]) will.push_back(keeps[page]);
    if (page == TK_PAGE_CHEATS) {
        r.action(ROW_CHT_RESET, "Turn All Cheats Off", "Turn Off", [page](ProviderState &p, uint32_t) { reset_page_locked(p, page); })
            .says(std::string("The game is as it was without cheats. ") + keeps[page]).off(nothing, "All cheats are off.").off(is_netplay_locked(s), kCheatsRest).asks("Turn Off", std::move(will));
        return r;
    }
    r.action(kResetRow[page], "Reset This Page", "Reset", [page](ProviderState &p, uint32_t) { reset_page_locked(p, page); })
        .says(std::string(page == TK_PAGE_CONTROLS ? "Buttons, keys and the rest of this page go back to their defaults, and the fight layout to Preset 1, the standard of the game." : "Puts this page back to its defaults.") + (keeps[page][0] ? " " : "") + keeps[page]).off(nothing, "Everything here is at its default.").asks("Reset", std::move(will));
    if (page != TK_PAGE_SYSTEM) return r;

    r.action(ROW_SYS_RESET_ALL, "Reset All Settings", "Reset", [](ProviderState &p, uint32_t) { reset_all_locked(p); })
        .says("Puts all five pages back to their defaults. Your saves and the active slot stay.")
        .asks("Reset All", { "Video, Audio, Controls of all players, System and Cheats go back to their defaults.", "All players get the standard fight layout, Preset 1.", "Saves and the active slot stay." });
    r.under("Leave");
    const bool in_game = current_context_locked(s) == TK_CONTEXT_RUNTIME_GAME;
    r.action(ROW_SYS_RESTART, "Restart Game", "Restart", [](ProviderState &p, uint32_t device) { restart_game_locked(p, device); })
        .says("Starts Thrill Kill again from the beginning.").off(!in_game || is_netplay_locked(s), in_game ? "Not during an online match." : "Available once the game is running.")
        .asks("Restart", { "The match you are in is lost.", set.system.auto_save ? "Your progress is saved first." : "Auto-Save is off: what is not saved is lost." });
    r.action(ROW_SYS_RESUME, in_game ? "Resume Game" : "Close PC Settings", in_game ? "Resume" : "Close",
        [](ProviderState &p, uint32_t device) { close_menu_now_locked(p, TK_MENU_CLOSE_RESUME, device); }).says("Closes this menu.");
    r.action(ROW_SYS_QUIT, "Quit Thrill Kill", "Quit", [](ProviderState &p, uint32_t device) { quit_game_locked(p, device); })
        .says("Ends the program. Your settings are kept.").flag(kDanger)
        .asks("Quit", { set.system.auto_save ? "Your progress is saved first." : "Auto-Save is off: what is not saved is lost." });
    return r;
}

/* ---- Where the player is ---- */

int page_index(const ProviderState &s) { return s.save_load_panel_mode ? static_cast<int>(TK_PAGE_COUNT) : static_cast<int>(s.page); }

const std::vector<Item> &rows_now_locked(ProviderState &s) {
    if (s.rows_stale) {
        s.rows = page_rows_locked(s, s.settings, page_index(s), true);
        if (!s.paused_by_menu) for (Item &i : s.rows.item) i.v.flags &= ~static_cast<unsigned>(kAfterClosing);     /* the game goes on: it shows at once */
        s.rows_stale = false;
        s.view_stale = true;
    }
    return s.rows.item;
}

/* The chosen row, -1 on an empty page. One that is not there now (another presentation, another window mode) is
 * remembered and has the focus again as soon as it is back. */
int chosen_locked(ProviderState &s) {
    const std::vector<Item> &rows = rows_now_locked(s);
    const int p = page_index(s), n = static_cast<int>(rows.size());
    if (n == 0) return -1;
    for (int i = 0; i < n; ++i) if (rows[static_cast<size_t>(i)].v.id == s.focus_id[p]) { s.focus_at[p] = i; return i; }
    return p == TK_PAGE_VIDEO ? 0 : std::max(0, std::min(n - 1, s.focus_at[p]));
}
int row_at_locked(ProviderState &s, int id) {
    const std::vector<Item> &rows = rows_now_locked(s);
    for (size_t i = 0; i < rows.size(); ++i) if (rows[i].v.id == id) return static_cast<int>(i);
    return -1;
}

bool trying(const ProviderState &s) { return s.preview.state == TK_PREVIEW_ACTIVE; }

void drop_question_locked(ProviderState &s) {
    if (!s.ask.on) return;
    s.ask = Ask{};
    s.quit_anyway = false;
    ++s.pointer_serial;
    s.view_stale = true;
}

/* by_hand: a key or a button; the list follows. The mouse never makes it move. */
void choose_locked(ProviderState &s, int at, bool by_hand) {
    const std::vector<Item> &rows = rows_now_locked(s);
    if (at < 0 || at >= static_cast<int>(rows.size())) return;
    const int p = page_index(s), before = chosen_locked(s);
    s.focus_id[p] = rows[static_cast<size_t>(at)].v.id;
    s.focus_at[p] = at;
    s.follow = by_hand;
    s.view_stale = true;
    if (at == before) return;
    drop_question_locked(s);
    s.undo.on = false;
    s.selected_since = tk_now_sec();
    set_status_locked(s, "");
    if (by_hand) ++s.pointer_serial;
    sound_locked(s, TK_MENU_SND_MOVE);
}

/* A value has changed by the player's own hand. */
void moved_locked(ProviderState &s, int row_id, int dir) {
    s.moved_row = row_id;
    s.moved_dir = dir;
    s.moved_since = tk_now_sec();
    s.undo.on = false;
    s.refused_row = 0;
    touch_locked(s);
}

void offer_undo_locked(ProviderState &s, int row_id, const TkSettings &before, double sec) {
    s.undo.on = true;
    s.undo.row = row_id;
    s.undo.left_sec = sec;
    s.undo.before = before;
    s.undo.layouts.fill(-1);
    touch_locked(s);
}

/* "2:499,204,320,490,500": the page the menu was left on, and the chosen row of every page. */
void remember_focus_locked(ProviderState &s) {
    char at[sizeof(s.settings.ui.menu_focus)];
    std::snprintf(at, sizeof(at), "%d:%d,%d,%d,%d,%d", static_cast<int>(s.page), s.focus_id[0], s.focus_id[1], s.focus_id[2], s.focus_id[3], s.focus_id[4]);
    if (std::strcmp(at, s.settings.ui.menu_focus) == 0) return;
    std::memcpy(s.settings.ui.menu_focus, at, sizeof(at));
    s.save_due = !s.settings_path.empty();
}
void recall_focus_locked(ProviderState &s) {
    int page = 0, id[TK_PAGE_COUNT] = {};
    std::memset(s.focus_id, 0, sizeof(s.focus_id));
    std::memset(s.focus_at, 0, sizeof(s.focus_at));
    s.page = TK_PAGE_VIDEO;
    /* Before the page of cheats there were four rows in it. */
    if (std::sscanf(s.settings.ui.menu_focus, "%d:%d,%d,%d,%d,%d", &page, &id[0], &id[1], &id[2], &id[3], &id[4]) < 5 || page < 0 || page >= TK_PAGE_COUNT) return;
    s.page = static_cast<TkSettingPage>(page);
    for (int i = 0; i < TK_PAGE_COUNT; ++i) s.focus_id[i] = id[i];
}

/* ---- Open / Close lifecycle (main thread only) ---- */

void stop_catching_locked(ProviderState &s, const char *msg) {
    if (s.catching == ProviderState::CATCH_NOTHING) return;
    s.catching = ProviderState::CATCH_NOTHING;
    s.catch_left_sec = 0.0;
    ++s.pointer_serial;
    if (msg) set_status_locked(s, msg);
    touch_locked(s);
}

void enter_page_locked(ProviderState &s) {
    drop_question_locked(s);
    stop_catching_locked(s, nullptr);
    clear_nav_repeat_locked(s);
    s.undo.on = false;
    s.follow = true;
    s.press.on = false;
    s.grab_row = 0;
    ++s.pointer_serial;
    s.page_since = s.selected_since = tk_now_sec();
    touch_locked(s);
}

void open_menu_now_locked(ProviderState &s, uint32_t initiating_device_id, bool saves_only = false) {
    if (s.open) return;

    s.open = true;
    s.save_load_panel_mode = saves_only;
    s.open_queued = false;
    s.queued_initiator = TK_DEVICE_ID_NONE;
    s.pending_restart_bits = 0;
    s.session_restart_pending = false;
    release_navigation_locked(s);
    s.mouse_down = false;
    s.wheel = 0.0f;
    s.page_dir = 0;
    s.moved_row = s.refused_row = 0;
    s.phase = Phase::Opening;
    s.phase_since = tk_now_sec();
    s.phase_age_sec = 0.0;
    enter_page_locked(s);
    set_status_locked(s, "");

    if (initiating_device_id == TK_DEVICE_ID_KEYBOARD) {
        used_device_locked(s, TK_THEME_PROMPT_KEYBOARD);
    } else if (initiating_device_id != TK_DEVICE_ID_NONE) {
#if defined(TK_MP_HAS_SDL3)
        used_device_locked(s, detect_gamepad_prompt_style(static_cast<SDL_JoystickID>(initiating_device_id)));
#else
        used_device_locked(s, TK_THEME_PROMPT_XBOX);
#endif
    } else {
        const int device = tk_prompt_layer_device();                            /* from a page of the game: as it was used there */
        used_device_locked(s, device == TK_INPUT_DEVICE_KEYBOARD ? TK_THEME_PROMPT_KEYBOARD : device == TK_INPUT_DEVICE_PLAYSTATION ? TK_THEME_PROMPT_PLAYSTATION
                              : device == TK_INPUT_DEVICE_NINTENDO ? TK_THEME_PROMPT_NINTENDO : TK_THEME_PROMPT_XBOX);
    }

    tk_hotkey_notify_settings_opened(&s.hotkey, initiating_device_id);
    tk_cursor_set_menu_open(&s.cursor, true);
    zero_all_rumble_locked(s);

    (void)tk_window_refresh_monitors(&s.window_mgr);
    refresh_audio_devices_locked(s);
    refresh_builtin_pads_locked(s);
    sync_from_host_locked(s);
    if (tk_pc_save_is_enabled()) tk_pc_save_refresh_all_slots();
    refresh_video_info_locked(s);

    s.paused_by_menu = s.over_game = false;
    if (current_context_locked(s) == TK_CONTEXT_RUNTIME_GAME) {
        const bool already_focus_paused = s.focus_paused;
        s.focus_paused = false;
        s.paused_by_menu = already_focus_paused || (s.host && s.host->set_paused && s.host->set_paused(1) != 0);
        s.over_game = !s.paused_by_menu;
        if (s.paused_by_menu && s.has_hooks && s.hooks.on_pause_audio_fade) s.hooks.on_pause_audio_fade(s.hooks.user_data, true);
        if (s.over_game && s.has_hooks && s.hooks.on_menu_over_game) s.hooks.on_menu_over_game(s.hooks.user_data, true);
        if (s.over_game && is_netplay_locked(s)) set_status_locked(s, "Online: the game goes on while this menu is open.");
        touch_locked(s);
    }
    (void)tk_menu_sound_open(s.settings.audio.output_device_id);
    sound_volume_locked(s);
    sound_locked(s, TK_MENU_SND_ACCEPT);
}

void close_menu_now_locked(ProviderState &s,
                           TkMenuCloseReason reason,
                           uint32_t closing_device_id) {
    if (!s.open) {
        s.open_queued = false;
        s.queued_initiator = TK_DEVICE_ID_NONE;
        return;
    }

    if (trying(s) && tk_settings_revert_preview(&s.preview, &s.settings)) apply_display_live_locked(s);
    remember_focus_locked(s);
    drop_question_locked(s);
    stop_catching_locked(s, nullptr);
    clear_nav_repeat_locked(s);
    (void)rows_now_locked(s);                  /* what fades away is what was there */

    s.open = false;
    s.undo.on = false;
    s.press.on = false;
    s.grab_row = 0;
    s.phase = Phase::Closing;
    s.phase_since = tk_now_sec();
    s.phase_age_sec = 0.0;
    s.view_stale = true;

    tk_hotkey_consume_close_releases(&s.hotkey, reason, closing_device_id);
    tk_cursor_set_menu_open(&s.cursor, false);
    zero_all_rumble_locked(s);
    flush_save_locked(s);
    sound_locked(s, TK_MENU_SND_BACK);
    tk_menu_sound_close();

    if (s.paused_by_menu) {
        if (s.has_hooks && s.hooks.on_pause_audio_fade) {
            s.hooks.on_pause_audio_fade(s.hooks.user_data, false);
        }
        if (s.host && s.host->set_paused) {
            (void)s.host->set_paused(0);
        }
        s.paused_by_menu = false;
    }
    if (s.over_game && s.has_hooks && s.hooks.on_menu_over_game) s.hooks.on_menu_over_game(s.hooks.user_data, false);
    s.over_game = false;

    if ((s.pending_restart_bits != 0 || s.session_restart_pending) &&
        !is_netplay_locked(s) && s.host && s.host->request_exit) {
        /* A relaunch skips what the end of the program saves. When the save fails its own message says why, and the
         * setting, which is stored, waits for the next start. */
        if (tk_pc_save_on_clean_shutdown() != TK_PC_SAVE_OK) return;
        s.pending_restart_bits = 0;
        s.session_restart_pending = false;
        s.host->request_exit(PSX_MENU_EXIT_RELAUNCH);
    }
}

void request_toggle_locked(ProviderState &s, uint32_t initiating_device_id) {
    if (s.open) {
        const TkMenuCloseReason reason =
            (initiating_device_id == TK_DEVICE_ID_KEYBOARD)
                ? TK_MENU_CLOSE_F1
                : TK_MENU_CLOSE_PAD_CHORD;
        close_menu_now_locked(s, reason, initiating_device_id);
        return;
    }

    if (s.open_queued) {
        s.open_queued = false;
        s.queued_initiator = TK_DEVICE_ID_NONE;
        return;
    }

    if (current_context_locked(s) == TK_CONTEXT_RUNTIME_GAME && !is_safe_to_pause_locked(s)) {
        s.open_queued = true;
        s.queued_initiator = initiating_device_id;
        return;
    }

    open_menu_now_locked(s, initiating_device_id);
}

/* ---- Display 15-second Preview helpers ---- */

bool begin_display_preview_locked(ProviderState &s, const TkDisplaySettings &candidate) {
    if (!tk_settings_begin_preview(&s.preview, &s.settings, &candidate)) return false;
    drop_question_locked(s);
    clear_nav_repeat_locked(s);
    s.trial_text = "Display settings";
    ++s.pointer_serial;
    apply_display_live_locked(s);
    return true;
}

bool confirm_display_preview_locked(ProviderState &s) {
    if (!trying(s) || !tk_settings_confirm_preview(&s.preview, &s.settings)) return false;
    save_committed_settings_locked(s);
    ++s.pointer_serial;
    set_status_locked(s, "The new display settings are kept.");
    s.status.tone = Tone::Good;
    sound_locked(s, TK_MENU_SND_ACCEPT);
    return true;
}

bool revert_display_preview_locked(ProviderState &s, bool from_timeout) {
    if (!from_timeout && (!trying(s) || !tk_settings_revert_preview(&s.preview, &s.settings))) return false;
    apply_display_live_locked(s);
    ++s.pointer_serial;
    set_status_locked(s, from_timeout ? "Not confirmed in time: the display is as it was before." : "The display is as it was before.");
    sound_locked(s, TK_MENU_SND_BACK);
    return true;
}

/* ---- What single rows do (main thread only) ---- */

void set_audio_device_locked(ProviderState &s, const char *id) {
    std::snprintf(s.settings.audio.output_device_id, sizeof(s.settings.audio.output_device_id), "%s", id);
    tell_audio_device_locked(s);
    apply_audio_to_host_locked(s);
}

TkSeatConfig &seat_config(ProviderState &s) {
    return s.settings.controls.seats[s.selected_seat < TK_SETTINGS_MAX_SEATS ? s.selected_seat : 0u];
}

void select_seat_locked(ProviderState &s, int seat) {
    const int n = static_cast<int>(TK_SETTINGS_MAX_SEATS);
    s.selected_seat = static_cast<uint32_t>((seat % n + n) % n);
    drop_question_locked(s);
    s.undo.on = false;
    touch_locked(s);
}

void identify_seat_locked(ProviderState &s) {
    const uint32_t seat = s.selected_seat < TK_SETTINGS_MAX_SEATS ? s.selected_seat : 0u;
    bool pulsed = false;
    if (s.has_hooks && s.hooks.seat_identify) {
        pulsed = s.hooks.seat_identify(s.hooks.user_data, seat, 350);
    } else if (s.builtin_pads[seat].connected) {
        pulse_pad_rumble_locked(s, s.builtin_pads[seat].instance_id, 350);
        pulsed = true;
    }
    if (!pulsed) { refuse_locked(s, ROW_CTL_IDENTIFY, "No controller is connected to this seat."); return; }
    set_status_locked(s, ("The controller of Player " + std::to_string(seat + 1u) + " vibrates.").c_str());
}

void swap_seats_locked(ProviderState &s) {
    const uint32_t seat = s.selected_seat < TK_SETTINGS_MAX_SEATS ? s.selected_seat : 0u, next = (seat + 1u) % TK_SETTINGS_MAX_SEATS;
    if (s.has_hooks && s.hooks.seat_swap) {
        if (!s.hooks.seat_swap(s.hooks.user_data, seat, next)) {
            refuse_locked(s, ROW_CTL_SWAP, "One of the two needs a controller, and Player 1 must keep one or the keyboard.");
            return;
        }
    } else {
        std::swap(s.builtin_pads[seat], s.builtin_pads[next]);
    }
    /* Controllers change hands; bindings and keyboard stay with the seat. */
    TkSeatConfig &a = s.settings.controls.seats[seat], &b = s.settings.controls.seats[next];
    std::swap(a.preferred_device_guid, b.preferred_device_guid);
    std::swap(a.preferred_device_serial, b.preferred_device_serial);
    apply_controls_to_host_locked(s);
    char msg[96];
    std::snprintf(msg, sizeof(msg), "Player %u and Player %u have swapped controllers.", seat + 1u, next + 1u);
    set_status_locked(s, msg);
}

/* ---- Waiting for a new button or key ---- */

constexpr double kCatchSec = 8.0;
void catch_binding_locked(ProviderState &s, int button, bool pad, bool key) {
    clear_nav_repeat_locked(s);
    set_status_locked(s, "");
    s.catching = ProviderState::CATCH_BUTTON;
    s.catch_button = button;
    s.catch_pad = pad;
    s.catch_key = key;
    s.catch_left_sec = kCatchSec;
    s.undo.on = false;
    ++s.pointer_serial;
    touch_locked(s);
}
void catch_switch_key_locked(ProviderState &s) {
    catch_binding_locked(s, -1, false, true);
    s.catching = ProviderState::CATCH_SWITCH_KEY;
}

/* Gives button k a new pad button or key. The other button of the seat that had it takes the old one, and is returned (or -1). */
int give_binding(char (&list)[TK_PS1_BUTTON_COUNT][TK_SETTINGS_BINDING_MAX], int k, const char *token) {
    char fresh[TK_SETTINGS_BINDING_MAX] = {};
    std::snprintf(fresh, sizeof(fresh), "%s", token);
    int other = -1;
    for (int i = 0; fresh[0] && i < static_cast<int>(TK_PS1_BUTTON_COUNT) && other < 0; ++i)
        if (i != k && ascii_ieq(list[i], fresh)) other = i;
    if (other >= 0) std::memcpy(list[other], list[k], sizeof(list[k]));
    std::memcpy(list[k], fresh, sizeof(fresh));
    return other;
}

/* Gives the caught button a new pad button or key. */
void bind_locked(ProviderState &s, const char *token, bool pad) {
    if (!token || !token[0] || std::strlen(token) >= TK_SETTINGS_BINDING_MAX) {
        refuse_locked(s, 0, "This one cannot be used. Choose another.");
        return;
    }
    TkSeatConfig &c = seat_config(s);
    auto &list = pad ? c.pad_bindings : c.key_bindings;
    const int k = s.catch_button, family = pad_family_locked(s, s.selected_seat);
    const auto name = [&](const char *t) { return pad ? pad_words(t, family) : key_words(t); };
    const std::string button = tk_settings_ps1_button_name(static_cast<TkPs1Button>(k));
    char old[TK_SETTINGS_BINDING_MAX];
    std::memcpy(old, list[k], sizeof(old));
    std::string msg = button + " is now " + name(token) + ".";
    if (const int i = give_binding(list, k, token); i >= 0) {
        const std::string other = tk_settings_ps1_button_name(static_cast<TkPs1Button>(i));
        msg += old[0] ? " " + other + " takes " + name(old) + "." : " " + other + " has none now.";
    }
    if (!pad) c.keyboard_fallback = true;
    stop_catching_locked(s, msg.c_str());
    moved_locked(s, ROW_CTL_BIND + k, 0);
    apply_controls_to_host_locked(s);
    sound_locked(s, TK_MENU_SND_ACCEPT);
}

/* ---- Saves ---- */

void select_save_slot_locked(ProviderState &s, int slot) {
    if (s.settings.system.active_save_slot == slot) return;
    const bool asked = s.ask.on && s.ask.row == ROW_SYS_DELETE;
    set_status_locked(s, asked ? "Another slot: nothing is deleted." : "");
    drop_question_locked(s);
    s.undo.on = false;
    s.settings.system.active_save_slot = slot;
    sync_pc_save_settings_locked(s);
    save_committed_settings_locked(s);
    const int kept = tk_pc_save_get_autosave_slot();
    if (s.settings.system.auto_save && kept > 0 && kept != slot && !asked)
        set_status_locked(s, ("Automatic saves stay in Slot " + std::to_string(kept) + " until you load or save Slot " + std::to_string(slot) + ".").c_str());
}

int active_slot(const ProviderState &s) { return std::max(1, std::min<int>(TK_PC_SAVE_SLOT_COUNT, s.settings.system.active_save_slot)); }

void told_save_result_locked(ProviderState &s, int row_id, TkPcSaveResult res, const std::string &done, const char *failed) {
    ++s.pointer_serial;
    touch_locked(s);
    if (res != TK_PC_SAVE_OK) { refuse_locked(s, row_id, (std::string(failed) + ": " + tk_pc_save_result_str(res)).c_str()); return; }
    set_status_locked(s, done.c_str());
    s.status.tone = Tone::Good;
    set_toast_locked(s, done.c_str(), 2.5);
}
void save_game_locked(ProviderState &s) {
    sync_pc_save_settings_locked(s);
    const int slot = active_slot(s);
    told_save_result_locked(s, ROW_SYS_SAVE, tk_pc_save_save_slot(slot, false), "Saved to Slot " + std::to_string(slot), "Save failed");
}
void load_game_locked(ProviderState &s) {
    sync_pc_save_settings_locked(s);
    const int slot = active_slot(s);
    const TkPcSaveResult res = tk_pc_save_load_slot(slot);
    TkPcSaveSlotInfo info{};
    (void)tk_pc_save_peek_slot(slot, &info);
    const std::string number = "Slot " + std::to_string(slot);
    told_save_result_locked(s, ROW_SYS_LOAD, res, info.recovered_from_backup ? number + " was damaged: its backup is loaded" : "Loaded " + number, "Load failed");
}
void delete_slot_locked(ProviderState &s) {
    const int slot = active_slot(s);
    told_save_result_locked(s, ROW_SYS_DELETE, tk_pc_save_delete_slot(slot), "Deleted Slot " + std::to_string(slot), "Delete failed");
}
void card_action_locked(ProviderState &s, int slot, bool format) {
    const auto hook = !s.has_hooks ? nullptr : format ? s.hooks.card_format : s.hooks.card_restore_backup;
    if (hook && hook(s.hooks.user_data, slot, true)) set_status_locked(s, format ? "The card is empty now." : "The backup is back on the card.");
    else refuse_locked(s, 0, format ? "The card could not be formatted." : "There is no good backup of this card.");
}

/* ---- Defaults, and one step back ---- */

void reset_page_locked(ProviderState &s, int page) {
    const TkSettings before = s.settings;
    const auto layouts = pad_layouts_locked(s);
    put_settings_locked(s, page_at_standard_locked(s, page), false);
    if (page == TK_PAGE_CONTROLS) (void)set_pad_layout_locked(s, std::min<uint32_t>(s.selected_seat, TK_SETTINGS_MAX_SEATS - 1), TK_PAD_LAYOUT_STANDARD);
    ++s.pointer_serial;
    offer_undo_locked(s, kResetRow[page], before, 20.0);
    if (page == TK_PAGE_CONTROLS) s.undo.layouts = layouts;
    set_status_locked(s, page == TK_PAGE_CHEATS ? "All cheats are off." : "This page is at its defaults.");
}

void reset_all_locked(ProviderState &s) {
    const TkSettings before = s.settings;
    TkSettings next = standard_settings();
    next.system.active_save_slot = before.system.active_save_slot;      /* else the next autosave */
    next.system.auto_save = before.system.auto_save;                    /* lands in slot 1        */
    next.system.native_pc_saves = before.system.native_pc_saves;
    std::memcpy(next.system.profile_name, before.system.profile_name, sizeof(before.system.profile_name));
    std::memcpy(next.system.language, before.system.language, sizeof(before.system.language));
    next.online = before.online;                                        /* a name and an address, no preference */
    next.audio.buffer_ms = before.audio.buffer_ms;                      /* like the page's own reset */
    for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) {              /* nobody loses his controller */
        TkSeatConfig &c = next.controls.seats[i];
        const TkSeatConfig &was = before.controls.seats[i];
        std::memcpy(c.preferred_device_guid, was.preferred_device_guid, sizeof(was.preferred_device_guid));
        std::memcpy(c.preferred_device_serial, was.preferred_device_serial, sizeof(was.preferred_device_serial));
    }
    const auto layouts = pad_layouts_locked(s);
    put_settings_locked(s, next, false);
    for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) (void)set_pad_layout_locked(s, i, TK_PAD_LAYOUT_STANDARD);
    ++s.pointer_serial;
    offer_undo_locked(s, ROW_SYS_RESET_ALL, before, 20.0);
    s.undo.layouts = layouts;
    set_status_locked(s, "All settings are at their defaults. Your saves are untouched.");
    /* The window and the aspect ratio are tried first, like any change of them. */
    TkDisplaySettings window = next.display;
    window.window_x = s.settings.display.window_x;
    window.window_y = s.settings.display.window_y;
    const TkDisplaySettings &is = s.settings.display;
    const bool same = window.monitor_index == is.monitor_index && window.window_mode == is.window_mode && window.window_width == is.window_width &&
                      window.window_height == is.window_height && window.window_maximized == is.window_maximized &&
                      window.aspect_mode == is.aspect_mode && window.hdr_mode == is.hdr_mode;
    if (!same && begin_display_preview_locked(s, window))
        s.trial_text = "Default window and aspect ratio";
}

void undo_locked(ProviderState &s) {
    if (!s.undo.on || trying(s)) return;
    const TkSettings before = s.undo.before;
    const int row = s.undo.row;
    s.undo.on = false;
    const auto layouts = s.undo.layouts;
    put_settings_locked(s, before, true);
    for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) if (layouts[i] >= 0) (void)set_pad_layout_locked(s, i, layouts[i]);
    moved_locked(s, row, -1);
    ++s.pointer_serial;
    set_status_locked(s, "Taken back.");
    sound_locked(s, TK_MENU_SND_BACK);
}

/* ---- Leaving ---- */

/* True: the save failed, and the player is asked whether to leave all the same. His yes comes back here and passes. */
bool ask_unsaved_locked(ProviderState &s, int row, TkPcSaveResult saved, const char *yes) {
    const int at = saved != TK_PC_SAVE_OK && !s.quit_anyway ? row_at_locked(s, row) : -1;
    if (at < 0) return false;
    ask_locked(s, s.rows.item[static_cast<size_t>(at)]);
    s.ask.lines = { std::string("The game could not be saved: ") + tk_pc_save_result_str(saved) + ".", "What is not saved is lost." };
    s.ask.yes = yes;
    s.quit_anyway = true;
    return true;
}

void restart_game_locked(ProviderState &s, uint32_t device) {
    if (has_session_locked(s) &&
        s.host->session_enabled(PSX_MENU_SESSION_RESTART_GAME)) {
        if (ask_unsaved_locked(s, ROW_SYS_RESTART, tk_pc_save_on_clean_shutdown(), "Restart Anyway")) return;
        if (!s.host->session_set(PSX_MENU_SESSION_RESTART_GAME, 1)) { refuse_locked(s, ROW_SYS_RESTART, "The game cannot be restarted here."); return; }
        s.pending_restart_bits = 0;
        s.session_restart_pending = false;
        close_menu_now_locked(s, TK_MENU_CLOSE_EXTERNAL, device);
        if (s.host->request_exit) s.host->request_exit(PSX_MENU_EXIT_RELAUNCH);
    } else {
        refuse_locked(s, ROW_SYS_RESTART, "The game cannot be restarted here.");
    }
}

void quit_game_locked(ProviderState &s, uint32_t device, bool save_checked, TkPcSaveResult checked_res) {
    const TkPcSaveResult saved = save_checked ? checked_res : tk_pc_save_on_clean_shutdown();
    if (ask_unsaved_locked(s, ROW_SYS_QUIT, saved, "Quit Anyway")) return;
    s.leaving = true;
    s.pending_restart_bits = 0;                 /* no restart on the way out */
    s.session_restart_pending = false;
    close_menu_now_locked(s, TK_MENU_CLOSE_EXTERNAL, device);
    tk_cursor_shutdown(&s.cursor);
    if (s.host && s.host->request_exit) s.host->request_exit(PSX_MENU_EXIT_QUIT);
}

/* ---- Presses ----
 * A row is copied before it acts: what it does builds the rows anew. */

void pick_locked(ProviderState &s, const Item &item, int option, int dir) {
    if (option < 0 || option >= static_cast<int>(item.v.options.size()) || !item.pick) return;
    if (!item.v.options[static_cast<size_t>(option)].enabled) { refuse_locked(s, item.v.id, "Not possible here."); return; }
    drop_question_locked(s);
    if (item.v.widget == Widget::Binding) { item.pick(s, option); sound_locked(s, TK_MENU_SND_CHANGE); return; }
    if (option == item.v.option) return;
    set_status_locked(s, "");
    moved_locked(s, item.v.id, dir);
    item.pick(s, option);
    if (trying(s)) s.trial_text = item.v.label + ": " + item.v.options[static_cast<size_t>(option)].text;
    sound_locked(s, TK_MENU_SND_CHANGE);
}

void slide_locked(ProviderState &s, const Item &item, double value, bool quiet = false) {
    value = std::max(item.v.lo, std::min(item.v.hi, value));
    if (!item.slide || std::fabs(value - item.v.number) < item.grain * 0.01) return;
    drop_question_locked(s);
    set_status_locked(s, "");
    moved_locked(s, item.v.id, value > item.v.number ? 1 : -1);
    item.slide(s, value);
    if (trying(s)) { const int at = row_at_locked(s, item.v.id); if (at >= 0) s.trial_text = item.v.label + ": " + s.rows.item[static_cast<size_t>(at)].v.value; }
    if (!quiet) sound_locked(s, TK_MENU_SND_CHANGE);
}

/* Left and right. held: from a key that stays down; it never goes round, and never tries a display setting. */
void handle_adjust_locked(ProviderState &s, int delta, int times = 1, bool held = false) {
    const int at = chosen_locked(s);
    if (at < 0 || delta == 0 || s.catching != ProviderState::CATCH_NOTHING) return;
    const Item item = s.rows.item[static_cast<size_t>(at)];
    const Row &v = item.v;
    if (trying(s) && !(v.flags & kPreview)) return;
    if (v.widget == Widget::Action || v.widget == Widget::Binding) return;
    if (!v.enabled) { if (!held) refuse_locked(s, v.id, v.why.c_str()); return; }
    if (held && (v.flags & kPreview)) return;
    if (v.widget == Widget::Slider) {
        const double k = (v.number - v.lo) / v.step;        /* from a value between two steps to the next one */
        const double to = v.lo + v.step * (delta > 0 ? std::floor(k + 1e-3) + times : std::ceil(k - 1e-3) - times);
        if (std::max(v.lo, std::min(v.hi, to)) == v.number || (delta > 0 ? v.number >= v.hi : v.number <= v.lo)) {
            if (!held) refuse_locked(s, v.id, "");
            return;
        }
        slide_locked(s, item, to);
        return;
    }
    const int n = static_cast<int>(v.options.size());
    int to = v.option;
    for (int i = 0; i < n; ++i) {
        to += delta;
        if (to < 0 || to >= n) {
            if (held) return;
            to = to < 0 ? n - 1 : 0;
        }
        if (v.options[static_cast<size_t>(to)].enabled) break;
    }
    if (to == v.option || to < 0 || to >= n || !v.options[static_cast<size_t>(to)].enabled) { if (!held) refuse_locked(s, v.id, ""); return; }
    pick_locked(s, item, to, delta);
}

void ask_locked(ProviderState &s, const Item &item) {
    s.ask = Ask{};
    s.quit_anyway = false;
    s.ask.on = true;
    s.ask.row = item.v.id;
    s.ask.since = tk_now_sec();
    s.ask.title = item.v.label + "?";
    s.ask.lines = item.lines;
    s.ask.yes = item.yes;
    s.ask.no = "Cancel";
    clear_nav_repeat_locked(s);
    set_status_locked(s, "");
    ++s.pointer_serial;
    s.view_stale = true;
    sound_locked(s, TK_MENU_SND_CHANGE);
}

void run_locked(ProviderState &s, const Item &item, uint32_t device) {
    const bool anyway = s.quit_anyway;
    drop_question_locked(s);
    s.quit_anyway = anyway;
    s.undo.on = false;
    s.view_stale = true;
    sound_locked(s, TK_MENU_SND_ACCEPT);
    if (item.run) item.run(s, device);
}

void handle_accept_locked(ProviderState &s, uint32_t device) {
    if (s.catching != ProviderState::CATCH_NOTHING) return;
    if (trying(s)) { (void)confirm_display_preview_locked(s); return; }
    const int at = s.ask.on ? row_at_locked(s, s.ask.row) : chosen_locked(s);
    if (at < 0) { drop_question_locked(s); return; }
    const Item item = s.rows.item[static_cast<size_t>(at)];
    if (!item.v.enabled) { drop_question_locked(s); refuse_locked(s, item.v.id, item.v.why.c_str()); return; }
    if (item.v.widget == Widget::Action || item.v.widget == Widget::Binding) {
        if ((item.v.flags & kConfirm) && !s.ask.on) ask_locked(s, item);
        else run_locked(s, item, device);
    } else if (item.v.widget != Widget::Slider) {
        handle_adjust_locked(s, +1);
    }
}

void go_to_page_locked(ProviderState &s, int page, int dir);
/* The window's X. True: the last save failed, and the menu asks about it. A second X closes. */
bool ask_before_close_locked(ProviderState &s) {
    if (s.leaving || (s.quit_anyway && s.ask.on) || !s.attached || is_netplay_locked(s) || current_context_locked(s) != TK_CONTEXT_RUNTIME_GAME ||
        (!s.open && !is_safe_to_pause_locked(s))) return false;
    const TkPcSaveResult saved = tk_pc_save_on_clean_shutdown();
    if (saved == TK_PC_SAVE_OK) return false;
    if (trying(s)) (void)revert_display_preview_locked(s, false);
    if (s.catching != ProviderState::CATCH_NOTHING) stop_catching_locked(s, nullptr);
    drop_question_locked(s);
    if (!s.open) open_menu_now_locked(s, TK_DEVICE_ID_NONE);
    if (s.save_load_panel_mode) { s.save_load_panel_mode = false; enter_page_locked(s); }
    go_to_page_locked(s, TK_PAGE_SYSTEM, 1);
    const int at = row_at_locked(s, ROW_SYS_QUIT);
    if (at < 0) return false;
    choose_locked(s, at, true);
    return ask_unsaved_locked(s, ROW_SYS_QUIT, saved, "Quit Anyway");
}

void handle_back_locked(ProviderState &s, uint32_t closing_device_id) {
    clear_nav_repeat_locked(s);
    if (s.catching != ProviderState::CATCH_NOTHING) {
        stop_catching_locked(s, "Nothing has changed.");
        sound_locked(s, TK_MENU_SND_BACK);
    } else if (trying(s)) {
        (void)revert_display_preview_locked(s, false);
    } else if (s.ask.on) {
        drop_question_locked(s);
        sound_locked(s, TK_MENU_SND_BACK);
    } else {
        close_menu_now_locked(s, TK_MENU_CLOSE_BACK_BUTTON, closing_device_id);
    }
}

void go_to_page_locked(ProviderState &s, int page, int dir) {
    if (trying(s) || s.save_load_panel_mode || page == static_cast<int>(s.page)) return;
    s.page = static_cast<TkSettingPage>(page);
    s.page_dir = dir;
    enter_page_locked(s);
    set_status_locked(s, "");
    if (s.page == TK_PAGE_CONTROLS) refresh_builtin_pads_locked(s);
    sound_locked(s, TK_MENU_SND_CHANGE);
}

void navigate_page_locked(ProviderState &s, int delta) {
    const int n = static_cast<int>(kNumPages);
    go_to_page_locked(s, ((static_cast<int>(s.page) + delta) % n + n) % n, delta < 0 ? -1 : 1);
}

/* Up and down go round, but a held key stops at the ends. A row that is greyed out can be chosen: it says why. */
void navigate_row_locked(ProviderState &s, int delta, bool held = false) {
    if (trying(s) || delta == 0 || s.catching != ProviderState::CATCH_NOTHING) return;
    const int at = chosen_locked(s), n = static_cast<int>(s.rows.item.size());
    if (at < 0) return;
    int to = at + (delta > 0 ? 1 : -1);
    if (to < 0 || to >= n) {
        if (held) return;
        to = to < 0 ? n - 1 : 0;
    }
    choose_locked(s, to, true);
}

/* The first row of the next group, or of this one and then the one before. */
void jump_group_locked(ProviderState &s, int dir) {
    if (trying(s) || s.catching != ProviderState::CATCH_NOTHING) return;
    const int at = chosen_locked(s), n = static_cast<int>(s.rows.group.size());
    if (at < 0) return;
    int g = s.rows.item[static_cast<size_t>(at)].v.group;
    if (dir > 0 || at == s.rows.group[static_cast<size_t>(g)].first) g = ((g + dir) % n + n) % n;
    choose_locked(s, s.rows.group[static_cast<size_t>(g)].first, true);
}

/* One button: this row back to its default, and pressed again while the offer stands, back to what it was. */
void reset_or_undo_locked(ProviderState &s) {
    if (trying(s) || s.catching != ProviderState::CATCH_NOTHING || s.save_load_panel_mode) return;
    drop_question_locked(s);
    if (s.undo.on) { undo_locked(s); return; }
    const int at = chosen_locked(s);
    if (at < 0) return;
    const Item item = s.rows.item[static_cast<size_t>(at)];
    const Row &v = item.v;
    if (!v.enabled) { refuse_locked(s, v.id, v.why.c_str()); return; }
    if (v.standard_text.empty()) { refuse_locked(s, v.id, ""); return; }
    if (!(v.flags & kChanged)) { refuse_locked(s, v.id, "This is the default."); return; }
    const TkSettings before = s.settings;
    const auto layouts = pad_layouts_locked(s);
    if (v.widget == Widget::Slider) {
        slide_locked(s, item, v.standard_number);
    } else if (v.widget == Widget::Binding) {
        const int k = v.id - ROW_CTL_BIND;
        TkSeatConfig &c = seat_config(s);
        const TkSeatConfig &d = standard_settings().controls.seats[&c - s.settings.controls.seats];
        if (!ascii_ieq(c.pad_bindings[k], d.pad_bindings[k])) give_binding(c.pad_bindings, k, d.pad_bindings[k]);
        if (!ascii_ieq(c.key_bindings[k], d.key_bindings[k])) give_binding(c.key_bindings, k, d.key_bindings[k]);
        moved_locked(s, v.id, 0);
        apply_controls_to_host_locked(s);
        sound_locked(s, TK_MENU_SND_CHANGE);
    } else if (v.id == ROW_SYS_SWITCH_KEY) {
        std::memcpy(s.settings.graphics.quick_switch_key, standard_settings().graphics.quick_switch_key, sizeof(s.settings.graphics.quick_switch_key));
        moved_locked(s, v.id, 0);
        applied_locked(s);
        sound_locked(s, TK_MENU_SND_CHANGE);
    } else {
        pick_locked(s, item, v.standard, 0);
    }
    if (!trying(s)) offer_undo_locked(s, v.id, before, 10.0);
    if (v.id == ROW_CTL_LAYOUT) s.undo.layouts = layouts;
}

/* The shortcuts: one button for what a page offers beside its rows. */
void switch_look_locked(ProviderState &s) {
    if (trying(s)) return;
    drop_question_locked(s);
    s.undo.on = false;
    (void)quick_switch_presentation_locked(s);
    sound_locked(s, TK_MENU_SND_CHANGE);
}
void toggle_pad_test_locked(ProviderState &s) {
    s.show_live_input_test = !s.show_live_input_test;
    ++s.pointer_serial;
    s.view_stale = true;
    sound_locked(s, TK_MENU_SND_CHANGE);
}
void next_seat_locked(ProviderState &s, int delta) {
    select_seat_locked(s, static_cast<int>(s.selected_seat) + delta);
    sound_locked(s, TK_MENU_SND_CHANGE);
}
void next_slot_locked(ProviderState &s, int delta) {
    if (!tk_pc_save_is_enabled()) return;
    const int n = TK_PC_SAVE_SLOT_COUNT;
    select_save_slot_locked(s, ((active_slot(s) - 1 + delta) % n + n) % n + 1);
    sound_locked(s, TK_MENU_SND_CHANGE);
}

/* ---- The model the picture is drawn from (tk_menu_view.h) ---- */

void fill_controls_locked(const ProviderState &s, Model &m) {
    const uint32_t shown = s.selected_seat < TK_SETTINGS_MAX_SEATS ? s.selected_seat : 0u;
    for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) {
        const TkMenuSeatStatus st = query_seat_status_locked(s, i);
        Seat seat;
        seat.name = "Player " + std::to_string(i + 1u);
        seat.device = st.device_name[0] ? st.device_name : st.keyboard_active ? "Keyboard" : "Empty";
        seat.shown = i == shown;
        seat.connected = st.occupied && !st.reserved_disconnected;
        seat.lost = st.reserved_disconnected;
        seat.keyboard = st.keyboard_active || tk_settings_seat_keyboard(&s.settings.controls, i);
        m.seats.push_back(std::move(seat));
    }
    if (m.saves || m.page != TK_PAGE_CONTROLS) return;

    const TkMenuSeatStatus st = query_seat_status_locked(s, shown);
    const TkSeatConfig &c = s.settings.controls.seats[shown], &d = standard_settings().controls.seats[shown];
    const int family = pad_family_locked(s, shown);
    const unsigned pressed = ~static_cast<unsigned>(st.mapped_ps1_word) & 0xFFFFu;
    const bool contrast = s.settings.ui.high_contrast;
    TkPadLayout moves{};
    (void)pad_layout_locked(s, shown, &moves);
    for (const int k : kButtonOrder) {
        Binding b;
        b.button = k;
        b.action = tk_pad_action_name(moves.act[k]);
        b.name = tk_settings_ps1_button_name(static_cast<TkPs1Button>(k));
        b.game = pad_prompt(d.pad_bindings[k], 1, contrast);            /* where it sits on a PlayStation pad */
        b.pad = pad_prompt(c.pad_bindings[k], family, contrast);
        b.pad_name = pad_words(c.pad_bindings[k], family);
#if defined(TK_MP_HAS_SDL3)
        b.key = key_prompt(c.key_bindings[k][0] ? static_cast<int>(SDL_GetScancodeFromName(c.key_bindings[k])) : 0);
#endif
        b.key_name = key_words(c.key_bindings[k]);
        b.pad_changed = std::strcmp(c.pad_bindings[k], d.pad_bindings[k]) != 0;
        b.key_changed = std::strcmp(c.key_bindings[k], d.key_bindings[k]) != 0;
        (void)shared_binding_locked(s.settings, shown, k, &b.pad_twice, &b.key_twice);
        b.held = (pressed >> k & 1u) != 0u;
        m.bindings.push_back(std::move(b));
    }
    m.pad.on = s.show_live_input_test;
    m.pad.connected = st.occupied && !st.reserved_disconnected;
    m.pad.device = m.seats[shown].device;
    m.pad.x = std::max(-1.0f, std::min(1.0f, st.left_x));
    m.pad.y = std::max(-1.0f, std::min(1.0f, st.left_y));
    m.pad.lt = std::max(0.0f, std::min(1.0f, st.lt_value));
    m.pad.rt = std::max(0.0f, std::min(1.0f, st.rt_value));
    m.pad.dead = c.stick_deadzone;
    m.pad.enter = c.stick_enter_threshold;
    m.pad.press = c.trigger_enter_threshold;
    m.pad.stick = st.stick_dpad_mask;
    m.pad.game = pressed;
    m.pad.raw = st.raw_buttons_held;
}

void fill_slots_locked(const ProviderState &s, Model &m) {
    if (!tk_pc_save_is_enabled()) return;
    for (int i = 1; i <= TK_PC_SAVE_SLOT_COUNT; ++i) {
        TkPcSaveSlotInfo info{};
        (void)tk_pc_save_peek_slot(i, &info);
        Slot slot;
        slot.number = i;
        slot.active = i == active_slot(s);
        slot.used = info.occupied;
        slot.damaged = info.corrupt;
        slot.autosaved = info.occupied && info.auto_saved;
        slot.recovered = info.occupied && info.recovered_from_backup;
        slot.title = "Slot " + std::to_string(i);
        slot.detail = info.corrupt ? (info.unreadable ? "Cannot be read" : "Damaged") : !info.occupied ? "Empty" : info.summary[0] ? info.summary : "Saved";
        slot.when = when_words(info);
        slot.unlocked = static_cast<int>(info.unlocked_count);
        slot.records = static_cast<int>(info.records_count);
        m.slots.push_back(std::move(slot));
    }
}

void add_hint(Model &m, Act act, std::string text, Prompt a, Prompt b = Prompt{}) {
    if (!has_prompt(a) && !has_prompt(b)) return;            /* no such button on this device */
    Hint h;
    h.act = act;
    h.text = std::move(text);
    h.prompt = std::move(a);
    h.prompt2 = std::move(b);
    m.hints.push_back(std::move(h));
}

/* In the order of what a player needs first: a narrow picture leaves out the last ones. */
void fill_hints_locked(const ProviderState &s, const Row *row, Model &m) {
    constexpr int kEscape = 41, kDelete = 76;                /* SDL scancodes */
    if (s.catching != ProviderState::CATCH_NOTHING) { add_hint(m, Act::Cancel, "Cancel", key_prompt(kEscape)); return; }
    const Prompt yes = menu_prompt(TK_PROMPT_ACCEPT), no = menu_prompt(TK_PROMPT_BACK);
    if (trying(s)) { add_hint(m, Act::Keep, "Keep", yes); add_hint(m, Act::Revert, "Take Back", no); return; }
    if (s.ask.on) { add_hint(m, Act::Yes, s.ask.yes, yes); add_hint(m, Act::No, s.ask.no, no); return; }

    if (row && (row->widget == Widget::Action || row->widget == Widget::Binding))
        add_hint(m, Act::Accept, row->widget == Widget::Binding ? "New Button" : "Select", yes);
    else add_hint(m, Act::Change, "Change", menu_prompt(TK_PROMPT_LESS), menu_prompt(TK_PROMPT_MORE));
    add_hint(m, Act::Move, "Choose", menu_prompt(TK_PROMPT_UP), menu_prompt(TK_PROMPT_DOWN));
    add_hint(m, Act::Back, m.saves ? "Back" : "Close", no);
    if (m.saves) { add_hint(m, Act::Slot, "Slot", menu_prompt(TK_PROMPT_TRIGGER_PREV), menu_prompt(TK_PROMPT_TRIGGER_NEXT)); return; }
    add_hint(m, Act::Page, "Page", menu_prompt(TK_PROMPT_PAGE_PREV), menu_prompt(TK_PROMPT_PAGE_NEXT));
    const Prompt west = menu_prompt(TK_PROMPT_WEST), reset = has_prompt(west) ? west : key_prompt(kDelete);
    if (s.undo.on) add_hint(m, Act::Undo, "Undo", reset);
    else add_hint(m, Act::Reset, "Default", reset);
    const Prompt north = menu_prompt(TK_PROMPT_NORTH), prev = menu_prompt(TK_PROMPT_TRIGGER_PREV), next = menu_prompt(TK_PROMPT_TRIGGER_NEXT);
    const bool keys = s.last_auto_prompt == TK_THEME_PROMPT_KEYBOARD || resolve_prompt_style_locked(s) == TK_THEME_PROMPT_KEYBOARD;
    if (m.page == TK_PAGE_VIDEO) add_hint(m, Act::Switch, m.remaster ? "Original" : "Remaster", north);
    if (m.page == TK_PAGE_CONTROLS) {
        if (!keys) add_hint(m, Act::PadTest, s.show_live_input_test ? "Hide Test" : "Test", north);
        add_hint(m, Act::Seat, "Player", prev, next);
    } else if (m.page == TK_PAGE_SYSTEM) {
        if (tk_pc_save_is_enabled()) add_hint(m, Act::Slot, "Slot", prev, next);
    } else {
        add_hint(m, Act::Group, "Section", prev, next);
    }
}

void publish_view_locked(ProviderState &s) {
    s.view_stale = false;
    s.view_age_sec = 0.0;
    const auto m = std::make_shared<Model>();
    const double now = tk_now_sec();
    const TkSettings &set = s.settings;
    m->serial = ++s.view_serial;
    m->phase = s.phase;
    m->phase_since = s.phase_since;
    m->size = set.display.ui_scale;
    m->text_size = set.ui.text_scale;
    m->safe_area = set.ui.safe_area_pct / 100.0f;
    m->contrast = set.ui.high_contrast;
    m->calm = set.ui.reduce_flashes;
    m->remaster = set.presentation == TK_PRESENTATION_REMASTER;
    m->status = s.status;
    if (s.toast_remaining_sec > 0.0) { m->toast.text = s.toast_text; m->toast.since = s.toast_since; m->toast.until = now + s.toast_remaining_sec; }
    if (set.system.show_fps_overlay) {
        TkMenuPerfStats perf{};
        const bool known = s.has_hooks && s.hooks.get_perf_stats && s.hooks.get_perf_stats(s.hooks.user_data, &perf) && perf.valid;
        m->rate.on = true;
        m->rate.fps = known ? static_cast<float>(perf.fps) : picture_clock().fps.load();
        m->rate.ms = known ? static_cast<float>(perf.frame_time_ms) : picture_clock().ms.load();
        m->rate.worst_ms = known ? static_cast<float>(perf.p95_frame_time_ms) : picture_clock().worst_ms.load();
    }

    const TkResolvedViewport vp = tk_window_resolve_viewport(&s.window_mgr, std::max(1, picture_clock().w.load()), std::max(1, picture_clock().h.load()));
    if (s.phase != Phase::Closed) {
        const std::vector<Item> &rows = rows_now_locked(s);
        s.view_stale = false;
        m->saves = s.save_load_panel_mode;
        m->title = m->saves ? "Save / Load" : "PC Settings";
        m->state = current_context_locked(s) == TK_CONTEXT_HOST_IMPORT ? "Setup" : is_netplay_locked(s) ? "Online" : "Paused";
        for (int i = 0; i < static_cast<int>(kNumPages); ++i) m->pages.push_back(tk_settings_page_name(static_cast<TkSettingPage>(i)));
        m->page = static_cast<int>(s.page);
        m->page_since = s.page_since;
        m->page_dir = s.page_dir;
        m->groups = s.rows.group;
        m->rows.reserve(rows.size());
        for (const Item &i : rows) m->rows.push_back(i.v);
        m->selected = chosen_locked(s);
        m->selected_since = s.selected_since;
        m->moved_row = s.moved_row; m->moved_dir = s.moved_dir; m->moved_since = s.moved_since;
        m->refused_row = s.refused_row; m->refused_since = s.refused_since;
        m->follow = s.follow;
        m->wheel = s.wheel;
        m->ask = s.ask;
        if (trying(s)) {
            m->trial.on = true;
            m->trial.what = s.trial_text;
            m->trial.until = now + s.preview.remaining_sec;
            m->trial.total = static_cast<float>(TK_SETTINGS_PREVIEW_SECONDS);
        }
        if (s.catching != ProviderState::CATCH_NOTHING) {
            Capture &c = m->capture;
            c.on = true;
            c.pad = s.catch_pad;
            c.key = s.catch_key;
            c.seat = static_cast<int>(s.selected_seat);
            c.button = s.catch_button;
            c.what = s.catch_button >= 0 ? tk_settings_ps1_button_name(static_cast<TkPs1Button>(s.catch_button)) : "Quick Switch Key";
            c.until = now + s.catch_left_sec;
            c.total = static_cast<float>(kCatchSec);
        }
        if (s.pending_restart_bits != 0 || s.session_restart_pending)
            m->pending = is_netplay_locked(s) ? "What you changed applies after the match." : "The game restarts when you close this menu: something you changed needs it.";
        if (m->page == TK_PAGE_VIDEO || m->saves) m->lighting = lighting_words_locked(s);
        m->seat = static_cast<int>(s.selected_seat);
        fill_controls_locked(s, *m);
        fill_slots_locked(s, *m);
        fill_hints_locked(s, m->selected >= 0 ? &m->rows[static_cast<size_t>(m->selected)] : nullptr, *m);
        float x = 0.0f, y = 0.0f;
        if (s.open && set.controls.mouse_ui_nav && tk_cursor_get_software_pointer(&s.cursor, &x, &y)) {
            m->mouse.on = true;
            m->mouse.x = x * vp.pixel_density;
            m->mouse.y = y * vp.pixel_density;
            m->mouse.grab = s.grab_row;
        }
    }

    ViewStore &v = view_store();
    std::shared_ptr<const Model> old = m;                    /* let go outside of the lock */
    std::lock_guard<std::mutex> lk(v.mu);
    v.model.swap(old);
    v.pointer_serial = s.pointer_serial;
    v.viewport = vp;
}

/* ---- The mouse: what lies under it comes from the picture (tk_menu_view_hit) ---- */

void drag_locked(ProviderState &s, float fraction, bool first) {
    const int at = row_at_locked(s, s.grab_row);
    if (at < 0) { s.grab_row = 0; return; }
    const Item item = s.rows.item[static_cast<size_t>(at)];
    if (!item.slide || !item.v.enabled) { s.grab_row = 0; return; }
    const double f = std::max(0.0, std::min(1.0, static_cast<double>(fraction)));
    const double value = item.v.lo + std::round(f * (item.v.hi - item.v.lo) / item.grain) * item.grain;
    const double now = tk_now_sec();
    const bool quiet = !first && now - s.drag_sound_at < 0.06;
    if (std::fabs(value - item.v.number) < item.grain * 0.5) return;
    if (!quiet) s.drag_sound_at = now;
    slide_locked(s, item, value, quiet);
}

/* A click on one of the actions at the lower edge. */
void click_act_locked(ProviderState &s, Act act) {
    switch (act) {
    case Act::Accept: handle_accept_locked(s, TK_DEVICE_ID_KEYBOARD); break;
    case Act::Change: handle_adjust_locked(s, +1); break;
    case Act::Move:   navigate_row_locked(s, +1); break;
    case Act::Back: case Act::Cancel: case Act::No: case Act::Revert: handle_back_locked(s, TK_DEVICE_ID_KEYBOARD); break;
    case Act::Yes: case Act::Keep: handle_accept_locked(s, TK_DEVICE_ID_KEYBOARD); break;
    case Act::Page:   navigate_page_locked(s, +1); break;
    case Act::Reset: case Act::Undo: reset_or_undo_locked(s); break;
    case Act::Identify: identify_seat_locked(s); break;
    case Act::PadTest: toggle_pad_test_locked(s); break;
    case Act::Switch: switch_look_locked(s); break;
    case Act::Seat:   next_seat_locked(s, +1); break;
    case Act::Slot:   next_slot_locked(s, +1); break;
    case Act::Group:  jump_group_locked(s, +1); break;
    }
}

void click_locked(ProviderState &s, Hit kind, int row, int option, float fraction) {
    const Act act = kind == Hit::Hint && option >= 0 && option <= static_cast<int>(Act::Cancel) ? static_cast<Act>(option) : Act::Move;
    if (s.catching != ProviderState::CATCH_NOTHING || trying(s) || s.ask.on) {          /* only its own answers count */
        const bool yes = kind == Hit::Yes || (kind == Hit::Hint && (act == Act::Yes || act == Act::Keep));
        const bool no = kind == Hit::No || (kind == Hit::Hint && (act == Act::No || act == Act::Revert || act == Act::Cancel));
        if (yes) handle_accept_locked(s, TK_DEVICE_ID_KEYBOARD);
        else if (no || s.ask.on) handle_back_locked(s, TK_DEVICE_ID_KEYBOARD);          /* and beside a question is "no" */
        return;
    }
    if (kind == Hit::Page) {
        if (option >= 0 && option < static_cast<int>(kNumPages)) go_to_page_locked(s, option, option < static_cast<int>(s.page) ? -1 : 1);
        return;
    }
    if (kind == Hit::Hint) { click_act_locked(s, act); return; }
    if (kind == Hit::Seat) { if (option >= 0 && option != static_cast<int>(s.selected_seat)) { select_seat_locked(s, option); sound_locked(s, TK_MENU_SND_CHANGE); } return; }
    if (kind == Hit::Slot) {
        if (option >= 0 && option < TK_PC_SAVE_SLOT_COUNT && option + 1 != active_slot(s)) { select_save_slot_locked(s, option + 1); sound_locked(s, TK_MENU_SND_CHANGE); }
        return;
    }
    if (kind != Hit::Row && kind != Hit::Less && kind != Hit::More && kind != Hit::Option && kind != Hit::Slider) return;
    const int at = row_at_locked(s, row);
    if (at < 0) return;
    choose_locked(s, at, false);
    const Item item = s.rows.item[static_cast<size_t>(at)];
    const bool presses = item.v.widget == Widget::Action || item.v.widget == Widget::Toggle || item.v.widget == Widget::Binding;
    if (!item.v.enabled) { refuse_locked(s, row, item.v.why.c_str()); return; }
    if (kind == Hit::Slider) { s.grab_row = row; s.grab_ends = false; s.view_stale = true; drag_locked(s, fraction, true); }
    else if (kind == Hit::Option) pick_locked(s, item, option, option < item.v.option ? -1 : 1);
    else if (kind == Hit::Less || kind == Hit::More) {
        handle_adjust_locked(s, kind == Hit::Less ? -1 : 1);
        if (s.mouse_down) set_nav_repeat_locked(s, kind == Hit::Less ? -1 : 1, 0);      /* and on, while it is held */
    } else if (presses) handle_accept_locked(s, TK_DEVICE_ID_KEYBOARD);
}

void tick_mouse_locked(ProviderState &s, double dt) {
    if (!s.open || !s.settings.controls.mouse_ui_nav) { s.press.on = false; s.grab_row = 0; s.hover_serial = 0; return; }
    ViewStore &v = view_store();
    Hit kind; int row, option; float fraction; unsigned serial;
    {
        std::lock_guard<std::mutex> lk(v.mu);
        kind = v.hit.kind; row = v.hit.row; option = v.hit.option; fraction = v.hit.fraction; serial = v.hit.serial;
    }
    if (s.grab_row) {
        if (kind == Hit::Slider && row == s.grab_row && serial >= s.press.serial) drag_locked(s, fraction, false);
        s.grab_end_sec += dt;
        if (s.grab_ends && (serial >= s.grab_end_serial || s.grab_end_sec > 0.25)) {     /* where it was let go has been told */
            s.grab_row = 0;
            s.grab_ends = false;
            s.view_stale = true;
        }
    } else if (s.press.on) {
        s.press.age_sec += dt;
        if (serial >= s.press.serial) {
            s.press.on = false;
            click_locked(s, kind, row, option, fraction);
            if (s.grab_row && !s.mouse_down) { s.grab_ends = true; s.grab_end_sec = 0.0; s.grab_end_serial = s.press.serial; }
        } else if (s.press.age_sec > 0.5) {
            s.press.on = false;                 /* nobody draws, or nobody tells */
        }
    } else if (s.hover_serial && serial >= s.hover_serial) {
        s.hover_serial = 0;
        if (s.catching != ProviderState::CATCH_NOTHING || trying(s) || s.ask.on) return;
        if (kind != Hit::Row && kind != Hit::Less && kind != Hit::More && kind != Hit::Option && kind != Hit::Slider) return;
        const int at = row_at_locked(s, row);
        if (at >= 0 && at != chosen_locked(s)) choose_locked(s, at, false);
    }
}

/* ---- Main-thread periodic tick ---- */

/* A held key: slowly at first, on a long slider then in larger and larger strides, end to end in about four seconds. */
int stride_locked(ProviderState &s) {
    const int at = chosen_locked(s);
    if (at < 0 || s.repeat_dx == 0) return 1;
    const Row &v = s.rows.item[static_cast<size_t>(at)].v;
    if (v.widget != Widget::Slider || !(v.step > 0.0) || s.repeat_held_sec < 0.8) return 1;
    const double most = 2.0 * (v.hi - v.lo) / v.step / 26.0 - 1.0;
    return std::max(1, static_cast<int>(std::lround(1.0 + (most - 1.0) * std::min(1.0, (s.repeat_held_sec - 0.8) / 2.2))));
}

void tick_repeat_locked(ProviderState &s, double dt) {
    if (!s.open || trying(s) || s.catching != ProviderState::CATCH_NOTHING || (s.repeat_dx == 0 && s.repeat_dy == 0) || dt <= 0.0) return;
    dt = std::min(dt, 0.25);
    s.repeat_timer_sec += dt;
    s.repeat_held_sec += dt;
    if (!s.repeat_active) {
        if (s.repeat_timer_sec < kNavRepeatDelaySec) return;
        s.repeat_active = true;
        s.repeat_timer_sec += kNavRepeatIntervalSec - kNavRepeatDelaySec;
    }
    for (int guard = 0; s.repeat_timer_sec >= kNavRepeatIntervalSec && guard < 5; ++guard) {
        s.repeat_timer_sec -= kNavRepeatIntervalSec;
        if (s.repeat_dy != 0) navigate_row_locked(s, s.repeat_dy, true);
        else handle_adjust_locked(s, s.repeat_dx, stride_locked(s), true);
    }
}

/* The engine leaves out a picture that is like the one before. What lies over it changes all the same: the menu goes
 * away, a message comes and goes. On a screen of the game that stands still, that picture has to be asked for. In the
 * pause pictures come by themselves; after a change the engine lights a few, and an upscaler may need more of them. */
void keep_pictures_coming_locked(ProviderState &s, double dt) {
    const Picture &p = picture();
    const uint32_t drawn = p.drawn.load();
    const bool wanted = s.phase != Phase::Closed || s.toast_remaining_sec > 0.0 || p.covered.load();
    if (!wanted || s.paused_by_menu || s.focus_paused || drawn != s.pictures_seen) {
        if (!wanted) s.standing_still = false;
        s.pictures_seen = drawn;
        s.ticks_without = 0;
        s.sec_without = 0.0;
        if (s.open && s.paused_by_menu && s.has_hooks && s.hooks.picture_unsettled && s.hooks.request_present && s.hooks.picture_unsettled(s.hooks.user_data))
            s.hooks.request_present(s.hooks.user_data);
        return;
    }
    s.sec_without += dt;
    if (++s.ticks_without < 4 || s.sec_without < 0.07) {        /* a slow game shows every picture twice or more */
        if (!s.standing_still) return;
    }
    s.standing_still = true;
    if (s.has_hooks && s.hooks.request_present) s.hooks.request_present(s.hooks.user_data);
}

void tick_main_thread_locked(ProviderState &s, double dt_sec) {
    if (dt_sec < 0.0 || !std::isfinite(dt_sec)) dt_sec = 0.0;
    /* True once, when `left` runs out. */
    const auto runs_out = [dt_sec](double &left) {
        if (left <= 0.0 || dt_sec <= 0.0) return false;
        left -= dt_sec;
        if (left > 0.0) return false;
        left = 0.0;
        return true;
    };

    /* 1. Flush queued safe-boundary open request once CD & memcard are idle. */
    if (!s.open && s.open_queued && is_safe_to_pause_locked(s)) open_menu_now_locked(s, s.queued_initiator);

    /* 2. The 15 seconds of a display setting, and everything else that ends by itself. */
    if (trying(s) && dt_sec > 0.0 && tk_settings_tick_preview(&s.preview, &s.settings, dt_sec) == TK_PREVIEW_REVERTED_TIMEOUT)
        (void)revert_display_preview_locked(s, true);
    if (runs_out(s.toast_remaining_sec)) { s.toast_text.clear(); s.view_stale = true; }
    if (runs_out(s.status_left_sec)) { s.status = Note{}; s.view_stale = true; }
    if (s.undo.on && !trying(s) && runs_out(s.undo.left_sec)) { s.undo.on = false; s.view_stale = true; }
    if (s.catching != ProviderState::CATCH_NOTHING && runs_out(s.catch_left_sec)) {
        stop_catching_locked(s, "Nothing was pressed: nothing has changed.");
        sound_locked(s, TK_MENU_SND_BACK);
    }

    /* 3. Held directions, and the mouse. */
    tick_repeat_locked(s, dt_sec);
    tick_mouse_locked(s, dt_sec);

    /* 4. Stop timed Identify rumble pulse when elapsed. */
    if (runs_out(s.identify_rumble_remaining_sec)) {
#if defined(TK_MP_HAS_SDL3)
        if (s.identify_rumble_device_id != 0) {
            SDL_Gamepad *gp = SDL_GetGamepadFromID(static_cast<SDL_JoystickID>(s.identify_rumble_device_id));
            if (gp) (void)SDL_RumbleGamepad(gp, 0, 0, 0);
        }
#endif
        s.identify_rumble_device_id = 0;
    }

    /* A layout of the buttons was chosen on the game's own page, or came with a saved game: say so,
     * but not into this menu or in the place of another message ("Loaded Slot 2"), which would take it away unread. */
    const bool may_tell = !s.open && s.phase == Phase::Closed && (s.toast_remaining_sec <= 0.0 || s.toast_text == s.layout_news);
    if (char news[192]; s.has_hooks && s.hooks.pad_layout_news && s.hooks.pad_layout_news(s.hooks.user_data, may_tell ? &s.settings.controls.layouts_told : nullptr, news, sizeof(news))) {
        s.layout_news = news;
        set_toast_locked(s, news, 7.0);
        save_committed_settings_locked(s);
    }

    /* 5. The settings file, half a second after the last change. */
    if (s.save_due && (s.save_left_sec -= dt_sec) <= 0.0) flush_save_locked(s);
    tk_menu_sound_tick();

    /* 6. The picture. */
    if (s.phase == Phase::Opening || s.phase == Phase::Closing) {
        s.phase_age_sec += dt_sec;
        const bool opening = s.phase == Phase::Opening;
        if (s.phase_age_sec >= (opening ? kOpenSec : kCloseSec)) {
            s.phase = opening ? Phase::Open : Phase::Closed;
            if (!opening) { s.save_load_panel_mode = false; s.rows_stale = true; }
            s.view_stale = true;
        }
    }
    s.view_age_sec += dt_sec;
    if (s.open) {
        s.video_age_sec += dt_sec;
        if (s.video_age_sec >= 1.0) refresh_video_info_locked(s);
        /* Controllers come and go, and the pad test moves. */
        if (s.view_age_sec >= 0.1) touch_locked(s);
        else if (s.page == TK_PAGE_CONTROLS && s.view_age_sec >= 0.008) s.view_stale = true;
    } else if (s.settings.system.show_fps_overlay && s.view_age_sec >= 0.25) {
        s.view_stale = true;
    }
    if (s.view_stale) publish_view_locked(s);
    keep_pictures_coming_locked(s, dt_sec);
}

/* ---- SDL3 Event Sink (P3, main thread) ---- */

#if defined(TK_MP_HAS_SDL3)
uint16_t sdl_to_tk_mod(SDL_Keymod m) {
    uint16_t out = TK_KEYMOD_NONE;
    if (m & SDL_KMOD_CTRL)  out |= TK_KEYMOD_CTRL;
    if (m & SDL_KMOD_ALT)   out |= TK_KEYMOD_ALT;
    if (m & SDL_KMOD_SHIFT) out |= TK_KEYMOD_SHIFT;
    if (m & SDL_KMOD_GUI)   out |= TK_KEYMOD_GUI;
    return out;
}

void update_builtin_pad_axis_locked(ProviderState &s,
                                    uint32_t instance_id,
                                    SDL_GamepadAxis axis,
                                    int16_t value) {
    for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) {
        BuiltinPadSlot &slot = s.builtin_pads[i];
        if (!slot.connected || slot.instance_id != instance_id) continue;
        const TkSeatConfig &cfg = s.settings.controls.seats[i];
        if (axis == SDL_GAMEPAD_AXIS_LEFTX) slot.lx = value;
        else if (axis == SDL_GAMEPAD_AXIS_LEFTY) slot.ly = value;
        else if (axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER) {
            slot.lt = value;
            const float norm = std::max(0.0f, static_cast<float>(value) / 32767.0f);
            if (!slot.lt_digital && norm >= cfg.trigger_enter_threshold) slot.lt_digital = true;
            else if (slot.lt_digital && norm < cfg.trigger_exit_threshold) slot.lt_digital = false;
        } else if (axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) {
            slot.rt = value;
            const float norm = std::max(0.0f, static_cast<float>(value) / 32767.0f);
            if (!slot.rt_digital && norm >= cfg.trigger_enter_threshold) slot.rt_digital = true;
            else if (slot.rt_digital && norm < cfg.trigger_exit_threshold) slot.rt_digital = false;
        }
        const float fx = static_cast<float>(slot.lx) / 32767.0f;
        const float fy = static_cast<float>(slot.ly) / 32767.0f;
        const float r = std::sqrt(fx * fx + fy * fy);
        const float thresh = (slot.stick_dpad_mask != 0)
                                 ? cfg.stick_exit_threshold
                                 : std::max(cfg.stick_deadzone, cfg.stick_enter_threshold);
        if (r < thresh) {
            slot.stick_dpad_mask = 0;
        } else {
            uint8_t m = 0;
            const float ux = fx / r;
            const float uy = fy / r;
            if (uy < -0.38f) m |= 1u << 0;
            if (ux >  0.38f) m |= 1u << 1;
            if (uy >  0.38f) m |= 1u << 2;
            if (ux < -0.38f) m |= 1u << 3;
            slot.stick_dpad_mask = m;
        }
        break;
    }
}

/* A key while the menu waits for one. */
void caught_key_locked(ProviderState &s, SDL_Scancode code) {
    if (code == SDL_SCANCODE_ESCAPE) { handle_back_locked(s, TK_DEVICE_ID_KEYBOARD); return; }
    if (!s.catch_key) return;
    const char *name = SDL_GetScancodeName(code);
    if (!name || !name[0] || std::strlen(name) >= TK_SETTINGS_BINDING_MAX) { refuse_locked(s, 0, "This key cannot be used. Choose another."); return; }
    if (code == SDL_SCANCODE_F1 || code == SDL_SCANCODE_F10) { refuse_locked(s, 0, code == SDL_SCANCODE_F1 ? "F1 opens this menu. Choose another key." : "F10 opens this menu. Choose another key."); return; }
    if (s.catching == ProviderState::CATCH_BUTTON) {
        if (code == resolve_quick_switch_scancode(s.settings.graphics.quick_switch_key)) {
            refuse_locked(s, 0, "This key changes between Original and Remaster. Choose another.");
            return;
        }
        for (const SDL_Scancode t : { SDL_SCANCODE_F5, SDL_SCANCODE_KP_PLUS, SDL_SCANCODE_KP_MINUS })      /* quick save, volume */
            if (t == code) { refuse_locked(s, 0, "The program uses this key itself. Choose another."); return; }
        bind_locked(s, name, false);
        return;
    }
    /* The quick switch key works in the game and in here: it must not be a key either of them needs. */
    static const SDL_Scancode taken[] = {
        SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT, SDL_SCANCODE_W, SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D,
        SDL_SCANCODE_Q, SDL_SCANCODE_E, SDL_SCANCODE_RETURN, SDL_SCANCODE_KP_ENTER, SDL_SCANCODE_SPACE, SDL_SCANCODE_TAB, SDL_SCANCODE_BACKSPACE,
        SDL_SCANCODE_PAGEUP, SDL_SCANCODE_PAGEDOWN, SDL_SCANCODE_HOME, SDL_SCANCODE_END, SDL_SCANCODE_DELETE,
        SDL_SCANCODE_LCTRL, SDL_SCANCODE_RCTRL, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT, SDL_SCANCODE_LALT, SDL_SCANCODE_RALT, SDL_SCANCODE_LGUI, SDL_SCANCODE_RGUI,
    };
    for (const SDL_Scancode t : taken) if (t == code) { refuse_locked(s, 0, "This menu needs that key itself. Choose another."); return; }
    for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) {
        const TkSeatConfig &c = s.settings.controls.seats[i];
        for (int k = 0; tk_settings_seat_keyboard(&s.settings.controls, i) && k < static_cast<int>(TK_PS1_BUTTON_COUNT); ++k)
            if (ascii_ieq(c.key_bindings[k], name)) {
                refuse_locked(s, 0, ("Player " + std::to_string(i + 1u) + " plays with this key. Choose another.").c_str());
                return;
            }
    }
    std::memset(s.settings.graphics.quick_switch_key, 0, sizeof(s.settings.graphics.quick_switch_key));
    std::snprintf(s.settings.graphics.quick_switch_key, sizeof(s.settings.graphics.quick_switch_key), "%s", name);
    s.quick_switch_key_held = true;             /* it is down now: its release is not the game's */
    stop_catching_locked(s, (key_words(name) + " changes between Original and Remaster now.").c_str());
    moved_locked(s, ROW_SYS_SWITCH_KEY, 0);
    applied_locked(s);
    sound_locked(s, TK_MENU_SND_ACCEPT);
}

/* A direction, from whatever device: one step now, more while it is held. */
void direction_locked(ProviderState &s, int dx, int dy, uint32_t pad = 0u) {
    s.follow = true;
    if (dy != 0) navigate_row_locked(s, dy);
    else handle_adjust_locked(s, dx);
    if (!trying(s) && s.catching == ProviderState::CATCH_NOTHING) set_nav_repeat_locked(s, dx, dy, pad);
}
void direction_ends_locked(ProviderState &s, int dx, int dy, uint32_t pad = 0u) {
    if (s.repeat_pad != pad) return;
    if ((dx != 0 && s.repeat_dx == dx) || (dy != 0 && s.repeat_dy == dy)) clear_nav_repeat_locked(s);
}
bool key_direction(const SDL_KeyboardEvent &key, int *dx, int *dy) {
    *dx = *dy = 0;
    switch (key.scancode) {
    case SDL_SCANCODE_UP:    case SDL_SCANCODE_W: *dy = -1; return true;
    case SDL_SCANCODE_DOWN:  case SDL_SCANCODE_S: *dy = +1; return true;
    case SDL_SCANCODE_LEFT:  case SDL_SCANCODE_A: *dx = -1; return true;
    case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_D: *dx = +1; return true;
    default: return false;
    }
}

void menu_key_locked(ProviderState &s, const SDL_KeyboardEvent &key) {
    int dx, dy;
    if (key_direction(key, &dx, &dy)) { direction_locked(s, dx, dy); return; }
    s.follow = true;
    switch (key.scancode) {
    case SDL_SCANCODE_Q: case SDL_SCANCODE_PAGEUP:   navigate_page_locked(s, -1); return;
    case SDL_SCANCODE_E: case SDL_SCANCODE_PAGEDOWN: navigate_page_locked(s, +1); return;
    case SDL_SCANCODE_TAB:                           navigate_page_locked(s, (key.mod & SDL_KMOD_SHIFT) != 0 ? -1 : +1); return;
    default: break;
    }
    switch (key.key) {
    case SDLK_HOME: if (!trying(s)) choose_locked(s, 0, true); break;
    case SDLK_END:  if (!trying(s)) choose_locked(s, static_cast<int>(rows_now_locked(s).size()) - 1, true); break;
    case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: handle_accept_locked(s, TK_DEVICE_ID_KEYBOARD); break;
    case SDLK_ESCAPE: case SDLK_BACKSPACE: handle_back_locked(s, TK_DEVICE_ID_KEYBOARD); break;
    case SDLK_DELETE: reset_or_undo_locked(s); break;
    case SDLK_Z: if ((key.mod & SDL_KMOD_CTRL) != 0 && s.undo.on) undo_locked(s); break;
    default: break;
    }
}

void menu_pad_button_locked(ProviderState &s, TkPadButton btn, uint32_t device) {
    if (s.catching != ProviderState::CATCH_NOTHING) {
        if (s.catch_pad) {
            const char *tok = pad_button_name(btn);
            const TkSeatConfig &sc = seat_config(s);
            const uint32_t alt_mask = parse_alt_chord_button_mask(sc.alt_menu_chord_button);
            if (alt_mask != 0u && alt_mask == TK_PAD_BTN_BIT(btn)) {
                refuse_locked(s, 0, "That button opens PC Settings. Choose another.");
                return;
            }
            bind_locked(s, tok, true);
        }
        else if (btn == TK_PAD_BTN_EAST) handle_back_locked(s, device);
        else refuse_locked(s, 0, "A key of the keyboard is wanted here.");
        return;
    }
    s.follow = true;
    switch (btn) {
    case TK_PAD_BTN_LEFT_SHOULDER:  navigate_page_locked(s, -1); break;
    case TK_PAD_BTN_RIGHT_SHOULDER: navigate_page_locked(s, +1); break;
    case TK_PAD_BTN_DPAD_UP:        direction_locked(s, 0, -1, device); break;
    case TK_PAD_BTN_DPAD_DOWN:      direction_locked(s, 0, +1, device); break;
    case TK_PAD_BTN_DPAD_LEFT:      direction_locked(s, -1, 0, device); break;
    case TK_PAD_BTN_DPAD_RIGHT:     direction_locked(s, +1, 0, device); break;
    case TK_PAD_BTN_SOUTH:          handle_accept_locked(s, device); break;
    case TK_PAD_BTN_EAST:           handle_back_locked(s, device); break;
    case TK_PAD_BTN_WEST:           reset_or_undo_locked(s); break;
    case TK_PAD_BTN_NORTH:
        if (trying(s) || s.save_load_panel_mode) break;
        if (s.page == TK_PAGE_VIDEO) switch_look_locked(s);
        else if (s.page == TK_PAGE_CONTROLS) toggle_pad_test_locked(s);
        break;
    default: break;
    }
}

/* The left stick counts as the d-pad, the triggers step through what the page has beside its rows. */
void menu_pad_axis_locked(ProviderState &s, const SDL_GamepadAxisEvent &axis) {
    constexpr int kEnter = 18000, kExit = 10000;
    const int v = axis.value;
    const uint32_t pad = static_cast<uint32_t>(axis.which);
    const auto used = [&] {
        tk_cursor_on_pad_or_key(&s.cursor);
        used_device_locked(s, detect_gamepad_prompt_style(axis.which));
    };
    if (axis.axis == SDL_GAMEPAD_AXIS_LEFTY || axis.axis == SDL_GAMEPAD_AXIS_LEFTX) {
        const bool up_down = axis.axis == SDL_GAMEPAD_AXIS_LEFTY;
        int &held = up_down ? s.stick_nav_y : s.stick_nav_x;
        uint32_t &whose = up_down ? s.stick_y_pad : s.stick_x_pad;
        if (held != 0 && whose != pad) return;               /* another pad's stick, lying still or not */
        /* A single sample can cross both the release and the opposite press threshold. */
        if (held != 0 && held * v < kExit) {
            direction_ends_locked(s, up_down ? 0 : held, up_down ? held : 0, pad);
            held = 0;
        }
        if (held == 0 && std::abs(v) > kEnter && s.catching == ProviderState::CATCH_NOTHING) {
            held = v < 0 ? -1 : 1;
            whose = pad;
            used();
            direction_locked(s, up_down ? 0 : held, up_down ? held : 0, pad);
        }
        return;
    }
    if (axis.axis != SDL_GAMEPAD_AXIS_LEFT_TRIGGER && axis.axis != SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) return;
    const bool right = axis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
    bool &held = right ? s.rt_nav_held : s.lt_nav_held;
    uint32_t &whose = right ? s.rt_pad : s.lt_pad;
    if (held && whose == pad && v < kExit) held = false;
    if (held || v <= kEnter || trying(s)) return;
    held = true;
    whose = pad;
    used();
    const int d = right ? +1 : -1;
    if (s.catching != ProviderState::CATCH_NOTHING) {
        if (s.catch_pad) bind_locked(s, right ? "rt" : "lt", true);
        else refuse_locked(s, 0, "A key of the keyboard is wanted here.");
    } else if (s.save_load_panel_mode || s.page == TK_PAGE_SYSTEM) next_slot_locked(s, d);
    else if (s.page == TK_PAGE_CONTROLS) next_seat_locked(s, d);
    else { s.follow = true; jump_group_locked(s, d); }
}

/* Something else may lie under the pointer now: the next picture will tell. */
void pointer_moved_locked(ProviderState &s) {
    s.hover_serial = ++s.pointer_serial;
    s.view_stale = true;
}

void menu_mouse_locked(ProviderState &s, const SDL_Event &ev) {
    if (!s.settings.controls.mouse_ui_nav) return;
    if (ev.type == SDL_EVENT_MOUSE_MOTION) {
        if (ev.motion.xrel != 0.0f || ev.motion.yrel != 0.0f) pointer_moved_locked(s);
        return;
    }
    if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
        if (trying(s) || s.ask.on || s.catching != ProviderState::CATCH_NOTHING || ev.wheel.y == 0.0f) return;
        tk_cursor_on_mouse_motion(&s.cursor, ev.wheel.mouse_x, ev.wheel.mouse_y, 0.0f, 1.0f);
        s.wheel -= 2.0f * (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -ev.wheel.y : ev.wheel.y);
        s.follow = false;
        pointer_moved_locked(s);
        return;
    }
    const bool down = ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
    if (ev.button.button == SDL_BUTTON_RIGHT) {
        if (down) handle_back_locked(s, TK_DEVICE_ID_KEYBOARD);
        return;
    }
    if (ev.button.button != SDL_BUTTON_LEFT) return;
    s.mouse_down = down;
    if (!down) {
        clear_nav_repeat_locked(s);
        if (s.grab_row) {
            s.grab_ends = true;
            s.grab_end_sec = 0.0;
            s.grab_end_serial = ++s.pointer_serial;
            s.view_stale = true;
        }
        return;
    }
    const bool shown = tk_cursor_get_software_pointer(&s.cursor, nullptr, nullptr);
    tk_cursor_on_mouse_motion(&s.cursor, ev.button.x, ev.button.y, 0.0f, 1.0f);
    s.view_stale = true;
    if (!shown) { pointer_moved_locked(s); return; }         /* nobody clicks what he cannot see: it only comes out */
    s.press.on = true;
    s.press.serial = ++s.pointer_serial;
    s.press.age_sec = 0.0;
}
#endif

int handle_sdl_event_locked(ProviderState &s, const void *raw_event) {
    if (!raw_event) return 0;

#if defined(TK_MP_HAS_SDL3)
    const SDL_Event &ev = *static_cast<const SDL_Event *>(raw_event);

    if (!s.hotkey.window_focused &&
        (ev.type == SDL_EVENT_GAMEPAD_AXIS_MOTION || ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ||
         ev.type == SDL_EVENT_GAMEPAD_BUTTON_UP || ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP))
        return 1;

    /* 1. Window, display hotplug, DPI, Alt+Enter, and cursor lifecycle. */
    const TkDisplaySettings stood = s.settings.display;
    const bool window_took_it = tk_window_handle_sdl_event(&s.window_mgr, raw_event, &s.settings.display, !trying(s));
    if (s.undo.on && !trying(s)) {             /* what the player does to the window meanwhile is not taken back with the setting */
        const TkDisplaySettings &is = s.settings.display;
        TkDisplaySettings &back = s.undo.before.display;
        const auto keep = [](const auto &was, const auto &now, auto &to) { if (was != now) to = now; };
        keep(stood.window_mode, is.window_mode, back.window_mode);
        keep(stood.monitor_index, is.monitor_index, back.monitor_index);
        keep(stood.window_x, is.window_x, back.window_x);
        keep(stood.window_y, is.window_y, back.window_y);
        keep(stood.window_width, is.window_width, back.window_width);
        keep(stood.window_height, is.window_height, back.window_height);
        keep(stood.window_maximized, is.window_maximized, back.window_maximized);
    }
    if (window_took_it) {
        save_committed_settings_locked(s);
        return 1;
    }
    if (std::memcmp(&stood, &s.settings.display, sizeof(stood)) != 0 && !trying(s)) save_committed_settings_locked(s);
    if (ev.type >= SDL_EVENT_WINDOW_FIRST && ev.type <= SDL_EVENT_WINDOW_LAST) touch_locked(s);
    if (ev.type == SDL_EVENT_QUIT || ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED || ev.type == SDL_EVENT_TERMINATING) {
        flush_save_locked(s, true);
        /* SDL sends QUIT right after CLOSE_REQUESTED: only one of them may ask. */
        return ev.type == SDL_EVENT_QUIT && ask_before_close_locked(s) ? 1 : 0;
    }

    /* 2. Focus loss / gain side effects. */
    if (ev.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        s.quick_switch_key_held = false;
        s.mouse_down = false;
        s.press.on = false;
        s.grab_row = 0;
        for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) {
            s.builtin_pads[i].buttons_held = 0u;
            s.builtin_pads[i].lx = s.builtin_pads[i].ly = 0;
            s.builtin_pads[i].lt = s.builtin_pads[i].rt = 0;
            s.builtin_pads[i].lt_digital = s.builtin_pads[i].rt_digital = false;
            s.builtin_pads[i].stick_dpad_mask = 0u;
        }
        release_navigation_locked(s);
        flush_save_locked(s);
        tk_hotkey_on_focus_lost(&s.hotkey);
        zero_all_rumble_locked(s);
        if (s.has_hooks && s.hooks.on_focus_mute) {
            s.hooks.on_focus_mute(s.hooks.user_data, true);
        } else if (s.settings.audio.mute_on_focus_loss && has_session_locked(s)) {
            (void)s.host->session_set(PSX_MENU_SESSION_VOLUME, 0);
        }
        if (s.settings.ui.pause_on_focus_loss && !s.open &&
            current_context_locked(s) == TK_CONTEXT_RUNTIME_GAME &&
            !is_netplay_locked(s) && s.host && s.host->set_paused) {
            s.focus_paused = (s.host->set_paused(1) != 0);
        }
        return 0;
    }
    if (ev.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
        tk_hotkey_set_focused(&s.hotkey, true);
        if (s.has_hooks && s.hooks.on_focus_mute) {
            s.hooks.on_focus_mute(s.hooks.user_data, false);
        } else if (s.settings.audio.mute_on_focus_loss && has_session_locked(s)) {
            const int vol = s.settings.audio.mute ? 0 : s.settings.audio.master_volume;
            (void)s.host->session_set(PSX_MENU_SESSION_VOLUME, vol);
        }
        if (s.focus_paused) {
            if (!s.open && s.host && s.host->set_paused) {
                (void)s.host->set_paused(0);
            }
            s.focus_paused = false;
        }
        return 0;
    }

    /* 3. Hotplug & live input test state tracking. */
    if (ev.type == SDL_EVENT_GAMEPAD_ADDED) {
        refresh_builtin_pads_locked(s);
        sync_alt_chords_locked(s);
        touch_locked(s);
        return 0;
    }
    if (ev.type == SDL_EVENT_GAMEPAD_REMOVED) {
        const uint32_t dev_id = static_cast<uint32_t>(ev.gdevice.which);
        tk_hotkey_on_device_disconnected(&s.hotkey, dev_id);
        refresh_builtin_pads_locked(s);
        release_navigation_locked(s, dev_id);
        touch_locked(s);
        return 0;
    }
    if (ev.type == SDL_EVENT_AUDIO_DEVICE_ADDED || ev.type == SDL_EVENT_AUDIO_DEVICE_REMOVED) {
        if (s.settings.audio.output_device_id[0]) tell_audio_device_locked(s);
        if (s.open) { refresh_audio_devices_locked(s); touch_locked(s); }
        return 0;
    }
    if (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || ev.type == SDL_EVENT_GAMEPAD_BUTTON_UP) {
        const uint32_t dev_id = static_cast<uint32_t>(ev.gbutton.which);
        const bool down = (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN);
        const int btn = static_cast<int>(ev.gbutton.button);
        if (btn >= 0 && btn < static_cast<int>(TK_PAD_BTN_COUNT)) {
            for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) {
                if (s.builtin_pads[i].connected && s.builtin_pads[i].instance_id == dev_id) {
                    if (down) s.builtin_pads[i].buttons_held |= TK_PAD_BTN_BIT(btn);
                    else s.builtin_pads[i].buttons_held &= ~TK_PAD_BTN_BIT(btn);
                }
            }
        }
    } else if (ev.type == SDL_EVENT_GAMEPAD_AXIS_MOTION) {
        update_builtin_pad_axis_locked(s,
                                       static_cast<uint32_t>(ev.gaxis.which),
                                       static_cast<SDL_GamepadAxis>(ev.gaxis.axis),
                                       ev.gaxis.value);
    }

    /* 4. Unified tk_hotkey_chord edge detection BEFORE guest mapping & UI routing. */
    TkHotkeyEvent hk_ev{};
    bool feed_hotkey = false;
    if (ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP) {
        hk_ev.type = (ev.type == SDL_EVENT_KEY_DOWN) ? TK_HOTKEY_EVT_KEY_DOWN : TK_HOTKEY_EVT_KEY_UP;
        hk_ev.device_id = TK_DEVICE_ID_KEYBOARD;
        hk_ev.code = static_cast<int32_t>(ev.key.scancode);
        hk_ev.key_mod = sdl_to_tk_mod(ev.key.mod);
        hk_ev.repeat = ev.key.repeat;
        feed_hotkey = s.catching == ProviderState::CATCH_NOTHING || ev.type == SDL_EVENT_KEY_UP;     /* F1 does not close what waits for a key */
    } else if (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || ev.type == SDL_EVENT_GAMEPAD_BUTTON_UP) {
        hk_ev.type = (ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN)
                         ? TK_HOTKEY_EVT_PAD_BUTTON_DOWN
                         : TK_HOTKEY_EVT_PAD_BUTTON_UP;
        hk_ev.device_id = static_cast<uint32_t>(ev.gbutton.which);
        hk_ev.code = static_cast<int32_t>(ev.gbutton.button);
        feed_hotkey = s.catching == ProviderState::CATCH_NOTHING || ev.type == SDL_EVENT_GAMEPAD_BUTTON_UP;
    }

    if (feed_hotkey) {
        TkHotkeyResult hk_res{};
        tk_hotkey_process_event(&s.hotkey, &hk_ev, &hk_res);

        if (hk_res.action == TK_CHORD_TOGGLE_SETTINGS) {
            tk_cursor_on_pad_or_key(&s.cursor);
            request_toggle_locked(s, hk_res.initiating_device_id);
            return 1;
        }
        if (hk_res.swallowed) {
            return 1;
        }
    }

    /* 4b. Quick-Switch Original <-> Remaster hotkey (default F6; swallows repeat + release). */
    if (ev.type == SDL_EVENT_KEY_UP && s.quick_switch_key_held) {
        const SDL_Scancode qs_sc = resolve_quick_switch_scancode(s.settings.graphics.quick_switch_key);
        if (qs_sc == SDL_SCANCODE_UNKNOWN || ev.key.scancode == qs_sc) {
            s.quick_switch_key_held = false;
            if (s.catching == ProviderState::CATCH_NOTHING && !trying(s)) return 1;
        }
    }
    if (ev.type == SDL_EVENT_KEY_DOWN &&
        s.catching == ProviderState::CATCH_NOTHING && !trying(s)) {
        const SDL_Scancode qs_sc = resolve_quick_switch_scancode(s.settings.graphics.quick_switch_key);
        if (qs_sc != SDL_SCANCODE_UNKNOWN && ev.key.scancode == qs_sc) {
            const uint16_t mods = sdl_to_tk_mod(ev.key.mod);
            if (mods == TK_KEYMOD_NONE) {
                if (!ev.key.repeat && !s.quick_switch_key_held) {
                    s.quick_switch_key_held = true;
                    if (s.open) { used_device_locked(s, TK_THEME_PROMPT_KEYBOARD); switch_look_locked(s); }
                    else (void)quick_switch_presentation_locked(s);
                }
                return 1;
            }
        }
    }

    /* 5. If menu is closed, flush any queued safe-boundary open and pass through to guest. */
    if (!s.open) {
        if (s.open_queued && is_safe_to_pause_locked(s)) {
            open_menu_now_locked(s, s.queued_initiator);
        }
        /* The engine has a frame rate, scan lines, a list of states, rewinding and a fourfold speed of its own on these.
         * The game reads the keys that are held by itself: a punch on one of them still counts. */
        if (ev.type == SDL_EVENT_KEY_DOWN && !(ev.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT)))
            switch (ev.key.scancode) {
            case SDL_SCANCODE_F: case SDL_SCANCODE_F6: case SDL_SCANCODE_F7: case SDL_SCANCODE_F8: case SDL_SCANCODE_F9: return 1;
            /* Quick save and quick load: a state loaded while the console still boots leaves the game standing still. */
            case SDL_SCANCODE_F5: if (!tk_pc_save_menu_has_run()) return 1; break;
            default: break;
            }
        /* And with Ctrl, which may be somebody's Block: the disc taken out and put in,
         * a menu of its own, the ports swapped. */
        if (ev.type == SDL_EVENT_KEY_DOWN && (ev.key.mod & SDL_KMOD_CTRL) && !(ev.key.mod & SDL_KMOD_ALT))
            switch (ev.key.scancode) {
            case SDL_SCANCODE_C: case SDL_SCANCODE_L: case SDL_SCANCODE_F6: return 1;
            default: break;
            }
        return 0;
    }

    /* 6. Menu is OPEN: consume ALL input events so nothing reaches the guest. */
    switch (ev.type) {
    case SDL_EVENT_KEY_DOWN:
        if (ev.key.repeat) return 1;                         /* held keys repeat at the menu's own pace */
        tk_cursor_on_pad_or_key(&s.cursor);
        used_device_locked(s, TK_THEME_PROMPT_KEYBOARD);
        s.view_stale = true;
        if (s.catching != ProviderState::CATCH_NOTHING) caught_key_locked(s, ev.key.scancode);
        else menu_key_locked(s, ev.key);
        return 1;
    case SDL_EVENT_KEY_UP: {
        int dx, dy;
        if (key_direction(ev.key, &dx, &dy)) direction_ends_locked(s, dx, dy);
        return 1;
    }
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        tk_cursor_on_pad_or_key(&s.cursor);
        used_device_locked(s, detect_gamepad_prompt_style(ev.gbutton.which));
        s.view_stale = true;
        menu_pad_button_locked(s, static_cast<TkPadButton>(ev.gbutton.button), static_cast<uint32_t>(ev.gbutton.which));
        return 1;
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        switch (static_cast<TkPadButton>(ev.gbutton.button)) {
        case TK_PAD_BTN_DPAD_UP:    direction_ends_locked(s, 0, -1, static_cast<uint32_t>(ev.gbutton.which)); break;
        case TK_PAD_BTN_DPAD_DOWN:  direction_ends_locked(s, 0, +1, static_cast<uint32_t>(ev.gbutton.which)); break;
        case TK_PAD_BTN_DPAD_LEFT:  direction_ends_locked(s, -1, 0, static_cast<uint32_t>(ev.gbutton.which)); break;
        case TK_PAD_BTN_DPAD_RIGHT: direction_ends_locked(s, +1, 0, static_cast<uint32_t>(ev.gbutton.which)); break;
        default: break;
        }
        return 1;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        menu_pad_axis_locked(s, ev.gaxis);
        return 1;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: case SDL_EVENT_MOUSE_WHEEL: case SDL_EVENT_MOUSE_MOTION:
        menu_mouse_locked(s, ev);
        return 1;
    case SDL_EVENT_TEXT_INPUT:
        return 1;
    default:
        break;
    }
#endif
    return 0;
}

/* ---- Dear ImGui Themed Presentation & Crisp TrueType Font Loader (GL thread) ----
 * The built-in drawing. It draws the model and nothing else, and stands in while no Renderer is set or its
 * open() has failed. Nothing in here may take ProviderState::mu: the main thread holds that one while the
 * engine waits for the thread that draws. */

#if defined(TK_MP_HAS_IMGUI)

bool font_file_exists(const std::string &path) {
    if (path.empty()) return false;
#ifdef _WIN32
    const int wlen = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (wlen > 0) {
        std::wstring wp(static_cast<size_t>(wlen), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, &wp[0], wlen);
        const DWORD attr = GetFileAttributesW(wp.c_str());
        return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0);
    }
#endif
    FILE *f = std::fopen(path.c_str(), "rb");
    if (f) {
        std::fclose(f);
        return true;
    }
    return false;
}

std::string menu_exe_dir() {
#ifdef _WIN32
    wchar_t wbuf[1024];
    const DWORD len = GetModuleFileNameW(nullptr, wbuf, 1024);
    if (len > 0 && len < 1024) {
        std::wstring ws(wbuf, len);
        const size_t pos = ws.find_last_of(L"\\/");
        if (pos != std::wstring::npos) ws.resize(pos);
        const int u8len = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (u8len > 1) {
            std::string out(static_cast<size_t>(u8len - 1), '\0');
            WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, &out[0], u8len, nullptr, nullptr);
            return out;
        }
    }
#endif
    return {};
}

std::string locate_font_file(const Picture &s, const char *filename, const char *win_fallback) {
    std::vector<std::string> candidates;
    if (!s.assets.empty()) {
        candidates.push_back(s.assets + "/fonts/" + filename);
        candidates.push_back(s.assets + "/" + filename);
    }
    const std::string exe = menu_exe_dir();
    if (!exe.empty()) {
        candidates.push_back(exe + "/assets/fonts/" + filename);
        candidates.push_back(exe + "/fonts/" + filename);
    }
    candidates.push_back(std::string("assets/fonts/") + filename);
    candidates.push_back(std::string("recomp-ui/assets/common/fonts/") + filename);
    if (win_fallback && win_fallback[0]) {
        candidates.emplace_back(win_fallback);
    }
    for (const auto &c : candidates) {
        if (font_file_exists(c)) return c;
    }
    return {};
}

float compute_overlay_dpi_scale(const TkResolvedViewport &vp) {
    /* Scale proportionally to the active framebuffer against a 1080p baseline,
     * with a comfortable 1.22x readability boost for in-game overlays so text
     * and controls remain effortless to read on monitors, 4K displays, and TVs.
     * Uses min(w/1920, h/1080) so ultrawide (21:9, 32:9) scales cleanly by height. */
    const float w = static_cast<float>(std::max(1, vp.ui_w));
    const float h = static_cast<float>(std::max(1, vp.ui_h));
    const float res_scale = std::min(w / 1920.0f, h / 1080.0f);
    const float base_scale = (vp.dpi_scale > 1.05f) ? std::max(vp.dpi_scale, res_scale) : res_scale;
    return std::max(0.85f, std::min(4.0f, base_scale * 1.22f));
}

/* A piece of old steel in the font atlas: scratches, pits and rust that repeat without a join.
 * It lies over the flat colours of the panels, below everything that is written. */
constexpr int kSteelSide = 256;
int g_steel_rect = -1;

void paint_steel(ImFontAtlas *atlas) {
    const ImFontAtlasCustomRect *rc = g_steel_rect >= 0 ? atlas->GetCustomRectByIndex(g_steel_rect) : nullptr;
    unsigned char *px = nullptr; int w = 0, h = 0;
    atlas->GetTexDataAsRGBA32(&px, &w, &h);
    if (!rc || !rc->IsPacked() || !px) { g_steel_rect = -1; return; }
    const auto hash = [](int x, int y, int k) { uint32_t n = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + static_cast<uint32_t>(k) * 2147483647u; n = (n ^ (n >> 13)) * 1274126177u; return static_cast<float>((n ^ (n >> 16)) & 0xFFFFu) / 65535.0f; };
    const auto value = [&](float x, float y, int cx, int cy, int k) {      /* cells across and down: whole numbers, so that it repeats */
        const float u = x / kSteelSide * static_cast<float>(cx), v = y / kSteelSide * static_cast<float>(cy); const int i = static_cast<int>(u), j = static_cast<int>(v);
        float f = u - static_cast<float>(i), g = v - static_cast<float>(j); f = f * f * (3 - 2 * f); g = g * g * (3 - 2 * g);
        const auto at = [&](int a, int b) { return hash(a % cx, b % cy, k); };
        return (at(i, j) * (1 - f) + at(i + 1, j) * f) * (1 - g) + (at(i, j + 1) * (1 - f) + at(i + 1, j + 1) * f) * g;
    };
    for (int y = 0; y < kSteelSide; ++y) for (int x = 0; x < kSteelSide; ++x) {
        const float fx = static_cast<float>(x), fy = static_cast<float>(y);
        const float cloud = .5f * value(fx, fy, 3, 3, 1) + .3f * value(fx, fy, 7, 7, 2) + .2f * value(fx, fy, 19, 19, 3), brushed = value(fx, fy, 5, 128, 4), grain = value(fx, fy, 128, 128, 5), pit = value(fx, fy, 41, 41, 6);
        const float rust = std::clamp((cloud - .54f) * 5.0f, 0.0f, 1.0f) * (.45f + .55f * value(fx, fy, 53, 53, 7));
        float light = (brushed - .5f) * .55f + (grain - .5f) * .55f + (cloud - .5f) * 1.3f; if (pit > .86f) light -= (pit - .86f) * 7.0f;
        const float a = std::clamp(std::fabs(light) * .62f + rust * .34f, 0.0f, 1.0f); const float up = light > 0 ? 1.0f : 0.0f;
        unsigned char *o = px + 4 * ((rc->Y + y) * w + rc->X + x);
        o[0] = static_cast<unsigned char>(up * 168 * (1 - rust) + 116 * rust); o[1] = static_cast<unsigned char>(up * 162 * (1 - rust) + 44 * rust); o[2] = static_cast<unsigned char>(up * 166 * (1 - rust) + 24 * rust); o[3] = static_cast<unsigned char>(a * 255);
    }
}

void draw_steel(ImDrawList *dl, ImVec2 a, ImVec2 b, float sc, float strength, const TkTheme &theme) {
    ImFontAtlas *atlas = ImGui::GetIO().Fonts;
    if (g_steel_rect < 0 || theme.variant == TK_THEME_HIGH_CONTRAST) return;
    const ImFontAtlasCustomRect *rc = atlas->GetCustomRectByIndex(g_steel_rect); ImVec2 u0, u1; atlas->CalcCustomRectUV(rc, &u0, &u1);
    const float side = kSteelSide * std::max(1.0f, sc); const ImU32 tint = IM_COL32(255, 255, 255, static_cast<int>(255 * strength));
    for (float y = a.y; y < b.y; y += side) for (float x = a.x; x < b.x; x += side) {
        const float fw = std::min(1.0f, (b.x - x) / side), fh = std::min(1.0f, (b.y - y) / side);
        dl->AddImage(atlas->TexID, ImVec2(x, y), ImVec2(x + side * fw, y + side * fh), u0, ImVec2(u0.x + (u1.x - u0.x) * fw, u0.y + (u1.y - u0.y) * fh), tint);
    }
}

/* The oxblood bar runs: a few drops down the head of the panel, and bolts in its corners. */
void draw_panel_dress(ImDrawList *dl, const TkRect &panel, float header_h, float sc, const TkTheme &theme) {
    if (theme.variant == TK_THEME_HIGH_CONTRAST) return;
    draw_steel(dl, ImVec2(panel.x, panel.y), ImVec2(panel.x + panel.w, panel.y + panel.h), sc, .20f, theme);
    const float top = panel.y + 4.0f * sc;
    /* old blood: a film with a ragged lower edge under the bar, and thin runs out of it. None over the title or the state. */
    for (int k = 0, n = std::max(8, static_cast<int>(panel.w / (3.0f * sc))); k < n; ++k) {
        const float u = (k + .5f) / n, wave = std::sin(u * 71.0f) * .5f + std::sin(u * 173.0f + 1.3f) * .3f + std::sin(u * 389.0f + .4f) * .2f, x = panel.x + panel.w * k / n;
        dl->AddRectFilled(ImVec2(x, top - sc), ImVec2(x + panel.w / n + .5f, top + (1.6f + 2.2f * std::max(0.0f, wave)) * sc), IM_COL32(70, 6, 10, 235));
    }
    static const float run[][3] = {{.004f, 34, 1.5f}, {.213f, 13, 1.2f}, {.231f, 37, 1.6f}, {.238f, 20, 1.1f}, {.312f, 9, 1.3f}, {.377f, 26, 1.3f}, {.448f, 15, 1.1f}, {.459f, 50, 1.9f}, {.466f, 29, 1.2f}, {.551f, 11, 1.2f}, {.608f, 23, 1.4f}, {.689f, 41, 1.7f}, {.697f, 17, 1.1f}, {.752f, 10, 1.3f}, {.9955f, 27, 1.4f}};
    for (const auto &q : run) {
        const float x = panel.x + panel.w * q[0], len = std::min(q[1] * sc, header_h - 10.0f * sc), r = q[2] * sc;
        const ImU32 dark = IM_COL32(82, 7, 11, 240);
        dl->PathLineTo(ImVec2(x - r * 3.4f, top)); dl->PathBezierCubicCurveTo(ImVec2(x - r * 1.2f, top + r), ImVec2(x - r * .7f, top + r * 2.2f), ImVec2(x - r * .6f, top + len * .5f));
        dl->PathLineTo(ImVec2(x + r * .6f, top + len * .5f)); dl->PathBezierCubicCurveTo(ImVec2(x + r * .7f, top + r * 2.2f), ImVec2(x + r * 1.2f, top + r), ImVec2(x + r * 3.4f, top)); dl->PathFillConcave(dark);
        dl->AddQuadFilled(ImVec2(x - r * .6f, top + len * .5f), ImVec2(x + r * .6f, top + len * .5f), ImVec2(x + r * .5f, top + len - r), ImVec2(x - r * .5f, top + len - r), dark);
        dl->AddEllipseFilled(ImVec2(x, top + len - r * .8f), ImVec2(r, r * 1.9f), dark, 0.0f, 16);
        dl->AddLine(ImVec2(x - r * .15f, top + r * 2.0f), ImVec2(x - r * .15f, top + len - r * 2.0f), IM_COL32(128, 16, 21, 190), std::max(1.0f, r * .35f));
        dl->AddCircleFilled(ImVec2(x - r * .28f, top + len - r * 1.1f), std::max(.7f, r * .26f), IM_COL32(214, 120, 120, 170));
    }
    const float in = 13.0f * sc, r = 4.6f * sc;
    for (const ImVec2 c : {ImVec2(panel.x + in, panel.y + panel.h - in), ImVec2(panel.x + panel.w - in, panel.y + panel.h - in)}) {
        dl->AddCircleFilled(ImVec2(c.x + sc, c.y + 1.6f * sc), r * 1.25f, IM_COL32(0, 0, 0, 170)); dl->AddCircleFilled(c, r, IM_COL32(74, 70, 72, 255)); dl->AddCircleFilled(ImVec2(c.x - r * .2f, c.y - r * .25f), r * .62f, IM_COL32(120, 114, 114, 255));
        dl->AddLine(ImVec2(c.x - r * .62f, c.y + r * .4f), ImVec2(c.x + r * .62f, c.y - r * .4f), IM_COL32(18, 16, 18, 255), std::max(1.0f, 1.5f * sc));
    }
}

void ensure_imgui_fonts(Picture &s, const TkTheme &theme) {
    const int target_body = std::max(16, std::min(72, static_cast<int>(std::round(theme.type.body_px))));
    if (s.fonts_loaded && std::abs(target_body - s.loaded_body_px) < 2) {
        return;
    }

    ImGuiIO &io = ImGui::GetIO();
    const std::string reg_path = locate_font_file(s, "LatoLatin-Regular.ttf", "C:/Windows/Fonts/segoeui.ttf");
    const std::string bold_path = locate_font_file(s, "LatoLatin-Bold.ttf", "C:/Windows/Fonts/segoeuib.ttf");

    const float body_sz = static_cast<float>(target_body);
    const float title_sz = std::max(body_sz + 6.0f, std::round(body_sz * 1.44f));
    const float cap_sz = std::max(14.0f, std::round(body_sz * 0.88f));

    io.Fonts->Clear();
    s.font_title = nullptr;
    s.font_body = nullptr;
    s.font_body_bold = nullptr;
    s.font_caption = nullptr;
    s.font_caption_bold = nullptr;
    bool ttf = false;

    if (!reg_path.empty()) {
        const std::string &bpath = bold_path.empty() ? reg_path : bold_path;
        ImFontConfig cfg;
        const int oversample = (body_sz > 36.0f) ? 1 : 2;
        cfg.OversampleH = oversample;
        cfg.OversampleV = oversample;
        cfg.PixelSnapH = true;
        static const ImWchar ranges[] = {0x0020, 0x00FF, 0x2010, 0x2027, 0};      /* Latin, and the dashes of the texts */
        cfg.GlyphRanges = ranges;

        s.font_body = io.Fonts->AddFontFromFileTTF(reg_path.c_str(), body_sz, &cfg);
        s.font_body_bold = io.Fonts->AddFontFromFileTTF(bpath.c_str(), body_sz, &cfg);
        s.font_title = io.Fonts->AddFontFromFileTTF(bpath.c_str(), title_sz, &cfg);
        s.font_caption = io.Fonts->AddFontFromFileTTF(reg_path.c_str(), cap_sz, &cfg);
        s.font_caption_bold = io.Fonts->AddFontFromFileTTF(bpath.c_str(), cap_sz, &cfg);
        if (s.font_body && s.font_body_bold && s.font_title && s.font_caption && s.font_caption_bold) {
            io.FontDefault = s.font_body;
            io.FontGlobalScale = 1.0f;
            ttf = true;
        }
    }

    if (!ttf) {
        io.Fonts->Clear();
        ImFont *def = io.Fonts->AddFontDefault();
        io.FontDefault = def;
        s.font_body = def;
        s.font_body_bold = def;
        s.font_title = def;
        s.font_caption = def;
        s.font_caption_bold = def;
        io.FontGlobalScale = std::max(1.0f, body_sz / 13.0f);
    }

    g_steel_rect = io.Fonts->AddCustomRectRegular(kSteelSide, kSteelSide);
    io.Fonts->Build();
    paint_steel(io.Fonts);
#if defined(TK_MP_HAS_IMGUI_GL3)
    if (s.gl_ready) {
        ImGui_ImplOpenGL3_DestroyFontsTexture();
        (void)ImGui_ImplOpenGL3_CreateFontsTexture();
    }
#endif
    s.loaded_body_px = target_body;
    s.fonts_loaded = true;
}

ImU32 to_imu32(TkColor c) {
    return IM_COL32(c.r, c.g, c.b, c.a);
}

ImVec2 calc_text_size(ImFont *font, const char *text, float wrap = 0.0f) {
    if (!text || !text[0]) return ImVec2(0.0f, font->FontSize);
    return font->CalcTextSizeA(font->FontSize, FLT_MAX, wrap, text);
}

void draw_text_font(ImDrawList *dl, ImFont *font, ImVec2 pos, ImU32 col, const char *text, float wrap_w = 0.0f) {
    if (text && text[0]) dl->AddText(font, font->FontSize, pos, col, text, nullptr, wrap_w);
}

/* `text`, or as much of its beginning as fits into `width`, with three dots. */
std::string fitted(ImFont *font, const std::string &text, float width) {
    if (calc_text_size(font, text.c_str()).x <= width) return text;
    std::string t = text;
    while (!t.empty()) {
        do t.pop_back(); while (!t.empty() && (static_cast<unsigned char>(t.back()) & 0xC0u) == 0x80u);
        if (!t.empty() && static_cast<unsigned char>(t.back()) >= 0xC0u) t.pop_back();
        if (calc_text_size(font, (t + "...").c_str()).x <= width) break;
    }
    return t + "...";
}

std::string capitals(std::string t) {
    for (char &c : t) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return t;
}

void draw_focus_ring(ImDrawList *dl, ImVec2 mn, ImVec2 mx, const TkTheme &theme) {
    const float off = theme.metrics.focus_ring_offset;
    const float th = theme.metrics.focus_ring_thickness;
    const float rad = theme.metrics.corner_radius + 1.0f;
    dl->AddRect(ImVec2(mn.x - off - 1.5f, mn.y - off - 1.5f),
                ImVec2(mx.x + off + 1.5f, mx.y + off + 1.5f),
                to_imu32(theme.palette.focus_ring_shadow), rad + 2.0f, 0, th + 2.5f);
    dl->AddRect(ImVec2(mn.x - off, mn.y - off),
                ImVec2(mx.x + off, mx.y + off),
                to_imu32(theme.palette.focus_ring_outer), rad + 1.0f, 0, th);
    dl->AddRect(mn, mx, to_imu32(theme.palette.focus_ring_inner), rad, 0,
                std::max(1.5f, th * 0.5f));
}

void draw_themed_software_cursor(ImDrawList *fg, float x, float y, const TkTheme &theme) {
    const float sc = std::max(0.8f, std::min(2.2f, theme.metrics.effective_scale));
    const ImVec2 p0(x, y);
    const ImVec2 p1(x, y + 18.0f * sc);
    const ImVec2 p2(x + 5.2f * sc, y + 13.5f * sc);
    const ImVec2 p3(x + 13.0f * sc, y + 12.2f * sc);
    const ImVec2 poly[4] = { p0, p1, p2, p3 };

    fg->AddPolyline(poly, 4, to_imu32(theme.palette.focus_ring_shadow), ImDrawFlags_Closed, 3.0f * sc);
    fg->AddConcavePolyFilled(poly, 4, to_imu32(theme.palette.text_primary));
    fg->AddLine(p0, p2, to_imu32(theme.palette.accent_active), 1.6f * sc);
    fg->AddPolyline(poly, 4, to_imu32(theme.palette.border_strong), ImDrawFlags_Closed, 1.2f * sc);
}

/* What the pieces of one picture share: where they draw, with what, and what they find under the mouse. */
struct Canvas {
    ImDrawList *dl;
    const Model &m;
    const TkTheme &t;
    const TkThemePalette &c;
    Picture &p;
    float sc;
    float top = -FLT_MAX, bottom = FLT_MAX;             /* the mouse counts between these */
    Hit kind = Hit::None;
    int row = 0, option = 0;
    float part = 0.0f;

    bool over(ImVec2 a, ImVec2 b) const {
        const Mouse &q = m.mouse;
        return q.on && q.x >= a.x && q.x < b.x && q.y >= std::max(a.y, top) && q.y < std::min(b.y, bottom);
    }
    bool hit(ImVec2 a, ImVec2 b, Hit k, int r = 0, int o = 0, float f = 0.0f) {
        if (!over(a, b)) return false;
        kind = k; row = r; option = o; part = f;
        return true;
    }
    void box(ImVec2 a, ImVec2 b, TkColor fill, TkColor edge, float round, float thick = 1.0f) {
        dl->AddRectFilled(a, b, to_imu32(fill), round);
        dl->AddRect(a, b, to_imu32(edge), round, 0, thick);
    }
    void text(ImFont *f, float x, float y, TkColor col, const std::string &s, float wrap = 0.0f) {
        draw_text_font(dl, f, ImVec2(x, y), to_imu32(col), s.c_str(), wrap);
    }
    void middle(ImFont *f, ImVec2 a, ImVec2 b, TkColor col, const std::string &s) {
        const ImVec2 z = calc_text_size(f, s.c_str());
        text(f, a.x + (b.x - a.x - z.x) * 0.5f, a.y + (b.y - a.y - z.y) * 0.5f, col, s);
    }
    TkColor ink(float bright) const { return tk_color_blend(c.text_secondary, c.text_primary, bright); }
    float edge() const { return std::max(1.5f, t.metrics.border_thickness); }
};

/* A button in words: this drawing has no letterings of its own. */
std::string prompt_words(const Prompt &p) {
    if (p.cell >= 0) {
        const char *w = tk_prompt_glyph_label(static_cast<TkPromptGlyphId>(p.cell));
        return !w ? "" : std::strncmp(w, "D-Pad ", 6) == 0 ? w + 6 : w;          /* "Left / Right" */
    }
    return p.label;
}

void draw_rate(Canvas &c, const TkRect &safe) {
    char text[96];
    std::snprintf(text, sizeof(text), "FPS %.1f  |  %.2f ms (p95 %.2f ms)",
                  static_cast<double>(c.m.rate.fps), static_cast<double>(c.m.rate.ms), static_cast<double>(c.m.rate.worst_ms));
    const ImVec2 z = calc_text_size(c.p.font_caption, text);
    const ImVec2 pad(12.0f * c.sc, 6.0f * c.sc);
    const ImVec2 a(safe.x + safe.w - z.x - 2.0f * pad.x, safe.y), b(safe.x + safe.w, safe.y + z.y + 2.0f * pad.y);
    c.box(a, b, c.c.panel_bg, c.c.border_metal, c.t.metrics.corner_radius, c.t.metrics.border_thickness);
    c.dl->AddRectFilled(a, ImVec2(a.x + 3.5f * c.sc, b.y), to_imu32(c.c.accent_active), c.t.metrics.corner_radius);
    c.text(c.p.font_caption, a.x + pad.x, a.y + pad.y, c.c.text_primary, text);
}

void draw_toast(Canvas &c, const TkRect &safe, double now) {
    const float alpha = static_cast<float>(std::max(0.0, std::min(1.0, (c.m.toast.until - now) / 0.35)));
    if (alpha <= 0.0f) return;
    const auto thin = [alpha](TkColor x) { x.a = static_cast<uint8_t>(std::lround(static_cast<float>(x.a) * alpha)); return x; };
    const ImVec2 z = calc_text_size(c.p.font_body_bold, c.m.toast.text.c_str());
    const float px = 16.0f * c.sc, py = 9.0f * c.sc, bar = 4.0f * c.sc, round = c.t.metrics.corner_radius + 1.0f;
    const ImVec2 b(safe.x + safe.w, safe.y + safe.h), a(b.x - z.x - 2.0f * px - bar, b.y - z.y - 2.0f * py);
    c.box(a, b, thin(c.c.panel_bg), thin(c.c.border_metal), round, c.t.metrics.border_thickness);
    c.dl->AddRectFilled(a, ImVec2(a.x + bar, b.y), to_imu32(thin(c.c.accent_active)), round);
    c.text(c.p.font_body_bold, a.x + bar + px, a.y + py, thin(c.c.text_primary), c.m.toast.text);
}

/* The four players over the rows of Controls. */
float draw_seats(Canvas &c, float x, float y, float w, bool draw) {
    const float h = std::max(60.0f * c.sc, c.p.font_body_bold->FontSize + c.p.font_caption->FontSize + 24.0f * c.sc), gap = 10.0f * c.sc;
    if (!draw || c.m.seats.empty()) return h + 10.0f * c.sc;
    const float each = (w - gap * static_cast<float>(c.m.seats.size() - 1u)) / static_cast<float>(c.m.seats.size());
    for (size_t i = 0; i < c.m.seats.size(); ++i) {
        const Seat &s = c.m.seats[i];
        const ImVec2 a(x + (each + gap) * static_cast<float>(i), y), b(a.x + each, y + h);
        const bool over = c.hit(a, b, Hit::Seat, 0, static_cast<int>(i));
        c.box(a, b, s.shown ? c.c.row_selected : over ? c.c.row_hover : c.c.bg_canvas, s.shown ? c.c.accent_active : c.c.border_metal,
              c.t.metrics.corner_radius + 1.0f, s.shown ? std::max(2.0f, c.t.metrics.border_thickness) : c.t.metrics.border_thickness);
        if (s.shown) c.dl->AddRectFilled(a, ImVec2(b.x, a.y + 3.0f * c.sc), to_imu32(c.c.accent_active));
        const TkColor dot = s.connected ? c.c.status_ok : s.lost ? c.c.status_warn : s.keyboard ? c.c.text_secondary : c.c.text_disabled;
        c.dl->AddCircleFilled(ImVec2(a.x + 14.0f * c.sc, a.y + 18.0f * c.sc), 4.5f * c.sc, to_imu32(dot), 12);
        c.text(c.p.font_body_bold, a.x + 25.0f * c.sc, a.y + 9.0f * c.sc, s.shown ? c.c.text_primary : c.ink(0.30f), capitals(s.name));
        c.text(c.p.font_caption, a.x + 12.0f * c.sc, a.y + 14.0f * c.sc + c.p.font_body_bold->FontSize,
               s.connected || s.keyboard ? c.c.text_secondary : c.c.text_disabled, fitted(c.p.font_caption, s.device, each - 24.0f * c.sc));
    }
    return h + 10.0f * c.sc;
}

float draw_pad_test(Canvas &c, float x, float y, float w) {
    const PadTest &q = c.m.pad;
    ImFont *fb = c.p.font_body_bold, *fc = c.p.font_caption;
    const float sc = c.sc, h = std::max(112.0f * sc, fb->FontSize + fc->FontSize * 2.0f + 46.0f * sc);
    c.box(ImVec2(x, y), ImVec2(x + w, y + h), c.c.panel_elevated, c.c.border_metal, c.t.metrics.corner_radius + 1.0f, c.t.metrics.border_thickness);
    const float r = 36.0f * sc;
    const ImVec2 o(x + r + 18.0f * sc, y + h * 0.5f);
    c.dl->AddCircleFilled(o, r, to_imu32(c.c.bg_canvas), 32);
    c.dl->AddCircle(o, r, to_imu32(c.c.border_strong), 32, 1.5f);
    c.dl->AddCircle(o, r * q.dead, to_imu32(c.c.status_warn), 24, 1.3f);
    c.dl->AddCircle(o, r * q.enter, to_imu32(c.c.accent_active), 24, 1.4f);
    c.dl->AddCircleFilled(ImVec2(o.x + q.x * r, o.y + q.y * r), 4.5f * sc, to_imu32(c.c.focus_ring_outer), 16);

    const float tx = o.x + r + 20.0f * sc, y1 = y + 10.0f * sc, y2 = y1 + fb->FontSize + 6.0f * sc, y3 = y2 + fc->FontSize + 5.0f * sc;
    std::string held;
    for (const Binding &b : c.m.bindings) if (b.held) held += (held.empty() ? "" : ", ") + b.name;
    char line[128];
    c.text(fb, tx, y1, c.c.text_primary, fitted(fb, "Controller Test: " + (q.connected ? q.device : std::string("no controller")), x + w - tx - 16.0f * sc));
    std::snprintf(line, sizeof(line), "Stick %+.2f, %+.2f  %s%s%s%s", static_cast<double>(q.x), static_cast<double>(q.y),
                  (q.stick & 1u) ? " Up" : "", (q.stick & 4u) ? " Down" : "", (q.stick & 8u) ? " Left" : "", (q.stick & 2u) ? " Right" : "");
    c.text(fc, tx, y2, c.c.text_secondary, line);
    c.text(fc, tx, y3, c.c.text_secondary, fitted(fc, "The game gets: " + (held.empty() ? std::string("nothing") : held), x + w - tx - 16.0f * sc));
    const float bw = std::max(80.0f * sc, std::min(180.0f * sc, (w - (tx - x) - 32.0f * sc) * 0.45f)), bh = 9.0f * sc, by = y + h - bh - 12.0f * sc;
    for (int i = 0; i < 2; ++i) {
        const float v = i ? q.rt : q.lt, bx = tx + (bw + 18.0f * sc) * static_cast<float>(i);
        c.dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + bh), to_imu32(c.c.bg_canvas), 3.0f);
        c.dl->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw * v, by + bh), to_imu32(v >= q.press ? c.c.accent_active : c.c.border_strong), 3.0f);
        c.dl->AddLine(ImVec2(bx + bw * q.press, by - 2.0f), ImVec2(bx + bw * q.press, by + bh + 2.0f), to_imu32(c.c.text_secondary), 1.0f);
    }
    return h + 10.0f * sc;
}

/* The three slots over the rows of System and of the save panel. */
float draw_slots(Canvas &c, float x, float y, float w, bool draw) {
    if (c.m.slots.empty()) return 0.0f;
    ImFont *fb = c.p.font_body_bold, *fc = c.p.font_caption;
    const float sc = c.sc, h = std::max(80.0f * sc, fb->FontSize + fc->FontSize * 2.0f + 30.0f * sc), gap = 10.0f * sc;
    if (!draw) return h + 10.0f * sc;
    const float each = (w - gap * static_cast<float>(c.m.slots.size() - 1u)) / static_cast<float>(c.m.slots.size()), in = 12.0f * sc;
    for (size_t i = 0; i < c.m.slots.size(); ++i) {
        const Slot &s = c.m.slots[i];
        const ImVec2 a(x + (each + gap) * static_cast<float>(i), y), b(a.x + each, y + h);
        const bool over = c.hit(a, b, Hit::Slot, 0, static_cast<int>(i));
        c.box(a, b, s.active ? c.c.row_selected : over ? c.c.row_hover : c.c.bg_canvas, s.active ? c.c.accent_active : c.c.border_metal,
              c.t.metrics.corner_radius + 1.0f, s.active ? std::max(2.0f, c.t.metrics.border_thickness) : c.t.metrics.border_thickness);
        if (s.active) c.dl->AddRectFilled(a, ImVec2(b.x, a.y + 3.0f * sc), to_imu32(c.c.accent_active));
        const float y1 = y + 9.0f * sc, y2 = y1 + fb->FontSize + 5.0f * sc, y3 = y2 + fc->FontSize + 4.0f * sc;
        c.text(fb, a.x + in, y1, s.active ? c.c.text_primary : c.ink(0.30f), capitals(s.title) + (s.active ? "  [ACTIVE]" : ""));
        c.text(fc, a.x + in, y2, s.damaged ? c.c.status_warn : s.used ? c.c.text_secondary : c.c.text_disabled, fitted(fc, s.detail, each - 2.0f * in));
        c.text(fc, a.x + in, y3, s.unlocked > 0 ? c.c.status_ok : c.c.text_secondary, s.used ? s.when + (s.autosaved ? "  (auto)" : "") : "Ready to Save");
    }
    return h + 10.0f * sc;
}

float draw_group(Canvas &c, const Group &g, float x, float y, float w, bool first, bool draw) {
    if (g.title.empty()) return 0.0f;
    ImFont *f = c.p.font_caption_bold;
    const float sc = c.sc, h = std::max(26.0f * sc, f->FontSize + 8.0f * sc), above = first ? 0.0f : 10.0f * sc;
    if (draw) {
        /* Oxblood accent bar + crisp bold section label + full-width metal rule */
        const std::string title = capitals(g.title);
        const float at = y + above, tw = calc_text_size(f, title.c_str()).x;
        c.dl->AddRectFilled(ImVec2(x, at + 4.0f * sc), ImVec2(x + 4.0f * sc, at + h - 4.0f * sc), to_imu32(c.c.accent_active), 1.5f);
        c.text(f, x + 12.0f * sc, at + (h - f->FontSize) * 0.5f, c.ink(0.40f), title);
        float right = x + w;
        if (!g.note.empty()) {
            const std::string note = fitted(c.p.font_caption, g.note, w * 0.6f);
            const float nw = calc_text_size(c.p.font_caption, note.c_str()).x;
            c.text(c.p.font_caption, right - nw, at + (h - c.p.font_caption->FontSize) * 0.5f, c.c.text_secondary, note);
            right -= nw + 14.0f * sc;
        }
        const float left = x + 26.0f * sc + tw, rule = at + h * 0.5f;
        if (left < right - 8.0f * sc) c.dl->AddLine(ImVec2(left, rule), ImVec2(right, rule), to_imu32(c.c.border_metal), std::max(1.0f, sc * 0.85f));
    }
    return above + h + 4.0f * sc;
}

/* Original or Remaster: the large switch at the top of Video. */
void draw_hero(Canvas &c, const Row &r, ImVec2 a, ImVec2 b, bool chosen) {
    ImFont *fb = c.p.font_body_bold, *fc = c.p.font_caption;
    const float sc = c.sc, h = b.y - a.y, pad = 20.0f * sc, round = c.t.metrics.corner_radius;
    c.box(a, b, chosen ? c.c.row_selected : c.c.panel_elevated, chosen ? c.c.accent_active : c.c.border_metal, round + 2.0f, c.edge());
    if (chosen) draw_focus_ring(c.dl, a, b, c.t);
    const float seg_w = std::min((b.x - a.x) * 0.40f, 360.0f * sc), seg_h = std::max(48.0f * sc, fb->FontSize + 24.0f * sc);
    const ImVec2 s0(b.x - pad - seg_w, a.y + (h - seg_h) * 0.5f), s1(b.x - pad, s0.y + seg_h);
    const float room = s0.x - a.x - 2.0f * pad, y1 = a.y + 14.0f * sc;
    c.text(fb, a.x + pad, y1, c.c.text_primary, "PRESENTATION MODE");
    c.text(fc, a.x + pad, y1 + fb->FontSize + 7.0f * sc, r.on ? tk_color_blend(c.c.status_ok, c.c.text_primary, 0.35f) : c.ink(0.30f),
           fitted(fc, r.on ? "Lighting: " + c.m.lighting : r.effect, room));
    for (const Hint &q : c.m.hints)
        if (q.act == Act::Switch) c.text(c.p.font_caption_bold, a.x + pad, b.y - fc->FontSize - 12.0f * sc, c.ink(0.25f), "Quick Switch: " + prompt_words(q.prompt));

    c.box(s0, s1, c.c.bg_canvas, c.c.border_strong, round + 3.0f, c.edge());
    const size_t n = r.options.size();
    for (size_t i = 0; i < n; ++i) {
        const float each = seg_w / static_cast<float>(n);
        const ImVec2 o0(s0.x + each * static_cast<float>(i) + 3.0f, s0.y + 3.0f), o1(s0.x + each * static_cast<float>(i + 1u) - 3.0f, s1.y - 3.0f);
        const bool over = c.hit(o0, o1, Hit::Option, r.id, static_cast<int>(i)), on = r.options[i].current;
        if (on) c.box(o0, o1, c.c.accent_active, c.c.focus_ring_outer, round + 1.0f);
        else if (over) c.dl->AddRectFilled(o0, o1, to_imu32(c.c.row_hover), round + 1.0f);
        c.middle(fb, o0, o1, on ? c.c.text_on_accent : c.ink(0.35f), capitals(r.options[i].text));
    }
}

void draw_row(Canvas &c, const Row &r, ImVec2 a, ImVec2 b, bool chosen) {
    ImFont *fr = c.p.font_body, *fb = c.p.font_body_bold, *fcb = c.p.font_caption_bold, *fv = chosen ? fb : fr;
    const float sc = c.sc, h = b.y - a.y, w = b.x - a.x, round = c.t.metrics.corner_radius, right = b.x - 18.0f * sc, mid = a.y + h * 0.5f;
    const bool over = c.over(a, b);
    c.box(a, b, !r.enabled ? (chosen ? c.c.panel_elevated : c.c.row_disabled) : chosen ? c.c.row_selected : over ? c.c.row_hover : c.c.panel_bg,
          over && r.enabled ? c.c.border_metal : c.c.border_subtle, round + 1.0f);
    if (chosen) {
        c.dl->AddRectFilled(a, ImVec2(a.x + 4.5f * sc, b.y), to_imu32(r.enabled ? c.c.accent_active : c.c.border_strong), round);
        draw_focus_ring(c.dl, a, b, c.t);
    }
    const TkColor value = !r.enabled ? c.c.text_disabled : chosen ? c.c.text_on_accent : c.c.text_primary;
    const TkColor arrows = !r.enabled ? c.c.text_disabled : chosen ? c.c.focus_ring_outer : c.c.text_secondary;
    float label_end = right;                                                     /* where the widget begins */

    if (r.widget == Widget::Toggle) {
        const float sw = 50.0f * sc, sh = 26.0f * sc, knob = (sh - 6.0f * sc) * 0.5f;
        const ImVec2 s0(right - sw, mid - sh * 0.5f), s1(right, mid + sh * 0.5f);
        c.box(s0, s1, !r.enabled ? c.c.row_disabled : r.on ? c.c.accent_active : c.c.bg_canvas, r.on && r.enabled ? c.c.focus_ring_outer : c.c.border_strong, sh * 0.5f, c.edge());
        c.dl->AddCircleFilled(ImVec2(r.on ? s1.x - knob - 3.5f * sc : s0.x + knob + 3.5f * sc, mid), knob, to_imu32(r.enabled ? c.c.text_primary : c.c.text_disabled), 18);
        const ImVec2 z = calc_text_size(fv, r.value.c_str());
        label_end = s0.x - 14.0f * sc - z.x;
        c.text(fv, label_end, mid - z.y * 0.5f, !r.enabled || chosen || r.on ? value : c.ink(0.35f), r.value);
    } else if (r.widget == Widget::Slider) {
        const ImVec2 z = calc_text_size(fb, r.value.c_str());
        const float vw = std::max(84.0f * sc, z.x + 14.0f * sc), bw = std::min(176.0f * sc, w * 0.25f), bh = 10.0f * sc, aw = std::max(20.0f * sc, fcb->FontSize + 6.0f * sc);
        const float rx = right - aw, x1 = rx - vw - 12.0f * sc, x0 = x1 - bw, lx = x0 - aw - 4.0f * sc;
        c.text(fcb, lx, mid - fcb->FontSize * 0.5f, arrows, "<");
        c.text(fcb, rx + 4.0f * sc, mid - fcb->FontSize * 0.5f, arrows, ">");
        c.box(ImVec2(x0, mid - bh * 0.5f), ImVec2(x1, mid + bh * 0.5f), c.c.bg_canvas, c.c.border_strong, 4.0f);
        if (r.fraction > 0.001f) c.dl->AddRectFilled(ImVec2(x0, mid - bh * 0.5f), ImVec2(x0 + bw * r.fraction, mid + bh * 0.5f), to_imu32(r.enabled ? c.c.accent_active : c.c.text_disabled), 4.0f);
        const float dx = x0 + bw * r.standard_fraction;
        c.dl->AddLine(ImVec2(dx, mid - bh * 0.5f - 3.0f * sc), ImVec2(dx, mid - bh * 0.5f), to_imu32(c.c.text_secondary), std::max(1.0f, 1.5f * sc));
        c.text(fv, rx - calc_text_size(fv, r.value.c_str()).x - 4.0f * sc, mid - z.y * 0.5f, value, r.value);
        label_end = lx;
        const float f = std::max(0.0f, std::min(1.0f, (c.m.mouse.x - x0) / bw));
        if (c.m.mouse.on && c.m.mouse.grab == r.id) { c.kind = Hit::Slider; c.row = r.id; c.part = f; }
        else if (over && !c.hit(ImVec2(lx - 8.0f * sc, a.y), ImVec2(x0 - 6.0f * sc, b.y), Hit::Less, r.id) && !c.hit(ImVec2(x1 + 6.0f * sc, a.y), b, Hit::More, r.id))
            (void)c.hit(ImVec2(x0 - 6.0f * sc, a.y), ImVec2(x1 + 6.0f * sc, b.y), Hit::Slider, r.id, 0, f);
    } else if (r.widget == Widget::Action) {
        const bool asked = c.m.ask.on && c.m.ask.row == r.id;
        const ImVec2 z = calc_text_size(fb, r.value.c_str());
        const float pw = std::max(114.0f * sc, z.x + 30.0f * sc), ph = std::min(h - 10.0f * sc, fb->FontSize + 14.0f * sc);
        const ImVec2 p0(right - pw, mid - ph * 0.5f), p1(right, mid + ph * 0.5f);
        c.box(p0, p1, asked ? c.c.status_warn : !r.enabled ? c.c.bg_canvas : chosen ? c.c.accent_active : c.c.panel_elevated,
              chosen && r.enabled ? c.c.focus_ring_outer : c.c.border_strong, round + 2.0f);
        c.middle(fb, p0, p1, asked ? c.c.bg_canvas : value, r.value);
        label_end = p0.x;
    } else if (r.widget == Widget::Binding) {
        const Binding *b1 = nullptr;
        for (const Binding &x : c.m.bindings) if (x.button == r.id - ROW_CTL_BIND) b1 = &x;
        const float pw = std::min(150.0f * sc, w * 0.2f), ph = std::min(h - 10.0f * sc, fr->FontSize + 14.0f * sc), gap = 10.0f * sc;
        for (int i = 1; i >= 0 && i < static_cast<int>(r.options.size()); --i) {
            const ImVec2 p0(right - pw * static_cast<float>(2 - i) - gap * static_cast<float>(1 - i), mid - ph * 0.5f), p1(p0.x + pw, mid + ph * 0.5f);
            const bool on = c.hit(p0, p1, Hit::Option, r.id, i), twice = b1 && (i ? b1->key_twice : b1->pad_twice), held = b1 && b1->held;
            c.box(p0, p1, held ? c.c.accent_active : on ? c.c.row_hover : c.c.bg_canvas, twice ? c.c.status_warn : chosen ? c.c.focus_ring_outer : c.c.border_strong, round + 2.0f);
            c.middle(fr, p0, p1, value, fitted(fr, r.options[static_cast<size_t>(i)].text, pw - 10.0f * sc));
            label_end = p0.x;
        }
    } else {
        /* crisp <  Value  > stepper */
        const float pad = std::max(24.0f * sc, fcb->FontSize + 8.0f * sc);
        const std::string shown = fitted(fv, r.value, w * 0.55f);
        const ImVec2 z = calc_text_size(fv, shown.c_str());
        const float vx = right - pad - z.x, lx = vx - pad;
        c.text(fcb, lx, mid - fcb->FontSize * 0.5f, arrows, "<");
        c.text(fv, vx, mid - z.y * 0.5f, value, shown);
        c.text(fcb, right - fcb->FontSize * 0.65f, mid - fcb->FontSize * 0.5f, arrows, ">");
        label_end = lx;
        if (!c.hit(ImVec2(lx - 10.0f * sc, a.y), ImVec2(vx + z.x * 0.5f, b.y), Hit::Less, r.id)) (void)c.hit(ImVec2(vx + z.x * 0.5f, a.y), b, Hit::More, r.id);
    }
    float x = a.x + 18.0f * sc;
    ImFont *fl = chosen ? fb : fr;
    std::string words = r.label;
    if (r.widget == Widget::Binding) for (const Binding &q : c.m.bindings) if (q.button == r.id - ROW_CTL_BIND && !q.action.empty()) words += " - " + q.action;
    const std::string label = fitted(fl, words, label_end - x - 24.0f * sc);
    c.text(fl, x, mid - fl->FontSize * 0.5f, r.enabled ? c.c.text_primary : c.c.text_disabled, label);
    x += calc_text_size(fl, label.c_str()).x + 12.0f * sc;
    if ((r.flags & kChanged) && r.enabled) c.dl->AddCircleFilled(ImVec2(x, mid), 3.0f * sc, to_imu32(c.c.accent_active), 12);        /* not at its default */
}

/* Everything between the tabs and the description, from y on. Returns where it ends; from, to: the chosen row. */
float draw_body(Canvas &c, float x, float y, float w, bool draw, float *from, float *to) {
    const float gap = c.t.metrics.row_gap, sc = c.sc;
    if (!c.m.saves && c.m.page == TK_PAGE_CONTROLS) y += draw_seats(c, x, y, w, draw);
    if (c.m.saves || c.m.page == TK_PAGE_SYSTEM) y += draw_slots(c, x, y, w, draw);
    const float row_h = std::max(c.t.metrics.row_height, c.p.font_body->FontSize + 24.0f * sc);
    const float hero_h = std::max(108.0f * sc, c.p.font_body_bold->FontSize + c.p.font_caption->FontSize * 2.0f + 48.0f * sc);
    for (size_t g = 0; g < c.m.groups.size(); ++g) {
        const Group &group = c.m.groups[g];
        y += draw_group(c, group, x, y, w, g == 0, draw);
        for (int i = group.first; i < group.first + group.count && i < static_cast<int>(c.m.rows.size()); ++i) {
            const Row &r = c.m.rows[static_cast<size_t>(i)];
            const float h = r.widget == Widget::Hero ? hero_h : row_h;
            const bool chosen = i == c.m.selected;
            if (chosen) { *from = i == 0 ? y - 200.0f * sc : y; *to = y + h; }
            if (draw && ((y + h > c.top && y < c.bottom) || c.m.mouse.grab == r.id)) {
                const ImVec2 a(x, y), b(x + w, y + h);
                (void)c.hit(a, b, Hit::Row, r.id);
                if (r.widget == Widget::Hero) draw_hero(c, r, a, b, chosen);
                else draw_row(c, r, a, b, chosen);
            }
            y += h + gap;
        }
    }
    return y;
}

/* The question over the menu: 15 seconds of a display setting, "really?", or the wait for a new button. */
void draw_question(Canvas &c, const TkRect &panel, double now) {
    const Model &m = c.m;
    std::string title, yes, no = "Cancel";
    std::vector<std::string> lines;
    double left = 0.0, total = 0.0;
    if (m.trial.on) {
        title = "Keep This Setting?"; yes = "Keep"; no = "Take Back";
        lines = { m.trial.what, "Without an answer it goes back by itself." };
        left = m.trial.until - now; total = m.trial.total;
    } else if (m.capture.on) {
        title = "New Button for " + m.capture.what;
        if (m.capture.button < 0) title = m.capture.what;
        lines = { m.capture.pad && m.capture.key ? "Press the button or the key you want." : m.capture.pad ? "Press the button you want." : "Press the key you want." };
        left = m.capture.until - now; total = m.capture.total;
    } else if (m.ask.on) {
        title = m.ask.title; yes = m.ask.yes; no = m.ask.no; lines = m.ask.lines;
    } else {
        return;
    }
    ImFont *ft = c.p.font_title, *fc = c.p.font_caption, *fb = c.p.font_body_bold;
    const float sc = c.sc, in = 24.0f * sc, w = std::min(panel.w * 0.76f, 600.0f * sc), bh = std::max(38.0f * sc, fb->FontSize + 16.0f * sc);
    float h = 20.0f * sc + ft->FontSize + 12.0f * sc + bh + 38.0f * sc;
    for (const std::string &l : lines) h += calc_text_size(fc, l.c_str(), w - 2.0f * in).y + 5.0f * sc;
    if (total > 0.0) h += 26.0f * sc;
    const ImVec2 a(std::floor(panel.x + (panel.w - w) * 0.5f), std::floor(panel.y + (panel.h - h) * 0.5f)), b(a.x + w, a.y + h);
    c.dl->AddRectFilled(ImVec2(panel.x, panel.y), ImVec2(panel.x + panel.w, panel.y + panel.h), IM_COL32(8, 6, 8, 185));
    c.dl->AddRectFilled(a, b, to_imu32(c.c.panel_elevated), c.t.metrics.corner_radius + 2.0f);
    draw_focus_ring(c.dl, a, b, c.t);
    c.kind = Hit::None;                                     /* nothing below it counts */
    if (total > 0.0) title += "  (" + std::to_string(std::max(0, static_cast<int>(std::ceil(left)))) + ")";
    c.text(ft, a.x + in, a.y + 20.0f * sc, c.c.text_primary, title);
    float y = a.y + 32.0f * sc + ft->FontSize;
    for (const std::string &l : lines) { c.text(fc, a.x + in, y, c.ink(0.4f), l, w - 2.0f * in); y += calc_text_size(fc, l.c_str(), w - 2.0f * in).y + 5.0f * sc; }
    const float by = b.y - bh - 18.0f * sc;
    if (total > 0.0) {
        const float part = static_cast<float>(std::max(0.0, std::min(1.0, left / total)));
        const ImVec2 p0(a.x + in, by - 24.0f * sc), p1(b.x - in, by - 14.0f * sc);
        c.dl->AddRectFilled(p0, p1, to_imu32(c.c.bg_canvas), 4.0f);
        c.dl->AddRectFilled(p0, ImVec2(p0.x + (p1.x - p0.x) * part, p1.y), to_imu32(c.c.accent_active), 4.0f);
    }
    const float bw = (w - 2.0f * in - 16.0f * sc) * 0.5f;
    const auto answer = [&](float x, const std::string &s, Hit k) {
        const ImVec2 p0(x, by), p1(x + bw, by + bh);
        const bool over = c.hit(p0, p1, k), strong = k == Hit::Yes;
        c.box(p0, p1, strong ? c.c.accent_active : c.c.row_hover, over ? c.c.focus_ring_outer : c.c.border_strong, c.t.metrics.corner_radius + 2.0f, over ? c.edge() : 1.0f);
        c.middle(fb, p0, p1, strong ? c.c.text_on_accent : c.c.text_primary, s);
    };
    if (!yes.empty()) answer(a.x + in, yes, Hit::Yes);
    answer(b.x - in - bw, no, Hit::No);
}

void draw_footer(Canvas &c, const TkRect &panel) {
    TkFooterGlyphItem item[TK_FOOTER_MAX_ITEMS]{};
    std::string glyph[TK_FOOTER_MAX_ITEMS];
    int act[TK_FOOTER_MAX_ITEMS]{};
    size_t n = 0;
    for (const Hint &h : c.m.hints) {
        if (n >= TK_FOOTER_MAX_ITEMS) break;
        glyph[n] = prompt_words(h.prompt);
        const std::string second = prompt_words(h.prompt2);
        if (!second.empty()) glyph[n] += (glyph[n].empty() ? "" : " / ") + second;
        const bool key = h.prompt.cell < 0 || h.prompt.cell >= static_cast<int>(TK_PROMPT_SET_KEYBOARD) * static_cast<int>(TK_PHYS_PAD_COUNT);
        item[n].glyph = glyph[n].c_str();
        item[n].action = h.text.c_str();
        item[n].accent = key ? TK_GLYPH_KEY : h.act == Act::Accept || h.act == Act::Yes || h.act == Act::Keep ? TK_GLYPH_CONFIRM_A
                       : h.act == Act::Back || h.act == Act::No || h.act == Act::Revert ? TK_GLYPH_BACK_B
                       : h.act == Act::Reset || h.act == Act::Undo ? TK_GLYPH_ACTION_X
                       : h.act == Act::Switch || h.act == Act::PadTest ? TK_GLYPH_ALT_Y : TK_GLYPH_BUMPER;
        act[n++] = static_cast<int>(h.act);
    }
    TkFooterBarLayout l{};
    const auto measure = [](const char *txt, float, void *font) -> float { return calc_text_size(static_cast<ImFont *>(font), txt ? txt : "").x; };
    tk_theme_layout_footer_bar(&c.t, panel, item, n, measure, c.p.font_caption_bold, &l);
    const auto fill = [&](const TkRect &r, TkColor col) { c.dl->AddRectFilled(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h), to_imu32(col)); };
    fill(l.bar_rect, c.c.bg_canvas);
    fill(l.divider_rect, c.c.border_metal);
    for (size_t i = 0; i < l.count; ++i) {
        const TkFooterGlyphSlot &s = l.slots[i];
        if (!s.visible) continue;
        const ImVec2 a(s.badge_rect.x, s.badge_rect.y), b(a.x + s.badge_rect.w, a.y + s.badge_rect.h);
        const bool over = c.hit(ImVec2(s.item_rect.x, s.item_rect.y), ImVec2(s.item_rect.x + s.item_rect.w, s.item_rect.y + s.item_rect.h), Hit::Hint, 0, act[i]);
        c.box(a, b, s.badge_fill, s.badge_border, c.t.metrics.corner_radius + 2.0f, c.edge());
        c.middle(c.p.font_caption_bold, a, b, s.badge_text, item[i].glyph);
        c.text(c.p.font_caption, s.label_rect.x, s.item_rect.y + (s.item_rect.h - c.p.font_caption->FontSize) * 0.5f,
               over ? c.c.text_primary : tk_color_blend(s.label_text, c.c.text_primary, 0.45f), item[i].action);
    }
}

/* What the chosen row is and does, or what just happened. */
void draw_description(Canvas &c, float x, float y, float w, float h) {
    const Model &m = c.m;
    const float sc = c.sc, pad = c.t.metrics.panel_padding, in = pad + 14.0f * sc, room = std::max(120.0f, w - pad - in);
    c.dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), to_imu32(c.c.panel_elevated));
    draw_steel(c.dl, ImVec2(x, y), ImVec2(x + w, y + h), sc, .22f, c.t);
    c.dl->AddLine(ImVec2(x, y), ImVec2(x + w, y), to_imu32(c.c.border_metal), 1.0f);
    const Row *r = m.selected >= 0 && m.selected < static_cast<int>(m.rows.size()) ? &m.rows[static_cast<size_t>(m.selected)] : nullptr;
    const auto tone = [&](Tone t) { return t == Tone::Warn ? c.c.status_warn : t == Tone::Good ? c.c.status_ok : c.c.text_primary; };
    const bool told = !m.status.text.empty();
    std::string line, small;
    TkColor small_ink = c.ink(0.2f);
    if (r) {
        line = r->about;
        const auto add = [&small](const std::string &s) { if (!s.empty()) small += (small.empty() ? "" : "   \xC2\xB7   ") + s; };
        static const char *const cost[] = { "", "GPU: Low", "GPU: Medium", "GPU: High" };
        if (!m.pending.empty()) { add(m.pending); small_ink = c.c.status_warn; }
        else if (!r->enabled) { if (r->why != m.status.text) add(r->why); small_ink = c.c.status_warn; }
        else {
            add(r->effect);
            if (r->flags & kChanged) add("Default: " + r->standard_text);
            add(cost[static_cast<int>(r->cost)]);
            if (r->flags & kAfterClosing) add("Shows when the game goes on");
        }
    }
    if (told) line = m.status.text;
    c.dl->AddRectFilled(ImVec2(x + pad, y + 10.0f * sc), ImVec2(x + pad + 4.0f * sc, y + h - 10.0f * sc),
                        to_imu32(told ? tone(m.status.tone) : c.c.accent_active), 1.5f);
    c.text(c.p.font_body, x + in, y + 8.0f * sc, told ? tone(m.status.tone) : c.ink(0.65f), line, room);
    c.text(c.p.font_caption, x + in, y + h - 9.0f * sc - c.p.font_caption->FontSize, small_ink, fitted(c.p.font_caption, small, room));
}

void draw_menu(Canvas &c, const TkResolvedViewport &vp, float dt, double now) {
    const Model &m = c.m;
    Picture &p = c.p;
    const float sc = c.sc;
    c.dl->AddRectFilled(ImVec2(static_cast<float>(vp.ui_x), static_cast<float>(vp.ui_y)),
                        ImVec2(static_cast<float>(vp.ui_x + vp.ui_w), static_cast<float>(vp.ui_y + vp.ui_h)), to_imu32(c.c.bg_scrim));
    const TkRect safe = tk_theme_compute_safe_area(static_cast<float>(vp.ui_w), static_cast<float>(vp.ui_h), m.safe_area * 100.0f, nullptr);
    const TkRect panel = m.saves
        ? tk_theme_center_panel(safe, std::min(safe.w * 0.86f, 1060.0f * sc), std::min(safe.h * 0.88f, 720.0f * sc), std::min(safe.w, 600.0f), std::min(safe.h, 420.0f))
        : tk_theme_center_panel(safe, std::min(safe.w * 0.88f, 1200.0f * sc), std::min(safe.h * 0.90f, 790.0f * sc), std::min(safe.w, 640.0f), std::min(safe.h, 460.0f));
    ImFont *ft = p.font_title, *fr = p.font_body, *fb = p.font_body_bold, *fcb = p.font_caption_bold;
    const float pad = c.t.metrics.panel_padding, round = c.t.metrics.corner_radius, bar = 4.5f * sc;
    const float header_h = std::max(64.0f * sc, ft->FontSize + 26.0f * sc), tab_h = m.saves ? 0.0f : std::max(48.0f * sc, fb->FontSize + 22.0f * sc);
    const float text_h = fr->FontSize * 2.1f + p.font_caption->FontSize + 26.0f * sc, footer_h = c.t.metrics.footer_height;
    const ImVec2 q0(panel.x, panel.y), q1(panel.x + panel.w, panel.y + panel.h);

    /* Subtle dark drop shadow behind panel for crisp separation from paused gameplay */
    c.dl->AddRectFilled(ImVec2(q0.x - 6.0f * sc, q0.y - 4.0f * sc), ImVec2(q1.x + 6.0f * sc, q1.y + 10.0f * sc), IM_COL32(0, 0, 0, 150), round + 6.0f);
    c.box(q0, q1, c.c.panel_bg, c.c.border_strong, round + 2.0f, c.edge());

    /* Top oxblood bar & Header */
    c.dl->AddRectFilled(q0, ImVec2(q1.x, q0.y + bar), to_imu32(c.c.accent_active));
    c.dl->AddRectFilled(ImVec2(q0.x, q0.y + bar), ImVec2(q1.x, q0.y + header_h), to_imu32(c.c.bg_canvas));
    draw_panel_dress(c.dl, panel, header_h, sc, c.t);
    const float head_mid = q0.y + bar + (header_h - bar) * 0.5f;
    c.text(ft, q0.x + pad, head_mid - ft->FontSize * 0.5f, c.c.text_primary, capitals(m.title));
    const std::string state = capitals(m.state), look = m.remaster ? "REMASTER" : "ORIGINAL PS1";
    const float state_x = q1.x - pad - calc_text_size(fcb, state.c_str()).x;
    c.text(fcb, state_x, head_mid - fcb->FontSize * 0.5f, m.state == "Online" ? c.c.status_ok : c.ink(0.45f), state);
    const ImVec2 l0(state_x - 42.0f * sc - calc_text_size(fcb, look.c_str()).x, head_mid - fcb->FontSize * 0.5f - 5.0f * sc), l1(state_x - 18.0f * sc, head_mid + fcb->FontSize * 0.5f + 5.0f * sc);
    c.box(l0, l1, m.remaster ? c.c.accent : c.c.panel_elevated, m.remaster ? c.c.accent_active : c.c.border_strong, round + 2.0f, c.edge());
    c.middle(fcb, l0, l1, m.remaster ? c.c.text_on_accent : c.c.text_primary, look);

    /* 4-Page Spacious Tab Bar with styled LB / RB bumper pills */
    const float tabs_y = q0.y + header_h;
    if (!m.saves && !m.pages.empty()) {
        c.dl->AddRectFilled(ImVec2(q0.x, tabs_y), ImVec2(q1.x, tabs_y + tab_h), to_imu32(c.c.panel_elevated));
        draw_steel(c.dl, ImVec2(q0.x, tabs_y), ImVec2(q1.x, tabs_y + tab_h), sc, .24f, c.t);
        c.dl->AddLine(ImVec2(q0.x, tabs_y + tab_h), ImVec2(q1.x, tabs_y + tab_h), to_imu32(c.c.border_metal), c.t.metrics.border_thickness);
        for (const Hint &h : m.hints) if (h.act == Act::Page) { p.cap[0] = prompt_words(h.prompt); p.cap[1] = prompt_words(h.prompt2); }
        const float cap_w = std::max(44.0f * sc, std::max(calc_text_size(fcb, p.cap[0].c_str()).x, calc_text_size(fcb, p.cap[1].c_str()).x) + 22.0f * sc);
        const float cap_h = std::max(28.0f * sc, fcb->FontSize + 10.0f * sc), cap_y = tabs_y + (tab_h - cap_h) * 0.5f;
        for (int i = 0; i < 2; ++i) {
            const ImVec2 a(i ? q1.x - pad - cap_w : q0.x + pad, cap_y), b(a.x + cap_w, cap_y + cap_h);
            c.box(a, b, c.c.badge_bg, c.c.border_strong, round + 2.0f, c.edge());
            c.middle(fcb, a, b, c.c.text_primary, p.cap[i]);
        }
        const float x0 = q0.x + pad + cap_w + 14.0f * sc, each = (q1.x - q0.x - 2.0f * (pad + cap_w + 14.0f * sc)) / static_cast<float>(m.pages.size());
        for (size_t i = 0; i < m.pages.size(); ++i) {
            const ImVec2 a(x0 + each * static_cast<float>(i), tabs_y), b(a.x + each, tabs_y + tab_h);
            const bool active = m.page == static_cast<int>(i), over = c.hit(a, b, Hit::Page, 0, static_cast<int>(i));
            if (active) {
                c.dl->AddRectFilled(ImVec2(a.x + 4.0f, a.y + 4.0f), ImVec2(b.x - 4.0f, b.y - 1.0f), to_imu32(c.c.accent), round);
                c.dl->AddRectFilled(ImVec2(a.x + 4.0f, b.y - 3.5f), ImVec2(b.x - 4.0f, b.y), to_imu32(c.c.focus_ring_outer));
            } else if (over) {
                c.dl->AddRectFilled(ImVec2(a.x + 4.0f, a.y + 4.0f), ImVec2(b.x - 4.0f, b.y - 2.0f), to_imu32(c.c.row_hover), round);
            }
            c.middle(active ? fb : fr, a, b, active ? c.c.text_on_accent : c.ink(0.45f), m.pages[i]);
        }
    }

    /* The rows, scrolled so that the chosen one is in sight unless the wheel has gone elsewhere. */
    const float body_b = q1.y - footer_h - text_h - 6.0f * sc, bx = q0.x + pad, bw = panel.w - 2.0f * pad - 12.0f * sc;
    float body_y = tabs_y + tab_h + 6.0f * sc;
    if (!m.saves && m.page == TK_PAGE_CONTROLS && m.pad.on) body_y += 6.0f * sc + draw_pad_test(c, bx, body_y + 6.0f * sc, bw);        /* in sight at every row */
    const float view = std::max(1.0f, body_b - body_y), edge = 8.0f * sc;
    float from = 0.0f, to = 0.0f;
    const float whole = draw_body(c, bx, 0.0f, bw, false, &from, &to) + 2.0f * edge, most = std::max(0.0f, whole - view);
    const int place = m.saves ? TK_PAGE_COUNT : m.page;
    const bool jump = p.place != place || p.opened != m.page_since || m.calm;
    if (p.place != place || p.opened != m.page_since) { p.scroll_to = 0.0f; p.wheel = m.wheel; p.place = place; p.opened = m.page_since; }
    if (m.follow) {
        const float margin = std::min(view * 0.25f, 90.0f * sc);
        p.scroll_to = std::max(std::min(p.scroll_to, from + edge - margin), to + edge + margin - view);
    } else {
        p.scroll_to += (m.wheel - p.wheel) * (c.t.metrics.row_height + c.t.metrics.row_gap);
    }
    p.wheel = m.wheel;
    p.scroll_to = std::max(0.0f, std::min(most, p.scroll_to));
    p.scroll += (p.scroll_to - p.scroll) * (jump ? 1.0f : 1.0f - std::exp(-dt * 20.0f));
    if (std::fabs(p.scroll - p.scroll_to) < 0.5f) p.scroll = p.scroll_to;
    c.top = body_y; c.bottom = body_b;
    c.dl->PushClipRect(ImVec2(q0.x + 2.0f, body_y), ImVec2(q1.x - 2.0f, body_b), true);
    (void)draw_body(c, bx, std::round(body_y + edge - p.scroll), bw, true, &from, &to);
    c.dl->PopClipRect();
    c.top = -FLT_MAX; c.bottom = FLT_MAX;
    if (most > 0.0f) {
        const float len = std::max(24.0f * sc, view * view / whole), at = body_y + (view - len) * p.scroll / most, x = q1.x - pad * 0.5f - 3.0f * sc;
        c.dl->AddRectFilled(ImVec2(x, body_y), ImVec2(x + 6.0f * sc, body_b), to_imu32(c.c.bg_canvas), 3.0f * sc);
        c.dl->AddRectFilled(ImVec2(x, at), ImVec2(x + 6.0f * sc, at + len), to_imu32(c.c.border_strong), 3.0f * sc);
    }

    draw_description(c, q0.x, q1.y - footer_h - text_h, panel.w, text_h);
    const Hit kind = c.kind;
    draw_question(c, panel, now);
    const bool open_question = m.trial.on || m.capture.on || m.ask.on;
    if (!open_question) c.kind = kind;
    draw_footer(c, panel);
}

void release_imgui(Picture &p) {
    if (!p.imgui) return;
    ImGuiContext *prev = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(p.imgui);
#if defined(TK_MP_HAS_IMGUI_GL3)
    if (p.gl_ready) {
        ImGui_ImplOpenGL3_Shutdown();
        p.gl_ready = false;
    }
#endif
    ImGui::DestroyContext(p.imgui);
    ImGui::SetCurrentContext(prev == p.imgui ? nullptr : prev);
    p.imgui = nullptr;
    p.loaded_body_px = 0;
    p.fonts_loaded = false;
}

#if defined(TK_MP_HAS_IMGUI_GL3)
void draw_builtin(Picture &p, const Model &m, const TkResolvedViewport &vp, int fb_w, int fb_h, double dt) {
    ImGuiContext *prev = ImGui::GetCurrentContext();
    if (!p.imgui) {
        p.imgui = ImGui::CreateContext();
        ImGui::SetCurrentContext(p.imgui);
        ImGui::GetIO().IniFilename = nullptr;
    }
    ImGui::SetCurrentContext(p.imgui);
    if (!p.gl_ready) p.gl_ready = ImGui_ImplOpenGL3_Init(nullptr);
    if (!p.gl_ready) {
        ImGui::SetCurrentContext(prev);
        return;
    }
    TkTheme theme{};
    tk_theme_build(&theme, m.contrast ? TK_THEME_HIGH_CONTRAST : TK_THEME_DEFAULT, static_cast<float>(vp.ui_w), static_cast<float>(vp.ui_h),
                   compute_overlay_dpi_scale(vp), m.size, m.text_size);
    ensure_imgui_fonts(p, theme);

    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(fb_w), static_cast<float>(fb_h));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    io.DeltaTime = static_cast<float>(std::max(1e-4, std::min(0.25, dt)));
    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();

    const double now = tk_now_sec();
    ImDrawList *menu = ImGui::GetBackgroundDrawList(), *over = ImGui::GetForegroundDrawList();
    if (m.phase != Phase::Closed) {
        Canvas c{ menu, m, theme, theme.palette, p, theme.metrics.effective_scale };
        draw_menu(c, vp, io.DeltaTime, now);
        if (m.mouse.on) {
            tk_menu_view_hit(c.kind, c.row, c.option, c.part);
            draw_themed_software_cursor(menu, m.mouse.x, m.mouse.y, theme);
        }
        /* It comes and goes in a moment: the whole menu, whatever it is made of. */
        double seen = m.phase == Phase::Opening ? (now - m.phase_since) / kOpenSec : m.phase == Phase::Closing ? 1.0 - (now - m.phase_since) / kCloseSec : 1.0;
        seen = std::max(0.0, std::min(1.0, seen));
        if (seen < 1.0)
            for (ImDrawVert &v : menu->VtxBuffer) {
                const ImU32 a = static_cast<ImU32>(static_cast<double>(v.col >> IM_COL32_A_SHIFT & 0xFFu) * seen);
                v.col = (v.col & ~IM_COL32_A_MASK) | a << IM_COL32_A_SHIFT;
            }
    }
    Canvas top{ over, m, theme, theme.palette, p, theme.metrics.effective_scale };
    const TkRect safe = tk_theme_compute_safe_area(static_cast<float>(vp.ui_w), static_cast<float>(vp.ui_h), std::max(1.0f, m.safe_area * 100.0f), nullptr);
    if (m.rate.on) draw_rate(top, safe);
    if (!m.toast.text.empty()) draw_toast(top, safe, now);

    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
#if defined(PSX_HAS_GAME_DISPATCH)
    gl_renderer_state_changed();   /* it goes past the renderer's note of what is bound */
#endif
    ImGui::SetCurrentContext(prev);
}
#endif

#endif  // TK_MP_HAS_IMGUI

/* ---- PsxMenuProvider ABI v2 Callbacks ---- */

#if defined(PSX_HAS_GAME_DISPATCH)
/* What the program itself has to say (a save, fast forward, a missing disc) comes in our letters. */
int take_message(const char *text, int ms) {
    tk_menu_provider_show_toast(text, ms / 1000.0);
    return 1;
}
#endif

int p_attach(void *, void *sdl_window, void *gl_context, const PsxMenuHost *host) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    if (!host || host->abi_version != PSX_MENU_ABI_VERSION) return 0;

    s.host = host;
    s.sdl_window = sdl_window;
    s.gl_context = gl_context;
    s.attached = true;
#if defined(PSX_HAS_GAME_DISPATCH)
    host_osd_set_taker(take_message);
#endif
    s.open = false;
    s.save_load_panel_mode = false;
    s.open_queued = false;
    s.paused_by_menu = s.over_game = false;
    s.focus_paused = false;
    s.quick_switch_key_held = false;
    s.show_live_input_test = false;
    s.toast_text.clear();
    s.toast_remaining_sec = 0.0;
    s.status = Note{};
    s.status_left_sec = 0.0;
    s.ask = Ask{};
    s.catching = ProviderState::CATCH_NOTHING;
    s.undo.on = false;
    s.save_due = false;
    s.phase = Phase::Closed;
    s.selected_seat = 0;
    s.has_video = false;
    s.video = TkMenuVideoInfo{};
    s.mouse_down = false;
    s.press.on = false;
    s.grab_row = 0;
    clear_nav_repeat_locked(s);
    /* Nobody draws yet. */
    picture().window = sdl_window;
    picture().context = gl_context;
    picture().assets = host->assets_dir ? host->assets_dir : "";
    picture().has_last = false;
    picture().attached = true;

    bool have_file = false;
    tk_settings_init_defaults(&s.settings);
    tk_settings_preview_init(&s.preview);
    tk_hotkey_init(&s.hotkey);

    if (s.has_hooks && s.hooks.settings_file_path && s.hooks.settings_file_path[0]) {
        s.settings_path = s.hooks.settings_file_path;
        TkSettingsIoResult io_res{};
        const bool loaded = tk_settings_load(s.settings_path.c_str(), &s.settings, &io_res);
        have_file = loaded && io_res.load_status != TK_SETTINGS_LOAD_DEFAULT_NEW;
    }
    recall_focus_locked(s);

    /* Respect the same launch env overrides as tk_title_glue_reload_settings()
     * so attaching the GL overlay never reverts TK_PRESENTATION / TK_ASPECT_RATIO
     * / TK_SAFE_START sessions back to defaults. */
    const char *env_safe = std::getenv("TK_SAFE_START");
    const bool safe_start_env = env_safe && env_safe[0] &&
        (std::strcmp(env_safe, "1") == 0 || ascii_ieq(env_safe, "true") ||
         ascii_ieq(env_safe, "yes") || ascii_ieq(env_safe, "on"));
    if (safe_start_env) {
        tk_settings_apply_safe_start(&s.settings);
    } else {
        const char *env_aspect = std::getenv("TK_ASPECT_RATIO");
        if (env_aspect && env_aspect[0]) {
            TkAspectMode env_am = TK_SETTINGS_DEFAULT_ASPECT_MODE;
            if (tk_aspect_mode_from_token(env_aspect, &env_am)) {
                s.settings.display.aspect_mode = env_am;
            }
        }
        const char *env_pres = std::getenv("TK_PRESENTATION");
        if (env_pres && env_pres[0]) {
            TkPresentationChoice env_p = TK_PRESENTATION_ORIGINAL;
            if (tk_presentation_from_token(env_pres, &env_p)) {
                s.settings.presentation = env_p;
            }
        }
    }
    if (s.settings.presentation == TK_PRESENTATION_REMASTER) {
        s.settings.graphics.dithering = false;
    }

    tk_pc_save_init();
    sync_pc_save_settings_locked(s);
    {
        TkPcSaveUiCallbacks ui_cbs{};
        ui_cbs.open_save_load_panel = tk_menu_provider_open_save_load_panel;
        ui_cbs.show_toast = tk_menu_provider_show_toast;
        tk_pc_save_set_ui_callbacks(&ui_cbs);
    }

    bool initial_focus = true;
    bool initial_in_client = true;
#if defined(TK_MP_HAS_SDL3)
    if (sdl_window) {
        const SDL_WindowFlags f = SDL_GetWindowFlags(static_cast<SDL_Window *>(sdl_window));
        initial_focus = (f & SDL_WINDOW_INPUT_FOCUS) != 0;
        initial_in_client = (f & SDL_WINDOW_MOUSE_FOCUS) != 0;
    }
#endif
    const TkCursorOps *cops = (s.has_hooks && s.hooks.cursor_ops_override)
                                  ? s.hooks.cursor_ops_override : nullptr;
    tk_cursor_init(&s.cursor, cops, initial_focus, initial_in_client);
    tk_hotkey_set_focused(&s.hotkey, initial_focus);
    tk_cursor_set_setup_mode(&s.cursor, current_context_locked(s) == TK_CONTEXT_HOST_IMPORT);
    tk_cursor_set_mouse_ui_nav(&s.cursor, s.settings.controls.mouse_ui_nav);

    TkWindowOps wops{};
    if (s.has_hooks && s.hooks.window_ops_override) {
        wops = *s.hooks.window_ops_override;
        if (!wops.host_set_fullscreen_mode && host->video_apply) {
            wops.host_set_fullscreen_mode = host_bridge_set_fullscreen;
            wops.host_get_fullscreen_mode = host_bridge_get_fullscreen;
        }
        tk_window_init(&s.window_mgr, sdl_window, &wops, &s.cursor,
#if defined(_WIN32)
                       true
#else
                       false
#endif
        );
    } else {
        tk_window_init(&s.window_mgr, sdl_window, nullptr, &s.cursor,
#if defined(_WIN32)
                       true
#else
                       false
#endif
        );
        if (host->video_apply) {
            s.window_mgr.ops.host_set_fullscreen_mode = host_bridge_set_fullscreen;
            s.window_mgr.ops.host_get_fullscreen_mode = host_bridge_get_fullscreen;
        }
    }

    s.window_mgr.has_focus = initial_focus;
    s.host_fullscreen_pending = false;
    if (have_file || safe_start_env) place_window_locked(s);
    refresh_audio_devices_locked(s);
    refresh_builtin_pads_locked(s);
    /* Authoritative TkSettings wins over host startup defaults: push effective
     * graphics session (scale, AA, zero-dither in Remaster) BEFORE syncing host
     * video/volume state, then notify runtime hooks so tk_nextgen_gfx_apply_settings
     * syncs immediately once the GL context attaches. */
    push_effective_graphics_session_locked(s);
    sync_from_host_locked(s, true);
    if (s.has_host_video &&
        ((s.host_video.fullscreen != 0) != (s.settings.display.window_mode == TK_WINDOW_BORDERLESS) ||
         (s.host_video.vsync != 0) != tk_settings_effective_vsync(&s.settings)))
        tell_video_locked(s);
    notify_settings_applied_locked(s);
    s.has_last_tick_tp = false;
    publish_view_locked(s);
    return 1;
}

std::atomic<const TkMenuBelow *> g_below{ nullptr };

/* A key of the letters, digits, arrows or the number pad, pressed outside this menu, also one that means nothing
 * there: whoever reaches for the keyboard wants to read keys on the page. Without the lock: the hook draws them. */
void tell_key_used(ProviderState &s, const void *sdl_event) {
#if defined(TK_MP_HAS_SDL3)
    const SDL_Event &ev = *static_cast<const SDL_Event *>(sdl_event);
    if (ev.type != SDL_EVENT_KEY_DOWN || ev.key.repeat || (ev.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI))) return;
    const int code = static_cast<int>(ev.key.scancode);
    if (!(code >= SDL_SCANCODE_A && code <= SDL_SCANCODE_SLASH) && !(code >= SDL_SCANCODE_INSERT && code <= SDL_SCANCODE_KP_PERIOD)) return;
    void (*used)(void *, int32_t) = nullptr;
    void *user = nullptr;
    {
        std::lock_guard<std::recursive_mutex> lk(s.mu);
        if (s.attached && !s.open && s.has_hooks) { used = s.hooks.on_key_used; user = s.hooks.user_data; }
    }
    if (used) used(user, code);
#else
    (void)s; (void)sdl_event;
#endif
}

int p_event(void *, const void *sdl_event) {
    ProviderState &s = state();
    if (sdl_event) tell_key_used(s, sdl_event);
    const TkMenuBelow *below = g_below.load();
    if (below && below->event(sdl_event)) return 1;      /* without the lock: it asks this menu itself */
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    if (!s.attached) return 0;
    return handle_sdl_event_locked(s, sdl_event);
}

int p_is_open(void *) {
    ProviderState &s = state();
    if (const TkMenuBelow *below = g_below.load()) below->tick();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    if (!s.attached) return 0;

    const auto now = std::chrono::steady_clock::now();
    double dt = 0.0;
    if (s.has_last_tick_tp) {
        dt = std::chrono::duration<double>(now - s.last_tick_tp).count();
    }
    s.last_tick_tp = now;
    s.has_last_tick_tp = true;
    tick_main_thread_locked(s, dt);
    return s.open ? 1 : 0;
}

void p_set_open(void *, int open) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    if (!s.attached) return;
    if (open) {
        if (!s.open) {
            if (current_context_locked(s) == TK_CONTEXT_RUNTIME_GAME && !is_safe_to_pause_locked(s)) {
                s.open_queued = true;
                s.queued_initiator = TK_DEVICE_ID_NONE;
            } else {
                open_menu_now_locked(s, TK_DEVICE_ID_NONE);
            }
        }
    } else {
        close_menu_now_locked(s, TK_MENU_CLOSE_EXTERNAL, TK_DEVICE_ID_NONE);
    }
}

/* Writes the back buffer as a BMP: the settings menu is drawn after the runtime's own
 * capture, so its pictures are taken here (debug server only, tk_settings_menu). */
void take_shot(Picture &p, int w, int h) {
#if defined(TK_MP_HAS_SDL3)
    std::string path;
    {
        std::lock_guard<std::mutex> lk(p.shot_mu);
        path.swap(p.shot_path);
    }
    if (path.empty()) return;
#if defined(_WIN32)
    using ReadPixels = void(__stdcall *)(int, int, int, int, unsigned, unsigned, void *);
#else
    using ReadPixels = void (*)(int, int, int, int, unsigned, unsigned, void *);
#endif
    const auto read = reinterpret_cast<ReadPixels>(SDL_GL_GetProcAddress("glReadPixels"));
    if (!read) return;
    std::vector<uint8_t> px(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    read(0, 0, w, h, 0x80E1u /* BGRA */, 0x1401u, px.data());
    uint8_t head[54] = {'B', 'M'};
    const auto le32 = [&](int at, uint32_t v) { for (int i = 0; i < 4; ++i) head[at + i] = static_cast<uint8_t>(v >> (8 * i)); };
    le32(2, static_cast<uint32_t>(54u + px.size())); le32(10, 54u); le32(14, 40u);
    le32(18, static_cast<uint32_t>(w)); le32(22, static_cast<uint32_t>(h)); le32(26, 1u | 32u << 16);
    if (FILE *f = std::fopen(path.c_str(), "wb")) {
        std::fwrite(head, 1, sizeof(head), f);
        std::fwrite(px.data(), 1, px.size(), f);
        std::fclose(f);
    }
#else
    (void)p; (void)w; (void)h;
#endif
}

/* How long the pictures take. Returns the seconds since the last one. */
double clock_picture(Picture &p) {
    const auto now = std::chrono::steady_clock::now();
    const double gone = p.has_last ? std::chrono::duration<double>(now - p.last).count() : 0.0;
    p.last = now;
    p.has_last = true;
    if (gone <= 0.0001 || gone >= 2.0) return 1.0 / 60.0;
    p.ring_ms[p.ring_at] = gone * 1000.0;
    p.ring_at = (p.ring_at + 1u) % 120u;
    p.ring_n = std::min<size_t>(p.ring_n + 1u, 120u);
    p.smooth_ms = p.smooth_ms * 0.90 + gone * 100.0;
    double sorted[120];
    std::copy(p.ring_ms, p.ring_ms + p.ring_n, sorted);
    const size_t at = (p.ring_n - 1u) * 95u / 100u;
    std::nth_element(sorted, sorted + at, sorted + p.ring_n);
    PictureClock &c = picture_clock();
    c.fps = static_cast<float>(p.smooth_ms > 0.01 ? 1000.0 / p.smooth_ms : 0.0);
    c.ms = static_cast<float>(p.smooth_ms);
    c.worst_ms = static_cast<float>(sorted[at]);
    return gone;
}

/* On the thread that owns the GL context, for every picture of the game. */
void p_draw(void *, int fb_w, int fb_h) {
    Picture &p = picture();
    if (!p.attached || fb_w <= 0 || fb_h <= 0) return;
    struct Shot {
        Picture &p; int w, h;
        ~Shot() { take_shot(p, w, h); }
    } shot{ p, fb_w, fb_h };
    const double dt = clock_picture(p);
    picture_clock().w = fb_w;
    picture_clock().h = fb_h;

    /* A renderer is opened with the first picture, so that the menu never has to wait for it. */
    const Renderer *want = g_renderer.load();
    if (want != p.renderer && !(want && want == p.refused)) {
        if (p.renderer && p.renderer->close) p.renderer->close();
        p.renderer = p.refused = nullptr;
        if (want && want->draw && (!want->open || want->open(p.window, p.context))) p.renderer = want;
        else p.refused = want;
    }

    std::shared_ptr<const Model> m;
    TkResolvedViewport vp{};
    {
        ViewStore &v = view_store();
        std::lock_guard<std::mutex> lk(v.mu);
        m = v.model;
        v.drawn_serial = v.pointer_serial;
        vp = v.viewport;
    }
    const TkMenuBelow *below = g_below.load();
    const bool covers = m->phase != Phase::Closed || !m->toast.text.empty() || (below && below->shows());
    p.covered = covers;
    ++p.drawn;
    if (!covers && !m->rate.on) return;
    if (p.renderer) {
        p.renderer->draw(*m, fb_w, fb_h);
        return;
    }
#if defined(TK_MP_HAS_IMGUI) && defined(TK_MP_HAS_IMGUI_GL3)
    if (!p.context) return;
    if (vp.fb_w != fb_w || vp.fb_h != fb_h || vp.ui_w <= 0 || vp.ui_h <= 0) {       /* the window has changed since the tick */
        vp.fb_w = vp.ui_w = fb_w;
        vp.fb_h = vp.ui_h = fb_h;
        vp.ui_x = vp.ui_y = 0;
    }
    draw_builtin(p, *m, vp, fb_w, fb_h, dt);
#else
    (void)dt; (void)vp;
#endif
}

void p_detach(void *) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);

#if defined(PSX_HAS_GAME_DISPATCH)
    host_osd_set_taker(nullptr);
#endif
    tk_pc_save_on_clean_shutdown();
    tk_pc_save_set_ui_callbacks(nullptr);

    /* The last picture is drawn, and the GL context is ours. */
    Picture &p = picture();
    if (p.renderer && p.renderer->close) p.renderer->close();
    p.renderer = p.refused = nullptr;
    p.attached = false;
#if defined(TK_MP_HAS_IMGUI)
    release_imgui(p);
#endif
    if (trying(s) && tk_settings_revert_preview(&s.preview, &s.settings)) apply_display_live_locked(s);
    if (s.open) {
        close_menu_now_locked(s, TK_MENU_CLOSE_EXTERNAL, TK_DEVICE_ID_NONE);
    } else {
        zero_all_rumble_locked(s);
    }
    flush_save_locked(s, true);
    tk_menu_sound_shutdown();
    if (s.focus_paused && s.host && s.host->set_paused) {
        (void)s.host->set_paused(0);
        s.focus_paused = false;
    }

    tk_cursor_shutdown(&s.cursor);

    s.open_queued = false;
    s.host_fullscreen_pending = false;
    s.queued_initiator = TK_DEVICE_ID_NONE;
    s.phase = Phase::Closed;
    s.toast_text.clear();
    s.toast_remaining_sec = 0.0;
    s.attached = false;
    publish_view_locked(s);
    s.host = nullptr;
    s.sdl_window = nullptr;
    s.gl_context = nullptr;
    p.window = p.context = nullptr;
}

const PsxMenuProvider kThrillKillMenuProvider = {
    PSX_MENU_ABI_VERSION,
    TK_MENU_PROVIDER_NAME,
    nullptr,
    p_attach,
    p_event,
    p_is_open,
    p_set_open,
    p_draw,
    p_detach,
};

}  // namespace

/* ============================================================================
 * The view model (tk_menu_view.h)
 * ============================================================================ */

std::shared_ptr<const tkmenu::Model> tk_menu_view_model() {
    ViewStore &v = view_store();
    std::lock_guard<std::mutex> lk(v.mu);
    return v.model;
}

void tk_menu_view_hit(tkmenu::Hit kind, int row, int option, float fraction) {
    ViewStore &v = view_store();
    std::lock_guard<std::mutex> lk(v.mu);
    v.hit.kind = kind;
    v.hit.row = row;
    v.hit.option = option;
    v.hit.fraction = fraction;
    v.hit.serial = v.drawn_serial;
}

double tk_menu_view_now() { return tk_now_sec(); }

void tk_menu_view_set_renderer(const tkmenu::Renderer *r) { g_renderer = r; }

/* ============================================================================
 * Public C API & Early Static Registration
 * ============================================================================ */

extern "C" const PsxMenuProvider *tk_menu_provider_get(void) {
    return &kThrillKillMenuProvider;
}

extern "C" int tk_menu_provider_register(void) {
    return psx_menu_set_provider(&kThrillKillMenuProvider);
}

#if !defined(THRILL_KILL_TESTING) && defined(TK_MP_HAS_MOD_PLUGINS)
static int tk_cmd_save_status_cb(const char *args, char *reply, int cap) {
    (void)args;
    if (!reply || cap <= 0) {
        return -1;
    }
    (void)tk_pc_save_format_status_json(reply, static_cast<size_t>(cap), nullptr);
    reply[cap - 1] = '\0';
    return 0;
}

/* The model as JSON, for a picture that is worked on without the game. */
static std::string tk_view_json(const Model &m, bool whole) {
    std::string o;
    const auto text = [&o](const std::string &s) {
        o += '"';
        for (const char c : s) {
            if (c == '"' || c == '\\') { o += '\\'; o += c; }
            else if (static_cast<unsigned char>(c) < 0x20) o += ' ';
            else o += c;
        }
        o += '"';
    };
    const auto key = [&](const char *k) { if (o.back() != '{') o += ','; text(k); o += ':'; };
    const auto word = [&](const char *k, const std::string &v) { key(k); text(v); };
    const auto num = [&](const char *k, double v) { key(k); char b[40]; std::snprintf(b, sizeof(b), "%.10g", v); o += b; };
    const auto prompt = [&](const char *k, const Prompt &p) { key(k); o += '{'; num("cell", p.cell); word("label", p.label); o += '}'; };
    const auto list = [&](const char *k, size_t n, const std::function<void(size_t)> &each) {
        key(k); o += '[';
        for (size_t i = 0; i < n; ++i) { if (i) o += ','; each(i); }
        o += ']';
    };
    const double now = tk_now_sec();
    o = "{";
    num("phase", static_cast<int>(m.phase)); word("title", m.title); word("state", m.state); num("page", m.page); num("selected", m.selected);
    num("remaster", m.remaster); num("saves", m.saves); word("status", m.status.text); word("toast", m.toast.text); word("pending", m.pending);
    if (whole) list("pages", m.pages.size(), [&](size_t i) { text(m.pages[i]); });
    list("groups", m.groups.size(), [&](size_t i) { const Group &g = m.groups[i]; o += '{'; word("title", g.title); if (whole) word("note", g.note); num("first", g.first); num("count", g.count); o += '}'; });
    list("rows", m.rows.size(), [&](size_t i) {
        const Row &r = m.rows[i];
        o += '{';
        num("id", r.id); word("label", r.label); word("value", r.value); num("enabled", r.enabled);
        if (whole) {
            num("widget", static_cast<int>(r.widget)); num("group", r.group); num("on", r.on); word("why", r.why); word("about", r.about); word("effect", r.effect);
            num("cost", static_cast<int>(r.cost)); num("flags", r.flags); num("option", r.option); num("standard", r.standard); word("standard_text", r.standard_text);
            list("options", r.options.size(), [&](size_t k) { const Option &x = r.options[k]; o += '{'; word("text", x.text); num("current", x.current); num("standard", x.standard); num("enabled", x.enabled); o += '}'; });
            if (r.widget == Widget::Slider) {
                num("number", r.number); num("lo", r.lo); num("hi", r.hi); num("step", r.step); num("fraction", static_cast<double>(r.fraction)); num("standard_fraction", static_cast<double>(r.standard_fraction));
                word("lo_text", r.lo_text); word("hi_text", r.hi_text); word("unit", r.unit);
            }
        }
        o += '}';
    });
    if (m.ask.on || whole) { key("ask"); o += '{'; num("on", m.ask.on); num("row", m.ask.row); word("title", m.ask.title); list("lines", m.ask.lines.size(), [&](size_t i) { text(m.ask.lines[i]); }); word("yes", m.ask.yes); word("no", m.ask.no); o += '}'; }
    if (m.trial.on || whole) { key("trial"); o += '{'; num("on", m.trial.on); word("what", m.trial.what); num("left", m.trial.on ? m.trial.until - now : 0.0); o += '}'; }
    if (m.capture.on || whole) { key("capture"); o += '{'; num("on", m.capture.on); num("pad", m.capture.pad); num("key", m.capture.key); word("what", m.capture.what); num("left", m.capture.on ? m.capture.until - now : 0.0); o += '}'; }
    if (whole) {
        word("lighting", m.lighting);
        list("seats", m.seats.size(), [&](size_t i) { const Seat &x = m.seats[i]; o += '{'; word("name", x.name); word("device", x.device); num("shown", x.shown); num("connected", x.connected); num("keyboard", x.keyboard); num("lost", x.lost); o += '}'; });
        list("bindings", m.bindings.size(), [&](size_t i) {
            const Binding &x = m.bindings[i];
            o += '{'; num("button", x.button); word("name", x.name); word("action", x.action); prompt("game", x.game); prompt("pad", x.pad); prompt("key", x.key); word("pad_name", x.pad_name); word("key_name", x.key_name);
            num("pad_changed", x.pad_changed); num("key_changed", x.key_changed); num("pad_twice", x.pad_twice); num("key_twice", x.key_twice); num("held", x.held); o += '}';
        });
        list("slots", m.slots.size(), [&](size_t i) {
            const Slot &x = m.slots[i];
            o += '{'; num("number", x.number); num("active", x.active); num("used", x.used); num("damaged", x.damaged); num("autosaved", x.autosaved); num("recovered", x.recovered);
            word("title", x.title); word("detail", x.detail); word("when", x.when); num("unlocked", x.unlocked); num("records", x.records); o += '}';
        });
        list("hints", m.hints.size(), [&](size_t i) { const Hint &x = m.hints[i]; o += '{'; num("act", static_cast<int>(x.act)); word("text", x.text); prompt("prompt", x.prompt); prompt("prompt2", x.prompt2); o += '}'; });
        num("size", static_cast<double>(m.size)); num("text_size", static_cast<double>(m.text_size)); num("safe_area", static_cast<double>(m.safe_area)); num("contrast", m.contrast); num("calm", m.calm);
    }
    o += '}';
    return o;
}

/* tk_settings_menu open|saves|close|up|down|left|right|accept|back|next|prev|page N|toast TEXT|shot FILE.bmp
 *                  reset|test|seat N|slot N|row ID|option N|value X|mouse X Y|press|release|wheel N|rows|model FILE.json
 *                  builtin 0|1|2:
 * drives the menu in a test run without a keyboard (debug server only). builtin 1 shows the plain drawing of this
 * file, which is there for when the renderer of tk_menu_view.h cannot start; 2 shows no menu at all, only the
 * game's picture behind it. */
static int tk_cmd_settings_menu_cb(const char *args, char *reply, int cap) {
    if (!reply || cap <= 0) return -1;
    const std::string a = args ? args : "";
    const size_t sp = a.find(' ');
    const std::string verb = a.substr(0, sp), rest = sp == std::string::npos ? "" : a.substr(sp + 1);
    if (verb == "saves") tk_menu_provider_open_save_load_panel();
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    if (!s.attached) return -1;
    bool shot = false;
    if (verb == "open") { if (!s.open) request_toggle_locked(s, TK_DEVICE_ID_NONE); }
    else if (verb == "close") { if (s.open) close_menu_now_locked(s, TK_MENU_CLOSE_BACK_BUTTON, TK_DEVICE_ID_NONE); }
    else if (verb == "shot") {
        { std::lock_guard<std::mutex> pic(picture().shot_mu); picture().shot_path = rest; }        /* let go first: the drawing thread takes it, and the next line waits for that thread */
        shot = true;
        if (!s.open && s.has_hooks && s.hooks.request_present) s.hooks.request_present(s.hooks.user_data);
    }
    else if (verb == "toast") set_toast_locked(s, rest.c_str(), 6.0);
    else if (verb == "builtin") {
        static const Renderer *kept = nullptr;
        static const Renderer nothing{ nullptr, [](const Model &, int, int) {}, nullptr };
        const Renderer *now = g_renderer.load();
        if (now && now != &nothing) kept = now;
        const int which = std::atoi(rest.c_str());
        g_renderer = which == 2 ? &nothing : which == 1 ? nullptr : kept;
    }
    else if (verb == "rows" || verb == "model") {
        publish_view_locked(s);
        const std::string json = tk_view_json(*tk_menu_view_model(), verb == "model");
        if (verb == "rows") { std::snprintf(reply, static_cast<size_t>(cap), "%s", json.c_str()); return 0; }
        if (FILE *f = std::fopen(rest.c_str(), "wb")) { std::fwrite(json.data(), 1, json.size(), f); std::fclose(f); }
    }
    else if (s.open) {
        s.view_stale = true;
        const int n = std::atoi(rest.c_str());
        if (verb == "up" || verb == "down") navigate_row_locked(s, verb == "up" ? -1 : 1);
        else if (verb == "left" || verb == "right") handle_adjust_locked(s, verb == "left" ? -1 : 1);
        else if (verb == "next" || verb == "prev") navigate_page_locked(s, verb == "prev" ? -1 : 1);
        else if (verb == "page") go_to_page_locked(s, std::max(0, std::min(static_cast<int>(kNumPages) - 1, n)), 1);
        else if (verb == "accept") handle_accept_locked(s, TK_DEVICE_ID_NONE);
        else if (verb == "back") handle_back_locked(s, TK_DEVICE_ID_NONE);
        else if (verb == "reset") reset_or_undo_locked(s);
        else if (verb == "test") toggle_pad_test_locked(s);
        else if (verb == "seat") select_seat_locked(s, n);
        else if (verb == "slot") select_save_slot_locked(s, std::max(1, std::min(static_cast<int>(TK_PC_SAVE_SLOT_COUNT), n)));
        else if (verb == "row") choose_locked(s, row_at_locked(s, n), true);
        else if (verb == "option" || verb == "value") {
            const int at = chosen_locked(s);
            if (at >= 0) {
                const Item item = s.rows.item[static_cast<size_t>(at)];
                if (verb == "option") pick_locked(s, item, n, 1); else slide_locked(s, item, std::atof(rest.c_str()));
            }
        }
#if defined(TK_MP_HAS_SDL3)
        else if (verb == "mouse" || verb == "press" || verb == "release" || verb == "wheel") {
            /* A hidden window has no focus: the pointer is allowed out for as long as somebody asks for it. */
            SDL_Event e{};
            float x = 0.0f, y = 0.0f;
            tk_cursor_on_focus(&s.cursor, true);
            tk_cursor_on_enter(&s.cursor);
            (void)tk_cursor_get_software_pointer(&s.cursor, &x, &y);
            if (verb == "mouse") {
                (void)std::sscanf(rest.c_str(), "%f %f", &x, &y);
                e.type = SDL_EVENT_MOUSE_MOTION; e.motion.x = x; e.motion.y = y; e.motion.xrel = 1.0f;
                tk_cursor_on_mouse_motion(&s.cursor, x, y, 1.0f, 1.0f);
            } else if (verb == "wheel") {
                e.type = SDL_EVENT_MOUSE_WHEEL; e.wheel.y = static_cast<float>(n); e.wheel.mouse_x = x; e.wheel.mouse_y = y;
            } else {
                e.type = verb == "press" ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
                e.button.button = SDL_BUTTON_LEFT; e.button.x = x; e.button.y = y;
            }
            menu_mouse_locked(s, e);
        }
#endif
    }
    std::snprintf(reply, static_cast<size_t>(cap), "{\"open\":%d,\"queued\":%d,\"page\":%d,\"shot\":%d,\"drawn\":%u,\"covered\":%d,\"renderer\":%d}", s.open ? 1 : 0,
                  s.open_queued ? 1 : 0, static_cast<int>(s.page), shot ? 1 : 0, static_cast<unsigned>(picture().drawn.load()), picture().covered.load() ? 1 : 0,
                  picture().renderer ? 1 : picture().refused ? -1 : 0);
    return 0;
}
#endif

#if !defined(TK_MENU_PROVIDER_NO_AUTOREGISTER)
#if defined(TK_MP_HAS_MOD_PLUGINS)
PSX_MOD_CONSTRUCTOR(tk_menu_provider_autoregister) {
    (void)tk_menu_provider_register();
#if !defined(THRILL_KILL_TESTING)
    (void)psx_mod_register_command(TK_CMD_SAVE_STATUS, tk_cmd_save_status_cb);
    (void)psx_mod_register_command("tk_settings_menu", tk_cmd_settings_menu_cb);
#endif
}
#else
namespace {
struct TkMenuProviderAutoRegistrar {
    TkMenuProviderAutoRegistrar() { (void)tk_menu_provider_register(); }
};
static TkMenuProviderAutoRegistrar g_tk_menu_provider_autoregistrar;
}  // namespace
#endif
#endif

extern "C" void tk_menu_provider_set_hooks(const TkMenuRuntimeHooks *hooks) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    if (hooks) {
        s.hooks = *hooks;
        s.has_hooks = true;
        if (hooks->settings_file_path && hooks->settings_file_path[0]) {
            s.settings_path = hooks->settings_file_path;
        }
    } else {
        std::memset(&s.hooks, 0, sizeof(s.hooks));
        s.has_hooks = false;
        s.settings_path.clear();
    }
}

extern "C" void tk_menu_provider_tick(double dt_sec) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    if (!s.attached) return;
    tick_main_thread_locked(s, dt_sec);
}

extern "C" void tk_menu_provider_set_below(const TkMenuBelow *below) { g_below.store(below); }
extern "C" const TkMenuBelow *tk_menu_provider_below(void) { return g_below.load(); }
void tk_menu_view_below(void *kit, double now) { if (const TkMenuBelow *b = g_below.load(); b && b->shows()) b->draw(kit, now); }

extern "C" bool tk_menu_provider_is_open(void) {
    return state().open.load();
}

extern "C" bool tk_menu_provider_is_open_queued(void) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    return s.open_queued;
}

extern "C" bool tk_menu_provider_is_preview_active(void) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    return s.preview.state == TK_PREVIEW_ACTIVE;
}

extern "C" double tk_menu_provider_preview_remaining_sec(void) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    return (s.preview.state == TK_PREVIEW_ACTIVE) ? s.preview.remaining_sec : 0.0;
}

extern "C" TkSettingPage tk_menu_provider_current_page(void) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    return s.page;
}

extern "C" const TkSettings *tk_menu_provider_settings(void) {
    ProviderState &s = state();
    return &s.settings;
}

extern "C" TkCursorController *tk_menu_provider_cursor(void) {
    ProviderState &s = state();
    return &s.cursor;
}

extern "C" TkWindowManager *tk_menu_provider_window_manager(void) {
    ProviderState &s = state();
    return &s.window_mgr;
}

extern "C" TkHotkeyContext *tk_menu_provider_hotkey(void) {
    ProviderState &s = state();
    return &s.hotkey;
}

extern "C" void tk_menu_provider_request_close(TkMenuCloseReason reason,
                                               uint32_t closing_device_id) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    if (!s.attached) return;
    close_menu_now_locked(s, reason, closing_device_id);
}

extern "C" bool tk_menu_provider_begin_display_preview(const TkDisplaySettings *candidate) {
    if (!candidate) return false;
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    if (!s.attached) return false;
    return begin_display_preview_locked(s, *candidate);
}

extern "C" TkPresentationChoice tk_menu_provider_quick_switch_presentation(void) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    return quick_switch_presentation_locked(s);
}

extern "C" size_t tk_menu_provider_get_page_rows(TkSettingPage page,
                                                 TkMenuRowInfo *out_rows,
                                                 size_t max_rows) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    const std::vector<Item> rows = page_rows_locked(s, s.settings, page, true).item;
    if (out_rows && max_rows > 0u) {
        const size_t n = std::min(rows.size(), max_rows);
        for (size_t i = 0; i < n; ++i) {
            const Row &r = rows[i].v;
            const std::string more = r.enabled ? r.effect : r.why;
            TkMenuRowInfo &o = out_rows[i];
            std::memset(&o, 0, sizeof(o));
            o.row_id = r.id;
            std::snprintf(o.label, sizeof(o.label), "%s", r.label.c_str());
            std::snprintf(o.value, sizeof(o.value), "%s", r.value.c_str());
            std::snprintf(o.description, sizeof(o.description), "%s%s%s", r.about.c_str(), more.empty() ? "" : " ", more.c_str());
            o.is_action = r.widget == Widget::Action || r.widget == Widget::Binding;
            o.enabled = r.enabled;
            o.read_only = false;
            o.requires_restart = (r.flags & kRestart) != 0u;
            o.requires_preview = (r.flags & kPreview) != 0u;
        }
    }
    return rows.size();
}

extern "C" bool tk_menu_provider_get_lighting_status(char *out_buf,
                                                     size_t out_cap,
                                                     TkMenuLightingPath *out_path) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    const std::string txt = format_lighting_status_locked(s, out_path);
    if (out_buf && out_cap > 0u) {
        std::snprintf(out_buf, out_cap, "%s", txt.c_str());
    }
    return true;
}

extern "C" void tk_menu_provider_open_save_load_panel(void) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    if (!s.attached) return;
    s.focus_id[TK_PAGE_COUNT] = 0;
    s.focus_at[TK_PAGE_COUNT] = 0;
    if (!s.open) {
        open_menu_now_locked(s, TK_DEVICE_ID_NONE, true);
    } else {
        tk_pc_save_refresh_all_slots();
        s.save_load_panel_mode = true;
        enter_page_locked(s);
    }
}

extern "C" void tk_menu_provider_quit_game(void) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    if (!s.attached) return;
    const bool unsaved = tk_pc_save_is_enabled() && !s.settings.system.auto_save;
    const TkPcSaveResult saved = unsaved ? TK_PC_SAVE_OK : tk_pc_save_on_clean_shutdown();
    if (!unsaved && saved == TK_PC_SAVE_OK) {
        flush_save_locked(s, true);
        quit_game_locked(s, TK_DEVICE_ID_NONE, true, saved);
        return;
    }
    if (!s.open) open_menu_now_locked(s, TK_DEVICE_ID_NONE);
    go_to_page_locked(s, TK_PAGE_SYSTEM, 1);
    const int at = row_at_locked(s, ROW_SYS_QUIT);
    if (at < 0) return;
    choose_locked(s, at, true);
    if (unsaved) ask_locked(s, s.rows.item[static_cast<size_t>(at)]);
    else quit_game_locked(s, TK_DEVICE_ID_NONE, true, saved);  /* asks, and says why the save failed */
}

extern "C" bool tk_menu_provider_is_save_load_panel_open(void) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    return s.open && s.save_load_panel_mode;
}

extern "C" void tk_menu_provider_show_toast(const char *message, double duration_sec) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    set_toast_locked(s, message, duration_sec);
}

extern "C" bool tk_menu_provider_get_active_toast(char *out_buf,
                                                  size_t out_cap,
                                                  double *out_remaining_sec) {
    ProviderState &s = state();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    if (s.toast_remaining_sec <= 0.0 || s.toast_text.empty()) {
        if (out_buf && out_cap > 0u) out_buf[0] = '\0';
        if (out_remaining_sec) *out_remaining_sec = 0.0;
        return false;
    }
    if (out_buf && out_cap > 0u) {
        std::snprintf(out_buf, out_cap, "%s", s.toast_text.c_str());
    }
    if (out_remaining_sec) {
        *out_remaining_sec = s.toast_remaining_sec;
    }
    return true;
}
