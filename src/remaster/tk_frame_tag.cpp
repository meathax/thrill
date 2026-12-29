#include "tk_frame_tag.h"
#include "../title/psx_title_gore.h"
#include "../title/tk_timeline.h"

#include <array>
#include <atomic>
#include <mutex>

namespace {
/* g_flip only gives numbers out. g_flight is the one of the last flip in this course of
 * things: a match that goes back in time takes it back too, and the list that then goes
 * out is that scene's. */
std::atomic<uint32_t> g_flip{0}, g_flight{0}, g_page[2];
std::atomic<int> g_next{-1};               /* page of the list not yet sent */
std::atomic<uint32_t> g_over{0}, g_under{0};          /* number of the pause's lists, and what they go over */
std::atomic<uint32_t> g_promised{0};                  /* given out for them before the first one */
std::atomic<int> g_cover{0};               /* 1: every picture is black. 2: those before list g_clear are */
std::atomic<uint32_t> g_clear{0};
std::atomic<int> g_leave{0};
struct { uint32_t from = 0, to = 0; float alpha = 0; } g_picture;           /* render thread */
struct Notes { uint32_t flip = 0; float light = 1; int n = 0; float box[TK_FRAME_LETTERS][4]; };
std::array<Notes, tktag::kRecent> g_notes; /* like tktag::Recent */
std::mutex g_notes_mu;                     /* covers it */
Notes &notes(uint32_t flip) {
    Notes &q = g_notes[flip % g_notes.size()];
    if (q.flip != flip) { q.flip = flip; q.light = 1; q.n = 0; }
    return q;
}
float light(uint32_t flip) { flip = tk_frame_base(flip); const Notes &q = g_notes[flip % g_notes.size()]; return flip && q.flip == flip ? q.light : 1.f; }
float share(float l) { return l >= .5f ? 1.f : l / .53f; }      /* kill moves hold .52 to .55 */

/* What stands at a tick: the numbers, and what is known under those four. */
struct Stand {
    int next; uint32_t flight, page[2], over, under, promised; int cover; uint32_t clear; int leave;
    struct Known { uint32_t flip; Notes notes; std::vector<std::pair<tktag::Ring *, std::shared_ptr<const void>>> frames; };
    std::vector<Known> known;
};
Stand keep() {
    Stand s{g_next.load(), g_flight.load(), {g_page[0].load(), g_page[1].load()}, g_over.load(), g_under.load(), g_promised.load(), g_cover.load(), g_clear.load(), g_leave.load(), {}};
    for (const uint32_t f : {s.flight, s.page[0], s.page[1], s.under}) {
        if (!f || std::any_of(s.known.begin(), s.known.end(), [&](const Stand::Known &k) { return k.flip == f; })) continue;
        Stand::Known k; k.flip = f;
        { std::lock_guard<std::mutex> l(g_notes_mu); k.notes = g_notes[f % g_notes.size()]; }
        std::lock_guard<std::mutex> l(tktag::Ring::mu());
        for (tktag::Ring *r : tktag::Ring::all()) if (auto p = r->keep(f)) k.frames.emplace_back(r, std::move(p));
        s.known.push_back(std::move(k));
    }
    return s;
}
void back(const Stand &s) {
    for (const Stand::Known &k : s.known) {
        { std::lock_guard<std::mutex> l(g_notes_mu); Notes &q = g_notes[k.flip % g_notes.size()]; if (k.notes.flip == k.flip) q = k.notes; else if (q.flip == k.flip) q = {}; }      /* what came after that tick comes again */
        std::lock_guard<std::mutex> l(tktag::Ring::mu());
        for (const auto &f : k.frames) if (const auto &all = tktag::Ring::all(); std::find(all.begin(), all.end(), f.first) != all.end()) f.first->back(k.flip, f.second);
    }
    g_next.store(s.next); g_flight.store(s.flight); g_over.store(s.over); g_under.store(s.under); g_promised.store(s.promised); g_cover.store(s.cover); g_clear.store(s.clear); g_leave.store(s.leave);
    for (int p = 0; p < 2; ++p) g_page[p].store(s.page[p]);
}
const tktime::Add<keep, back> g_kept("frame numbers", tk_frame_forget);
} // namespace

