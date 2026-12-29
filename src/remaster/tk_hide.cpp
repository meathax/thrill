#include "tk_hide.h"

#include <algorithm>
#include <array>
#include <memory>
#include <mutex>
#include <vector>

#include "gpu_hd_textures.h"

namespace tkhide {
namespace {
struct Part { std::vector<Rect> r; int palette = 0; bool behind = false; unsigned since = 0; };
/* A table that went out is never changed and never freed: the renderer reads it whenever it
 * likes. The same contents always are the same table, so there are only as many as there are
 * different sets of things to hide. */
struct Table { std::vector<std::array<short, 4>> r; GpuHdHiddenRects t = {}; };

std::mutex g_mu;
std::array<Part, kEverybody> g_part;
std::vector<std::unique_ptr<Table>> g_kept;
const Table *g_out = nullptr;
unsigned g_turn = 0;

bool inside(const std::array<short, 4> &a, const std::array<short, 4> &b) { return a[0] >= b[0] && a[1] >= b[1] && a[0] + a[2] <= b[0] + b[2] && a[1] + a[3] <= b[1] + b[3]; }

void publish() {
    const Part *lead = nullptr;
    for (const Part &p : g_part) if (!p.r.empty() && (!lead || p.since > lead->since)) lead = &p;
    const Table *next = nullptr;
    if (lead) {
        std::vector<std::array<short, 4>> all;
        for (const Part &p : g_part) if (p.palette == lead->palette && p.behind == lead->behind) for (const Rect &r : p.r) {
            const std::array<short, 4> q = {r.x, r.y, r.w, r.h};
            if (std::none_of(all.begin(), all.end(), [&](const auto &o) { return inside(q, o); })) all.push_back(q);
        }
        for (const auto &k : g_kept) if (k->t.palette == lead->palette && (k->t.behind != 0) == lead->behind && k->r == all) { next = k.get(); break; }
        if (!next) {
            auto t = std::make_unique<Table>();
            t->r = std::move(all);
            t->t = {(int)t->r.size(), reinterpret_cast<const short (*)[4]>(t->r.data()), lead->palette, lead->behind};
            next = t.get();
            g_kept.push_back(std::move(t));
        }
    }
    if (next == g_out) return;
    g_out = next;
    gpu_hd_textures_set_hidden(next ? &next->t : nullptr);
}
} // namespace

void set(Who who, const Rect *r, int n, int palette, bool behind) {
    if (who < 0 || who >= kEverybody || n < 0 || (n && !r)) return;
    std::lock_guard<std::mutex> l(g_mu);
    Part &p = g_part[(size_t)who];
    const auto same = [](const Rect &a, const Rect &b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; };
    if ((size_t)n == p.r.size() && (!n || (p.palette == palette && p.behind == behind && std::equal(r, r + n, p.r.begin(), same)))) return;
    if (p.r.empty()) p.since = ++g_turn;
    p.r.assign(r, r + n); p.palette = palette; p.behind = behind;
    publish();
}

bool hidden(const Rect &r) {
    std::lock_guard<std::mutex> l(g_mu);
    const std::array<short, 4> q = {r.x, r.y, r.w, r.h};
    return g_out && std::any_of(g_out->r.begin(), g_out->r.end(), [&](const auto &o) { return inside(q, o); });
}
} // namespace tkhide
