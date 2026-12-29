/* tk_cheats_ai.c — the cheat AI THRILL KILLS: a fighter the computer plays finishes with a random thrill kill.
 *
 * WHEN THE SWITCH COUNTS: at once, also in a running match, from the next finisher a computer fighter earns. The
 * game settles the exact kill two seconds after the meter is full, before the picture of the killer ends; a finisher
 * past that point plays as it was chosen.
 *
 * The game (GAME.EXE) knows three ways to finish:
 *   - three thrill kills per fighter, played for the button held while the killer is shown (0x800643CC);
 *   - a finisher of the fighter's own when nothing is held. The computer holds nothing, so it always gets this one;
 *   - with three or more fighters alive, a short standard kill (0x80058548) instead of any of them.
 * Here 0x80059E48 finds one of the three buttons "held" before the game loads anything. Loading, places, camera, sound
 * and the end are the game's own. The fourth button (the dance) is left out, since nobody dies in it.
 *
 * With three or more alive the short kill stays. There is no memory for a long one then: its files would have to lie
 * where the bodies of two other fighters are, and the game goes on using the bodies of fighters it does not show
 * (0x800633C0 Marukka's face, 0x80038428 two points of everybody's, 0x80075120 the move). That was tried and crashed.
 *
 * All decisions follow from the machine's own memory, apart from "which kill was last". A person's finishers are
 * untouched, as are the title's demo fights and the practice viewer. With the switch off nothing is written. */
#include "tk_cheats.h"

#if defined(PSX_HAS_GAME_DISPATCH)
#include "cpu_state.h"
#include "func_override.h"
#include "mod_plugins.h"
#include <string.h>

#define FIGHTER(i)    (0x800DB658u + 0x278u * (uint32_t)(i))
#define F_HUMAN       0x108u
#define F_CHAR        0x15Cu
#define F_DEAD        0x25Fu
#define GAME_DEMO     0x800BE6F4u
#define FIN_ACTIVE    0x8009F5F0u
#define FIN_KILLER    0x8009F634u
#define FIN_BUTTON    0x8009F66Cu                           /* 0..3, or -1 */
#define FIN_SHORT     0x8009F698u
#define FIN_VIEWER    0x8009F72Cu
#define COMBAT_TICK   0x8009F9B8u
enum { ODDBALL = 1, BELLADONNA = 3, CHARS = 11 };

static signed char s_last[CHARS] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
static uint32_t s_chosen;                                   /* makes two lots of the same moment differ */

static uint32_t rd(uint32_t a) { return psx_mod_read_word(a); }
static int who(int i) { return (int16_t)psx_mod_read_half(FIGHTER(i) + F_CHAR); }
static int alive(int i) { return who(i) >= 0 && who(i) < CHARS && !psx_mod_read_byte(FIGHTER(i) + F_DEAD); }

/* The killer's slot when the computer plays them in a real fight, else -1. */
static int ai_killer(void) {
    const int k = (int)rd(FIN_KILLER);
    if (k < 0 || k > 3 || !alive(k) || rd(FIGHTER(k) + F_HUMAN) || rd(FIN_VIEWER) || rd(GAME_DEMO)) return -1;
    return k;
}
static uint32_t lot(int killer) {                           /* the game's own random numbers stay as they are */
    uint32_t x = rd(COMBAT_TICK) * 0x9E3779B1u + s_chosen * 0x85EBCA77u; int i;
    for (i = 0; i < 4; ++i) x = (x ^ rd(FIGHTER(i) + 8u) ^ (x >> 15)) * 0x2C1B3C6Du;
    x ^= (uint32_t)killer; x = (x ^ (x >> 12)) * 0x297A2D39u;
    return x ^ (x >> 15);
}

/* The kill is about to be looked up. */
static int on_choose(CPUState *cpu) {
    int k, i, n = 0, c, odd = 0; signed char may[3];
    (void)cpu;
    if (!tk_cheat_active(TK_CHEAT_AI_THRILL_KILLS) || rd(FIN_ACTIVE) != 1 || rd(FIN_SHORT) || (k = ai_killer()) < 0) return 0;
    c = who(k);
    for (i = 0; i < 4; ++i) if (i != k && alive(i)) odd |= who(i) == ODDBALL;
    for (i = 0; i < 3; ++i) {
        if (i == 0 && c == BELLADONNA && odd) continue;     /* the game swaps this one for her usual finisher */
        if (i != s_last[c]) may[n++] = (signed char)i;      /* so at least one is left */
    }
    s_last[c] = may[lot(k) % (uint32_t)n];
    ++s_chosen;
    psx_mod_write_word(FIN_BUTTON, (uint32_t)s_last[c]);
    return 0;
}
static void on_session(void) { memset(s_last, -1, sizeof s_last); }

PSX_MOD_CONSTRUCTOR(tk_register_cheats_ai) {
    static const uint32_t guard[4] = {0x27BDFFE8u, 0x24020009u, 0x3C04800Eu, 0x8F8307F8u};
    (void)func_override_add_guarded("tk.cheat.ai.choose", 0x80059E48u, on_choose, guard, 4, FO_CREDIT_SELF);
    func_override_install();
    (void)psx_mod_register_session_reset_plugin("thrillkill.cheats-ai", on_session);
}
#endif

/* Named by packaging/build_kit.py, so that the linker takes this file with its constructor into the player build. */
void tk_cheats_ai_init(void) {}
