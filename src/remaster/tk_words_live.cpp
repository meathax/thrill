#include "tk_words_live.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <type_traits>
#include <utility>

#include "tk_frame_tag.h"
#include "../title/tk_match_profile.h"
#include "../title/tk_timeline.h"
#include "tk_hide.h"
#if defined(PSX_HAS_GAME_DISPATCH)
#include "../ui/tk_menu_lines.h"
#include "cpu_state.h"
#include "func_override.h"
#include "mod_plugins.h"
#include "psx_capture.h"
#include "psx_netplay.h"
#endif

#if defined(PSX_HAS_GAME_DISPATCH)
extern "C" uint8_t *memory_get_ram_ptr(void);
#endif

namespace tkwords {
namespace {
/* GAME.EXE */
constexpr uint32_t kMode = 0xBE6F8, kDemoRuns = 0xBE6F4, kStage = 0xBE6FC, kStands = 0x9F714;                  /* kStands: a pause or a question over a standing picture */
constexpr uint32_t kWords = 0x9F444, kDemoLabel = 0x9F448, kWinWord = 0x9F44C, kBeginWord = 0x9F790;            /* places in the sprite pool */
enum : uint32_t { sGameOver, sContinue, sRematch, sYes, sNo, sRound, sDigit };                                  /* from kWords on; ten digits */
constexpr uint32_t kIntroTimer = 0x9F874, kBeginTimer = 0x9F2B0, kWinTimer = 0x9EED0;
constexpr uint32_t kWinner = 0x9F5D4, kRoundsWon = 0xBE7A0, kMatchOver = 0x9F2B8;
constexpr uint32_t kPorts = 0x959FC, kFighters = 0xDB658, kFighterStride = 0x278, kFighter = 0x15C, kCostume = 0x15E;
constexpr uint32_t kFont = 0xDD580;                                             /* its picture: x y w h in VRAM at +4 */
constexpr uint32_t kLoading[2][4] = {{0x9F294, 0x9F298, 0x9F49C, 0x9F498}, {0x1E6E74, 0x1E6E78, 0x1E6F04, 0x1E6F00}};      /* all sectors, those of the files done, those of the present file, those of it still to come; the same in SLUS_007.52 */
/* PRACTICE.BIN and what it leaves in GAME.EXE: slots of the two fighters, lists of moves by slot */
constexpr uint32_t kDisplays = 0xF2078, kMine = 0x9F5EC, kHis = 0x9F854, kRoom = 0x9FA24, kNames = 0xF2268, kWays = 0xF2208, kChosen = 0x9F6B8, kScroll = 0x9F7D0;
constexpr int kNameSize = 32, kWaySize = 40, kWaySteps = 10;

struct Button { char letter; uint16_t pad; const char *name; };
constexpr Button k_button[] = {
    {'r', 1 << 4, "up"}, {'p', 1 << 5, "right"}, {'s', 1 << 6, "down"}, {'q', 1 << 7, "left"}, {'u', 1 << 8, "L2"}, {'w', 1 << 9, "R2"},
    {'t', 1 << 10, "L1"}, {'v', 1 << 11, "R1"}, {'j', 1 << 12, "triangle"}, {'l', 1 << 13, "circle"}, {'k', 1 << 14, "cross"}, {'i', 1 << 15, "square"}};
const Button *button(char letter) { for (const Button &b : k_button) if (b.letter == letter) return &b; return nullptr; }

struct Ram {
    const uint8_t *r;
    uint32_t w(uint32_t a) const { a &= 0x1FFFFC; return r[a] | (uint32_t)r[a + 1] << 8 | (uint32_t)r[a + 2] << 16 | (uint32_t)r[a + 3] << 24; }
    int i(uint32_t a) const { return (int)w(a); }
    int h(uint32_t a) const { a &= 0x1FFFFE; return (int16_t)(r[a] | r[a + 1] << 8); }
    int b(uint32_t a) const { return r[a & 0x1FFFFF]; }
    static bool in(uint32_t p, uint32_t size = 4) { return p >= 0x80010000u && p < 0x80200000u && size <= 0x80200000u - p; }
    /* Capitals are capitals; from '[' on the font has digits and signs of its own. */
    std::string text(uint32_t p, uint32_t most = 40) const {
        std::string s;
        for (uint32_t n = 0; n < most && in(p + n, 1); ++n) {
            const char c = (char)b(p + n);
            if (!c) break;
            if (c < '[') s += c >= ' ' ? c : '?';
            else if (c < 'e') s += (char)('0' + c - '[');
            else if (const Button *q = button(c)) s.append("<").append(q->name).append(">");
            else switch (c) { case 'e': s += '+'; break; case 'f': s += '-'; break; case 'g': s += '='; break; case 'h': s += '/'; break; case 'x': s += "CR"; break; case 'y': s += "BL"; break; case '{': s += ','; break; case '|': s += '.'; break; default: break; }
        }
        return s;
    }
};

/* ---- practice ---- */
/* A set of buttons as the game keeps it: directions as on the pad, five actions by the letter it has for them now. */
uint16_t pads(const Ram &m, uint32_t set) {
    constexpr struct { uint32_t bit, letter; char usual; } k[] = {{0x1000, 0xF2184, 'r'}, {0x4000, 0xF2186, 's'}, {0x2000, 0xF2182, 'p'}, {0x8000, 0xF2180, 'q'},
                                                                 {0x40, 0xF2198, 'k'}, {0x20, 0xF219E, 'l'}, {0x80, 0xF219A, 'i'}, {0x10, 0xF219C, 'j'}, {1, 0xF21A0, 'u'}};
    uint16_t p = 0;
    for (const auto &q : k) if (set & q.bit) { const Button *b = button((char)m.b(q.letter)); p = (uint16_t)(p | (b ? b : button(q.usual))->pad); }
    return p;
}
std::vector<Step> way(const Ram &m, uint32_t at) {
    std::vector<Step> v;
    for (int n = 0; n < kWaySteps && Ram::in(at); ++n, at += 4) {
        const int t = m.i(at);
        if (!t) break;
        Step s;
        switch (t) {
        case -1: s.sign = kQuarter; break;
        case -2: s.sign = kRightQuarter; break;
        case -3: s.sign = kHalf; break;
        case -4: s.sign = kSpin; break;
        case -5: s.press = pads(m, 0x80); s.keep = true; break;
        case -6: s.press = pads(m, 0x10); s.keep = true; break;
        case -7: s.press = pads(m, 0x40); s.keep = true; break;
        case -8: s.press = pads(m, 0x20); s.keep = true; break;
        case -9: continue;
        default: s.held = pads(m, (uint32_t)t >> 16); s.press = pads(m, (uint32_t)t & 0xFFFF);
        }
        v.push_back(s);
    }
    return v;
}
bool learned(const Ram &m, int move) {
    const uint32_t slot = m.w(0x9F7F0) - 1;
    const int who = slot < 4 ? m.h(kFighters + slot * kFighterStride + kFighter) : -1;
    return who >= 0 && who <= 10 && move >= 0 && move < 64 && (m.b(0xBE80E + (uint32_t)(who * 8 + (move >> 3))) >> (move & 7) & 1);
}
int port(const Ram &m, uint32_t slot) { const uint32_t p = slot < 4 ? m.w(kPorts + slot * 4) : 9; return p < 4 ? (int)p : 0; }
bool drills(const Ram &m) { return m.w(kMode) == 3 && m.w(0xF071C) == 0x27BDFFC0u && m.w(0xF0720) == 0xAFB20020u; }     /* practice, and its code is loaded */

void read_inputs(const Ram &m, Practice &p) {
    const int n = std::clamp(m.i(0x9F75C), 0, 34), mark = m.i(0x9F710) - 1, skip = m.i(0x9F9D8);
    for (int k = 0; k < n; ++k) {
        const int c = m.h(0xD8288 + (uint32_t)k * 2);
        if (c == 0x800 || c == skip || c == 0 || c == 8 || c == 2) continue;
        const uint16_t b = pads(m, (uint32_t)c & 0xFFFF);
        if (!b) continue;
        if (k == mark) p.mark = (int)p.inputs.size();
        p.inputs.push_back(b);
    }
    p.dark = p.mark >= 0 && !(m.w(0x9F9B8) & 7);
}
/* `p` has the presses already: the game draws those before it goes on counting them. */
void read_practice(const Ram &m, Practice &p) {
    const uint32_t slot = m.w(kMine);
    p.display = m.i(kDisplays);
    if (!drills(m) || p.display < 1 || p.display > 2 || slot > 3) { p = {}; return; }
    p.on = true; p.port = port(m, slot);
    p.hits = std::clamp(m.i(0xF21FC), 0, 99); p.damage = std::clamp(m.i(0xF2200), 0, 99); p.total = std::clamp(m.i(0xF2204), 0, 999);
    const uint32_t how = m.w(0xDD320 + slot * 4);
    if (p.display == 1 || !Ram::in(how)) { p.inputs.clear(); p.mark = -1; p.dark = false; if (p.display == 1) return; }
    if (Ram::in(how)) { p.name = m.text(m.w(0xBF868 + slot * 4), kNameSize); p.steps = way(m, how); p.learned = learned(m, m.h(kChosen + slot * 2)); p.done = std::clamp(m.i(0x9F748), 0, 99); p.of = std::clamp(m.i(0x9F610), 0, 99); }
}

/* ---- the pause ---- */
bool read_moves(const Ram &m, uint32_t slot, bool own, Pause &p) {
    if (slot > 3) return false;
    const uint32_t names = m.w(kNames + slot * 4), ways = m.w(kWays + slot * 4);
    const int room = m.i(kRoom), chosen = m.h(kChosen + slot * 2);
    if (!Ram::in(names)) return false;
    p.count = m.i(names); p.first = m.h(kScroll + slot * 2);
    if (p.count < 1 || p.count > 64 || p.first < 0 || p.first >= p.count || room < 1 || room > 16) return false;
    for (int n = p.first; n < std::min(p.count, p.first + room); ++n) {
        Row r; r.id = n; r.text = m.text(names + 4 + (uint32_t)n * kNameSize, kNameSize); r.chosen = n == chosen; r.learned = own && learned(m, n);
        if (Ram::in(ways)) r.steps = way(m, ways + 4 + (uint32_t)n * kWaySize);
        p.rows.push_back(std::move(r));
    }
    return true;
}
/* False when the page is not one of the game's, or its lists are not there. */
bool read_pause(const Ram &m, int page, int seat, Pause &p) {
    constexpr uint32_t title[kPages] = {0x80010030, 0x80010048, 0x80010058, 0x80010070, 0x800EEDC0, 0x800EEDD8, 0x800EEDF0, 0x800EECD8, 0x800EECC8, 0x800EECC8, 0x800EECA4};
    p = {};
    if (page < 0 || page >= kPages || (page >= kOptions && !drills(m))) return false;
    p.on = true; p.page = page; p.seat = seat >= 0 && seat < 4 ? seat : -1; p.port = p.seat < 0 ? -1 : port(m, (uint32_t)seat);
    const bool drill = m.w(kMode) == 3;
    p.top = (float)m.i(drill ? 0x9EF8C : 0x9EF84); p.bottom = p.top + (float)m.i(drill ? 0x9EF90 : 0x9EF88);
    p.title = m.text(title[page]);
    const char digit = (char)('1' + std::max(p.port, 0));
    if (page <= kQuit) { p.who = m.text(p.seat < 0 ? 0x80010018 : 0x80010024); if (p.seat >= 0 && p.who.size() > 7) p.who[7] = digit; }      /* CONFIRM QUIT has its own ALL PLAYER, with the S missing */
    if (page == kUnplugged && p.title.size() > 11) p.title[11] = digit;
    const auto list = [&](uint32_t at, int chosen, unsigned shows) {
        for (int n = 0; n < 16; ++n) {
            const uint32_t t = m.w(at + (uint32_t)n * 4);
            if (!t) break;
            if (!(shows >> n & 1)) continue;
            if (!Ram::in(t)) return false;
            Row r; r.id = n; r.text = m.text(t); r.chosen = n == chosen;
            p.rows.push_back(std::move(r));
        }
        p.count = (int)p.rows.size();
        return !p.rows.empty();
    };
    const uint32_t his = m.w(kHis) & 3;
    const unsigned mask = (unsigned)m.h(0x9EE6A) & 0xFFFF;
    bool ok = true;
    switch (page) {
    case kPaused:   ok = list(0x947E8, m.i(0x9F5C0), ~0u); break;
    case kQuit:     ok = list(0x947F4, m.i(0x9F7E0), ~0u); break;
    case kOptions:  ok = list(0xF2094, m.i(0x9EF64), mask); break;
    case kPlayer:   ok = list(0xF20B4, m.i(0x939F0 + (m.w(kMine) & 3) * 4), mask); break;
    case kOpponent: ok = list(0xF20B4, m.i(0x939F0 + his * 4), mask); break;
    case kMoves:    ok = read_moves(m, m.w(kMine), true, p); break;
    case kAction:   ok = list(m.w(0x93A00 + his * 4) == 5 ? 0xF212C : 0xF2114, m.i(0x9EF68), ~0u); break;
    case kOpponentMoves: ok = read_moves(m, m.w(kHis), false, p); break;
    case kDisplay: {
        constexpr uint32_t t[] = {0x800EEE28, 0x800EEE2C, 0x800EEE34};
        for (int n = 0; n < 3; ++n) { Row r; r.id = n; r.text = m.text(t[n]); r.chosen = n == m.i(kDisplays); p.rows.push_back(std::move(r)); }
        p.count = 3; break;
    }
    default: break;
    }
    for (size_t n = 0; n < p.rows.size(); ++n) if (p.rows[n].chosen) p.cursor = (int)n;
    return ok;
}

/* ---- as text ---- */
#define F(n) a(#n, v.n, d.n);
template <class A> void io(A &a, Word &v, const Word &d) { F(on) F(x) F(y) F(scale) F(light) F(timer) F(age) F(left) F(gone) }
template <class A> void io(A &a, Round &v, const Round &d) { io(a, static_cast<Word &>(v), static_cast<const Word &>(d)); F(number) }
template <class A> void io(A &a, Begin &v, const Begin &d) { io(a, static_cast<Word &>(v), static_cast<const Word &>(d)); }
template <class A> void io(A &a, Win &v, const Win &d) { io(a, static_cast<Word &>(v), static_cast<const Word &>(d)); F(seat) F(fighter) F(costume) F(rounds) F(match) }
template <class A> void io(A &a, Demo &v, const Demo &d) { io(a, static_cast<Word &>(v), static_cast<const Word &>(d)); F(running) }
template <class A> void io(A &a, Step &v, const Step &d) { F(held) F(press) F(sign) F(keep) }
template <class A> void io(A &a, Row &v, const Row &d) { F(text) F(id) F(chosen) F(learned) F(steps) }
template <class A> void io(A &a, Pause &v, const Pause &d) { F(on) F(page) F(seat) F(port) F(title) F(who) F(cursor) F(first) F(count) F(top) F(bottom) F(rows) }
template <class A> void io(A &a, Continue &v, const Continue &d) { F(on) F(rematch) F(yes) F(seconds) F(left) F(port) }
template <class A> void io(A &a, Practice &v, const Practice &d) { F(on) F(display) F(port) F(name) F(learned) F(steps) F(done) F(of) F(inputs) F(mark) F(dark) F(hits) F(damage) F(total) }
template <class A> void io(A &a, Loading &v, const Loading &d) { F(on) F(next) F(done) }
template <class A> void io(A &a, Frame &v, const Frame &d) { F(flip) F(vblank) F(ox) F(kx) F(oy) F(ky) F(side) F(mode) F(round) F(begin) F(win) F(demo) F(practice) F(pause) F(cont) F(loading) }
#undef F

constexpr const char *k_sign[] = {"", "quarter", "half", "spin", "right quarter"};
std::string in_quotes(std::string_view s) {
    std::string t = "\"";
    for (const char c : s) { if (c == '"' || c == '\\') t += '\\'; if ((unsigned char)c >= ' ') t += c; }
    return t += '"';
}
struct Writer {
    std::string s;
    template <class T> void operator()(const char *key, T &v, const T &usual) {
        if constexpr (std::is_same_v<T, std::string> || !std::is_class_v<T>) { if (v == usual) return; }
        const std::string t = text(v);
        if (t == "{}" || t == "[]") return;
        if (!s.empty()) s += ',';
        s += '"'; s += key; s += "\":"; s += t;
    }
    template <class T> static std::string text(T &v) {
        if constexpr (std::is_same_v<T, bool>) return v ? "true" : "false";
        else if constexpr (std::is_same_v<T, uint16_t>) return in_quotes(plain(v));
        else if constexpr (std::is_same_v<T, Sign>) return in_quotes(k_sign[std::clamp((int)v, 0, 4)]);
        else if constexpr (std::is_same_v<T, std::string>) return in_quotes(v);
        else if constexpr (std::is_floating_point_v<T>) { char b[32]; std::snprintf(b, sizeof b, "%.6g", (double)v); return b; }
        else if constexpr (std::is_integral_v<T>) return std::to_string(v);
        else { Writer w; io(w, v, T{}); return '{' + w.s + '}'; }
    }
    template <class T> static std::string text(std::vector<T> &v) { std::string t = "["; for (T &i : v) { if (t.size() > 1) t += ','; t += text(i); } return t += ']'; }
};

struct Json {
    enum Kind { Null, Flag, Number, Text, List, Object } kind = Null;
    double number = 0; std::string text; std::vector<std::pair<std::string, Json>> in;
    const Json *find(const char *k) const { for (const auto &p : in) if (p.first == k) return &p.second; return nullptr; }
};
struct Parser {
    std::string_view s;
    void space() { while (!s.empty() && std::strchr(" \t\r\n", s[0]) && s[0]) s.remove_prefix(1); }
    bool take(std::string_view w) { if (s.substr(0, w.size()) != w) return false; s.remove_prefix(w.size()); return true; }
    bool string(std::string &t) {
        if (!take("\"")) return false;
        while (!s.empty() && s[0] != '"') { if (s[0] == '\\') s.remove_prefix(1); if (s.empty()) return false; t += s[0]; s.remove_prefix(1); }
        return take("\"");
    }
    bool value(Json &j, int depth = 0) {
        space();
        if (s.empty() || depth > 8) return false;
        if (s[0] == '"') { j.kind = Json::Text; return string(j.text); }
        if (const bool object = s[0] == '{'; object || s[0] == '[') {
            const char *const end = object ? "}" : "]";
            j.kind = object ? Json::Object : Json::List; s.remove_prefix(1);
            for (space(); !take(end); space()) {
                if (!j.in.empty() && !take(",")) return false;
                auto &e = j.in.emplace_back();
                if (object) { space(); if (!string(e.first)) return false; space(); if (!take(":")) return false; }
                if (!value(e.second, depth + 1)) return false;
            }
            return true;
        }
        if (take("true")) { j.kind = Json::Flag; j.number = 1; return true; }
        if (take("false")) { j.kind = Json::Flag; return true; }
        if (take("null")) return true;
        const std::string n(s.substr(0, s.find_first_not_of("+-.0123456789eE")));
        char *stop = nullptr;
        j.kind = Json::Number; j.number = std::strtod(n.c_str(), &stop); s.remove_prefix(n.size());
        return !n.empty() && !*stop && std::isfinite(j.number);
    }
};
struct Reader {
    const Json &o;
    template <class T> void operator()(const char *key, T &v, const T &) { if (const Json *j = o.find(key)) get(*j, v); }
    template <class T> static void get(const Json &j, T &v) {
        if constexpr (std::is_same_v<T, bool>) v = j.number != 0;
        else if constexpr (std::is_same_v<T, uint16_t>) { v = 0; for (const Button &b : k_button) if (("+" + j.text + "+").find(std::string("+") + b.name + "+") != std::string::npos) v = (uint16_t)(v | b.pad); }
        else if constexpr (std::is_same_v<T, Sign>) { for (int n = 0; n < 5; ++n) if (j.text == k_sign[n]) v = (Sign)n; }
        else if constexpr (std::is_same_v<T, std::string>) v = j.text;
        else if constexpr (std::is_floating_point_v<T>) v = (T)std::clamp(j.number, -1e9, 1e9);
        else if constexpr (std::is_same_v<T, uint32_t>) v = (uint32_t)std::clamp(j.number, 0., 4294967295.);
        else if constexpr (std::is_integral_v<T>) v = (T)std::clamp(j.number, -1e9, 1e9);
        else { Reader r{j}; io(r, v, T{}); }
    }
    template <class T> static void get(const Json &j, std::vector<T> &v) { v.assign(std::min<size_t>(j.in.size(), 64), T{}); for (size_t n = 0; n < v.size(); ++n) get(j.in[n].second, v[n]); }
};

/* ---- the emulation thread's state ---- */
/* How long a word has been there, and gone. The game's own timer counts its ticks: so it is right after a
 * loaded state, a rewind and an online match that went back, too. */
template <class W> struct Follow {
    W last; bool seen = false; int ticks = 0; float stood = 0; uint32_t went = 0;
    W step(W now, int n, uint32_t t, float tick) {
        n = std::max(n, 0);
        if (now.on) {
            now.age = last.on && n == ticks ? last.age : last.on && n == ticks + 1 ? last.age + tick : (float)n * tick;
            now.gone = -1; last = now; ticks = n; seen = true;
        } else if (seen) {
            if (last.on) { went = t; stood = last.age + tick; last.on = false; last.left = 0; }
            if (t - went > 60) *this = {}; else { last.gone = (float)(t - went) / 60.f; last.age = stood + last.gone; }
        }
        return last;
    }
};
std::atomic<int> g_wanted{0};
std::atomic<int> g_ready{[] { const char *e = std::getenv("TK_WORDS_READY"); return e && *e == '1' ? 1 : 0; }()};
std::atomic<uint32_t> g_vblank{0};
std::mutex g_mu;                             /* covers all below */
tktag::Recent<Frame> g_frames;               /* scenes: only what is left out on the page */
enum class SettingsRow { Absent, Dim, Lit };
struct Over {
    Frame f;
    bool drawn = false, out = false, practice_out = false;   /* out: left out on the page */
    SettingsRow settings = SettingsRow::Absent;
    uint32_t serial = 0;
} g_over;
uint32_t g_over_serial = 0;
std::shared_ptr<const Frame> g_both; uint32_t g_both_serial = 0; std::shared_ptr<const Frame> g_both_scene;       /* that over its scene, as last asked for */
Loading g_loading; uint32_t g_loading_flip = 0;                              /* the last scene before */
int g_loading_by = 0, g_loading_all = 0; bool g_loading_old = false;         /* which program loads how much; old: its counters still have the last loading */
Frame g_view;                                /* where the screen is in the picture, from the last list */
Frame g_says; bool g_unsaid = false;         /* the scene as the game says it, for the log: complete when the next list comes */
std::vector<tkhide::Rect> g_rects;           /* the font, then every word seen */
bool g_hiding = false;
std::shared_ptr<const Pause> g_standing;     /* the pause as it was drawn last, while it stands */
bool g_unknown = true;                       /* a state was loaded: nobody saw what its standing picture shows */
struct Words { Follow<Round> round; Follow<Begin> begin; Follow<Win> win; } g_words, g_words_before;     /* before: without the present picture, which may take more than one list */
uint32_t g_last_list = 0, g_tick = 2, g_clock = 0;           /* 1/60 s: from one picture to the next, which the timers count; the words' time, which stands when the game does */
Practice g_presses;
int g_digit = -1; uint32_t g_digit_at = 0;

const char *setting(const char *name) { const char *e = std::getenv(name); return e && *e ? e : nullptr; }
bool logging() { static const bool on = setting("TK_WORDS_LOG") != nullptr; return on; }
bool busy() { return logging() || (g_wanted.load() && g_ready.load()); }

/* Ask the input filter outside g_mu: it takes a snapshot of the pause itself. */
SettingsRow original_row(const Pause &p) {
#if defined(PSX_HAS_GAME_DISPATCH)
    if (!tk_words_forged()) {
        const auto v = tkentry::view(p);
        if (!v.lines.empty()) return v.line < 0 ? SettingsRow::Dim : SettingsRow::Lit;
    }
#else
    (void)p;
#endif
    return SettingsRow::Absent;
}

/* From here on the game's words leave no picture, if that is what is wanted. */
bool conceal(bool may) {
    const bool on = may && g_wanted.load() && g_ready.load() && !g_rects.empty();
    tkhide::set(tkhide::kWords, g_rects.data(), on ? (int)g_rects.size() : 0);
    g_hiding = on;
    return on;
}
void add(const tkhide::Rect &q) {
    if (g_rects.size() < 48 && std::none_of(g_rects.begin(), g_rects.end(), [&](const tkhide::Rect &o) { return q.x >= o.x && q.y >= o.y && q.x + q.w <= o.x + o.w && q.y + q.h <= o.y + o.h; })) g_rects.push_back(q);
}
void add_font(const Ram &m) {
    const int x = m.h(kFont + 4), y = m.h(kFont + 6), w = m.h(kFont + 8), h = m.h(kFont + 10);
    if (x >= 0 && y >= 0 && w == 64 && h == 52 && x + w <= 1024 && y + h <= 512) add({(short)x, (short)y, (short)w, (short)h});
}
void stamp(Frame &f) { f.vblank = g_vblank.load(); f.ox = g_view.ox; f.kx = g_view.kx; f.oy = g_view.oy; f.ky = g_view.ky; f.side = g_view.side; }
Frame blank(uint32_t flip) { Frame f; f.flip = flip; f.mode = g_view.mode; stamp(f); return f; }
bool says_anything(const Frame &f) { const auto w = [](const Word &x) { return x.on || x.gone >= 0; }; return w(f.round) || w(f.begin) || w(f.win) || f.demo.running || f.practice.on; }

unsigned long long shot() {
#if defined(PSX_HAS_GAME_DISPATCH)
    return psx_capture_frame_index();
#else
    return 0;
#endif
}
void log(const Frame &f) {
    static std::FILE *const out = logging() ? std::fopen(setting("TK_WORDS_LOG"), "wb") : nullptr;
    static std::string last;
    if (!out) return;
    Frame c = f; c.flip = c.vblank = 0; c.cont.left = 0; c.loading.done = std::floor(c.loading.done * 10) / 10;         /* a clock is no news */
    for (Word *w : {static_cast<Word *>(&c.round), static_cast<Word *>(&c.begin), static_cast<Word *>(&c.win)}) { w->age = w->left = 0; w->gone = std::min(w->gone, 0.f); }
    std::string key = to_json(c);
    if (key == last) return;
    last.swap(key);
    std::string t = to_json(f);
    t.insert(1, "\"shot\":" + std::to_string(shot()) + (g_hiding ? ",\"hidden\":true," : ","));
    t += '\n'; std::fwrite(t.data(), 1, t.size(), out); std::fflush(out);
}
/* What stands at a tick. The rectangles stay: they are the same words' wherever a match goes back to. */
struct Stand {
    uint32_t vblank; Over over; Loading loading; uint32_t loading_flip; int loading_by, loading_all; bool loading_old;
    Frame view, says; bool unsaid, hiding; std::shared_ptr<const Pause> standing; bool unknown; Words words, words_before;
    uint32_t last_list, tick, clock; Practice presses; int digit; uint32_t digit_at;
};
Stand keep() {
    std::lock_guard<std::mutex> l(g_mu);
    return {g_vblank.load(), g_over, g_loading, g_loading_flip, g_loading_by, g_loading_all, g_loading_old, g_view, g_says, g_unsaid, g_hiding, g_standing, g_unknown, g_words, g_words_before,
            g_last_list, g_tick, g_clock, g_presses, g_digit, g_digit_at};
}
void back(const Stand &s) {
    std::lock_guard<std::mutex> l(g_mu);
    g_vblank.store(s.vblank); g_over = s.over; g_over.serial = ++g_over_serial;
    g_loading = s.loading; g_loading_flip = s.loading_flip; g_loading_by = s.loading_by; g_loading_all = s.loading_all; g_loading_old = s.loading_old;
    g_view = s.view; g_says = s.says; g_unsaid = s.unsaid; g_standing = s.standing; g_unknown = s.unknown; g_words = s.words; g_words_before = s.words_before;
    g_last_list = s.last_list; g_tick = s.tick; g_clock = s.clock; g_presses = s.presses; g_digit = s.digit; g_digit_at = s.digit_at;
    conceal(s.hiding);
}
const tktime::Add<keep, back> g_kept("words", tk_words_leave);

void settle() { if (g_unsaid) { g_unsaid = false; if (logging()) log(g_says); } }

Over &over(uint32_t flip) {
    if (g_over.f.flip != flip) { g_over = {}; g_over.f = blank(flip); g_digit = -1; }
    stamp(g_over.f); g_over.f.mode = g_view.mode; g_over.serial = ++g_over_serial;
    return g_over;
}

/* ---- one list ---- */
struct List {
    const Ram &m; const tkhud::Pool &pool;
    uint32_t word(uint32_t i) const {                                          /* a word this list draws; its picture is known from now on */
        const uint32_t p = i && i < tkhud::Pool::kSize ? pool.shown(i) : 0;
        short q[4];
        if (p && tkhud::cell(m.r, p, q)) add({q[0], q[1], q[2], q[3]});
        return p;
    }
    int light(uint32_t i) const { return m.h(tkhud::Pool::record(i) + 0x26); }
    void place(Word &w, uint32_t i, uint32_t packet, uint32_t second = 0) const {
        int x0 = 4096, y0 = 4096, x1 = -4096, y1 = -4096;
        for (const uint32_t p : {packet, second}) if (p) for (uint32_t k = 8; k < 40; k += 8) {
            const int x = m.h(p + k), y = m.h(p + k + 2);
            x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y);
        }
        w.on = true; w.x = 256 + (float)(x0 + x1) / 2; w.y = 120 + (float)(y0 + y1) / 2;
        w.scale = (float)m.h(tkhud::Pool::record(i) + 0x14) / 4096.f; w.light = (float)light(i) / 128.f;
    }
};
void read_question(const List &l, uint32_t flip) {
    const uint32_t words = l.m.w(kWords);
    if (!l.word(words + sGameOver)) return;                                    /* the pause: its words were on the page before this list */
    tk_frame_no_scene(flip);                                                   /* the page is black by now: no blood or light of the last scene goes over the words */
    Over &o = over(flip);
    if (!busy()) { o.drawn = true; o.out = false; return; }
    Continue c; c.on = true;
    c.rematch = l.word(words + sRematch) != 0; l.word(words + sContinue); l.word(words + sYes); l.word(words + sNo);
    c.yes = l.light(words + sYes) >= l.light(words + sNo);
    if (!tk_match_active()) for (uint32_t s = 4; s-- > 0;) if (l.m.w(kFighters + s * kFighterStride + 0x108)) c.port = port(l.m, s);      /* 0x8001EB50: people answer, nobody else. Online everybody plays with his own first pad */
    for (uint32_t d = 0; d < 10; ++d) if (l.word(words + sDigit + d) && !c.rematch) c.seconds = (int)d;
    if (c.seconds != g_digit) { g_digit = c.seconds; g_digit_at = o.f.vblank; }
    if (c.seconds >= 0) c.left = (float)c.seconds + 1 - std::min((float)(o.f.vblank - g_digit_at) / 60.f, 1.f);
    /* Nothing takes these words off the page again: the look they came in stays. */
    const bool fresh = !g_unknown && (!o.drawn || o.out);
    o.f.cont = c; o.out = conceal(fresh); o.drawn = true;
    if (logging()) log(o.f);
}
void read_scene(const List &l, Frame &f) {
    const Ram &m = l.m;
    const uint32_t words = m.w(kWords);
    if (f.flip != g_says.flip) {
        if (const uint32_t took = f.vblank - g_last_list; g_last_list && took <= 12) g_tick = std::max(took, 1u);      /* longer: a pause */
        g_clock += g_tick; g_last_list = f.vblank; g_words_before = g_words;
    }
    const float tick = (float)g_tick / 60.f;
    Round r = f.round; Begin b = f.begin; Win w = f.win;                       /* what an earlier list of this picture had */
    if (const uint32_t p = l.word(words + sRound)) {
        uint32_t digit = 0;
        for (uint32_t d = 0; d < 10; ++d) if (const uint32_t q = l.word(words + sDigit + d)) { digit = q; r.number = (int)d; }
        l.place(r, words + sRound, p, digit);
        r.timer = m.i(kIntroTimer); r.left = (float)std::max(0, 0x6F - r.timer) * tick;
    }
    if (const uint32_t p = l.word(m.w(kBeginWord))) { l.place(b, m.w(kBeginWord), p); b.timer = m.i(kBeginTimer); b.left = (float)std::max(0, b.timer) * tick; }
    if (const uint32_t p = l.word(m.w(kWinWord))) {
        const uint32_t seat = m.w(kWinner) & 3, who = kFighters + seat * kFighterStride;
        l.place(w, m.w(kWinWord), p); w.timer = m.i(kWinTimer); w.left = (float)std::max(0, w.timer - 0x1E) * tick;
        w.seat = (int)seat; w.fighter = std::clamp(m.h(who + kFighter), 0, 10); w.costume = std::clamp(m.h(who + kCostume), 0, 3);
        w.rounds = m.b(kRoundsWon + seat); w.match = m.w(kMatchOver) != 0;
    }
    g_words = g_words_before;
    f.round = g_words.round.step(r, r.timer - 0x34, g_clock, tick);            /* the timers' values in a word's first picture */
    f.begin = g_words.begin.step(b, 0x2C - b.timer, g_clock, tick);
    f.win = g_words.win.step(w, 0x41 - w.timer, g_clock, tick);
    f.demo.running = m.w(kDemoRuns) != 0;
    if (const uint32_t p = l.word(m.w(kDemoLabel))) { l.place(f.demo, m.w(kDemoLabel), p); f.demo.x -= f.side; }
}

/* ---- TK_WORDS_REHEARSE ---- */
/* Seconds, and what the game would say. The moves are made up. */
constexpr struct { float s; const char *json; } k_play[] = {
    {3, R"({"is":"round","round":{"on":true,"number":1,"timer":52,"left":1.97}})"},
    {2.5f, R"({"is":"begin","begin":{"on":true,"timer":44,"left":1.47}})"},
    {3.5f, R"({"is":"win","mode":4,"win":{"on":true,"timer":65,"left":2.33,"fighter":6,"rounds":1}})"},
    {3.5f, R"({"is":"win.match","mode":4,"win":{"on":true,"timer":65,"left":2.33,"seat":1,"fighter":8,"costume":2,"rounds":2,"match":true}})"},
    {3, R"({"is":"round","mode":4,"round":{"on":true,"number":5,"timer":52,"left":1.97}})"},
    {3, R"({"is":"demo","mode":1,"demo":{"running":true,"on":true,"x":64,"y":211}})"},
    {4, R"({"is":"practice.full","mode":3,"practice":{"on":true,"display":2,"name":"LOW SWEEP","steps":[{"press":"right"},{"press":"right"},{"press":"circle"}],"of":3,"done":1,"inputs":["right"]}})"},
    {4, R"({"is":"practice.full","mode":3,"practice":{"on":true,"display":2,"name":"LONG THROW ACROSS THE ROOM","learned":true,"steps":[{"sign":"half"},{"press":"triangle"},{"sign":"spin"},{"press":"cross+square"},{"sign":"right quarter"},{"held":"down","press":"square"},{"press":"circle","keep":true},{"press":"L2+square"},{"sign":"quarter"},{"press":"cross"}],"of":10,"done":4,"inputs":["down","right","triangle","left","down","right","cross","square","down","square","circle","L2","square","right","up"],"mark":13,"hits":12,"damage":45,"total":188}})"},
    {3, R"({"is":"practice.partial","mode":3,"practice":{"on":true,"display":1,"hits":3,"damage":27,"total":104}})"},
    {3, R"({"is":"pause.paused","pause":{"on":true,"seat":1,"port":1,"title":"GAME PAUSED","who":"PLAYER 2","count":2,"top":-37,"bottom":38,"rows":[{"text":"RESUME"},{"text":"QUIT","id":1}]}})"},
    {3, R"({"is":"pause.quit","pause":{"on":true,"page":1,"title":"CONFIRM QUIT","who":"ALL PLAYERS","count":2,"top":-37,"bottom":38,"rows":[{"text":"NO"},{"text":"YES","id":1}]}})"},
    {2, R"({"is":"pause.unplugged","pause":{"on":true,"page":2,"seat":0,"port":0,"title":"CONTROLLER 1 UNPLUGGED","top":-37,"bottom":38}})"},
    {2, R"({"is":"pause.no controllers","pause":{"on":true,"page":3,"title":"NO CONTROLLERS CONNECTED","top":-37,"bottom":38}})"},
    {4, R"({"is":"pause.options","mode":3,"pause":{"on":true,"page":4,"seat":0,"port":0,"title":"PRACTICE MODE OPTIONS","count":7,"top":-89,"bottom":90,"rows":[{"text":"CHANGE CHARACTERS"},{"text":"CHANGE CURRENT MOVE","id":1},{"text":"OPPONENT ACTION","id":2},{"text":"RESET POSITION","id":3},{"text":"INFORMATION DISPLAY","id":4},{"text":"RESUME","id":5},{"text":"QUIT","id":6}]}})"},
    {5, R"({"is":"pause.player","mode":3,"pause":{"on":true,"page":5,"seat":0,"port":0,"title":"SELECT PLAYER CHARACTER","count":11,"top":-89,"bottom":90,"rows":[{"text":"TORMENTOR"},{"text":"ODDBALL","id":1},{"text":"BELLADONNA","id":2},{"text":"DR FAUSTUS","id":3},{"text":"IMP","id":4},{"text":"VIOLET","id":5},{"text":"MAMMOTH","id":6},{"text":"CLEETUS","id":7},{"text":"CAIN","id":8},{"text":"JUDAS","id":9},{"text":"MARUKKA","id":10}]}})"},
    {3, R"({"is":"pause.opponent","mode":3,"pause":{"on":true,"page":6,"seat":0,"port":0,"title":"SELECT OPPONENT CHARACTER","count":3,"top":-89,"bottom":90,"rows":[{"text":"TORMENTOR"},{"text":"ODDBALL","id":1},{"text":"BELLADONNA","id":2}]}})"},
    {5, R"({"is":"pause.moves","mode":3,"pause":{"on":true,"page":7,"seat":0,"port":0,"title":"CHANGE CURRENT MOVE","first":4,"count":31,"top":-89,"bottom":90,"rows":[{"text":"HIGH KICK","id":4,"learned":true,"steps":[{"press":"cross"}]},{"text":"KNEE","id":5,"learned":true,"steps":[{"press":"right"},{"press":"cross"}]},{"text":"SPINNING KICK","id":6,"steps":[{"press":"right"},{"press":"left"},{"press":"cross"}]},{"text":"CHARGED PUNCH","id":7,"steps":[{"sign":"quarter"},{"press":"square"}]},{"text":"CHARGED UPPERCUT","id":8,"steps":[{"sign":"right quarter"},{"press":"square"}]},{"text":"SHOULDER RUN","id":9,"learned":true,"steps":[{"press":"right"},{"press":"right"},{"press":"square"}]},{"text":"THROW","id":10,"steps":[{"press":"cross+square"}]},{"text":"PUNCH FROM CROUCH","id":11,"steps":[{"press":"L2+square"}]}]}})"},
    {3, R"({"is":"pause.action","mode":3,"pause":{"on":true,"page":8,"seat":0,"port":0,"title":"OPPONENT ACTION","count":5,"top":-89,"bottom":90,"rows":[{"text":"STAND"},{"text":"CROUCH","id":1},{"text":"STAND BLOCK","id":2},{"text":"CROUCH BLOCK","id":3},{"text":"ATTACK","id":4}]}})"},
    {3, R"({"is":"pause.opponent moves","mode":3,"pause":{"on":true,"page":9,"seat":0,"port":0,"title":"OPPONENT ACTION","count":3,"top":-89,"bottom":90,"rows":[{"text":"HIGH KICK","steps":[{"press":"cross"}]},{"text":"FLYING KICK","id":1,"steps":[{"press":"right"},{"press":"cross"}]},{"text":"SLOW SWEEP","id":2,"steps":[{"sign":"spin"},{"press":"cross"}]}]}})"},
    {3, R"({"is":"pause.display","mode":3,"pause":{"on":true,"page":10,"seat":0,"port":0,"title":"INFORMATION DISPLAY","count":3,"top":-89,"bottom":90,"rows":[{"text":"OFF"},{"text":"PARTIAL","id":1},{"text":"FULL","id":2}]}})"},
    {10, R"({"is":"continue","cont":{"on":true,"seconds":9,"left":10}})"},
    {4, R"({"is":"rematch","mode":1,"cont":{"on":true,"rematch":true}})"},
    {4, R"({"is":"loading","loading":{"on":true}})"},
    {4, R"({"is":"loading.next","loading":{"on":true,"next":true}})"},
};
void run(Word &w, float t, int first, int last, float ticks) {                 /* a word lives on from what it was; ticks a second */
    if (!w.on) return;
    w.age += t; w.left -= t;
    if (w.left < 0) { w.on = false; w.gone = -w.left; w.left = 0; }
    if (w.gone > 1) { w = Word{}; return; }
    const int n = std::min((int)(w.age * ticks + .01f), std::abs(last - first)); w.timer = first < last ? first + n : first - n;
}
/* Null: not asked for. */
std::shared_ptr<const Frame> rehearse(uint32_t flip) {
    static const std::vector<std::pair<float, Frame>> play = [] {
        std::vector<std::pair<float, Frame>> v;
        const char *const e = setting("TK_WORDS_REHEARSE");
        if (!e) return v;
        namespace fs = std::filesystem;
        std::error_code no; const fs::path at(e); std::vector<fs::path> files;
        if (fs::is_directory(at, no)) { for (const auto &q : fs::directory_iterator(at, no)) if (q.path().extension() == ".json") files.push_back(q.path()); } else if (fs::is_regular_file(at, no)) files.push_back(at);
        std::sort(files.begin(), files.end());
        for (const auto &p : files) { std::ifstream in(p, std::ios::binary); const std::string s((std::istreambuf_iterator<char>(in)), {}); Frame f; if (from_json(s, f)) v.push_back({3.f, f}); }
        if (files.empty()) for (const auto &q : k_play) { Frame f; if ((!std::strcmp(e, "1") || std::string_view(q.json).substr(7, 24).find(e) != std::string_view::npos) && from_json(q.json, f)) v.push_back({q.s, f}); }
        return v;
    }();
    float all = 0; for (const auto &p : play) all += p.first;
    if (all <= 0) return nullptr;
    const uint32_t now = g_vblank.load(); float t = std::fmod((float)(now % 3600000u) / 60.f, all); size_t n = 0;
    while (n + 1 < play.size() && t >= play[n].first) t -= play[n++].first;
    auto f = std::make_shared<Frame>(play[n].second);
    run(f->round, t, 0x34, 0x6E, 30); run(f->begin, t, 0x2C, 1, 30); run(f->win, t, 0x41, 0x1F, 15);
    if (f->begin.on) f->begin.scale = std::min(1.f, f->begin.age * 30 * 400 / 4096);
    f->demo.on = f->demo.running && std::fmod(t, 32 / 30.f) < 16 / 30.f;
    if (f->practice.mark >= 0) f->practice.dark = (int)(t * 30) % 8 == 0;
    if (Pause &p = f->pause; p.on && !p.rows.empty()) { p.cursor = (std::max(p.cursor, 0) + (int)(t / .6f)) % (int)p.rows.size(); for (size_t i = 0; i < p.rows.size(); ++i) p.rows[i].chosen = (int)i == p.cursor; }
    if (f->cont.on) { f->cont.yes = std::fmod(t, 2.f) < 1.4f; if (f->cont.seconds >= 0) { f->cont.left = std::max(0.f, f->cont.left - t); f->cont.seconds = std::min(9, (int)f->cont.left); } }
    if (f->loading.on && f->loading.done <= 0) f->loading.done = std::min(1.f, t / play[n].first * 1.15f);
    std::lock_guard<std::mutex> l(g_mu);
    f->flip = flip; stamp(*f);
    return f;
}
} // namespace

