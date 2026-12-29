#include "tk_pose_blend.h"
#include "tk_light_scene.h"
#include "tk_finisher_timing.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace tklight {
namespace {
using tkgore::cross; using tkgore::dot; using tkgore::length; using tkgore::normalize;
V3 turn(const Pose &q, V3 l) {
    return {q.r[0] * l.x + q.r[1] * l.y + q.r[2] * l.z + q.t.x, q.r[3] * l.x + q.r[4] * l.y + q.r[5] * l.z + q.t.y, q.r[6] * l.x + q.r[7] * l.y + q.r[8] * l.z + q.t.z};
}
float at(V3 v, int i) { return i == 0 ? v.x : i == 1 ? v.y : v.z; }
struct Box {
    V3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    void add(V3 p) { lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)}; hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)}; }
    void add(const Box &b) { if (b.lo.x <= b.hi.x) { add(b.lo); add(b.hi); } }
    float area() const { if (lo.x > hi.x) return 0; const V3 d = hi - lo; return d.x * d.y + d.y * d.z + d.z * d.x; }
};
} // namespace

void pose_actor(const Actor &a, std::vector<V3> &out) {
    out.clear();
    if (!a.mesh) return;
    const Mesh &m = *a.mesh;
    out.resize(m.verts.size());
    for (size_t t = 0; t < m.tris.size(); ++t) {
        const int p = std::min<int>(m.tris[t].part, kParts - 1);
        const bool hidden = p < 32 && ((a.hidden >> p) & 1u);
        for (size_t k = t * 3; k < t * 3 + 3; ++k) out[k] = hidden ? a.pose[p].t : turn(a.pose[p], a.bent && k < m.soft.size() && m.soft[k] < 26 ? a.bend[m.soft[k]] : m.verts[k].p);
    }
}

bool between(const LightFrame &a, const LightFrame &b, float t, LightFrame &out) {
    out = b;
    if (a.arena != b.arena || b.tick < a.tick || b.tick - a.tick > 3) return false;
    if (b.rite.is == Rite::Killing) {
        const int hit = tkfinish::timing(b.rite.move_id).hit;
        if (hit >= 0 && b.rite.move_frame >= hit &&
            (a.rite.move_id != b.rite.move_id || a.rite.move_frame < hit)) return false;
    }
    if (!tkgore::blend_view(a, b, t, out)) return false;
    for (int s = 0; s < kSlots; ++s) {
        const Actor &p = a.actor[s], &q = b.actor[s];
        if (!p.live || !q.live || p.mesh != q.mesh || !q.mesh || tkgore::pose_jumps(p.pose, q.pose, q.mesh->parts, q.hidden)) continue;
        for (int k = 0; k < q.mesh->parts && k < kParts; ++k) {
            const Pose &x = p.pose[k], &y = q.pose[k];
            const V3 d = y.t - x.t;
            if (((p.hidden ^ q.hidden) >> k & 1u) || dot(d, d) > 1.f) continue;
            tkgore::blend_axes(x.r, y.r, t, out.actor[s].pose[k].r);
            out.actor[s].pose[k].t = x.t + d * t;
        }
        if (p.bent && q.bent) for (int i = 0; i < 26; ++i) out.actor[s].bend[i] = p.bend[i] + (q.bend[i] - p.bend[i]) * t;
    }
    return true;
}

void clip_matrix(const LightFrame &f, float width, float far_m, float o[16]) {
    const float kx = f.h / (width * .5f), ky = -f.h / 120.f, n = .05f;
    for (int c = 0; c < 4; ++c) {
        const float x = c < 3 ? f.view[c] : f.view_t[0], y = c < 3 ? f.view[3 + c] : f.view_t[1], z = c < 3 ? f.view[6 + c] : f.view_t[2];
        o[c * 4] = kx * x; o[c * 4 + 1] = ky * y;
        o[c * 4 + 2] = z * (far_m + n) / (far_m - n) - (c == 3 ? 2 * far_m * n / (far_m - n) : 0.f);
        o[c * 4 + 3] = z;
    }
}

