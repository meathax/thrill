#include "tk_gore_sim.h"
#include "tk_gore_frame.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <tuple>
#include <emmintrin.h>

namespace tkgore {
namespace {
constexpr float kPi = 3.14159265f, kGravity = 9.81f, kGrid = 0.25f;
constexpr int kMaxCells = 192;       /* per chart axis */
constexpr float kFilmPinMl = 0.16f;  /* ml a 4 cm cell holds before it moves (0.1 mm) */
constexpr float kPoolMl = 1.45f;     /* the same on level ground: a puddle stands about a millimetre high */
constexpr float kFightMl = 5600.f, kBodyMl = 9000.f;    /* what all wounds of one body can give, in a fight and in a kill */

struct MatInfo { float splash, absorb, dry_sec, pin; };
/* splash: share thrown back; absorb: footprint growth; pin: hold multiplier */
const MatInfo k_mat[(int)Material::Count] = {
    {1.00f, 0.9f, 55.f, 1.0f},  /* Tile    */
    {0.65f, 1.2f, 30.f, 2.4f},  /* Stone   */
    {1.10f, 0.8f, 70.f, 0.7f},  /* Metal   */
    {0.80f, 0.6f, 60.f, 0.5f},  /* Grate   */
    {0.25f, 1.4f, 25.f, 3.0f},  /* Fabric  */
    {0.45f, 1.0f, 45.f, 1.2f},  /* Skin    */
    {0.60f, 0.9f, 60.f, 1.0f},  /* Leather */
    {0.50f, 1.0f, 1.0f, 0.1f},  /* Water   */
};

inline uint64_t mix64(uint64_t z) {
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
inline float drop_radius(float ml) { return std::cbrt(ml * 1e-6f * 0.75f / kPi); }
inline float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
inline V3 rot(const Pose &q, V3 a) {
    return {q.r[0] * a.x + q.r[1] * a.y + q.r[2] * a.z,
            q.r[3] * a.x + q.r[4] * a.y + q.r[5] * a.z,
            q.r[6] * a.x + q.r[7] * a.y + q.r[8] * a.z};
}
inline V3 unrot(const Pose &q, V3 a) {
    return {q.r[0] * a.x + q.r[3] * a.y + q.r[6] * a.z,
            q.r[1] * a.x + q.r[4] * a.y + q.r[7] * a.z,
            q.r[2] * a.x + q.r[5] * a.y + q.r[8] * a.z};
}
void basis(V3 n, V3 &a, V3 &b) {
    a = normalize(cross(std::fabs(n.y) < 0.9f ? V3{0, 1, 0} : V3{1, 0, 0}, n), {1, 0, 0});
    b = cross(n, a);
}
/* 0..1, smooth, the same every time: how uneven the ground is under a puddle. */
float uneven(int chart, float x, float y) {
    const float fx = std::floor(x), fy = std::floor(y), u = x - fx, v = y - fy, su = u * u * (3 - 2 * u), sv = v * v * (3 - 2 * v);
    const auto h = [&](float a, float b) { return (float)(mix64(((uint64_t)(uint32_t)(int32_t)a << 32) ^ (uint32_t)(int32_t)b ^ ((uint64_t)chart << 52)) >> 40) * (1.f / 16777216.f); };
    return (h(fx, fy) * (1 - su) + h(fx + 1, fy) * su) * (1 - sv) + (h(fx, fy + 1) * (1 - su) + h(fx + 1, fy + 1) * su) * sv;
}
/* std::floor is a call into the C library on the plainest x86-64. */
inline int down(float v) { const int i = (int)v; return i - ((float)i > v); }
/* Every live drop, in the order of its slot. One that is made meanwhile in a later slot still has its turn. */
template <class F> inline void each(const std::vector<uint64_t> &live, F f) {
    for (size_t w = 0; w < live.size(); ++w)
        for (uint64_t done = 0, b; (b = live[w] & ~done) != 0;) { const int k = first_bit(b); done |= (2ull << k) - 1; f((int)(w * 64) + k); }
}
/* Every cell that ever held anything, for whoever adds them up. */
inline void held(Chart &c, int x, int y) {
    if (c.tx1 < c.tx0) { c.tx0 = c.tx1 = x; c.ty0 = c.ty1 = y; return; }
    c.tx0 = std::min(c.tx0, x); c.tx1 = std::max(c.tx1, x); c.ty0 = std::min(c.ty0, y); c.ty1 = std::max(c.ty1, y);
}
inline float ribbon_weight(float f) { return f < .15f ? 1.9f : 1.25f - .9f * f; }
} // namespace

struct Sim::Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed) {}
    uint64_t next() { return mix64(s += 0x9E3779B97F4A7C15ull); }
    float u() { return (float)(next() >> 40) * (1.f / 16777216.f); }
    float s1() { return u() * 2 - 1; }
    float range(float a, float b) { return a + (b - a) * u(); }
};

double Mass::error() const {
    const double held = airborne + wet + dry + coat + drained + mist + discarded;
    return emitted > 0 ? std::fabs(emitted - held) / emitted : std::fabs(held);
}

const char *shape_name(Shape s) {
    static const char *const k[] = {"compact", "fan", "rising", "sheet", "radial", "ring"};
    return s < Shape::Count ? k[(int)s] : "unknown";
}
bool shape_from_name(const char *n, Shape &out) {
    for (int i = 0; n && i < (int)Shape::Count; ++i)
        if (!std::strcmp(n, shape_name((Shape)i))) { out = (Shape)i; return true; }
    return false;
}
SprayProfile default_profile(Shape s) {
    SprayProfile p;
    p.shape = s;
    std::snprintf(p.name, sizeof p.name, "%s", shape_name(s));
    const auto set = [&](float ml, int drops, int ribbons, float speed, float spread, float lift, float mist, int release) {
        p.volume_ml = ml; p.drops = (uint16_t)drops; p.ribbons = (uint8_t)ribbons; p.speed = speed;
        p.spread_deg = spread; p.lift = lift; p.mist = mist; p.release_ticks = (uint8_t)release;
    };
    switch (s) {
    case Shape::Fan:    set(60, 110, 9, 6.2f, 62, .18f, .06f, 5); break;
    case Shape::Rising: set(65, 80, 7, 5.6f, 9, 1.6f, .06f, 8); break;
    case Shape::Sheet:  set(55, 60, 14, 5.0f, 12, .12f, .05f, 9); break;
    case Shape::Radial: set(85, 170, 8, 4.2f, 80, .1f, .09f, 5); break;
    case Shape::Ring:   set(80, 190, 12, 4.6f, 11, 0, .08f, 3); break;
    default: break;
    }
    return p;
}

Sim::Sim(const Capacity &cap) : cap_(cap) {
    drops_.resize(cap_.drops); drag_.resize(cap_.drops); live_.resize((cap_.drops + 63) / 64);
    free_.reserve(cap_.drops);
    clear();
}

/* --- arena --------------------------------------------------------------- */

void Sim::set_arena(const std::vector<InTri> &in) {
    clear();
    tris_.clear(); charts_.clear(); gstart_.clear(); gitem_.clear(); rough_.clear(); delta_.clear();
    std::vector<int> parent;
    std::vector<Material> mats;
    for (const InTri &t : in) {
        const V3 c = cross(t.b - t.a, t.c - t.a);
        if (length(c) < 1e-5f) continue;
        RTri r;
        r.a = t.a; r.b = t.b; r.c = t.c; r.n = normalize(c); r.open = t.open; r.part = t.part;
        parent.push_back((int)tris_.size());
        tris_.push_back(r);
        mats.push_back(t.mat);
    }
    if (tris_.empty()) { gx_ = gy_ = gz_ = 0; return; }
    const auto find = [&](int i) { while (parent[i] != i) i = parent[i] = parent[parent[i]]; return i; };
    const auto q = [](float v) { return (int)std::lround(v * 200.f); };

    /* Coplanar triangles that share a corner become one chart, so liquid
     * crosses texture tiles without a seam. */
    std::map<std::tuple<int, int, int>, std::vector<int>> verts;
    for (int i = 0; i < (int)tris_.size(); ++i)
        for (const V3 &p : {tris_[i].a, tris_[i].b, tris_[i].c}) {
            auto &list = verts[std::make_tuple(q(p.x), q(p.y), q(p.z))];
            for (int j : list)
                if (mats[i] == mats[j] && dot(tris_[i].n, tris_[j].n) > 0.9994f &&
                    std::fabs(dot(tris_[i].n, tris_[i].a - tris_[j].a)) < 0.012f)
                    parent[find(i)] = find(j);
            list.push_back(i);
        }
    std::map<int, int> chart_of;
    for (int i = 0; i < (int)tris_.size(); ++i) {
        const auto ins = chart_of.emplace(find(i), (int)charts_.size());
        if (ins.second) {
            Chart c;
            c.n = tris_[find(i)].n; c.mat = mats[i];
            charts_.push_back(c);
        }
        tris_[i].chart = ins.first->second;
        charts_[tris_[i].chart].tris.push_back((uint32_t)i);
    }
    for (Chart &c : charts_) {
        if (std::fabs(c.n.y) < 0.95f) { c.v = normalize(V3{0, 1, 0} - c.n * c.n.y); c.u = cross(c.v, c.n); }
        else { c.u = normalize(V3{1, 0, 0} - c.n * c.n.x); c.v = cross(c.n, c.u); }
        float s0 = 1e9f, s1 = -1e9f, t0 = 1e9f, t1 = -1e9f;
        const V3 ref = tris_[c.tris[0]].a;
        for (uint32_t ti : c.tris)
            for (const V3 &p : {tris_[ti].a, tris_[ti].b, tris_[ti].c}) {
                const float s = dot(p - ref, c.u), t = dot(p - ref, c.v);
                s0 = std::min(s0, s); s1 = std::max(s1, s);
                t0 = std::min(t0, t); t1 = std::max(t1, t);
            }
        c.o = ref + c.u * s0 + c.v * t0;
        c.w = s1 - s0; c.h = t1 - t0;
        c.cell = std::max(0.04f, std::max(c.w, c.h) / kMaxCells);
        c.gw = std::max(1, (int)std::ceil(c.w / c.cell));
        c.gh = std::max(1, (int)std::ceil(c.h / c.cell));
        const V3 g = V3{0, -1, 0} + c.n * c.n.y;     /* gravity along the surface */
        c.gu = dot(g, c.u); c.gv = dot(g, c.v); c.slope = length(g);
    }

    size_t cells = 0;
    for (const Chart &c : charts_) cells = std::max(cells, (size_t)c.gw * c.gh);
    delta_.assign(cells, 0); rough_.resize(charts_.size());
    streams_.resize(charts_.size());

    /* Visual atlas: shelf packing at the densest scale that fits. */
    std::vector<int> order(charts_.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = (int)i;
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return charts_[a].h > charts_[b].h; });
    const float A = (float)cap_.arena_atlas;
    for (float scale = 400.f; scale > 1.f; scale *= 0.9f) {   /* px per metre */
        float x = 0, y = 0, shelf = 0;
        bool ok = true;
        for (int i : order) {
            Chart &c = charts_[i];
            const float w = std::ceil(c.w * scale) + 4, h = std::ceil(c.h * scale) + 4;
            if (w > A || h > A) { ok = false; break; }
            if (x + w > A) { x = 0; y += shelf; shelf = 0; }
            if (y + h > A) { ok = false; break; }
            c.ax = x + 2; c.ay = y + 2; c.ascale = scale;
            x += w; shelf = std::max(shelf, h);
        }
        if (ok) break;
    }

    /* Uniform grid for swept collision. */
    V3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    for (const RTri &t : tris_)
        for (const V3 &p : {t.a, t.b, t.c}) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        }
    gmin_ = lo - V3{.01f, .01f, .01f};
    gx_ = std::min(200, (int)((hi.x - gmin_.x) / kGrid) + 1);
    gy_ = std::min(100, (int)((hi.y - gmin_.y) / kGrid) + 1);
    gz_ = std::min(200, (int)((hi.z - gmin_.z) / kGrid) + 1);
    const auto cell = [](float v, float g, int n) { return std::max(0, std::min(n - 1, (int)std::floor((v - g) / kGrid))); };
    std::vector<std::pair<uint32_t, uint32_t>> pairs;
    for (uint32_t i = 0; i < tris_.size(); ++i) {
        const RTri &t = tris_[i];
        const int x0 = cell(std::min({t.a.x, t.b.x, t.c.x}), gmin_.x, gx_), x1 = cell(std::max({t.a.x, t.b.x, t.c.x}), gmin_.x, gx_);
        const int y0 = cell(std::min({t.a.y, t.b.y, t.c.y}), gmin_.y, gy_), y1 = cell(std::max({t.a.y, t.b.y, t.c.y}), gmin_.y, gy_);
        const int z0 = cell(std::min({t.a.z, t.b.z, t.c.z}), gmin_.z, gz_), z1 = cell(std::max({t.a.z, t.b.z, t.c.z}), gmin_.z, gz_);
        const float rad = kGrid * .5f * (std::fabs(t.n.x) + std::fabs(t.n.y) + std::fabs(t.n.z)) + 1e-3f;
        for (int z = z0; z <= z1; ++z) for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
            const V3 mid = gmin_ + V3{(x + .5f) * kGrid, (y + .5f) * kGrid, (z + .5f) * kGrid};
            if (std::fabs(dot(mid - t.a, t.n)) <= rad) pairs.emplace_back((uint32_t)((z * gy_ + y) * gx_ + x), i);
        }
    }
    std::sort(pairs.begin(), pairs.end());
    gstart_.assign((size_t)gx_ * gy_ * gz_ + 1, 0);
    for (const auto &p : pairs) { ++gstart_[p.first + 1]; gitem_.push_back(p.second); }
    for (size_t i = 1; i < gstart_.size(); ++i) gstart_[i] += gstart_[i - 1];
}