std::string plain(uint16_t pads_) { std::string s; for (const Button &b : k_button) if (pads_ & b.pad) { if (!s.empty()) s += '+'; s += b.name; } return s; }

std::string name(const Frame &f) {
    static const char *const page[kPages] = {"paused", "quit", "unplugged", "no controllers", "options", "player", "opponent", "moves", "action", "opponent moves", "display"};
    if (f.loading.on) return f.loading.next ? "loading.next" : "loading";
    if (f.cont.on) return f.cont.rematch ? "rematch" : "continue";
    if (f.pause.on) return std::string("pause.") + page[std::clamp(f.pause.page, 0, kPages - 1)];
    const auto word = [](const Word &w, const char *n) { return w.on ? std::string(n) : w.gone >= 0 ? std::string(n) + ".gone" : std::string(); };
    if (f.win.on || f.win.gone >= 0) return word(f.win, f.win.match ? "win.match" : "win");
    if (f.begin.on || f.begin.gone >= 0) return word(f.begin, "begin");
    if (f.round.on || f.round.gone >= 0) return word(f.round, "round");
    if (f.practice.on) return f.practice.display == 2 ? "practice.full" : "practice.partial";
    return f.demo.running ? "demo" : "nothing";
}
std::string to_json(const Frame &f) {
    Writer w; io(w, const_cast<Frame &>(f), Frame{});                          /* a writer changes nothing */
    return "{\"is\":" + in_quotes(name(f)) + (w.s.empty() ? "" : "," + w.s) + '}';
}
bool from_json(std::string_view s, Frame &f) {
    Json j; Parser p{s};
    if (!p.value(j) || !j.find("is")) return false;
    p.space();
    if (!p.s.empty()) return false;
    f = {}; Reader::get(j, f);
    return true;
}

