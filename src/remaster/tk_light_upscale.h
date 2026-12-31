/*
 * tk_light_upscale.h — NVIDIA DLSS / DLAA and AMD FSR for the relit picture.
 * The upscalers live in assets/upscalers/ behind tk_upscale.dll (tk_upscale.h); this is the
 * game's side of it: what the player chose, whether the card can do it, and the
 * pictures both share. Where anything is missing the light renderer goes on putting
 * its picture together itself.
 */
#ifndef TK_LIGHT_UPSCALE_H
#define TK_LIGHT_UPSCALE_H
#include <cstdint>
#include "tk_upscale.h"

namespace tkup {

struct Choice { int kind = 0, quality = TK_UP_QUALITY; };      /* kind: 0 none, TK_UP_DLSS (native: DLAA), TK_UP_FSR */
/* How much smaller than the window the world is drawn. */
constexpr float kRatio[] = {1.f, 1.5f, 1.7f, 2.f, 3.f};
/* Jitter places before they repeat: eight for every pixel of the window. */
constexpr int turns(int quality) { const float a = 8 * kRatio[quality] * kRatio[quality]; const int n = (int)a + ((float)(int)a < a); return n < 32 ? 32 : n; }

struct State {
    bool known = false;                      /* the card has been asked: the next four hold */
    bool dlss = false, fsr = false;
    char dlss_why[TK_UP_TEXT] = "", fsr_why[TK_UP_TEXT] = "";
    bool on = false, starting = false;       /* at work; on its way */
    char name[64] = "", why[TK_UP_TEXT] = "";      /* what is at work; why the player's choice is not */
    int in_w = 0, in_h = 0, out_w = 0, out_h = 0;
};
/* Any thread. The first call that asks sends someone to look, and returns at once. */
State state(bool ask);
void choose(const Choice &c);
/* More pictures of the same scene are needed before this one is as it will be: an upscaler is starting, or
 * collects. Asked while the game stands still, where nothing else would draw them. */
bool unsettled();

/* Render thread only. */
/* The choice, if it can still come to something at this window size; else kind 0. */
Choice wanted(int out_w, int out_h);
/* The player's choice, drawn this many modes smaller: for a card that cannot keep up. 0: as chosen, and so again with every new choice. */
void ease(int steps);
int eased();
/* True when the pictures below can be drawn into. Starts, changes and ends the upscaler in the background as needed. */
bool ready(void *(*proc)(const char *), const Choice &c, int in_w, int in_h, int out_w, int out_h, double now, bool wait);
unsigned picture(int i);                     /* TK_UP_COLOUR.. as OpenGL textures, top-down */
/* After the three were drawn: the fourth is there when OpenGL gets to it. */
bool run(const float jitter[2], float dt, float fov_y, bool reset);
void idle();                                 /* nothing is wanted: let go */
void release(bool lost);                     /* the OpenGL context goes */

} // namespace tkup
#endif /* TK_LIGHT_UPSCALE_H */
