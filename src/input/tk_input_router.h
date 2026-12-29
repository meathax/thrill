#ifndef TK_INPUT_ROUTER_H
#define TK_INPUT_ROUTER_H

/*
 * tk_input_router.h — 4-Player PS1 Digital Input Router for Thrill Kill.
 *
 * Pipeline (THRILL_KILL_PC_PLAN.md Section 06):
 *   physical device -> seat (0..3) -> binding -> PS1 16-bit active-low word
 *                                                (0x41 digital pad identity)
 *
 * Design invariants:
 *   - Strictly 4 user seats (indices 0..3). Never exposes the internal 5th
 *     SIO multitap dummy slot (slot 4).
 *   - Active-low PS1 button convention: 0 = pressed, 1 = released,
 *     0xFFFF = neutral.
 *   - First-boot "any pad navigates" mode transitioning to explicit seat
 *     lock/join/swap/remove/reconnect/identify.
 *   - Persistent preference matching by (guid, serial, path) with explicit
 *     per-session disambiguation when identical same-model pads lack unique
 *     serial/path identifiers.
 *   - Steam Input virtual duplicate suppression policy + per-device override.
 *   - Disconnected seat reservation: immediately clears held bits (0xFFFF),
 *     zeros rumble motors, preserves seat reservation for reconnect, and
 *     NEVER migrates P3/P4 onto P1.
 *   - Analog left stick -> 8-way digital D-pad with adjustable radial deadzone
 *     and separate enter/exit hysteresis (supports diagonals, quarter-circle
 *     rolls, double-taps, zero synthetic auto-repeat).
 *   - Analog LT/RT -> digital L2/R2 with separate press/release hysteresis.
 *   - Deterministic opposing-direction conflict policy (default: Neutral;
 *     configurable: Last-Input-Wins).
 *   - Simultaneous compatible chords preserved (e.g. X+A = Square+Cross at
 *     warning, L1+R1+face buttons for Thrill Kill moves).
 *   - Keyboard-only play + simultaneous keyboard + multi-pad support.
 *   - Inverse binding query API (tk_input_query_binding_for_ps1_bit) driven by
 *     the same live binding table so prompt glyphs reflect remaps immediately.
 *   - Focus-loss handler zeroing all vibration motors and transient state.
 *
 * Decoupled from SDL3 headers so unit tests run directly with C11 while
 * main.cpp / SDL3 feeds events 1:1 into these neutral types.
 */

#include "tk_hotkey_chord.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Strictly 4 user-facing seats (P1..P4). Internal 5th SIO slot is never exposed. */
#define TK_MAX_USER_SEATS     4u
#define TK_ROUTER_MAX_DEVICES 32u

/* PS1 digital controller identity (SCPH-1080 / tap digital mode). */
#define TK_PS1_PAD_ID_DIGITAL 0x41u
#define TK_PS1_WORD_NEUTRAL   0xFFFFu

/* PS1 16-bit digital button indices (0..15), matching sio.h / main.cpp. */
typedef enum TkPs1ButtonIndex {
    TK_PS1_IDX_SELECT   = 0,
    TK_PS1_IDX_L3       = 1,
    TK_PS1_IDX_R3       = 2,
    TK_PS1_IDX_START    = 3,
    TK_PS1_IDX_UP       = 4,
    TK_PS1_IDX_RIGHT    = 5,
    TK_PS1_IDX_DOWN     = 6,
    TK_PS1_IDX_LEFT     = 7,
    TK_PS1_IDX_L2       = 8,
    TK_PS1_IDX_R2       = 9,
    TK_PS1_IDX_L1       = 10,
    TK_PS1_IDX_R1       = 11,
    TK_PS1_IDX_TRIANGLE = 12,
    TK_PS1_IDX_CIRCLE   = 13,
    TK_PS1_IDX_CROSS    = 14,
    TK_PS1_IDX_SQUARE   = 15,
    TK_PS1_IDX_COUNT    = 16
} TkPs1ButtonIndex;