std::shared_ptr<const Pause> standing() { std::lock_guard<std::mutex> l(g_mu); return g_standing; }
int quit_cursor(int fallback) {
#if defined(PSX_HAS_GAME_DISPATCH)
    if (const uint8_t *ram = memory_get_ram_ptr()) return Ram{ram}.i(0x9F7E0) != 0 ? 1 : 0;
#endif
    return fallback != 0 ? 1 : 0;
}
std::shared_ptr<const Frame> frame(uint32_t flip) {
    if (!g_wanted.load() || !g_ready.load()) return nullptr;
    if (flip) if (auto f = rehearse(flip)) return f;
    std::lock_guard<std::mutex> l(g_mu);
    if (!flip) {
        if (!g_loading.on) return nullptr;
        auto f = std::make_shared<Frame>(blank(0));
        f->loading = g_loading;
        return f;
    }
    auto scene = g_frames.get(flip);                                           /* of a pause: what it stands over */
    if (flip != g_over.f.flip || !(g_over.out || g_over.practice_out)) return scene;
    if (g_both && g_both_serial == g_over.serial && g_both_scene == scene) return g_both;
    auto f = std::make_shared<Frame>(scene ? *scene : g_over.f);
    f->flip = flip; f->vblank = g_over.f.vblank; f->mode = g_over.f.mode;
    f->practice = g_over.practice_out ? g_over.f.practice : Practice{};
    f->pause = g_over.out ? g_over.f.pause : Pause{}; f->cont = g_over.out ? g_over.f.cont : Continue{};
    g_both = f; g_both_serial = g_over.serial; g_both_scene = scene;
    return f;
}
} // namespace tkwords

