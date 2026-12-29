#include "tk_gore_guts.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <emmintrin.h>

namespace tkgore {
namespace {
constexpr float kG = 9.81f;
struct Dice {
    uint32_t s;
    explicit Dice(uint32_t seed) : s(seed * 2654435761u ^ 0x9E3779B9u) { if (!s) s = 1; (void)u(); }
    float u() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float)(s >> 8) / 16777216.f; }
    float r(float a, float b) { return a + (b - a) * u(); }
    uint32_t n() { (void)u(); return s; }
    V3 ball() { for (int i = 0; i < 8; ++i) { const V3 v{u() * 2 - 1, u() * 2 - 1, u() * 2 - 1}; if (dot(v, v) <= 1.f) return v; } return {0, 1, 0}; }
};
/* The turn that takes a part's own axes into the world. A mirrored fighter's matrix is no turn: its third axis is made anew. */
Quat turn_of(const Pose &q) {
    const V3 x = normalize(V3{q.r[0], q.r[3], q.r[6]}, {1, 0, 0}), z = normalize(cross(x, V3{q.r[1], q.r[4], q.r[7]}), {0, 0, 1}), y = cross(z, x);
    const float t = x.x + y.y + z.z;
    Quat o;
    if (t > 0) { const float s = std::sqrt(t + 1) * 2; o = {(y.z - z.y) / s, (z.x - x.z) / s, (x.y - y.x) / s, .25f * s}; }
    else if (x.x > y.y && x.x > z.z) { const float s = std::sqrt(1 + x.x - y.y - z.z) * 2; o = {.25f * s, (y.x + x.y) / s, (z.x + x.z) / s, (y.z - z.y) / s}; }
    else if (y.y > z.z) { const float s = std::sqrt(1 + y.y - x.x - z.z) * 2; o = {(y.x + x.y) / s, .25f * s, (z.y + y.z) / s, (z.x - x.z) / s}; }
    else { const float s = std::sqrt(1 + z.z - x.x - y.y) * 2; o = {(z.x + x.z) / s, (z.y + y.z) / s, .25f * s, (x.y - y.x) / s}; }
    return o;
}
float at(V3 v, int i) { return i == 0 ? v.x : i == 1 ? v.y : v.z; }
float clamp(float v, float a, float b) { return std::max(a, std::min(b, v)); }
V3 mix(V3 a, V3 b, float k) { return a + (b - a) * k; }
V3 most(V3 v, float m) { const float l = length(v); return l > m ? v * (m / l) : v; }
V3 out_of(const Pose &q, V3 l) {
    return {q.r[0] * l.x + q.r[1] * l.y + q.r[2] * l.z + q.t.x, q.r[3] * l.x + q.r[4] * l.y + q.r[5] * l.z + q.t.y, q.r[6] * l.x + q.r[7] * l.y + q.r[8] * l.z + q.t.z};
}
V3 dir_out(const Pose &q, V3 l) { return out_of(q, l) - q.t; }
V3 dir_in(const Pose &q, V3 d) { return {q.r[0] * d.x + q.r[3] * d.y + q.r[6] * d.z, q.r[1] * d.x + q.r[4] * d.y + q.r[7] * d.z, q.r[2] * d.x + q.r[5] * d.y + q.r[8] * d.z}; }
V3 into(const Pose &q, V3 w) { return dir_in(q, w - q.t); }
Quat mul(const Quat &a, const Quat &b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
Quat unit(Quat q) { const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w); if (l < 1e-6f) return {}; const float k = 1 / l; return {q.x * k, q.y * k, q.z * k, q.w * k}; }
Quat between(V3 a, V3 b) {                   /* shortest turn from unit a to unit b */
    const float d = dot(a, b);
    if (d < -.9995f) { const V3 x = normalize(std::fabs(a.x) < .9f ? cross(a, V3{1, 0, 0}) : cross(a, V3{0, 1, 0})); return {x.x, x.y, x.z, 0}; }
    const V3 c = cross(a, b);
    return unit({c.x, c.y, c.z, 1 + d});
}
Quat back(const Quat &q) { return {-q.x, -q.y, -q.z, q.w}; }
/* The palm of a hand: past the middle of its box, away from the wrist. */
V3 palm(const PartShape &s) { const V3 m = (s.lo + s.hi) * .5f; return m + normalize(m, {0, -1, 0}) * (.30f * length(s.hi - s.lo)); }
Quat blend(const Quat &a, Quat b, float t) {
    if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0) b = {-b.x, -b.y, -b.z, -b.w};
    return unit({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t});
}
/* How far a lump reaches towards n. */
float reach(const Chunk &c, V3 n) {
    float s = 0;
    for (int i = 0; i < 3; ++i) { const float d = dot(turn(c.q, V3{i == 0 ? 1.f : 0.f, i == 1 ? 1.f : 0.f, i == 2 ? 1.f : 0.f}), n) * at(c.half, i); s += d * d; }
    return std::sqrt(s) * .86f;
}
bool shown(const FighterView &w, int p) { return w.mesh && p >= 0 && p < w.mesh->parts && w.mesh->shape[p].valid && !((w.hidden >> p) & 1u); }
/* Closest point of a part's box to a world point, and how far away it is. */
float to_box(const Pose &q, const PartShape &s, V3 p) {
    const V3 l = into(q, p), c{clamp(l.x, s.lo.x, s.hi.x), clamp(l.y, s.lo.y, s.hi.y), clamp(l.z, s.lo.z, s.hi.z)};
    return length(l - c);
}
enum class Region : uint8_t { Head, Trunk, Arm, Leg };
/* Part numbers are the game's: pelvis, two legs, chest, two arms, head last. */
Region region(int part, int count) { return part < 0 ? Region::Trunk : part == count - 1 ? Region::Head : part == 0 || part == 7 || part > 13 ? Region::Trunk : part <= 6 ? Region::Leg : Region::Arm; }
/* Is the head off? Its joint has left the box of the part it stood on. */
bool apart(const FighterView &w, int part, int root) { return root < 0 || !shown(w, root) || to_box(w.pose[root], w.mesh->shape[root], w.pose[part].t) > .10f; }
/* Where a piece tied to a part is, with that part in this pose. */
void ride(const Chunk &c, const Pose &q, V3 swing, V3 &p, Quat &o) {
    p = out_of(q, c.at); o = unit(mul(turn_of(q), c.at_q));
    if (c.root < 0) return;
    if (const float a = length(swing); a > 1e-5f) { const V3 x = swing * (std::sin(a * .5f) / a); o = unit(mul(Quat{x.x, x.y, x.z, std::cos(a * .5f)}, o)); }
    p = p - turn(o, c.tip);
}
constexpr float kRoll = 20.f;                 /* rad/s: wet flesh slips rather than turn faster than this under a kick */
bool hard(Meat k) { return k == Meat::Bone || k == Meat::Tooth; }
bool finite(V3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
} // namespace

V3 turn(const Quat &q, V3 v) { const V3 u{q.x, q.y, q.z}, t = cross(u, v) * 2.f; return v + t * q.w + cross(u, t); }

void Guts::reset() {
    gut_pieces_ = gut_strands_ = 0;
    tick_ = -1;
    for (Chunk &c : chunks_) c = Chunk{};
    for (Rope &r : ropes_) r = Rope{};
    stumps_.clear(); marks_.clear(); spurts_.clear(); flecks_.clear(); wounds_.clear(); ++wound_epoch_;
    std::memset(spent_, 0, sizeof spent_); std::memset(hurt_, 0, sizeof hurt_); std::memset(broken_, 0, sizeof broken_);
    for (int s = 0; s < kSlots; ++s) { hidden_[s] = 0; posed_[s] = false; }
}
bool Guts::any() const {
    if (!stumps_.empty()) return true;
    for (const Chunk &c : chunks_) if (c.uid) return true;
    for (const Rope &r : ropes_) if (r.uid) return true;
    return false;
}
GutsStats Guts::stats() const {
    GutsStats s;
    for (const Chunk &c : chunks_) s.chunks += c.uid != 0;
    for (const Rope &r : ropes_) s.ropes += r.uid != 0;
    s.stumps = (uint32_t)stumps_.size(); s.wounds = (uint32_t)wounds_.size(); s.torn = torn_; s.marks = printed_; s.recycled = recycled_;
    return s;
}
uint64_t Guts::digest() const {
    uint64_t h = 1469598103934665603ull;
    const auto add = [&](V3 v) { for (int i = 0; i < 3; ++i) h = (h ^ (uint64_t)(int64_t)std::lround(at(v, i) * 4096.f)) * 1099511628211ull; };
    for (const Chunk &c : chunks_) if (c.uid) { add(c.p); h = (h ^ (uint64_t)c.prop) * 1099511628211ull; }
    for (const Rope &r : ropes_) if (r.uid) for (int i = 0; i < r.n; ++i) add(r.p[i]);
    for (const Wound &w : wounds_) add(w.at.p);
    return h;
}

bool Guts::spend(int slot, Prop what, int most) {
    uint8_t &n = spent_[slot][(size_t)what];
    if (n >= most) return false;
    ++n;
    return true;
}
Chunk &Guts::chunk(Prop what, float scale, V3 p, V3 v, uint32_t seed, int slot) {
    /* Of those lying still a crumb makes room before an organ does, and the older one before the newer. */
    Chunk *best = &chunks_[0]; float worth = 1e9f;
    for (Chunk &c : chunks_) {
        if (!c.uid) { best = &c; break; }
        const float w = (c.hung || c.on_slot >= 0 ? 200.f : c.rest ? 0.f : 100.f) + std::min(length(c.half), .2f) * 60.f - (float)(uid_ - c.uid) * .004f;
        if (w < worth) { worth = w; best = &c; }
    }
    if (best->uid) ++recycled_;
    *best = Chunk{};
    Dice r(seed);
    const PropInfo &info = prop_info(what);
    best->uid = uid_++; best->prop = what; best->kind = info.kind; best->scale = scale; best->p = best->prev = p; best->v = v; best->half = info.half * scale; best->seed = seed; best->slot = (int8_t)slot; best->skip = 5;
    best->q = best->prev_q = unit({r.u() - .5f, r.u() - .5f, r.u() - .5f, r.u() - .5f});
    best->w = r.ball() * std::min(34.f, (4.f + 5.f * length(v)) * clamp(.045f / std::max(.01f, length(best->half)), .35f, 1.3f));
    ++torn_;
    return *best;
}
Rope &Guts::rope(Meat k, V3 p, V3 v, int nodes, float radius, float seg, uint32_t seed, int slot) {
    /* A thread that trails behind a scrap makes room before a loop of gut does, one lying still before one that hangs, the older before the newer. */
    Rope *best = nullptr; int64_t worth = 0;
    for (Rope &c : ropes_) {
        if (!c.uid) { best = &c; break; }
        const int64_t w = (int64_t)((c.rest ? 0 : 2) + (c.kind == Meat::Gut ? 3 : c.pin[0].slot >= 0 || c.pin[1].slot >= 0 ? 2 : 0)) * 100000 + c.uid % 100000;
        if (!best || w < worth) { best = &c; worth = w; }
    }
    if (best->uid) ++recycled_;
    if (best->load) for (Chunk &c : chunks_) if (c.uid == best->load) c.hung = false;
    *best = Rope{};
    Rope &r = *best;
    r.uid = uid_++; r.kind = k; r.want = std::max(3, std::min(kRopeNodes, nodes)); r.radius = radius; r.seg = seg; r.seed = seed; r.slot = (int8_t)slot; r.push = v;
    Dice d(seed);
    r.n = k == Meat::Gut ? 3 : r.want;                 /* gut spills out over time, a strip comes off whole */
    const V3 along = normalize(v + d.ball() * (.6f * length(v)), {0, 1, 0});
    for (int i = 0; i < r.n; ++i) {
        r.p[i] = p + along * (seg * (float)i * (k == Meat::Gut ? .35f : .8f)) + d.ball() * (radius * .4f);
        r.prev[i] = r.p[i];
        r.old[i] = r.p[i] - (v * (.6f + .5f * (float)i / (float)r.n) + d.ball() * (.12f * length(v))) * kStepSec;
    }
    ++torn_;
    return r;
}
void Guts::mark(int chart, V3 p, V3 dir, float radius, float mm, float stretch, PaintKind k, uint32_t seed) {
    if (chart < 0 || !arena_ || chart >= (int)arena_->charts.size() || marks_.size() >= 176) return;
    Paint q;
    q.tick = tick_; q.chart = chart; q.kind = k; q.p = p; q.n = arena_->charts[(size_t)chart].n; q.dir = dir; q.radius = radius; q.stretch = stretch; q.seed = seed;
    q.ml = mm * 3.14159265f * radius * radius * std::max(1.f, stretch) * 1000.f;
    q.moved = true;
    marks_.push_back(q); ++printed_;
}

/* Kill moves open the body; a heavy blow tears bits off it; every blow that
 * draws blood carries a few crumbs of flesh. */
