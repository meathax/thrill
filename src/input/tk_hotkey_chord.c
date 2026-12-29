#include "tk_hotkey_chord.h"

#include <string.h>

static bool is_valid_scancode(int32_t sc) {
    return sc > 0 && (uint32_t)sc < TK_SCANCODE_COUNT;
}

static bool is_valid_pad_button(int32_t btn) {
    return btn >= 0 && btn < (int32_t)TK_PAD_BTN_COUNT;
}

static bool bit_test(const uint64_t words[TK_SCANCODE_WORDS], int32_t sc) {
    if (!is_valid_scancode(sc)) return false;
    const uint32_t u = (uint32_t)sc;
    return (words[u >> 6] & (1ULL << (u & 63u))) != 0ULL;
}

static void bit_set(uint64_t words[TK_SCANCODE_WORDS], int32_t sc) {
    if (!is_valid_scancode(sc)) return;
    const uint32_t u = (uint32_t)sc;
    words[u >> 6] |= (1ULL << (u & 63u));
}

static void bit_clear(uint64_t words[TK_SCANCODE_WORDS], int32_t sc) {
    if (!is_valid_scancode(sc)) return;
    const uint32_t u = (uint32_t)sc;
    words[u >> 6] &= ~(1ULL << (u & 63u));
}

static TkHotkeyDeviceState *find_device(TkHotkeyContext *ctx, uint32_t device_id) {
    if (!ctx || device_id == TK_DEVICE_ID_NONE || device_id == TK_DEVICE_ID_KEYBOARD) {
        return NULL;
    }
    for (uint32_t i = 0; i < TK_HOTKEY_MAX_DEVICES; ++i) {
        if (ctx->devices[i].in_use && ctx->devices[i].device_id == device_id) {
            return &ctx->devices[i];
        }
    }
    return NULL;
}

static const TkHotkeyDeviceState *find_device_const(const TkHotkeyContext *ctx,
                                                    uint32_t device_id) {
    if (!ctx || device_id == TK_DEVICE_ID_NONE || device_id == TK_DEVICE_ID_KEYBOARD) {
        return NULL;
    }
    for (uint32_t i = 0; i < TK_HOTKEY_MAX_DEVICES; ++i) {
        if (ctx->devices[i].in_use && ctx->devices[i].device_id == device_id) {
            return &ctx->devices[i];
        }
    }
    return NULL;
}

static TkHotkeyDeviceState *find_or_alloc_device(TkHotkeyContext *ctx, uint32_t device_id) {
    TkHotkeyDeviceState *dev = find_device(ctx, device_id);
    if (dev) return dev;
    if (!ctx || device_id == TK_DEVICE_ID_NONE || device_id == TK_DEVICE_ID_KEYBOARD) {
        return NULL;
    }
    for (uint32_t i = 0; i < TK_HOTKEY_MAX_DEVICES; ++i) {
        if (!ctx->devices[i].in_use) {
            memset(&ctx->devices[i], 0, sizeof(ctx->devices[i]));
            ctx->devices[i].in_use = true;
            ctx->devices[i].device_id = device_id;
            return &ctx->devices[i];
        }
    }
    return NULL;
}

void tk_hotkey_init(TkHotkeyContext *ctx) {
    if (!ctx) return;
    memset(ctx, 0, sizeof(*ctx));
    ctx->window_focused = true;
    ctx->settings_open = false;
    ctx->initiating_device_id = TK_DEVICE_ID_NONE;
}

void tk_hotkey_on_device_disconnected(TkHotkeyContext *ctx, uint32_t device_id) {
    if (!ctx || device_id == TK_DEVICE_ID_NONE) return;
    TkHotkeyDeviceState *dev = find_device(ctx, device_id);
    if (dev) {
        memset(dev, 0, sizeof(*dev));
    }
    if (ctx->initiating_device_id == device_id) {
        ctx->initiating_device_id = TK_DEVICE_ID_NONE;
    }
}

void tk_hotkey_on_focus_lost(TkHotkeyContext *ctx) {
    if (!ctx) return;
    ctx->window_focused = false;
    ctx->f1_held = false;
    ctx->f1_latched = false;
    memset(ctx->kb_held, 0, sizeof(ctx->kb_held));
    memset(ctx->kb_drain, 0, sizeof(ctx->kb_drain));
    for (uint32_t i = 0; i < TK_HOTKEY_MAX_DEVICES; ++i) {
        if (!ctx->devices[i].in_use) continue;
        ctx->devices[i].held_mask = 0u;
        ctx->devices[i].drain_mask = 0u;
        ctx->devices[i].chord_latched = false;
        ctx->devices[i].alt_latched = false;
    }
    if (!ctx->settings_open) {
        ctx->initiating_device_id = TK_DEVICE_ID_NONE;
    }
}

