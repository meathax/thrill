/* What an online match is played by, and who sits where.
 *
 * The room agrees on one TkMatchRules before the match and gives it to every player's game with
 * tk_match_rules_set(). From then on it does not change, so the hooks may read it: they put it into
 * the game's own variables, always at the same place of the game's program and by the game's own
 * state only, and a tick that is played again does the same again.
 *
 * With them nobody sees the title page, everybody who has a place has joined, nobody can throw the
 * others back or stop the fight, the host alone sets teams and arena, and the computer takes over
 * for a player whose controller is gone. "Rematch? No" leads to the choice of the fighters.
 */
#ifndef TK_MATCH_RULES_H
#define TK_MATCH_RULES_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { TK_MATCH_VERSUS = 0, TK_MATCH_TEAM = 1, TK_MATCH_TRADITIONAL = 2 };

typedef struct TkMatchRules {
    uint8_t  mode;             /* TK_MATCH_* */
    uint8_t  seats;            /* bit = a player has this place; 0 is the host's */
    uint8_t  computers;        /* fighters of the computer; with the players at most 4, Traditional exactly 2 */
    uint8_t  rounds;           /* 1, 3, 5, 7, 9; the game counts them in Traditional */
    uint8_t  arena_by_lot;     /* 0: the host chooses */
    uint8_t  kills;            /* 1: a fight of Traditional ends with a kill move */
    uint8_t  blood;
    uint8_t  power;            /* 1..3, the game's own is 2 */
    uint8_t  difficulty;       /* of the computers, 0..3, the game's own is 1 */
    uint32_t pad[4];           /* each player's own tk_match_pad_here(); 0: the game's own */
} TkMatchRules;

/* Versus with all of `people` (2..4) and nothing else out of the ordinary. */
TkMatchRules tk_match_rules_default(int people);
/* NULL, or what is wrong with it, as a sentence. */
const char *tk_match_rules_wrong(const TkMatchRules *r);

/* As it goes over the wire: always this long. Reading refuses another version, another length and
 * every value out of bounds, and leaves *r alone then. */
#define TK_MATCH_RULES_BYTES 26
size_t tk_match_rules_write(const TkMatchRules *r, uint8_t out[TK_MATCH_RULES_BYTES]);
bool tk_match_rules_read(TkMatchRules *r, const void *wire, size_t bytes);

/* Before psx_title_match_request(), the same on every computer. False: refused. */
bool tk_match_rules_set(const TkMatchRules *r);

/* ---- for the room; emulation thread, in the local game */
/* The title page stands still and can be left: the match can be made of this state (from_here). */
bool tk_match_can_start_here(void);
/* How this player has laid out his buttons in the game's own options, for `pad`. */
uint32_t tk_match_pad_here(void);
/* Whether this computer can load as fast as a match does. The first call takes a moment. All must
 * say yes before the match starts. False with a sentence. */
bool tk_match_loading_ready(char *why, size_t cap);

/* ---- START of the local player opens our page and is never sent; main thread */
void tk_match_rules_on_start(void (*fn)(void));

/* ---- who sits where; emulation thread */
typedef struct TkMatchSeats {
    bool   fight;              /* the fighters of a fight stand there */
    int8_t seat[4];            /* of fighter 0..3 from the left; -1: no fighter, -2: one of the computer from the start */
    bool   left[4];            /* by seat: he had a place, now the computer plays on for him */
} TkMatchSeats;
void tk_match_seats(TkMatchSeats *out);

#ifdef THRILL_KILL_TESTING
struct CPUState;
void tk_match_rules_reset_for_test(void);
int tk_match_rules_hook_for_test(uint32_t address, struct CPUState *cpu);
#endif
#ifdef __cplusplus
}
#endif
#endif
