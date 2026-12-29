/*
 * tk_gore_events.h — the single path from a confirmed guest contact to liquid.
 *
 *   observation -> move profile -> impact ledger (one commit) -> Sim::submit
 *
 * The committed ledger ID and cosmetic seed are used unchanged by the
 * simulation, the renderer and the sound layer. Nothing here reads guest
 * memory; tk_gore_live.cpp supplies plain values, tests supply fixtures.
 */
#ifndef TK_GORE_EVENTS_H
#define TK_GORE_EVENTS_H

#include "../render/tk_impact_events.h"
#include "tk_gore_pieces.h"
#include "tk_gore_sim.h"

#include <cmath>
#include <string>
#include <vector>

namespace tkgore {

enum class LimbClass : uint8_t { Any, Arm, Leg, Weapon, Body };
enum class Motion : uint8_t { Any, Up, Down, Side };

struct MoveInfo { uint16_t id = 0; uint8_t damage = 0; uint32_t crc = 0; };
struct Rule { int profile = 0; LimbClass limb = LimbClass::Any; Motion motion = Motion::Any; int min_damage = 0; bool thrown = false; };
struct LiquidCue {
    std::string id;
    std::vector<uint32_t> sites;       /* native release call sites          */
    std::vector<int> variants;         /* finisher IDs, empty = any          */
    int at_frame = -1;                 /* or: the killer's animation frame   */
    int part = -1;                     /* victim limb used with at_frame     */
    int from_frame = 0, to_frame = 0;  /* animation frames, 0 = any          */
    SprayProfile spray;
    V3 velocity;                       /* m/s in the killer's facing frame   */
    float severity = 1;
};
struct OverlayCues { TkOverlayKind kind = TK_OVL_NONE; std::vector<LiquidCue> cues; };

/* Move and finisher data. Any schema, revision, unit, range or reference error
 * rejects the whole file; damage or fragment directives are rejected too. */
class ProfileSet {
public:
    bool load_spray(const char *json, std::string *err);
    bool load_cues(const char *json, std::string *err);
    bool load_receivers(const char *json, std::string *err);
    bool load_embedded(std::string *err);
    bool ready() const { return !profiles_.empty() && !moves_.empty(); }

    const MoveInfo *find_move(int id) const;
    int select(LimbClass limb, Motion motion, int damage, bool thrown) const;   /* -1 = none */
    const SprayProfile &profile(int i) const { return profiles_[(size_t)i]; }
    size_t profile_count() const { return profiles_.size(); }
    size_t move_count() const { return moves_.size(); }
    const std::vector<OverlayCues> &overlays() const { return overlays_; }

