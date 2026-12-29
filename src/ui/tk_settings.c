#include "tk_settings.h"

#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* Ensure all enum types stored in TkSettings have standard 32-bit int width. */
_Static_assert(sizeof(TkPresentationChoice) == sizeof(int32_t), "TkPresentationChoice must be 32-bit");
_Static_assert(sizeof(TkWindowMode)    == sizeof(int32_t), "TkWindowMode must be 32-bit");
_Static_assert(sizeof(TkAspectMode)    == sizeof(int32_t), "TkAspectMode must be 32-bit");
_Static_assert(sizeof(TkHudSafeWidth)  == sizeof(int32_t), "TkHudSafeWidth must be 32-bit");
_Static_assert(sizeof(TkHdrMode)       == sizeof(int32_t), "TkHdrMode must be 32-bit");
_Static_assert(sizeof(TkMotionMode)    == sizeof(int32_t), "TkMotionMode must be 32-bit");
_Static_assert(sizeof(TkFramePacing)   == sizeof(int32_t), "TkFramePacing must be 32-bit");
_Static_assert(sizeof(TkReflexMode)    == sizeof(int32_t), "TkReflexMode must be 32-bit");
_Static_assert(sizeof(TkTextureFilter) == sizeof(int32_t), "TkTextureFilter must be 32-bit");
_Static_assert(sizeof(TkAntiAliasing)  == sizeof(int32_t), "TkAntiAliasing must be 32-bit");
_Static_assert(sizeof(TkCrtFilter)     == sizeof(int32_t), "TkCrtFilter must be 32-bit");
_Static_assert(sizeof(TkFilmFilter)    == sizeof(int32_t), "TkFilmFilter must be 32-bit");
_Static_assert(sizeof(TkUpscalerMode)  == sizeof(int32_t), "TkUpscalerMode must be 32-bit");
_Static_assert(sizeof(TkAoQuality)     == sizeof(int32_t), "TkAoQuality must be 32-bit");
_Static_assert(sizeof(TkGoreMode)      == sizeof(int32_t), "TkGoreMode must be 32-bit");
_Static_assert(sizeof(TkDynamicLightingMode) == sizeof(int32_t), "TkDynamicLightingMode must be 32-bit");
_Static_assert(sizeof(TkReflectionsMode) == sizeof(int32_t), "TkReflectionsMode must be 32-bit");
_Static_assert(sizeof(TkVolumetricFogMode) == sizeof(int32_t), "TkVolumetricFogMode must be 32-bit");
_Static_assert(sizeof(TkTonemapMode)   == sizeof(int32_t), "TkTonemapMode must be 32-bit");
_Static_assert(sizeof(TkPromptSet)     == sizeof(int32_t), "TkPromptSet must be 32-bit");

#define TK_SETTINGS_MAX_FILE_BYTES (4u * 1024u * 1024u)

/* ============================================================================
 * Enum option tables
 * ============================================================================ */

/* Strictly two presentation choices per remaster.md: never add a 3rd entry! */
static const TkSettingEnumOption k_enum_presentation[] = {
    { TK_PRESENTATION_ORIGINAL, "original", "Original" },
    { TK_PRESENTATION_REMASTER, "remaster", "Remaster" }
};
_Static_assert(sizeof(k_enum_presentation) / sizeof(k_enum_presentation[0]) == TK_PRESENTATION_CHOICE_COUNT,
               "Presentation selector MUST expose strictly 2 choices (Original and Remaster)");

static const TkSettingEnumOption k_enum_window_mode[] = {
    { TK_WINDOW_WINDOWED,   "windowed",   "Windowed" },
    { TK_WINDOW_BORDERLESS, "borderless", "Borderless Fullscreen" }
};

static const TkSettingEnumOption k_enum_aspect_mode[] = {
    { TK_ASPECT_ORIGINAL_4_3,  "4:3",  "4:3" },
    { TK_ASPECT_ENHANCED_16_9, "16:9", "16:9" },
    { TK_ASPECT_21_9,          "21:9", "21:9" },
    { TK_ASPECT_32_9,          "32:9", "32:9" },
    { TK_ASPECT_FIT,           "fit",  "Fit" }
};

static const TkSettingEnumOption k_enum_hud_safe_width[] = {
    { TK_HUD_SAFE_16_9, "16:9", "16:9 Centered" },
    { TK_HUD_SAFE_4_3,  "4:3",  "4:3 Centered" },
    { TK_HUD_SAFE_21_9, "21:9", "21:9 Wide" },
    { TK_HUD_SAFE_FULL, "full", "Full Canvas" }
};

static const TkSettingEnumOption k_enum_hdr_mode[] = {
    { TK_HDR_SDR,   "sdr",   "SDR" },
    { TK_HDR_HDR10, "hdr10", "HDR10" },
    { TK_HDR_SCRGB, "scrgb", "scRGB" }
};

static const TkSettingEnumOption k_enum_motion_mode[] = {
    { TK_MOTION_ORIGINAL,     "original",     "Original" },
    { TK_MOTION_FIXED_60,     "fixed_60",     "Fixed 60 FPS" },
    { TK_MOTION_FIXED_90,     "fixed_90",     "Fixed 90 FPS" },
    { TK_MOTION_FIXED_120,    "fixed_120",    "Fixed 120 FPS" },
    { TK_MOTION_FIXED_144,    "fixed_144",    "Fixed 144 FPS" },
    { TK_MOTION_FIXED_165,    "fixed_165",    "Fixed 165 FPS" },
    { TK_MOTION_FIXED_240,    "fixed_240",    "Fixed 240 FPS" },
    { TK_MOTION_CUSTOM,       "custom",       "Custom Cap" },
    { TK_MOTION_UNCAPPED,     "uncapped",     "Uncapped" }
};

static const TkSettingEnumOption k_enum_frame_pacing[] = {
    { TK_PACING_AUTO,        "auto",        "Auto" },
    { TK_PACING_LOW_LATENCY, "low_latency", "Low Latency" },
    { TK_PACING_SMOOTH,      "smooth",      "Smooth" }
};

static const TkSettingEnumOption k_enum_reflex_mode[] = {
    { TK_REFLEX_OFF,      "off",      "Off" },
    { TK_REFLEX_ON,       "on",       "On" },
    { TK_REFLEX_ON_BOOST, "on_boost", "On + Boost" }
};

static const TkSettingEnumOption k_enum_texture_filter[] = {
    { TK_TEX_FILTER_NEAREST,  "nearest",  "Nearest (Authentic)" },
    { TK_TEX_FILTER_BILINEAR, "bilinear", "Bilinear" },
    { TK_TEX_FILTER_SHARP_3D, "sharp_3d", "Sharp 3D" },
    { TK_TEX_FILTER_XBR,      "xbr",      "xBR HD" }
};

static const TkSettingEnumOption k_enum_anti_aliasing[] = {
    { TK_AA_OFF,     "off",     "Off" },
    { TK_AA_FXAA,    "fxaa",    "FXAA" },
    { TK_AA_MSAA_2X, "msaa_2x", "FXAA High" },
    { TK_AA_MSAA_4X, "msaa_4x", "FXAA High" }   /* the same filter; the token stays readable */
};

static const TkSettingEnumOption k_enum_crt_filter[] = {
    { TK_CRT_OFF,       "off",       "Off" },
    { TK_CRT_SCANLINES, "scanlines", "Scanlines" },
    { TK_CRT_APERTURE,  "aperture",  "Aperture Grille" }
};

static const TkSettingEnumOption k_enum_film_filter[] = {
    { TK_FILM_NEAREST,        "nearest",        "Nearest" },
    { TK_FILM_SMOOTH,         "smooth",         "Smooth" },
    { TK_FILM_SHARP,          "sharp",          "Sharp Bilinear" },
    { TK_FILM_BICUBIC_CHROMA, "bicubic_chroma", "Bicubic + Chroma" }
};

static const TkSettingEnumOption k_enum_upscaler[] = {
    { TK_UPSCALER_OFF,  "off",  "Off" },
    { TK_UPSCALER_FSR1, "fsr1", "AMD FSR 1.0" },
    { TK_UPSCALER_DLSS, "dlss", "NVIDIA DLSS" },
    { TK_UPSCALER_DLAA, "dlaa", "NVIDIA DLAA" },
    { TK_UPSCALER_FSR,  "fsr",  "AMD FSR" }
};

static const TkSettingEnumOption k_enum_upscaler_quality[] = {
    { TK_UPSCALER_NATIVE,            "native",            "Native AA" },
    { TK_UPSCALER_QUALITY,           "quality",           "Quality" },
    { TK_UPSCALER_BALANCED,          "balanced",          "Balanced" },
    { TK_UPSCALER_PERFORMANCE,       "performance",       "Performance" },
    { TK_UPSCALER_ULTRA_PERFORMANCE, "ultra_performance", "Ultra Performance" }
};

static const TkSettingEnumOption k_enum_ao_quality[] = {
    { TK_AO_OFF,    "off",    "Off" },
    { TK_AO_MEDIUM, "medium", "Medium" },
    { TK_AO_HIGH,   "high",   "High" },
    { TK_AO_ULTRA,  "ultra",  "Ultra" }
};

static const TkSettingEnumOption k_enum_gore_mode[] = {
    { TK_GORE_ORIGINAL, "original",   "Original" },
    { TK_GORE_ULTRA,    "ultra_gore", "Ultra Gore" }
};

static const TkSettingEnumOption k_enum_dynamic_lighting[] = {
    { TK_DYN_LIGHT_OFF,         "off",         "Off" },
    { TK_DYN_LIGHT_ENHANCED,    "enhanced",    "Enhanced" },
    { TK_DYN_LIGHT_NEXTGEN_PBR, "nextgen_pbr", "Next-Gen PBR" }
};

static const TkSettingEnumOption k_enum_reflections[] = {
    { TK_REFL_OFF,       "off",       "Off" },
    { TK_REFL_WET_SHEEN, "wet_sheen", "Wet Sheen" },
    { TK_REFL_SSR_FULL,  "ssr_full",  "Full SSR" }
};

static const TkSettingEnumOption k_enum_volumetric_fog[] = {
    { TK_VOL_FOG_OFF,         "off",         "Off" },
    { TK_VOL_FOG_SUBTLE,      "subtle",      "Subtle" },
    { TK_VOL_FOG_ATMOSPHERIC, "atmospheric", "Atmospheric" }
};

static const TkSettingEnumOption k_enum_tonemap_mode[] = {
    { TK_TONEMAP_FILMIC_ACES, "filmic_aces", "Filmic ACES" },
    { TK_TONEMAP_NEUTRAL_PBR, "neutral_pbr", "Neutral PBR" },
    { TK_TONEMAP_GRITTY_NOIR, "gritty_noir", "Gritty Noir" },
    { TK_TONEMAP_VIVID_HDR,   "vivid_hdr",   "Vivid HDR" }
};

static const TkSettingEnumOption k_enum_prompt_set[] = {
    { TK_PROMPT_XBOX,        "xbox",        "Xbox" },
    { TK_PROMPT_AUTO,        "auto",        "Auto" },
    { TK_PROMPT_PLAYSTATION, "playstation", "PlayStation" },
    { TK_PROMPT_NINTENDO,    "nintendo",    "Nintendo" },
    { TK_PROMPT_KEYBOARD,    "keyboard",    "Keyboard" }
};

static const char *const k_ps1_button_keys[TK_PS1_BUTTON_COUNT] = {
    "select", "l3", "r3", "start",
    "up", "right", "down", "left",
    "l2", "r2", "l1", "r1",
    "triangle", "circle", "cross", "square"
};

static const char *const k_ps1_button_labels[TK_PS1_BUTTON_COUNT] = {
    "Select", "L3", "R3", "Start",
    "D-Pad Up", "D-Pad Right", "D-Pad Down", "D-Pad Left",
    "L2", "R2", "L1", "R1",
    "Triangle", "Circle", "Cross", "Square"
};

static const char *const k_default_pad_bindings[TK_PS1_BUTTON_COUNT] = {
    "back", "l3", "r3", "start",
    "dpup", "dpright", "dpdown", "dpleft",
    "lt", "rt", "lb", "rb",
    "north", "east", "south", "west"
};

static const char *const k_default_p1_key_bindings[TK_PS1_BUTTON_COUNT] = {
    "Backspace", "F2", "F3", "Return",
    "Up", "Right", "Down", "Left",
    "Q", "E", "W", "R",
    "S", "D", "Z", "X"
};

/* ============================================================================
 * Metadata descriptor table (all 7 pages)
 * ============================================================================ */

#define TK_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define TK_FIELD(member) offsetof(TkSettings, member), sizeof(((TkSettings *)0)->member)

