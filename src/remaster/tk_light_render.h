/*
 * tk_light_render.h — settings and report of the relit picture: path traced, or the
 * same room with shorter paths when Path Tracing is off.
 * tk_light_render.cpp owns the OpenGL side; it is reached through
 * src/title/psx_title_lighting.h on the render thread.
 */
#ifndef TK_LIGHT_RENDER_H
#define TK_LIGHT_RENDER_H

#include <cstdint>
#include "../title/psx_title_gore.h"

namespace tklight {

struct Look {                                /* the player's own choices, any thread */
    bool traced = true;                      /* false: one lamp ray, short bounces, light probes for the rest */
    float reach = 1.4f;                      /* metres a bounce looks for something near when not traced */
    int reflect = 2;                         /* not traced: 0 none 1 wet things 2 all polished ones */
    float bloom = .4f, sharpen = .35f;       /* 0..1                                 */
    int fog = 2;                             /* 0 off 1 subtle 2 atmospheric         */
    int tonemap = 0;                         /* 0 filmic 1 neutral 2 noir 3 vivid    */
    int crt = 0; float crt_strength = 0;     /* 0 off 1 scanlines 2 aperture         */
    bool calm = false;                       /* reduce flashes: lamps burn steadily  */
    float finisher = 0;                      /* 0..1, a kill move is running         */
    float brightness = 1, gamma = 1;         /* already in the picture we receive    */
};
void set_look(const Look &l);

struct LightReport {
    bool ready = false;                      /* context and shaders are fine         */
    bool drawn = false;                      /* the last picture was ours            */
    char reason[96] = "";
    int world_w = 0, world_h = 0;            /* what is drawn; the steady picture puts the window's size together from several of them */
    int trace_w = 0, trace_h = 0;
    uint64_t frames = 0;
    float gpu_ms = 0, cpu_ms = 0, last_ms = 0;      /* last_ms: the newest picture the card's clock has read, the others run smooth */
    float budget_ms = 0;                     /* what one picture may take; the ray count follows */
    uint64_t sample = 0; // unique completed GPU interval
    struct Stage { const char *name; float ms, least, cpu, last; } stage[32] = {};      /* what each pass takes on the card and on the processor, in the order they run */
    int stages = 0;
    int textures = 0, maps = 0;              /* on the GPU                           */
    int triangles = 0;
};
LightReport report();
/* render thread, between psx_title_light_begin() and psx_title_light_draw(): what is drawn for the picture beforehand takes the
 * world's size, what the console drew at that size, and the same shift, in parts of the screen. */
void inner(PsxTitleGoreDraw &d);
void next_shift(float o[2]);

} // namespace tklight
#endif /* TK_LIGHT_RENDER_H */