    /* Arena surface under a triangle: by stage, then orientation and height. */
    Material receiver(int stage, V3 n, V3 mid) const;
    size_t stage_count() const { return stages_.size(); }
    /* part: 0 pelvis, 1-6 legs, 7 chest, 8-13 arms, last = head. */
    Material costume_material(int character, int part, int count) const;

private:
    struct Stage { int id = -1; Material m[4]; };           /* floor wall ceiling below */
    struct Costume { Material m[6]; };                      /* head chest arms hands legs feet */
    std::vector<Stage> stages_;
    std::vector<Costume> costumes_;
    std::vector<SprayProfile> profiles_;
    std::vector<Rule> rules_;
    std::vector<MoveInfo> moves_;
    std::vector<OverlayCues> overlays_;
};

/* --- what a kill move tears out of a body, and when ------------------------
 * finishers/gore/K???.json, one file a fighter: for every kill of his a list of
 * beats on the clock of his own animation. A beat lets blood (that goes through
 * the Director like any other) and names the pieces that leave with it, are
 * pulled out by his hand or stay stuck in the wound (tk_gore_guts.cpp). */
struct GorePiece { std::vector<Prop> of; uint8_t lo = 1, hi = 1; float scale = 1, chance = 1; };      /* one of `of`, lo..hi times */
struct GoreRope {
    Meat kind = Meat::Gut;
    uint8_t lo = 1, hi = 1, nodes_lo = 18, nodes_hi = 28;
    float radius = .023f, hold = 5;    /* metres; seconds until it lets go of him */
    bool loose = false, pulled = false;/* not tied to him; its other end is in the killer's hand */
};
struct GoreBeat {
    int at = 0, every = 0, until = 0;  /* the killer's animation frame, and again every so many up to `until` */
    int8_t limb = 7, hand = 10;        /* where on the victim; which limb of the killer holds or pulls        */
    bool on_killer = false;            /* `limb` is the killer's instead                                      */
    bool neck = false;                 /* head pivot carried by the chest, even after the head comes off       */
    /* Out of the ground under the killer instead, `count` places at once, `near_`..`far_` metres round him and `high` over it; there x of
     * off and dir goes round him and z away from him. */
    bool floor = false;
    int count = 1;
    float near_ = 0, far_ = 0, high = 0;
    V3 off, dir{0, 1.5f, 2.5f};        /* metres and m/s: x to the side, y up, z away from the killer         */
    float spread = .7f;                /* how far the pieces stray from dir, in shares of its length          */
    bool blood = false, gush = false, artery = false;      /* gush: more out of the same wound, no new one    */
    SprayProfile spray;
    float severity = 1.2f;
    float drench = 0;                  /* ml thrown over the killer, front and face; where it is not said, a share of what a wound gives near him */
    float wound = 0, deep = 1, stretch = 1.4f;             /* metres, 0..1, long : wide                       */
    std::vector<GorePiece> toss, hold, stick;
    float hold_for = 2, stick_for = 60;                    /* seconds                                         */
    std::vector<GoreRope> ropes;
    bool bone = false, flesh = false, heavy = false;       /* what it sounds like: something breaks, tears, lands */
};
/* Not kills, but how the ground bleeds for whoever may do one now (KRDY.json): a short one, or the one that ends the match. */
constexpr int kReadyShort = 210, kReadyLast = 211, kReadyShortTicks = 150, kReadyLastTicks = 336;

/* The central upwelling and its runoff share one pressure cycle. */
inline float ready_surge(float t) {
    const float wave = .5f + .32f * std::sin(8.4f * t) + .18f * std::sin(15.7f * t + 1.2f);
    return wave * wave;
}
struct KillGore { int id = -1; std::string what; int first = 0, count = 0, native = -1; };      /* native: a beat for every drop of blood the game's own code lets out in this kill */
class KillBook {
public:
    bool load(const char *json, std::string *err);         /* adds one fighter's file */
    const KillGore *find(int id) const { for (const KillGore &k : kills_) if (k.id == id) return &k; return nullptr; }
    const GoreBeat &beat(int i) const { return beats_[(size_t)i]; }
    size_t beats() const { return beats_.size(); }
    size_t kills() const { return kills_.size(); }
    /* Occurrences of a beat in the frames (from, to]. */
    static int times(const GoreBeat &b, int from, int to);
private:
    std::vector<KillGore> kills_;
    std::vector<GoreBeat> beats_;
};
/* The files built in, or those of the folder TK_GORE_KILLS names (for whoever writes them). */
const KillBook &kill_book();

uint32_t crc32(const void *data, size_t n);
constexpr size_t kMoveRecordStable = 92;

enum class ContactKind : uint8_t { Hurt, Throw, Blocked, Whiff, Unknown };
struct Contact {
    ContactKind kind = ContactKind::Unknown;
    int32_t tick = 0;
    int attacker = -1, victim = -1;
    int limb = -1;                     /* game limb index                    */
    int attacker_part = -1, victim_part = -1;
    int move = -1, hit_index = 0, damage = 0;
    uint8_t record[kMoveRecordStable] = {};
    bool has_record = false;
    V3 pos, normal, velocity;          /* metres, m/s                        */
};
struct FinisherRelease {
    int32_t tick = 0;
    int killer = -1, victim = -1, victim_part = -1, move = -1, frame = 0;
    int variant = -1;                  /* the game's own finisher ID         */
    uint32_t site = 0;                 /* 0 = animation step, not a release  */
    bool finisher_active = false;
    bool overlay_verified = false;        /* the overlay in memory is this killer's own, checked since this finisher began */
    V3 pos, facing;
};

struct Decision {
    TkImpactSubmitStatus status = TK_IMPACT_REJECT_INVALID_ARGS;
    const char *reason = "";           /* short, stable, for the log         */
    bool committed = false;            /* native effect may be replaced      */
    uint64_t event = 0, seed = 0;
    std::string profile;
};

/* Owns the ledger, the simulation and actor lifetimes for one session. */
class Director {
public:
    Director();
    virtual ~Director();
    Director(const Director &) = delete;
    Director &operator=(const Director &) = delete;