/* Active-low PS1 button bit masks (clear bit in 0xFFFF word when pressed). */
#define TK_PS1_BIT_SELECT   ((uint16_t)(1u << TK_PS1_IDX_SELECT))
#define TK_PS1_BIT_L3       ((uint16_t)(1u << TK_PS1_IDX_L3))
#define TK_PS1_BIT_R3       ((uint16_t)(1u << TK_PS1_IDX_R3))
#define TK_PS1_BIT_START    ((uint16_t)(1u << TK_PS1_IDX_START))
#define TK_PS1_BIT_UP       ((uint16_t)(1u << TK_PS1_IDX_UP))
#define TK_PS1_BIT_RIGHT    ((uint16_t)(1u << TK_PS1_IDX_RIGHT))
#define TK_PS1_BIT_DOWN     ((uint16_t)(1u << TK_PS1_IDX_DOWN))
#define TK_PS1_BIT_LEFT     ((uint16_t)(1u << TK_PS1_IDX_LEFT))
#define TK_PS1_BIT_L2       ((uint16_t)(1u << TK_PS1_IDX_L2))
#define TK_PS1_BIT_R2       ((uint16_t)(1u << TK_PS1_IDX_R2))
#define TK_PS1_BIT_L1       ((uint16_t)(1u << TK_PS1_IDX_L1))
#define TK_PS1_BIT_R1       ((uint16_t)(1u << TK_PS1_IDX_R1))
#define TK_PS1_BIT_TRIANGLE ((uint16_t)(1u << TK_PS1_IDX_TRIANGLE))
#define TK_PS1_BIT_CIRCLE   ((uint16_t)(1u << TK_PS1_IDX_CIRCLE))
#define TK_PS1_BIT_CROSS    ((uint16_t)(1u << TK_PS1_IDX_CROSS))
#define TK_PS1_BIT_SQUARE   ((uint16_t)(1u << TK_PS1_IDX_SQUARE))

/* Neutral gamepad axis indices matching SDL3 SDL_GamepadAxis 1:1. */
typedef enum TkPadAxis {
    TK_PAD_AXIS_INVALID       = -1,
    TK_PAD_AXIS_LEFTX         = 0,
    TK_PAD_AXIS_LEFTY         = 1,
    TK_PAD_AXIS_RIGHTX        = 2,
    TK_PAD_AXIS_RIGHTY        = 3,
    TK_PAD_AXIS_LEFT_TRIGGER  = 4,
    TK_PAD_AXIS_RIGHT_TRIGGER = 5,
    TK_PAD_AXIS_COUNT         = 6
} TkPadAxis;

typedef enum TkInputKind {
    TK_INPUT_NONE         = 0,
    TK_INPUT_PAD_BUTTON   = 1, /* code = TkPadButton */
    TK_INPUT_PAD_AXIS_POS = 2, /* code = TkPadAxis (positive / trigger) */
    TK_INPUT_PAD_AXIS_NEG = 3, /* code = TkPadAxis (negative half) */
    TK_INPUT_KEY_SCANCODE = 4  /* code = TkScancode */
} TkInputKind;

typedef struct TkPhysicalInput {
    TkInputKind kind;
    int32_t     code;
} TkPhysicalInput;

typedef enum TkInputSource {
    TK_SOURCE_NONE     = 0u,
    TK_SOURCE_KEYBOARD = 1u << 0,
    TK_SOURCE_GAMEPAD  = 1u << 1,
    TK_SOURCE_BOTH     = (1u << 0) | (1u << 1)
} TkInputSource;

typedef struct TkBindingSlot {
    TkPhysicalInput pad_primary;
    TkPhysicalInput pad_secondary;
    TkPhysicalInput key_primary;
    TkPhysicalInput key_secondary;
} TkBindingSlot;

