#include "tk_words_render.h"

#include <algorithm>
#include <atomic>
#include <cmath>

#include "../input/tk_input_router.h"
#include "../input/tk_prompt_layer.h"
#include "gpu_gl_renderer.h"
#include "tk_frame_tag.h"
#include "tk_front_live.h"
#include "tk_menu_live.h"
#include "tk_pack_files.h"
#include "tk_words_pages.h"

namespace tkwords {
namespace {
using namespace tkkit;
namespace pg = tkpages;

/* One of the announcer's words, with a clock of its own: the game's ticks 60 times a second at best. */
struct Said { bool on = false; double born = 0, gone = -1; int id = -1; };
struct State {
    double seen = 0; uint32_t vblank = 0; double now = 0, host = -1;
    Said round, begin, win; int win_fighter = 0; pg::Motion pause, cont, drill, wait; Shelf art{24};
    pg::Pause last_pause; int page = -1; double paused_at = 0, left_at = -1e9; bool paused = false;
    pg::End last_end; bool asked = false; double asked_at = 0, answered_at = -1e9;
    float demo = 0, out_pause = 9, out_end = 9; int total = 0; double hit_at = -1e9; bool loading = false;
    bool warmed = false;
};
State *g_s = nullptr;
State &st() { if (!g_s) g_s = new State; return *g_s; }
std::atomic<int> g_live{0};

Hint button(int seat, unsigned bits, std::string what) { char l[TK_PROMPT_LABEL] = ""; Hint h; h.cell = tk_prompt_layer_pad(seat, bits, l); h.label = l; h.what = std::move(what); return h; }
/* GAME PAUSED: Game Paused. The lettering has small capitals of its own. */
std::string proper(std::string s) {
    bool first = true; if (s == "CPU") return s;
    for (char &c : s) { const bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); if (letter) { if (first) c = (char)(c & ~32); else c = (char)(c | 32); first = false; } else if (c != '\'') first = true; }
    return s;
}
void token(std::vector<pg::Token> &o, int seat, uint16_t pads, int step, bool bad = false) {
    constexpr unsigned cross = TK_PS1_BIT_UP | TK_PS1_BIT_DOWN | TK_PS1_BIT_LEFT | TK_PS1_BIT_RIGHT; bool more = false;
    for (unsigned set : {pads & cross, pads & ~cross}) for (; set; set &= set - 1) {          /* the stick first, then every button by itself */
        const Hint h = button(seat, set & (~set + 1), ""); if (h.cell < 0 && h.label.empty()) continue;
        if (more) o.push_back({-1, "", "+", step, false}); o.push_back({h.cell, h.label, "", step, bad}); more = true;
    }
}
std::vector<pg::Token> tokens(const std::vector<Step> &steps, int seat) {
    static const char *const turn[] = {"", "Quarter Turn", "Half Turn", "Spin", "Right, Quarter Turn"};
    std::vector<pg::Token> o; int n = 0;
    for (const Step &s : steps) {
        if (s.held) { token(o, seat, s.held, n); if (s.press || s.sign) o.push_back({-1, "", "+", n, false}); }
        if (s.sign) o.push_back({-1, "", turn[std::clamp((int)s.sign, 0, 4)], n, false});
        if (s.keep) o.push_back({-1, "", "Hold", n, false});
        token(o, seat, s.press, n); ++n;
    }
    return o;
}
/* Its age now, for a drawing between two ticks of the game. */
void follow(Said &s, const Word &w, int id, double now, double behind) {
    if (w.on) {
        const double born = now - ((double)w.age + behind); if (!s.on || s.id != id || std::fabs(born - s.born) > .12) s.born = born;
        s.on = true; s.id = id; s.gone = -1;
    } else if (s.on) { s.on = false; s.gone = now - std::max((double)w.gone, 0.0); }
    if (!s.on && s.gone >= 0 && now - s.gone > .5) s.gone = -1;
}
bool shout(Kit &k, const Said &s, double now, pg::Shout p) {
    if (!s.on && s.gone < 0) return false;
    p.t = (float)((s.on ? now : s.gone) - s.born); p.gone = s.on ? -1 : (float)(now - s.gone); pg::shout(k, p); return true;
}

pg::Pause pause_of(const Pause &p, const tkentry::View &own) {
    static const char *const title[kPages] = {"Game Paused", "Quit the Match?", "", "", "Practice", "Your Fighter", "Opponent", "Move List", "Opponent Action", "Opponent Moves", "Display"};
    pg::Pause o; const int seat = std::max(p.port, 0); o.title = p.page >= 0 && p.page < kPages && *title[p.page] ? title[p.page] : proper(p.title); o.who = proper(p.who); o.sel = p.cursor; o.first = p.first; o.total = p.count;
    if (p.page == kUnplugged || p.page == kNoController) { o.title = "Game Paused"; o.text = proper(p.title); o.who.clear(); return o; }
    o.list = p.page == kMoves || p.page == kOpponentMoves;
    if (o.list) for (const Row &r : p.rows) o.moves.push_back({proper(r.text), tokens(r.steps, seat), r.learned});
    else tkentry::each((int)p.rows.size(), own, [&](int i) { if (own.line < 0 && i == (own.row >= 0 ? own.row : p.cursor)) o.sel = (int)o.rows.size(); pg::Row q; q.text = proper(p.rows[(size_t)i].text); o.rows.push_back(q); },
                       [&](int i) { if (i == own.line) o.sel = (int)o.rows.size(); pg::Row q; q.text = tkentry::name(own.lines[(size_t)i].id); o.rows.push_back(q); });
    o.above = p.first; o.below = std::max(0, p.count - p.first - (int)p.rows.size());
    o.hints = {button(seat, TK_PS1_BIT_UP | TK_PS1_BIT_DOWN, "Choose"), button(seat, TK_PS1_BIT_CROSS, "Confirm"),
               button(seat, TK_PS1_BIT_CIRCLE, p.page == kPaused || p.page == kOptions ? "Resume" : "Back")};
    return o;
}
/* What is to be seen at `now`, `behind` seconds after f; false: nothing. */
bool step(State &s, const Frame &w, double now, double behind, float dt, const tkentry::View &own) {
    follow(s.round, w.round, w.round.number, now, behind); follow(s.begin, w.begin, 0, now, behind); follow(s.win, w.win, w.win.seat, now, behind);
    if (w.win.on) s.win_fighter = w.win.fighter;
    if (w.pause.on) { if (!s.paused) { s.paused_at = now; s.page = -1; } if (s.page != w.pause.page) { s.pause = {}; s.page = w.pause.page; } s.paused = true; s.last_pause = pause_of(w.pause, own); }
    else if (s.paused) { s.paused = false; s.left_at = now; }
    if (w.cont.on) {
        if (!s.asked) { s.asked = true; s.asked_at = now; s.cont = {}; }
        pg::End e; e.head = "Game Over"; e.ask = w.cont.rematch ? "Rematch?" : "Continue?"; e.sel = w.cont.yes ? 0 : 1; e.seconds = w.cont.rematch || w.cont.seconds < 0 ? -1.f : std::clamp(w.cont.left - (float)behind, 0.f, 9.999f);
        e.hints = {button(w.cont.port, TK_PS1_BIT_LEFT | TK_PS1_BIT_RIGHT, "Choose"), button(w.cont.port, TK_PS1_BIT_CROSS, "Confirm")}; s.last_end = e;
    } else if (s.asked) { s.asked = false; s.answered_at = now; }
    s.demo = tkkit::follow(s.demo, w.demo.running ? w.demo.on ? 1.f : .25f : 0.f, dt, .10f);
    s.out_pause = s.paused ? 0.f : (float)(now - s.left_at) / .12f; s.out_end = s.asked ? 0.f : (float)(now - s.answered_at) / .15f;
    return s.round.on || s.round.gone >= 0 || s.begin.on || s.begin.gone >= 0 || s.win.on || s.win.gone >= 0 || s.out_pause < 1 || s.out_end < 1 || w.loading.on || w.practice.on || s.demo > .01f;
}
/* Fight-sprite PNGs are stored in 512x240 texels (aspect 5.6 / 9 on screen). */
pg::Pic chrome_pic(Kit &k, Shelf &art, const std::string &path) {
    if (path.empty()) return {};
    const auto &a = art.get(k, path);
    if (!a.tex || !a.h) return {};
    pg::Pic o; o.tex = a.tex; o.wide = ((float)a.w / (float)a.h) * (5.6f / 9.f); o.seen = 1.f;
    return o;
}
void warm_chrome(Kit &k, State &s) {
    if (s.warmed) return;
    bool all = true;
    for (int i = 0; i < tkpack::kWordCount; ++i) { const std::string p = tkpack::word((tkpack::Word)i); if (!p.empty()) all &= s.art.get(k, p).tex != 0; }
    for (int d = 0; d < 10; ++d) { const std::string p = tkpack::digit(d); if (!p.empty()) all &= s.art.get(k, p).tex != 0; }
    if (all) s.warmed = true;
}
/* Between begin() and end(). */
void put(Kit &k, State &s, const Frame &w, double now, float dt, float shown, float front) {
    const float W = k.W();
    if (w.loading.on) {
        if (!s.loading) { s.wait = {}; s.loading = true; }
        pg::Wait p; p.head = w.loading.next ? "Next Match" : "Loading"; p.progress = w.loading.done; const auto &a = s.art.get(k, w.loading.next ? tkpack::file(0x95cb764e, 0) : tkpack::file(0xb0ef757a, 0));
        if (a.tex) { p.art.tex = a.tex; p.art_wide = (float)a.w / (float)a.h; } pg::wait(k, s.wait, p, dt); return;
    }
    s.loading = false; const bool pausing = s.out_pause < 1, asking = s.out_end < 1;
    warm_chrome(k, s);
    k.push(0, 0, 1, 0, 0, shown);
    if (w.practice.on && w.practice.display > 0) {
        const Practice &p = w.practice; pg::Drill o; o.keys = p.display == 2; o.stats = true; o.move = proper(p.name); o.learned = p.learned; o.want = tokens(p.steps, p.port);
        o.done = p.of > 0 && !p.steps.empty() ? (int)std::floor((float)p.done * (float)p.steps.size() / (float)p.of + .01f) : 0;
        for (size_t i = 0; i < p.inputs.size(); ++i) token(o.had, p.port, p.inputs[i], (int)i, (int)i == p.mark && !p.dark);
        o.hits = p.hits; o.damage = p.damage; o.total = p.total; if (p.done > s.total) s.hit_at = now; s.total = p.done; o.flash = std::max(0.f, 1 - (float)(now - s.hit_at) / .3f) * .8f;
        o.left = std::max(70.f, (w.ox + (18.f - w.side) * w.kx) * W); o.right = W - o.left; pg::drill(k, s.drill, o, dt);
    }
    if (!asking) {
        const int rnum = std::clamp(s.round.id, 1, 9);
        pg::Shout r; r.word = "Round " + std::to_string(rnum); r.art = chrome_pic(k, s.art, tkpack::word(tkpack::kWordRound)); r.art2 = chrome_pic(k, s.art, tkpack::digit(rnum)); shout(k, s.round, now, r);
        pg::Shout b; b.word = "Begin"; b.art = chrome_pic(k, s.art, tkpack::word(tkpack::kWordBegin)); b.hot = true; b.cap = 290; shout(k, s.begin, now, b);
        pg::Shout z; z.word = "Win"; z.art = chrome_pic(k, s.art, tkpack::word(tkpack::kWordWin)); z.gold = true; z.cap = 330; z.sub = tkfront::fighter_name(s.win_fighter); shout(k, s.win, now, z);
    }
    if (s.demo > .01f) {
        const pg::Pic dpic = chrome_pic(k, s.art, tkpack::word(tkpack::kWordDemo));
        if (dpic.tex) {
            const float dh = 124.f, dw = dh * dpic.wide; k.dark(W / 2, 2036, dw * 1.55f, dh * 2.1f, .70f * s.demo);
            Photo pf; pf.alpha = s.demo * dpic.seen; k.picture(dpic.tex, {W / 2 - dw * .5f, 2036 - dh * .5f, dw, dh}, dpic.uv, pf);
        } else { Type q = title_type(64); q.col.a = s.demo; k.dark(W / 2, 2040, 700, 260, .7f * s.demo); k.text(W / 2, 2062, "Demo", q, kMiddle); }
    }
    k.pop();
    if (pausing && front > 0) pg::pause(k, s.pause, s.last_pause, dt, front * (s.paused ? std::min(1.f, (float)(now - s.paused_at) / .20f) : 1 - s.out_pause));
    if (asking) {
        pg::End e = s.last_end;
        e.head_art = chrome_pic(k, s.art, tkpack::word(tkpack::kWordGameOver));
        e.ask_art = chrome_pic(k, s.art, tkpack::word(e.seconds < 0 ? tkpack::kWordRematch : tkpack::kWordContinue));
        if (e.seconds >= 0) e.digit_art = chrome_pic(k, s.art, tkpack::digit(std::clamp((int)std::floor(e.seconds), 0, 9)));
        e.yes_art = chrome_pic(k, s.art, tkpack::word(tkpack::kWordYes));
        e.no_art = chrome_pic(k, s.art, tkpack::word(tkpack::kWordNo));
        pg::end(k, s.cont, e, dt, s.asked ? std::min(1.f, (float)(now - s.asked_at) / .35f) : 1 - s.out_end);
    }
}
} // namespace

