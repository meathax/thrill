/* The MULTIPLAYER menu in the running game: it opens from the title page's line, gets the
 * controllers and the keyboard instead of the game, is heard, and is drawn over the game's picture,
 * below PC SETTINGS. While a match runs, only what the connection has to say is left of it.
 *
 * The game behind goes on, with nothing pressed: its music plays, and the page behind stays where it
 * is (a button that does nothing there keeps the game from starting its demonstration).
 *
 *   debug command   mod_cmd name=tk_online args=open | close | KEY | type TEXT | state
 *                   KEY: up down left right accept back erase copy done
 */
#ifndef TK_ONLINE_LAYER_H
#define TK_ONLINE_LAYER_H
#include <cstdint>

#include "tk_online.h"

namespace tkkit { class Kit; }
namespace tkonline {
/* ---- main thread */
/* What the pages act on, for as long as the program runs. With it the title page gets its line. */
void use(Net *net);
void open(int seat = 0);
bool is_open();
void moved();                                    /* the sound of a step that the game does not hear of */
bool pads(uint16_t words[4]);                    /* 0: pressed. True: they were for the menu, and nothing is left in them */
bool event(const void *sdl_event);               /* true: it was for the menu */
void tick();                                     /* every picture, also while the game stands still or waits */

/* ---- any thread */
float front();                                   /* 0: the page of the game is to be seen .. 1: this menu stands in front of it */
bool shows();                                    /* there is something to draw */

/* ---- render thread, between begin() and end() */
void draw(tkkit::Kit &k, double now);
}
#endif
