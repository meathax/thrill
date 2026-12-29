/* The MULTIPLAYER menu without a picture: pages, cursor, what is typed. tk_online.h is what it acts
 * on, tk_online_render.cpp shows its view. No clock, no window, no game: tests/test_online_menu.cpp. */
#ifndef TK_ONLINE_MENU_H
#define TK_ONLINE_MENU_H
#include <cstdint>
#include <memory>

#include "tk_online.h"

namespace tkonline {
enum class Page { Hub, Name, Join, Room, Busy, Notice, Leave, Match, Reply };        /* Match: while the game runs */
struct View {
    bool open = false; double since = 0;         /* since it opened, or closed */
    Page page = Page::Hub; double page_since = 0;
    int sel = 0;                                 /* the row; Name, Join: the key of the board, or the entry of the list */
    bool board = true;                           /* Join: the cursor is on the board, not in the list */
    std::string name, code, wrong;               /* wrong: why the code did not work */
    Room room; std::vector<Found> found;
    double pressed_at = -1e9, pushed_at = -1e9, copied_at = -1e9; int push = 0;
};
/* The rows of the pages that have some. */
enum Row { kHost, kJoin, kNameRow, kHubRows, kMode = 0, kStart, kReach, kReply, kHostRows, kReadyRow = 0, kGuestRows, kGoOn = 0, kToRoom, kLeaveGame, kMatchRows };
inline bool has_reply(const Room &r) { return r.host && (r.open_to == Reach::Direct || r.open_to == Reach::Way); }
inline bool typing_page(Page p) { return p == Page::Join || p == Page::Name || p == Page::Reply; }
/* A guest has no kToRoom, and nobody has kReach where a game server brings the players together. */
Row match_row(const Room &r, int sel);
/* The board of Name and of Join: single letters first, then the wide keys. */
const std::vector<std::string> &board(Page p);
int columns(Page p);
int cells(const std::string &code);              /* how many letters the code that is typed is going to have, as far as one can tell */
constexpr int kWide = 3;                         /* Space or Paste, Erase, Done or Join */

enum class Key { Up, Down, Left, Right, Accept, Back, Erase, Copy, Done };          /* Done: the board's last key, elsewhere Accept */
enum class Sound { None, Move, Change, Accept, Back, Refuse };

class Menu {
  public:
    explicit Menu(Net &net) : net_(net) {}
    void open(double now); void close(double now);
    bool is_open() const { return v_.open; }
    void set_name(const std::string &n) { v_.name = tidy_name(n); }
    const std::string &name() const { return v_.name; }

    /* The four controllers as the game would get them (0: pressed). Held directions repeat. */
    void pads(const uint16_t words[4], double now);
    void key(Key k, double now);                 /* from the keyboard */
    void type(const std::string &utf8, double now);          /* letters from the keyboard, or pasted */
    void tick(double now);                       /* follows the room */

    View view() const { return v_; }
    Sound sound() { const Sound s = sound_; sound_ = Sound::None; return s; }        /* what to be heard since the last call */
    /* A code to be put into the clipboard, once; and whether the board's Paste was pressed. */
    std::string copy() { std::string s; s.swap(copy_); return s; }
    bool paste() { const bool p = paste_; paste_ = false; return p; }
    bool started() const { return v_.room.phase == Phase::Playing; }

  private:
    void go(Page p, double now, int sel = 0); void say(Sound s) { if (s > sound_ || s == Sound::Refuse) sound_ = s; }
    void accept(double now); void back(double now); void erase(double now); void put(const std::string &letter, double now);
    void move(int dx, int dy, double now); void try_code(double now); int rows() const;
    Net &net_; View v_; Sound sound_ = Sound::None; std::string copy_; bool paste_ = false, away_ = false, played_ = false;
    uint16_t was_ = 0xFFFF; Key held_ = Key::Accept; double again_ = 1e18; bool fresh_ = true;
};
} // namespace tkonline
#endif
