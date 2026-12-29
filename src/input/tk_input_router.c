#include "tk_input_router.h"

#include <ctype.h>
#include <math.h>
#include <string.h>

enum {
    STICK_DIR_UP    = 1u << 0,
    STICK_DIR_RIGHT = 1u << 1,
    STICK_DIR_DOWN  = 1u << 2,
    STICK_DIR_LEFT  = 1u << 3
};

static bool is_valid_seat(uint8_t seat) {
    return seat < TK_MAX_USER_SEATS;
}

static bool is_valid_scancode(int32_t sc) {
    return sc > 0 && (uint32_t)sc < TK_SCANCODE_COUNT;
}

static bool is_valid_pad_button(int32_t btn) {
    return btn >= 0 && btn < (int32_t)TK_PAD_BTN_COUNT;
}

static bool is_valid_pad_axis(int32_t axis) {
    return axis >= 0 && axis < (int32_t)TK_PAD_AXIS_COUNT;
}

static int ps1_bit_to_index(uint16_t mask) {
    if (mask == 0u || (mask & (uint16_t)(mask - 1u)) != 0u) {
        return -1;
    }
    for (int i = 0; i < (int)TK_PS1_IDX_COUNT; ++i) {
        if (mask == (uint16_t)(1u << i)) {
            return i;
        }
    }
    return -1;
}

static bool kb_bit_test(const uint64_t words[TK_SCANCODE_WORDS], int32_t sc) {
    if (!is_valid_scancode(sc)) return false;
    const uint32_t u = (uint32_t)sc;
    return (words[u >> 6] & (1ULL << (u & 63u))) != 0ULL;
}

static void kb_bit_set(uint64_t words[TK_SCANCODE_WORDS], int32_t sc) {
    if (!is_valid_scancode(sc)) return;
    const uint32_t u = (uint32_t)sc;
    words[u >> 6] |= (1ULL << (u & 63u));
}

static void kb_bit_clear(uint64_t words[TK_SCANCODE_WORDS], int32_t sc) {
    if (!is_valid_scancode(sc)) return;
    const uint32_t u = (uint32_t)sc;
    words[u >> 6] &= ~(1ULL << (u & 63u));
}

static float clampf(float v, float lo, float hi) {
    if (!isfinite(v)) return lo;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void copy_str(char *dst, size_t dst_size, const char *src) {
    if (!dst || dst_size == 0u) return;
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

static bool str_contains_ci(const char *haystack, const char *needle) {
    if (!haystack || !needle || !needle[0]) return false;
    const size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; ++p) {
        size_t i = 0u;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            ++i;
        }
        if (i == nlen) return true;
    }
    return false;
}

static bool inputs_equal(TkPhysicalInput a, TkPhysicalInput b) {
    if (a.kind == TK_INPUT_NONE || b.kind == TK_INPUT_NONE) return false;
    return a.kind == b.kind && a.code == b.code;
}

static TkRouterDevice *find_device(TkInputRouter *router, uint32_t device_id) {
    if (!router || device_id == TK_DEVICE_ID_NONE || device_id == TK_DEVICE_ID_KEYBOARD) {
        return NULL;
    }
    for (uint32_t i = 0; i < TK_ROUTER_MAX_DEVICES; ++i) {
        if (router->devices[i].in_use && router->devices[i].info.instance_id == device_id) {
            return &router->devices[i];
        }
    }
    return NULL;
}

static const TkRouterDevice *find_device_const(const TkInputRouter *router, uint32_t device_id) {
    if (!router || device_id == TK_DEVICE_ID_NONE || device_id == TK_DEVICE_ID_KEYBOARD) {
        return NULL;
    }
    for (uint32_t i = 0; i < TK_ROUTER_MAX_DEVICES; ++i) {
        if (router->devices[i].in_use && router->devices[i].info.instance_id == device_id) {
            return &router->devices[i];
        }
    }
    return NULL;
}

static int8_t find_seat_for_device(const TkInputRouter *router, uint32_t device_id) {
    if (!router || device_id == TK_DEVICE_ID_NONE || device_id == TK_DEVICE_ID_KEYBOARD) {
        return -1;
    }
    for (uint8_t s = 0; s < TK_MAX_USER_SEATS; ++s) {
        if (router->seats[s].state == TK_SEAT_ACTIVE &&
            router->seats[s].device_id == device_id) {
            return (int8_t)s;
        }
    }
    return -1;
}

/* Only unassigned pads can navigate for P1 before a pad is locked in. */
static bool navigation_pad(const TkInputRouter *router, const TkRouterDevice *dev) {
    return dev->in_use && !dev->suppressed_duplicate &&
           find_seat_for_device(router, dev->info.instance_id) < 0;
}

static bool has_navigation_pad(const TkInputRouter *router, uint8_t seat) {
    if (seat != 0u || !router->any_pad_navigates || router->seats[0].state != TK_SEAT_EMPTY ||
        !(router->seats[0].input_sources & TK_SOURCE_GAMEPAD)) return false;
    for (uint32_t i = 0; i < TK_ROUTER_MAX_DEVICES; ++i) {
        if (navigation_pad(router, &router->devices[i])) return true;
    }
    return false;
}

static void preference_from_device(TkDevicePreference *pref, const TkPhysicalDeviceInfo *info) {
    if (!pref) return;
    memset(pref, 0, sizeof(*pref));
    if (!info) return;
    copy_str(pref->guid, sizeof(pref->guid), info->guid);
    copy_str(pref->serial, sizeof(pref->serial), info->serial);
    copy_str(pref->path, sizeof(pref->path), info->path);
    pref->valid = (pref->guid[0] != '\0' || pref->serial[0] != '\0' || pref->path[0] != '\0');
}

TkStickCalibration tk_input_default_stick_calibration(void) {
    TkStickCalibration cal;
    cal.radial_deadzone = 0.20f;
    cal.enter_threshold = 0.45f;
    cal.exit_threshold  = 0.30f;
    cal.diag_enter      = 0.42f;
    cal.diag_exit       = 0.34f;
    return cal;
}

TkTriggerCalibration tk_input_default_trigger_calibration(void) {
    TkTriggerCalibration cal;
    cal.press_threshold   = 0.50f;
    cal.release_threshold = 0.25f;
    return cal;
}

static TkStickCalibration sanitize_stick_cal(const TkStickCalibration *in) {
    TkStickCalibration cal = in ? *in : tk_input_default_stick_calibration();
    cal.radial_deadzone = clampf(cal.radial_deadzone, 0.0f, 0.90f);
    cal.exit_threshold  = clampf(cal.exit_threshold, cal.radial_deadzone, 0.95f);
    cal.enter_threshold = clampf(cal.enter_threshold, cal.exit_threshold, 0.99f);
    cal.diag_enter      = clampf(cal.diag_enter, 0.15f, 0.70f);
    cal.diag_exit       = clampf(cal.diag_exit, 0.10f, cal.diag_enter);
    return cal;
}

static TkTriggerCalibration sanitize_trigger_cal(const TkTriggerCalibration *in) {
    TkTriggerCalibration cal = in ? *in : tk_input_default_trigger_calibration();
    cal.release_threshold = clampf(cal.release_threshold, 0.05f, 0.95f);
    cal.press_threshold   = clampf(cal.press_threshold, cal.release_threshold, 0.99f);
    return cal;
}

static void init_default_seat_bindings(TkInputSeatConfig *seat) {
    memset(seat->bindings, 0, sizeof(seat->bindings));

    /* Xbox-style SDL3 positional mapping -> PS1 digital pad (0x41 identity).
     * L3/R3 remain unbound by default because L3+R3 toggles PC SETTINGS. */
    seat->bindings[TK_PS1_IDX_CROSS].pad_primary    = tk_input_pad_button(TK_PAD_BTN_SOUTH);
    seat->bindings[TK_PS1_IDX_CIRCLE].pad_primary   = tk_input_pad_button(TK_PAD_BTN_EAST);
    seat->bindings[TK_PS1_IDX_SQUARE].pad_primary   = tk_input_pad_button(TK_PAD_BTN_WEST);
    seat->bindings[TK_PS1_IDX_TRIANGLE].pad_primary = tk_input_pad_button(TK_PAD_BTN_NORTH);

    seat->bindings[TK_PS1_IDX_L1].pad_primary       = tk_input_pad_button(TK_PAD_BTN_LEFT_SHOULDER);
    seat->bindings[TK_PS1_IDX_R1].pad_primary       = tk_input_pad_button(TK_PAD_BTN_RIGHT_SHOULDER);
    seat->bindings[TK_PS1_IDX_L2].pad_primary       = tk_input_pad_axis_pos(TK_PAD_AXIS_LEFT_TRIGGER);
    seat->bindings[TK_PS1_IDX_R2].pad_primary       = tk_input_pad_axis_pos(TK_PAD_AXIS_RIGHT_TRIGGER);

    seat->bindings[TK_PS1_IDX_SELECT].pad_primary   = tk_input_pad_button(TK_PAD_BTN_BACK);
    seat->bindings[TK_PS1_IDX_START].pad_primary    = tk_input_pad_button(TK_PAD_BTN_START);

    seat->bindings[TK_PS1_IDX_UP].pad_primary       = tk_input_pad_button(TK_PAD_BTN_DPAD_UP);
    seat->bindings[TK_PS1_IDX_RIGHT].pad_primary    = tk_input_pad_button(TK_PAD_BTN_DPAD_RIGHT);
    seat->bindings[TK_PS1_IDX_DOWN].pad_primary     = tk_input_pad_button(TK_PAD_BTN_DPAD_DOWN);
    seat->bindings[TK_PS1_IDX_LEFT].pad_primary     = tk_input_pad_button(TK_PAD_BTN_DPAD_LEFT);

    /* Only until the settings are read, a moment after the start: what a player has by default is
     * k_default_p1_key_bindings in tk_settings.c. (arrows + WASD, Z/X/C/V + J/K/U/I, Q/E/1/3, Enter/Backspace)
     * F1 is intentionally never bound here (reserved for PC SETTINGS). */
    seat->bindings[TK_PS1_IDX_UP].key_primary        = tk_input_key(TK_SCANCODE_UP);
    seat->bindings[TK_PS1_IDX_UP].key_secondary      = tk_input_key(TK_SCANCODE_W);
    seat->bindings[TK_PS1_IDX_RIGHT].key_primary     = tk_input_key(TK_SCANCODE_RIGHT);
    seat->bindings[TK_PS1_IDX_RIGHT].key_secondary   = tk_input_key(TK_SCANCODE_D);
    seat->bindings[TK_PS1_IDX_DOWN].key_primary      = tk_input_key(TK_SCANCODE_DOWN);
    seat->bindings[TK_PS1_IDX_DOWN].key_secondary    = tk_input_key(TK_SCANCODE_S);
    seat->bindings[TK_PS1_IDX_LEFT].key_primary      = tk_input_key(TK_SCANCODE_LEFT);
    seat->bindings[TK_PS1_IDX_LEFT].key_secondary    = tk_input_key(TK_SCANCODE_A);

    seat->bindings[TK_PS1_IDX_CROSS].key_primary     = tk_input_key(TK_SCANCODE_Z);
    seat->bindings[TK_PS1_IDX_CROSS].key_secondary   = tk_input_key(TK_SCANCODE_J);
    seat->bindings[TK_PS1_IDX_CIRCLE].key_primary    = tk_input_key(TK_SCANCODE_X);
    seat->bindings[TK_PS1_IDX_CIRCLE].key_secondary  = tk_input_key(TK_SCANCODE_K);
    seat->bindings[TK_PS1_IDX_SQUARE].key_primary    = tk_input_key(TK_SCANCODE_C);
    seat->bindings[TK_PS1_IDX_SQUARE].key_secondary  = tk_input_key(TK_SCANCODE_U);
    seat->bindings[TK_PS1_IDX_TRIANGLE].key_primary  = tk_input_key(TK_SCANCODE_V);
    seat->bindings[TK_PS1_IDX_TRIANGLE].key_secondary = tk_input_key(TK_SCANCODE_I);

    seat->bindings[TK_PS1_IDX_L1].key_primary        = tk_input_key(TK_SCANCODE_Q);
    seat->bindings[TK_PS1_IDX_R1].key_primary        = tk_input_key(TK_SCANCODE_E);
    seat->bindings[TK_PS1_IDX_L2].key_primary        = tk_input_key(TK_SCANCODE_1);
    seat->bindings[TK_PS1_IDX_L2].key_secondary      = tk_input_key(TK_SCANCODE_LSHIFT);
    seat->bindings[TK_PS1_IDX_R2].key_primary        = tk_input_key(TK_SCANCODE_3);
    seat->bindings[TK_PS1_IDX_R2].key_secondary      = tk_input_key(TK_SCANCODE_RSHIFT);

    seat->bindings[TK_PS1_IDX_START].key_primary     = tk_input_key(TK_SCANCODE_RETURN);
    seat->bindings[TK_PS1_IDX_SELECT].key_primary    = tk_input_key(TK_SCANCODE_BACKSPACE);
    seat->bindings[TK_PS1_IDX_SELECT].key_secondary  = tk_input_key(TK_SCANCODE_TAB);
}

