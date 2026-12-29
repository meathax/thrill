#ifndef TK_UI_SETTINGS_H
#define TK_UI_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Thrill Kill PC — Settings Schema, Validation, Preview & Atomic Persistence
 *
 * Zero-external-dependency C11 module shared between:
 *   - host/ (ThrillKill.exe)
 *   - src/  (ThrillKillRuntime.exe)
 *
 * Covers all 7 PC SETTINGS pages from Section 07 of THRILL_KILL_PC_PLAN.md.
 * ============================================================================ */

#define TK_SETTINGS_SCHEMA_VERSION      1u
#define TK_SETTINGS_MAX_SEATS           4u
#define TK_PS1_BUTTON_COUNT             16u
#define TK_SETTINGS_PREVIEW_SECONDS     15.0

#define TK_SETTINGS_DEVICE_ID_MAX       128u
#define TK_SETTINGS_GUID_MAX            64u
#define TK_SETTINGS_SERIAL_MAX          64u
#define TK_SETTINGS_BINDING_MAX         32u
#define TK_SETTINGS_LANG_MAX            16u
#define TK_SETTINGS_PROFILE_MAX         64u
#define TK_SETTINGS_SERVER_MAX          128u

/* Sentinel for automatic / OS-centered window position. */
#define TK_WINDOW_POS_AUTO              (-2147483647 - 1)

/* What a player without a settings file starts with (the user's choice, 29 Dec 2026). */
#ifndef TK_SETTINGS_DEFAULT_ASPECT_MODE
#define TK_SETTINGS_DEFAULT_ASPECT_MODE TK_ASPECT_ENHANCED_16_9
#endif

/* Safe start goes back to Original by itself (tk_settings_apply_safe_start). */
#ifndef TK_SETTINGS_DEFAULT_PRESENTATION
#define TK_SETTINGS_DEFAULT_PRESENTATION TK_PRESENTATION_REMASTER
#endif

/* Strictly two presentation choices per remaster.md (never a 3rd preset). */
#define TK_PRESENTATION_CHOICE_COUNT    2u
#define TK_SETTINGS_DEFAULT_QUICK_SWITCH_KEY "F6"

/* ---- Remaster presentation contract (strictly two choices) ---- */

typedef enum TkPresentationChoice {
    TK_PRESENTATION_ORIGINAL = 0,
    TK_PRESENTATION_REMASTER = 1
} TkPresentationChoice;

/* ---- Pages & context ---- */

typedef enum TkSettingPage {
    TK_PAGE_VIDEO = 0,
    TK_PAGE_AUDIO = 1,
    TK_PAGE_CONTROLS = 2,
    TK_PAGE_SYSTEM = 3,
    TK_PAGE_CHEATS = 4,             /* behind the others: remembered page numbers stay what they were */
    TK_PAGE_COUNT = 5,

    /* Backward-compatible page aliases (consolidated from 7 pages). */
    TK_PAGE_DISPLAY = TK_PAGE_VIDEO,
    TK_PAGE_MOTION = TK_PAGE_VIDEO,
    TK_PAGE_GRAPHICS = TK_PAGE_VIDEO,
    TK_PAGE_INTERFACE = TK_PAGE_SYSTEM
} TkSettingPage;

typedef enum TkSettingContext {
    TK_CONTEXT_HOST_IMPORT = 0,     /* First-launch / import UI (no guest running) */
    TK_CONTEXT_RUNTIME_GAME = 1     /* Active runtime (guest paused behind PC SETTINGS) */
} TkSettingContext;

/* ---- Page 1: Display enums ---- */

typedef enum TkWindowMode {
    TK_WINDOW_WINDOWED = 0,
    TK_WINDOW_BORDERLESS = 1
} TkWindowMode;

typedef enum TkAspectMode {
    TK_ASPECT_ORIGINAL_4_3  = 0,
    TK_ASPECT_4_3           = 0,
    TK_ASPECT_ENHANCED_16_9 = 1,
    TK_ASPECT_16_9          = 1,
    TK_ASPECT_21_9          = 2,
    TK_ASPECT_32_9          = 3,
    TK_ASPECT_FIT           = 4,
    TK_ASPECT_COUNT         = 5
} TkAspectMode;