void camera_rays(const LightFrame &f, float width, float eye[3], float m[9]) {
    const float *v = f.view;
    const float a = v[4] * v[8] - v[5] * v[7], b = v[5] * v[6] - v[3] * v[8], c = v[3] * v[7] - v[4] * v[6];
    float det = v[0] * a + v[1] * b + v[2] * c;
    if (std::fabs(det) < 1e-9f) det = 1e-9f;
    const float i[9] = {a / det, (v[2] * v[7] - v[1] * v[8]) / det, (v[1] * v[5] - v[2] * v[4]) / det,
                        b / det, (v[0] * v[8] - v[2] * v[6]) / det, (v[2] * v[3] - v[0] * v[5]) / det,
                        c / det, (v[1] * v[6] - v[0] * v[7]) / det, (v[0] * v[4] - v[1] * v[3]) / det};
    const float sx = width * .5f / f.h, sy = -120.f / f.h;
    for (int r = 0; r < 3; ++r) {
        eye[r] = -(i[r * 3] * f.view_t[0] + i[r * 3 + 1] * f.view_t[1] + i[r * 3 + 2] * f.view_t[2]);
        m[r * 3] = i[r * 3] * sx; m[r * 3 + 1] = i[r * 3 + 1] * sy; m[r * 3 + 2] = i[r * 3 + 2];
    }
}

void smooth_normals(const std::vector<V3> &c, float crease, std::vector<V3> &out) {
    const size_t n = c.size() / 3;
    out.assign(c.size(), V3{0, 1, 0});
    static thread_local std::vector<V3> face;        /* unit normal */
    static thread_local std::vector<float> weight;   /* corner angle, so tessellation does not matter */
    face.resize(n); weight.resize(c.size());
    for (size_t t = 0; t < n; ++t) {
        const V3 a = c[t * 3], b = c[t * 3 + 1], d = c[t * 3 + 2], x = cross(b - a, d - a);
        const float l = length(x);
        face[t] = l > 1e-12f ? x * (1.f / l) : V3{0, 0, 0};
        const V3 e[3] = {normalize(b - a), normalize(d - b), normalize(a - d)};
        for (int k = 0; k < 3; ++k) weight[t * 3 + (size_t)k] = l > 1e-12f ? std::acos(std::max(-1.f, std::min(1.f, -dot(e[k], e[(k + 2) % 3])))) : 0;
    }
    /* Corners at one spot, chained in their order: `seat` holds the first and the last of each chain. This runs for every fighter in every frame of the game. */
    struct Seat { uint64_t key; uint32_t first, last; };
    constexpr uint32_t kNone = ~0u;
    static thread_local std::vector<Seat> seat; static thread_local std::vector<uint32_t> next, firsts;
    size_t room = 64; while (room < c.size() * 2) room *= 2;
    seat.assign(room, Seat{0, kNone, kNone}); next.assign(c.size(), kNone); firsts.clear();
    const auto key = [](V3 p) {
        const auto q = [](float v) { const double d = (double)v * 512; return (uint64_t)((int64_t)(d < 0 ? d - .5 : d + .5) + (1 << 20)) & 0x1FFFFFu; };      /* as lround(), without the call */
        return q(p.x) | (q(p.y) << 21) | (q(p.z) << 42);
    };
    for (size_t i = 0; i < c.size(); ++i) {
        if (const V3 f = face[i / 3]; crease > 0 && f.x == 0 && f.y == 0 && f.z == 0) continue;      /* no face has no say. A hidden part is a hundred such corners in one place, each of them would look at all others */
        const uint64_t k = key(c[i]);
        size_t at_ = (size_t)((k * 0x9E3779B97F4A7C15ull) >> 32) & (room - 1);
        while (seat[at_].first != kNone && seat[at_].key != k) at_ = (at_ + 1) & (room - 1);
        Seat &s = seat[at_];
        if (s.first == kNone) { s = {k, (uint32_t)i, (uint32_t)i}; firsts.push_back((uint32_t)i); }
        else { next[s.last] = (uint32_t)i; s.last = (uint32_t)i; }
    }
    for (const uint32_t first : firsts) for (uint32_t i = first; i != kNone; i = next[i]) {
        const V3 f = face[i / 3];
        V3 sum{0, 0, 0};
        for (uint32_t j = first; j != kNone; j = next[j]) if (dot(face[j / 3], f) >= crease) sum = sum + face[j / 3] * weight[j];
        out[i] = normalize(sum, dot(f, f) > .5f ? f : V3{0, 1, 0});
    }
}

