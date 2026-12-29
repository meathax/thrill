/*
 * tk_prompt_layer.c - see tk_prompt_layer.h. The feed works every answer out beforehand (some
 * microseconds, on a change only); asking copies one entry.
 */
#include "tk_prompt_layer.h"

#include <stdatomic.h>
#include <string.h>

typedef struct Answer {
    int  cell;
    char label[TK_PROMPT_LABEL];
} Answer;

enum { kWhole = TK_PSX_BTN_COUNT, kUpDown, kLeftRight, kChord, kPadAnswers };   /* after the 16 single buttons */

typedef struct Table {
    Answer pad[4][kPadAnswers];
    Answer host[TK_PROMPT_HOST_COUNT];
} Table;

static atomic_flag g_lock = ATOMIC_FLAG_INIT;
static atomic_uint g_serial = 1u;
static Table g_table;                       /* all under g_lock */
static TkPromptLayerFeed g_feed;
static int g_ready;
static atomic_int g_played;                 /* the row of whoever sits here */
static int g_host_device = -1;              /* what the program's menus were used with last; -1 = as seat 0 */

static void lock(void) { while (atomic_flag_test_and_set_explicit(&g_lock, memory_order_acquire)) { } }
static void unlock(void) { atomic_flag_clear_explicit(&g_lock, memory_order_release); }

static Answer nothing(void) {
    Answer a;
    memset(&a, 0, sizeof(a));
    a.cell = -1;
    return a;
}

static Answer pad_answer(TkInputDeviceKind kind, TkPromptStylePref style, TkPhysicalPadControl control) {
    Answer a = nothing();
    if (style == TK_PROMPT_STYLE_KEYBOARD) style = TK_PROMPT_STYLE_AUTO;        /* no key for it: its button on the pad */
    if (kind == TK_INPUT_DEVICE_KEYBOARD) kind = TK_INPUT_DEVICE_XBOX;
    if (control != TK_PHYS_PAD_NONE) a.cell = (int)tk_prompt_glyph_for_pad_control(tk_prompt_resolve_set(kind, style, 0u), control);
    return a;
}

static Answer key_answer(int scancode) {
    Answer a = nothing();
    const TkPromptGlyphId glyph = tk_prompt_glyph_for_scancode(scancode);
    if (glyph >= 0 && glyph < TK_GLYPH_COUNT) a.cell = (int)glyph;
    else tk_prompt_key_name(scancode, a.label);
    return a;
}

static int plays_keys(TkInputDeviceKind device, TkPromptStylePref style) {
    return tk_prompt_resolve_set(device, style, 0u) == TK_PROMPT_SET_KEYBOARD;
}

/* Keys of directions as one key cap: the arrow keys, else their letters in one word. */
static Answer keys_answer(const TkPromptLayerSeat *s, const int *bits, int count) {
    static const int k_arrows[TK_PSX_BTN_COUNT] = { [TK_PSX_BTN_UP] = 82, [TK_PSX_BTN_LEFT] = 80, [TK_PSX_BTN_DOWN] = 81, [TK_PSX_BTN_RIGHT] = 79 };
    Answer a = nothing();
    int arrows = 1, letters = 1;
    for (int i = 0; i < count; ++i) {
        const int sc = s->key[bits[i]];
        char name[TK_PROMPT_KEY_NAME];
        if (sc <= 0) return nothing();
        if (sc != k_arrows[bits[i]]) arrows = 0;
        tk_prompt_key_name(sc, name);
        if (strlen(name) == 1u) a.label[i] = name[0];
        else letters = 0;
    }
    if (arrows) {
        a = nothing();
        a.cell = TK_GLYPH_KEY_ARROWS_ALL;
    } else if (!letters) {
        strcpy(a.label, "KEYS");
    }
    return a;
}

static Answer directions(const TkPromptLayerSeat *s, TkPromptStylePref style, int keys, const int *bits, int count) {
    Answer a = nothing();
    if (keys) a = keys_answer(s, bits, count);
    if (a.cell >= 0 || a.label[0]) return a;
    for (int i = 0; i < count; ++i) {
        const TkPhysicalPadControl c = s->pad[bits[i]];
        if (c < TK_PHYS_PAD_DPAD_UP || c > TK_PHYS_PAD_DPAD_RIGHT) return pad_answer(s->pad_kind, style, c);
    }
    return pad_answer(s->pad_kind, style, TK_PHYS_PAD_DPAD_ALL);
}