static const TkSettingMeta k_settings_meta[] = {
    /* ---- Page 1: Display ---- */
    {
        "display.monitor_index", "display", "monitor_index",
        "Monitor", "Target display monitor index.",
        TK_PAGE_DISPLAY, TK_SETTING_TYPE_INT, TK_FIELD(display.monitor_index),
        0.0, 15.0, 1.0, 0.0, NULL, NULL, 0,
        1u, false, false, true
    },
    {
        "display.window_mode", "display", "window_mode",
        "Window Mode", "Windowed or Borderless Fullscreen desktop output.",
        TK_PAGE_DISPLAY, TK_SETTING_TYPE_ENUM, TK_FIELD(display.window_mode),
        0.0, 1.0, 1.0, (double)TK_WINDOW_BORDERLESS, NULL,
        k_enum_window_mode, TK_ARRAY_LEN(k_enum_window_mode),
        1u, false, false, true
    },
    {
        "display.window_width", "display", "window_width",
        "Window Width", "Restored client width in pixels when windowed.",
        TK_PAGE_DISPLAY, TK_SETTING_TYPE_INT, TK_FIELD(display.window_width),
        320.0, 15360.0, 16.0, 1280.0, NULL, NULL, 0,
        1u, false, false, true
    },
    {
        "display.window_height", "display", "window_height",
        "Window Height", "Restored client height in pixels when windowed.",
        TK_PAGE_DISPLAY, TK_SETTING_TYPE_INT, TK_FIELD(display.window_height),
        240.0, 8640.0, 16.0, 720.0, NULL, NULL, 0,
        1u, false, false, true
    },
    {
        "display.window_x", "display", "window_x",
        "Window X", "Restored horizontal window position (or auto-centered).",
        TK_PAGE_DISPLAY, TK_SETTING_TYPE_INT, TK_FIELD(display.window_x),
        -32768.0, 32768.0, 1.0, (double)TK_WINDOW_POS_AUTO, NULL, NULL, 0,
        1u, false, false, false
    },
    {
        "display.window_y", "display", "window_y",
        "Window Y", "Restored vertical window position (or auto-centered).",
        TK_PAGE_DISPLAY, TK_SETTING_TYPE_INT, TK_FIELD(display.window_y),
        -32768.0, 32768.0, 1.0, (double)TK_WINDOW_POS_AUTO, NULL, NULL, 0,
        1u, false, false, false
    },
    {
        "display.window_maximized", "display", "window_maximized",
        "Maximized", "Restore window in maximized state when windowed.",
        TK_PAGE_DISPLAY, TK_SETTING_TYPE_BOOL, TK_FIELD(display.window_maximized),
        0.0, 1.0, 1.0, 0.0, NULL, NULL, 0,
        1u, false, false, false
    },
    {
        "display.aspect_mode", "display", "aspect_mode",
        "Aspect Ratio", "4:3, 16:9, 21:9, 32:9, or Fit to Display.",
        TK_PAGE_DISPLAY, TK_SETTING_TYPE_ENUM, TK_FIELD(display.aspect_mode),
        0.0, 4.0, 1.0, (double)TK_SETTINGS_DEFAULT_ASPECT_MODE, NULL,
        k_enum_aspect_mode, TK_ARRAY_LEN(k_enum_aspect_mode),
        1u, false, true, true
    },
    {
        "display.hud_safe_width", "display", "hud_safe_width",
        "HUD Safe Band", "Centered horizontal HUD safe band on ultrawide displays (default 16:9).",
        TK_PAGE_DISPLAY, TK_SETTING_TYPE_ENUM, TK_FIELD(display.hud_safe_width),
        0.0, 3.0, 1.0, (double)TK_HUD_SAFE_16_9, NULL,
        k_enum_hud_safe_width, TK_ARRAY_LEN(k_enum_hud_safe_width),
        1u, false, true, false
    },
    {
        "display.ui_scale", "display", "ui_scale",
        "UI Scale", "Multiplier for PC UI panels and controls.",
        TK_PAGE_DISPLAY, TK_SETTING_TYPE_FLOAT, TK_FIELD(display.ui_scale),
        0.75, 2.0, 0.05, 1.0, NULL, NULL, 0,
        1u, false, false, false
    },
    {
        "display.hud_inset", "display", "hud_inset",
        "HUD Inset (%)", "Pulls in-game HUD inward from screen edges.",
        TK_PAGE_DISPLAY, TK_SETTING_TYPE_FLOAT, TK_FIELD(display.hud_inset),
        0.0, 10.0, 0.5, 0.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "display.hdr_mode", "display", "hdr_mode",
        "HDR Output", "SDR, HDR10, or scRGB display output (requires HDR-capable display).",
        TK_PAGE_DISPLAY, TK_SETTING_TYPE_ENUM, TK_FIELD(display.hdr_mode),
        0.0, 2.0, 1.0, (double)TK_HDR_SDR, NULL,
        k_enum_hdr_mode, TK_ARRAY_LEN(k_enum_hdr_mode),
        1u, false, true, true
    },
    {
        "display.hdr_paper_white_nits", "display", "hdr_paper_white_nits",
        "HDR Paper White (nits)", "Reference diffuse white luminance in HDR output (80-500 nits).",
        TK_PAGE_DISPLAY, TK_SETTING_TYPE_FLOAT, TK_FIELD(display.hdr_paper_white_nits),
        80.0, 500.0, 10.0, 200.0, NULL, NULL, 0,
        1u, false, true, true
    },
    {
        "display.hdr_peak_nits", "display", "hdr_peak_nits",
        "HDR Peak Brightness (nits)", "Target display peak highlight luminance in HDR output (200-4000 nits).",
        TK_PAGE_DISPLAY, TK_SETTING_TYPE_FLOAT, TK_FIELD(display.hdr_peak_nits),
        200.0, 4000.0, 50.0, 1000.0, NULL, NULL, 0,
        1u, false, true, true
    },
    {
        "display.hdr_ui_brightness", "display", "hdr_ui_brightness",
        "HDR UI Brightness", "UI brightness multiplier relative to HDR paper white (50-200%).",
        TK_PAGE_DISPLAY, TK_SETTING_TYPE_FLOAT, TK_FIELD(display.hdr_ui_brightness),
        0.5, 2.0, 0.05, 1.0, NULL, NULL, 0,
        1u, false, true, true
    },
    {
        "display.brightness", "display", "brightness",
        "Brightness", "Post-process display brightness multiplier.",
        TK_PAGE_DISPLAY, TK_SETTING_TYPE_FLOAT, TK_FIELD(display.brightness),
        0.5, 1.5, 0.01, 1.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "display.gamma", "display", "gamma",
        "Gamma", "Post-process display gamma curve.",
        TK_PAGE_DISPLAY, TK_SETTING_TYPE_FLOAT, TK_FIELD(display.gamma),
        0.7, 1.4, 0.01, 1.0, NULL, NULL, 0,
        1u, false, true, false
    },

    /* ---- Page 2: Motion ---- */
    {
        "motion.motion_mode", "motion", "motion_mode",
        "Motion Mode", "Original cadence, fixed cap, or Uncapped.",
        TK_PAGE_MOTION, TK_SETTING_TYPE_ENUM, TK_FIELD(motion.motion_mode),
        0.0, 9.0, 1.0, (double)TK_MOTION_UNCAPPED, NULL,
        k_enum_motion_mode, TK_ARRAY_LEN(k_enum_motion_mode),
        1u, false, true, false
    },
    {
        "motion.custom_fps_cap", "motion", "custom_fps_cap",
        "Custom FPS Cap", "Target presentation rate when Motion Mode is Custom.",
        TK_PAGE_MOTION, TK_SETTING_TYPE_INT, TK_FIELD(motion.custom_fps_cap),
        30.0, 1000.0, 5.0, 120.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "motion.vsync", "motion", "vsync",
        "VSync", "Synchronize swaps to monitor refresh (disabled in Uncapped).",
        TK_PAGE_MOTION, TK_SETTING_TYPE_BOOL, TK_FIELD(motion.vsync),
        0.0, 1.0, 1.0, 1.0, NULL, NULL, 0,
        1u, false, false, false
    },
    {
        "motion.frame_pacing", "motion", "frame_pacing",
        "Frame Pacing", "Balance presentation latency versus frame interval smoothness.",
        TK_PAGE_MOTION, TK_SETTING_TYPE_ENUM, TK_FIELD(motion.frame_pacing),
        0.0, 2.0, 1.0, (double)TK_PACING_AUTO, NULL,
        k_enum_frame_pacing, TK_ARRAY_LEN(k_enum_frame_pacing),
        1u, false, true, false
    },
    {
        "motion.low_latency", "motion", "low_latency",
        "Low Latency", "Minimize render queue depth before presentation.",
        TK_PAGE_MOTION, TK_SETTING_TYPE_BOOL, TK_FIELD(motion.low_latency),
        0.0, 1.0, 1.0, 0.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "motion.reflex_mode", "motion", "reflex_mode",
        "NVIDIA Reflex", "Hardware low-latency pacing (Off, On, or On + Boost when supported).",
        TK_PAGE_MOTION, TK_SETTING_TYPE_ENUM, TK_FIELD(motion.reflex_mode),
        0.0, 2.0, 1.0, (double)TK_REFLEX_OFF, NULL,
        k_enum_reflex_mode, TK_ARRAY_LEN(k_enum_reflex_mode),
        1u, false, true, false
    },

    /* ---- Page 3: Graphics ---- */
    {
        "presentation", "", "presentation",
        "Presentation", "Choose Original PlayStation presentation or Remaster.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_ENUM, TK_FIELD(presentation),
        0.0, 1.0, 1.0, (double)TK_SETTINGS_DEFAULT_PRESENTATION, NULL,
        k_enum_presentation, TK_ARRAY_LEN(k_enum_presentation),
        1u, false, false, false
    },
    {
        "graphics.quick_switch_key", "graphics", "quick_switch_key",
        "Quick Switch Key", "Hotkey that alternates strictly between Original and Remaster.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_STRING, TK_FIELD(graphics.quick_switch_key),
        0.0, (double)(TK_SETTINGS_BINDING_MAX - 1u), 0.0, 0.0, TK_SETTINGS_DEFAULT_QUICK_SWITCH_KEY, NULL, 0,
        1u, false, false, false
    },
    {
        "graphics.internal_scale", "graphics", "internal_scale",
        "Internal Resolution Scale", "3D rendering scale factor (clamped to GPU limits).",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_INT, TK_FIELD(graphics.internal_scale),
        1.0, 8.0, 1.0, 2.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "graphics.texture_filter", "graphics", "texture_filter",
        "3D Texture Filtering", "Texture sampling mode for 3D geometry (2D text untouched).",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_ENUM, TK_FIELD(graphics.texture_filter),
        0.0, 3.0, 1.0, (double)TK_TEX_FILTER_SHARP_3D, NULL,
        k_enum_texture_filter, TK_ARRAY_LEN(k_enum_texture_filter),
        1u, false, true, false
    },
    {
        "graphics.anisotropic_filtering", "graphics", "anisotropic_filtering",
        "Anisotropic Filtering", "Mip-emulated oblique texture clarity for 3D floors and walls (1x-16x).",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_INT, TK_FIELD(graphics.anisotropic_filtering),
        1.0, 16.0, 1.0, 16.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "graphics.anti_aliasing", "graphics", "anti_aliasing",
        "Anti-Aliasing", "Edge smoothing method for 3D geometry.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_ENUM, TK_FIELD(graphics.anti_aliasing),
        0.0, 3.0, 1.0, (double)TK_AA_FXAA, NULL,
        k_enum_anti_aliasing, TK_ARRAY_LEN(k_enum_anti_aliasing),
        1u, false, true, false
    },
    {
        "graphics.pgxp_stabilize", "graphics", "pgxp_stabilize",
        "Geometry Stabilization", "Sub-pixel vertex precision to eliminate PS1 polygon wobble.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_BOOL, TK_FIELD(graphics.pgxp_stabilize),
        0.0, 1.0, 1.0, 1.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "graphics.perspective_correct", "graphics", "perspective_correct",
        "Perspective Correction", "Perspective-correct texture mapping on 3D triangles.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_BOOL, TK_FIELD(graphics.perspective_correct),
        0.0, 1.0, 1.0, 1.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "graphics.pgxp_depth_buffer", "graphics", "pgxp_depth_buffer",
        "3D Depth Precision (PGXP-Z)", "High-precision linear 3D depth buffer for Z-sorting, GTAO, SSR, and volumetric fog.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_BOOL, TK_FIELD(graphics.pgxp_depth_buffer),
        0.0, 1.0, 1.0, 1.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "graphics.dithering", "graphics", "dithering",
        "Dithering", "Preserve PS1 15-bit ordered color dithering.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_BOOL, TK_FIELD(graphics.dithering),
        0.0, 1.0, 1.0, 0.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "graphics.upscaler", "graphics", "upscaler",
        "Upscaler", "NVIDIA DLSS, NVIDIA DLAA or AMD FSR in the full lighting; AMD FSR 1.0 enlarges the finished picture.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_ENUM, TK_FIELD(graphics.upscaler),
        0.0, (double)TK_UPSCALER_FSR, 1.0, (double)TK_UPSCALER_DLSS, NULL,
        k_enum_upscaler, TK_ARRAY_LEN(k_enum_upscaler),
        1u, false, true, false
    },
    {
        "graphics.upscaler_quality", "graphics", "upscaler_quality",
        "Upscaling Quality", "How large DLSS and FSR have the world drawn before they enlarge it.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_ENUM, TK_FIELD(graphics.upscaler_quality),
        0.0, (double)TK_UPSCALER_ULTRA_PERFORMANCE, 1.0, (double)TK_UPSCALER_QUALITY, NULL,
        k_enum_upscaler_quality, TK_ARRAY_LEN(k_enum_upscaler_quality),
        1u, false, true, false
    },
    {
        "graphics.sharpening", "graphics", "sharpening",
        "CAS / RCAS Sharpening", "Contrast-adaptive texture detail sharpening (0-100%).",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_INT, TK_FIELD(graphics.sharpening),
        0.0, 100.0, 5.0, 35.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "graphics.ambient_occlusion", "graphics", "ambient_occlusion",
        "Contact Shadows (GTAO)", "Screen-space horizon ambient occlusion and indirect bounce shading in Remaster mode.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_ENUM, TK_FIELD(graphics.ambient_occlusion),
        0.0, 3.0, 1.0, (double)TK_AO_ULTRA, NULL,
        k_enum_ao_quality, TK_ARRAY_LEN(k_enum_ao_quality),
        1u, false, true, false
    },
    {
        "graphics.dynamic_lighting", "graphics", "dynamic_lighting",
        "Dynamic Arena Lighting", "Per-arena PBR micro-relief lighting, dynamic specular, and fighter rim highlights.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_ENUM, TK_FIELD(graphics.dynamic_lighting),
        0.0, 2.0, 1.0, (double)TK_DYN_LIGHT_NEXTGEN_PBR, NULL,
        k_enum_dynamic_lighting, TK_ARRAY_LEN(k_enum_dynamic_lighting),
        1u, false, true, false
    },
    {
        "graphics.path_tracing", "graphics", "path_tracing",
        "Path Tracing", "Follows light through the whole arena in Remaster mode: soft shadows, bounced colour, real reflections.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_BOOL, TK_FIELD(graphics.path_tracing),
        0.0, 1.0, 1.0, 0.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "graphics.gore", "graphics", "gore",
        "Gore", "Ultra Gore adds directional spray, wet surfaces and spatial sound on confirmed hits. The game's BLOOD option still decides whether blood appears.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_ENUM, TK_FIELD(graphics.gore),
        0.0, 1.0, 1.0, (double)TK_GORE_ULTRA, NULL,
        k_enum_gore_mode, TK_ARRAY_LEN(k_enum_gore_mode),
        1u, false, true, false
    },
    {
        "graphics.hud_remaster", "graphics", "hud_remaster",
        "Remastered HUD", "Forged iron meters full of blood, the fighters' faces and chrome lettering, drawn at window resolution, and living flames behind the menus. Needs the HD texture pack; off keeps the 1998 HUD and fire.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_BOOL, TK_FIELD(graphics.hud_remaster),
        0.0, 1.0, 1.0, 1.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "graphics.reflections", "graphics", "reflections",
        "Surface Reflections", "Wet floor clearcoat sheen and screen-space reflections (SSR) on glossy arena surfaces.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_ENUM, TK_FIELD(graphics.reflections),
        0.0, 2.0, 1.0, (double)TK_REFL_SSR_FULL, NULL,
        k_enum_reflections, TK_ARRAY_LEN(k_enum_reflections),
        1u, false, true, false
    },
    {
        "graphics.volumetric_fog", "graphics", "volumetric_fog",
        "Volumetric Atmosphere", "Depth-driven per-arena atmospheric haze and directional light scattering.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_ENUM, TK_FIELD(graphics.volumetric_fog),
        0.0, 2.0, 1.0, (double)TK_VOL_FOG_ATMOSPHERIC, NULL,
        k_enum_volumetric_fog, TK_ARRAY_LEN(k_enum_volumetric_fog),
        1u, false, true, false
    },
    {
        "graphics.bloom_intensity", "graphics", "bloom_intensity",
        "HDR Bloom", "Firefly-free Karis-averaged HDR glow on flames, sparks, and bright arena lights (0-100%).",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_INT, TK_FIELD(graphics.bloom_intensity),
        0.0, 100.0, 5.0, 40.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "graphics.tonemap_mode", "graphics", "tonemap_mode",
        "Filmic Color Grading", "HDR tone-mapping and per-arena cinematic color grade.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_ENUM, TK_FIELD(graphics.tonemap_mode),
        0.0, 3.0, 1.0, (double)TK_TONEMAP_FILMIC_ACES, NULL,
        k_enum_tonemap_mode, TK_ARRAY_LEN(k_enum_tonemap_mode),
        1u, false, true, false
    },
    {
        "graphics.crt_filter", "graphics", "crt_filter",
        "CRT / Scanlines", "Optional retro CRT scanline or aperture grille effect.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_ENUM, TK_FIELD(graphics.crt_filter),
        0.0, 2.0, 1.0, (double)TK_CRT_OFF, NULL,
        k_enum_crt_filter, TK_ARRAY_LEN(k_enum_crt_filter),
        1u, false, true, false
    },
    {
        "graphics.film_filter", "graphics", "film_filter",
        "FMV Film Filtering", "Scaling filter applied to STR/MDEC movie playback.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_ENUM, TK_FIELD(graphics.film_filter),
        0.0, 3.0, 1.0, (double)TK_FILM_SMOOTH, NULL,
        k_enum_film_filter, TK_ARRAY_LEN(k_enum_film_filter),
        1u, false, true, false
    },
    {
        "graphics.hd_pack_enabled", "graphics", "hd_pack_enabled",
        "HD Texture Pack", "Load optional external high-resolution replacement textures.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_BOOL, TK_FIELD(graphics.hd_pack_enabled),
        0.0, 1.0, 1.0, 1.0, NULL, NULL, 0,
        1u, true, true, false
    },
    {
        "graphics.custom_effects", "graphics", "custom_effects",
        "Own Effect Tuning", "Effect values kept while a quality preset is on.",
        TK_PAGE_GRAPHICS, TK_SETTING_TYPE_STRING, TK_FIELD(graphics.custom_effects),
        0.0, (double)(TK_SETTINGS_BINDING_MAX - 1u), 0.0, 0.0, "", NULL, 0,
        1u, false, true, false
    },

    /* ---- Page 4: Audio ---- */
    {
        "audio.output_device_id", "audio", "output_device_id",
        "Output Device", "Preferred audio output device (blank for system default).",
        TK_PAGE_AUDIO, TK_SETTING_TYPE_STRING, TK_FIELD(audio.output_device_id),
        0.0, (double)(TK_SETTINGS_DEVICE_ID_MAX - 1u), 0.0, 0.0, "", NULL, 0,
        1u, false, false, false
    },
    {
        "audio.master_volume", "audio", "master_volume",
        "Master Volume", "Overall output gain (0-100%).",
        TK_PAGE_AUDIO, TK_SETTING_TYPE_INT, TK_FIELD(audio.master_volume),
        0.0, 100.0, 5.0, 100.0, NULL, NULL, 0,
        1u, false, false, false
    },
    {
        "audio.cdda_volume", "audio", "cdda_volume",
        "CD Music Volume", "CD-DA soundtrack playback level (0-100%).",
        TK_PAGE_AUDIO, TK_SETTING_TYPE_INT, TK_FIELD(audio.cdda_volume),
        0.0, 100.0, 5.0, 100.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "audio.spu_volume", "audio", "spu_volume",
        "SPU Effects Volume", "PS1 SPU sound effects and voices level (0-100%).",
        TK_PAGE_AUDIO, TK_SETTING_TYPE_INT, TK_FIELD(audio.spu_volume),
        0.0, 100.0, 5.0, 100.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "audio.movie_volume", "audio", "movie_volume",
        "Movie Audio Volume", "XA/STR movie audio stream level (0-100%).",
        TK_PAGE_AUDIO, TK_SETTING_TYPE_INT, TK_FIELD(audio.movie_volume),
        0.0, 100.0, 5.0, 100.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "audio.mute", "audio", "mute",
        "Mute Audio", "Silence all host audio output.",
        TK_PAGE_AUDIO, TK_SETTING_TYPE_BOOL, TK_FIELD(audio.mute),
        0.0, 1.0, 1.0, 0.0, NULL, NULL, 0,
        1u, false, false, false
    },
    {
        "audio.buffer_ms", "audio", "buffer_ms",
        "Audio Buffer (ms)", "Output ring latency in milliseconds.",
        TK_PAGE_AUDIO, TK_SETTING_TYPE_INT, TK_FIELD(audio.buffer_ms),
        10.0, 100.0, 5.0, 30.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "audio.mute_on_focus_loss", "audio", "mute_on_focus_loss",
        "Mute When Unfocused", "Silence audio while window is in the background.",
        TK_PAGE_AUDIO, TK_SETTING_TYPE_BOOL, TK_FIELD(audio.mute_on_focus_loss),
        0.0, 1.0, 1.0, 1.0, NULL, NULL, 0,
        1u, false, false, false
    },
    {
        "audio.limiter", "audio", "limiter",
        "Output Limiter", "Optional host-side peak limiter outside guest SPU state.",
        TK_PAGE_AUDIO, TK_SETTING_TYPE_BOOL, TK_FIELD(audio.limiter),
        0.0, 1.0, 1.0, 0.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "audio.menu_sounds", "audio", "menu_sounds",
        "Menu Sounds", "Sounds of the PC SETTINGS menu.",
        TK_PAGE_AUDIO, TK_SETTING_TYPE_BOOL, TK_FIELD(audio.menu_sounds),
        0.0, 1.0, 1.0, 1.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "audio.enhanced", "audio", "enhanced",
        "Enhanced Sound", "The game's own sounds, rendered in high quality instead of like the console.",
        TK_PAGE_AUDIO, TK_SETTING_TYPE_BOOL, TK_FIELD(audio.enhanced),
        0.0, 1.0, 1.0, 1.0, NULL, NULL, 0,
        1u, false, true, false
    },

    /* ---- Page 5: Controls (global options; per-seat bindings in seats[0..3]) ---- */
    {
        "controls.prompt_set", "controls", "prompt_set",
        "Button Prompts", "On-screen button legend family.",
        TK_PAGE_CONTROLS, TK_SETTING_TYPE_ENUM, TK_FIELD(controls.prompt_set),
        0.0, 4.0, 1.0, (double)TK_PROMPT_XBOX, NULL,
        k_enum_prompt_set, TK_ARRAY_LEN(k_enum_prompt_set),
        1u, false, false, false
    },
    {
        /* The file field is new: every file written before held the old default
         * (off), which nobody had chosen. The old field is read over. */
        "controls.mouse_ui_nav", "controls", "menu_mouse",
        "Mouse UI Navigation", "Enable themed software cursor in PC UI menus (never in gameplay).",
        TK_PAGE_CONTROLS, TK_SETTING_TYPE_BOOL, TK_FIELD(controls.mouse_ui_nav),
        0.0, 1.0, 1.0, 1.0, NULL, NULL, 0,
        1u, false, false, false
    },
    {
        "controls.layouts_told", "controls", "layouts_told",
        "Known Fight Layouts", "The button layouts of the game each player has been told about.",
        TK_PAGE_CONTROLS, TK_SETTING_TYPE_INT, TK_FIELD(controls.layouts_told),
        0.0, 5555.0, 1.0, 0.0, NULL, NULL, 0,
        1u, false, false, false
    },

    /* ---- Page 6: Interface & Accessibility ---- */
    {
        "ui.hud_scale", "ui", "hud_scale",
        "HUD Scale", "Size of the remastered fight HUD.",
        TK_PAGE_INTERFACE, TK_SETTING_TYPE_FLOAT, TK_FIELD(ui.hud_scale),
        0.8, 1.4, 0.05, 1.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "ui.safe_area_pct", "ui", "safe_area_pct",
        "Safe Area Margin (%)", "Outer display overscan margin percentage.",
        TK_PAGE_INTERFACE, TK_SETTING_TYPE_FLOAT, TK_FIELD(ui.safe_area_pct),
        0.0, 10.0, 0.5, 0.0, NULL, NULL, 0,
        1u, false, false, false
    },
    {
        "ui.text_scale", "ui", "text_scale",
        "Text Scale", "Accessibility typography size multiplier.",
        TK_PAGE_INTERFACE, TK_SETTING_TYPE_FLOAT, TK_FIELD(ui.text_scale),
        0.75, 1.5, 0.05, 1.0, NULL, NULL, 0,
        1u, false, false, false
    },
    {
        "ui.high_contrast", "ui", "high_contrast",
        "High-Contrast UI", "Use high-contrast borders, text, and focus rings.",
        TK_PAGE_INTERFACE, TK_SETTING_TYPE_BOOL, TK_FIELD(ui.high_contrast),
        0.0, 1.0, 1.0, 0.0, NULL, NULL, 0,
        1u, false, false, false
    },
    {
        "ui.reduce_flashes", "ui", "reduce_flashes",
        "Reduce Screen Flashes", "Attenuate full-screen bright flash effects.",
        TK_PAGE_INTERFACE, TK_SETTING_TYPE_BOOL, TK_FIELD(ui.reduce_flashes),
        0.0, 1.0, 1.0, 0.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "ui.reduce_camera_shake", "ui", "reduce_camera_shake",
        "Reduce Camera Shake", "Dampen visual camera shake without altering gameplay.",
        TK_PAGE_INTERFACE, TK_SETTING_TYPE_BOOL, TK_FIELD(ui.reduce_camera_shake),
        0.0, 1.0, 1.0, 0.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "ui.subtitles", "ui", "subtitles",
        "Subtitles", "Show captions where available.",
        TK_PAGE_INTERFACE, TK_SETTING_TYPE_BOOL, TK_FIELD(ui.subtitles),
        0.0, 1.0, 1.0, 0.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "ui.pause_on_focus_loss", "ui", "pause_on_focus_loss",
        "Pause on Focus Loss", "Automatically pause gameplay when window loses focus.",
        TK_PAGE_INTERFACE, TK_SETTING_TYPE_BOOL, TK_FIELD(ui.pause_on_focus_loss),
        0.0, 1.0, 1.0, 1.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "ui.menu_focus", "ui", "menu_focus",
        "Menu Position", "Page and rows the PC SETTINGS menu was left on.",
        TK_PAGE_INTERFACE, TK_SETTING_TYPE_STRING, TK_FIELD(ui.menu_focus),
        0.0, (double)(TK_SETTINGS_BINDING_MAX - 1u), 0.0, 0.0, "", NULL, 0,
        1u, false, true, false
    },

    /* ---- Page 7: System ---- */
    {
        "system.language", "system", "language",
        "Language", "Display language code for available PC UI strings.",
        TK_PAGE_SYSTEM, TK_SETTING_TYPE_STRING, TK_FIELD(system.language),
        0.0, (double)(TK_SETTINGS_LANG_MAX - 1u), 0.0, 0.0, "en-US", NULL, 0,
        1u, false, false, false
    },
    {
        "system.profile_name", "system", "profile_name",
        "Active Profile", "Profile folder name for settings and memory cards.",
        TK_PAGE_SYSTEM, TK_SETTING_TYPE_STRING, TK_FIELD(system.profile_name),
        0.0, (double)(TK_SETTINGS_PROFILE_MAX - 1u), 0.0, 0.0, "default", NULL, 0,
        1u, true, false, false
    },
    {
        "system.show_fps_overlay", "system", "show_fps_overlay",
        "FPS / Frame-Time Overlay", "Display live presentation and native cadence readout.",
        TK_PAGE_SYSTEM, TK_SETTING_TYPE_BOOL, TK_FIELD(system.show_fps_overlay),
        0.0, 1.0, 1.0, 0.0, NULL, NULL, 0,
        1u, false, true, false
    },
    {
        "system.diagnostics_enabled", "system", "diagnostics_enabled",
        "Diagnostics Logging", "Write extended diagnostic traces (disabled by default).",
        TK_PAGE_SYSTEM, TK_SETTING_TYPE_BOOL, TK_FIELD(system.diagnostics_enabled),
        0.0, 1.0, 1.0, 0.0, NULL, NULL, 0,
        1u, true, true, false
    },
    {
        "system.fast_loading", "system", "fast_loading",
        "Fast Loading", "Serve non-FMV disc data from memory for near-instant loading screens.",
        TK_PAGE_SYSTEM, TK_SETTING_TYPE_BOOL, TK_FIELD(system.fast_loading),
        0.0, 1.0, 1.0, 1.0, NULL, NULL, 0,
        1u, false, false, false
    },
    {
        "system.native_pc_saves", "system", "native_pc_saves",
        "Native PC Save System", "Use seamless 3-slot PC saves without PlayStation memory card prompts.",
        TK_PAGE_SYSTEM, TK_SETTING_TYPE_BOOL, TK_FIELD(system.native_pc_saves),
        0.0, 1.0, 1.0, 1.0, NULL, NULL, 0,
        1u, false, false, false
    },
    {
        "system.auto_save", "system", "auto_save",
        "Auto-Save", "Automatically save progress after matches, options changes, and clean exit.",
        TK_PAGE_SYSTEM, TK_SETTING_TYPE_BOOL, TK_FIELD(system.auto_save),
        0.0, 1.0, 1.0, 1.0, NULL, NULL, 0,
        1u, false, false, false
    },
    {
        "system.active_save_slot", "system", "active_save_slot",
        "Active Save Slot", "Selected PC save slot (1 to 3).",
        TK_PAGE_SYSTEM, TK_SETTING_TYPE_INT, TK_FIELD(system.active_save_slot),
        1.0, 3.0, 1.0, 1.0, NULL, NULL, 0,
        1u, false, false, false
    },

    /* ---- MULTIPLAYER (no row in PC SETTINGS) ---- */
    {
        "online.player_name", "online", "player_name",
        "Player Name", "The name other players see in online games.",
        TK_PAGE_SYSTEM, TK_SETTING_TYPE_STRING, TK_FIELD(online.player_name),
        0.0, (double)(TK_SETTINGS_BINDING_MAX - 1u), 0.0, 0.0, "", NULL, 0,
        1u, false, false, false
    },
    {
        "online.server", "online", "server",
        "Game Server", "Optional room server, ws://host:port. Leave blank for local rooms and direct invites.",
        TK_PAGE_SYSTEM, TK_SETTING_TYPE_STRING, TK_FIELD(online.server),
        0.0, (double)(TK_SETTINGS_SERVER_MAX - 1u), 0.0, 0.0, "", NULL, 0,
        1u, false, false, false
    },

    /* ---- Cheats ---- */
    {
        "cheats.unlock_costumes", "cheats", "unlock_costumes",
        "Unlock All Costumes", "Every costume of every fighter can be chosen.",
        TK_PAGE_CHEATS, TK_SETTING_TYPE_BOOL, TK_FIELD(cheats.unlock_costumes),
        0.0, 1.0, 1.0, 0.0, NULL, NULL, 0,
        1u, false, false, false
    },
    {
        "cheats.unlock_characters", "cheats", "unlock_characters",
        "Unlock All Characters", "The hidden fighters can be chosen in every mode.",
        TK_PAGE_CHEATS, TK_SETTING_TYPE_BOOL, TK_FIELD(cheats.unlock_characters),
        0.0, 1.0, 1.0, 0.0, NULL, NULL, 0,
        1u, false, false, false
    },
    {
        "cheats.ai_thrill_kills", "cheats", "ai_thrill_kills",
        "AI Thrill Kills", "Computer fighters finish with a random Thrill Kill.",
        TK_PAGE_CHEATS, TK_SETTING_TYPE_BOOL, TK_FIELD(cheats.ai_thrill_kills),
        0.0, 1.0, 1.0, 0.0, NULL, NULL, 0,
        1u, false, false, false
    }
};

