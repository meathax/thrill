#ifndef PSX_TITLE_LIGHTING_H
#define PSX_TITLE_LIGHTING_H

#include "psx_title_gore.h"

/* Render-thread bridge for the two alternating 512x240 gameplay surfaces. */
#ifdef __cplusplus
extern "C" {
#endif

/* --- path traced picture (OpenGL 4.3, src/remaster/tk_light_render.cpp) ---- */
/* Same rectangle, textures and callbacks as the gore pass. */
typedef PsxTitleGoreDraw PsxTitleLightDraw;
/* 1 while depth and precise positions are needed for it. */
int  psx_title_light_wanted(void);
/* 1 when this present can be path traced: context, page and scene are there. */
int  psx_title_light_begin(const PsxTitleLightDraw *d);
/* 1 when the window rect now holds the finished picture. */
int  psx_title_light_draw(const PsxTitleLightDraw *d);
void psx_title_light_release(int lost);

/* --- screen-space chain, the fallback on older contexts --------------------- */
/* A repeated present may reuse the current upload. Zero rows invalidate it. */
enum { TK_LIGHT_ROW = 512, TK_LIGHT_ROWS = 56, TK_LIGHT_REPEAT = -1 };
typedef struct {
    const float *texels;
    int rows, fighter_end, scene_end;
} TkLightScene;

void psx_title_light_triangle(int page, int fighter, const float x[3],
                              const float y[3], const float sz[3]);
TkLightScene psx_title_light_present(int page, float focal);
void psx_title_light_clear(int page);

#ifdef __cplusplus
}
#endif
#endif