void tk_hotkey_set_focused(TkHotkeyContext *ctx, bool focused) {
    if (!ctx) return;
    if (!focused) {
        tk_hotkey_on_focus_lost(ctx);
    } else {
        ctx->window_focused = true;
    }
}

void tk_hotkey_notify_settings_opened(TkHotkeyContext *ctx,
                                      uint32_t initiating_device_id) {
    if (!ctx) return;
    ctx->settings_open = true;
    if (initiating_device_id != TK_DEVICE_ID_NONE) {
        ctx->initiating_device_id = initiating_device_id;
    }
}

void tk_hotkey_consume_close_releases(TkHotkeyContext *ctx,
                                      TkMenuCloseReason reason,
                                      uint32_t closing_device_id) {
    if (!ctx) return;
    (void)reason;
    (void)closing_device_id;

    ctx->settings_open = false;
    ctx->initiating_device_id = TK_DEVICE_ID_NONE;
    ctx->close_generation++;

    /* Snapshot ALL currently held keyboard keys into the release-drain bitmap. */
    for (uint32_t w = 0; w < TK_SCANCODE_WORDS; ++w) {
        ctx->kb_drain[w] |= ctx->kb_held[w];
    }

    /* Snapshot ALL currently held gamepad buttons on every connected device
     * into its release-drain mask so closing PC SETTINGS via F1, L3+R3, B, or
     * Resume never leaks a held or released button into guest gameplay. */
    for (uint32_t i = 0; i < TK_HOTKEY_MAX_DEVICES; ++i) {
        if (!ctx->devices[i].in_use) continue;
        ctx->devices[i].drain_mask |= ctx->devices[i].held_mask;
    }
}

bool tk_hotkey_set_device_alt_bind(TkHotkeyContext *ctx,
                                   uint32_t device_id,
                                   uint32_t button_mask,
                                   bool disable_default_l3_r3) {
    if (!ctx || device_id == TK_DEVICE_ID_NONE || device_id == TK_DEVICE_ID_KEYBOARD) {
        return false;
    }
    const uint32_t valid_mask = (1u << (unsigned)TK_PAD_BTN_COUNT) - 1u;
    if ((button_mask & ~valid_mask) != 0u) {
        return false;
    }
    TkHotkeyDeviceState *dev = find_or_alloc_device(ctx, device_id);
    if (!dev) return false;
    dev->alt_bind_mask = button_mask;
    dev->disable_default_l3r3 = disable_default_l3_r3;
    /* If all buttons of the newly configured alt bind are already held, latch
     * it so configuring the bind doesn't instantaneously fire a false toggle. */
    dev->alt_latched = (button_mask != 0u) && ((dev->held_mask & button_mask) == button_mask);
    return true;
}

void tk_hotkey_clear_device_alt_bind(TkHotkeyContext *ctx, uint32_t device_id) {
    TkHotkeyDeviceState *dev = find_device(ctx, device_id);
    if (!dev) return;
    dev->alt_bind_mask = 0u;
    dev->disable_default_l3r3 = false;
    dev->alt_latched = false;
}

bool tk_hotkey_get_device_alt_bind(const TkHotkeyContext *ctx,
                                   uint32_t device_id,
                                   uint32_t *out_button_mask,
                                   bool *out_disable_default_l3_r3) {
    const TkHotkeyDeviceState *dev = find_device_const(ctx, device_id);
    if (!dev || dev->alt_bind_mask == 0u) {
        if (out_button_mask) *out_button_mask = 0u;
        if (out_disable_default_l3_r3) *out_disable_default_l3_r3 = false;
        return false;
    }
    if (out_button_mask) *out_button_mask = dev->alt_bind_mask;
    if (out_disable_default_l3_r3) *out_disable_default_l3_r3 = dev->disable_default_l3r3;
    return true;
}