static void compute_device_rumble_values(const TkInputRouter *router,
                                         const TkRouterDevice *dev,
                                         uint8_t *out_small,
                                         uint8_t *out_large) {
    uint8_t small_v = 0u;
    uint8_t large_v = 0u;

    if (router && dev && dev->in_use && router->window_focused && !dev->suppressed_duplicate) {
        const int8_t seat_idx = find_seat_for_device(router, dev->info.instance_id);
        if (seat_idx >= 0 && seat_idx < (int8_t)TK_MAX_USER_SEATS) {
            const TkInputSeatConfig *seat = &router->seats[seat_idx];
            if (seat->state == TK_SEAT_ACTIVE) {
                if (seat->identify_remaining_ms > 0u) {
                    /* Identify pulse runs even inside PC SETTINGS Controls screen. */
                    small_v = 180u;
                    large_v = 160u;
                } else if (!router->menu_open) {
                    const float s = clampf(seat->rumble_strength, 0.0f, 1.0f);
                    const int sc = (int)lroundf((float)seat->guest_rumble_small * s);
                    const int lc = (int)lroundf((float)seat->guest_rumble_large * s);
                    small_v = (uint8_t)(sc < 0 ? 0 : (sc > 255 ? 255 : sc));
                    large_v = (uint8_t)(lc < 0 ? 0 : (lc > 255 ? 255 : lc));
                }
            }
        }
    }

    if (out_small) *out_small = small_v;
    if (out_large) *out_large = large_v;
}

static void sync_device_rumble(TkInputRouter *router, TkRouterDevice *dev) {
    if (!router || !dev || !dev->in_use) return;
    uint8_t small_v = 0u;
    uint8_t large_v = 0u;
    compute_device_rumble_values(router, dev, &small_v, &large_v);
    if (small_v != dev->last_rumble_small || large_v != dev->last_rumble_large) {
        dev->last_rumble_small = small_v;
        dev->last_rumble_large = large_v;
        if (router->rumble_cb) {
            router->rumble_cb(dev->info.instance_id, small_v, large_v, router->rumble_user_data);
        }
    }
}

static void sync_all_rumble(TkInputRouter *router) {
    if (!router) return;
    for (uint32_t i = 0; i < TK_ROUTER_MAX_DEVICES; ++i) {
        if (router->devices[i].in_use) {
            sync_device_rumble(router, &router->devices[i]);
        }
    }
}

static const TkStickCalibration *get_device_stick_cal(const TkInputRouter *router,
                                                      uint32_t device_id,
                                                      TkStickCalibration *fallback_buf) {
    const int8_t seat = find_seat_for_device(router, device_id);
    if (seat >= 0 && seat < (int8_t)TK_MAX_USER_SEATS) {
        return &router->seats[seat].stick_cal;
    }
    if (router && router->any_pad_navigates) {
        return &router->seats[0].stick_cal;
    }
    *fallback_buf = tk_input_default_stick_calibration();
    return fallback_buf;
}

static const TkTriggerCalibration *get_device_trigger_cal(const TkInputRouter *router,
                                                          uint32_t device_id,
                                                          TkTriggerCalibration *fallback_buf) {
    const int8_t seat = find_seat_for_device(router, device_id);
    if (seat >= 0 && seat < (int8_t)TK_MAX_USER_SEATS) {
        return &router->seats[seat].trigger_cal;
    }
    if (router && router->any_pad_navigates) {
        return &router->seats[0].trigger_cal;
    }
    *fallback_buf = tk_input_default_trigger_calibration();
    return fallback_buf;
}

static void update_device_stick_hysteresis(TkRouterDevice *dev,
                                           const TkStickCalibration *cal) {
    const float fx = clampf((float)dev->axes[TK_PAD_AXIS_LEFTX] / 32767.0f, -1.0f, 1.0f);
    const float fy = clampf((float)dev->axes[TK_PAD_AXIS_LEFTY] / 32767.0f, -1.0f, 1.0f);
    const float r  = sqrtf(fx * fx + fy * fy);

    if (!dev->stick_engaged) {
        if (r >= cal->enter_threshold && r >= cal->radial_deadzone && r > 0.0f) {
            dev->stick_engaged = true;
        }
    } else {
        if (r < cal->exit_threshold || r < cal->radial_deadzone) {
            dev->stick_engaged = false;
        }
    }

    uint8_t next_mask = 0u;
    if (dev->stick_engaged && r > 1e-6f) {
        const float ux = fx / r;
        const float uy = fy / r;
        const uint8_t prev = dev->stick_dir_mask;

        if (ux >= cal->diag_enter ||
            ((prev & STICK_DIR_RIGHT) != 0u && ux >= cal->diag_exit)) {
            next_mask |= STICK_DIR_RIGHT;
        } else if (ux <= -cal->diag_enter ||
                   ((prev & STICK_DIR_LEFT) != 0u && ux <= -cal->diag_exit)) {
            next_mask |= STICK_DIR_LEFT;
        }

        if (uy <= -cal->diag_enter ||
            ((prev & STICK_DIR_UP) != 0u && uy <= -cal->diag_exit)) {
            next_mask |= STICK_DIR_UP;
        } else if (uy >= cal->diag_enter ||
                   ((prev & STICK_DIR_DOWN) != 0u && uy >= cal->diag_exit)) {
            next_mask |= STICK_DIR_DOWN;
        }
    }

    dev->stick_dir_mask = next_mask;
    /* Once a drained stick direction returns to neutral, rearm it. */
    dev->stick_dir_drained &= next_mask;
}

static void update_device_trigger_hysteresis(TkRouterDevice *dev,
                                             int trig_idx,
                                             const TkTriggerCalibration *cal) {
    const TkPadAxis axis = (trig_idx == 0) ? TK_PAD_AXIS_LEFT_TRIGGER
                                           : TK_PAD_AXIS_RIGHT_TRIGGER;
    const int16_t raw = dev->axes[axis];
    const float v = (raw > 0) ? clampf((float)raw / 32767.0f, 0.0f, 1.0f) : 0.0f;

    if (!dev->trigger_active[trig_idx]) {
        if (v >= cal->press_threshold) {
            dev->trigger_active[trig_idx] = true;
        }
    } else {
        if (v < cal->release_threshold) {
            dev->trigger_active[trig_idx] = false;
        }
    }

    if (!dev->trigger_active[trig_idx]) {
        dev->trigger_drained[trig_idx] = false;
    }
}

static void update_device_generic_axis(TkRouterDevice *dev,
                                       TkPadAxis axis,
                                       const TkStickCalibration *cal) {
    const float v = clampf((float)dev->axes[axis] / 32767.0f, -1.0f, 1.0f);
    if (!dev->axis_pos_active[axis]) {
        if (v >= cal->enter_threshold) dev->axis_pos_active[axis] = true;
    } else {
        if (v < cal->exit_threshold) dev->axis_pos_active[axis] = false;
    }
    if (!dev->axis_pos_active[axis]) {
        dev->axis_pos_drained[axis] = false;
    }
    if (!dev->axis_neg_active[axis]) {
        if (v <= -cal->enter_threshold) dev->axis_neg_active[axis] = true;
    } else {
        if (v > -cal->exit_threshold) dev->axis_neg_active[axis] = false;
    }
    if (!dev->axis_neg_active[axis]) {
        dev->axis_neg_drained[axis] = false;
    }
}

static void refresh_device_analog_states(const TkInputRouter *router, TkRouterDevice *dev) {
    if (!dev || !dev->in_use) return;
    TkStickCalibration stick_fb;
    TkTriggerCalibration trig_fb;
    const TkStickCalibration *scal = get_device_stick_cal(router, dev->info.instance_id, &stick_fb);
    const TkTriggerCalibration *tcal = get_device_trigger_cal(router, dev->info.instance_id, &trig_fb);

    update_device_stick_hysteresis(dev, scal);
    update_device_trigger_hysteresis(dev, 0, tcal);
    update_device_trigger_hysteresis(dev, 1, tcal);
    for (int a = 0; a < (int)TK_PAD_AXIS_COUNT; ++a) {
        update_device_generic_axis(dev, (TkPadAxis)a, scal);
    }
}

static uint32_t unsuppressed_buttons(const TkInputRouter *router, const TkRouterDevice *dev) {
    uint32_t suppressed = dev->buttons_drained;
    if (router && router->hotkey_ctx) {
        suppressed |= tk_hotkey_get_pad_suppressed_mask(router->hotkey_ctx,
                                                        dev->info.instance_id);
    }
    return dev->buttons_held & ~suppressed;
}

