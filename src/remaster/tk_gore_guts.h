/*
 * tk_gore_guts.h — the solid half of Ultra Gore: torn flesh, organs, loops of
 * gut, sinew, bones, teeth, open stumps, wounds that stay open.
 *
 * Cosmetic only. It reads sealed frames and the events that already released
 * blood, and it is never read back: not by the game, not by Sim, which stays
 * liquid only and keeps its own books. Seeded by the event, advanced once per
 * combat tick, so a replay tears the same pieces loose. Same world frame as
 * tk_gore_frame.h.
 */
#ifndef TK_GORE_GUTS_H
#define TK_GORE_GUTS_H

#include "tk_gore_events.h"
#include "tk_gore_frame.h"
#include "tk_gore_props.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace tkgore {

constexpr int kMaxChunks = 1000, kMaxRopes = 128, kRopeNodes = 48, kMaxStumps = 48, kMaxWounds = 320;
constexpr int kShortRope = 14;        /* most are strips no longer than this: they are drawn apart, with fewer corners */

struct Quat { float x = 0, y = 0, z = 0, w = 1; };
V3 turn(const Quat &q, V3 v);

struct Chunk {
    uint32_t uid = 0;                  /* 0 = free                           */
    Prop prop = Prop::scrap_a;
    Meat kind = Meat::Muscle;
    float scale = 1;
    V3 p, prev, v, w;                  /* centre, last tick's, velocity, spin */
    Quat q, prev_q;
    V3 half;                           /* half extents in metres             */
    float squash = 0, squash_v = 0, prev_squash = 0;   /* wobble along the vertical */
    float slid = 0, age = 0;
    uint32_t seed = 0;
    int8_t slot = -1, who = -1;        /* whose it was, and which of the eleven he is: his skin outlasts him */
    int8_t skip = 0;                   /* ticks before it may touch a body   */
    int8_t still = 0;
    int8_t seep = 0, burst = 0;        /* puddles it has bled where it lies, times it was trodden on */
    int16_t chart = -1;                /* the ground it lies on              */
    float lain = 0;                    /* seconds it has lain there          */
    float cook = 0;                    /* 0 raw .. 1 burnt to coal           */
    bool down = false, rest = false;
    int8_t on_slot = -1, on_part = -1; /* held in a hand, or stuck in him    */
    float hold = 0;                    /* seconds until it comes off         */
    bool hung = false;                 /* dangles from the end of a rope     */
    V3 at; Quat at_q;                  /* there, in the part's own space     */
    /* A spine that hangs from a head: `at` is the neck joint, `tip` the end of the spine that sits there, `root` the part it is pulled out of.
     * While the head is on, it is `in` there and not seen: the short kills show the blow that takes the head off several times. */
    int8_t root = -1; bool in = false;
    V3 tip, swing, prev_swing, swing_v;                /* swing: how far it lags behind the head, an axis times an angle */
};
/* Where a loop of gut or a strip of flesh still hangs on. */
struct Pin { int8_t slot = -1, part = -1; V3 local; uint32_t chunk = 0; float hold = 0; };
struct Rope {
    uint32_t uid = 0, load = 0;        /* the piece that dangles from its end */
    float curl = 1;                    /* how much of its frill it holds: none once it lies */
    float cook = 0;                    /* 0 raw .. 1 burnt to coal           */
    Meat kind = Meat::Gut;
    int n = 0, want = 0;               /* nodes out so far, and in the end   */
    V3 p[kRopeNodes], old[kRopeNodes], prev[kRopeNodes];
    float radius = .02f, seg = .05f, age = 0, slid = 0;
    V3 push;                           /* what is still inside leaves this way */
    Pin pin[2];
    uint32_t seed = 0;
    int8_t slot = -1, still = 0;
    bool rest = false;
};
/* The open end of a limb the game took off, riding on what is left. */
struct Stump { int slot = -1, part = -1, lost = -1; Prop prop = Prop::stump_arm; V3 local, axis; float radius = .06f, age = 0; uint32_t seed = 0; };
/* A heartbeat out of an open vessel, for the spray. */
struct Spurt { V3 p, dir; float power = 1; uint32_t seed = 0; };
/* A drop that left a flying or landing piece, for the cosmetic droplets. */
struct Fleck { V3 p, v; float r = .001f, life = .6f; };
/* An opening in a fighter: a Paint in part-local space whose `ml` is its depth
 * from 0 (scraped) to 1 (down to the bone). Kept, so a renderer can redraw it. */
