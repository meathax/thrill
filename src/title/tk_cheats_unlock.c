/* tk_cheats_unlock.c — the cheats "Unlock all costumes" and "Unlock all characters" (tk_cheats.h).
 *
 * WHEN A SWITCH TAKES EFFECT
 *   Select screens   at once, in both directions: the next press sees the new choice, and a pick that only the
 *                    cheat allows turns into the first fighter (or the first costume) when its switch goes off.
 *   Practice pause   the lists "Player character" and "Opponent character" the next time the pause menu opens.
 *   A fight          who is in the ring stays until the fight, or the Arcade run, is over.
 *
 * HOW THE GAME KEEPS IT. One bit for each place of the select roster (Tormentor 0 ... Cain 8, Judas 9, Marukka 10):
 *   801E6DFE  fighters won. A new game has 0x00FF. The last Arcade victory adds Cain, Judas or Marukka (easy, medium, hard).
 *   801E6DFC  secret fifth costumes, of the first eight fighters. No code of the disc ever sets a bit: L1 + L2 + CROSS
 *             would pick them. The other four costumes are free from the start.
 * Both go into the memory card and the PC save, and as 8009EE6A / 8009EE68 into the fight program and back.
 * These records are never written here, so there is nothing to undo: the cheats answer the questions that the
 * select screens ask the records. The one exception is Practice, whose pause menu reads 8009EE6A in many places. No
 * fighter can be won there; the true value stands in the transfer block, and is back before the block is.
 *
 * In Arcade the game leaves Marukka out by itself, won or not (801A7520: a mask of 0x3FF, and her place is set back to
 * 0). The characters cheat lifts that too. The ladder needs nothing: she meets herself in another costume, as Cain and
 * Judas do.
 *
 * Off, online and in replays (tk_cheat_active() is 0) nothing here writes to the guest, and the original code runs. */
#include "tk_cheats.h"

#if defined(PSX_HAS_GAME_DISPATCH)
#include "cpu_state.h"
#include "func_override.h"
#include "mod_plugins.h"
#include "psx_cycles.h"
#include "psx_netplay.h"

#include <string.h>

void tk_front_set_costumes(int seat, int count);       /* tk_front_live.cpp: how many the drawn page shows, 0: as the game says */

enum {
    /* the menu program */
    CHARACTER = 0x801CA650, COSTUME = 0x801CA660, COSTUMES = 0x801CA6B8, PORTRAIT = 0x801CA5D4, PORTRAIT_OF = 0x801CA798,
    STATE = 0x801F83E8, PRESSED = 0x801EB5B0, KEPT_CHARACTER = 0x801EB2A0, KEPT_COSTUME = 0x801FABF8, WIDGETS = 0x801CC040,
    COSTUMES_OPEN = 0x801E6DFC, FIGHTERS_OPEN = 0x801E6DFE, MODE = 0x801E6DF4, PRACTICE_SEAT = 0x801E6FEC,
    SOUND = 0x801A3EE0, LOAD_PORTRAIT = 0x801A3354, REFRESH = 0x801A6530, IS_FREE = 0x801A1284,
    /* the fight program */
    BLOCK = 0x800BE6E8, FIGHT_FIGHTERS_OPEN = 0x8009EE6A, FIGHTERS_COUNT = 0x8009FA24, LIST_AT = 0x8009F6B8, LIST_TOP = 0x8009F7D0,

    ARCADE = 0, PRACTICE = 3, TRADITIONAL = 4,
    LEFT = 0x8000, DOWN = 0x4000, RIGHT = 0x2000, UP = 0x1000,
    HIDDEN = 0x700
};
enum { FIFTH = 4, SIXTH = 5 };          /* costumes, counted from 0 */

/* What each seat had at the last look, and whether a cheat has touched the select screen: guest thread only. */
static struct { int32_t character, costume; } s_last[4];
static int s_touched;

static int32_t  word(uint32_t a) { return (int32_t)psx_mod_read_word(a); }
static uint32_t half(uint32_t a) { return psx_mod_read_half(a) & 0xFFFFu; }
static void     put(uint32_t a, int32_t v) { if (word(a) != v) psx_mod_write_word(a, (uint32_t)v); }