/* --- tree ------------------------------------------------------------------ */
namespace {
struct Builder {
    const std::vector<Box> &box;
    const std::vector<V3> &mid;
    Tree &t;
    int build(uint32_t from, uint32_t to) {          /* returns a child reference */
        const uint32_t n = to - from;
        if (n <= 3) return ~(int)(from * 8 + n);
        Box all, c;
        for (uint32_t i = from; i < to; ++i) { all.add(box[t.order[i]]); c.add(mid[t.order[i]]); }
        constexpr int B = 12;
        float best = 1e30f; int axis = -1, split = 0;
        for (int a = 0; a < 3; ++a) {
            const float lo = at(c.lo, a), w = at(c.hi, a) - lo;
            if (w < 1e-6f) continue;
            Box b[B]; int num[B] = {};
            for (uint32_t i = from; i < to; ++i) { const int k = std::min(B - 1, (int)((at(mid[t.order[i]], a) - lo) / w * B)); b[k].add(box[t.order[i]]); ++num[k]; }
            float right[B]; Box r; int rn = 0;
            for (int k = B - 1; k > 0; --k) { r.add(b[k]); rn += num[k]; right[k] = r.area() * (float)rn; }
            Box l; int ln = 0;
            for (int k = 1; k < B; ++k) { l.add(b[k - 1]); ln += num[k - 1]; const float cost = l.area() * (float)ln + right[k]; if (ln && ln < (int)n && cost < best) { best = cost; axis = a; split = k; } }
        }
        uint32_t half = from + n / 2;
        if (axis >= 0) {
            if (n <= 6 && best >= all.area() * (float)n) return ~(int)(from * 8 + n);
            const float lo = at(c.lo, axis), w = at(c.hi, axis) - lo;
            half = (uint32_t)(std::partition(t.order.begin() + from, t.order.begin() + to, [&](uint32_t i) { return std::min(B - 1, (int)((at(mid[i], axis) - lo) / w * B)) < split; }) - t.order.begin());
            if (half == from || half == to) half = from + n / 2;
        }
        const int me = (int)t.nodes.size();
        t.nodes.push_back({});
        const int l = build(from, half), r = build(half, to);
        Box bl, br;
        for (uint32_t i = from; i < half; ++i) bl.add(box[t.order[i]]);
        for (uint32_t i = half; i < to; ++i) br.add(box[t.order[i]]);
        set(t.nodes[(size_t)me], bl, l, br, r);
        return me;
    }
    static void set(Node &q, const Box &a, int ca, const Box &b, int cb) {
        for (int k = 0; k < 3; ++k) { q.lo0[k] = at(a.lo, k); q.hi0[k] = at(a.hi, k); q.lo1[k] = at(b.lo, k); q.hi1[k] = at(b.hi, k); }
        q.c0 = ca; q.c1 = cb;
    }
};
} // namespace

void build_tree(const std::vector<V3> &c, Tree &out) {
    const size_t n = c.size() / 3;
    out.nodes.clear(); out.order.clear();
    std::vector<Box> box(n);
    std::vector<V3> mid(n);
    for (size_t i = 0; i < n; ++i) {
        const V3 a = c[i * 3], b = c[i * 3 + 1], d = c[i * 3 + 2];
        for (const V3 &p : {a, b, d}) box[i].add(p);
        const V3 pad{1e-4f, 1e-4f, 1e-4f};           /* flat boxes stay hittable */
        box[i].lo = box[i].lo - pad; box[i].hi = box[i].hi + pad;
        mid[i] = (box[i].lo + box[i].hi) * .5f;
        if (length(cross(b - a, d - a)) > 1e-10f) out.order.push_back((uint32_t)i);
    }
    out.nodes.reserve(n + 1);
    Builder b{box, mid, out};
    const uint32_t m = (uint32_t)out.order.size();
    if (m <= 3) {                                    /* a root is always an inner node */
        Box l;
        for (const uint32_t i : out.order) l.add(box[i]);
        out.nodes.push_back({});
        Builder::set(out.nodes[0], l, ~(int)m, Box{}, ~0);
    } else if (b.build(0, m) < 0) {
        Box l;
        for (const uint32_t i : out.order) l.add(box[i]);
        out.nodes.push_back({});
        Builder::set(out.nodes[0], l, ~(int)m, Box{}, ~0);
    }
}