struct Wound { Paint at; uint32_t generation = 0; };

struct GutsStats { uint32_t chunks = 0, ropes = 0, stumps = 0, wounds = 0, torn = 0, marks = 0, recycled = 0; };

class Guts {
public:
    /* New match, blood off, another arena or time moved back. */
    void reset();
    /* The next round in the same arena: what lies about stays, what hung on a fighter falls. */
    void next_round(const Frame &f);
    /* One combat tick: what these events tear loose, then motion. `f` holds the
     * poses at the end of the tick. */
    void tick(const Frame &f, const std::vector<Event> &fresh);

    const std::vector<Chunk> &chunks() const { return chunks_; }
    const std::vector<Rope> &ropes() const { return ropes_; }
    const std::vector<Stump> &stumps() const { return stumps_; }
    const std::vector<Wound> &wounds() const { return wounds_; }       /* oldest first, only grows until reset */
    uint32_t wound_epoch() const { return wound_epoch_; }              /* changes when the list starts again   */
    bool any() const;
    /* Prints left on the arena since the last call. */
    std::vector<Paint> take_marks() { std::vector<Paint> o; o.swap(marks_); return o; }
    std::vector<Spurt> take_spurts() { std::vector<Spurt> o; o.swap(spurts_); return o; }
    std::vector<Fleck> take_flecks() { std::vector<Fleck> o; o.swap(flecks_); return o; }
    GutsStats stats() const;
    uint64_t digest() const;

private:
    struct Ball { V3 c; float r = 0; };
    void tear(const Frame &f, const Event &e);
    void act(const Frame &f, const Event &e);    /* a beat of a kill's own timeline */
    void maul(const Frame &f, const Event &e);   /* what a long beating does to a body */
    void give(const Frame &f, const Event &e, int part);
    void open(const Frame &f, const Event &e);
    void artery(const Frame &f, int slot, V3 at_, V3 out, uint32_t seed, float since = 0);
    void pin(Chunk &c, const Frame &f, int slot, int part, V3 local, V3 out, float hold);
    void trail(Chunk &c, const Frame &f, int slot, float hold);      /* the spine, from the neck of his head */
    void sever(const Frame &f);
    void sear(const Frame &f);                   /* fire on what lies in it, and in a burning hand */
    Chunk &chunk(Prop what, float scale, V3 p, V3 v, uint32_t seed, int slot);
    Rope &rope(Meat k, V3 p, V3 v, int nodes, float radius, float seg, uint32_t seed, int slot);
    bool spend(int slot, Prop what, int most);   /* a body holds one heart        */
    void build_walls();
    void around(V3 p, float reach);              /* fills near_ */
    void move(Chunk &c, const Frame &f);
    void move(Rope &r, const Frame &f);
    void tear(Rope &r, int at);
    bool body(const Frame &f, V3 &p, float r, V3 &carried, int skip) const;
    void mark(int chart, V3 p, V3 dir, float radius, float mm, float stretch, PaintKind k, uint32_t seed);
    void fleck(V3 p, V3 v, float r, float life) { if (flecks_.size() < 1200) flecks_.push_back({p, v, r, life}); }