/* ============================================================================
 * Small safe utilities
 * ============================================================================ */

static void tk_copy_str(char *dst, size_t dst_size, const char *src) {
    if (!dst || dst_size == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t len = strlen(src);
    if (len >= dst_size) {
        len = dst_size - 1u;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static bool tk_str_ieq(const char *a, const char *b) {
    if (!a || !b) {
        return false;
    }
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

static bool tk_clamp_i32(int32_t *v, int32_t lo, int32_t hi) {
    if (*v < lo) {
        *v = lo;
        return true;
    }
    if (*v > hi) {
        *v = hi;
        return true;
    }
    return false;
}

static bool tk_clamp_f32(float *v, float lo, float hi, float fallback) {
    if (!isfinite(*v)) {
        *v = fallback;
        return true;
    }
    if (*v < lo) {
        *v = lo;
        return true;
    }
    if (*v > hi) {
        *v = hi;
        return true;
    }
    return false;
}

static bool tk_clamp_enum(int32_t *v, const TkSettingEnumOption *opts, size_t count, int32_t fallback) {
    for (size_t i = 0; i < count; ++i) {
        if (opts[i].value == *v) {
            return false;
        }
    }
    *v = fallback;
    return true;
}

static const char *tk_enum_to_token(int32_t v, const TkSettingEnumOption *opts, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (opts[i].value == v) {
            return opts[i].token;
        }
    }
    return (count > 0) ? opts[0].token : "";
}

static bool tk_enum_from_token(const char *tok,
                               const TkSettingEnumOption *opts,
                               size_t count,
                               int32_t *out_val) {
    for (size_t i = 0; i < count; ++i) {
        if (tk_str_ieq(tok, opts[i].token)) {
            *out_val = opts[i].value;
            return true;
        }
    }
    return false;
}

static bool tk_sanitize_profile_name(char *name, size_t size) {
    if (!name || size == 0) {
        return false;
    }
    name[size - 1u] = '\0';
    size_t len = strlen(name);
    if (len == 0) {
        tk_copy_str(name, size, "default");
        return true;
    }
    bool bad = false;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        bad = true;
    }
    for (size_t i = 0; i < len && !bad; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20u || c == '/' || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            bad = true;
        }
    }
    if (strstr(name, "..") != NULL) {
        bad = true;
    }
    if (bad) {
        tk_copy_str(name, size, "default");
        return true;
    }
    return false;
}

/* ============================================================================
 * Lifecycle, defaults, validation & safe-start
 * ============================================================================ */

void tk_settings_init_seat_defaults(TkSeatConfig *seat, uint32_t seat_index) {
    if (!seat) {
        return;
    }
    memset(seat, 0, sizeof(*seat));
    seat->keyboard_fallback = (seat_index == 0u);
    for (uint32_t b = 0; b < TK_PS1_BUTTON_COUNT; ++b) {
        tk_copy_str(seat->pad_bindings[b], TK_SETTINGS_BINDING_MAX, k_default_pad_bindings[b]);
        if (seat_index == 0u) {
            tk_copy_str(seat->key_bindings[b], TK_SETTINGS_BINDING_MAX, k_default_p1_key_bindings[b]);
        }
    }
    seat->stick_deadzone          = 0.20f;
    seat->stick_enter_threshold   = 0.45f;
    seat->stick_exit_threshold    = 0.30f;
    seat->trigger_enter_threshold = 0.50f;
    seat->trigger_exit_threshold  = 0.30f;
    seat->rumble_strength         = 80;
    seat->alt_menu_chord_button[0] = '\0';
}

void tk_settings_init_defaults(TkSettings *s) {
    if (!s) {
        return;
    }
    memset(s, 0, sizeof(*s));
    s->schema_version = TK_SETTINGS_SCHEMA_VERSION;
    s->presentation   = TK_SETTINGS_DEFAULT_PRESENTATION;

    /* 1. Display */
    s->display.monitor_index        = 0;
    s->display.window_mode          = TK_WINDOW_BORDERLESS;
    s->display.window_width         = 1280;
    s->display.window_height        = 720;
    s->display.window_x             = TK_WINDOW_POS_AUTO;
    s->display.window_y             = TK_WINDOW_POS_AUTO;
    s->display.window_maximized     = false;
    s->display.aspect_mode          = TK_SETTINGS_DEFAULT_ASPECT_MODE;
    s->display.hud_safe_width       = TK_HUD_SAFE_16_9;
    s->display.ui_scale             = 1.0f;
    s->display.hud_inset            = 0.0f;
    s->display.hdr_mode             = TK_HDR_SDR;
    s->display.hdr_paper_white_nits = 200.0f;
    s->display.hdr_peak_nits        = 1000.0f;
    s->display.hdr_ui_brightness    = 1.0f;
    s->display.brightness           = 1.0f;
    s->display.gamma                = 1.0f;

    /* 2. Motion */
    s->motion.motion_mode    = TK_MOTION_UNCAPPED;
    s->motion.custom_fps_cap = 120;
    s->motion.vsync          = true;
    s->motion.frame_pacing   = TK_PACING_AUTO;
    s->motion.low_latency    = false;
    s->motion.reflex_mode    = TK_REFLEX_OFF;

    /* 3. Graphics */
    s->graphics.internal_scale        = 2;
    s->graphics.texture_filter        = TK_TEX_FILTER_SHARP_3D;
    s->graphics.anisotropic_filtering = 16;
    s->graphics.anti_aliasing         = TK_AA_FXAA;
    s->graphics.pgxp_stabilize        = true;
    s->graphics.perspective_correct   = true;
    s->graphics.pgxp_depth_buffer     = true;
    s->graphics.dithering             = false;
    s->graphics.upscaler              = TK_UPSCALER_DLSS;   /* without an RTX card FSR 1.0 does the work */
    s->graphics.upscaler_quality      = TK_UPSCALER_QUALITY;
    s->graphics.sharpening            = 35;
    s->graphics.ambient_occlusion     = TK_AO_ULTRA;
    s->graphics.dynamic_lighting      = TK_DYN_LIGHT_NEXTGEN_PBR;
    s->graphics.path_tracing          = false;
    s->graphics.gore                  = TK_GORE_ULTRA;
    s->graphics.hud_remaster          = true;
    s->graphics.reflections           = TK_REFL_SSR_FULL;
    s->graphics.volumetric_fog        = TK_VOL_FOG_ATMOSPHERIC;
    s->graphics.bloom_intensity       = 40;
    s->graphics.tonemap_mode          = TK_TONEMAP_FILMIC_ACES;
    s->graphics.crt_filter            = TK_CRT_OFF;
    s->graphics.film_filter           = TK_FILM_SMOOTH;
    s->graphics.hd_pack_enabled       = true;
    tk_copy_str(s->graphics.quick_switch_key, TK_SETTINGS_BINDING_MAX,
                TK_SETTINGS_DEFAULT_QUICK_SWITCH_KEY);
    s->graphics.custom_effects[0]     = '\0';

    /* 4. Audio */
    s->audio.output_device_id[0] = '\0';
    s->audio.master_volume       = 100;
    s->audio.cdda_volume         = 100;
    s->audio.spu_volume          = 100;
    s->audio.movie_volume        = 100;
    s->audio.mute                = false;
    s->audio.buffer_ms           = 30;
    s->audio.mute_on_focus_loss  = true;
    s->audio.limiter             = false;
    s->audio.menu_sounds         = true;
    s->audio.enhanced            = true;

    /* 5. Controls */
    for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) {
        tk_settings_init_seat_defaults(&s->controls.seats[i], i);
    }
    s->controls.prompt_set   = TK_PROMPT_XBOX;
    s->controls.mouse_ui_nav = true;
    s->controls.layouts_told = 0;

    /* 6. Interface & Accessibility */
    s->ui.hud_scale           = 1.0f;
    s->ui.safe_area_pct       = 0.0f;
    s->ui.text_scale          = 1.0f;
    s->ui.high_contrast       = false;
    s->ui.reduce_flashes      = false;
    s->ui.reduce_camera_shake = false;
    s->ui.subtitles           = false;
    s->ui.pause_on_focus_loss = true;
    s->ui.menu_focus[0]       = '\0';

    /* 7. System */
    tk_copy_str(s->system.language, TK_SETTINGS_LANG_MAX, "en-US");
    tk_copy_str(s->system.profile_name, TK_SETTINGS_PROFILE_MAX, "default");
    s->system.show_fps_overlay    = false;
    s->system.diagnostics_enabled = false;
    s->system.fast_loading        = true;
    s->system.native_pc_saves     = true;
    s->system.auto_save           = true;
    s->system.active_save_slot    = 1;

    /* MULTIPLAYER */
    s->online.player_name[0] = '\0';
    s->online.server[0]      = '\0';

    s->cheats.unlock_costumes   = false;
    s->cheats.unlock_characters = false;
    s->cheats.ai_thrill_kills   = false;
}

