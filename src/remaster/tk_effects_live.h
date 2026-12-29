/*
 * tk_effects_live.h — the game's effect sprites (fire, sparks, lightning,
 * smoke, spit) as things in the room.
 *
 * The console draws them as small pictures that turn to the camera, added to
 * what is behind them. Two functions of the game do that, one per kind. Both
 * are watched here: place, size, colour and picture of every sprite of a frame
 * are handed to the light renderer, which burns them itself; while it does, the
 * game's own pictures are left out. Records, timers and landing stay native.
 * Its bands of light are handed over as well, and the game goes on drawing them.
 */
#ifndef TK_EFFECTS_LIVE_H
#define TK_EFFECTS_LIVE_H
#include <stdint.h>
#ifdef __cplusplus
#include "tk_gore_sim.h"

#include <memory>
#include <vector>

namespace tkfx {
using tkgore::V3;
struct Sprite {
    uint32_t rec = 0;                        /* its record in the game's memory: the same sprite has the same one */
    int16_t kind = 0, anim = 0;              /* picture (0..0x77) and its moment    */
    uint8_t flat = 0, blend = 0, plain = 0;  /* lies in the room, else faces the camera | 0 solid, 1 half, 2 added, 3 taken away, 4 a quarter added | not scaled */
    V3 at{0, 0, 0};                          /* metres                              */
    float half[2] = {};                      /* metres from the middle to an edge   */
    float turn[3] = {};                      /* radians, the game's order           */
    float rgb[3] = {1, 1, 1};                /* 1 = the picture as it is            */
};
/* What a picture stands for. Whatever is None stays the game's own: blood and gore belong to
 * tk_gore_*, a torch's flame (pictures 65 and 66 at their plain size) to the lamps of the room. */
enum class Is : uint8_t { None, Fire, Burst, Smoke, Wisp, Glow, Shock, Bolt, Ring, Blast, Link, Braid };
inline Is is(const Sprite &s) {
    switch (s.kind) {
    case 0:  return Is::Burst;               /* sparks of a blow, 15 pictures       */
    case 1: case 2: return Is::Blast;        /* a cloud that shoots out: taken away, then added */
    case 7:  return Is::Shock;               /* a light that flickers in size       */
    case 36: return Is::Link;                /* two links of a steel chain          */
    case 37: case 38: return Is::Braid;      /* a piece of a plait: black, red      */
    case 65: return s.plain ? Is::None : Is::Fire;
    case 67: case 70: return Is::Smoke;      /* black when taken away, white when added */
    case 71: return s.blend == 2 ? Is::Wisp : Is::None;      /* what still glows in the smoke */
    case 72: case 74: return Is::Bolt;       /* lightning, red and blue             */
    case 75: return Is::Glow;                /* where the lightning ends            */
    case 76: return Is::Ring;
    default: return Is::None;
    }
}
/* A band of light: behind a fast limb, or a red beam that comes down on the winner. One routine of the
 * game draws them all, four corners in the room (0 1 across, 0 2 along), added to what is behind them. */
struct Band { V3 at[4]; uint8_t rgb[4][3] = {}; };
struct Frame { uint32_t flip = 0; std::vector<Sprite> sprites; std::vector<Band> bands; };
std::shared_ptr<const Frame> frame(uint32_t flip);      /* null: none on that picture */
void set_drawn(uint32_t flip);               /* render thread: picture FLIP shows them */
bool drawn();
/* The VRAM cell of each picture: x and w in words. All sprites of one picture draw out of it,
 * whatever their moment is, for the game loads that moment into it. */
struct Cell { short x = 0, y = 0, w = 0, h = 0; };
/* Whose cells may be hidden while SPRITES are drawn: of every picture that is ours to draw, but
 * none that one of the others on the same list draws out of. At most MOST, in the order of the
 * pictures; returns how many. */
int hidden_cells(const std::vector<Sprite> &sprites, const Cell *cells, int pictures, Cell *out, int most);
} // namespace tkfx
extern "C" {
#endif
void tk_effects_live_on_flip(void);          /* emulation thread, scene complete    */
void tk_effects_live_on_kick(void);          /* emulation thread, its list goes out */
#ifdef __cplusplus
}
#endif
#endif /* TK_EFFECTS_LIVE_H */
