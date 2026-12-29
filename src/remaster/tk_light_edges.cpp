#include "tk_light_edges.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <unordered_map>

namespace tklight {
namespace {
struct Tri { V3 a, u, v, lo, hi, n; float off, uu, uv, vv, k; };
V3 sub(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 add(V3 a, V3 b, float k) { return {a.x + b.x * k, a.y + b.y * k, a.z + b.z * k}; }
float dt(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cr(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

/* Where a ray from o along d meets the triangle, or -1. */
float meets(const Tri &t, V3 o, V3 d) {
    const float down = dt(t.n, d);
    if (std::fabs(down) < 1e-9f) return -1;
    const float at = (t.off - dt(t.n, o)) / down;
    if (at < .02f) return -1;
    const V3 q = add(o, d, at);
    constexpr float e = .002f;
    if (q.x < t.lo.x - e || q.x > t.hi.x + e || q.y < t.lo.y - e || q.y > t.hi.y + e || q.z < t.lo.z - e || q.z > t.hi.z + e) return -1;
    const V3 w = sub(q, t.a);
    const float wu = dt(w, t.u), wv = dt(w, t.v), a = (t.vv * wu - t.uv * wv) * t.k, b = (t.uu * wv - t.uv * wu) * t.k;
    return a < -.001f || b < -.001f || a + b > 1.001f ? -1 : at;
}
/* Squared distance from a point to a triangle. */
float distance2(const Tri &t, V3 p) {
    const V3 w = sub(p, t.a);
    const float uu = dt(t.u, t.u), uv = dt(t.u, t.v), vv = dt(t.v, t.v), wu = dt(w, t.u), wv = dt(w, t.v), D = uu * vv - uv * uv;
    if (D > 1e-12f) {
        const float a = (vv * wu - uv * wv) / D, b = (uu * wv - uv * wu) / D;
        if (a >= 0 && b >= 0 && a + b <= 1) { const V3 e = sub(w, add(add({0, 0, 0}, t.u, a), t.v, b)); return dt(e, e); }
    }
    const auto line = [&](V3 o, V3 d) { const float l = dt(d, d), k = l > 0 ? std::clamp(dt(sub(p, o), d) / l, 0.f, 1.f) : 0.f; const V3 e = sub(p, add(o, d, k)); return dt(e, e); };
    return std::min(line(t.a, t.u), std::min(line(t.a, t.v), line(add(t.a, t.u, 1), sub(t.v, t.u))));
}
struct Line { V3 a, b; };
} // namespace

EdgeField find_edges(const std::vector<V3> &p, const std::vector<uint8_t> &shown, const std::vector<V3> &niches) {
    EdgeField f;
    const auto began = std::chrono::steady_clock::now();
    std::vector<Tri> tris;
    std::vector<uint32_t> from;
    V3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
    for (const V3 &v : p) { lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)}; hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)}; }      /* of the whole set: the grid stays when walls come and go */
    for (size_t i = 0; i < shown.size() && i * 3 + 2 < p.size(); ++i) {
        if (!shown[i]) continue;
        const V3 *c = &p[i * 3];
        Tri t{c[0], sub(c[1], c[0]), sub(c[2], c[0]), {}, {}, {}, 0, 0, 0, 0, 0};
        const V3 n = cr(t.u, t.v);
        if (dt(n, n) < 1e-10f) continue;
        t.n = n; t.off = dt(n, t.a); t.uu = dt(t.u, t.u); t.uv = dt(t.u, t.v); t.vv = dt(t.v, t.v); t.k = 1.f / std::max(t.uu * t.vv - t.uv * t.uv, 1e-12f);
        t.lo = {std::min(c[0].x, std::min(c[1].x, c[2].x)), std::min(c[0].y, std::min(c[1].y, c[2].y)), std::min(c[0].z, std::min(c[1].z, c[2].z))};
        t.hi = {std::max(c[0].x, std::max(c[1].x, c[2].x)), std::max(c[0].y, std::max(c[1].y, c[2].y)), std::max(c[0].z, std::max(c[1].z, c[2].z))};
        tris.push_back(t); from.push_back((uint32_t)i);
    }
    if (tris.empty()) return f;

