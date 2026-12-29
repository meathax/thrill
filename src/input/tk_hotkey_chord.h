#ifndef TK_HOTKEY_CHORD_H
#define TK_HOTKEY_CHORD_H

/*
 * tk_hotkey_chord.h — Authoritative host-level PC SETTINGS hotkey & chord
 * edge detector for Thrill Kill.
 *
 * Design invariants (THRILL_KILL_PC_PLAN.md Section 07):
 *   1. Runs BEFORE guest input mapping and BEFORE UI event routing.
 *   2. F1 non-repeat keydown fires TK_CHORD_TOGGLE_SETTINGS once; rearms ONLY
 *      on F1 keyup (or window focus loss). OS key repeats are swallowed and
 *      never re-trigger.
 *   3. Same-device L3 + R3 (left stick click + right stick click on the SAME
 *      device_instance_id) fires TK_CHORD_TOGGLE_SETTINGS once when both
 *      become held (either click may arrive first), and latches until BOTH
 *      buttons are released on that device.
 *   4. Split clicks across different devices (Device A L3 + Device B R3)
 *      NEVER trigger.
 *   5. Optional per-device alternate single-button or multi-button chord
 *      rebind for controllers lacking stick clicks (e.g., arcade sticks).
 *   6. Release-drain state machine (tk_hotkey_consume_close_releases)
 *      snapshots all held keys and pad buttons when closing PC SETTINGS via
 *      F1, L3+R3, B/Back, or Resume, swallowing their releases and keeping
 *      them neutralized to guest input until physically released.
 *   7. Tracks initiating_device_id and cleanly clears device state on
 *      disconnect or window focus loss.
 *
 * Intentionally decoupled from SDL3 headers so unit tests run directly with
 * standard C11 while main.cpp / SDL3 maps events 1:1 into these neutral types.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Maximum concurrent physical gamepad instances tracked by the chord detector. */
#define TK_HOTKEY_MAX_DEVICES 32u

/* Scancode bitmap capacity (matches SDL3 SDL_SCANCODE_COUNT = 512). */
#define TK_SCANCODE_COUNT 512u
#define TK_SCANCODE_WORDS (TK_SCANCODE_COUNT / 64u)

/* Special device instance IDs. Real SDL3 SDL_JoystickID values are > 0 and
 * well below UINT32_MAX. */
#define TK_DEVICE_ID_NONE     0u
#define TK_DEVICE_ID_KEYBOARD 0xFFFFFFFFu

/* Neutral gamepad button indices matching SDL3 SDL_GamepadButton 1:1. */
typedef enum TkPadButton {
    TK_PAD_BTN_INVALID        = -1,
    TK_PAD_BTN_SOUTH          = 0,  /* Xbox A / PS Cross */
    TK_PAD_BTN_EAST           = 1,  /* Xbox B / PS Circle */
    TK_PAD_BTN_WEST           = 2,  /* Xbox X / PS Square */
    TK_PAD_BTN_NORTH          = 3,  /* Xbox Y / PS Triangle */
    TK_PAD_BTN_BACK           = 4,  /* Xbox View / PS Select */
    TK_PAD_BTN_GUIDE          = 5,  /* Home / Guide */
    TK_PAD_BTN_START          = 6,  /* Xbox Menu / PS Start */
    TK_PAD_BTN_LEFT_STICK     = 7,  /* L3 */
    TK_PAD_BTN_RIGHT_STICK    = 8,  /* R3 */
    TK_PAD_BTN_LEFT_SHOULDER  = 9,  /* LB / L1 */
    TK_PAD_BTN_RIGHT_SHOULDER = 10, /* RB / R1 */
    TK_PAD_BTN_DPAD_UP        = 11,
    TK_PAD_BTN_DPAD_DOWN      = 12,
    TK_PAD_BTN_DPAD_LEFT      = 13,
    TK_PAD_BTN_DPAD_RIGHT     = 14,
    TK_PAD_BTN_MISC1          = 15, /* Share / Capture / Mic */
    TK_PAD_BTN_RIGHT_PADDLE1  = 16,
    TK_PAD_BTN_LEFT_PADDLE1   = 17,
    TK_PAD_BTN_RIGHT_PADDLE2  = 18,
    TK_PAD_BTN_LEFT_PADDLE2   = 19,
    TK_PAD_BTN_TOUCHPAD       = 20,
    TK_PAD_BTN_MISC2          = 21,
    TK_PAD_BTN_MISC3          = 22,
    TK_PAD_BTN_MISC4          = 23,
    TK_PAD_BTN_MISC5          = 24,
    TK_PAD_BTN_MISC6          = 25,
    TK_PAD_BTN_COUNT          = 26
} TkPadButton;

#define TK_PAD_BTN_BIT(btn) (1u << (unsigned)(btn))