void Guts::tear(const Frame &f, const Event &e) {
    const int s = e.victim;
    if (s < 0 || s >= kSlots || e.profile.sound == (uint8_t)CueType::Steam || !finite(e.pos) || !finite(e.velocity)) return;
    if (e.act >= 0) return;
    const FighterView &w = f.fighter[s];
    Dice r((uint32_t)(e.seed ^ (e.seed >> 32)) + 77u);
    const bool kill = e.beat > 0, again = kill && (e.id == 0 || e.more), apart = kill && e.severity > 2.2f;      /* again: the game lets more blood out of the same kill */
    const Shape sh = e.profile.shape;
    const bool blunt = sh == Shape::Radial || sh == Shape::Ring, edge = sh == Shape::Sheet || sh == Shape::Fan;
    const float heavy = kill ? 1.f : clamp((e.severity - .74f) / .56f, 0.f, 1.f);      /* most blows are worth 3 to 6: .86 to 1.18 */
    const V3 n = normalize(e.normal, {0, 1, 0}), d = normalize(normalize(e.velocity, n) + V3{0, .35f + e.profile.lift * .4f, 0} + n * .5f, n);
    const float speed = clamp(e.profile.speed, 2.f, 7.f);
    /* A kill is told where it happens, not to which part. */
    int part = e.victim_part;
    if (w.mesh && (kill || part < 0)) {
        float near = 1e9f;
        for (int p = 0; p < w.mesh->parts; ++p) if (w.mesh->shape[p].valid) { const float q = to_box(w.pose[p], w.mesh->shape[p], e.pos); if (q < near) { near = q; part = p; } }
    }
    const int parts = w.mesh ? w.mesh->parts : 15;
    const Region at_ = region(part, parts);
    const bool opened = broken_[s][(size_t)Region::Trunk] >= 2;      /* in a fight nothing falls out of a belly that still holds (give) */
    const auto fling = [&](Prop k, float scale, float fast) {
        scale *= !kill ? 1.45f : k == Prop::tooth || k == Prop::eye || k == Prop::finger ? 1.5f : 1.25f;       /* seen from four metres away */
        const float a = length(prop_info(k).half) * scale;
        const V3 v = normalize(d + r.ball() * (blunt ? 1.15f : edge ? .65f : .8f), d) * (speed * fast * r.r(.35f, 1.f));
        return &chunk(k, scale, e.pos + n * (a * .4f) + r.ball() * (a * .5f + .012f), v, r.n(), s);
    };
    const auto tail = [&](const Chunk *c, int nodes, float radius, float seg) {
        Rope &t = rope(Meat::Sinew, c->p, c->v, nodes, radius, seg, r.n(), s);
        t.pin[0].chunk = c->uid; t.pin[0].hold = 1e9f;
    };
    const auto several = [&](float lo, float hi) { return (int)(r.r(lo, hi) + .5f); };
    const auto any_of = [&](std::initializer_list<Prop> l) { return l.begin()[r.n() % l.size()]; };
    const auto scrap = [&] { return any_of({Prop::scrap_a, Prop::scrap_b, Prop::scrap_c}); };
    const auto hang = [&](Rope &t, int on, V3 p, float hold) {
        if (on < 0 || !shown(w, on)) return;
        const PartShape &q = w.mesh->shape[on];
        const V3 l = into(w.pose[on], p);
        t.pin[0].slot = (int8_t)s; t.pin[0].part = (int8_t)on; t.pin[0].hold = hold;
        t.pin[0].local = {clamp(l.x, q.lo.x * .9f, q.hi.x * .9f), clamp(l.y, q.lo.y * .9f, q.hi.y * .9f), clamp(l.z, q.lo.z * .9f, q.hi.z * .9f)};
    };
    if (again) {                                           /* it keeps coming: crumbs and now and then a lump */
        if (r.u() < .55f) (void)fling(scrap(), r.r(.3f, .8f), 1.1f);
        if (e.more) {                                      /* a gush brings flesh with it, but never takes a rope from what hangs out of him */
            int spare = 0;
            for (const Rope &q : ropes_) spare += !q.uid || q.rest;
            const bool strips = spare > 12;
            for (int i = several(1, 4); i > 0; --i) (void)fling(scrap(), r.r(.35f, 1.f), 1.f);
            if (r.u() < .5f) { const Chunk *c = fling(any_of({Prop::meat_a, Prop::meat_b, Prop::meat_c}), r.r(.45f, .85f), .75f); if (r.u() < .6f && strips) tail(c, 7, r.r(.0035f, .0065f), r.r(.018f, .026f)); }
            if (r.u() < .4f && strips) hang(rope(Meat::Sinew, e.pos + r.ball() * .03f, normalize(d + r.ball() * .8f, d) * (speed * .45f), several(7, 12), r.r(.0040f, .0095f), r.r(.020f, .032f), r.n(), s), part, e.pos, r.r(1.f, 10.f));
        }
        if (r.u() < .10f) (void)fling(any_of({Prop::meat_a, Prop::meat_b, Prop::meat_c, Prop::shard_a, Prop::shard_b}), r.r(.45f, .8f), .8f);
        return;
    }
    /* crumbs */
    for (int i = (int)(e.severity * (kill ? 9.f : 8.f) + r.u()); i > 0; --i) (void)fling(scrap(), kill ? r.r(.18f, .48f) : r.r(.24f, .62f), 1.15f);
    if (!kill) {
        if (at_ == Region::Head && (heavy > .25f || sh == Shape::Rising)) for (int i = several(1.f, 3.5f + heavy * 3.f); i > 0; --i) (void)fling(Prop::tooth, 1.15f, 1.f);
        for (int i = (int)(heavy * 15.f + r.u() * 1.9f); i > 0; --i) {
            const Chunk *c = fling(r.u() < .16f ? any_of({Prop::shard_a, Prop::shard_b, Prop::shard_c}) : scrap(), r.r(.55f, 1.15f), .85f);
            if (!hard(c->kind) && r.u() < .22f) tail(c, 7, r.r(.0030f, .0055f), r.r(.016f, .024f));
        }
        /* A blow that would fell an ox opens him: flesh, and what lies under the skin at that place. */
        if (heavy > .15f) for (int i = several(1.f + heavy * 2.f, 2.f + heavy * 7.f); i > 0; --i) { const Chunk *c = fling(any_of({Prop::meat_a, Prop::meat_b, Prop::meat_c, Prop::meat_a, Prop::clot_a, Prop::fat_a}), r.r(.60f, 1.10f), .75f); if (r.u() < .45f) tail(c, 7, r.r(.0035f, .0060f), r.r(.018f, .025f)); }
        if (heavy > .3f && r.u() < (edge ? .95f : .6f)) (void)fling(Prop::hide, r.r(.5f, .85f), .7f);
        if (heavy > .5f && r.u() < heavy * .6f) (void)fling(Prop::flank, r.r(.45f, .70f), .55f);      /* a slab off the rib */
        if (heavy > .20f && r.u() < heavy * 1.8f) {
            if (at_ == Region::Trunk) {
                if (opened && r.u() < .35f) for (int i = several(1, 1.f + heavy * 1.6f); i > 0; --i) if (const Prop k = any_of({Prop::kidney, Prop::liver_torn, Prop::spleen, Prop::liver_torn}); spend(s, k, k == Prop::liver_torn ? 5 : k == Prop::kidney ? 2 : 1)) tail(fling(k, r.r(.75f, .95f), .6f), 8, .0055f, .024f);
                if (r.u() < .55f && spend(s, Prop::rib, 9)) for (int i = several(1, 2); i > 0; --i) (void)fling(Prop::rib, r.r(.7f, 1.f), .85f);
            } else if (at_ == Region::Head) {
                if (r.u() < .7f) { for (int i = several(1, 3); i > 0; --i) (void)fling(Prop::brain_piece, r.r(.40f, .75f), .8f); }
                if (r.u() < .4f && spend(s, Prop::eye, 1)) tail(fling(Prop::eye, 1.3f, .7f), 8, .0030f, .014f);
            } else if (at_ == Region::Arm) { for (int i = several(1, 2); i > 0; --i) if (spend(s, Prop::finger, 4)) (void)fling(Prop::finger, 1.1f, .95f); }
            else for (int i = several(1, 3); i > 0; --i) (void)fling(any_of({Prop::shard_a, Prop::shard_b, Prop::shard_c}), r.r(1.f, 1.6f), .9f);
        }
        if (heavy > .3f) {
            int hanging = 0;
            for (const Rope &q : ropes_) hanging += q.uid && q.pin[0].slot == s;
            if (hanging < 9 && r.u() < heavy * 1.4f) hang(rope(Meat::Sinew, e.pos, d * (speed * .3f), several(5, 9), r.r(.0040f, .0085f), r.r(.018f, .027f), r.n(), s), part, e.pos, r.r(8.f, 40.f));
            if (opened && at_ == Region::Trunk && heavy > .35f && hanging < 12 && r.u() < .05f + heavy * .1f) hang(rope(Meat::Gut, e.pos, d * (speed * .22f), several(11, 24), r.r(.0180f, .0225f), .042f, r.n(), s), part, e.pos, r.r(8.f, 30.f));
            if (opened && at_ == Region::Trunk && heavy > .5f && r.u() < heavy * .075f) (void)rope(Meat::Gut, e.pos + n * .03f, normalize(d + r.ball() * .5f, d) * (speed * .5f), several(8, 16), r.r(.0175f, .0215f), .042f, r.n(), s);      /* and a length of it flies */
        }
        return;
    }
    /* A kill. The place it hits gives most, the opened trunk gives the rest. */
    const bool climax = e.beat > 1;
    if (at_ == Region::Head || apart) {
        if (spend(s, Prop::brain, 1)) { if (climax || r.u() < .5f) tail(fling(Prop::brain, 1.f, .42f), 8, .0060f, .024f); for (int i = several(2, 4); i > 0; --i) (void)fling(Prop::brain_piece, r.r(.55f, 1.f), .75f); }
        for (int i = several(1, 2.4f); i > 0; --i) if (spend(s, Prop::skull_piece, 3)) (void)fling(Prop::skull_piece, r.r(.7f, 1.f), .7f);
        if (r.u() < .75f && spend(s, Prop::jaw, 1)) tail(fling(Prop::jaw, 1.f, .55f), 7, .0050f, .022f);
        for (int i = several(1, 2); i > 0; --i) if (spend(s, Prop::eye, 2)) tail(fling(Prop::eye, 1.f, .6f), 7, .0028f, .014f);
        for (int i = several(4, 10); i > 0; --i) if (spend(s, Prop::tooth, 16)) (void)fling(Prop::tooth, 1.f, 1.f);
        if (r.u() < .6f) (void)fling(Prop::hide, r.r(.6f, .85f), .6f);
    }
    if (at_ == Region::Arm || apart) {
        if (spend(s, Prop::hand, 1)) tail(fling(Prop::hand, 1.f, .55f), 6, .0050f, .020f);
        for (int i = several(1, 4); i > 0; --i) if (spend(s, Prop::finger, 7)) (void)fling(Prop::finger, 1.f, .95f);
    }
    if (at_ == Region::Leg || apart) {
        if (spend(s, Prop::femur, 2)) tail(fling(Prop::femur, 1.f, .45f), 8, .0060f, .024f);
        (void)fling(Prop::flank, r.r(.7f, .95f), .5f);
    }
    if (at_ == Region::Trunk || climax) {
        const Prop inside[] = {Prop::heart, Prop::liver, Prop::stomach, Prop::lung, Prop::kidney, Prop::lung, Prop::kidney};
        int left = at_ == Region::Trunk ? several(3, 5) : several(2, 3);
        for (uint32_t i = 0, from = r.n(); i < 7 && left > 0; ++i) {
            const Prop k = inside[(from + i) % 7u];
            if (!spend(s, k, k == Prop::lung || k == Prop::kidney ? 2 : 1)) continue;
            const Chunk *c = fling(k, 1.f, .48f); --left;
            if (r.u() < .55f) tail(c, several(6, 10), r.r(.0040f, .0070f), .022f);
        }
        if (spend(s, Prop::guts, 1) && !(gut_pieces_++ & 1u)) (void)fling(Prop::guts, r.r(.9f, 1.1f), .30f);
        if (spend(s, Prop::ribs, 1)) (void)fling(Prop::ribs, 1.f, .5f);
        for (int i = several(1, 3); i > 0; --i) if (spend(s, Prop::rib, 5)) (void)fling(Prop::rib, r.r(.8f, 1.f), .85f);
        if (climax && r.u() < .7f && spend(s, Prop::spine, 1)) tail(fling(Prop::spine, 1.f, .38f), 9, .0060f, .024f);
        else for (int i = several(1, 3); i > 0; --i) if (spend(s, Prop::vertebra, 4)) (void)fling(Prop::vertebra, r.r(.9f, 1.f), .8f);
        const int belly = shown(w, 0) ? 0 : shown(w, 7) ? 7 : part;
        hang(rope(Meat::Gut, e.pos, d * (speed * .28f), several(22, 30), r.r(.0215f, .0270f), .050f, r.n(), s), belly, e.pos, r.r(3.f, 9.f));
        if (climax && !(gut_strands_++ & 1u)) (void)rope(Meat::Gut, e.pos + r.ball() * .04f, normalize(d + r.ball() * .8f, d) * (speed * .42f), several(14, 26), r.r(.0185f, .0240f), .046f, r.n(), s);
        (void)fling(Prop::flank, r.r(.8f, 1.f), .5f);
    }
    for (int i = several(3, 6) + (blunt ? 2 : 0); i > 0; --i) { const Chunk *c = fling(any_of({Prop::meat_a, Prop::meat_b, Prop::meat_c}), r.r(.55f, 1.f), .75f); if (r.u() < .4f) tail(c, 7, r.r(.0035f, .0065f), r.r(.018f, .026f)); }
    for (int i = several(4, 9); i > 0; --i) (void)fling(scrap(), r.r(.5f, 1.1f), 1.f);
    for (int i = several(3, 6); i > 0; --i) (void)fling(any_of({Prop::shard_a, Prop::shard_b, Prop::shard_c}), r.r(.6f, 1.f), 1.f);
    for (int i = several(3, 7); i > 0; --i) hang(rope(Meat::Sinew, e.pos + r.ball() * .03f, normalize(d + r.ball() * .8f, d) * (speed * .45f), several(7, 12), r.r(.0040f, .0105f), r.r(.020f, .032f), r.n(), s), part, e.pos, r.r(.6f, 14.f));
    /* An artery that goes on pumping. */
    artery(f, s, e.pos, normalize(n + d * .6f + V3{0, .3f, 0}, n), r.n());
}
void Guts::artery(const Frame &f, int s, V3 at_, V3 out, uint32_t seed, float since) {
    const FighterView &w = f.fighter[s];
    if (!w.mesh || (int)stumps_.size() >= kMaxStumps) return;
    float near = .30f; int on = -1;
    for (int p = 0; p < w.mesh->parts; ++p) if (shown(w, p)) { const float q = to_box(w.pose[p], w.mesh->shape[p], at_); if (q < near) { near = q; on = p; } }
    if (on < 0) return;
    Stump t; t.slot = s; t.part = on; t.lost = -1; t.prop = Prop::Count; t.radius = .02f; t.seed = seed; t.age = since; t.local = into(w.pose[on], at_); t.axis = normalize(dir_in(w.pose[on], out)); stumps_.push_back(t);
}
/* Ties a piece to a part, its flattest side outwards. */
void Guts::pin(Chunk &c, const Frame &f, int slot, int part, V3 local, V3 out, float hold) {
    const Pose &q = f.fighter[slot].pose[part];
    const int flat = c.half.x <= c.half.y && c.half.x <= c.half.z ? 0 : c.half.y <= c.half.z ? 1 : 2;
    const V3 a = turn(c.q, V3{flat == 0 ? 1.f : 0.f, flat == 1 ? 1.f : 0.f, flat == 2 ? 1.f : 0.f});
    c.q = c.prev_q = unit(mul(between(a, normalize(out)), c.q));
    c.on_slot = (int8_t)slot; c.on_part = (int8_t)part; c.hold = hold; c.at = local; c.at_q = unit(mul(back(turn_of(q)), c.q));
    c.p = c.prev = out_of(q, local); c.v = c.w = V3{0, 0, 0};
}

/* The spine that comes along with a head: its upper end in the neck, its front where the face is, the rest straight down
 * out of him. In every head y is up, z the front and the neck joint the origin; the model stands the same way. */
