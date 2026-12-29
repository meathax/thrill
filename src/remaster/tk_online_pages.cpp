#include "tk_online_pages.h"
#include "tk_page_parts.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace tkpages {
namespace {
constexpr Col kGood = hex(0xE9D9A8), kFair = hex(0xF2A03A), kPoor = hex(0xE02A18);
/* UTF-8 text cut into its letters. */
std::vector<std::string> letters(const std::string &s) { std::vector<std::string> o; for (size_t i = 0; i < s.size();) { size_t n = 1; while (i + n < s.size() && ((unsigned char)s[i + n] & 0xC0) == 0x80) ++n; o.push_back(s.substr(i, n)); i += n; } return o; }
float pulse(const Kit &k, double speed) { return .5f + .5f * (float)std::sin(k.now() * speed); }
/* Something is going on: bolts that take fire one after the other. */
void waiting(Kit &k, float cx, float cy, float size, int n, float alpha = 1) {
    for (int i = 0; i < n; ++i) { const float f = std::max(0.f, (float)std::sin(k.now() * 4.4 - i * .85)); Art a; a.heat = f; a.alpha = alpha; k.piece(P_bolt1, cx + ((float)i - (float)(n - 1) / 2) * size * 2.05f, cy, size * (1 + .25f * f), a); }
}
}

float ping(Kit &k, float x, float cy, int ms, float high, bool words, Side side, float alpha) {
    const int bars = ms < 0 ? 0 : ms <= 60 ? 4 : ms <= 110 ? 3 : ms <= 170 ? 2 : 1; const Col c = bars >= 3 ? kGood : bars == 2 ? kFair : kPoor;
    Type t; t.face = kStrong; t.cap = high * .66f; t.figures = true; t.col = hex(0xCFC6B7, alpha); t.shadow = 1; const std::string s = ms < 0 ? "" : std::to_string(ms) + " ms";
    const float bw = high * .24f, gap = high * .12f, w = 4 * bw + 3 * gap, all = w + (words && !s.empty() ? high * .4f + Kit::width(s, t) : 0); x -= side == kMiddle ? all / 2 : side == kRight ? all : 0;
    k.dark(x + all / 2, cy, all * 1.5f, high * 3, .5f * alpha);
    for (int i = 0; i < 4; ++i) { const float h = high * (.34f + .22f * (float)i); const Box b{x + (float)i * (bw + gap), cy + high / 2 - h, bw, h}; k.fill({b.x - 3, b.y - 3, b.w + 6, b.h + 6}, hex(0x000000, .75f * alpha), bw * .25f); if (i < bars) k.fill(b, fade(mix(c, hex(0xFFFFFF), .25f), alpha), fade(mix(c, hex(0x000000), .30f), alpha), bw * .2f); else k.fill(b, hex(0x4A4540, .8f * alpha), hex(0x2A2724, .8f * alpha), bw * .2f); }
    if (words && !s.empty()) k.text(x + w + high * .4f, cy + t.cap / 2, s, t);
    return all;
}

float tiles(Kit &k, float cx, float cy, const std::string &text, int length, int group, float size, int at, float alpha) {
    const auto l = letters(text); const float w = size * .86f, h = size * 1.12f, gap = size * .10f, space = size * .34f; const int parts = group > 0 ? (length - 1) / group : 0;
    const float all = (float)length * w + (float)(length - 1) * gap + (float)parts * space; float x = cx - all / 2;
    for (int i = 0; i < length; ++i) {
        if (group > 0 && i && i % group == 0) { k.fill({x - gap / 2 + space / 2 - size * .10f, cy - size * .035f, size * .20f, size * .07f}, hex(0xB9A88C, .8f * alpha), size * .02f); x += space; }
        const bool full = i < (int)l.size(), next = i == at; const Box b{x, cy - h / 2, w, h}; Plate p; p.cut = size * .10f; p.bevel = size * .055f; p.sunk = !full; p.bare = full ? .05f : .1f; p.rust = .55f; p.alpha = alpha; p.heat = next ? .45f + .4f * pulse(k, 4.2) : 0; k.plate(b, p);
        if (next) k.glow(b.cx(), b.cy(), w * 2.1f, h * 1.8f, hex(0xFF6A18, (.16f + .14f * pulse(k, 4.2)) * alpha));
        if (full) { k.fill({b.x + size * .07f, b.y + size * .07f, w - size * .14f, h - size * .14f}, hex(0x000000, .42f * alpha), hex(0x000000, .18f * alpha), size * .06f, size * .05f); Type t = title_type(size * .60f); t.col.a = alpha; t.halo = hex(0xFF6A18, .28f * alpha); k.text(b.cx(), b.cy() + t.cap / 2, l[(size_t)i], t, kMiddle, w - size * .16f); }
        x += w + gap;
    }
    return all;
}