static int fighter_ok(int32_t who, int cheat) {
    return who >= 0 && who < 11 && ((half(FIGHTERS_OPEN) | (cheat ? HIDDEN : 0u)) >> who & 1u);
}
/* How many costumes the seat can walk through. The files are on the disc for a fifth of the first eight fighters, and
 * for a sixth of Tormentor, which only the opponent in Practice can wear: the record of worn costumes ends at five. */
static int32_t costumes_of(int32_t seat, int32_t who, int cheat) {
    if (who < 0 || who > 10) return 1;
    if (!cheat || who > 7) return word(COSTUMES + 4u * (uint32_t)who);
    return who == 0 && word(MODE) == PRACTICE && seat != word(PRACTICE_SEAT) ? SIXTH + 1 : FIFTH + 1;
}

static int32_t call(CPUState *cpu, uint32_t target, uint32_t site, uint32_t a0, uint32_t a1, uint32_t a2) {
    cpu->gpr[4] = a0; cpu->gpr[5] = a1; cpu->gpr[6] = a2;
    func_override_guest_call(cpu, target, site);
    return (int32_t)cpu->gpr[2];
}
/* The picture of the seat's fighter, as 801A7878 loads it. */
static void show(CPUState *cpu, uint32_t widget, uint32_t seat) {
    const int32_t face = word(PORTRAIT_OF + 4u * (uint32_t)word(CHARACTER + 4u * seat));
    psx_mod_write_word(PORTRAIT + 4u * seat, (uint32_t)face);
    call(cpu, LOAD_PORTRAIT, 0x801A78F4u, 5u, (uint32_t)(face + 11 * (word(COSTUME + 4u * seat) & 3)), seat);
    call(cpu, REFRESH, 0x801A78FCu, widget, 0u, 0u);
}
/* A pick that only a cheat allowed, after its switch went off. */
static int correct(uint32_t seat, int costumes, int characters) {
    const uint32_t who = CHARACTER + 4u * seat, wears = COSTUME + 4u * seat;
    if (!fighter_ok(word(who), characters)) { put(who, 0); put(wears, 0); return 1; }
    if (word(wears) >= FIFTH && !costumes && !(half(COSTUMES_OPEN) >> word(who) & 1u)) { put(wears, word(wears) & 3); return 1; }
    return 0;
}

