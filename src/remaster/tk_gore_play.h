/*
 * tk_gore_play.h — what the hooks write down about a fight, and how it is played.
 *
 * The hooks read the guest and write notes, nothing else. Play hands them in
 * order to the Director and steps the liquid. In the local game every note is
 * played the moment it is written. In a match it waits until no late button can
 * take its tick back any more; a rollback only tears the last notes off the tape
 * and the replay writes them again. So blood never runs backwards, no hit bleeds
 * twice, and every player's Director is fed the same.
 *
 * No guest memory here: tests write notes of their own.
 */
#ifndef TK_GORE_PLAY_H
#define TK_GORE_PLAY_H

#include "../audio/tk_gore_audio.h"
#include "tk_gore_events.h"
#include "tk_finisher_timing.h"
#include "tk_gore_frame.h"

#include <deque>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace tkgore {

constexpr int kLimbs = 15;
constexpr int kStockDrops = 64, kStockSprites = 128;   /* the game's own: drops from 0, pools from 64 */

/* --- notes ----------------------------------------------------------------- */
struct SetShape {                      /* the arena as the game has it loaded */
    uint64_t key = 0;
    int stage = -1, parts = 0;
    size_t bars = 0;
    bool turned = false;               /* the winding was turned over         */
    std::vector<InTri> tris;
};
/* The fight before its first draw: everything the liquid has to know of it. */
struct Scene {
    int blood = -1;                    /* the raw option: 1 on, 0 off         */
    int stage = -1, mode = -1;
    uint64_t cycles = 0;               /* the console's clock                 */
    bool reset = false, restored = false;      /* local game: a new session, a loaded state */
    std::shared_ptr<const SetShape> set;       /* null: not readable now      */
    struct Body {
        enum State : uint8_t { Unread, Nobody, Here } state = Unread;
        int who = -1, costume = -1, model = 0, hitstop = 0, grabbed_by = -1;
        uint64_t key = 0;
        std::shared_ptr<const SkinMesh> skin;
        Pose pose[kParts];
        V3 limb[kLimbs];
        int limb_part[kLimbs] = {};
        V3 bend[26]; bool bent = false;        /* FighterView::bend */
    } body[kSlots];
    /* The kill move that runs. */
    bool fin = false, attacking = false;
    int killer = -1, victim = -1, fin_move = -1, move = -1, frame = 0, victim_move = -1, victim_frame = 0;
    bool brief = false, begun = false; /* one of the four short kills between two rounds, with a clock of its own */
    int kind = 0, fin_tick = 0;
    static constexpr int kBrief = 200;
    int kill() const { return !fin ? -1 : brief ? (begun ? kBrief + kind : -1) : fin_move; }      /* its number in the kill files */
    // Marukka switches to a looping flight animation while the victim and
    // the overlay keep playing the drill. Only the overlay clock survives both loops.
    int kill_frame() const {
        if (brief) return fin_tick;
        if (move == 9) return frame;
        return fin_move == 99 && move == 805 && victim_move == 15 && victim_frame >= 138 ? fin_tick : -1;
    }
    bool finisher_contact() const {
        if (!fin || !attacking || killer < 0 || killer >= kSlots || victim < 0 || victim >= kSlots ||
            killer == victim || body[killer].state != Body::Here || body[victim].state != Body::Here ||
            !body[killer].skin || !body[victim].skin) return false;
        const int id = kill(), clock = kill_frame();
        const auto timing = tkfinish::timing(id);
        if (timing.hit < 0 || clock < timing.hit) return false;
        if (!brief) {
            if (timing.retired >= 0 && clock >= timing.retired) {
                if (victim_move != 260) return false;
            } else if (victim_move != 15 || victim_frame < timing.hit) return false;
        }
        const KillBook &book = kill_book();
        const KillGore *g = book.find(id);
        return g && (g->count ? clock >= book.beat(g->first).at : g->native >= 0);
    }
    bool waiting_for_hit() const { return fin && attacking && !finisher_contact(); }
};
/* The end of that scene: camera and what of it was drawn. */
struct Flip {
    std::shared_ptr<const Scene> scene;
    uint32_t number = 0;               /* tk_frame_tag.h                      */
    int page = 0;
    bool drew = false, camera = false;
    float view[9] = {}, view_t[3] = {}, h = 450;
    uint64_t arena_hidden = 0;
    int finisher = -1, killer_who = -1;
    struct Body { bool drawn = false; int who = -1, hitstop = 0; uint32_t hidden = 0; } body[kSlots];
};
struct Round { int mode = 0, stage = 0; uint64_t cycles = 0; bool next = false; };       /* next: one more round of the same match, a kill ended the last one */
struct Hit { Contact c; int region = -1; };
struct Release { FinisherRelease r; };
struct Finisher { enum What : uint8_t { Start, Setup, End } what = Start; };
struct Overlay { TkOverlayKind kind = TK_OVL_NONE; int fin_tick = 0; std::shared_ptr<const std::vector<uint8_t>> bytes; };
struct Stock { int index = 0, from = -1; V3 pos; };                             /* the game let a drop or pool of its own out */
struct StockDrawn { int index = 0; V3 pos; uint64_t seed = 0; };                /* and draws it */
struct Say { const char *ev = ""; std::string text; };                          /* a line for TK_GORE_LOG */