void room(Kit &k, Motion &m, const Room &p, float dt) {
    start(k, m, p.sel); light(m, p.sel, dt); const float cx = k.W() / 2, seat = std::min(p.rows.size() > 3 ? 485.f : 560.f, (k.W() - 240) / 4 / 1.115f - 30), pitch = std::min(seat * 1.115f + 130, (k.W() - 130) / 4), cy = p.rows.size() > 3 ? 960.f : 1000.f;
    /* the code, which is all the others need */
    { Type t = note_type(40); t.col = kIvory; const float y = 470; if (p.match) k.text(cx, y + 38, p.code, title_type(96), kMiddle, k.W() - 400); else if (!p.code.empty()) { const int n = (int)letters(p.code).size(); tiles(k, cx, y, p.hidden ? std::string((size_t)n, '?') : p.code, n, n == 12 ? 4 : n > 4 ? (n + 1) / 2 : 0, 148); } else waiting(k, cx, y, 46, 5); k.dark(cx, 602, Kit::width(p.about, t) * 1.3f, 130, .7f); k.text(cx, 618, p.about, t, kMiddle, k.W() - 400); }
    for (int i = 0; i < 4; ++i) {
        const Seat &c = p.seats[(size_t)i]; const float x = cx + ((float)i - 1.5f) * pitch; float &r = m.ease[(size_t)i]; const bool here = c.state != Seat::Open, lit = c.state >= Seat::Ready; r = m.born == k.now() ? (lit ? 1.f : 0.f) : follow(r, lit ? 1.f : 0.f, dt, .09f);
        Art ch; ch.shadow = .5f; for (const float side : {-1.f, 1.f}) for (float y = cy - seat * .557f - 100; y > 640; y -= 230) k.piece(P_chain, x + side * seat * .40f, y, 230, ch);
        framed(k, {}, x, cy, seat, 1, 0, 1, .85f * r);
        if (r > .01f) k.glow(x, cy + seat * .10f, seat * 1.05f, seat * .95f, hex(0xFF5A10, .34f * r)); { Art e; e.shadow = here ? .9f : 0; e.heat = .26f * r; e.tint = here ? hex(0xFFFFFF) : hex(0x4A4A4A); e.alpha = here ? 1 : .5f; k.piece(P_skull, x, cy - seat * .03f, seat * .56f, e); }
        if (c.state == Seat::Coming) waiting(k, x, cy + seat * .36f, 34, 4);
        tag(k, x, cy - seat * .557f, "Player " + std::to_string(i + 1), 38, .7f * r, 1, seat - 80);
        const float y = cy + seat * .557f; Type t = entry_type(here ? r : 0, 56); if (!here) t = off_type(t); k.dark(x, y + 100, seat * 1.4f, 260, .8f);
        k.text(x, y + 104, !c.name.empty() ? c.name : here ? "Player " + std::to_string(i + 1) : "Open", t, kMiddle, pitch - 60);
        Type s = note_type(36); if (c.state == Seat::Ready) { s.face = kStrong; s.col = hex(0xFFC98A); } const std::string word = c.state == Seat::Ready ? "Ready" : c.state == Seat::Coming ? "Joining" : c.state == Seat::Choosing ? "Not ready" : "", all = c.note.empty() ? word : word.empty() ? c.note : c.note + "  \xC2\xB7  " + word;
        const bool bars = here && c.ping >= 0; const float tw = Kit::width(all, s), pw = bars ? 200.f : 0, x0 = x - (tw + (bars ? 36 + pw : 0)) / 2; if (here) { k.text(x0, y + 172, all, s, kLeft, pitch - 60); if (bars) ping(k, x0 + tw + 36, y + 159, c.ping, 40); }
    }
    const int n = (int)p.rows.size(); const float y0 = n > 3 ? 1480.f : n > 2 ? 1562.f : 1590.f, step = n > 3 ? 100.f : n > 2 ? 106.f : 128.f; const float w = std::min(1760.f, k.W() - 420), x = cx - w / 2;
    if (n) {
        k.dark(cx, y0 + step * (float)(n - 1) / 2, w * 1.5f, step * (float)n * 1.8f, .55f); m.pointer.to({x, y0 + step * (float)std::max(p.sel, 0) - 50, w, 100}, dt, p.sel >= 0); chosen(k, m.pointer, press(k, m));
        for (int i = 0; i < n; ++i) { const Row &r = p.rows[(size_t)i]; const float on = m.on[(size_t)std::min(i, 15)], y = y0 + step * (float)i; Type t = entry_type(on, 52); if (!r.enabled) t = off_type(t, on); if (r.value.empty()) { k.text(cx, y + 26, r.text, t, kMiddle, w - 160); continue; } k.text(x + 110, y + 26, r.text, t, kLeft, 700); chooser(k, x + w - 90, y, 860, r.value, on, r.left, r.right, i == p.sel ? push(k, m) : 0, r.enabled); }
    }
    if (!p.status.empty()) { Type t = note_type(40); t.col = p.good ? hex(0xFFD9A0) : kIvory; const float y = y0 + step * (float)n + (n > 2 ? 4.f : -14.f); k.dark(cx, y - 8, Kit::width(p.status, t) * 1.3f, 130, .7f); k.text(cx, y + 6, p.status, t, kMiddle, k.W() - 300); }
    sign(k, cx, kSignY, p.title, 0, gleam(k)); foot(k, p.hints);
}