void Sim::ensure_cells(Chart &c) {
    if (!c.wet.empty()) return;
    const size_t n = (size_t)c.gw * c.gh;
    c.wet.assign(n, 0); c.dry.assign(n, 0); c.cover.assign(n, 0);
    for (uint32_t ti : c.tris) {
        const RTri &t = tris_[ti];
        const V3 *vs[3] = {&t.a, &t.b, &t.c};
        float s[3], v[3];
        for (int k = 0; k < 3; ++k) { s[k] = dot(*vs[k] - c.o, c.u) / c.cell; v[k] = dot(*vs[k] - c.o, c.v) / c.cell; }
        const int x0 = std::max(0, (int)std::min({s[0], s[1], s[2]})), x1 = std::min(c.gw - 1, (int)std::max({s[0], s[1], s[2]}));
        const int y0 = std::max(0, (int)std::min({v[0], v[1], v[2]})), y1 = std::min(c.gh - 1, (int)std::max({v[0], v[1], v[2]}));
        const float area = (s[1] - s[0]) * (v[2] - v[0]) - (v[1] - v[0]) * (s[2] - s[0]), sgn = area < 0 ? -1.f : 1.f;
        for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
            bool in = true;                       /* a partly covered cell still holds liquid */
            for (int k = 0; k < 3 && in; ++k) {
                const int m = (k + 1) % 3;
                const float ex = s[m] - s[k], ey = v[m] - v[k], l = std::sqrt(ex * ex + ey * ey) + 1e-6f;
                in = sgn * (ex * (y + .5f - v[k]) - ey * (x + .5f - s[k])) / l > -.75f;
            }
            if (in) c.cover[(size_t)y * c.gw + x] = 1;
        }
    }
}

/* --- fighters ------------------------------------------------------------ */

void Sim::clear_fighter(int s) {
    if (s < 0 || s >= kSlots) return;
    for (Jet &j : jets_) if (j.slot == s) j = Jet{};
    if (vent_.slot == s) vent_ = {};
    for (Coat &c : coat_[s]) { discarded_ += c.ml; c = Coat{}; }
    bath_[s] = Bath{};
    for (Emitter &e : emitters_)
        if (e.ev.victim == s) { discarded_ += e.budget; e.budget = 0; e.left = 0; }
    bleeds_.erase(std::remove_if(bleeds_.begin(), bleeds_.end(), [&](const Bleed &b) { return b.slot == s; }), bleeds_.end());
    bled_[s] = 0;
    const size_t had = paint_.size();
    paint_.erase(std::remove_if(paint_.begin(), paint_.end(), [&](const Paint &p) { return p.chart < 0 && p.slot == s; }), paint_.end());
    if (paint_.size() != had) { ++paint_cut_; hashed_marks_ = 0; }
    posed_[s] = false; part_count_[s] = 0; generation_[s] = 0; frozen_[s] = false;
}
void Sim::set_fighter(int s, uint32_t gen, const PartShape *parts, int n) {
    if (s < 0 || s >= kSlots || !parts) return;
    if (generation_[s] != gen) clear_fighter(s);
    generation_[s] = gen;
    part_count_[s] = std::max(0, std::min(n, kParts));
    for (int i = 0; i < kParts; ++i) shape_[s][i] = i < part_count_[s] ? parts[i] : PartShape{};
}
void Sim::set_pose(int s, const Pose *q, int n) {
    if (s < 0 || s >= kSlots || !q) return;
    for (int i = 0; i < std::min(n, part_count_[s]); ++i) {
        prev_pose_[s][i] = posed_[s] ? pose_[s][i] : q[i];
        pose_[s][i] = q[i];
        const PartShape &p = shape_[s][i];
        mid_[s][i] = part_world(s, i, (p.lo + p.hi) * .5f);
        rad_[s][i] = length(p.hi - p.lo) * .5f;
    }
    posed_[s] = true;
}
void Sim::detach(int s, uint32_t hidden) {
    if (s < 0 || s >= kSlots || !hidden) return;
    for (Emitter &e : emitters_)
        if (e.left > 0 && e.ev.victim == s && e.ev.victim_part >= 0 && (hidden >> e.ev.victim_part & 1u)) { discarded_ += e.budget; e.budget = 0; e.left = 0; }
    /* A wound goes on bleeding where the lost part was torn off. */
    for (Bleed &b : bleeds_) {
        if (b.slot != s || !posed_[s] || !(hidden >> b.part & 1u)) continue;
        const V3 w = part_world(s, b.part, b.at);
        float near = .55f; int on = -1;
        for (int p = 0; p < part_count_[s]; ++p) if (shape_[s][p].valid && !(hidden >> p & 1u)) { const float d = length(mid_[s][p] - w) - rad_[s][p] * .6f; if (d < near) { near = d; on = p; } }
        if (on < 0) {                     /* nothing is left of him: what a kill had not let out yet gathers on the ground there */
            Hit h;
            if (!b.kill || !sweep_arena(w + V3{0, .10f, 0}, w - V3{0, 2.5f, 0}, h) || h.n.y < .7f) { b.left = 0; continue; }
            b.slot = kSlots; b.part = -1; b.at = h.p; b.jet = -1; b.jet_uid = 0;
            continue;
        }
        const PartShape &q = shape_[s][on]; const V3 l = part_local(s, on, w);
        b.part = (int8_t)on; b.at = {clampf(l.x, q.lo.x, q.hi.x), clampf(l.y, q.lo.y, q.hi.y), clampf(l.z, q.lo.z, q.hi.z)};
    }
}
V3 Sim::part_world(int s, int p, V3 l) const { return rot(pose_[s][p], l) + pose_[s][p].t; }
V3 Sim::part_local(int s, int p, V3 w) const { return unrot(pose_[s][p], w - pose_[s][p].t); }

/* --- pools --------------------------------------------------------------- */

int Sim::alloc(int b) {
    if (free_.empty()) { ++st_.pool_denied; return -1; }
    /* A pool past its own reservation may only use what nobody has reserved. */
    uint32_t reserved = 0;
    for (int i = 0; i <= kSlots; ++i) {
        const uint32_t r = i == kSlots ? cap_.reserve_finisher : cap_.reserve_per_slot;
        if (i != b && used_[i] < r) reserved += r - used_[i];
    }
    const uint32_t mine = b == kSlots ? cap_.reserve_finisher : cap_.reserve_per_slot;
    if (used_[b] >= mine && free_.size() <= reserved) { ++st_.pool_denied; return -1; }
    const int i = (int)free_.back();
    free_.pop_back();
    ++used_[b];
    return i;
}
int Sim::spawn(V3 p, V3 v, float ml, DropKind k, int gen, int slot, uint64_t ev, int skip) {
    if (!(ml > 0)) return -1;
    slot = std::max(0, std::min(kSlots, slot));
    const int i = alloc(slot);
    if (i < 0) { discarded_ += ml; return -1; }
    Drop &d = drops_[i];
    d = Drop{};
    d.p = d.prev = p; d.v = v; d.ml = ml; d.r = drop_radius(ml);
    d.kind = k; d.gen = (uint8_t)gen; d.slot = (int8_t)slot; d.event = ev;
    if (k == DropKind::Gush) ++gush_count_;
    d.uid = uid_++; d.skip_slot = (int8_t)skip;
    live_[(size_t)i / 64] |= 1ull << (i & 63);
    drag_[(size_t)i] = kStepSec * .32f * clampf(.004f / std::max(d.r, .0006f), .3f, 5.f);
    ++st_.drops_spawned; ++st_.live_drops;
    st_.peak_drops = std::max(st_.peak_drops, st_.live_drops);
    return i;
}
void Sim::kill(int i) {
    Drop &d = drops_[i];
    if (!d.uid) return;
    --used_[d.slot];
    if (d.kind == DropKind::Gush) --gush_count_;
    d.uid = 0; d.ml = 0;
    live_[(size_t)i / 64] &= ~(1ull << (i & 63));
    free_.push_back((uint32_t)i);
    --st_.live_drops;
}

/* --- emission ------------------------------------------------------------ */

/* A vent needs actual floor beneath it and a clear path from the ring centre. */
int Sim::floor_at(V3 centre, V3 &mouth) const {
    Hit h;
    if (blocked(centre + V3{0,.22f,0}, mouth + V3{0,.22f,0}) ||
        !sweep_arena(mouth + V3{0,.32f,0}, mouth - V3{0,.35f,0}, h) || h.n.y < .65f) return -1;
    mouth = h.p + V3{0,.02f,0};
    return tris_[h.tri].chart;
}

void Sim::overflow(int chart, V3 at, V3 velocity, float ml) {
    if (chart < 0 || chart >= (int)charts_.size() || !(ml > 0)) return;
    emitted_ += ml;
    if (charts_[chart].mat == Material::Water) { drained_ += ml; return; }
    deposit(chart, at, ml, 0, velocity);
}

void Sim::pour(int lane, int slot, int32_t tick, V3 mouth, V3 velocity, float ml) {
    if (lane < 0 || lane >= kJets || slot < 0 || slot >= kSlots || !(ml > 0)) return;
    Jet &j = jets_[lane];
    const bool follows = j.slot == slot && j.tick == tick - 1 && length(mouth - j.end) < .35f;
    if (!follows) j = Jet{};
    j.start = follows ? j.end : mouth;
    j.end = mouth; j.slot = slot; j.tick = tick; j.v = velocity; j.ml = ml;
}

bool Sim::submit(const Event &ev) {
    const bool dup = std::any_of(seen_.begin(), seen_.end(), [&](const Seen &s) { return s.id == ev.id; });
    if (!ev.id || dup) { ++st_.duplicate_events; return false; }
    if (seen_.size() >= 4096) seen_.erase(seen_.begin(), seen_.begin() + 2048);
    seen_.push_back({ev.id, ev.tick});
    ++st_.events;
    const float sev = clampf(ev.severity, .2f, 2.5f), total = ev.profile.volume_ml * sev;
    emitted_ += total;
    const bool attached = ev.victim >= 0 && ev.victim < kSlots && ev.victim_part >= 0 &&
                          ev.victim_part < part_count_[ev.victim] && posed_[ev.victim];
    Event e0 = ev;
    if (!attached) e0.victim_part = -1;
    const bool weeps = ev.profile.release_ticks && emitters_.size() < cap_.emitters;
    const float now = weeps ? .72f : 1.f;
    burst(e0, ev.pos, total * now, now, 1, true);
    if (weeps) {
        Emitter e;
        e.ev = e0; e.left = ev.profile.release_ticks; e.budget = total - total * now;
        e.local = attached ? part_local(ev.victim, ev.victim_part, ev.pos) : ev.pos;
        emitters_.push_back(e);
    }
    /* A hard hit leaves a trail of drops, a kill empties the body. Burnt flesh is sealed. */
    if (attached && !ev.more && bleeds_.size() < 48 && ev.profile.sound != (uint8_t)CueType::Steam) {
        const float ml = std::min(ev.beat ? 620.f + total * 1.8f : sev >= .6f ? 20.f + 58.f * (sev - .6f) : 0, (ev.beat ? kBodyMl : kFightMl) - bled_[ev.victim]);
        if (ml > 1) {
            Bleed b;
            b.slot = ev.victim; b.part = ev.victim_part; b.kill = ev.beat > 0; b.at = part_local(ev.victim, ev.victim_part, ev.pos); b.left = b.full = ml; b.event = ev.id;
            bled_[ev.victim] += ml;
            bleeds_.push_back(b);
        }
    }
    const bool pumps = ev.act >= 0 && ev.more;               /* the same wound goes on: no blow to hear */
    const Material struck = attached && shape_[ev.victim][ev.victim_part].valid
        ? shape_[ev.victim][ev.victim_part].mat : Material::Skin;
    if (!pumps) cue(CueType::Impact, struck, ev.pos, sev * ev.profile.accent, ev.id, ev.tick, 0);
    cue(CueType::Spray, Material::Skin, ev.pos, sev * ev.profile.accent * (pumps ? .22f : 1.f), ev.id, ev.tick, 0);
    if (!ev.more && ev.act < 0 && ev.profile.sound != (uint8_t)CueType::Steam) {
        const bool hard = ev.profile.shape == Shape::Radial || ev.profile.shape == Shape::Ring;
        say(ev.beat || sev > 1.02f || (hard && sev > .9f), ev.beat || sev > .9f, ev.beat || sev > 1.1f, ev.pos, ev.beat ? 1.8f : .5f + .9f * std::max(0.f, sev - .8f), ev.id, ev.tick);
    }
    if (ev.profile.sound >= (uint8_t)CueType::Chain && ev.profile.sound < (uint8_t)CueType::Count) cue((CueType)ev.profile.sound, Material::Metal, ev.pos, .8f * sev, ev.id, ev.tick, 0);
    for (Cue &c : cues_) if (c.event == ev.id && c.type <= CueType::Spray) {
        c.slot = ev.victim;
        c.continuing = pumps;
    }
    return true;
}

