/* What an online match pins.
 *
 * Every player's console has to compute the same game. So in a match nothing of ours may
 * change guest memory or guest time by this player's look, screen shape, files, graphics card
 * or wall clock. A function hook takes the same path on every PC: it may watch as it likes,
 * but whether it returns 1, writes, books cycles or runs the original nested depends on guest
 * state only. Everything of ours that must know asks tk_match_active(), and nothing else.
 */
#ifndef TK_MATCH_PROFILE_H
#define TK_MATCH_PROFILE_H
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
struct CPUState;

/* The console belongs to a match, from before the first hook of its session runs. */
bool tk_match_active(void);
/* Which player (0..3) of the match sits at this PC; -1 without a match, and for one who watches. For the
 * picture only: it differs from PC to PC. */
int tk_match_local_port(void);
#ifdef THRILL_KILL_TESTING
void tk_match_set_port_for_test(int port);
void tk_match_set_for_test(bool on);
#endif

/* Brings the engine's side in line: at the start of every session and after settings. */
void tk_match_profile_apply(void);

/* The menu program is about to draw a list (0x80 1A.. boot executable): keeps the match off
 * the memory card screens, which nobody could use. By guest memory alone. */
void tk_match_on_menu_list(void);

#ifdef __cplusplus
}
#endif
#endif
