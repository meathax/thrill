/* The front end's fire, read from the display lists of SLUS_007.52.
 *
 * The 1998 menus burn: a strip of flames along the lower edge of the title and the
 * main menu, and a curtain that sweeps from the bottom to the top whenever one
 * screen gives way to the next. With the remastered look on, those sprites (fifteen
 * frames of 128x44) leave no picture; tk_menu_render.cpp burns simulated gas over
 * the whole width instead. The game's own timing is untouched.
 *
 * The pause of GAME.EXE draws a see-through box over the standing picture and its words
 * on top. The box becomes black, so that the words can be lifted off the page and put
 * on an iron plate. Its loading picture goes on the pages past the flip that numbers
 * them (tk_frame_tag.h): from there on they hold no fight.
 */
#ifndef TK_MENU_LIVE_H
#define TK_MENU_LIVE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct TkMenuFire {
    int idle;                  /* flames along the lower edge */
    int wipe;                  /* a page burns away */
    int room;                  /* the machine room or a character select stands behind the text */
    float line;                /* from this row down the next page shows; may lie beyond either end */
    int lines;                 /* rows of the screen */
    float light[3];            /* the game's colour factor on its flames */
} TkMenuFire;
void tk_menu_on_list(const TkMenuFire *f);  /* emulation thread: the front end's next list */
void tk_menu_on_vblank(uint32_t count);    /* emulation thread: game time, in 1/60 s */
void tk_menu_leave(void);                   /* emulation thread: the front end is not running */
void tk_menu_set_wanted(int on);            /* any thread: the player's choice */
int  tk_menu_wanted(void);
void tk_menu_set_ready(int on);             /* render thread: flames and shaders are there */
void tk_menu_set_plate(int on);             /* render thread: the pause's plate is there, too */
int  tk_menu_forged(void);                  /* the game's own fire leaves no picture */
#ifdef __cplusplus
}
namespace tkmenu {
struct State {
    bool on = false;           /* the front end is running */
    TkMenuFire fire = {};
    uint32_t serial = 0;       /* counts lists */
    uint32_t vblank = 0;       /* game time, 1/60 s */
};
State state();                 /* any thread */
/* 1 when the picture of this number (tk_frame_tag.h) is the pause; the rows of its text, of 480, from the middle. */
bool pause(uint32_t flip, float &top, float &bottom);
} // namespace tkmenu
#endif
#endif /* TK_MENU_LIVE_H */
