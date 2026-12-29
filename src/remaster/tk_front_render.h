/* The front end's pages at window resolution: takes what tk_front_live.h read, chooses backdrop,
 * words, pictures and buttons, and has tk_front_pages.h draw them. tk_menu_render.cpp says where to
 * and burns one page away for the next. Render thread. */
#ifndef TK_FRONT_RENDER_H
#define TK_FRONT_RENDER_H
#include <string>
#include <vector>

#include "../title/psx_title_gore.h"
#include "../ui/tk_menu_lines.h"
#include "tk_front_live.h"
#include "tk_kit.h"

namespace tkfront {
struct Canvas {
    unsigned fbo = 0; int w = 0, h = 0;          /* all of it is painted; alpha: what stands in front of the fire */
    PsxTitleGoreProc proc = nullptr;
    double now = 0; float dt = 0;
    float fire = 0;                              /* flames along the lower edge, 0..1 */
    float bright = 1, gamma = 1;
    float words = 1;                             /* 0: only its backdrop, while another menu stands in front */
};
/* Once a picture, also outside the front end: reads and prepares art, a little at a time. `s` may be
 * null. True when the page of `s` can be painted in full. */
bool prepare(const Canvas &c, const Snapshot *s);
/* Clean, top-row-first backdrop for the compositor. Zero on a black page or during resizing. */
unsigned backdrop(int sid, int w, int h);
/* False: not a page of ours, nothing was painted. pressed: its chosen row has just been confirmed. */
bool paint(const Canvas &c, const Snapshot &s, const tkentry::View &own = {}, bool pressed = false);
void release(bool lost);
/* Words the game shows and the new page does not, for the test: numbers of sprites. */
std::vector<int> unsaid(const Snapshot &s);
std::vector<tkkit::Kit::Line> rehearse(const Snapshot &s, int w, int h, const tkentry::View &own = {});      /* what the page writes and where, without a window: for tests */
} // namespace tkfront
#endif