struct Note {
    uint64_t serial = 0;
    uint32_t tick = 0;                 /* psx_title_tick                      */
    int32_t now = 0;                   /* the game's combat tick              */
    std::variant<Round, Hit, Release, Finisher, Overlay, Stock, StockDrawn, Say, std::shared_ptr<const Scene>, std::shared_ptr<const Flip>> what;
};

/* Notes are numbered. Going back means going back to a number; one that was
 * played already and comes again is the same note and is left out. */
class Tape {
public:
    template <class T> void write(uint32_t tick, int32_t now, T what) {
        const uint64_t n = next_++;
        if (n <= played_) { ++again_; return; }
        notes_.push_back({n, tick, now, std::move(what)});
    }
    uint64_t next() const { return next_; }
    void back_to(uint64_t serial);
    void cut_after(uint32_t tick);     /* nobody knows the number: by tick    */
    void clear();                      /* another console                     */
    const Note *any() const { return notes_.empty() ? nullptr : &notes_.front(); }
    /* The first note of a tick up to `settled`, or null. Call done() after it. */
    const Note *due(uint32_t settled) const { return !notes_.empty() && (int32_t)(notes_.front().tick - settled) <= 0 ? &notes_.front() : nullptr; }
    void done() { played_ = notes_.front().serial; notes_.pop_front(); }
    template <class T> bool waiting() const { for (const Note &n : notes_) if (std::holds_alternative<T>(n.what)) return true; return false; }
    size_t size() const { return notes_.size(); }
    uint64_t played() const { return played_; }
    uint64_t again() const { return again_; }
    uint64_t torn() const { return torn_; }      /* notes that a rollback took back */

private:
    std::deque<Note> notes_;
    uint64_t next_ = 1, played_ = 0, again_ = 0, torn_ = 0;
};

/* --- the player ------------------------------------------------------------ */
struct PlayHost {
    virtual ~PlayHost() = default;
    virtual void made(bool /*ok*/, const std::string & /*err*/) {}              /* there is a Director */
    virtual void blood(int /*state*/) {}
    virtual void round() {}                     /* the game's own reset         */
    virtual void begun() {}                     /* the liquid starts anew       */
    virtual void books() {}                     /* the liquid was taken away     */
    virtual void drop_frames() {}
    virtual void hush() {}                      /* every gore voice ends         */
    virtual void cue(const TkGoreCue &, const Cue &) {}
    virtual void decided(const Decision &) {}
    virtual void sealed(const std::shared_ptr<const Flip> &, int /*events*/) {}  /* a scene with blood is complete */
    virtual void unseen(const Flip &) {}                                        /* a menu, a loading screen       */
    virtual bool saying() { return false; }
    virtual void say(const char *, int32_t, const char *) {}
};

class Play {
public:
    explicit Play(PlayHost &host) : host_(host) {}
    /* match: runs whatever this player looks at, so that everybody's blood is the same. */
    void set_mode(bool ultra, bool shown, bool match) { ultra_ = ultra; shown_ = shown; match_ = match; }
    bool on() const { return match_ || (ultra_ && shown_); }
    /* A match begins or ends: nothing of before counts, not even the numbers seeds come from. */
    void restart();
    void play(const Note &n);