void Guts::trail(Chunk &c, const Frame &f, int slot, float hold) {
    const FighterView &w = f.fighter[slot];
    const int head = w.mesh->parts - 1;
    c.on_slot = (int8_t)slot; c.on_part = (int8_t)head; c.hold = hold; c.at = V3{0, 0, 0}; c.at_q = Quat{};
    c.root = 7; c.tip = V3{-.05f * c.half.x, .74f * c.half.y, .06f * c.half.z};      /* the top vertebra; what is above it is in the skull */
    c.in = !apart(w, head, c.root);
    ride(c, w.pose[head], c.swing, c.p, c.q);
    c.prev = c.p; c.prev_q = c.q; c.v = c.w = V3{0, 0, 0};
}

/* What a kill's timeline says happens now. The liquid has its own share of the event; here the solid pieces come out. */
void Guts::act(const Frame &f, const Event &e) {
    const int s = e.victim, k = e.attacker;
    if (e.act < 0 || (size_t)e.act >= kill_book().beats() || s < 0 || s >= kSlots || !finite(e.pos) || !finite(e.velocity)) return;
    const GoreBeat &b = kill_book().beat(e.act);
    const FighterView &w = f.fighter[s];
    Dice r((uint32_t)(e.seed ^ (e.seed >> 32)) + 177u);
    const float fast = length(e.velocity);
    const V3 d = normalize(e.velocity, {0, 1, 0});
    const int part = e.victim_part;
    const bool body = !b.floor && shown(w, part), hand = !b.floor && k >= 0 && k < kSlots && shown(f.fighter[k], e.attacker_part);
    /* Floor vents fan out around the fighter. Keep the spread tangent to
     * the floor at birth and turn inward throws away from the silhouette. */
    const V3 offset = e.pos - w.pose[0].t;
    const V3 radial = normalize({offset.x, 0, offset.z}, {1, 0, 0});
    const auto erupt = [&](V3 &p, V3 &v) {
        const V3 side{-radial.z, 0, radial.x};
        p = e.pos + side * clamp(dot(p - e.pos, side), -.09f, .09f);
        const float outward = std::fabs(dot(v, radial));
        v = v + radial * (std::max(.16f * fast, outward) - dot(v, radial));
        v.y = std::max(.58f * fast, v.y);
    };
    const auto each = [&](const std::vector<GorePiece> &l, auto &&fn) {
        for (const GorePiece &q : l) {
            const int n = q.lo + (int)(r.u() * (float)(q.hi - q.lo + 1));
            for (int i = 0; i < n; ++i) if (r.u() < q.chance) fn(q.of[r.n() % q.of.size()], q.scale * r.r(.88f, 1.1f));
        }
    };
    const auto tail = [&](const Chunk &c, float often) {      /* threads of what held it */
        if (hard(c.kind) || length(c.half) < .05f || r.u() > often) return;
        Rope &t = rope(Meat::Sinew, c.p, c.v, (int)r.r(5.5f, 10.f), r.r(.0035f, .0065f), r.r(.018f, .026f), r.n(), s);
        t.pin[0].chunk = c.uid; t.pin[0].hold = 1e9f;
    };
    each(b.toss, [&](Prop q, float scale) {
        if (prop_info(q).kind == Meat::Gut && (gut_pieces_++ & 1u)) return;
        const float a = length(prop_info(q).half) * scale;
        V3 v = (d + r.ball() * b.spread) * (fast * r.r(.45f, 1.1f));
        V3 p = e.pos + r.ball() * (a * .5f + .03f);
        if (b.floor) erupt(p, v);
        tail(chunk(q, scale, p, v, r.n(), s), .3f);
    });
    if (hand) each(b.hold, [&](Prop q, float scale) {
        const PartShape &h = f.fighter[k].mesh->shape[e.attacker_part];
        Chunk &c = chunk(q, scale, e.pos, V3{0, 0, 0}, r.n(), s);
        const V3 l = palm(h);
        pin(c, f, k, e.attacker_part, l + normalize(l, {0, -1, 0}) * (std::min(c.half.x, std::min(c.half.y, c.half.z)) * .4f), dir_out(f.fighter[k].pose[e.attacker_part], normalize(l, {0, -1, 0})), b.hold_for * r.r(.95f, 1.05f));
        for (int i = 0; i < 2; ++i) tail(c, 1.f);
    });
    if (body) each(b.stick, [&](Prop q, float scale) {
        const V3 go = normalize(d + r.ball() * (b.spread * .8f), d), l = normalize(dir_in(w.pose[part], go));
        Chunk &c = chunk(q, scale, e.pos, V3{0, 0, 0}, r.n(), s);
        if (q == Prop::spine_long && w.mesh->parts >= 9 && part == w.mesh->parts - 1) { trail(c, f, s, b.stick_for); return; }
        pin(c, f, s, part, skin_at(w.mesh->shape[part], l) - l * (std::min(c.half.x, std::min(c.half.y, c.half.z)) * .25f), go, b.stick_for * r.r(.7f, 1.2f));
    });
    for (const GoreRope &q : b.ropes) for (int n = q.lo + (int)(r.u() * (float)(q.hi - q.lo + 1)); n > 0; --n) {
        if (q.kind == Meat::Gut && !q.pulled && (gut_strands_++ & 1u)) continue;
        const int nodes = (int)r.r(q.nodes_lo, (float)q.nodes_hi + .99f);
        const bool gut = q.kind == Meat::Gut;
        const float radius = q.radius * r.r(.88f, 1.12f), seg = gut ? radius * 2.1f : std::max(.018f, radius * 3.2f);
        V3 p = e.pos + r.ball() * .03f;
        V3 v = (d + r.ball() * (b.spread * .8f)) * (fast * r.r(.35f, .75f));
        if (b.floor) erupt(p, v);
        Rope &t = rope(q.kind, p, v, nodes, radius, seg, r.n(), s);
        if (body && !q.loose) {
            const V3 l = normalize(dir_in(w.pose[part], normalize(d + r.ball() * .4f, d)));
            t.pin[0].slot = (int8_t)s; t.pin[0].part = (int8_t)part; t.pin[0].hold = q.hold * r.r(.8f, 1.2f); t.pin[0].local = skin_at(w.mesh->shape[part], l) - l * (radius * .8f);
        }
        if (hand && q.pulled) {                               /* from the wound to his fist, and more of it comes as he pulls */
            const FighterView &by = f.fighter[k];
            t.pin[1].slot = (int8_t)k; t.pin[1].part = e.attacker_part; t.pin[1].hold = b.hold_for * r.r(.95f, 1.05f); t.pin[1].local = palm(by.mesh->shape[e.attacker_part]);
            const V3 a = t.pin[0].slot >= 0 ? out_of(w.pose[part], t.pin[0].local) : e.pos, z = out_of(by.pose[e.attacker_part], t.pin[1].local);
            t.n = std::max(3, std::min(kRopeNodes, (int)(length(z - a) / seg) + 3)); t.want = std::max(t.want, t.n);
            for (int i = 0; i < t.n; ++i) t.p[i] = t.old[i] = t.prev[i] = mix(a, z, (float)i / (float)(t.n - 1)) + r.ball() * (radius * .3f);
        }
    }
    if (!b.floor && b.artery) artery(f, s, e.pos, normalize(d + V3{0, .3f, 0}, d), r.n());
}

/* A beating adds up. Head, trunk, arms and legs each keep count of what they took, the
 * belly a share of everything, and at certain points something there gives way: it
 * stays so until the round ends. */
