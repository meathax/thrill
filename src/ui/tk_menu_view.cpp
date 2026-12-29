/* PC SETTINGS at window resolution. What there is to show comes as plain data (tk_menu_view.h); it is
 * drawn with the pen of the game's own screens (tk_kit.h), over the picture it changes: the panel
 * keeps to one side, what a setting does stays in view beside it.
 *
 * Units: the menu lays itself out on a canvas VW x VH of its own, which the player's menu size,
 * and a small window, make smaller than the window's 3840 x 2160.
 */
#include "tk_menu_view.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "../remaster/tk_kit_parts.h"
#include "tk_menu_paint.h"
#include "tk_settings.h"

namespace tkmenu {
namespace {
using namespace tkkit;

struct Live { int id = 0; float on = 0, slide = 0; unsigned used = 0; };
struct Memory {
    double now = 0; bool warm = false; unsigned turn = 0;
    int page = -1, chosen = 0; float scroll = 0, goal = 0, wheel = 0;
    Pointer at; std::vector<Live> rows; float tab[8] = {}, card_h = 0, list_h = 0, S = 1;
    std::vector<Spot> spots;
};
Memory g_m;

/* Where things go. */
struct Place {
    float S = 1, VW = 3840, VH = 2160, x0 = 0, canvas = 3840, sy = 0; bool wide = true; float T = 1, pitch = 103;
    float px = 130, pw = 2380, sign_y = 190, tabs_y = 412, top = 520, bottom = 1890, hints_y = 2010; Box side;
};
Place place(const Model &m, float W, float unit) {
    Place p; const float small = unit < .46f ? std::min(.46f / unit, 1.35f) : 1;          /* below 1000 lines the words need more of them */
    p.S = std::clamp(m.size * small, .7f, 1.6f); p.VW = W / p.S; p.VH = 2160 / p.S; p.T = std::clamp(m.text_size, .8f, 1.5f); p.pitch = 103 * std::max(p.T, .92f);
    const float safe = std::clamp(m.safe_area, 0.f, .1f); p.sy = safe * p.VH; const float sx = safe * p.VW;
    p.canvas = std::min(p.VW, p.VH * 1.9f); p.x0 = (p.VW - p.canvas) / 2; p.wide = p.VW / p.VH > 1.55f && p.canvas * .62f * .455f / (40 * p.T) > 18.5f;      /* large words need the whole width */
    p.px = p.wide ? p.x0 + std::max(130.f, sx - p.x0) : std::max(84.f, sx); p.pw = p.wide ? std::min(2380.f, p.canvas * .62f) : p.VW - 2 * p.px;
    p.sign_y += p.sy; p.tabs_y += p.sy; p.top += p.sy; p.hints_y = p.VH - 150 - p.sy; p.bottom = p.hints_y - 120;
    if (!p.wide && p.VH < 1900) { const float up = std::min((1900 - p.VH) * .3f, 70.f); p.sign_y -= up; p.tabs_y -= up * 1.5f; p.top -= up * 1.7f; }      /* few lines, large words: the list needs the room */
    if (m.saves) p.top = p.sign_y + 170;
    if (p.wide) { const float x = p.px + p.pw + 110; p.side = {x, 0, p.x0 + p.canvas - std::max(110.f, sx - p.x0) - x, 0}; }
    return p;
}

Type say(const Model &m, Type t) { if (m.contrast && t.col.r + t.col.g + t.col.b > 1.2f) t.col = {1, 1, 1, t.col.a}; return t; }
Type off(const Model &m, Type t, float on) { t = off_type(t, on); if (m.contrast) t.col = hex(0xB9B4AC, t.col.a); return t; }
constexpr Col kWarn = hex(0xFF8A5C), kGood = hex(0xBFE07A), kNote = hex(0xE0A85A);
Col tone(Tone t) { return t == Tone::Warn ? kWarn : t == Tone::Good ? kGood : hex(0xD8CFC0); }
float gone(double now, double since, float sec) { return (float)std::clamp((now - since) / (double)sec, 0.0, 1.0); }

/* What a spot covers: the pen's units are the menu's own, the pointer's are the window's. */
void spot(const Kit &k, const Box &b, Hit h, int row = 0, int option = 0) {
    g_m.spots.push_back({k.hit_box(b), h, row, option});
}


float draw_prompt(Kit &k, const Prompt &b, float x, float cy, float size, float alpha = 1) { return b.cell < 0 && b.label.empty() ? 0 : k.prompt(b.cell, b.label, x, cy, size, alpha); }
float prompt_wide(const Prompt &b, float size) { return b.cell < 0 && b.label.empty() ? 0 : Kit::prompt_width(b.cell, b.label, size); }
void prompt_mid(Kit &k, const Prompt &b, float cx, float cy, float size, float alpha = 1) { draw_prompt(k, b, cx - prompt_wide(b, size) / 2, cy, size, alpha); }
const Hint *hint_of(const Model &m, Act a) { for (const Hint &h : m.hints) if (h.act == a) return &h; return nullptr; }

Live &live(int id, bool chosen) {
    for (Live &l : g_m.rows) if (l.id == id) { l.used = g_m.turn; return l; }
    g_m.rows.push_back({id, chosen ? 1.f : 0.f, -1, g_m.turn}); return g_m.rows.back();
}

/* ---- the rows ----------------------------------------------------------------------------------- */
float row_high(const Row &r, const Place &p) { return r.widget == Widget::Hero ? 236 * std::max(p.T, 1.f) : p.pitch; }

/* A big word on a plate of its own; the present one is hot. */
void big(Kit &k, const Box &b, const std::string &word, const char *sub, float lit, float on) {
    Plate q; q.cut = 22; q.bevel = 9; q.bare = 0; q.rust = .5f; q.heat = lit * (.62f + .2f * on); q.tint = mix(hex(0x8C8884), hex(0xFFFFFF), lit); k.plate(b, q);
    if (on * lit > .02f) k.frame({b.x - 9, b.y - 9, b.w + 18, b.h + 18}, 4, hex(0xFFB066, .85f * on * lit), 27);
    k.text(b.cx(), b.y + b.h * (sub ? .50f : .62f), word, entry_type(lit, 58), kMiddle, b.w - 120); if (sub) { Type n = note_type(30); n.col = mix(hex(0x9A9184), hex(0xF3DCC0), lit); k.text(b.cx(), b.y + b.h * .80f, sub, n, kMiddle, b.w - 80); }
}

void binding(Kit &k, const Model &m, const Place &p, const Row &r, const Binding &b, float x, float right, float y, float on) {
    const float size = 74 * std::min(p.T, 1.15f), key = right - p.pw * .085f, pad = right - p.pw * .275f, w = p.pw * .17f;
    if (on > .02f) { const float cx = r.option == 1 ? key : pad; k.fill({cx - w / 2, y - 41, w, 82}, hex(0x1A0805, .78f * on), 14); k.frame({cx - w / 2, y - 41, w, 82}, 3, hex(0xFFB066, .8f * on), 14); }
    float at = x; at += draw_prompt(k, b.game, at, y, size * .92f, b.held ? 1.f : .9f) + 30; if (b.held) k.glow(x + size * .46f, y, 210, 210, hex(0xFF6A18, .75f));
    const Type t = say(m, label_type(on, 40 * p.T)); const float end = pad - w / 2 - 20, does = b.action.empty() ? end : at + std::max(Kit::width("Triangle", t), Kit::width("Square", t)) + 34;
    k.text(at, y + 20 * p.T, b.name.empty() ? r.label : b.name, t, kLeft, std::min(end, does) - at - (b.action.empty() ? 0 : 14));
    if (!b.action.empty()) { Type n = note_type(34 * p.T); n.col = mix(hex(0xC9A06A), hex(0xFFE2B8), on); k.text(does, y + 17 * p.T, b.action, n, kLeft, end - does); }
    for (int i = 0; i < 2; ++i) {
        const Prompt &v = i ? b.key : b.pad; const bool twice = i ? b.key_twice : b.pad_twice, changed = i ? b.key_changed : b.pad_changed; const float cx = i ? key : pad;
        if (v.cell < 0 && v.label.empty()) { Type n = note_type(34 * p.T); n.col = hex(0x9A9184); k.text(cx, y + 16 * p.T, "Not set", n, kMiddle, w - 20); } else prompt_mid(k, v, cx, y, size);
        if (changed || twice) { const float at = std::min(cx + prompt_wide(v, size) / 2 + 12, cx + w / 2 - 20); k.fill({at, y - 34, 14, 14}, twice ? hex(0xFF4A2A) : kGold, 7); }
        spot(k, {cx - w / 2, y - 47, w, 94}, Hit::Option, r.id, i);
    }
}

void row(Kit &k, const Model &m, const Place &p, const Row &r, Live &l, float y, bool chosen, double now) {

    const float on = l.on, cap = 40 * p.T, x = p.px + 100, right = p.px + p.pw - 106, room = p.pw * .455f; const Box all{p.px + 40, y - p.pitch * .46f, p.pw - 100, p.pitch * .92f};
    const float push = !m.calm && m.moved_row == r.id ? (float)m.moved_dir * (1 - gone(now, m.moved_since, .16f)) : 0, no = m.refused_row == r.id ? 1 - gone(now, m.refused_since, .28f) : 0;
    float shake = 0; if (no > 0 && !m.calm) shake = std::sin(no * 26) * 13 * no;
    k.push(shake, 0);
    // Anchor focus immediately, even while the iron plate catches up.
    if (chosen && r.widget != Widget::Hero)
        k.fill({all.x + 20, y - all.h * .27f, 7, all.h * .54f}, m.contrast ? hex(0xFFFFFF) : kGold, 3);
    if (no > 0) k.fill(all, hex(0xB01208, .35f * no), 12);
    spot(k, all, Hit::Row, r.id, 0);
    if (r.widget == Widget::Hero) {
        const float h = 176 * std::max(p.T, 1.f), g = 36, w = (p.pw - 168 - g) / 2; static const char *const subs[2] = {"The picture of the PlayStation", "Rebuilt art, light and effects"}; g_m.spots.pop_back();
        for (int i = 0; i < 2 && i < (int)r.options.size(); ++i) {
            const Box b{p.px + 84 + (float)i * (w + g), y - h / 2, w, h}; const float lit = i ? l.slide : 1 - l.slide;
            big(k, b, r.options[(size_t)i].text, r.id == ROW_VID_PRESENTATION ? subs[i] : nullptr, lit, on); spot(k, b, Hit::Option, r.id, i);
        }
        k.pop(); return;
    }
    if (r.widget == Widget::Binding) { const int i = r.id - ROW_CTL_BIND; const Binding *b = nullptr; for (const Binding &v : m.bindings) if (v.button == i) b = &v; if (b) { binding(k, m, p, r, *b, x, right, y, on); k.pop(); return; } }
    if (r.flags & kChanged) k.fill({x - 34, y - 6, 12, 12}, kGold, 6);
    Type t = label_type(on, cap); if (r.flags & kDanger) t.col = mix(hex(0xE58A78), hex(0xFFE3D8), on); t = r.enabled ? say(m, t) : off(m, t, on);
    k.text(x, y + cap / 2, r.label, t, kLeft, r.widget == Widget::Action && r.value.empty() ? p.pw - 330 : room); Type v = r.enabled ? say(m, value_type(on, cap)) : off(m, value_type(on, cap), on);
    if (!r.enabled) { Art a; a.shadow = .5f; a.tint = hex(0xA8A29A); a.alpha = .8f; k.piece(P_lock, x + std::min(Kit::width(r.label, t), room) + 46, y - 2, 46, a); }
    switch (r.widget) {
    case Widget::Choice: {
        const int n = (int)r.options.size(); const bool less = n > 1, more = n > 1; const std::string &word = r.value.empty() && r.option >= 0 && r.option < n ? r.options[(size_t)r.option].text : r.value;
        const bool pips = n > 1 && n <= 12 && on > .01f && r.enabled; const float ny = pips ? y - 5 * on : y; chooser(k, right, ny, room, word, on, less, more, push, r.enabled, cap);
        const float ah = cap * 1.15f, aw = Kit::wide(P_arrow, ah), gap = cap * .55f, x1 = right - (aw + gap), w = std::min(Kit::width(word, value_type(1, cap)), room - 2 * (aw + gap));
        if (pips) for (int i = 0; i < n; ++i) { const float px = x1 - w / 2 + ((float)i - (float)(n - 1) / 2) * 24; const bool here = i == r.option; k.fill({px - 6, y + 31, 12, 5}, here ? hex(0xFFE2B8, on) : hex(i == r.standard ? 0xE0A85A : 0x8E7A66, .75f * on), 2); }
        if (r.enabled && n > 1) { spot(k, {right - aw - 24, all.y, aw + 48, all.h}, Hit::More, r.id, 0); spot(k, {x1 - w - gap - aw - 24, all.y, aw + 48, all.h}, Hit::Less, r.id, 0); }
        break; }
    case Widget::Toggle: {
        const float high = 54 * std::min(p.T, 1.2f), w = high * 2.05f; toggle(k, right, y, l.slide, on, r.enabled, high); k.text(right - w - 36, y + cap / 2, l.slide > .5f ? "On" : "Off", v, kRight); spot(k, {right - w - 20, all.y, w + 40, all.h}, Hit::Option, r.id, r.on ? 0 : 1); break; }
    case Widget::Slider: {
        const float w = p.pw * .29f, vw = std::max(p.pw * .078f, Kit::width("100 %", value_type(1, cap)) + 38); const Box b{right - vw - w, y - 19, w, 38}; slider(k, b, l.slide, on, (float)(r.id % 17), r.enabled);
        if (r.standard_fraction > 0 && r.standard_fraction < 1) k.fill({b.x + 19 + r.standard_fraction * (b.w - 38) - 2.5f, b.y - 17, 5, 9}, fade(kNote, .55f + .45f * on), 0);
        k.text(right, y + cap / 2, r.value, v, kRight, vw + 40); spot(k, {b.x - 30, all.y, b.w + 60, all.h}, Hit::Slider, r.id, 0); break; }
    case Widget::Action: {
        Art a; a.heat = .35f * on; a.alpha = .35f + .65f * on; a.shadow = .9f; if (!r.enabled) { a.tint = hex(0x777777); a.heat = 0; } const float ah = cap * 1.1f; k.piece(P_arrow, right - Kit::wide(P_arrow, ah) / 2 + on * 6, y, ah, a);
        if (!r.value.empty()) k.text(right - Kit::wide(P_arrow, ah) - 30, y + cap / 2, r.value, v, kRight, room); break; }
    default: break;
    }
    k.pop();
}

struct Spread { std::vector<float> y; std::vector<float> head; float high = 0; };      /* the rows' middles and the headings' in the list */
Spread spread(const Model &m, const Place &p) {
    Spread s; s.y.assign(m.rows.size(), 0); s.head.assign(m.groups.size(), -1); float y = 56; bool first = true;
    for (size_t g = 0; g < m.groups.size(); ++g) {
        const Group &q = m.groups[g]; if (q.count <= 0) continue; if (!first) y += 30; first = false;
        if (!q.title.empty()) { s.head[g] = y; y += 78; if (!q.note.empty()) y += 40; }
        for (int i = q.first; i < q.first + q.count && i < (int)m.rows.size(); ++i) { const float h = row_high(m.rows[(size_t)i], p); s.y[(size_t)i] = y - 46 + 47 + h / 2 - 47; y += h; }
    }
    s.high = y + 14; return s;
}

void list(Kit &k, const Model &m, const Place &p, const Box &b, float dt, double now) {
    Memory &g = g_m; const Spread s = spread(m, p); const float view = b.h, most = std::max(0.f, s.high - view); const bool sel = m.selected >= 0 && m.selected < (int)m.rows.size();
    const bool fresh = m.page != g.page || !g.warm; if (fresh) { g.page = m.page; g.goal = 0; g.at.set = false; g.wheel = m.wheel; }
    g.goal += (m.wheel - g.wheel) * p.pitch; g.wheel = m.wheel;
    if (sel && m.follow) {
        const Row &r = m.rows[(size_t)m.selected]; const float h = row_high(r, p) / 2, y = s.y[(size_t)m.selected]; float up = y - h - 40; for (size_t i = 0; i < m.groups.size(); ++i) if (m.groups[i].first == m.selected && s.head[i] >= 0) up = s.head[i] - 50;
        g.goal = std::clamp(g.goal, std::min(y + h + 60 - view, up), std::max(up, 0.f));
    }
    g.goal = std::clamp(g.goal, 0.f, most); g.scroll = fresh || m.calm || (m.follow && std::abs(g.goal - g.scroll) > view * .65f) ? g.goal : follow(g.scroll, g.goal, dt, .06f);
    const float in = m.page_since > 0 && !m.calm ? ease(gone(now, m.page_since, .20f)) : 1, slide = (1 - in) * 150 * (float)m.page_dir;
    k.clip({b.x - 110, b.y + 10, b.w + 220, b.h - 20}, 46); k.push(slide, b.y - g.scroll, 1, 0, 0, in);
    if (sel) {
        const Row &r = m.rows[(size_t)m.selected]; const float y = s.y[(size_t)m.selected], h = p.pitch * .92f; const bool plate = r.widget != Widget::Hero;
        if (m.calm || (g.at.set && std::abs(g.at.at.cy() - y) > view * .65f)) g.at.set = false;
        const float refused = m.refused_row == r.id && !m.calm ? 1 - gone(now, m.refused_since, .28f) : 0; g.at.to({p.px + 40 + std::sin(refused * 26) * 13 * refused, y - h / 2, p.pw - 100, h}, m.calm ? 1.f : dt, plate); if (plate) chosen(k, g.at, 0, true);
    }
    for (size_t i = 0; i < m.groups.size(); ++i) {
        const Group &q = m.groups[i]; if (s.head[i] < 0 || q.count <= 0) continue; const float y = s.head[i]; if (y + 130 < g.scroll || y - 60 > g.scroll + view) continue;
        Type t = hint_type(32 * std::min(p.T, 1.2f)); t.col = m.contrast ? hex(0xFFD089) : kNote; const float x = p.px + 84, x1 = x + Kit::width(q.title, t) + 34; k.text(x, y + 14, q.title, t);
        const bool two = q.first < (int)m.rows.size() && m.rows[(size_t)q.first].widget == Widget::Binding; const float right = p.px + p.pw - 106, end = two ? right - p.pw * .38f : p.px + p.pw - 90; if (end > x1) k.fade_x({x1, y + 1, end - x1, 2.5f}, hex(0xE0A85A, .5f), hex(0xE0A85A, 0));
        if (two) { Type c = hint_type(27); c.col = hex(0xA79D8E); k.text(right - p.pw * .275f, y + 12, "Controller", c, kMiddle, p.pw * .17f); k.text(right - p.pw * .085f, y + 12, "Keyboard", c, kMiddle, p.pw * .17f); }
        if (!q.note.empty()) { Type n = note_type(29 * std::min(p.T, 1.2f)); n.col = hex(0xA79D8E); k.text(x, y + 60, q.note, m.contrast ? say(m, n) : n, kLeft, p.pw - 200); }
    }
    for (size_t i = 0; i < m.rows.size(); ++i) {
        const Row &r = m.rows[i]; const bool on = (int)i == m.selected; Live &l = live(r.id, on); const float to = r.widget == Widget::Slider ? r.fraction : r.on ? 1.f : 0.f;
        l.on = m.calm ? (on ? 1.f : 0.f) : follow(l.on, on ? 1.f : 0.f, dt, .045f); l.slide = l.slide < 0 || m.calm || m.mouse.grab == r.id ? to : follow(l.slide, to, dt, .05f);
        const float y = s.y[i], h = row_high(r, p); if (y + h < g.scroll || y - h > g.scroll + view) continue;
        row(k, m, p, r, l, y, on, now);
    }
    k.pop(); k.unclip();
    if (most > 1) scroll(k, {b.x + b.w - 38, b.y + 60, 14, b.h - 120}, g.scroll / s.high, view / s.high);
}

/* ---- what the chosen row is about --------------------------------------------------------------- */
void bolts(Kit &k, float x, float cy, Cost c, float high) { for (int i = 0; i < 3; ++i) { const bool on = i < (int)c; Art a; a.heat = on ? .75f : 0; a.tint = on ? hex(0xFFFFFF) : hex(0x5E5E5E); k.piece(P_bolt1, x + (high * 1.24f) * (float)i, cy, high, a); } }
void card(Kit &k, const Model &m, const Place &p, const Row *r, const Box &box, float dt, double now) {
    if (!r) return; const float T = std::min(p.T, 1.25f), in = m.calm ? 1 : ease(gone(now, m.selected_since, .16f)), w = box.w - 140; const bool light = r->id == ROW_VID_PATH || (r->id >= ROW_VID_LIGHT && r->id <= ROW_VID_FOG);
    Type h = entry_type(1, 54 * T); h.halo.a = 0; const Type n = say(m, note_type(35 * T)); const float lead = 54 * T; Type e = label_type(0, 32 * T); e.col = hex(0xF0B070); Type z = e; z.col = kWarn; Type li = note_type(30 * T); li.col = hex(0xA79D8E);
    const auto lines = Kit::wrap(r->about, n, w); const auto why = r->enabled || r->why.empty() ? std::vector<std::string>{} : Kit::wrap(r->why, z, w - 70); const auto eff = r->effect.empty() || !why.empty() ? std::vector<std::string>{} : Kit::wrap(r->effect, e, w); const auto lit = light && !m.lighting.empty() && p.wide ? Kit::wrap(m.lighting, li, w) : std::vector<std::string>{};
    struct Tag { std::string s; float heat; }; std::vector<Tag> tags; if (!r->standard_text.empty() && r->widget != Widget::Binding) tags.push_back({"Default: " + r->standard_text, 0}); if (r->flags & kPreview) tags.push_back({"15 s trial", 0}); if (r->flags & kRestart) tags.push_back({"Restart", .8f}); if (r->flags & kAfterClosing) tags.push_back({"Seen after closing", 0}); if (r->flags & kConfirm) tags.push_back({"Asks first", 0});
    const float tc = 25 * T; std::vector<float> tw; float line = 0; int tag_rows = tags.empty() ? 0 : 1; for (const Tag &t : tags) { Type q; q.face = kStrong; q.cap = tc; q.caps = true; q.track = .05f; const float a = std::min(Kit::width(t.s, q), w - tc * 1.7f) + tc * 1.7f; if (line > 0 && line + a > w) { ++tag_rows; line = 0; } line += a + 20; tw.push_back(a); }
    const bool foot = r->cost != Cost::None; const float need = 172 + (float)lines.size() * lead + (why.empty() ? 0 : 34 + (float)why.size() * 48 * T) + (eff.empty() ? 0 : 34 + (float)eff.size() * 48 * T) + (lit.empty() ? 0 : 30 + (float)lit.size() * 44 * T) + (foot ? 78 : 0) + (float)tag_rows * 66 + 60;
    Box c = box; if (p.wide) { float &ch = g_m.card_h; const float to = std::clamp(need, 380.f, box.h); ch = ch <= 0 || m.calm ? to : follow(ch, to, dt, .06f); c = {box.x, box.y + box.h - ch, box.w, ch}; }
    panel(k, c, 1, true, m.contrast ? .05f : .28f); k.clip({c.x, c.y + 8, c.w, c.h - 16}); k.push(0, (1 - in) * 14, 1, 0, 0, .25f + .75f * in);
    const float x = c.x + 70; float y = c.y + 70 + h.cap; float room = w; if (!p.wide) { float tx = c.x + c.w - 60; for (size_t i = tags.size(); i-- > 0;) { tag(k, tx - tw[i] / 2, c.y + 78, tags[i].s, tc, tags[i].heat, 1, w); tx -= tw[i] + 18; } if (foot) { bolts(k, tx - 120, c.y + 78, r->cost, 34); tx -= 170; } room = tx - x - 30; }
    k.text(x, y, r->label, h, kLeft, room); y += 34; rule(k, c.cx(), y, c.w - 120); y += 30;
    const int most = p.wide ? 99 : std::max(1, (int)((c.y + c.h - 30 - y - (why.empty() && eff.empty() ? 0 : 50 * T)) / lead)); y += k.paragraph({x, y, w, 900}, r->about, n, lead, kLeft, most);
    if (!why.empty()) { y += 34; Art a; a.tint = hex(0xFFC0A0); k.piece(P_lock, x + 22, y + 18, 44, a); y += k.paragraph({x + 70, y, w - 70, 400}, r->why, z, 48 * T, kLeft, p.wide ? 9 : 1); }
    if (!eff.empty()) { y += 34; y += k.paragraph({x, y, w, 400}, r->effect, e, 48 * T, kLeft, p.wide ? 9 : 1); }
    if (!lit.empty()) { y += 30; y += k.paragraph({x, y, w, 400}, m.lighting, li, 44 * T); }
    if (p.wide) {
        float fy = c.y + c.h - 66 - 66 * (float)std::max(tag_rows - 1, 0);
        if (foot) { Type s = hint_type(27 * T); s.col = hex(0xB4A999); const float cy = fy - (tag_rows ? 76 : 0); k.text(x, cy + s.cap / 2, "Graphics card", s); bolts(k, x + Kit::width("Graphics card", s) + 56, cy, r->cost, 38); static const char *const word[] = {"", "light", "medium", "heavy"}; Type u = note_type(29 * T); u.col = hex(0xB4A999); k.text(x + Kit::width("Graphics card", s) + 186, cy + u.cap / 2, word[(int)r->cost], u); }
        float tx = x; for (size_t i = 0; i < tags.size(); ++i) { if (tx > x && tx + tw[i] > x + w) { tx = x; fy += 66; } tag(k, tx + tw[i] / 2, fy, tags[i].s, tc, tags[i].heat, 1, w - tc * 1.7f); tx += tw[i] + 20; }
    }
    k.pop(); k.unclip();
}

/* ---- beside the list: the pads, the slots -------------------------------------------------------- */
void ring(Kit &k, float cx, float cy, float r, float thick, Col c) { k.frame({cx - r, cy - r, 2 * r, 2 * r}, thick, c, -1); }
void pads(Kit &k, const Model &m, const Place &p, const Box &b) {
    float y = b.y; const float gap = 18;
    if (!m.seats.empty()) {
        const int n = (int)m.seats.size(); const float w = (b.w - gap * (float)(n - 1)) / (float)n, h = 118;
        for (int i = 0; i < n; ++i) {
            const Seat &s = m.seats[(size_t)i]; const Box a{b.x + (float)i * (w + gap), y, w, h}; Plate q; q.cut = 14; q.bevel = 6; q.bare = 0; q.heat = s.shown ? .72f : 0; q.tint = s.shown ? hex(0xFFFFFF) : hex(0x8E8A86); k.plate(a, q);
            k.text(a.cx(), y + 52, s.name.empty() ? "Player " + std::to_string(i + 1) : s.name, say(m, label_type(s.shown ? 1.f : .2f, 30)), kMiddle, w - 24); Type d = note_type(26); d.col = s.lost ? kWarn : s.shown ? hex(0xF3DCC0) : hex(0xA79D8E);
            k.text(a.cx(), y + 94, s.lost ? "Unplugged" : !s.device.empty() ? s.device : s.keyboard ? "Keyboard" : s.connected ? "Controller" : "Nobody", d, kMiddle, w - 24); spot(k, a, Hit::Seat, 0, i);
        }
        y += h + 34;
    }
    const float h = std::min(b.y + b.h - y, 590.f); if (h < 420) return; const Box c{b.x, y, b.w, h}; panel(k, c, 1, false, m.contrast ? .05f : .28f); const float cx = c.cx(), s = std::min(c.w / 770, h / 590); const PadTest &t = m.pad;
    Type d = hint_type(27); d.col = hex(0xB4A999); k.text(cx, c.y + 48, t.connected && !t.device.empty() ? t.device : "No controller", d, kMiddle, c.w - 80);
    auto button = [&](int i, float dx, float dy, float size) {
        for (const Binding &v : m.bindings) if (v.button == i) { const bool held = v.held || (t.game >> i & 1); const float X = cx + dx * s, Y = c.y + c.h * .5f + dy * s; if (held) k.glow(X, Y, size * 3.1f * s, size * 3.1f * s, hex(0xFF6A18, .9f)); const Prompt &g = v.pad.cell >= 0 || !v.pad.label.empty() ? v.pad : v.game; prompt_mid(k, g, X, Y, size * s, held ? 1.f : .72f); }
    };
    button(TK_BTN_L2, -262, -168, 84); button(TK_BTN_L1, -262, -88, 84); button(TK_BTN_R2, 262, -168, 84); button(TK_BTN_R1, 262, -88, 84);
    button(TK_BTN_UP, -262, 18, 78); button(TK_BTN_LEFT, -334, 86, 78); button(TK_BTN_RIGHT, -190, 86, 78); button(TK_BTN_DOWN, -262, 154, 78);
    button(TK_BTN_TRIANGLE, 262, 18, 78); button(TK_BTN_SQUARE, 190, 86, 78); button(TK_BTN_CIRCLE, 334, 86, 78); button(TK_BTN_CROSS, 262, 154, 78);
    button(TK_BTN_SELECT, -70, 218, 70); button(TK_BTN_START, 70, 218, 70);
    /* the stick in its gate, and where it starts to count */
    const float X = cx, Y = c.y + c.h * .5f + 28 * s, R = 118 * s; Art a; a.shadow = .8f; k.piece(P_socket, X, Y, R * 2.45f, a); if (t.dead > 0) ring(k, X, Y, R * t.dead, 2.5f, hex(0xE0A85A, .55f)); if (t.enter > 0) ring(k, X, Y, R * t.enter, 3, hex(0xFFB066, .85f));
    const float len = std::hypot(t.x, t.y), f = len > 1 ? 1 / len : 1; Art q; q.shadow = 1; q.heat = t.stick ? .32f : 0; if (t.stick) k.glow(X + t.x * f * R * .8f, Y + t.y * f * R * .8f, 260 * s, 260 * s, hex(0xFF6A18, .6f)); k.piece(P_bolt0, X + t.x * f * R * .8f, Y + t.y * f * R * .8f, 96 * s, q);
    for (int i = 0; i < 2; ++i) { const float v = std::clamp(i ? t.rt : t.lt, 0.f, 1.f), w = 118 * s, x = X + (i ? 28 * s : -28 * s - w), y1 = c.y + c.h * .5f - 168 * s; k.tube({x, y1 - 13 * s, w, 26 * s}, v, 3.f + (float)i, v >= t.press && t.press > 0 ? .35f : 0); if (t.press > 0) k.fill({x + w * t.press - 2, y1 - 24 * s, 4, 48 * s}, hex(0xFFB066, .8f)); }
}
void slots(Kit &k, const Model &m, const Place &p, const Box &b) {
    const int n = (int)m.slots.size(); if (!n) return; const float gap = 26, h = std::min(214.f, (b.h - gap * (float)(n - 1)) / (float)n); if (h < 130) return; float y = b.y + b.h - (h + gap) * (float)n + gap;
    for (const Slot &s : m.slots) {
        const Box a{b.x, y, b.w, h}; panel(k, a, 1, false, m.contrast ? .05f : .28f); if (s.active) { k.frame({a.x - 5, a.y - 5, a.w + 10, a.h + 10}, 5, hex(0xFF9A48, .95f), 29); k.glow(a.cx(), a.y + a.h, a.w * 1.1f, 220, hex(0xFF5A10, .22f)); }
        Type t = entry_type(s.active ? 1.f : .3f, 46); t.halo.a *= .5f; const std::string mark = s.damaged ? "Damaged" : s.recovered ? "Recovered" : s.autosaved ? "Autosave" : s.active ? "Active" : ""; float room = a.w - 100; if (!mark.empty()) { Type q; q.face = kStrong; q.cap = 25; q.caps = true; q.track = .05f; const float w = Kit::width(mark, q) + 25 * 1.7f; tag(k, a.x + a.w - 40 - w / 2, y + 58, mark, 25, s.damaged || s.active ? .8f : 0); room -= w + 20; }
        k.text(a.x + 50, y + 78, s.title, t, kLeft, room); Type d = say(m, note_type(32)); if (s.damaged) d.col = kWarn; k.text(a.x + 50, y + 132, s.used ? s.detail : s.detail.empty() ? "Empty" : s.detail, d, kLeft, a.w - 100); if (h > 180 && !s.when.empty()) { Type w = note_type(28); w.col = hex(0xA79D8E); k.text(a.x + 50, y + 178, s.when, w, kLeft, a.w - 100); }
        spot(k, a, Hit::Slot, 0, s.number - 1); y += h + gap;
    }
}

/* ---- buttons, questions, notes ------------------------------------------------------------------- */
void strip(Kit &k, const Model &m, const Place &p, float cx, float room, const std::vector<const Hint *> &all) {
    std::vector<const Hint *> h = all; float size = 72 * std::min(p.T, 1.2f); auto wide_ = [&](const Hint &i) { const Type t = hint_type(size * .45f); const float a = prompt_wide(i.prompt, size) + (i.prompt2.cell >= 0 || !i.prompt2.label.empty() ? size * .06f + prompt_wide(i.prompt2, size) : 0); return a + (i.text.empty() ? 0 : size * .20f + Kit::width(i.text, t)); };
    h.erase(std::remove_if(h.begin(), h.end(), [](const Hint *i) { return i->prompt.cell < 0 && i->prompt.label.empty() && i->prompt2.cell < 0 && i->prompt2.label.empty(); }), h.end()); if (h.empty()) return;
    auto total = [&] { float w = -size * .85f; for (const Hint *i : h) w += wide_(*i) + size * .85f; return w; }; float w = total(); if (w > room) { size *= std::max(room / w, .72f); w = total(); } while (w > room && h.size() > 1) { h.pop_back(); w = total(); }
    float x = cx - w / 2; k.dark(cx, p.hints_y, w * 1.34f + size * 4, size * 4.2f, .8f); Type t = hint_type(size * .45f); if (m.contrast) t.col = hex(0xFFFFFF);
    for (const Hint *i : h) { const float x1 = x; x += draw_prompt(k, i->prompt, x, p.hints_y, size); if (i->prompt2.cell >= 0 || !i->prompt2.label.empty()) x += size * .06f + draw_prompt(k, i->prompt2, x + size * .06f, p.hints_y, size); if (!i->text.empty()) x += size * .20f + k.text(x + size * .20f, p.hints_y + t.cap / 2, i->text, t); spot(k, {x1 - 16, p.hints_y - size * .7f, x - x1 + 32, size * 1.4f}, Hit::Hint, 0, (int)i->act); x += size * .85f; }
}

/* Two answers, or one, side by side. */
void answers(Kit &k, const Model &m, const Place &p, float cx, float cy, const std::string &yes, const std::string &no, Act yes_act, Act no_act, bool danger) {
    struct A { const std::string &s; const Hint *h; Hit hit; bool hot; } a[2] = {{yes, hint_of(m, yes_act), Hit::Yes, true}, {no, hint_of(m, no_act), Hit::No, false}}; const float cap = 44, size = 78, gap = 46; float w[2] = {0, 0}; float all = -gap;
    for (int i = 0; i < 2; ++i) if (!a[i].s.empty()) { w[i] = std::max(460.f, Kit::width(a[i].s, label_type(1, cap)) + (a[i].h ? prompt_wide(a[i].h->prompt, size) + 26 : 0) + 130); all += w[i] + gap; }
    float x = cx - all / 2; for (int i = 0; i < 2; ++i) if (w[i] > 0) {
        const Box b{x, cy - 66, w[i], 132}; Plate q; q.cut = 20; q.bevel = 8; q.bare = 0; q.heat = a[i].hot ? (danger ? .95f : .72f) : 0; q.tint = a[i].hot ? hex(0xFFFFFF) : hex(0x9A9692); k.plate(b, q); const float iw = a[i].h ? prompt_wide(a[i].h->prompt, size) : 0, tw = Kit::width(a[i].s, label_type(1, cap)), full = iw + (iw > 0 ? 26 : 0) + tw; float tx = b.cx() - full / 2;
        if (iw > 0) { draw_prompt(k, a[i].h->prompt, tx, cy, size); tx += iw + 26; } k.text(tx, cy + cap / 2, a[i].s, label_type(a[i].hot ? 1.f : .4f, cap)); spot(k, b, a[i].hit); x += w[i] + gap;
    }
}
void modal(Kit &k, const Model &m, const Place &p, double now) {
    const float cx = p.x0 + p.canvas / 2; const bool ask = m.ask.on, cap = m.capture.on; if (!ask && !cap && !m.trial.on) return;
    if (ask || cap) { g_m.spots.clear(); k.fill({-20, -20, p.VW + 40, p.VH + 40}, hex(0x050303, .62f)); }
    const float in = m.calm || !ask ? 1 : ease(gone(now, m.ask.since, .16f));
    if (ask) {
        const int most = std::max(2, (int)((p.VH - 900) / 58)), all = (int)m.ask.lines.size(), n = std::min(all, most); const float w = std::min(1720.f, p.VW - 200), h = 430 + 58 * (float)n + (n ? 30 : 0); const Box b{cx - w / 2, p.VH * .47f - h / 2, w, h};
        k.push(0, (1 - in) * -60, 1, 0, 0, in); panel(k, b, 1, true, .06f); const Row *r = nullptr; for (const Row &i : m.rows) if (i.id == m.ask.row) r = &i;
        Type t = title_type(74); k.text(cx, b.y + 160, m.ask.title, t, kMiddle, w - 260); rule(k, cx, b.y + 204, w - 200); float y = b.y + 276; const Type l = say(m, note_type(37)); for (int i = 0; i < n; ++i, y += 58) {
            const std::string s = i == n - 1 && all > n ? "and " + std::to_string(all - n + 1) + " more" : m.ask.lines[(size_t)i]; const size_t at = s.find(" -> "); if (at == std::string::npos) { k.text(cx, y, s, l, kMiddle, w - 220); continue; }
            const std::string from = s.substr(0, at), to = s.substr(at + 4); const float a = Kit::width(from, l), b2 = Kit::width(to, l), full = a + 110 + b2; k.text(cx - full / 2, y, from, l); Art q; q.shadow = .6f; k.piece(P_arrow, cx - full / 2 + a + 55, y - l.cap / 2, 34, q); k.text(cx - full / 2 + a + 110, y, to, l);
        }
        answers(k, m, p, cx, b.y + b.h - 120, m.ask.yes, m.ask.no, Act::Yes, Act::No, r && (r->flags & kDanger)); k.pop();
    } else {
        const float left = (float)std::max(0.0, (cap ? m.capture.until : m.trial.until) - now), total = std::max(cap ? m.capture.total : m.trial.total, .1f), w = std::min(cap ? 1500.f : 1620.f, p.VW - 160), h = 460; const Box b{cx - w / 2, cap ? p.VH * .47f - h / 2 : p.VH - h - 90 - p.sy, w, h};
        if (!cap) { g_m.spots.clear(); k.dark(cx, b.cy(), w * 1.7f, h * 2.1f, .7f); } panel(k, b, 1, true, .06f);
        const Binding *g = nullptr; if (cap) for (const Binding &v : m.bindings) if (v.button == m.capture.button) g = &v; const std::string title = cap ? (m.capture.pad && m.capture.key ? "Press a Button or Key" : m.capture.pad ? "Press a Button" : "Press a Key") : "Keep This Picture?";
        k.text(cx, b.y + 136, title, title_type(70), kMiddle, w - 240); const Type l = say(m, note_type(37)); const std::string &what = cap ? m.capture.what : m.trial.what; const float gw = g ? prompt_wide(g->game, 78) + 24 : 0, tw = std::min(Kit::width(what, l), w - 260 - gw); if (g) draw_prompt(k, g->game, cx - (tw + gw) / 2, b.y + 205, 78); k.text(cx - (tw + gw) / 2 + gw, b.y + 218, what, l, kLeft, w - 260 - gw);
        const float bw = w - 420; k.tube({cx - bw / 2 - 40, b.y + 262, bw, 30}, left / total, 5, .2f); char sec[8]; std::snprintf(sec, sizeof sec, "%d s", (int)std::ceil(left)); k.text(cx + bw / 2 + 80, b.y + 292, sec, say(m, value_type(1, 36)), kMiddle);
        if (cap) { const std::string none; answers(k, m, p, cx, b.y + b.h - 90, none, "Cancel", Act::Yes, Act::Cancel, false); } else answers(k, m, p, cx, b.y + b.h - 90, "Keep", "Take Back", Act::Keep, Act::Revert, false);
    }
}

void note(Kit &k, const Model &m, float cx, float cy, const Note &n, double now, float room) {
    if (n.text.empty() || (n.until > 0 && now > n.until)) return; const float in = m.calm ? 1 : ease(gone(now, n.since, .16f)), out = n.until > 0 ? std::clamp((float)(n.until - now) / .25f, 0.f, 1.f) : 1, a = in * out; if (a <= .01f) return;
    Type t = label_type(1, 38); t.col = fade(tone(n.tone), 1); t.halo.a = 0; const auto l = Kit::wrap(n.text, t, room - 140); float most = 0; for (const auto &s : l) most = std::max(most, Kit::width(s, t)); const float w = std::min(most, room - 140) + 140, h = 52 + 52 * (float)l.size(); const Box b{cx - w / 2, cy - h / 2 + (1 - in) * 30, w, h}; k.push(0, 0, 1, 0, 0, a);
    Plate q; q.cut = 18; q.bevel = 7; q.bare = 0; q.heat = n.tone == Tone::Warn ? .5f : 0; k.plate(b, q); k.fill({b.x + 14, b.y + 12, b.w - 28, b.h - 24}, hex(0x000000, .34f), 12); float y = b.y + 71; for (const auto &s : l) { k.text(cx, y, s, t, kMiddle, w - 120); y += 52; } k.pop();
}
void rate(Kit &k, const Model &m, const Place &p) {
    if (!m.rate.on) return; char a[24], b[48]; std::snprintf(a, sizeof a, "%.0f", m.rate.fps); std::snprintf(b, sizeof b, "FPS   %.1f ms   worst %.1f ms", m.rate.ms, m.rate.worst_ms); Type t = say(m, value_type(1, 34)), n = hint_type(24); n.figures = true; n.caps = false;
    const float w0 = std::max(Kit::width("000", t), Kit::width(a, t));
    const float w = w0 + 82 + std::max(Kit::width("FPS   00.0 ms   worst 00.0 ms", n), Kit::width(b, n));
    const float x = p.VW - std::max(40.f, p.VW * m.safe_area) - w, y = p.VH - std::max(24.f, p.sy) - 70; Glass g; g.cut = 12; g.keep = .2f; g.shadow = .6f; g.tint = hex(0x0B0909); k.glass({x, y, w, 70}, g); k.text(x + 28 + w0, y + 52, a, t, kRight); k.text(x + 28 + w0 + 22, y + 47, b, n);
}

void menu(Kit &k, const Model &m, const Place &p, float dt, double now) {
    const bool leaving = m.phase == Phase::Closing; const float t = gone(now, m.phase_since, (float)(leaving ? kCloseSec : kOpenSec)), in = m.phase == Phase::Open ? 1 : leaving ? 1 - ease(t) : ease(t), hold = m.calm ? 1 : in;
    Glass v; v.blur = 3; v.keep = m.contrast ? .16f : .55f; v.rim = 0; v.alpha = .92f * in; v.tint = hex(0x080606); const float edge = p.px + p.pw + 90;
    if (p.wide) { v.melt = 520; k.glass({-20, -20, edge + 380, p.VH + 40}, v); k.fill({-20, -20, p.VW + 40, p.VH + 40}, hex(0x060404, .16f * in)); k.dark(p.side.cx(), 250, 2500, 1000, .82f * in); } else k.glass({-20, -20, p.VW + 40, p.VH + 40}, v);
    k.push((1 - hold) * -110, 0, 1, 0, 0, in); const float cx = p.px + p.pw / 2; sign(k, cx, p.sign_y, m.title.empty() ? "PC Settings" : m.title, (1 - hold) * 300, -1, 80);
    if (!m.saves && !m.pages.empty()) {
        const int n = (int)m.pages.size(); const Hint *turn = hint_of(m, Act::Page); const float ends = turn ? 2 * (std::max(prompt_wide(turn->prompt, 86), prompt_wide(turn->prompt2, 86)) + 26) : 0, tw = std::min(440.f, (p.pw - ends) / (float)n), y = p.tabs_y, x = cx - tw * (float)n / 2; if (turn) { const float a = prompt_wide(turn->prompt, 86), a2 = prompt_wide(turn->prompt2, 86); draw_prompt(k, turn->prompt, x - a - 26, y, 86); draw_prompt(k, turn->prompt2, x + tw * (float)n + 26, y, 86); spot(k, {x - a - 40, y - 60, a + 40, 120}, Hit::Page, 0, (m.page + n - 1) % n); spot(k, {x + tw * (float)n + 10, y - 60, a2 + 40, 120}, Hit::Page, 0, (m.page + 1) % n); }
        static const Part icon[] = {P_eye, P_ear, P_hand, P_heart, P_skull};
        /* Word and picture shrink a little together where the strip is narrow; all tabs have their picture, or none. */
        const float full_cap = 38 * std::min(p.T, 1.22f), room = tw - 52; float longest = 0; for (int i = 0; i < n; ++i) longest = std::max(longest, Kit::width(m.pages[(size_t)i], label_type(1, full_cap)));
        const float fit = std::min(1.f, room / (longest + 84)); const bool pics = n <= 5 && fit * full_cap >= 28; const float f = pics ? fit : 1, cap = full_cap * f;
        for (int i = 0; i < n; ++i) {
            float &h = g_m.tab[(size_t)std::min(i, 7)]; h = m.calm || !g_m.warm ? (i == m.page ? 1.f : 0.f) : follow(h, i == m.page ? 1.f : 0.f, dt, .06f); const Box b{x + (float)i * tw + 10, y - 55, tw - 20, 110}; Plate q; q.cut = 18; q.bevel = 7; q.bare = 0; q.heat = .8f * h; q.tint = mix(hex(0x9A9692), hex(0xFFFFFF), h); k.plate(b, q);
            if (i == m.page) k.fill({b.x + b.w * .25f, b.y + b.h - 12, b.w * .5f, 6}, m.contrast ? hex(0xFFFFFF) : kGold, 3);
            Type t = label_type(h, cap); if (h < .5f) t.col = m.contrast ? hex(0xE8E2D8) : hex(0xA79D8E); const float full = Kit::width(m.pages[(size_t)i], t); float tx = b.cx() - (full + (pics ? 84 * f : 0)) / 2; if (pics) { Art a; a.shadow = .6f; a.heat = .4f * h; a.tint = mix(hex(0x9A9692), hex(0xFFFFFF), h); k.piece(icon[i], tx + 32 * f, y, 64 * f, a); tx += 84 * f; }
            k.text(pics ? tx : b.cx(), y + cap / 2, m.pages[(size_t)i], t, pics ? kLeft : kMiddle, room); spot(k, b, Hit::Page, 0, i);
        }
    }
    const float card_low = p.wide ? 0 : std::min(392 * std::min(p.T, 1.2f), std::max((p.bottom - p.top) * .36f, 236 * std::min(p.T, 1.2f))) + 64, most = p.bottom - p.top - card_low; float high = most; if (m.saves) high = std::min(most, spread(m, p).high); g_m.list_h = g_m.list_h <= 0 || m.calm ? high : follow(g_m.list_h, high, dt, .06f);
    const Box b{p.px, p.top, p.pw, g_m.list_h}; panel(k, b, 1, true, m.contrast ? .05f : .30f); list(k, m, p, b, dt, now);
    const Row *r = m.selected >= 0 && m.selected < (int)m.rows.size() ? &m.rows[(size_t)m.selected] : nullptr; std::vector<const Hint *> h; for (const Hint &i : m.hints) if (i.act != Act::Page && i.act != Act::Yes && i.act != Act::No && i.act != Act::Keep && i.act != Act::Revert && i.act != Act::Cancel && i.act != Act::PadTest) h.push_back(&i);      /* the pad's picture is always there, or has no room at all */
    if (!m.ask.on && !m.capture.on && !m.trial.on) strip(k, m, p, cx, p.pw + 60, h);
    k.pop();
    k.push((1 - hold) * 110, 0, 1, 0, 0, in);
    if (p.wide) {
        const Box all{p.side.x, 150 + p.sy, p.side.w, p.bottom - 150 - p.sy}; card(k, m, p, r, all, dt, now); const Box up{all.x, all.y, all.w, all.h - g_m.card_h - 50};
        if (!m.saves && m.page == 2) pads(k, m, p, up); else if (m.saves || (r && r->id >= ROW_SYS_SLOT && r->id < ROW_SYS_CARD1_RESTORE)) slots(k, m, p, up);
        const float nx = p.side.x + p.side.w / 2; if (m.trial.on) {} /* its panel lies here */ else if (!m.status.text.empty() && now <= (m.status.until > 0 ? m.status.until : now)) note(k, m, nx, p.hints_y, m.status, now, p.side.w); else if (!m.pending.empty()) { Type t = note_type(31); t.col = hex(0xF0B070); k.dark(nx, p.hints_y, p.side.w * 1.2f, 260, .6f); const auto l = Kit::wrap(m.pending, t, p.side.w); float y = p.hints_y + 14 - 21 * (float)(std::min<size_t>(l.size(), 3) - 1); for (size_t i = 0; i < l.size() && i < 3; ++i, y += 42) k.text(nx, y, l[i], t, kMiddle, p.side.w); }
    } else { card(k, m, p, r, {p.px, p.bottom - card_low + 64, p.pw, card_low - 64}, dt, now); if (!m.status.text.empty()) note(k, m, p.VW / 2, p.sign_y + 122, m.status, now, p.pw); }
    k.pop();
    modal(k, m, p, now);
}
} // namespace

const std::vector<Spot> &paint_spots() { return g_m.spots; }
void paint_forget() { g_m = {}; }
Spot paint_spot(float x, float y, float *fraction) {
    Spot s; for (const Spot &i : g_m.spots) if (x >= i.at.x && x < i.at.x + i.at.w && y >= i.at.y && y < i.at.y + i.at.h) s = i;
    if (fraction) { const float edge = 49 * g_m.S; *fraction = s.hit == Hit::Slider ? std::clamp((x - s.at.x - edge) / std::max(s.at.w - 2 * edge, 1.f), 0.f, 1.f) : 0; }      /* the knob's middle runs so far inside */
    return s;
}

void paint(Kit &k, const Model &m, double now) {
    Memory &g = g_m; const float dt = g.warm ? (float)std::clamp(now - g.now, 0.0, .1) : 0; g.now = now; ++g.turn; g.spots.clear(); const Place p = place(m, k.W(), k.unit()); g.S = p.S; const bool shown = m.phase != Phase::Closed;
    if (!shown) { g.page = -1; g.warm = false; g.card_h = g.list_h = 0; }
    k.push(0, 0, p.S); if (shown) menu(k, m, p, dt, now);
    if (!shown || !p.wide) { Type t = label_type(1, 38); const float w = std::min(Kit::width(m.toast.text, t), p.VW - 340) + 140; note(k, m, p.VW - std::max(70.f, p.sy * 1.7f) - w / 2, p.VH - (m.rate.on ? 200 : 122) - p.sy, m.toast, now, p.VW - 200); }      /* the corner that neither the HUD nor a page uses; the frame rate lies below it */ else note(k, m, p.side.x + p.side.w / 2, 170 + p.sy, m.toast, now, p.side.w);
    rate(k, m, p); k.pop();
    if (shown) g.warm = true; g.rows.erase(std::remove_if(g.rows.begin(), g.rows.end(), [&](const Live &l) { return g.turn - l.used > 600; }), g.rows.end());
    if (m.mouse.on && shown) { Art a; a.angle = -2.3562f; a.shadow = 1; a.heat = .25f; const float h = 66 * p.S, x = m.mouse.x / k.unit(), y = m.mouse.y / k.unit(), r = Kit::wide(P_arrow, h) * .5f * .7071f; k.piece(P_arrow, x + r, y + r, h, a); }
}
} // namespace tkmenu