typedef enum TkHudSafeWidth {
    TK_HUD_SAFE_16_9 = 0,           /* Centered 16:9 safe band on ultrawide (default) */
    TK_HUD_SAFE_4_3  = 1,           /* Centered 4:3 band */
    TK_HUD_SAFE_21_9 = 2,           /* Centered 21:9 band (clamped to canvas) */
    TK_HUD_SAFE_FULL = 3            /* Full canvas width (subject to hud_inset) */
} TkHudSafeWidth;

typedef enum TkHdrMode {
    TK_HDR_SDR   = 0,
    TK_HDR_HDR10 = 1,
    TK_HDR_SCRGB = 2
} TkHdrMode;

/* ---- Page 2: Motion enums ---- */

typedef enum TkMotionMode {
    TK_MOTION_ORIGINAL = 0,
    /* 1 was the retired monitor rate. Keep the other IDs stable. */
    TK_MOTION_FIXED_60 = 2,
    TK_MOTION_FIXED_90 = 3,
    TK_MOTION_FIXED_120 = 4,
    TK_MOTION_FIXED_144 = 5,
    TK_MOTION_FIXED_165 = 6,
    TK_MOTION_FIXED_240 = 7,
    TK_MOTION_CUSTOM = 8,
    TK_MOTION_UNCAPPED = 9
} TkMotionMode;

typedef enum TkFramePacing {
    TK_PACING_AUTO = 0,
    TK_PACING_LOW_LATENCY = 1,
    TK_PACING_SMOOTH = 2
} TkFramePacing;

typedef enum TkReflexMode {
    TK_REFLEX_OFF      = 0,
    TK_REFLEX_ON       = 1,
    TK_REFLEX_ON_BOOST = 2
} TkReflexMode;

/* ---- Page 3: Graphics enums ---- */

typedef enum TkTextureFilter {
    TK_TEX_FILTER_NEAREST = 0,
    TK_TEX_FILTER_BILINEAR = 1,
    TK_TEX_FILTER_SHARP_3D = 2,
    TK_TEX_FILTER_XBR = 3
} TkTextureFilter;

typedef enum TkAntiAliasing {
    TK_AA_OFF = 0,
    TK_AA_FXAA = 1,
    TK_AA_MSAA_2X = 2,
    TK_AA_MSAA_4X = 3
} TkAntiAliasing;

typedef enum TkCrtFilter {
    TK_CRT_OFF = 0,
    TK_CRT_SCANLINES = 1,
    TK_CRT_APERTURE = 2
} TkCrtFilter;

typedef enum TkFilmFilter {
    TK_FILM_NEAREST = 0,
    TK_FILM_SMOOTH = 1,
    TK_FILM_SHARP = 2,
    TK_FILM_BICUBIC_CHROMA = 3
} TkFilmFilter;

typedef enum TkUpscalerMode {
    TK_UPSCALER_OFF = 0,
    TK_UPSCALER_FSR1 = 1,           /* enlarges the finished picture                    */
    TK_UPSCALER_DLSS = 2,           /* the others put it together from several: they    */
    TK_UPSCALER_DLAA = 3,           /* act in the full lighting, FSR 1.0 everywhere else */
    TK_UPSCALER_FSR = 4
} TkUpscalerMode;

/* How much smaller the full lighting draws the world for DLSS and FSR. */
typedef enum TkUpscalerQuality {
    TK_UPSCALER_NATIVE = 0,         /* not at all: smoothing only (FSR Native AA) */
    TK_UPSCALER_QUALITY = 1,
    TK_UPSCALER_BALANCED = 2,
    TK_UPSCALER_PERFORMANCE = 3,
    TK_UPSCALER_ULTRA_PERFORMANCE = 4
} TkUpscalerQuality;

typedef enum TkAoQuality {
    TK_AO_OFF = 0,
    TK_AO_MEDIUM = 1,
    TK_AO_HIGH = 2,
    TK_AO_ULTRA = 3
} TkAoQuality;

