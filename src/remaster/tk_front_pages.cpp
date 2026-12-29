#include "tk_page_parts.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace tkpages {
void framed(Kit &k, Pic p, float cx, float cy, float s, float light_, float grey, float alpha, float heat) {
    if (s < 420) { const float u = p.uv[0], v = p.uv[1], w = p.uv[2] - u, h = p.uv[3] - v; p.uv[0] = u + w * .13f; p.uv[2] = u + w * .87f; p.uv[1] = v + h * .03f; p.uv[3] = v + h * .77f; }   /* the head; the name under it stands beside it already */
    const Box b{cx - s / 2, cy - s / 2, s, s}; k.fill({b.x - 26, b.y - 26, s + 52, s + 52}, hex(0x000000, .75f * alpha), hex(0x000000, .75f * alpha), 20, 30);
    k.fill(b, hex(0x0B0A0B, alpha), hex(0x141012, alpha));
    if (p.tex) { Photo f; f.light = light_; f.grey = grey; f.alpha = alpha * p.seen; f.edge = s * .05f; k.picture(p.tex, b, p.uv, f); }
    if (heat > .01f) { k.glow(cx, cy + s * .5f, s * 1.5f, s * .7f, hex(0xFF5A10, .26f * heat * alpha)); }
    Art a; a.alpha = alpha; a.heat = heat; a.shadow = .8f; k.piece(P_card, cx, cy, s * 1.115f, a);
}

void list(Kit &k, Motion &m, const List &p, float dt) {
    const int n = (int)p.rows.size(); const float cx = k.W() / 2; start(k, m, p.sel); light(m, p.sel, dt);
    bool sub = false; for (const Row &r : p.rows) sub |= !r.sub.empty();
    const float top = 420, end = p.note.empty() && p.by.empty() ? 1870.f : 1640.f, pitch = std::min(sub ? 300.f : p.values ? 190.f : 186.f, (end - top) / (float)std::max(n, 1)), mid = std::min(kMid, (top + end) / 2 + 20);
    const float y0 = mid - (float)(n - 1) * pitch / 2, high = pitch * (sub ? .84f : .82f), cap = std::min(p.values ? 54.f : 70.f, pitch * (sub ? .36f : .38f));
    const float w = std::min(p.values ? 2120.f : sub ? 1840.f : 1420.f, k.W() - 420), x = cx - w / 2;
    if (p.values) panel(k, {x, y0 - pitch / 2 - 52, w, (float)n * pitch + 104}); else k.dark(cx, mid, w * 1.7f, (float)n * pitch * 1.5f, .55f);
    const float in = p.values ? 40.f : 0; const bool any = p.sel >= 0 && p.sel < n;
    m.pointer.to({x + in, y0 + pitch * (float)std::max(p.sel, 0) - high / 2, w - 2 * in, high}, dt, any); chosen(k, m.pointer, press(k, m));
    for (int i = 0; i < n; ++i) {
        const Row &r = p.rows[(size_t)i]; const float y = y0 + pitch * (float)i, on = m.on[(size_t)std::min(i, 15)]; Type t = entry_type(on, cap); if (!r.enabled) t = off_type(t, on);
        if (!p.values) {
            k.text(cx, y + cap / 2 - (r.sub.empty() ? 0 : pitch * .13f), r.text, t, kMiddle, w - 160);
            if (!r.sub.empty()) { Type s = note_type(36); s.col = mix(s.col, hex(0xFFE9CC), on); k.text(cx, y + pitch * .235f + 18, r.sub, s, kMiddle, w - 160); }
            continue;
        }
        const float right = x + w - 110; k.text(x + 130, y + cap / 2, r.text, t, kLeft, r.level >= 0 ? 820.f : 1000.f);
        if (r.level >= 0) { slider(k, {right - 980, y - 24, 790, 48}, r.level, on, (float)i, r.enabled); k.text(right, y + 22, r.value + r.unit, value_type(on), kRight, 170); }
        else if (r.on >= 0) { const size_t ei = (size_t)std::min(i, 15); m.ease[ei] = m.born == k.now() ? (float)r.on : follow(m.ease[ei], (float)r.on, dt, .05f); toggle(k, right, y, m.ease[ei], on, r.enabled); k.text(right - 170, y + 22, r.value, value_type(on), kRight); }
        else chooser(k, right, y, 1000, r.value, on, r.left, r.right, i == p.sel ? push(k, m) : 0, r.enabled);
    }
    const float under = y0 + pitch * ((float)n - .5f) + 110;
    if (!p.note.empty()) k.paragraph({cx - 900, under, 1800, 200}, p.note, note_type(36), 58, kMiddle, 3);
    if (!p.by.empty()) { const float h = 236, lw = p.logo.tex ? h * p.logo.wide : 0; Type t = note_type(38); const float tw = Kit::width(p.by, t), x1 = cx - (tw + 40 + lw) / 2; k.text(x1, under + h / 2 + 10, p.by, t); if (p.logo.tex) { const float x2 = x1 + tw + 40; Photo f; f.tint = hex(0x000000); f.alpha = .6f * p.logo.seen; k.dark(x2 + lw / 2, under + h * .55f, lw * 1.5f, h * 1.6f, .72f); k.picture(p.logo.tex, {x2 + 5, under + 7, lw, h}, p.logo.uv, f); f = {}; f.alpha = p.logo.seen; f.light = .92f; k.picture(p.logo.tex, {x2, under, lw, h}, p.logo.uv, f); } }
    sign(k, cx, kSignY, p.title, 0, gleam(k)); foot(k, p.hints);
}