/* 801A7520: a seat that is choosing, once a picture. The same steps as the original, with the wider choice. */
static int on_choosing(CPUState *cpu) {
    const int costumes = tk_cheat_active(TK_CHEAT_ALL_COSTUMES), characters = tk_cheat_active(TK_CHEAT_ALL_CHARACTERS);
    const uint32_t widget = cpu->gpr[4], seat = psx_mod_read_word(widget + 0x30u);
    uint32_t who, wears, pressed, sp, flags;
    int32_t was_who, was_wears, count;
    if (psx_netplay_active() || seat > 3u || (!costumes && !characters && !s_touched)) return 0;
    who = CHARACTER + 4u * seat; wears = COSTUME + 4u * seat;
    if (!costumes && !characters) {
        if (correct(seat, 0, 0)) put(PORTRAIT + 4u * seat, -1);      /* the original loads the picture again */
        s_last[seat].character = s_last[seat].costume = 0; tk_front_set_costumes((int)seat, 0);
        return 0;
    }
    s_touched = 1;
    /* The way into a mode sets back everyone whose fighter is not won, and comes back from a fight without the fifth
     * costume: both get their last pick again, as any other fighter does. */
    if (word(PORTRAIT + 4u * seat) == -1) {
        const int32_t c = s_last[seat].character, w = s_last[seat].costume;
        const int reset = word(who) == 0 && word(wears) == 0 && !fighter_ok(c, 0), plain = word(who) == c && word(wears) == (w & 3) && w >= FIFTH;
        if ((reset || plain) && fighter_ok(c, characters) && w < costumes_of((int32_t)seat, c, costumes)) { put(who, c); put(wears, w); }
    }
    was_who = word(who); was_wears = word(wears);
    correct(seat, costumes, characters);
    if (!characters && word(MODE) == ARCADE && word(who) == 10) put(who, 0);

    sp = cpu->gpr[29]; cpu->gpr[29] = sp - 0x28u;
    pressed = psx_mod_read_word(PRESSED + 4u * (word(MODE) == PRACTICE ? (uint32_t)word(PRACTICE_SEAT) & 3u : seat));
    if (word(STATE + 4u * seat) == -1) pressed = 0;
    if (pressed & (LEFT | RIGHT)) {
        const int32_t step = pressed & LEFT ? 15 : 1; int32_t c = word(who); int n = 16;
        call(cpu, SOUND, pressed & LEFT ? 0x801A75F4u : 0x801A7664u, 6u, 0u, 0u);
        do c = (c + step) & 15; while (--n && !(fighter_ok(c, characters) && (characters || word(MODE) != ARCADE || c != 10)));
        put(who, c);
        if (word(wears) >= costumes_of((int32_t)seat, c, costumes)) put(wears, word(wears) & 3);
    } else if (pressed & (UP | DOWN)) {
        call(cpu, SOUND, pressed & UP ? 0x801A76D0u : 0x801A779Cu, 6u, 0u, 0u);
        count = costumes_of((int32_t)seat, word(who), costumes);
        if (count > 0) put(wears, (word(wears) + (pressed & UP ? count - 1 : 1)) % count);
    }
    if (word(who) != was_who || word(wears) != was_wears || word(PORTRAIT + 4u * seat) != word(PORTRAIT_OF + 4u * (uint32_t)word(who))) show(cpu, widget, seat);

    /* "Taken": somebody else has this fighter in this costume. */
    flags = widget + 0x60u;
    if (call(cpu, IS_FREE, 0x801A7908u, seat, 0u, 0u) || word(STATE + 4u * seat) == 2 || word(STATE + 4u * seat) == -1) put(flags, word(flags) & ~1);
    else { put(flags, word(flags) | 1); put(widget + 0x40u, 0x8D); call(cpu, REFRESH, 0x801A796Cu, widget + 0x40u, 0u, 0u); }
    cpu->gpr[29] = sp;
    s_last[seat].character = word(who); s_last[seat].costume = word(wears);
    tk_front_set_costumes((int)seat, costumes ? costumes_of((int32_t)seat, word(who), 1) : 0);
    psx_advance_cycles(90u);
    return 1;
}

/* 801A7AC4: CROSS confirms. A secret costume is put back from here when the player steps back; the original
 * notes it with L1 + L2 + CROSS. */
static int on_confirm(CPUState *cpu) {
    const uint32_t seat = psx_mod_read_word(cpu->gpr[4] + 0x30u);
    if (seat < 4u && tk_cheat_active(TK_CHEAT_ALL_COSTUMES) && word(COSTUME + 4u * seat) >= FIFTH) {
        put(KEPT_CHARACTER + 4u * seat, word(CHARACTER + 4u * seat)); put(KEPT_COSTUME + 4u * seat, word(COSTUME + 4u * seat));
    }
    return 0;
}

/* 801B06B8: the menu reads a controller, four times a picture (801AC6E0). A seat that has confirmed is not asked by
 * 801A7520 any more, so a switch that goes off is looked after here. */
static int on_pad(CPUState *cpu) {
    const int costumes = tk_cheat_active(TK_CHEAT_ALL_COSTUMES), characters = tk_cheat_active(TK_CHEAT_ALL_CHARACTERS);
    const uint32_t seat = cpu->gpr[4] & 0xFFu, state = STATE + 4u * seat; int32_t mode;
    if (!s_touched || (costumes && characters) || cpu->gpr[31] != 0x801AC6E8u || seat > 3u || psx_netplay_active()) return 0;
    if (!costumes) tk_front_set_costumes((int)seat, 0);
    mode = word(MODE);
    if (word(state) == 1 || (word(state) == 2 && mode != ARCADE && mode != TRADITIONAL)) {        /* the ladder has its own computers */
        const int marukka = !characters && mode == ARCADE && word(CHARACTER + 4u * seat) == 10;
        if (correct(seat, costumes, characters) || marukka) {
            CPUState keep = *cpu; const uint32_t list = psx_mod_read_word(WIDGETS + 4u * seat); int n;
            if (marukka) put(CHARACTER + 4u * seat, 0);
            cpu->gpr[29] -= 0x28u;
            for (n = 0; n < 4 && !call(cpu, IS_FREE, 0x801A7908u, seat, 0u, 0u); ++n) put(COSTUME + 4u * seat, (word(COSTUME + 4u * seat) + 1) & 3);
            show(cpu, list + 0x40u, seat);
            memcpy(cpu->gpr, keep.gpr, sizeof keep.gpr);
        }
    }
    return 0;
}

