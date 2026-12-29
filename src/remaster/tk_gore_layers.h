/*
 * tk_gore_layers.h — what the gore pass drew before its composite, for the path
 * traced picture that lights it. GL names on the same context, valid until the
 * next gore draw. World frame and depth as everywhere in tk_gore_frame.h.
 */
#ifndef TK_GORE_LAYERS_H
#define TK_GORE_LAYERS_H

#include "tk_gore_frame.h"

namespace tkgore {
class Guts;
struct GoreLayers {
    bool any = false;                /* something was drawn, look at the rest       */
    bool pieces = false;             /* solids, or an opening on a fighter          */
    int w = 0, h = 0;
    unsigned normal = 0;             /* world normal, a 1 where a surface is        */
    unsigned surface = 0;            /* a > .5: thickness/1.6 or (pieces) occlusion, wetness, roughness; a from 1 down to .55 as it glows */
    unsigned flesh = 0;              /* screen encoded colour, a: how much of it    */
    unsigned solid = 0;              /* view depth in metres: positive piece, negative skin, zero set */
    unsigned moved = 0;              /* uv this spot moved since the last picture   */
    unsigned fluid = 0, fluid_n = 0; /* mm, cover, (depth - near) * w, w | normal.xy * w */
    unsigned mist = 0;               /* 4 x 2 tiles: all of it, steam or (< 0) smoke */
    float near_ = 1, range[2] = {0, 1};
    bool airborne = false, misty = false;
    float lens[4] = {};              /* strength, seconds, seed, share of the drops */
    float fire[4] = {};              /* middle of a burning body, how far it is     */
    const Guts *guts = nullptr;
    const Frame *frame = nullptr;    /* the poses this picture shows                */
    float alpha = 1;
};
/* Null when the pass did not run for this picture. */
const GoreLayers *gore_layers();
} // namespace tkgore
#endif /* TK_GORE_LAYERS_H */
