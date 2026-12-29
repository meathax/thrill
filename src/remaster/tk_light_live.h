/*
 * tk_light_live.h — hands the drawn 3D scene to the path traced lighting.
 *
 * The emulation thread seals one immutable LightFrame per drawn VRAM page:
 * camera, arena mesh and posed fighters, all in world metres. Read only.
 */
#ifndef TK_LIGHT_LIVE_H
#define TK_LIGHT_LIVE_H

#include <stdint.h>
#ifdef __cplusplus
#include "tk_gore_sim.h"

#include <array>
#include <memory>
#include <vector>

namespace tklight {
using tkgore::V3; using tkgore::Pose; using tkgore::kParts; using tkgore::kSlots;

struct MeshVert { V3 p; float u, v; uint8_t rgb[4]; };      /* page texels, 128 = neutral */
struct MeshTri { uint16_t tpage, clut; uint8_t part, textured, semi, pad; };
struct Mesh {
    uint32_t serial = 0;
    int parts = 0;
    int who = -1, costume = 0;                               /* a fighter: 0..10 as the game counts, 0..3 */
    std::array<int8_t, kParts> up = nothing();               /* a fighter: the part each part hangs on, -1 none */
    static constexpr std::array<int8_t, kParts> nothing() { std::array<int8_t, kParts> a{}; for (int8_t &x : a) x = -1; return a; }
    std::vector<MeshVert> verts;                             /* three per triangle  */
    std::vector<MeshTri> tris;
    std::vector<uint8_t> soft;                               /* per corner its place in Actor::bend, 255 none; empty: nothing bends */
};
struct Actor {
    bool live = false;
    uint32_t hidden = 0;                                     /* the game's part mask */
    std::shared_ptr<const Mesh> mesh;                        /* part-local metres    */
    Pose pose[kParts];
    /* Marukka's wings have no joint that turns: the game moves the 13 corners of parts 15 and 16. Metres in the part. */
    V3 bend[26]; bool bent = false;
};
/* A fighter has earned the kill move. The game stops the fight for 336 ticks and flies round him alone, he burns with
 * it from tick 161 on; then the fight goes on and he may strike, until the kill starts or he loses it. */
struct Rite {
    enum : uint8_t { None, Earning, Armed, Killing };
    uint8_t is = None; int8_t slot = -1;
    int16_t tick = 0;                                        /* of the moment, or of the kill                 */
    bool brief = false;                                      /* a short kill, while more than two are left: 150 ticks, and the fight goes on meanwhile */
    int16_t move_id = -1, move_frame = -1;                    /* pose clock, distinct from power-up time */
    int16_t since = 0;                                       /* Armed, Killing: ticks since the moment ended  */
    V3 at{0, 0, 0};                                          /* the floor where he earned it                  */
};
struct LightFrame {
    uint64_t serial = 0;
    uint32_t flip = 0;                                       /* tk_frame_tag.h      */
    int32_t tick = 0;
    int page = 0, stage = 0;
    float view[9] = {}, view_t[3] = {}, h = 450;             /* as tkgore::Frame     */
    std::shared_ptr<const Mesh> arena;                       /* world metres         */
    uint64_t arena_hidden = 0;                               /* parts the camera does not see; light still does */
    Actor actor[kSlots];
    Rite rite;
};
std::shared_ptr<const LightFrame> light_frame(uint32_t flip); /* null = no 3D scene  */
} // namespace tklight

extern "C" {
#endif
void tk_light_live_on_mesh_master(uint32_t model);
void tk_light_live_on_flip(void);
void tk_light_live_set_wanted(int on);
int  tk_light_live_wanted(void);
#ifdef __cplusplus
}
#endif
#endif /* TK_LIGHT_LIVE_H */