static bool eval_pad_input(const TkInputRouter *router,
                           const TkRouterDevice *dev,
                           TkPhysicalInput input) {
    if (!dev || !dev->in_use || dev->suppressed_duplicate) return false;

    switch (input.kind) {
    case TK_INPUT_PAD_BUTTON:
        if (!is_valid_pad_button(input.code)) return false;
        return (unsuppressed_buttons(router, dev) & TK_PAD_BTN_BIT(input.code)) != 0u;

    case TK_INPUT_PAD_AXIS_POS:
        if (!is_valid_pad_axis(input.code)) return false;
        if (input.code == (int32_t)TK_PAD_AXIS_LEFT_TRIGGER) {
            return dev->trigger_active[0] && !dev->trigger_drained[0];
        }
        if (input.code == (int32_t)TK_PAD_AXIS_RIGHT_TRIGGER) {
            return dev->trigger_active[1] && !dev->trigger_drained[1];
        }
        return dev->axis_pos_active[input.code] && !dev->axis_pos_drained[input.code];

    case TK_INPUT_PAD_AXIS_NEG:
        if (!is_valid_pad_axis(input.code)) return false;
        return dev->axis_neg_active[input.code] && !dev->axis_neg_drained[input.code];

    case TK_INPUT_NONE:
    case TK_INPUT_KEY_SCANCODE:
    default:
        return false;
    }
}

static bool eval_key_input(const TkInputRouter *router, TkPhysicalInput input) {
    if (!router || input.kind != TK_INPUT_KEY_SCANCODE) return false;
    if (!is_valid_scancode(input.code) || input.code == TK_SCANCODE_F1) return false;
    if (!kb_bit_test(router->kb_held, input.code)) return false;
    if (kb_bit_test(router->kb_drained, input.code)) return false;
    if (router->hotkey_ctx && tk_hotkey_is_key_suppressed(router->hotkey_ctx, input.code)) {
        return false;
    }
    return true;
}

static uint16_t eval_device_pressed_bits(const TkInputRouter *router,
                                         const TkInputSeatConfig *seat,
                                         const TkRouterDevice *dev) {
    if (!dev || !dev->in_use || dev->suppressed_duplicate) return 0u;
    uint16_t pressed = 0u;

    for (uint32_t idx = 0; idx < TK_PS1_IDX_COUNT; ++idx) {
        const TkBindingSlot *slot = &seat->bindings[idx];
        if (eval_pad_input(router, dev, slot->pad_primary) ||
            eval_pad_input(router, dev, slot->pad_secondary)) {
            pressed |= (uint16_t)(1u << idx);
        }
    }

    if (seat->left_stick_to_dpad) {
        const uint8_t eff_stick = (uint8_t)(dev->stick_dir_mask & ~dev->stick_dir_drained);
        if (eff_stick & STICK_DIR_UP)    pressed |= TK_PS1_BIT_UP;
        if (eff_stick & STICK_DIR_RIGHT) pressed |= TK_PS1_BIT_RIGHT;
        if (eff_stick & STICK_DIR_DOWN)  pressed |= TK_PS1_BIT_DOWN;
        if (eff_stick & STICK_DIR_LEFT)  pressed |= TK_PS1_BIT_LEFT;
    }

    return pressed;
}

static uint16_t eval_seat_raw_pressed_bits(const TkInputRouter *router, uint8_t seat_idx) {
    if (!router || !is_valid_seat(seat_idx)) return 0u;
    if (!router->window_focused || router->menu_open) return 0u;

    const TkInputSeatConfig *seat = &router->seats[seat_idx];
    uint16_t pressed = 0u;

    /* Keyboard source */
    if ((seat->input_sources & TK_SOURCE_KEYBOARD) != 0u) {
        for (uint32_t idx = 0; idx < TK_PS1_IDX_COUNT; ++idx) {
            const TkBindingSlot *slot = &seat->bindings[idx];
            if (eval_key_input(router, slot->key_primary) ||
                eval_key_input(router, slot->key_secondary)) {
                pressed |= (uint16_t)(1u << idx);
            }
        }
    }

    /* Gamepad source */
    if ((seat->input_sources & TK_SOURCE_GAMEPAD) != 0u) {
        if (seat->state == TK_SEAT_ACTIVE) {
            const TkRouterDevice *dev = find_device_const(router, seat->device_id);
            pressed |= eval_device_pressed_bits(router, seat, dev);
        } else if (seat_idx == 0u &&
                   seat->state == TK_SEAT_EMPTY &&
                   router->any_pad_navigates) {
            for (uint32_t i = 0; i < TK_ROUTER_MAX_DEVICES; ++i) {
                if (navigation_pad(router, &router->devices[i])) {
                    pressed |= eval_device_pressed_bits(router, seat, &router->devices[i]);
                }
            }
        }
    }

    return pressed;
}

static uint8_t extract_dir_mask(uint16_t pressed) {
    uint8_t d = 0u;
    if (pressed & TK_PS1_BIT_UP)    d |= STICK_DIR_UP;
    if (pressed & TK_PS1_BIT_RIGHT) d |= STICK_DIR_RIGHT;
    if (pressed & TK_PS1_BIT_DOWN)  d |= STICK_DIR_DOWN;
    if (pressed & TK_PS1_BIT_LEFT)  d |= STICK_DIR_LEFT;
    return d;
}

static void update_seat_socd(TkInputRouter *router, uint8_t seat_idx) {
    if (!router || !is_valid_seat(seat_idx)) return;
    TkInputSeatConfig *seat = &router->seats[seat_idx];
    const uint16_t raw_pressed = eval_seat_raw_pressed_bits(router, seat_idx);
    const uint8_t raw_dirs = extract_dir_mask(raw_pressed);
    const uint8_t rising = (uint8_t)(raw_dirs & (uint8_t)(~seat->prev_raw_dirs));

    if (rising != 0u) {
        /* If opposing directions rise on the exact same update, assign the
         * same timestamp so last-input-wins falls back deterministically to
         * neutral rather than favoring an arbitrary bit order. */
        router->socd_seq_counter++;
        const uint64_t seq = router->socd_seq_counter;
        for (int d = 0; d < 4; ++d) {
            if ((rising & (1u << d)) != 0u) {
                seat->dir_press_seq[d] = seq;
            }
        }
    }
    seat->prev_raw_dirs = raw_dirs;
}

static void update_all_seats_socd(TkInputRouter *router) {
    if (!router) return;
    for (uint8_t s = 0; s < TK_MAX_USER_SEATS; ++s) {
        update_seat_socd(router, s);
    }
}

static uint16_t apply_socd_policy(const TkInputSeatConfig *seat, uint16_t pressed) {
    /* Horizontal conflict: Left + Right */
    if ((pressed & (TK_PS1_BIT_LEFT | TK_PS1_BIT_RIGHT)) ==
        (TK_PS1_BIT_LEFT | TK_PS1_BIT_RIGHT)) {
        if (seat->opposing_policy == TK_SOCD_LAST_INPUT_WINS) {
            const uint64_t seq_r = seat->dir_press_seq[1];
            const uint64_t seq_l = seat->dir_press_seq[3];
            if (seq_r > seq_l) {
                pressed &= (uint16_t)~TK_PS1_BIT_LEFT;
            } else if (seq_l > seq_r) {
                pressed &= (uint16_t)~TK_PS1_BIT_RIGHT;
            } else {
                pressed &= (uint16_t)~(TK_PS1_BIT_LEFT | TK_PS1_BIT_RIGHT);
            }
        } else {
            pressed &= (uint16_t)~(TK_PS1_BIT_LEFT | TK_PS1_BIT_RIGHT);
        }
    }

    /* Vertical conflict: Up + Down */
    if ((pressed & (TK_PS1_BIT_UP | TK_PS1_BIT_DOWN)) ==
        (TK_PS1_BIT_UP | TK_PS1_BIT_DOWN)) {
        if (seat->opposing_policy == TK_SOCD_LAST_INPUT_WINS) {
            const uint64_t seq_u = seat->dir_press_seq[0];
            const uint64_t seq_d = seat->dir_press_seq[2];
            if (seq_u > seq_d) {
                pressed &= (uint16_t)~TK_PS1_BIT_DOWN;
            } else if (seq_d > seq_u) {
                pressed &= (uint16_t)~TK_PS1_BIT_UP;
            } else {
                pressed &= (uint16_t)~(TK_PS1_BIT_UP | TK_PS1_BIT_DOWN);
            }
        } else {
            pressed &= (uint16_t)~(TK_PS1_BIT_UP | TK_PS1_BIT_DOWN);
        }
    }

    return pressed;
}

bool tk_input_is_steam_virtual_device(const TkPhysicalDeviceInfo *info) {
    if (!info) return false;
    if (info->origin == TK_DEV_ORIGIN_STEAM_VIRTUAL) return true;
    if (info->vendor_id == 0x28DEu && info->product_id == 0x11FFu) return true;
    if (str_contains_ci(info->name, "steam virtual")) return true;
    return false;
}

static void refresh_steam_suppression(TkInputRouter *router) {
    if (!router) return;
    uint32_t native_count = 0u;
    uint32_t steam_virtual_count = 0u;

    for (uint32_t i = 0; i < TK_ROUTER_MAX_DEVICES; ++i) {
        if (!router->devices[i].in_use) continue;
        if (tk_input_is_steam_virtual_device(&router->devices[i].info)) {
            steam_virtual_count++;
        } else {
            native_count++;
        }
    }

    for (uint32_t i = 0; i < TK_ROUTER_MAX_DEVICES; ++i) {
        TkRouterDevice *dev = &router->devices[i];
        if (!dev->in_use) continue;
        const bool is_virtual = tk_input_is_steam_virtual_device(&dev->info);
        bool suppressed = false;
        if (dev->manual_suppress == 0) {
            suppressed = false;
        } else if (dev->manual_suppress == 1) {
            suppressed = true;
        } else {
            switch (router->steam_policy) {
            case TK_STEAM_DUP_SUPPRESS_VIRTUAL_WHEN_NATIVE:
                suppressed = is_virtual && (native_count > 0u);
                break;
            case TK_STEAM_DUP_PREFER_STEAM_VIRTUAL:
                suppressed = (!is_virtual) && (steam_virtual_count > 0u);
                break;
            case TK_STEAM_DUP_ALLOW_ALL:
            default:
                suppressed = false;
                break;
            }
        }
        dev->suppressed_duplicate = suppressed;
        if (suppressed) {
            dev->buttons_held = 0u;
            dev->buttons_drained = 0u;
            dev->stick_engaged = false;
            dev->stick_dir_mask = 0u;
            dev->stick_dir_drained = 0u;
            dev->trigger_active[0] = false;
            dev->trigger_active[1] = false;
            dev->trigger_drained[0] = false;
            dev->trigger_drained[1] = false;
            memset(dev->axes, 0, sizeof(dev->axes));
            memset(dev->axis_pos_active, 0, sizeof(dev->axis_pos_active));
            memset(dev->axis_neg_active, 0, sizeof(dev->axis_neg_active));
            memset(dev->axis_pos_drained, 0, sizeof(dev->axis_pos_drained));
            memset(dev->axis_neg_drained, 0, sizeof(dev->axis_neg_drained));
            const int8_t seat_idx = find_seat_for_device(router, dev->info.instance_id);
            if (seat_idx >= 0 && seat_idx < (int8_t)TK_MAX_USER_SEATS) {
                TkInputSeatConfig *seat = &router->seats[seat_idx];
                seat->state                 = TK_SEAT_EMPTY;
                seat->device_id             = TK_DEVICE_ID_NONE;
                seat->guest_rumble_small    = 0u;
                seat->guest_rumble_large    = 0u;
                seat->identify_remaining_ms = 0u;
                seat->prev_raw_dirs         = 0u;
            }
            sync_device_rumble(router, dev);
        }
    }
}