    std::vector<V3> whole;
    for (const V3 &q : niches) {
        const float l = std::max(std::sqrt(q.x * q.x + q.z * q.z), .1f);
        const V3 side{-q.z / l, 0, q.x / l}, in{-q.x / l, 0, -q.z / l};
        bool has[2] = {};
        for (int k = 0; k < 2; ++k) {
            const V3 beside = add(add(q, side, k ? .95f : -.95f), in, .25f);
            for (const Tri &t : tris) if (std::fabs(t.n.y) < .3f * std::sqrt(dt(t.n, t.n)) && distance2(t, beside) < .5f * .5f) { has[k] = true; break; }
        }
        if (has[0] && has[1]) whole.push_back(q);
    }

    /* edges that only one triangle has */
    const auto key = [](V3 v) { const auto q = [](float x) { return (uint64_t)(int64_t)(std::lround(x * 50.f) + 100000) & 0x1FFFFFull; }; return q(v.x) << 42 | q(v.y) << 21 | q(v.z); };
    struct Open { uint32_t tri; uint8_t side; uint8_t n; };
    std::unordered_map<uint64_t, Open> open;
    open.reserve(tris.size() * 3);
    for (uint32_t t = 0; t < tris.size(); ++t) for (uint8_t s = 0; s < 3; ++s) {
        const V3 *c = &p[from[t] * 3u];
        uint64_t a = key(c[s]), b = key(c[(s + 1) % 3]);
        if (a == b) continue;
        if (a > b) std::swap(a, b);
        auto &o = open.try_emplace(a * 0x9E3779B97F4A7C15ull ^ (b + 0x632BE59BD9B4E019ull) * 0xD6E8FEB86659FD93ull, Open{t, s, 0}).first->second;
        if (o.n < 255) ++o.n;
    }