/* Result returned by tk_input_query_binding_for_ps1_bit() for prompt glyphs. */
typedef struct TkBindingQueryResult {
    bool            found;
    uint16_t        ps1_bit_mask;
    TkPhysicalInput pad_primary;
    TkPhysicalInput pad_secondary;
    TkPhysicalInput key_primary;
    TkPhysicalInput key_secondary;
    bool            left_stick_alias; /* True for D-pad bits when left stick -> D-pad is enabled */
    TkInputSource   preferred_source; /* Active/preferred source for prompt selection */
    TkPhysicalInput active_primary;   /* pad_primary when gamepad preferred, else key_primary */
} TkBindingQueryResult;

/* Analog left-stick to 8-way digital D-pad calibration. */
typedef struct TkStickCalibration {
    float radial_deadzone; /* Default 0.20f; inside this radius => strictly neutral */
    float enter_threshold; /* Default 0.45f; radial magnitude >= enter engages direction */
    float exit_threshold;  /* Default 0.30f; radial magnitude < exit disengages direction */
    float diag_enter;      /* Default 0.42f; |unit axis| >= diag_enter activates axis */
    float diag_exit;       /* Default 0.34f; |unit axis| < diag_exit deactivates axis */
} TkStickCalibration;

/* Analog LT/RT trigger to digital L2/R2 calibration. */
typedef struct TkTriggerCalibration {
    float press_threshold;   /* Default 0.50f; normalized trigger >= press engages L2/R2 */
    float release_threshold; /* Default 0.25f; normalized trigger < release disengages L2/R2 */
} TkTriggerCalibration;

/* Deterministic opposing-direction conflict policy (SOCD). */
typedef enum TkOpposingDirPolicy {
    TK_SOCD_NEUTRAL         = 0, /* Default: Left+Right => Neutral, Up+Down => Neutral */
    TK_SOCD_LAST_INPUT_WINS = 1  /* Optional: most recently pressed opposing dir wins */
} TkOpposingDirPolicy;

typedef enum TkDeviceOrigin {
    TK_DEV_ORIGIN_NATIVE        = 0,
    TK_DEV_ORIGIN_STEAM_VIRTUAL = 1,
    TK_DEV_ORIGIN_GENERIC_HID   = 2
} TkDeviceOrigin;

typedef enum TkSteamDuplicatePolicy {
    TK_STEAM_DUP_SUPPRESS_VIRTUAL_WHEN_NATIVE = 0, /* Default */
    TK_STEAM_DUP_PREFER_STEAM_VIRTUAL         = 1,
    TK_STEAM_DUP_ALLOW_ALL                    = 2
} TkSteamDuplicatePolicy;

typedef struct TkDevicePreference {
    bool valid;
    char guid[40];
    char serial[64];
    char path[128];
} TkDevicePreference;

typedef struct TkPhysicalDeviceInfo {
    uint32_t       instance_id;
    char           name[64];
    char           guid[40];
    char           serial[64];
    char           path[128];
    uint16_t       vendor_id;
    uint16_t       product_id;
    uint8_t        player_index_hint; /* 0xFF if none */
    TkDeviceOrigin origin;
    bool           has_stick_clicks;
    bool           is_mapped_gamepad;
} TkPhysicalDeviceInfo;

typedef enum TkSeatState {
    TK_SEAT_EMPTY                 = 0,
    TK_SEAT_ACTIVE                = 1,
    TK_SEAT_RESERVED_DISCONNECTED = 2
} TkSeatState;

/* Unified host event fed through tk_input_router_process_host_event(). */
typedef enum TkHostEventType {
    TK_HOST_EVT_NONE = 0,
    TK_HOST_EVT_KEY_DOWN,
    TK_HOST_EVT_KEY_UP,
    TK_HOST_EVT_PAD_BUTTON_DOWN,
    TK_HOST_EVT_PAD_BUTTON_UP,
    TK_HOST_EVT_PAD_AXIS,
    TK_HOST_EVT_RAW_JOY_BUTTON_DOWN, /* Ignored if same instance_id is a mapped gamepad */
    TK_HOST_EVT_RAW_JOY_BUTTON_UP,
    TK_HOST_EVT_RAW_JOY_AXIS,
    TK_HOST_EVT_DEVICE_DISCONNECTED,
    TK_HOST_EVT_FOCUS_LOST,
    TK_HOST_EVT_FOCUS_GAINED
} TkHostEventType;

