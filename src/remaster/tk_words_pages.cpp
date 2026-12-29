#include "tk_words_pages.h"
#include "tk_page_parts.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace tkpages {
namespace {
Type word_type(float size) { Type t = hint_type(size * .36f); t.caps = false; t.col = hex(0xC2B8A8); return t; }
/* one direction of the cross: only a quarter of the picture says which, so it is larger */
float larger(const Token &t) { return t.cell >= 0 && t.cell < 72 && t.cell % 18 >= 13 && t.cell % 18 <= 16 ? 1.22f : 1.f; }
}

float tokens_width(const std::vector<Token> &t, float size) { float w = 0; for (const Token &i : t) w += (i.word.empty() ? Kit::prompt_width(i.cell, i.label, size * larger(i)) : Kit::width(i.word, word_type(size)) + size * .16f) + size * .14f; return t.empty() ? 0 : w - size * .14f; }
float tokens(Kit &k, float x, float cy, const std::vector<Token> &t, float size, int done, float alpha) {
    const float x0 = x; int n = 0;
    for (const Token &i : t) {
        const int step = i.step >= 0 ? i.step : n; const float a = alpha * (done >= 0 && step >= done ? .62f : 1);
        if (!i.word.empty()) { Type w = word_type(size); w.col.a = a; x += size * .08f + k.text(x + size * .08f, cy + w.cap * .5f, i.word, w) + size * .22f; continue; }
        const float z = size * larger(i), w = Kit::prompt_width(i.cell, i.label, z); if (step < done || i.bad) k.glow(x + w / 2, cy, w * 2.1f, size * 2.1f, hex(i.bad ? 0xFF1808 : 0xFF6A18, .55f * alpha));
        k.prompt(i.cell, i.label, x, cy, z, a); x += w + size * .14f; ++n;
    }
    return t.empty() ? 0 : x - x0 - size * .14f;
}

void veil(Kit &k, float in, float keep) {
    if (in <= .003f) return;
    Glass g; g.blur = 3; g.keep = keep; g.tint = hex(0x0A0808); g.rim = 0; g.alpha = in; k.glass({-40, -40, k.W() + 80, 2240}, g);
    k.fill({0, 0, k.W(), 700}, hex(0x000000, .55f * in), hex(0x000000, 0)); k.fill({0, 1460, k.W(), 700}, hex(0x000000, 0), hex(0x000000, .65f * in));
}

