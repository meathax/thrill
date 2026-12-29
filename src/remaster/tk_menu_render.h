/* The front end's fire at window resolution; called by the title's layer over the
 * finished picture (psx_title_screen.h, tk_hud_render.cpp). */
#ifndef TK_MENU_RENDER_H
#define TK_MENU_RENDER_H
#include "../title/psx_title_screen.h"
namespace tkmenu {
bool wanted();
bool live();                                   /* burns: repeated game frames are drawn again */
void draw(const PsxTitleScreenDraw &d);
void release(bool lost);
} // namespace tkmenu
#endif