void typing(Kit &k, Motion &m, const Typing &p, float dt) {
    start(k, m, p.board ? p.key : -1); light(m, p.board ? -1 : p.sel, dt); const float all = std::min(k.W() - 190, 3560.f), gap = 70, bw = p.list ? std::min(1840.f, (all - gap) * .54f) : std::min(2000.f, all), x0 = p.list ? k.W() / 2 - all / 2 : k.W() / 2 - bw / 2, bx = x0 + bw / 2, top = 440, high = 1420;
    panel(k, {x0, top, bw, high}); { Type t = label_type(1, 48); t.caps = true; t.track = .06f; k.text(bx, top + 118, p.head, t, kMiddle, bw - 300); }
    const int filled = (int)letters(p.text).size(); const float size = std::min(170.f, (bw - 260) / ((float)p.length * .96f + (p.group > 0 ? (float)((p.length - 1) / p.group) * .34f : 0))); tiles(k, bx, top + 262, p.text, p.length, p.group, size, filled < p.length ? filled : -1);
    { Type t = note_type(36); if (!p.wrong.empty()) t.col = hex(0xFF8A68); k.paragraph({x0 + 110, top + 384, bw - 220, 100}, p.wrong.empty() ? p.about : p.wrong, t, 54, kMiddle, 2); }
    /* the board: single letters are square keys, words take the room they need and share the last row */
    const int n = (int)p.keys.size(); int single = 0; while (single < n && letters(p.keys[(size_t)single]).size() == 1) ++single; const int rows_ = (single + p.columns - 1) / std::max(p.columns, 1), words = n - single; const float area = bw - 180, kw = std::min(186.f, area / (float)p.columns), kh = std::min(150.f, (high - 640 - (words ? 150.f : 0)) / (float)std::max(rows_, 1)), y0 = top + 560 + kh / 2;
    const auto at = [&](int i) { if (i < single) return Box{bx + ((float)(i % p.columns) - (float)(p.columns - 1) / 2) * kw - kw / 2 + 7, y0 + (float)(i / p.columns) * kh - kh / 2 + 7, kw - 14, kh - 14}; const float ww = (float)p.columns * kw / (float)words; return Box{bx - (float)p.columns * kw / 2 + (float)(i - single) * ww + 7, y0 + (float)rows_ * kh - kh / 2 + 21, ww - 14, 122}; };
    for (int i = 0; i < n; ++i) { Plate q; q.cut = 16; q.bevel = 7; q.bare = .02f; q.rust = .5f; q.shadow = .7f; const Box b = at(i); k.plate(b, q); k.fill({b.x + 9, b.y + 9, b.w - 18, b.h - 18}, hex(0x000000, .38f), hex(0x000000, .16f), 12, 6); }
    if (n && p.key >= 0 && p.key < n) { m.pointer.to(at(p.key), dt, p.board); const Pointer &q = m.pointer; if (q.seen > .01f) { const float in = press(k, m) * 5; Plate h; h.cut = 16; h.bevel = 8; h.bare = 0; h.rust = .4f; h.heat = .8f + .08f * pulse(k, 2.1) + .5f * press(k, m); h.alpha = q.seen; k.glow(q.at.cx(), q.at.cy() + q.at.h * .4f, q.at.w * 2.2f, q.at.h * 2.2f, hex(0xFF5A10, .22f * q.seen)); k.plate({q.at.x - 6 + in, q.at.y - 6 + in, q.at.w + 12 - 2 * in, q.at.h + 12 - 2 * in}, h); } }
    for (int i = 0; i < n; ++i) { const Box b = at(i); const bool on = p.board && i == p.key; Type t = i < single ? entry_type(on ? 1.f : 0.f, kh * .44f) : label_type(on ? 1.f : 0.f, 44); k.text(b.cx(), b.cy() + t.cap / 2, p.keys[(size_t)i], t, kMiddle, b.w - 30); }
    if (p.list) {
        const float x = x0 + bw + gap, w = all - bw - gap, lx = x + w / 2; panel(k, {x, top, w, high}); Type t = label_type(1, 48); t.caps = true; t.track = .06f; k.text(lx, top + 118, p.list_head, t, kMiddle, w - 300); rule(k, lx, top + 158, w - 200);
        const int f = (int)p.found.size(), show = 6; const float step = 176, ly = top + 280; const int first = std::clamp(p.sel - show + 2, 0, std::max(0, f - show));
        if (!f) { Type e = note_type(40); const auto lines = Kit::wrap(p.none, e, w - 260); k.paragraph({x + 130, top + 520, w - 260, 400}, p.none, e, 62, kMiddle); if (p.searching) waiting(k, lx, top + 560 + (float)lines.size() * 62 + 60, 40, 5); }
        if (!p.board && p.sel >= 0 && p.sel < f) { m.other.to({x + 50, ly + (float)(p.sel - first) * step - 72, w - 100, 144}, dt); chosen(k, m.other, press(k, m)); }
        for (int i = first; i < std::min(f, first + show); ++i) { const Found &g = p.found[(size_t)i]; const float y = ly + (float)(i - first) * step, on = m.on[(size_t)std::min(i, 15)]; Type e = entry_type(p.board ? 0 : on, 52), s = note_type(34); if (!g.open) e = off_type(e, on); k.text(x + 130, y - 4, g.name, e, kLeft, w - 620); k.text(x + 130, y + 45, g.what, s, kLeft, w - 620); Type c = value_type(on, 44); k.text(x + w - (g.ping < 0 ? 130 : 330), y + 22, std::to_string(g.players) + "/" + std::to_string(g.seats), c, kRight); if (g.ping >= 0) ping(k, x + w - 290, y, g.ping, 42); }
        scroll(k, {x + w - 40, ly - 60, 12, step * (float)show}, f > show ? (float)first / (float)f : 0, f > show ? (float)show / (float)f : 1);
    }
    sign(k, k.W() / 2, kSignY, p.title, 0, gleam(k)); foot(k, p.hints);
}

