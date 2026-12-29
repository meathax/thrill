/* Lines of this program among the rows of the game's own menus: MULTIPLAYER, PC SETTINGS
 * and EXIT GAME.
 *
 * The game knows nothing of them. Its cursor stays on one of its rows, and the presses that lead to
 * one of our lines, along it or away from it are kept from the game. On every menu Circle (B) acts
 * as Back (or Resume on top-level pause pages) and Triangle (Y) never does.
 * Nothing is ever written to the game's memory, so a recorded game, a saved state and a shared
 * online game stay what they are.
 *
 * Plain logic without the game, for tests/test_menu_lines.cpp. tk_menu_entry.h joins it to the
 * running menus. */
#ifndef TK_MENU_LINES_H
#define TK_MENU_LINES_H
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#include "tk_input_router.h"

namespace tkfront { struct Snapshot; }
namespace tkwords { struct Pause; }
namespace tkentry {
enum class Id { None, Multiplayer, PcSettings, Exit };
inline const char *name(Id id) { return id == Id::Multiplayer ? "Multiplayer" : id == Id::PcSettings ? "PC Settings" : id == Id::Exit ? "Exit Game" : ""; }

/* How Circle (B) acts as Back on the active guest menu while Triangle (Y) never does. */
enum class Back : uint8_t {
    None,           /* fight, film, warning still, or controller button assignment */
    Triangle,       /* front-end pages & Practice pause pages: B -> guest Triangle */
    Start,          /* GAME PAUSED (page 0): B -> guest Start (resumes from any row) */
    ConfirmNo,      /* CONFIRM QUIT (page 1, cursor on NO): B -> guest Cross (cancels Quit) */
    FlipConfirmNo,  /* CONFIRM QUIT (page 1, cursor on YES): B -> guest Up + Cross (flips to NO & cancels Quit) */
    BlockOnly,      /* unplugged / no-controller pause notices: swallow B & Y without emitting Back */
};

/* A menu of the game as it stands now. */
struct Menu {
    struct Line { int after = 0; Id id = Id::None; };       /* below the game's row `after`; -1: above all of them */
    int key = 0;                                /* 0: none that takes lines. Another number is another menu */
    int rows = 0, cursor = -1;                  /* the game's rows that can be chosen, and the one that is */
    unsigned seats = 15;                        /* whose controllers move the cursor */
    Back back = Back::None;                     /* how B acts as Back on this page */
    std::vector<Line> lines;                    /* from top to bottom */
};

class Lines {
  public:
    /* One controller's word (0: pressed), as it is about to be handed to the game: the word that the
     * game gets. May be asked several times a frame; `now` in seconds. */
    uint16_t pad(int seat, uint16_t word, const Menu &m, double now) {
        see(m, now); if (seat < 0 || seat >= 4) return word;
        Seat &p = seat_[(size_t)seat]; const uint16_t down = (uint16_t)~word, fresh = (uint16_t)(down & ~p.was);
        p.was = down; p.keep = (uint16_t)(p.keep & down);
        const bool owns = (m.seats >> seat & 1u) != 0;
        const uint8_t group = owns ? back_group(m.back) : 0u;
        if (group != p.back_group) { p.back = false; p.back_group = group; }
        if (group && (fresh & TK_PS1_BIT_CIRCLE)) p.back = true;
        if (!(down & TK_PS1_BIT_CIRCLE)) p.back = false;
        if (m.key && !m.lines.empty() && owns && !p.back) p.keep = (uint16_t)(p.keep | press(fresh, seat, m, now));
        if (m.back != Back::None && owns) {
            /* Keep both buttons out of the next fight until released. The guest reads active-low bits. */
            p.keep = (uint16_t)(p.keep | (down & (TK_PS1_BIT_CIRCLE | TK_PS1_BIT_TRIANGLE)));
            if (p.back) {
                if (m.back == Back::Triangle)
                    return (uint16_t)((word | p.keep | (line_ >= 0 ? TK_PS1_BIT_CROSS : 0u)) & ~TK_PS1_BIT_TRIANGLE);
                if (m.back == Back::Start)
                    return (uint16_t)((word | p.keep | TK_PS1_BIT_UP | TK_PS1_BIT_DOWN | TK_PS1_BIT_CROSS) & ~TK_PS1_BIT_START);
                if (m.back == Back::ConfirmNo)
                    return (uint16_t)((word | p.keep | TK_PS1_BIT_UP | TK_PS1_BIT_DOWN | TK_PS1_BIT_START) & ~TK_PS1_BIT_CROSS);
                if (m.back == Back::FlipConfirmNo)
                    return (uint16_t)((word | p.keep | TK_PS1_BIT_DOWN | TK_PS1_BIT_START) & ~(TK_PS1_BIT_UP | TK_PS1_BIT_CROSS));
            }
        }
        return (uint16_t)(word | p.keep);
    }
    /* Filter all four controllers together so Confirm Quit cancellation cannot be flipped to YES by another seat. */
    unsigned pads(uint16_t words[4], const Menu &m, double now) {
        unsigned changed = 0;
        for (int s = 0; s < 4; ++s) {
            const uint16_t w = pad(s, words[s], m, now);
            if (w != words[s]) changed |= 1u << s;
            words[s] = w;
        }
        if (m.back == Back::ConfirmNo || m.back == Back::FlipConfirmNo) {
            bool cancelling = false;
            for (int s = 0; s < 4; ++s)
                if ((m.seats >> s & 1u) && seat_[(size_t)s].back) cancelling = true;
            if (cancelling) {
                for (int s = 0; s < 4; ++s) {
                    if (!(m.seats >> s & 1u) || seat_[(size_t)s].back) continue;
                    const uint16_t w = (uint16_t)(words[s] | TK_PS1_BIT_UP | TK_PS1_BIT_DOWN | TK_PS1_BIT_START | TK_PS1_BIT_CROSS | TK_PS1_BIT_TRIANGLE | TK_PS1_BIT_CIRCLE);
                    if (w != words[s]) { words[s] = w; changed |= 1u << s; }
                }
            }
        }
        return changed;
    }
    /* No menu now (a fight, a film), or one that must not be touched. Keys held go on being kept. */
    void see(const Menu &m, double now) {
        if (m.key != key_ || m.rows != rows_) { key_ = m.key; rows_ = m.rows; line_ = -1; ahead_.clear(); seen_ = m.cursor; }
        if (line_ >= (int)m.lines.size()) line_ = -1;
        if (m.cursor != seen_) { seen_ = m.cursor; const auto i = std::find(ahead_.begin(), ahead_.end(), seen_); ahead_.erase(ahead_.begin(), i == ahead_.end() ? i : i + 1); }
        if (!ahead_.empty() && (now - since_ > kSlow || now < since_)) ahead_.clear();
    }
    /* Which of Menu::lines the cursor is on, or -1: it is on the game's row `row()`. */
    int line() const { return line_; }
    int row(const Menu &m) const { return ahead_.empty() ? m.cursor : ahead_.back(); }
    /* A line was confirmed since the last call, and by whom. */
    Id confirmed(int *seat = nullptr) { const Id i = done_; done_ = Id::None; if (seat) *seat = by_; return i; }
    unsigned moves() const { return moves_; }   /* counts the steps the game does not see, and so makes no sound for */
    void leave() { line_ = -1; ahead_.clear(); }