static bool device_has_unique_hw_id(const TkPhysicalDeviceInfo *info) {
    return info && (info->serial[0] != '\0' || info->path[0] != '\0');
}

static void refresh_disambiguation(TkInputRouter *router) {
    if (!router) return;
    for (uint32_t i = 0; i < TK_ROUTER_MAX_DEVICES; ++i) {
        TkRouterDevice *a = &router->devices[i];
        if (!a->in_use) continue;
        a->needs_disambiguation = false;
        if (a->suppressed_duplicate || a->info.guid[0] == '\0' || device_has_unique_hw_id(&a->info)) {
            continue;
        }
        for (uint32_t j = 0; j < TK_ROUTER_MAX_DEVICES; ++j) {
            if (i == j) continue;
            const TkRouterDevice *b = &router->devices[j];
            if (!b->in_use || b->suppressed_duplicate) continue;
            if (!device_has_unique_hw_id(&b->info) &&
                strcmp(a->info.guid, b->info.guid) == 0) {
                a->needs_disambiguation = true;
                break;
            }
        }
    }
}

/* Match score for persistent preference matching:
 *   3 = exact (guid + non-empty serial)
 *   2 = exact (guid + non-empty path, serial not contradicting)
 *   1 = unique guid-only (only when unambiguous!)
 *   0 = no match */
static int match_preference_score(const TkInputRouter *router,
                                  const TkDevicePreference *pref,
                                  const TkRouterDevice *dev) {
    if (!pref || !pref->valid || !dev || !dev->in_use) return 0;
    const TkPhysicalDeviceInfo *info = &dev->info;

    if (pref->guid[0] != '\0' && info->guid[0] != '\0' &&
        strcmp(pref->guid, info->guid) != 0) {
        return 0;
    }

    if (pref->serial[0] != '\0' && info->serial[0] != '\0') {
        if (strcmp(pref->serial, info->serial) == 0) {
            return 3;
        }
        return 0; /* Different serial on same model -> explicit mismatch! */
    }

    if (pref->path[0] != '\0' && info->path[0] != '\0') {
        if (strcmp(pref->path, info->path) == 0) {
            return 2;
        }
        return 0; /* Different physical USB/HID path -> explicit mismatch! */
    }

    /* GUID-only fallback: strictly reject if device lacks unique ID and is
     * ambiguous with another same-model pad or multiple same-GUID seats! */
    if (pref->guid[0] != '\0' && info->guid[0] != '\0' &&
        pref->serial[0] == '\0' && pref->path[0] == '\0' &&
        !dev->needs_disambiguation) {
        int competing_seats = 0;
        for (uint8_t s = 0; s < TK_MAX_USER_SEATS; ++s) {
            const TkDevicePreference *sp = &router->seats[s].preference;
            if (sp->valid && strcmp(sp->guid, info->guid) == 0) {
                competing_seats++;
            }
        }
        if (competing_seats == 1) {
            return 1;
        }
    }

    return 0;
}

static void snapshot_close_drain(TkInputRouter *router) {
    if (!router) return;
    for (uint32_t w = 0; w < TK_SCANCODE_WORDS; ++w) {
        router->kb_drained[w] |= router->kb_held[w];
    }
    for (uint32_t i = 0; i < TK_ROUTER_MAX_DEVICES; ++i) {
        TkRouterDevice *dev = &router->devices[i];
        if (!dev->in_use) continue;
        dev->buttons_drained    |= dev->buttons_held;
        dev->stick_dir_drained  |= dev->stick_dir_mask;
        dev->trigger_drained[0] |= dev->trigger_active[0];
        dev->trigger_drained[1] |= dev->trigger_active[1];
        for (int a = 0; a < (int)TK_PAD_AXIS_COUNT; ++a) {
            dev->axis_pos_drained[a] |= dev->axis_pos_active[a];
            dev->axis_neg_drained[a] |= dev->axis_neg_active[a];
        }
    }
}

static void sync_hotkey_close_generation(TkInputRouter *router) {
    if (!router || !router->hotkey_ctx) return;
    if (router->hotkey_ctx->close_generation != router->last_hotkey_close_gen) {
        router->last_hotkey_close_gen = router->hotkey_ctx->close_generation;
        snapshot_close_drain(router);
        update_all_seats_socd(router);
    }
}

void tk_input_router_init(TkInputRouter *router) {
    if (!router) return;
    memset(router, 0, sizeof(*router));
    router->window_focused    = true;
    router->menu_open         = false;
    router->any_pad_navigates = true;
    router->steam_policy      = TK_STEAM_DUP_SUPPRESS_VIRTUAL_WHEN_NATIVE;

    for (uint8_t s = 0; s < TK_MAX_USER_SEATS; ++s) {
        TkInputSeatConfig *seat = &router->seats[s];
        seat->state              = TK_SEAT_EMPTY;
        seat->device_id          = TK_DEVICE_ID_NONE;
        seat->input_sources      = (s == 0u) ? (uint8_t)TK_SOURCE_BOTH
                                             : (uint8_t)TK_SOURCE_GAMEPAD;
        seat->last_active_source = (s == 0u) ? TK_SOURCE_GAMEPAD : TK_SOURCE_GAMEPAD;
        seat->left_stick_to_dpad = true;
        seat->opposing_policy    = TK_SOCD_NEUTRAL;
        seat->stick_cal          = tk_input_default_stick_calibration();
        seat->trigger_cal        = tk_input_default_trigger_calibration();
        seat->rumble_strength    = 1.0f;
        init_default_seat_bindings(seat);
    }
}

void tk_input_router_attach_hotkey(TkInputRouter *router, const TkHotkeyContext *hotkey_ctx) {
    if (!router) return;
    router->hotkey_ctx = hotkey_ctx;
    router->last_hotkey_close_gen = hotkey_ctx ? hotkey_ctx->close_generation : 0u;
}

void tk_input_router_set_rumble_callback(TkInputRouter *router,
                                         TkRumbleCallback cb,
                                         void *user_data) {
    if (!router) return;
    router->rumble_cb = cb;
    router->rumble_user_data = user_data;
}

uint8_t tk_input_get_user_seat_count(void) {
    return (uint8_t)TK_MAX_USER_SEATS;
}

bool tk_input_needs_multitap(const TkInputRouter *router) {
    if (!router) return false;
    for (uint8_t s = 2u; s < TK_MAX_USER_SEATS; ++s) {
        const TkInputSeatConfig *seat = &router->seats[s];
        if (seat->state != TK_SEAT_EMPTY ||
            (seat->input_sources & TK_SOURCE_KEYBOARD) != 0u) {
            return true;
        }
    }
    return false;
}

void tk_input_set_menu_open(TkInputRouter *router, bool open) {
    if (!router) return;
    const bool was_open = router->menu_open;
    router->menu_open = open;
    if (was_open && !open) {
        snapshot_close_drain(router);
        if (router->hotkey_ctx) {
            router->last_hotkey_close_gen = router->hotkey_ctx->close_generation;
        }
    }
    update_all_seats_socd(router);
    sync_all_rumble(router);
}

void tk_input_on_focus_lost(TkInputRouter *router) {
    if (!router) return;
    router->window_focused = false;
    memset(router->kb_held, 0, sizeof(router->kb_held));
    memset(router->kb_drained, 0, sizeof(router->kb_drained));

    for (uint8_t s = 0; s < TK_MAX_USER_SEATS; ++s) {
        router->seats[s].guest_rumble_small    = 0u;
        router->seats[s].guest_rumble_large    = 0u;
        router->seats[s].identify_remaining_ms = 0u;
        router->seats[s].prev_raw_dirs         = 0u;
    }

    for (uint32_t i = 0; i < TK_ROUTER_MAX_DEVICES; ++i) {
        TkRouterDevice *dev = &router->devices[i];
        if (!dev->in_use) continue;
        dev->buttons_held       = 0u;
        dev->buttons_drained    = 0u;
        dev->stick_engaged      = false;
        dev->stick_dir_mask     = 0u;
        dev->stick_dir_drained  = 0u;
        dev->trigger_active[0]  = false;
        dev->trigger_active[1]  = false;
        dev->trigger_drained[0] = false;
        dev->trigger_drained[1] = false;
        memset(dev->axes, 0, sizeof(dev->axes));
        memset(dev->axis_pos_active, 0, sizeof(dev->axis_pos_active));
        memset(dev->axis_neg_active, 0, sizeof(dev->axis_neg_active));
        memset(dev->axis_pos_drained, 0, sizeof(dev->axis_pos_drained));
        memset(dev->axis_neg_drained, 0, sizeof(dev->axis_neg_drained));
        sync_device_rumble(router, dev);
    }
}

void tk_input_set_focused(TkInputRouter *router, bool focused) {
    if (!router) return;
    if (!focused) {
        tk_input_on_focus_lost(router);
    } else {
        router->window_focused = true;
        sync_all_rumble(router);
    }
}

void tk_input_on_key(TkInputRouter *router, int32_t scancode, bool down) {
    if (!router || !is_valid_scancode(scancode)) return;
    sync_hotkey_close_generation(router);
    if (scancode == TK_SCANCODE_F1) return;

    if (down) {
        if (!router->window_focused) return;
        kb_bit_set(router->kb_held, scancode);
        if (!router->menu_open && !kb_bit_test(router->kb_drained, scancode)) {
            for (uint8_t s = 0; s < TK_MAX_USER_SEATS; ++s) {
                if ((router->seats[s].input_sources & TK_SOURCE_KEYBOARD) != 0u) {
                    router->seats[s].last_active_source = TK_SOURCE_KEYBOARD;
                }
            }
        }
    } else {
        kb_bit_clear(router->kb_held, scancode);
        kb_bit_clear(router->kb_drained, scancode);
    }
    update_all_seats_socd(router);
}