void Sim::burst(const Event &ev, V3 pos, float ml, float share, uint32_t stream, bool first) {
    const SprayProfile &pr = ev.profile;
    /* Independent streams: a cosmetic change never moves mass-bearing drops. */
    Rng core(mix64(ev.seed ^ (0x1000ull * stream + 1))), rib(mix64(ev.seed ^ (0x1000ull * stream + 2))), fog(mix64(ev.seed ^ (0x1000ull * stream + 3)));
    const int slot = ev.beat ? kSlots : std::max(0, (int)ev.victim);
    const float sev = clampf(ev.severity, .2f, 2.5f), strike = length(ev.velocity);
    V3 d = normalize(ev.velocity + ev.normal * (.35f * strike + .4f), ev.normal);
    d = normalize(d + V3{0, pr.lift, 0});
    V3 side, up;
    basis(d, side, up);
    if (pr.shape == Shape::Fan || pr.shape == Shape::Sheet) {   /* lie in the swept plane */
        const V3 s = normalize(ev.velocity - ev.normal * dot(ev.velocity, ev.normal), side);
        side = normalize(s - d * dot(s, d), side);
        up = cross(d, side);
    }
    const float speed = pr.speed * (.75f + .25f * clampf(strike / 6.f, 0, 1.6f)) * (.8f + .2f * sev) * (first ? 1.f : .55f);
    const float cone = pr.spread_deg * kPi / 180.f;
    const auto around = [&](float t, float f) { return d * std::cos(t) + (side * std::cos(f) + up * std::sin(f)) * std::sin(t); };
    const auto aim = [&](Rng &r, V3 &origin) -> V3 {
        const float a = r.s1(), b = r.s1();
        float v = speed * r.range(.35f, 1.15f);
        switch (pr.shape) {
        case Shape::Fan: {
            const float t = a * cone;
            return (d * std::cos(t) + side * std::sin(t) + up * (b * .07f)) * v;
        }
        case Shape::Rising:
            v = speed * r.range(.55f, 1.05f);
            return around((.35f + .65f * r.u()) * cone, a * kPi) * v;
        case Shape::Sheet:
            origin = origin + side * (a * .17f);
            return (d + side * (a * .35f) + up * (b * .05f)) * v;
        case Shape::Radial: {
            const float f = a * kPi, e = std::fabs(b) * .8f + .12f;
            V3 s, t;
            basis(ev.normal, s, t);
            return ((s * std::cos(f) + t * std::sin(f)) * std::cos(e) + ev.normal * (std::sin(e) * 1.4f)) * v;
        }
        case Shape::Ring: {
            const float f = a * kPi, e = .06f + std::fabs(b) * cone;
            v = speed * r.range(.8f, 1.08f);
            origin = origin + V3{std::cos(f), 0, std::sin(f)} * .12f;
            return V3{std::cos(f) * std::cos(e), std::sin(e), std::sin(f) * std::cos(e)} * v;
        }
        default:
            return around(std::sqrt(r.u()) * cone, a * kPi) * v;
        }
    };

    const float mist_ml = ml * clampf(pr.mist, 0, .3f);
    float liquid = ml - mist_ml;
    mist_ += mist_ml;
    if (puffs_.size() < cap_.puffs) {
        V3 o = pos;
        Puff p;
        p.v = aim(fog, o) * .35f;
        p.p = p.prev = o;
        p.radius = .10f + .05f * sev;
        p.density = clampf(mist_ml * .16f, .1f, 1.f);
        p.seed = (uint32_t)fog.next() & 0x7FFFFFFFu;
        if (pr.sound == (uint8_t)CueType::Steam) { p.seed |= 0x80000000u; if (ev.more) p.density = .55f; }
        puffs_.push_back(p);
    }
    const int skip = ev.act >= 0 && ev.attacker < 0 ? -1 : ev.victim, part = ev.victim_part;      /* what the ground throws up falls on whoever stands there */
    if (first && skip >= 0 && part >= 0) {      /* the struck surface is wetted from the same volume */
        const float got = liquid * .12f;
        liquid -= got;
        coat_[skip][part].ml += got;
        Paint q;
        q.tick = ev.tick; q.slot = (int8_t)skip; q.part = (int8_t)part;
        q.p = part_local(skip, part, ev.pos);
        q.n = unrot(pose_[skip][part], ev.normal);
        q.dir = unrot(pose_[skip][part], d);
        q.radius = .085f + .045f * sev; q.ml = got; q.stretch = 1.5f;
        q.seed = (uint32_t)ev.seed; q.event = ev.id;
        add_paint(q);
    }

    /* Who kills stands in it: a share goes his way, chest to face. */
    if (const int by = ev.attacker; ev.beat && first && by >= 0 && by < kSlots && by != skip && posed_[by] && part_count_[by] > 7 && pr.sound != (uint8_t)CueType::Steam) {
        const V3 to = mid_[by][7] - pos;
        if (const float far_ = length(to); far_ > .05f && far_ < 2.2f) {
            Rng back(mix64(ev.seed ^ (0x1000ull * stream + 4)));
            const int n = ev.more ? 6 : 24;
            const float got = liquid * (ev.more ? .10f : sev > 2.2f ? .15f : .08f);
            liquid -= got;
            float all = 0, w[54];
            for (int k = 0; k < n; ++k) { w[k] = std::exp(1.2f * back.s1()); all += w[k]; }
            for (int k = 0; k < n; ++k) {
                const V3 aim_ = to + V3{back.s1() * .24f, back.s1() * .42f + .12f, back.s1() * .24f};
                const float t = back.range(.10f, .22f) * (.5f + .5f * far_);         /* there after so long, and as much higher as it falls */
                const V3 v = aim_ * (1.f / t) + V3{0, .5f * kGravity * t, 0};
                spawn(pos + v * .008f, v, got * w[k] / all, DropKind::Satellite, 1, slot, ev.id, skip);
            }
        }
    }

    /* The ground can have dozens of open fountains at once. Keep the fine
     * spray on the GPU. Group their CPU liquid into heavier beads with one
     * generation of splashes, leaving room for the continuous jets and hits. */
    const bool well = ev.act >= 0 && ev.attacker < 0;
    const int nodes = std::max(2, (int)cap_.ribbon_nodes);
    int nr = well ? (first && pr.ribbons && !ev.more ? 2 : 0) : std::max(0, (int)std::lround(pr.ribbons * share));
    int nd = well ? (first ? std::clamp((int)(pr.drops * .05f), 8, ev.more ? 20 : 48) : 1) :
        std::max(4, (int)std::lround(pr.drops * share * (.6f + .4f * sev)));
    // The GPU draws the fine veil. Pack the same liquid into fewer CPU
    // beads as simultaneous wounds fill the finisher reservation. Keep the
    // initial ribbons and stop re-emitting full sheets on every trailing tick.
    if (ev.beat && !well) {
        const float fill = float(used_[kSlots]) / std::max(1.f, float(cap_.reserve_finisher));
        const float room = clampf(1.25f - fill, .15f, 1.f);
        const int budget = first ? (ev.more ? 100 : 340) : 12;
        nd = std::min(nd, std::max(4, int(budget * room)));
        nr = first ? std::min(nr, int((ev.more ? 4 : 16) * room)) : 0;
    }
    float node_sum = 0;
    for (int j = 0; j < nodes; ++j) node_sum += ribbon_weight((float)j / (nodes - 1));
    const float rib_ml = nr ? liquid * .45f / (nr * node_sum) : 0, bead_ml = liquid * (nr ? .55f : 1.f);
    for (int k = 0; k < nr; ++k) {
        V3 o = pos;
        const V3 v = aim(rib, o), curl = side * (rib.s1() * .5f) + up * (rib.s1() * .5f);
        int prev = -1;
        for (int j = 0; j < nodes; ++j) {
            const float f = (float)j / (nodes - 1);
            const int i = spawn(o + v * (.012f * (1 - f)), v * (1.f - .62f * f) + curl * f, rib_ml * ribbon_weight(f), DropKind::Bead, well ? 1 : 0, slot, ev.id, skip);
            if (i >= 0 && prev >= 0) { drops_[prev].link = i; drops_[prev].link_uid = drops_[i].uid; }
            prev = i;
        }
    }
    if (nd == 1) {
        V3 o = pos;
        const V3 v = aim(core, o);
        spawn(o, v, bead_ml, DropKind::Bead, 1, slot, ev.id, skip);
        return;
    }
    float wsum = 0;
    std::vector<float> ws((size_t)nd);
    /* Blood breaks up log-normally: a dust of small drops, a few heavy ones. */
    for (float &w : ws) { w = std::exp(1.55f * 2.f * (core.u() + core.u() + core.u() - 1.5f)); wsum += w; }
    for (int k = 0; k < nd; ++k) {
        V3 o = pos;
        const V3 v = aim(core, o);
        const bool heavy = ws[k] > 3.f;
        spawn(o, heavy ? v * .72f : v, bead_ml * ws[k] / wsum, heavy ? DropKind::Bead : DropKind::Satellite, well ? 1 : 0, slot, ev.id, skip);
    }
}

/* In beats at first, thrown out of the wound in arcs that reach the wall and whoever stands there, then it seeps: into the puddle when the wound lies near the ground,
 * as a string of drops while the body stands or hangs. Counted as it leaves. */