typedef struct TkHostEvent {
    TkHostEventType type;
    uint32_t        device_id;
    int32_t         code;       /* TkScancode, TkPadButton, or TkPadAxis */
    int16_t         axis_value; /* Raw signed 16-bit SDL axis value (-32768..32767) */
    uint16_t        key_mod;
    bool            repeat;
} TkHostEvent;

/* Optional host rumble sink invoked whenever effective device rumble changes. */
typedef void (*TkRumbleCallback)(uint32_t device_id,
                                 uint8_t small_motor,
                                 uint8_t large_motor,
                                 void *user_data);

/* SIO digital pad output for one user seat (0..3). */
typedef struct TkSioSeatOutput {
    uint8_t  seat;       /* 0..3 */
    uint8_t  pad_id;     /* Always TK_PS1_PAD_ID_DIGITAL (0x41) */
    bool     connected;  /* True when seat is active (pad or keyboard) */
    uint16_t buttons;    /* 16-bit active-low PS1 digital button word */
    uint8_t  rumble_small;
    uint8_t  rumble_large;
} TkSioSeatOutput;

/* Public snapshot of a seat for the 1-4 assignment UI. */
typedef struct TkSeatSnapshot {
    uint8_t             seat;
    TkSeatState         state;
    uint32_t            device_id;
    uint8_t             input_sources;
    TkDevicePreference  preference;
    bool                needs_disambiguation;
    bool                left_stick_to_dpad;
    TkOpposingDirPolicy opposing_policy;
    TkStickCalibration  stick_cal;
    TkTriggerCalibration trigger_cal;
    float               rumble_strength;
    uint16_t            sampled_buttons;
    uint8_t             rumble_small;
    uint8_t             rumble_large;
} TkSeatSnapshot;

/* Public live-test telemetry for a connected physical device. */
typedef struct TkDeviceLiveTest {
    bool                 connected;
    bool                 suppressed_duplicate;
    bool                 needs_disambiguation;
    int8_t               assigned_seat; /* 0..3 or -1 if unassigned */
    uint32_t             raw_buttons_held;
    int16_t              raw_axes[TK_PAD_AXIS_COUNT];
    float                left_stick_x;
    float                left_stick_y;
    float                left_stick_radius;
    uint8_t              stick_dpad_mask; /* bit0=U, bit1=R, bit2=D, bit3=L */
    bool                 lt_digital;
    bool                 rt_digital;
    uint16_t             mapped_ps1_word;
    TkPhysicalDeviceInfo info;
} TkDeviceLiveTest;

/* Internal per-device runtime state. */
typedef struct TkRouterDevice {
    bool                 in_use;
    TkPhysicalDeviceInfo info;
    bool                 suppressed_duplicate;
    int8_t               manual_suppress; /* -1=auto, 0=force allow, 1=force suppress */
    bool                 needs_disambiguation;
    uint32_t             buttons_held;
    uint32_t             buttons_drained;
    int16_t              axes[TK_PAD_AXIS_COUNT];
    bool                 stick_engaged;
    uint8_t              stick_dir_mask;    /* bit0=U, bit1=R, bit2=D, bit3=L */
    uint8_t              stick_dir_drained; /* Held at menu close until released */
    bool                 trigger_active[2]; /* 0=LT, 1=RT */
    bool                 trigger_drained[2];
    bool                 axis_pos_active[TK_PAD_AXIS_COUNT];
    bool                 axis_neg_active[TK_PAD_AXIS_COUNT];
    bool                 axis_pos_drained[TK_PAD_AXIS_COUNT];
    bool                 axis_neg_drained[TK_PAD_AXIS_COUNT];
    uint8_t              last_rumble_small;
    uint8_t              last_rumble_large;
} TkRouterDevice;