void tk_input_on_pad_button(TkInputRouter *router,
                            uint32_t device_id,
                            TkPadButton button,
                            bool down) {
    if (!router || !is_valid_pad_button((int32_t)button)) return;
    sync_hotkey_close_generation(router);
    TkRouterDevice *dev = find_device(router, device_id);
    if (!dev) return;

    const uint32_t bit = TK_PAD_BTN_BIT(button);
    if (down) {
        if (!router->window_focused || dev->suppressed_duplicate) return;
        dev->buttons_held |= bit;
        if (!router->menu_open && (dev->buttons_drained & bit) == 0u) {
            const int8_t seat = find_seat_for_device(router, device_id);
            if (seat >= 0) {
                router->seats[seat].last_active_source = TK_SOURCE_GAMEPAD;
            } else if (router->any_pad_navigates) {
                router->seats[0].last_active_source = TK_SOURCE_GAMEPAD;
            }
        }
    } else {
        dev->buttons_held    &= ~bit;
        dev->buttons_drained &= ~bit;
    }

    const int8_t seat = find_seat_for_device(router, device_id);
    const bool active_analog =
        (dev->stick_dir_mask & ~dev->stick_dir_drained) != 0u ||
        (dev->trigger_active[0] && !dev->trigger_drained[0]) ||
        (dev->trigger_active[1] && !dev->trigger_drained[1]);
    if (seat >= 0) {
        if (!router->menu_open && active_analog &&
            (router->seats[seat].input_sources & TK_SOURCE_GAMEPAD)) {
            router->seats[seat].last_active_source = TK_SOURCE_GAMEPAD;
        }
        update_seat_socd(router, (uint8_t)seat);
    } else if (router->any_pad_navigates) {
        if (!router->menu_open && active_analog &&
            (router->seats[0].input_sources & TK_SOURCE_GAMEPAD)) {
            router->seats[0].last_active_source = TK_SOURCE_GAMEPAD;
        }
        update_seat_socd(router, 0u);
    }
}

void tk_input_on_pad_axis(TkInputRouter *router,
                          uint32_t device_id,
                          TkPadAxis axis,
                          int16_t raw_value) {
    if (!router || !is_valid_pad_axis((int32_t)axis)) return;
    sync_hotkey_close_generation(router);
    TkRouterDevice *dev = find_device(router, device_id);
    if (!dev || !router->window_focused || dev->suppressed_duplicate) return;

    dev->axes[axis] = raw_value;

    TkStickCalibration stick_fb;
    TkTriggerCalibration trig_fb;
    const TkStickCalibration *scal = get_device_stick_cal(router, device_id, &stick_fb);
    const TkTriggerCalibration *tcal = get_device_trigger_cal(router, device_id, &trig_fb);

    if (axis == TK_PAD_AXIS_LEFTX || axis == TK_PAD_AXIS_LEFTY) {
        update_device_stick_hysteresis(dev, scal);
    } else if (axis == TK_PAD_AXIS_LEFT_TRIGGER) {
        update_device_trigger_hysteresis(dev, 0, tcal);
    } else if (axis == TK_PAD_AXIS_RIGHT_TRIGGER) {
        update_device_trigger_hysteresis(dev, 1, tcal);
    }
    update_device_generic_axis(dev, axis, scal);

    const int8_t seat = find_seat_for_device(router, device_id);
    const bool active_analog =
        (dev->stick_dir_mask & ~dev->stick_dir_drained) != 0u ||
        (dev->trigger_active[0] && !dev->trigger_drained[0]) ||
        (dev->trigger_active[1] && !dev->trigger_drained[1]);
    if (seat >= 0) {
        if (!router->menu_open && active_analog &&
            (router->seats[seat].input_sources & TK_SOURCE_GAMEPAD)) {
            router->seats[seat].last_active_source = TK_SOURCE_GAMEPAD;
        }
        update_seat_socd(router, (uint8_t)seat);
    } else if (router->any_pad_navigates) {
        if (!router->menu_open && active_analog &&
            (router->seats[0].input_sources & TK_SOURCE_GAMEPAD)) {
            router->seats[0].last_active_source = TK_SOURCE_GAMEPAD;
        }
        update_seat_socd(router, 0u);
    }
}

void tk_input_router_process_host_event(TkInputRouter *router,
                                        TkHotkeyContext *hotkey_ctx,
                                        const TkHostEvent *ev,
                                        TkHotkeyResult *out_hotkey_result) {
    TkHotkeyResult hres;
    hres.action = TK_CHORD_NONE;
    hres.swallowed = false;
    hres.initiating_device_id = TK_DEVICE_ID_NONE;

    if (!router || !ev) {
        if (out_hotkey_result) *out_hotkey_result = hres;
        return;
    }

    if (hotkey_ctx && router->hotkey_ctx != hotkey_ctx) {
        tk_input_router_attach_hotkey(router, hotkey_ctx);
    }
    sync_hotkey_close_generation(router);

    /* Never double-count raw joystick events for a device already opened as a
     * mapped SDL3 gamepad (Section 06.1). */
    if (ev->type == TK_HOST_EVT_RAW_JOY_BUTTON_DOWN ||
        ev->type == TK_HOST_EVT_RAW_JOY_BUTTON_UP ||
        ev->type == TK_HOST_EVT_RAW_JOY_AXIS) {
        const TkRouterDevice *dev = find_device_const(router, ev->device_id);
        if (!dev || dev->info.is_mapped_gamepad) {
            if (out_hotkey_result) *out_hotkey_result = hres;
            return;
        }
    }

    /* Step 1: Run authoritative host-level hotkey/chord edge detector FIRST. */
    if (hotkey_ctx) {
        TkHotkeyEvent hev;
        memset(&hev, 0, sizeof(hev));
        hev.device_id = ev->device_id;
        hev.code      = ev->code;
        hev.key_mod   = ev->key_mod;
        hev.repeat    = ev->repeat;

        switch (ev->type) {
        case TK_HOST_EVT_KEY_DOWN:
            hev.type = TK_HOTKEY_EVT_KEY_DOWN;
            hev.device_id = TK_DEVICE_ID_KEYBOARD;
            tk_hotkey_process_event(hotkey_ctx, &hev, &hres);
            break;
        case TK_HOST_EVT_KEY_UP:
            hev.type = TK_HOTKEY_EVT_KEY_UP;
            hev.device_id = TK_DEVICE_ID_KEYBOARD;
            tk_hotkey_process_event(hotkey_ctx, &hev, &hres);
            break;
        case TK_HOST_EVT_PAD_BUTTON_DOWN:
        case TK_HOST_EVT_RAW_JOY_BUTTON_DOWN: {
            const TkRouterDevice *dev = find_device_const(router, ev->device_id);
            if (!dev || !dev->suppressed_duplicate) {
                hev.type = TK_HOTKEY_EVT_PAD_BUTTON_DOWN;
                tk_hotkey_process_event(hotkey_ctx, &hev, &hres);
            }
            break;
        }
        case TK_HOST_EVT_PAD_BUTTON_UP:
        case TK_HOST_EVT_RAW_JOY_BUTTON_UP: {
            const TkRouterDevice *dev = find_device_const(router, ev->device_id);
            if (!dev || !dev->suppressed_duplicate) {
                hev.type = TK_HOTKEY_EVT_PAD_BUTTON_UP;
                tk_hotkey_process_event(hotkey_ctx, &hev, &hres);
            }
            break;
        }
        case TK_HOST_EVT_DEVICE_DISCONNECTED:
            hev.type = TK_HOTKEY_EVT_DEVICE_DISCONNECTED;
            tk_hotkey_process_event(hotkey_ctx, &hev, &hres);
            break;
        case TK_HOST_EVT_FOCUS_LOST:
            hev.type = TK_HOTKEY_EVT_FOCUS_LOST;
            tk_hotkey_process_event(hotkey_ctx, &hev, &hres);
            break;
        case TK_HOST_EVT_FOCUS_GAINED:
            hev.type = TK_HOTKEY_EVT_FOCUS_GAINED;
            tk_hotkey_process_event(hotkey_ctx, &hev, &hres);
            break;
        default:
            break;
        }
    }

    /* Step 2: Update physical router state.
     * - On swallowed DOWN events: mark suppressed until release so physical
     *   tracking stays accurate without ever leaking to the guest.
     * - On UP events: ALWAYS clear physical held and drained bits even when
     *   swallowed so physical state never drifts out of sync. */
    switch (ev->type) {
    case TK_HOST_EVT_KEY_DOWN:
        if (is_valid_scancode(ev->code) && ev->code != TK_SCANCODE_F1) {
            if (hres.swallowed) {
                if (router->window_focused) {
                    kb_bit_set(router->kb_held, ev->code);
                    kb_bit_set(router->kb_drained, ev->code);
                }
            } else {
                tk_input_on_key(router, ev->code, true);
            }
        }
        break;
    case TK_HOST_EVT_KEY_UP:
        tk_input_on_key(router, ev->code, false);
        break;
    case TK_HOST_EVT_PAD_BUTTON_DOWN:
    case TK_HOST_EVT_RAW_JOY_BUTTON_DOWN:
        if (is_valid_pad_button(ev->code)) {
            if (hres.swallowed) {
                TkRouterDevice *dev = find_device(router, ev->device_id);
                if (dev && router->window_focused && !dev->suppressed_duplicate) {
                    const uint32_t bit = TK_PAD_BTN_BIT(ev->code);
                    dev->buttons_held    |= bit;
                    dev->buttons_drained |= bit;
                    update_all_seats_socd(router);
                }
            } else {
                tk_input_on_pad_button(router, ev->device_id, (TkPadButton)ev->code, true);
            }
        }
        break;
    case TK_HOST_EVT_PAD_BUTTON_UP:
    case TK_HOST_EVT_RAW_JOY_BUTTON_UP:
        if (is_valid_pad_button(ev->code)) {
            tk_input_on_pad_button(router, ev->device_id, (TkPadButton)ev->code, false);
        }
        break;
    case TK_HOST_EVT_PAD_AXIS:
    case TK_HOST_EVT_RAW_JOY_AXIS:
        if (is_valid_pad_axis(ev->code)) {
            tk_input_on_pad_axis(router, ev->device_id, (TkPadAxis)ev->code, ev->axis_value);
        }
        break;
    case TK_HOST_EVT_DEVICE_DISCONNECTED:
        tk_input_on_device_disconnected(router, ev->device_id);
        break;
    case TK_HOST_EVT_FOCUS_LOST:
        tk_input_on_focus_lost(router);
        break;
    case TK_HOST_EVT_FOCUS_GAINED:
        tk_input_set_focused(router, true);
        break;
    case TK_HOST_EVT_NONE:
    default:
        break;
    }

    if (out_hotkey_result) {
        *out_hotkey_result = hres;
    }
}