static uint32_t tk_validate_display(TkDisplaySettings *d) {
    uint32_t clamped = 0;
    clamped += tk_clamp_i32(&d->monitor_index, 0, 15) ? 1u : 0u;
    {
        int32_t wm = (int32_t)d->window_mode;
        if (tk_clamp_enum(&wm, k_enum_window_mode, TK_ARRAY_LEN(k_enum_window_mode),
                          TK_WINDOW_WINDOWED)) {
            d->window_mode = (TkWindowMode)wm;
            clamped++;
        }
    }
    clamped += tk_clamp_i32(&d->window_width, 320, 15360) ? 1u : 0u;
    clamped += tk_clamp_i32(&d->window_height, 240, 8640) ? 1u : 0u;
    if (d->window_x != TK_WINDOW_POS_AUTO) {
        clamped += tk_clamp_i32(&d->window_x, -32768, 32768) ? 1u : 0u;
    }
    if (d->window_y != TK_WINDOW_POS_AUTO) {
        clamped += tk_clamp_i32(&d->window_y, -32768, 32768) ? 1u : 0u;
    }
    {
        int32_t am = (int32_t)d->aspect_mode;
        if (tk_clamp_enum(&am, k_enum_aspect_mode, TK_ARRAY_LEN(k_enum_aspect_mode),
                          TK_SETTINGS_DEFAULT_ASPECT_MODE)) {
            d->aspect_mode = (TkAspectMode)am;
            clamped++;
        }
    }
    {
        int32_t hw = (int32_t)d->hud_safe_width;
        if (tk_clamp_enum(&hw, k_enum_hud_safe_width, TK_ARRAY_LEN(k_enum_hud_safe_width),
                          TK_HUD_SAFE_16_9)) {
            d->hud_safe_width = (TkHudSafeWidth)hw;
            clamped++;
        }
    }
    clamped += tk_clamp_f32(&d->ui_scale,             0.75f,   2.0f,    1.0f) ? 1u : 0u;
    clamped += tk_clamp_f32(&d->hud_inset,            0.0f,    10.0f,   0.0f) ? 1u : 0u;
    {
        int32_t hm = (int32_t)d->hdr_mode;
        if (tk_clamp_enum(&hm, k_enum_hdr_mode, TK_ARRAY_LEN(k_enum_hdr_mode),
                          TK_HDR_SDR)) {
            d->hdr_mode = (TkHdrMode)hm;
            clamped++;
        }
    }
    clamped += tk_clamp_f32(&d->hdr_paper_white_nits, 80.0f,   500.0f,  200.0f) ? 1u : 0u;
    clamped += tk_clamp_f32(&d->hdr_peak_nits,        200.0f,  4000.0f, 1000.0f) ? 1u : 0u;
    if (d->hdr_peak_nits < d->hdr_paper_white_nits) {
        d->hdr_peak_nits = d->hdr_paper_white_nits;
        clamped++;
    }
    clamped += tk_clamp_f32(&d->hdr_ui_brightness,    0.5f,    2.0f,    1.0f) ? 1u : 0u;
    clamped += tk_clamp_f32(&d->brightness,           0.5f,    1.5f,    1.0f) ? 1u : 0u;
    clamped += tk_clamp_f32(&d->gamma,                0.7f,    1.4f,    1.0f) ? 1u : 0u;
    return clamped;
}

uint32_t tk_settings_validate(TkSettings *s) {
    if (!s) {
        return 0;
    }

    uint32_t clamped = 0;
    if (s->schema_version == 0u) {
        s->schema_version = TK_SETTINGS_SCHEMA_VERSION;
        clamped++;
    }

    /* Strictly two presentation choices (Original or Remaster); clamp any invalid value. */
    {
        int32_t pres = (int32_t)s->presentation;
        if (tk_clamp_enum(&pres, k_enum_presentation, TK_ARRAY_LEN(k_enum_presentation),
                          TK_PRESENTATION_ORIGINAL)) {
            s->presentation = (TkPresentationChoice)pres;
            clamped++;
        }
    }

    /* 1. Display */
    clamped += tk_validate_display(&s->display);

    /* 2. Motion */
    {
        int32_t mm = (int32_t)s->motion.motion_mode;
        if (tk_clamp_enum(&mm, k_enum_motion_mode, TK_ARRAY_LEN(k_enum_motion_mode),
                          TK_MOTION_UNCAPPED)) {
            s->motion.motion_mode = (TkMotionMode)mm;
            clamped++;
        }
    }
    clamped += tk_clamp_i32(&s->motion.custom_fps_cap, 30, 1000) ? 1u : 0u;
    {
        int32_t fp = (int32_t)s->motion.frame_pacing;
        if (tk_clamp_enum(&fp, k_enum_frame_pacing, TK_ARRAY_LEN(k_enum_frame_pacing),
                          TK_PACING_AUTO)) {
            s->motion.frame_pacing = (TkFramePacing)fp;
            clamped++;
        }
    }
    {
        int32_t rm = (int32_t)s->motion.reflex_mode;
        if (tk_clamp_enum(&rm, k_enum_reflex_mode, TK_ARRAY_LEN(k_enum_reflex_mode),
                          TK_REFLEX_OFF)) {
            s->motion.reflex_mode = (TkReflexMode)rm;
            clamped++;
        }
    }

    /* 3. Graphics */
    clamped += tk_clamp_i32(&s->graphics.internal_scale, 1, 8) ? 1u : 0u;
    {
        int32_t tf = (int32_t)s->graphics.texture_filter;
        if (tk_clamp_enum(&tf, k_enum_texture_filter, TK_ARRAY_LEN(k_enum_texture_filter),
                          TK_TEX_FILTER_SHARP_3D)) {
            s->graphics.texture_filter = (TkTextureFilter)tf;
            clamped++;
        }
    }
    {
        int32_t af = s->graphics.anisotropic_filtering;
        int32_t snapped = 16;
        if (af <= 1) snapped = 1;
        else if (af <= 2) snapped = 2;
        else if (af <= 4) snapped = 4;
        else if (af <= 8) snapped = 8;
        else snapped = 16;
        if (af != snapped) {
            s->graphics.anisotropic_filtering = snapped;
            clamped++;
        }
    }
    {
        int32_t aa = (int32_t)s->graphics.anti_aliasing;
        if (tk_clamp_enum(&aa, k_enum_anti_aliasing, TK_ARRAY_LEN(k_enum_anti_aliasing),
                          TK_AA_OFF)) {
            s->graphics.anti_aliasing = (TkAntiAliasing)aa;
            clamped++;
        }
    }
    {
        int32_t up = (int32_t)s->graphics.upscaler;
        if (tk_clamp_enum(&up, k_enum_upscaler, TK_ARRAY_LEN(k_enum_upscaler),
                          TK_UPSCALER_FSR1)) {
            s->graphics.upscaler = (TkUpscalerMode)up;
            clamped++;
        }
    }
    {
        int32_t uq = (int32_t)s->graphics.upscaler_quality;
        if (tk_clamp_enum(&uq, k_enum_upscaler_quality, TK_ARRAY_LEN(k_enum_upscaler_quality),
                          TK_UPSCALER_QUALITY)) {
            s->graphics.upscaler_quality = (TkUpscalerQuality)uq;
            clamped++;
        }
    }
    clamped += tk_clamp_i32(&s->graphics.sharpening, 0, 100) ? 1u : 0u;
    {
        int32_t ao = (int32_t)s->graphics.ambient_occlusion;
        if (tk_clamp_enum(&ao, k_enum_ao_quality, TK_ARRAY_LEN(k_enum_ao_quality),
                          TK_AO_HIGH)) {
            s->graphics.ambient_occlusion = (TkAoQuality)ao;
            clamped++;
        }
    }
    {
        int32_t gore = (int32_t)s->graphics.gore;
        if (tk_clamp_enum(&gore, k_enum_gore_mode, TK_ARRAY_LEN(k_enum_gore_mode),
                          TK_GORE_ORIGINAL)) {
            s->graphics.gore = (TkGoreMode)gore;
            clamped++;
        }
    }
    {
        int32_t dl = (int32_t)s->graphics.dynamic_lighting;
        if (tk_clamp_enum(&dl, k_enum_dynamic_lighting, TK_ARRAY_LEN(k_enum_dynamic_lighting),
                          TK_DYN_LIGHT_NEXTGEN_PBR)) {
            s->graphics.dynamic_lighting = (TkDynamicLightingMode)dl;
            clamped++;
        }
    }
    {
        int32_t rf = (int32_t)s->graphics.reflections;
        if (tk_clamp_enum(&rf, k_enum_reflections, TK_ARRAY_LEN(k_enum_reflections),
                          TK_REFL_SSR_FULL)) {
            s->graphics.reflections = (TkReflectionsMode)rf;
            clamped++;
        }
    }
    {
        int32_t vf = (int32_t)s->graphics.volumetric_fog;
        if (tk_clamp_enum(&vf, k_enum_volumetric_fog, TK_ARRAY_LEN(k_enum_volumetric_fog),
                          TK_VOL_FOG_ATMOSPHERIC)) {
            s->graphics.volumetric_fog = (TkVolumetricFogMode)vf;
            clamped++;
        }
    }
    clamped += tk_clamp_i32(&s->graphics.bloom_intensity, 0, 100) ? 1u : 0u;
    {
        int32_t tm = (int32_t)s->graphics.tonemap_mode;
        if (tk_clamp_enum(&tm, k_enum_tonemap_mode, TK_ARRAY_LEN(k_enum_tonemap_mode),
                          TK_TONEMAP_FILMIC_ACES)) {
            s->graphics.tonemap_mode = (TkTonemapMode)tm;
            clamped++;
        }
    }
    {
        int32_t crt = (int32_t)s->graphics.crt_filter;
        if (tk_clamp_enum(&crt, k_enum_crt_filter, TK_ARRAY_LEN(k_enum_crt_filter),
                          TK_CRT_OFF)) {
            s->graphics.crt_filter = (TkCrtFilter)crt;
            clamped++;
        }
    }
    {
        int32_t ff = (int32_t)s->graphics.film_filter;
        if (tk_clamp_enum(&ff, k_enum_film_filter, TK_ARRAY_LEN(k_enum_film_filter),
                          TK_FILM_SMOOTH)) {
            s->graphics.film_filter = (TkFilmFilter)ff;
            clamped++;
        }
    }
    s->graphics.quick_switch_key[TK_SETTINGS_BINDING_MAX - 1u] = '\0';
    if (tk_str_ieq(s->graphics.quick_switch_key, "F1")) {
        /* F1 is strictly reserved for PC SETTINGS; reject conflict cleanly. */
        tk_copy_str(s->graphics.quick_switch_key, TK_SETTINGS_BINDING_MAX,
                    TK_SETTINGS_DEFAULT_QUICK_SWITCH_KEY);
        clamped++;
    }

    s->graphics.custom_effects[TK_SETTINGS_BINDING_MAX - 1u] = '\0';

    /* 4. Audio */
    s->audio.output_device_id[TK_SETTINGS_DEVICE_ID_MAX - 1u] = '\0';
    clamped += tk_clamp_i32(&s->audio.master_volume, 0, 100) ? 1u : 0u;
    clamped += tk_clamp_i32(&s->audio.cdda_volume,   0, 100) ? 1u : 0u;
    clamped += tk_clamp_i32(&s->audio.spu_volume,    0, 100) ? 1u : 0u;
    clamped += tk_clamp_i32(&s->audio.movie_volume,  0, 100) ? 1u : 0u;
    clamped += tk_clamp_i32(&s->audio.buffer_ms,    10, 100) ? 1u : 0u;

    /* 5. Controls */
    for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) {
        TkSeatConfig *seat = &s->controls.seats[i];
        seat->preferred_device_guid[TK_SETTINGS_GUID_MAX - 1u] = '\0';
        seat->preferred_device_serial[TK_SETTINGS_SERIAL_MAX - 1u] = '\0';
        seat->alt_menu_chord_button[TK_SETTINGS_BINDING_MAX - 1u] = '\0';
        for (uint32_t b = 0; b < TK_PS1_BUTTON_COUNT; ++b) {
            seat->pad_bindings[b][TK_SETTINGS_BINDING_MAX - 1u] = '\0';
            seat->key_bindings[b][TK_SETTINGS_BINDING_MAX - 1u] = '\0';
        }
        clamped += tk_clamp_f32(&seat->stick_deadzone, 0.05f, 0.60f, 0.20f) ? 1u : 0u;
        clamped += tk_clamp_f32(&seat->stick_enter_threshold, 0.15f, 0.95f, 0.45f) ? 1u : 0u;
        if (seat->stick_enter_threshold < seat->stick_deadzone + 0.05f) {
            seat->stick_enter_threshold = seat->stick_deadzone + 0.05f;
            if (seat->stick_enter_threshold > 0.95f) seat->stick_enter_threshold = 0.95f;
            clamped++;
        }
        clamped += tk_clamp_f32(&seat->stick_exit_threshold, 0.05f, 0.90f, 0.30f) ? 1u : 0u;
        if (seat->stick_exit_threshold > seat->stick_enter_threshold - 0.05f) {
            seat->stick_exit_threshold = seat->stick_enter_threshold - 0.05f;
            if (seat->stick_exit_threshold < 0.05f) {
                seat->stick_exit_threshold = 0.05f;
            }
            clamped++;
        }
        if (seat->stick_exit_threshold < seat->stick_deadzone) {
            seat->stick_exit_threshold = seat->stick_deadzone;
            clamped++;
        }

        clamped += tk_clamp_f32(&seat->trigger_enter_threshold, 0.10f, 0.95f, 0.50f) ? 1u : 0u;
        clamped += tk_clamp_f32(&seat->trigger_exit_threshold,  0.05f, 0.90f, 0.30f) ? 1u : 0u;
        if (seat->trigger_exit_threshold > seat->trigger_enter_threshold - 0.05f) {
            seat->trigger_exit_threshold = seat->trigger_enter_threshold - 0.05f;
            if (seat->trigger_exit_threshold < 0.05f) {
                seat->trigger_exit_threshold = 0.05f;
            }
            clamped++;
        }
        clamped += tk_clamp_i32(&seat->rumble_strength, 0, 100) ? 1u : 0u;
    }
    {
        int32_t ps = (int32_t)s->controls.prompt_set;
        if (tk_clamp_enum(&ps, k_enum_prompt_set, TK_ARRAY_LEN(k_enum_prompt_set),
                          TK_PROMPT_XBOX)) {
            s->controls.prompt_set = (TkPromptSet)ps;
            clamped++;
        }
    }

    /* 6. Interface & Accessibility */
    clamped += tk_clamp_f32(&s->ui.hud_scale,     0.8f,  1.4f,  1.0f) ? 1u : 0u;
    clamped += tk_clamp_f32(&s->ui.safe_area_pct, 0.0f,  10.0f, 0.0f) ? 1u : 0u;
    clamped += tk_clamp_f32(&s->ui.text_scale,    0.75f, 1.5f,  1.0f) ? 1u : 0u;
    s->ui.menu_focus[TK_SETTINGS_BINDING_MAX - 1u] = '\0';

    /* 7. System */
    s->system.language[TK_SETTINGS_LANG_MAX - 1u] = '\0';
    if (s->system.language[0] == '\0') {
        tk_copy_str(s->system.language, TK_SETTINGS_LANG_MAX, "en-US");
        clamped++;
    }
    if (tk_sanitize_profile_name(s->system.profile_name, TK_SETTINGS_PROFILE_MAX)) {
        clamped++;
    }
    clamped += tk_clamp_i32(&s->system.active_save_slot, 1, 3) ? 1u : 0u;

    /* MULTIPLAYER: both go over a wire, so only plain characters; the server without a space. */
    s->online.player_name[TK_SETTINGS_BINDING_MAX - 1u] = '\0';
    s->online.server[TK_SETTINGS_SERVER_MAX - 1u]       = '\0';
    for (const char *c = s->online.player_name; *c; ++c) {
        if (*c < 32 || *c > 126 || *c == '|') {
            s->online.player_name[0] = '\0';
            clamped++;
            break;
        }
    }
    for (const char *c = s->online.server; *c; ++c) {
        if (*c <= 32 || *c > 126) {
            s->online.server[0] = '\0';
            clamped++;
            break;
        }
    }

    return clamped;
}

void tk_settings_clamp_gpu_limits(TkSettings *settings, int32_t max_internal_scale) {
    if (!settings) {
        return;
    }
    int32_t limit = max_internal_scale;
    if (limit < 1) {
        limit = 1;
    }
    if (limit > 8) {
        limit = 8;
    }
    if (settings->graphics.internal_scale > limit) {
        settings->graphics.internal_scale = limit;
    }
    if (settings->graphics.internal_scale < 1) {
        settings->graphics.internal_scale = 1;
    }
}

bool tk_settings_effective_vsync(const TkSettings *settings) {
    if (!settings) {
        return true;
    }
    if (settings->motion.motion_mode == TK_MOTION_UNCAPPED) {
        return false;
    }
    return settings->motion.vsync;
}