/* Internal per-seat runtime state (strictly 4 seats). */
typedef struct TkInputSeatConfig {
    TkSeatState          state;
    uint32_t             device_id;
    uint8_t              input_sources;
    TkInputSource        last_active_source;
    TkDevicePreference   preference;
    bool                 left_stick_to_dpad;
    TkOpposingDirPolicy  opposing_policy;
    TkStickCalibration   stick_cal;
    TkTriggerCalibration trigger_cal;
    TkBindingSlot        bindings[TK_PS1_IDX_COUNT];
    float                rumble_strength;
    uint8_t              guest_rumble_small;
    uint8_t              guest_rumble_large;
    uint32_t             identify_remaining_ms;
    /* Monotonic SOCD direction tracking (0=UP, 1=RIGHT, 2=DOWN, 3=LEFT). */
    uint8_t              prev_raw_dirs;
    uint64_t             dir_press_seq[4];
} TkInputSeatConfig;

typedef struct TkInputRouter {
    bool                   window_focused;
    bool                   menu_open;
    bool                   any_pad_navigates;
    TkSteamDuplicatePolicy steam_policy;
    uint64_t               socd_seq_counter;
    uint64_t               kb_held[TK_SCANCODE_WORDS];
    uint64_t               kb_drained[TK_SCANCODE_WORDS];
    TkRouterDevice         devices[TK_ROUTER_MAX_DEVICES];
    TkInputSeatConfig      seats[TK_MAX_USER_SEATS];
    const TkHotkeyContext *hotkey_ctx;
    uint32_t               last_hotkey_close_gen;
    TkRumbleCallback       rumble_cb;
    void                  *rumble_user_data;
} TkInputRouter;

/* ---- Lifecycle & configuration ---- */

void tk_input_router_init(TkInputRouter *router);
void tk_input_router_attach_hotkey(TkInputRouter *router, const TkHotkeyContext *hotkey_ctx);
void tk_input_router_set_rumble_callback(TkInputRouter *router,
                                         TkRumbleCallback cb,
                                         void *user_data);

/* Always returns TK_MAX_USER_SEATS (4). Never exposes the 5th SIO dummy slot. */
uint8_t tk_input_get_user_seat_count(void);

/* Returns true if seat 2 or seat 3 (P3/P4) is occupied or reserved, indicating
 * that Port 1 SCPH-1070 multitap should be armed for 3-4 player play. */
bool tk_input_needs_multitap(const TkInputRouter *router);

/* Default calibration presets. */
TkStickCalibration   tk_input_default_stick_calibration(void);
TkTriggerCalibration tk_input_default_trigger_calibration(void);

/* Helper constructors for TkPhysicalInput. */
static inline TkPhysicalInput tk_input_none(void) {
    TkPhysicalInput in = { TK_INPUT_NONE, 0 };
    return in;
}
static inline TkPhysicalInput tk_input_pad_button(TkPadButton btn) {
    TkPhysicalInput in = { TK_INPUT_PAD_BUTTON, (int32_t)btn };
    return in;
}
static inline TkPhysicalInput tk_input_pad_axis_pos(TkPadAxis axis) {
    TkPhysicalInput in = { TK_INPUT_PAD_AXIS_POS, (int32_t)axis };
    return in;
}
static inline TkPhysicalInput tk_input_key(TkScancode sc) {
    TkPhysicalInput in = { TK_INPUT_KEY_SCANCODE, (int32_t)sc };
    return in;
}

/* ---- Unified host event pipeline ---- */

/* Runs tk_hotkey_process_event() FIRST (when hotkey_ctx != NULL), then updates
 * physical router state while respecting swallowed hotkeys and close-drains. */
void tk_input_router_process_host_event(TkInputRouter *router,
                                        TkHotkeyContext *hotkey_ctx,
                                        const TkHostEvent *ev,
                                        TkHotkeyResult *out_hotkey_result);

/* Direct low-level event feeds (for callers driving hotkey separately). */
void tk_input_on_key(TkInputRouter *router, int32_t scancode, bool down);
void tk_input_on_pad_button(TkInputRouter *router, uint32_t device_id,
                            TkPadButton button, bool down);