bool tk_input_on_device_connected(TkInputRouter *router,
                                  const TkPhysicalDeviceInfo *info) {
    if (!router || !info ||
        info->instance_id == TK_DEVICE_ID_NONE ||
        info->instance_id == TK_DEVICE_ID_KEYBOARD) {
        return false;
    }

    TkRouterDevice *dev = find_device(router, info->instance_id);
    if (!dev) {
        for (uint32_t i = 0; i < TK_ROUTER_MAX_DEVICES; ++i) {
            if (!router->devices[i].in_use) {
                dev = &router->devices[i];
                memset(dev, 0, sizeof(*dev));
                dev->in_use = true;
                dev->manual_suppress = -1;
                break;
            }
        }
    }
    if (!dev) return false;

    dev->info = *info;
    dev->info.name[sizeof(dev->info.name) - 1u]     = '\0';
    dev->info.guid[sizeof(dev->info.guid) - 1u]     = '\0';
    dev->info.serial[sizeof(dev->info.serial) - 1u] = '\0';
    dev->info.path[sizeof(dev->info.path) - 1u]     = '\0';

    refresh_steam_suppression(router);
    refresh_disambiguation(router);

    /* SDL lists existing pads again on hotplug. An assigned pad has already
     * claimed its seat, even if another player's preference matches too. */
    if (!dev->suppressed_duplicate && find_seat_for_device(router, info->instance_id) < 0) {
        int best_seat = -1;
        int best_score = 0;
        bool best_was_reserved = false;

        for (uint8_t s = 0; s < TK_MAX_USER_SEATS; ++s) {
            const TkInputSeatConfig *seat = &router->seats[s];
            if (seat->state == TK_SEAT_ACTIVE) continue;
            const int score = match_preference_score(router, &seat->preference, dev);
            if (score <= 0) continue;

            const bool is_reserved = (seat->state == TK_SEAT_RESERVED_DISCONNECTED);
            if (score > best_score || (score == best_score && is_reserved && !best_was_reserved)) {
                best_score = score;
                best_seat = (int)s;
                best_was_reserved = is_reserved;
            }
        }

        if (best_seat >= 0) {
            TkInputSeatConfig *seat = &router->seats[best_seat];
            seat->state = TK_SEAT_ACTIVE;
            seat->device_id = dev->info.instance_id;
            seat->input_sources |= (uint8_t)TK_SOURCE_GAMEPAD;
            seat->last_active_source = TK_SOURCE_GAMEPAD;
            preference_from_device(&seat->preference, &dev->info);
            if (best_seat == 0) {
                router->any_pad_navigates = false;
            }
            refresh_device_analog_states(router, dev);
            update_seat_socd(router, (uint8_t)best_seat);
            sync_device_rumble(router, dev);
        }
    }

    return true;
}

void tk_input_on_device_disconnected(TkInputRouter *router, uint32_t device_id) {
    if (!router || device_id == TK_DEVICE_ID_NONE) return;

    TkRouterDevice *dev = find_device(router, device_id);
    const int8_t seat_idx = find_seat_for_device(router, device_id);

    /* Immediately clear all held bits & rumble on the seat, reserve it for
     * reconnect, and NEVER migrate P3/P4 (or any other seat) onto P1! */
    if (seat_idx >= 0 && seat_idx < (int8_t)TK_MAX_USER_SEATS) {
        TkInputSeatConfig *seat = &router->seats[seat_idx];
        seat->state                 = TK_SEAT_RESERVED_DISCONNECTED;
        seat->device_id             = TK_DEVICE_ID_NONE;
        seat->guest_rumble_small    = 0u;
        seat->guest_rumble_large    = 0u;
        seat->identify_remaining_ms = 0u;
        seat->prev_raw_dirs         = 0u;
    }

    if (dev) {
        if ((dev->last_rumble_small != 0u || dev->last_rumble_large != 0u) &&
            router->rumble_cb) {
            router->rumble_cb(device_id, 0u, 0u, router->rumble_user_data);
        }
        memset(dev, 0, sizeof(*dev));
    }

    refresh_steam_suppression(router);
    refresh_disambiguation(router);
    update_all_seats_socd(router);
    sync_all_rumble(router);
}

void tk_input_set_steam_policy(TkInputRouter *router, TkSteamDuplicatePolicy policy) {
    if (!router) return;
    router->steam_policy = policy;
    refresh_steam_suppression(router);
    refresh_disambiguation(router);
    update_all_seats_socd(router);
    sync_all_rumble(router);
}

bool tk_input_set_device_suppress_override(TkInputRouter *router,
                                           uint32_t device_id,
                                           int8_t override_mode) {
    if (!router || override_mode < -1 || override_mode > 1) return false;
    TkRouterDevice *dev = find_device(router, device_id);
    if (!dev) return false;
    dev->manual_suppress = override_mode;
    refresh_steam_suppression(router);
    refresh_disambiguation(router);
    update_all_seats_socd(router);
    sync_all_rumble(router);
    return true;
}

void tk_input_set_any_pad_navigates(TkInputRouter *router, bool enabled) {
    if (!router) return;
    router->any_pad_navigates = enabled;
    update_seat_socd(router, 0u);
}

bool tk_input_get_any_pad_navigates(const TkInputRouter *router) {
    return router ? router->any_pad_navigates : false;
}

bool tk_input_seat_lock_from_device(TkInputRouter *router, uint32_t device_id) {
    if (!tk_input_seat_join(router, 0u, device_id)) {
        return false;
    }
    router->any_pad_navigates = false;
    return true;
}

bool tk_input_seat_join(TkInputRouter *router, uint8_t seat_idx, uint32_t device_id) {
    if (!router || !is_valid_seat(seat_idx)) return false;
    TkRouterDevice *dev = find_device(router, device_id);
    if (!dev || dev->suppressed_duplicate) return false;

    /* If this device already occupies another seat, detach it cleanly first. */
    const int8_t prev_seat = find_seat_for_device(router, device_id);
    if (prev_seat >= 0 && (uint8_t)prev_seat != seat_idx) {
        TkInputSeatConfig *old_s = &router->seats[prev_seat];
        old_s->state                 = TK_SEAT_EMPTY;
        old_s->device_id             = TK_DEVICE_ID_NONE;
        old_s->guest_rumble_small    = 0u;
        old_s->guest_rumble_large    = 0u;
        old_s->identify_remaining_ms = 0u;
        old_s->prev_raw_dirs         = 0u;
        memset(&old_s->preference, 0, sizeof(old_s->preference));
    }

    /* If target seat currently holds a different device, zero its rumble. */
    TkInputSeatConfig *target = &router->seats[seat_idx];
    if (target->state == TK_SEAT_ACTIVE &&
        target->device_id != TK_DEVICE_ID_NONE &&
        target->device_id != device_id) {
        TkRouterDevice *displaced = find_device(router, target->device_id);
        target->device_id = TK_DEVICE_ID_NONE;
        if (displaced) {
            sync_device_rumble(router, displaced);
        }
    }

    target->state                 = TK_SEAT_ACTIVE;
    target->device_id             = device_id;
    target->input_sources        |= (uint8_t)TK_SOURCE_GAMEPAD;
    target->last_active_source    = TK_SOURCE_GAMEPAD;
    target->guest_rumble_small    = 0u;
    target->guest_rumble_large    = 0u;
    target->identify_remaining_ms = 0u;
    target->prev_raw_dirs         = 0u;
    preference_from_device(&target->preference, &dev->info);

    if (seat_idx == 0u) {
        router->any_pad_navigates = false;
    }

    refresh_device_analog_states(router, dev);
    update_all_seats_socd(router);
    sync_all_rumble(router);
    return true;
}

int8_t tk_input_seat_join_next_free(TkInputRouter *router, uint32_t device_id) {
    if (!router) return -1;
    const int8_t existing = find_seat_for_device(router, device_id);
    if (existing >= 0) return existing;

    for (uint8_t s = 0; s < TK_MAX_USER_SEATS; ++s) {
        if (router->seats[s].state == TK_SEAT_EMPTY) {
            if (tk_input_seat_join(router, s, device_id)) {
                return (int8_t)s;
            }
            return -1;
        }
    }
    return -1;
}

bool tk_input_seat_swap(TkInputRouter *router, uint8_t seat_a, uint8_t seat_b) {
    if (!router || !is_valid_seat(seat_a) || !is_valid_seat(seat_b)) return false;
    if (seat_a == seat_b) return true;

    TkInputSeatConfig *a = &router->seats[seat_a];
    TkInputSeatConfig *b = &router->seats[seat_b];

    const TkSeatState tmp_state = a->state;
    const uint32_t tmp_dev      = a->device_id;
    const TkDevicePreference tmp_pref = a->preference;

    a->state      = b->state;
    a->device_id  = b->device_id;
    a->preference = b->preference;

    b->state      = tmp_state;
    b->device_id  = tmp_dev;
    b->preference = tmp_pref;

    a->guest_rumble_small = a->guest_rumble_large = 0u;
    b->guest_rumble_small = b->guest_rumble_large = 0u;
    a->identify_remaining_ms = b->identify_remaining_ms = 0u;
    a->prev_raw_dirs = b->prev_raw_dirs = 0u;

    if (a->state == TK_SEAT_ACTIVE) {
        a->input_sources |= (uint8_t)TK_SOURCE_GAMEPAD;
        a->last_active_source = TK_SOURCE_GAMEPAD;
        if (seat_a == 0u) router->any_pad_navigates = false;
        refresh_device_analog_states(router, find_device(router, a->device_id));
    }
    if (b->state == TK_SEAT_ACTIVE) {
        b->input_sources |= (uint8_t)TK_SOURCE_GAMEPAD;
        b->last_active_source = TK_SOURCE_GAMEPAD;
        if (seat_b == 0u) router->any_pad_navigates = false;
        refresh_device_analog_states(router, find_device(router, b->device_id));
    }

    update_seat_socd(router, seat_a);
    update_seat_socd(router, seat_b);
    sync_all_rumble(router);
    return true;
}

bool tk_input_seat_remove(TkInputRouter *router, uint8_t seat_idx) {
    if (!router || !is_valid_seat(seat_idx)) return false;
    TkInputSeatConfig *seat = &router->seats[seat_idx];
    const uint32_t old_dev_id = seat->device_id;

    seat->state                 = TK_SEAT_EMPTY;
    seat->device_id             = TK_DEVICE_ID_NONE;
    seat->guest_rumble_small    = 0u;
    seat->guest_rumble_large    = 0u;
    seat->identify_remaining_ms = 0u;
    seat->prev_raw_dirs         = 0u;
    memset(&seat->preference, 0, sizeof(seat->preference));

    if (old_dev_id != TK_DEVICE_ID_NONE) {
        TkRouterDevice *dev = find_device(router, old_dev_id);
        if (dev) {
            sync_device_rumble(router, dev);
        }
    }
    update_seat_socd(router, seat_idx);
    return true;
}

uint32_t tk_input_seat_identify(TkInputRouter *router,
                                uint8_t seat_idx,
                                uint32_t duration_ms) {
    if (!router || !is_valid_seat(seat_idx)) return TK_DEVICE_ID_NONE;
    TkInputSeatConfig *seat = &router->seats[seat_idx];
    if (seat->state != TK_SEAT_ACTIVE || seat->device_id == TK_DEVICE_ID_NONE) {
        return TK_DEVICE_ID_NONE;
    }
    TkRouterDevice *dev = find_device(router, seat->device_id);
    if (!dev || dev->suppressed_duplicate) {
        return TK_DEVICE_ID_NONE;
    }
    seat->identify_remaining_ms = (duration_ms > 0u) ? duration_ms : 250u;
    dev->last_rumble_small = dev->last_rumble_large = 0u;   /* a repeat must reach the pad again */
    sync_device_rumble(router, dev);
    return seat->device_id;
}

bool tk_input_set_seat_preference(TkInputRouter *router,
                                  uint8_t seat_idx,
                                  const TkDevicePreference *pref) {
    if (!router || !is_valid_seat(seat_idx) || !pref) return false;
    TkInputSeatConfig *seat = &router->seats[seat_idx];
    seat->preference = *pref;
    seat->preference.guid[sizeof(seat->preference.guid) - 1u]     = '\0';
    seat->preference.serial[sizeof(seat->preference.serial) - 1u] = '\0';
    seat->preference.path[sizeof(seat->preference.path) - 1u]     = '\0';
    return true;
}

