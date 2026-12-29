#include "tk_front_render.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "../input/tk_prompt_layer.h"
#include "tk_front_pages.h"
#include "tk_pack_files.h"
#include "tk_pads.inc"

namespace tkfront {
namespace {
using namespace tkkit; using namespace tkpages;

/* ---- backdrops ---- */
enum Wall { kTitle, kVault, kSelect, kWalls };
const char *const k_wall[kWalls][3] = {{"title_clean_page.jpg", "title_page.jpg", nullptr}, {"vault_clean_page.jpg", "vault_page.jpg", nullptr}, {"select_page.jpg", "bays_clean_page.jpg", "bays_page.jpg"}};
constexpr int kStrip = 240;                      /* rows sent to the graphics card in one picture */

/* 10240 x 2880, of which a window needs the middle. Read by the loader's thread, sent in strips, then
 * scaled once to the window's own pixels; the big one goes away again. */
struct Backdrop {
    enum State { None, Asked, Raising, Ready, Missing } state = None;
    tklayer::Pixels px; unsigned big = 0, sized = 0; int row = 0, x0 = 0, cols = 0, w = 0, h = 0, to_w = 0, to_h = 0;
    void drop(Kit &k, bool lost) { if (!lost) { k.drop(big); k.drop(sized); } *this = {}; }
};
/* What a page showed last, to tell what the player has just changed. */
struct Page { int key = -1; Motion m; std::array<int, 16> was{}; std::array<bool, 16> known{}; };
struct State {
    tklayer::Files files; Backdrop wall[kWalls]; Shelf faces{14}, rooms{12}, art{8}; Page page; int w = 0, h = 0; double sized_at = -1e9;
    struct View { std::string file; bool small = true; double at = 0; }; std::array<View, 10> view;      /* where the pictures of the arenas are */
};
State *g_s = nullptr;
State &st() { if (!g_s) g_s = new State; return *g_s; }

int wall_of(int sid) {
    switch (sid) {
    case 0: return kTitle;
    case 1: case 2: case 3: case 5: case 7: case 8: case 24: return kSelect;      /* the pages with fighters on them; the machine room's window would show behind the teams */
    case 6: case 21: case 34: return -1;         /* black: a fight or a film follows */
    default: return kVault;
    }
}
Target target(const Canvas &c) { Target t; t.w = c.w; t.h = c.h; t.fbo = c.fbo; t.proc = c.proc; t.now = c.now; t.fire = c.fire; t.bright = c.bright; t.gamma = c.gamma; return t; }

/* The part of a picture w x h that fills a window of this shape, around its middle. */
void middle(int w, int h, int to_w, int to_h, float uv[4]) {
    const float a = (float)to_w / (float)to_h * (float)h / (float)w;
    if (a <= 1.f) { uv[0] = .5f - a * .5f; uv[1] = 0; uv[2] = .5f + a * .5f; uv[3] = 1; }
    else { const float b = 1.f / a; uv[0] = 0; uv[1] = .5f - b * .5f; uv[2] = 1; uv[3] = .5f + b * .5f; }
}
void ask(State &s, int i) {
    Backdrop &b = s.wall[i]; b.state = Backdrop::Missing;
    for (const char *n : k_wall[i]) if (n) if (const auto dir = tklayer::asset_dir((std::string("assets/widescreen_menus/") + n).c_str()); !dir.empty()) { s.files.ask(i, dir / n, 3); b.state = Backdrop::Asked; return; }
    std::fprintf(stdout, "thrillkill front end: assets/widescreen_menus/%s not found; those pages stay as they were\n", k_wall[i][1]); std::fflush(stdout);
}
void raise(Kit &k, State &s) {
    int id = 0; tklayer::Pixels p;
    if (s.files.get(id, p) && id >= 0 && id < kWalls && s.wall[id].state == Backdrop::Asked) {
        Backdrop &b = s.wall[id]; b.state = p.d.empty() ? Backdrop::Missing : Backdrop::Raising; b.px = std::move(p); b.row = 0;
    }
    for (Backdrop &b : s.wall) {
        if (b.state == Backdrop::Ready && (b.w != s.w || b.h != s.h) && s.sized_at >= 0) { ask(s, (int)(&b - s.wall)); return; }      /* the window has another size now; the old one stands in */
        if (b.state != Backdrop::Raising) continue;
        const int pw = b.px.w, ph = b.px.h;
        if (!b.row) {
            float uv[4]; middle(pw, ph, s.w, s.h, uv); b.to_w = s.w; b.to_h = s.h; k.drop(b.big);
            b.x0 = std::clamp((int)(uv[0] * (float)pw) - 6, 0, pw / 2 - 8); b.cols = pw - 2 * b.x0; b.big = k.texture(b.cols, ph, 3, nullptr, false);
        }
        const int n = std::min(kStrip, ph - b.row); k.rows(b.big, b.row, b.cols, n, 3, b.px.d.data() + ((size_t)b.row * (size_t)pw + (size_t)b.x0) * 3, pw); b.row += n;
        if (b.row < ph) return;
        float uv[4]; middle(pw, ph, b.to_w, b.to_h, uv); for (const int i : {0, 2}) uv[i] = (uv[i] * (float)pw - (float)b.x0) / (float)b.cols;
        k.drop(b.sized); b.sized = k.texture(b.to_w, b.to_h, 4, nullptr, false); k.resample_into(b.sized, b.to_w, b.to_h, b.big, b.cols, ph, uv);
        k.drop(b.big); b.px = {}; b.w = b.to_w; b.h = b.to_h; b.state = Backdrop::Ready;
        return;
    }
}

/* ---- words ---- */
std::vector<int> *g_said = nullptr;
std::string say(int sprite) { if (g_said && sprite >= 0) g_said->push_back(sprite); return text(sprite).text; }
/* one sprite's words as one line; the 1998 breaks were made for 512 columns */
std::string flat(std::string s) { std::replace(s.begin(), s.end(), '\n', ' '); return s; }
std::string sentence(std::string s) { if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = (char)(s[0] - 32); return s; }
/* Two directions are two pictures where each has one: a page asks for left and right beside up and down. */
Hint button(int seat, unsigned bits, std::string what) {
    char l[TK_PROMPT_LABEL] = "", none[TK_PROMPT_LABEL] = ""; Hint h; h.what = std::move(what);
    const unsigned first = bits == (TK_PS1_BIT_UP | TK_PS1_BIT_DOWN) ? TK_PS1_BIT_UP : bits == (TK_PS1_BIT_LEFT | TK_PS1_BIT_RIGHT) ? TK_PS1_BIT_LEFT : 0u;
    if (first) { const int a = tk_prompt_layer_pad(seat, first, none), b = tk_prompt_layer_pad(seat, bits & ~first, none); if (a >= 0 && b >= 0) { h.cell = a; h.cell2 = b; return h; } }
    h.cell = tk_prompt_layer_pad(seat, bits, l); h.label = l; return h;
}
Hint host(int b, std::string what) { char l[TK_PROMPT_LABEL] = ""; Hint h; h.cell = tk_prompt_layer_host(b, l); h.label = l; h.what = std::move(what); return h; }

/* The buttons at the foot, from left to right as the game sets them; a message takes their place. */
std::vector<Hint> hints(const Snapshot &s, int seat = -1) {
    std::vector<const Item *> v; std::vector<Hint> out;
    for (const auto *l : {&s.items, &s.dark}) for (const Item &i : *l) if (i.prompt && text(i.sprite).role == Role::Prompt) v.push_back(&i);
    std::sort(v.begin(), v.end(), [](const Item *a, const Item *b) { return a->x < b->x; });
    for (const Item *i : v) { const Word &w = text(i->sprite); Hint h = button(seat, w.pad, say(i->sprite)); h.blinks = i->blinks; if (h.cell >= 0 || !h.label.empty()) out.push_back(std::move(h)); }
    return out;
}
/* Where the settings have no line of their own on the page, the way to them stands at its foot. */
void settings_hint(std::vector<Hint> &h, const Snapshot &s, const tkentry::View &own) {
    if (s.message >= 0) return; for (const auto &l : own.lines) if (l.id == tkentry::Id::PcSettings) return;
    Hint n = host(TK_PROMPT_OPEN_MENU, "PC Settings"); if (n.cell >= 0 || !n.label.empty()) h.push_back(std::move(n));
}

struct Draw {
    Kit &k; State &st; const Canvas &c; const Snapshot &s; Motion &m; const tkentry::View &own;
    Pic pic(Shelf &from, const std::string &path, bool on_black = false) const { const Shelf::Pic &p = from.get(k, path, on_black); Pic o; o.tex = p.tex; if (p.h) o.wide = (float)p.w / (float)p.h; o.seen = ease((float)(k.now() - p.since) / .18f); return o; }
    Pic face(int id) const { return id >= 0 ? pic(st.faces, tkpack::face(id)) : Pic{}; }
    void changed(int row, int value) {
        Page &p = st.page; const size_t i = (size_t)std::clamp(row, 0, 15);
        if (p.known[i] && p.was[i] != value) m.pushed(k.now(), value > p.was[i] ? 1.f : -1.f);
        p.known[i] = true; p.was[i] = value;
    }
    int chosen() const { for (size_t i = 0; i < s.rows.size(); ++i) if (s.rows[i].selected) return (int)i; return -1; }