void Guts::maul(const Frame &f, const Event &e) {
    const int s = e.victim;
    if (s < 0 || s >= kSlots || e.act >= 0 || e.beat > 0 || e.profile.sound == (uint8_t)CueType::Steam || !finite(e.pos) || !finite(e.velocity)) return;
    const FighterView &w = f.fighter[s];
    if (!shown(w, e.victim_part) || w.mesh->parts < 9) return;
    const float took = clamp(e.severity, .3f, 2.f);
    const Region where = region(e.victim_part, w.mesh->parts);
    hurt_[s][(size_t)where] += took;
    if (where != Region::Trunk) { give(f, e, e.victim_part); hurt_[s][(size_t)Region::Trunk] += took * .5f; }
    Event b = e;
    b.victim_part = 7; b.seed ^= 0x5bd1e995u; b.severity = 1;
    if (!shown(w, 7) || !w.mesh->shape[7].valid) return;
    b.normal = dir_out(w.pose[7], V3{0, 0, 1}); b.velocity = b.normal * 4.f + V3{0, 1, 0};
    b.pos = out_of(w.pose[7], V3{0, w.mesh->shape[7].lo.y + .1f, w.mesh->shape[7].hi.z * .9f});
    /* The belly holds out long, and only a blow to the body itself opens it. */
    if (broken_[s][(size_t)Region::Trunk] >= 1 && where != Region::Trunk) return;
    give(f, b, 7);
}
void Guts::give(const Frame &f, const Event &e, int part) {
    const int s = e.victim;
    const FighterView &w = f.fighter[s];
    const Region where = region(part, w.mesh->parts);
    static constexpr float k_gives[4][5] = {{1.0f, 2.4f, 4.2f, 6.4f, 1e9f}, {1.1f, 11.7f, 15.2f, 18.7f, 22.7f}, {1.0f, 2.4f, 4.4f, 1e9f, 1e9f}, {1.0f, 2.4f, 4.4f, 1e9f, 1e9f}};
    float &hurt = hurt_[s][(size_t)where];
    uint8_t &broken = broken_[s][(size_t)where];
    Dice r((uint32_t)(e.seed ^ (e.seed >> 32)) * 7u + 991u);
    const V3 n = normalize(e.normal, {0, 1, 0}), d = normalize(normalize(e.velocity, n) + n * .8f + V3{0, .3f, 0}, n);
    /* A heavy one always lets it spurt for a moment. */
    if (e.severity > 1.02f) artery(f, s, e.pos, d, r.n(), 6.2f);
    const int last = where == Region::Trunk ? 5 : where == Region::Head ? 4 : 3;
    const bool more = broken >= last;
    if (more) {                                  /* nothing left to break: every few blows another handful comes out */
        if (hurt < k_gives[(size_t)where][last - 1] + (where == Region::Trunk ? 5.f : 2.2f)) return;
        hurt = k_gives[(size_t)where][last - 1];
    } else if (hurt < k_gives[(size_t)where][broken]) return;
    else {
        if (where == Region::Trunk) hurt = k_gives[(size_t)where][broken];      /* what piled up while his body was spared does not open him all at once */
        ++broken;
    }
    ++torn_;
    const PartShape &q = w.mesh->shape[part];
    const auto out_at = [&](float wide) { return normalize(dir_in(w.pose[part], normalize(n + d * .3f + r.ball() * wide, n))); };
    const auto stick = [&](Prop k, float scale, float deep) {
        const V3 l = out_at(.35f);
        Chunk &c = chunk(k, scale, e.pos, V3{0, 0, 0}, r.n(), s);
        pin(c, f, s, part, skin_at(q, l) - l * (std::min(c.half.x, std::min(c.half.y, c.half.z)) * deep), dir_out(w.pose[part], l), 1e9f);
        return &c;
    };
    int hanging = 0, looped = 0;
    for (const Rope &t : ropes_) { hanging += t.uid && t.pin[0].slot == s; looped += t.uid && t.kind == Meat::Gut && t.pin[0].slot == s && t.pin[1].slot == s; }
    const auto hang = [&](Meat k, int nodes, float radius, float seg) {
        const V3 l = out_at(.4f);
        Rope &t = rope(k, e.pos, d * r.r(1.f, 2.2f), nodes, radius, seg, r.n(), s);
        t.pin[0].slot = (int8_t)s; t.pin[0].part = (int8_t)part; t.pin[0].hold = ++hanging > 22 ? .15f : 1e9f; t.pin[0].local = skin_at(q, l) - l * (radius * .8f);
        return &t;
    };
    const auto fly = [&](Prop k, float scale) { return &chunk(k, scale, e.pos + r.ball() * .04f + n * .04f, normalize(d + r.ball() * .7f, d) * r.r(1.8f, 5.f), r.n(), s); };
    const auto trail = [&](const Chunk *c) { Rope &t = rope(Meat::Sinew, c->p, c->v, 7, r.r(.0035f, .0060f), .022f, r.n(), s); t.pin[0].chunk = c->uid; t.pin[0].hold = 1e9f; };
    const auto any_of = [&](std::initializer_list<Prop> l) { return l.begin()[r.n() % l.size()]; };
    const auto meat = [&] { return any_of({Prop::meat_a, Prop::meat_b, Prop::meat_c}); };
    const auto shard = [&] { return any_of({Prop::shard_a, Prop::shard_b, Prop::shard_c}); };
    const auto b_out = [&] { return normalize(n + V3{0, .35f, 0}); };
    for (int i = 0; i < 14; ++i) (void)fly(any_of({Prop::scrap_a, Prop::scrap_b, Prop::scrap_c}), r.r(.4f, 1.f));
    for (int i = 0; i < 3; ++i) trail(fly(meat(), r.r(.5f, .85f)));
    artery(f, s, e.pos, d, r.n(), 1.5f);
    /* In every body z is the front, y up and x across: the face and the belly are where they should be, wherever he was hit. */
    const V3 lo = q.lo, tall = q.hi - q.lo;
    const auto place = [&](float x, float y, float z) { return V3{x * q.hi.x, lo.y + y * tall.y, z * q.hi.z}; };
    const auto set = [&](Prop k, float scale, V3 l, V3 out) { Chunk &c = chunk(k, scale, e.pos, V3{0, 0, 0}, r.n(), s); pin(c, f, s, part, l, dir_out(w.pose[part], normalize(out)), 1e9f); return &c; };
    const auto from = [&](Rope *t, V3 l) { t->pin[0].local = l; const V3 a = out_of(w.pose[part], l), m = a - t->p[0]; for (int i = 0; i < t->n; ++i) { t->p[i] = t->p[i] + m; t->old[i] = t->p[i]; t->prev[i] = t->p[i]; } return t; };
    const auto gash = [&](V3 l, V3 out, float radius, float wide, V3 along = {1, .15f, 0}) {
        if (wounds_.size() >= (size_t)kMaxWounds) wounds_.erase(wounds_.begin());
        Wound o;
        o.generation = w.generation; o.at.tick = tick_; o.at.slot = (int8_t)s; o.at.part = (int8_t)part; o.at.seed = r.n(); o.at.event = e.id;
        o.at.p = l; o.at.n = normalize(out); o.at.dir = along; o.at.radius = radius; o.at.stretch = wide; o.at.ml = 1;
        wounds_.push_back(o);
    };
    /* A loop out of the belly and back into it. One end alone would hang on him like a tail. */
    const auto loop = [&](float x0, float x1, int nodes) {
        const float radius = r.r(.0205f, .0240f);
        const V3 a = place(x0, .25f, .92f), z = place(x1, .28f, .92f);
        Rope *t = from(hang(Meat::Gut, nodes, radius, radius * 2.05f), a);
        t->pin[0].hold = ++looped > 3 ? .15f : 1e9f;       /* the belly opens late: the sinews that hang by then must not make its loops drop off */
        t->pin[1] = t->pin[0]; t->pin[1].local = z;
        t->n = t->want = nodes;
        const V3 aw = out_of(w.pose[part], a), zw = out_of(w.pose[part], z), out = dir_out(w.pose[part], V3{0, 0, 1});
        const float drop = .42f * t->seg * (float)nodes;
        for (int i = 0; i < nodes; ++i) { const float u = (float)i / (float)(nodes - 1), sag = 4.f * u * (1.f - u); t->p[i] = t->old[i] = t->prev[i] = mix(aw, zw, u) + V3{0, -drop * sag, 0} + out * (.05f * sag) + r.ball() * (radius * .2f); }
    };
    if (where == Region::Head) {
        const float side = r.u() < .5f ? -1.f : 1.f;
        if (broken == 1) {                                 /* an eye comes out and stays on its nerve */
            for (int i = 0; i < 5; ++i) (void)fly(Prop::tooth, 1.2f);
            gash(place(side * .38f, .56f, .95f), V3{0, 0, 1}, .022f, 1.2f);
            if (spend(s, Prop::eye, 2)) {
                Rope *t = from(hang(Meat::Sinew, 7, .0042f, .013f), place(side * .38f, .56f, .93f));
                Chunk &c = chunk(Prop::eye, 1.5f, e.pos + n * .05f, d * 1.5f, r.n(), s);
                c.hung = true; t->load = c.uid;
            }
        } else if (broken == 2) {                          /* the cheek hangs off */
            for (int i = 0; i < 7; ++i) (void)fly(Prop::tooth, 1.2f);
            gash(place(side * .55f, .30f, .80f), V3{side * .7f, 0, 1}, .038f, 1.5f);
            (void)set(meat(), .50f, place(side * .60f, .26f, .82f), V3{side * .8f, -.2f, 1}); for (int i = 0; i < 3; ++i) (void)from(hang(Meat::Sinew, (int)r.r(5, 9), r.r(.0045f, .0085f), .017f), place(side * r.r(.3f, .7f), r.r(.20f, .36f), .86f)); (void)fly(Prop::hide, .6f);
        } else if (broken == 3) {                          /* and then the skull is open */
            gash(place(side * .3f, .96f, .25f), V3{side * .4f, 1, .2f}, .055f, 1.2f);
            (void)set(Prop::brain_piece, .85f, place(side * .30f, .94f, .28f), V3{side * .4f, 1, .2f}); (void)set(Prop::brain_piece, .65f, place(side * .05f, .95f, .05f), V3{0, 1, 0});
            for (int i = 0; i < 3; ++i) (void)fly(Prop::brain_piece, r.r(.5f, .8f));
            if (spend(s, Prop::skull_piece, 3)) (void)fly(Prop::skull_piece, 1.f);
            Rope *t = from(hang(Meat::Sinew, 6, .0065f, .018f), place(side * .5f, .90f, .1f));          /* his scalp hangs beside it */
            Chunk &c = chunk(Prop::hide, .55f, e.pos + n * .05f, d, r.n(), s);
            c.hung = true; t->load = c.uid;
        } else if (!more) {                                /* the jaw comes off its hinge, the tongue after it */
            gash(place(0, .14f, .92f), V3{0, -.4f, 1}, .046f, 1.6f);
            if (spend(s, Prop::jaw, 1)) { Rope *t = from(hang(Meat::Sinew, 5, .0085f, .016f), place(side * .5f, .16f, .75f)); Chunk &c = chunk(Prop::jaw, 1.05f, e.pos + n * .05f, d, r.n(), s); c.hung = true; t->load = c.uid; }
            if (spend(s, Prop::tongue, 1)) (void)set(Prop::tongue, .95f, place(0, .12f, .95f), V3{0, -.7f, 1});
            for (int i = 0; i < 4; ++i) (void)from(hang(Meat::Sinew, (int)r.r(6, 11), r.r(.0045f, .0085f), .018f), place(r.r(-.6f, .6f), r.r(.05f, .18f), .85f));
            for (int i = 0; i < 9; ++i) (void)fly(Prop::tooth, 1.25f);
            artery(f, s, out_of(w.pose[part], place(0, .05f, .6f)), n, r.n());
        } else {                                           /* mash */
            for (int i = 0; i < 4; ++i) (void)fly(i & 1 ? Prop::brain_piece : meat(), r.r(.5f, .85f));
            for (int i = 0; i < 4; ++i) (void)fly(i & 1 ? Prop::tooth : shard(), 1.2f);
        }
    } else if (where == Region::Trunk && part == 7) {
        if (broken == 1) {                                 /* ribs through the skin */
            const float side = r.u() < .5f ? -1.f : 1.f;
            gash(place(side * .45f, .46f, .92f), V3{side * .5f, 0, 1}, .075f, 1.3f);
            for (int i = 0; i < 3; ++i) (void)set(Prop::rib, r.r(1.f, 1.25f), place(side * r.r(.35f, .6f), .36f + .10f * (float)i, .90f), V3{side * r.r(.4f, 1.1f), r.r(-.2f, .3f), 1});
            (void)set(meat(), .7f, place(side * .48f, .44f, .84f), V3{side * .5f, 0, 1});
            for (int i = 0; i < 3; ++i) (void)from(hang(Meat::Sinew, (int)r.r(6, 10), r.r(.0050f, .0085f), .022f), place(side * r.r(.3f, .65f), r.r(.32f, .5f), .92f));
        } else if (broken == 2) {                          /* the belly gives */
            gash(place(0, .26f, .95f), V3{0, 0, 1}, .085f, 1.9f);
            (void)set(Prop::guts, .66f, place(0, .22f, .84f), V3{0, -.1f, 1}); loop(-.42f, .22f, 13);
            if (spend(s, Prop::kidney, 2)) trail(fly(Prop::kidney, .95f));
        } else if (broken == 3) {
            loop(-.50f, .40f, 18);
            if (spend(s, Prop::stomach, 1)) { Rope *t = from(hang(Meat::Sinew, 7, .0080f, .024f), place(-.25f, .26f, .92f)); Chunk &c = chunk(Prop::stomach, .85f, e.pos + n * .08f, d, r.n(), s); c.hung = true; t->load = c.uid; }
            if (spend(s, Prop::liver, 1)) trail(fly(Prop::liver, .95f));
        } else if (broken == 5 && !more) {                 /* the chest splits, and his heart hangs out of it and has not noticed */
            gash(place(.06f, .60f, .95f), V3{0, 0, 1}, .085f, 2.1f, {.12f, 1, 0});
            (void)set(Prop::ribs, .72f, place(-.18f, .58f, .72f), V3{-.3f, 0, 1}); (void)set(meat(), .8f, place(.30f, .50f, .80f), V3{.5f, 0, 1});
            for (int i = 0; i < 4; ++i) (void)set(Prop::rib, r.r(1.f, 1.3f), place(r.r(-.45f, .45f), r.r(.42f, .74f), .88f), V3{r.r(-1.1f, 1.1f), r.r(-.3f, .4f), 1});
            if (spend(s, Prop::heart, 1)) { Rope *t = from(hang(Meat::Sinew, 7, .0125f, .021f), place(.10f, .60f, .95f)); Chunk &c = chunk(Prop::heart_torn, 1.1f, e.pos + n * .08f, d, r.n(), s); c.hung = true; t->load = c.uid; }
            if (spend(s, Prop::lung, 2)) trail(fly(Prop::lung, .95f));
            for (int i = 0; i < 5; ++i) (void)fly(i & 1 ? shard() : meat(), r.r(.6f, 1.f));
            artery(f, s, out_of(w.pose[part], place(.08f, .60f, .95f)), b_out(), r.n());
        } else {
            loop(-.45f, .50f, 24);
            if (!(gut_pieces_++ & 1u)) (void)fly(Prop::guts, .85f);
            for (int i = 0; i < 4; ++i) (void)fly(meat(), r.r(.7f, 1.f));
        }
    } else {                                               /* the bone comes through, then the flesh goes */
        const Chunk *c = stick(shard(), broken == 1 ? 1.9f : 2.3f, -.4f);
        (void)c;
        (void)hang(Meat::Sinew, (int)r.r(6, 10), r.r(.0060f, .0090f), .019f); (void)hang(Meat::Sinew, (int)r.r(5, 8), r.r(.0040f, .0065f), .019f);
        if (broken == 2) { (void)stick(meat(), .55f, .5f); (void)fly(Prop::hide, .6f); }
        if (where == Region::Arm) for (int i = 0; i < 2; ++i) if (spend(s, Prop::finger, 4)) (void)fly(Prop::finger, 1.15f);
        for (int i = 0; i < 3; ++i) (void)fly(shard(), r.r(1.f, 1.6f));
        if (broken == 3) {                                 /* stripped along its length, down to the bone */
            const int up = tall.x >= tall.y && tall.x >= tall.z ? 0 : tall.y >= tall.z ? 1 : 2;
            const V3 along{up == 0 ? 1.f : 0.f, up == 1 ? 1.f : 0.f, up == 2 ? 1.f : 0.f};
            V3 l = dir_in(w.pose[part], n); l = normalize(l - along * dot(l, along), {.3f, .5f, .8f});
            const float thin = std::min(up == 0 ? tall.y : tall.x, up == 2 ? tall.y : tall.z) * .5f;
            if (!more) gash(skin_at(q, l), l, clamp(thin * .85f, .02f, .06f), 2.8f, along);
            Rope *t = hang(Meat::Sinew, 6, .0060f, .017f);
            Chunk &x = chunk(Prop::hide, .55f, e.pos + n * .04f, d, r.n(), s);
            x.hung = true; t->load = x.uid;
            for (int i = 0; i < 4; ++i) (void)fly(i & 1 ? Prop::hide : meat(), r.r(.5f, .8f));
        }
    }
}

/* What a blow leaves behind: scraped, cut or beaten open, down to the bone. */
void Guts::open(const Frame &f, const Event &e) {
    const int s = e.victim;
    if (s < 0 || s >= kSlots || e.profile.sound == (uint8_t)CueType::Steam || (e.act < 0 && e.beat > 0 && (e.id == 0 || e.more)) || !finite(e.pos) || !finite(e.velocity)) return;
    const FighterView &w = f.fighter[s];
    const GoreBeat *const b = e.act >= 0 && (size_t)e.act < kill_book().beats() ? &kill_book().beat(e.act) : nullptr;
    if (!w.live || !w.mesh || (b && (b->floor || b->wound <= 0))) return;
    if (wounds_.size() >= (size_t)kMaxWounds) wounds_.erase(wounds_.begin());
    const bool kill = e.beat > 0;
    float near = kill ? .5f : .25f; int part = (!kill || b) && shown(w, e.victim_part) ? e.victim_part : -1;
    if (part < 0) for (int p = 0; p < w.mesh->parts; ++p) if (shown(w, p)) { const float q = to_box(w.pose[p], w.mesh->shape[p], e.pos); if (q < near) { near = q; part = p; } }
    if (part < 0) return;
    Dice r((uint32_t)(e.seed ^ (e.seed >> 32)) * 31u + 5u);
    const Shape sh = e.profile.shape;
    const bool edge = sh == Shape::Sheet || sh == Shape::Fan;
    const float hit = clamp((e.severity - .45f) / 1.1f, 0.f, 1.f);
    const PartShape &q = w.mesh->shape[part];
    const Pose &pose = w.pose[part];
    const V3 thick = q.hi - q.lo, mid = (q.lo + q.hi) * .5f;
    const float limb = std::max(.03f, .5f * std::min(thick.x, std::min(thick.y, thick.z)));
    Wound o;
    o.generation = w.generation;
    Paint &a = o.at;
    a.tick = tick_; a.slot = (int8_t)s; a.part = (int8_t)part; a.seed = r.n(); a.event = e.id;
    a.p = into(pose, e.pos);
    a.n = normalize(normalize(dir_in(pose, e.normal)) + normalize(a.p - mid) * .6f);
    a.dir = dir_in(pose, normalize(e.velocity - e.normal * dot(e.velocity, e.normal), V3{0, 1, 0}) + r.ball() * .35f);
    a.radius = std::min(limb * .85f, kill ? r.r(.050f, .085f) : edge ? r.r(.0110f, .0170f) * (1 + hit * .7f) : r.r(.0190f, .0300f) * (1 + hit * .9f));
    a.stretch = edge ? r.r(3.2f, 6.f) : kill ? r.r(1.2f, 1.9f) : r.r(1.f, 1.6f);
    if (b) {
        a.radius = std::min(limb * 1.05f, b->wound * r.r(.85f, 1.15f));
        a.stretch = b->stretch;
        // Keep the cut on the authored joint or offset, even in a grapple
        // where a different limb is pressed against the wound.
        const V3 radial = a.p - mid;
        const V3 l = length(radial) > .02f ? normalize(radial) : normalize(dir_in(pose, normalize(e.velocity, e.normal)));
        a.p = skin_at(q, l); a.n = l;
    }
    a.ml = b ? b->deep : kill ? 1.f : clamp((edge ? .46f : .36f) + hit * .6f + r.r(-.05f, .12f), .1f, 1.f);
    wounds_.push_back(o);
}