using namespace tkwords;

extern "C" {
int  tk_words_wanted(void) { return g_wanted.load(); }
int  tk_words_forged(void) { return g_wanted.load() && g_ready.load(); }
/* Off counts at once, on from the next time the game draws. */
void tk_words_set_wanted(int on) { g_wanted.store(on != 0); if (!on) { std::lock_guard<std::mutex> l(g_mu); conceal(false); } }
void tk_words_set_ready(int on) { g_ready.store(on != 0); if (!on) { std::lock_guard<std::mutex> l(g_mu); conceal(false); } }
void tk_words_leave(void) {
    std::lock_guard<std::mutex> l(g_mu);
    settle(); conceal(false); g_rects.clear();                                /* another fight may have something else there */
    if (g_loading.on && logging()) log(blank(0));
    g_standing.reset(); g_frames.clear(); g_over = {}; g_both.reset(); g_both_scene.reset(); g_loading = {}; g_presses = {};
    g_words = g_words_before = {}; g_says = {}; g_last_list = 0; g_digit = -1; g_unknown = true;
}

void tk_words_on_list(const uint8_t *ram, uint32_t head, const TkHudView *view) {
    if (!ram || !view) return;
    const Ram m{ram}; const bool stands = m.w(kStands) != 0;
    std::lock_guard<std::mutex> lock(g_mu);
    if (!stands) { g_unknown = false; g_standing.reset(); if (!busy()) return; }
    const tkhud::Pool pool(ram, head); const List l{m, pool};
    if (const uint32_t since = tk_frame_now() - g_loading_flip; g_loading.on) {
        if (!since) return;                                                    /* its own bar */
        if (since > 1) g_loading = {};                                         /* before that the display is still on the page with the picture */
    }
    const uint32_t flip = tk_frame_now();
    if (stands || flip != g_says.flip) settle();
    g_view = {}; g_view.ox = view->ox; g_view.kx = view->kx; g_view.oy = view->oy; g_view.ky = view->ky; g_view.side = (float)view->side; g_view.mode = std::clamp(m.i(kMode), 0, 4);
    add_font(m);
    if (stands) { read_question(l, flip); return; }
    Frame f = flip && flip == g_says.flip ? g_says : blank(flip); read_scene(l, f);
    const bool hidden = conceal(true);
    g_frames.put(flip, hidden && says_anything(f) ? std::make_shared<const Frame>(f) : nullptr);
    g_says = std::move(f); g_unsaid = true;
}

void tk_words_on_practice(const uint8_t *ram, int part) {
    if (!ram || !busy()) return;
    const Ram m{ram};
    std::lock_guard<std::mutex> lock(g_mu);
    if (part < 2) {                                                            /* before the letters: now it counts whether they show */
        add_font(m); conceal(true);
        if (part == 0) { g_presses = {}; read_inputs(m, g_presses); }
        return;
    }
    Practice p = std::exchange(g_presses, {}); read_practice(m, p);
    if (m.w(kStands)) { Over &o = over(tk_frame_over()); o.f.practice = std::move(p); o.practice_out = g_hiding; return; }
    /* The list of the page that these letters go on is already out: the picture is complete with them. */
    const uint32_t flip = tk_frame_now();
    if (g_says.flip == flip) { g_says.practice = p; g_unsaid = true; }
    if (!g_hiding || !p.on) return;
    const auto scene = g_frames.get(flip);
    auto f = std::make_shared<Frame>(scene ? *scene : blank(flip));
    f->practice = std::move(p); g_frames.put(flip, f);
}

void tk_words_on_pause(const uint8_t *ram, int page, int seat) {
    if (!ram) return;
    const Ram m{ram}; Pause p; const bool known = read_pause(m, page, seat, p);
    const auto settings = known ? original_row(p) : SettingsRow::Absent;
    std::lock_guard<std::mutex> lock(g_mu);
    Over &o = over(tk_frame_over());
    o.settings = settings;
    settle(); add_font(m);
    o.f.mode = std::clamp(m.i(kMode), 0, 4); o.f.pause = known ? std::move(p) : Pause{};
    o.out = conceal(known); o.drawn = true;
    g_standing = known ? std::make_shared<const Pause>(o.f.pause) : nullptr;
    if (logging()) log(o.f);
}

void tk_words_on_loading(const uint8_t *ram, int parts, int picture, int boot) {
    if (!ram) return;
    if (!parts) { std::lock_guard<std::mutex> lock(g_mu); g_loading_by = boot != 0; return; }        /* one program goes on where the other stopped, with its picture and count */
    tk_words_leave();
    if (!busy()) return;
    const Ram m{ram};
    std::lock_guard<std::mutex> lock(g_mu);
    g_loading.on = true; g_loading_flip = tk_frame_now();
    g_loading_by = boot != 0; g_loading_all = parts; g_loading_old = true;
    g_loading.next = !boot && picture > 0 && m.w(kMode) == 0 && m.i(kStage) >= 2 && m.w(0x9F850) == 2;
    if (logging()) { Frame f = blank(0); f.loading = g_loading; log(f); }
}

void tk_words_on_vblank(const uint8_t *ram, uint32_t count) {
    g_vblank.store(count);
    std::lock_guard<std::mutex> lock(g_mu);
    if (!g_loading.on || !ram) return;
    const Ram m{ram}; const uint32_t *const at = kLoading[g_loading_by];
    /* A file that is through counts among those done, and what it was stands until the next begins. */
    const int all = m.i(at[0]), had = m.i(at[1]), to_come = m.i(at[3]), here = to_come > 0 ? m.i(at[2]) - to_come : 0;
    if (all <= 0 || all != g_loading_all || had < 0 || had > all || here < 0 || here > all) return;      /* while the programs change over there may be anything */
    const float done = std::min(((float)had + (float)here) / (float)all, 1.f);
    if (g_loading_old) { if (done > 0) return; g_loading_old = false; }
    if (done <= g_loading.done) return;
    g_loading.done = done;
    if (logging()) { Frame f = blank(0); f.loading = g_loading; log(f); }
}
}

