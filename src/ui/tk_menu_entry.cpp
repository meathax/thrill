#include "tk_menu_entry.h"
#include "../title/tk_match_profile.h"
#include "../title/tk_pc_save.h"

#include <chrono>
#include <cstdlib>
#include <mutex>

#include "psx_capture.h"
#include "psx_menu_host.h"
#include "psx_title_local_input.h"
#include "tk_front_live.h"
#include "tk_menu_provider.h"
#include "tk_menu_view.h"
#include "tk_online_layer.h"
#include "tk_words_live.h"

namespace tkentry {
namespace {
constexpr int kTeamRow = 95, kOptionsRow = 93, kOtherRow = 281;    /* the game's sprites that name these rows */
constexpr int kFront = 100, kPause = 200, kOriginalTitle = 300;

std::mutex g_mu;                                 /* covers all below */
Lines g_lines; int g_key = 0, g_row = -1; Open g_open[4] = {};

bool allowed() {
    if (tk_match_active()) return false;             /* the filter of the pad would be one player's own */
    static const int env = [] { const char *e = std::getenv("TK_MENU_ENTRY"); return e && *e ? std::atoi(e) : -1; }();
    return env >= 0 ? env != 0 : !psx_capture_requested();
}
void settings(int) { const PsxMenuProvider *p = tk_menu_provider_get(); if (p && p->set_open) p->set_open(p->ctx, 1); }
void leave(int) { tk_menu_provider_quit_game(); }
struct First { First() { g_open[(int)Id::PcSettings] = settings; g_open[(int)Id::Exit] = leave; } } g_first;

bool offered(Id id) { return g_open[(int)id] != nullptr; }
int front_key(const tkfront::Snapshot &s) { return tk_front_forged() ? kFront + s.sid : kOriginalTitle; }
std::vector<Menu::Line> lines_of(const tkfront::Snapshot &s, int key) {
    std::vector<Menu::Line> v; if (!allowed() || (s.sid != 0 && s.sid != 9)) return v;
    if (key == kOriginalTitle) {
        if (s.sid == 0 && !s.rows.empty() && s.rows.back().sprite == kOptionsRow && offered(Id::PcSettings))
            v.push_back({(int)s.rows.size() - 1, Id::PcSettings});
        return v;
    }
    for (int i = 0; i < (int)s.rows.size(); ++i) {
        const int n = s.rows[(size_t)i].sprite;
        if (s.sid == 0 && n == kTeamRow && offered(Id::Multiplayer)) v.push_back({i, Id::Multiplayer});
        if (((s.sid == 0 && n == kOptionsRow) || (s.sid == 9 && n == kOtherRow)) && offered(Id::PcSettings)) v.push_back({i, Id::PcSettings});
    }
    if (s.sid == 0 && !s.rows.empty() && offered(Id::Exit)) v.push_back({(int)s.rows.size() - 1, Id::Exit});      /* the last of all */
    return v;
}
std::vector<Menu::Line> lines_of(const tkwords::Pause &p) {
    std::vector<Menu::Line> v; const int n = (int)p.rows.size();
    if (allowed() && (p.page == tkwords::kPaused || p.page == tkwords::kOptions) && n >= 2 && n == p.count && offered(Id::PcSettings)) v.push_back({n - 2, Id::PcSettings});      /* above Quit */
    return v;
}
/* The menu the player is in, if its page is one of ours and takes presses now. */
Menu now_open() {
    Menu m;
    if (const auto p = tkwords::standing()) {
        if (p->page == tkwords::kPaused) m.back = Back::Start;
        else if (p->page == tkwords::kQuit) m.back = tkwords::quit_cursor(p->cursor) ? Back::FlipConfirmNo : Back::ConfirmNo;
        else if (p->page >= tkwords::kOptions) m.back = Back::Triangle;
        else m.back = Back::BlockOnly;
        m.lines = lines_of(*p); m.rows = (int)p->rows.size(); m.cursor = p->cursor;
        m.seats = p->page == tkwords::kUnplugged || p->page == tkwords::kNoController ? 15u : p->port >= 0 ? 1u << p->port : 15u;
        if (!m.lines.empty() && m.cursor >= 0) m.key = kPause + p->page;
        return m;
    }
    const auto s = tkfront::latest();
    const auto f = s ? s : tkfront::standing();
    if (f && !f->launch) {
        m.back = f->controller.asks ? Back::None : Back::Triangle;
        if (!s || s->wipe || s->message >= 0) return m;
        const int key = front_key(*s);
        m.lines = lines_of(*s, key); m.rows = (int)s->rows.size(); for (int i = 0; i < m.rows; ++i) if (s->rows[(size_t)i].selected) m.cursor = i;
        if (!m.lines.empty() && m.cursor >= 0) m.key = key;
    }
    return m;
}
double seconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
View look(int key, std::vector<Menu::Line> lines) {
    View v; v.lines = std::move(lines);
    if (key == g_key && !v.lines.empty()) { v.line = g_lines.line(); if (v.line >= (int)v.lines.size()) v.line = -1; v.row = v.line >= 0 ? -1 : g_row; }
    return v;
}
} // namespace

void offer(Id id, Open open) { std::lock_guard<std::mutex> l(g_mu); g_open[(int)id] = open; }
View view(const tkfront::Snapshot &s) { std::lock_guard<std::mutex> l(g_mu); const int key = front_key(s); return look(key, lines_of(s, key)); }
View view(const tkwords::Pause &p) { std::lock_guard<std::mutex> l(g_mu); return look(kPause + p.page, lines_of(p)); }
float covered() {
    const float online = tkonline::front();
    const auto m = tk_menu_view_model(); if (!m || m->phase == tkmenu::Phase::Closed) return online; const double t = tk_menu_view_now() - m->phase_since;
    return std::max(online, m->phase == tkmenu::Phase::Open ? 1.f : m->phase == tkmenu::Phase::Opening ? (float)std::clamp(t / tkmenu::kOpenSec, 0.0, 1.0) : (float)std::clamp(1 - t / tkmenu::kCloseSec, 0.0, 1.0));
}
bool saves_on_disk() { return tk_pc_save_is_enabled(); }
} // namespace tkentry

/* The engine asks this for every sample of the controllers, before the game gets it. */
unsigned psx_title_filter_pads(uint16_t words[4]) {
    using namespace tkentry;
    if (tkonline::pads(words)) return 15;
    Open open = nullptr; int seat = 0; unsigned changed = 0; bool step;
    {
        std::lock_guard<std::mutex> l(g_mu); const Menu m = now_open(); const double t = seconds();
        changed = g_lines.pads(words, m, t);
        g_key = m.key; g_row = m.key ? g_lines.row(m) : -1;
        if (const Id id = g_lines.confirmed(&seat); id != Id::None) open = g_open[(int)id];
        static unsigned heard = 0; step = g_lines.moves() != heard; heard = g_lines.moves();
    }
    if (step) tkonline::moved();
    if (open) open(seat);
    return changed;
}