void modes(Kit &k, Motion &m, const Modes &p, float dt) {
    const int n = (int)p.names.size(); const float cx = k.W() / 2, yc = 1560; start(k, m, p.sel); if (!n) return;
    if (p.logo.tex) { const float w = std::min(2700.f, k.W() - 260), h = w / p.logo_wide; Photo f; f.premultiplied = false; k.dark(cx, 130 + h / 2, w * 1.1f, h * 1.25f, .45f); k.picture(p.logo.tex, {cx - w / 2, 130, w, h}, p.logo.uv, f); }
    float d = std::remainder((float)p.sel - m.wheel, (float)n); m.wheel = follow(m.wheel, m.wheel + d, dt, .085f);
    k.dark(cx, yc, 2300, 1050, .86f); k.glow(cx, yc + 20, 1900, 420, hex(0xFF5208, .20f));
    std::vector<std::pair<float, int>> o; for (int i = 0; i < n; ++i) o.push_back({std::remainder((float)i - m.wheel, (float)n), i});
    std::sort(o.begin(), o.end(), [](auto a, auto b) { return std::fabs(a.first) > std::fabs(b.first); });
    for (const auto &[at, i] : o) {
        const float a = std::fabs(at), near_ = std::clamp(1 - a, 0.f, 1.f), cap = 56 + 84 * near_ * near_ * (3 - 2 * near_) - 10 * std::clamp(a - 1, 0.f, 1.f), y = yc + (at < 0 ? -1.f : 1.f) * (a <= 1 ? 178 * a : 178 + 122 * (a - 1)), alpha = a > 2.2f ? std::clamp(1 - (a - 2.2f) / .3f, 0.f, 1.f) * .84f : a > 1 ? .97f - .13f * (a - 1) : 1;
        Type t = title_type(cap); t.col.a = alpha;
        if (near_ > .5f) { t.ink = kHot; t.heat = .80f + .06f * std::sin((float)k.now() * 2.1f) + .5f * press(k, m); t.halo = hex(0xFF5A10, (.55f + .3f * press(k, m)) * (near_ * 2 - 1)); } else t.col = hex(0xC9C4BC, alpha);
        k.text(cx, y + cap / 2, p.names[(size_t)i], t, kMiddle);
    }
    const int sel = std::clamp(p.sel, 0, n - 1);
    const float half = Kit::width(p.names[(size_t)sel], title_type(140)) / 2 + 150, h = 176; Art a; a.heat = .25f; a.shadow = 1; k.piece(P_hook, cx - half - 20, yc + 6, h, a); a.mirror = true; k.piece(P_hook, cx + half + 20, yc + 6, h, a);
    if (!p.small.empty()) { Type t = hint_type(30); t.caps = false; t.track = .03f; t.col = hex(0xF1E6D2); const float w = Kit::width(p.small, t) + 90; k.fill({cx - w / 2, 2071, w, 62}, hex(0x000000, .80f), hex(0x000000, .80f), 31, 16); k.text(cx, 2102 + 15, p.small, t, kMiddle); }
    foot(k, p.hints);
}