#if defined(PSX_HAS_GAME_DISPATCH)
extern "C" void tk_ws_on_wait(void);              /* tk_widescreen_plugin.c: this function takes one handler, too */

/* The text of practice goes on the page letter by letter, in no list: 0x800EFBB8 the presses, 0x800EFD7C
 * the move, 0x800F00F0 the numbers, which it counts before it draws them. A pause leaves out the first. */
static int ov_presses(CPUState *) { tk_words_on_practice(memory_get_ram_ptr(), 0); return 0; }
static int ov_move(CPUState *) { tk_words_on_practice(memory_get_ram_ptr(), 1); return 0; }
static int ov_numbers(CPUState *cpu) {
    if (!busy() || tk_match_active()) return 0;
    func_override_call_original(cpu);
    tk_words_on_practice(memory_get_ram_ptr(), 2);
    return 1;
}

/* GAME.EXE's centred string drawer. Only these two callers draw the selectable
 * rows of Pause and Practice Options. Use the empty line below PLAYER on the
 * short page, and centre the longer practice list around its old midpoint. */
static int ov_pause_line(CPUState *cpu) {
    const uint32_t ra = cpu->gpr[31];
    if (ra != 0x800209DCu && ra != 0x800F07E4u) return 0;
    SettingsRow settings;
    int last;
    {
        std::lock_guard<std::mutex> l(g_mu);
        settings = g_over.settings;
        if (settings == SettingsRow::Absent || !g_standing || g_standing->rows.empty()) return 0;
        last = g_standing->rows.back().id;
    }
    const bool practice = ra == 0x800F07E4u;
    const uint32_t sp = cpu->gpr[29];
    if (!Ram::in(sp, 20)) return 0;
    const uint32_t y = cpu->gpr[5] - (practice ? 6 : 13);
    cpu->gpr[5] = y;
    if (settings == SettingsRow::Lit) cpu->gpr[6] = 64;
    if ((int)cpu->gpr[practice ? 16 : 17] != last) return 0;

    /* The fifth argument is the string address. Borrow the four register
     * argument slots for this one call, restoring them before drawing Quit. */
    constexpr char text[] = "PC SETTINGS";
    uint8_t *args = memory_get_ram_ptr() + (sp & 0x1FFFFF);
    uint8_t saved[20];
    std::memcpy(saved, args, sizeof(saved));
    std::memcpy(args, text, sizeof(text));
    std::memcpy(args + 16, &sp, sizeof(sp));
    const CPUState before = *cpu;
    cpu->gpr[6] = settings == SettingsRow::Lit ? 128 : 64;
    func_override_call_original(cpu);
    std::memcpy(args, saved, sizeof(saved));
    std::copy(std::begin(before.gpr), std::end(before.gpr), std::begin(cpu->gpr));
    cpu->pc = before.pc; cpu->hi = before.hi; cpu->lo = before.lo;
    cpu->gpr[5] = y + 13;
    return 0;
}

