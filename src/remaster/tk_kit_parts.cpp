#include "tk_kit_parts.h"

#include <algorithm>
#include <cmath>

namespace tkkit {
namespace {
constexpr Col kRest = hex(0xBDB8B0), kLit = hex(0xFFF3DF);
float pulse(const Kit &k, double speed) { return .5f + .5f * (float)std::sin(k.now() * speed); }
}

Type title_type(float cap) { Type t; t.face = kDisplay; t.cap = cap; t.ink = kIron; t.col = hex(0xFFFFFF); t.track = .02f; t.shadow = 1; return t; }
Type entry_type(float on, float cap) {
    Type t; t.face = kDisplay; t.cap = cap; t.track = .02f; t.shadow = 1;
    if (on < .5f) { t.ink = kIron; t.col = mix(kRest, hex(0xF2EEE6), on * 2); } else { t.col = kLit; t.halo = hex(0xFF6A18, .40f * (on * 2 - 1)); }
    return t;
}
Type label_type(float on, float cap) { Type t; t.face = kStrong; t.cap = cap; t.col = mix(kBone, kLit, on); t.shadow = .9f; return t; }
Type value_type(float on, float cap) { Type t = label_type(on, cap); t.col = mix(kIvory, kLit, on); t.figures = true; return t; }
Type hint_type(float cap) { Type t; t.face = kStrong; t.cap = cap; t.col = hex(0xD8CFC0); t.caps = true; t.track = .035f; t.shadow = 1; return t; }
Type note_type(float cap) { Type t; t.face = kBody; t.cap = cap; t.col = hex(0xCFC6B7); t.shadow = .9f; return t; }
Type off_type(Type t, float on) { t.col = t.ink == kIron ? hex(0x7C7772) : hex(on > .5f ? 0xA89C8C : 0x80776B, t.col.a); t.halo.a = 0; return t; }

void sign(Kit &k, float cx, float cy, std::string_view name, float drop, float sweep, float cap) {
    if (name.empty()) return;
    Type t = title_type(cap); t.sweep = sweep; const float w = std::max(cap * 11.4f, Kit::width(name, t) + cap * 4.4f), h = cap * 2.02f; cy -= drop;
    const float cw = Kit::wide(P_chain, 230); Art c; c.shadow = .5f;
    for (const float s : {-1.f, 1.f}) for (float y = cy - h * .5f - 115 + 20; y > -115; y -= 230) k.piece(P_chain, cx + s * (w * .5f - cap * .92f), y, 230, c);
    (void)cw;
    Plate p; p.cut = cap * .30f; p.bevel = cap * .12f; p.bare = .02f; p.rust = .7f; p.tint = hex(0xE6E2DE); k.plate({cx - w / 2, cy - h / 2, w, h}, p);
    k.fill({cx - w / 2 + cap * .30f, cy - h / 2 + cap * .22f, w - cap * .60f, h - cap * .44f}, {0, 0, 0, .46f}, {0, 0, 0, .20f}, cap * .2f, cap * .10f);
    Art b; b.shadow = .8f;
    for (const float s : {-1.f, 1.f}) k.piece(s < 0 ? P_bolt1 : P_bolt2, cx + s * (w * .5f - cap * .92f), cy, cap * .62f, b);
    k.text(cx, cy + cap * .5f, name, t, kMiddle, w - cap * 3.4f);
}

void Pointer::jump(const Box &b) { at = b; set = true; lag = 0; }
void Pointer::to(const Box &b, float dt, bool visible) {
    seen = follow(seen, visible ? 1.f : 0.f, dt, .07f);
    if (!visible) return;
    if (!set || seen < .02f) { jump(b); return; }
    const float was = at.y; at.x = follow(at.x, b.x, dt, .055f); at.y = follow(at.y, b.y, dt, .055f); at.w = follow(at.w, b.w, dt, .055f); at.h = follow(at.h, b.h, dt, .055f);
    lag = follow(lag, dt > 0 ? std::clamp((at.y - was) / dt * .035f, -70.f, 70.f) : 0, dt, .09f);
}
void chosen(Kit &k, const Pointer &p, float press, bool hook, float alpha) {
    const float a = p.seen * alpha; if (a < .01f) return;
    Box b = p.at; const float in = press * 6; b.x += in * 2; b.w -= in * 4; b.y += in * .5f; b.h -= in;
    k.glow(b.cx(), b.y + b.h, b.w * 1.25f, b.h * 3.2f, hex(0xFF5A10, (.10f + .03f * pulse(k, 2.1)) * a));
    Plate q; q.cut = b.h * .13f; q.bevel = b.h * .06f; q.bare = 0; q.rust = .45f; q.heat = .74f + .08f * pulse(k, 2.1) + .5f * press; q.alpha = a; k.plate(b, q);
    if (hook) { const float h = b.h * 1.42f; Art c; c.alpha = a; c.heat = .5f * press; c.angle = -p.lag * .006f; const float w = Kit::wide(P_hook, h); k.piece(P_hook, std::max(b.x - w * .5f + b.h * .20f, w * .5f + 6), b.cy() - b.h * .10f - p.lag * .5f, h, c); }
}

void panel(Kit &k, const Box &b, float alpha, bool corners, float keep) {
    Glass g; g.cut = 26; g.keep = keep; g.alpha = alpha * .96f; g.rim = .6f; g.shadow = .8f; k.glass(b, g);
    k.frame({b.x - 7, b.y - 7, b.w + 14, b.h + 14}, 9, hex(0x141312, alpha), 30); k.frame({b.x - 1.5f, b.y - 1.5f, b.w + 3, b.h + 3}, 2, hex(0x8D8478, .55f * alpha), 27);
    if (!corners) return;
    const float h = 150, w = Kit::wide(P_corner, h); Art a; a.alpha = alpha; a.shadow = .6f;
    for (int i = 0; i < 4; ++i) { a.mirror = i & 1; a.flip = i > 1; k.piece(P_corner, i & 1 ? b.x + b.w - w * .5f + 22 : b.x + w * .5f - 22, i > 1 ? b.y + b.h - h * .5f + 22 : b.y + h * .5f - 22, h, a); }
}
void rule(Kit &k, float cx, float y, float w, float alpha) {
    const Col c = hex(0xB9A88C, .55f * alpha), n = fade(c, 0); k.fade_x({cx - w / 2, y - 1.5f, w / 2, 3}, n, c); k.fade_x({cx, y - 1.5f, w / 2, 3}, c, n);
}

void slider(Kit &k, const Box &b, float value, float on, float seed, bool enabled) {
    value = std::clamp(value, 0.f, 1.f); const float r = b.h * .5f;
    Plate p; p.sunk = true; p.cut = r * .9f; p.bevel = 5; p.bare = .1f; p.rust = .2f; k.plate({b.x - 9, b.y - 9, b.w + 18, b.h + 18}, p);
    k.tube(b, enabled ? value : 0, seed, .10f * on);
    const float x = b.x + r + value * (b.w - 2 * r); Art a; a.heat = .55f * on; a.shadow = 1; if (!enabled) a.tint = hex(0x777777);
    if (on > .02f) k.glow(x, b.cy(), b.h * 4.2f, b.h * 4.2f, hex(0xFF6A18, .35f * on));
    k.piece(P_bolt1, x, b.cy(), b.h * 1.72f, a);
}
void toggle(Kit &k, float right, float cy, float slide, float on, bool enabled, float high) {
    const float w = high * 2.05f; const Box b{right - w, cy - high / 2, w, high};
    Plate p; p.sunk = true; p.cut = high * .48f; p.bevel = 5; p.bare = .1f; p.rust = .2f; k.plate(b, p);
    if (slide > .02f && enabled) { k.fill({b.x + 8, b.y + 8, b.w - 16, b.h - 16}, hex(0x5A0A06, slide), hex(0xC8420E, slide), high * .42f, 3); k.glow(b.x + b.w * .62f, cy, b.w * 1.7f, high * 3.f, hex(0xFF5A10, .30f * slide)); }
    Art a; a.heat = enabled ? .42f * slide : 0; a.shadow = 1; if (!enabled) a.tint = hex(0x777777); else a.tint = mix(hex(0xB8B8B8), hex(0xFFFFFF), std::max(slide, on));
    k.piece(P_bolt0, b.x + high * .5f + slide * (b.w - high), cy, high * 1.10f, a);
}
void chooser(Kit &k, float right, float cy, float room, std::string_view value, float on, bool can_left, bool can_right, float push, bool enabled, float cap) {
    Type t = value_type(on, cap); if (!enabled) t = off_type(t, on);
    const bool arrows = can_left || can_right; const float ah = cap * 1.15f, aw = Kit::wide(P_arrow, ah), gap = cap * .55f, x1 = arrows ? right - (aw + gap) * on : right;
    const float w = k.text(x1, cy + cap * .5f, value, t, kRight, room - 2 * (aw + gap));
    if (on > .01f && arrows) {
        Art a; a.shadow = .9f; a.heat = .35f; a.alpha = on * (can_right && enabled ? 1.f : .22f); if (!can_right) a.heat = 0; k.piece(P_arrow, right - aw * .5f + std::max(push, 0.f) * cap * .35f, cy, ah, a);
        a.mirror = true; a.alpha = on * (can_left && enabled ? 1.f : .22f); a.heat = can_left ? .35f : 0; k.piece(P_arrow, x1 - w - gap - aw * .5f + std::min(push, 0.f) * cap * .35f, cy, ah, a);
    }
}
void scroll(Kit &k, const Box &b, float from, float part, float alpha) {
    if (part >= .999f) return;
    k.fill(b, hex(0x000000, .55f * alpha), b.w * .5f); const float h = std::max(b.h * part, b.w * 3), y = b.y + (b.h - h) * std::clamp(from / std::max(1 - part, .001f), 0.f, 1.f);
    Plate p; p.cut = b.w * .45f; p.bevel = b.w * .3f; p.bare = .6f; p.rust = .2f; p.alpha = alpha; p.shadow = 0; k.plate({b.x - 2, y, b.w + 4, h}, p);
}

float hints_width(const std::vector<Hint> &h, float size) {
    const Type t = hint_type(size * .45f); float w = 0;
    for (const Hint &i : h) w += Kit::prompt_width(i.cell, i.label, size) + (i.cell2 >= 0 ? size * 1.06f : 0) + (i.what.empty() ? 0 : size * .20f + Kit::width(i.what, t)) + size * .92f;
    return h.empty() ? 0 : w - size * .92f;
}
void hints(Kit &k, float x, float cy, const std::vector<Hint> &h, float size, Side side, float alpha, float shade) {
    if (h.empty()) return;
    Type t = hint_type(size * .45f); t.col.a = alpha; const float w = hints_width(h, size); x -= side == kMiddle ? w / 2 : side == kRight ? w : 0;
    if (shade > 0) k.dark(x + w / 2, cy, w * 1.34f + size * 4, size * 4.2f, .80f * shade * alpha);
    const float all = alpha;
    for (const Hint &i : h) {
        alpha = i.blinks ? all * (.66f + .34f * std::sin((float)k.now() * 6)) : all; t.col.a = alpha;      /* it keeps its place */
        x += k.prompt(i.cell, i.label, x, cy, size, alpha); if (i.cell2 >= 0) x += size * .06f + k.prompt(i.cell2, "", x + size * .06f, cy, size, alpha);
        if (!i.what.empty()) x += size * .20f + k.text(x + size * .20f, cy + t.cap * .5f, i.what, t);
        x += size * .92f;
    }
}
} // namespace tkkit