/* Cosmetic blood layer. The game's own BLOOD option keeps authority over both. */
typedef enum TkGoreMode {
    TK_GORE_ORIGINAL = 0,
    TK_GORE_ULTRA = 1
} TkGoreMode;

typedef enum TkDynamicLightingMode {
    TK_DYN_LIGHT_OFF = 0,
    TK_DYN_LIGHT_ENHANCED = 1,
    TK_DYN_LIGHT_NEXTGEN_PBR = 2
} TkDynamicLightingMode;

typedef enum TkReflectionsMode {
    TK_REFL_OFF = 0,
    TK_REFL_WET_SHEEN = 1,
    TK_REFL_SSR_FULL = 2
} TkReflectionsMode;

typedef enum TkVolumetricFogMode {
    TK_VOL_FOG_OFF = 0,
    TK_VOL_FOG_SUBTLE = 1,
    TK_VOL_FOG_ATMOSPHERIC = 2
} TkVolumetricFogMode;

typedef enum TkTonemapMode {
    TK_TONEMAP_FILMIC_ACES = 0,
    TK_TONEMAP_NEUTRAL_PBR = 1,
    TK_TONEMAP_GRITTY_NOIR = 2,
    TK_TONEMAP_VIVID_HDR = 3
} TkTonemapMode;

/* ---- Page 5: Controls enums ---- */

/* Matches PS1 SIO 16-bit digital pad bit indices (0..15). */
typedef enum TkPs1Button {
    TK_BTN_SELECT   = 0,
    TK_BTN_L3       = 1,
    TK_BTN_R3       = 2,
    TK_BTN_START    = 3,
    TK_BTN_UP       = 4,
    TK_BTN_RIGHT    = 5,
    TK_BTN_DOWN     = 6,
    TK_BTN_LEFT     = 7,
    TK_BTN_L2       = 8,
    TK_BTN_R2       = 9,
    TK_BTN_L1       = 10,
    TK_BTN_R1       = 11,
    TK_BTN_TRIANGLE = 12,
    TK_BTN_CIRCLE   = 13,
    TK_BTN_CROSS    = 14,
    TK_BTN_SQUARE   = 15
} TkPs1Button;

typedef enum TkPromptSet {
    TK_PROMPT_XBOX = 0,
    TK_PROMPT_AUTO = 1,
    TK_PROMPT_PLAYSTATION = 2,
    TK_PROMPT_NINTENDO = 3,
    TK_PROMPT_KEYBOARD = 4
} TkPromptSet;

/* ---- Typed settings structs (all 7 pages) ---- */

typedef struct TkDisplaySettings {
    int32_t monitor_index;          /* 0..15 */
    TkWindowMode window_mode;       /* Windowed / Borderless Fullscreen */
    int32_t window_width;           /* 320..15360 */
    int32_t window_height;          /* 240..8640 */
    int32_t window_x;               /* TK_WINDOW_POS_AUTO or -32768..32768 */
    int32_t window_y;               /* TK_WINDOW_POS_AUTO or -32768..32768 */
    bool window_maximized;
    TkAspectMode aspect_mode;       /* 4:3 / 16:9 / 21:9 / 32:9 / Fit */
    TkHudSafeWidth hud_safe_width;  /* Centered HUD band on ultrawide (default 16:9) */
    float ui_scale;                 /* 0.75..2.0 */
    float hud_inset;                /* 0.0..10.0 (%) */
    TkHdrMode hdr_mode;             /* SDR / HDR10 / scRGB (gated on display support) */
    float hdr_paper_white_nits;     /* 80.0..500.0 nits */
    float hdr_peak_nits;            /* 200.0..4000.0 nits (>= paper_white) */
    float hdr_ui_brightness;        /* 0.5..2.0 UI brightness multiplier */
    float brightness;               /* 0.5..1.5 */
    float gamma;                    /* 0.7..1.4 */
} TkDisplaySettings;

typedef struct TkMotionSettings {
    TkMotionMode motion_mode;
    int32_t custom_fps_cap;         /* 30..1000 */
    bool vsync;
    TkFramePacing frame_pacing;
    bool low_latency;
    TkReflexMode reflex_mode;       /* Off / On / On + Boost (gated on low_latency_available) */
} TkMotionSettings;