namespace {
/* The same four wide: this runs over all that moves, for every picture. Every compiler that builds the game knows these two vectors. */
using F4 = float __attribute__((vector_size(16), aligned(16)));
struct Wide {
    F4 lo{1e30f, 1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f, -1e30f};
    void add(F4 l, F4 h) { lo = l < lo ? l : lo; hi = h > hi ? h : hi; }
    void add(const Wide &b) { add(b.lo, b.hi); }
    float area() const { if (lo[0] > hi[0]) return 0; const F4 d = hi - lo; return d[0] * d[1] + d[1] * d[2] + d[2] * d[0]; }
};
F4 load(const float *p) { F4 v; std::memcpy(&v, p, sizeof v); return v; }
/* The bounds of a node stand in rows of four, the last of a row is something else. */
void put(Node &q, const Wide &a, const Wide &b) { const int c0 = q.c0, c1 = q.c1; std::memcpy(q.lo0, &a.lo, 16); std::memcpy(q.hi0, &a.hi, 16); std::memcpy(q.lo1, &b.lo, 16); std::memcpy(q.hi1, &b.hi, 16); q.c0 = c0; q.c1 = c1; q.pad0 = q.pad1 = 0; }
Wide box_of(const std::vector<V3> &c, const Tree &t, int ref) {
    Wide b;
    if (ref >= 0) {                                  /* children come after their parent */
        const Node &q = t.nodes[(size_t)ref];
        b.add(load(q.lo0), load(q.hi0)); b.add(load(q.lo1), load(q.hi1));
        return b;
    }
    const int v = ~ref;
    for (int k = v / 8; k < v / 8 + v % 8; ++k) {
        const float *p = &c[(size_t)t.order[(size_t)k] * 3].x;
        const F4 x = load(p), y = load(p + 3), w = load(p + 5), z = __builtin_shufflevector(w, w, 1, 2, 3, 3);      /* not a float past the third corner */
        b.add(x, x); b.add(y, y); b.add(z, z);
    }
    if (v % 8) { b.lo = b.lo - 1e-4f; b.hi = b.hi + 1e-4f; }
    return b;
}
void refit(const std::vector<V3> &c, Tree &t, size_t from) {
    for (size_t i = t.nodes.size(); i-- > from;) { Node &q = t.nodes[i]; put(q, box_of(c, t, q.c0), box_of(c, t, q.c1)); }
}
/* The roof: splits whole trees, by area and by how many triangles they hold. */
struct Roof {
    struct Item { Wide box; F4 mid; int ref; float weight; uint8_t bin[3] = {}; };
    std::vector<Item> &item; Tree &t; int next = 0;
    int build(size_t from, size_t to, Wide &out) {
        if (to - from == 1) { out = item[from].box; return item[from].ref; }
        const int me = next++;                       /* before its children */
        size_t half = from + 1;
        if (to - from == 2) {                        /* half of all splits: the lower one goes first */
            const F4 d = item[half].mid - item[from].mid;
            for (int a = 0; a < 3; ++a) if (std::fabs(d[a]) >= 1e-6f) { if (d[a] < 0) std::swap(item[from], item[half]); break; }
        } else {
            Wide c;
            for (size_t i = from; i < to; ++i) c.add(item[i].mid, item[i].mid);
            constexpr int B = 8;
            const F4 w = c.hi - c.lo;
            float best = 1e30f; int axis = 0, split = 0;
            // Bin all axes together, keeping the exact divide and truncation at
            // split boundaries. Partition reuses the same bins as the cost pass.
            const F4 span = w < 1e-6f ? F4{1,1,1,1} : w;
            for (size_t i = from; i < to; ++i) {
                const F4 at = (item[i].mid - c.lo) / span * B;
                for (int a = 0; a < 3; ++a) item[i].bin[a] = (uint8_t)std::min(B - 1, (int)at[a]);
            }
            for (int a = 0; a < 3; ++a) {
                if (w[a] < 1e-6f) continue;
                Wide b[B], right[B]; float n[B] = {}, rn[B];
                for (size_t i = from; i < to; ++i) { const int k = item[i].bin[a]; b[k].add(item[i].box); n[k] += item[i].weight; }
                Wide r; float rw = 0;
                for (int k = B - 1; k > 0; --k) { r.add(b[k]); rw += n[k]; right[k] = r; rn[k] = rw; }
                Wide l; float ln = 0;
                for (int k = 1; k < B; ++k) {
                    if (n[k - 1] <= 0) continue;         /* an empty bin: as good a split as the one before it */
                    l.add(b[k - 1]); ln += n[k - 1];
                    if (rn[k] <= 0) break;
                    const float cost = l.area() * ln + right[k].area() * rn[k];
                    if (cost < best) { best = cost; axis = a; split = k; }
                }
            }
            half = (size_t)(std::partition(item.begin() + (ptrdiff_t)from, item.begin() + (ptrdiff_t)to, [&](const Item &q) { return q.bin[axis] < split; }) - item.begin());
            if (half == from || half == to) half = (from + to) / 2;
        }
        Wide l, r; const int a = build(from, half, l), b = build(half, to, r);
        Node &q = t.nodes[(size_t)me]; q.c0 = a; q.c1 = b; put(q, l, r);
        out = l; out.add(r);
        return me;
    }
};
} // namespace