void tk_input_on_pad_axis(TkInputRouter *router, uint32_t device_id,
                          TkPadAxis axis, int16_t raw_value);

/* Menu open/close and focus-loss control.
 * When closing PC SETTINGS (open == false), snapshots all currently held
 * buttons, keys, stick directions, and triggers into neutralization masks
 * until physically released. */
void tk_input_set_menu_open(TkInputRouter *router, bool open);
void tk_input_on_focus_lost(TkInputRouter *router);
void tk_input_set_focused(TkInputRouter *router, bool focused);

/* ---- Physical device registry, Steam duplicate policy & preference matching ---- */

bool tk_input_is_steam_virtual_device(const TkPhysicalDeviceInfo *info);

/* Register a newly connected gamepad/HID device. Automatically resolves Steam
 * virtual duplicate suppression, identical-model ambiguity detection, and
 * unambiguous reconnection to a reserved/preferred seat. */
bool tk_input_on_device_connected(TkInputRouter *router,
                                  const TkPhysicalDeviceInfo *info);

/* Disconnect a physical device. Immediately clears all held bits (0xFFFF) and
 * zeros vibration motors on its seat, preserves the seat reservation for
 * reconnect, and NEVER migrates P3/P4 onto P1. */
void tk_input_on_device_disconnected(TkInputRouter *router, uint32_t device_id);

void tk_input_set_steam_policy(TkInputRouter *router, TkSteamDuplicatePolicy policy);

/* Explicit per-device selector override (-1 = follow policy, 0 = force allow,
 * 1 = force suppress). */
bool tk_input_set_device_suppress_override(TkInputRouter *router,
                                           uint32_t device_id,
                                           int8_t override_mode);

/* ---- 4-Seat assignment, first-boot navigation, swap/remove/identify ---- */

void tk_input_set_any_pad_navigates(TkInputRouter *router, bool enabled);
bool tk_input_get_any_pad_navigates(const TkInputRouter *router);

/* Lock seat 0 to device_id (exiting first-boot any-pad navigation). */
bool tk_input_seat_lock_from_device(TkInputRouter *router, uint32_t device_id);

/* Explicitly assign device_id to seat (0..3). Detaches device_id from any
 * prior seat cleanly and saves its (guid, serial, path) preference. */
bool tk_input_seat_join(TkInputRouter *router, uint8_t seat, uint32_t device_id);

/* Assign device_id to the first empty seat (0..3); returns seat index or -1. */
int8_t tk_input_seat_join_next_free(TkInputRouter *router, uint32_t device_id);

/* Swap two user seats (0..3), preserving each device's identity & preference. */
bool tk_input_seat_swap(TkInputRouter *router, uint8_t seat_a, uint8_t seat_b);

/* Remove gamepad assignment and reservation from seat (0..3), clearing held
 * state to 0xFFFF and zeroing rumble motors. */
bool tk_input_seat_remove(TkInputRouter *router, uint8_t seat);

/* Trigger an identify vibration pulse on the device occupying seat (0..3).
 * Returns the target device_id, or TK_DEVICE_ID_NONE if disconnected. */
uint32_t tk_input_seat_identify(TkInputRouter *router, uint8_t seat, uint32_t duration_ms);

/* Persist/restore a seat's (guid, serial, path) preference (e.g. from config). */
bool tk_input_set_seat_preference(TkInputRouter *router,
                                  uint8_t seat,
                                  const TkDevicePreference *pref);

/* Configure per-seat input source mask (TK_SOURCE_KEYBOARD / GAMEPAD / BOTH). */
bool tk_input_set_seat_sources(TkInputRouter *router, uint8_t seat, uint8_t source_mask);

/* ---- Calibration, SOCD conflict policy & live bindings ---- */

bool tk_input_set_stick_calibration(TkInputRouter *router,
                                    uint8_t seat,
                                    const TkStickCalibration *cal);