    /* The game's rows with ours between them: put(text of ours, or null for the game's row i) must
     * append one; what comes back is the place of the chosen one. */
    template <class Put> int mixed(Put put) {
        int n = 0, sel = -1;
        tkentry::each((int)s.rows.size(), own, [&](int i) { if (own.line < 0 && (own.row >= 0 ? own.row == i : s.rows[(size_t)i].selected)) sel = n; put(i, nullptr); ++n; },
                      [&](int i) { if (own.line == i) sel = n; put(-1, tkentry::name(own.lines[(size_t)i].id)); ++n; });
        return sel;
    }

    void title() {
        Modes p; p.sel = std::max(mixed([&](int i, const char *ours) { p.names.push_back(ours ? ours : say(s.rows[(size_t)i].sprite)); }), 0); if (s.message < 0) p.small = "\xC2\xA9 1998 Virgin Interactive Entertainment"; p.hints = hints(s); settings_hint(p.hints, s, own);
        modes(k, m, p, c.dt);
    }
    void entries() {                              /* 9 options, 29 memory card, 30 game style, 4 computer players */
        List p; p.title = say(s.title); p.hints = hints(s); if (s.sid == 9) settings_hint(p.hints, s, own);
        p.sel = mixed([&](int i, const char *ours) { tkpages::Row o; std::string t = ours ? ours : say(s.rows[(size_t)i].sprite); if (!ours && s.sid == 9 && s.rows[(size_t)i].sprite == 185 && tkentry::saves_on_disk()) t = "Save / Load"; if (const size_t n = t.find('\n'); n != std::string::npos) { o.sub = sentence(flat(t.substr(n + 1))); t.resize(n); } o.text = t; p.rows.push_back(o); });
        list(k, m, p, c.dt);
    }
    /* A label of the page with what it is set to. */
    tkpages::Row value(int sprite, int at) {
        tkpages::Row r; r.text = say(sprite); const auto percent = [&](int v, int full) { r.level = std::clamp((float)v / (float)full, 0.f, 1.f); r.value = std::to_string((int)std::lround(r.level * 100)); r.unit = " %"; changed(at, v); };
        const auto digit = [&](int v) { r.value = say(81 + std::clamp(v, 0, 9)); changed(at, v); };
        const auto onoff = [&](bool v, int on, int off) { r.on = v; r.value = say(v ? on : off); changed(at, v); };
        switch (sprite) {
        case 190: percent(s.audio.music, 255); break;
        case 191: percent(s.audio.sfx, 256); break;
        case 192: r.value = say(s.audio.stereo ? 193 : 189); changed(at, s.audio.stereo); break;
        case 194: r.value = say(194 + s.audio.track); r.left = s.audio.track > 2; r.right = s.audio.track < 11; changed(at, s.audio.track); break;
        case 184: r.value = say(245 + std::clamp(s.other.difficulty, 0, 3)); r.left = s.other.difficulty > 0; r.right = s.other.difficulty < 3; changed(at, s.other.difficulty); break;
        case 280: onoff(s.other.blood, 282, 283); break;
        case 297: digit(s.other.power); r.left = s.other.power > 1; r.right = s.other.power < 3; break;
        case 301: onoff(s.other.counters, 282, 283); break;
        case 178: digit(s.style.rounds); break;
        case 177: onoff(s.style.kills, 179, 180); break;
        default: break;
        }
        return r;
    }
    void values() {                               /* 14 audio, 32 other, 31 rounds and kills */
        List p; p.title = say(s.title); p.values = true; p.sel = chosen(); p.hints = hints(s);
        for (size_t i = 0; i < s.rows.size(); ++i) p.rows.push_back(value(s.rows[i].sprite, (int)i));
        if (s.sid == 14) { p.by = say(279); p.logo = pic(st.art, tkpack::logo(), true); }
        for (const Item &i : s.items) if (s.sid == 31 && i.sprite == 176) { const std::string t = say(176); const size_t n = t.find('\n'); p.note = n == std::string::npos ? t : t.substr(0, n) + ": " + flat(t.substr(n + 1)); }
        list(k, m, p, c.dt);
    }
    void movies() {
        List p; p.title = say(s.title); p.values = true; p.sel = s.movies.chosen; p.hints = hints(s);
        for (int i = 0; i < 10; ++i) { tkpages::Row r; const bool open = s.movies.open >> i & 1; r.text = say(284 + i); r.value = sentence(say(open ? 296 : 295)); r.enabled = open; r.left = r.right = false; p.rows.push_back(r); }
        list(k, m, p, c.dt);
    }
    void selects() {
        Cards p; p.title = mode_name(s.mode); p.title_art = pic(st.art, tkpack::mode_word(s.mode)); p.hints = hints(s);
        for (int i = 0; i < 4; ++i) {
            const auto &w = s.place[i]; if (w.label == Snapshot::NoPlace) continue;
            Card o; o.who = w.label == Snapshot::Opponent ? "Opponent" : say((w.state == 2 ? 34 : 30) + i);
            o.state = w.state == 0 ? Card::Choosing : w.state == 1 ? Card::Ready : w.state == 2 ? Card::Cpu : s.joining ? Card::Join : Card::Empty;
            o.face = face(w.shown); if (w.fighter >= 0) o.name = fighter_name(w.fighter);
            o.variation = w.costume; o.variations = w.hidden ? 1 : w.costumes; o.flash = std::clamp((float)(w.light - 160) / 95.f, 0.f, 1.f);
            if (o.state == Card::Join) o.join = button(i, text(39).pad, say(39));
            if (w.taken) o.note = flat(say(141)); if (w.unplugged) o.note = flat(say(41));
            p.cards.push_back(o);
        }
        cards(k, m, p, c.dt);
    }
    void sides() {
        Teams p; p.title = say(145); say(144); p.hints = hints(s, std::clamp(s.team_row, 0, 3)); int sel = -1;
        for (int i = 0; i < 4; ++i) {
            const auto &w = s.place[i]; if (w.label == Snapshot::NoPlace) continue;
            if (i == s.team_row) sel = (int)p.rows.size();
            Team t; t.cpu = w.state == 2; t.who = say((t.cpu ? 34 : 30) + i); if (w.fighter >= 0) t.name = fighter_name(w.fighter); t.face = face(w.shown); t.side = w.team; p.rows.push_back(t); changed(i, w.team);
        }
        p.sel = sel; p.ready = s.team_ready; teams(k, m, p, c.dt);
    }
    void rooms() {
        static const int order[10] = {5, 4, 6, 8, 9, 10, 11, 12, 13, 14}; Arenas p; p.title = say(154); p.hints = hints(s); p.taken = s.arena.locked; p.sel = -1;
        for (int i = 0; i < 10; ++i) {
            const int n = order[i]; tkpages::Arena a; a.name = arena_name(n); a.locked = !(s.arena.open >> n & 1); for (int w = 164; w < 174; ++w) if (a.name == text(w).text) say(w);
            if (n == s.arena.chosen) p.sel = i;
            State::View &v = st.view[(size_t)i];
            if (v.file.empty() || (v.small && c.now - v.at > 2)) {               /* made from the player's own disc; the small one of the texture pack until it is there */
                const auto dir = tklayer::asset_dir(("assets/widescreen_menus/arena_" + std::to_string(n) + ".jpg").c_str()); v.at = c.now; v.small = dir.empty();
                v.file = v.small ? tkpack::arena(n) : tklayer::utf8(dir / ("arena_" + std::to_string(n) + ".jpg"));
            }
            a.pic = pic(st.rooms, v.file); a.small = v.small; p.rows.push_back(a);
        }
        if (p.sel < 0) for (const auto &r : s.rows) if (r.selected) for (int i = 0; i < 10; ++i) if (order[i] == r.param) p.sel = i;
        arenas(k, m, p, c.dt);
    }
    void table() {
        Records p; p.title = say(187); say(276); p.hints = hints(s, s.records.player); p.row = s.records.entry; p.column = s.records.column;
        for (const auto &r : s.records.row) {
            tkpages::Record o; o.blank = r.fighter < 0; o.initials = r.initials; o.kills = r.kills; o.continues = r.continues; o.level = say(245 + std::clamp(r.difficulty, 0, 3)); if (!o.blank) o.face = face(r.fighter < 0 ? -1 : r.fighter + 11 * r.costume);
            for (const char ch : r.initials) if (ch >= 'A' && ch <= 'Z') say(249 + ch - 'A');
            p.rows.push_back(o);
        }
        for (int i = 81; i <= 90; ++i) say(i);
        records(k, m, p, c.dt);
    }
    /* Which picture of a device these buttons are on, and where. */
    void hold(Pad &p) {
        /* the keys that have a cell of their own (TkPhysicalKey), as scancodes */
        static const short code[TK_PHYS_KEY_COUNT] = {40, 41, 58, 44, 43, 225, 82, 81, 80, 79, 0, 26, 4, 22, 7, 29, 27, 6, 25, 13, 14, 15, 12, 20, 8, 24, 18, 21, 23, 28};
        int body = -1; const char *const file[] = {"pad_a.png", "pad_s.png", "keys.png"};
        for (auto *v : {&p.left, &p.right}) for (Bind &b : *v) if (b.cell >= 0 && b.cell < 72) body = b.cell / 18 == TK_PROMPT_SET_PLAYSTATION; else if (body < 0 && (b.cell >= 72 || !b.label.empty())) body = 2;
        if (body < 0) return;
        for (auto *v : {&p.left, &p.right}) for (Bind &b : *v) {
            if (body < 2) { if (b.cell >= 0 && b.cell < 72) { const auto &q = kPadPlace[body][b.cell % 18]; b.at = {q.x, q.y, .1f, .108f}; } continue; }
            const int key = b.cell >= 72 && b.cell < 72 + TK_PHYS_KEY_COUNT ? code[b.cell - 72] : b.label.empty() ? 0 : tk_prompt_scancode_from_name(b.label.c_str());
            for (const auto &q : kKeyPlace) if (key && q.code == key) b.at = {q.x, q.y, q.w, .150f};
        }
        p.keys = body == 2; const auto dir = tklayer::asset_dir((std::string("assets/ui/") + file[body]).c_str()); if (!dir.empty()) p.device = pic(st.art, tklayer::utf8(dir / file[body]));
    }
    void controller() {
        static const unsigned bit[8] = {0x100, 0x200, 0x400, 0x800, 0x1000, 0x2000, 0x4000, 0x8000}; const auto &o = s.controller; const int seat = o.player; Pad p; p.title = say(182); p.hints = hints(s, seat); p.player = say(30 + seat);
        p.preset = o.shown ? say(227 + o.shown) : say(218 + seat); p.active = o.shown == o.active; say(212); p.presets = 5; p.preset_index = o.shown; changed(0, o.shown); changed(1, o.shakes);
        const auto bind = [&](int i) { Bind b; const Hint h = button(seat, bit[i], ""); b.cell = h.cell; b.label = h.label; b.used = o.action[i] > 0; b.action = b.used ? action_name(o.action[i]) : "Not Used"; b.wanted = o.asks > 0 && o.action[i] == o.asks; return b; };
        for (const int i : {2, 0, 3, 1}) p.left.push_back(bind(i));
        for (const int i : {4, 5, 6, 7}) p.right.push_back(bind(i));
        for (int i = 0; i < 4; ++i) {
            Pad::Pair q; q.name = i < 2 ? "Throw " + std::to_string(i + 1) : "Counter " + std::to_string(i - 1); const int *v = i < 2 ? o.throws + 2 * i : o.counters + 2 * (i - 2);
            if (v[0] >= 0) { const Hint h = button(seat, bit[v[0]], ""); q.a = h.cell; q.la = h.label; } if (v[1] >= 0) { const Hint h = button(seat, bit[v[1]], ""); q.b = h.cell; q.lb = h.label; } p.pairs.push_back(q);
        }
        for (const int i : {213, 214, 215, 217, 216, 233, 234, 223, 224, 227}) say(i);
        for (int i = 236; i <= 244; ++i) say(i);
        hold(p); if (o.can_shake) p.shake = o.shakes ? 1 : 0;
        for (const int i : {299, 300, 305, 306}) say(i);
        for (const Item &i : s.items) if (const Role r = text(i.sprite).role; r == Role::Entry && !i.prompt) { if (i.selected) p.choice = (int)p.choices.size(); p.choices.push_back(say(i.sprite)); }
        if (o.asks) { say(232); p.ask = std::string("Press the button for ") + action_name(o.asks); }
        pad(k, m, p, c.dt);
    }
    void question() {                              /* 15..19 the memory card at work, 22, 23, 28 auto save */
        Dialog p; p.title = say(s.title); p.hints = hints(s); std::vector<const Item *> v;
        for (const Item &i : s.items) if (const Role r = text(i.sprite).role; r == Role::Message && !i.message) v.push_back(&i);
        std::sort(v.begin(), v.end(), [](const Item *a, const Item *b) { return a->y < b->y; });
        for (const Item *i : v) { if (!p.text.empty()) p.text += '\n'; p.text += flat(say(i->sprite)); }
        if (const size_t n = p.text.find("Full Delete"); n != std::string::npos) p.text[n + 4] = '\n';      /* a heading and its sentence in one picture */
        for (const auto &r : s.rows) for (const Item &i : s.items) if (i.index == r.index && i.parent < 0 && text(i.sprite).role == Role::Entry && (i.sprite == 59 || i.sprite == 69)) { if (r.selected) p.sel = (int)p.choices.size(); p.choices.push_back(say(i.sprite)); }
        if (s.sid >= 15 && s.sid <= 19) {
            for (const auto &q : s.card.slots) { tkpages::Slot o; std::string t = say(q.sprite); const size_t n = t.rfind('\n'); o.name = n == std::string::npos ? t : t.substr(n + 1); o.sub = "Memory Card"; o.used = true; if (q.chosen) p.slot = (int)p.slots.size(); p.slots.push_back(o); }
            p.busy = s.card.state == 2;
        }
        dialog(k, m, p, c.dt);
    }
    bool run() {
        switch (s.sid) {
        case 0: title(); return true;
        case 4: case 9: case 29: case 30: entries(); return true;
        case 14: case 31: case 32: values(); return true;
        case 33: movies(); return true;
        case 1: case 2: case 3: case 7: case 8: case 24: selects(); return true;
        case 5: sides(); return true;
        case 26: case 27: rooms(); return true;
        case 20: table(); return true;
        case 10: case 11: case 12: case 13: controller(); return true;
        case 15: case 16: case 17: case 18: case 19: case 22: case 23: case 28: question(); return true;
        case 6: case 21: case 34: k.fill({-8, -8, k.W() + 16, Kit::H() + 16}, hex(0x000000)); return true;
        case 25: return true;
        default: return false;
        }
    }
};
bool ours(int sid) { return sid >= 0 && sid <= 34; }
int key_of(int sid) { return sid >= 10 && sid <= 13 ? 10 : sid == 27 ? 26 : sid >= 15 && sid <= 19 ? 15 : sid; }
} // namespace

bool prepare(const Canvas &c, const Snapshot *s) {
    Kit &k = kit(); State &r = st();
    if (!k.open(c.proc) || c.w < 16 || c.h < 16) return false;
    if (r.w != c.w || r.h != c.h) { const bool first = !r.w; r.w = c.w; r.h = c.h; r.sized_at = first ? 0 : -c.now; }
    else if (r.sized_at < 0 && c.now + r.sized_at > .3) r.sized_at = 0;      /* a window that is being pulled larger: wait until it rests */
    raise(k, r);
    const int want = s ? wall_of(s->sid) : -1;
    bool busy = false; for (const Backdrop &b : r.wall) busy |= b.state == Backdrop::Asked || b.state == Backdrop::Raising;
    if (!busy) {
        if (want >= 0 && r.wall[want].state == Backdrop::None) ask(r, want);
        else for (int i = 0; i < kWalls; ++i) if (r.wall[i].state == Backdrop::None) { ask(r, i); break; }
    }
    return s && ours(s->sid) && (want < 0 || r.wall[want].sized);
}

unsigned backdrop(int sid, int w, int h) {
    const int wall = wall_of(sid);
    if (!g_s || !ours(sid) || wall < 0) return 0;
    const Backdrop &b = g_s->wall[wall];
    return b.w == w && b.h == h ? b.sized : 0;
}

bool paint(const Canvas &c, const Snapshot &s, const tkentry::View &own, bool pressed) {
    Kit &k = kit(); State &r = st(); const int wall = wall_of(s.sid);
    if (!ours(s.sid) || (wall >= 0 && !r.wall[wall].sized)) return false;
    if (r.page.key != key_of(s.sid)) { r.page = {}; r.page.key = key_of(s.sid); }
    const Target t = target(c); Backdrop &b = r.wall[std::max(wall, 0)];
    if (wall >= 0) { float uv[4] = {0, 0, 1, 1}; if (b.w != c.w || b.h != c.h) middle(b.w, b.h, c.w, c.h, uv); k.resample(b.sized, b.w, b.h, uv, t); }
    if (!k.begin(t)) return false;
    if (pressed) r.page.m.pressed(c.now);
    if (c.words < 1) k.push(0, 0, 1, 0, 0, std::max(c.words, 0.f));
    Draw d{k, r, c, s, r.page.m, own}; const bool ok = d.run();
    if (ok && s.message >= 0) alert(k, flat(say(s.message)));
    if (c.words < 1) k.pop(); k.end();
    return ok;
}

std::vector<int> unsaid(const Snapshot &s) {
    std::vector<int> said; g_said = &said; rehearse(s, 3840, 2160); g_said = nullptr; std::vector<int> out;
    for (const Item &i : s.items) {
        const Word &w = text(i.sprite);
        if (w.role < Role::Title || !*w.text || std::find(said.begin(), said.end(), i.sprite) != said.end() || std::find(out.begin(), out.end(), i.sprite) != out.end()) continue;
        if (i.prompt && s.message >= 0) continue;
        if (s.sid == 20 && i.param >= 0 && i.x >= 370 && (i.sprite == 256 || i.sprite == 261 || i.sprite == 253)) continue;      /* H, M, E: the page has the whole word */
        out.push_back(i.sprite);
    }
    return out;
}
std::vector<Kit::Line> rehearse(const Snapshot &s, int w, int h, const tkentry::View &own) {
    Kit k; k.rehearse(w, h); State r; Canvas c; c.w = w; c.h = h; Draw{k, r, c, s, r.page.m, own}.run(); if (s.message >= 0) alert(k, flat(say(s.message))); return k.lines();
}

void release(bool lost) {
    if (!g_s) return;
    Kit &k = kit(); for (Backdrop &b : g_s->wall) b.drop(k, lost);
    g_s->faces.release(k, lost); g_s->rooms.release(k, lost); g_s->art.release(k, lost);
    delete g_s; g_s = nullptr;
}
} // namespace tkfront
