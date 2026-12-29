#ifndef TK_SCREEN_LIST_H
#define TK_SCREEN_LIST_H
/*
 * The game's own draw list as screen-space primitives, in the exact order the
 * PS1 GPU executes it, plus where each corner was one game frame earlier.
 * In-between pictures redraw this list with moved corners, so they always hold
 * everything the real frame holds: arena, fighters, shadows, effects and HUD.
 */
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "presentation_gpu.h"
#include "presentation_wide.h"

struct TkScreenPrim {
    uint8_t n = 0, op = 0;       /* corners (2 = line), GP0 opcode */
    bool rect = false;           /* PS1 rectangle: never moved between frames */
    bool persp = false;          /* every corner has a projected depth */
    bool precise = false;        /* at least one corner has a sub-pixel position */
    bool moved = false;          /* px/py/pz hold the previous frame's corners */
    double x[4]{}, y[4]{}, px[4]{}, py[4]{};   /* relative to the draw page */
    double z[4]{}, pz[4]{};
    int u[4]{}, v[4]{};
    uint32_t rgb[4]{};
    uint16_t texpage = 0, clut_x = 0, clut_y = 0;
    uint32_t window = 0, flags = 0;
    int16_t semi = -1;
    int clip[4]{};               /* relative to the draw page, inclusive */
    PsxPresentationWidePrimitive wide{};
    uint64_t vkey[4]{};          /* model corner identity, 0 = unknown; the low 3 bits name its actor */
    uint64_t ckey = 0;           /* texture identity for everything else */
};

struct TkScreenEnv {             /* GPU state at the start of the list */
    int left = 0, top = 0, right = 511, bottom = 239, ofs_x = 0, ofs_y = 0;
    uint32_t e1 = 0, e2 = 0;
    bool mask_set = false, mask_check = false;
};

struct TkScreenListStats {
    uint32_t prims = 0, moved = 0, held_3d = 0;
    double area_3d = 0, held_area_3d = 0;
};

struct TkScreenListIo {
    void *user = nullptr;
    uint32_t (*word)(void *, uint32_t addr) = nullptr;
    int (*command_words)(uint8_t op) = nullptr;
    /* Sub-pixel position and depth of one packet corner; false = integer. */
    bool (*precise)(void *, uint32_t addr, uint32_t word, int x, int y, double *px, double *py, double *z) = nullptr;
    /* Model corner identities recorded when the packet was built. */
    const uint64_t *(*corners)(void *, uint32_t packet) = nullptr;
    bool (*skip)(void *, uint32_t packet, const uint32_t *words) = nullptr;
    void (*wide)(void *, uint32_t addr, const uint32_t *words, uint32_t count, PsxPresentationWidePrimitive *out) = nullptr;
};

inline uint64_t tk_screen_hash(uint64_t h, uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return h * 0xBF58476D1CE4E5B9ull ^ (h >> 29);
}

/* False when the list cannot be redrawn faithfully: broken links, or VRAM
 * transfers in the middle that a single texture snapshot cannot represent.
 * single: one DrawPrim packet, appended to out. */