/* The game takes a limb off by hiding its parts. What stays gets a raw end. */
void Guts::sever(const Frame &f) {
    for (int s = 0; s < kSlots; ++s) {
        const FighterView &w = f.fighter[s];
        const uint32_t now = w.hidden ^ w.unsure;
        const bool other = generation_[s] != w.generation;
        if (!w.mesh || !w.live || other) {
            for (Rope &r : ropes_) for (Pin &p : r.pin) if (p.slot == s) p = Pin{};
            for (Chunk &c : chunks_) if (c.on_slot == s) { c.on_slot = -1; if (c.in) c = Chunk{}; }
            stumps_.erase(std::remove_if(stumps_.begin(), stumps_.end(), [&](const Stump &q) { return q.slot == s; }), stumps_.end());
            if (other) { std::memset(spent_[s], 0, sizeof spent_[s]); std::memset(hurt_[s], 0, sizeof hurt_[s]); std::memset(broken_[s], 0, sizeof broken_[s]); }
            generation_[s] = w.generation; hidden_[s] = now;
            continue;
        }
        const uint32_t gone = now & ~hidden_[s], back = hidden_[s] & ~now;
        hidden_[s] = now;
        if (back) stumps_.erase(std::remove_if(stumps_.begin(), stumps_.end(), [&](const Stump &q) { return q.slot == s && q.lost >= 0 && ((back >> q.lost) & 1u); }), stumps_.end());
        if (!gone || f.finisher != s) continue;               /* parts blink out for the camera too */
        for (Rope &r : ropes_) for (Pin &p : r.pin) if (p.slot == s && ((gone >> p.part) & 1u)) p = Pin{};
        stumps_.erase(std::remove_if(stumps_.begin(), stumps_.end(), [&](const Stump &q) { return q.slot == s && ((gone >> q.part) & 1u); }), stumps_.end());
        for (int h = 0; h < w.mesh->parts && (int)stumps_.size() < kMaxStumps; ++h) {
            if (!((gone >> h) & 1u) || !w.mesh->shape[h].valid) continue;
            const V3 joint = w.pose[h].t;
            float best = .10f; int keep = -1;
            for (int p = 0; p < w.mesh->parts; ++p) if (shown(w, p)) { const float q = to_box(w.pose[p], w.mesh->shape[p], joint); if (q < best) { best = q; keep = p; } }
            if (keep < 0) continue;
            bool have = false;
            for (const Stump &q : stumps_) have |= q.slot == s && q.part == keep && length(out_of(w.pose[keep], q.local) - joint) < .06f;
            if (have) continue;
            const PartShape &q = w.mesh->shape[h], &k = w.mesh->shape[keep];
            const V3 z = q.hi - q.lo;
            float a[3] = {z.x, z.y, z.z};
            std::sort(a, a + 3);
            Stump t;
            t.slot = s; t.part = keep; t.lost = h; t.seed = (uint32_t)(tick_ * 131 + h * 17 + s);
            t.radius = clamp(.25f * (a[0] + a[1]) * .88f, .026f, .105f);
            const Region gone_at = region(h, w.mesh->parts);
            t.prop = gone_at == Region::Head ? Prop::stump_neck : t.radius > .062f || gone_at == Region::Leg ? Prop::stump_thigh : Prop::stump_arm;
            t.local = into(w.pose[keep], joint);
            const V3 mid = out_of(w.pose[h], (q.lo + q.hi) * .5f), from = out_of(w.pose[keep], (k.lo + k.hi) * .5f);
            t.axis = normalize(dir_in(w.pose[keep], normalize(mid - joint, normalize(joint - from))));
            stumps_.push_back(t);
            Dice r(t.seed + 5u);
            const V3 out = dir_out(w.pose[keep], t.axis);
            for (int i = 0; i < 10; ++i) {
                const Prop m = i < 2 ? Prop::meat_b : i < 3 ? Prop::meat_c : i < 5 ? (r.n() & 1u ? Prop::shard_a : Prop::shard_c) : i < 7 ? Prop::scrap_b : (r.n() & 1u ? Prop::scrap_a : Prop::scrap_c);
                (void)chunk(m, r.r(.45f, .95f), joint + r.ball() * (t.radius * .6f), normalize(out + r.ball() * .8f + V3{0, .4f, 0}) * r.r(1.f, 4.2f), r.n(), s);
            }
            if (gone_at == Region::Head) for (int i = 0; i < 2; ++i) if (spend(s, Prop::vertebra, 4)) (void)chunk(Prop::vertebra, 1.f, joint + r.ball() * .02f, normalize(out + r.ball() * .7f) * r.r(1.2f, 3.f), r.n(), s);
            for (int i = 0; i < 4; ++i) {
                Rope &g = rope(Meat::Sinew, joint + r.ball() * (t.radius * .5f), out * r.r(.4f, 1.6f), (int)r.r(5, 10), r.r(.0035f, .0080f), r.r(.016f, .026f), r.n(), s);
                const V3 l = into(w.pose[keep], joint + r.ball() * (t.radius * .7f));
                g.pin[0].slot = (int8_t)s; g.pin[0].part = (int8_t)keep; g.pin[0].hold = 1e9f; g.pin[0].local = l;
            }
        }
    }
    for (Stump &q : stumps_) {
        const FighterView &w = f.fighter[q.slot];
        q.age += kTickSec;
        const int beat = (int)(q.age / kTickSec) % 19;                   /* a heart that has not noticed yet */
        const float left = std::exp(-q.age * .30f);
        if (q.lost < 0 && left <= .06f) { q.slot = -1; continue; }
        if (beat == 0 && left > .06f) spurts_.push_back({out_of(w.pose[q.part], q.local + q.axis * (q.radius * .4f)), dir_out(w.pose[q.part], q.axis), left * (q.lost < 0 ? .75f : 1.f), q.seed + (uint32_t)(q.age * 30.f)});
    }
    stumps_.erase(std::remove_if(stumps_.begin(), stumps_.end(), [](const Stump &q) { return q.slot < 0; }), stumps_.end());
}

void Guts::build_walls() {
    walls_.assign((arena_->charts.size() + 3) / 4, Walls{});
    for (size_t i = 0; i < walls_.size() * 4; ++i) {
        Walls &w = walls_[i / 4]; const size_t k = i % 4;
        w.w[k] = w.h[k] = -1e30f;                                /* what is no chart is never near */
        if (i >= arena_->charts.size()) continue;
        const Chart &c = arena_->charts[i];
        for (const auto &[to, from] : {std::pair{&w.o, c.o}, std::pair{&w.n, c.n}, std::pair{&w.u, c.u}, std::pair{&w.v, c.v}}) { (*to)[0][k] = from.x; (*to)[1][k] = from.y; (*to)[2][k] = from.z; }
        w.w[k] = c.w; w.h[k] = c.h;
    }
}
void Guts::around(V3 p, float far_) {
    near_.clear();
    if (!arena_) return;
    const __m128 px = _mm_set1_ps(p.x), py = _mm_set1_ps(p.y), pz = _mm_set1_ps(p.z), f = _mm_set1_ps(far_), less = _mm_set1_ps(-far_), behind = _mm_set1_ps(-.30f - far_);
    for (size_t i = 0; i < walls_.size(); ++i) {
        const Walls &c = walls_[i];
        const __m128 x = _mm_sub_ps(px, _mm_load_ps(c.o[0])), y = _mm_sub_ps(py, _mm_load_ps(c.o[1])), z = _mm_sub_ps(pz, _mm_load_ps(c.o[2]));
        const auto along = [&](const float (&q)[3][4]) { return _mm_add_ps(_mm_add_ps(_mm_mul_ps(x, _mm_load_ps(q[0])), _mm_mul_ps(y, _mm_load_ps(q[1]))), _mm_mul_ps(z, _mm_load_ps(q[2]))); };
        const __m128 s = along(c.n), a = along(c.u), b = along(c.v);
        const __m128 in = _mm_and_ps(_mm_and_ps(_mm_and_ps(_mm_cmpgt_ps(s, behind), _mm_cmplt_ps(s, f)), _mm_and_ps(_mm_cmpgt_ps(a, less), _mm_cmpgt_ps(b, less))), _mm_and_ps(_mm_cmplt_ps(a, _mm_add_ps(_mm_load_ps(c.w), f)), _mm_cmplt_ps(b, _mm_add_ps(_mm_load_ps(c.h), f))));
        for (uint32_t m = (uint32_t)_mm_movemask_ps(in); m; m &= m - 1) near_.push_back((int)i * 4 + first_bit(m));
    }
}
/* Pushes a ball out of the fighters it overlaps. `carried` = how fast that part moves. */
bool Guts::body(const Frame &f, V3 &p, float r, V3 &carried, int skip) const {
    bool hit = false;
    for (int s = 0; s < kSlots; ++s) {
        const FighterView &w = f.fighter[s];
        if (s == skip || !w.live || !w.mesh) continue;
        const V3 off = p - w.pose[0].t;
        if (dot(off, off) > 2.6f) continue;
        const Balls &q4 = balls_[s];
        const auto close = [&](int k) {                        /* which of the four from k on it may touch */
            const __m128 x = _mm_sub_ps(_mm_set1_ps(p.x), _mm_load_ps(q4.x + k)), y = _mm_sub_ps(_mm_set1_ps(p.y), _mm_load_ps(q4.y + k)), z = _mm_sub_ps(_mm_set1_ps(p.z), _mm_load_ps(q4.z + k)), e = _mm_add_ps(_mm_load_ps(q4.r + k), _mm_set1_ps(r));
            return (uint32_t)_mm_movemask_ps(_mm_cmpngt_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(x, x), _mm_mul_ps(y, y)), _mm_mul_ps(z, z)), _mm_mul_ps(e, e)));
        };
        for (int first = 0; first < w.mesh->parts; first += 4) for (uint32_t m4 = close(first); m4; ) {
            const int k = first + first_bit(m4);
            m4 &= m4 - 1;
            if (k >= w.mesh->parts || !shown(w, k)) continue;
            const PartShape &q = w.mesh->shape[k];
            const V3 l = into(w.pose[k], p), lo = q.lo + V3{.012f, .012f, .012f}, hi = q.hi - V3{.012f, .012f, .012f};      /* boxes are roomier than limbs */
            const float e[6] = {hi.x + r - l.x, l.x - lo.x + r, hi.y + r - l.y, l.y - lo.y + r, hi.z + r - l.z, l.z - lo.z + r};
            int m = 0;
            for (int i = 1; i < 6; ++i) if (e[i] < e[m]) m = i;
            if (e[m] <= 0 || lo.x > hi.x || lo.y > hi.y || lo.z > hi.z) continue;
            V3 push{0, 0, 0};
            (m / 2 == 0 ? push.x : m / 2 == 1 ? push.y : push.z) = (m & 1 ? -1.f : 1.f) * std::min(e[m], .06f);
            p = p + dir_out(w.pose[k], push);
            m4 = close(first) & (14u << (k - first));          /* it has moved: ask again for the parts behind this one */
            if (posed_[s]) { const V3 v = (out_of(w.pose[k], l) - out_of(was_[s][k], l)) * (1.f / kTickSec); if (dot(v, v) > dot(carried, carried) && dot(v, v) < 200.f) carried = v; }
            hit = true;
        }
    }
    return hit;
}