/* 801A131C(seat, mask): the lot for a computer. The ladder of Arcade asks with its own mask and is left alone. */
static int on_lot(CPUState *cpu) {
    if (tk_cheat_active(TK_CHEAT_ALL_CHARACTERS) && (cpu->gpr[31] == 0x801A8224u || (cpu->gpr[31] == 0x801AA014u && word(MODE) != ARCADE)))
        cpu->gpr[5] |= HIDDEN;
    return 0;
}

/* The fight program, Practice only: the record as the pause menu sees it. */
static void practice(uint32_t extra) {
    const uint32_t open = half(BLOCK + 0x20u) | extra; int32_t n = 0; uint32_t i;
    if (half(FIGHT_FIGHTERS_OPEN) == open) return;
    psx_mod_write_half(FIGHT_FIGHTERS_OPEN, (uint16_t)open);
    for (i = 0; i < 11u; ++i) n += (int32_t)(open >> i & 1u);
    put(FIGHTERS_COUNT, n);                                          /* 80021AE0 counts the same way */
    for (i = 0; i < 4u; ++i) { psx_mod_write_half(LIST_AT + 2u * i, 0); psx_mod_write_half(LIST_TOP + 2u * i, 0); }
}
/* 80020B88: the pause menu opens and waits until the buttons are up. */
static int on_pause(CPUState *cpu) {
    (void)cpu;
    if (!psx_netplay_active() && word(BLOCK + 0x10u) == PRACTICE) practice(tk_cheat_active(TK_CHEAT_ALL_CHARACTERS) ? HIDDEN : 0u);
    return 0;
}
/* 80014894(1): the fight program writes the transfer block for the menu. */
static int on_leaving(CPUState *cpu) {
    if (cpu->gpr[4] && !psx_netplay_active() && word(BLOCK + 0x10u) == PRACTICE) practice(0u);
    return 0;
}

static void on_session(void) {
    int seat;
    memset(s_last, 0, sizeof s_last); s_touched = 0;
    for (seat = 0; seat < 4; ++seat) tk_front_set_costumes(seat, 0);
}

static const struct { uint32_t at; const char *id; FuncOverrideFn fn; uint32_t guard[4]; } kHooks[] = {
    {0x801A7520u, "tk.cheat.choose",   on_choosing, {0x27BDFFD8u, 0xAFB00010u, 0x00808021u, 0x3C02801Du}},
    {0x801A7AC4u, "tk.cheat.confirm",  on_confirm,  {0x27BDFFE0u, 0xAFB00010u, 0x00808021u, 0x8F830104u}},
    {0x801B06B8u, "tk.cheat.pad",      on_pad,      {0x27BDFFE0u, 0xAFB20018u, 0x00809021u, 0xAFB10014u}},
    {0x801A131Cu, "tk.cheat.lot",      on_lot,      {0x27BDFFC8u, 0xAFB3001Cu, 0x00809821u, 0xAFB60028u}},
    {0x80020B88u, "tk.cheat.practice", on_pause,    {0x27BDFFD0u, 0x2402FFFFu, 0xAFBF0028u, 0xAFB50024u}},
    {0x80014894u, "tk.cheat.leave",    on_leaving,  {0x27BDFFC8u, 0xAFB3001Cu, 0x00009821u, 0xAFBF0034u}},
};
PSX_MOD_CONSTRUCTOR(tk_register_cheats_unlock) {
    size_t i;
    for (i = 0; i < sizeof kHooks / sizeof *kHooks; ++i) (void)func_override_add_guarded(kHooks[i].id, kHooks[i].at, kHooks[i].fn, kHooks[i].guard, 4, FO_CREDIT_SELF);
    func_override_install();
    (void)psx_mod_register_session_reset_plugin("thrillkill.cheats-unlock", on_session);
}
#endif

/* Named by packaging/build_kit.py, so that the linker takes this file with its constructor into the player build. */
void tk_cheats_unlock_init(void) {}
