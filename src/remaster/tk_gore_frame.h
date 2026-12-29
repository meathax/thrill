/*
 * tk_gore_frame.h — what the Ultra Gore owner publishes to the renderer.
 *
 * The emulation thread seals one immutable Frame per drawn game frame and VRAM
 * page. The GL owner pins the frame for the page on screen. Values only: no
 * pointer into guest RAM or into the mutable simulation survives sealing.
 *
 * World frame: metres, right-handed, Y up. guest = (x, -y, -z) * 512.
 */
#ifndef TK_GORE_FRAME_H
#define TK_GORE_FRAME_H

#include "tk_gore_sim.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace tkgore {

constexpr float kUnitsPerMetre = 512.f;

struct ArenaVert { float p[3]; float n[3]; float atlas[2]; float film[2]; float mat; float open; float part; };      /* open 1: bars or a fence, its clear texels are gaps */
struct ArenaMesh {
    uint32_t serial = 0;
    int stage = -1;
    std::vector<ArenaVert> verts;      /* triangle list, front faces out     */
    float atlas_scale = 1;             /* atlas pixels per metre             */
    int film_w = 0, film_h = 0;        /* packed simulation cells            */
    std::vector<int> film_x, film_y;   /* per chart                          */
    std::vector<Chart> charts;         /* placement only, cells stay empty   */
};

/* Where a line from the middle of a part's box leaves it. */
inline V3 skin_at(const PartShape &s, V3 d) {
    const V3 m = (s.lo + s.hi) * .5f, h = (s.hi - s.lo) * .5f;
    float t = 1e9f;
    if (std::fabs(d.x) > 1e-4f) t = std::min(t, h.x / std::fabs(d.x));
    if (std::fabs(d.y) > 1e-4f) t = std::min(t, h.y / std::fabs(d.y));
    if (std::fabs(d.z) > 1e-4f) t = std::min(t, h.z / std::fabs(d.z));
    return m + d * (t < 1e8f ? t : 0.f);
}

struct SkinVert { float p[3]; float n[3]; float part; float soft = -1; };      /* soft: the corner of a wing it is, see FighterView::bend */
struct SkinMesh {
    uint32_t serial = 0;
    int parts = 0;
    std::vector<SkinVert> verts;       /* part-local metres                  */
    PartShape shape[kParts];
};

struct FighterView {
    bool live = false;
    uint32_t generation = 0;
    uint32_t hidden = 0;               /* the game's own part mask           */
    uint32_t unsure = 0;               /* bits of it that only a guess has changed: nothing is torn off for them */
    std::shared_ptr<const SkinMesh> mesh;
    Pose pose[kParts];
    float coat[kParts] = {};           /* ml carried now, drives gloss       */
    float bath = 0, bath_wet = 0;      /* 0..1 how much of him the blood of a kill covers, and how fresh it is */
    int who = -1;                      /* the game's character number        */
    /* Marukka's wings have no joint that turns: the game moves the 13 corners of parts 15 and 16. Metres in the part; the mesh keeps how they stood at first, the marks go by that. */
    V3 bend[26]; bool bent = false;
    float burn = 0;                    /* 1: fire has charred all of the skin */
};

struct FilmPatch {
    int x = 0, y = 0, w = 0, h = 0;
    std::vector<float> rg;              /* ml wet, ml dry                    */
    std::vector<float> velocity;        /* m/s along chart u,v or empty when still */
};

// In-between pictures need the camera and fighters, plus the small puff list
// for depth sorting. The renderer keeps the sealed endpoint alive for liquid.
struct FrameView {
    uint64_t serial = 0;
    uint32_t flip = 0;                  /* tk_frame_tag.h                     */
    int32_t tick = 0;
    int page = 0;
    float view[9] = {}, view_t[3] = {}; /* row-major world to view, metres    */
    float h = 450;                      /* sx = 256 + h X/Z, sy = 120 + h Y/Z */
    uint32_t epoch = 0;                 /* marks were reset when this changes */
    uint32_t round = 0;                 /* same epoch, another number: the next round of the match. Its ticks start anew, what lies in the arena stays */
    uint64_t paint_serial = 0;
    std::shared_ptr<const ArenaMesh> arena;
    uint64_t arena_hidden = 0;          /* parts of the set the game leaves out: they stand in front of the fight */
    FighterView fighter[kSlots];
    std::vector<Puff> puffs;
    int pressure = 0;                   /* Sim::pressure() when sealed        */
    int events = 0;                     /* commits sealed with this frame     */
    int finisher = -1;                  /* victim slot of a running kill move */
};

struct Frame : FrameView {
    std::vector<Drop> drops;            /* live ones only                     */
    std::vector<int32_t> links;         /* index into drops or -1             */
    std::vector<FilmPatch> film;
};

struct RendererReport {
    bool ready = false, compute = false;
    char reason[96] = "";
    uint64_t draws = 0, dispatches = 0, frames = 0;
    uint32_t drops_drawn = 0, fine_live = 0, stamps = 0;
    float gpu_ms = 0, cpu_ms = 0;       /* smoothed                          */
    float gpu_last = 0;                 /* newest finished GPU sample        */
    uint32_t pieces = 0, ropes = 0, stumps = 0, wounds = 0; bool models = false;   /* what lies about, and whether its models are loaded */
    float gpu_stage[7] = {};            /* that sample: textures, droplets, surfaces, spray, mist, composite, copy */
    uint64_t gpu_samples = 0;
    int32_t gpu_tick = 0;
    uint64_t bytes = 0;
};

/* GL owner side. */
bool live_chosen();                                    /* saved Ultra, Remaster: worth building the shaders */
bool live_wanted();                                    /* saved Ultra, Remaster, guest BLOOD on */
std::shared_ptr<const Frame> live_frame(uint32_t flip); /* null = nothing to draw                */
/* Marks numbered (from, to] of `epoch`. False = too old, replay everything
 * that is returned after clearing. */
bool live_marks(uint32_t epoch, uint64_t from, uint64_t to, std::vector<Paint> &out);
/* Commits not yet handed to the renderer, for its cosmetic droplets. A skipped
 * present loses none. */
void live_take_events(uint32_t flip, std::vector<Event> &out);  /* up to that frame */
void live_report(const RendererReport &r);

} // namespace tkgore
#endif /* TK_GORE_FRAME_H */
