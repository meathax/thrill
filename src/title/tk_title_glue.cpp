/*
 * tk_title_glue.cpp — Thrill Kill (1998-10-13 USA Full Uncensored /
 *                     tk-us-19981013-uncensored) Unified Runtime Glue
 *
 * Connects tk_settings, tk_menu_provider, tk_audio_plugin, tk_widescreen_plugin,
 * tk_presentation_provider, tk_prompt_vram_plugin, tk_input_router,
 * tk_memcard_safe, tk_runtime_hooks, tk_mod_registry, and tk_window_cursor
 * through one authoritative PSX_MOD_CONSTRUCTOR hub.
 */

#include "tk_title_glue.h"
#include "tk_match_profile.h"
#include "tk_cheats.h"
#include "tk_pad_layout.h"

#include "../audio/tk_audio_plugin.h"
#include "../input/tk_hotkey_chord.h"
#include "../input/tk_input_router.h"
#include "../input/tk_prompt_glyphs.h"
#include "../input/tk_prompt_layer.h"
#include "../input/tk_prompt_vram_plugin.h"
#include "../render/tk_motion_interp.h"
#include "../render/tk_presentation_provider.h"
#include "../render/tk_scene_id.h"
#include "../render/tk_widescreen_plugin.h"
#include "../render/tk_ws_layout.h"
#include "../title/tk_fast_load.h"
#include "../title/tk_image_registry.h"
#include "../title/tk_memcard_safe.h"
#include "../title/tk_mod_registry.h"
#include "../title/tk_runtime_hooks.h"
#include "../ui/tk_menu_provider.h"
#include "../ui/tk_settings.h"
#include "../ui/tk_theme.h"
#include "../ui/tk_window_cursor.h"
#include "../remaster/tk_gore_live.h"
#include "../remaster/tk_front_live.h"
#include "../remaster/tk_hud_live.h"
#include "../remaster/tk_menu_live.h"
#include "../remaster/tk_movie_hd.h"
#include "../remaster/tk_words_live.h"
#include "../remaster/tk_frame_tag.h"
#include "../remaster/tk_light_render.h"
#include "../remaster/tk_light_upscale.h"
#include "psx_title_lighting.h"
#include "../remaster/tk_nextgen_gfx.h"

/* tk_remaster_plugin.h pulls in tk_presentation_mode.h and tk_reflex_pacing.h
 * whose C enum constants (TK_PRESENTATION_ORIGINAL/REMASTER, TK_REFLEX_*)
 * share identical names and integer values with tk_settings.h. Wrapping the
 * include in a C++ namespace preserves exact extern "C" ABI symbol linkage
 * while avoiding enum redefinition collisions in this translation unit. */
namespace tk_remaster_c {
#include "../remaster/tk_remaster_plugin.h"
} /* namespace tk_remaster_c */

static_assert(static_cast<int>(TK_PRESENTATION_ORIGINAL) ==
                  static_cast<int>(tk_remaster_c::TK_PRESENTATION_ORIGINAL) &&
              static_cast<int>(TK_PRESENTATION_REMASTER) ==
                  static_cast<int>(tk_remaster_c::TK_PRESENTATION_REMASTER),
              "TkPresentationChoice must match TkPresentationMode ABI");
static_assert(static_cast<int>(TK_REFLEX_OFF) ==
                  static_cast<int>(tk_remaster_c::TK_REFLEX_OFF) &&
              static_cast<int>(TK_REFLEX_ON) ==
                  static_cast<int>(tk_remaster_c::TK_REFLEX_ON) &&
              static_cast<int>(TK_REFLEX_ON_BOOST) ==
                  static_cast<int>(tk_remaster_c::TK_REFLEX_ON_BOOST),
              "TkReflexMode enum values must match tk_reflex_pacing.h ABI");

#include "cdrom.h"
#include "gpu.h"
#include "gpu_gl_renderer.h"
#include "gpu_hd_textures.h"
#include "memcard.h"
#include "mod_plugins.h"
#include "psx_menu_host.h"
#include "psx_title_local_input.h"
#include "psx_sdl_audio.h"

extern "C" uint64_t s_frame_count;      /* main.cpp: pictures since the session began */

#if defined(__has_include)
#if defined(PSX_SDL3) && __has_include("window_fullscreen.h")
#include "window_fullscreen.h"
#define TK_GLUE_HAS_SDL3 1
#define TK_GLUE_HAS_WINDOW_FULLSCREEN 1
#elif __has_include(<SDL3/SDL.h>)
#include <SDL3/SDL.h>
#define TK_GLUE_HAS_SDL3 1
#endif
#endif

#if defined(TK_REVISION_US_19981013_UNCENSORED)
#define TK_GLUE_ACTIVE_REVISION_KEY TK_REVISION_US_19981013_UNCENSORED
#elif defined(TK_REVISION_US_19981013)
#define TK_GLUE_ACTIVE_REVISION_KEY TK_REVISION_US_19981013
#else
#define TK_GLUE_ACTIVE_REVISION_KEY TK_TITLE_GLUE_REVISION_KEY
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace {

struct GlueState {
    std::mutex mu;
    bool initialized = false;
    bool safe_start = false;
    bool faithful_mode = false;
    bool gamepad_db_loaded = false;
    int32_t gamepad_db_added = 0;
    std::string gamepad_db_path;
    std::string settings_path;
    std::string profile_name = "default";
    std::string data_dir;
    bool settings_loaded_from_disk = false;
    bool memcards_bound = false;
    uint64_t settings_apply_count = 0u;
    uint64_t vblank_sync_count = 0u;
    int pack_seen = -1;                     /* whether the texture pack was in use at the last vblank */
    uint64_t last_seen_audio_vblank = 0u;
    uint64_t last_seen_runtime_vblank = 0u;
    TkSceneId last_vblank_scene = TK_SCENE_UNKNOWN;
    uint64_t remaster_frame_serial = 0u;
    uint64_t remaster_scene_epoch = 1u;
    uint32_t remaster_match_epoch = 1u;
    uint32_t last_round_serial = 0u;
    uint64_t last_remaster_overlay_gen = 0u;
    uint64_t last_pres_dropped_samples = 0u;
    uint64_t last_light_sample = 0;
    bool remaster_hw_probed = false;
    int32_t last_stage_id = -1;
    /* The game stands behind the open menu on a picture of this internal resolution. Another one waits
     * (push_graphics_locked), and so does light that was off in the meantime: its scene is gone. If the
     * picture had it before, the engine shows the last one with light again, and that follows nothing. */
    bool standing = false, scale_waits = false, light_gone = false, light_before = false;
    int32_t standing_scale = 1;
    bool verify_reimport_requested = false;
    bool rebuild_cache_requested = false;

    TkSettings settings{};
    TkInputRouter router{};
    uint8_t local_ports[TK_MAX_USER_SEATS] = {0, 1, 2, 3};
    int prompt_port = 0;            /* the player of the game whom seat 0 plays: another one only in a match */
    TkMenuRuntimeHooks menu_hooks{};
    bool menu_hooks_installed = false;
};

GlueState &glue() {
    static GlueState s;
    return s;
}

/* ---- Small portable string/path/env utilities ---- */

void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0u) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    const size_t n = std::strlen(src);
    const size_t k = (n < cap - 1u) ? n : (cap - 1u);
    if (k > 0u) std::memcpy(dst, src, k);
    dst[k] = '\0';
}

bool iequals_ascii(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        const unsigned char ca = static_cast<unsigned char>(*a++);
        const unsigned char cb = static_cast<unsigned char>(*b++);
        if (std::tolower(ca) != std::tolower(cb)) return false;
    }
    return *a == '\0' && *b == '\0';
}

bool contains_ci(const char *haystack, const char *needle) {
    if (!haystack || !needle || !needle[0]) return false;
    const size_t nlen = std::strlen(needle);
    for (const char *p = haystack; *p; ++p) {
        size_t i = 0u;
        while (i < nlen && p[i] != '\0') {
            if (std::tolower(static_cast<unsigned char>(p[i])) !=
                std::tolower(static_cast<unsigned char>(needle[i]))) {
                break;
            }
            ++i;
        }
        if (i == nlen) return true;
    }
    return false;
}

std::string get_env_str(const char *name) {
    if (!name || !name[0]) return {};
    const char *v = std::getenv(name);
    return (v && v[0]) ? std::string(v) : std::string();
}

bool env_is_truthy(const char *name) {
    const std::string v = get_env_str(name);
    if (v.empty()) return false;
    return v == "1" || iequals_ascii(v.c_str(), "true") ||
           iequals_ascii(v.c_str(), "yes") || iequals_ascii(v.c_str(), "on");
}

bool file_exists(const std::string &path) {
    if (path.empty()) return false;
#ifdef _WIN32
    int wlen = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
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

std::string join_path(const std::string &a, const std::string &b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    const char last = a.back();
    if (last == '/' || last == '\\') return a + b;
    return a + "/" + b;
}

std::string executable_dir() {
#ifdef _WIN32
    wchar_t wbuf[1024];
    DWORD len = GetModuleFileNameW(nullptr, wbuf, 1024);
    if (len > 0 && len < 1024) {
        std::wstring ws(wbuf, len);
        size_t pos = ws.find_last_of(L"\\/");
        if (pos != std::wstring::npos) ws.resize(pos);
        int u8len = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (u8len > 1) {
            std::string out(static_cast<size_t>(u8len - 1), '\0');
            WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), -1, &out[0], u8len, nullptr, nullptr);
            return out;
        }
    }
#endif
    return {};
}

std::string parent_dir(const std::string &p) {
    if (p.empty()) return {};
    size_t pos = p.find_last_of("\\/");
    if (pos == std::string::npos || pos == 0u) return {};
    return p.substr(0u, pos);
}

bool write_marker_file(const std::string &path, const char *content) {
    if (path.empty()) return false;
    FILE *f = nullptr;
#ifdef _WIN32
    int wlen = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (wlen > 0) {
        std::wstring wp(static_cast<size_t>(wlen), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, &wp[0], wlen);
        if (!wp.empty() && wp.back() == L'\0') wp.pop_back();
        std::error_code ec;
        const std::filesystem::path parent = std::filesystem::path(wp).parent_path();
        if (!parent.empty()) std::filesystem::create_directories(parent, ec);
        f = _wfopen(wp.c_str(), L"wb");
    }
#else
    {
        std::error_code ec;
        const std::filesystem::path parent = std::filesystem::path(path).parent_path();
        if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    }
    f = std::fopen(path.c_str(), "wb");
#endif
    if (!f) return false;
    bool ok = true;
    if (content) {
        const size_t n = std::strlen(content);
        if (n > 0u && std::fwrite(content, 1u, n, f) != n) ok = false;
    }
    if (std::fclose(f) != 0) ok = false;
    return ok;
}

/* ---- Binding string <-> TkPhysicalInput / TkPromptSeatBindings ---- */

TkPhysicalInput parse_pad_binding_token(const char *tok) {
    if (!tok || !tok[0]) return tk_input_none();
    if (iequals_ascii(tok, "south") || iequals_ascii(tok, "a") || iequals_ascii(tok, "cross"))
        return tk_input_pad_button(TK_PAD_BTN_SOUTH);
    if (iequals_ascii(tok, "east") || iequals_ascii(tok, "b") || iequals_ascii(tok, "circle"))
        return tk_input_pad_button(TK_PAD_BTN_EAST);
    if (iequals_ascii(tok, "west") || iequals_ascii(tok, "x") || iequals_ascii(tok, "square"))
        return tk_input_pad_button(TK_PAD_BTN_WEST);
    if (iequals_ascii(tok, "north") || iequals_ascii(tok, "y") || iequals_ascii(tok, "triangle"))
        return tk_input_pad_button(TK_PAD_BTN_NORTH);
    if (iequals_ascii(tok, "back") || iequals_ascii(tok, "view") || iequals_ascii(tok, "select"))
        return tk_input_pad_button(TK_PAD_BTN_BACK);
    if (iequals_ascii(tok, "guide") || iequals_ascii(tok, "home"))
        return tk_input_pad_button(TK_PAD_BTN_GUIDE);
    if (iequals_ascii(tok, "start") || iequals_ascii(tok, "menu"))
        return tk_input_pad_button(TK_PAD_BTN_START);
    if (iequals_ascii(tok, "l3") || iequals_ascii(tok, "ls") || iequals_ascii(tok, "leftstick"))
        return tk_input_pad_button(TK_PAD_BTN_LEFT_STICK);
    if (iequals_ascii(tok, "r3") || iequals_ascii(tok, "rs") || iequals_ascii(tok, "rightstick"))
        return tk_input_pad_button(TK_PAD_BTN_RIGHT_STICK);
    if (iequals_ascii(tok, "lb") || iequals_ascii(tok, "l1") || iequals_ascii(tok, "leftshoulder"))
        return tk_input_pad_button(TK_PAD_BTN_LEFT_SHOULDER);
    if (iequals_ascii(tok, "rb") || iequals_ascii(tok, "r1") || iequals_ascii(tok, "rightshoulder"))
        return tk_input_pad_button(TK_PAD_BTN_RIGHT_SHOULDER);
    if (iequals_ascii(tok, "dpup") || iequals_ascii(tok, "dpad_up") || iequals_ascii(tok, "up"))
        return tk_input_pad_button(TK_PAD_BTN_DPAD_UP);
    if (iequals_ascii(tok, "dpdown") || iequals_ascii(tok, "dpad_down") || iequals_ascii(tok, "down"))
        return tk_input_pad_button(TK_PAD_BTN_DPAD_DOWN);
    if (iequals_ascii(tok, "dpleft") || iequals_ascii(tok, "dpad_left") || iequals_ascii(tok, "left"))
        return tk_input_pad_button(TK_PAD_BTN_DPAD_LEFT);
    if (iequals_ascii(tok, "dpright") || iequals_ascii(tok, "dpad_right") || iequals_ascii(tok, "right"))
        return tk_input_pad_button(TK_PAD_BTN_DPAD_RIGHT);
    if (iequals_ascii(tok, "lt") || iequals_ascii(tok, "l2") || iequals_ascii(tok, "lefttrigger"))
        return tk_input_pad_axis_pos(TK_PAD_AXIS_LEFT_TRIGGER);
    if (iequals_ascii(tok, "rt") || iequals_ascii(tok, "r2") || iequals_ascii(tok, "righttrigger"))
        return tk_input_pad_axis_pos(TK_PAD_AXIS_RIGHT_TRIGGER);
    if (iequals_ascii(tok, "misc1") || iequals_ascii(tok, "share"))
        return tk_input_pad_button(TK_PAD_BTN_MISC1);
    if (iequals_ascii(tok, "touchpad"))
        return tk_input_pad_button(TK_PAD_BTN_TOUCHPAD);
#if defined(TK_GLUE_HAS_SDL3)
    const auto button = SDL_GetGamepadButtonFromString(tok);
    if (button >= 0 && static_cast<int>(button) < TK_PAD_BTN_COUNT)
        return tk_input_pad_button(static_cast<TkPadButton>(button));
#endif
    return tk_input_none();
}