void Sim::bleed(int32_t t) {
    for (Bleed &b : bleeds_) {
        const bool loose = b.slot >= kSlots;                             /* its body is gone */
        if (b.left <= 0 || (!loose && (!posed_[b.slot] || frozen_[b.slot]))) continue;
        const float u = b.left / b.full, age = (float)b.age++ * kTickSec;
        const float ml = std::min(b.left, b.full * kTickSec * ((b.kill ? .58f : .30f) * u + .016f) * (1.f + .95f * u * std::sin(age * 7.4f)));
        b.left -= ml; b.owed += ml;
        if (b.left < .05f) { b.owed += b.left; b.left = 0; }
        if (b.owed < b.drop && b.left > 0) continue;
        Rng r(mix64(b.event ^ ((uint64_t)(uint32_t)b.age << 24) ^ 0x424C454544ull));
        Rng well(mix64(b.event + (uint64_t)(b.age % 5)));                 /* a puddle wells up in a few places, always the same ones */
        const V3 p = loose ? b.at + V3{well.s1() * .26f, .02f, well.s1() * .26f} : part_world(b.slot, b.part, b.at);
        Hit h;
        emitted_ += b.owed;
        const float beat = std::sin(age * 7.4f);
        if (!loose && b.kill && u > .16f && age < 11.f && beat > .05f) {
            Rng j(mix64(b.event ^ ((uint64_t)(uint32_t)b.age << 20) ^ 0x4A4554ull));
            const V3 out = normalize(normalize(p - mid_[b.slot][b.part], {0, 1, 0}) + V3{.22f * std::sin(age * 2.3f), .50f, .22f * std::cos(age * 1.7f)}, {0, 1, 0});
            const float ml = b.owed * .66f, fast = (1.9f + 3.0f * u) * (.55f + .45f * beat);
            const int n = ml > 4.f ? 5 : ml > 1.6f ? 3 : ml > .7f ? 2 : 1;
            for (int i = 0; i < n; ++i) {
                const V3 v = out * (fast * j.range(.93f, 1.07f)) + V3{j.s1(), j.s1(), j.s1()} * .13f;
                const int d = spawn(p + v * (kTickSec * ((float)i + .5f) / (float)n), v, ml / n, DropKind::Bead, 1, kSlots, b.event, b.slot);
                if (d >= 0 && b.jet >= 0 && drops_[(size_t)b.jet].uid == b.jet_uid && b.jet_uid && j.u() > .12f) { drops_[(size_t)d].link = b.jet; drops_[(size_t)d].link_uid = b.jet_uid; }
                b.jet = d; b.jet_uid = d >= 0 ? drops_[(size_t)d].uid : 0;
            }
            b.owed -= ml;
        } else { b.jet = -1; b.jet_uid = 0; }
        if (sweep_arena(p + V3{0, .10f, 0}, p - V3{0, .34f, 0}, h) && h.n.y > .7f && charts_[tris_[h.tri].chart].mat != Material::Water) {
            const V3 at = h.p + V3{r.s1() * .035f, 0, r.s1() * .035f};
            deposit(tris_[h.tri].chart, at, b.owed);
            b.pooled += b.owed;
            if (b.pooled > 12.f || b.left <= 0) {
                Paint q;
                q.tick = t; q.chart = tris_[h.tri].chart; q.kind = PaintKind::Pool; q.p = at; q.n = h.n; q.dir = charts_[q.chart].u; q.radius = .02f; q.ml = b.pooled; q.event = b.event;
                add_paint(q);
                b.pooled = 0;
            }
        } else {
            const int n = b.owed > 1.1f ? 2 : 1;
            for (int i = 0; i < n; ++i) spawn(p + V3{r.s1() * .008f, -.01f * (float)i, r.s1() * .008f}, V3{r.s1() * .16f, r.range(-.5f, .1f), r.s1() * .16f}, b.owed / n, DropKind::Drip, 1, b.kill ? kSlots : b.slot, b.event, b.slot);
        }
        b.owed = 0; b.drop = b.kill ? r.range(.5f, 1.3f) : r.range(.10f, .55f);
    }
    bleeds_.erase(std::remove_if(bleeds_.begin(), bleeds_.end(), [](const Bleed &b) { return b.left <= 0; }), bleeds_.end());
}

/* --- collision ----------------------------------------------------------- */

bool Sim::sweep_arena(V3 a, V3 b, Hit &h) const {
    if (gstart_.empty()) return false;
    const auto lo = [](float p, float q, float g) { return std::max(0, down((std::min(p, q) - .004f - g) / kGrid)); };
    const auto hi = [](float p, float q, float g, int n) { return std::min(n - 1, down((std::max(p, q) + .004f - g) / kGrid)); };
    const int y0 = lo(a.y, b.y, gmin_.y), y1 = hi(a.y, b.y, gmin_.y, gy_);
    if (y0 > y1) return false; // airborne segment outside the entire arena grid
    const int x0 = lo(a.x, b.x, gmin_.x), x1 = hi(a.x, b.x, gmin_.x, gx_);
    const int z0 = lo(a.z, b.z, gmin_.z), z1 = hi(a.z, b.z, gmin_.z, gz_);
    const V3 d = b - a;
    bool hit = false;
    for (int z = z0; z <= z1; ++z) for (int y = y0; y <= y1; ++y) for (int x = x0; x <= x1; ++x) {
        const size_t c = ((size_t)z * gy_ + y) * gx_ + x;
        for (uint32_t k = gstart_[c]; k < gstart_[c + 1]; ++k) {
            const int ti = (int)gitem_[k];
            const RTri &t = tris_[ti];
            const float dn = dot(d, t.n);
            if (std::fabs(dn) < 1e-9f) continue;
            const float s = -dot(a - t.a, t.n) / dn;
            /* Equal distances resolve by receiver ID, never by visiting order. */
            if (s < -1e-4f || s > 1.0001f || s > h.t || (s == h.t && h.tri >= 0 && ti >= h.tri)) continue;
            const V3 p = a + d * s;
            if (dot(cross(t.b - t.a, p - t.a), t.n) < -1e-5f || dot(cross(t.c - t.b, p - t.b), t.n) < -1e-5f ||
                dot(cross(t.a - t.c, p - t.c), t.n) < -1e-5f) continue;
            h.t = s; h.tri = ti; h.slot = h.part = -1; h.p = p; h.n = dn < 0 ? t.n : t.n * -1.f;
            hit = true;
        }
    }
    return hit;
}

void Sim::bodies() {
    wake_count_ = 0;
    for (int s = 0; s < kSlots; ++s) {
        Body &o = body_[s];
        o.n = 0; o.lo = {1e9f, 1e9f, 1e9f}; o.hi = {-1e9f, -1e9f, -1e9f};
        if (!posed_[s]) continue;
        for (int p = 0; p < part_count_[s]; ++p) {
            const PartShape &q = shape_[s][p];
            const V3 e = (q.hi - q.lo) * .46f, m = mid_[s][p];
            // Limb speeds are fixed for all four substeps, including small parts
            // that move mist but are too thin to catch a drop.
            if (q.valid) {
                const V3 v = (pose_[s][p].t - prev_pose_[s][p].t) * (1.f / kTickSec);
                if (length(v) > 2.5f) wakes_[wake_count_++] = {m, v};
            }
            const float r = rad_[s][p];
            if (!q.valid || e.x < .01f || e.y < .01f || e.z < .01f) continue;
            o.x[o.n] = m.x; o.y[o.n] = m.y; o.z[o.n] = m.z; o.r[o.n] = r; o.part[o.n++] = p;
            o.lo = {std::min(o.lo.x, m.x - r), std::min(o.lo.y, m.y - r), std::min(o.lo.z, m.z - r)};
            o.hi = {std::max(o.hi.x, m.x + r), std::max(o.hi.y, m.y + r), std::max(o.hi.z, m.z + r)};
        }
        for (int i = o.n; i < ((o.n + 3) & ~3); ++i) { o.x[i] = o.y[i] = o.z[i] = 1e9f; o.r[i] = 0; o.part[i] = -1; }
    }
}
bool Sim::sweep(V3 a, V3 b, const Drop &d, Hit &h) const {
    bool hit = sweep_arena(a, b, h);
    const float reach = length(b - a);
    for (int s = 0; s < kSlots; ++s) {
        if (!posed_[s] || (s == d.skip_slot && (d.age < .12f || (d.kind == DropKind::Gush && d.v.y > 0)))) continue;
        if (std::fabs(mid_[s][0].x - a.x) > 1.6f || std::fabs(mid_[s][0].z - a.z) > 1.6f) continue;
        const Body &o = body_[s];
        const float far_ = reach + .001f;
        if (a.x < o.lo.x - far_ || a.x > o.hi.x + far_ || a.y < o.lo.y - far_ || a.y > o.hi.y + far_ || a.z < o.lo.z - far_ || a.z > o.hi.z + far_) continue;
        uint32_t close = 0;
        for (int i = 0; i < o.n; i += 4) {
            const __m128 x = _mm_sub_ps(_mm_load_ps(o.x + i), _mm_set1_ps(a.x)), y = _mm_sub_ps(_mm_load_ps(o.y + i), _mm_set1_ps(a.y)), z = _mm_sub_ps(_mm_load_ps(o.z + i), _mm_set1_ps(a.z)), r = _mm_add_ps(_mm_load_ps(o.r + i), _mm_set1_ps(reach));
            close |= (uint32_t)_mm_movemask_ps(_mm_cmple_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(x, x), _mm_mul_ps(y, y)), _mm_mul_ps(z, z)), _mm_mul_ps(r, r))) << i;
        }
        for (; close; close &= close - 1) {
            const int p = o.part[first_bit(close)];
            const PartShape &q = shape_[s][p];
            const V3 c = (q.lo + q.hi) * .5f, e = (q.hi - q.lo) * .46f;
            V3 la = part_local(s, p, a) - c, lb = part_local(s, p, b) - c;
            la = {la.x / e.x, la.y / e.y, la.z / e.z};
            lb = {lb.x / e.x, lb.y / e.y, lb.z / e.z};
            const V3 v = lb - la;
            const float A = dot(v, v), B = dot(la, v), C = dot(la, la) - 1.f, D = B * B - A * C;
            if (C < 0 || A < 1e-12f || D < 0) continue;    /* started inside: let it leave */
            const float t = (-B - std::sqrt(D)) / A;
            if (t < 0 || t > 1 || t >= h.t) continue;
            const V3 ln = la + v * t;
            h.t = t; h.tri = -1; h.slot = s; h.part = p; h.p = a + (b - a) * t;
            h.n = normalize(rot(pose_[s][p], {ln.x / e.x, ln.y / e.y, ln.z / e.z}));
            hit = true;
        }
    }
    return hit;
}

/* The ground under a puddle, -1..gw by -1..gh. It never changes, and eight hashes a cell are dear. */
inline float Sim::rough(int ci, int x, int y) {
    const Chart &c = charts_[ci];
    std::vector<float> &all = rough_[ci];
    if (all.empty()) all.assign((size_t)(c.gw + 2) * (c.gh + 2), -1.f);
    float &r = all[(size_t)(y + 1) * (c.gw + 2) + (x + 1)];
    if (r < 0) r = .85f * uneven(ci, (float)x * .17f, (float)y * .17f) + .35f * uneven(ci + 64, (float)x * .51f, (float)y * .51f);
    return r;
}
float Sim::deposit(int ci, V3 p, float ml, float dried, V3 velocity) {
    Chart &c = charts_[ci];
    ensure_cells(c);
    const int x = std::max(0, std::min(c.gw - 1, (int)(dot(p - c.o, c.u) / c.cell)));
    const int y = std::max(0, std::min(c.gh - 1, (int)(dot(p - c.o, c.v) / c.cell)));
    const size_t i = (size_t)y * c.gw + x;
    c.cover[i] = 1;
    c.wet[i] += ml - dried; c.dry[i] += dried;
    if (dot(velocity, velocity) > .01f && c.mat != Material::Grate) {
        Stream &s = streams_[ci];
        if (s.cells.empty()) s.cells.resize(c.wet.size());
        Current &a = s.cells[i];
        if (!a.ml) s.moving.push_back((int)i);
        a.ml += ml; a.u += ml * dot(velocity, c.u); a.v += ml * dot(velocity, c.v);
    }
    if (c.ax1 < c.ax0) { c.ax0 = c.ax1 = x; c.ay0 = c.ay1 = y; }
    c.ax0 = std::min(c.ax0, x); c.ax1 = std::max(c.ax1, x);
    c.ay0 = std::min(c.ay0, y); c.ay1 = std::max(c.ay1, y);
    held(c, x, y);
    return c.wet[i];
}

