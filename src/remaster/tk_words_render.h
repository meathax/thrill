/* The words of a fight at window resolution: Round, Begin, Win, pause, practice, Continue, loading.
 * Takes what tk_words_live.h read, chooses words and buttons, has tk_words_pages.h draw them over the
 * finished picture and its HUD. Render thread. */
#ifndef TK_WORDS_RENDER_H
#define TK_WORDS_RENDER_H
#include "../title/psx_title_screen.h"
#include "../ui/tk_menu_lines.h"
#include "tk_kit.h"
#include "tk_words_live.h"
namespace tkwords {
void draw(const PsxTitleScreenDraw &d);
/* One picture of f, null: what is still leaving. behind: seconds of game time since it. own: our lines in its
 * pause; front: 0 while another menu stands in front of that. False: nothing was drawn. */
bool paint(tkkit::Kit &k, const tkkit::Target &t, const Frame *f, double behind, float shown = 1, const tkentry::View &own = {}, float front = 1);
std::vector<tkkit::Kit::Line> rehearse(const Frame &f, int w, int h, const tkentry::View &own = {});        /* what stands where, without a window: for tests */
bool live();                                     /* moves by itself: draw again without a new picture of the game */
void release(bool lost);
}
#endif