    std::vector<Chunk> chunks_ = std::vector<Chunk>((size_t)kMaxChunks);
    std::vector<Rope> ropes_ = std::vector<Rope>((size_t)kMaxRopes);
    std::vector<Stump> stumps_;
    std::vector<Wound> wounds_;
    std::vector<Paint> marks_;
    std::vector<Spurt> spurts_;
    std::vector<Fleck> flecks_;
    std::vector<int> near_;
    uint32_t hidden_[kSlots] = {}, generation_[kSlots] = {};
    uint8_t spent_[kSlots][kProps] = {};
    struct Crushed { V3 p, v; float big = 0; uint32_t seed = 0; int8_t slot = -1, who = -1; float cook = 0; };
    std::vector<Crushed> crushed_;     /* organs a foot came down on this tick */
    float hurt_[kSlots][4] = {};       /* what head, trunk, arms and legs have taken this round */
    uint8_t broken_[kSlots][4] = {};   /* how far each of them has come apart */
    Pose was_[kSlots][kParts];
    Ball ball_[kSlots][kParts] = {};
    struct Balls { alignas(16) float x[kParts + 2] = {}, y[kParts + 2] = {}, z[kParts + 2] = {}, r[kParts + 2] = {}; } balls_[kSlots];      /* the same, for four at a time */
    struct Walls { alignas(16) float o[3][4] = {}, n[3][4] = {}, u[3][4] = {}, v[3][4] = {}, w[4], h[4]; };
    std::vector<Walls> walls_;                   /* the room's charts, four at a time */
    bool posed_[kSlots] = {};
    // Alternate optional intestine spawns independently of other organs and pulled strands.
    uint32_t gut_pieces_ = 0, gut_strands_ = 0;
    uint32_t uid_ = 1, epoch_ = 0, round_ = 0, torn_ = 0, printed_ = 0, recycled_ = 0, wound_epoch_ = 1;
    int32_t tick_ = -1;
    std::shared_ptr<const ArenaMesh> arena_;
};

/* Low shapes that stand in for all of it when rays look for shadows and
 * reflections: triangle corners, and one colour (screen encoded) per triangle. */
void guts_proxy(const Guts &g, const Frame &f, float alpha, std::vector<V3> &corners, std::vector<uint32_t> &rgb);

/* --- what the vertex shaders read ------------------------------------------ */
struct ChunkGpu { float p[3], scale, q[4], last[3], squash, last_q[4], tone[3], wet, seed, last_squash, kind, floor; };      /* kind: and .45 more the further it is burnt */      /* floor: height of the ground it lies on, -99 in the air, -40 below every floor. Above -50 it takes the darkness round it */
static_assert(sizeof(ChunkGpu) == 96, "chunk stride");
/* Pieces of one mesh, back to back in the stream. */
struct ChunkBatch { Prop prop; int first, count; };
/* Three texels per node: centre and radius | frame normal and metres from the
 * start | centre in the picture before and seed (in the second node: height of
 * the ground it lies on, -99 in the air). The last texel of a rope's row
 * holds its kind, last node, wetness. */
struct NodeGpu { float v[12]; };
constexpr int kRopeTexels = kRopeNodes * 3 + 1;
/* One picture's streams. Kept from picture to picture, it also knows where each
 * piece was drawn last, whatever happened to the clock in between. */
struct GutsStream {
    std::vector<ChunkGpu> chunks;
    std::vector<ChunkBatch> batches;
    std::vector<float> ropes;                       /* kRopeTexels RGBA texels a rope, the short ones first */
    int rope_count = 0, rope_short = 0;
    struct Seen { uint32_t uid = 0; V3 p; Quat q; float squash = 0; };
    Seen chunk_seen[kMaxChunks], stump_seen[kMaxStumps];
    struct RopeSeen { uint32_t uid = 0; int n = 0; V3 p[kRopeNodes]; } rope_seen[kMaxRopes];
};
void guts_streams(const Guts &g, const Frame &f, float alpha, GutsStream &io);
/* What comes so near the eye that it would cover the picture shrinks away. */
void guts_clear_lens(GutsStream &s, V3 eye);

} // namespace tkgore
#endif /* TK_GORE_GUTS_H */
