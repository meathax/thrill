#ifndef PSX_TITLE_GORE_H
#define PSX_TITLE_GORE_H
/* Ultra Gore bridge between the GL post-effect executor (context owner) and
 * src/remaster/tk_gore_render.cpp. Plain C, values only. */
#ifdef __cplusplus
extern "C" {
#endif

typedef void *(*PsxTitleGoreProc)(const char *name);
typedef struct PsxTitleGoreDraw {
    int page, width;            /* displayed VRAM page and span in guest px     */
    int x, y, w, h;             /* window rect, GL origin                       */
    unsigned scene_tex;         /* copy of that rect, RGBA8, linear filter      */
    unsigned mask_tex;          /* R8, 1 where the scene was drawn last, 0 where
                                   flat 2D or nothing was. 0 = not known.     */
    unsigned depth_tex;         /* view depth sz per window px, 0 = 2D or empty */
    unsigned seen_tex;          /* depth with -1 on every flat panel, from the pass
                                   that drew behind the set. 0 = nobody did    */
    int lit;                    /* 1: a screen-space chain relights this image.
                                   2: the path traced picture shades the gore
                                   itself, prepare surfaces only               */
    int relit;                  /* the default look's chain runs on this image next
                                   and reads the same mask and depth          */
    double now;                 /* host seconds                                 */
    unsigned tag;               /* the game frame this present shows, see below */
    int hold;                   /* the next pass takes psx_title_gore_picture() and
                                   covers the window: do not draw it there    */
    int own_depth;              /* an in-between picture came with its own depth and
                                   marks, as good as a game frame's            */
    float between;              /* < 0: that game frame. 0..1: an in-between picture
                                   the title built, which knows its two frames;
                                   depth_tex is then only the last frame's HUD mask */
    PsxTitleGoreProc proc;
    void (*bind_window)(void);  /* binds the presented framebuffer              */
} PsxTitleGoreDraw;

/* Emulation thread, when a present of the page at display_y is queued: the
 * number of the game frame that page holds, 0 when there is none. */
unsigned psx_title_present_tag(int display_y);
/* The finished picture is in the bound framebuffer; test runs save it. */
void psx_title_picture_done(int x, int y, int w, int h, float between, double now);
/* 1 while the title's screen-space chain lights the picture. */
int  psx_title_relights(void);
/* 1 while depth, PGXP precision and the pass are needed. */
int  psx_title_gore_wanted(void);
/* Once a picture: builds the shaders ahead of the first fight, a few at a time. */
void psx_title_gore_prepare(PsxTitleGoreProc proc);
/* 1 when the window rect was changed. Restores buffers, textures and program. */
int  psx_title_gore_draw(const PsxTitleGoreDraw *d);
/* The rect with the gore in it, RGBA8, linear filter. 0 = nothing was drawn. */
unsigned psx_title_gore_picture(void);
/* Puts that picture into the window after all. */
void psx_title_gore_show(const PsxTitleGoreDraw *d);
/* RGBA8 window-sized: share already lit, wetness, roughness, coverage. 0 = none. */
unsigned psx_title_gore_material(void);
/* The context is gone (lost != 0) or the pass is no longer wanted. */
void psx_title_gore_release(int lost);

#ifdef __cplusplus
}
#endif
#endif
