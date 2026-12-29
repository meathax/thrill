/*
 * tk_gore_sim.h — Ultra Gore liquid simulation (CPU authority).
 *
 * Liquid only by construction: this module has no notion of wounds, damage
 * maps, part visibility, severing or solid debris, so no event, profile or
 * fallback can produce them. Blood exists as airborne drops, chains of linked
 * drops (ribbons), films on arena receivers, coatings on fighter parts and
 * aerosol puffs. Every millilitre is owned by exactly one of those or by an
 * explicit loss counter (see Mass).
 *
 * World frame: metres, right-handed, Y up. One combat tick is 1/30 s and is
 * always advanced as four 1/120 s steps, so results never depend on how often
 * the picture is presented. No wall clock, no guest RNG.
 */
#ifndef TK_GORE_SIM_H
#define TK_GORE_SIM_H

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace tkgore {

constexpr int kSlots = 4;
constexpr int kParts = 30;            /* model parts per fighter             */
constexpr int kStepsPerTick = 4;
constexpr float kTickSec = 1.f / 30.f;
constexpr float kStepSec = kTickSec / kStepsPerTick;
constexpr uint32_t kStateVersion = 2; /* 1 was tk_blood_gore's checkpoint    */

/* One capacity descriptor for allocation, shaders, telemetry and tests. */
struct Capacity {
    uint32_t drops = 16384;          /* mass-bearing drops, CPU authority   */
    uint32_t reserve_per_slot = 2048;
    uint32_t reserve_finisher = 4096;
    uint32_t ribbon_nodes = 12;
    uint32_t puffs = 64;
    uint32_t emitters = 64;
    uint32_t paint_log = 131072;     /* replayable persistent marks: what a loaded state and a new picture are painted from. Four in a wild fight leave 90000 a round */
    uint32_t fine_drops = 131072;    /* GPU-only cosmetic droplets          */
    uint32_t dense_particles = 2048; /* GPU position-based core             */
    uint32_t arena_atlas = 4096;
    uint32_t coat_atlas = 2048;      /* per fighter, RGBA8                  */
};

struct V3 { float x = 0, y = 0, z = 0; };
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(V3 a) { return std::sqrt(dot(a, a)); }       /* here, not in the .cpp: called from another file it cost more than what it does */
inline V3 normalize(V3 a, V3 fallback = {0, 1, 0}) { const float l = length(a); return l > 1e-6f ? a * (1.f / l) : fallback; }

inline int first_bit(uint64_t m) { return __builtin_ctzll(m); }      /* of a mask that is not empty; <bit> has it only from C++20 on */

enum class Shape : uint8_t { Compact, Fan, Rising, Sheet, Radial, Ring, Count };
enum class Material : uint8_t { Tile, Stone, Metal, Grate, Fabric, Skin, Leather, Water, Count };
enum class DropKind : uint8_t { Bead, Satellite, Drip, Shed, Jet, Gush };

struct SprayProfile {
    char name[24] = "compact";
    Shape shape = Shape::Compact;
    float volume_ml = 45;      /* at severity 1                              */
    uint16_t drops = 70;       /* core beads at severity 1                   */
    uint8_t ribbons = 4;
    float speed = 5.5f;        /* m/s                                        */
    float spread_deg = 24;
    float lift = 0.25f;        /* upward bias added to the direction         */
    float mist = 0.06f;        /* share of the volume lost as aerosol        */
    uint8_t release_ticks = 5; /* the source keeps weeping this long         */
    float accent = 1.f;        /* sound gain                                 */
    uint8_t sound = 0;         /* extra CueType of a finisher prop, 0 = none */
};

struct Event {
    uint64_t id = 0, seed = 0; /* id 0: shown only, it carries no liquid     */
    int32_t tick = 0;
    int8_t attacker = -1, victim = -1;
    int8_t attacker_part = -1, victim_part = -1;
    uint8_t beat = 0;          /* 1.. for finisher cues, 0 otherwise         */
    float severity = 1.f;
    V3 pos, normal, velocity;  /* contact point, outward normal, m/s         */
    SprayProfile profile;
    bool more = false;         /* the same kill lets out another gush        */
    int16_t act = -1;          /* what a kill's own timeline tears out now: KillBook::beat(), see tk_gore_events.h */
};

struct InTri { V3 a, b, c; Material mat = Material::Tile; bool open = false; uint8_t part = 0; };      /* open: bars, a fence */

struct Pose {                  /* world = r * local + t                      */
    float r[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    V3 t;
};
/* A blow throws a fighter into another pose from one game picture to the next. Halfway between two poses
 * this far apart his parts fold and shrink, so the new pose stands at once. The provider counts alike. */
constexpr int kPoseJump = 4;
inline bool pose_jumps(const Pose *a, const Pose *b, int parts, uint32_t hidden) {
    int far_ = 0;
    for (int p = 0; p < parts && p < kParts; ++p) {
        if ((hidden >> p) & 1u) continue;
        float turn = 0;                                                /* 1 + 2 cos of the angle */
        for (int i = 0; i < 9; ++i) turn += a[p].r[i] * b[p].r[i];
        const V3 d = b[p].t - a[p].t;
        far_ += turn < 1.f || dot(d, d) > 1.f;
    }
    return far_ >= kPoseJump;
}
struct PartShape { bool valid = false; V3 lo, hi; Material mat = Material::Fabric; };

struct Drop {
    V3 p, prev, v;
    float ml = 0, r = 0, age = 0;
    int32_t link = -1;         /* next drop in a ribbon, or -1               */
    uint32_t link_uid = 0;
    uint32_t uid = 0;          /* 0 = free slot                              */
    uint64_t event = 0;
    int8_t slot = 0;           /* budget owner (victim), kSlots = finisher   */
    int8_t skip_slot = -1;
    uint8_t gen = 0;
    DropKind kind = DropKind::Bead;
};

struct Puff { V3 p, prev, v; float radius = 0, density = 0, age = 0; uint32_t seed = 0; };   /* seed bit 31: steam, not blood */

enum class PaintKind : uint8_t { Splat, Streak, Foot, Smear, Drip, Run, Pool };   /* Run: the picture only, see tk_gore_render.cpp. Pool: never drawn, what seeped into the film from a wound that lies on it */
struct Paint {                 /* one persistent mark, replayable            */
    int32_t tick = 0;
    int32_t chart = -1;        /* arena chart, or -1 for a fighter           */
    int8_t slot = -1, part = -1;
    PaintKind kind = PaintKind::Splat;
    V3 p, n, dir;              /* world for arena, part-local for fighters   */
    float radius = 0, ml = 0, stretch = 1;
    uint32_t seed = 0;
    uint64_t event = 0;
    bool moved = false;        /* liquid another mark already accounts for   */
    bool bath = false;         /* thrown over him by a kill                  */
};

struct Chart {
    V3 n, u, v, o;             /* p = o + u*s + v*t                          */
    float w = 0, h = 0;
    Material mat = Material::Tile;
    int gw = 0, gh = 0;        /* sim cells                                  */
    float cell = 0.04f;
    float gu = 0, gv = 0;      /* gravity projected on the chart (unit g)    */
    float slope = 0;
    std::vector<uint32_t> tris;
    std::vector<float> wet, dry; /* ml per cell, allocated on first contact  */
    std::vector<uint8_t> cover;
    int ax0 = 0, ay0 = 0, ax1 = -1, ay1 = -1; /* active cell rectangle       */
    int tx0 = 0, ty0 = 0, tx1 = -1, ty1 = -1; /* every cell that ever held anything */
    float ax = 0, ay = 0, ascale = 0;         /* visual atlas placement (px) */
};

struct RTri { V3 a, b, c, n; int chart = 0; bool open = false; uint8_t part = 0; };

enum class CueType : uint8_t { Impact, Spray, Splash, Drip, Step, Slide, Cloth, Chain, Steam, Ticks, Crack, Rip, Plop, Count };
struct Cue {
    CueType type = CueType::Impact;
    Material mat = Material::Tile;
    V3 pos;
    float energy = 0;
    uint64_t event = 0;
    uint32_t occurrence = 0;
    int32_t tick = 0;
    uint8_t step = 0;
    int8_t slot = -1;          /* victim, for impact and spray               */
    bool continuing = false;   /* sustained spray shares the local cooldown */
};

struct Mass {                  /* millilitres                                */
    double emitted = 0, airborne = 0, wet = 0, dry = 0, coat = 0;
    double drained = 0, mist = 0, discarded = 0;
    double error() const;      /* |unaccounted| / emitted                    */
};

struct Stats {
    uint64_t events = 0, duplicate_events = 0, drops_spawned = 0, deposits = 0, coat_hits = 0;
    uint64_t secondaries = 0, transfers = 0, prints = 0, ledge_drips = 0, sheds = 0;
    uint64_t pool_denied = 0, paint_retired = 0, pressure_ticks = 0, satellites_merged = 0;
    uint32_t live_drops = 0, peak_drops = 0, charts = 0, tris = 0, wet_charts = 0;
};

class Sim {
public:
    explicit Sim(const Capacity &cap = Capacity());

    /* Arena. Rebuilding clears every mark. */
    void set_arena(const std::vector<InTri> &tris);
    bool has_arena() const { return !tris_.empty(); }

    /* Fighters. A new generation clears that slot's coating. */
    void set_fighter(int slot, uint32_t generation, const PartShape *parts, int count);
    void clear_fighter(int slot);
    void set_pose(int slot, const Pose *poses, int count);   /* once per tick */

    bool submit(const Event &ev);                            /* false = dup   */
    /* A continuous jet for one combat tick. Calling again updates its mouth,
     * never the liquid already in flight. No queued emission after that tick. */
    static constexpr int kJets = 6;
    int floor_at(V3 centre, V3 &mouth) const;
    void overflow(int chart, V3 at, V3 velocity, float ml);
    void pour(int lane, int slot, int32_t tick, V3 mouth, V3 velocity, float ml);
    void gush(int slot, int32_t tick, V3 floor, float power, float surge, bool last);
    /* The game's own drop or pool turned into liquid of ours: a small puddle where it lies on the ground, a falling drop where it hangs in the air. */
    void adopt(V3 pos, float ml, uint64_t seed);
    /* Existing liquid only; never emits. */
    void touch(int slot_a, int part_a, int slot_b, int part_b, float pressure);
    /* Liquid already lying where a body lands is thrown outwards. */
    void slam(V3 pos, float radius, uint64_t event, int slot = kSlots);
    /* What a blow does to him, for the ear: bone, flesh, and something landing `late` seconds after. */
    /* So much of it hits a fighter at once, on the side of him that looks at `from`, chest to face most of all. */
    void drench(int slot, V3 from, float ml, uint64_t seed, int32_t tick);
    void say(bool bone, bool flesh, bool drops, V3 p, float loud, uint64_t event, int32_t tick);
    /* The game removed this surface: what hangs on it stops releasing. */
    void detach(int slot, uint32_t hidden_parts);
    /* Arena between two points, for sound. */
    bool blocked(V3 a, V3 b) const { Hit h; return sweep_arena(a, b, h); }
    void set_frozen(int slot, bool frozen) { if (slot >= 0 && slot < kSlots) frozen_[slot] = frozen; }

    void tick(int32_t tick, bool allow_shedding = true);

    void clear();              /* BLOOD off, new match, Gore changed         */
    /* The next round of a match in the same arena: what lies there stays, the air and the bodies are clean.
     * Every round counts its ticks from the start, so the old marks move back behind `now`. */
    void next_round(int32_t now);
    void expire_airborne();    /* presentation hidden: keep only deposits    */
    void begin_finisher();     /* what lies in the arena and on bodies stays */
    void rewind(int32_t tick); /* same timeline restored at `tick`           */

    /* Read side (sealed by the caller once per game frame). */
    const std::vector<Drop> &drops() const { return drops_; }
    const std::vector<Puff> &puffs() const { return puffs_; }
    const std::vector<Paint> &paint_log() const { return paint_; }
    void seal(struct Frame &f) const;            /* drops, links, puffs and film of a picture; its lists may have been used before */
    uint64_t paint_serial() const { return paint_serial_; }   /* total marks  */
    uint64_t paint_cut() const { return paint_cut_; }         /* changes when marks already in the log are taken out or moved in time */
    const std::vector<Chart> &charts() const { return charts_; }
    const std::vector<RTri> &tris() const { return tris_; }
    std::vector<Cue> take_cues();
    Mass mass() const;
    Stats stats() const;
    /* What the drop pool gives up as it fills, always in this order: 1 distant
     * mist, 2 satellites (their liquid stays in the landing), 3 every other flow
     * step off screen, 4 the shine of old thin film. Contacts, first silhouettes,
     * pools and cues are never on the list. */
    int pressure() const { return pressure_; }
    /* The game's own camera, row-major world to view; decides `off screen`. */
    void set_view(const float view[9], const float view_t[3], float h);
    float coat_ml(int slot, int part) const;
    /* what kills have thrown over him, and when last */
    float bath_ml(int slot) const { return slot >= 0 && slot < kSlots ? bath_[slot].ml : 0; }
    int32_t bath_tick(int slot) const { return slot >= 0 && slot < kSlots ? bath_[slot].tick : 0; }
    float film_ml(V3 p, float radius) const;
    uint32_t epoch() const { return epoch_; }                 /* marks reset  */
    const Capacity &capacity() const { return cap_; }
    uint64_t digest() const;                                  /* deposits     */

private:
    struct Rng;
    struct Emitter { Event ev; int left = 0; int fired = 0; V3 local; float budget = 0; };
    struct Coat { float ml = 0; bool touching = false; V3 last; float travel = 0; int cool = 0; int drip = 0; };
    struct Hit { float t = 2; int tri = -1; int slot = -1, part = -1; V3 p, n; };
    struct Seen { uint64_t id; int32_t tick; };
    struct Jet {
        int32_t tick = -1;
        int slot = -1, tail = -1;
        uint32_t uid = 0;
        V3 start, end, v;
        float ml = 0;
    };
    /* Motion of a portion of the wet film. ml is already in Chart::wet.
     * u and v are its momentum along the two surface axes, in ml m/s. */
    struct Current { float ml = 0, u = 0, v = 0; };
    struct Stream { std::vector<Current> cells; std::vector<int> moving; };
    struct Across { int chart; V3 p; float ml; V3 velocity{}; };
    /* An open wound that goes on giving. */
    struct Bleed { int8_t slot = 0, part = 0; bool kill = false; V3 at; float left = 0, full = 1, owed = 0, drop = .5f, pooled = 0; int32_t age = 0, jet = -1; uint32_t jet_uid = 0; uint64_t event = 0; };

    int alloc(int slot);
    int spawn(V3 p, V3 v, float ml, DropKind k, int gen, int slot, uint64_t ev, int skip_slot);
    void kill(int i);
    void burst(const Event &ev, V3 pos, float ml, float share, uint32_t stream, bool first);
    void step(float dt, int32_t tick, int sub);
    void step_gush(float dt, int32_t tick, int sub);
    void bodies();
    bool sweep(V3 a, V3 b, const Drop &d, Hit &h) const;
    bool sweep_arena(V3 a, V3 b, Hit &h) const;
    void land(int i, const Hit &h, int32_t tick, int sub);
    float deposit(int chart, V3 p, float ml, float dried = 0, V3 velocity = {});
    float draw_film(V3 p, float radius, float share, float limit);
    void ensure_cells(Chart &c);
    float rough(int chart, int x, int y);
    void advect(int chart, std::vector<Across> &across);
    void bleed(int32_t tick);
    void flow();
    bool on_screen(const Chart &c) const;
    int pressure_ = 0;
    float view_[13] = {};                /* h = 0: unknown, all on screen    */
    void contacts(int32_t tick, bool allow_shedding);
    void add_paint(const Paint &p);
    void cue(CueType t, Material m, V3 p, float e, uint64_t ev, int32_t tick, int sub);
    V3 part_world(int slot, int part, V3 local) const;
    V3 part_local(int slot, int part, V3 world) const;

    Capacity cap_;
    std::vector<Drop> drops_;
    std::vector<uint32_t> free_;
    std::vector<uint64_t> live_;               /* one bit a slot: most of them are empty most of the time */
    std::vector<float> drag_;                  /* what the air does to each, from its size alone */
    uint32_t used_[kSlots + 1] = {};
    std::vector<Puff> puffs_;
    std::vector<Emitter> emitters_;
    Jet jets_[kJets];
    struct Vent {
        int slot = -1, tick = -1;
        V3 floor;
        float power = 0, surge = 0;
        bool last = false;
    } vent_;
    struct Neighbour { int drop, next; };
    std::vector<Neighbour> neighbours_;
    int gush_count_ = 0;
    std::vector<Bleed> bleeds_;
    float bled_[kSlots] = {};                  /* ml given away by every wound of a body */
    std::vector<Paint> paint_;
    uint64_t paint_serial_ = 0;
    // Only verification requests a digest. Reuse its prefix until the log is edited.
    mutable size_t hashed_marks_ = 0;
    mutable uint64_t mark_hash_ = 0;
    std::vector<Seen> seen_;
    std::vector<Cue> cues_;
    struct Heard { CueType type; int32_t tick; V3 pos; float energy; };
    std::vector<Heard> heard_;                 /* what the ear already got there      */
    std::vector<Chart> charts_;
    std::vector<RTri> tris_;
    V3 gmin_;
    int gx_ = 0, gy_ = 0, gz_ = 0;
    std::vector<uint32_t> gstart_, gitem_;
    std::vector<float> delta_;                 /* what flow() gives from cell to cell, all zero in between */
    std::vector<Stream> streams_;               /* sparse active cells, allocated only on jet landings */
    Stream incoming_;                           /* shared scratch for one chart */
    std::vector<std::vector<float>> rough_;    /* a chart's uneven ground, cell by cell as it is asked for, one more all round */
    PartShape shape_[kSlots][kParts];
    Pose pose_[kSlots][kParts], prev_pose_[kSlots][kParts];
    V3 mid_[kSlots][kParts];
    float rad_[kSlots][kParts] = {};
    /* The parts a drop can land on, four at a time, and the box round all of them. Made at the start of a tick: nothing in it moves before the next. */
    struct Body { alignas(16) float x[kParts + 2], y[kParts + 2], z[kParts + 2], r[kParts + 2]; int part[kParts + 2], n = 0; V3 lo, hi; } body_[kSlots];
    struct Wake { V3 centre, velocity; } wakes_[kSlots * kParts];
    int wake_count_ = 0;
    Coat coat_[kSlots][kParts];
    struct Bath { float ml = 0; int32_t tick = 0; } bath_[kSlots];
    uint32_t generation_[kSlots] = {};
    int part_count_[kSlots] = {};
    bool posed_[kSlots] = {}, frozen_[kSlots] = {};
    uint32_t uid_ = 1, epoch_ = 1;
    uint64_t paint_cut_ = 0;
    int32_t tick_ = 0;
    double emitted_ = 0, drained_ = 0, mist_ = 0, discarded_ = 0;
    Stats st_;
};

const char *shape_name(Shape s);
bool shape_from_name(const char *name, Shape &out);
SprayProfile default_profile(Shape s);

} // namespace tkgore
#endif /* TK_GORE_SIM_H */