void Sim::land(int i, const Hit &h, int32_t tick, int sub) {
    const Drop d = drops_[i];
    kill(i);
    const float speed = length(d.v), vn = std::max(0.f, -dot(d.v, h.n));
    const Material mat = h.slot >= 0 ? shape_[h.slot][h.part].mat : charts_[tris_[h.tri].chart].mat;
    const MatInfo &mi = k_mat[(int)mat];
    if (mat == Material::Water) {
        drained_ += d.ml;
        cue(CueType::Splash, mat, h.p, d.ml * speed, d.event, tick, sub);
        return;
    }
    const V3 slide = d.v - h.n * dot(d.v, h.n);
    float keep = d.ml;
    Rng r(mix64(d.event ^ ((uint64_t)d.uid << 20)));
    /* Secondary splashes spend the drop's own volume, for two generations. */
    const float share = d.gen < 2 && d.ml > .02f ? clampf((vn - 1.6f) * .075f, 0, d.kind == DropKind::Jet ? .075f : .42f) * mi.splash : 0;
    if (share > .02f && (pressure_ >= 2 || (d.slot == kSlots && used_[kSlots] >= cap_.reserve_finisher))) ++st_.satellites_merged;
    else if (share > .02f) {
        const int n = 1 + (int)std::min(4.f, share * 9.f + (d.ml > .5f ? 1.f : 0.f));
        const float each = d.ml * share / n;
        V3 s, t;
        basis(h.n, s, t);
        for (int k = 0; k < n; ++k) {
            const float f = r.s1() * kPi;
            const V3 v = slide * r.range(.15f, .5f) + (s * std::cos(f) + t * std::sin(f)) * (vn * r.range(.1f, .38f)) + h.n * (vn * r.range(.1f, .34f));
            spawn(h.p + h.n * .006f, v, each, DropKind::Satellite, d.gen + 1, d.slot, d.event, -1);
            keep -= each;
            ++st_.secondaries;
        }
    }
    keep = std::max(0.f, keep);
    Paint q;
    q.tick = tick; q.event = d.event; q.seed = (uint32_t)r.next(); q.ml = keep;
    q.radius = d.r * (3.2f + .95f * std::sqrt(vn)) * mi.absorb;
    q.stretch = 1.f + clampf(length(slide) / std::max(.4f, vn) * .7f * r.range(.45f, 1.3f), 0, 3.4f);
    V3 way = normalize(slide, h.n);
    if (length(slide) > .05f) way = normalize(way + cross(h.n, way) * (r.s1() * .30f), way);   /* no two leave the same track */
    if (h.slot >= 0) {
        const Pose &w = pose_[h.slot][h.part];
        q.slot = (int8_t)h.slot; q.part = (int8_t)h.part;
        q.p = part_local(h.slot, h.part, h.p); q.n = unrot(w, h.n); q.dir = unrot(w, way);
        coat_[h.slot][h.part].ml += keep;
        ++st_.coat_hits;
        add_paint(q);
        if (d.ml > .25f) cue(CueType::Cloth, mat, h.p, d.ml * speed, d.event, tick, sub);
        return;
    }
    q.chart = tris_[h.tri].chart; q.p = h.p; q.n = h.n;
    q.dir = length(slide) > .05f ? way : charts_[q.chart].u;
    q.kind = d.kind == DropKind::Drip ? PaintKind::Drip : q.stretch > 1.6f ? PaintKind::Streak : PaintKind::Splat;
    V3 current{};
    if ((d.kind == DropKind::Jet || d.kind == DropKind::Gush) && h.n.y > .65f && mat != Material::Grate && keep > .1f) {
        /* The stream flattens on impact. Some of the downward speed
         * feeds its forward motion, even on level ground. */
        current = normalize(slide, q.dir) * std::min(2.35f, length(slide) + .24f * vn);
        q.kind = PaintKind::Pool;     /* recorded for rewind, drawn from the moving film */
    }
    // Large beads from an authored kill retain some horizontal momentum
    // on landing. Keep the visible splat and move only its deposited volume.
    if (d.kind == DropKind::Bead && d.slot == kSlots && d.gen == 0 && keep > .35f &&
        h.n.y > .80f && mat != Material::Grate && vn > .65f) {
        const float drag = mat == Material::Stone ? .18f : mat == Material::Metal ? .42f : .32f;
        current = slide * std::min(drag, 1.55f / std::max(.01f, length(slide)));
    }
    if (deposit(q.chart, h.p, keep, 0, current) > 1.4f && d.ml > .3f) q.radius *= 1.35f;
    ++st_.deposits;
    add_paint(q);
    cue(d.kind == DropKind::Drip ? CueType::Drip : CueType::Splash, mat, h.p, d.ml * speed, d.event, tick, sub);
}

/* --- stepping ------------------------------------------------------------ */

void Sim::gush(int slot, int32_t tick, V3 floor, float power, float surge, bool last) {
    if (slot < 0 || slot >= kSlots || power <= .01f) return;
    vent_ = {slot, tick, floor, power, surge, last};
}

/* Equal-volume parcels in a single floor opening. The launch speed sets
 * the head of water. Once launched they keep their own world positions. */
void Sim::step_gush(float dt, int32_t tick, int sub) {
    const Vent &v = vent_;
    if (v.slot >= 0 && v.tick == tick) {
        const Body &b = body_[v.slot];
        const float gap = b.n ? clampf(b.lo.y - v.floor.y, 0.f, 1.3f) : 0.f;
        const float head = std::max(gap + .14f, (v.last ? .65f : .40f) * v.power + .39f * v.surge);
        const float speed = std::sqrt(2.f * kGravity * head) * 1.08f;
        const float width = v.last ? .157f : .12f;
        const int n = (int)std::lround((v.last ? 10.f : 7.f) * std::min(1.35f, v.power));
        const uint64_t id = 0x4755534800000000ull | ((uint64_t)(uint32_t)tick << 2) | (unsigned)sub;
        Rng rng(mix64(id));
        const float turn = rng.u() * 2.f * kPi;
        for (int i = 0; i < n; ++i) {
            const float a = turn + i * 2.399963f, r = std::sqrt((i + rng.u()) / n);
            const V3 radial{std::cos(a), 0, std::sin(a)};
            V3 p = v.floor + radial * (r * width);
            if (floor_at(v.floor, p) < 0) continue;
            const V3 velocity = radial * (r * rng.range(.28f, .88f)) +
                V3{0, speed * (1.05f - .21f * r * r + .09f * rng.s1()), 0};
            constexpr float ml = 58.f;
            emitted_ += ml;
            spawn(p, velocity, ml, DropKind::Gush, 2, kSlots, id, v.slot);
        }
    }
    if (!gush_count_) return;
    /* Short-range pressure, cohesion and viscosity. Visit each pair once,
     * with equal and opposite impulses. A hashed grid keeps this local. */
    constexpr float h = .108f;
    int bins[4096];
    std::fill_n(bins, 4096, -1);
    neighbours_.clear();
    each(live_, [&](int i) {
        Drop &d = drops_[i];
        if (d.kind != DropKind::Gush) return;
        const int key = (int)std::floor(d.p.x/h) + 31*(int)std::floor(d.p.y/h) + 971*(int)std::floor(d.p.z/h);
        for (int z = -971; z <= 971; z += 971)
        for (int y = -31; y <= 31; y += 31)
        for (int x = -1; x <= 1; ++x)
        for (int j = bins[(key+x+y+z)&4095]; j >= 0; j = neighbours_[j].next) {
            Drop &other = drops_[neighbours_[j].drop];
            const V3 delta = d.p - other.p;
            const float r2 = dot(delta, delta);
            if (r2 >= h*h || r2 < 1e-10f) continue;
            const float dist = std::sqrt(r2), w = 1.f - dist/h;
            const float pressure = 58.f * std::max(0.f, 1.f - dist/.049f) - 1.6f;
            const V3 slip = other.v - d.v;
            const float viscosity = 2.4f / (1.f + .4f * dot(slip, slip));
            const V3 impulse = (delta * (pressure/dist) + slip * (viscosity*w)) * (w*dt);
            d.v = d.v + impulse;
            other.v = other.v - impulse;
        }
        int &first = bins[key & 4095];
        neighbours_.push_back({i, first});
        first = (int)neighbours_.size() - 1;
    });
}

void Sim::step(float dt, int32_t tick, int sub) {
    if (gush_count_ || vent_.tick == tick) step_gush(dt, tick, sub);
    for (int lane = 0; lane < kJets; ++lane) {
        Jet &j = jets_[lane];
        if (j.tick != tick || !j.ml) continue;
        const V3 p = j.start + (j.end - j.start) * ((sub + 1.f) / kStepsPerTick);
        const uint64_t event = 0x4A45540000000000ull | ((uint64_t)(uint32_t)tick << 8) | (uint64_t)lane;
        const float ml = j.ml / kStepsPerTick;
        emitted_ += ml;
        const int i = spawn(p, j.v, ml, DropKind::Jet, 1, kSlots, event, j.slot);
        if (i >= 0 && j.tail >= 0 && j.uid && drops_[j.tail].uid == j.uid) {
            drops_[i].link = j.tail; drops_[i].link_uid = j.uid;
        }
        j.tail = i; j.uid = i >= 0 ? drops_[i].uid : 0;
    }
    each(live_, [&](int i) {
        Drop &d = drops_[i];
        if (d.slot < kSlots && frozen_[d.slot]) return;
        d.age += dt;
        d.v.y -= kGravity * dt;
        d.v = d.v * (1.f / (1.f + drag_[(size_t)i] * (1.f + .12f * length(d.v))));
        if (d.link >= 0) {                      /* cohesion, then break-up */
            Drop &o = drops_[d.link];
            const V3 e = o.p - d.p;
            if (o.uid != d.link_uid || length(e) > .085f + .9f * (d.r + o.r) || (d.kind != DropKind::Jet && d.age > .55f)) d.link = -1;
            else { const V3 pull = e * (dt * 26.f); d.v = d.v + pull; o.v = o.v - pull; }
        }
        const V3 next = d.p + d.v * dt;
        Hit h;
        if (sweep(d.p, next, d, h)) { land(i, h, tick, sub); return; }
        d.p = next;
        /* Past the lowest surface there is nothing left for a drip to hit.
         * A wide spill can otherwise leave thousands falling under the set. */
        const bool below = d.kind == DropKind::Drip && d.v.y < 0 && !gstart_.empty() && d.p.y < gmin_.y - .15f;
        if (below || d.p.y < -6.f || d.age > 8.f || std::fabs(d.p.x) > 40.f || std::fabs(d.p.z) > 40.f) { discarded_ += d.ml; kill(i); }
    });
    for (Puff &p : puffs_) {
        p.age += dt;
        p.v = p.v * (1.f - 2.6f * dt);
        p.v.y -= .22f * dt;
        p.p = p.p + p.v * dt;
        p.radius += dt * (.42f - .16f * std::min(p.age, 1.5f));
        for (int i = 0; i < wake_count_; ++i) {
            const Wake &w = wakes_[i];
            if (length(w.centre - p.p) < p.radius + .2f) p.v = p.v + (w.velocity - p.v) * (dt * 1.8f);
        }
    }
    puffs_.erase(std::remove_if(puffs_.begin(), puffs_.end(), [](const Puff &p) { return p.age > 1.8f; }), puffs_.end());
}

void Sim::set_view(const float view[9], const float view_t[3], float h) {
    std::copy(view, view + 9, view_); std::copy(view_t, view_t + 3, view_ + 9);
    view_[12] = h;
}
bool Sim::on_screen(const Chart &c) const {
    if (!(view_[12] > 0) || c.ax1 < c.ax0) return true;
    int left = 0, right = 0, up = 0, down = 0, behind = 0;
    for (int k = 0; k < 4; ++k) {                /* a corner box outside one edge */
        const V3 p = c.o + c.u * ((k & 1 ? c.ax1 + 1 : c.ax0) * c.cell) + c.v * ((k & 2 ? c.ay1 + 1 : c.ay0) * c.cell);
        float q[3];
        for (int r = 0; r < 3; ++r) q[r] = view_[r * 3] * p.x + view_[r * 3 + 1] * p.y + view_[r * 3 + 2] * p.z + view_[9 + r];
        const float x = view_[12] * q[0], y = view_[12] * q[1], z = std::max(q[2], 0.f);
        behind += q[2] < .05f; left += x < -640 * z; right += x > 640 * z;     /* 32:9 and a margin */
        up += y < -150 * z; down += y > 150 * z;
    }
    return behind < 4 && left < 4 && right < 4 && up < 4 && down < 4;
}

void Sim::tick(int32_t t, bool allow_shedding) {
    tick_ = t;
    const float full = (float)st_.live_drops / (float)std::max(1u, cap_.drops);
    pressure_ = full >= .70f ? 4 : full >= .62f ? 3 : full >= .54f ? 2 : full >= .45f ? 1 : 0;   /* fighters alone can fill 75 % */
    st_.pressure_ticks += pressure_ > 0;
    each(live_, [&](int i) { drops_[(size_t)i].prev = drops_[(size_t)i].p; });
    for (Puff &p : puffs_) p.prev = p.p;
    for (Emitter &e : emitters_) {
        const int v = e.ev.victim;
        if (e.left <= 0 || (v >= 0 && v < kSlots && frozen_[v])) continue;
        const bool attached = e.ev.victim_part >= 0 && posed_[v];
        const float ml = e.left == 1 ? e.budget : e.budget / e.left;
        e.budget -= ml;
        --e.left;
        burst(e.ev, attached ? part_world(v, e.ev.victim_part, e.local) : e.local, ml, .10f, 16u + (uint32_t)++e.fired, false);
    }
    emitters_.erase(std::remove_if(emitters_.begin(), emitters_.end(), [](const Emitter &e) { return e.left <= 0; }), emitters_.end());
    bleed(t);
    bodies();
    for (int s = 0; s < kStepsPerTick; ++s) step(kStepSec, t, s);
    contacts(t, allow_shedding);
    flow();
}

/* Carry liquid and momentum together. At 60 Hz even the fastest stream moves
 * less than one cell per step. The bilinear weights split the front, merge
 * crossing streams and sum to one. Whatever slows down stays in the same
 * wet film that a foot can pick up and the ordinary puddle solver can move. */