TkPhysicalInput parse_key_binding_token(const char *tok) {
    if (!tok || !tok[0]) return tk_input_none();
    if (tok[1] == '\0') {
        const unsigned char c = static_cast<unsigned char>(std::toupper(static_cast<unsigned char>(tok[0])));
        if (c >= 'A' && c <= 'Z') {
            return tk_input_key(static_cast<TkScancode>(TK_SCANCODE_A + (c - 'A')));
        }
        if (c >= '1' && c <= '9') {
            return tk_input_key(static_cast<TkScancode>(TK_SCANCODE_1 + (c - '1')));
        }
        if (c == '0') return tk_input_key(TK_SCANCODE_0);
    }
    if (iequals_ascii(tok, "Return") || iequals_ascii(tok, "Enter"))
        return tk_input_key(TK_SCANCODE_RETURN);
    if (iequals_ascii(tok, "Escape") || iequals_ascii(tok, "Esc"))
        return tk_input_key(TK_SCANCODE_ESCAPE);
    if (iequals_ascii(tok, "Backspace"))
        return tk_input_key(TK_SCANCODE_BACKSPACE);
    if (iequals_ascii(tok, "Tab"))
        return tk_input_key(TK_SCANCODE_TAB);
    if (iequals_ascii(tok, "Space"))
        return tk_input_key(TK_SCANCODE_SPACE);
    if (iequals_ascii(tok, "Up"))
        return tk_input_key(TK_SCANCODE_UP);
    if (iequals_ascii(tok, "Down"))
        return tk_input_key(TK_SCANCODE_DOWN);
    if (iequals_ascii(tok, "Left"))
        return tk_input_key(TK_SCANCODE_LEFT);
    if (iequals_ascii(tok, "Right"))
        return tk_input_key(TK_SCANCODE_RIGHT);
    if (iequals_ascii(tok, "LShift") || iequals_ascii(tok, "Shift"))
        return tk_input_key(TK_SCANCODE_LSHIFT);
    if (iequals_ascii(tok, "RShift"))
        return tk_input_key(TK_SCANCODE_RSHIFT);
    if (iequals_ascii(tok, "LCtrl") || iequals_ascii(tok, "Ctrl"))
        return tk_input_key(TK_SCANCODE_LCTRL);
    if (iequals_ascii(tok, "RCtrl"))
        return tk_input_key(TK_SCANCODE_RCTRL);
    if (iequals_ascii(tok, "LAlt") || iequals_ascii(tok, "Alt"))
        return tk_input_key(TK_SCANCODE_LALT);
    if (iequals_ascii(tok, "RAlt"))
        return tk_input_key(TK_SCANCODE_RALT);
    if (iequals_ascii(tok, "F1")) return tk_input_key(TK_SCANCODE_F1);
    if (iequals_ascii(tok, "F2")) return tk_input_key(static_cast<TkScancode>(TK_SCANCODE_F1 + 1));
    if (iequals_ascii(tok, "F3")) return tk_input_key(static_cast<TkScancode>(TK_SCANCODE_F1 + 2));
    if (iequals_ascii(tok, "F4")) return tk_input_key(static_cast<TkScancode>(TK_SCANCODE_F1 + 3));
    if (iequals_ascii(tok, "F5")) return tk_input_key(static_cast<TkScancode>(TK_SCANCODE_F1 + 4));
    if (iequals_ascii(tok, "F6")) return tk_input_key(static_cast<TkScancode>(TK_SCANCODE_F1 + 5));
    if (iequals_ascii(tok, "F7")) return tk_input_key(static_cast<TkScancode>(TK_SCANCODE_F1 + 6));
    if (iequals_ascii(tok, "F8")) return tk_input_key(static_cast<TkScancode>(TK_SCANCODE_F1 + 7));
    if (iequals_ascii(tok, "F9")) return tk_input_key(static_cast<TkScancode>(TK_SCANCODE_F1 + 8));
    if (iequals_ascii(tok, "F10")) return tk_input_key(TK_SCANCODE_F10);
#if defined(TK_GLUE_HAS_SDL3)
    const auto scancode = SDL_GetScancodeFromName(tok);
    if (scancode != SDL_SCANCODE_UNKNOWN && static_cast<unsigned>(scancode) < TK_SCANCODE_COUNT)
        return tk_input_key(static_cast<TkScancode>(scancode));
#endif
    return tk_input_none();
}

uint32_t parse_alt_chord_mask(const char *str) {
    if (!str || !str[0]) return 0u;
    uint32_t mask = 0u;
    std::string s(str);
    size_t start = 0u;
    while (start < s.size()) {
        size_t sep = s.find_first_of("+ ,", start);
        if (sep == std::string::npos) sep = s.size();
        const std::string part = s.substr(start, sep - start);
        if (!part.empty()) {
            const TkPhysicalInput in = parse_pad_binding_token(part.c_str());
            if (in.kind == TK_INPUT_PAD_BUTTON &&
                in.code >= 0 && in.code < TK_PAD_BTN_COUNT) {
                mask |= TK_PAD_BTN_BIT(in.code);
            }
        }
        start = sep + 1u;
    }
    return mask;
}

TkPhysicalPadControl phys_input_to_prompt_pad(TkPhysicalInput in) {
    if (in.kind == TK_INPUT_PAD_AXIS_POS) {
        if (in.code == TK_PAD_AXIS_LEFT_TRIGGER) return TK_PHYS_PAD_LT;
        if (in.code == TK_PAD_AXIS_RIGHT_TRIGGER) return TK_PHYS_PAD_RT;
        return TK_PHYS_PAD_NONE;
    }
    if (in.kind != TK_INPUT_PAD_BUTTON) return TK_PHYS_PAD_NONE;
    switch (static_cast<TkPadButton>(in.code)) {
        case TK_PAD_BTN_SOUTH:          return TK_PHYS_PAD_SOUTH;
        case TK_PAD_BTN_EAST:           return TK_PHYS_PAD_EAST;
        case TK_PAD_BTN_WEST:           return TK_PHYS_PAD_WEST;
        case TK_PAD_BTN_NORTH:          return TK_PHYS_PAD_NORTH;
        case TK_PAD_BTN_LEFT_SHOULDER:  return TK_PHYS_PAD_LB;
        case TK_PAD_BTN_RIGHT_SHOULDER: return TK_PHYS_PAD_RB;
        case TK_PAD_BTN_START:          return TK_PHYS_PAD_MENU;
        case TK_PAD_BTN_BACK:           return TK_PHYS_PAD_VIEW;
        case TK_PAD_BTN_LEFT_STICK:     return TK_PHYS_PAD_LS;
        case TK_PAD_BTN_RIGHT_STICK:    return TK_PHYS_PAD_RS;
        case TK_PAD_BTN_DPAD_UP:        return TK_PHYS_PAD_DPAD_UP;
        case TK_PAD_BTN_DPAD_DOWN:      return TK_PHYS_PAD_DPAD_DOWN;
        case TK_PAD_BTN_DPAD_LEFT:      return TK_PHYS_PAD_DPAD_LEFT;
        case TK_PAD_BTN_DPAD_RIGHT:     return TK_PHYS_PAD_DPAD_RIGHT;
        default:                        return TK_PHYS_PAD_NONE;
    }
}

TkPromptStylePref settings_prompt_to_vram_style(TkPromptSet ps, bool high_contrast) {
    if (high_contrast) return TK_PROMPT_STYLE_HIGH_CONTRAST;
    switch (ps) {
        case TK_PROMPT_XBOX:        return TK_PROMPT_STYLE_XBOX;
        case TK_PROMPT_AUTO:        return TK_PROMPT_STYLE_AUTO;
        case TK_PROMPT_PLAYSTATION: return TK_PROMPT_STYLE_PLAYSTATION;
        case TK_PROMPT_NINTENDO:    return TK_PROMPT_STYLE_NINTENDO;
        case TK_PROMPT_KEYBOARD:    return TK_PROMPT_STYLE_KEYBOARD;
        default:                    return TK_PROMPT_STYLE_XBOX;
    }
}

TkInputDeviceKind classify_device_kind(const TkPhysicalDeviceInfo *info, bool gamepad_active) {
    if (!gamepad_active || !info) return TK_INPUT_DEVICE_KEYBOARD;
    if (info->vendor_id == 0x054Cu ||
        contains_ci(info->name, "DualSense") ||
        contains_ci(info->name, "DualShock") ||
        contains_ci(info->name, "PlayStation") ||
        contains_ci(info->name, "PS4") ||
        contains_ci(info->name, "PS5")) {
        return TK_INPUT_DEVICE_PLAYSTATION;
    }
    if (info->vendor_id == 0x057Eu ||
        contains_ci(info->name, "Nintendo") ||
        contains_ci(info->name, "Switch") ||
        contains_ci(info->name, "Joy-Con")) {
        return TK_INPUT_DEVICE_NINTENDO;
    }
    if (info->vendor_id == 0x045Eu ||
        contains_ci(info->name, "Xbox") ||
        contains_ci(info->name, "XInput")) {
        return TK_INPUT_DEVICE_XBOX;
    }
    return TK_INPUT_DEVICE_GENERIC_PAD;
}

/* ---- SDL3 Gamepad DB Loader & Device Bridge ---- */

int load_gamepad_db_locked(GlueState &g, const char *opt_explicit_path) {
    std::vector<std::string> candidates;
    if (opt_explicit_path && opt_explicit_path[0]) {
        candidates.emplace_back(opt_explicit_path);
    }
    const std::string exe = executable_dir();
    if (!exe.empty()) {
        candidates.push_back(join_path(exe, "gamecontrollerdb.txt"));
        candidates.push_back(join_path(exe, "vendor/SDL_GameControllerDB/gamecontrollerdb.txt"));
        const std::string exe_parent = parent_dir(exe);
        if (!exe_parent.empty()) {
            candidates.push_back(join_path(exe_parent, "vendor/SDL_GameControllerDB/gamecontrollerdb.txt"));
            candidates.push_back(join_path(exe_parent, "gamecontrollerdb.txt"));
        }
    }
    if (!g.data_dir.empty()) {
        candidates.push_back(join_path(g.data_dir, "gamecontrollerdb.txt"));
    }
    candidates.emplace_back("vendor/SDL_GameControllerDB/gamecontrollerdb.txt");
    candidates.emplace_back("gamecontrollerdb.txt");

    std::string chosen;
    for (const auto &c : candidates) {
        if (file_exists(c)) {
            chosen = c;
            break;
        }
    }
    if (chosen.empty()) {
        return -1;
    }

#if defined(TK_GLUE_HAS_SDL3)
    /* Skip redundant reload if same file already loaded before SDL_Init so we
     * never overwrite SDL3 built-in or user env mappings loaded at SDL_Init. */
    if (g.gamepad_db_loaded && !opt_explicit_path && g.gamepad_db_path == chosen) {
        return g.gamepad_db_added;
    }

    const int added = SDL_AddGamepadMappingsFromFile(chosen.c_str());
    if (added < 0) {
        return -1;
    }

    /* If SDL gamepad subsystem is already initialized, re-apply explicit user
     * env overrides so user mappings always win over bundled community DB. */
    if (SDL_WasInit(SDL_INIT_GAMEPAD) != 0) {
        const std::string user_cfg_file = get_env_str("SDL_GAMECONTROLLERCONFIG_FILE");
        if (!user_cfg_file.empty() && file_exists(user_cfg_file)) {
            (void)SDL_AddGamepadMappingsFromFile(user_cfg_file.c_str());
        }
        const std::string user_cfg = get_env_str("SDL_GAMECONTROLLERCONFIG");
        if (!user_cfg.empty()) {
            size_t pos = 0u;
            while (pos < user_cfg.size()) {
                size_t nl = user_cfg.find('\n', pos);
                if (nl == std::string::npos) nl = user_cfg.size();
                std::string line = user_cfg.substr(pos, nl - pos);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (!line.empty()) (void)SDL_AddGamepadMapping(line.c_str());
                pos = nl + 1u;
            }
        }
    }

    g.gamepad_db_loaded = true;
    g.gamepad_db_added = added;
    g.gamepad_db_path = chosen;
    return added;
#else
    g.gamepad_db_loaded = true;
    g.gamepad_db_added = 0;
    g.gamepad_db_path = chosen;
    return 0;
#endif
}

void sdl_rumble_sink(uint32_t device_id,
                     uint8_t small_motor,
                     uint8_t large_motor,
                     void *) {
#if defined(TK_GLUE_HAS_SDL3)
    if (device_id == TK_DEVICE_ID_NONE || device_id == TK_DEVICE_ID_KEYBOARD) return;
    if (SDL_WasInit(SDL_INIT_GAMEPAD) == 0) return;
    SDL_Gamepad *gp = SDL_GetGamepadFromID(static_cast<SDL_JoystickID>(device_id));
    bool opened_temp = false;
    if (!gp) {
        gp = SDL_OpenGamepad(static_cast<SDL_JoystickID>(device_id));
        opened_temp = (gp != nullptr);
    }
    if (gp) {
        const Uint16 low = static_cast<Uint16>(static_cast<uint32_t>(large_motor) * 257u);
        const Uint16 high = static_cast<Uint16>(static_cast<uint32_t>(small_motor) * 257u);
        const Uint32 dur_ms = (low == 0u && high == 0u) ? 0u : 500u;
        (void)SDL_RumbleGamepad(gp, low, high, dur_ms);
        if (opened_temp) {
            SDL_CloseGamepad(gp);
        }
    }
#else
    (void)device_id;
    (void)small_motor;
    (void)large_motor;
#endif
}