static void handle_key_down(TkHotkeyContext *ctx,
                            const TkHotkeyEvent *ev,
                            TkHotkeyResult *res) {
    const int32_t sc = ev->code;
    if (!is_valid_scancode(sc)) return;

    if (!ctx->window_focused) {
        return;
    }

    /* F1 is the dedicated host settings toggle key: always swallowed when
     * unmodified so it never reaches guest gameplay, triggers once on
     * non-repeat keydown when focused and unarmed, and rearms ONLY on keyup. */
    if (sc == TK_SCANCODE_F1) {
        const uint16_t blocking_mods = (uint16_t)(TK_KEYMOD_ALT | TK_KEYMOD_CTRL | TK_KEYMOD_GUI);
        if ((ev->key_mod & blocking_mods) != 0u) {
            return;
        }
        res->swallowed = true;
        bit_set(ctx->kb_held, sc);
        ctx->f1_held = true;
        if (!ev->repeat && !ctx->f1_latched) {
            ctx->f1_latched = true;
            res->action = TK_CHORD_TOGGLE_SETTINGS;
            res->initiating_device_id = TK_DEVICE_ID_KEYBOARD;
            if (!ctx->settings_open) {
                ctx->initiating_device_id = TK_DEVICE_ID_KEYBOARD;
            }
        }
        return;
    }

    bit_set(ctx->kb_held, sc);

    /* Any key currently in the post-close release-drain mask stays swallowed
     * (including OS repeats) until its physical KEY_UP arrives. */
    if (bit_test(ctx->kb_drain, sc)) {
        res->swallowed = true;
    }
}

static void handle_key_up(TkHotkeyContext *ctx,
                          const TkHotkeyEvent *ev,
                          TkHotkeyResult *res) {
    const int32_t sc = ev->code;
    if (!is_valid_scancode(sc)) return;

    bit_clear(ctx->kb_held, sc);

    if (sc == TK_SCANCODE_F1) {
        ctx->f1_held = false;
        ctx->f1_latched = false;
        bit_clear(ctx->kb_drain, sc);
        res->swallowed = true;
        return;
    }

    if (bit_test(ctx->kb_drain, sc)) {
        bit_clear(ctx->kb_drain, sc);
        res->swallowed = true;
    }
}

static void handle_pad_button_down(TkHotkeyContext *ctx,
                                   const TkHotkeyEvent *ev,
                                   TkHotkeyResult *res) {
    if (!is_valid_pad_button(ev->code)) return;
    if (ev->device_id == TK_DEVICE_ID_NONE || ev->device_id == TK_DEVICE_ID_KEYBOARD) {
        return;
    }
    if (!ctx->window_focused) {
        return;
    }

    TkHotkeyDeviceState *dev = find_or_alloc_device(ctx, ev->device_id);
    if (!dev) return;

    const uint32_t bit = TK_PAD_BTN_BIT(ev->code);
    dev->held_mask |= bit;

    bool triggered = false;

    /* 1. Default same-device L3 + R3 chord (either order). */
    if (!dev->disable_default_l3r3 && (bit & TK_HOTKEY_DEFAULT_CHORD_MASK) != 0u) {
        if ((dev->held_mask & TK_HOTKEY_DEFAULT_CHORD_MASK) == TK_HOTKEY_DEFAULT_CHORD_MASK) {
            if (!dev->chord_latched) {
                dev->chord_latched = true;
                triggered = true;
            }
            /* Completing or re-pressing a button of an already-latched chord
             * is always swallowed. */
            res->swallowed = true;
        } else if (dev->chord_latched) {
            res->swallowed = true;
        }
    }

    /* 2. Optional per-device alternate single-button or multi-button chord. */
    if (dev->alt_bind_mask != 0u && (bit & dev->alt_bind_mask) != 0u) {
        if ((dev->held_mask & dev->alt_bind_mask) == dev->alt_bind_mask) {
            if (!dev->alt_latched) {
                dev->alt_latched = true;
                triggered = true;
            }
            res->swallowed = true;
        } else if (dev->alt_latched) {
            res->swallowed = true;
        }
    }

    if (triggered) {
        res->action = TK_CHORD_TOGGLE_SETTINGS;
        res->initiating_device_id = dev->device_id;
        res->swallowed = true;
        if (!ctx->settings_open) {
            ctx->initiating_device_id = dev->device_id;
        }
    }

    if ((dev->drain_mask & bit) != 0u) {
        res->swallowed = true;
    }
}