void Sim::advect(int ci, std::vector<Across> &across) {
    Chart &c = charts_[ci];
    Stream &s = streams_[ci];
    if (s.moving.empty()) return;
    constexpr float dt = kTickSec * .5f;
    const float scale = dt / c.cell, drag = 1.f - dt * (.26f + .085f * k_mat[(int)c.mat].pin);
    const float area = c.cell * c.cell / .0016f;
    if (incoming_.cells.size() < c.wet.size()) incoming_.cells.resize(c.wet.size());
    for (int step = 0; step < 2; ++step) {
        for (int i : s.moving) {
            const Current a = s.cells[i];
            s.cells[i] = {};
            const int x = i % c.gw, y = i / c.gw;
            /* Leave a film behind. Contacts may already have drawn some away. */
            const float ml = std::min(a.ml, c.wet[i]) * .989f - .008f * area;
            if (ml <= .015f * area) continue;
            // The padded terrain is immutable. Use one base address for the
            // four neighbours once the moving front has visited them all.
            const int stride = c.gw + 2;
            const float *centre = rough_[ci].empty() ? nullptr : rough_[ci].data() + (y + 1) * stride + x + 1;
            float du, dv;
            if (centre && centre[-1] >= 0 && centre[1] >= 0 && centre[-stride] >= 0 && centre[stride] >= 0) {
                du = centre[-1] - centre[1];
                dv = centre[-stride] - centre[stride];
            } else {
                du = rough(ci, x - 1, y) - rough(ci, x + 1, y);
                dv = rough(ci, x, y - 1) - rough(ci, x, y + 1);
            }
            float u = a.u / a.ml * drag + dt * (kGravity * c.gu + 4.f * du);
            float v = a.v / a.ml * drag + dt * (kGravity * c.gv + 4.f * dv);
            const float speed = std::sqrt(u * u + v * v);
            if (speed < .14f) continue;
            if (speed > 2.35f) { u *= 2.35f / speed; v *= 2.35f / speed; }
            const int dx = u < 0 ? -1 : 1, dy = v < 0 ? -1 : 1;
            const float fx = std::fabs(u) * scale, fy = std::fabs(v) * scale;
            c.wet[i] -= ml;
            const auto receive = [&](int j, float w, float vu, float vv) {
                Current &b = incoming_.cells[j];
                if (!b.ml) incoming_.moving.push_back(j);
                b.ml += w; b.u += vu * w; b.v += vv * w;
            };
            const auto send = [&](int X, int Y, float w) {
                if (w <= 0) return;
                if (X >= 0 && Y >= 0 && X < c.gw && Y < c.gh && c.cover[Y * c.gw + X]) {
                    receive(Y * c.gw + X, w, u, v); return;
                }
                /* Only a bank needs a geometry query. Slide along a wall,
                 * carry momentum onto the next floor or feed a ledge drip. */
                if (w < .01f) { c.wet[i] += w; return; }
                const V3 p = c.o + c.u * ((x + .5f) * c.cell) + c.v * ((y + .5f) * c.cell) + c.n * .02f;
                const V3 end = p + (c.u * (float)(X - x) + c.v * (float)(Y - y)) * c.cell;
                const V3 vel = c.u * u + c.v * v;
                Hit wall, floor;
                if (sweep_arena(p, end, wall) && std::fabs(wall.n.y) < .65f) {
                    const V3 along = vel - wall.n * dot(vel, wall.n);
                    receive(i, w, dot(along, c.u), dot(along, c.v));
                } else if (sweep_arena(end + c.n * .04f, end - c.n * .08f, floor) && floor.n.y > .65f && tris_[floor.tri].chart != ci) {
                    const int other = tris_[floor.tri].chart;
                    if (charts_[other].mat == Material::Water) drained_ += w;
                    else across.push_back({other, floor.p, w, vel});
                } else c.wet[i] += w;   /* flow() below lets it fall once the rim fills */
            };
            send(x, y, ml * (1 - fx) * (1 - fy));
            send(x + dx, y, ml * fx * (1 - fy));
            send(x, y + dy, ml * (1 - fx) * fy);
            send(x + dx, y + dy, ml * fx * fy);
        }
        s.moving.clear();
        std::swap(s, incoming_);
        for (int i : s.moving) {
            const int x = i % c.gw, y = i / c.gw;
            c.wet[i] += s.cells[i].ml;
            c.ax0 = std::min(c.ax0, x); c.ax1 = std::max(c.ax1, x);
            c.ay0 = std::min(c.ay0, y); c.ay1 = std::max(c.ay1, y);
            held(c, x, y);
        }
    }
}

void Sim::flow() {
    std::vector<Across> across;
    for (int ci = 0; ci < (int)charts_.size(); ++ci) {
        Chart &c = charts_[ci];
        if (c.ax1 < c.ax0) continue;
        advect(ci, across);
        const Current *const moving = streams_[ci].moving.empty() ? nullptr : streams_[ci].cells.data();
        const bool halved = pressure_ >= 3 && !on_screen(c);
        if (halved && (tick_ & 1)) continue;
        const MatInfo &mi = k_mat[(int)c.mat];
        const bool level = c.slope <= .08f && c.mat != Material::Grate;
        const float area = c.cell * c.cell / .0016f, pin = (level ? kPoolMl * (.55f + .19f * mi.pin) : kFilmPinMl * mi.pin) * area, dry = kTickSec / mi.dry_sec * (halved ? 2.f : 1.f);
        struct Rect { int x0, y0, x1 = -1, y1 = -1; void grow(int x, int y) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); } } wet{c.gw, c.gh}, given{c.gw, c.gh};
        /* Most of it is a thin film that only dries: four cells at once, unless one of them has something to give. */
        const auto dries = [&](int x, int y) {
            float *const wp = c.wet.data() + (size_t)y * c.gw + x, *const dp = c.dry.data() + (size_t)y * c.gw + x;
            const __m128 was = _mm_loadu_ps(wp), any = _mm_cmpgt_ps(was, _mm_setzero_ps());
            if (!_mm_movemask_ps(any)) return true;
            __m128 fade = _mm_mul_ps(_mm_min_ps(_mm_set1_ps(.5f * area), was), _mm_set1_ps(dry));
            if (pressure_ >= 4) { const __m128 thin = _mm_cmplt_ps(was, _mm_set1_ps(pin)); fade = _mm_or_ps(_mm_and_ps(thin, _mm_mul_ps(fade, _mm_set1_ps(6.f))), _mm_andnot_ps(thin, fade)); }
            const __m128 gone = _mm_and_ps(any, _mm_min_ps(_mm_add_ps(fade, _mm_set1_ps(1e-5f)), was)), w = _mm_sub_ps(was, gone);
            if (_mm_movemask_ps(_mm_cmpgt_ps(_mm_sub_ps(w, _mm_set1_ps(pin)), _mm_setzero_ps()))) return false;
            const __m128 out = _mm_and_ps(any, _mm_cmple_ps(w, _mm_set1_ps(1e-5f)));                     /* the last of it */
            _mm_storeu_ps(wp, _mm_andnot_ps(out, w));
            _mm_storeu_ps(dp, _mm_add_ps(_mm_add_ps(_mm_loadu_ps(dp), gone), _mm_and_ps(out, w)));
            if (const uint32_t m = (uint32_t)_mm_movemask_ps(_mm_andnot_ps(out, any))) { wet.grow(x + first_bit(m), y); wet.grow(x + 31 - __builtin_clz(m), y); }
            return true;
        };
        const auto cell = [&](int x, int y) {
            const size_t i = (size_t)y * c.gw + x;
            float &w = c.wet[i];
            if (w <= 0) return;
            const float gone = std::min(w, std::min(w, .5f * area) * dry * (pressure_ >= 4 && w < pin ? 6.f : 1.f) + 1e-5f);      /* only its surface dries */
            w -= gone; c.dry[i] += gone;
            if (w <= 1e-5f) { c.dry[i] += w; w = 0; return; }
            wet.grow(x, y);
            const float excess = w - pin - (moving ? moving[i].ml : 0.f);
            if (excess <= 0) return;
            const auto give = [&](int dx, int dy, float amount) {
                amount = std::min(amount, w);
                if (amount <= 0) return;
                const int X = x + dx, Y = y + dy;
                if (X >= 0 && Y >= 0 && X < c.gw && Y < c.gh && c.cover[(size_t)Y * c.gw + X]) {
                    w -= amount;
                    delta_[(size_t)Y * c.gw + X] += amount;
                    given.grow(X, Y);
                    return;
                }
                if (c.slope < .25f && w < 3.5f * area) return;   /* a rim holds a shallow pool */
                const V3 from = c.o + c.u * ((x + .5f) * c.cell) + c.v * ((y + .5f) * c.cell) + c.n * .012f;
                const V3 p = from + c.u * (dx * .55f * c.cell) + c.v * (dy * .55f * c.cell);
                Hit h;                                           /* a corner carries it across */
                if (sweep_arena(from, from + (p - from) * 1.6f, h) && tris_[h.tri].chart != ci) { w -= amount; across.push_back({tris_[h.tri].chart, h.p, amount}); return; }
                /* Let the rim fill between drops. Stagger adjacent cells so
                 * a long edge pours steadily even on half-rate surfaces. */
                if (((uint32_t)tick_ + x + 2 * y + ci) % 3) return;
                w -= amount;
                if (spawn(p, V3{0, -.15f, 0} + c.n * .06f, amount, DropKind::Drip, 1, kSlots, 0x4C45444745ull ^ (uint64_t)ci, -1) >= 0) ++st_.ledge_drips;
            };
            if (c.slope > .08f) {
                const float move = std::min(excess * .5f, excess * c.slope * .34f), s = std::fabs(c.gu) + std::fabs(c.gv) + 1e-6f;
                if (move > .002f) {
                    give(c.gu > 0 ? 1 : -1, 0, move * std::fabs(c.gu) / s);
                    give(0, c.gv > 0 ? 1 : -1, move * std::fabs(c.gv) / s);
                }
            } else {
                /* Level ground is never quite level, and dry ground holds the rim back: puddles grow in lobes. */
                static const int D[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                const auto bump = [&](int X, int Y) { return pin * rough(ci, X, Y); };
                const float here = w + bump(x, y);
                for (const auto &o : D) {
                    const int X = x + o[0], Y = y + o[1];
                    const float nw = X >= 0 && Y >= 0 && X < c.gw && Y < c.gh ? c.wet[(size_t)Y * c.gw + X] : 0, fall = here - nw - bump(X, Y);
                    if (fall > pin * (nw > pin * .2f ? .12f : .55f)) give(o[0], o[1], std::min(excess, fall) * .16f);
                }
            }
        };
        for (int y = c.ay0; y <= c.ay1; ++y) for (int x = c.ax0; x <= c.ax1;) {
            if (x + 3 <= c.ax1 && dries(x, y)) { x += 4; continue; }
            for (const int end = std::min(x + 3, c.ax1); x <= end; ++x) cell(x, y);
        }
        for (int y = given.y0; y <= given.y1; ++y) for (int x = given.x0; x <= given.x1; ++x) {
            float &a = delta_[(size_t)y * c.gw + x];
            if (a <= 0) continue;
            c.wet[(size_t)y * c.gw + x] += a; a = 0;
            wet.grow(x, y); held(c, x, y);
        }
        if (wet.x1 >= wet.x0) { c.ax0 = wet.x0; c.ax1 = wet.x1; c.ay0 = wet.y0; c.ay1 = wet.y1; }
        else { c.ax0 = c.ay0 = 0; c.ax1 = c.ay1 = -1; }
    }
    for (const Across &a : across) deposit(a.chart, a.p, a.ml, 0, a.velocity);
}

/* --- transfer ------------------------------------------------------------ */

namespace {
template <class F> void film_cells(const Chart &c, V3 p, float radius, F f) {
    if (c.ax1 < c.ax0 || std::fabs(dot(p - c.o, c.n)) > .06f) return;
    const float s = dot(p - c.o, c.u) / c.cell, t = dot(p - c.o, c.v) / c.cell, r = radius / c.cell;
    for (int y = std::max(c.ay0, (int)std::floor(t - r)); y <= std::min(c.ay1, (int)std::floor(t + r)); ++y)
        for (int x = std::max(c.ax0, (int)std::floor(s - r)); x <= std::min(c.ax1, (int)std::floor(s + r)); ++x) f((size_t)y * c.gw + x);
}
} // namespace