void Guts::move(Chunk &c, const Frame &f) {
    c.prev = c.p; c.prev_q = c.q; c.prev_squash = c.squash; c.age += kTickSec;
    if (c.skip > 0) --c.skip;
    if (c.hung) return;      /* its rope moves it */
    if (c.on_slot >= 0) {                                  /* held, or stuck in him: it goes where that part goes */
        const FighterView &w = f.fighter[c.on_slot];
        if (w.live && shown(w, c.on_part) && (c.hold -= kTickSec) > 0) {
            const Pose &q = w.pose[c.on_part];
            const bool was_in = c.in;
            c.in = !apart(w, c.on_part, c.root);
            c.prev_swing = c.swing;
            if (c.root >= 0 && (c.in || was_in || !posed_[c.on_slot])) c.swing = c.prev_swing = c.swing_v = V3{0, 0, 0};
            else if (c.root >= 0) {                        /* it follows the head like a chain: late when he turns, and behind when he flies */
                const Pose &o = was_[c.on_slot][c.on_part];
                const V3 down = dir_out(q, V3{0, -1, 0});
                V3 go = (q.t - o.t) * (1.f / kTickSec);
                if (const float v = length(go); v > 6.f) go = go * (6.f / v);
                const V3 want = cross(down, normalize(down - go * .05f, down));
                c.swing = c.swing - cross(dir_out(o, V3{0, -1, 0}), down) * .5f;
                c.swing_v = c.swing_v * .74f + (want - c.swing) * (150.f * kTickSec);
                c.swing = c.swing + c.swing_v * kTickSec;
                if (const float a = length(c.swing); a > .42f) c.swing = c.swing * (.42f / a);
            }
            ride(c, q, c.swing, c.p, c.q);
            if (c.in || was_in) { c.prev = c.p; c.prev_q = c.q; }
            c.v = (c.p - c.prev) * (1.f / kTickSec);
            Dice drip(c.seed + (uint32_t)(c.age * 30.f + .5f) * 7919u);
            const float big = length(c.half);
            if (!hard(c.kind) && drip.u() < .5f * std::exp(-c.age * .12f)) fleck(c.p + drip.ball() * (big * .6f), c.v * .3f + drip.ball() * .25f, drip.r(.0009f, .0026f), drip.r(.5f, .9f));
            return;
        }
        if (c.in) { c = Chunk{}; return; }                  /* it never came out */
        c.on_slot = -1; c.skip = 8;
        if (const float v = length(c.v); v > 9.f) c.v = c.v * (9.f / v);
        c.w = cross(V3{0, 1, 0}, c.v) * 3.f;
    }
    const float big = std::max(c.half.x, std::max(c.half.y, c.half.z));
    V3 carried{0, 0, 0};
    if (c.rest) {
        /* What lies there bleeds out: the puddle under it grows for half a minute. */
        static constexpr float k_seep[] = {.25f, 1.5f, 4.f, 9.f, 18.f, 32.f};
        c.lain += kTickSec;
        if (!hard(c.kind) && c.kind != Meat::Eye && c.chart >= 0 && c.seep < 6 && c.cook < .6f && c.lain > k_seep[c.seep] && big > .022f) {
            Dice s(c.seed + 77u * (uint32_t)c.seep + 5u);
            mark(c.chart, c.p + s.ball() * (big * .35f), s.ball(), clamp(big * (.95f + .24f * (float)c.seep) + .006f, .02f, .26f), .20f + .05f * (float)c.seep, s.r(1.f, 1.35f), PaintKind::Splat, s.n());
            ++c.seep;
        }
        V3 p = c.p;
        if (!body(f, p, big * .7f, carried, -1) || dot(carried, carried) < .09f) return;
        if (!hard(c.kind) && big > .030f && c.burst < 3) {           /* a foot on it: it gives like a wet sponge */
            ++c.burst; c.squash_v += 8.f; c.seep = std::min<int8_t>(c.seep, 2); c.lain = 0;
            Dice s(c.seed + 131u * (uint32_t)c.burst);
            if (c.chart >= 0) mark(c.chart, c.p, carried, clamp(big * 1.7f, .03f, .24f), .34f, s.r(1.2f, 2.4f), PaintKind::Splat, s.n());
            for (int i = (int)std::min(34.f, 8.f + big * 260.f); i > 0; --i) fleck(c.p + s.ball() * (big * .7f), carried * s.r(.2f, .6f) + V3{0, s.r(.4f, 2.1f), 0} + s.ball() * s.r(.5f, 1.8f), s.r(.0008f, .0026f), s.r(.3f, .8f));
            if (crushed_.size() < 24) crushed_.push_back({c.p, carried, big, s.n(), c.slot, c.who, c.cook});
        }
        c.rest = false; c.still = 0; c.v = V3{carried.x * .55f, std::min(1.6f, std::fabs(carried.y) * .3f + .25f * length(carried)), carried.z * .55f};
        c.w = most(cross(V3{0, 1, 0}, c.v) * (1.f / std::max(.02f, big)), kRoll);
        c.p = p;
    }
    around(c.p, big + length(c.v) * kTickSec + .05f);
    const float h = kStepSec, bounce = hard(c.kind) ? .36f : .09f, grip = hard(c.kind) ? .10f : c.kind == Meat::Eye ? .04f : .20f;
    const float stick = (c.kind == Meat::Eye ? .25f : .60f) * kG * h;      /* what a slope of 14 or 31 degrees pulls in a step: on less it lies still */
    Dice drip(c.seed + (uint32_t)(c.age * 30.f + .5f) * 7919u);
    bool ground = false, borne = false;
    V3 up{0, 1, 0};                                        /* out of what it lies on */
    for (int k = 0; k < kStepsPerTick; ++k) {
        c.v.y -= kG * h; c.v = c.v * (1.f - .25f * h);
        c.p = c.p + c.v * h;
        const float spin = length(c.w);
        if (spin > .01f) { const float a = std::min(spin, 60.f) * h * .5f; const V3 x = c.w * (std::sin(a) / spin); c.q = unit(mul({x.x, x.y, x.z, std::cos(a)}, c.q)); }
        for (const int i : near_) {
            const Chart &q = arena_->charts[(size_t)i];
            const V3 d = c.p - q.o;
            const float r = reach(c, q.n), s = dot(d, q.n), a = dot(d, q.u), b = dot(d, q.v);
            if (s >= r || s < -.22f || a < -.01f || b < -.01f || a > q.w + .01f || b > q.h + .01f) continue;
            c.p = c.p + q.n * (r - s);
            const float vn = dot(c.v, q.n);
            V3 vt = c.v - q.n * vn;
            const bool floor_ = q.n.y > .6f;
            ground |= floor_; if (floor_) { c.chart = (int16_t)i; up = q.n; }
            if (vn < 0) {
                if (vn < -.7f) {                                                  /* it lands */
                    c.squash_v += std::min(9.f, -vn * 2.4f);
                    mark(i, c.p - q.n * r, vt, clamp(big * (hard(c.kind) ? .40f : 1.05f) + .008f, .012f, .15f), clamp(.10f - vn * .05f, .1f, .42f), clamp(1.f + length(vt) * .35f, 1.f, 2.6f), PaintKind::Splat, c.seed + c.uid * 31u + (uint32_t)k);
                    if (!hard(c.kind)) for (int i = (int)std::min(26.f, -vn * big * 90.f * std::exp(-c.age * .5f)); i > 0; --i) fleck(c.p - q.n * (r * .7f) + drip.ball() * (big * .8f), vt * .35f + q.n * drip.r(.4f, .5f - vn * .28f) + drip.ball() * drip.r(.4f, 1.5f), drip.r(.0007f, .0021f), drip.r(.35f, .8f));      /* and throws up what clung to it */
                }
                V3 slide = vt * (1.f - grip);
                if (floor_) { const float l = length(slide), held = stick * q.n.y; slide = l > held ? slide * (1.f - held / l) : V3{0, 0, 0}; }
                c.v = slide + q.n * (-vn * (vn < -.5f ? bounce : 0.f));
                c.w = c.w * .55f + most(cross(q.n, vt) * (1.f / std::max(.012f, r)), kRoll) * .45f;
                if (!floor_ && !hard(c.kind) && length(vt) < 1.2f) c.v = c.v * .55f;                /* wet meat clings to a wall and slides */
            }
            const float slip = length(vt) * h;
            c.slid += slip;
            if (c.slid > .045f && slip > .0012f && c.kind != Meat::Tooth) { c.slid = 0; mark(i, c.p - q.n * r, vt, clamp(big * .62f, .008f, .045f), .14f, 2.2f, PaintKind::Smear, c.seed + (uint32_t)(c.age * 60.f)); }
        }
    }
    if (const V3 was = c.p; c.skip == 0 && body(f, c.p, big * .7f, carried, -1)) {
        c.v = c.v * .6f + carried * .4f;
        c.w = c.w * .25f;                                  /* flesh takes its spin as the floor does: nothing else would, and it turned on a dead man for ever */
        const V3 push = c.p - was; borne = push.y > .5f * length(push);
    }
    if (const float v = length(c.v); v > 1.1f && c.age < 1.8f && c.kind != Meat::Tooth) for (int i = std::min(4, 1 + (int)(big * 40.f)); i > 0; --i)      /* a string of drops behind it */
        if (drip.u() < (hard(c.kind) ? .3f : .85f)) fleck(mix(c.prev, c.p, drip.u()) + drip.ball() * (big * .6f), c.v * drip.r(.35f, .75f) + drip.ball() * .55f, drip.r(.0006f, .0019f), drip.r(.4f, .9f));
    /* jelly */
    c.squash_v += (-c.squash * 420.f - c.squash_v * 11.f) * kTickSec * .5f; c.squash_v = clamp(c.squash_v, -10.f, 10.f);
    c.squash = clamp(c.squash + c.squash_v * kTickSec, -.28f, .38f);
    const float v = length(c.v);
    if (ground || borne) {                                 /* roll onto the flattest side */
        const int flat = c.half.x <= c.half.y && c.half.x <= c.half.z ? 0 : c.half.y <= c.half.z ? 1 : 2;
        if (v < .9f && c.kind != Meat::Eye) {
            V3 a = turn(c.q, V3{flat == 0 ? 1.f : 0.f, flat == 1 ? 1.f : 0.f, flat == 2 ? 1.f : 0.f});
            if (dot(a, up) < 0) a = a * -1.f;
            c.q = blend(c.q, mul(between(a, up), c.q), .22f);
            c.w = c.w * .6f;
        }
    }
    if (ground) {
        c.down = true;
        c.v = c.v * .90f;
        if (v < .10f && length(c.p - c.prev) < .0025f && std::fabs(c.squash_v) < .2f) { if (++c.still > 8) { c.rest = true; c.v = c.w = V3{0, 0, 0}; c.squash = c.squash_v = 0; } } else c.still = 0;
    }
    if (c.p.y < -6.f || !finite(c.p) || !finite(c.v)) c = Chunk{};
}