void link(Kit &k, const Link &p, float in) {
    if (in <= .003f) return; Type t = label_type(1, 46), s = note_type(36); t.col.a = s.col.a = in; const float w = std::max(Kit::width(p.text, t), Kit::width(p.sub, s)) + 240 + (p.busy ? 150.f : 0), h = p.sub.empty() ? 132.f : 188.f, cx = k.W() / 2, y = 330 - (1 - ease(in)) * 60; const Box b{cx - w / 2, y, w, h};
    Plate q; q.cut = 22; q.bevel = 10; q.bare = .02f; q.rust = .6f; q.heat = .75f * p.bad; q.alpha = in; k.dark(cx, y + h / 2, w * 1.4f, h * 2.4f, .6f * in); k.plate(b, q); k.fill({b.x + 14, b.y + 14, w - 28, h - 28}, hex(0x000000, .5f * in), hex(0x000000, .26f * in), 14, 8);
    const float tx = cx + (p.busy ? 75.f : 0); if (p.busy) waiting(k, b.x + 128, b.cy(), 26, 3, in); k.text(tx, b.y + (p.sub.empty() ? h / 2 + 23 : 82), p.text, t, kMiddle, k.W() - 400); if (!p.sub.empty()) k.text(tx, b.y + 144, p.sub, s, kMiddle, k.W() - 400);
}

void meter(Kit &k, const Meter &p, float right, float top) {
    char s[48]; std::snprintf(s, sizeof s, "Delay %d  \xC2\xB7  Back %d", p.delay, p.back); Type t = note_type(30); t.figures = true; const float w = Kit::width(s, t);
    k.dark(right - w / 2, top + 50, w * 1.6f, 200, .6f); ping(k, right, top + 22, p.ping, 38, true, kRight); k.text(right, top + 92, s, t, kRight);
}
} // namespace tkpages