void cards(Kit &k, Motion &m, const Cards &p, float dt) {
    const int n = (int)p.cards.size(); start(k, m, -1); if (!n) return;
    const float cx = k.W() / 2, pitch = std::min((k.W() - 150) / (float)std::max(n, 2), n <= 2 ? 1150.f : 925.f), s = std::min(n <= 2 ? 900.f : 780.f, pitch - 128), cy = 1066;
    for (int i = 0; i < n; ++i) {
        const Card &c = p.cards[(size_t)i]; const float x = cx + ((float)i - (float)(n - 1) / 2) * pitch; const size_t mi = (size_t)std::min(i, 15); float &on = m.on[mi], &r = m.ease[mi];
        const bool live = c.state != Card::Empty && c.state != Card::Join; on = follow(on, live ? 1.f : 0.f, dt, .09f); r = follow(r, c.state == Card::Ready ? 1.f : 0.f, dt, .08f);
        Art ch; ch.shadow = .5f; for (const float side : {-1.f, 1.f}) for (float y = cy - s * .557f - 100; y > -120; y -= 230) k.piece(P_chain, x + side * s * .40f, y, 230, ch);
        framed(k, live ? c.face : Pic{}, x, cy, s, 1.f + .9f * c.flash + (c.state == Card::Choosing ? .12f : 0), c.state == Card::Cpu ? .25f : 0, 1, .85f * r);
        if (!live) { k.fill({x - s / 2, cy - s / 2, s, s}, hex(0x000000, .35f), hex(0x000000, .15f)); Art e; e.alpha = .30f; e.shadow = 0; e.tint = hex(0x555555); k.piece(P_skull, x, cy - s * .04f, s * .42f, e); }
        tag(k, x, cy - s * .557f, c.who, 38, .7f * r, 1, s - 120);
        if (!c.note.empty()) { k.fill({x - s / 2, cy - s / 2, s, s}, hex(0x000000, .45f), hex(0x000000, .45f)); Type q = entry_type(1, 64); q.halo = hex(0xFF3A10, .55f); const float nh = 170; Plate g; g.cut = 14; g.bevel = 9; g.bare = 0; g.rust = .5f; g.heat = .9f; k.plate({x - s / 2 - 20, cy - nh / 2, s + 40, nh}, g); k.text(x, cy + 32, c.note, q, kMiddle, s - 90); }
        const float below = cy + s * .557f;
        if (c.state == Card::Join) hints(k, x, cy + s * .34f, {c.join}, 84, kMiddle, .75f + .25f * std::sin((float)k.now() * 4), 1);
        if (c.state == Card::Choosing) {
            const float pu = push(k, m); Art a; a.heat = .45f; const float ah = 96; k.piece(P_arrow, x + s * .557f + 6 + std::max(pu, 0.f) * 18, cy, ah, a); a.mirror = true; k.piece(P_arrow, x - s * .557f - 6 + std::min(pu, 0.f) * 18, cy, ah, a);
        }
        if (live && c.variations > 1) {
            const float g = 62; for (int v = 0; v < c.variations; ++v) { Art b; const bool h = v == c.variation; b.heat = h ? .75f : 0; b.tint = hex(h ? 0xFFFFFF : 0x8A8A8A); b.shadow = .9f; const float bx = x + ((float)v - (float)(c.variations - 1) / 2) * g; if (h) k.glow(bx, below + 64, 150, 150, hex(0xFF6A18, .4f)); k.piece(P_bolt1, bx, below + 64, h ? 50.f : 38.f, b); }
        }
        if (c.state == Card::Ready) { Type t = title_type(70); t.ink = kHot; t.halo = hex(0xFF5A10, .5f * r); t.col.a = r; k.text(x, below + 188, "Ready", t, kMiddle); }
    }
    if (p.title_art.tex) {
        const float cap = 128.f, mh = 210.f, mw = std::min(mh * p.title_art.wide, k.W() - 480.f), w = std::max(cap * 11.4f, mw + cap * 3.2f), h = cap * 2.15f, cy = kSignY;
        Art c; c.shadow = .5f; for (const float s_ : {-1.f, 1.f}) for (float y = cy - h * .5f - 115 + 20; y > -115; y -= 230) k.piece(P_chain, cx + s_ * (w * .5f - cap * .92f), y, 230, c);
        Plate q; q.cut = cap * .30f; q.bevel = cap * .12f; q.bare = .02f; q.rust = .7f; q.tint = hex(0xE6E2DE); k.plate({cx - w / 2, cy - h / 2, w, h}, q);
        k.fill({cx - w / 2 + cap * .30f, cy - h / 2 + cap * .22f, w - cap * .60f, h - cap * .44f}, {0, 0, 0, .54f}, {0, 0, 0, .28f}, cap * .2f, cap * .10f);
        Art b; b.shadow = .8f; for (const float s_ : {-1.f, 1.f}) k.piece(s_ < 0 ? P_bolt1 : P_bolt2, cx + s_ * (w * .5f - cap * .92f), cy, cap * .62f, b);
        const float dh = mw / std::max(p.title_art.wide, .1f); Photo pf; pf.alpha = p.title_art.seen;
        k.picture(p.title_art.tex, {cx - mw * .5f, cy - dh * .5f, mw, dh}, p.title_art.uv, pf);
    } else sign(k, cx, kSignY, p.title, 0, gleam(k));
    foot(k, p.hints);
}