void tk_settings_apply_safe_start(TkSettings *s) {
    if (!s) {
        return;
    }
    /* Reset presentation to Original recovery baseline */
    s->presentation = TK_PRESENTATION_ORIGINAL;

    /* Reset display to safe primary windowed 1280x720 4:3 SDR */
    s->display.monitor_index        = 0;
    s->display.window_mode          = TK_WINDOW_WINDOWED;
    s->display.window_width         = 1280;
    s->display.window_height        = 720;
    s->display.window_x             = TK_WINDOW_POS_AUTO;
    s->display.window_y             = TK_WINDOW_POS_AUTO;
    s->display.window_maximized     = false;
    s->display.aspect_mode          = TK_ASPECT_ORIGINAL_4_3;
    s->display.hud_safe_width       = TK_HUD_SAFE_16_9;
    s->display.ui_scale             = 1.0f;
    s->display.hud_inset            = 0.0f;
    s->display.hdr_mode             = TK_HDR_SDR;
    s->display.hdr_paper_white_nits = 200.0f;
    s->display.hdr_peak_nits        = 1000.0f;
    s->display.hdr_ui_brightness    = 1.0f;
    s->display.brightness           = 1.0f;
    s->display.gamma                = 1.0f;

    /* Reset motion to safe original cadence with VSync & Reflex Off */
    s->motion.motion_mode  = TK_MOTION_ORIGINAL;
    s->motion.vsync        = true;
    s->motion.frame_pacing = TK_PACING_AUTO;
    s->motion.low_latency  = false;
    s->motion.reflex_mode  = TK_REFLEX_OFF;

    /* Reset renderer enhancements to conservative 1x baseline */
    s->graphics.internal_scale        = 1;
    s->graphics.texture_filter        = TK_TEX_FILTER_NEAREST;
    s->graphics.anisotropic_filtering = 1;
    s->graphics.anti_aliasing         = TK_AA_OFF;
    s->graphics.pgxp_stabilize        = false;
    s->graphics.perspective_correct   = false;
    s->graphics.pgxp_depth_buffer     = false;
    s->graphics.dithering             = true;
    s->graphics.upscaler              = TK_UPSCALER_OFF;
    s->graphics.sharpening            = 0;
    s->graphics.ambient_occlusion     = TK_AO_OFF;
    s->graphics.dynamic_lighting      = TK_DYN_LIGHT_OFF;
    s->graphics.path_tracing          = false;
    s->graphics.gore                  = TK_GORE_ORIGINAL;
    s->graphics.hud_remaster          = false;
    s->graphics.reflections           = TK_REFL_OFF;
    s->graphics.volumetric_fog        = TK_VOL_FOG_OFF;
    s->graphics.bloom_intensity       = 0;
    s->graphics.tonemap_mode          = TK_TONEMAP_NEUTRAL_PBR;
    s->graphics.crt_filter            = TK_CRT_OFF;
    s->graphics.film_filter           = TK_FILM_NEAREST;
    s->graphics.hd_pack_enabled       = false;

    /* Intentionally preserve controls (seats, bindings, thresholds, rumble, prompts),
     * audio, interface/accessibility, quick_switch_key, and system profile / save
     * settings untouched. */
}

/* ============================================================================
 * Metadata introspection & apply dispatch
 * ============================================================================ */

const TkSettingMeta *tk_settings_meta_table(size_t *out_count) {
    if (out_count) {
        *out_count = TK_ARRAY_LEN(k_settings_meta);
    }
    return k_settings_meta;
}

const TkSettingMeta *tk_settings_find_meta(const char *key) {
    if (!key) {
        return NULL;
    }
    for (size_t i = 0; i < TK_ARRAY_LEN(k_settings_meta); ++i) {
        if (strcmp(k_settings_meta[i].key, key) == 0) {
            return &k_settings_meta[i];
        }
    }
    return NULL;
}

size_t tk_settings_meta_for_page(TkSettingPage page,
                                 const TkSettingMeta **out_list,
                                 size_t max_items) {
    size_t count = 0;
    for (size_t i = 0; i < TK_ARRAY_LEN(k_settings_meta); ++i) {
        if (k_settings_meta[i].page == page) {
            if (out_list && count < max_items) {
                out_list[count] = &k_settings_meta[i];
            }
            count++;
        }
    }
    return count;
}

const char *tk_settings_page_name(TkSettingPage page) {
    switch (page) {
    case TK_PAGE_VIDEO:    return "Video";
    case TK_PAGE_AUDIO:    return "Audio";
    case TK_PAGE_CONTROLS: return "Controls";
    case TK_PAGE_SYSTEM:   return "System";
    case TK_PAGE_CHEATS:   return "Cheats";
    case TK_PAGE_COUNT:
    default:               return "Unknown";
    }
}

bool tk_settings_seat_keyboard(const TkControlsSettings *controls, uint32_t seat) {
    if (!controls || seat >= TK_SETTINGS_MAX_SEATS) return false;
    if (controls->seats[seat].keyboard_fallback) return true;
    for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) {
        if (controls->seats[i].keyboard_fallback) return false;
    }
    return seat == 0u;
}

const char *tk_settings_ps1_button_name(TkPs1Button btn) {
    if ((uint32_t)btn < TK_PS1_BUTTON_COUNT) {
        return k_ps1_button_labels[(uint32_t)btn];
    }
    return "Unknown";
}

const char *tk_presentation_to_token(TkPresentationChoice choice) {
    return (choice == TK_PRESENTATION_REMASTER) ? "remaster" : "original";
}

bool tk_presentation_from_token(const char *token, TkPresentationChoice *out_choice) {
    if (out_choice) {
        *out_choice = TK_PRESENTATION_ORIGINAL;
    }
    if (!token || token[0] == '\0') {
        return false;
    }
    if (tk_str_ieq(token, "original")) {
        if (out_choice) *out_choice = TK_PRESENTATION_ORIGINAL;
        return true;
    }
    if (tk_str_ieq(token, "remaster")) {
        if (out_choice) *out_choice = TK_PRESENTATION_REMASTER;
        return true;
    }
    /* Strictly reject any 3rd presentation value / developer diagnostic name. */
    return false;
}

TkPresentationChoice tk_presentation_toggle(TkPresentationChoice current) {
    return (current == TK_PRESENTATION_REMASTER)
               ? TK_PRESENTATION_ORIGINAL
               : TK_PRESENTATION_REMASTER;
}

const char *tk_aspect_mode_label(TkAspectMode mode) {
    for (size_t i = 0; i < TK_ARRAY_LEN(k_enum_aspect_mode); ++i) {
        if (k_enum_aspect_mode[i].value == (int32_t)mode) {
            return k_enum_aspect_mode[i].label;
        }
    }
    return "4:3";
}

bool tk_aspect_mode_from_token(const char *token, TkAspectMode *out_mode) {
    if (!token || token[0] == '\0') {
        return false;
    }
    int32_t ev = 0;
    if (tk_enum_from_token(token, k_enum_aspect_mode, TK_ARRAY_LEN(k_enum_aspect_mode), &ev)) {
        if (out_mode) *out_mode = (TkAspectMode)ev;
        return true;
    }
    /* Named migration of legacy aspect-ratio values (remaster.md M4). */
    if (tk_str_ieq(token, "faithful") || tk_str_ieq(token, "original") ||
        tk_str_ieq(token, "original_4_3") || tk_str_ieq(token, "4x3")) {
        if (out_mode) *out_mode = TK_ASPECT_ORIGINAL_4_3;
        return true;
    }
    if (tk_str_ieq(token, "enhanced_16_9") || tk_str_ieq(token, "wide") ||
        tk_str_ieq(token, "widescreen") || tk_str_ieq(token, "16x9")) {
        if (out_mode) *out_mode = TK_ASPECT_ENHANCED_16_9;
        return true;
    }
    if (tk_str_ieq(token, "ultrawide") || tk_str_ieq(token, "wide_21_9") ||
        tk_str_ieq(token, "21x9") || tk_str_ieq(token, "64:27")) {
        if (out_mode) *out_mode = TK_ASPECT_21_9;
        return true;
    }
    if (tk_str_ieq(token, "super_ultrawide") || tk_str_ieq(token, "superwide") ||
        tk_str_ieq(token, "wide_32_9") || tk_str_ieq(token, "32x9")) {
        if (out_mode) *out_mode = TK_ASPECT_32_9;
        return true;
    }
    if (tk_str_ieq(token, "adaptive") || tk_str_ieq(token, "adaptive_fit") ||
        tk_str_ieq(token, "auto") || tk_str_ieq(token, "fill")) {
        if (out_mode) *out_mode = TK_ASPECT_FIT;
        return true;
    }
    return false;
}

const char *tk_hdr_mode_label(TkHdrMode mode) {
    for (size_t i = 0; i < TK_ARRAY_LEN(k_enum_hdr_mode); ++i) {
        if (k_enum_hdr_mode[i].value == (int32_t)mode) {
            return k_enum_hdr_mode[i].label;
        }
    }
    return "SDR";
}

const char *tk_gore_mode_label(TkGoreMode mode) {
    for (size_t i = 0; i < TK_ARRAY_LEN(k_enum_gore_mode); ++i) {
        if (k_enum_gore_mode[i].value == (int32_t)mode) {
            return k_enum_gore_mode[i].label;
        }
    }
    return "Off";
}

bool tk_settings_is_available(const TkSettingMeta *meta, TkSettingContext ctx) {
    if (!meta) {
        return false;
    }
    if (ctx == TK_CONTEXT_HOST_IMPORT && meta->game_only) {
        return false;
    }
    return true;
}

const char *tk_settings_unavailable_reason(const TkSettingMeta *meta, TkSettingContext ctx) {
    if (!meta) {
        return "Unknown setting.";
    }
    if (ctx == TK_CONTEXT_HOST_IMPORT && meta->game_only) {
        return "Available once the game is running.";
    }
    return NULL;
}

static bool tk_meta_field_changed(const TkSettings *a, const TkSettings *b, const TkSettingMeta *m) {
    const uint8_t *pa = (const uint8_t *)a + m->offset;
    const uint8_t *pb = (const uint8_t *)b + m->offset;

    switch (m->type) {
    case TK_SETTING_TYPE_BOOL: {
        bool va = false, vb = false;
        memcpy(&va, pa, sizeof(bool));
        memcpy(&vb, pb, sizeof(bool));
        return va != vb;
    }
    case TK_SETTING_TYPE_INT:
    case TK_SETTING_TYPE_ENUM: {
        int32_t va = 0, vb = 0;
        memcpy(&va, pa, sizeof(int32_t));
        memcpy(&vb, pb, sizeof(int32_t));
        return va != vb;
    }
    case TK_SETTING_TYPE_FLOAT: {
        float va = 0.0f, vb = 0.0f;
        memcpy(&va, pa, sizeof(float));
        memcpy(&vb, pb, sizeof(float));
        return fabsf(va - vb) > 1e-5f;
    }
    case TK_SETTING_TYPE_STRING:
        return strncmp((const char *)pa, (const char *)pb, m->size) != 0;
    default:
        return false;
    }
}

bool tk_settings_diff_and_apply(const TkSettings *previous,
                                const TkSettings *current,
                                TkSettingApplyFn apply_fn,
                                void *user_data) {
    if (!previous || !current) {
        return false;
    }
    bool restart_required = false;
    for (size_t i = 0; i < TK_ARRAY_LEN(k_settings_meta); ++i) {
        const TkSettingMeta *m = &k_settings_meta[i];
        if (tk_meta_field_changed(previous, current, m)) {
            if (m->requires_restart) {
                restart_required = true;
            }
            if (apply_fn) {
                apply_fn(current, m, user_data);
            }
        }
    }
    return restart_required;
}

/* ============================================================================
 * Display 15-second preview state machine
 * ============================================================================ */

void tk_settings_preview_init(TkDisplayPreview *preview) {
    if (!preview) {
        return;
    }
    memset(preview, 0, sizeof(*preview));
    preview->state = TK_PREVIEW_IDLE;
    preview->timeout_sec = TK_SETTINGS_PREVIEW_SECONDS;
    preview->remaining_sec = 0.0;
}

bool tk_settings_begin_preview(TkDisplayPreview *preview,
                               TkSettings *live,
                               const TkDisplaySettings *candidate) {
    if (!preview || !live || !candidate) {
        return false;
    }
    /* If already previewing, retain the original last-confirmed baseline so chained
     * unconfirmed display tweaks still revert cleanly back to last known-good. */
    if (preview->state != TK_PREVIEW_ACTIVE) {
        preview->committed = live->display;
        tk_validate_display(&preview->committed);
    }

    TkDisplaySettings validated = *candidate;
    tk_validate_display(&validated);

    preview->candidate     = validated;
    preview->timeout_sec   = TK_SETTINGS_PREVIEW_SECONDS;
    preview->remaining_sec = TK_SETTINGS_PREVIEW_SECONDS;
    preview->state         = TK_PREVIEW_ACTIVE;
    live->display          = validated;
    return true;
}

TkPreviewState tk_settings_tick_preview(TkDisplayPreview *preview,
                                        TkSettings *live,
                                        double dt_sec) {
    if (!preview || !live) {
        return TK_PREVIEW_IDLE;
    }
    if (preview->state != TK_PREVIEW_ACTIVE) {
        return preview->state;
    }
    if (!isfinite(dt_sec) || dt_sec < 0.0) {
        dt_sec = 0.0;
    }

    preview->remaining_sec -= dt_sec;
    if (preview->remaining_sec <= 0.0) {
        preview->remaining_sec = 0.0;
        live->display = preview->committed;
        preview->state = TK_PREVIEW_REVERTED_TIMEOUT;
    }
    return preview->state;
}

bool tk_settings_confirm_preview(TkDisplayPreview *preview, TkSettings *live) {
    if (!preview || !live || preview->state != TK_PREVIEW_ACTIVE) {
        return false;
    }
    tk_validate_display(&live->display);
    preview->committed     = live->display;
    preview->candidate     = live->display;
    preview->remaining_sec = 0.0;
    preview->state         = TK_PREVIEW_CONFIRMED;
    return true;
}

bool tk_settings_revert_preview(TkDisplayPreview *preview, TkSettings *live) {
    if (!preview || !live || preview->state != TK_PREVIEW_ACTIVE) {
        return false;
    }
    live->display          = preview->committed;
    preview->remaining_sec = 0.0;
    preview->state         = TK_PREVIEW_REVERTED_USER;
    return true;
}

/* ============================================================================
 * Locale-independent TOML serialization & parsing
 * ============================================================================ */

typedef struct TkStrBuf {
    char *data;
    size_t cap;
    size_t len;
} TkStrBuf;

static void tk_sb_append_mem(TkStrBuf *sb, const char *s, size_t n) {
    if (sb->data && sb->cap > 0) {
        size_t avail = (sb->len < sb->cap - 1u) ? (sb->cap - 1u - sb->len) : 0u;
        size_t copy = (n < avail) ? n : avail;
        if (copy > 0) {
            memcpy(sb->data + sb->len, s, copy);
        }
    }
    sb->len += n;
}

static void tk_sb_append_str(TkStrBuf *sb, const char *s) {
    tk_sb_append_mem(sb, s, strlen(s));
}

static void tk_sb_append_char(TkStrBuf *sb, char c) {
    tk_sb_append_mem(sb, &c, 1u);
}

static void tk_sb_append_i32(TkStrBuf *sb, int32_t v) {
    char tmp[32];
    int n = snprintf(tmp, sizeof(tmp), "%d", (int)v);
    if (n > 0) {
        tk_sb_append_mem(sb, tmp, (size_t)n);
    }
}

static void tk_sb_append_u32(TkStrBuf *sb, uint32_t v) {
    char tmp[32];
    int n = snprintf(tmp, sizeof(tmp), "%u", (unsigned)v);
    if (n > 0) {
        tk_sb_append_mem(sb, tmp, (size_t)n);
    }
}

/* Locale-independent 3-decimal float formatter (always emits '.' separator). */
static void tk_sb_append_float(TkStrBuf *sb, float val) {
    if (!isfinite(val)) {
        val = 0.0f;
    }
    bool neg = (val < 0.0f);
    double mag = fabs((double)val);
    uint64_t scaled = (uint64_t)floor(mag * 1000.0 + 0.5);
    uint64_t whole = scaled / 1000u;
    uint64_t frac  = scaled % 1000u;
    char tmp[64];
    int n = snprintf(tmp, sizeof(tmp), "%s%llu.%03llu",
                     (neg && scaled != 0u) ? "-" : "",
                     (unsigned long long)whole,
                     (unsigned long long)frac);
    if (n > 0) {
        tk_sb_append_mem(sb, tmp, (size_t)n);
    }
}

static void tk_sb_append_quoted(TkStrBuf *sb, const char *s) {
    tk_sb_append_char(sb, '"');
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; ++p) {
            unsigned char c = *p;
            if (c == '\\') {
                tk_sb_append_mem(sb, "\\\\", 2u);
            } else if (c == '"') {
                tk_sb_append_mem(sb, "\\\"", 2u);
            } else if (c == '\n') {
                tk_sb_append_mem(sb, "\\n", 2u);
            } else if (c == '\r') {
                tk_sb_append_mem(sb, "\\r", 2u);
            } else if (c == '\t') {
                tk_sb_append_mem(sb, "\\t", 2u);
            } else if (c >= 0x20u) {
                tk_sb_append_char(sb, (char)c);
            }
        }
    }
    tk_sb_append_char(sb, '"');
}

static void tk_sb_kv_bool(TkStrBuf *sb, const char *k, bool v) {
    tk_sb_append_str(sb, k);
    tk_sb_append_str(sb, " = ");
    tk_sb_append_str(sb, v ? "true\n" : "false\n");
}

static void tk_sb_kv_i32(TkStrBuf *sb, const char *k, int32_t v) {
    tk_sb_append_str(sb, k);
    tk_sb_append_str(sb, " = ");
    tk_sb_append_i32(sb, v);
    tk_sb_append_char(sb, '\n');
}

static void tk_sb_kv_float(TkStrBuf *sb, const char *k, float v) {
    tk_sb_append_str(sb, k);
    tk_sb_append_str(sb, " = ");
    tk_sb_append_float(sb, v);
    tk_sb_append_char(sb, '\n');
}

static void tk_sb_kv_str(TkStrBuf *sb, const char *k, const char *v) {
    tk_sb_append_str(sb, k);
    tk_sb_append_str(sb, " = ");
    tk_sb_append_quoted(sb, v);
    tk_sb_append_char(sb, '\n');
}