  private:
    struct Seat { uint16_t was = 0, keep = 0; uint8_t back_group = 0; bool back = false; };
    static constexpr double kSlow = .25;        /* the game answers a press within a few frames */
    static uint8_t back_group(Back b) {
        if (b == Back::Triangle) return 1;
        if (b == Back::Start) return 2;
        if (b == Back::ConfirmNo || b == Back::FlipConfirmNo) return 3;
        return 0;
    }
    std::array<Seat, 4> seat_{}; int key_ = 0, rows_ = 0, line_ = -1, seen_ = -1, by_ = 0;
    std::vector<int> ahead_; double since_ = 0;  /* rows the game has been sent to and does not show yet */
    Id done_ = Id::None; unsigned moves_ = 0;

    /* The whole menu from top to bottom: the game's rows as 0.., our lines as -1 - index. */
    static std::vector<int> order(const Menu &m) {
        std::vector<int> o;
        for (int r = -1; r < m.rows; ++r) { if (r >= 0) o.push_back(r); for (size_t i = 0; i < m.lines.size(); ++i) if (m.lines[i].after == r) o.push_back(-1 - (int)i); }
        return o;
    }
    uint16_t press(uint16_t fresh, int seat, const Menu &m, double now) {
        const uint16_t actions = (uint16_t)(fresh & (TK_PS1_BIT_LEFT | TK_PS1_BIT_RIGHT | TK_PS1_BIT_CROSS));
        uint16_t keep = line_ >= 0 ? actions : 0;
        if (line_ >= 0 && (fresh & TK_PS1_BIT_CROSS)) {
            done_ = m.lines[(size_t)line_].id; by_ = seat;
            return (uint16_t)(keep | (fresh & (TK_PS1_BIT_UP | TK_PS1_BIT_DOWN)));
        }
        /* the game takes Up first when both are pressed */
        if (fresh & TK_PS1_BIT_UP) { if (step(-1, m, now)) keep |= TK_PS1_BIT_UP; if (fresh & TK_PS1_BIT_DOWN) keep |= TK_PS1_BIT_DOWN; }
        else if (fresh & TK_PS1_BIT_DOWN) { if (step(1, m, now)) keep |= TK_PS1_BIT_DOWN; }
        /* Entering our line takes the whole gesture. Confirm needs a new press. */
        if (line_ >= 0) keep |= actions;
        return keep;
    }
    /* True when the game must not see the press. */
    bool step(int way, const Menu &m, double now) {
        const std::vector<int> o = order(m); const int n = (int)o.size(), base = row(m); if (n < 2 || base < 0 || base >= m.rows) return line_ >= 0;
        const int from = line_ >= 0 ? -1 - line_ : base, at = (int)(std::find(o.begin(), o.end(), from) - o.begin()), to = o[(size_t)((at + way + n) % n)];
        if (to < 0) { line_ = -1 - to; ++moves_; return true; }              /* the game's cursor stays where it was */
        const bool was = line_ >= 0; line_ = -1;
        if (was && to == base) { ++moves_; return true; }                    /* back to the row it never left */
        ahead_.push_back(to); since_ = now;                                  /* its own next row, in the same direction */
        return false;
    }
};

/* What a page of the game shows besides its own rows. */
struct View {
    std::vector<Menu::Line> lines;
    int line = -1, row = -1;                    /* the chosen one of `lines`, or the game's row that is about to be; -1: ask the game */
};
/* What tk_menu_entry.cpp tells those who draw the pages. Our lines on this page of the game, and whether the
 * cursor is on one; any thread. */
View view(const tkfront::Snapshot &page);
View view(const tkwords::Pause &page);
/* 0: the page is to be seen .. 1: a menu of ours stands in front of it, and its words are away. Render thread. */
float covered();
/* The game's memory card page is ours too: it saves to files. */
bool saves_on_disk();

/* The game's rows and ours in their order: row(i) for the game's row i, own(i) for lines[i]. */
template <class Row, class Own> void each(int rows, const View &v, Row row, Own own) {
    for (int r = -1; r < rows; ++r) { if (r >= 0) row(r); for (size_t i = 0; i < v.lines.size(); ++i) if (v.lines[i].after == r) own((int)i); }
}
} // namespace tkentry
#endif