void teams(Kit &k, Motion &m, const Teams &p, float dt) {
    /* two walls with room for four portraits each; whoever has not chosen yet hangs between them */
    const int n = std::min((int)p.rows.size(), 4); start(k, m, p.sel); light(m, p.sel, dt); const float cx = k.W() / 2, all = std::min(k.W() - 130, 3420.f), mid = std::min(720.f, all * .23f), pw = (all - mid) / 2 - 24, top = 452, high = 1456, field = top + 190;
    int count[3] = {0, 0, 0}, nth[4] = {}; for (int i = 0; i < n; ++i) nth[i] = count[std::clamp(p.rows[(size_t)i].side, -1, 1) + 1]++;
    for (const int side : {-1, 1}) {
        const float x = cx + (float)side * (mid + pw + 48) / 2; panel(k, {x - pw / 2, top, pw, high}, 1, true, .24f); const bool some = count[side + 1] > 0; Type t = entry_type(0, 70); t.col = some ? hex(0xF0ECE4) : hex(0x9C9790); if (p.ready) t.heat = .5f; k.text(x, top + 118, side < 0 ? "Team 1" : "Team 2", t, kMiddle); rule(k, x, top + 162, pw - 180);
        if (!some) { const float ey = field + (high - 190) / 2 - 60; Art q; q.alpha = .34f; q.shadow = 0; q.tint = hex(0x6A6460); k.piece(P_skull, x, ey, 420, q); Type e = note_type(42); e.col = hex(0x9A9184); k.text(x, ey + 330, "Nobody yet", e, kMiddle); }
    }
    float &vs = m.ease[12]; vs = follow(vs, count[1] ? 0.f : 1.f, dt, .10f);
    if (vs > .02f) { Art b; b.wet = true; b.shadow = 0; b.alpha = .8f * vs; k.piece(P_smear0, cx + 10, top + high / 2 + 20, 560, b); Type t = title_type(230 + 70 * (1 - vs)); t.ink = kHot; t.heat = .85f; t.col.a = vs; t.halo = hex(0xFF5A10, .6f * vs); k.text(cx, top + high / 2 + 115, "VS", t, kMiddle); }
    for (const bool front : {false, true}) for (int i = 0; i < n; ++i) {                  /* the one that moves is drawn last */
        if ((i == p.sel) != front) continue; const Team &t = p.rows[(size_t)i]; const int side = std::clamp(t.side, -1, 1), c = count[side + 1], at = nth[i]; const float on = m.on[(size_t)i]; float x, y, s;
        if (side) {
            const float room = high - 190, px = cx + (float)side * (mid + pw + 48) / 2; s = c == 1 ? std::min(pw - 330, 780.f) : std::min({(pw - 190) / 2, c > 2 ? (room - 210) / 2 : 1e4f, 620.f}); const int rows = c > 2 ? 2 : 1, row = at / 2, in_row = std::min(c - row * 2, 2); const float dy = std::min(s + 128, (room - 60) / 2);
            x = px + ((float)(at % 2) - (float)(in_row - 1) / 2) * (s + 74); y = field + room / 2 - 26 + ((float)row - (float)(rows - 1) / 2) * dy;
        } else { const float pitch = high / (float)std::max(c, 1); s = std::min({520.f, mid - 170, pitch * .74f}); x = cx; y = top + high / 2 - 24 + ((float)at - (float)(c - 1) / 2) * std::min(pitch, s + 190); }
        float &ex = m.ease[(size_t)i], &ey = m.ease[(size_t)i + 4], &es = m.ease[(size_t)i + 8]; if (m.born == k.now()) { ex = x - cx; ey = y; es = s; } ex = follow(ex, x - cx, dt, .075f); ey = follow(ey, y, dt, .075f); es = follow(es, s, dt, .075f); x = cx + ex; y = ey; s = es;
        if (on > .02f) k.glow(x, y, s * 2.2f, s * 2.f, hex(0xFF5A10, .24f * on));
        framed(k, t.face, x, y, s, 1, t.cpu ? .3f : 0, 1, .7f * on); tag(k, x, y + s * .5f + 48, t.who, 30, .7f * on, 1);
        if (on > .02f) { Art a; a.heat = .5f; a.alpha = on; const float pu = push(k, m), d = s * .5f + 74, ah = 104; if (side < 1) k.piece(P_arrow, x + d + std::max(pu, 0.f) * 18, y, ah, a); a.mirror = true; if (side > -1) k.piece(P_arrow, x - d + std::min(pu, 0.f) * 18, y, ah, a); }
    }
    sign(k, cx, kSignY, p.title, 0, gleam(k)); foot(k, p.hints);
}