void sync_sdl_gamepads_into_router_locked(GlueState &g) {
#if defined(TK_GLUE_HAS_SDL3)
    if (SDL_WasInit(SDL_INIT_GAMEPAD) == 0) return;
    int count = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&count);
    if (!ids) return;

    for (const auto &dev : g.router.devices) {
        if (dev.in_use && std::find(ids, ids + count, dev.info.instance_id) == ids + count)
            tk_input_on_device_disconnected(&g.router, dev.info.instance_id);
    }

    for (int i = 0; i < count; ++i) {
        const SDL_JoystickID jid = ids[i];
        TkPhysicalDeviceInfo info{};
        info.instance_id = static_cast<uint32_t>(jid);
        const char *name = SDL_GetGamepadNameForID(jid);
        copy_str(info.name, sizeof(info.name), (name && name[0]) ? name : "Gamepad");
        SDL_GUID guid = SDL_GetGamepadGUIDForID(jid);
        SDL_GUIDToString(guid, info.guid, static_cast<int>(sizeof(info.guid)));
        const char *path = SDL_GetGamepadPathForID(jid);
        if (path && path[0]) copy_str(info.path, sizeof(info.path), path);
        info.vendor_id = SDL_GetGamepadVendorForID(jid);
        info.product_id = SDL_GetGamepadProductForID(jid);
        const int p_idx = SDL_GetGamepadPlayerIndexForID(jid);
        info.player_index_hint = (p_idx >= 0 && p_idx < 255)
            ? static_cast<uint8_t>(p_idx) : static_cast<uint8_t>(0xFFu);
        info.origin = tk_input_is_steam_virtual_device(&info)
            ? TK_DEV_ORIGIN_STEAM_VIRTUAL : TK_DEV_ORIGIN_NATIVE;
        info.has_stick_clicks = true;
        info.is_mapped_gamepad = true;
        (void)tk_input_on_device_connected(&g.router, &info);
    }
    SDL_free(ids);
#else
    (void)g;
#endif
}

/* ---- Subsystem Fan-Out Helpers (called under g.mu) ---- */

void push_motion_settings_locked(const GlueState &g, const TkMotionSettings &motion) {
    TkPresProviderConfig cfg{};
    tk_presentation_config_default(&cfg);

    cfg.vsync_requested = motion.vsync;
    cfg.uncapped_native_reserve_ns = motion.low_latency ? 1000000ull : 1500000ull;

    if (g.faithful_mode) {
        cfg.policy = TK_POLICY_ORIGINAL;
        cfg.target_fps = 0;
    } else {
        switch (motion.motion_mode) {
            case TK_MOTION_ORIGINAL:
                cfg.policy = TK_POLICY_ORIGINAL;
                cfg.target_fps = 0;
                break;
            case TK_MOTION_FIXED_60:
                cfg.policy = TK_POLICY_FIXED_CAP;
                cfg.target_fps = 60;
                break;
            case TK_MOTION_FIXED_90:
                cfg.policy = TK_POLICY_FIXED_CAP;
                cfg.target_fps = 90;
                break;
            case TK_MOTION_FIXED_120:
                cfg.policy = TK_POLICY_FIXED_CAP;
                cfg.target_fps = 120;
                break;
            case TK_MOTION_FIXED_144:
                cfg.policy = TK_POLICY_FIXED_CAP;
                cfg.target_fps = 144;
                break;
            case TK_MOTION_FIXED_165:
                cfg.policy = TK_POLICY_FIXED_CAP;
                cfg.target_fps = 165;
                break;
            case TK_MOTION_FIXED_240:
                cfg.policy = TK_POLICY_FIXED_CAP;
                cfg.target_fps = 240;
                break;
            case TK_MOTION_CUSTOM:
                cfg.policy = TK_POLICY_FIXED_CAP;
                cfg.target_fps = std::max(30, std::min(1000, static_cast<int>(motion.custom_fps_cap)));
                break;
            case TK_MOTION_UNCAPPED:
            default:
                cfg.policy = TK_POLICY_UNCAPPED;
                cfg.target_fps = 0;
                cfg.vsync_requested = false;
                break;
        }
    }

    tk_presentation_provider_set_config(&cfg);
}

std::atomic<float> g_hud_user_scale{1.0f};      /* PC SETTINGS > HUD Size, read by who draws the HUD */

void push_widescreen_and_hud_locked(const GlueState &g,
                                    const TkDisplaySettings &display,
                                    const TkInterfaceSettings &ui,
                                    bool push_aspect) {
    tk_ws_set_faithful_mode(g.faithful_mode);
    tk_ws_set_hud_safe_width(display.hud_safe_width);
    if (push_aspect || g.faithful_mode) {
        const TkWsAspectSelection sel = tk_ws_aspect_from_settings_mode(display.aspect_mode);
        tk_ws_set_aspect_selection(sel);
    }

    /* Combine display.hud_inset (%) and ui.safe_area_pct (%) clamped to max wing inset. */
    const double combined_pct =
        std::max(0.0, std::min(12.5, static_cast<double>(display.hud_inset + ui.safe_area_pct)));
    tk_ws_set_hud_inset_norm(combined_pct / 100.0);
    g_hud_user_scale.store(std::max(0.8f, std::min(1.4f, ui.hud_scale)), std::memory_order_relaxed);

    /* Mirror pixel inset onto the reversible built-in presentation mod hook. */
    const int32_t inset_x = static_cast<int32_t>(std::lround(1920.0 * (combined_pct / 100.0)));
    const int32_t inset_y = static_cast<int32_t>(std::lround(1080.0 * (combined_pct / 100.0)));
    (void)tk_mod_hud_inset_set_config(tk_mod_default_registry(), inset_x, inset_y);
    tk_mod_set_faithful_mode(g.faithful_mode);
}

tk_remaster_c::TkPresentationMode to_remaster_presentation(TkPresentationChoice choice) {
    return (choice == TK_PRESENTATION_REMASTER)
        ? tk_remaster_c::TK_PRESENTATION_REMASTER
        : tk_remaster_c::TK_PRESENTATION_ORIGINAL;
}

tk_remaster_c::TkRemasterAspectMode to_remaster_aspect(TkAspectMode mode) {
    switch (mode) {
        case TK_ASPECT_4_3:  return tk_remaster_c::TK_REMASTER_ASPECT_4_3;
        case TK_ASPECT_16_9: return tk_remaster_c::TK_REMASTER_ASPECT_16_9;
        case TK_ASPECT_21_9: return tk_remaster_c::TK_REMASTER_ASPECT_21_9;
        case TK_ASPECT_32_9: return tk_remaster_c::TK_REMASTER_ASPECT_32_9;
        case TK_ASPECT_FIT:  return tk_remaster_c::TK_REMASTER_ASPECT_FIT;
        default:             return tk_remaster_c::TK_REMASTER_ASPECT_4_3;
    }
}

tk_remaster_c::TkReflexMode to_remaster_reflex(TkReflexMode mode) {
    switch (mode) {
        case TK_REFLEX_ON:       return tk_remaster_c::TK_REFLEX_ON;
        case TK_REFLEX_ON_BOOST: return tk_remaster_c::TK_REFLEX_ON_BOOST;
        case TK_REFLEX_OFF:
        default:                 return tk_remaster_c::TK_REFLEX_OFF;
    }
}

const char *overlay_name_from_program_id(TkProgramId pid) {
    switch (pid) {
        case TK_IMG_OVL_PRACTICE: return "PRACTICE";
        case TK_IMG_OVL_KAPE:     return "KAPE";
        case TK_IMG_OVL_KCAN:     return "KCAN";
        case TK_IMG_OVL_KCNT:     return "KCNT";
        case TK_IMG_OVL_KDMN:     return "KDMN";
        case TK_IMG_OVL_KDOC:     return "KDOC";
        case TK_IMG_OVL_KDOM:     return "KDOM";
        case TK_IMG_OVL_KFIR:     return "KFIR";
        case TK_IMG_OVL_KHAF:     return "KHAF";
        case TK_IMG_OVL_KIMP:     return "KIMP";
        case TK_IMG_OVL_KJES:     return "KJES";
        case TK_IMG_OVL_KTOR:     return "KTOR";
        default:                  return nullptr;
    }
}

void ensure_remaster_hw_probed_locked(GlueState &g) {
    if (g.remaster_hw_probed) return;
    tk_remaster_c::TkRemasterHardwareCaps caps{};
    tk_remaster_c::tk_remaster_get_hardware_caps(&caps);
    /* Only probe the live Vulkan adapter when caps have not already been
     * probed or explicitly injected by unit/fault tests. */
    if (std::strcmp(caps.gpu_name, "Unprobed Adapter") == 0) {
        tk_remaster_c::tk_remaster_probe_host_hardware(nullptr);
    }
    g.remaster_hw_probed = true;
}

void commit_pending_remaster_switch_locked(GlueState &g) {
    tk_remaster_c::TkRemasterStatusSnapshot st{};
    tk_remaster_c::tk_remaster_get_status(&st);
    if (st.switch_state == tk_remaster_c::TK_PRES_SWITCH_IDLE) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    tk_remaster_c::TkRemasterFrameInput fin{};
    fin.boundary.frame_serial = ++g.remaster_frame_serial;
    fin.boundary.guest_vblank = g.vblank_sync_count;
    fin.boundary.match_epoch = g.remaster_match_epoch;
    fin.boundary.scene_epoch = g.remaster_scene_epoch;
    fin.boundary.frame_complete = true;
    fin.boundary.guest_state_sealed = true;
    fin.sampled_guest_time_ns = g.vblank_sync_count * 16666667ull;
    fin.host_now_ns = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count());
    fin.next_guest_deadline_ns = fin.host_now_ns + 16666667ull;
    tk_remaster_c::TkRemasterFrameResult fres{};
    (void)tk_remaster_c::tk_remaster_orchestrate_frame(&fin, &fres);
}

/* The saved Gore choice never changes here; only what is live right now. */
void push_gore_mode_locked(const GlueState &g) {
    tk_gore_live_set_mode(g.settings.graphics.gore == TK_GORE_ULTRA,
                          !g.faithful_mode && g.settings.presentation == TK_PRESENTATION_REMASTER);
    /* Without the texture pack nothing takes the game's own words off the picture, and there are no portraits. */
    tk_hud_set_wanted(!g.faithful_mode && g.settings.presentation == TK_PRESENTATION_REMASTER && g.settings.graphics.hd_pack_enabled &&
                      g.settings.graphics.hud_remaster && gpu_hd_textures_replacements_enabled());
    tk_movie_hd_set_wanted(!g.faithful_mode && g.settings.presentation == TK_PRESENTATION_REMASTER && g.settings.graphics.hd_pack_enabled);
    tk_ws_set_remaster(!g.faithful_mode && g.settings.presentation == TK_PRESENTATION_REMASTER);
    tk_ws_set_hd_pages(!g.faithful_mode && g.settings.presentation == TK_PRESENTATION_REMASTER && g.settings.graphics.hd_pack_enabled && gpu_hd_textures_replacements_enabled());
    tk_menu_set_wanted(tk_hud_wanted());                    /* the menus' fire belongs to it */
    tk_front_set_wanted(tk_hud_wanted());                   /* and so do their pages */
    tk_words_set_wanted(tk_hud_wanted());                   /* and what a fight says in words */
}

void push_remaster_settings_locked(GlueState &g, bool push_aspect) {
    ensure_remaster_hw_probed_locked(g);
    push_gore_mode_locked(g);

    /* 1. Strictly two-choice presentation (Original <-> Remaster). */
    const tk_remaster_c::TkPresentationMode target_pres =
        g.faithful_mode ? tk_remaster_c::TK_PRESENTATION_ORIGINAL
                        : to_remaster_presentation(g.settings.presentation);
    const bool want_pt =
        (!g.faithful_mode &&
         g.settings.presentation == TK_PRESENTATION_REMASTER &&
         g.settings.graphics.path_tracing);
    tk_remaster_c::tk_remaster_set_path_tracing_enabled(want_pt);
    tk_remaster_c::TkRemasterStatusSnapshot cur_st{};
    tk_remaster_c::tk_remaster_get_status(&cur_st);
    if (cur_st.presentation != target_pres ||
        cur_st.saved_presentation != target_pres ||
        cur_st.switch_state != tk_remaster_c::TK_PRES_SWITCH_IDLE) {
        (void)tk_remaster_c::tk_remaster_request_switch(target_pres);
        commit_pending_remaster_switch_locked(g);
    }

    /* 2. Decoupled aspect mode (4:3 / 16:9 / 21:9 / 32:9 / Fit).
     *    Always sync tk_remaster_plugin with either the authoritative settings
     *    aspect (when loaded/applied/env-overridden/faithful) or the live
     *    widescreen plugin selection so tk_remaster_status never lags at 4:3. */
    const TkAspectMode effective_aspect = g.faithful_mode
        ? TK_ASPECT_4_3
        : (push_aspect ? g.settings.display.aspect_mode
                       : tk_ws_aspect_to_settings_mode(tk_ws_get_aspect_selection()));
    (void)tk_remaster_c::tk_remaster_set_aspect_mode(to_remaster_aspect(effective_aspect));

    /* 3. NVIDIA Reflex / portable short-queue pacing coordination. */
    double refresh_hz = 60.0;
    const TkWindowManager *wm = tk_menu_provider_window_manager();
    if (wm && wm->initialized) {
        const TkMonitorInfo *mon = tk_window_get_monitor(wm, wm->active_monitor_index);
        if (mon && mon->refresh_hz > 1.0f) {
            refresh_hz = static_cast<double>(mon->refresh_hz);
        }
    }
    const bool uncapped =
        (!g.faithful_mode && g.settings.motion.motion_mode == TK_MOTION_UNCAPPED);
    uint32_t fixed_cap_fps = 0u;
    if (!g.faithful_mode) {
        switch (g.settings.motion.motion_mode) {
            case TK_MOTION_FIXED_60:  fixed_cap_fps = 60u;  break;
            case TK_MOTION_FIXED_90:  fixed_cap_fps = 90u;  break;
            case TK_MOTION_FIXED_120: fixed_cap_fps = 120u; break;
            case TK_MOTION_FIXED_144: fixed_cap_fps = 144u; break;
            case TK_MOTION_FIXED_165: fixed_cap_fps = 165u; break;
            case TK_MOTION_FIXED_240: fixed_cap_fps = 240u; break;
            case TK_MOTION_CUSTOM:
                fixed_cap_fps = static_cast<uint32_t>(
                    std::max(30, std::min(1000, static_cast<int>(g.settings.motion.custom_fps_cap))));
                break;
            default:
                fixed_cap_fps = 0u;
                break;
        }
    }
    const bool eff_vsync = tk_settings_effective_vsync(&g.settings);
    tk_remaster_c::tk_remaster_set_reflex_pacing(
        to_remaster_reflex(g.settings.motion.reflex_mode),
        eff_vsync,
        /*vrr_active=*/false,
        uncapped,
        fixed_cap_fps,
        refresh_hz);

    /* 4. HDR output mode (SDR / HDR10 / scRGB) & paper-white/peak/UI luminance. */
    tk_remaster_c::TkHdrRequest hreq{};
    switch (g.settings.display.hdr_mode) {
        case TK_HDR_HDR10:
            hreq.hdr_requested = true;
            hreq.preferred_hdr_format = tk_remaster_c::TK_OUTPUT_HDR10_PQ;
            break;
        case TK_HDR_SCRGB:
            hreq.hdr_requested = true;
            hreq.preferred_hdr_format = tk_remaster_c::TK_OUTPUT_SCRGB_LINEAR;
            break;
        case TK_HDR_SDR:
        default:
            hreq.hdr_requested = false;
            hreq.preferred_hdr_format = tk_remaster_c::TK_OUTPUT_SDR_SRGB;
            break;
    }
    hreq.black_level_nits = 0.005f;
    hreq.paper_white_nits = g.settings.display.hdr_paper_white_nits;
    hreq.peak_nits = g.settings.display.hdr_peak_nits;
    hreq.ui_nits = g.settings.display.hdr_paper_white_nits * g.settings.display.hdr_ui_brightness;
    tk_remaster_c::tk_remaster_set_hdr_request(&hreq);
}