static void tk_sb_kv_winpos(TkStrBuf *sb, const char *k, int32_t v) {
    if (v == TK_WINDOW_POS_AUTO) {
        tk_sb_kv_str(sb, k, "auto");
    } else {
        tk_sb_kv_i32(sb, k, v);
    }
}

size_t tk_settings_serialize(const TkSettings *settings, char *buf, size_t buf_size) {
    if (!settings) {
        return 0;
    }

    TkSettings clean = *settings;
    tk_settings_validate(&clean);
    clean.schema_version = TK_SETTINGS_SCHEMA_VERSION;

    TkStrBuf sb;
    sb.data = buf;
    sb.cap  = buf_size;
    sb.len  = 0;

    tk_sb_append_str(&sb, "# Thrill Kill PC Settings\n");
    tk_sb_append_str(&sb, "schema_version = ");
    tk_sb_append_u32(&sb, clean.schema_version);
    tk_sb_append_char(&sb, '\n');
    tk_sb_kv_str(&sb, "presentation", tk_presentation_to_token(clean.presentation));
    tk_sb_append_str(&sb, "\n[display]\n");

    tk_sb_kv_i32(&sb, "monitor_index", clean.display.monitor_index);
    tk_sb_kv_str(&sb, "window_mode",
                 tk_enum_to_token((int32_t)clean.display.window_mode,
                                  k_enum_window_mode, TK_ARRAY_LEN(k_enum_window_mode)));
    tk_sb_kv_i32(&sb, "window_width", clean.display.window_width);
    tk_sb_kv_i32(&sb, "window_height", clean.display.window_height);
    tk_sb_kv_winpos(&sb, "window_x", clean.display.window_x);
    tk_sb_kv_winpos(&sb, "window_y", clean.display.window_y);
    tk_sb_kv_bool(&sb, "window_maximized", clean.display.window_maximized);
    tk_sb_kv_str(&sb, "aspect_mode",
                 tk_enum_to_token((int32_t)clean.display.aspect_mode,
                                  k_enum_aspect_mode, TK_ARRAY_LEN(k_enum_aspect_mode)));
    tk_sb_kv_str(&sb, "hud_safe_width",
                 tk_enum_to_token((int32_t)clean.display.hud_safe_width,
                                  k_enum_hud_safe_width, TK_ARRAY_LEN(k_enum_hud_safe_width)));
    tk_sb_kv_float(&sb, "ui_scale", clean.display.ui_scale);
    tk_sb_kv_float(&sb, "hud_inset", clean.display.hud_inset);
    tk_sb_kv_str(&sb, "hdr_mode",
                 tk_enum_to_token((int32_t)clean.display.hdr_mode,
                                  k_enum_hdr_mode, TK_ARRAY_LEN(k_enum_hdr_mode)));
    tk_sb_kv_float(&sb, "hdr_paper_white_nits", clean.display.hdr_paper_white_nits);
    tk_sb_kv_float(&sb, "hdr_peak_nits", clean.display.hdr_peak_nits);
    tk_sb_kv_float(&sb, "hdr_ui_brightness", clean.display.hdr_ui_brightness);
    tk_sb_kv_float(&sb, "brightness", clean.display.brightness);
    tk_sb_kv_float(&sb, "gamma", clean.display.gamma);

    tk_sb_append_str(&sb, "\n[motion]\n");
    tk_sb_kv_str(&sb, "motion_mode",
                 tk_enum_to_token((int32_t)clean.motion.motion_mode,
                                  k_enum_motion_mode, TK_ARRAY_LEN(k_enum_motion_mode)));
    tk_sb_kv_i32(&sb, "custom_fps_cap", clean.motion.custom_fps_cap);
    tk_sb_kv_bool(&sb, "vsync", clean.motion.vsync);
    tk_sb_kv_str(&sb, "frame_pacing",
                 tk_enum_to_token((int32_t)clean.motion.frame_pacing,
                                  k_enum_frame_pacing, TK_ARRAY_LEN(k_enum_frame_pacing)));
    tk_sb_kv_bool(&sb, "low_latency", clean.motion.low_latency);
    tk_sb_kv_str(&sb, "reflex_mode",
                 tk_enum_to_token((int32_t)clean.motion.reflex_mode,
                                  k_enum_reflex_mode, TK_ARRAY_LEN(k_enum_reflex_mode)));

    tk_sb_append_str(&sb, "\n[graphics]\n");
    tk_sb_kv_i32(&sb, "internal_scale", clean.graphics.internal_scale);
    tk_sb_kv_str(&sb, "texture_filter",
                 tk_enum_to_token((int32_t)clean.graphics.texture_filter,
                                  k_enum_texture_filter, TK_ARRAY_LEN(k_enum_texture_filter)));
    tk_sb_kv_i32(&sb, "anisotropic_filtering", clean.graphics.anisotropic_filtering);
    tk_sb_kv_str(&sb, "anti_aliasing",
                 tk_enum_to_token((int32_t)clean.graphics.anti_aliasing,
                                  k_enum_anti_aliasing, TK_ARRAY_LEN(k_enum_anti_aliasing)));
    tk_sb_kv_bool(&sb, "pgxp_stabilize", clean.graphics.pgxp_stabilize);
    tk_sb_kv_bool(&sb, "perspective_correct", clean.graphics.perspective_correct);
    tk_sb_kv_bool(&sb, "pgxp_depth_buffer", clean.graphics.pgxp_depth_buffer);
    tk_sb_kv_bool(&sb, "dithering", clean.graphics.dithering);
    tk_sb_kv_str(&sb, "upscaler",
                 tk_enum_to_token((int32_t)clean.graphics.upscaler,
                                  k_enum_upscaler, TK_ARRAY_LEN(k_enum_upscaler)));
    tk_sb_kv_str(&sb, "upscaler_quality",
                 tk_enum_to_token((int32_t)clean.graphics.upscaler_quality,
                                  k_enum_upscaler_quality, TK_ARRAY_LEN(k_enum_upscaler_quality)));
    tk_sb_kv_i32(&sb, "sharpening", clean.graphics.sharpening);
    tk_sb_kv_str(&sb, "ambient_occlusion",
                 tk_enum_to_token((int32_t)clean.graphics.ambient_occlusion,
                                  k_enum_ao_quality, TK_ARRAY_LEN(k_enum_ao_quality)));
    tk_sb_kv_str(&sb, "dynamic_lighting",
                 tk_enum_to_token((int32_t)clean.graphics.dynamic_lighting,
                                  k_enum_dynamic_lighting, TK_ARRAY_LEN(k_enum_dynamic_lighting)));
    tk_sb_kv_bool(&sb, "path_tracing", clean.graphics.path_tracing);
    tk_sb_kv_str(&sb, "gore",
                 tk_enum_to_token((int32_t)clean.graphics.gore,
                                  k_enum_gore_mode, TK_ARRAY_LEN(k_enum_gore_mode)));
    tk_sb_kv_bool(&sb, "hud_remaster", clean.graphics.hud_remaster);
    tk_sb_kv_str(&sb, "reflections",
                 tk_enum_to_token((int32_t)clean.graphics.reflections,
                                  k_enum_reflections, TK_ARRAY_LEN(k_enum_reflections)));
    tk_sb_kv_str(&sb, "volumetric_fog",
                 tk_enum_to_token((int32_t)clean.graphics.volumetric_fog,
                                  k_enum_volumetric_fog, TK_ARRAY_LEN(k_enum_volumetric_fog)));
    tk_sb_kv_i32(&sb, "bloom_intensity", clean.graphics.bloom_intensity);
    tk_sb_kv_str(&sb, "tonemap_mode",
                 tk_enum_to_token((int32_t)clean.graphics.tonemap_mode,
                                  k_enum_tonemap_mode, TK_ARRAY_LEN(k_enum_tonemap_mode)));
    tk_sb_kv_str(&sb, "crt_filter",
                 tk_enum_to_token((int32_t)clean.graphics.crt_filter,
                                  k_enum_crt_filter, TK_ARRAY_LEN(k_enum_crt_filter)));
    tk_sb_kv_str(&sb, "film_filter",
                 tk_enum_to_token((int32_t)clean.graphics.film_filter,
                                  k_enum_film_filter, TK_ARRAY_LEN(k_enum_film_filter)));
    tk_sb_kv_bool(&sb, "hd_pack_enabled", clean.graphics.hd_pack_enabled);
    tk_sb_kv_str(&sb, "quick_switch_key", clean.graphics.quick_switch_key);
    tk_sb_kv_str(&sb, "custom_effects", clean.graphics.custom_effects);

    tk_sb_append_str(&sb, "\n[audio]\n");
    tk_sb_kv_str(&sb, "output_device_id", clean.audio.output_device_id);
    tk_sb_kv_i32(&sb, "master_volume", clean.audio.master_volume);
    tk_sb_kv_i32(&sb, "cdda_volume", clean.audio.cdda_volume);
    tk_sb_kv_i32(&sb, "spu_volume", clean.audio.spu_volume);
    tk_sb_kv_i32(&sb, "movie_volume", clean.audio.movie_volume);
    tk_sb_kv_bool(&sb, "mute", clean.audio.mute);
    tk_sb_kv_i32(&sb, "buffer_ms", clean.audio.buffer_ms);
    tk_sb_kv_bool(&sb, "mute_on_focus_loss", clean.audio.mute_on_focus_loss);
    tk_sb_kv_bool(&sb, "limiter", clean.audio.limiter);
    tk_sb_kv_bool(&sb, "menu_sounds", clean.audio.menu_sounds);
    tk_sb_kv_bool(&sb, "enhanced", clean.audio.enhanced);

    tk_sb_append_str(&sb, "\n[controls]\n");
    tk_sb_kv_str(&sb, "prompt_set",
                 tk_enum_to_token((int32_t)clean.controls.prompt_set,
                                  k_enum_prompt_set, TK_ARRAY_LEN(k_enum_prompt_set)));
    tk_sb_kv_bool(&sb, "menu_mouse", clean.controls.mouse_ui_nav);
    tk_sb_kv_i32(&sb, "layouts_told", clean.controls.layouts_told);

    for (uint32_t i = 0; i < TK_SETTINGS_MAX_SEATS; ++i) {
        const TkSeatConfig *seat = &clean.controls.seats[i];
        char hdr[32];
        snprintf(hdr, sizeof(hdr), "\n[controls.seat_%u]\n", (unsigned)(i + 1u));
        tk_sb_append_str(&sb, hdr);
        tk_sb_kv_str(&sb, "preferred_device_guid", seat->preferred_device_guid);
        tk_sb_kv_str(&sb, "preferred_device_serial", seat->preferred_device_serial);
        tk_sb_kv_bool(&sb, "keyboard_fallback", seat->keyboard_fallback);
        tk_sb_kv_float(&sb, "stick_deadzone", seat->stick_deadzone);
        tk_sb_kv_float(&sb, "stick_enter_threshold", seat->stick_enter_threshold);
        tk_sb_kv_float(&sb, "stick_exit_threshold", seat->stick_exit_threshold);
        tk_sb_kv_float(&sb, "trigger_enter_threshold", seat->trigger_enter_threshold);
        tk_sb_kv_float(&sb, "trigger_exit_threshold", seat->trigger_exit_threshold);
        tk_sb_kv_i32(&sb, "rumble_strength", seat->rumble_strength);
        tk_sb_kv_str(&sb, "alt_menu_chord_button", seat->alt_menu_chord_button);

        for (uint32_t b = 0; b < TK_PS1_BUTTON_COUNT; ++b) {
            char kbuf[32];
            snprintf(kbuf, sizeof(kbuf), "pad_%s", k_ps1_button_keys[b]);
            tk_sb_kv_str(&sb, kbuf, seat->pad_bindings[b]);
        }
        for (uint32_t b = 0; b < TK_PS1_BUTTON_COUNT; ++b) {
            char kbuf[32];
            snprintf(kbuf, sizeof(kbuf), "key_%s", k_ps1_button_keys[b]);
            tk_sb_kv_str(&sb, kbuf, seat->key_bindings[b]);
        }
    }

    tk_sb_append_str(&sb, "\n[ui]\n");
    tk_sb_kv_float(&sb, "hud_scale", clean.ui.hud_scale);
    tk_sb_kv_float(&sb, "safe_area_pct", clean.ui.safe_area_pct);
    tk_sb_kv_float(&sb, "text_scale", clean.ui.text_scale);
    tk_sb_kv_bool(&sb, "high_contrast", clean.ui.high_contrast);
    tk_sb_kv_bool(&sb, "reduce_flashes", clean.ui.reduce_flashes);
    tk_sb_kv_bool(&sb, "reduce_camera_shake", clean.ui.reduce_camera_shake);
    tk_sb_kv_bool(&sb, "subtitles", clean.ui.subtitles);
    tk_sb_kv_bool(&sb, "pause_on_focus_loss", clean.ui.pause_on_focus_loss);
    tk_sb_kv_str(&sb, "menu_focus", clean.ui.menu_focus);

    tk_sb_append_str(&sb, "\n[system]\n");
    tk_sb_kv_str(&sb, "language", clean.system.language);
    tk_sb_kv_str(&sb, "profile_name", clean.system.profile_name);
    tk_sb_kv_bool(&sb, "show_fps_overlay", clean.system.show_fps_overlay);
    tk_sb_kv_bool(&sb, "diagnostics_enabled", clean.system.diagnostics_enabled);
    tk_sb_kv_bool(&sb, "fast_loading", clean.system.fast_loading);
    tk_sb_kv_bool(&sb, "native_pc_saves", clean.system.native_pc_saves);
    tk_sb_kv_bool(&sb, "auto_save", clean.system.auto_save);
    tk_sb_kv_i32(&sb, "active_save_slot", clean.system.active_save_slot);

    tk_sb_append_str(&sb, "\n[online]\n");
    tk_sb_kv_str(&sb, "player_name", clean.online.player_name);
    tk_sb_kv_str(&sb, "server", clean.online.server);

    tk_sb_append_str(&sb, "\n[cheats]\n");
    tk_sb_kv_bool(&sb, "unlock_costumes", clean.cheats.unlock_costumes);
    tk_sb_kv_bool(&sb, "unlock_characters", clean.cheats.unlock_characters);
    tk_sb_kv_bool(&sb, "ai_thrill_kills", clean.cheats.ai_thrill_kills);

    /* Explicit end-of-file completeness marker to detect clean-newline truncations
     * while preserving compatibility with human edits in the body above. */
    tk_sb_append_str(&sb, "\n[meta]\ncomplete = true\n");

    if (sb.data && sb.cap > 0) {
        size_t term = (sb.len < sb.cap - 1u) ? sb.len : (sb.cap - 1u);
        sb.data[term] = '\0';
    }
    return sb.len;
}

/* ---- Strict TOML value parsers ---- */

static bool tk_parse_bool_strict(const char *s, bool *out) {
    if (strcmp(s, "true") == 0) {
        *out = true;
        return true;
    }
    if (strcmp(s, "false") == 0) {
        *out = false;
        return true;
    }
    return false;
}

static bool tk_parse_i32_strict(const char *s, int32_t *out) {
    if (!s || *s == '\0') {
        return false;
    }
    const char *p = s;
    bool neg = false;
    if (*p == '-') {
        neg = true;
        ++p;
    } else if (*p == '+') {
        ++p;
    }
    if (!isdigit((unsigned char)*p)) {
        return false;
    }
    int64_t acc = 0;
    while (*p != '\0') {
        if (!isdigit((unsigned char)*p)) {
            return false;
        }
        int digit = *p - '0';
        if (acc < (INT64_MAX - 9) / 10) {
            acc = acc * 10 + digit;
        } else {
            acc = INT64_MAX;
        }
        ++p;
    }
    int64_t val = neg ? -acc : acc;
    if (val < (int64_t)INT32_MIN) {
        val = (int64_t)INT32_MIN;
    } else if (val > (int64_t)INT32_MAX) {
        val = (int64_t)INT32_MAX;
    }
    *out = (int32_t)val;
    return true;
}

/* Locale-independent ASCII floating-point parser (requires '.' as decimal point). */
static bool tk_parse_float_strict(const char *s, float *out) {
    if (!s || *s == '\0') {
        return false;
    }
    const char *p = s;
    double sign = 1.0;
    if (*p == '-') {
        sign = -1.0;
        ++p;
    } else if (*p == '+') {
        ++p;
    }

    bool has_digits = false;
    double val = 0.0;
    while (isdigit((unsigned char)*p)) {
        has_digits = true;
        val = val * 10.0 + (double)(*p - '0');
        ++p;
    }
    if (*p == '.') {
        ++p;
        double place = 0.1;
        while (isdigit((unsigned char)*p)) {
            has_digits = true;
            val += (double)(*p - '0') * place;
            place *= 0.1;
            ++p;
        }
    }
    if (!has_digits) {
        return false;
    }
    if (*p == 'e' || *p == 'E') {
        ++p;
        int exp_sign = 1;
        if (*p == '-') {
            exp_sign = -1;
            ++p;
        } else if (*p == '+') {
            ++p;
        }
        if (!isdigit((unsigned char)*p)) {
            return false;
        }
        int exp_val = 0;
        while (isdigit((unsigned char)*p)) {
            if (exp_val < 1000) {
                exp_val = exp_val * 10 + (*p - '0');
            }
            ++p;
        }
        val *= pow(10.0, (double)(exp_sign * exp_val));
    }
    if (*p != '\0') {
        return false;
    }
    val *= sign;
    if (!isfinite(val)) {
        return false;
    }
    *out = (float)val;
    return true;
}