static void work_out(const TkPromptLayerFeed *f, int host_device, Table *t) {
    static const int k_whole[4] = { TK_PSX_BTN_UP, TK_PSX_BTN_LEFT, TK_PSX_BTN_DOWN, TK_PSX_BTN_RIGHT };    /* WASD */
    static const int k_up_down[2] = { TK_PSX_BTN_UP, TK_PSX_BTN_DOWN }, k_left_right[2] = { TK_PSX_BTN_LEFT, TK_PSX_BTN_RIGHT };
    memset(t, 0, sizeof(*t));
    for (int n = 0; n < 4; ++n) {
        const TkPromptLayerSeat *s = &f->seat[n == f->played_port ? 0 : n == 0 ? f->played_port : n];
        const int keys = plays_keys(s->device, f->style);
        for (int b = 0; b < TK_PSX_BTN_COUNT; ++b) {
            const int pad = s->pad[b] != TK_PHYS_PAD_NONE, key = s->key[b] > 0;     /* what is not bound here is shown where it is */
            t->pad[n][b] = key && (keys || !pad) ? key_answer(s->key[b]) : pad_answer(s->pad_kind, f->style, s->pad[b]);
        }
        t->pad[n][kWhole] = directions(s, f->style, keys, k_whole, 4);
        t->pad[n][kUpDown] = directions(s, f->style, keys, k_up_down, 2);
        t->pad[n][kLeftRight] = directions(s, f->style, keys, k_left_right, 2);
        const TkPhysicalPadControl l3 = s->pad[TK_PSX_BTN_L3], r3 = s->pad[TK_PSX_BTN_R3];
        const int sticks = (l3 == TK_PHYS_PAD_LS && r3 == TK_PHYS_PAD_RS) || (l3 == TK_PHYS_PAD_RS && r3 == TK_PHYS_PAD_LS);
        t->pad[n][kChord] = keys || !sticks ? t->pad[n][TK_PSX_BTN_L3] : pad_answer(s->pad_kind, f->style, TK_PHYS_PAD_LS_RS_CHORD);
    }

    static const struct { signed char pad; short key; } k_host[TK_PROMPT_HOST_COUNT] = {
        [TK_PROMPT_ACCEPT]       = { TK_PHYS_PAD_SOUTH, 40 },      [TK_PROMPT_BACK]         = { TK_PHYS_PAD_EAST, 41 },
        [TK_PROMPT_PAGE_PREV]    = { TK_PHYS_PAD_LB, 20 },         [TK_PROMPT_PAGE_NEXT]    = { TK_PHYS_PAD_RB, 8 },
        [TK_PROMPT_LESS]         = { TK_PHYS_PAD_DPAD_LEFT, 80 },  [TK_PROMPT_MORE]         = { TK_PHYS_PAD_DPAD_RIGHT, 79 },
        [TK_PROMPT_UP]           = { TK_PHYS_PAD_DPAD_UP, 82 },    [TK_PROMPT_DOWN]         = { TK_PHYS_PAD_DPAD_DOWN, 81 },
        [TK_PROMPT_MOVE]         = { TK_PHYS_PAD_DPAD_ALL, 0 },    [TK_PROMPT_ADJUST]       = { TK_PHYS_PAD_DPAD_ALL, 0 },
        [TK_PROMPT_NORTH]        = { TK_PHYS_PAD_NORTH, 0 },       [TK_PROMPT_WEST]         = { TK_PHYS_PAD_WEST, 0 },
        [TK_PROMPT_TRIGGER_PREV] = { TK_PHYS_PAD_LT, 0 },          [TK_PROMPT_TRIGGER_NEXT] = { TK_PHYS_PAD_RT, 0 },
        [TK_PROMPT_OPEN_MENU]    = { TK_PHYS_PAD_LS_RS_CHORD, 58 }, [TK_PROMPT_OPEN_MENU_2] = { TK_PHYS_PAD_NONE, 0 },
    };
    const TkInputDeviceKind device = host_device >= 0 ? (TkInputDeviceKind)host_device : f->seat[0].device;
    const TkInputDeviceKind kind = device != TK_INPUT_DEVICE_KEYBOARD ? device : f->seat[0].pad_kind;
    const int keys = plays_keys(device, f->style);
    const int sticks = (f->menu_pad_a == TK_PHYS_PAD_LS && f->menu_pad_b == TK_PHYS_PAD_RS) ||
                       (f->menu_pad_a == TK_PHYS_PAD_RS && f->menu_pad_b == TK_PHYS_PAD_LS);
    for (int i = 0; i < TK_PROMPT_HOST_COUNT; ++i) t->host[i] = keys ? key_answer(k_host[i].key) : pad_answer(kind, f->style, k_host[i].pad);
    if (keys) {
        t->host[TK_PROMPT_MOVE].cell = t->host[TK_PROMPT_ADJUST].cell = TK_GLYPH_KEY_ARROWS_ALL;
        const int sc = tk_prompt_scancode_from_name(f->switch_key);
        if (sc > 0) t->host[TK_PROMPT_NORTH] = key_answer(sc);
        else for (int c = 0; c < TK_PROMPT_LABEL - 1 && f->switch_key[c]; ++c)      /* a key this table does not know */
            t->host[TK_PROMPT_NORTH].label[c] = (char)(f->switch_key[c] >= 'a' && f->switch_key[c] <= 'z' ? f->switch_key[c] - 32 : f->switch_key[c]);
    } else if (!sticks) {
        t->host[TK_PROMPT_OPEN_MENU] = pad_answer(kind, f->style, f->menu_pad_a);
        t->host[TK_PROMPT_OPEN_MENU_2] = pad_answer(kind, f->style, f->menu_pad_b);
    }
}