/* What a seat presses, and what it was last played with. Its last source decides: a player on the
 * keyboard sees keys whatever pad style is chosen, and buttons again once the pad is used. */
TkPromptLayerSeat prompt_seat_from_router(const GlueState &g, uint8_t seat) {
    TkPromptLayerSeat s{};
    TkSeatSnapshot snap{};
    TkDeviceLiveTest live{};
    const bool has_pad = tk_input_get_seat_snapshot(&g.router, seat, &snap) && snap.state == TK_SEAT_ACTIVE &&
        snap.device_id != TK_DEVICE_ID_NONE &&
        tk_input_get_device_live_test(&g.router, snap.device_id, &live) && live.connected;
    if (has_pad) {
        s.pad_kind = classify_device_kind(&live.info, true);
    } else {
        /* No pad: the chosen style says which one to draw. */
        s.pad_kind = g.settings.controls.prompt_set == TK_PROMPT_PLAYSTATION ? TK_INPUT_DEVICE_PLAYSTATION
                   : g.settings.controls.prompt_set == TK_PROMPT_NINTENDO    ? TK_INPUT_DEVICE_NINTENDO
                                                                             : TK_INPUT_DEVICE_XBOX;
    }
    const TkInputSeatConfig &config = g.router.seats[seat];
    const bool keys = (config.input_sources & TK_SOURCE_KEYBOARD) != 0;
    /* Without a pad there is nothing else to press. */
    const bool only_keys = !has_pad;
    s.device = keys && (only_keys || config.last_active_source == TK_SOURCE_KEYBOARD) ? TK_INPUT_DEVICE_KEYBOARD : s.pad_kind;

    for (uint32_t bit = 0u; bit < TK_PS1_IDX_COUNT; ++bit) {
        TkBindingQueryResult q{};
        s.pad[bit] = TK_PHYS_PAD_NONE;
        if (!tk_input_query_binding_for_ps1_bit(&g.router, seat, static_cast<uint16_t>(1u << bit), &q)) continue;
        s.pad[bit] = phys_input_to_prompt_pad(q.pad_primary);
        if (s.pad[bit] == TK_PHYS_PAD_NONE) s.pad[bit] = phys_input_to_prompt_pad(q.pad_secondary);
        const TkPhysicalInput &key = q.key_primary.kind == TK_INPUT_KEY_SCANCODE ? q.key_primary : q.key_secondary;
        if (keys && key.kind == TK_INPUT_KEY_SCANCODE) s.key[bit] = key.code;
    }
    return s;
}

/* Everything the program draws itself asks tk_prompt_layer.h: all four seats. */
TkPromptLayerFeed feed_prompt_layer_locked(const GlueState &g) {
    TkPromptLayerFeed feed{};
    for (uint8_t seat = 0u; seat < TK_MAX_USER_SEATS; ++seat) feed.seat[seat] = prompt_seat_from_router(g, seat);
    feed.style = settings_prompt_to_vram_style(g.settings.controls.prompt_set, g.settings.ui.high_contrast);
    feed.menu_pad_a = TK_PHYS_PAD_LS;
    feed.menu_pad_b = TK_PHYS_PAD_RS;
    std::snprintf(feed.switch_key, sizeof(feed.switch_key), "%s", g.settings.graphics.quick_switch_key);

    /* The alternative PC SETTINGS chord, if configured. */
    const uint32_t alt_mask = parse_alt_chord_mask(g.settings.controls.seats[0].alt_menu_chord_button);
    TkPhysicalPadControl alt[2] = { TK_PHYS_PAD_NONE, TK_PHYS_PAD_NONE };
    for (int b = 0, n = 0; b < TK_PAD_BTN_COUNT && n < 2; ++b) {
        if ((alt_mask & TK_PAD_BTN_BIT(b)) == 0u) continue;
        const TkPhysicalPadControl pc = phys_input_to_prompt_pad(tk_input_pad_button(static_cast<TkPadButton>(b)));
        if (pc != TK_PHYS_PAD_NONE) alt[n++] = pc;
    }
    if (alt[0] != TK_PHYS_PAD_NONE) {
        feed.menu_pad_a = alt[0];
        feed.menu_pad_b = alt[1];
    }
    feed.played_port = g.prompt_port;
    tk_prompt_layer_feed(&feed);
    return feed;
}

/* A seat as the prompts in the pictures of the original pages want it. */
TkPromptSeatBindings prompt_bindings_of(const TkPromptLayerFeed &feed, uint32_t n) {
    const TkPromptLayerSeat &seat = feed.seat[n];
    TkPromptSeatBindings seat_b{};
    tk_prompt_seat_bindings_init_default(&seat_b, seat.device);
    std::memset(seat_b.pad_to_psx, 0, sizeof(seat_b.pad_to_psx));
    std::memset(seat_b.key_to_psx, 0, sizeof(seat_b.key_to_psx));
    for (uint32_t bit = 0u; bit < TK_PS1_IDX_COUNT; ++bit) {
        const uint16_t mask = static_cast<uint16_t>(1u << bit);
        if (seat.pad[bit] != TK_PHYS_PAD_NONE) seat_b.pad_to_psx[seat.pad[bit]] |= mask;
        const TkPhysicalKey key = tk_prompt_key_from_sdl_scancode(seat.key[bit]);
        if (key != TK_PHYS_KEY_NONE) seat_b.key_to_psx[key] |= mask;
        else seat_b.key_scan[bit] = static_cast<uint16_t>(seat.key[bit]);
    }
    seat_b.pc_settings_pad_a = feed.menu_pad_a;
    seat_b.pc_settings_pad_b = feed.menu_pad_b;
    return seat_b;
}

void sync_prompts_from_router_locked(const GlueState &g) {
    const TkPromptLayerFeed feed = feed_prompt_layer_locked(g);

    /* The original pages speak to seat 0, only the windows of the versus page to one player each. */
    for (uint32_t n = 0u; n < TK_MAX_USER_SEATS; ++n) {
        const TkPromptSeatBindings seat_b = prompt_bindings_of(feed, n);
        tk_prompt_vram_set_player_bindings(static_cast<int>(n), &seat_b);
        if (n == 0u) tk_prompt_vram_set_seat_bindings(&seat_b);
    }
    tk_prompt_vram_set_style(feed.style);
    tk_prompt_vram_set_high_contrast(g.settings.ui.high_contrast);
    (void)tk_prompt_vram_refresh_live();
}

void push_audio_output_locked(GlueState &g) {
#if defined(TK_GLUE_HAS_SDL3)
    psx_sdl_audio_set_output(g.settings.audio.output_device_id);
#else
    (void)g;
#endif
}

void push_controls_settings_locked(GlueState &g, const TkControlsSettings &controls) {
    TkHotkeyContext *hotkey = tk_menu_provider_hotkey();
    for (uint32_t s = 0u; s < TK_MAX_USER_SEATS; ++s) {
        const TkSeatConfig &sc = controls.seats[s];
        const uint8_t seat = static_cast<uint8_t>(s);

        TkDevicePreference pref{};
        if (sc.preferred_device_guid[0] || sc.preferred_device_serial[0]) {
            pref.valid = true;
            copy_str(pref.guid, sizeof(pref.guid), sc.preferred_device_guid);
            copy_str(pref.serial, sizeof(pref.serial), sc.preferred_device_serial);
        }
        (void)tk_input_set_seat_preference(&g.router, seat, &pref);

        const uint8_t sources = tk_settings_seat_keyboard(&controls, s)
            ? static_cast<uint8_t>(TK_SOURCE_BOTH)
            : static_cast<uint8_t>(TK_SOURCE_GAMEPAD);
        (void)tk_input_set_seat_sources(&g.router, seat, sources);

        TkStickCalibration stick_cal = tk_input_default_stick_calibration();
        stick_cal.radial_deadzone = sc.stick_deadzone;
        stick_cal.enter_threshold = sc.stick_enter_threshold;
        stick_cal.exit_threshold  = sc.stick_exit_threshold;
        (void)tk_input_set_stick_calibration(&g.router, seat, &stick_cal);

        TkTriggerCalibration trig_cal = tk_input_default_trigger_calibration();
        trig_cal.press_threshold   = sc.trigger_enter_threshold;
        trig_cal.release_threshold = sc.trigger_exit_threshold;
        (void)tk_input_set_trigger_calibration(&g.router, seat, &trig_cal);

        (void)tk_input_set_seat_rumble_strength(
            &g.router, seat, static_cast<float>(sc.rumble_strength) / 100.0f);

        for (uint32_t b = 0u; b < TK_PS1_BUTTON_COUNT; ++b) {
            const uint16_t bit_mask = static_cast<uint16_t>(1u << b);
            const TkPhysicalInput pad_in = parse_pad_binding_token(sc.pad_bindings[b]);
            (void)tk_input_set_pad_binding(&g.router, seat, bit_mask, pad_in, tk_input_none());
            TkPhysicalInput key_in = parse_key_binding_token(sc.key_bindings[b]);
            if (key_in.code == TK_SCANCODE_F1) key_in = tk_input_none();
            (void)tk_input_set_key_binding(&g.router, seat, bit_mask, key_in, tk_input_none());
        }

        if (hotkey && g.router.seats[s].device_id != TK_DEVICE_ID_NONE) {
            const uint32_t alt_mask = parse_alt_chord_mask(sc.alt_menu_chord_button);
            if (alt_mask != 0u) {
                (void)tk_hotkey_set_device_alt_bind(hotkey, g.router.seats[s].device_id, alt_mask, false);
            } else {
                tk_hotkey_clear_device_alt_bind(hotkey, g.router.seats[s].device_id);
            }
        }
    }

    sync_prompts_from_router_locked(g);
}

int32_t chosen_scale_locked(const GlueState &g) {
    return g.faithful_mode || g.settings.presentation != TK_PRESENTATION_REMASTER ? 1 : g.settings.graphics.internal_scale;
}

bool scene_is_lit(TkSceneId s) {
    return s == TK_SCENE_FIGHT_3D || s == TK_SCENE_FIGHT_FINISHER || s == TK_SCENE_PRACTICE ||
           s == TK_SCENE_PAUSE_OVERLAY || s == TK_SCENE_ATTRACT_DEMO;
}

/* Another internal resolution throws away the surfaces the last picture is drawn from, and behind the open menu
 * nothing could follow the settings any more. So while the game stands there it waits, and Original shows as the
 * same picture without its effects: both come true when the game goes on (hook_on_pause_audio_fade). */
void push_graphics_locked(GlueState &g, bool push_internal_scale) {
    g.scale_waits = g.standing && !g.faithful_mode && chosen_scale_locked(g) != g.standing_scale &&
                    gl_renderer_internal_scale_live_capable() != 0;
    if (g.scale_waits) {
        TkSettings shown = g.settings;
        TkGraphicsSettings &x = shown.graphics;
        if (shown.presentation != TK_PRESENTATION_REMASTER) {
            shown.presentation = TK_PRESENTATION_REMASTER;
            x.path_tracing = false;
            x.dynamic_lighting = TK_DYN_LIGHT_OFF;
            x.ambient_occlusion = TK_AO_OFF;
            x.reflections = TK_REFL_OFF;
            x.volumetric_fog = TK_VOL_FOG_OFF;
            x.bloom_intensity = 0;
            x.sharpening = 0;
            x.anti_aliasing = TK_AA_OFF;
            x.upscaler = TK_UPSCALER_OFF;
        }
        x.internal_scale = g.standing_scale;
        tk_nextgen_gfx_apply_settings(&shown, false, push_internal_scale);
    } else {
        tk_nextgen_gfx_apply_settings(&g.settings, g.faithful_mode, push_internal_scale);
    }
    if (g.standing && scene_is_lit(g.last_vblank_scene) && !psx_title_light_wanted()) g.light_gone = true;
}

void apply_all_settings_locked(GlueState &g,
                               const TkSettings &incoming,
                               bool from_menu_hook,
                               bool explicit_apply) {
    tk_match_profile_apply();
    g.settings = incoming;
    (void)tk_settings_validate(&g.settings);
    if (g.settings.presentation == TK_PRESENTATION_REMASTER) {
        g.settings.graphics.dithering = false;
    }

    const bool push_aspect =
        (from_menu_hook || explicit_apply || g.settings_loaded_from_disk || g.safe_start);

    /* 1. Audio plugin */
    tk_audio_plugin_apply_settings(&g.settings.audio);
    push_audio_output_locked(g);

    /* 2. Widescreen plugin & HUD inset / safe-width / faithful mode */
    push_widescreen_and_hud_locked(g, g.settings.display, g.settings.ui, push_aspect);

    /* 3. Presentation provider (motion mode / fixed cap / uncapped / VSync) */
    push_motion_settings_locked(g, g.settings.motion);

    /* 4. Remaster orchestrator (presentation, aspect, Reflex pacing, HDR) */
    push_remaster_settings_locked(g, push_aspect);

    /* 4b. Live OpenGL / PGXP / Next-Gen GPU shader pipeline & display color */
    push_graphics_locked(g, push_aspect);

    /* 4c. Instant resident disc loader (disabled in faithful mode or when set to Original) */
    tk_fast_load_set_enabled(g.settings.system.fast_loading);
    tk_fast_load_set_faithful_mode(g.faithful_mode);

    /* 4d. Cheats */
    tk_cheats_set(g.settings.cheats.unlock_costumes, g.settings.cheats.unlock_characters, g.settings.cheats.ai_thrill_kills);

    /* 5. Input router (4 seats, bindings, calibration, rumble, chord) +
     * 6. Prompt VRAM plugin (style, high-contrast, live seat remap refresh) */
    push_controls_settings_locked(g, g.settings.controls);

    /* 7. Window / cursor controller (only when NOT re-entering from menu hook
     *    because tk_menu_provider already owns cursor & display preview state). */
    if (!from_menu_hook) {
        TkCursorController *cursor = tk_menu_provider_cursor();
        if (cursor && cursor->initialized) {
            tk_cursor_set_mouse_ui_nav(cursor, g.settings.controls.mouse_ui_nav);
        }
        TkWindowManager *wm = tk_menu_provider_window_manager();
        if (wm && wm->initialized) {
            TkDisplaySettings disp_copy = g.settings.display;
            (void)tk_window_apply_display_settings(wm, &disp_copy);
        }
    }

    g.settings_apply_count++;
}