inline bool tk_screen_list_decode(const TkScreenListIo &io, uint32_t head, const TkScreenEnv &env0,
                                  size_t limit, std::vector<TkScreenPrim> &out, bool single = false) {
    if (!single) out.clear();
    TkScreenEnv e = env0;
    const int ox = env0.left, oy = env0.top;
    uint32_t node = head & 0x1FFFFCu;
    for (unsigned guard = 0;; ++guard) {
        if (guard > 65536u) return false;
        const uint32_t tag = io.word(io.user, 0x80000000u | node);
        const uint32_t len = tag >> 24;
        const uint64_t *keys = nullptr;
        bool asked = false;
        for (uint32_t at = 0; at < len;) {
            const uint32_t addr = node + 4u + at * 4u;
            uint32_t w[16];
            w[0] = io.word(io.user, 0x80000000u | addr);
            const uint8_t op = static_cast<uint8_t>(w[0] >> 24);
            int count = io.command_words(op);
            if (op >= 0x40u && op <= 0x5Fu && (op & 8u)) return false;      /* polylines are not used in fights */
            if (count <= 0) { if (op == 0 || (op >= 0x03u && op <= 0x1Eu)) count = 1; else return false; }
            if (count > 12 || at + static_cast<uint32_t>(count) > len) return false;
            for (int i = 1; i < count; ++i) w[i] = io.word(io.user, 0x80000000u | (addr + 4u * i));
            at += static_cast<uint32_t>(count);

            if (op >= 0x80u && op <= 0xDFu) return false;
            switch (op) {
            case 0xE1: e.e1 = w[0] & 0x3FFFu; continue;
            case 0xE2: e.e2 = w[0] & 0xFFFFFu; continue;
            case 0xE3: e.left = w[0] & 1023u; e.top = (w[0] >> 10) & 511u; continue;
            case 0xE4: e.right = w[0] & 1023u; e.bottom = (w[0] >> 10) & 511u; continue;
            case 0xE5: e.ofs_x = static_cast<int32_t>(w[0] << 21) >> 21; e.ofs_y = static_cast<int32_t>(w[0] << 10) >> 21; continue;
            case 0xE6: e.mask_set = w[0] & 1u; e.mask_check = w[0] & 2u; continue;
            default: break;
            }
            const bool fill = op == 0x02u, poly = op >= 0x20u && op <= 0x3Fu, line = op >= 0x40u && op <= 0x5Fu, rect = op >= 0x60u && op <= 0x7Fu;
            if (!fill && !poly && !line && !rect) continue;
            if (out.size() >= limit) return false;

            TkScreenPrim p;
            p.op = op;
            p.clip[0] = e.left - ox; p.clip[1] = e.top - oy; p.clip[2] = e.right - ox; p.clip[3] = e.bottom - oy;
            p.window = e.e2;
            p.texpage = static_cast<uint16_t>(e.e1 & 0x1FFu);
            if (e.mask_set && !fill) p.flags |= PSX_PRESENTATION_MASK_SET;
            if (e.mask_check && !fill) p.flags |= PSX_PRESENTATION_MASK_CHECK;
            const uint32_t rgb0 = w[0] & 0xFFFFFFu;
            for (uint32_t &c : p.rgb) c = rgb0;
            uint64_t key = tk_screen_hash(op, count);
            if (fill || rect) {
                int x, y, wd, ht;
                p.n = 4; p.rect = true;
                if (fill) {
                    x = (w[1] & 0x3F0u) - ox; y = ((w[1] >> 16) & 511u) - oy;
                    wd = ((w[2] & 0x3FFu) + 15) & ~15; ht = (w[2] >> 16) & 511u;
                    p.clip[0] = x; p.clip[1] = y; p.clip[2] = x + wd - 1; p.clip[3] = y + ht - 1;
                } else {
                    const bool tex = op & 4u;
                    x = (static_cast<int32_t>(w[1] << 21) >> 21) + e.ofs_x - ox;
                    y = (static_cast<int32_t>(w[1] << 5) >> 21) + e.ofs_y - oy;
                    const unsigned size = (op >> 3) & 3u;
                    wd = ht = size == 1 ? 1 : size == 2 ? 8 : 16;
                    if (!size) { const uint32_t s = w[tex ? 3 : 2]; wd = s & 1023u; ht = (s >> 16) & 511u; }
                    if (tex) {
                        const int u = w[2] & 255u, v = (w[2] >> 8) & 255u;
                        p.u[0] = p.u[2] = u; p.u[1] = p.u[3] = u + wd;
                        p.v[0] = p.v[1] = v; p.v[2] = p.v[3] = v + ht;
                        p.clut_x = static_cast<uint16_t>(((w[2] >> 16) & 63u) * 16u); p.clut_y = static_cast<uint16_t>((w[2] >> 22) & 511u);
                        p.flags |= PSX_PRESENTATION_TEXTURED | ((op & 1u) ? PSX_PRESENTATION_RAW_TEXTURE : 0);
                    }
                    if (op & 2u) p.semi = static_cast<int16_t>((e.e1 >> 5) & 3u);
                }
                if (wd <= 0 || ht <= 0) continue;
                p.x[0] = p.x[2] = x; p.x[1] = p.x[3] = x + wd;
                p.y[0] = p.y[1] = y; p.y[2] = p.y[3] = y + ht;
            } else {
                const bool gouraud = op & 0x10u, tex = poly && (op & 4u);
                p.n = line ? 2 : (op & 8u) ? 4 : 3;
                const int stride = 1 + tex + gouraud;
                if (!asked) { asked = true; if (io.corners) keys = io.corners(io.user, node); }
                p.persp = poly;
                for (int c = 0; c < p.n; ++c) {
                    const int i = 1 + c * stride;
                    if (gouraud && c) p.rgb[c] = w[i - 1] & 0xFFFFFFu;
                    const int ix = static_cast<int32_t>(w[i] << 21) >> 21, iy = static_cast<int32_t>(w[i] << 5) >> 21;
                    double fx = ix, fy = iy, z = 0;
                    if (poly && io.precise && io.precise(io.user, addr + 4u * i, w[i], ix, iy, &fx, &fy, &z)) p.precise = true;
                    if (z <= 0) p.persp = false;
                    p.x[c] = fx + e.ofs_x - ox; p.y[c] = fy + e.ofs_y - oy; p.z[c] = z;
                    if (tex) { p.u[c] = w[i + 1] & 255u; p.v[c] = (w[i + 1] >> 8) & 255u; key = tk_screen_hash(key, w[i + 1] & (c < 2 ? ~0u : 0xFFFFu)); }
                    else key = tk_screen_hash(key, p.rgb[c]);
                    if (keys && c < 3) p.vkey[c] = keys[c];
                }
                uint32_t page = e.e1;
                if (tex) {
                    page = w[2 + stride] >> 16;
                    e.e1 = (e.e1 & ~0x1FFu) | (page & 0x1FFu);              /* a polygon's page latches */
                    p.texpage = static_cast<uint16_t>(page & 0x1FFu);
                    p.clut_x = static_cast<uint16_t>(((w[2] >> 16) & 63u) * 16u); p.clut_y = static_cast<uint16_t>((w[2] >> 22) & 511u);
                    p.flags |= PSX_PRESENTATION_TEXTURED | ((op & 1u) ? PSX_PRESENTATION_RAW_TEXTURE : 0);
                }
                if (op & 2u) p.semi = static_cast<int16_t>((page >> 5) & 3u);
                if ((e.e1 & 0x200u) && (gouraud || (tex && !(op & 1u)))) p.flags |= PSX_PRESENTATION_DITHER;
                if (io.skip && io.skip(io.user, node, w)) continue;
                /* The PS1 drops polygons whose edges are too long. */
                if (poly && !p.precise) {
                    double lx = p.x[0], hx = lx, ly = p.y[0], hy = ly;
                    for (int c = 1; c < p.n; ++c) { lx = std::fmin(lx, p.x[c]); hx = std::fmax(hx, p.x[c]); ly = std::fmin(ly, p.y[c]); hy = std::fmax(hy, p.y[c]); }
                    if (p.n == 3 && (hx - lx > 1023 || hy - ly > 511)) continue;
                }
            }
            p.ckey = key;
            if (io.wide) io.wide(io.user, addr, w, static_cast<uint32_t>(count), &p.wide);
            out.push_back(p);
        }
        if (single || (tag & 0x800000u)) return true;
        node = tag & 0x1FFFFCu;
        if (!node) return false;
    }
}