float Sim::film_ml(V3 p, float radius) const {
    float sum = 0;
    for (const Chart &c : charts_) film_cells(c, p, radius, [&](size_t i) { sum += c.wet[i]; });
    return sum;
}
float Sim::draw_film(V3 p, float radius, float share, float limit) {
    float got = 0;
    for (Chart &c : charts_)
        film_cells(c, p, radius, [&](size_t i) {
            const float a = std::min(c.wet[i] * share, limit - got);
            if (a > 0) { c.wet[i] -= a; got += a; }
        });
    return got;
}

void Sim::contacts(int32_t tick, bool allow_shedding) {
    for (int s = 0; s < kSlots; ++s) {
        if (!posed_[s] || frozen_[s]) continue;
        for (int p = 0; p < part_count_[s]; ++p) {
            const PartShape &q = shape_[s][p];
            Coat &k = coat_[s][p];
            if (!q.valid) continue;
            const V3 e = (q.hi - q.lo) * .5f, mid = mid_[s][p];
            const Pose &w = pose_[s][p];
            const float drop = std::fabs(w.r[3]) * e.x + std::fabs(w.r[4]) * e.y + std::fabs(w.r[5]) * e.z;
            const V3 low{mid.x, mid.y - drop * .92f, mid.z};
            const V3 vel = (w.t - prev_pose_[s][p].t) * (1.f / kTickSec);
            const uint64_t who = (uint64_t)(uint32_t)tick * 128 + (uint64_t)(s * 32 + p);
            /* Shedding and dripping spend the part's own coating. */
            if (allow_shedding && k.ml > .25f && length(vel) > 3.4f) {
                Rng r(mix64(0x53484544ull ^ (who << 8)));
                const float out = std::min(k.ml * .09f, 1.2f);
                const int n = out > .35f ? 3 : 1;
                k.ml -= out;
                ++st_.sheds;
                for (int i = 0; i < n; ++i) {
                    const V3 at{mid.x + r.s1() * e.x * .5f, mid.y + r.s1() * e.y * .5f, mid.z + r.s1() * e.z * .5f};
                    const V3 jitter{r.s1() * .4f, r.s1() * .4f, r.s1() * .4f};
                    spawn(at, vel * r.range(.6f, .95f) + jitter, out / n, DropKind::Shed, 1, s, 0x53484544ull ^ (who << 8), s);
                }
            } else if (allow_shedding && k.ml > 1.2f && ++k.drip >= 9 + (p * 7 + s * 3) % 8) {
                k.drip = 0;
                const float out = std::min(.22f, k.ml * .06f);
                k.ml -= out;
                spawn(low, vel * .5f, out, DropKind::Drip, 1, s, 0x44524950ull ^ (who << 8), s);
            }
            if (k.cool > 0) --k.cool;
            Hit h;
            if (!sweep_arena(low + V3{0, .06f, 0}, low - V3{0, .025f, 0}, h) || h.n.y < .7f) { k.touching = false; continue; }
            const bool landed = !k.touching;
            if (landed) { k.touching = true; k.last = h.p; k.travel = 0; }
            const V3 mv = h.p - k.last;
            k.travel += length(mv);
            if (landed ? k.cool > 0 : k.travel < .055f) { k.last = h.p; continue; }
            const float rad = clampf(.5f * (e.x + e.z), .04f, .14f), room = std::max(0.f, 5.f - k.ml);
            const float picked = draw_film(h.p, rad, landed ? .30f : .22f, room);
            if (picked > 0) {
                k.ml += picked;
                ++st_.transfers;
                Paint a;
                a.tick = tick; a.slot = (int8_t)s; a.part = (int8_t)p;
                a.p = part_local(s, p, low); a.n = unrot(w, {0, -1, 0}); a.dir = unrot(w, normalize(mv, {1, 0, 0}));
                a.radius = rad * 1.1f; a.ml = picked; a.moved = true; a.seed = (uint32_t)mix64(who * 977);
                if (picked > .02f) add_paint(a);
            }
            const float give = k.ml > .03f ? k.ml * (landed ? .24f : .16f) : 0;
            if (give > .008f) {
                k.ml -= give;
                ++st_.prints;
                Paint a;
                a.tick = tick; a.chart = tris_[h.tri].chart; a.p = h.p; a.n = h.n;
                deposit(a.chart, h.p, give);
                /* The part's long local axis gives the print its heading. */
                const V3 ax = e.x > e.z ? V3{w.r[0], 0, w.r[6]} : V3{w.r[2], 0, w.r[8]};
                a.dir = landed ? normalize(ax, {1, 0, 0}) : normalize(mv, {1, 0, 0});
                const bool sole = landed && std::max(e.x, e.z) < .19f && e.y < .30f;      /* a foot or a hand; a back leaves no print of a shoe */
                a.kind = sole ? PaintKind::Foot : landed ? PaintKind::Splat : PaintKind::Smear;
                a.radius = landed ? clampf(std::max(e.x, e.z), .05f, .16f) : rad;
                a.stretch = sole ? 1.f : landed ? 1.35f : 1.f + k.travel / rad;
                a.ml = give; a.moved = true; a.seed = (uint32_t)(s * 97 + p);
                add_paint(a);
                cue(landed ? CueType::Step : CueType::Slide, charts_[a.chart].mat, h.p, give * 6.f, 0, tick, 0);
            }
            if (landed) k.cool = 5;
            k.last = h.p; k.travel = 0;
        }
    }
}

void Sim::touch(int sa, int pa, int sb, int pb, float pressure) {
    if (sa == sb || sa < 0 || sb < 0 || sa >= kSlots || sb >= kSlots || pa < 0 || pb < 0 ||
        pa >= part_count_[sa] || pb >= part_count_[sb] || !posed_[sa] || !posed_[sb]) return;
    Coat &a = coat_[sa][pa], &b = coat_[sb][pb];
    const float move = (a.ml - b.ml) * .225f * clampf(pressure, 0, 1);   /* wetter to drier, bounded */
    if (std::fabs(move) < .01f) return;
    a.ml -= move; b.ml += move;
    ++st_.transfers;
    const int s = move > 0 ? sb : sa, p = move > 0 ? pb : pa, os = move > 0 ? sa : sb, op = move > 0 ? pa : pb;
    const V3 ln = unrot(pose_[s][p], normalize(mid_[os][op] - mid_[s][p]));
    const V3 c = (shape_[s][p].hi + shape_[s][p].lo) * .5f, e = (shape_[s][p].hi - shape_[s][p].lo) * .5f;
    Paint q;
    q.tick = tick_; q.slot = (int8_t)s; q.part = (int8_t)p;
    q.p = c + V3{ln.x * e.x, ln.y * e.y, ln.z * e.z};
    // Sliding hands leave a streak along the receiving surface. Subtract
    // shared movement and project away normal motion before stretching it.
    const auto travel = [&](int actor, int part) {
        const Pose &prev = prev_pose_[actor][part];
        const PartShape &shape = shape_[actor][part];
        return mid_[actor][part] - (prev.t + rot(prev, (shape.lo + shape.hi) * .5f));
    };
    const V3 relative = unrot(pose_[s][p], travel(os, op) - travel(s, p));
    const V3 slide = relative - ln * dot(relative, ln);
    const float slip = length(slide);
    q.n = ln;
    q.dir = slip > .001f ? slide * (1.f / slip) : V3{0, 1, 0};
    q.stretch = 1.f + std::min(1.5f, slip * 12.f);
    q.radius = .06f / std::sqrt(q.stretch);
    q.ml = std::fabs(move); q.kind = PaintKind::Smear; q.moved = true;
    q.seed = (uint32_t)mix64((uint64_t)(uint32_t)tick_ * 131 + (uint64_t)(s * 32 + p));
    add_paint(q);
}

void Sim::adopt(V3 pos, float ml, uint64_t seed) {
    Rng r(mix64(seed ^ 0x41444F5054ull));
    Hit h;
    emitted_ += ml;
    if (!sweep_arena(pos + V3{0, .12f, 0}, pos - V3{0, .12f, 0}, h) || h.n.y < .7f) {
        spawn(pos, {r.s1() * .3f, -.4f, r.s1() * .3f}, ml, DropKind::Drip, 1, kSlots, seed, -1);
        return;
    }
    if (charts_[tris_[h.tri].chart].mat == Material::Water) { drained_ += ml; return; }
    const int n = 7;
    for (int i = 0; i < n; ++i) {
        const float f = r.s1() * kPi, far = i ? r.range(.03f, .15f) : 0, part = ml * (i ? .10f : .40f);
        const V3 at = h.p + V3{std::cos(f) * far, 0, std::sin(f) * far};
        Hit k;
        const Hit &q = sweep_arena(at + V3{0, .05f, 0}, at - V3{0, .05f, 0}, k) && k.n.y > .7f ? k : h;
        Paint a;
        a.tick = tick_; a.event = seed; a.seed = (uint32_t)r.next(); a.ml = part * .5f; a.chart = tris_[q.tri].chart; a.p = q.p; a.n = q.n; a.dir = normalize(V3{std::cos(f), 0, std::sin(f)});
        a.radius = i ? r.range(.012f, .032f) : .055f; a.stretch = 1.f + r.u() * .6f;
        deposit(a.chart, q.p, part);
        ++st_.deposits;
        add_paint(a);
    }
}

void Sim::slam(V3 pos, float radius, uint64_t event, int slot) {
    const float got = draw_film(pos, radius, .45f, 60.f);
    if (got <= 0) return;
    Rng r(mix64(event ^ 0x534C414Dull));
    const int n = std::min(48, 6 + (int)(got * 2));
    for (int i = 0; i < n; ++i) {
        const float f = r.s1() * kPi, v = r.range(1.4f, 3.6f);
        spawn(pos + V3{std::cos(f) * radius * .5f, .03f, std::sin(f) * radius * .5f},
              {std::cos(f) * v, r.range(.7f, 2.2f), std::sin(f) * v}, got / n, DropKind::Satellite, 1, slot, event, -1);
    }
}

/* --- persistence --------------------------------------------------------- */