    Director *dir() { return dir_.get(); }
    const Director *dir() const { return dir_.get(); }
    uint32_t epoch() const { return epoch_base_ + (dir_ ? dir_->sim().epoch() : 0); }
    uint32_t rounds() const { return rounds_; }        /* rounds that went on over the blood of the last one, see Frame::round */
    const std::shared_ptr<const ArenaMesh> &arena() const { return arena_; }
    bool overlay_ok() const { return overlay_ok_; }
    bool owned(int stock) const { return owned_[stock]; }
    void disown(int stock) { if (stock >= 0 && stock < kStockSprites) owned_[stock] = 0; }
    bool lately() const { return was_active_ || was_shown_; }
    float burn(int s) const { return burn_[s]; }
    int32_t tick() const { return sim_tick_; }         /* the liquid stands here */
    int32_t now() const { return now_; }               /* combat tick of the note being played */

private:
    void saying(const char *ev, const char *fmt, ...);
    void cut_off(const Flip &f, int32_t tick);
    void forget_pending() { contacts_.clear(); releases_.clear(); spawned_.clear(); }
    void new_round(const char *why, int mode, int stage, uint64_t cycles, bool keep = false);
    void kill_gore(const Scene &sc);
    int  whole_part(int s, int limb_part, V3 at) const;
    bool sync(const Scene &s);
    void build_arena(const SetShape &set);
    void build_fighter(const Scene &sc, int s);
    int  struck_part(const Scene &sc, int s, int region, V3 at) const;
    void note(const Decision &d, const char *kind, const Contact *c);
    void post_cues(const Flip &f);
    void on_note(const Round &r); void on_note(const Hit &h); void on_note(const Release &r); void on_note(const Finisher &f); void on_note(const Overlay &o);
    void on_note(const Stock &s); void on_note(const StockDrawn &s); void on_note(const Say &s);
    void on_note(const std::shared_ptr<const Scene> &s); void on_note(const std::shared_ptr<const Flip> &f);

    PlayHost &host_;
    std::unique_ptr<Director> dir_;
    bool ultra_ = false, shown_ = false, match_ = false, data_ok_ = false;
    int blood_ = -1;
    int32_t now_ = 0;
    std::vector<Hit> contacts_;
    std::vector<FinisherRelease> releases_;
    std::vector<Stock> spawned_;
    uint8_t owned_[kStockSprites] = {};
    std::shared_ptr<const ArenaMesh> arena_;
    uint64_t arena_key_ = 0, skin_key_[kSlots] = {};
    int arena_stage_ = -1;
    std::vector<InTri> arena_tris_;
    std::shared_ptr<const SkinMesh> skin_[kSlots];
    bool present_[kSlots] = {};
    V3 limb_[kSlots][kLimbs], limb_prev_[kSlots][kLimbs];
    int32_t limb_tick_ = -1000, hit_tick_[kSlots] = {}, hit_move_[kSlots] = {}, hit_index_[kSlots] = {};
    bool was_active_ = false, was_shown_ = false, have_round_ = false, overlay_ok_ = false;
    int32_t sim_tick_ = -1, round_tick_ = 0, touch_tick_ = -1, fin_logged_ = -1, fin_from_ = 0;
    uint64_t round_cycle_ = 0;
    uint32_t epoch_base_ = 0, arena_serial_ = 1;
    float burn_[kSlots] = {};          /* and which body it was               */
    uint32_t burn_of_[kSlots] = {};
    int32_t burn_from_[kSlots] = {};
    int cut_of_ = -1;                  /* whose body the kill takes apart    */
    uint32_t cut_ = 0;                 /* parts that were off already        */
    uint32_t hidden_[kSlots] = {};     /* parts the last picture left out    */
    int gore_id_ = -1;                 /* the kill whose timeline runs, and its last consumed frame */
    int32_t contact_pose_tick_ = -1;   /* already installed before this tick's releases */
    V3 neck_local_;                    /* neck joint in the victim's chest pose at the start of this kill */
    int gore_clock_ = 0, gore_late_ = 7;      /* late: frames it may have missed at its start; none after a step back in time, they are lying there */
    int32_t native_tick_ = -1000;
    bool scripted_ = false;           /* stock sprites in a kill are owned by the timeline */
    Pose pose_[kSlots][kParts];
    uint32_t rounds_ = 0;
    int events_ = 0;
};

inline V3 on_body(const Pose &q, V3 l) {
    return {q.r[0] * l.x + q.r[1] * l.y + q.r[2] * l.z + q.t.x, q.r[3] * l.x + q.r[4] * l.y + q.r[5] * l.z + q.t.y, q.r[6] * l.x + q.r[7] * l.y + q.r[8] * l.z + q.t.z};
}

} // namespace tkgore
#endif /* TK_GORE_PLAY_H */