/* Remembers the last list's corners and pairs the next list with them. */
class TkScreenMotion {
public:
    void clear() { have_ = false; corner_.clear(); loose_.clear(); }

    /* prims are the newest list; fills moved/px/py/pz, then remembers it.
     * held: actors that stay where the newest list has them, one bit each. */
    TkScreenListStats pair(std::vector<TkScreenPrim> &prims, bool consecutive, uint32_t held = 0) {
        TkScreenListStats st;
        st.prims = static_cast<uint32_t>(prims.size());
        if (have_ && consecutive) for (TkScreenPrim &p : prims) { if (!p.vkey[0] || !(held >> (p.vkey[0] & 7u) & 1u)) find(p); tally(p, st); }
        corner_.clear(); loose_.clear();
        for (const TkScreenPrim &p : prims) {
            if (p.rect || p.n < 3) continue;
            if (p.n == 3 && p.vkey[0]) for (int c = 0; c < 3; ++c) {
                auto r = corner_.emplace(p.vkey[c], Corner{p.x[c], p.y[c], p.z[c], true});
                /* One corner at two places means the identity is shared: useless. */
                if (!r.second && (std::fabs(r.first->second.x - p.x[c]) > 1.5 || std::fabs(r.first->second.y - p.y[c]) > 1.5)) r.first->second.ok = false;
            }
            else {
                Loose l{};
                l.n = p.n;
                for (int c = 0; c < p.n; ++c) { l.x[c] = p.x[c]; l.y[c] = p.y[c]; l.z[c] = p.z[c]; }
                loose_[p.ckey].push_back(l);
            }
        }
        have_ = true;
        return st;
    }

private:
    static constexpr double kModelJump = 160.0, kLooseJump = 64.0;
    struct Corner { double x, y, z; bool ok; };
    struct Loose { double x[4], y[4], z[4]; uint8_t n; bool used; };
    std::unordered_map<uint64_t, Corner> corner_;
    std::unordered_map<uint64_t, std::vector<Loose>> loose_;
    bool have_ = false;