/* Under the lock: works the table out again after a change of the feed or of the menus' device. */
static void renew(void) {
    Table t;
    work_out(&g_feed, g_host_device, &t);
    if (g_ready && memcmp(&g_table, &t, sizeof(t)) == 0) return;
    g_table = t;
    g_ready = 1;
    atomic_fetch_add_explicit(&g_serial, 1u, memory_order_release);
}

void tk_prompt_layer_feed_init(TkPromptLayerFeed *f) {
    static const signed char k_pad[TK_PSX_BTN_COUNT] = {
        TK_PHYS_PAD_VIEW, TK_PHYS_PAD_LS, TK_PHYS_PAD_RS, TK_PHYS_PAD_MENU,
        TK_PHYS_PAD_DPAD_UP, TK_PHYS_PAD_DPAD_RIGHT, TK_PHYS_PAD_DPAD_DOWN, TK_PHYS_PAD_DPAD_LEFT,
        TK_PHYS_PAD_LT, TK_PHYS_PAD_RT, TK_PHYS_PAD_LB, TK_PHYS_PAD_RB,
        TK_PHYS_PAD_NORTH, TK_PHYS_PAD_EAST, TK_PHYS_PAD_SOUTH, TK_PHYS_PAD_WEST,
    };
    memset(f, 0, sizeof(*f));
    for (int n = 0; n < 4; ++n) {
        for (int b = 0; b < TK_PSX_BTN_COUNT; ++b) f->seat[n].pad[b] = (TkPhysicalPadControl)k_pad[b];
    }
    f->menu_pad_a = TK_PHYS_PAD_LS;
    f->menu_pad_b = TK_PHYS_PAD_RS;
    strcpy(f->switch_key, "F6");
}

/* Under the lock: somebody asks before the first feed. */
static void need_table(void) {
    if (g_ready) return;
    tk_prompt_layer_feed_init(&g_feed);
    renew();
}

void tk_prompt_layer_feed(const TkPromptLayerFeed *f) {
    if (!f) return;
    lock();
    if (g_ready && g_feed.seat[0].device != f->seat[0].device) g_host_device = -1;
    g_feed = *f;
    if (g_feed.played_port < 0 || g_feed.played_port > 3) g_feed.played_port = 0;
    atomic_store_explicit(&g_played, g_feed.played_port, memory_order_release);
    renew();
    unlock();
}

void tk_prompt_layer_host_used(int device) {
    lock();
    need_table();
    if (g_host_device != device) {
        g_host_device = device;
        renew();
    }
    unlock();
}

int tk_prompt_layer_device(void) {
    lock();
    need_table();
    const int device = (int)g_feed.seat[0].device;
    unlock();
    return device;
}

static int copy_out(const Answer *from, char label[TK_PROMPT_LABEL]) {
    lock();
    need_table();
    const Answer a = *from;
    unlock();
    if (label) memcpy(label, a.label, TK_PROMPT_LABEL);
    return a.cell;
}

int tk_prompt_layer_pad(int seat, unsigned ps1_bit, char label[TK_PROMPT_LABEL]) {
    const unsigned dirs = TK_PSX_MASK_DPAD_ALL, up_down = TK_PSX_BIT_UP | TK_PSX_BIT_DOWN, left_right = TK_PSX_BIT_LEFT | TK_PSX_BIT_RIGHT;
    if (label) label[0] = '\0';
    ps1_bit &= 0xFFFFu;
    if (!ps1_bit) return -1;
    lock();
    need_table();
    const int idx = (seat >= 0 && seat < 4) ? seat : (int)g_feed.played_port;
    const Answer *row = g_table.pad[idx >= 0 && idx < 4 ? idx : 0];
    Answer a = { -1, "" };
    if (ps1_bit == up_down) a = row[kUpDown];
    else if (ps1_bit == left_right) a = row[kLeftRight];
    else if ((ps1_bit & dirs) == dirs || (ps1_bit == (ps1_bit & dirs) && (ps1_bit & up_down) && (ps1_bit & left_right))) a = row[kWhole];
    else if (ps1_bit == TK_PSX_MASK_PC_SETTINGS_CHORD) a = row[kChord];
    else {
        for (int b = 0; b < TK_PSX_BTN_COUNT; ++b) {
            if (!(ps1_bit >> b & 1u)) continue;
            a = row[b];
            if (a.cell >= 0 || a.label[0]) break;
        }
    }
    unlock();
    if (label) memcpy(label, a.label, TK_PROMPT_LABEL);
    return a.cell;
}

int tk_prompt_layer_host(int button, char label[TK_PROMPT_LABEL]) {
    if (label) label[0] = '\0';
    return button >= 0 && button < TK_PROMPT_HOST_COUNT ? copy_out(&g_table.host[button], label) : -1;
}

unsigned tk_prompt_layer_serial(void) { return atomic_load_explicit(&g_serial, memory_order_acquire); }

unsigned tk_prompt_layer_from_game(unsigned pad) { return (pad >> 8 & 0xFFu) | (pad << 8 & 0xFF00u); }