    /* Of those, the ones behind which nothing stands, seen from where the fight is. */
    static constexpr V3 eye[] = {{0, 1.4f, 0}, {2.2f, 2.0f, 2.2f}, {-2.2f, 2.0f, 2.2f}, {2.2f, 2.0f, -2.2f}, {-2.2f, 2.0f, -2.2f}};
    std::vector<Line> lines;
    for (const auto &e : open) {
        if (e.second.n != 1) continue;
        const uint32_t me = e.second.tri;
        const V3 *c = &p[from[me] * 3u];
        const V3 a = c[e.second.side], b = c[(e.second.side + 1) % 3], o = c[(e.second.side + 2) % 3], ab = sub(b, a);
        const float len = std::sqrt(dt(ab, ab));
        V3 out = sub(a, o); out = add(out, ab, -dt(out, ab) / (len * len));
        const float ol = std::sqrt(dt(out, out));
        if (ol < 1e-4f) continue;
        out = {out.x / ol, out.y / ol, out.z / ol};
        const int n = std::clamp((int)std::ceil(len / .45f), 1, 60);
        int run = -1;
        for (int i = 0; i <= n; ++i) {
            bool bare = false;
            if (i < n) {
                const V3 m = add(a, ab, (i + .5f) / n), past = add(m, out, .04f);
                bare = true;
                for (const V3 &q : whole) if (m.y < q.y + 1.85f && (m.x - q.x) * (m.x - q.x) + (m.z - q.z) * (m.z - q.z) < 1.2f * 1.2f) bare = false;
                for (uint32_t t = 0; t < tris.size() && bare; ++t) {      /* another surface goes on from here */
                    const Tri &q = tris[t];
                    if (t == me || past.x < q.lo.x - .06f || past.y < q.lo.y - .06f || past.z < q.lo.z - .06f || past.x > q.hi.x + .06f || past.y > q.hi.y + .06f || past.z > q.hi.z + .06f) continue;
                    if (distance2(q, past) < .055f * .055f) bare = false;
                }
                for (int k = 1; k <= 7 && bare; ++k) {      /* a niche, a door, a window: the wall goes on beyond it */
                    const float way = .25f * k + .1f, r = .12f + .32f * way;
                    const V3 far_ = add(m, out, way);
                    for (uint32_t t = 0; t < tris.size() && bare; ++t) {
                        const Tri &q = tris[t];
                        if (t == me || far_.x < q.lo.x - r || far_.y < q.lo.y - r || far_.z < q.lo.z - r || far_.x > q.hi.x + r || far_.y > q.hi.y + r || far_.z > q.hi.z + r) continue;
                        const float along = dt(tris[me].n, q.n);      /* a wall goes on as a wall: the one it meets at a right angle ends it */
                        if (along * along > .35f * dt(q.n, q.n) * dt(tris[me].n, tris[me].n) && distance2(q, far_) < r * r) bare = false;
                    }
                }
                if (bare) {
                    int seen = 0, empty = 0;
                    const V3 aim = add(m, out, .10f);
                    for (const V3 &w : eye) {
                        const V3 d = sub(aim, w);
                        bool wall = false, before = false;
                        for (const Tri &q : tris) { const float at = meets(q, w, d); if (at < 0) continue; if (at < .97f) { before = true; break; } wall = true; }
                        if (before) continue;
                        ++seen; empty += !wall;
                        if (empty > 2 || seen - empty > 2) break;
                    }
                    bare = seen ? empty * 2 > seen : m.x * m.x + m.z * m.z > 64.f;      /* the cages in the distance are seen through a grating only */
                }
            }
            if (bare && run < 0) run = i;
            if (!bare && run >= 0) { lines.push_back({add(a, ab, (float)run / n), add(a, ab, (float)i / n)}); run = -1; }
        }
    }
    f.lines = (int)lines.size();
    const float size[3] = {hi.x - lo.x, hi.y - lo.y, hi.z - lo.z};
    const float most = std::max(size[0], std::max(size[1], size[2]));
    if (most > 36.f) f.cell = most / 144.f;
    f.lo = {lo.x - f.cell, lo.y - f.cell, lo.z - f.cell};
    for (int k = 0; k < 3; ++k) f.n[k] = std::clamp((int)std::ceil(size[k] / f.cell) + 3, 4, 160);
    f.away.assign((size_t)f.n[0] * f.n[1] * f.n[2], 255);
    const float R = EdgeField::kReach;
    for (const Line &l : lines) {
        const float a[3] = {l.a.x - f.lo.x, l.a.y - f.lo.y, l.a.z - f.lo.z}, b[3] = {l.b.x - f.lo.x, l.b.y - f.lo.y, l.b.z - f.lo.z};
        int from_[3], to[3];
        for (int k = 0; k < 3; ++k) { from_[k] = std::max(0, (int)std::floor((std::min(a[k], b[k]) - R) / f.cell)); to[k] = std::min(f.n[k] - 1, (int)std::ceil((std::max(a[k], b[k]) + R) / f.cell)); }
        const V3 A{a[0], a[1], a[2]}, d{b[0] - a[0], b[1] - a[1], b[2] - a[2]};
        const float dd = std::max(dt(d, d), 1e-9f);
        for (int z = from_[2]; z <= to[2]; ++z) for (int y = from_[1]; y <= to[1]; ++y) {
            uint8_t *row = &f.away[((size_t)z * f.n[1] + y) * f.n[0]];
            for (int x = from_[0]; x <= to[0]; ++x) {
                const V3 w{x * f.cell - A.x, y * f.cell - A.y, z * f.cell - A.z};
                const float k = std::clamp(dt(w, d) / dd, 0.f, 1.f);
                const V3 e = add(w, d, -k);
                const float q = dt(e, e);
                if (q < R * R) row[x] = std::min(row[x], (uint8_t)(std::sqrt(q) / R * 255.f));
            }
        }
    }
    f.ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - began).count();
    return f;
}
} // namespace tklight