void pause(Kit &k, Motion &m, const Pause &p, float dt, float in) {
    veil(k, in); start(k, m, p.sel); for (size_t i = 0; i < m.on.size(); ++i) m.on[i] = follow(m.on[i], (int)i == p.sel ? 1.f : 0.f, dt, .045f);
    const float cx = k.W() / 2, drop = (1 - ease(in)) * 420; k.push(0, 0, 1, 0, 0, std::min(1.f, in * 1.6f));
    const int n = p.list ? (int)p.moves.size() : (int)p.rows.size(); const bool wide_ = p.list, value = !p.list && std::any_of(p.rows.begin(), p.rows.end(), [](const Row &r) { return !r.value.empty() || r.on >= 0; });
    const float sy = n > 5 || wide_ ? 236.f : 480.f, top = sy + (p.who.empty() ? 170 : 236), end_ = 1890, pitch = std::min(wide_ ? 150.f : 176.f, (end_ - top) / (float)std::max(n, 1)), y0 = wide_ || n > 5 ? top + pitch * .5f + 20 : top + 120 + pitch * .5f, high = pitch * .84f, cap = std::min(62.f, pitch * .36f);
    const float w = std::min(wide_ ? 2760.f : value ? 1900.f : 1240.f, k.W() - 420), x = cx - w / 2;
    if (!p.text.empty()) { Type t = entry_type(1, 76); t.halo.a = 0; const float bw = std::min(k.W() - 300, Kit::width(p.text, t) + 420); panel(k, {cx - bw / 2, 900, bw, 300}, 1, true, .2f); k.text(cx, 1050 + 38, p.text, t, kMiddle, bw - 200); }
    if (n) {
        if (wide_ || value) panel(k, {x, y0 - pitch * .5f - 34, w, pitch * (float)n + 68}, 1, true, .2f); else k.dark(cx, y0 + pitch * (float)(n - 1) / 2, w * 1.9f, pitch * (float)n * 1.7f, .55f);
        const float inset = wide_ || value ? 34.f : 0; m.pointer.to({x + inset, y0 + pitch * (float)std::max(p.sel, 0) - high / 2, w - 2 * inset, high}, dt, p.sel >= 0); chosen(k, m.pointer, press(k, m));
    }
    for (int i = 0; i < n; ++i) {
        const float y = y0 + pitch * (float)i, on = m.on[(size_t)std::min(i, 15)];
        if (wide_) {
            const Move &v = p.moves[(size_t)i]; const float size = std::min(84.f, pitch * .60f), kw = tokens_width(v.keys, size), fit = std::min(1.f, (w * .60f) / std::max(kw, 1.f));
            if (v.learned) { Art a; a.heat = .2f; k.piece(P_tick, x + 104, y, 52, a); }
            k.text(x + 160, y + 22, v.name, entry_type(on, 46), kLeft, w * .36f - 160); tokens(k, x + w - 90 - kw * fit, y, v.keys, size * fit, -1, .82f + .18f * on);
        } else if (value) {
            const Row &r = p.rows[(size_t)i]; k.text(x + 120, y + cap / 2, r.text, entry_type(on, cap), kLeft, w * .55f); if (r.on >= 0) toggle(k, x + w - 100, y, (float)r.on, on, r.enabled); else chooser(k, x + w - 100, y, w * .45f, r.value, on, r.left, r.right);
        } else { const Row &r = p.rows[(size_t)i]; Type t = entry_type(on, cap); if (!r.enabled) t = off_type(t); k.text(cx, y + cap / 2, r.text, t, kMiddle, w - 160); }
    }
    if (!p.list) for (const int way : {-1, 1}) if (way < 0 ? p.above > 0 : p.below > 0) { Art a; a.angle = (float)way * 1.5708f; a.heat = .35f; k.piece(P_arrow, cx, way < 0 ? y0 - pitch * .5f - 46 : y0 + pitch * ((float)n - .5f) + 46, 52, a); }
    if (p.list && p.total > n) scroll(k, {x + w - 34, y0 - pitch * .5f, 14, pitch * (float)n}, (float)p.first / (float)p.total, (float)n / (float)p.total);
    sign(k, cx, sy, p.title, drop); if (!p.who.empty()) tag(k, cx, sy + 160 - drop, p.who, 36, .35f);
    hints(k, cx, 2010, p.hints); k.pop();
}

void drill(Kit &k, Motion &m, const Drill &p, float dt) {
    (void)dt; if (m.fresh) { m.fresh = false; m.born = k.now(); }
    const float L = p.left, R = p.right > 0 ? p.right : k.W() - 90;
    if (p.stats) {
        const char *n[] = {"Hits", "Damage", "Total"}; const int v[] = {p.hits, p.damage, p.total}; const float w = 520, h = 306, x = R - w, y = 330; Glass g; g.cut = 18; g.keep = .34f; g.tint = hex(0x0C0A0A); g.shadow = .7f; k.glass({x, y, w, h}, g);
        for (int i = 0; i < 3; ++i) { const float ry = y + 62 + 92 * (float)i; Type t = hint_type(32); t.col = hex(0xC9A671); k.text(x + 44, ry + 16, n[i], t); Type q = title_type(60); q.figures = true; if (i == 0 && v[0] > 1) { q.ink = kHot; q.heat = .8f; } char b[16]; std::snprintf(b, sizeof b, "%d", v[i]); k.text(R - 44, ry + 30, b, q, kRight); if (i) rule(k, x + w / 2, ry - 46, w - 70, .6f); }
    }
    if (!p.keys) return;
    const float s = 84, y = 1700, ww = tokens_width(p.want, s), hw = tokens_width(p.had, 62), w = std::min(k.W() * .62f, std::max({900.f, ww + 130, hw + 130, Kit::width(p.move, title_type(62)) + 230}));
    Glass g; g.cut = 18; g.keep = .34f; g.tint = hex(0x0C0A0A); g.shadow = .7f; k.glass({L, y - 96, w, 356}, g); float x = L + 50; if (p.learned) { Art a; a.heat = .4f; k.piece(P_tick, x + 30, y - 24, 60, a); x += 84; }
    k.text(x, y + 6, p.move, title_type(62), kLeft, w - 150); const float fit = std::min(1.f, (w - 100) / std::max(ww, 1.f)); tokens(k, L + 50, y + 100, p.want, s * fit, p.done); rule(k, L + w / 2, y + 164, w - 60, .6f);
    const float hf = std::min(1.f, (w - 100) / std::max(hw, 1.f)); tokens(k, L + 50, y + 212, p.had, 62 * hf, -1, .8f); if (p.flash > 0) k.frame({L, y - 96, w, 356}, 5, hex(0xFF7A1E, p.flash), 18);
}