void refit_tree(const std::vector<V3> &c, Tree &t) { refit(c, t, 0); }

void join_trees(const std::vector<V3> &c, const std::vector<Limb> &limbs, Tree &out) {
    static thread_local std::vector<Roof::Item> item;
    item.clear(); out.nodes.clear(); out.order.clear();
    const auto some = [](const Limb &l) { return l.tree && !l.tree->order.empty(); };
    out.nodes.resize(std::max<size_t>(1, (size_t)std::count_if(limbs.begin(), limbs.end(), some)) - 1);
    const size_t roof = out.nodes.size();
    for (const Limb &l : limbs) if (some(l)) {
        const int node = (int)out.nodes.size(), tri = (int)out.order.size() * 8;
        for (const uint32_t i : l.tree->order) out.order.push_back(l.base + i);
        for (Node q : l.tree->nodes) { for (int32_t *k : {&q.c0, &q.c1}) *k = *k >= 0 ? *k + node : ~(~*k + tri); out.nodes.push_back(q); }
        item.push_back({Wide{}, F4{}, node, (float)l.tree->order.size()});
    }
    refit(c, out, roof);
    for (Roof::Item &q : item) { q.box = box_of(c, out, q.ref); q.mid = (q.box.lo + q.box.hi) * .5f; }
    Wide all;
    if (item.size() > 1) Roof{item, out}.build(0, item.size(), all);
}

bool trace(const Tree &t, const std::vector<V3> &c, V3 o, V3 d, float &dist, uint32_t &tri) {
    dist = 1e30f;
    if (t.nodes.empty()) return false;
    bool hit = false;
    std::vector<int> st{0};
    const auto slab = [&](const float *lo, const float *hi) {
        float a = 0, b = dist;
        for (int k = 0; k < 3; ++k) {
            const float r = 1.f / (std::fabs(at(d, k)) > 1e-12f ? at(d, k) : 1e-12f), x = (lo[k] - at(o, k)) * r, y = (hi[k] - at(o, k)) * r;
            a = std::max(a, std::min(x, y)); b = std::min(b, std::max(x, y));
        }
        return a <= b;
    };
    while (!st.empty()) {
        const int i = st.back(); st.pop_back();
        if (i < 0) {
            const int v = ~i, first = v / 8, n = v % 8;
            for (int k = first; k < first + n; ++k) {
                const uint32_t q = t.order[(size_t)k];
                const V3 a = c[q * 3], e = c[q * 3 + 1] - a, f = c[q * 3 + 2] - a, p = cross(d, f);
                const float det = dot(e, p);
                if (std::fabs(det) < 1e-12f) continue;
                const V3 s = o - a, r = cross(s, e);
                const float u = dot(s, p) / det, w = dot(d, r) / det, z = dot(f, r) / det;
                if (u >= 0 && w >= 0 && u + w <= 1 && z > 1e-5f && z < dist) { dist = z; tri = q; hit = true; }
            }
            continue;
        }
        const Node &q = t.nodes[(size_t)i];
        if (slab(q.lo0, q.hi0)) st.push_back(q.c0);
        if (slab(q.lo1, q.hi1)) st.push_back(q.c1);
    }
    return hit;
}

