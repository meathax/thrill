/* MULTIPLAYER and PC SETTINGS as lines of the game's own menus: on the title page and in Options,
 * and in the pause above Quit. EXIT GAME is the last line of the title page. tk_menu_lines.h has the rules by which the cursor goes over them.
 *
 * The original title carousel and pause lists also have PC SETTINGS. SELECT on the
 * original title opens MULTIPLAYER (tk_online_layer.cpp).
 *
 *   TK_MENU_ENTRY=0 | 1   never | also while a script plays the game, whose presses are counted on
 *                         the menus of 1998 otherwise
 */
#ifndef TK_MENU_ENTRY_H
#define TK_MENU_ENTRY_H
#include "tk_menu_lines.h"

namespace tkentry {
/* What opens when the line is confirmed; seat: whose controller did it. Null takes the line away.
 * Main thread, inside the emulated machine's vertical blank. */
using Open = void (*)(int seat);
void offer(Id id, Open open);

} // namespace tkentry
#endif