void shout(Kit &k, const Shout &p) {
    const float in = std::clamp(p.t / .13f, 0.f, 1.f), out = p.gone >= 0 ? std::clamp(p.gone / .22f, 0.f, 1.f) : 0, a = in * (1 - out), cx = k.W() / 2, cy = 1010; if (a <= .01f) return;
    const float hit = std::exp(-std::max(p.t - .10f, 0.f) * 9.f), shake = p.t > .10f && p.t < .5f ? std::sin(p.t * 95) * 9 * hit : 0, z = (1 + 1.25f * (1 - in) * (1 - in)) * (1 + .22f * out);
    k.push(shake, shake * .6f, z, cx, cy, a);
    const float room = k.W() - 260;
    if (p.art.tex) {
        const bool pair = p.art2.tex != 0;
        float h = p.cap * 1.48f, w1 = h * p.art.wide, h2 = h * .84f, w2 = pair ? h2 * p.art2.wide : 0.f, gap = pair ? h * .24f : 0.f, total = w1 + gap + w2;
        if (total > room) { const float s = room / total; h *= s; w1 *= s; h2 *= s; w2 *= s; gap *= s; total = room; }
        k.dark(cx, cy, total * 1.55f, h * 2.4f, .64f);
        if (p.hot || p.gold) k.glow(cx, cy, total * 1.45f, h * 2.4f, hex(0xDCE8FF, .12f + .26f * hit));
        Photo f; f.light = 1.0f + (p.hot || p.gold ? .55f : .35f) * hit; f.alpha = p.art.seen;
        const float x0 = cx - total * .5f;
        k.picture(p.art.tex, {x0, cy - h * .5f, w1, h}, p.art.uv, f);
        if (pair) { Photo f2 = f; f2.alpha = p.art2.seen; k.picture(p.art2.tex, {x0 + w1 + gap, cy - h2 * .5f - h * .05f, w2, h2}, p.art2.uv, f2); }
        if (!p.sub.empty()) { Type u = title_type(std::min(p.cap * .34f, 112.f)); u.col.a = std::clamp((p.t - .12f) / .2f, 0.f, 1.f); k.text(cx, cy + h * .56f + u.cap * .78f, p.sub, u, kMiddle, k.W() - 300); }
        k.pop(); return;
    }
    Type t = title_type(p.cap); const float w = Kit::width(p.word, t); if (w > room) t.cap *= room / w; const float ww = std::min(w, room);
    k.dark(cx, cy, ww * 1.8f, t.cap * 5, .62f);
    if (p.hot || p.gold) k.glow(cx, cy, ww * 1.55f, t.cap * 3.8f, hex(0xDCE8FF, .16f + .28f * hit));
    t.ink = kIron; t.col = hex(0xFFFFFF); t.heat = 0; t.sweep = p.t > .15f && p.t < 1.25f ? (p.t - .15f) / 1.1f : -1;
    k.text(cx, cy + t.cap / 2, p.word, t, kMiddle);
    if (!p.sub.empty()) { Type u = title_type(t.cap * .34f); u.col.a = std::clamp((p.t - .12f) / .2f, 0.f, 1.f); k.text(cx, cy + t.cap * 1.12f, p.sub, u, kMiddle, k.W() - 300); }
    k.pop();
}