/* ---- TkMenuRuntimeHooks Callbacks ---- */

/* The drive's list of loads outlives a session, the count of pictures starts again with each one (a match over the
 * network and the way back are sessions): a load that ended "later" than now belongs to the one before. */
bool hook_is_cd_load_busy(void *) {
    if (!cdrom_load_in_progress()) return false;
    CdBurstRecord last{};
    return cdrom_data_read_active() || cdrom_get_bursts(&last, 1) != 1 || last.end_frame <= static_cast<uint32_t>(s_frame_count);
}

bool hook_is_memcard_write_busy(void *) {
    for (int slot = 0; slot < TK_MC_SLOT_COUNT; ++slot) {
        int dirty = 0;
        if (memcard_debug_info(slot, nullptr, nullptr, nullptr, &dirty) == 0 && dirty != 0) {
            return true;
        }
        if (tk_runtime_hooks_memcard_is_dirty(slot)) {
            return true;
        }
    }
    return false;
}

void hook_on_pause_audio_fade(void *, bool pausing) {
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    tk_audio_plugin_set_paused(pausing);
    tk_input_set_menu_open(&g.router, pausing);
    if (pausing && !g.standing) {
        g.standing_scale = chosen_scale_locked(g);
        g.light_before = psx_title_light_wanted() != 0;
        g.light_gone = scene_is_lit(g.last_vblank_scene) && !g.light_before;
    }
    g.standing = pausing;
    if (!pausing) {
        if (g.scale_waits) push_graphics_locked(g, /*push_internal_scale=*/true);
        tk_presentation_provider_reset(TK_PRES_DISC_SCENE_CUT);
        tk_prompt_layer_host_used(-1);
    }
}

/* Online the game goes on behind the menu: its sound stays, only the pads and keys belong to the menu. */
void hook_on_menu_over_game(void *, bool open) {
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    tk_input_set_menu_open(&g.router, open);
    if (!open) tk_prompt_layer_host_used(-1);
}

/* A key that a seat plays with is noticed where the seats are read. Any other one is player 1's. */
void hook_on_key_used(void *, int32_t scancode) {
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    if (!g.initialized) return;
    TkInputSeatConfig &first = g.router.seats[0];
    if (!(first.input_sources & TK_SOURCE_KEYBOARD) || first.last_active_source == TK_SOURCE_KEYBOARD) return;
    const auto plays = [&](const TkInputSeatConfig &seat) {
        if (!(seat.input_sources & TK_SOURCE_KEYBOARD)) return false;
        for (const TkBindingSlot &b : seat.bindings)
            for (const TkPhysicalInput &k : { b.key_primary, b.key_secondary })
                if (k.kind == TK_INPUT_KEY_SCANCODE && k.code == scancode) return true;
        return false;
    };
    if (!plays(first))
        for (uint32_t s = 1u; s < TK_MAX_USER_SEATS; ++s) if (plays(g.router.seats[s])) return;
    first.last_active_source = TK_SOURCE_KEYBOARD;
    sync_prompts_from_router_locked(g);
}

void hook_on_zero_all_rumble(void *) {
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    for (uint8_t s = 0u; s < TK_MAX_USER_SEATS; ++s) {
        (void)tk_input_set_seat_rumble(&g.router, s, 0u, 0u);
    }
}

void hook_on_focus_mute(void *, bool focus_lost) {
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    tk_audio_plugin_set_window_focused(!focus_lost);
    tk_input_set_focused(&g.router, !focus_lost);
}

void hook_on_settings_applied(void *, const TkSettings *settings) {
    if (!settings) return;
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    apply_all_settings_locked(g, *settings, /*from_menu_hook=*/true, /*explicit_apply=*/true);
}

void hook_on_audio_output_changed(void *, const char *device_id) {
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    copy_str(g.settings.audio.output_device_id,
             sizeof(g.settings.audio.output_device_id),
             device_id ? device_id : "");
    tk_audio_plugin_apply_settings(&g.settings.audio);
    push_audio_output_locked(g);
}

void hook_on_motion_changed(void *, const TkMotionSettings *motion) {
    if (!motion) return;
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    g.settings.motion = *motion;
    push_motion_settings_locked(g, g.settings.motion);
    push_remaster_settings_locked(g, /*push_aspect=*/false);
}

void hook_on_controls_changed(void *, const TkControlsSettings *controls) {
    if (!controls) return;
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    g.settings.controls = *controls;
    push_controls_settings_locked(g, g.settings.controls);
}

void hook_on_interface_changed(void *, const TkInterfaceSettings *ui) {
    if (!ui) return;
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    g.settings.ui = *ui;
    push_widescreen_and_hud_locked(g, g.settings.display, g.settings.ui, /*push_aspect=*/false);
    push_graphics_locked(g, /*push_internal_scale=*/false);
    sync_prompts_from_router_locked(g);
}

bool hook_get_seat_status(void *, uint32_t seat_index, TkMenuSeatStatus *out) {
    if (!out || seat_index >= TK_MAX_USER_SEATS) return false;
    std::memset(out, 0, sizeof(*out));
    out->mapped_ps1_word = TK_PS1_WORD_NEUTRAL;

    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);

    TkSeatSnapshot snap{};
    if (!tk_input_get_seat_snapshot(&g.router, static_cast<uint8_t>(seat_index), &snap)) {
        return false;
    }

    out->occupied = (snap.state == TK_SEAT_ACTIVE);
    out->reserved_disconnected = (snap.state == TK_SEAT_RESERVED_DISCONNECTED);
    out->keyboard_active = (snap.input_sources & TK_SOURCE_KEYBOARD) != 0u;
    out->device_id = snap.device_id;
    out->mapped_ps1_word = snap.sampled_buttons;
    copy_str(out->device_guid, sizeof(out->device_guid), snap.preference.guid);

    if (snap.device_id != TK_DEVICE_ID_NONE) {
        TkDeviceLiveTest live{};
        if (tk_input_get_device_live_test(&g.router, snap.device_id, &live)) {
            copy_str(out->device_name, sizeof(out->device_name), live.info.name);
            if (live.info.guid[0]) {
                copy_str(out->device_guid, sizeof(out->device_guid), live.info.guid);
            }
            out->has_stick_clicks = live.info.has_stick_clicks;
            out->raw_buttons_held = live.raw_buttons_held;
            out->left_x = live.left_stick_x;
            out->left_y = live.left_stick_y;
            out->left_radius = live.left_stick_radius;
            out->stick_dpad_mask = live.stick_dpad_mask;
            out->lt_value = std::max(0.0f, static_cast<float>(live.raw_axes[TK_PAD_AXIS_LEFT_TRIGGER]) / 32767.0f);
            out->rt_value = std::max(0.0f, static_cast<float>(live.raw_axes[TK_PAD_AXIS_RIGHT_TRIGGER]) / 32767.0f);
            out->lt_digital = live.lt_digital;
            out->rt_digital = live.rt_digital;
            out->mapped_ps1_word = live.mapped_ps1_word;
        }
    } else if (out->reserved_disconnected) {
        copy_str(out->device_name, sizeof(out->device_name), "Reserved Pad");
    } else if (out->keyboard_active) {
        copy_str(out->device_name, sizeof(out->device_name), "Keyboard");
    } else {
        copy_str(out->device_name, sizeof(out->device_name), "Empty");
    }
    return true;
}

bool hook_seat_identify(void *, uint32_t seat_index, uint32_t duration_ms) {
    if (seat_index >= TK_MAX_USER_SEATS) return false;
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    const uint32_t dev = tk_input_seat_identify(&g.router, static_cast<uint8_t>(seat_index), duration_ms);
    return dev != TK_DEVICE_ID_NONE;
}

bool hook_seat_join(void *, uint32_t seat_index) {
    if (seat_index >= TK_MAX_USER_SEATS) return false;
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    sync_sdl_gamepads_into_router_locked(g);

    TkDeviceLiveTest devs[TK_ROUTER_MAX_DEVICES]{};
    const size_t n = tk_input_list_devices(&g.router, devs, TK_ROUTER_MAX_DEVICES);
    for (size_t i = 0u; i < n; ++i) {
        if (devs[i].connected && !devs[i].suppressed_duplicate && devs[i].assigned_seat < 0) {
            const bool ok = tk_input_seat_join(
                &g.router, static_cast<uint8_t>(seat_index), devs[i].info.instance_id);
            if (ok) sync_prompts_from_router_locked(g);
            return ok;
        }
    }
    return false;
}

bool hook_seat_swap(void *, uint32_t seat_a, uint32_t seat_b) {
    if (seat_a >= TK_MAX_USER_SEATS || seat_b >= TK_MAX_USER_SEATS) return false;
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    /* The keyboard stays with its seat, so the only pad may go to another player. Two empty
     * seats have nothing to trade, and player 1 is not left without any controls. */
    const auto empty = [&](uint32_t s) { return g.router.seats[s].device_id == TK_DEVICE_ID_NONE; };
    if (empty(seat_a) && empty(seat_b)) return false;
    if (!tk_settings_seat_keyboard(&g.settings.controls, 0u) &&
        ((seat_a == 0u && empty(seat_b)) || (seat_b == 0u && empty(seat_a)))) return false;
    const bool ok = tk_input_seat_swap(
        &g.router, static_cast<uint8_t>(seat_a), static_cast<uint8_t>(seat_b));
    if (ok) {
        std::swap(g.local_ports[seat_a], g.local_ports[seat_b]);
        sync_prompts_from_router_locked(g);
    }
    return ok;
}

bool hook_seat_remove(void *, uint32_t seat_index) {
    if (seat_index >= TK_MAX_USER_SEATS) return false;
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    const bool ok = tk_input_seat_remove(&g.router, static_cast<uint8_t>(seat_index));
    if (ok) sync_prompts_from_router_locked(g);
    return ok;
}

bool hook_seat_reconnect(void *, uint32_t seat_index) {
    if (seat_index >= TK_MAX_USER_SEATS) return false;
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    sync_sdl_gamepads_into_router_locked(g);

    TkSeatSnapshot snap{};
    if (tk_input_get_seat_snapshot(&g.router, static_cast<uint8_t>(seat_index), &snap) &&
        snap.state == TK_SEAT_ACTIVE && snap.device_id != TK_DEVICE_ID_NONE) {
        sync_prompts_from_router_locked(g);
        return true;
    }

    TkDeviceLiveTest devs[TK_ROUTER_MAX_DEVICES]{};
    const size_t n = tk_input_list_devices(&g.router, devs, TK_ROUTER_MAX_DEVICES);
    for (size_t i = 0u; i < n; ++i) {
        if (devs[i].connected && !devs[i].suppressed_duplicate && devs[i].assigned_seat < 0) {
            const bool ok = tk_input_seat_join(
                &g.router, static_cast<uint8_t>(seat_index), devs[i].info.instance_id);
            if (ok) sync_prompts_from_router_locked(g);
            return ok;
        }
    }
    return false;
}

bool hook_seat_reset_keyboard_recovery(void *) {
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    tk_settings_init_seat_defaults(&g.settings.controls.seats[0], 0u);
    push_controls_settings_locked(g, g.settings.controls);      /* the defaults of the settings, not the router's own */
    return true;
}

bool hook_get_card_status(void *, int32_t slot_index, TkMenuCardStatus *out) {
    if (!out || slot_index < 0 || slot_index >= TK_MC_SLOT_COUNT) return false;
    std::memset(out, 0, sizeof(*out));
    out->total_blocks = TK_MC_DATA_BLOCKS;

    TkMcInspection ins{};
    bool loaded = false;
    if (tk_runtime_hooks_memcard_inspect(slot_index, &ins, &loaded)) {
        out->present = ins.file_exists || loaded;
        out->valid = (ins.state == TK_MC_VALID || ins.state == TK_MC_BLANK || ins.state == TK_MC_FULL);
        out->read_only = ins.is_read_only || (ins.state == TK_MC_READ_ONLY);
        out->corrupt = (ins.state == TK_MC_CORRUPT);
        out->used_blocks = ins.used_blocks;
        out->available_backups = ins.available_backups;
        if (out->corrupt) {
            std::snprintf(out->label, sizeof(out->label),
                          "CORRUPT (%d backup%s)",
                          out->available_backups, out->available_backups == 1 ? "" : "s");
        } else if (!out->present) {
            std::snprintf(out->label, sizeof(out->label), "Missing / Not Created");
        } else if (ins.state == TK_MC_UNFORMATTED) {
            std::snprintf(out->label, sizeof(out->label), "Unformatted (%d backups)", out->available_backups);
        } else {
            std::snprintf(out->label, sizeof(out->label),
                          "%u/%u Blocks Used%s (%d backups)",
                          out->used_blocks, out->total_blocks,
                          out->read_only ? " [Read-Only]" : "",
                          out->available_backups);
        }
        return true;
    }

    /* Fallback to psxrecomp memcard debug query when profile slots aren't bound yet. */
    const char *path = nullptr;
    uint8_t magic[2] = { 0u, 0u };
    int present = 0;
    int dirty = 0;
    if (memcard_debug_info(slot_index, &path, magic, &present, &dirty) == 0) {
        out->present = (present != 0);
        out->valid = out->present && (magic[0] == 'M' && magic[1] == 'C');
        out->corrupt = out->present && !out->valid;
        std::snprintf(out->label, sizeof(out->label), "%s",
                      out->present ? (out->valid ? "128 KiB Card Ready" : "Unformatted / Invalid")
                                   : "No Card Inserted");
        return true;
    }
    return false;
}