#ifndef TK_MENU_VIEW_LAB
/* ---- the game's side ----------------------------------------------------------------------------- */
#include "gpu_gl_renderer.h"


namespace {
using namespace tkmenu;
/* With the first picture: the art is asked for now, and no menu waits for it later. */
bool view_open(void *, void *) { paint_forget(); if (tklayer::asset_dir("assets/ui/type.png").empty()) return false; (void)tkkit::kit().open(gl_renderer_proc); return !tkkit::kit().failed(); }
void view_draw(const Model &m, int w, int h) {
    tkkit::Kit &k = tkkit::kit(); tkkit::Target t; t.w = w; t.h = h; t.proc = gl_renderer_proc; t.now = tk_menu_view_now(); t.guard = true;
#if defined(_WIN32)
    using Get = void(__stdcall *)(unsigned, int *);
#else
    using Get = void (*)(unsigned, int *);
#endif
    if (const auto get = reinterpret_cast<Get>(gl_renderer_proc("glGetIntegerv"))) { int f = 0; get(0x8CA6, &f); t.fbo = (unsigned)f; }   /* the picture is put together there, and that is rarely the window itself */
    if (!k.begin(t)) { if (k.failed()) tk_menu_view_set_renderer(nullptr); return; }           /* its art is on the way, or never comes */
    tk_menu_view_below(&k, t.now);
    paint(k, m, t.now); k.end();
    if (!m.mouse.on) return;
    const float x = m.mouse.x / k.unit(), y = m.mouse.y / k.unit(); float f = 0; Spot s = paint_spot(x, y, &f);
    if (m.mouse.grab) for (const Spot &i : paint_spots()) if (i.hit == Hit::Slider && i.row == m.mouse.grab) {
        s = i;
        const float edge = 49 * g_m.S;
        f = std::clamp((x - i.at.x - edge) / std::max(i.at.w - 2 * edge, 1.f), 0.f, 1.f);
    }
    tk_menu_view_hit(s.hit, s.row, s.option, f);
}
void view_close() { paint_forget(); }
const Renderer k_renderer{view_open, view_draw, view_close};
struct Install { Install() { tk_menu_view_set_renderer(&k_renderer); } } g_install;
}
#endif