void end(Kit &k, Motion &m, const End &p, float dt, float in) {
    veil(k, in, .24f); start(k, m, p.sel); for (int i = 0; i < 2; ++i) m.on[(size_t)i] = follow(m.on[(size_t)i], i == p.sel ? 1.f : 0.f, dt, .045f);
    const float cx = k.W() / 2; const bool count = p.seconds >= 0; k.push(0, 0, 1, 0, 0, std::min(1.f, in * 1.4f)); const float hy = count ? 460.f : 630.f;
    if (p.head_art.tex) {
        float hh = 300.f, hw = hh * p.head_art.wide; const float room = k.W() - 220;
        if (hw > room) { hh *= room / hw; hw = room; }
        k.dark(cx, hy, hw * 1.45f, hh * 2.4f, .64f); Photo f; f.alpha = p.head_art.seen;
        k.picture(p.head_art.tex, {cx - hw * .5f, hy - hh * .5f, hw, hh}, p.head_art.uv, f);
    } else {
        Type h = title_type(230); h.heat = 0; const float hw = Kit::width(p.head, h); k.dark(cx, hy, hw * 1.7f, 900, .6f); k.text(cx, hy + 115, p.head, h, kMiddle, k.W() - 200);
    }
    if (p.ask_art.tex) {
        float ah = 172.f, aw = ah * p.ask_art.wide; const float room = k.W() - 300;
        if (aw > room) { ah *= room / aw; aw = room; }
        k.dark(cx, hy + 295, aw * 1.5f, ah * 2.2f, .48f); Photo f; f.alpha = p.ask_art.seen;
        k.picture(p.ask_art.tex, {cx - aw * .5f, hy + 295 - ah * .5f, aw, ah}, p.ask_art.uv, f);
    } else {
        Type q = title_type(104); q.heat = 0; k.text(cx, hy + 370, p.ask, q, kMiddle);
    }
    float by = hy + 560;
    if (count) {
        const float s = p.seconds, whole = std::floor(s), f = s - whole, beat = std::exp(-(1 - f) * 7), cy = 1200, z = 1 + .16f * beat;
        k.glow(cx, cy, 820, 820, hex(0xDCE8FF, .12f + .22f * beat)); k.push(0, 0, z, cx, cy);
        if (p.digit_art.tex) {
            const float dh = 410.f, dw = dh * p.digit_art.wide; Photo pf; pf.light = 1.0f + .45f * beat; pf.alpha = p.digit_art.seen;
            k.picture(p.digit_art.tex, {cx - dw * .5f, cy - dh * .5f, dw, dh}, p.digit_art.uv, pf);
        } else {
            char d[8]; std::snprintf(d, sizeof d, "%d", (int)whole);
            Type n = title_type(360); n.ink = kIron; n.col = hex(0xFFFFFF); n.heat = 0; n.halo = hex(0xDCE8FF, .35f * beat); k.text(cx, cy + 180, d, n, kMiddle);
        }
        k.pop(); by = 1580;
    }
    const float bw = 560, g = 660; m.pointer.to({cx + ((float)p.sel - .5f) * g - bw / 2, by - 78, bw, 156}, dt); chosen(k, m.pointer, press(k, m));
    const char *yn[] = {"Yes", "No"}; const Pic *yn_art[] = {&p.yes_art, &p.no_art};
    for (int i = 0; i < 2; ++i) {
        const float bx = cx + ((float)i - .5f) * g, on = m.on[(size_t)i];
        if (yn_art[i]->tex) {
            const float yh = 128.f, yw = yh * yn_art[i]->wide; Photo yf; yf.light = .72f + .46f * on; yf.alpha = (.80f + .20f * on) * yn_art[i]->seen;
            k.picture(yn_art[i]->tex, {bx - yw * .5f, by - yh * .5f + 5.f, yw, yh}, yn_art[i]->uv, yf);
        } else k.text(bx, by + 34, yn[i], entry_type(on, 68), kMiddle);
    }
    hints(k, cx, 2010, p.hints); k.pop();
}

void wait(Kit &k, Motion &m, const Wait &p, float dt) {
    if (m.fresh) { m.fresh = false; m.born = k.now(); m.wheel = p.progress; } m.wheel = follow(m.wheel, p.progress, dt, .12f); const float cx = k.W() / 2; k.fill({0, 0, k.W(), 2160}, hex(0x000000));
    if (p.art.tex) {     /* shown texel for pixel at 2160 lines; the bar goes into its own frame */
        const float w = std::min(2560.f, k.W()), h = w / p.art_wide, x = cx - w / 2, y = 1040 - h / 2; k.picture(p.art.tex, {x, y, w, h}, p.art.uv);
        const Box in{x + w * p.bar[0], y + h * p.bar[1], w * (p.bar[2] - p.bar[0]), h * (p.bar[3] - p.bar[1])}; k.fill(in, hex(0x050304)); k.tube({in.x + 5, in.y + 5, in.w - 10, in.h - 10}, m.wheel, 2, .10f); return;
    }
    Type t = title_type(260); t.heat = 0; k.text(cx, 1010, p.head, t, kMiddle);
    const float w = 1700; Plate q; q.sunk = true; q.cut = 24; k.plate({cx - w / 2 - 12, 1400 - 12, w + 24, 60 + 24}, q); k.tube({cx - w / 2, 1400, w, 60}, m.wheel, 2, .06f);
}

} // namespace tkpages