/* A gut stretched too far tears: both ends whip back and bleed. */
void Guts::tear(Rope &r, int at) {
    const Rope was = r;
    Rope &t = rope(was.kind, was.p[at], V3{0, 0, 0}, was.n - at, was.radius, was.seg, was.seed * 31u + 7u, was.slot);
    if (&t == &r) { r = was; r.pin[1] = Pin{}; return; }      /* no room for another one */
    t.n = t.want = was.n - at; t.age = was.age; t.cook = was.cook; t.curl = r.curl = .15f; t.pin[0] = was.pin[1];
    for (int i = 0; i < t.n; ++i) { const int k = was.n - 1 - i; t.p[i] = was.p[k]; t.old[i] = was.old[k]; t.prev[i] = was.prev[k]; }
    r.uid = uid_++; r.n = r.want = at; r.pin[1] = Pin{};
    Dice d(was.seed ^ 0x7EA2u);
    for (Rope *q : {&r, &t}) {
        const V3 end = q->p[q->n - 1], back = normalize(q->p[0] - end, {0, 1, 0});
        for (int i = 1; i < q->n; ++i) { const float w = (float)i / (float)q->n; q->old[i] = q->old[i] - (back * 3.2f + d.ball() * 1.3f) * (w * w * kStepSec); }
        for (int k = 0; k < 16; ++k) fleck(end, back * d.r(.4f, 3.f) + d.ball() * 1.5f + V3{0, .8f, 0}, d.r(.0012f, .0040f), d.r(.6f, 1.2f));
    }
}
void Guts::move(Rope &r, const Frame &f) {
    for (int i = 0; i < r.n; ++i) r.prev[i] = r.p[i];
    r.age += kTickSec;
    const bool gut = r.kind == Meat::Gut;
    V3 hold[2]; bool pinned[2] = {};
    for (int k = 0; k < 2; ++k) {
        Pin &q = r.pin[k];
        if (q.chunk) {
            const Chunk *c = nullptr;
            for (const Chunk &x : chunks_) if (x.uid == q.chunk) { c = &x; break; }
            if (!c) q = Pin{}; else { hold[k] = c->p; pinned[k] = true; if (c->rest && r.rest) return; }
        } else if (q.slot >= 0) {
            const FighterView &w = f.fighter[q.slot];
            if (!w.live || !shown(w, q.part) || (q.hold -= kTickSec) <= 0) q = Pin{};
            else {
                hold[k] = out_of(w.pose[q.part], q.local); pinned[k] = true;
                const V3 gap = hold[k] - r.p[k ? r.n - 1 : 0];
                const float far_ = length(gap);
                /* What came out of him over the fight goes where he goes, a hand's breadth behind. Anything else tears off when he is thrown faster than it can follow. */
                if (q.hold > 1e8f && !k && far_ > .08f) { const V3 d = gap * (1 - .08f / far_); for (int i = 0; i < r.n; ++i) { r.p[i] = r.p[i] + d; r.old[i] = r.old[i] + d; if (far_ > .42f) r.prev[i] = r.prev[i] + d; } }
                else if (q.hold < 1e8f && r.age > .1f && far_ > .42f) { q = Pin{}; pinned[k] = false; }
            }
        }
    }
    if (r.rest) {
        V3 v{0, 0, 0}, p = r.p[r.n / 2];
        bool woke = pinned[0] && length(hold[0] - r.p[0]) > .01f;
        for (int i = 0; i < r.n && !woke; i += 3) { p = r.p[i]; woke = body(f, p, r.radius, v, -1) && dot(v, v) > .09f; }
        if (!woke) return;
        r.rest = false; r.still = 0;
    }
    /* What hangs out of him slides out a hand's breadth at a time. What is torn off leaves at once, as a bundle of loops that comes apart in the air:
     * fed from its own end, every piece a moment later than the last, it fell into a line and stood upright like a rod. */
    /* He pulls and more of it comes, until there is none left. */
    if (gut && pinned[0] && pinned[1] && r.pin[1].slot >= 0 && r.pin[1].slot != r.pin[0].slot && r.n >= r.want && r.n < kRopeNodes) { float l = 0; for (int i = 0; i + 1 < r.n; ++i) l += length(r.p[i + 1] - r.p[i]); if (length(hold[1] - hold[0]) > .86f * r.seg * (float)(r.n - 1) || l > 1.06f * r.seg * (float)(r.n - 1)) r.want = std::min(kRopeNodes, r.n + 2); }
    const bool torn = gut && !pinned[0] && !pinned[1];
    if (torn && r.age > .1f) r.want = r.n;                       /* it has let go of him: what is out is all there is */
    if (gut && r.n < r.want) {
        const float v = length(r.push);
        const V3 fwd = normalize(r.push, {0, 1, 0}), x = normalize(cross(fwd, V3{.3f, .2f, 1}), {1, 0, 0}), y = cross(fwd, x);
        for (int add = 0; (torn || add < 2) && r.n < r.want; ++add) {
            Dice d(r.seed + (uint32_t)r.n * 977u);
            for (int i = r.n; i > 0; --i) { r.p[i] = r.p[i - 1]; r.old[i] = r.old[i - 1]; r.prev[i] = r.prev[i - 1]; }
            V3 at_ = pinned[0] ? hold[0] : r.p[1], go = r.push * .8f + d.ball() * .5f;
            if (torn) {
                const float a = (float)r.n * 1.05f + (float)(r.seed % 7u), b = a - 1.05f;
                at_ = at_ + (x * (std::cos(a) - std::cos(b)) + y * (std::sin(a) - std::sin(b))) * (r.seg * .95f) - fwd * (r.radius * .35f);
                go = r.push * (.95f - .6f * (float)r.n / (float)r.want) + (y * std::cos(a) - x * std::sin(a)) * (.2f * v) + d.ball() * (.12f * v);
            }
            r.p[0] = r.prev[0] = at_ + d.ball() * (r.radius * (torn ? .3f : .5f)); r.old[0] = r.p[0] - go * kStepSec;
            ++r.n;
        }
    }
    V3 lo = r.p[0], hi = r.p[0]; float fast = 0;
    for (int i = 0; i < r.n; ++i) { lo = {std::min(lo.x, r.p[i].x), std::min(lo.y, r.p[i].y), std::min(lo.z, r.p[i].z)}; hi = {std::max(hi.x, r.p[i].x), std::max(hi.y, r.p[i].y), std::max(hi.z, r.p[i].z)}; fast = std::max(fast, length(r.p[i] - r.old[i])); }
    around((lo + hi) * .5f, length(hi - lo) * .5f + fast * 4.f + r.radius + .06f);
    const float h = kStepSec, keep = gut ? .9965f : .992f;
    float ca[kRopeNodes], sa[kRopeNodes];
    if (gut && r.curl > .02f) for (int i = 0; i + 2 < r.n; ++i) {
        const float a = (float)i * (.62f + .05f * (float)(r.seed % 7u)) + (float)(r.seed % 63u) * .1f + 1.1f * std::sin((float)i * .37f + (float)(r.seed % 11u));
        ca[i] = std::cos(a) * r.seg * .60f; sa[i] = std::sin(a) * r.seg * .60f;
    }
    int touching = 0, last = -1;
    for (int k = 0; k < kStepsPerTick; ++k) {
        const float part = (float)(k + 1) / (float)kStepsPerTick;
        for (int i = 0; i < r.n; ++i) { V3 v = (r.p[i] - r.old[i]) * keep; const float l = length(v); if (l > .09f) v = v * (.09f / l); r.old[i] = r.p[i]; r.p[i] = r.p[i] + v; r.p[i].y -= kG * h * h; }
        /* Bowel is gathered on its own web like a frill: it hangs in curls and pulls straight only under load. */
        if (gut && r.curl > .02f) for (int i = 0; i + 2 < r.n; ++i) {
            const V3 d = r.p[i + 2] - r.p[i];
            const float l = length(d);
            if (l < 1e-5f) continue;
            const V3 fwd = d * (1 / l), x = normalize(cross(fwd, std::fabs(fwd.y) < .8f ? V3{0, 1, 0} : V3{1, 0, 0}), {0, 0, 1}), y = cross(fwd, x);
            const V3 q = ((r.p[i] + r.p[i + 2]) * .5f + x * ca[i] + y * sa[i] - r.p[i + 1]) * (.30f * r.curl);
            const V3 calm = q * .8f;                         /* so much of it gives no speed: all of it did, and the frill drove itself round and round */
            r.p[i + 1] = r.p[i + 1] + q; r.old[i + 1] = r.old[i + 1] + calm;
            if (!(i == 0 && pinned[0])) { r.p[i] = r.p[i] - q * .5f; r.old[i] = r.old[i] - calm * .5f; }
            if (!(i + 3 == r.n && pinned[1])) { r.p[i + 2] = r.p[i + 2] - q * .5f; r.old[i + 2] = r.old[i + 2] - calm * .5f; }
        }
        /* Nine times: pull every link to its length, then bend it back where it folds. Link after link, each waits for the root and the
         * division of the one before it, so the eighteen passes run together, each two links behind the one it follows: no pass ever sees
         * anything else than if it had come alone, and the processor has something to do meanwhile. */
        const V3 end0 = pinned[0] ? mix(r.prev[0], hold[0], part) : V3{0, 0, 0}, end1 = pinned[1] ? mix(r.prev[r.n - 1], hold[1], part) : V3{0, 0, 0};
        if (r.n < 2) { if (pinned[0]) r.p[0] = end0; if (pinned[1]) r.p[r.n - 1] = end1; }
        const float seg = r.seg, fold = seg * (gut ? 1.25f : 1.05f), wide = fold * fold * 1.0001f;
        const auto stretch = [&](int i) {
            if (i == 0 && pinned[0]) r.p[0] = end0;
            if (i + 2 == r.n && pinned[1]) r.p[i + 1] = end1;
            V3 d = r.p[i + 1] - r.p[i];
            const float l = length(d);
            if (l < 1e-6f) { r.p[i + 1].y += .001f; return; }
            const float a = i == 0 && pinned[0] ? 0.f : i + 1 == r.n - 1 && pinned[1] ? 1.f : .5f;
            d = d * ((l - seg) / l);
            r.p[i] = r.p[i] + d * a; r.p[i + 1] = r.p[i + 1] - d * (1.f - a);
        };
        const auto bend = [&](int i) {                           /* it bends, it does not fold */
            const V3 d = r.p[i + 2] - r.p[i];
            const float l2 = dot(d, d);
            if (l2 > wide) return;                               /* straight enough without asking for the root */
            const float l = std::sqrt(l2);
            if (l >= fold || l < 1e-6f) return;
            const V3 q = d * ((fold - l) / l * .25f);
            if (!(i == 0 && pinned[0])) r.p[i] = r.p[i] - q;
            r.p[i + 2] = r.p[i + 2] + q;
        };
        for (int t = 0, links = r.n - 1; t < links + 34; ++t) for (int s = std::max(0, (t - links + 2) / 2); s < 18 && 2 * s <= t; ++s) {
            const int i = t - 2 * s;
            if (!(s & 1)) stretch(i); else if (i + 2 < r.n) bend(i);
        }
        if (gut && (k & 1)) for (int i = 0; i < r.n; ++i) for (int j = i + 3; j < r.n; ++j) {      /* loops lie on each other */
            const V3 d = r.p[j] - r.p[i];
            const float l2 = dot(d, d), m = r.radius * 1.75f;
            if (l2 >= m * m || l2 < 1e-10f) continue;
            const float l = std::sqrt(l2);
            const V3 q = d * ((m - l) / l * .4f);
            r.p[i] = r.p[i] - q; r.p[j] = r.p[j] + q;
        }
        for (int i = 0; i < r.n; ++i) for (const int m : near_) {
            const Chart &q = arena_->charts[(size_t)m];
            const V3 d = r.p[i] - q.o;
            const float s = dot(d, q.n), a = dot(d, q.u), b = dot(d, q.v), rad = r.radius * (gut ? .92f : .5f);
            if (s >= rad || s < -.20f || a < -.01f || b < -.01f || a > q.w + .01f || b > q.h + .01f) continue;
            r.p[i] = r.p[i] + q.n * (rad - s);
            const V3 v = r.p[i] - r.old[i], t = v - q.n * dot(v, q.n);
            r.old[i] = r.p[i] - t * (gut ? .72f : .60f);         /* slime: it slides a little, then sticks */
            ++touching; last = m;
            if (r.age < 6.f && length(t) > .004f && ((i + (int)(r.age * 30.f)) % 7) == 0 && k == 0) mark(m, r.p[i] - q.n * rad, t, r.radius * (gut ? 1.5f : 1.9f), .13f, 2.f, PaintKind::Smear, r.seed + (uint32_t)i * 13u + (uint32_t)(r.age * 90.f));
        }
    }
    V3 v{0, 0, 0};
    for (int i = pinned[0] ? 2 : 0; i < r.n; ++i) {
        const V3 was = r.p[i]; v = V3{0, 0, 0};
        if (!body(f, r.p[i], r.radius, v, -1)) continue;
        /* It goes with the skin it lies on and loses what drove it in. That used to stay, and what hung on a dead man thrashed about for ever. */
        const V3 n = normalize(r.p[i] - was, {0, 1, 0}), go = most(v, 5.f) * kStepSec; V3 rel = was - r.old[i] - go;
        rel = rel - n * std::min(0.f, dot(rel, n));
        if (dot(v, v) < 1.f) r.p[i] = mix(r.p[i], r.prev[i] + v * kTickSec, .7f);      /* it sticks, or it is thrown from one side of an edge to the other every tick */
        r.old[i] = r.p[i] - go - rel * .5f;
    }
    /* The camera of a kill stands in the middle of it: what flies at the lens slides past it. */
    if (f.finisher >= 0 && !r.rest) {
        const float *w = f.view, *t = f.view_t;
        const V3 eye{-(w[0] * t[0] + w[3] * t[1] + w[6] * t[2]), -(w[1] * t[0] + w[4] * t[1] + w[7] * t[2]), -(w[2] * t[0] + w[5] * t[1] + w[8] * t[2])};
        for (int i = pinned[0] ? 1 : 0; i < (pinned[1] ? r.n - 1 : r.n); ++i) { const V3 d = r.p[i] - eye; const float l = length(d); if (l > .02f && l < 1.05f) { const V3 q = d * ((1.05f - l) / l * .4f); r.p[i] = r.p[i] + q; r.old[i] = r.old[i] + q; } }
    }
    if (last >= 0 && !(r.slid > 0)) { r.slid = 1; for (int i = 0; i < r.n; i += gut ? 3 : 5) mark(last, r.p[i], r.p[std::min(i + 1, r.n - 1)] - r.p[i], r.radius * 1.9f, .22f, 1.5f, PaintKind::Splat, r.seed + (uint32_t)i); }
    /* what hangs out of him drips from its lowest loop */
    if (pinned[0] && r.pin[0].slot >= 0) {
        Dice d(r.seed + (uint32_t)(r.age * 30.f + .5f) * 7919u);
        if (d.u() < (gut ? .55f : .22f) * (.25f + .75f * std::exp(-r.age * .06f))) {
            int low = 0;
            for (int i = 1; i < r.n; ++i) if (r.p[i].y < r.p[low].y) low = i;
            fleck(r.p[low] - V3{0, r.radius, 0}, (r.p[low] - r.prev[low]) * (.6f / kTickSec) + d.ball() * .08f, d.r(.0010f, .0026f), d.r(.7f, 1.1f));
        }
    }
    /* pulled taut: it lets go */
    if (pinned[0] && !r.pin[0].chunk && r.n > 2 && length(r.p[1] - r.p[0]) > r.seg * 2.4f) r.pin[0] = Pin{};
    if (pinned[1] && r.n > 2 && length(r.p[r.n - 1] - r.p[r.n - 2]) > r.seg * (r.pin[1].slot >= 0 ? 3.2f : 1.9f)) r.pin[1] = Pin{};
    if (gut && !r.load && r.n > 10 && r.n >= r.want && r.pin[0].slot >= 0 && r.pin[1].slot >= 0 && r.pin[0].slot != r.pin[1].slot && length(hold[1] - hold[0]) > 1.12f * r.seg * (float)(r.n - 1)) tear(r, r.n * (4 + (int)(r.seed % 4u)) / 11);
    float most = 0;
    for (int i = 0; i < r.n; ++i) most = std::max(most, length(r.p[i] - r.prev[i]));
    const bool lies = touching >= r.n && !pinned[0] && !pinned[1];
    r.curl = lies ? r.curl * .80f : std::min(1.f, r.curl + .04f);
    if (touching >= r.n && most < .0016f + .00015f * std::min(r.age, 14.f) && r.n == r.want && !(pinned[0] && r.pin[0].slot >= 0) && !(pinned[1] && r.pin[1].slot >= 0)) { if (++r.still > 10) { r.rest = true; for (int i = 0; i < r.n; ++i) r.old[i] = r.prev[i] = r.p[i]; } } else r.still = 0;
    if (!finite(r.p[0]) || !finite(r.p[r.n - 1]) || r.p[r.n / 2].y < -6.f) r = Rope{};
}

void Guts::next_round(const Frame &f) {
    for (Chunk &c : chunks_) {
        if (c.in) { c = Chunk{}; continue; }               /* still inside a body that is gone */
        c.on_slot = -1; c.slot = -1; c.hung = false;
    }
    for (Rope &r : ropes_) { r.slot = -1; r.load = 0; for (Pin &p : r.pin) if (p.slot >= 0) p = Pin{}; if (r.uid) r.want = r.n; }
    stumps_.clear(); spurts_.clear(); flecks_.clear(); wounds_.clear(); ++wound_epoch_;
    std::memset(spent_, 0, sizeof spent_); std::memset(hurt_, 0, sizeof hurt_); std::memset(broken_, 0, sizeof broken_);
    for (int s = 0; s < kSlots; ++s) { hidden_[s] = f.fighter[s].hidden ^ f.fighter[s].unsure; generation_[s] = f.fighter[s].generation; posed_[s] = false; }
    /* Between two rounds nobody looked: what was in the air has landed. */
    Frame empty;
    empty.arena = f.arena;
    for (int i = 0; i < 75; ++i) {
        bool moving = false;
        for (Chunk &c : chunks_) if (c.uid && !c.rest) { move(c, empty); moving = true; }
        for (Rope &r : ropes_) if (r.uid && !r.rest) { move(r, empty); moving = true; }
        if (!moving) break;
    }
    for (Chunk &c : chunks_) { c.prev = c.p; c.prev_q = c.q; c.prev_squash = c.squash; }
    for (Rope &r : ropes_) for (int i = 0; i < r.n; ++i) r.prev[i] = r.p[i];
    flecks_.clear();
}

/* What comes off a burning man is seared already, each piece as far as chance has
 * it. What lies in his flames or against the burning hands of Cain cooks on. */
void Guts::sear(const Frame &f) {
    for (int s = 0; s < kSlots; ++s) {
        const FighterView &w = f.fighter[s];
        const bool torch = w.who == 10;
        if (!w.live || !w.mesh || (!torch && w.burn < .02f)) continue;
        const auto heat = [&](V3 p) {                      /* 1 against him .. 0 a hand's width off */
            float near_ = 1;
            for (int k = 0; k < w.mesh->parts; ++k) if (ball_[s][k].r > 0) near_ = std::min(near_, (length(p - ball_[s][k].c) - ball_[s][k].r) / .16f);
            return clamp(1.f - near_, 0.f, 1.f);
        };
        const auto born = [&](uint32_t seed) { Dice r(seed * 31u + 7u); return w.burn * std::max(0.f, r.r(-.30f, .38f)); };
        for (Chunk &c : chunks_) if (c.uid) {
            if (torch) { if (c.on_slot == s) c.cook = std::min(.55f, c.cook + .16f * kTickSec); continue; }
            if (c.slot == s && c.age < .05f) c.cook = std::max(c.cook, born(c.seed));
            if (c.cook < 1) c.cook = std::min(1.f, c.cook + heat(c.p) * w.burn * .11f * kTickSec);
        }
        for (Rope &r : ropes_) if (r.uid && r.n > 1) {
            if (torch) { if (r.pin[0].slot == s || r.pin[1].slot == s) r.cook = std::min(.35f, r.cook + .07f * kTickSec); continue; }
            if (r.slot == s && r.age < .05f) r.cook = std::max(r.cook, .6f * born(r.seed));
            if (r.cook < .9f) r.cook = std::min(.9f, r.cook + heat(r.p[r.n / 2]) * w.burn * .08f * kTickSec);
        }
    }
}

void Guts::tick(const Frame &f, const std::vector<Event> &fresh) {
    if (f.epoch == epoch_ && f.round != round_ && f.arena == arena_) { round_ = f.round; tick_ = f.tick - 1; next_round(f); }
    if (f.epoch != epoch_ || (f.arena && f.arena != arena_) || f.tick < tick_ - 60) { reset(); epoch_ = f.epoch; round_ = f.round; if (f.arena) { arena_ = f.arena; build_walls(); } for (int s = 0; s < kSlots; ++s) { generation_[s] = f.fighter[s].generation; hidden_[s] = f.fighter[s].hidden ^ f.fighter[s].unsure; } }
    const bool on = f.tick > tick_;                        /* a late picture can show an older frame again: time stands still */
    tick_ = std::max(tick_, f.tick);
    for (int s = 0; s < kSlots; ++s) {
        const FighterView &w = f.fighter[s];
        if (!w.mesh) { posed_[s] = false; continue; }
        for (int p = 0; p < w.mesh->parts; ++p) { const PartShape &q = w.mesh->shape[p]; ball_[s][p].c = out_of(w.pose[p], (q.lo + q.hi) * .5f); ball_[s][p].r = q.valid ? length(q.hi - q.lo) * .5f : 0; const Ball &b = ball_[s][p]; balls_[s].x[p] = b.c.x; balls_[s].y[p] = b.c.y; balls_[s].z[p] = b.c.z; balls_[s].r[p] = b.r; }
    }
    for (const Event &e : fresh) { open(f, e); act(f, e); tear(f, e); maul(f, e); }
    const auto whose = [&] { for (Chunk &c : chunks_) if (c.uid && c.who < 0 && c.slot >= 0) c.who = (int8_t)f.fighter[c.slot].who; };
    whose();
    if (!on) return;
    sever(f);
    whose();
    sear(f);
    for (Chunk &c : chunks_) if (c.uid) move(c, f);
    for (const Crushed &q : crushed_) {
        Dice r(q.seed);
        for (int i = 1 + (int)std::min(4.f, q.big * 40.f); i > 0; --i) {
            const uint32_t k = r.n() % 4u;
            Chunk &c = chunk(k == 0 ? Prop::scrap_a : k == 1 ? Prop::scrap_b : k == 2 ? Prop::scrap_c : Prop::clot_b, k == 3 ? r.r(.35f, .6f) : r.r(.5f, 1.f), q.p + V3{0, .02f, 0}, q.v * r.r(.2f, .6f) + V3{0, r.r(.4f, 1.5f), 0} + r.ball() * .8f, r.n(), q.slot);
            c.who = q.who; c.cook = q.cook;
        }
    }
    crushed_.clear();
    for (Rope &r : ropes_) if (r.uid) {
        const uint32_t load = r.load;
        move(r, f);
        if (!load) continue;
        for (Chunk &c : chunks_) if (c.uid == load) {
            const bool holds = r.uid && r.pin[0].slot >= 0;
            const V3 p = r.uid ? r.p[r.n - 1] : c.p, up = r.uid && r.n > 1 ? normalize(r.p[r.n - 2] - p, {0, 1, 0}) : V3{0, 1, 0};
            c.v = (p - c.p) * (1.f / kTickSec); c.p = p;
            c.q = unit(mul(between(turn(c.q, V3{0, 1, 0}), up), c.q));
            if (!holds || r.rest) { c.hung = false; r.load = 0; }
        }
    }
    for (int s = 0; s < kSlots; ++s) { posed_[s] = f.fighter[s].live && f.fighter[s].mesh; if (posed_[s]) std::copy(f.fighter[s].pose, f.fighter[s].pose + kParts, was_[s]); }
}