static bool tk_parse_quoted_str(const char *val, char *out, size_t out_size) {
    if (!val || val[0] != '"' || !out || out_size == 0) {
        return false;
    }
    size_t pos = 0;
    const char *p = val + 1;
    bool closed = false;

    while (*p != '\0') {
        unsigned char c = (unsigned char)*p;
        if (c == '"') {
            ++p;
            closed = true;
            break;
        }
        if (c == '\\') {
            ++p;
            if (*p == '\0') {
                return false;
            }
            char esc = *p;
            char decoded = 0;
            if (esc == '\\')      decoded = '\\';
            else if (esc == '"')  decoded = '"';
            else if (esc == 'n')  decoded = '\n';
            else if (esc == 'r')  decoded = '\r';
            else if (esc == 't')  decoded = '\t';
            else return false;

            if (pos + 1u < out_size) {
                out[pos++] = decoded;
            }
            ++p;
            continue;
        }
        if (c < 0x20u && c != '\t') {
            return false;
        }
        if (pos + 1u < out_size) {
            out[pos++] = (char)c;
        }
        ++p;
    }
    if (!closed) {
        return false;
    }
    /* Only trailing spaces/tabs or a # comment allowed after closing quote. */
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
    if (*p != '\0' && *p != '#') {
        return false;
    }
    out[pos] = '\0';
    return true;
}

/* Strip inline # comment (outside quotes) and trim trailing whitespace in-place. */
static void tk_strip_comment_and_trim_right(char *s) {
    bool in_quotes = false;
    bool escaped = false;
    for (char *p = s; *p != '\0'; ++p) {
        if (in_quotes) {
            if (escaped) {
                escaped = false;
            } else if (*p == '\\') {
                escaped = true;
            } else if (*p == '"') {
                in_quotes = false;
            }
        } else {
            if (*p == '"') {
                in_quotes = true;
            } else if (*p == '#') {
                *p = '\0';
                break;
            }
        }
    }
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1u] == ' ' || s[len - 1u] == '\t' || s[len - 1u] == '\r')) {
        s[--len] = '\0';
    }
}

static bool tk_validate_unknown_toml_value(const char *val) {
    if (!val || *val == '\0') {
        return false;
    }
    if (val[0] == '"') {
        char scratch[256];
        return tk_parse_quoted_str(val, scratch, sizeof(scratch));
    }
    bool b = false;
    int32_t iv = 0;
    float fv = 0.0f;
    return tk_parse_bool_strict(val, &b) ||
           tk_parse_i32_strict(val, &iv) ||
           tk_parse_float_strict(val, &fv);
}

static bool tk_apply_seat_kv(TkSeatConfig *seat, const char *key, const char *val) {
    char sbuf[128];
    if (strcmp(key, "preferred_device_guid") == 0) {
        if (!tk_parse_quoted_str(val, sbuf, sizeof(sbuf))) return false;
        tk_copy_str(seat->preferred_device_guid, TK_SETTINGS_GUID_MAX, sbuf);
        return true;
    }
    if (strcmp(key, "preferred_device_serial") == 0) {
        if (!tk_parse_quoted_str(val, sbuf, sizeof(sbuf))) return false;
        tk_copy_str(seat->preferred_device_serial, TK_SETTINGS_SERIAL_MAX, sbuf);
        return true;
    }
    if (strcmp(key, "keyboard_fallback") == 0) {
        return tk_parse_bool_strict(val, &seat->keyboard_fallback);
    }
    if (strcmp(key, "stick_deadzone") == 0) {
        return tk_parse_float_strict(val, &seat->stick_deadzone);
    }
    if (strcmp(key, "stick_enter_threshold") == 0) {
        return tk_parse_float_strict(val, &seat->stick_enter_threshold);
    }
    if (strcmp(key, "stick_exit_threshold") == 0) {
        return tk_parse_float_strict(val, &seat->stick_exit_threshold);
    }
    if (strcmp(key, "trigger_enter_threshold") == 0) {
        return tk_parse_float_strict(val, &seat->trigger_enter_threshold);
    }
    if (strcmp(key, "trigger_exit_threshold") == 0) {
        return tk_parse_float_strict(val, &seat->trigger_exit_threshold);
    }
    if (strcmp(key, "rumble_strength") == 0) {
        return tk_parse_i32_strict(val, &seat->rumble_strength);
    }
    if (strcmp(key, "alt_menu_chord_button") == 0) {
        if (!tk_parse_quoted_str(val, sbuf, sizeof(sbuf))) return false;
        tk_copy_str(seat->alt_menu_chord_button, TK_SETTINGS_BINDING_MAX, sbuf);
        return true;
    }

    if (strncmp(key, "pad_", 4) == 0) {
        const char *bname = key + 4;
        for (uint32_t b = 0; b < TK_PS1_BUTTON_COUNT; ++b) {
            if (strcmp(bname, k_ps1_button_keys[b]) == 0) {
                if (!tk_parse_quoted_str(val, sbuf, sizeof(sbuf))) return false;
                tk_copy_str(seat->pad_bindings[b], TK_SETTINGS_BINDING_MAX, sbuf);
                return true;
            }
        }
    }
    if (strncmp(key, "key_", 4) == 0) {
        const char *bname = key + 4;
        for (uint32_t b = 0; b < TK_PS1_BUTTON_COUNT; ++b) {
            if (strcmp(bname, k_ps1_button_keys[b]) == 0) {
                if (!tk_parse_quoted_str(val, sbuf, sizeof(sbuf))) return false;
                tk_copy_str(seat->key_bindings[b], TK_SETTINGS_BINDING_MAX, sbuf);
                return true;
            }
        }
    }
    return tk_validate_unknown_toml_value(val);
}

/* What a line of the file means. Section and field are the key, except where the field was renamed. */
static const TkSettingMeta *tk_find_meta_in_file(const char *section, const char *field) {
    for (size_t i = 0; i < TK_ARRAY_LEN(k_settings_meta); ++i) {
        if (strcmp(k_settings_meta[i].section, section) == 0 && strcmp(k_settings_meta[i].field, field) == 0) {
            return &k_settings_meta[i];
        }
    }
    return NULL;
}

static bool tk_apply_meta_kv(TkSettings *s, const TkSettingMeta *m, const char *val) {
    uint8_t *dst = (uint8_t *)s + m->offset;

    /* Special case: window_x / window_y accept either "auto" or an integer. */
    if (strcmp(m->key, "display.window_x") == 0 || strcmp(m->key, "display.window_y") == 0) {
        if (val[0] == '"') {
            char sbuf[32];
            if (!tk_parse_quoted_str(val, sbuf, sizeof(sbuf))) {
                return false;
            }
            if (tk_str_ieq(sbuf, "auto")) {
                int32_t pos_auto = TK_WINDOW_POS_AUTO;
                memcpy(dst, &pos_auto, sizeof(int32_t));
                return true;
            }
            return false;
        }
        int32_t iv = 0;
        if (!tk_parse_i32_strict(val, &iv)) {
            return false;
        }
        memcpy(dst, &iv, sizeof(int32_t));
        return true;
    }

    switch (m->type) {
    case TK_SETTING_TYPE_BOOL: {
        bool bv = false;
        if (!tk_parse_bool_strict(val, &bv)) {
            return false;
        }
        memcpy(dst, &bv, sizeof(bool));
        return true;
    }
    case TK_SETTING_TYPE_INT: {
        int32_t iv = 0;
        if (!tk_parse_i32_strict(val, &iv)) {
            return false;
        }
        memcpy(dst, &iv, sizeof(int32_t));
        return true;
    }
    case TK_SETTING_TYPE_FLOAT: {
        float fv = 0.0f;
        if (!tk_parse_float_strict(val, &fv)) {
            return false;
        }
        memcpy(dst, &fv, sizeof(float));
        return true;
    }
    case TK_SETTING_TYPE_ENUM: {
        char tok[64];
        if (!tk_parse_quoted_str(val, tok, sizeof(tok))) {
            return false;
        }
        /* Strictly two-choice presentation contract (rejects any 3rd preset). */
        if (strcmp(m->key, "presentation") == 0) {
            TkPresentationChoice pres = TK_PRESENTATION_ORIGINAL;
            if (!tk_presentation_from_token(tok, &pres)) {
                return false;
            }
            int32_t ev = (int32_t)pres;
            memcpy(dst, &ev, sizeof(int32_t));
            return true;
        }
        /* Named migration of legacy aspect ratio tokens (remaster.md M4). */
        if (strcmp(m->key, "display.aspect_mode") == 0) {
            TkAspectMode am = TK_SETTINGS_DEFAULT_ASPECT_MODE;
            if (!tk_aspect_mode_from_token(tok, &am)) {
                return false;
            }
            int32_t ev = (int32_t)am;
            memcpy(dst, &ev, sizeof(int32_t));
            return true;
        }
        /* Keep the rest of an older profile intact when its frame rate is retired. */
        if (m->enum_options == k_enum_motion_mode && tk_str_ieq(tok, "display_sync")) {
            const int32_t mode = TK_MOTION_UNCAPPED;
            memcpy(dst, &mode, sizeof(mode));
            return true;
        }
        int32_t ev = 0;
        if (!tk_enum_from_token(tok, m->enum_options, m->enum_count, &ev)) {
            /* Reject unknown enum tokens on current schema so corrupt values trigger recovery. */
            return false;
        }
        memcpy(dst, &ev, sizeof(int32_t));
        return true;
    }
    case TK_SETTING_TYPE_STRING: {
        char sbuf[256];
        if (!tk_parse_quoted_str(val, sbuf, sizeof(sbuf))) {
            return false;
        }
        tk_copy_str((char *)dst, m->size, sbuf);
        return true;
    }
    default:
        return false;
    }
}

static bool tk_is_valid_ident(const char *s) {
    if (!s || *s == '\0') {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; ++p) {
        if (!(isalnum(*p) || *p == '_' || *p == '-' || *p == '.')) {
            return false;
        }
    }
    return true;
}

static void tk_set_result_msg(TkSettingsIoResult *res, const char *fmt, ...) {
    if (!res) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(res->message, sizeof(res->message), fmt, ap);
    va_end(ap);
}

bool tk_settings_deserialize(const char *text,
                             size_t length,
                             TkSettings *out_settings,
                             TkSettingsMigrateFn migrate_fn,
                             void *migrate_user_data,
                             TkSettingsIoResult *out_result) {
    if (out_result) {
        memset(out_result, 0, sizeof(*out_result));
    }
    if (!text || length == 0 || !out_settings) {
        if (out_settings) {
            tk_settings_init_defaults(out_settings);
        }
        tk_set_result_msg(out_result, "Empty or NULL settings buffer.");
        return false;
    }

    /* Always guarantee a clean baseline (the defaults) even if parsing fails. */
    tk_settings_init_defaults(out_settings);

    /* Reject embedded NUL bytes or binary control garbage immediately. */
    for (size_t i = 0; i < length; ++i) {
        unsigned char c = (unsigned char)text[i];
        if (c == 0u || (c < 0x20u && c != '\t' && c != '\r' && c != '\n')) {
            tk_set_result_msg(out_result, "Corrupt binary or control byte at offset %zu.", i);
            return false;
        }
    }

    /* Skip optional UTF-8 BOM */
    size_t offset = 0;
    if (length >= 3u &&
        (unsigned char)text[0] == 0xEFu &&
        (unsigned char)text[1] == 0xBBu &&
        (unsigned char)text[2] == 0xBFu) {
        offset = 3u;
    }

    TkSettings parsed;
    tk_settings_init_defaults(&parsed);

    bool has_schema_version = false;
    uint32_t file_version = 0u;
    bool has_meta_complete = false;
    size_t kv_count = 0;
    char section[64] = "";

    /* Built-in legacy v0 migration helper flags */
    bool legacy_widescreen_seen = false;
    bool legacy_widescreen_val  = false;

    size_t line_no = 0;
    size_t pos = offset;
    char line_buf[1024];

    while (pos < length) {
        line_no++;
        size_t line_start = pos;
        while (pos < length && text[pos] != '\n') {
            pos++;
        }
        size_t line_len = pos - line_start;
        if (pos < length && text[pos] == '\n') {
            pos++;
        }
        if (line_len >= sizeof(line_buf)) {
            tk_set_result_msg(out_result, "Line %zu exceeds maximum length.", line_no);
            return false;
        }
        memcpy(line_buf, text + line_start, line_len);
        line_buf[line_len] = '\0';

        /* Trim leading whitespace */
        char *p = line_buf;
        while (*p == ' ' || *p == '\t' || *p == '\r') {
            ++p;
        }
        if (*p == '\0' || *p == '#') {
            continue;
        }

        /* Section header: [section] */
        if (*p == '[') {
            tk_strip_comment_and_trim_right(p);
            size_t slen = strlen(p);
            if (slen < 3u || p[slen - 1u] != ']') {
                tk_set_result_msg(out_result, "Malformed section header at line %zu.", line_no);
                return false;
            }
            p[slen - 1u] = '\0';
            char *sec_name = p + 1;
            while (*sec_name == ' ' || *sec_name == '\t') {
                ++sec_name;
            }
            size_t nlen = strlen(sec_name);
            while (nlen > 0 && (sec_name[nlen - 1u] == ' ' || sec_name[nlen - 1u] == '\t')) {
                sec_name[--nlen] = '\0';
            }
            if (!tk_is_valid_ident(sec_name) || nlen >= sizeof(section)) {
                tk_set_result_msg(out_result, "Invalid section name at line %zu.", line_no);
                return false;
            }
            tk_copy_str(section, sizeof(section), sec_name);
            continue;
        }

        /* Key = Value */
        char *eq = strchr(p, '=');
        if (!eq) {
            tk_set_result_msg(out_result, "Expected '=' at line %zu.", line_no);
            return false;
        }
        *eq = '\0';
        char *key = p;
        char *val = eq + 1;

        /* Trim key */
        size_t klen = strlen(key);
        while (klen > 0 && (key[klen - 1u] == ' ' || key[klen - 1u] == '\t')) {
            key[--klen] = '\0';
        }
        if (!tk_is_valid_ident(key)) {
            tk_set_result_msg(out_result, "Invalid key name at line %zu.", line_no);
            return false;
        }

        /* Trim val and strip inline comments outside quotes */
        while (*val == ' ' || *val == '\t') {
            ++val;
        }
        tk_strip_comment_and_trim_right(val);
        if (*val == '\0') {
            tk_set_result_msg(out_result, "Missing value for '%s' at line %zu.", key, line_no);
            return false;
        }

        kv_count++;

        /* Top-level schema_version */
        if (section[0] == '\0' && strcmp(key, "schema_version") == 0) {
            int32_t ver = 0;
            if (!tk_parse_i32_strict(val, &ver) || ver < 0) {
                tk_set_result_msg(out_result, "Invalid schema_version at line %zu.", line_no);
                return false;
            }
            has_schema_version = true;
            file_version = (uint32_t)ver;
            continue;
        }

        /* End-of-file completeness sentinel */
        if (strcmp(section, "meta") == 0) {
            if (strcmp(key, "complete") == 0) {
                bool complete = false;
                if (!tk_parse_bool_strict(val, &complete)) {
                    tk_set_result_msg(out_result, "Invalid meta.complete at line %zu.", line_no);
                    return false;
                }
                has_meta_complete = complete;
                continue;
            }
            if (!tk_validate_unknown_toml_value(val)) {
                tk_set_result_msg(out_result, "Malformed value in [meta] at line %zu.", line_no);
                return false;
            }
            continue;
        }

        /* Per-seat tables: [controls.seat_1] .. [controls.seat_4] */
        if (strncmp(section, "controls.seat_", 14) == 0 &&
            section[14] >= '1' && section[14] <= '4' && section[15] == '\0') {
            uint32_t seat_idx = (uint32_t)(section[14] - '1');
            if (!tk_apply_seat_kv(&parsed.controls.seats[seat_idx], key, val)) {
                tk_set_result_msg(out_result, "Invalid value for '%s.%s' at line %zu.",
                                  section, key, line_no);
                return false;
            }
            continue;
        }

        /* Built-in legacy v0 key recognition (e.g. display.widescreen = true) */
        if (strcmp(section, "display") == 0 && strcmp(key, "widescreen") == 0) {
            bool ws = false;
            if (!tk_parse_bool_strict(val, &ws)) {
                tk_set_result_msg(out_result, "Invalid legacy display.widescreen at line %zu.", line_no);
                return false;
            }
            legacy_widescreen_seen = true;
            legacy_widescreen_val  = ws;
            continue;
        }

        /* Allow [graphics].presentation alias while enforcing the exact 2-choice contract. */
        if (strcmp(section, "graphics") == 0 && strcmp(key, "presentation") == 0) {
            const TkSettingMeta *pmeta = tk_settings_find_meta("presentation");
            if (!pmeta || !tk_apply_meta_kv(&parsed, pmeta, val)) {
                tk_set_result_msg(out_result,
                                  "Invalid presentation preset at line %zu (only \"original\" and \"remaster\" allowed).",
                                  line_no);
                return false;
            }
            continue;
        }

        /* Canonical metadata lookup */
        char full_key[128];
        if (section[0] != '\0') {
            snprintf(full_key, sizeof(full_key), "%s.%s", section, key);
        } else {
            tk_copy_str(full_key, sizeof(full_key), key);
        }

        const TkSettingMeta *meta = tk_find_meta_in_file(section, key);
        if (meta) {
            if (!tk_apply_meta_kv(&parsed, meta, val)) {
                /* An unknown gore choice means Original; it never costs the rest of the file. */
                if (strcmp(meta->key, "graphics.gore") == 0) {
                    parsed.graphics.gore = TK_GORE_ORIGINAL;
                    continue;
                }
                /* Presentation NEVER accepts a 3rd value even on future schemas! */
                const bool is_presentation = (strcmp(meta->key, "presentation") == 0);
                if (is_presentation ||
                    !(has_schema_version && file_version > TK_SETTINGS_SCHEMA_VERSION &&
                      meta->type == TK_SETTING_TYPE_ENUM && val[0] == '"' &&
                      tk_validate_unknown_toml_value(val))) {
                    tk_set_result_msg(out_result, "Invalid value for '%s' at line %zu.",
                                      full_key, line_no);
                    return false;
                }
            }
        } else {
            if (!tk_validate_unknown_toml_value(val)) {
                tk_set_result_msg(out_result, "Malformed value for '%s' at line %zu.",
                                  full_key, line_no);
                return false;
            }
        }
    }

    if (kv_count == 0 || !has_schema_version) {
        tk_set_result_msg(out_result, "Missing schema_version or empty settings file.");
        return false;
    }

    /* For current schema files written by this module, require the trailing
     * [meta] complete = true marker so even clean newline truncations are caught. */
    if (file_version == TK_SETTINGS_SCHEMA_VERSION && !has_meta_complete) {
        tk_set_result_msg(out_result, "Truncated settings file (missing [meta] complete marker).");
        return false;
    }

    TkSettingsLoadStatus status = TK_SETTINGS_LOAD_OK;

    /* Run built-in + custom schema migration if older schema version */
    if (file_version < TK_SETTINGS_SCHEMA_VERSION) {
        if (legacy_widescreen_seen) {
            parsed.display.aspect_mode = legacy_widescreen_val
                ? TK_ASPECT_ENHANCED_16_9
                : TK_ASPECT_ORIGINAL_4_3;
        }
        if (migrate_fn) {
            TkSettingsMigrationContext mctx;
            mctx.from_version = file_version;
            mctx.to_version   = TK_SETTINGS_SCHEMA_VERSION;
            mctx.raw_source   = text;
            mctx.raw_length   = length;
            if (!migrate_fn(&parsed, &mctx, migrate_user_data)) {
                tk_set_result_msg(out_result, "Schema migration v%u -> v%u declined.",
                                  file_version, TK_SETTINGS_SCHEMA_VERSION);
                return false;
            }
        }
        parsed.schema_version = TK_SETTINGS_SCHEMA_VERSION;
        status = TK_SETTINGS_LOAD_MIGRATED;
    } else if (file_version > TK_SETTINGS_SCHEMA_VERSION) {
        parsed.schema_version = TK_SETTINGS_SCHEMA_VERSION;
        status = TK_SETTINGS_LOAD_FUTURE_VERSION;
    } else {
        parsed.schema_version = TK_SETTINGS_SCHEMA_VERSION;
    }

    uint32_t clamped = tk_settings_validate(&parsed);
    *out_settings = parsed;

    if (out_result) {
        out_result->load_status           = status;
        out_result->loaded_schema_version = file_version;
        out_result->clamped_count         = clamped;
        tk_set_result_msg(out_result, "Loaded settings (schema v%u, %u clamped).",
                          file_version, clamped);
    }
    return true;
}