static void handle_pad_button_up(TkHotkeyContext *ctx,
                                 const TkHotkeyEvent *ev,
                                 TkHotkeyResult *res) {
    if (!is_valid_pad_button(ev->code)) return;
    TkHotkeyDeviceState *dev = find_device(ctx, ev->device_id);
    if (!dev) return;

    const uint32_t bit = TK_PAD_BTN_BIT(ev->code);
    dev->held_mask &= ~bit;

    /* Swallow release of any button belonging to a currently latched L3+R3
     * chord; unlatch ONLY once BOTH L3 and R3 are released on this device. */
    if (dev->chord_latched && (bit & TK_HOTKEY_DEFAULT_CHORD_MASK) != 0u) {
        res->swallowed = true;
        if ((dev->held_mask & TK_HOTKEY_DEFAULT_CHORD_MASK) == 0u) {
            dev->chord_latched = false;
        }
    }

    /* Same invariant for optional per-device alternate chord/button bind. */
    if (dev->alt_latched && (bit & dev->alt_bind_mask) != 0u) {
        res->swallowed = true;
        if ((dev->held_mask & dev->alt_bind_mask) == 0u) {
            dev->alt_latched = false;
        }
    }

    /* Post-close release drain: swallow this release and disarm the bit. */
    if ((dev->drain_mask & bit) != 0u) {
        dev->drain_mask &= ~bit;
        res->swallowed = true;
    }
}

void tk_hotkey_process_event(TkHotkeyContext *ctx,
                             const TkHotkeyEvent *ev,
                             TkHotkeyResult *out_result) {
    TkHotkeyResult local_res;
    local_res.action = TK_CHORD_NONE;
    local_res.swallowed = false;
    local_res.initiating_device_id = TK_DEVICE_ID_NONE;

    if (ctx && ev) {
        switch (ev->type) {
        case TK_HOTKEY_EVT_KEY_DOWN:
            handle_key_down(ctx, ev, &local_res);
            break;
        case TK_HOTKEY_EVT_KEY_UP:
            handle_key_up(ctx, ev, &local_res);
            break;
        case TK_HOTKEY_EVT_PAD_BUTTON_DOWN:
            handle_pad_button_down(ctx, ev, &local_res);
            break;
        case TK_HOTKEY_EVT_PAD_BUTTON_UP:
            handle_pad_button_up(ctx, ev, &local_res);
            break;
        case TK_HOTKEY_EVT_DEVICE_DISCONNECTED:
            tk_hotkey_on_device_disconnected(ctx, ev->device_id);
            break;
        case TK_HOTKEY_EVT_FOCUS_LOST:
            tk_hotkey_on_focus_lost(ctx);
            break;
        case TK_HOTKEY_EVT_FOCUS_GAINED:
            tk_hotkey_set_focused(ctx, true);
            break;
        case TK_HOTKEY_EVT_NONE:
        default:
            break;
        }
    }

    if (out_result) {
        *out_result = local_res;
    }
}

uint32_t tk_hotkey_get_initiating_device(const TkHotkeyContext *ctx) {
    return ctx ? ctx->initiating_device_id : TK_DEVICE_ID_NONE;
}

bool tk_hotkey_has_pending_drain(const TkHotkeyContext *ctx) {
    if (!ctx) return false;
    for (uint32_t w = 0; w < TK_SCANCODE_WORDS; ++w) {
        if (ctx->kb_drain[w] != 0ULL) return true;
    }
    for (uint32_t i = 0; i < TK_HOTKEY_MAX_DEVICES; ++i) {
        if (ctx->devices[i].in_use && ctx->devices[i].drain_mask != 0u) {
            return true;
        }
    }
    return false;
}

uint32_t tk_hotkey_get_pad_suppressed_mask(const TkHotkeyContext *ctx,
                                           uint32_t device_id) {
    const TkHotkeyDeviceState *dev = find_device_const(ctx, device_id);
    if (!dev) return 0u;
    uint32_t mask = dev->drain_mask;
    if (dev->chord_latched) {
        mask |= TK_HOTKEY_DEFAULT_CHORD_MASK;
    }
    if (dev->alt_latched) {
        mask |= dev->alt_bind_mask;
    }
    return mask;
}

bool tk_hotkey_is_key_suppressed(const TkHotkeyContext *ctx, int32_t scancode) {
    if (!ctx || !is_valid_scancode(scancode)) return false;
    if (scancode == TK_SCANCODE_F1) return true;
    return bit_test(ctx->kb_drain, scancode);
}