/* Default same-device settings toggle chord: L3 + R3. */
#define TK_HOTKEY_DEFAULT_CHORD_MASK \
    (TK_PAD_BTN_BIT(TK_PAD_BTN_LEFT_STICK) | TK_PAD_BTN_BIT(TK_PAD_BTN_RIGHT_STICK))

/* Neutral USB HID / SDL3 scancodes used by default bindings and host hotkeys. */
typedef enum TkScancode {
    TK_SCANCODE_UNKNOWN   = 0,
    TK_SCANCODE_A         = 4,
    TK_SCANCODE_B         = 5,
    TK_SCANCODE_C         = 6,
    TK_SCANCODE_D         = 7,
    TK_SCANCODE_E         = 8,
    TK_SCANCODE_F         = 9,
    TK_SCANCODE_G         = 10,
    TK_SCANCODE_H         = 11,
    TK_SCANCODE_I         = 12,
    TK_SCANCODE_J         = 13,
    TK_SCANCODE_K         = 14,
    TK_SCANCODE_L         = 15,
    TK_SCANCODE_M         = 16,
    TK_SCANCODE_N         = 17,
    TK_SCANCODE_O         = 18,
    TK_SCANCODE_P         = 19,
    TK_SCANCODE_Q         = 20,
    TK_SCANCODE_R         = 21,
    TK_SCANCODE_S         = 22,
    TK_SCANCODE_T         = 23,
    TK_SCANCODE_U         = 24,
    TK_SCANCODE_V         = 25,
    TK_SCANCODE_W         = 26,
    TK_SCANCODE_X         = 27,
    TK_SCANCODE_Y         = 28,
    TK_SCANCODE_Z         = 29,
    TK_SCANCODE_1         = 30,
    TK_SCANCODE_2         = 31,
    TK_SCANCODE_3         = 32,
    TK_SCANCODE_4         = 33,
    TK_SCANCODE_5         = 34,
    TK_SCANCODE_6         = 35,
    TK_SCANCODE_7         = 36,
    TK_SCANCODE_8         = 37,
    TK_SCANCODE_9         = 38,
    TK_SCANCODE_0         = 39,
    TK_SCANCODE_RETURN    = 40,
    TK_SCANCODE_ESCAPE    = 41,
    TK_SCANCODE_BACKSPACE = 42,
    TK_SCANCODE_TAB       = 43,
    TK_SCANCODE_SPACE     = 44,
    TK_SCANCODE_F1        = 58,
    TK_SCANCODE_F10       = 67,
    TK_SCANCODE_RIGHT     = 79,
    TK_SCANCODE_LEFT      = 80,
    TK_SCANCODE_DOWN      = 81,
    TK_SCANCODE_UP        = 82,
    TK_SCANCODE_KP_ENTER  = 88,
    TK_SCANCODE_LCTRL     = 224,
    TK_SCANCODE_LSHIFT    = 225,
    TK_SCANCODE_LALT      = 226,
    TK_SCANCODE_RCTRL     = 228,
    TK_SCANCODE_RSHIFT    = 229,
    TK_SCANCODE_RALT      = 230
} TkScancode;

/* Neutral modifier flags (ignores CapsLock / NumLock). */
enum {
    TK_KEYMOD_NONE  = 0u,
    TK_KEYMOD_CTRL  = 1u << 0,
    TK_KEYMOD_ALT   = 1u << 1,
    TK_KEYMOD_SHIFT = 1u << 2,
    TK_KEYMOD_GUI   = 1u << 3
};

typedef enum TkHotkeyEventType {
    TK_HOTKEY_EVT_NONE = 0,
    TK_HOTKEY_EVT_KEY_DOWN,
    TK_HOTKEY_EVT_KEY_UP,
    TK_HOTKEY_EVT_PAD_BUTTON_DOWN,
    TK_HOTKEY_EVT_PAD_BUTTON_UP,
    TK_HOTKEY_EVT_DEVICE_DISCONNECTED,
    TK_HOTKEY_EVT_FOCUS_LOST,
    TK_HOTKEY_EVT_FOCUS_GAINED
} TkHotkeyEventType;

typedef struct TkHotkeyEvent {
    TkHotkeyEventType type;
    uint32_t          device_id; /* Pad instance ID, or TK_DEVICE_ID_KEYBOARD / 0 for keys */
    int32_t           code;      /* TkScancode for key events, TkPadButton for pad events */
    uint16_t          key_mod;   /* TK_KEYMOD_* bitmask */
    bool              repeat;    /* OS key repeat flag */
} TkHotkeyEvent;

typedef enum TkChordAction {
    TK_CHORD_NONE = 0,
    TK_CHORD_TOGGLE_SETTINGS = 1
} TkChordAction;