/* ============================================================================
 * Platform UTF-8 file I/O, atomic replace & rotating backups
 * ============================================================================ */

static char *tk_make_suffixed_path(const char *path, const char *suffix) {
    size_t lp = strlen(path);
    size_t ls = strlen(suffix);
    char *out = (char *)malloc(lp + ls + 1u);
    if (!out) {
        return NULL;
    }
    memcpy(out, path, lp);
    memcpy(out + lp, suffix, ls + 1u);
    return out;
}

#ifdef _WIN32

static wchar_t *tk_utf8_to_wide(const char *utf8) {
    if (!utf8) {
        return NULL;
    }
    int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, NULL, 0);
    if (needed <= 0) {
        return NULL;
    }
    wchar_t *w = (wchar_t *)malloc((size_t)needed * sizeof(wchar_t));
    if (!w) {
        return NULL;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, w, needed) <= 0) {
        free(w);
        return NULL;
    }
    return w;
}

static bool tk_file_exists_utf8(const char *path) {
    wchar_t *wpath = tk_utf8_to_wide(path);
    if (!wpath) {
        return false;
    }
    DWORD attr = GetFileAttributesW(wpath);
    free(wpath);
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

static bool tk_read_file_utf8(const char *path,
                              char **out_data,
                              size_t *out_len,
                              bool *out_not_found) {
    *out_data = NULL;
    *out_len = 0;
    if (out_not_found) {
        *out_not_found = false;
    }

    wchar_t *wpath = tk_utf8_to_wide(path);
    if (!wpath) {
        return false;
    }
    HANDLE h = CreateFileW(wpath, GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(wpath);

    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (out_not_found && (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)) {
            *out_not_found = true;
        }
        return false;
    }

    LARGE_INTEGER fsize;
    if (!GetFileSizeEx(h, &fsize) || fsize.QuadPart < 0 ||
        (uint64_t)fsize.QuadPart > TK_SETTINGS_MAX_FILE_BYTES) {
        CloseHandle(h);
        return false;
    }

    size_t total = (size_t)fsize.QuadPart;
    char *buf = (char *)malloc(total + 1u);
    if (!buf) {
        CloseHandle(h);
        return false;
    }

    size_t got = 0;
    while (got < total) {
        DWORD chunk = (DWORD)((total - got) > 0x100000u ? 0x100000u : (total - got));
        DWORD nread = 0;
        if (!ReadFile(h, buf + got, chunk, &nread, NULL)) {
            free(buf);
            CloseHandle(h);
            return false;
        }
        if (nread == 0) {
            break;
        }
        got += (size_t)nread;
    }
    CloseHandle(h);

    buf[got] = '\0';
    *out_data = buf;
    *out_len  = got;
    return true;
}

static bool tk_write_flushed_wide(const wchar_t *wpath, const char *data, size_t len) {
    HANDLE h = CreateFileW(wpath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }

    size_t written_total = 0;
    while (written_total < len) {
        DWORD chunk = (DWORD)((len - written_total) > 0x100000u ? 0x100000u : (len - written_total));
        DWORD written = 0;
        if (!WriteFile(h, data + written_total, chunk, &written, NULL) || written == 0) {
            CloseHandle(h);
            DeleteFileW(wpath);
            return false;
        }
        written_total += (size_t)written;
    }

    BOOL flushed = FlushFileBuffers(h);
    CloseHandle(h);
    if (!flushed) {
        DeleteFileW(wpath);
        return false;
    }
    return true;
}

#else /* POSIX fallback */

static bool tk_file_exists_utf8(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool tk_read_file_utf8(const char *path,
                              char **out_data,
                              size_t *out_len,
                              bool *out_not_found) {
    *out_data = NULL;
    *out_len = 0;
    if (out_not_found) {
        *out_not_found = false;
    }

    FILE *fp = fopen(path, "rb");
    if (!fp) {
        if (out_not_found && errno == ENOENT) {
            *out_not_found = true;
        }
        return false;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return false;
    }
    long sz = ftell(fp);
    if (sz < 0 || (size_t)sz > TK_SETTINGS_MAX_FILE_BYTES) {
        fclose(fp);
        return false;
    }
    rewind(fp);

    size_t total = (size_t)sz;
    char *buf = (char *)malloc(total + 1u);
    if (!buf) {
        fclose(fp);
        return false;
    }
    size_t got = (total > 0) ? fread(buf, 1u, total, fp) : 0u;
    fclose(fp);
    if (got != total) {
        free(buf);
        return false;
    }
    buf[got] = '\0';
    *out_data = buf;
    *out_len = got;
    return true;
}

static bool tk_write_flushed_posix(const char *path, const char *data, size_t len) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        return false;
    }
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, data + off, len - off);
        if (w <= 0) {
            close(fd);
            unlink(path);
            return false;
        }
        off += (size_t)w;
    }
    int sync_rc = fsync(fd);
    close(fd);
    if (sync_rc != 0) {
        unlink(path);
        return false;
    }
    return true;
}

#endif

#if defined(_WIN32)
static void tk_sleep_ms(unsigned ms) { Sleep(ms); }
static bool tk_file_is_held(const char *path) {
    wchar_t *wpath = tk_utf8_to_wide(path);
    if (!wpath) return false;
    HANDLE h = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    const DWORD err = h == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    free(wpath);
    return err == ERROR_SHARING_VIOLATION || err == ERROR_LOCK_VIOLATION;
}
#else
static void tk_sleep_ms(unsigned ms) { (void)ms; }
static bool tk_file_is_held(const char *path) { (void)path; return false; }
#endif

static bool tk_try_load_file(const char *path,
                             TkSettings *out_settings,
                             TkSettingsMigrateFn migrate_fn,
                             void *migrate_user_data,
                             TkSettingsIoResult *out_res,
                             bool *out_not_found) {
    char *data = NULL;
    size_t len = 0;
    if (!tk_read_file_utf8(path, &data, &len, out_not_found)) {
        return false;
    }
    bool ok = tk_settings_deserialize(data, len, out_settings,
                                      migrate_fn, migrate_user_data, out_res);
    free(data);
    return ok;
}

static bool tk_is_valid_settings_file(const char *path) {
    TkSettings dummy;
    bool not_found = false;
    return tk_try_load_file(path, &dummy, NULL, NULL, NULL, &not_found);
}

bool tk_settings_load_ex(const char *path,
                         TkSettings *out_settings,
                         TkSettingsMigrateFn migrate_fn,
                         void *migrate_user_data,
                         TkSettingsIoResult *out_result) {
    if (out_result) {
        memset(out_result, 0, sizeof(*out_result));
    }
    if (!out_settings) {
        tk_set_result_msg(out_result, "NULL output settings pointer.");
        return false;
    }

    tk_settings_init_defaults(out_settings);
    if (!path || path[0] == '\0') {
        if (out_result) {
            out_result->load_status = TK_SETTINGS_LOAD_DEFAULT_NEW;
            tk_set_result_msg(out_result, "Empty path; initialized defaults.");
        }
        return false;
    }

    /* 1. Try primary settings file */
    bool primary_missing = false;
    TkSettingsIoResult primary_res;
    memset(&primary_res, 0, sizeof(primary_res));

    /* A virus scanner or a backup may hold the file for a moment. The backups are one change old, so wait up to a second. */
    for (int held = 0; held < 20 && tk_file_is_held(path); ++held) tk_sleep_ms(50u);
    if (tk_try_load_file(path, out_settings, migrate_fn, migrate_user_data,
                         &primary_res, &primary_missing)) {
        if (out_result) {
            *out_result = primary_res;
        }
        return true;
    }

    /* 2. Attempt automatic recovery from rotating backups (.bak then .bak.1) */
    const char *backup_suffixes[2] = { ".bak", ".bak.1" };
    for (size_t i = 0; i < 2u; ++i) {
        char *bak_path = tk_make_suffixed_path(path, backup_suffixes[i]);
        if (!bak_path) {
            continue;
        }
        bool bak_missing = false;
        TkSettingsIoResult bak_res;
        memset(&bak_res, 0, sizeof(bak_res));
        bool ok = tk_try_load_file(bak_path, out_settings, migrate_fn, migrate_user_data,
                                   &bak_res, &bak_missing);
        if (ok) {
            if (out_result) {
                *out_result = bak_res;
                out_result->load_status           = TK_SETTINGS_LOAD_RECOVERED_BACKUP;
                out_result->recovered_from_backup = true;
                tk_copy_str(out_result->recovered_path, sizeof(out_result->recovered_path), bak_path);
                tk_set_result_msg(out_result, "Recovered last-good settings from %s.", bak_path);
            }
            free(bak_path);
            return true;
        }
        free(bak_path);
    }

    /* 3. Neither primary nor backups usable */
    tk_settings_init_defaults(out_settings);
    if (out_result) {
        if (primary_missing) {
            out_result->load_status = TK_SETTINGS_LOAD_DEFAULT_NEW;
            tk_set_result_msg(out_result, "No settings file found; using defaults.");
        } else {
            out_result->load_status = TK_SETTINGS_LOAD_FALLBACK_DEFAULTS;
            tk_set_result_msg(out_result,
                              "Primary and backup settings unreadable (%s); restored defaults.",
                              primary_res.message[0] ? primary_res.message : "corrupt");
        }
    }
    return primary_missing;
}

bool tk_settings_load(const char *path,
                      TkSettings *out_settings,
                      TkSettingsIoResult *out_result) {
    return tk_settings_load_ex(path, out_settings, NULL, NULL, out_result);
}

bool tk_settings_save(const char *path,
                      const TkSettings *settings,
                      TkSettingsIoResult *out_result) {
    if (out_result) {
        memset(out_result, 0, sizeof(*out_result));
    }
    if (!path || path[0] == '\0' || !settings) {
        if (out_result) {
            out_result->save_status = TK_SETTINGS_SAVE_ERR_INVALID_ARG;
            tk_set_result_msg(out_result, "Invalid path or settings pointer.");
        }
        return false;
    }

    size_t needed = tk_settings_serialize(settings, NULL, 0);
    if (needed == 0) {
        if (out_result) {
            out_result->save_status = TK_SETTINGS_SAVE_ERR_SERIALIZE;
            tk_set_result_msg(out_result, "Failed to serialize settings.");
        }
        return false;
    }

    char *payload = (char *)malloc(needed + 1u);
    if (!payload) {
        if (out_result) {
            out_result->save_status = TK_SETTINGS_SAVE_ERR_SERIALIZE;
            tk_set_result_msg(out_result, "Out of memory during serialization.");
        }
        return false;
    }
    tk_settings_serialize(settings, payload, needed + 1u);

    char *tmp_path  = tk_make_suffixed_path(path, ".tmp");
    char *bak_path  = tk_make_suffixed_path(path, ".bak");
    char *bak1_path = tk_make_suffixed_path(path, ".bak.1");
    if (!tmp_path || !bak_path || !bak1_path) {
        free(payload);
        free(tmp_path);
        free(bak_path);
        free(bak1_path);
        if (out_result) {
            out_result->save_status = TK_SETTINGS_SAVE_ERR_IO;
            tk_set_result_msg(out_result, "Out of memory allocating paths.");
        }
        return false;
    }

    bool ok = false;
    bool primary_exists = tk_file_exists_utf8(path);
    bool primary_valid  = primary_exists ? tk_is_valid_settings_file(path) : false;
    bool bak_exists     = tk_file_exists_utf8(bak_path);

#ifdef _WIN32
    wchar_t *wpath = tk_utf8_to_wide(path);
    wchar_t *wtmp  = tk_utf8_to_wide(tmp_path);
    wchar_t *wbak  = tk_utf8_to_wide(bak_path);
    wchar_t *wbak1 = tk_utf8_to_wide(bak1_path);

    if (wpath && wtmp && wbak && wbak1) {
        if (tk_write_flushed_wide(wtmp, payload, needed)) {
            if (primary_exists) {
                if (primary_valid) {
                    /* Rotate previous .bak -> .bak.1 before ReplaceFileW promotes current -> .bak */
                    if (bak_exists) {
                        MoveFileExW(wbak, wbak1,
                                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
                    }
                    if (ReplaceFileW(wpath, wtmp, wbak,
                                     REPLACEFILE_IGNORE_MERGE_ERRORS, NULL, NULL)) {
                        ok = true;
                    } else {
                        /* Fallback on filesystems where ReplaceFileW is unsupported */
                        MoveFileExW(wpath, wbak,
                                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
                        ok = MoveFileExW(wtmp, wpath,
                                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
                    }
                } else {
                    /* Existing primary is corrupt: replace atomically WITHOUT poisoning .bak */
                    if (ReplaceFileW(wpath, wtmp, NULL,
                                     REPLACEFILE_IGNORE_MERGE_ERRORS, NULL, NULL)) {
                        ok = true;
                    } else {
                        ok = MoveFileExW(wtmp, wpath,
                                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
                    }
                    if (ok && !bak_exists) {
                        if (tk_write_flushed_wide(wtmp, payload, needed)) {
                            if (!MoveFileExW(wtmp, wbak,
                                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                                DeleteFileW(wtmp);
                            }
                        }
                    }
                }
            } else {
                /* First save: publish tmp -> primary, and seed initial known-good .bak */
                ok = MoveFileExW(wtmp, wpath,
                                 MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
                if (ok && !bak_exists) {
                    if (tk_write_flushed_wide(wtmp, payload, needed)) {
                        if (!MoveFileExW(wtmp, wbak,
                                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                            DeleteFileW(wtmp);
                        }
                    }
                }
            }
            if (!ok) {
                DeleteFileW(wtmp);
            }
        }
    }
    free(wpath);
    free(wtmp);
    free(wbak);
    free(wbak1);
#else
    if (tk_write_flushed_posix(tmp_path, payload, needed)) {
        if (primary_exists && primary_valid) {
            if (bak_exists) {
                (void)rename(bak_path, bak1_path);
            }
            /* Preserve prior good file in .bak before replacing primary */
            char *old_data = NULL;
            size_t old_len = 0;
            bool nf = false;
            if (tk_read_file_utf8(path, &old_data, &old_len, &nf)) {
                char *bak_tmp = tk_make_suffixed_path(bak_path, ".tmp");
                if (bak_tmp) {
                    if (tk_write_flushed_posix(bak_tmp, old_data, old_len)) {
                        if (rename(bak_tmp, bak_path) == 0) {
                            bak_exists = true;
                        } else {
                            (void)unlink(bak_tmp);
                        }
                    }
                    free(bak_tmp);
                }
                free(old_data);
            }
        }
        ok = (rename(tmp_path, path) == 0);
        if (ok && !bak_exists) {
            if (tk_write_flushed_posix(tmp_path, payload, needed)) {
                if (rename(tmp_path, bak_path) != 0) {
                    (void)unlink(tmp_path);
                }
            }
        }
        if (!ok) {
            (void)unlink(tmp_path);
        }
    }
#endif

    free(payload);
    free(tmp_path);
    free(bak_path);
    free(bak1_path);

    if (out_result) {
        out_result->save_status = ok ? TK_SETTINGS_SAVE_OK : TK_SETTINGS_SAVE_ERR_IO;
        tk_set_result_msg(out_result, ok ? "Settings saved atomically." : "Atomic settings save failed.");
    }
    return ok;
}

bool tk_settings_save_committed(const char *path,
                                const TkSettings *live,
                                const TkDisplayPreview *preview,
                                TkSettingsIoResult *out_result) {
    if (!live) {
        if (out_result) {
            memset(out_result, 0, sizeof(*out_result));
            out_result->save_status = TK_SETTINGS_SAVE_ERR_INVALID_ARG;
        }
        return false;
    }
    if (preview && preview->state == TK_PREVIEW_ACTIVE) {
        TkSettings safe_copy = *live;
        safe_copy.display = preview->committed;
        return tk_settings_save(path, &safe_copy, out_result);
    }
    return tk_settings_save(path, live, out_result);
}