/* --- for the renderers ------------------------------------------------------ */
namespace {
/* Linear skin colours of the eleven, by character number, and the one the props are painted with. */
const float k_skin[11][3] = {{.52f, .35f, .27f}, {.60f, .42f, .33f}, {.58f, .43f, .35f}, {.62f, .43f, .35f}, {.40f, .19f, .14f}, {.50f, .33f, .25f}, {.62f, .42f, .32f}, {.50f, .37f, .31f}, {.60f, .42f, .34f}, {.17f, .11f, .08f}, {.32f, .14f, .09f}};
constexpr float k_base[3] = {.631f, .381f, .287f};
/* The limb a stump prop is sculpted for, in metres. */
constexpr float kLimb = .06f * 1.15f;
void put(float *o, V3 v) { o[0] = v.x; o[1] = v.y; o[2] = v.z; }
void put(float *o, const Quat &q) { o[0] = q.x; o[1] = q.y; o[2] = q.z; o[3] = q.w; }
uint32_t rgb(float r, float g, float b) { const auto e = [](float v) { return (uint32_t)(255.f * std::pow(clamp(v, 0, 1), 1.f / 2.2f)); }; return 0xFF000000u | (e(b) << 16) | (e(g) << 8) | e(r); }
uint32_t seared(uint32_t c, float cook) {                  /* the same colour, burnt */
    const float k = 1.f - .85f * clamp(cook * 1.2f, 0, 1);
    uint32_t o = 0xFF000000u;
    for (int i = 0; i < 24; i += 8) o |= (uint32_t)((float)((c >> i) & 255u) * k) << i;
    return o;
}
uint32_t meat_rgb(Meat k) {
    switch (k) {
    case Meat::Organ: return rgb(.18f, .02f, .02f);
    case Meat::Bone: case Meat::Tooth: return rgb(.56f, .40f, .28f);
    case Meat::Skin: return rgb(.42f, .24f, .17f);
    case Meat::Brain: return rgb(.50f, .27f, .24f);
    case Meat::Eye: return rgb(.70f, .62f, .56f);
    case Meat::Gut: return rgb(.44f, .16f, .12f);
    default: return rgb(.28f, .04f, .03f);
    }
}
} // namespace

void guts_streams(const Guts &g, const Frame &f, float alpha, GutsStream &out) {
    out.chunks.clear(); out.batches.clear(); out.ropes.clear(); out.rope_count = out.rope_short = 0;
    const float a = clamp(alpha, 0, 1);
    const auto tone = [&](int w, float *t) { for (int k = 0; k < 3; ++k) t[k] = k_skin[w >= 0 && w < 11 ? w : 1][k] / k_base[k]; };
    const auto rides = [&](const Stump &s) { return s.prop != Prop::Count && f.fighter[s.slot].live && f.fighter[s.slot].mesh; };
    const auto rider = [&](const Chunk &c) { return c.on_slot >= 0 && f.fighter[c.on_slot].live && f.fighter[c.on_slot].mesh ? &f.fighter[c.on_slot] : nullptr; };      /* the bodies of this picture are newer than the pieces */
    const auto seen = [&](const Chunk &c) { if (!c.uid) return false; const FighterView *w = rider(c); return c.root >= 0 && w ? apart(*w, c.on_part, c.root) : !c.in; };
    int where[kProps] = {};
    for (const Chunk &c : g.chunks()) if (seen(c)) ++where[(size_t)c.prop];
    for (const Stump &s : g.stumps()) if (rides(s)) ++where[(size_t)s.prop];
    int at_ = 0;
    for (int k = 0; k < kProps; ++k) if (where[k]) { out.batches.push_back({(Prop)k, at_, where[k]}); at_ += where[k]; where[k] = at_ - where[k]; }
    out.chunks.resize((size_t)at_);
    const auto piece = [&](Prop k, GutsStream::Seen &was, uint32_t uid, V3 p, const Quat &q, float squash) -> ChunkGpu & {
        ChunkGpu &o = out.chunks[(size_t)where[(size_t)k]++] = ChunkGpu{};
        if (was.uid != uid) was = {uid, p, q, squash};
        put(o.p, p); put(o.q, q); o.squash = squash;
        put(o.last, was.p); put(o.last_q, was.q); o.last_squash = was.squash;
        was = {uid, p, q, squash};
        return o;
    };
    for (size_t i = 0; i < g.chunks().size(); ++i) {
        const Chunk &c = g.chunks()[i];
        if (!seen(c)) { out.chunk_seen[i].uid = 0; continue; }
        V3 p = mix(c.prev, c.p, a); Quat q = blend(c.prev_q, c.q, a);
        if (const FighterView *by = rider(c)) ride(c, by->pose[c.on_part], mix(c.prev_swing, c.swing, a), p, q);
        ChunkGpu &o = piece(c.prop, out.chunk_seen[i], c.uid, p, q, c.prev_squash + (c.squash - c.prev_squash) * a);
        o.scale = c.scale; o.seed = (float)(c.seed % 9973u); o.wet = clamp(1.f - c.age * .010f, .40f, 1.f); o.kind = (float)c.kind + .45f * c.cook; tone(c.who, o.tone);
        o.floor = c.down ? o.p[1] - reach(c, V3{0, 1, 0}) : o.p[1] < -.12f ? -40.f : -99.f;      /* over the edge: it goes dark on its way down */
    }
    for (size_t i = 0; i < g.stumps().size() && i < (size_t)kMaxStumps; ++i) {
        const Stump &s = g.stumps()[i];
        if (!rides(s)) { out.stump_seen[i].uid = 0; continue; }
        const Pose &q = f.fighter[s.slot].pose[s.part];
        ChunkGpu &o = piece(s.prop, out.stump_seen[i], s.seed | 1u, out_of(q, s.local), between(V3{1, 0, 0}, normalize(dir_out(q, s.axis))), 0);
        o.scale = s.radius / kLimb; o.seed = (float)(s.seed % 9973u); o.kind = (float)Meat::Stump; o.wet = 1; o.floor = -99.f; tone(f.fighter[s.slot].who, o.tone);
    }
    for (size_t i = 0; i < 2 * g.ropes().size(); ++i) {
        const size_t j = i % g.ropes().size();
        const Rope &r = g.ropes()[j];
        GutsStream::RopeSeen &was = out.rope_seen[j];
        if (!r.uid || r.n < 2) { was.uid = 0; continue; }
        const bool brief = r.n <= kShortRope;
        if (brief != (i < g.ropes().size())) continue;
        out.rope_short += brief;
        /* The bodies of this picture are newer than its liquids and pieces: what
         * hangs on one follows it, less and less further along. */
        V3 pull[2];
        for (int e = 0; e < 2; ++e) {
            const Pin &k = r.pin[e];
            if (k.slot < 0 || !f.fighter[k.slot].live || !f.fighter[k.slot].mesh) continue;
            const int i = e ? r.n - 1 : 0;
            const V3 d = out_of(f.fighter[k.slot].pose[k.part], k.local) - mix(r.prev[i], r.p[i], a);
            if (dot(d, d) < .16f) pull[e] = d;
        }
        V3 p[kRopeNodes];
        for (int i = 0; i < r.n; ++i) { const float t = (float)i / (float)(r.n - 1); p[i] = mix(r.prev[i], r.p[i], a) + pull[0] * ((1 - t) * (1 - t)) + pull[1] * (t * t); }
        const bool known = was.uid == r.uid && was.n > 1;
        const int slid = known ? r.n - was.n : 0;                   /* gut feeds in at the first node */
        const size_t first = out.ropes.size();
        out.ropes.resize(first + (size_t)kRopeTexels * 4);
        V3 side = normalize(cross(p[1] - p[0], V3{.3f, .9f, .2f}), {1, 0, 0});
        float run = (float)(r.seed % 997u) * .013f + (float)(r.want - r.n) * r.seg;
        for (int i = 0; i < kRopeNodes; ++i) {
            const int k = std::min(i, r.n - 1);                     /* the rest folds into the last one */
            const V3 t = normalize(k + 1 < r.n ? p[k + 1] - p[k] : p[k] - p[k - 1], {0, 1, 0});
            side = normalize(side - t * dot(side, t), {1, 0, 0});     /* carried along, so it never spins */
            if (i && i < r.n) run += length(p[i] - p[i - 1]);
            const float end = r.kind == Meat::Gut ? 1.f : .35f + .65f * std::min(1.f, 2.f * std::min((float)k, (float)(r.n - 1 - k)) / (float)r.n + .1f);
            float *v = out.ropes.data() + first + (size_t)i * 12;
            put(v, p[k]); v[3] = r.radius * end; put(v + 4, side); v[7] = run;
            put(v + 8, known ? was.p[std::max(0, std::min(was.n - 1, k - slid))] : p[k]); v[11] = (float)(r.seed % 9973u);
        }
        int low = 0;
        for (int i = 1; i < r.n; ++i) if (p[i].y < p[low].y) low = i;
        out.ropes[first + 12 + 11] = r.age > .3f && length(r.p[low] - r.prev[low]) < .02f ? p[low].y - r.radius : -99.f;      /* the ground it lies on */
        float *v = out.ropes.data() + first + (size_t)kRopeNodes * 12;
        v[0] = (float)r.kind + .45f * r.cook; v[1] = (float)(r.n - 1); v[2] = clamp(1.f - r.age * .010f, .40f, 1.f); v[3] = r.radius;
        was.uid = r.uid; was.n = r.n; std::copy(p, p + r.n, was.p);
        ++out.rope_count;
    }
}

void guts_clear_lens(GutsStream &s, V3 eye) {
    const auto room = [&](const float *p, float size) { return clamp((length(V3{p[0], p[1], p[2]} - eye) - .42f - size) / .40f, .001f, 1.f); };
    for (const ChunkBatch &b : s.batches) {
        const float size = length(prop_info(b.prop).half);
        for (int i = b.first; i < b.first + b.count; ++i) s.chunks[(size_t)i].scale *= room(s.chunks[(size_t)i].p, size * s.chunks[(size_t)i].scale);
    }
    for (size_t r = 0; r * kRopeTexels * 4 < s.ropes.size(); ++r) for (int i = 0; i < kRopeNodes; ++i) { float *v = s.ropes.data() + (r * kRopeTexels + (size_t)i * 3) * 4; v[3] *= room(v, .02f); }
}

void guts_proxy(const Guts &g, const Frame &f, float alpha, std::vector<V3> &c, std::vector<uint32_t> &col) {
    c.clear(); col.clear();
    const float a = clamp(alpha, 0, 1);
    const auto tri = [&](V3 x, V3 y, V3 z, uint32_t k) { c.push_back(x); c.push_back(y); c.push_back(z); col.push_back(k); };
    const auto lump = [&](V3 p, const Quat &q, V3 h, uint32_t k) {
        const V3 x = turn(q, V3{h.x, 0, 0}), y = turn(q, V3{0, h.y, 0}), z = turn(q, V3{0, 0, h.z});
        for (int i = 0; i < 8; ++i) {
            const V3 u = p + x * (i & 1 ? -1.f : 1.f), v = p + y * (i & 2 ? -1.f : 1.f), w = p + z * (i & 4 ? -1.f : 1.f);
            const bool turned = ((i & 1) + ((i >> 1) & 1) + ((i >> 2) & 1)) & 1;
            if (turned) tri(u, w, v, k); else tri(u, v, w, k);
        }
    };
    for (const Chunk &q : g.chunks()) if (q.uid && !q.in && std::max(q.half.x, std::max(q.half.y, q.half.z)) > .016f) lump(mix(q.prev, q.p, a), blend(q.prev_q, q.q, a), q.half * .92f, seared(meat_rgb(q.kind), q.cook));
    for (const Stump &s : g.stumps()) { const FighterView &w = f.fighter[s.slot]; if (s.prop != Prop::Count && w.live && w.mesh) lump(out_of(w.pose[s.part], s.local), Quat{}, V3{1, 1, 1} * (s.radius * .7f), meat_rgb(Meat::Muscle)); }
    for (const Rope &r : g.ropes()) {
        if (!r.uid || r.n < 2 || r.radius < .0045f) continue;
        const int hop = 2;
        const uint32_t skin = seared(meat_rgb(r.kind), r.cook);
        V3 side = normalize(cross(r.p[1] - r.p[0], V3{.3f, .9f, .2f}), {1, 0, 0}), last[3];
        for (int i = 0; i < r.n; i += hop) {
            const int e = std::min(i + hop, r.n - 1);
            const V3 p = mix(r.prev[i], r.p[i], a), t = normalize(e > i ? r.p[e] - r.p[i] : r.p[i] - r.p[i - 1], {0, 1, 0});
            side = normalize(side - t * dot(side, t), {1, 0, 0});
            const V3 up = cross(t, side); V3 ring[3];
            for (int k = 0; k < 3; ++k) { const float w = 2.0944f * (float)k; ring[k] = p + (side * std::cos(w) + up * std::sin(w)) * (r.radius * 1.05f); }
            if (i) for (int k = 0; k < 3; ++k) { const int m = (k + 1) % 3; tri(last[k], last[m], ring[k], skin); tri(ring[k], last[m], ring[m], skin); }
            std::copy(ring, ring + 3, last);
        }
    }
}
} // namespace tkgore