void Sim::seal(Frame &f) const {
    int32_t where[1024 * 16];                    /* only read where a live drop wrote it */
    const bool fits = drops_.size() <= std::size(where);
    std::vector<int32_t> more(fits ? 0 : drops_.size());
    int32_t *const at = fits ? where : more.data();
    f.drops.clear(); f.links.clear(); f.drops.reserve(st_.live_drops); f.links.reserve(st_.live_drops);
    each(live_, [&](int i) { at[i] = (int32_t)f.drops.size(); f.drops.push_back(drops_[(size_t)i]); });
    for (const Drop &d : f.drops) f.links.push_back(d.link >= 0 && drops_[(size_t)d.link].uid && drops_[(size_t)d.link].uid == d.link_uid ? at[d.link] : -1);
    f.puffs = puffs_; f.pressure = pressure_;
    size_t n = 0;
    /* A frame can be skipped, or be the first one after a context loss.
     * Include the final dry cells even when the active wet rectangle shrinks. */
    const size_t mapped = f.arena ? std::min({charts_.size(), f.arena->film_x.size(), f.arena->film_y.size()}) : 0;
    for (size_t i = 0; i < mapped; ++i) {
        const Chart &c = charts_[i];
        if (c.tx1 < c.tx0 || c.wet.empty() || f.arena->film_x[i] < 0 || f.arena->film_y[i] < 0) continue;
        if (n == f.film.size()) f.film.emplace_back();
        FilmPatch &p = f.film[n++];
        const int x0 = c.tx0, y0 = c.ty0, x1 = c.tx1, y1 = c.ty1;
        p.x = f.arena->film_x[i] + x0; p.y = f.arena->film_y[i] + y0; p.w = x1 - x0 + 1; p.h = y1 - y0 + 1;
        p.rg.resize((size_t)p.w * (size_t)p.h * 2);
        p.velocity.clear();
        const Stream &s = streams_[i];
        if (!s.moving.empty()) {
            p.velocity.resize(p.rg.size());
            for (int j : s.moving) {
                const Current &a = s.cells[j];
                const int k = 2 * ((j / c.gw - y0) * p.w + (j % c.gw - x0));
                const float weight = 1.f / (a.ml + .35f);
                p.velocity[k] = a.u * weight; p.velocity[k + 1] = a.v * weight;
            }
        }
        float *to = p.rg.data();
        for (int y = y0; y <= y1; ++y) {
            const float *w = c.wet.data() + (size_t)y * (size_t)c.gw + x0, *d = c.dry.data() + (size_t)y * (size_t)c.gw + x0;
            int k = 0;
            for (; k + 4 <= p.w; k += 4, to += 8) { const __m128 a = _mm_loadu_ps(w + k), b = _mm_loadu_ps(d + k); _mm_storeu_ps(to, _mm_unpacklo_ps(a, b)); _mm_storeu_ps(to + 4, _mm_unpackhi_ps(a, b)); }
            for (; k < p.w; ++k) { *to++ = w[k]; *to++ = d[k]; }
        }
    }
    f.film.resize(n);
}
void Sim::add_paint(const Paint &p) {
    if (paint_.size() >= cap_.paint_log) {      /* full: of the older half the smaller marks go, so that a step back never finds a clean floor */
        const size_t half = std::max<size_t>(1, paint_.size() / 2), n = std::max<size_t>(1, half / 2);
        const auto size = [](const Paint &q) { return q.radius * q.radius * q.stretch; };
        std::vector<float> all(half);
        for (size_t i = 0; i < half; ++i) all[i] = size(paint_[i]);
        std::nth_element(all.begin(), all.begin() + (ptrdiff_t)(n - 1), all.end());
        const float small = all[n - 1];
        size_t to = 0, gone = 0;
        for (size_t i = 0; i < paint_.size(); ++i) if (i < half && gone < n && size(paint_[i]) <= small) ++gone; else { if (to != i) paint_[to] = paint_[i]; ++to; }
        paint_.resize(to);
        hashed_marks_ = 0;
        st_.paint_retired += gone;
    }
    paint_.push_back(p);
    ++paint_serial_;
}
void Sim::drench(int s, V3 from, float ml, uint64_t seed, int32_t tick) {
    if (s < 0 || s >= kSlots || !posed_[s] || part_count_[s] < 9 || !(ml > .5f)) return;
    Rng r(mix64(seed ^ 0x4452454E4348ull ^ (uint64_t)s));
    float w[kParts] = {}, all = 0;
    for (int p = 0; p < part_count_[s]; ++p) {
        if (!shape_[s][p].valid) continue;
        const V3 e = shape_[s][p].hi - shape_[s][p].lo, d = from - mid_[s][p];
        const float size = std::max(0.f, e.x) * std::max(0.f, e.y) + std::max(0.f, e.y) * std::max(0.f, e.z) + std::max(0.f, e.z) * std::max(0.f, e.x);
        all += w[p] = size * (p == 7 || p == part_count_[s] - 1 ? 1.8f : 1.f) / (.35f + dot(d, d));
    }
    if (!(all > 0)) return;
    const int n = std::min(72, 14 + (int)(ml * .5f));
    float share[72], sum = 0;
    for (int k = 0; k < n; ++k) sum += share[k] = std::exp(1.1f * r.s1());
    for (int k = 0; k < n; ++k) {
        float t = r.range(0.f, all); int p = 0;
        for (int i = 0; i < part_count_[s]; ++i) if (w[i] > 0) { p = i; if ((t -= w[i]) <= 0) break; }
        const PartShape &q = shape_[s][p];
        const V3 l = normalize(unrot(pose_[s][p], normalize(from - mid_[s][p]) + V3{r.s1() * .75f, r.s1() * .75f, r.s1() * .75f}), {0, 0, 1}), h = (q.hi - q.lo) * .5f;
        float f = 1e9f;
        for (const auto &a : {std::pair<float, float>{l.x, h.x}, {l.y, h.y}, {l.z, h.z}}) if (std::fabs(a.first) > 1e-4f) f = std::min(f, a.second / std::fabs(a.first));
        if (!(f < 1e8f)) continue;
        const float got = ml * share[k] / sum;
        Paint a;
        a.tick = tick; a.slot = (int8_t)s; a.part = (int8_t)p;
        const V3 across{h.x * r.s1() * .45f, h.y * r.s1() * .45f, h.z * r.s1() * .45f};
        a.p = (q.lo + q.hi) * .5f + l * f; a.p = {clampf(a.p.x + across.x, q.lo.x, q.hi.x), clampf(a.p.y + across.y, q.lo.y, q.hi.y), clampf(a.p.z + across.z, q.lo.z, q.hi.z)};
        a.n = l; a.dir = normalize(unrot(pose_[s][p], V3{r.s1() * .5f, -1.f, r.s1() * .5f}), {0, -1, 0});
        a.radius = clampf(.016f + .030f * std::cbrt(got), .018f, .085f); a.stretch = r.range(1.f, 2.4f); a.ml = got; a.seed = (uint32_t)r.next(); a.event = seed ? seed : 1;
        a.bath = true; bath_[s].ml += got; bath_[s].tick = tick;
        emitted_ += got; coat_[s][p].ml += got;
        add_paint(a);
    }
}
void Sim::say(bool bone, bool flesh, bool drops, V3 p, float loud, uint64_t event, int32_t tick) {
    if (bone) cue(CueType::Crack, Material::Tile, p, loud, event, tick, 0);
    if (flesh) cue(CueType::Rip, Material::Skin, p, loud, event, tick, 1);
    if (drops) cue(CueType::Plop, Material::Skin, p, loud * .8f, event, tick, 52 + (int)(mix64(event) % 40));      /* half a second on */
}
void Sim::cue(CueType t, Material m, V3 p, float e, uint64_t ev, int32_t tick, int sub) {
    if (e <= 0) return;
    /* Nearby secondary sounds in one tick merge, placed by energy. */
    if (t != CueType::Impact && t != CueType::Spray)
        for (Cue &c : cues_)
            if (c.type == t && c.mat == m && c.tick == tick && dot(c.pos - p, c.pos - p) < .8f * .8f) {
                c.pos = c.pos + (p - c.pos) * (e / (c.energy + e));
                c.energy += e;
                ++c.occurrence;
                return;
            }
    if (cues_.size() >= 256) return;
    Cue c;
    c.type = t; c.mat = m; c.pos = p; c.energy = e; c.event = ev; c.tick = tick; c.step = (uint8_t)sub;
    cues_.push_back(c);
}
/* A shower is many landings and one sound. A place speaks again after a third
 * of a second, or at once for something clearly louder; two secondary sounds
 * per tick, loudest first. Primary cues always pass. */
std::vector<Cue> Sim::take_cues() {
    // A second presentation of the same tick must not erase the cooldown.
    if (cues_.empty()) return {};
    std::vector<Cue> o;
    auto &c = cues_;
    o.reserve(c.size());
    std::stable_sort(c.begin(), c.end(), [](const Cue &a, const Cue &b) { return a.energy > b.energy; });
    int32_t now = INT32_MIN;
    for (const Cue &q : c) now = std::max(now, q.tick);
    heard_.erase(std::remove_if(heard_.begin(), heard_.end(), [&](const Heard &h) { return h.tick > now || now - h.tick >= 10; }), heard_.end());
    uint32_t n = 0;
    for (Cue &q : c) {
        const bool primary = q.type == CueType::Impact || (q.type == CueType::Spray && !q.continuing) || q.type >= CueType::Chain;
        if (!primary) {
            if (n >= 2 || q.energy < .012f) continue;
            bool again = false;
            for (const Heard &h : heard_) if (h.type == q.type && dot(h.pos - q.pos, h.pos - q.pos) < 2.25f && q.energy < 3.f * h.energy) { again = true; break; }
            if (again) continue;
            heard_.push_back({q.type, q.tick, q.pos, q.energy});
            q.occurrence = (uint32_t)q.tick * 4u + n++;      /* same replay, same index */
        }
        o.push_back(q);
    }
    c.clear();
    return o;
}

void Sim::expire_airborne() {
    vent_ = {};
    for (Jet &j : jets_) j = Jet{};
    for (Stream &s : streams_) { s.cells.clear(); s.moving.clear(); }
    each(live_, [&](int i) { discarded_ += drops_[(size_t)i].ml; kill(i); });
    for (const Emitter &e : emitters_) discarded_ += e.budget;
    emitters_.clear(); puffs_.clear(); cues_.clear();
}
void Sim::begin_finisher() {
    expire_airborne();
    bleeds_.clear();                                  /* wounds of the fight stop: the finisher opens its own, with a whole body's blood */
    for (float &b : bled_) b = 0;
}
void Sim::clear() {
    vent_ = {};
    gush_count_ = 0;
    for (Jet &j : jets_) j = Jet{};
    streams_.clear(); streams_.resize(charts_.size());
    for (Drop &d : drops_) d = Drop{};
    std::fill(live_.begin(), live_.end(), 0);
    free_.clear();
    for (uint32_t i = cap_.drops; i-- > 0;) free_.push_back(i);
    std::memset(used_, 0, sizeof used_);
    puffs_.clear(); emitters_.clear(); bleeds_.clear(); paint_.clear(); cues_.clear(); heard_.clear(); seen_.clear();
    for (float &b : bled_) b = 0;
    paint_serial_ = 0;
    hashed_marks_ = 0;
    for (Chart &c : charts_) {
        c.wet.clear(); c.dry.clear(); c.cover.clear();
        c.ax0 = c.ay0 = c.tx0 = c.ty0 = 0; c.ax1 = c.ay1 = c.tx1 = c.ty1 = -1;
    }
    for (auto &s : coat_) for (Coat &c : s) c = Coat{};
    for (Bath &b : bath_) b = Bath{};
    for (bool &f : frozen_) f = false;
    emitted_ = drained_ = mist_ = discarded_ = 0;
    uid_ = 1; ++epoch_;
    st_ = Stats{};
}
void Sim::next_round(int32_t now) {
    expire_airborne();
    for (int s = 0; s < kSlots; ++s) clear_fighter(s);
    bleeds_.clear(); heard_.clear(); seen_.clear();
    const int32_t back = std::max(0, tick_ - now) + 90;            /* three seconds between two rounds */
    for (Paint &p : paint_) p.tick -= back;
    hashed_marks_ = 0;
    if (!paint_.empty()) ++paint_cut_;
    tick_ = now;
}
void Sim::rewind(int32_t t) {
    std::vector<Paint> marks;
    std::vector<Seen> seen;
    for (const Paint &p : paint_) if (p.tick <= t) marks.push_back(p);
    for (const Seen &s : seen_) if (s.tick <= t) seen.push_back(s);  /* later hits will happen again */
    clear();
    seen_ = seen;
    for (const Paint &p : marks) {
        add_paint(p);
        if (p.moved) continue;                                       /* counted where it first landed */
        emitted_ += p.ml;
        if (p.chart >= 0) {
            const float day = kTickSec / k_mat[(int)charts_[p.chart].mat].dry_sec;
            deposit(p.chart, p.p, p.ml, p.ml * (1.f - std::pow(1.f - day, (float)(t - p.tick))));
        } else {
            if (p.bath) { bath_[p.slot].ml += p.ml; bath_[p.slot].tick = std::max(bath_[p.slot].tick, p.tick); }
            float &ml = coat_[p.slot][p.part].ml;
            const float room = std::min(p.ml, std::max(0.f, 5.f - ml));
            ml += room; discarded_ += p.ml - room;
        }
    }
    tick_ = t;
}

Mass Sim::mass() const {
    Mass m;
    m.emitted = emitted_; m.drained = drained_; m.mist = mist_; m.discarded = discarded_;
    each(live_, [&](int i) { m.airborne += drops_[(size_t)i].ml; });
    for (const Emitter &e : emitters_) m.airborne += e.budget;
    for (const Chart &c : charts_)
        for (int y = c.ty0; y <= c.ty1; ++y) for (size_t i = (size_t)y * c.gw + c.tx0, e = i + (size_t)(c.tx1 - c.tx0); i <= e; ++i) { m.wet += c.wet[i]; m.dry += c.dry[i]; }
    for (const auto &s : coat_) for (const Coat &c : s) m.coat += c.ml;
    return m;
}
Stats Sim::stats() const {
    Stats s = st_;
    s.charts = (uint32_t)charts_.size(); s.tris = (uint32_t)tris_.size();
    for (const Chart &c : charts_) s.wet_charts += c.ax1 >= c.ax0;
    return s;
}
float Sim::coat_ml(int s, int p) const { return s >= 0 && s < kSlots && p >= 0 && p < kParts ? coat_[s][p].ml : 0; }
uint64_t Sim::digest() const {
    uint64_t h = hashed_marks_ ? mark_hash_ : 1469598103934665603ull;
    const auto add = [&](const void *d, size_t n) {
        const uint8_t *b = (const uint8_t *)d;
        while (n--) h = (h ^ *b++) * 1099511628211ull;
    };
    for (size_t i = hashed_marks_; i < paint_.size(); ++i) {
        const Paint &p = paint_[i];
        add(&p.tick, 4); add(&p.chart, 4); add(&p.p, sizeof p.p); add(&p.ml, 4); add(&p.event, 8);
    }
    mark_hash_ = h;
    hashed_marks_ = paint_.size();
    return h;
}
} // namespace tkgore