    void find(TkScreenPrim &p) {
        if (p.rect || p.n < 3) return;
        if (p.n == 3 && p.vkey[0]) {
            double dx = 0, dy = 0; int found = 0; bool hit[4]{};
            for (int c = 0; c < 3; ++c) {
                const auto it = corner_.find(p.vkey[c]);
                if (it == corner_.end() || !it->second.ok) continue;
                if (std::hypot(it->second.x - p.x[c], it->second.y - p.y[c]) > kModelJump) return;
                hit[c] = true; ++found;
                p.px[c] = it->second.x; p.py[c] = it->second.y; p.pz[c] = it->second.z;
                dx += p.px[c] - p.x[c]; dy += p.py[c] - p.y[c];
            }
            if (!found) return;
            /* A corner that was hidden last frame follows its neighbours. */
            for (int c = 0; c < 3; ++c) if (!hit[c]) { p.px[c] = p.x[c] + dx / found; p.py[c] = p.y[c] + dy / found; p.pz[c] = p.z[c]; }
            p.moved = true;
            return;
        }
        const auto it = loose_.find(p.ckey);
        if (it == loose_.end()) return;
        Loose *best = nullptr; double least = kLooseJump;
        for (Loose &l : it->second) {
            if (l.used || l.n != p.n) continue;
            double d = 0;
            for (int c = 0; c < p.n; ++c) d = std::fmax(d, std::hypot(l.x[c] - p.x[c], l.y[c] - p.y[c]));
            if (d <= least) { least = d; best = &l; }
        }
        if (!best) return;
        best->used = true; p.moved = true;
        for (int c = 0; c < p.n; ++c) { p.px[c] = best->x[c]; p.py[c] = best->y[c]; p.pz[c] = best->z[c]; }
    }

    static void tally(const TkScreenPrim &p, TkScreenListStats &st) {
        if (p.moved) ++st.moved;
        if (p.rect || p.n < 3 || !p.precise) return;
        double a = 0;
        for (int t = 0; t + 2 < p.n; ++t) a += std::fabs((p.x[t + 1] - p.x[t]) * (p.y[t + 2] - p.y[t]) - (p.x[t + 2] - p.x[t]) * (p.y[t + 1] - p.y[t])) * .5;
        a = std::fmin(a, 512.0 * 240.0);
        st.area_3d += a;
        if (!p.moved) { ++st.held_3d; st.held_area_3d += a; }
    }
};
#endif