namespace tkkit {
float tag(Kit &k, float cx, float cy, std::string_view text, float cap, float heat, float alpha, float room) {
    Type t; t.face = kStrong; t.cap = cap; t.caps = true; t.track = .05f; t.col = heat > .5f ? hex(0xFFF3DF, alpha) : hex(0xD8CFC0, alpha); t.shadow = 1; const float w0 = Kit::width(text, t), w = room > 0 ? std::min(w0, room) : w0, W = w + cap * 1.7f, h = cap * 1.95f;
    Plate p; p.cut = cap * .28f; p.bevel = cap * .15f; p.bare = 0; p.rust = .5f; p.heat = heat; p.alpha = alpha; p.shadow = .9f; k.plate({cx - W / 2, cy - h / 2, W, h}, p);
    k.text(cx, cy + cap * .5f, text, t, kMiddle, w + 1); return W;
}

/* What was mixed with black gets its own colour back and the share it had. */
static void lift(tklayer::Pixels &p) {
    for (size_t i = 0; i + 3 < p.d.size(); i += 4) {
        unsigned char *c = &p.d[i]; const float top = (float)std::max({c[0], c[1], c[2]}), a = std::clamp((top - 5) / 34.f, 0.f, 1.f), s = a * a * (3 - 2 * a);
        if (s < 1) { const float up = 1 / std::max(s, .12f); for (int j = 0; j < 3; ++j) c[j] = (unsigned char)std::min(255.f, (float)c[j] * up); c[3] = (unsigned char)std::lround(s * (float)c[3]); }
    }
}

const Shelf::Pic &Shelf::get(Kit &k, const std::string &path, bool on_black) {
    static const Pic none; if (path.empty()) return none;
    ++turn_; int id = 0; tklayer::Pixels p;
    if (files_.get(id, p) && id >= 0 && (size_t)id < e_.size() && e_[(size_t)id].state == 1) {       /* one a call: an upload takes its time */
        Entry &e = e_[(size_t)id]; e.state = p.d.empty() ? -1 : 2;
        if (!p.d.empty() && e.on_black) lift(p);
        if (!p.d.empty()) e.pic = {k.texture(p.w, p.h, 4, p.d.data(), true), p.w, p.h, k.now()};
    }
    for (Entry &e : e_) if (e.path == path) { e.used = turn_; return e.pic; }
    size_t at = e_.size();
    if (e_.size() >= keep_) {
        uint64_t old = 0;
        for (size_t i = 0; i < e_.size(); ++i) if (e_[i].state != 1 && turn_ - e_[i].used > keep_ * 4 && (!old || e_[i].used < old)) { old = e_[i].used; at = i; }
        if (at == e_.size() && e_.size() >= keep_ * 2) {
            old = 0;
            for (size_t i = 0; i < e_.size(); ++i) if (e_[i].state != 1 && (!old || e_[i].used < old)) { old = e_[i].used; at = i; }
        }
    }
    if (at == e_.size()) e_.emplace_back();
    Entry &e = e_[at]; k.drop(e.pic.tex); e = {path, {}, 1, turn_, on_black}; files_.ask((int)at, tklayer::fs::u8path(path)); return none;
}
void Shelf::release(Kit &k, bool lost) {
    int id = 0; tklayer::Pixels p; while (files_.get(id, p)) if (id >= 0 && (size_t)id < e_.size() && e_[(size_t)id].state == 1) e_[(size_t)id].state = 0;
    bool busy = false; for (Entry &e : e_) { if (!lost) k.drop(e.pic.tex); e.pic = {}; if (e.state == 1) busy = true; else { e.state = 0; e.path.clear(); e.used = 0; } }
    if (!busy) e_.clear();
}
} // namespace tkkit