bool tk_input_set_trigger_calibration(TkInputRouter *router,
                                      uint8_t seat,
                                      const TkTriggerCalibration *cal);
bool tk_input_set_opposing_dir_policy(TkInputRouter *router,
                                      uint8_t seat,
                                      TkOpposingDirPolicy policy);

bool tk_input_set_pad_binding(TkInputRouter *router,
                              uint8_t seat,
                              uint16_t ps1_bit_mask,
                              TkPhysicalInput primary,
                              TkPhysicalInput secondary);
bool tk_input_set_key_binding(TkInputRouter *router,
                              uint8_t seat,
                              uint16_t ps1_bit_mask,
                              TkPhysicalInput primary,
                              TkPhysicalInput secondary);
bool tk_input_swap_pad_bindings(TkInputRouter *router,
                                uint8_t seat,
                                uint16_t ps1_bit_a,
                                uint16_t ps1_bit_b);
void tk_input_reset_seat_bindings(TkInputRouter *router, uint8_t seat);

/* Conflict check for remapping UI. */
bool tk_input_find_pad_conflict(const TkInputRouter *router,
                                uint8_t seat,
                                TkPhysicalInput input,
                                uint16_t exclude_ps1_bit,
                                uint16_t *out_conflicting_bit);

/* Inverse binding query for the prompt glyph renderer: resolves the live
 * physical button/axis/key bound to a given single PS1 bit on seat (0..3). */
bool tk_input_query_binding_for_ps1_bit(const TkInputRouter *router,
                                        uint8_t seat,
                                        uint16_t ps1_bit_mask,
                                        TkBindingQueryResult *out_result);

/* ---- Rumble & time tick ---- */

bool tk_input_set_seat_rumble_strength(TkInputRouter *router, uint8_t seat, float strength);
bool tk_input_set_seat_rumble(TkInputRouter *router,
                              uint8_t seat,
                              uint8_t small_motor,
                              uint8_t large_motor);
void tk_input_get_seat_rumble(const TkInputRouter *router,
                              uint8_t seat,
                              uint8_t *out_small,
                              uint8_t *out_large);
void tk_input_get_device_rumble(const TkInputRouter *router,
                                uint32_t device_id,
                                uint8_t *out_small,
                                uint8_t *out_large);

/* Advance identify pulse timers cleanly; stops identify rumble when elapsed. */
void tk_input_tick_ms(TkInputRouter *router, uint32_t delta_ms);

/* ---- Sampling & UI inspection ---- */

/* Sample active-low 16-bit PS1 digital pad word for seat (0..3).
 * Returns TK_PS1_WORD_NEUTRAL (0xFFFF) for out-of-range seats (>= 4),
 * disconnected seats, unfocused window, or while PC SETTINGS is open. */
uint16_t tk_input_sample_seat(const TkInputRouter *router, uint8_t seat);

/* Refresh one routed seat from a single SDL poll, then resolve its bindings.
 * A null keyboard snapshot disables keyboard input for this sample. */
uint16_t tk_input_poll_seat(TkInputRouter *router, uint8_t seat,
                            const uint8_t *keys, int key_count, uint32_t buttons,
                            const int16_t axes[TK_PAD_AXIS_COUNT]);

/* Sample all 4 user seats (0..3) into an SIO-ready snapshot array. */
void tk_input_sample_all_sio_seats(const TkInputRouter *router,
                                   TkSioSeatOutput out_seats[TK_MAX_USER_SEATS]);

bool tk_input_get_seat_snapshot(const TkInputRouter *router,
                                uint8_t seat,
                                TkSeatSnapshot *out_snapshot);

size_t tk_input_list_devices(const TkInputRouter *router,
                             TkDeviceLiveTest *out_devices,
                             size_t capacity);

bool tk_input_get_device_live_test(const TkInputRouter *router,
                                   uint32_t device_id,
                                   TkDeviceLiveTest *out_live);

#ifdef __cplusplus
}
#endif

#endif /* TK_INPUT_ROUTER_H */