bool hook_card_format(void *, int32_t slot_index, bool confirmed) {
    if (!confirmed || slot_index < 0 || slot_index >= TK_MC_SLOT_COUNT) return false;
    std::vector<uint8_t> image(TK_MC_IMAGE_SIZE);
    if (tk_runtime_hooks_memcard_format(slot_index, confirmed, image.data(), image.size()) != TK_MC_OK) {
        return false;
    }
    tk_runtime_hooks_memcard_set_importing(true);
    (void)memcard_import_raw(slot_index, image.data());
    tk_runtime_hooks_memcard_set_importing(false);
    return true;
}

bool hook_card_restore_backup(void *, int32_t slot_index, bool confirmed) {
    if (!confirmed || slot_index < 0 || slot_index >= TK_MC_SLOT_COUNT) return false;
    std::vector<uint8_t> image(TK_MC_IMAGE_SIZE);
    if (tk_runtime_hooks_memcard_restore_backup(slot_index, 0, confirmed, image.data(), image.size()) != TK_MC_OK) {
        return false;
    }
    tk_runtime_hooks_memcard_set_importing(true);
    (void)memcard_import_raw(slot_index, image.data());
    tk_runtime_hooks_memcard_set_importing(false);
    return true;
}

bool hook_request_verify_reimport(void *) {
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    if (!g.data_dir.empty() &&
        !write_marker_file(join_path(g.data_dir, "reverify.flag"), "verify_reimport\n")) {
        return false;
    }
    g.verify_reimport_requested = true;
    return true;
}

bool hook_request_rebuild_cache(void *) {
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    if (!g.data_dir.empty() &&
        !write_marker_file(join_path(g.data_dir, "rebuild-cache.flag"), "rebuild_cache\n")) {
        return false;
    }
    g.rebuild_cache_requested = true;
    return true;
}

bool hook_get_perf_stats(void *, TkMenuPerfStats *out) {
    if (!out) return false;
    std::memset(out, 0, sizeof(*out));

    TkPresTelemetry tel{};
    tk_presentation_get_telemetry(&tel);

    double refresh_hz = 60.0;
    const TkWindowManager *wm = tk_menu_provider_window_manager();
    if (wm && wm->initialized) {
        const TkMonitorInfo *mon = tk_window_get_monitor(wm, wm->active_monitor_index);
        if (mon && mon->refresh_hz > 1.0f) {
            refresh_hz = static_cast<double>(mon->refresh_hz);
        }
    }

    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);

    const double fps = (tel.present_hz > 0.0) ? tel.present_hz : tel.native_hz;
    out->valid = (fps > 0.0);
    out->fps = fps;
    out->frame_time_ms = (tel.p50_ms > 0.0) ? tel.p50_ms : ((fps > 0.0) ? (1000.0 / fps) : 0.0);
    out->p95_frame_time_ms = tel.p95_ms;
    out->monitor_refresh_hz = refresh_hz;
    out->vsync_effective = tk_settings_effective_vsync(&g.settings);
    return out->valid;
}

bool hook_get_remaster_status(void *, TkMenuRemasterStatus *out) {
    if (!out) return false;
    std::memset(out, 0, sizeof(*out));

    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    ensure_remaster_hw_probed_locked(g);
    commit_pending_remaster_switch_locked(g);

    /* What lights the OpenGL picture right now; it needs no Vulkan. */
    out->active_lighting_path = g.faithful_mode || g.settings.presentation != TK_PRESENTATION_REMASTER ? TK_MENU_LIGHTING_ORIGINAL
                                : !psx_title_light_wanted()        ? TK_MENU_LIGHTING_RASTER_SHADOWS
                                : g.settings.graphics.path_tracing ? TK_MENU_LIGHTING_PATH_TRACED
                                                                   : TK_MENU_LIGHTING_HYBRID_RT;
    /* What the display could do is no help while the picture goes out through OpenGL: it has no
     * HDR output and no Reflex. The menu offers neither. */
    out->hdr_display_supported = out->hdr10_supported = out->scrgb_supported = false;
    out->low_latency_available = false;
    /* A shader or context the light renderer could not use; it says so itself. */
    const tklight::LightReport light = tklight::report();
    copy_str(out->fallback_reason, sizeof(out->fallback_reason),
             out->active_lighting_path == TK_MENU_LIGHTING_RASTER_SHADOWS ? light.reason : "");
    const tkup::State up = tkup::state(true);
    out->upscalers_known = up.known; out->dlss_available = up.dlss; out->fsr_available = up.fsr;
    copy_str(out->dlss_reason, sizeof(out->dlss_reason), up.dlss_why);
    copy_str(out->fsr_reason, sizeof(out->fsr_reason), up.fsr_why);
    out->upscaler_on = up.on; out->upscaler_starting = up.starting;
    copy_str(out->upscaler_name, sizeof(out->upscaler_name), up.name);
    copy_str(out->upscaler_reason, sizeof(out->upscaler_reason), up.why);
    out->upscaler_in_w = up.in_w; out->upscaler_in_h = up.in_h; out->upscaler_out_w = up.out_w; out->upscaler_out_h = up.out_h;
    out->faithful_mode = g.faithful_mode;
    (void)tk_gore_live_active(out->gore_reason, sizeof(out->gore_reason));
    return true;
}

/* For the pixel numbers in the menu. Drains the render queue: only asked while the menu is open. */
bool hook_get_video_info(void *, TkMenuVideoInfo *out) {
    if (!out) return false;
    std::memset(out, 0, sizeof(*out));
    GlScaleInfo scale{};
    if (!gl_renderer_scale_info(&scale)) return false;
    GpuDisplayInfo shown{};
    gpu_get_display_info(&shown);
    out->guest_w = static_cast<int32_t>(shown.width);
    out->guest_h = static_cast<int32_t>(shown.height);
    out->shown_w = out->guest_w + std::max(0, ws_nw_extra());
    out->scale_now = scale.effective;
    out->scale_max = scale.max_scale;
    out->window_w = scale.drawable_w;
    out->window_h = scale.drawable_h;
    out->scale_live = gl_renderer_internal_scale_live_capable() != 0;
    out->hd_pack = gpu_hd_textures_replacements_enabled() != 0;
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    out->scale_waits = g.scale_waits;
    out->light_waits = g.standing && g.light_gone && psx_title_light_wanted() != 0;
    out->picture_waits = out->light_waits && g.light_before;
    return true;
}

void hook_request_present(void *) {
    GlScaleInfo scale{};
    if (!gl_renderer_scale_info(&scale)) return;
    /* Scan lines set to what they are: nothing changes, and the next two presents are not left out. */
    float strength = 0.0f;
    const int on = gl_renderer_get_scanlines(&strength);
    gl_renderer_set_scanlines(on, strength);
}

void hook_on_quick_switch_presentation(void *, TkPresentationChoice new_presentation) {
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    ensure_remaster_hw_probed_locked(g);
    g.settings.presentation =
        (new_presentation == TK_PRESENTATION_REMASTER)
            ? TK_PRESENTATION_REMASTER
            : TK_PRESENTATION_ORIGINAL;
    const tk_remaster_c::TkPresentationMode target =
        g.faithful_mode ? tk_remaster_c::TK_PRESENTATION_ORIGINAL
                        : to_remaster_presentation(g.settings.presentation);
    const bool want_pt =
        (!g.faithful_mode &&
         g.settings.presentation == TK_PRESENTATION_REMASTER &&
         g.settings.graphics.path_tracing);
    push_gore_mode_locked(g);
    tk_remaster_c::tk_remaster_set_path_tracing_enabled(want_pt);
    (void)tk_remaster_c::tk_remaster_request_switch(target);
    commit_pending_remaster_switch_locked(g);
    push_graphics_locked(g, /*push_internal_scale=*/true);
}

void populate_menu_hooks_locked(GlueState &g, TkMenuRuntimeHooks *out) {
    if (!out) return;
    std::memset(out, 0, sizeof(*out));
    out->user_data = nullptr;
    out->is_cd_load_busy = hook_is_cd_load_busy;
    out->is_memcard_write_busy = hook_is_memcard_write_busy;
    out->on_pause_audio_fade = hook_on_pause_audio_fade;
    out->on_menu_over_game = hook_on_menu_over_game;
    out->on_zero_all_rumble = hook_on_zero_all_rumble;
    out->on_key_used = hook_on_key_used;
    out->on_focus_mute = hook_on_focus_mute;
    out->title_mixes_audio = true;
    out->settings_file_path = g.settings_path.empty() ? nullptr : g.settings_path.c_str();
    out->context = TK_CONTEXT_RUNTIME_GAME;
    out->max_gpu_internal_scale = 8;
    out->on_settings_applied = hook_on_settings_applied;
    out->on_audio_output_changed = hook_on_audio_output_changed;
    out->on_motion_changed = hook_on_motion_changed;
    out->on_controls_changed = hook_on_controls_changed;
    out->on_interface_changed = hook_on_interface_changed;
    out->get_seat_status = hook_get_seat_status;
    out->seat_identify = hook_seat_identify;
    out->seat_join = hook_seat_join;
    out->seat_swap = hook_seat_swap;
    out->seat_remove = hook_seat_remove;
    out->seat_reconnect = hook_seat_reconnect;
    out->seat_reset_keyboard_recovery = hook_seat_reset_keyboard_recovery;
    out->get_pad_layout = [](void *, uint32_t seat, TkPadLayout *l) { return tk_pad_layout_get(seat, l); };
    out->set_pad_layout = [](void *, uint32_t seat, int kind) { return tk_pad_layout_set(seat, kind); };
    out->pad_layout_news = [](void *, int32_t *told, char *text, size_t cap) { return tk_pad_layout_tick(told, text, cap); };
    out->get_card_status = hook_get_card_status;
    out->card_format = hook_card_format;
    out->card_restore_backup = hook_card_restore_backup;
    out->request_verify_reimport = hook_request_verify_reimport;
    out->request_rebuild_cache = hook_request_rebuild_cache;
    out->get_perf_stats = hook_get_perf_stats;
    out->get_remaster_status = hook_get_remaster_status;
    out->on_quick_switch_presentation = hook_on_quick_switch_presentation;
    out->get_video_info = hook_get_video_info;
    out->request_present = hook_request_present;
    out->picture_unsettled = [](void *) { return tkup::unsettled(); };
}

void bind_profile_memcards_locked(GlueState &g) {
    if (g.data_dir.empty()) return;
    const std::string profiles_dir = join_path(g.data_dir, "profiles");
    const std::string cache_dir = join_path(g.data_dir, "cache");
    const std::string savestates_dir = join_path(g.data_dir, "savestates");
    const char *prof = g.profile_name.empty() ? "default" : g.profile_name.c_str();
    const TkMcResult res = tk_runtime_hooks_memcard_bind(
        profiles_dir.c_str(),
        prof,
        TK_GLUE_ACTIVE_REVISION_KEY,
        cache_dir.c_str(),
        savestates_dir.c_str());
    g.memcards_bound = (res == TK_MC_OK);
}

/* ---- psxrecomp Mod Plugin Lifecycle Callbacks ---- */

void tk_glue_on_activate(void) {
    (void)tk_title_glue_bootstrap();
#if defined(TK_GLUE_HAS_WINDOW_FULLSCREEN)
    /* Keep tk_window_cursor as the single authority for OS cursor visibility
     * across fullscreen / borderless transitions in full runtime mode. */
    psx_window_fullscreen_set_external_cursor_policy(1);
#endif
    GlueState &g = glue();
    TkMenuRuntimeHooks hooks_copy{};
    {
        std::lock_guard<std::mutex> lk(g.mu);
        (void)load_gamepad_db_locked(g, nullptr);
        sync_sdl_gamepads_into_router_locked(g);
        bind_profile_memcards_locked(g);
        apply_all_settings_locked(g, g.settings, /*from_menu_hook=*/false, /*explicit_apply=*/false);
        populate_menu_hooks_locked(g, &g.menu_hooks);
        hooks_copy = g.menu_hooks;
        g.menu_hooks_installed = true;
    }
    tk_menu_provider_set_hooks(&hooks_copy);
    tk_fast_load_on_activate();
}

void tk_glue_on_session_reset(void) {
    tk_match_profile_apply();
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    for (uint8_t s = 0u; s < TK_MAX_USER_SEATS; ++s) {
        (void)tk_input_set_seat_rumble(&g.router, s, 0u, 0u);
    }
    g.vblank_sync_count = 0u;
    g.last_seen_audio_vblank = 0u;
    g.last_seen_runtime_vblank = 0u;
    g.last_vblank_scene = TK_SCENE_UNKNOWN;
    g.remaster_scene_epoch = 1u;
    g.remaster_match_epoch = 1u;
    g.last_remaster_overlay_gen = 0u;
    g.last_pres_dropped_samples = 0u;
    g.last_stage_id = -1;
    g.standing = false;
    g.scale_waits = false;
    g.light_gone = false;
    g.light_before = false;
    g.standing_scale = 0;
    /* Re-apply live graphics/Next-Gen shader state on session start (never tear
     * down the active Remaster chain during normal disc/session startup!). */
    tk_nextgen_gfx_apply_settings(&g.settings, g.faithful_mode, /*push_internal_scale=*/false);
    tk_fast_load_on_session_reset();
    tk_gore_live_on_session_reset();
    tk_hud_leave();
    tk_words_leave();
}

void tk_glue_on_savestate_loaded(void) {
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    tk_fast_load_on_savestate_loaded();
    const TkSceneClassification cls = tk_ws_get_last_scene_classification();
    if (cls.primary_scene != TK_SCENE_UNKNOWN) {
        tk_prompt_vram_set_active_scene(cls.primary_scene);
    }
    tk_nextgen_gfx_apply_settings(&g.settings, g.faithful_mode, /*push_internal_scale=*/false);
    sync_prompts_from_router_locked(g);
    tk_frame_forget();
    tk_gore_live_on_savestate_loaded();
    tk_hud_leave();
    tk_words_leave();
}

/* Program identity first, then the scene, then everything that reads them. */
void tk_glue_on_state_restored(void) {
    static const char *const k_order[] = {
        TK_PLUGIN_ID_RUNTIME_HOOKS, TK_WS_PLUGIN_ID, "tk.warning", TK_PLUGIN_ID_PROMPT_VRAM,
        TK_PLUGIN_ID_AUDIO, TK_REMASTER_PLUGIN_ID, TK_PRES_PLUGIN_ID, TK_PLUGIN_ID_TITLE_GLUE,
    };
    for (const char *id : k_order) psx_mod_invoke_savestate_plugin(id);
}

int tk_glue_status_cmd(const char *args, char *reply, int cap) {
    (void)args;
    if (!reply || cap <= 0) return -1;
    (void)tk_title_glue_format_status_json(reply, static_cast<size_t>(cap), nullptr);
    reply[cap - 1] = '\0';
    return 0;
}

}  // namespace