void arenas(Kit &k, Motion &m, const Arenas &p, float dt) {
    const int n = (int)p.rows.size(); if (!n) return;
    start(k, m, p.sel); light(m, p.sel, dt); const float cx = k.W() / 2, full = std::min(k.W() - 200, 3420.f), left = cx - full / 2, lw = full * .36f, gap = 90, pw = full - lw - gap, ph = pw * 9 / 16, top = 470, h = 1400, pitch = h / (float)n, px = left + lw + gap, py = top + (h - ph - 150) / 2;
    m.pointer.to({left, top + pitch * (float)p.sel + pitch * .07f, lw, pitch * .86f}, dt, p.sel >= 0); k.dark(left + lw / 2, top + h / 2, lw * 1.6f, h * 1.4f, .7f); chosen(k, m.pointer, press(k, m));
    for (int i = 0; i < n; ++i) {
        const Arena &a = p.rows[(size_t)i]; Type t = entry_type(m.on[(size_t)std::min(i, 15)], 52); if (a.locked) t = off_type(t); const float y = top + pitch * ((float)i + .5f); k.text(left + 80, y + 23, a.name, t, kLeft, lw - 190);
        if (a.locked) { Art l; l.tint = hex(0xA0A0A0); k.piece(P_lock, left + lw - 80, y, 64, l); }
    }
    const Box b{px, py, pw, ph}; k.fill({b.x - 40, b.y - 40, pw + 80, ph + 80}, hex(0x000000, .8f), hex(0x000000, .85f), 30, 40); k.fill(b, hex(0x070607));
    const Arena &a = p.rows[(size_t)std::clamp(p.sel, 0, n - 1)]; const float in = ease(since(k, m.sel_at) / .30f), z = .02f * (1 - in);
    if (a.pic.tex) { float u[4] = {a.pic.uv[0], a.pic.uv[1], a.pic.uv[2], a.pic.uv[3]}; if (a.small) { u[1] += .125f; u[3] -= .125f; } const float uw = u[2] - u[0], uh = u[3] - u[1], uv[4] = {u[0] + uw * z, u[1] + uh * z, u[2] - uw * z, u[3] - uh * z}; Photo f; f.alpha = in * a.pic.seen; f.edge = 40; f.grey = a.locked ? .85f : 0; f.light = a.locked ? .35f : 1; k.picture(a.pic.tex, b, uv, f); }
    if (a.locked) { Art l; k.piece(P_lock, b.cx(), b.cy(), 300, l); }
    Art fr; fr.shadow = .8f; fr.heat = p.taken ? .8f : 0;
    const float e = 34; for (const float side : {-1.f, 1.f}) { Plate q; q.cut = 0; q.bevel = 9; q.bare = .05f; q.rust = .7f; q.shadow = .6f; k.plate({b.x - e, side < 0 ? b.y - e : b.y + ph, pw + 2 * e, e}, q); k.plate({side < 0 ? b.x - e : b.x + pw, b.y, e, ph}, q); }
    for (int i = 0; i < 4; ++i) { fr.mirror = i & 1; fr.flip = i > 1; const float ch = 210, cw = Kit::wide(P_corner, ch); k.piece(P_corner, i & 1 ? b.x + pw - cw * .5f + e : b.x + cw * .5f - e, i > 1 ? b.y + ph - ch * .5f + e : b.y + ch * .5f - e, ch, fr); }
    Type t = title_type(84); t.col.a = in; k.text(b.cx(), b.y + ph + 170, a.name, t, kMiddle, pw);
    sign(k, cx, kSignY, p.title, 0, gleam(k)); foot(k, p.hints);
}

