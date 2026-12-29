#include "tk_timeline.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace tktime {
namespace {
struct Bytes { const char *name; uint8_t *at; size_t size; };
struct Calls { const char *name; void (*back)(); void (*cut)(); };
struct Tick { bool held = false; uint32_t tick = 0; std::vector<Kept> kept; std::vector<uint8_t> bytes; };
struct State {
    std::vector<Bytes> bytes; std::vector<Calls> calls;
    std::array<Tick, kTicks> at;
    TkTimelineStatus s = {};
};
State &state() { static State s; return s; }

void saved(uint32_t tick) {
    State &g = state(); Tick &t = g.at[tick % kTicks];
    t.held = true; t.tick = tick; t.kept.clear();
    for (const Layer &l : layers()) t.kept.push_back(l.keep());
    size_t all = 0; for (const Bytes &b : g.bytes) all += b.size;
    t.bytes.resize(all); uint8_t *to = t.bytes.data();
    for (const Bytes &b : g.bytes) { std::memcpy(to, b.at, b.size); to += b.size; }
    ++g.s.saved; g.s.newest = tick;
}
void dropped_after(uint32_t tick) {
    for (Tick &t : state().at) if (t.held && (int32_t)(t.tick - tick) > 0) { t.held = false; t.kept.clear(); }
    ++state().s.dropped;
}
void cut() {
    for (const Layer &l : layers()) if (l.cut) l.cut();
    for (const Calls &c : state().calls) if (c.cut) c.cut();
}
void loaded(uint32_t tick) {
    State &g = state(); const Tick &t = g.at[tick % kTicks];
    ++g.s.loaded;
    if (g.s.newest - tick < kTicks) g.s.went_back_most = std::max(g.s.went_back_most, g.s.newest - tick);
    size_t all = 0; for (const Bytes &b : g.bytes) all += b.size;
    if (!t.held || t.tick != tick || t.kept.size() != layers().size() || t.bytes.size() != all) {        /* nobody knows what was there: like a cut */
        ++g.s.cuts; cut();
        return;
    }
    for (size_t i = 0; i < t.kept.size(); ++i) layers()[i].back(t.kept[i].get());
    const uint8_t *from = t.bytes.data();
    for (const Bytes &b : g.bytes) { std::memcpy(b.at, from, b.size); from += b.size; }
    for (const Calls &c : g.calls) if (c.back) c.back();
}
} // namespace
} // namespace tktime

extern "C" {
void tk_timeline_add_bytes(const char *name, void *at, size_t size) { tktime::state().bytes.push_back({name, static_cast<uint8_t *>(at), size}); }
void tk_timeline_add_calls(const char *name, void (*back)(void), void (*cut)(void)) { tktime::state().calls.push_back({name, back, cut}); }
void tk_timeline_forget(void) { for (auto &t : tktime::state().at) t = {}; }
void tk_timeline_cut(void) { tk_timeline_forget(); ++tktime::state().s.states; tktime::cut(); }
void tk_timeline_saved(uint32_t tick) { tktime::saved(tick); }
void tk_timeline_dropped_after(uint32_t tick) { tktime::dropped_after(tick); }
void tk_timeline_loaded(uint32_t tick) { tktime::loaded(tick); }
void tk_timeline_status(TkTimelineStatus *out) {
    if (!out) return;
    tktime::State &g = tktime::state();
    *out = g.s; out->layers = (int)(tktime::layers().size() + g.bytes.size() + g.calls.size());
    out->held = (int)std::count_if(g.at.begin(), g.at.end(), [](const auto &t) { return t.held; });
}
}

#if defined(PSX_HAS_GAME_DISPATCH)
#include <cstdio>
#include "mod_plugins.h"
#include "psx_title_rollback.h"
static const PsxTitleRollback k_table = {tk_timeline_saved, tk_timeline_dropped_after, tk_timeline_loaded};
/* "off": the layers are not told, to see whether a fault is theirs. */
static int command(const char *args, char *reply, int cap) {
    if (args && !std::strcmp(args, "off")) { psx_title_rollback_set(nullptr); tk_timeline_forget(); }
    else if (args && !std::strcmp(args, "on")) psx_title_rollback_set(&k_table);
    TkTimelineStatus s; tk_timeline_status(&s);
    return std::snprintf(reply, (size_t)std::max(cap, 0), "tick %u settled %u saved %u dropped %u loaded %u cuts %u states %u longest %u layers %d held %d", psx_title_tick(), psx_title_settled_tick(), s.saved, s.dropped, s.loaded, s.cuts, s.states, s.went_back_most, s.layers, s.held);
}
PSX_MOD_CONSTRUCTOR(tk_register_timeline) {
    psx_title_rollback_set(&k_table);
    (void)psx_mod_register_command("tk_timeline", command);
}
#endif