bool tk_input_set_seat_sources(TkInputRouter *router, uint8_t seat_idx, uint8_t source_mask) {
    if (!router || !is_valid_seat(seat_idx)) return false;
    router->seats[seat_idx].input_sources = (uint8_t)(source_mask & (uint8_t)TK_SOURCE_BOTH);
    if (router->seats[seat_idx].input_sources == TK_SOURCE_KEYBOARD) {
        router->seats[seat_idx].last_active_source = TK_SOURCE_KEYBOARD;
    } else if (router->seats[seat_idx].input_sources == TK_SOURCE_GAMEPAD) {
        router->seats[seat_idx].last_active_source = TK_SOURCE_GAMEPAD;
    }
    update_seat_socd(router, seat_idx);
    return true;
}

bool tk_input_set_stick_calibration(TkInputRouter *router,
                                    uint8_t seat_idx,
                                    const TkStickCalibration *cal) {
    if (!router || !is_valid_seat(seat_idx) || !cal) return false;
    router->seats[seat_idx].stick_cal = sanitize_stick_cal(cal);
    if (router->seats[seat_idx].state == TK_SEAT_ACTIVE) {
        TkRouterDevice *dev = find_device(router, router->seats[seat_idx].device_id);
        refresh_device_analog_states(router, dev);
    } else if (seat_idx == 0u && router->any_pad_navigates) {
        for (uint32_t i = 0; i < TK_ROUTER_MAX_DEVICES; ++i) {
            if (router->devices[i].in_use && !router->devices[i].suppressed_duplicate &&
                find_seat_for_device(router, router->devices[i].info.instance_id) < 0) {
                refresh_device_analog_states(router, &router->devices[i]);
            }
        }
    }
    update_seat_socd(router, seat_idx);
    return true;
}

bool tk_input_set_trigger_calibration(TkInputRouter *router,
                                      uint8_t seat_idx,
                                      const TkTriggerCalibration *cal) {
    if (!router || !is_valid_seat(seat_idx) || !cal) return false;
    router->seats[seat_idx].trigger_cal = sanitize_trigger_cal(cal);
    if (router->seats[seat_idx].state == TK_SEAT_ACTIVE) {
        TkRouterDevice *dev = find_device(router, router->seats[seat_idx].device_id);
        refresh_device_analog_states(router, dev);
    } else if (seat_idx == 0u && router->any_pad_navigates) {
        for (uint32_t i = 0; i < TK_ROUTER_MAX_DEVICES; ++i) {
            if (router->devices[i].in_use && !router->devices[i].suppressed_duplicate &&
                find_seat_for_device(router, router->devices[i].info.instance_id) < 0) {
                refresh_device_analog_states(router, &router->devices[i]);
            }
        }
    }
    update_seat_socd(router, seat_idx);
    return true;
}

bool tk_input_set_opposing_dir_policy(TkInputRouter *router,
                                      uint8_t seat_idx,
                                      TkOpposingDirPolicy policy) {
    if (!router || !is_valid_seat(seat_idx)) return false;
    if (policy != TK_SOCD_NEUTRAL && policy != TK_SOCD_LAST_INPUT_WINS) return false;
    router->seats[seat_idx].opposing_policy = policy;
    return true;
}

bool tk_input_set_pad_binding(TkInputRouter *router,
                              uint8_t seat_idx,
                              uint16_t ps1_bit_mask,
                              TkPhysicalInput primary,
                              TkPhysicalInput secondary) {
    if (!router || !is_valid_seat(seat_idx)) return false;
    const int idx = ps1_bit_to_index(ps1_bit_mask);
    if (idx < 0) return false;
    router->seats[seat_idx].bindings[idx].pad_primary   = primary;
    router->seats[seat_idx].bindings[idx].pad_secondary = secondary;
    update_seat_socd(router, seat_idx);
    return true;
}

bool tk_input_set_key_binding(TkInputRouter *router,
                              uint8_t seat_idx,
                              uint16_t ps1_bit_mask,
                              TkPhysicalInput primary,
                              TkPhysicalInput secondary) {
    if (!router || !is_valid_seat(seat_idx)) return false;
    const int idx = ps1_bit_to_index(ps1_bit_mask);
    if (idx < 0) return false;
    if (primary.kind == TK_INPUT_KEY_SCANCODE && primary.code == TK_SCANCODE_F1) {
        return false; /* F1 is reserved for PC SETTINGS. */
    }
    if (secondary.kind == TK_INPUT_KEY_SCANCODE && secondary.code == TK_SCANCODE_F1) {
        return false;
    }
    router->seats[seat_idx].bindings[idx].key_primary   = primary;
    router->seats[seat_idx].bindings[idx].key_secondary = secondary;
    update_seat_socd(router, seat_idx);
    return true;
}

bool tk_input_swap_pad_bindings(TkInputRouter *router,
                                uint8_t seat_idx,
                                uint16_t ps1_bit_a,
                                uint16_t ps1_bit_b) {
    if (!router || !is_valid_seat(seat_idx)) return false;
    const int ia = ps1_bit_to_index(ps1_bit_a);
    const int ib = ps1_bit_to_index(ps1_bit_b);
    if (ia < 0 || ib < 0) return false;
    if (ia == ib) return true;

    TkBindingSlot *sa = &router->seats[seat_idx].bindings[ia];
    TkBindingSlot *sb = &router->seats[seat_idx].bindings[ib];

    const TkPhysicalInput tmp_p = sa->pad_primary;
    const TkPhysicalInput tmp_s = sa->pad_secondary;
    sa->pad_primary   = sb->pad_primary;
    sa->pad_secondary = sb->pad_secondary;
    sb->pad_primary   = tmp_p;
    sb->pad_secondary = tmp_s;

    update_seat_socd(router, seat_idx);
    return true;
}

void tk_input_reset_seat_bindings(TkInputRouter *router, uint8_t seat_idx) {
    if (!router || !is_valid_seat(seat_idx)) return;
    init_default_seat_bindings(&router->seats[seat_idx]);
    update_seat_socd(router, seat_idx);
}

bool tk_input_find_pad_conflict(const TkInputRouter *router,
                                uint8_t seat_idx,
                                TkPhysicalInput input,
                                uint16_t exclude_ps1_bit,
                                uint16_t *out_conflicting_bit) {
    if (out_conflicting_bit) *out_conflicting_bit = 0u;
    if (!router || !is_valid_seat(seat_idx) || input.kind == TK_INPUT_NONE) {
        return false;
    }
    const TkInputSeatConfig *seat = &router->seats[seat_idx];
    for (uint32_t i = 0; i < TK_PS1_IDX_COUNT; ++i) {
        const uint16_t bit = (uint16_t)(1u << i);
        if (bit == exclude_ps1_bit) continue;
        if (inputs_equal(seat->bindings[i].pad_primary, input) ||
            inputs_equal(seat->bindings[i].pad_secondary, input)) {
            if (out_conflicting_bit) *out_conflicting_bit = bit;
            return true;
        }
    }
    return false;
}

bool tk_input_query_binding_for_ps1_bit(const TkInputRouter *router,
                                        uint8_t seat_idx,
                                        uint16_t ps1_bit_mask,
                                        TkBindingQueryResult *out_result) {
    if (out_result) {
        memset(out_result, 0, sizeof(*out_result));
    }
    if (!router || !is_valid_seat(seat_idx)) return false;
    const int idx = ps1_bit_to_index(ps1_bit_mask);
    if (idx < 0) return false;

    const TkInputSeatConfig *seat = &router->seats[seat_idx];
    const TkBindingSlot *slot = &seat->bindings[idx];

    const bool has_pad = (slot->pad_primary.kind != TK_INPUT_NONE) ||
                         (slot->pad_secondary.kind != TK_INPUT_NONE);
    const bool has_key = (slot->key_primary.kind != TK_INPUT_NONE) ||
                         (slot->key_secondary.kind != TK_INPUT_NONE);

    TkInputSource pref_src = TK_SOURCE_GAMEPAD;
    if (seat->input_sources == TK_SOURCE_KEYBOARD) {
        pref_src = TK_SOURCE_KEYBOARD;
    } else if (seat->input_sources == TK_SOURCE_GAMEPAD) {
        pref_src = TK_SOURCE_GAMEPAD;
    } else {
        /* Both keyboard and gamepad enabled: pick last active, or keyboard when
         * no gamepad is connected/active on this seat. */
        if (seat->state != TK_SEAT_ACTIVE && !has_navigation_pad(router, seat_idx)) {
            pref_src = TK_SOURCE_KEYBOARD;
        } else {
            pref_src = seat->last_active_source;
        }
    }

    const TkPhysicalInput best_pad = (slot->pad_primary.kind != TK_INPUT_NONE)
                                         ? slot->pad_primary
                                         : slot->pad_secondary;
    const TkPhysicalInput best_key = (slot->key_primary.kind != TK_INPUT_NONE)
                                         ? slot->key_primary
                                         : slot->key_secondary;
    TkPhysicalInput active = (pref_src == TK_SOURCE_KEYBOARD && has_key)
                                 ? best_key
                                 : (has_pad ? best_pad : best_key);

    const bool is_dpad = (ps1_bit_mask == TK_PS1_BIT_UP ||
                          ps1_bit_mask == TK_PS1_BIT_RIGHT ||
                          ps1_bit_mask == TK_PS1_BIT_DOWN ||
                          ps1_bit_mask == TK_PS1_BIT_LEFT);

    if (out_result) {
        out_result->found            = has_pad || has_key || (is_dpad && seat->left_stick_to_dpad);
        out_result->ps1_bit_mask     = ps1_bit_mask;
        out_result->pad_primary      = slot->pad_primary;
        out_result->pad_secondary    = slot->pad_secondary;
        out_result->key_primary      = slot->key_primary;
        out_result->key_secondary    = slot->key_secondary;
        out_result->left_stick_alias = is_dpad && seat->left_stick_to_dpad;
        out_result->preferred_source = pref_src;
        out_result->active_primary   = active;
    }
    return has_pad || has_key || (is_dpad && seat->left_stick_to_dpad);
}

bool tk_input_set_seat_rumble_strength(TkInputRouter *router,
                                       uint8_t seat_idx,
                                       float strength) {
    if (!router || !is_valid_seat(seat_idx)) return false;
    router->seats[seat_idx].rumble_strength = clampf(strength, 0.0f, 1.0f);
    if (router->seats[seat_idx].state == TK_SEAT_ACTIVE) {
        sync_device_rumble(router, find_device(router, router->seats[seat_idx].device_id));
    }
    return true;
}