typedef struct TkGraphicsSettings {
    int32_t internal_scale;         /* 1..8 (further clamped by GPU limits) */
    TkTextureFilter texture_filter; /* Nearest / Bilinear / Sharp3D / xBR HD */
    int32_t anisotropic_filtering;  /* 1 (Off), 2, 4, 8, 16 */
    TkAntiAliasing anti_aliasing;   /* Off / FXAA / MSAA2x (FXAA HQ) / MSAA4x (FXAA Ultra) */
    bool pgxp_stabilize;
    bool perspective_correct;
    bool pgxp_depth_buffer;         /* High-precision linear PGXP Z-buffer for 3D depth & Next-Gen FX */
    bool dithering;
    TkUpscalerMode upscaler;        /* Off / AMD FSR 1.0 / NVIDIA DLSS / NVIDIA DLAA / AMD FSR */
    TkUpscalerQuality upscaler_quality;
    int32_t sharpening;             /* 0..100 (%) CAS / RCAS sharpening */
    TkAoQuality ambient_occlusion;  /* Off / Medium / High / Ultra (GTAO + SSGI) */
    TkDynamicLightingMode dynamic_lighting; /* Off / Enhanced / Next-Gen PBR */
    bool path_tracing;              /* Path-traced lighting, shadows & multi-bounce GI */
    TkGoreMode gore;                /* Original / Ultra Gore (Remaster only, cosmetic) */
    bool hud_remaster;              /* forged fight HUD at window resolution (needs the HD pack) */
    TkReflectionsMode reflections;  /* Off / Wet Sheen / Full SSR */
    TkVolumetricFogMode volumetric_fog; /* Off / Subtle / Atmospheric */
    int32_t bloom_intensity;        /* 0..100 (%) Karis-averaged HDR bloom */
    TkTonemapMode tonemap_mode;     /* Filmic ACES / Neutral PBR / Gritty Noir / Vivid HDR */
    TkCrtFilter crt_filter;         /* Off / Scanlines / Aperture */
    TkFilmFilter film_filter;       /* Nearest / Smooth / Sharp / Bicubic + Chroma */
    bool hd_pack_enabled;
    char quick_switch_key[TK_SETTINGS_BINDING_MAX]; /* Quick Original <-> Remaster hotkey */
    char custom_effects[TK_SETTINGS_BINDING_MAX];   /* own effect tuning, kept while a quality preset is on:
                                                     * "lighting,contact,reflections,fog,bloom,sharpening", "" = none */
} TkGraphicsSettings;

typedef struct TkAudioSettings {
    char output_device_id[TK_SETTINGS_DEVICE_ID_MAX];
    int32_t master_volume;          /* 0..100 */
    int32_t cdda_volume;            /* 0..100 */
    int32_t spu_volume;             /* 0..100 */
    int32_t movie_volume;           /* 0..100 */
    bool mute;
    int32_t buffer_ms;              /* 10..100 */
    bool mute_on_focus_loss;
    bool limiter;
    bool menu_sounds;               /* Default true: sounds of the PC SETTINGS menu */
    bool enhanced;                  /* Default true: the game's own sounds rendered in high quality */
} TkAudioSettings;

typedef struct TkSeatConfig {
    char preferred_device_guid[TK_SETTINGS_GUID_MAX];
    char preferred_device_serial[TK_SETTINGS_SERIAL_MAX];
    bool keyboard_fallback;
    char pad_bindings[TK_PS1_BUTTON_COUNT][TK_SETTINGS_BINDING_MAX];
    char key_bindings[TK_PS1_BUTTON_COUNT][TK_SETTINGS_BINDING_MAX];
    float stick_deadzone;           /* 0.05..0.60 */
    float stick_enter_threshold;    /* 0.15..0.95 (>= stick_deadzone) */
    float stick_exit_threshold;     /* 0.05..0.90 (<= stick_enter_threshold - 0.05) */
    float trigger_enter_threshold;  /* 0.10..0.95 */
    float trigger_exit_threshold;   /* 0.05..0.90 (<= trigger_enter_threshold - 0.05) */
    int32_t rumble_strength;        /* 0..100 */
    char alt_menu_chord_button[TK_SETTINGS_BINDING_MAX];
} TkSeatConfig;