void records(Kit &k, Motion &m, const Records &p, float dt) {
    const int n = (int)p.rows.size(); start(k, m, p.row); light(m, p.row, dt); const float cx = k.W() / 2, w = std::min(2700.f, k.W() - 300), x = cx - w / 2, top = 520, pitch = 252, y0 = top + 210; panel(k, {x, top, w, 90 + (float)n * pitch + 40});
    const float at[] = {.055f, .175f, .385f, .605f, .765f, .915f}; const char *head[] = {"", "", "Name", "Kills", "Continues", "Difficulty"}; Type h = hint_type(34); h.col = hex(0xC9A671);
    for (int i = 2; i < 6; ++i) k.text(x + w * at[i], top + 78, head[i], h, kMiddle);
    if (p.row >= 0) { m.pointer.to({x + 30, y0 + pitch * (float)p.row - pitch * .47f, w - 60, pitch * .94f}, dt); chosen(k, m.pointer, press(k, m)); }
    for (int i = 0; i < n; ++i) {
        const Record &r = p.rows[(size_t)i]; const float y = y0 + pitch * (float)i, on = m.on[(size_t)std::min(i, 15)]; if (i && i != p.row && i - 1 != p.row) rule(k, cx, y - pitch / 2, w - 200, .6f);
        Type t = entry_type(on, 84); char b[16]; std::snprintf(b, sizeof b, "%d", i + 1); if (i == 0 && on < .5f) { t.ink = kHot; t.heat = .75f; } k.text(x + w * at[0], y + 42, b, t, kMiddle);
        framed(k, r.blank ? Pic{} : r.face, x + w * at[1], y, 196, 1, 0, 1, .5f * on);
        if (p.row == i) for (int c = 0; c < 3; ++c) {
            const std::string s = c < (int)r.initials.size() ? r.initials.substr((size_t)c, 1) : "_"; const bool cur = c == p.column; Type q = title_type(96); if (cur) { q.ink = kHot; q.heat = .85f + .15f * std::sin((float)k.now() * 6); q.halo = hex(0xFF5A10, .6f); } const float lx = x + w * at[2] + ((float)c - 1) * 120; k.text(lx, y + 48, s, q, kMiddle);
            if (cur) { Art a; a.heat = .5f; a.angle = -1.5708f; k.piece(P_arrow, lx, y - 92, 40, a); a.angle = 1.5708f; k.piece(P_arrow, lx, y + 92, 40, a); }
        } else k.text(x + w * at[2], y + 42, r.blank ? "- - -" : r.initials, entry_type(on, 84), kMiddle);
        Type v = value_type(on, 60); if (r.blank) v = off_type(v); std::snprintf(b, sizeof b, "%d", r.kills); k.text(x + w * at[3], y + 30, r.blank ? "-" : b, v, kMiddle); std::snprintf(b, sizeof b, "%d", r.continues); k.text(x + w * at[4], y + 30, r.blank ? "-" : b, v, kMiddle);
        v.cap = 46; k.text(x + w * at[5], y + 23, r.blank ? "-" : r.level, v, kMiddle, w * .15f);
    }
    sign(k, cx, kSignY, p.title, 0, gleam(k)); foot(k, p.hints);
}