bool tk_input_set_seat_rumble(TkInputRouter *router,
                              uint8_t seat_idx,
                              uint8_t small_motor,
                              uint8_t large_motor) {
    if (!router || !is_valid_seat(seat_idx)) return false;
    TkInputSeatConfig *seat = &router->seats[seat_idx];
    if (seat->state != TK_SEAT_ACTIVE || !router->window_focused) {
        seat->guest_rumble_small = 0u;
        seat->guest_rumble_large = 0u;
    } else {
        seat->guest_rumble_small = small_motor;
        seat->guest_rumble_large = large_motor;
    }
    if (seat->state == TK_SEAT_ACTIVE) {
        sync_device_rumble(router, find_device(router, seat->device_id));
    }
    return true;
}

void tk_input_get_seat_rumble(const TkInputRouter *router,
                              uint8_t seat_idx,
                              uint8_t *out_small,
                              uint8_t *out_large) {
    uint8_t s = 0u, l = 0u;
    if (router && is_valid_seat(seat_idx)) {
        const TkInputSeatConfig *seat = &router->seats[seat_idx];
        if (seat->state == TK_SEAT_ACTIVE) {
            const TkRouterDevice *dev = find_device_const(router, seat->device_id);
            compute_device_rumble_values(router, dev, &s, &l);
        }
    }
    if (out_small) *out_small = s;
    if (out_large) *out_large = l;
}

void tk_input_get_device_rumble(const TkInputRouter *router,
                                uint32_t device_id,
                                uint8_t *out_small,
                                uint8_t *out_large) {
    uint8_t s = 0u, l = 0u;
    if (router) {
        const TkRouterDevice *dev = find_device_const(router, device_id);
        compute_device_rumble_values(router, dev, &s, &l);
    }
    if (out_small) *out_small = s;
    if (out_large) *out_large = l;
}

void tk_input_tick_ms(TkInputRouter *router, uint32_t delta_ms) {
    if (!router || delta_ms == 0u) return;
    for (uint8_t s = 0; s < TK_MAX_USER_SEATS; ++s) {
        TkInputSeatConfig *seat = &router->seats[s];
        if (seat->identify_remaining_ms > 0u) {
            if (delta_ms >= seat->identify_remaining_ms) {
                seat->identify_remaining_ms = 0u;
            } else {
                seat->identify_remaining_ms -= delta_ms;
            }
            if (seat->state == TK_SEAT_ACTIVE) {
                sync_device_rumble(router, find_device(router, seat->device_id));
            }
        }
    }
}

uint16_t tk_input_sample_seat(const TkInputRouter *router, uint8_t seat_idx) {
    if (!router || !is_valid_seat(seat_idx)) {
        return TK_PS1_WORD_NEUTRAL;
    }
    if (!router->window_focused || router->menu_open) {
        return TK_PS1_WORD_NEUTRAL;
    }

    const TkInputSeatConfig *seat = &router->seats[seat_idx];
    uint16_t pressed = eval_seat_raw_pressed_bits(router, seat_idx);
    pressed = apply_socd_policy(seat, pressed);

    /* Active-low 16-bit PS1 digital word: 0 = pressed, 1 = released. */
    return (uint16_t)(TK_PS1_WORD_NEUTRAL & (uint16_t)~pressed);
}

enum { TK_SC_RETURN = 40, TK_SC_KP_ENTER = 88, TK_SC_LALT = 226, TK_SC_RALT = 230 };

uint16_t tk_input_poll_seat(TkInputRouter *router, uint8_t seat_idx,
                            const uint8_t *keys, int key_count, uint32_t buttons,
                            const int16_t axes[TK_PAD_AXIS_COUNT]) {
    if (!router || !is_valid_seat(seat_idx) || !router->window_focused)
        return TK_PS1_WORD_NEUTRAL;
    sync_hotkey_close_generation(router);
    TkInputSeatConfig *seat = &router->seats[seat_idx];
    if (keys && key_count > 0 && (seat->input_sources & TK_SOURCE_KEYBOARD)) {
        for (int i = 0; i < TK_PS1_IDX_COUNT; ++i) {
            const TkBindingSlot *binding = &seat->bindings[i];
            const TkPhysicalInput inputs[] = {binding->key_primary, binding->key_secondary};
            for (int j = 0; j < 2; ++j) {
                const int sc = inputs[j].code;
                if (inputs[j].kind != TK_INPUT_KEY_SCANCODE || !is_valid_scancode(sc)) continue;
                if (sc < key_count && keys[sc]) {
                    /* Alt+Enter is the window's; Enter counts again once released. */
                    if ((sc == TK_SC_RETURN || sc == TK_SC_KP_ENTER) &&
                        ((key_count > TK_SC_LALT && keys[TK_SC_LALT]) || (key_count > TK_SC_RALT && keys[TK_SC_RALT])))
                        kb_bit_set(router->kb_drained, sc);
                    kb_bit_set(router->kb_held, sc);
                    if (!router->menu_open && eval_key_input(router, inputs[j]))
                        seat->last_active_source = TK_SOURCE_KEYBOARD;
                } else {
                    kb_bit_clear(router->kb_held, sc);
                    kb_bit_clear(router->kb_drained, sc);
                }
            }
        }
    }
    TkRouterDevice *dev = find_device(router, seat->device_id);
    if (dev && axes && !dev->suppressed_duplicate) {
        dev->buttons_held = buttons;
        dev->buttons_drained &= buttons;
        memcpy(dev->axes, axes, sizeof(dev->axes));
        refresh_device_analog_states(router, dev);
        /* Menu polling feeds the live pad test. Only gameplay input may
         * change the prompts, including while waiting for controls to release. */
        if (!router->menu_open && (seat->input_sources & TK_SOURCE_GAMEPAD) &&
            (unsuppressed_buttons(router, dev) || (dev->stick_dir_mask & ~dev->stick_dir_drained) ||
             (dev->trigger_active[0] && !dev->trigger_drained[0]) ||
             (dev->trigger_active[1] && !dev->trigger_drained[1])))
            seat->last_active_source = TK_SOURCE_GAMEPAD;
    }
    update_seat_socd(router, seat_idx);
    return tk_input_sample_seat(router, seat_idx);
}

void tk_input_sample_all_sio_seats(const TkInputRouter *router,
                                   TkSioSeatOutput out_seats[TK_MAX_USER_SEATS]) {
    if (!out_seats) return;
    for (uint8_t s = 0; s < TK_MAX_USER_SEATS; ++s) {
        out_seats[s].seat   = s;
        out_seats[s].pad_id = TK_PS1_PAD_ID_DIGITAL;
        if (!router) {
            out_seats[s].connected    = false;
            out_seats[s].buttons      = TK_PS1_WORD_NEUTRAL;
            out_seats[s].rumble_small = 0u;
            out_seats[s].rumble_large = 0u;
            continue;
        }
        const TkInputSeatConfig *seat = &router->seats[s];
        const bool kb_usable = (seat->input_sources & TK_SOURCE_KEYBOARD) != 0u;
        const bool pad_usable = (seat->state == TK_SEAT_ACTIVE);
        out_seats[s].connected = pad_usable || kb_usable || has_navigation_pad(router, s);
        out_seats[s].buttons   = tk_input_sample_seat(router, s);
        tk_input_get_seat_rumble(router, s,
                                 &out_seats[s].rumble_small,
                                 &out_seats[s].rumble_large);
    }
}

bool tk_input_get_seat_snapshot(const TkInputRouter *router,
                                uint8_t seat_idx,
                                TkSeatSnapshot *out_snapshot) {
    if (!router || !is_valid_seat(seat_idx) || !out_snapshot) return false;
    const TkInputSeatConfig *seat = &router->seats[seat_idx];
    const TkRouterDevice *dev = (seat->state == TK_SEAT_ACTIVE)
                                    ? find_device_const(router, seat->device_id)
                                    : NULL;

    memset(out_snapshot, 0, sizeof(*out_snapshot));
    out_snapshot->seat                 = seat_idx;
    out_snapshot->state                = seat->state;
    out_snapshot->device_id            = seat->device_id;
    out_snapshot->input_sources        = seat->input_sources;
    out_snapshot->preference           = seat->preference;
    out_snapshot->needs_disambiguation = dev ? dev->needs_disambiguation : false;
    out_snapshot->left_stick_to_dpad   = seat->left_stick_to_dpad;
    out_snapshot->opposing_policy      = seat->opposing_policy;
    out_snapshot->stick_cal            = seat->stick_cal;
    out_snapshot->trigger_cal          = seat->trigger_cal;
    out_snapshot->rumble_strength      = seat->rumble_strength;
    out_snapshot->sampled_buttons      = tk_input_sample_seat(router, seat_idx);
    tk_input_get_seat_rumble(router, seat_idx,
                             &out_snapshot->rumble_small,
                             &out_snapshot->rumble_large);
    return true;
}

static void fill_device_live_test(const TkInputRouter *router,
                                  const TkRouterDevice *dev,
                                  TkDeviceLiveTest *out_live) {
    memset(out_live, 0, sizeof(*out_live));
    out_live->connected            = true;
    out_live->suppressed_duplicate = dev->suppressed_duplicate;
    out_live->needs_disambiguation = dev->needs_disambiguation;
    out_live->assigned_seat        = find_seat_for_device(router, dev->info.instance_id);
    out_live->raw_buttons_held     = dev->buttons_held;
    memcpy(out_live->raw_axes, dev->axes, sizeof(out_live->raw_axes));
    out_live->left_stick_x         = clampf((float)dev->axes[TK_PAD_AXIS_LEFTX] / 32767.0f, -1.0f, 1.0f);
    out_live->left_stick_y         = clampf((float)dev->axes[TK_PAD_AXIS_LEFTY] / 32767.0f, -1.0f, 1.0f);
    out_live->left_stick_radius    = sqrtf(out_live->left_stick_x * out_live->left_stick_x +
                                           out_live->left_stick_y * out_live->left_stick_y);
    out_live->stick_dpad_mask      = dev->stick_dir_mask;
    out_live->lt_digital           = dev->trigger_active[0];
    out_live->rt_digital           = dev->trigger_active[1];
    out_live->info                 = dev->info;

    const uint8_t eval_seat = (out_live->assigned_seat >= 0) ? (uint8_t)out_live->assigned_seat : 0u;
    const uint16_t pressed = eval_device_pressed_bits(router, &router->seats[eval_seat], dev);
    out_live->mapped_ps1_word = (uint16_t)(TK_PS1_WORD_NEUTRAL & (uint16_t)~pressed);
}

size_t tk_input_list_devices(const TkInputRouter *router,
                             TkDeviceLiveTest *out_devices,
                             size_t capacity) {
    if (!router) return 0u;
    size_t count = 0u;
    for (uint32_t i = 0; i < TK_ROUTER_MAX_DEVICES; ++i) {
        if (!router->devices[i].in_use) continue;
        if (out_devices && count < capacity) {
            fill_device_live_test(router, &router->devices[i], &out_devices[count]);
        }
        count++;
    }
    return count;
}

bool tk_input_get_device_live_test(const TkInputRouter *router,
                                   uint32_t device_id,
                                   TkDeviceLiveTest *out_live) {
    if (!router || !out_live) return false;
    const TkRouterDevice *dev = find_device_const(router, device_id);
    if (!dev) return false;
    fill_device_live_test(router, dev, out_live);
    return true;
}