typedef struct TkControlsSettings {
    TkSeatConfig seats[TK_SETTINGS_MAX_SEATS];
    TkPromptSet prompt_set;         /* Xbox (default) / Auto / PS / Nintendo / Keyboard */
    bool mouse_ui_nav;              /* Default true; file field "menu_mouse" (the old field held the old default) */
    int32_t layouts_told;           /* the button layouts of the game the players know of (tk_pad_layout.h); no row */
} TkControlsSettings;

typedef struct TkInterfaceSettings {
    float hud_scale;                /* 0.8..1.4, remastered fight HUD */
    float safe_area_pct;            /* 0.0..10.0 */
    float text_scale;               /* 0.75..1.5 */
    bool high_contrast;
    bool reduce_flashes;
    bool reduce_camera_shake;
    bool subtitles;
    bool pause_on_focus_loss;
    char menu_focus[TK_SETTINGS_BINDING_MAX]; /* where the menu was left: "page:row,row,row,row,row" (four rows before 1.01) */
} TkInterfaceSettings;

typedef struct TkSystemSettings {
    char language[TK_SETTINGS_LANG_MAX];
    char profile_name[TK_SETTINGS_PROFILE_MAX];
    bool show_fps_overlay;
    bool diagnostics_enabled;       /* Always false by default */
    bool fast_loading;              /* Default true: instant resident loader */
    bool native_pc_saves;           /* Default true: seamless PC Save/Load slots */
    bool auto_save;                 /* Default true: auto-save on match/options/quit */
    int32_t active_save_slot;       /* 1..3 (default 1) */
} TkSystemSettings;

/* What the switches do: src/title/tk_cheats.h. All off by default. */
typedef struct TkCheatSettings {
    bool unlock_costumes;
    bool unlock_characters;
    bool ai_thrill_kills;
} TkCheatSettings;

typedef struct TkOnlineSettings {
    char player_name[TK_SETTINGS_BINDING_MAX]; /* What the others see; "" until MULTIPLAYER is opened */
    char server[TK_SETTINGS_SERVER_MAX];       /* "ws://host:port" of a game server; "" (default): local and direct */
} TkOnlineSettings;

typedef struct TkSettings {
    uint32_t schema_version;
    TkPresentationChoice presentation; /* Strictly "original" or "remaster" */
    TkDisplaySettings display;
    TkMotionSettings motion;
    TkGraphicsSettings graphics;
    TkAudioSettings audio;
    TkControlsSettings controls;
    TkInterfaceSettings ui;
    TkSystemSettings system;
    TkOnlineSettings online;
    TkCheatSettings cheats;
} TkSettings;

/* ---- Setting metadata descriptors ---- */

typedef enum TkSettingType {
    TK_SETTING_TYPE_BOOL = 0,
    TK_SETTING_TYPE_INT,
    TK_SETTING_TYPE_FLOAT,
    TK_SETTING_TYPE_ENUM,
    TK_SETTING_TYPE_STRING
} TkSettingType;

typedef struct TkSettingEnumOption {
    int32_t value;
    const char *token;              /* TOML value token */
    const char *label;              /* Human-readable UI label */
} TkSettingEnumOption;

typedef struct TkSettingMeta {
    const char *key;                /* Canonical "section.field" */
    const char *section;            /* TOML section */
    const char *field;              /* TOML key */
    const char *label;              /* UI label */
    const char *description;        /* Accessible help description */
    TkSettingPage page;
    TkSettingType type;
    size_t offset;                  /* offsetof(TkSettings, ...) */
    size_t size;                    /* sizeof(field) */
    double min_val;
    double max_val;
    double step;
    double default_num;
    const char *default_str;
    const TkSettingEnumOption *enum_options;
    size_t enum_count;
    uint32_t introduced_version;
    bool requires_restart;
    bool game_only;                 /* Unavailable on host import screen */
    bool requires_preview;          /* Guarded by 15s display preview timer */
} TkSettingMeta;

typedef void (*TkSettingApplyFn)(const TkSettings *settings,
                                 const TkSettingMeta *meta,
                                 void *user_data);