extern "C" {
void tk_frame_flip(int page) { g_flight.store(g_flip.fetch_add(1) + 1); g_promised.store(0); g_next.store(page & 1); }
void tk_frame_flip_over(void) {
    const uint32_t held = g_page[0].load();
    if (!held || held != g_over.load()) { const uint32_t mine = tk_frame_over(); g_promised.store(0); g_flight.store(mine); g_under.store(held); g_over.store(mine); }
    if (held) g_page[1].store(g_over.load());
    g_next.store(0);
}
uint32_t tk_frame_over(void) {
    if (const uint32_t o = g_over.load(); o && g_page[0].load() == o) return o;
    if (!g_promised.load()) g_promised.store(g_flip.fetch_add(1) + 1);
    return g_promised.load();
}
uint32_t tk_frame_base(uint32_t flip) { return flip && flip == g_over.load() ? g_under.load() : flip; }
void tk_frame_no_scene(uint32_t flip) {
    if (!(flip = tk_frame_base(flip))) return;
    std::lock_guard<std::mutex> l(tktag::Ring::mu());
    for (tktag::Ring *r : tktag::Ring::all()) if (r->scene) r->back(flip, nullptr);
}
void tk_frame_on_kick(void) { const int p = g_next.exchange(-1); if (p >= 0) g_page[p].store(g_flight.load()); }
uint32_t tk_frame_now(void) { return g_flight.load(); }
uint32_t tk_frame_newest(void) { return g_flip.load(); }
void tk_frame_forget(void) { g_page[0].store(0); g_page[1].store(0); }
unsigned psx_title_present_tag(int display_y) {
    const uint32_t tag = display_y == 0 || display_y == 256 ? g_page[display_y / 256].load() : 0;
    const int cover = g_cover.load();
    if (!cover) return tag;
    if (cover == 1 || !tag || (int32_t)(tag - g_clear.load()) < 0) return TK_FRAME_BLACK;
    g_cover.store(0);                      /* the display has turned to the first new page, and never goes back */
    return tag;
}
void tk_frame_cover(void) { g_cover.store(1); g_leave.store(0); }
void tk_frame_uncover(int at_once) {
    if (at_once) { g_cover.store(0); g_leave.store(0); }
    else if (g_cover.load() == 1) { g_clear.store(g_flight.load()); g_cover.store(2); }
}
int tk_frame_covered(void) { return g_cover.load() != 0; }
void tk_frame_leave(int on) { g_leave.store(on != 0); }
int tk_frame_leaving(void) { return g_leave.load(); }
void tk_frame_letter(float x0, float y0, float x1, float y1) {
    const uint32_t flip = g_flight.load();
    std::lock_guard<std::mutex> l(g_notes_mu);
    Notes &q = notes(flip);
    if (!flip || q.n == TK_FRAME_LETTERS) return;
    float *b = q.box[q.n++];
    b[0] = x0; b[1] = y0; b[2] = x1; b[3] = y1;
}
int tk_frame_letters(uint32_t flip, float (*box)[4]) {
    flip = tk_frame_base(flip);
    std::lock_guard<std::mutex> l(g_notes_mu);
    const Notes &q = g_notes[flip % g_notes.size()];
    if (!flip || q.flip != flip) return 0;
    for (int i = 0; i < q.n; ++i) for (int k = 0; k < 4; ++k) box[i][k] = q.box[i][k];
    return q.n;
}
void tk_frame_set_light(float x) {
    std::lock_guard<std::mutex> l(g_notes_mu);
    notes(g_flight.load()).light = x < 0 ? 0.f : x > 1 ? 1.f : x;
}
float tk_frame_light(uint32_t flip, float between) {
    std::lock_guard<std::mutex> l(g_notes_mu);
    if (between < 0) return light(flip);
    return light(g_picture.from) + (light(g_picture.to) - light(g_picture.from)) * g_picture.alpha;
}
float tk_frame_shown(uint32_t flip, float between) {
    std::lock_guard<std::mutex> l(g_notes_mu);
    if (between < 0) return share(light(flip));
    return share(light(g_picture.from)) + (share(light(g_picture.to)) - share(light(g_picture.from))) * g_picture.alpha;
}
void tk_frame_set_picture(uint32_t from, uint32_t to, float alpha) { g_picture.from = from; g_picture.to = to; g_picture.alpha = alpha; }
int tk_frame_picture(uint32_t *from, uint32_t *to, float *alpha) { *from = g_picture.from; *to = g_picture.to; *alpha = g_picture.alpha; return g_picture.from && g_picture.to; }
}