/* 0x80084418 (VSync). The loops of the pause (0x80020CB4) and of the question (0x8001E844) draw their page
 * once and then wait here until a button changes something. When the words on it are not the ones that
 * should be there by now - the player switched, or a state was loaded - they draw it once more: the same
 * calls as at 0x8002109C and 0x8001EC1C, in the same order. */
static int ov_wait(CPUState *cpu) {
    tk_ws_on_wait();
    const bool pause = cpu->gpr[31] == 0x80021094u, question = cpu->gpr[31] == 0x8001EC14u;
    if (!pause && !question) return 0;
    const auto page_now = pause ? standing() : nullptr;
    const auto settings = page_now ? original_row(*page_now) : SettingsRow::Absent;
    bool move = false;
    {
        std::lock_guard<std::mutex> l(g_mu);
        const bool out = g_over.drawn && g_over.out, want = tk_words_forged() && (pause || out);      /* only the pause has its empty page to go back to */
        if (out == want && (g_over.drawn || !g_unknown) && (!pause || settings == g_over.settings)) return 0;
        move = g_over.drawn && g_over.practice_out && !want;
        g_over.drawn = true; g_over.out = want;                                /* once, whatever comes of it */
        if (!want) { conceal(false); g_over.practice_out = false; g_standing.reset(); }
    }
    if (tk_match_active()) return 0;                                           /* both sides have to do the same */
    const CPUState was = *cpu;
    const uint8_t *ram = memory_get_ram_ptr(); const Ram m{ram};
    const uint32_t sp = cpu->gpr[29];
    const auto call = [&](uint32_t function, uint32_t back, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0) {
        cpu->gpr[4] = a0; cpu->gpr[5] = a1; cpu->gpr[6] = a2; cpu->gpr[29] = sp;
        func_override_guest_call(cpu, function, back);
    };
    constexpr uint32_t kMoveImage = 0x8007B7A0u, kDrawSync = 0x8007B434u, kBegin = 0x80069608u, kFlip = 0x80069A90u;
    if (pause) {
        const uint32_t page = m.w(sp + 0x64), seat = was.gpr[20];
        call(kMoveImage, 0x800210CCu, sp + 0x18, 0x60, m.w(m.w(kMode) == 3 ? 0x9EF8C : 0x9EF84) + 0x78);
        call(kDrawSync, 0x800210D4u); call(kBegin, 0x800210DCu);
        if (move && m.w(kMode) == 3) { call(0x800EFD7Cu, 0x800210E8u, (uint32_t)-220, 76, m.w(kMine)); call(0x800F00F0u, 0x800210E8u, 120, (uint32_t)-100); }
        call(0x80020718u, 0x800210E8u, page, seat);
        call(kFlip, 0x800210F0u);
    } else {
        if (!was.gpr[23]) { call(kMoveImage, 0x8001EC30u, sp + 0x20, 0xD8, 0x76); call(kDrawSync, 0x8001EC38u); }
        call(kBegin, 0x8001EC40u);
        call(0x8005177Cu, 0x8001EC50u, was.gpr[23], m.w(0x9EE98), was.gpr[19]);
        call(kFlip, 0x8001EC58u);
    }
    std::copy(std::begin(was.gpr), std::end(was.gpr), std::begin(cpu->gpr));
    cpu->pc = was.pc; cpu->hi = was.hi; cpu->lo = was.lo;
    return 0;
}