    ProfileSet &profiles() { return profiles_; }
    Sim &sim() { return sim_; }
    const Sim &sim() const { return sim_; }
    const TkImpactLedger *ledger() const { return ledger_; }
    uint64_t round_epoch() const;

    /* Exactly one call per real round; everything stale is dropped. `keep`: what lies in the arena stays. */
    void begin_round(bool keep = false, int32_t now = 0);
    /* Returns true when liquid had to be cleared (BLOOD went off). */
    bool set_blood(TkBloodSetting s);
    /* Costume or actor change in a slot starts a new lifetime. */
    void set_actor(int slot, int character, int costume);
    uint32_t actor_generation(int slot) const { return life_[slot].generation; }
    /* `expected` limits the check to one overlay; TK_OVL_NONE accepts any known one. */
    bool overlay_loaded(const uint8_t *bytes, size_t available, TkOverlayKind expected = TK_OVL_NONE);
    void victim_recovered(int slot);

    Decision contact(const Contact &c);
    Decision release(const FinisherRelease &r);
    /* Cue waiting for this animation step, or null; its limb places the release. */
    const LiquidCue *pose_cue(const FinisherRelease &r) const;
    void rewind(int32_t tick);
    /* A kill took part `lost` off part `stays` at `pos`; `out` points away from what stays. */
    bool severed(int killer, int victim, int stays, int lost, V3 pos, V3 out, int32_t tick);
    /* A beat of the kill's own timeline, `n`-th time; `dir` and `facing` in the world. False: BLOOD is off or nobody is there. */
    bool act(int beat, int n, int killer, int victim, int killer_part, int victim_part, V3 pos, V3 dir, V3 facing, int32_t tick);
    /* A beat that comes out of the ground, at its `n`-th place. */
    bool well(int beat, int n, int slot, V3 pos, V3 dir, int32_t tick);

    uint64_t committed() const { return committed_; }
    std::vector<Event> take_fresh() { std::vector<Event> o; o.swap(fresh_); return o; }
    static LimbClass classify_limb(int limb);
    static Motion classify_motion(V3 velocity, V3 facing);

protected:
    /* Who owns the overlay window now. Tests without game data override it. */
    virtual void overlay_owner(TkOverlayOwnership *out) const { tk_impact_ledger_get_overlay(ledger_, out); }
    TkImpactLedger *ledger_ = nullptr;

private:
    struct Life { int character = -1, costume = -1; uint32_t generation = 0; uint32_t hurt = 0; int32_t last_tick = -1; };
    Decision commit(const TkImpactCandidate &cand, const SprayProfile &p, float severity, int attacker_part, int victim_part, int beat);

    ProfileSet profiles_;
    Sim sim_;
    Life life_[kSlots];
    uint32_t next_generation_ = 1;
    struct Flow { uint64_t key; int32_t next; int n; };
    std::vector<uint64_t> fired_;      /* finisher cues already released     */
    std::vector<Flow> flows_;          /* and how often each gushed since    */
    std::vector<Event> fresh_;         /* committed since the last frame     */
    uint64_t committed_ = 0;
};

} // namespace tkgore
#endif /* TK_GORE_EVENTS_H */
