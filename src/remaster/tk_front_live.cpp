#include "tk_front_live.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>
#include <type_traits>
#include <utility>
#include "../title/tk_timeline.h"
#if defined(PSX_HAS_GAME_DISPATCH)
#include "../ui/tk_menu_lines.h"
#include "mod_plugins.h"
#endif

namespace tkfront {
namespace {
constexpr Word k_words[] = {
#define W(id, role, words, pad) {Role::role, words, pad},
#include "tk_front_words.inc"
#undef W
};
static_assert(std::size(k_words) == (size_t)kSprites, "one line for every sprite");
constexpr Word k_no_word;

/* ---- SLUS_007.52 ---- */
constexpr uint32_t kTable = 0x801D303C, kSid = 0x801E6D5C, kPage = 0x801E6FC4, kCursor = 0x801E7024, kArt = 0x801EBE58;
constexpr uint32_t kTitlePage = 0x801CAFFC, kHubPage = 0x801CD668, kPadPage = 0x801CDEA8, kPadLabels = 0x801CDC68, kCardPage = 0x801CF068, kFlames = 0x801CAEBC;
constexpr uint32_t kState = 0x801F83E8, kCharacter = 0x801CA650, kCostume = 0x801CA660, kTeam = 0x801CA670, kPortrait = 0x801CA5D4, kPlaces = 0x801CC040, kTeamFaces = 0x801CCD68;
constexpr int kWidget = 0x40, kMaxWidgets = 128, kMaxDepth = 8;
constexpr int kRoster[11] = {0, 1, 3, 2, 5, 8, 9, 6, 10, 7, 4};      /* the front end's own order of the fighters */
constexpr int kActions[7] = {227, 217, 216, 233, 234, 223, 224};     /* the words beside the controller's buttons */
enum : uint32_t {
    Visible = 1, SeeThrough = 2, Selectable = 8, CentreX = 0x20, CentreY = 0x40, InPrompts = 0x80, OwnSize = 0x100, Right = 0x400, Scaled = 0x800, FlipV = 0x1000, Bottom = 0x2000, FlipH = 0x4000,
    Closed = 0x10000, Exclusive = 0x100000, ChosenUnseen = 0x200000, Blinks = 0x400000
};

struct Ram {
    const uint8_t *r; uint32_t size;
    bool has(uint32_t a, uint32_t n) const { return !(a & 3) && a >= 0x80010000u && a < 0x80200000u && (a & 0x1FFFFF) + n <= size; }
    uint32_t u(uint32_t a) const { const uint8_t *p = r + (a & 0x1FFFFF); return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
    int i(uint32_t a) const { return (int)u(a); }
    int h(uint32_t a) const { const uint8_t *p = r + (a & 0x1FFFFF); return (int16_t)(p[0] | p[1] << 8); }
    int b(uint32_t a) const { return r[a & 0x1FFFFF]; }
};
struct Widget {
    uint32_t at; const Ram &m;
    int f(uint32_t o) const { return m.i(at + o); }
    int sprite() const { return f(0); }
    int type() const { return f(4); }
    uint32_t flags() const { return m.u(at + 0x20); }
    bool shown() const { return flags() & Visible; }
    int light() const { return f(0x28) & 255; }
    int param() const { return f(0x30); }
};

/* Where a widget lands on the screen: the drawers 0x801A6C0C (sprite), 0x801A6E40 (scaled) and 0x801A710C (panel). */
bool place(const Widget &w, int crop, Item &it) {
    const uint32_t fl = w.flags(); int iw, ih;
    if (it.type == 4) { iw = w.f(0x14); ih = w.f(0x18); }
    else {
        if (it.sprite < 0 || it.sprite >= kSprites) return false;
        iw = w.m.h(kArt + (uint32_t)it.sprite * 14 + 4); ih = w.m.h(kArt + (uint32_t)it.sprite * 14 + 6);
        if (iw <= 0 || ih <= 0) return false;                          /* the pictures are not in yet */
        if (it.type == 2 && fl & Scaled) { iw = iw * w.m.h(w.at + 0x3A) >> 8; ih = ih * (int)(w.m.u(w.at + 0x38) & 0xFFFF) >> 8; }
    }
    it.x = w.f(0x0C); it.y = w.f(0x10) - crop;
    if (it.type == 4) { if (fl & Right) it.x -= iw; else if (fl & CentreX) it.x -= iw >> 1; }
    else { if (fl & CentreX) it.x -= iw >> 1; else if (fl & Right) it.x -= iw; }
    if (fl & CentreY) it.y -= ih >> 1; else if (it.type != 4 && fl & Bottom) it.y -= ih;
    if (it.type == 1 && fl & OwnSize) { iw = w.m.h(w.at + 0x3A); ih = (int)(w.m.u(w.at + 0x38) & 0xFFFF); }
    it.w = iw; it.h = ih;
    return it.x >= -2048 && it.x < 2048 && it.y >= -2048 && it.y < 2048 && iw >= 0 && iw <= 1024 && ih >= 0 && ih <= 1024;
}

/* The page as the walker 0x801A69A4 goes through it. */
bool walk(const Ram &m, uint32_t page, Snapshot &s) {
    struct { uint32_t at; int index, parent; } stack[kMaxDepth] = {{page, 0, -1}};
    const int crop = m.i(0x801E7034); const bool prompts = !m.u(0x801E6D60) && m.u(0x801E6D10), lit = (s.frame - 1) & 0x20;     /* a blinking widget learns its half when it was drawn: a frame late */
    if (crop < -64 || crop > 64) return false;
    for (int depth = 0, seen = 0;;) {
        auto &l = stack[depth];
        if (!m.has(l.at, kWidget) || ++seen > kMaxWidgets) return false;
        const Widget w{l.at, m}; const int type = w.type(); const uint32_t fl = w.flags();
        if (type == -1) { if (!depth) return true; --depth; continue; }
        const int index = l.index++, parent = l.parent; l.at += kWidget;
        if (type == -2) {
            if (fl & Closed) continue;
            if (++depth == kMaxDepth) return false;
            stack[depth] = {(uint32_t)w.f(0x24), 0, parent < 0 ? index : parent};
            continue;
        }
        Item it; it.at = w.at; it.index = index; it.parent = parent; it.type = type; it.sprite = type == 4 ? -1 : w.sprite(); it.flags = fl;
        it.param = w.param(); it.target = w.f(0x2C); it.bucket = w.f(0x34); it.light = w.light();
        if (type < 0 || type > 4 || it.bucket < 0 || it.bucket > 15) return false;
        it.selected = parent < 0 && index == s.cursor; it.selectable = parent < 0 && fl & Selectable && fl & (Visible | ChosenUnseen);
        if (it.selected) s.target = it.target;
        if (it.selectable) s.rows.push_back({index, it.sprite, it.target, it.param, it.selected});
        if (type == 0 || type == 3 || !(fl & Visible)) continue;
        if (!place(w, crop, it)) return false;
        it.prompt = fl & InPrompts; it.message = fl & Exclusive; it.blinks = fl & Blinks; it.additive = fl & SeeThrough && w.f(0x1C) == 1; it.mirror = fl & FlipH; it.flip = fl & FlipV;
        if (it.message && parent < 0 && s.message < 0) s.message = it.sprite;
        if (s.title < 0 && parent < 0 && it.y == 64 - crop && text(it.sprite).role == Role::Title) s.title = it.sprite;
        if (it.prompt && !prompts) continue;
        (it.blinks && !lit ? s.dark : s.items).push_back(it);
    }
}

std::atomic<int> g_costumes[4];      /* tk_front_set_costumes() */
int fighter_of(int character) { return character >= 0 && character < 11 ? kRoster[character] : -1; }

void read_places(const Ram &m, Snapshot &s) {
    const bool selects = m.u(kPage) == m.u(kTable + 4), teams = s.sid == 5; const int player = m.i(0x801E6FEC);
    s.joining = s.sid == 2 || s.sid == 3;
    for (uint32_t i = 0; i < 4; ++i) {
        Snapshot::Place &p = s.place[i]; const int who = m.i(kCharacter + 4 * i), picked = m.i(kCostume + 4 * i), costume = picked & 3, shown = m.i(kPortrait + 4 * i); const uint32_t list = m.u(kPlaces + 4 * i);
        p.state = m.i(kState + 4 * i); p.fighter = fighter_of(who); p.costume = costume; p.hidden = picked > 3; if (who >= 0 && who < 11) p.costumes = std::clamp(m.i(0x801CA6B8 + 4 * (uint32_t)who), 1, 4);
        if (const int all = g_costumes[i].load()) { p.costumes = all; p.costume = std::clamp(picked, 0, all - 1); p.hidden = false; }      /* the cheat: the secret ones are part of the row */
        p.team = std::clamp(m.i(kTeam + 4 * i), -1, 1);
        if (selects && m.has(list, 5 * kWidget)) {
            const Widget face{list + kWidget, m};
            if (face.shown() && shown >= 0 && shown < 11) p.shown = shown + 11 * costume;
            p.light = face.light(); p.taken = Widget{list + 2 * kWidget, m}.shown(); p.unplugged = Widget{list + 4 * kWidget, m}.shown();
            p.label = s.sid == 1 || (s.sid == 24 && s.mode == 0) ? (p.state == 0 || p.state == 1 ? Snapshot::Player : Snapshot::Opponent) : s.sid == 7 ? ((int)i == player ? Snapshot::Player : (int)i == (player ^ 3) ? Snapshot::Opponent : Snapshot::NoPlace) : Snapshot::Player;
        }
        if (teams) { const Widget face{kTeamFaces + i * 2 * kWidget, m}; if (face.shown() && shown >= 0 && shown < 11) { p.shown = shown + 11 * costume; p.label = Snapshot::Player; } p.light = face.light(); }
    }
    if (teams) { s.team_row = m.i(0x801E6D04); s.team_ready = m.i(0x801CD228 + 0x2C) >= 0; }
    const int open = m.h(0x801E6DFE); for (int i = 0; i < 11; ++i) if (open >> i & 1) s.fighters |= 1u << kRoster[i];
}

/* The guest numbers the buttons L2 R2 L1 R1 triangle circle cross square. */
int button_of(int mask) { for (int i = 0; i < 8; ++i) if (mask >> i & 1) return i; return -1; }

void read_controller(const Ram &m, Snapshot::Controller &c, int sid) {
    c.player = m.i(kPadPage + 3 * kWidget + 0x30) & 3; const uint32_t p = (uint32_t)c.player;
    c.shown = std::clamp(m.i(0x801CA58C + 4 * p), 0, 4); c.active = std::clamp(m.i(0x801CA680 + 4 * p), 0, 4);
    const uint32_t set = c.shown ? 0x801CA708 + 12 * (uint32_t)c.shown : 0x801CA6E4 + 12 * p; int b[4];      /* punch 1, punch 2, kick 1, kick 2 */
    for (uint32_t i = 0; i < 4; ++i) b[i] = button_of(m.h(set + 2 * i));
    const int throws[4] = {b[0], b[2], b[1], b[3]}; std::copy(throws, throws + 4, c.throws); std::copy(b, b + 4, c.counters);
    for (uint32_t i = 0; i < 8; ++i) { const Widget w{kPadLabels + i * kWidget, m}; const int *a = std::find(kActions, std::end(kActions), w.sprite()); c.action[i] = a != std::end(kActions) ? (int)(a - kActions) : std::clamp(w.param(), 0, 6); }
    if (sid == 12) for (int i = 1; i < 7; ++i) if (m.i(kPadPage + 8 * kWidget) == kActions[i]) c.asks = i;
    c.can_shake = m.u(0x801E701C) >> p & 1; c.shakes = m.u(0x801E6ED8) >> p & 1;
}

void read_records(const Ram &m, Snapshot::Records &r) {
    for (uint32_t i = 0; i < 5; ++i) {
        const uint32_t at = 0x801CA690 + 8 * i; Snapshot::Record &l = r.row[i];
        for (uint32_t k = 0; k < 3; ++k) { const int n = m.b(at + k), id = n < 36 ? m.h(0x801D322C + 2 * (uint32_t)n) : -1; l.initials += id >= 0 && id < kSprites && *text(id).text ? *text(id).text : ' '; }
        while (!l.initials.empty() && l.initials.back() == ' ') l.initials.pop_back();
        l.kills = m.b(at + 3); l.continues = m.b(at + 4); l.difficulty = std::min(m.b(at + 5), 3); l.fighter = fighter_of(m.b(at + 6)); l.costume = m.b(at + 7) & 3;
    }
    r.entry = m.i(0x801E6DCC); r.column = std::clamp(m.i(0x801E6F50), 0, 2); r.player = m.i(0x801E6FBC) & 3; r.done = m.u(0x801E6FA4) != 0;
}

void read_card(const Ram &m, Snapshot::Card &c, int cursor) {
    const auto w = [&](int i) { return Widget{kCardPage + (uint32_t)i * kWidget, m}; };
    c.request = m.i(0x801E7000); c.state = m.i(0x801E6F4C); if (w(3).shown()) c.message = w(3).sprite();
    c.asks = w(4).shown(); c.yes = c.asks && cursor == 4; c.keep = w(6).shown(); c.needs = w(7).shown(); if (w(8).shown()) c.autosave = w(8).sprite() == 50 ? 1 : -1;
    c.choosing = m.u(0x801E6DBC) != 0; const int chosen = m.i(0x801E6FB4);
    for (int i = 0; i < 4; ++i) if (w(10 + 2 * i).shown()) c.slots.push_back({w(10 + 2 * i).sprite(), i == chosen});
}
} // namespace

const Word &text(int sprite) { return sprite >= 0 && sprite < kSprites ? k_words[sprite] : k_no_word; }
const char *fighter_name(int f) {
    static const char *const n[] = {"Tormentor", "Oddball", "Dr. Faustus", "Belladonna", "Marukka", "The Imp", "Cleetus", "Judas", "Violet", "Mammoth", "Cain"};
    return f >= 0 && f < 11 ? n[f] : "";
}
const char *arena_name(int stage) {
    static const short label[] = {170, 168, 171, -1, 165, 172, 173, 169, 164, 166, 167};
    return stage >= 4 && stage <= 14 ? text(label[stage - 4]).text : "";
}
const char *track_name(int track) { return track >= 2 && track <= 12 ? text(194 + track).text : ""; }
const char *mode_name(int mode) { static const char *const n[] = {"Arcade", "Versus", "Team", "Practice", "Versus"}; return mode >= 0 && mode < 5 ? n[mode] : ""; }
const char *action_name(int a) { return a >= 0 && a < 7 ? text(kActions[a]).text : ""; }

bool read(const uint8_t *ram, uint32_t ram_bytes, Snapshot &s) {
    s = {};
    if (!ram || ram_bytes < 0x200000) return false;
    const Ram m{ram, ram_bytes}; const int sid = m.i(kSid);
    if (sid < 0 || sid >= kPages || m.u(kTable) != kTitlePage || m.u(kTable + 9 * 4) != kHubPage) return false;
    const uint32_t page = m.u(kPage);
    if (page != m.u(kTable + 4 * (uint32_t)sid)) return false;               /* between two pages */
    s.sid = sid; s.frame = m.u(0x801E6D88); s.cursor = m.i(kCursor); s.mode = m.i(0x801E6DF4); s.bank = m.i(0x801E6D28); s.launch = m.u(0x801E6D68) != 0;
    s.line = m.i(0x801E6D44); s.wipe_mode = m.i(0x801E6D18); s.wipe = s.line >= -159 && s.line < 1024 && Widget{kFlames, m}.shown();
    if (s.cursor < -1 || s.cursor >= kMaxWidgets || s.mode < 0 || s.mode > 4 || !walk(m, page, s)) return false;
    read_places(m, s);
    s.players = m.i(0x801E7040); s.cpus = m.i(0x801E7038);
    s.arena.chosen = m.i(0x801E6F90); s.arena.locked = m.u(0x801E6D1C) != 0;
    const unsigned found = m.u(0x801E6E00); s.arena.open = 0x1F70u | (found >> 8 & 1) << 13 | (found >> 9 & 1) << 14;
    s.style.rounds = m.h(0x801E6E04); s.style.kills = m.h(0x801E6E06) != 0;
    s.audio.music = m.i(0x801E6DE8); s.audio.sfx = m.i(0x801E6CF0); s.audio.stereo = m.u(0x801E6DE4) != 0; s.audio.track = m.i(0x801E6CF4);
    s.other.difficulty = m.i(0x801E6DEC); s.other.blood = m.h(0x801E6E08) != 0; s.other.power = m.h(0x801E6E0A); s.other.counters = m.u(0x801E6DF8) == 0;
    s.movies.chosen = std::max(m.i(0x801E6DD4) - 4, -1); s.movies.open = m.u(0x801E6E00) >> 16 & 0x3FF;
    read_controller(m, s.controller, sid); read_records(m, s.records); read_card(m, s.card, s.cursor);
    s.autosave.on = m.h(0x801E6E0C) != 0; s.autosave.slot = m.i(0x801E6E14);
    for (std::vector<Item> *v : {&s.items, &s.dark}) for (Item &i : *v) {    /* the game loads the portraits it needs into the same few cells */
        i.picture = i.sprite; int face = -1;
        if (i.sprite >= 97 && i.sprite <= 100) face = s.place[i.sprite - 97].shown;
        if (i.sprite >= 207 && i.sprite <= 211) { const Snapshot::Record &r = s.records.row[i.sprite - 207]; if (r.fighter >= 0) face = r.fighter + 11 * r.costume; }
        if (face >= 0) i.picture = 97 + face;
    }
    return true;
}

/* ---- as text ---- */
namespace {
struct Hex { uint32_t &v; };
template <class V> void fields(V &v, Item &i) {
    v("at", Hex{i.at}); v("index", i.index); v("parent", i.parent); v("sprite", i.sprite); v("picture", i.picture); v("type", i.type); v("x", i.x); v("y", i.y); v("w", i.w); v("h", i.h); v("light", i.light); v("flags", Hex{i.flags});
    v("param", i.param); v("target", i.target); v("bucket", i.bucket); v("selectable", i.selectable); v("selected", i.selected); v("prompt", i.prompt); v("message", i.message); v("additive", i.additive); v("blinks", i.blinks); v("mirror", i.mirror); v("flip", i.flip);
}
template <class V> void fields(V &v, Row &r) { v("index", r.index); v("sprite", r.sprite); v("target", r.target); v("param", r.param); v("selected", r.selected); }
template <class V> void fields(V &v, Snapshot::Place &p) {
    v("state", p.state); v("fighter", p.fighter); v("costume", p.costume); v("costumes", p.costumes); v("hidden", p.hidden); v("shown", p.shown); v("light", p.light); v("taken", p.taken); v("unplugged", p.unplugged); v("label", p.label); v("team", p.team);
}
template <class V> void fields(V &v, Snapshot::Arena &a) { v("chosen", a.chosen); v("open", a.open); v("locked", a.locked); }
template <class V> void fields(V &v, Snapshot::Style &a) { v("rounds", a.rounds); v("kills", a.kills); }
template <class V> void fields(V &v, Snapshot::Audio &a) { v("music", a.music); v("sfx", a.sfx); v("stereo", a.stereo); v("track", a.track); }
template <class V> void fields(V &v, Snapshot::Other &a) { v("difficulty", a.difficulty); v("blood", a.blood); v("power", a.power); v("counters", a.counters); }
template <class V> void fields(V &v, Snapshot::Movies &a) { v("chosen", a.chosen); v("open", a.open); }
template <class V> void fields(V &v, Snapshot::Controller &c) {
    v("player", c.player); v("shown", c.shown); v("active", c.active); v("action", c.action); v("throws", c.throws); v("counters", c.counters); v("asks", c.asks); v("can_shake", c.can_shake); v("shakes", c.shakes);
}
template <class V> void fields(V &v, Snapshot::Record &r) { v("initials", r.initials); v("kills", r.kills); v("continues", r.continues); v("difficulty", r.difficulty); v("fighter", r.fighter); v("costume", r.costume); }
template <class V> void fields(V &v, Snapshot::Records &r) { v("row", r.row); v("entry", r.entry); v("column", r.column); v("player", r.player); v("done", r.done); }
template <class V> void fields(V &v, Snapshot::Slot &s) { v("sprite", s.sprite); v("chosen", s.chosen); }
template <class V> void fields(V &v, Snapshot::Card &c) {
    v("request", c.request); v("state", c.state); v("message", c.message); v("asks", c.asks); v("yes", c.yes); v("keep", c.keep); v("needs", c.needs); v("autosave", c.autosave); v("choosing", c.choosing); v("slots", c.slots);
}
template <class V> void fields(V &v, Snapshot::AutoSave &a) { v("on", a.on); v("slot", a.slot); }
template <class V> void fields(V &v, Snapshot &s) {
    v("sid", s.sid); v("serial", s.serial); v("vblank", s.vblank); v("frame", s.frame); v("title", s.title); v("cursor", s.cursor); v("target", s.target); v("mode", s.mode); v("wipe", s.wipe); v("line", s.line); v("wipe_mode", s.wipe_mode); v("bank", s.bank); v("launch", s.launch); v("message", s.message);
    v("rows", s.rows); v("players", s.players); v("cpus", s.cpus); v("place", s.place); v("joining", s.joining); v("team_row", s.team_row); v("team_ready", s.team_ready); v("fighters", s.fighters); v("arena", s.arena); v("style", s.style); v("audio", s.audio); v("other", s.other); v("movies", s.movies);
    v("controller", s.controller); v("records", s.records); v("card", s.card); v("autosave", s.autosave); v("items", s.items); v("dark", s.dark);
}

struct Writer {
    std::string s; bool first = true;
    void key(const char *k) { if (!first) s += ','; first = false; s += '"'; s += k; s += "\":"; }
    template <class T> void operator()(const char *k, T &&v) { key(k); put(v); }
    void put(bool v) { s += v ? "true" : "false"; }
    void put(int v) { s += std::to_string(v); }
    void put(unsigned v) { s += std::to_string(v); }
    void put(Hex v) { char b[16]; std::snprintf(b, sizeof b, "\"0x%X\"", v.v); s += b; }
    void put(const std::string &v) { s += '"'; for (const char c : v) { if (c == '"' || c == '\\') s += '\\'; if (c == '\n') s += "\\n"; else if (c == '\t') s += "\\t"; else s += c; } s += '"'; }
    template <class T> void list(T *v, size_t n) { s += '['; for (size_t i = 0; i < n; ++i) { if (i) s += ','; put(v[i]); } s += ']'; }
    template <class T, size_t N> void put(T (&v)[N]) { list(v, N); }
    template <class T> void put(std::vector<T> &v) { list(v.data(), v.size()); }
    template <class T, class = std::enable_if_t<std::is_class_v<T> && !std::is_same_v<T, std::string>>> void put(T &v) {
        s += '{'; first = true; fields(*this, v);
        if constexpr (std::is_same_v<T, Item> || std::is_same_v<T, Row>) if (const char *t = text(v.sprite).text; *t && text(v.sprite).role != Role::Picture) (*this)("word", std::string(t));       /* for the eye */
        s += '}'; first = false;
    }
};

struct Json {
    enum Kind { Null, Bool, Number, Text, List, Object } kind = Null; double number = 0; std::string text; std::vector<std::pair<std::string, Json>> in;
    const Json *find(const char *k) const { for (const auto &p : in) if (p.first == k) return &p.second; return nullptr; }
};
struct Parser {
    const char *p, *end;
    void space() { while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p; }
    bool word(const char *w) { const size_t n = std::strlen(w); if ((size_t)(end - p) < n || std::memcmp(p, w, n)) return false; p += n; return true; }
    bool string(std::string &s) {
        if (p >= end || *p++ != '"') return false;
        while (p < end && *p != '"') { if (*p == '\\') { if (++p >= end) return false; s += *p == 'n' ? '\n' : *p == 't' ? '\t' : *p; ++p; } else s += *p++; }
        return p < end && *p++ == '"';
    }
    bool value(Json &j, int depth) {
        space(); if (p >= end || depth > 8) return false;
        if (*p == '"') { j.kind = Json::Text; return string(j.text); }
        if (*p == '{' || *p == '[') {
            const bool object = *p++ == '{'; const char close = object ? '}' : ']'; j.kind = object ? Json::Object : Json::List;
            for (space(); p < end && *p != close; space()) {
                if (!j.in.empty()) { if (*p++ != ',') return false; space(); }
                j.in.emplace_back(); auto &e = j.in.back();
                if (object) { if (!string(e.first)) return false; space(); if (p >= end || *p++ != ':') return false; }
                if (!value(e.second, depth + 1)) return false;
            }
            return p < end && *p++ == close;
        }
        if (word("true")) { j.kind = Json::Bool; j.number = 1; return true; }
        if (word("false")) { j.kind = Json::Bool; return true; }
        if (word("null")) return true;
        const std::string n(p, std::find_if(p, end, [](char c) { return !std::strchr("+-.0123456789eE", c) || !c; })); char *stop = nullptr;
        j.kind = Json::Number; j.number = std::strtod(n.c_str(), &stop); p += n.size();
        return !n.empty() && !*stop;
    }
};
struct Reader {
    const Json &o;
    template <class T> void operator()(const char *k, T &&v) { if (const Json *j = o.find(k)) get(*j, v); }
    static void get(const Json &j, bool &v) { v = j.number != 0; }
    static void get(const Json &j, int &v) { v = (int)std::clamp(j.number, -2147483648.0, 2147483647.0); }
    static void get(const Json &j, unsigned &v) { v = (unsigned)std::clamp(j.number, 0.0, 4294967295.0); }
    static void get(const Json &j, Hex v) { v.v = j.kind == Json::Text ? (uint32_t)std::strtoul(j.text.c_str(), nullptr, 0) : (uint32_t)std::clamp(j.number, 0.0, 4294967295.0); }
    static void get(const Json &j, std::string &v) { v = j.text; }
    template <class T, size_t N> static void get(const Json &j, T (&v)[N]) { for (size_t i = 0; i < std::min(N, j.in.size()); ++i) get(j.in[i].second, v[i]); }
    template <class T> static void get(const Json &j, std::vector<T> &v) { v.assign(std::min<size_t>(j.in.size(), kMaxWidgets), T{}); for (size_t i = 0; i < v.size(); ++i) get(j.in[i].second, v[i]); }
    template <class T, class = std::enable_if_t<std::is_class_v<T>>> static void get(const Json &j, T &v) { Reader r{j}; fields(r, v); }
};

/* ---- the emulation thread's end ---- */
std::atomic<int> g_wanted{0}, g_ready{0}, g_failures{0};
std::mutex g_mu;
std::shared_ptr<const Snapshot> g_now, g_before, g_last;                     /* last: the last one that was whole */
uint32_t g_serial = 0;                       /* names a snapshot; never given twice */
uint32_t g_count = 0, g_last_count = 0;      /* lists so far, and at g_last: like the game's own count they go back with a match */

struct Stand { std::shared_ptr<const Snapshot> now, before, last; uint32_t count, last_count; };
Stand keep() { std::lock_guard<std::mutex> l(g_mu); return {g_now, g_before, g_last, g_count, g_last_count}; }
void back(const Stand &s) { std::lock_guard<std::mutex> l(g_mu); g_now = s.now; g_before = s.before; g_last = s.last; g_count = s.count; g_last_count = s.last_count; }
const tktime::Add<keep, back> g_kept("front end", tk_front_leave);

void log(const Snapshot &s) {
    static std::FILE *f = [] { const char *e = std::getenv("TK_FRONT_LOG"); return !e || !*e ? nullptr : std::strcmp(e, "1") ? std::fopen(e, "wb") : stdout; }();
    static std::string last;
    if (!f) return;
    Snapshot c = s; c.serial = c.vblank = c.frame = 0; c.line = 0;           /* what a clock or the flames change is no news */
    c.items.erase(std::remove_if(c.items.begin(), c.items.end(), [](const Item &i) { return text(i.sprite).role == Role::Fire; }), c.items.end());
    std::string key = to_json(c);
    if (key == last) return;
    last.swap(key);
    const std::string t = to_json(s) + "\n"; std::fwrite(t.data(), 1, t.size(), f); std::fflush(f);
}

#if defined(PSX_HAS_GAME_DISPATCH)
/* MAINMENU.SPR has whole glowing words. Cut the letters from OPTIONS and
 * PRACTICE MODE in the game's current texture pages, keeping their halos.
 * The title has no G. Use the lower bend of S for the crossbar and stem
 * inside a C. Coordinates are in texels, with no overlapping additive pixels. */
struct Cut { int sprite, u, width, x, v = 0, height = 34; };
constexpr Cut kSettings[] = {
    {94, 0, 23, 0}, {94, 80, 14, 23}, {94, 108, 4, 37}, {94, 108, 4, 41}, /* PC */
    {93, 84, 13, 45}, {94, 95, 13, 58}, {94, 63, 13, 71},                 /* SET */
    {94, 63, 17, 84}, {93, 70, 13, 101},                                  /* TIN */
    {94, 80, 8, 114}, {94, 88, 6, 122, 0, 16}, {93, 90, 6, 122, 16, 5},   /* G */
    {94, 88, 6, 122, 21, 13}, {93, 83, 25, 128}                           /* S */
};
uint32_t g_title_buffer = 0;
PSX_MOD_CONSTRUCTOR(tk_register_title_word) {
    (void)psx_mod_register_session_reset_plugin("tk.front.word", [] { g_title_buffer = 0; });
}

/* Replace only the selected word. Copy the short prefix into GPU DMA memory
 * and rejoin the game's list afterwards. Its widgets and packets stay intact. */
uint32_t title_list(const Ram &m, uint32_t head, const Snapshot &s) {
    if (s.sid || s.launch || s.wipe || s.message >= 0 || tk_front_forged() || tkentry::view(s).line < 0) return head;
    const auto row = std::find_if(s.items.begin(), s.items.end(), [](const Item &i) { return i.selectable && i.selected; });
    if (row == s.items.end() || row->h != 34 || row->y < 0 || row->y > 480 - 34 || !row->additive) return head;
    uint32_t packet[256];
    size_t n = 1;
    uint32_t at = head & 0xffffffu;
    for (int i = 0; i < 64 && at != 0xffffffu; ++i) {
        if ((at & 3) || at > m.size - 4) return head;
        const uint32_t tag = m.u(at), len = tag >> 24;
        if (at + 4 + 4 * len > m.size || n + len + 5 * std::size(kSettings) > std::size(packet)) return head;
        if (len == 4 && (m.b(at + 7) & 0xfc) == 0x64 && m.h(at + 8) == row->x && m.h(at + 10) == row->y &&
            m.h(at + 16) == row->w && m.h(at + 18) == row->h) {
            const int left = row->x + row->w / 2 - 153 / 2;
            for (const Cut &c : kSettings) {
                const uint32_t art = kArt + 14 * c.sprite;
                const uint32_t x = m.h(art), y = m.h(art + 2), depth = m.h(art + 8);
                const uint32_t cx = m.h(art + 10), cy = m.h(art + 12);
                if (x >= 1024 || y >= 512 || cx >= 1024 || cy >= 512 || depth > 2 ||
                    m.h(art + 4) < c.u + c.width || m.h(art + 6) != 34) return head;
                const uint32_t u = ((x & 63) << (2 - depth)) + c.u, v = (y & 255) + c.v;
                if (u + c.width > 256 || v + c.height > 256) return head;
                const uint32_t clut = (cy << 6) | (cx >> 4);
                packet[n++] = 0xe1000020u | (depth << 7) | ((y & 256) >> 4) | (x >> 6);  /* additive, like the other modes */
                packet[n++] = m.u(at + 4);
                packet[n++] = (left + c.x) | ((row->y + c.v) << 16);
                packet[n++] = u | (v << 8) | (clut << 16);
                packet[n++] = c.width | (c.height << 16);
            }
            packet[0] = ((uint32_t)(n - 1) << 24) | (tag & 0xffffffu);
            if (!g_title_buffer) g_title_buffer = psx_mod_alloc_gpu_dma_memory(sizeof(packet), 4);
            return g_title_buffer && psx_mod_write_gpu_draw_memory(g_title_buffer, packet, (uint32_t)n * 4) ? g_title_buffer : head;
        }
        for (uint32_t w = 1; w <= len; ++w) packet[n++] = m.u(at + 4 * w);
        at = tag & 0xffffffu;
    }
    return head;
}
#endif
} // namespace

std::string to_json(const Snapshot &s) { Writer w; w.put(const_cast<Snapshot &>(s)); return w.s; }
std::shared_ptr<const Snapshot> from_json(const std::string &t) {
    Json j; Parser p{t.data(), t.data() + t.size()};
    if (!p.value(j, 0) || !j.find("sid") || !j.find("items")) return nullptr;
    auto s = std::make_shared<Snapshot>(); Reader::get(j, *s);
    for (std::vector<Item> *v : {&s->items, &s->dark}) for (Item &i : *v) if (i.picture < 0) i.picture = i.sprite;
    return s;
}

std::shared_ptr<const Snapshot> latest() { std::lock_guard<std::mutex> l(g_mu); return g_now; }
std::shared_ptr<const Snapshot> standing() { std::lock_guard<std::mutex> l(g_mu); return g_now ? g_now : g_last; }
std::shared_ptr<const Snapshot> previous() { std::lock_guard<std::mutex> l(g_mu); return g_before; }
int failures() { return g_failures.load(); }
} // namespace tkfront

using namespace tkfront;

extern "C" {
void tk_front_set_wanted(int on) { g_wanted.store(on != 0); }
int  tk_front_wanted(void) { return g_wanted.load(); }
void tk_front_set_costumes(int seat, int count) { if (seat >= 0 && seat < 4) g_costumes[seat].store(std::clamp(count, 0, 6)); }
void tk_front_set_ready(int on) { g_ready.store(on != 0); }
int  tk_front_forged(void) { return g_wanted.load() && g_ready.load(); }
void tk_front_leave(void) { std::lock_guard<std::mutex> l(g_mu); g_now.reset(); g_before.reset(); g_last.reset(); }

uint32_t tk_front_on_list(const uint8_t *ram, uint32_t ram_bytes, uint32_t vblank, uint32_t head) {
    /* Both presentations need the page for navigation, including the controller assignment prompt. */
    auto s = std::make_shared<Snapshot>(); ++g_serial; ++g_count;
    const bool ok = read(ram, ram_bytes, *s); s->serial = g_serial; s->vblank = vblank;
    if (!ok) { ++g_failures; s.reset(); } else log(*s);
#if defined(PSX_HAS_GAME_DISPATCH)
    if (s) head = title_list({ram, ram_bytes}, head, *s);
#endif
    std::lock_guard<std::mutex> l(g_mu);
    g_now = s;
    if (!s) return head;
    if (g_last) if (const int gap = (int)(s->frame - g_last->frame) - (int)(g_count - g_last_count); gap < 0 || gap > 8) { g_before.reset(); g_last.reset(); }       /* the game counts every list: a state was loaded, and the page before is none of this one's */
    if (!s->wipe) g_before.reset(); else if (g_last && g_last->sid != s->sid) g_before = g_last;
    g_last = s; g_last_count = g_count;
    return head;
}
}
