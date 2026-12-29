/* tk_pad_layout.h - which button does what in a fight, as the game itself has laid it out.
 *
 * Between the buttons of the PlayStation pad and the moves stands a table of the game's own, one for each
 * player: Preset 1..4 of its Controller Config page, or the player's own set. PC SETTINGS binds keys and
 * pads to those buttons and knows nothing of the table; this file reads it for that page, and changes it
 * there where the game keeps it, so that both pages always say the same. The addresses are in the .cpp.
 *
 * Emulation thread (the menu runs on it, too). Nothing here acts in an online match: there every player has
 * the layout he came with, for all computers alike. */
#ifndef TK_PAD_LAYOUT_H
#define TK_PAD_LAYOUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tk_pad_layout_kinds.h"

#ifdef __cplusplus
extern "C" {
#endif

/* False: no program of the game stands there that has the table (start, films, loading), or an online match runs. */
bool tk_pad_layout_get(uint32_t player, TkPadLayout *out);
/* A layout chosen in PC SETTINGS. In the menu and in a fight it holds at once; otherwise as soon as the game can take
 * it, and get() already answers with it. False: online, or no such layout. The player's own set is never changed. */
bool tk_pad_layout_set(uint32_t player, int kind);

/* Once a picture. *seen: the layouts the player has been told about, kept in the settings. True: say `out` now -
 * a layout was chosen on the game's own page, or a saved game brought one that is not the standard. */
bool tk_pad_layout_tick(int32_t *seen, char *out, size_t cap);

#ifdef THRILL_KILL_TESTING
void tk_pad_layout_reset_for_test(void);
#endif

#ifdef __cplusplus
}
#endif
#endif