/* ---- Display 15-second preview state machine ---- */

typedef enum TkPreviewState {
    TK_PREVIEW_IDLE = 0,
    TK_PREVIEW_ACTIVE = 1,
    TK_PREVIEW_CONFIRMED = 2,
    TK_PREVIEW_REVERTED_USER = 3,
    TK_PREVIEW_REVERTED_TIMEOUT = 4
} TkPreviewState;

typedef struct TkDisplayPreview {
    TkPreviewState state;
    TkDisplaySettings committed;
    TkDisplaySettings candidate;
    double timeout_sec;
    double remaining_sec;
} TkDisplayPreview;

/* ---- Persistence, validation & migration types ---- */

typedef enum TkSettingsLoadStatus {
    TK_SETTINGS_LOAD_OK = 0,
    TK_SETTINGS_LOAD_DEFAULT_NEW = 1,        /* No file existed; initialized defaults */
    TK_SETTINGS_LOAD_MIGRATED = 2,           /* Loaded older schema and migrated */
    TK_SETTINGS_LOAD_RECOVERED_BACKUP = 3,   /* Primary corrupt/truncated; loaded .bak */
    TK_SETTINGS_LOAD_FALLBACK_DEFAULTS = 4,  /* Primary & backups unusable; reset defaults */
    TK_SETTINGS_LOAD_FUTURE_VERSION = 5      /* Loaded newer schema with best-effort clamp */
} TkSettingsLoadStatus;

typedef enum TkSettingsSaveStatus {
    TK_SETTINGS_SAVE_OK = 0,
    TK_SETTINGS_SAVE_ERR_INVALID_ARG = 1,
    TK_SETTINGS_SAVE_ERR_SERIALIZE = 2,
    TK_SETTINGS_SAVE_ERR_IO = 3
} TkSettingsSaveStatus;

typedef struct TkSettingsIoResult {
    TkSettingsLoadStatus load_status;
    TkSettingsSaveStatus save_status;
    uint32_t loaded_schema_version;
    uint32_t clamped_count;
    bool recovered_from_backup;
    char recovered_path[260];
    char message[256];
} TkSettingsIoResult;

typedef struct TkSettingsMigrationContext {
    uint32_t from_version;
    uint32_t to_version;
    const char *raw_source;
    size_t raw_length;
} TkSettingsMigrationContext;

/* Custom migration hook called when `from_version < TK_SETTINGS_SCHEMA_VERSION`.
 * Return true on success, false to treat the file as unreadable. */
typedef bool (*TkSettingsMigrateFn)(TkSettings *settings,
                                    const TkSettingsMigrationContext *ctx,
                                    void *user_data);

/* ---- Lifecycle, defaults & validation ---- */

void     tk_settings_init_defaults(TkSettings *settings);
void     tk_settings_init_seat_defaults(TkSeatConfig *seat, uint32_t seat_index);

/* Clamps all fields to legal ranges & invariants. Returns count of modified fields. */
uint32_t tk_settings_validate(TkSettings *settings);

/* Clamps graphics.internal_scale to hardware limit (`max_scale` clamped to 1..8). */
void     tk_settings_clamp_gpu_limits(TkSettings *settings, int32_t max_internal_scale);

/* Returns effective VSync request (always false when motion_mode == TK_MOTION_UNCAPPED). */
bool     tk_settings_effective_vsync(const TkSettings *settings);

/* Safe-start mode: resets Display, Motion & Graphics renderer settings to conservative
 * safe baselines without touching Controls (seats/bindings), Audio, UI, or saves. */
void     tk_settings_apply_safe_start(TkSettings *settings);

/* ---- Metadata introspection & apply dispatch ---- */

const TkSettingMeta *tk_settings_meta_table(size_t *out_count);
const TkSettingMeta *tk_settings_find_meta(const char *key);
size_t               tk_settings_meta_for_page(TkSettingPage page,
                                               const TkSettingMeta **out_list,
                                               size_t max_items);

const char *tk_settings_page_name(TkSettingPage page);
const char *tk_settings_ps1_button_name(TkPs1Button btn);