bool live() { return g_live.load() != 0; }

bool paint(Kit &k, const Target &t, const Frame *f, double behind, float shown, const tkentry::View &own, float front) {
    static const Frame nothing; const Frame &w = f ? *f : nothing; State &s = st(); const float dt = s.host < 0 ? 0.f : (float)std::clamp(t.now - s.host, 0.0, .1); s.host = t.now;
    const bool on = step(s, w, t.now, behind, dt, own); g_live.store(on); if (!on || !k.begin(t)) return false;
    put(k, s, w, t.now, dt, w.loading.on ? 1.f : shown, front); k.end(); return true;
}
std::vector<Kit::Line> rehearse(const Frame &f, int w, int h, const tkentry::View &own) {
    State s; Kit k; k.rehearse(w, h); k.at(10); step(s, f, 9, 0, 0, own); if (step(s, f, 10, 0, 0, own)) put(k, s, f, 10, 1, 1, 1); return k.lines();
}

void draw(const PsxTitleScreenDraw &d) {
    Kit &k = kit(); if (!k.open(d.proc)) return;
    tk_words_set_ready(1); if (!tk_words_forged() || d.w < 16 || d.h < 16) return;
    State &s = st(); uint32_t from = 0, to = 0; float mix_ = 0; std::shared_ptr<const Frame> f;
    if (d.between >= 0) { if (tk_frame_picture(&from, &to, &mix_)) { f = frame(to); if (!f) f = frame(from); } } else f = frame(d.tag);
    const uint32_t v = tkmenu::state().vblank; if (v != s.vblank) { s.vblank = v; s.seen = d.now; }
    const double behind = f ? std::clamp((double)(int32_t)(v - f->vblank) / 60.0 + std::min(d.now - s.seen, 1 / 60.0), 0.0, .2) : 0;
    Target t; t.x = d.x; t.y = d.y; t.w = d.w; t.h = d.h; t.bind = d.bind_window; t.proc = d.proc; t.now = d.now; t.bright = gl_renderer_get_post_brightness(); t.gamma = gl_renderer_get_post_gamma();
    paint(k, t, f.get(), behind, f ? tk_frame_shown(d.tag, d.between) : 1.f, f && f->pause.on ? tkentry::view(f->pause) : tkentry::View{}, 1 - tkentry::covered());
}

void release(bool lost) {
    tk_words_set_ready(0); g_live.store(0); if (!g_s) return;
    g_s->art.release(kit(), lost); delete g_s; g_s = nullptr;
}
} // namespace tkwords
