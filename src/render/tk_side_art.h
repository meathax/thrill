/* The art beside the front end's 4:3 pages (assets/widescreen_menus/<name>_wings.png), read and brought
 * to the size the window shows it in on a thread of its own, so that no page waits for a file.
 *
 * A file is W x H for a page H high: both joins meet in its middle, W/2 - 2 columns lie on either side and
 * the outermost one twice more. What is handed out has the same form with H the page's height in the
 * window and only as many columns as the window has room for; the present pass shows it texel for pixel.
 */
#ifndef TK_SIDE_ART_H
#define TK_SIDE_ART_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct TkSideArt {
    const uint8_t *rgba;                /* w x h x 4, valid until the same one is asked for again */
    int w, h;
    uint64_t serial;                    /* another picture: another number, never 0 */
} TkSideArt;
/* All from one thread. */
void tk_side_art_file(int id, const char *path, int mirrored);      /* 0..15; NULL: there is none */
/* Pixels beside the page and its height in the window; 0, 0 (the default): as the files are. across x down: the page's own
 * texels, while it is shown in the pictures of 1998 (the art is then as coarse, and smooth between them if the page is);
 * 0, 0: it is as fine as the window. */
void tk_side_art_room(int side_w, int page_h, int across, int down, int smooth);
int  tk_side_art_get(int id, TkSideArt *out);                       /* 0: there is none. Waits only for the first version of it */
#ifdef __cplusplus
}
#include <vector>
namespace tksideart {
/* The resampling alone. False: the picture is no such art. */
bool fit(const uint8_t *rgba, int w, int h, bool mirrored, int side_w, int page_h, int across, int down, bool smooth,
         std::vector<uint8_t> &out, int &out_w, int &out_h);
}
#endif
#endif