void pad(Kit &k, Motion &m, const Pad &p, float dt) {
    start(k, m, p.preset_index); const float cx = k.W() / 2, w = std::min(3000.f, k.W() - 220), x = cx - w / 2, top = 452; panel(k, {x, top, w, 1446}); tag(k, cx, top, p.player, 40, .5f);
    {   /* which set, and which of them the game uses now */
        Art a; a.heat = .4f; const float pu = push(k, m); k.piece(P_arrow, cx + 470 + std::max(pu, 0.f) * 18, top + 142, 78, a); a.mirror = true; k.piece(P_arrow, cx - 470 + std::min(pu, 0.f) * 18, top + 142, 78, a);
        k.text(cx, top + 142 + 38, p.preset, title_type(76), kMiddle, 800);
        const float g = 58, x0 = cx - (float)(p.presets - 1) * g / 2; for (int i = 0; i < p.presets; ++i) { Art b; const bool h = i == p.preset_index; b.heat = h ? .75f : 0; b.tint = hex(h ? 0xFFFFFF : 0x8A8A8A); b.shadow = .9f; k.piece(P_bolt1, x0 + (float)i * g, top + 244, h ? 46.f : 34.f, b); }
        if (p.active) tag(k, cx + (float)p.presets * g / 2 + 150, top + 244, "Active", 28, .85f);
    }
    /* without a line of choices at the foot there is more room for the rest */
    const float open_ = p.ask.empty() && p.choices.empty() && p.shake < 0 ? 1.f : 0.f; float &low = m.ease[1]; low = m.born == k.now() ? open_ : follow(low, open_, dt, .06f);
    const float y0 = top + 394 + 16 * low, pitch = 146 + 34 * low, gl = 118;
    for (int side = 0; side < 2; ++side) { const auto &v = side ? p.right : p.left; for (size_t i = 0; i < v.size(); ++i) {
        const Bind &b = v[i]; const float y = y0 + pitch * (float)i, gx = side ? x + w - 140 - gl : x + 140; Type l = value_type(b.wanted ? 1.f : b.used ? .4f : 0, 50); if (!b.used) l = off_type(l); if (i) rule(k, side ? x + w - 400 : x + 400, y - pitch / 2, 600, .5f);
        if (b.wanted) k.glow(side ? gx - 160 : gx + gl + 160, y, 700, 260, hex(0xFF5A10, .30f + .12f * std::sin((float)k.now() * 6)));
        k.prompt(b.cell, b.label, side ? gx + gl - Kit::prompt_width(b.cell, b.label, gl) : gx, y, gl, b.used ? 1 : .45f); const float gw = std::max(gl, Kit::prompt_width(b.cell, b.label, gl)); k.text(side ? gx + gl - gw - 44 : gx + gw + 44, y + 25, b.action, l, side ? kRight : kLeft, 330);
    } }
    if (p.device.tex) {                          /* what he holds, its buttons lit that do something */
        const float my = top + 594 + 62 * low, h = p.keys ? std::min(k.W() > 3400 ? 1500.f : 1300.f, 1560.f) / p.device.wide : 600.f + 130 * low, dw = h * p.device.wide; const Box d{cx - dw / 2, my - h / 2, dw, h}; Photo f; f.alpha = p.device.seen;
        k.dark(cx, my + h * .06f, dw * 1.15f, h * 1.25f, .75f); k.glow(cx, my + h * .30f, dw * 1.1f, h * .9f, hex(0xFF5208, .10f)); k.picture(p.device.tex, d, p.device.uv, f);
        for (const bool lit : {false, true}) for (const auto *v : {&p.left, &p.right}) for (const Bind &b : *v) if (b.at.w > 0 && b.used == lit) {
            const float bx = d.x + b.at.x * dw, by = d.y + b.at.y * h, s = b.at.h * h, beat = b.wanted ? .5f + .5f * std::sin((float)k.now() * 6) : 0;
            if (lit) k.glow(bx, by, s * 2.7f, s * 2.7f, hex(0xFF6414, (.50f + .4f * beat) * p.device.seen));
            const float pw = Kit::prompt_width(b.cell, b.label, s); k.prompt(b.cell, b.label, bx - pw / 2, by, s, (lit ? 1.f : .5f) * p.device.seen);
        }
    }
    const float yp = top + 1000 + 160 * low, cell = w / (float)std::max<size_t>(p.pairs.size(), 1); rule(k, cx, yp - 84, w - 200);
    for (size_t i = 0; i < p.pairs.size(); ++i) {
        const auto &q = p.pairs[i]; const float mx = x + cell * ((float)i + .5f), s = 92, plus = 60, full = 2 * s + plus; k.text(mx, yp + 4, q.name, label_type(0, 38), kMiddle, cell - 60);
        if ((q.a < 0 && q.la.empty()) || (q.b < 0 && q.lb.empty())) { k.text(mx, yp + 108, "Not Used", off_type(value_type(0, 36)), kMiddle); continue; }
        k.prompt(q.a, q.la, mx - full / 2, yp + 88, s); k.text(mx, yp + 88 + 20, "+", value_type(0, 40), kMiddle); k.prompt(q.b, q.lb, mx + full / 2 - s, yp + 88, s);
    }
    const float yb = top + 1304; if (!p.ask.empty() || !p.choices.empty() || p.shake >= 0) rule(k, cx, yb - 114, w - 200);
    if (!p.ask.empty()) { Type t = entry_type(1, 62); t.halo = hex(0xFF5A10, .45f + .25f * std::sin((float)k.now() * 6)); k.text(cx, yb + 31, p.ask, t, kMiddle, w - 300); }
    else {
        const int n = (int)p.choices.size(); const float bw = 400, g = bw + 40, left = p.shake >= 0 ? x + 140 : cx - ((float)n * g - 40) / 2;
        for (int i = 0; i < n; ++i) if (i == p.choice) m.pointer.to({left + (float)i * g, yb - 74, bw, 148}, dt); if (p.choice >= 0) chosen(k, m.pointer, press(k, m));
        for (int i = 0; i < n; ++i) { float &on = m.on[(size_t)std::min(i, 15)]; on = follow(on, i == p.choice ? 1.f : 0.f, dt, .045f); k.text(left + (float)i * g + bw / 2, yb + 30, p.choices[(size_t)i], entry_type(on, 60), kMiddle, bw - 60); }
        if (p.shake >= 0) { float &e = m.ease[0]; e = m.born == k.now() ? (float)p.shake : follow(e, (float)p.shake, dt, .05f); const float r = x + w - 140; toggle(k, r, yb, e, .6f); k.text(r - 170, yb + 22, "Vibration", label_type(.5f, 44), kRight); }
    }
    sign(k, cx, kSignY, p.title, 0, gleam(k)); foot(k, p.hints);
}