#if defined(TK_GLUE_HAS_SDL3)
bool psx_title_local_buttons(unsigned seat, SDL_Gamepad *const pads[4],
                             const uint8_t *keys, int key_count,
                             uint32_t claimed_p1_buttons, uint16_t *out) {
    if (seat >= TK_MAX_USER_SEATS || !pads || !out) return false;
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    if (!g.initialized) return false;

    auto &router = g.router;
    const auto index = static_cast<uint8_t>(seat);
    const auto port = g.local_ports[seat];
    SDL_Gamepad *pad = pads[port];
    const uint32_t id = pad ? SDL_GetGamepadID(pad) : TK_DEVICE_ID_NONE;
    const auto &config = router.seats[index];
    const auto previous_source = config.last_active_source;
    const bool changed = config.device_id != id;
    if (changed) {
        sync_sdl_gamepads_into_router_locked(g);
        if (config.device_id != id) {
            if (config.device_id != TK_DEVICE_ID_NONE) tk_input_seat_remove(&router, index);
            if (id != TK_DEVICE_ID_NONE) (void)tk_input_seat_join(&router, index, id);
        }
    }
    // The frontend already routed each physical device. Never merge P2-P4
    // onto a keyboard-only P1 through the router's first-boot fallback.
    if (router.any_pad_navigates) tk_input_set_any_pad_navigates(&router, false);
    uint32_t buttons = 0;
    int16_t axes[TK_PAD_AXIS_COUNT]{};
    if (pad && id && config.device_id == id) {
        for (int b = 0; b < TK_PAD_BTN_COUNT; ++b)
            if (SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(b)))
                buttons |= TK_PAD_BTN_BIT(b);
        if (port == 0) buttons &= ~claimed_p1_buttons;
        for (int a = 0; a < TK_PAD_AXIS_COUNT; ++a)
            axes[a] = SDL_GetGamepadAxis(pad, static_cast<SDL_GamepadAxis>(a));
    }
    *out = tk_input_poll_seat(&router, index, keys, key_count, buttons, axes);
    const int port_now = tk_match_local_port(), played = port_now >= 0 && port_now < TK_MAX_USER_SEATS ? port_now : 0;
    const bool moved = g.prompt_port != played;
    g.prompt_port = played;
    if (changed || moved || previous_source != config.last_active_source) sync_prompts_from_router_locked(g);
    return true;
}
#endif

#if defined(TK_GLUE_HAS_SDL3)
bool psx_title_local_keyboard(unsigned seat) {
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    return g.initialized && tk_settings_seat_keyboard(&g.settings.controls, seat);
}

void psx_title_local_rumble(unsigned seat, unsigned *port, float *strength) {
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    if (!g.initialized || seat >= TK_MAX_USER_SEATS) return;
    *port = g.local_ports[seat];
    *strength = static_cast<float>(std::clamp<int>(g.settings.controls.seats[seat].rumble_strength, 0, 100)) / 100.0f;
}
#endif

/* ============================================================================
 * Public C API
 * ============================================================================ */

extern "C" {

int tk_title_glue_load_gamepad_db(const char *opt_explicit_path) {
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    return load_gamepad_db_locked(g, opt_explicit_path);
}

bool tk_title_glue_reload_settings(const char *opt_settings_path, bool safe_start) {
    GlueState &g = glue();
    TkMenuRuntimeHooks hooks_copy{};
    bool loaded_ok = false;

    {
        std::lock_guard<std::mutex> lk(g.mu);

        const std::string env_data = get_env_str("TK_DATA_DIR");
        if (!env_data.empty()) g.data_dir = env_data;

        const std::string env_profile = get_env_str("TK_PROFILE");
        if (!env_profile.empty()) g.profile_name = env_profile;

        std::string resolved;
        if (opt_settings_path && opt_settings_path[0]) {
            resolved = opt_settings_path;
        } else {
            const std::string env_path = get_env_str("TK_SETTINGS_PATH");
            if (!env_path.empty()) {
                resolved = env_path;
            } else if (!g.data_dir.empty()) {
                resolved = join_path(
                    join_path(join_path(g.data_dir, "profiles"), g.profile_name),
                    "settings.toml");
            }
        }
        g.settings_path = resolved;

        TkSettings next{};
        tk_settings_init_defaults(&next);
        copy_str(next.system.profile_name, sizeof(next.system.profile_name), g.profile_name.c_str());

        if (!resolved.empty()) {
            TkSettingsIoResult io_res{};
            if (tk_settings_load(resolved.c_str(), &next, &io_res)) {
                loaded_ok = (io_res.load_status == TK_SETTINGS_LOAD_OK ||
                             io_res.load_status == TK_SETTINGS_LOAD_MIGRATED ||
                             io_res.load_status == TK_SETTINGS_LOAD_RECOVERED_BACKUP ||
                             io_res.load_status == TK_SETTINGS_LOAD_FUTURE_VERSION);
            }
        }

        const bool effective_safe = safe_start || env_is_truthy("TK_SAFE_START");
        bool env_aspect_set = false;
        g.safe_start = effective_safe;
        if (effective_safe) {
            tk_settings_apply_safe_start(&next);
        } else {
            /* Respect host-provided launch window/monitor/aspect overrides when not in safe-start. */
            const std::string env_mon = get_env_str("TK_MONITOR_INDEX");
            if (!env_mon.empty()) {
                char *end = nullptr;
                long idx = std::strtol(env_mon.c_str(), &end, 10);
                if (end && end != env_mon.c_str() && idx >= 0 && idx <= 15) {
                    next.display.monitor_index = static_cast<int32_t>(idx);
                }
            }
            const std::string env_wmode = get_env_str("TK_WINDOW_MODE");
            if (iequals_ascii(env_wmode.c_str(), "borderless")) {
                next.display.window_mode = TK_WINDOW_BORDERLESS;
            } else if (iequals_ascii(env_wmode.c_str(), "windowed")) {
                next.display.window_mode = TK_WINDOW_WINDOWED;
            }
            const std::string env_aspect = get_env_str("TK_ASPECT_RATIO");
            if (!env_aspect.empty()) {
                TkAspectMode env_am = TK_SETTINGS_DEFAULT_ASPECT_MODE;
                if (tk_aspect_mode_from_token(env_aspect.c_str(), &env_am)) {
                    next.display.aspect_mode = env_am;
                    env_aspect_set = true;
                }
            }
            const std::string env_pres = get_env_str("TK_PRESENTATION");
            if (!env_pres.empty()) {
                TkPresentationChoice env_p = TK_PRESENTATION_ORIGINAL;
                if (tk_presentation_from_token(env_pres.c_str(), &env_p)) {
                    next.presentation = env_p;
                }
            }
        }

        g.settings_loaded_from_disk = loaded_ok;
        apply_all_settings_locked(g, next, /*from_menu_hook=*/false, /*explicit_apply=*/env_aspect_set);
        populate_menu_hooks_locked(g, &g.menu_hooks);
        hooks_copy = g.menu_hooks;
        g.menu_hooks_installed = true;
    }

    tk_menu_provider_set_hooks(&hooks_copy);
    return true;
}

void tk_title_glue_apply_settings(const TkSettings *settings) {
    if (!settings) return;
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    apply_all_settings_locked(g, *settings, /*from_menu_hook=*/false, /*explicit_apply=*/true);
}

void tk_title_glue_set_faithful_mode(bool faithful) {
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    g.faithful_mode = faithful;
    push_widescreen_and_hud_locked(g, g.settings.display, g.settings.ui, /*push_aspect=*/true);
    push_motion_settings_locked(g, g.settings.motion);
    push_remaster_settings_locked(g, /*push_aspect=*/true);
    tk_nextgen_gfx_apply_settings(&g.settings, g.faithful_mode, /*push_internal_scale=*/true);
    tk_fast_load_set_faithful_mode(g.faithful_mode);
}

bool tk_title_glue_is_faithful_mode(void) {
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    return g.faithful_mode;
}

void tk_title_glue_on_vblank(void) {
    GlueState &g = glue();
    std::unique_lock<std::mutex> lk(g.mu);
    if (!g.initialized) return;

    const auto now = std::chrono::steady_clock::now();

    /* 1. Advance seat identify rumble timers (~16.67 ms per NTSC VBlank). */
    tk_input_tick_ms(&g.router, 17u);

    /* 2. Forward VBlank tick to tk_audio_plugin (updating track, lba, xa_active,
     *    and guest_frames), guarded against double-ticking if mod_runtime_on_vblank
     *    already advanced it on this VBlank. */
    TkAudioPluginTelemetry atel{};
    tk_audio_plugin_get_telemetry(&atel);
    if (atel.vblank_count < g.last_seen_audio_vblank) {
        g.last_seen_audio_vblank = atel.vblank_count;
    }
    if (atel.vblank_count == g.last_seen_audio_vblank) {
        tk_audio_plugin_on_vblank();
        g.last_seen_audio_vblank = atel.vblank_count + 1u;
    } else {
        g.last_seen_audio_vblank = atel.vblank_count;
    }

    /* 3. Forward VBlank tick to tk_runtime_hooks (updating tk_coverage vblanks &
     *    overlay slot watch), likewise guarded against double-ticking. */
    tk_fast_load_on_vblank();
    TkRuntimeCoverageSnapshot cov{};
    tk_runtime_hooks_get_coverage(&cov);
    if (cov.vblank_count < g.last_seen_runtime_vblank) {
        g.last_seen_runtime_vblank = cov.vblank_count;
    }
    if (cov.vblank_count == g.last_seen_runtime_vblank) {
        /* Saves may open the menu from here, and its hooks take g.mu. */
        lk.unlock();
        tk_runtime_hooks_on_vblank();
        lk.lock();
        g.last_seen_runtime_vblank = cov.vblank_count + 1u;
        tk_runtime_hooks_get_coverage(&cov);
    } else {
        g.last_seen_runtime_vblank = cov.vblank_count;
    }

    /* 4. Forward live widescreen scene classification to prompt VRAM plugin so
     *    hash-guarded WARNING / CONTROL / SPR prompt checks stay in sync, and
     *    track scene/match epochs for Remaster orchestration. */
    const TkSceneClassification cls = tk_ws_get_last_scene_classification();
    if (cls.primary_scene != TK_SCENE_UNKNOWN &&
        tk_prompt_vram_get_active_scene() != cls.primary_scene) {
        tk_prompt_vram_set_active_scene(cls.primary_scene);
    }

    bool scene_changed = false;
    if (cls.primary_scene != TK_SCENE_UNKNOWN &&
        cls.primary_scene != g.last_vblank_scene) {
        if (g.last_vblank_scene != TK_SCENE_UNKNOWN) {
            ++g.remaster_scene_epoch;
            scene_changed = true;
        }
        g.last_vblank_scene = cls.primary_scene;
    }

    /* The game's own round reset is the only new round; returning from pause or
     * re-entering the scene is not. */
    const uint32_t round_serial = tk_gore_live_round_serial();
    if (round_serial != g.last_round_serial) {
        g.last_round_serial = round_serial;
        ++g.remaster_match_epoch;
        tk_remaster_c::tk_remaster_begin_round(g.remaster_match_epoch, tk_remaster_c::TK_BLOOD_RESET_ROUND_START);
    }

    /* Sync newly loaded GAME.EXE overlay identity (PRACTICE / K*.BIN) into Remaster. */
    if (cov.active_overlay_program != TK_IMG_NONE &&
        cov.active_overlay_generation != 0u &&
        cov.active_overlay_generation != g.last_remaster_overlay_gen) {
        const char *ovl_name = overlay_name_from_program_id(cov.active_overlay_program);
        const char *ovl_sha = cov.active_overlay_sha256[0] ? cov.active_overlay_sha256 : nullptr;
        if (ovl_name || ovl_sha) {
            (void)tk_remaster_c::tk_remaster_notify_overlay_load(
                ovl_name, ovl_sha, TK_OVERLAY_SLOT_VA, cov.active_overlay_size, nullptr);
        }
        g.last_remaster_overlay_gen = cov.active_overlay_generation;
    }

    /* 5. Keep tk_remaster_plugin's active aspect_mode aligned with live display
     *    settings / TK_ASPECT_RATIO / tk_widescreen_plugin selection. */
    tk_remaster_c::TkRemasterStatusSnapshot rem_st{};
    tk_remaster_c::tk_remaster_get_status(&rem_st);
    const TkAspectMode live_aspect = g.faithful_mode
        ? TK_ASPECT_4_3
        : tk_ws_aspect_to_settings_mode(tk_ws_get_aspect_selection());
    const tk_remaster_c::TkRemasterAspectMode desired_rem_aspect =
        to_remaster_aspect(live_aspect);
    if (rem_st.aspect_mode != desired_rem_aspect) {
        (void)tk_remaster_c::tk_remaster_set_aspect_mode(desired_rem_aspect);
    }

    /* 5b. Live per-arena lighting / atmosphere / finisher sync for Next-Gen GPU shader. */
    {
        const uint32_t ipc_magic = psx_mod_read_word(0x800BE6E8u);
        const int32_t game_mode = static_cast<int32_t>(psx_mod_read_word(TK_WS_HANDOFF_MODE_ADDR));
        /* The arena that is loaded (4..15 without 7; 12 = Homicide Avenue) is GAME.EXE's own
         * word 0x8009F76C. The front end's g_ipc_params + 0x38 (0x800BE720) is only the first
         * one: from the second Arcade match on it is wrong. Else +0x14 (0x800BE6FC). */
        int32_t raw_stage = 0;
        if (ipc_magic == 0xDEAFFADEu) {
            const int32_t ipc_stage = static_cast<int32_t>(psx_mod_read_word(0x8009F76Cu));
            if (ipc_stage >= 4 && ipc_stage <= 15 && ipc_stage != 7) {
                raw_stage = ipc_stage;
            }
        }
        if (raw_stage == 0) {
            const int32_t sub_stage = static_cast<int32_t>(psx_mod_read_word(TK_WS_HANDOFF_SUB_FLAG_ADDR));
            if (sub_stage >= 4 && sub_stage <= 15 && sub_stage != 7) {
                raw_stage = sub_stage;
            }
        }
        /* The slot is filled as soon as a meter is full; the finisher itself
         * has its own flag. */
        const int32_t killer_slot = psx_mod_read_word(TK_WS_FINISHER_ACTIVE_ADDR) != 0u
            ? static_cast<int32_t>(psx_mod_read_word(TK_WS_KILL_P1_SLOT_ADDR)) : -1;
        const bool in_arena = (cls.primary_scene == TK_SCENE_FIGHT_3D ||
                               cls.primary_scene == TK_SCENE_FIGHT_FINISHER ||
                               cls.primary_scene == TK_SCENE_ATTRACT_DEMO ||
                               cls.primary_scene == TK_SCENE_PRACTICE ||
                               cls.primary_scene == TK_SCENE_PAUSE_OVERLAY);
        const int32_t effective_stage = in_arena ? raw_stage : 0;
        g.last_stage_id = effective_stage;
        tk_nextgen_gfx_on_vblank(&g.settings, g.faithful_mode,
                                 effective_stage, game_mode, killer_slot);
    }

    /* 6. Tick tk_remaster_orchestrate_frame() once per rendered VBlank (commits
     *    pending presentation switches atomically and records honest steady_clock
     *    measured frame telemetry when running in Remaster mode). */
    const uint64_t next_vblank = g.vblank_sync_count + 1u;
    tk_remaster_c::TkRemasterFrameInput fin{};
    fin.boundary.frame_serial = ++g.remaster_frame_serial;
    fin.boundary.guest_vblank = next_vblank;
    fin.boundary.match_epoch = g.remaster_match_epoch;
    fin.boundary.scene_epoch = g.remaster_scene_epoch;
    fin.boundary.frame_complete = true;
    fin.boundary.guest_state_sealed = true;
    fin.sampled_guest_time_ns = next_vblank * 16666667ull;
    fin.host_now_ns = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count());
    fin.next_guest_deadline_ns = fin.host_now_ns + 16666667ull;
    fin.hit_stop_or_paused = (cls.primary_scene == TK_SCENE_PAUSE_OVERLAY) ||
                             g.router.menu_open;
    fin.camera_cut = scene_changed;
    fin.cut_epoch = g.remaster_scene_epoch;

    if (rem_st.presentation == tk_remaster_c::TK_PRESENTATION_REMASTER) {
        TkPresTelemetry ptel{};
        tk_presentation_get_telemetry(&ptel);

        // Polling can outrun the asynchronous queries. Never repeat a sample
        // or substitute budget shares for an unmeasured frame.
        const auto light = tklight::report();
        if (light.ready && light.drawn && light.sample && light.sample != g.last_light_sample) {
            g.last_light_sample = light.sample;
            fin.has_pass_timings = true;
            auto &p = fin.pass_timings;
            for (int i = 0; i < light.stages; ++i) {
                const auto &stage = light.stage[i];
                const auto is = [&](const char *name) { return !std::strcmp(stage.name, name); };
                if (is("seen") || is("set") || is("room") || is("bodies") || is("tree") || is("lamps") || is("send"))
                    p.capture_skin_as_ms += stage.last;
                else if (is("arena") || is("fighters") || is("mend") || is("down"))
                    p.primary_gbuf_ms += stage.last;
                else if (is("history") || is("smooth") || is("steady"))
                    p.denoise_ms += stage.last;
                else if (is("guts") || is("gore") || is("air") || is("spray") || is("tiles"))
                    p.atmo_blood_ms += stage.last;
                else if (is("cards") || is("glow") || is("film"))
                    p.final_ui_ms += stage.last;
                else
                    p.transport_ms += stage.last;
            }
        }

        if (ptel.dropped_samples < g.last_pres_dropped_samples) {
            g.last_pres_dropped_samples = ptel.dropped_samples;
        }
        if (fin.has_pass_timings && ptel.dropped_samples > g.last_pres_dropped_samples) {
            const uint64_t delta = ptel.dropped_samples - g.last_pres_dropped_samples;
            fin.pass_timings.dropped_extra_frames =
                (delta > UINT32_MAX) ? UINT32_MAX : static_cast<uint32_t>(delta);
            g.last_pres_dropped_samples = ptel.dropped_samples;
        }

        if (ptel.last_triangle_count > 0u || ptel.last_discrete_2d_count > 0u) {
            fin.has_pool_snapshot = true;
            fin.pools.active_faces = ptel.last_triangle_count;
            fin.pools.active_2d = ptel.last_discrete_2d_count;
        }
    }

    tk_remaster_c::TkRemasterFrameResult fres{};
    (void)tk_remaster_c::tk_remaster_orchestrate_frame(&fin, &fres);

    g.vblank_sync_count = next_vblank;
    /* the texture pack comes and goes with its own switch, after the settings were read */
    if (const int pack = gpu_hd_textures_replacements_enabled(); pack != g.pack_seen) { g.pack_seen = pack; push_gore_mode_locked(g); }
}

