#include "tk_pose_blend.h"
#include "tk_gore_raster.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>

namespace tkgore {
namespace {
float at(V3 v, int i) { return i == 0 ? v.x : i == 1 ? v.y : v.z; }
/* In-plane axes of a box face: s then t. */
void face_axes(int face, int &s, int &t) { const int a = face / 2; s = a == 0 ? 2 : 0; t = a == 1 ? 2 : 1; }
V3 mix(V3 a, V3 b, float k) { return a + (b - a) * k; }
} // namespace

CoatCell coat_cell(int part, int face, float atlas) {
    const int i = part * 6 + face;
    const float w = std::floor(atlas / kCoatCols), h = std::floor(atlas / kCoatRows);
    const float x = (float)(i % kCoatCols) * w, y = (float)(i / kCoatCols) * h;
    return {x + 3, y + 3, x + w - 3, y + h - 3};
}
void coat_map(const PartShape &q, int part, int face, V3 l, float atlas, float out[2]) {
    int s, t;
    face_axes(face, s, t);
    const CoatCell c = coat_cell(part, face, atlas);
    const float ds = std::max(1e-3f, at(q.hi, s) - at(q.lo, s)), dt = std::max(1e-3f, at(q.hi, t) - at(q.lo, t));
    out[0] = c.x0 + (at(l, s) - at(q.lo, s)) / ds * (c.x1 - c.x0);
    out[1] = c.y0 + (at(l, t) - at(q.lo, t)) / dt * (c.y1 - c.y0);
}

static constexpr float kMinMark = .0022f;      /* metres: smaller ones would fall between the texels */
static float mean_mm(const Paint &p) {
    const float r = std::max(kMinMark, p.radius);
    return p.ml * 1e-3f / (3.14159265f * r * r * std::max(1.f, p.stretch));
}
bool arena_stamp(const ArenaMesh &a, const Paint &p, Stamp &o) {
    if (p.chart < 0 || p.chart >= (int)a.charts.size() || p.kind == PaintKind::Pool) return false;
    const Chart &c = a.charts[(size_t)p.chart];
    const V3 d = p.p - c.o;
    const float k = c.ascale, r = std::max(kMinMark, p.radius) * k;
    float dx = dot(p.dir, c.u), dy = dot(p.dir, c.v);
    const float l = std::sqrt(dx * dx + dy * dy);
    if (l < 1e-4f) { dx = 1; dy = 0; } else { dx /= l; dy /= l; }
    o.cx = c.ax + dot(d, c.u) * k; o.cy = c.ay + dot(d, c.v) * k;
    const float s = std::max(1.f, p.stretch);
    o.ux = dx * r * s; o.uy = dy * r * s; o.vx = -dy * r; o.vy = dx * r;
    o.mm = mean_mm(p); o.seed = (float)(p.seed & 0xFFFFF); o.kind = (float)p.kind; o.stretch = s;
    o.clip[0] = c.ax - 1; o.clip[1] = c.ay - 1; o.clip[2] = c.ax + c.w * k + 1; o.clip[3] = c.ay + c.h * k + 1;
    return true;
}
bool arena_spill(const ArenaMesh &a, const Paint &p, int chart, Stamp &o) {
    if (chart == p.chart || chart < 0 || chart >= (int)a.charts.size() || p.chart < 0 || p.chart >= (int)a.charts.size()) return false;
    const Chart &c = a.charts[(size_t)chart];
    if (dot(c.n, a.charts[(size_t)p.chart].n) < .94f || c.mat == Material::Water) return false;
    const V3 d = p.p - c.o;
    const float far = std::max(kMinMark, p.radius) * std::max(1.f, p.stretch) * 1.75f, s = dot(d, c.u), t = dot(d, c.v);
    if (std::fabs(dot(d, c.n)) > .02f + .3f * far || s < -far || t < -far || s > c.w + far || t > c.h + far) return false;
    Paint q = p;
    q.chart = chart;
    return arena_stamp(a, q, o);
}
int coat_stamps(const SkinMesh &m, const Paint &p, float atlas, Stamp out[6]) {
    if (p.part < 0 || p.part >= m.parts || !m.shape[p.part].valid) return 0;
    const PartShape &q = m.shape[p.part];
    const V3 n = normalize(p.n);
    int count = 0;
    for (int f = 0; f < 6; ++f) {
        const float facing = at(n, f / 2) * (f & 1 ? -1.f : 1.f);
        if (facing < .15f) continue;                       /* a splash wraps onto two or three faces */
        int s, t;
        face_axes(f, s, t);
        const CoatCell c = coat_cell(p.part, f, atlas);
        const float ks = (c.x1 - c.x0) / std::max(1e-3f, at(q.hi, s) - at(q.lo, s)), kt = (c.y1 - c.y0) / std::max(1e-3f, at(q.hi, t) - at(q.lo, t));
        float dx = at(p.dir, s), dy = at(p.dir, t);
        const float l = std::sqrt(dx * dx + dy * dy);
        if (l < 1e-4f) { dx = 0; dy = 1; } else { dx /= l; dy /= l; }
        const float r = std::max(kMinMark, p.radius), st = std::max(1.f, p.stretch);
        Stamp &o = out[count++];
        float px[2];
        /* A contact point floats a little off the mesh; its mark does not. */
        const V3 on{std::max(q.lo.x, std::min(q.hi.x, p.p.x)), std::max(q.lo.y, std::min(q.hi.y, p.p.y)), std::max(q.lo.z, std::min(q.hi.z, p.p.z))};
        coat_map(q, p.part, f, on, atlas, px);
        o.cx = px[0]; o.cy = px[1];
        o.ux = dx * r * st * ks; o.uy = dy * r * st * kt; o.vx = -dy * r * ks; o.vy = dx * r * kt;
        o.mm = mean_mm(p) * facing; o.seed = (float)((p.seed + (uint32_t)f * 7919u) & 0xFFFFF); o.kind = (float)p.kind; o.stretch = st;
        o.clip[0] = c.x0 - 2; o.clip[1] = c.y0 - 2; o.clip[2] = c.x1 + 2; o.clip[3] = c.y1 + 2;
    }
    return count;
}

/* Surface nets on a world-anchored lattice. Only bricks touched by fluid
 * need storage. A one-cell overlap lets adjacent bricks compute the same
 * boundary vertices, even when the camera moves or a sheet separates. */
void build_liquid(const Frame &f, float alpha, std::vector<LiquidVertex> &out) {
    out.clear();
    constexpr float cell = .032f, iso = .36f;  // one isolated particle has a 52 mm surface
    constexpr int side = 12, pitch = side + 4, count = pitch * pitch * pitch;
    constexpr int stride[] = {1, pitch, pitch * pitch};
    using XYZ = std::array<int, 3>;
    std::map<XYZ, std::vector<V3>> bricks;
    alpha = std::clamp(alpha, 0.f, 1.f);
    for (const Drop &d : f.drops) if (d.kind == DropKind::Gush) {
        const V3 p = mix(d.prev, d.p, alpha) * (1.f / cell);
        const auto brick = [](float x) { return (int)std::floor(x / side); };
        for (int z = brick(p.z - 3); z <= brick(p.z + 4); ++z)
            for (int y = brick(p.y - 3); y <= brick(p.y + 4); ++y)
                for (int x = brick(p.x - 3); x <= brick(p.x + 4); ++x)
                    bricks[{x,y,z}].push_back(p);
    }
    struct Sample { float density; V3 normal; };
    struct Vertex { V3 p, n; };
    struct Face { int i, u, v; };
    static thread_local Sample field[count];
    static thread_local Vertex net[count];
    static thread_local uint8_t crossings[count]; // at most twelve edges per cell
    static thread_local std::vector<XYZ> inside;
    static thread_local std::vector<Face> faces;
    for (const auto &[key, particles] : bricks) {
        const V3 base{float(key[0] * side - 2), float(key[1] * side - 2), float(key[2] * side - 2)};
        std::fill_n(field, count, Sample{});
        std::fill_n(crossings, count, 0);
        inside.clear(); faces.clear();
        /* Compact polynomial kernel and its outward gradient. Keep an empty
         * guard sample beyond each overlap so all six neighbours are valid. */
        for (V3 p : particles) {
            const V3 q = p - base;
            const auto lo = [](float x) { return std::max(1, (int)std::floor(x) - 2); };
            const auto hi = [](float x) { return std::min(side + 2, (int)std::floor(x) + 3); };
            for (int z = lo(q.z); z <= hi(q.z); ++z)
                for (int y = lo(q.y); y <= hi(q.y); ++y)
                    for (int x = lo(q.x); x <= hi(q.x); ++x) {
                        const V3 r = V3{float(x), float(y), float(z)} - q;
                        const float w = 1 - dot(r, r) / 9.f;
                        if (w <= 0) continue;
                        Sample &s = field[x + pitch * (y + pitch * z)];
                        const bool was = s.density >= iso;
                        s.density += w * w * w;
                        s.normal = s.normal + r * (w * w);
                        if (!was && s.density >= iso) inside.push_back({x,y,z});
                    }
        }
        /* One quad per crossed edge. Each of the four adjoining cells
         * shares a vertex averaged over all crossings of that cell. */
        for (XYZ q : inside) {
            const int i = q[0] + pitch * (q[1] + pitch * q[2]);
            const Sample &a = field[i];
            for (int axis = 0; axis < 3; ++axis) for (int sign : {-1, 1}) {
                const int j = i + sign * stride[axis];
                const Sample &b = field[j];
                if (b.density >= iso) continue;
                const float t = (a.density - iso) / (a.density - b.density);
                float p[] = {float(q[0]), float(q[1]), float(q[2])};
                p[axis] += sign * t;
                const V3 at = base + V3{p[0], p[1], p[2]}, n = mix(a.normal, b.normal, t);
                const int start = std::min(i,j), u = stride[(axis + 3 + sign) % 3], v = stride[(axis + 3 - sign) % 3];
                for (int k : {start, start-u, start-u-v, start-v}) {
                    Vertex &c = net[k];
                    if (!crossings[k]++) c = {at, n};
                    else { c.p = c.p + at; c.n = c.n + n; }
                }
                XYZ owner = q;
                if (sign < 0) --owner[axis];
                if (owner[0] >= 2 && owner[0] < side+2 && owner[1] >= 2 && owner[1] < side+2 && owner[2] >= 2 && owner[2] < side+2)
                    faces.push_back({start,u,v});
            }
        }
        for (const auto &[i,u,v] : faces) {
            for (int k : {i, i-u, i-u-v, i, i-u-v, i-v}) {
                Vertex &c = net[k];
                if (crossings[k]) {
                    c.p = c.p * (cell / crossings[k]);
                    c.n = normalize(c.n);
                    crossings[k] = 0;
                }
                out.push_back({c.p,c.n});
            }
        }
    }
}

void build_splats(const Frame &f, float alpha, std::vector<Splat> &out) {
    out.clear();
    alpha = std::max(0.f, std::min(1.f, alpha));
    const int32_t count = (int32_t)f.drops.size();
    const auto next = [&](int32_t i) { const int32_t n = i >= 0 && i < (int32_t)f.links.size() ? f.links[(size_t)i] : -1; return n < count ? n : -1; };
    static thread_local std::vector<int32_t> before;
    before.assign(f.drops.size(), -1);
    for (int32_t i = 0; i < count; ++i) if (const int32_t n = next(i); n >= 0) before[(size_t)n] = i;
    const auto at = [&](int32_t i) { const Drop &d = f.drops[(size_t)i]; return mix(d.prev, d.p, alpha); };
    /* A string between two beads holds what they carry: the longer, the thinner. */
    const auto thick = [&](const Drop &a, const Drop &b, float len) { return std::sqrt((a.ml + b.ml) * .5f * .85e-6f / (3.14159265f * std::max(.004f, len))); };
    /* In a kill the camera stands in the spray: a string that flies past the lens must not turn into a bar across the picture. */
    const auto most = [&](const Drop &d, V3 p) {
        if (d.slot != kSlots || f.h <= 0) return 1.f;
        const float depth = std::max(.10f, f.view[6] * p.x + f.view[7] * p.y + f.view[8] * p.z + f.view_t[2]);
        return (d.kind == DropKind::Jet ? .014f : .0045f) * depth;
    };
    for (size_t i = 0; i < f.drops.size(); ++i) {
        const Drop &d = f.drops[i];
        if (d.kind == DropKind::Gush) continue;
        const V3 p = at((int32_t)i);
        Splat s;
        const bool jet = d.kind == DropKind::Jet;
        s.p[0] = p.x; s.p[1] = p.y; s.p[2] = p.z; s.r = d.r * 1.25f; s.k = jet ? -1.f : 1.f;
        /* A fast bead smears over a 1/120 s exposure, never beyond its path. */
        V3 a = d.v * (1.f / 240.f);
        const int32_t n = next((int32_t)i), b = before[i];
        if (n >= 0 || b >= 0) {                           /* only a swelling of the string it hangs in */
            const Drop &e = f.drops[(size_t)(n >= 0 ? n : b)];
            s.r = std::min(s.r, (jet ? 1.03f : 1.9f) * thick(d, e, length(at(n >= 0 ? n : b) - p)) + .0006f);
            s.r = std::min(s.r, 1.7f * most(d, p));
        }
        if (n >= 0) {                                     /* it smears along the string, not across it */
            const V3 t = at(n) - p;
            const float l2 = dot(t, t);
            a = l2 > 1e-8f ? t * (dot(a, t) / l2) : a * .2f;
        }
        s.axis[0] = a.x; s.axis[1] = a.y; s.axis[2] = a.z;
        if (n >= 0) {
            const Drop &e = f.drops[(size_t)n];
            const V3 q = at(n), before_ = b >= 0 ? at(b) : p + (p - q), after = next(n) >= 0 ? at(next(n)) : q + (q - p);
            const float len = length(q - p);
            if (len < .3f) {                              /* one smooth curve through all of them; it necks, beads and parts as it ages */
                const float r = std::min(thick(d, e, len), most(d, (p + q) * .5f)), neck = std::min(jet ? .24f : .92f, d.age * 2.6f), phase = (float)(d.uid % 97u);
                /* As many pieces in every picture between two ticks, and beads that belong to a place
                 * on the string and not to a piece: else they jump when the string stretches. */
                const float most = std::max(length(e.prev - d.prev), length(e.p - d.p));
                const int k = std::max(2, std::min(8, (int)(most / .011f) + 1));
                const auto curve = [&](float t) {
                    const V3 a = (q - before_) * .5f, z = (after - p) * .5f;
                    const float t2 = t * t, t3 = t2 * t;
                    return p * (2 * t3 - 3 * t2 + 1) + a * (t3 - 2 * t2 + t) + q * (3 * t2 - 2 * t3) + z * (t3 - t2);
                };
                V3 last = p;
                for (int j = 1; j <= k; ++j) {
                    const V3 to = curve((float)j / k), m = (last + to) * .5f, h = (to - last) * .5f;
                    const float u = ((float)j - .5f) / (float)k, w = std::sin(u * 6.2831853f * (1.f + (float)(d.uid % 3u)) + phase) * .6f + std::sin(u * 15.f + phase * 2.7f) * .4f;
                    last = to;
                    Splat c;
                    c.r = r * (1.f + neck * w);
                    if (c.r < .00035f) continue;
                    c.p[0] = m.x; c.p[1] = m.y; c.p[2] = m.z;
                    c.axis[0] = h.x; c.axis[1] = h.y; c.axis[2] = h.z; c.k = jet ? -.9f : .9f;
                    out.push_back(c);
                }
            }
        }
        out.push_back(s);
    }
}
void build_mist(const Frame &f, float alpha, std::vector<MistSprite> &out) {
    out.clear();
    for (const Puff &q : f.puffs) {
        const V3 p = mix(q.prev, q.p, std::max(0.f, std::min(1.f, alpha)));
        if (f.pressure > 0 && f.view[6] * p.x + f.view[7] * p.y + f.view[8] * p.z + f.view_t[2] > 6.f) continue;   /* first thing to go */
        const float thin = q.radius > .12f ? std::pow(.12f / q.radius, 1.5f) : 1.f, end = std::max(0.f, std::min(1.f, (1.8f - q.age) / .7f));      /* the same blood in a growing cloud */
        out.push_back({{p.x, p.y, p.z}, q.radius, q.density * 1.7f * thin * end, (q.seed >> 31) ? -1.f - (float)(q.seed & 0xFFFF) : (float)(q.seed & 0xFFFF)});
    }
    for (const FighterView &w : f.fighter) {              /* smoke off a burning body */
        if (!w.live || !w.mesh || w.burn < .02f) continue;
        const float t = ((float)(f.tick % 90000) + alpha) / 30.f;
        for (int i = 0; i < 22; ++i) {
            const auto roll = [](float x) { x = std::sin(x * 127.1f) * 43758.5453f; return x - std::floor(x); };
            const float c = t * (.36f + .16f * roll((float)i + .3f)) + roll((float)i + .7f), turn = std::floor(c), k = c - turn, a = roll((float)i * 3.1f + turn), b = roll((float)i * 5.3f + turn + .5f);
            const int part = (int)(a * (float)w.mesh->parts) % std::max(1, w.mesh->parts);
            if (!w.mesh->shape[part].valid || ((w.hidden >> part) & 1u)) continue;
            const V3 q = w.pose[part].t;
            const float way = b * 6.2831853f + k * 1.5f;
            out.push_back({{q.x + std::cos(way) * k * .30f, q.y + .20f + k * (1.9f + .5f * b), q.z + std::sin(way) * k * .30f}, .13f + .44f * k, std::min(1.f, w.burn * 4.f) * 1.25f * std::min(1.f, k * 5.f) * std::pow(1.f - k, 1.2f), -1e5f - (float)(i * 37 + ((int)turn & 63) * 911 % 30000)});
        }
    }
}

bool between(const FrameView &a, const FrameView &b, float t, FrameView &out) {
    out = b; // Reset even after a partial blend of this same pair.
    if (a.epoch != b.epoch || a.round != b.round || a.arena != b.arena || b.tick < a.tick || b.tick - a.tick > 3) return false;
    // A fresh wound belongs to the contact pose, never to a tween of the wind-up.
    if (b.finisher >= 0 && a.finisher != b.finisher) return false;
    if (!tkgore::blend_view(a, b, t, out)) return false;
    for (int s = 0; s < kSlots; ++s) {
        const FighterView &p = a.fighter[s], &q = b.fighter[s];
        if (!p.live || !q.live || p.generation != q.generation || p.mesh != q.mesh || !q.mesh || pose_jumps(p.pose, q.pose, q.mesh->parts, q.hidden)) continue;
        for (int k = 0; k < q.mesh->parts; ++k) {
            const Pose &x = p.pose[k], &y = q.pose[k];
            const V3 d = y.t - x.t;
            if (((p.hidden ^ q.hidden) >> k & 1u) || dot(d, d) > 1.f) continue;                    /* teleported */
            tkgore::blend_axes(x.r, y.r, t, out.fighter[s].pose[k].r);
            out.fighter[s].pose[k].t = mix(x.t, y.t, t);
        }
        /* The painted wing has to follow the same moving corners as tklight::between. */
        if (p.bent && q.bent) for (int i = 0; i < 26; ++i) out.fighter[s].bend[i] = mix(p.bend[i], q.bend[i], t);
    }
    return true;
}

void clip_matrix(const Frame &f, float width, float far_m, float o[16]) {
    const float kx = f.h / (width * .5f), ky = -f.h / 120.f;
    for (int c = 0; c < 4; ++c) {
        const float x = c < 3 ? f.view[c] : f.view_t[0], y = c < 3 ? f.view[3 + c] : f.view_t[1], z = c < 3 ? f.view[6 + c] : f.view_t[2];
        o[c * 4] = kx * x; o[c * 4 + 1] = ky * y;
        o[c * 4 + 2] = z * (1 + 2 * .05f / far_m) - (c == 3 ? .1f : 0.f);  /* near 5 cm */
        o[c * 4 + 3] = z;
    }
}
bool project(const Frame &f, float width, V3 p, float ndc[2], float *z) {
    const float x = f.view[0] * p.x + f.view[1] * p.y + f.view[2] * p.z + f.view_t[0];
    const float y = f.view[3] * p.x + f.view[4] * p.y + f.view[5] * p.z + f.view_t[1];
    const float d = f.view[6] * p.x + f.view[7] * p.y + f.view[8] * p.z + f.view_t[2];
    if (z) *z = d;
    if (d < .05f) return false;
    ndc[0] = f.h * x / d / (width * .5f);
    ndc[1] = -f.h * y / d / 120.f;
    return true;
}
} // namespace tkgore