static int command(const char *arg, char *reply, int cap) {
    const std::string_view a = arg ? arg : "";
    if (a.substr(0, 6) == "ready ") tk_words_set_ready(a.substr(6) == "1");
    if (a.substr(0, 7) == "wanted ") tk_words_set_wanted(a.substr(7) == "1");
    std::lock_guard<std::mutex> l(g_mu);
    const uint8_t *ram = memory_get_ram_ptr(); const bool stands = ram && Ram{ram}.w(kStands);
    const std::string s = to_json(g_loading.on ? [] { Frame f = blank(0); f.loading = g_loading; return f; }() : stands && g_over.drawn ? g_over.f : g_says);
    return std::snprintf(reply, (size_t)std::max(cap, 0), "wanted %d ready %d hiding %d flip %u over %u out %d %s", tk_words_wanted(), g_ready.load(), g_hiding, tk_frame_now(), g_over.f.flip, g_over.out, s.c_str());
}

PSX_MOD_CONSTRUCTOR(tk_register_words) {
    static const uint32_t centred[4] = {0x27BDFFD0u, 0xAFB20020u, 0x00809021u, 0xAFB30024u};
    (void)func_override_add_guarded("tk.words.pause_line", 0x80067EECu, ov_pause_line, centred, 4, FO_CREDIT_SELF);
    static const uint32_t presses[4] = {0x27BDFFD0u, 0xAFB30024u, 0x00A09821u, 0x3C02800Fu}, move[4] = {0x27BDFFC8u, 0x00804021u, 0xAFB1001Cu, 0x00A08821u};
    static const uint32_t numbers[4] = {0x3C02800Fu, 0x8C422078u, 0x27BDFFC8u, 0xAFB40030u}, wait[4] = {0x3C02800Au, 0x8C42D20Cu, 0x3C05800Au, 0x8CA5D210u};
    (void)func_override_add_guarded("tk.words.presses", 0x800EFBB8u, ov_presses, presses, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.words.move", 0x800EFD7Cu, ov_move, move, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.words.numbers", 0x800F00F0u, ov_numbers, numbers, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.words.wait", 0x80084418u, ov_wait, wait, 4, FO_CREDIT_SELF);
    func_override_install();
    (void)psx_mod_register_command("tk_words", command);
}
#endif