float tk_hud_user_scale(void) { return g_hud_user_scale.load(std::memory_order_relaxed); }

void tk_title_glue_fill_menu_hooks(TkMenuRuntimeHooks *out_hooks) {
    if (!out_hooks) return;
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    populate_menu_hooks_locked(g, out_hooks);
}

bool tk_title_glue_bootstrap(void) {
    GlueState &g = glue();
    {
        std::lock_guard<std::mutex> lk(g.mu);
        if (g.initialized) {
            return true;
        }
        g.data_dir = get_env_str("TK_DATA_DIR");
        const std::string env_prof = get_env_str("TK_PROFILE");
        g.profile_name = env_prof.empty() ? "default" : env_prof;

        /* 1. Load SDL_GameControllerDB BEFORE gamepad enumeration (Plan 02 & 06). */
        (void)load_gamepad_db_locked(g, nullptr);

#if defined(TK_GLUE_HAS_WINDOW_FULLSCREEN)
        /* Hand OS cursor visibility authority to tk_window_cursor across
         * borderless / exclusive fullscreen transitions in full runtime mode. */
        psx_window_fullscreen_set_external_cursor_policy(1);
#endif

        /* 2. Initialize 4-seat input router & attach hotkey chord detector + rumble sink. */
        tk_input_router_init(&g.router);
        /* The engine has given every seat its pad by then: a second opinion here would silence the seat. */
        tk_input_set_steam_policy(&g.router, TK_STEAM_DUP_ALLOW_ALL);
        for (uint8_t i = 0; i < TK_MAX_USER_SEATS; ++i) g.local_ports[i] = i;
        tk_input_router_attach_hotkey(&g.router, tk_menu_provider_hotkey());
        tk_input_router_set_rumble_callback(&g.router, sdl_rumble_sink, nullptr);

        /* 3. Ensure core plugins are initialized before applying settings. */
        (void)tk_audio_plugin_init();
        (void)tk_prompt_vram_init();
        (void)tk_runtime_hooks_init();
        (void)tk_fast_load_init();

        /* 4. Bind isolated profile memory cards if TK_DATA_DIR is provided. */
        bind_profile_memcards_locked(g);

        g.initialized = true;
    }

    /* 5. Ensure Thrill Kill's PsxMenuProvider is registered before overlay setup. */
    (void)tk_menu_provider_register();

    /* 6. Load settings (respecting TK_SETTINGS_PATH & TK_SAFE_START) and wire hooks. */
    (void)tk_title_glue_reload_settings(nullptr, false);
    return true;
}

void tk_title_glue_reset_for_test(void) {
    GlueState &g = glue();
    {
        std::lock_guard<std::mutex> lk(g.mu);
        g.initialized = false;
        g.safe_start = false;
        g.faithful_mode = false;
        g.gamepad_db_loaded = false;
        g.gamepad_db_added = 0;
        g.gamepad_db_path.clear();
        g.settings_path.clear();
        g.profile_name = "default";
        g.data_dir.clear();
        g.settings_loaded_from_disk = false;
        g.memcards_bound = false;
        g.settings_apply_count = 0u;
        g.vblank_sync_count = 0u;
        g.last_seen_audio_vblank = 0u;
        g.last_seen_runtime_vblank = 0u;
        g.last_vblank_scene = TK_SCENE_UNKNOWN;
        g.remaster_frame_serial = 0u;
        g.remaster_scene_epoch = 1u;
        g.remaster_match_epoch = 1u;
        g.last_remaster_overlay_gen = 0u;
        g.last_pres_dropped_samples = 0u;
        g.remaster_hw_probed = false;
        g.last_stage_id = -1;
        g.standing = g.scale_waits = g.light_gone = g.light_before = false;
        g.standing_scale = 0;
        for (uint8_t i = 0u; i < 4u; ++i) g.local_ports[i] = i;
        g.pack_seen = 0u;
        g.prompt_port = 0u;
        g.last_round_serial = tk_gore_live_round_serial();
        g.verify_reimport_requested = false;
        g.rebuild_cache_requested = false;
        tk_settings_init_defaults(&g.settings);
        tk_input_router_init(&g.router);
        std::memset(&g.menu_hooks, 0, sizeof(g.menu_hooks));
        g.menu_hooks_installed = false;
    }
    tk_menu_provider_set_hooks(nullptr);
    tk_ws_set_faithful_mode(false);
    tk_ws_set_hud_inset_norm(0.0);
    tk_mod_set_faithful_mode(false);
    tk_nextgen_gfx_reset();
    tk_fast_load_reset_for_test();
}

const char *tk_title_glue_revision_key(void) {
    return TK_GLUE_ACTIVE_REVISION_KEY;
}

TkInputRouter *tk_title_glue_input_router(void) {
    return &glue().router;
}

const TkSettings *tk_title_glue_settings(void) {
    return &glue().settings;
}

void tk_title_glue_get_status(TkTitleGlueStatus *out_status) {
    if (!out_status) return;
    std::memset(out_status, 0, sizeof(*out_status));
    GlueState &g = glue();
    std::lock_guard<std::mutex> lk(g.mu);
    out_status->initialized = g.initialized;
    out_status->safe_start_active = g.safe_start;
    out_status->faithful_mode = g.faithful_mode;
    out_status->gamepad_db_loaded = g.gamepad_db_loaded;
    out_status->gamepad_db_mappings_added = g.gamepad_db_added;
    copy_str(out_status->gamepad_db_path, sizeof(out_status->gamepad_db_path), g.gamepad_db_path.c_str());
    copy_str(out_status->settings_path, sizeof(out_status->settings_path), g.settings_path.c_str());
    copy_str(out_status->profile_name, sizeof(out_status->profile_name), g.profile_name.c_str());
    copy_str(out_status->data_dir, sizeof(out_status->data_dir), g.data_dir.c_str());
    out_status->settings_loaded_from_disk = g.settings_loaded_from_disk;
    out_status->memcards_bound = g.memcards_bound;
    out_status->settings_apply_count = g.settings_apply_count;
    out_status->vblank_sync_count = g.vblank_sync_count;
    out_status->verify_reimport_requested = g.verify_reimport_requested;
    out_status->rebuild_cache_requested = g.rebuild_cache_requested;
}

bool tk_title_glue_format_status_json(char *buf, size_t buf_cap, size_t *out_len) {
    TkTitleGlueStatus st{};
    tk_title_glue_get_status(&st);

    const int n = std::snprintf(
        buf, buf_cap,
        "{"
        "\"revision_key\":\"%s\","
        "\"initialized\":%s,"
        "\"safe_start\":%s,"
        "\"faithful_mode\":%s,"
        "\"gamepad_db_loaded\":%s,"
        "\"gamepad_db_mappings_added\":%d,"
        "\"settings_loaded_from_disk\":%s,"
        "\"memcards_bound\":%s,"
        "\"settings_apply_count\":%llu,"
        "\"vblank_sync_count\":%llu,"
        "\"verify_reimport_requested\":%s,"
        "\"rebuild_cache_requested\":%s"
        "}",
        TK_GLUE_ACTIVE_REVISION_KEY,
        st.initialized ? "true" : "false",
        st.safe_start_active ? "true" : "false",
        st.faithful_mode ? "true" : "false",
        st.gamepad_db_loaded ? "true" : "false",
        static_cast<int>(st.gamepad_db_mappings_added),
        st.settings_loaded_from_disk ? "true" : "false",
        st.memcards_bound ? "true" : "false",
        static_cast<unsigned long long>(st.settings_apply_count),
        static_cast<unsigned long long>(st.vblank_sync_count),
        st.verify_reimport_requested ? "true" : "false",
        st.rebuild_cache_requested ? "true" : "false");

    if (n < 0) return false;
    if (out_len) *out_len = static_cast<size_t>(n);
    return buf && buf_cap > static_cast<size_t>(n);
}

}  // extern "C"

/* ============================================================================
 * Self-Registering PSX_MOD_CONSTRUCTOR Entry Point
 * ============================================================================ */

#ifdef _WIN32
/* Pinned to the taskbar, Windows starts this program by itself: no data folder, no settings, no saves. The launcher
 * three folders up (data/builds/<key>/) knows them all and starts the game with them. */
static void tk_glue_hand_over_to_launcher(void) {
    if (GetEnvironmentVariableW(L"TK_DATA_DIR", nullptr, 0) || __argc > 1) return;
    std::error_code ec;
    wchar_t self[4096];
    const DWORD n = GetModuleFileNameW(nullptr, self, 4096);
    if (n == 0 || n >= 4096 || _wcsicmp(std::filesystem::path(self).filename().c_str(), L"ThrillKillRuntime.exe") != 0) return;
    const std::filesystem::path root = std::filesystem::path(self).parent_path().parent_path().parent_path().parent_path();
    const std::filesystem::path launcher = root / L"ThrillKill.exe";
    if (!std::filesystem::is_regular_file(root / L"data" / L"active_manifest.json", ec) ||
        !std::filesystem::is_regular_file(launcher, ec)) return;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(launcher.c_str(), nullptr, nullptr, nullptr, FALSE, 0, nullptr, root.c_str(), &si, &pi)) return;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    ExitProcess(0);
}
#endif

PSX_MOD_CONSTRUCTOR(tk_title_glue_init) {
#ifdef _WIN32
    tk_glue_hand_over_to_launcher();
#endif
    (void)tk_title_glue_bootstrap();
    (void)psx_mod_register_activation_plugin(TK_PLUGIN_ID_TITLE_GLUE, tk_glue_on_activate);
    (void)psx_mod_register_session_reset_plugin(TK_PLUGIN_ID_TITLE_GLUE, tk_glue_on_session_reset);
    (void)psx_mod_register_vblank_plugin(TK_PLUGIN_ID_TITLE_GLUE, tk_title_glue_on_vblank);
    (void)psx_mod_register_savestate_plugin(TK_PLUGIN_ID_TITLE_GLUE, tk_glue_on_savestate_loaded);
    psx_mod_set_title_savestate_callback(tk_glue_on_state_restored);
    (void)psx_mod_register_command(TK_CMD_TITLE_GLUE_STATUS, tk_glue_status_cmd);
}