/* Does the keyboard play for this seat? Where keyboard_fallback says so, and for player 1 also when it
 * says so for nobody: the keyboard is never dead, and every page can name a key that works. */
bool tk_settings_seat_keyboard(const TkControlsSettings *controls, uint32_t seat);

/* Strictly two-choice presentation & remaster enum token/label helpers. */
const char          *tk_presentation_to_token(TkPresentationChoice choice);
bool                 tk_presentation_from_token(const char *token,
                                                TkPresentationChoice *out_choice);
TkPresentationChoice tk_presentation_toggle(TkPresentationChoice current);

const char *tk_aspect_mode_label(TkAspectMode mode);
bool        tk_aspect_mode_from_token(const char *token, TkAspectMode *out_mode);

const char *tk_hdr_mode_label(TkHdrMode mode);
const char *tk_gore_mode_label(TkGoreMode mode);

bool        tk_settings_is_available(const TkSettingMeta *meta, TkSettingContext ctx);
const char *tk_settings_unavailable_reason(const TkSettingMeta *meta, TkSettingContext ctx);

/* Compares `previous` and `current`, invoking `apply_fn` for every changed setting.
 * Returns true if any changed setting has `requires_restart == true`. */
bool tk_settings_diff_and_apply(const TkSettings *previous,
                                const TkSettings *current,
                                TkSettingApplyFn apply_fn,
                                void *user_data);

/* ---- Display 15-second preview state machine ---- */

void           tk_settings_preview_init(TkDisplayPreview *preview);
bool           tk_settings_begin_preview(TkDisplayPreview *preview,
                                         TkSettings *live,
                                         const TkDisplaySettings *candidate);
TkPreviewState tk_settings_tick_preview(TkDisplayPreview *preview,
                                        TkSettings *live,
                                        double dt_sec);
bool           tk_settings_confirm_preview(TkDisplayPreview *preview,
                                           TkSettings *live);
bool           tk_settings_revert_preview(TkDisplayPreview *preview,
                                          TkSettings *live);

/* ---- In-memory TOML serialization & parsing ---- */

/* Serializes `settings` (after validation on a copy) into a NUL-terminated UTF-8 TOML
 * buffer. Pass `buf == NULL` or `buf_size == 0` to query the required length (excluding NUL).
 * Returns length written (excluding NUL), or 0 on error. */
size_t tk_settings_serialize(const TkSettings *settings, char *buf, size_t buf_size);

/* Parses a UTF-8 TOML buffer into `out_settings`. Rejects corrupt/truncated buffers.
 * Runs `migrate_fn` (if provided) plus built-in migrations when schema_version < current. */
bool tk_settings_deserialize(const char *text,
                             size_t length,
                             TkSettings *out_settings,
                             TkSettingsMigrateFn migrate_fn,
                             void *migrate_user_data,
                             TkSettingsIoResult *out_result);

/* ---- Atomic disk persistence & automatic backup recovery ---- */

/* Loads settings from UTF-8 `path`. Automatically recovers from `<path>.bak` or
 * `<path>.bak.1` if the primary file is missing, corrupt, or truncated. */
bool tk_settings_load(const char *path,
                      TkSettings *out_settings,
                      TkSettingsIoResult *out_result);

bool tk_settings_load_ex(const char *path,
                         TkSettings *out_settings,
                         TkSettingsMigrateFn migrate_fn,
                         void *migrate_user_data,
                         TkSettingsIoResult *out_result);

/* Atomically saves settings to UTF-8 `path` via `<path>.tmp` -> flush ->
 * ReplaceFileW/MoveFileExW while maintaining rotating `<path>.bak` / `<path>.bak.1`. */
bool tk_settings_save(const char *path,
                      const TkSettings *settings,
                      TkSettingsIoResult *out_result);

/* Safe save wrapper that ensures unconfirmed preview display settings are never
 * persisted: if `preview` is active, persists `preview->committed` for Display. */
bool tk_settings_save_committed(const char *path,
                                const TkSettings *live,
                                const TkDisplayPreview *preview,
                                TkSettingsIoResult *out_result);

#ifdef __cplusplus
}
#endif

#endif /* TK_UI_SETTINGS_H */
