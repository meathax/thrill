/* PC SETTINGS as it is drawn: a model of tk_menu_view.h, put down with the shared pen.
 * The game reaches it through tk_menu_view_set_renderer(); the lab and the layout test call it here.
 */
#ifndef TK_MENU_PAINT_H
#define TK_MENU_PAINT_H
#include <vector>

#include "../remaster/tk_kit.h"
#include "tk_menu_view.h"

namespace tkmenu {
/* Something the pointer can be on, in the kit's units of the window; the last one that contains it counts. */
struct Spot { tkkit::Box at; Hit hit = Hit::None; int row = 0, option = 0; };
/* Between begin() and end(), or after rehearse(). now: tk_menu_view_now(). Remembers what moves from call to call. */
void paint(tkkit::Kit &k, const Model &m, double now);
void paint_forget();                             /* the next picture starts afresh */
const std::vector<Spot> &paint_spots();          /* of the last picture */
Spot paint_spot(float x, float y, float *fraction);          /* what is there; fraction: along a slider */
}
#endif
