#ifndef PSX_TITLE_FIRE_H
#define PSX_TITLE_FIRE_H

#include <stdint.h>

/* SLUS-00752 leaves a 16-line overscan margin on its stationary fire.
 * Adjust only the outer endpoints of those two half-width quads. The moving
 * curtain has a shared boundary with the wipe clip and must keep its timing.
 * Both the renderer and the side-panel OT observer use display coordinates. */
static inline void psx_title_fire_edges(uint32_t opcode, uint32_t clut, uint32_t page,
                                        const int32_t x[4], int32_t y[4]) {
    if (opcode != 0x2e || clut != 0x7830 || (page & 0x1fc) != 0xac ||
        x[0] != x[2] || x[1] != x[3] || y[0] != y[1] || y[2] != y[3])
        return;
    int32_t left = x[0] < x[1] ? x[0] : x[1];
    int32_t right = x[0] < x[1] ? x[1] : x[0];
    if ((left != 0 && left != 256) || right - left != 256) return;
    int top = y[0] < y[2] ? 0 : 2;
    int bottom = 2 - top;
    if (y[top] == 244 && y[bottom] == 464)
        y[bottom] = y[bottom + 1] = 480;
    else if (y[top] == 16 && y[bottom] == 236)
        y[top] = y[top + 1] = 0;
}

#endif