typedef enum TkMenuCloseReason {
    TK_MENU_CLOSE_F1 = 0,
    TK_MENU_CLOSE_PAD_CHORD,
    TK_MENU_CLOSE_BACK_BUTTON,
    TK_MENU_CLOSE_RESUME,
    TK_MENU_CLOSE_EXTERNAL
} TkMenuCloseReason;

typedef struct TkHotkeyResult {
    TkChordAction action;
    bool          swallowed;            /* True => do NOT forward to guest or menu */
    uint32_t      initiating_device_id; /* Valid when action == TK_CHORD_TOGGLE_SETTINGS */
} TkHotkeyResult;

typedef struct TkHotkeyDeviceState {
    bool     in_use;
    uint32_t device_id;
    uint32_t held_mask;            /* Live held TkPadButton bitmask */
    uint32_t drain_mask;           /* Buttons neutralized until released */
    bool     chord_latched;        /* Latched after L3+R3 fires until BOTH release */
    uint32_t alt_bind_mask;        /* Optional per-device alt single/chord mask (0 = none) */
    bool     disable_default_l3r3; /* If true, only alt_bind_mask triggers on this pad */
    bool     alt_latched;          /* Latched after alt_bind fires until ALL alt bits release */
} TkHotkeyDeviceState;

typedef struct TkHotkeyContext {
    bool                window_focused;
    bool                settings_open;
    bool                f1_held;
    bool                f1_latched;
    uint32_t            initiating_device_id;
    uint32_t            close_generation;
    uint64_t            kb_held[TK_SCANCODE_WORDS];
    uint64_t            kb_drain[TK_SCANCODE_WORDS];
    TkHotkeyDeviceState devices[TK_HOTKEY_MAX_DEVICES];
} TkHotkeyContext;

/* Initialize/reset the hotkey chord detector (focused=true, settings_open=false). */
void tk_hotkey_init(TkHotkeyContext *ctx);

/* Process a single raw host event BEFORE guest mapping or menu routing. */
void tk_hotkey_process_event(TkHotkeyContext *ctx,
                             const TkHotkeyEvent *ev,
                             TkHotkeyResult *out_result);

/* Inform the detector that PC SETTINGS is now open (captures initiating device
 * if provided, or preserves the last toggle initiator if device_id == 0). */
void tk_hotkey_notify_settings_opened(TkHotkeyContext *ctx,
                                      uint32_t initiating_device_id);

/* Close-release drain state machine:
 * Called when PC SETTINGS closes via F1, L3+R3, B/Back, Resume, or external.
 * Snapshots all currently held keys and pad buttons into release-drain masks
 * so their release events are swallowed and stale held buttons remain
 * neutralized to guest input until physically released. */
void tk_hotkey_consume_close_releases(TkHotkeyContext *ctx,
                                      TkMenuCloseReason reason,
                                      uint32_t closing_device_id);

/* Configure an optional alternate single-button or multi-button chord on a
 * specific device (e.g., arcade sticks without L3/R3 stick clicks).
 * button_mask == 0 clears the alternate bind. Returns false only if invalid or
 * device table is full. */
bool tk_hotkey_set_device_alt_bind(TkHotkeyContext *ctx,
                                   uint32_t device_id,
                                   uint32_t button_mask,
                                   bool disable_default_l3_r3);

void tk_hotkey_clear_device_alt_bind(TkHotkeyContext *ctx, uint32_t device_id);

bool tk_hotkey_get_device_alt_bind(const TkHotkeyContext *ctx,
                                   uint32_t device_id,
                                   uint32_t *out_button_mask,
                                   bool *out_disable_default_l3_r3);

/* Explicit disconnect and focus helpers (equivalent to feeding the events). */
void tk_hotkey_on_device_disconnected(TkHotkeyContext *ctx, uint32_t device_id);
void tk_hotkey_on_focus_lost(TkHotkeyContext *ctx);
void tk_hotkey_set_focused(TkHotkeyContext *ctx, bool focused);

/* State & suppression queries for PC SETTINGS and the input router. */
uint32_t tk_hotkey_get_initiating_device(const TkHotkeyContext *ctx);
bool     tk_hotkey_has_pending_drain(const TkHotkeyContext *ctx);

/* Bitmask of TkPadButton bits currently suppressed (drained or latched chord)
 * on device_id — guest mapping MUST treat these buttons as released. */
uint32_t tk_hotkey_get_pad_suppressed_mask(const TkHotkeyContext *ctx,
                                           uint32_t device_id);
bool     tk_hotkey_is_key_suppressed(const TkHotkeyContext *ctx,
                                     int32_t scancode);

#ifdef __cplusplus
}
#endif

#endif /* TK_HOTKEY_CHORD_H */
