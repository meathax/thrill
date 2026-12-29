#ifndef PSX_TITLE_SCREEN_H
#define PSX_TITLE_SCREEN_H
/* The title's own layer over the finished picture, at window resolution, on game
 * frames and in-between pictures alike (src/remaster/tk_hud_render.cpp). */
#include "psx_title_gore.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct PsxTitleScreenDraw {
    int x, y, w, h;             /* the picture in the window, GL origin          */
    int px, py, pw, ph;         /* the game's own screen in it, between the side panels */
    unsigned page_tex, behind_tex;  /* that screen in the emulated frame buffer, and the same without
                                     * what was drawn after the first hidden sprite; 0 = not known */
    float page[4], behind[4];   /* their rectangles, u0 v0 u1 v1, the screen's top first */
    int lines;                  /* its height in game pixels */
    unsigned tag;               /* as in PsxTitleGoreDraw */
    float between;
    double now;                 /* host seconds */
    PsxTitleGoreProc proc;
    void (*bind_window)(void);
} PsxTitleScreenDraw;
/* 1 while the pass is needed. */
int  psx_title_screen_wanted(void);
/* 1 while the layer moves by itself: a repeated game frame is drawn again. */
int  psx_title_screen_live(void);
/* Restores buffers, textures, blending and program. */
void psx_title_screen_draw(const PsxTitleScreenDraw *d);
/* The same for a film frame, which the game shows in 24 bits: draws a better copy of it, or nothing. */
void psx_title_film_draw(const PsxTitleScreenDraw *d, int lba);
void psx_title_screen_release(int lost);
#ifdef __cplusplus
}
#endif
#endif