void alert(Kit &k, const std::string &text) {
    const float cx = k.W() / 2, beat = .5f + .5f * std::sin((float)k.now() * 5); Type t = entry_type(1, 66); t.halo = hex(0xFF3A10, .45f + .25f * beat);
    const float w = std::min(Kit::width(text, t) + 320, k.W() - 160), h = 170; k.dark(cx, kHintY, w * 1.5f, h * 3.2f, .9f); k.glow(cx, kHintY + 40, w * 1.3f, h * 3, hex(0xFF2A08, .25f + .15f * beat));
    Plate q; q.cut = 24; q.bevel = 11; q.bare = 0; q.rust = .5f; q.heat = .85f + .3f * beat; k.plate({cx - w / 2, kHintY - h / 2, w, h}, q); Art b; b.heat = .5f; for (const float s : {-1.f, 1.f}) k.piece(P_bolt2, cx + s * (w / 2 - 74), kHintY, 58, b);
    k.text(cx, kHintY + 33, text, t, kMiddle, w - 240);
}

void dialog(Kit &k, Motion &m, const Dialog &p, float dt) {
    start(k, m, p.sel); light(m, p.sel, dt); const float cx = k.W() / 2, w = 2140, x = cx - w / 2; Type t = note_type(50); t.col = kIvory; const auto lines = Kit::wrap(p.text, t, w - 300); const float text_h = (float)lines.size() * 84, slots = p.slots.empty() ? 0 : 420.f, but = p.choices.empty() ? 0 : 230.f, busy = p.busy || p.progress >= 0 ? 150.f : 0;
    const float h = 150 + text_h + slots + but + busy + 60, y = std::max(480.f, kMid - h / 2); panel(k, {x, y, w, h}); k.paragraph({x + 150, y + 120, w - 300, text_h}, p.text, t, 84, kMiddle); float at = y + 120 + text_h + 40;
    if (slots > 0) { const int n = (int)p.slots.size(); const float s = std::min(250.f, (w - 200) / (float)n - 30), g = s + 30; for (int i = 0; i < n; ++i) { const Slot &c = p.slots[(size_t)i]; const float bx = cx + ((float)i - (float)(n - 1) / 2) * g; Plate q; q.sunk = !c.used; q.bare = .1f; q.heat = i == p.slot ? .8f : 0; k.plate({bx - s / 2, at, s, 300}, q); Type a = value_type(i == p.slot ? 1.f : 0.f, 34); k.text(bx, at + 240, c.name, c.used ? a : off_type(a), kMiddle, s - 30); if (c.used) { Art e; e.heat = i == p.slot ? .4f : 0; k.piece(P_skull, bx, at + 110, 140, e); } } at += slots; }
    if (busy > 0) { if (p.progress >= 0) k.tube({cx - 600, at + 20, 1200, 44}, p.progress, 3, .2f); else for (int i = 0; i < 7; ++i) { const float f = .5f + .5f * std::sin((float)k.now() * 5 - (float)i * .8f); Art a; a.heat = f; k.piece(P_bolt1, cx + ((float)i - 3) * 92, at + 40, 44 + 14 * f, a); } at += busy; }
    if (but > 0) {
        const int n = (int)p.choices.size(); const float bw = std::min(620.f, (w - 200) / (float)n - 40), g = bw + 60; if (p.sel >= 0) { m.pointer.to({cx + ((float)p.sel - (float)(n - 1) / 2) * g - bw / 2, at, bw, 150}, dt); chosen(k, m.pointer, press(k, m)); }
        for (int i = 0; i < n; ++i) k.text(cx + ((float)i - (float)(n - 1) / 2) * g, at + 75 + 31, p.choices[(size_t)i], entry_type(m.on[(size_t)std::min(i, 15)], 62), kMiddle, bw - 60);
    }
    sign(k, cx, kSignY, p.title, 0, gleam(k)); foot(k, p.hints);
}
} // namespace tkpages
