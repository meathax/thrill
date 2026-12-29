/* The MULTIPLAYER menu on the screen: takes the view tk_online_menu.h made, chooses words and
 * buttons, has tk_online_pages.h draw them. */
#ifndef TK_ONLINE_RENDER_H
#define TK_ONLINE_RENDER_H
#include <vector>

#include "../ui/tk_online_menu.h"
#include "tk_kit.h"

namespace tkonline {
/* Between begin() and end(), or after rehearse(). in: 0 not there yet .. 1; backdrop: draw the dark over the page behind. */
void paint(tkkit::Kit &k, const View &v, float dt, float in, bool backdrop = true);
void paint_forget();                             /* the next one is a new start: nothing slides in from where it was */
}
#endif