/* --- rigs ------------------------------------------------------------------- */
#include "tk_light_rigs.inc"

/* TK_LIGHT_RIGS=file, test runs only: rigs as plain numbers (tools/remaster/look.py writes them), so a try needs no build. */
const std::vector<Rig> &tried_rigs() {
    static std::vector<std::vector<Light>> lamps;
    static const std::vector<Rig> rigs = [] {
        std::vector<Rig> out;
        const char *e = std::getenv("TK_LIGHT_RIGS");
        FILE *f = e && *e ? std::fopen(e, "rb") : nullptr;
        if (!f) return out;
        const auto num = [&](float &v) { return std::fscanf(f, "%f", &v) == 1; };
        for (Rig r{}; std::fscanf(f, "%d %d", &r.stage, &r.count) == 2 && r.count > 0 && r.count <= kMaxLights; r = Rig{}) {
            bool ok = true;
            for (float *v : {&r.ambient[0], &r.ambient[1], &r.ambient[2], &r.fog[0], &r.fog[1], &r.fog[2], &r.density, &r.fog_height, &r.emission, &r.exposure, &r.adapt, &r.baked, &r.reflect, &r.gain[0], &r.gain[1], &r.gain[2],
                             &r.saturation, &r.contrast, &r.wet, &r.rim[0], &r.rim[1], &r.rim[2], &r.fire[0], &r.fire[1], &r.fire[2]}) ok = ok && num(*v);
            std::vector<Light> l((size_t)r.count);
            for (Light &q : l) {
                float kind = 0;
                for (float *v : {&q.pos.x, &q.pos.y, &q.pos.z, &q.radius, &q.rgb[0], &q.rgb[1], &q.rgb[2], &q.power, &q.dir.x, &q.dir.y, &q.dir.z, &q.outer, &q.inner, &q.range, &q.haze, &kind}) ok = ok && num(*v);
                q.flicker = (Flicker)(kind < 0 || kind > 4 ? 0 : (int)kind);
            }
            if (!ok) break;
            lamps.push_back(std::move(l)); r.lights = lamps.back().data(); out.push_back(r);
        }
        std::fclose(f);
        std::fprintf(stdout, "thrillkill light: %d rigs from %s\n", (int)out.size(), e);
        return out;
    }();
    return rigs;
}
const Rig &rig_for(int stage) {
    for (const Rig &r : tried_rigs()) if (r.stage == stage) return r;
    for (const Rig &r : k_rigs) if (r.stage == stage) return r;
    return k_rigs[0];
}
float flicker(const Light &l, int i, double t, bool calm) {
    const float s = (float)std::fmod(t, 4096.0), o = (float)i * 7.31f;
    const auto wave = [&](float f, float p) { return std::sin(s * f + p + o); };
    float v = 1;
    switch (l.flicker) {
    case Flicker::Steady: break;
    case Flicker::Flame: v = 1 + .10f * wave(11.3f, 0) + .07f * wave(17.9f, 1.3f) + .06f * wave(29.1f, 4.1f) + .05f * wave(5.3f, 2.2f); break;
    case Flicker::Tube: { const float n = wave(1.7f, 0) * wave(2.9f, 1) * wave(.61f, 2); v = n > .42f ? .68f + .32f * (wave(15.f, 0) > 0 ? 1.f : 0.f) : 1 + .02f * wave(37.f, 0); break; }      /* under three flashes a second */
    case Flicker::Pulse: v = .82f + .18f * wave(1.9f, 0); break;
    case Flicker::Dying: { const float n = wave(.93f, 0) + wave(2.31f, 1.7f); v = n > 1.15f ? .25f : n > .8f ? (wave(9.1f, 0) + wave(14.3f, 2) > .4f ? 1.f : .45f) : 1 + .05f * wave(23.f, 0); break; }
    }
    return calm ? 1 + (v - 1) * .15f : v;
}
} // namespace tklight
