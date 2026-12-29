/* The MULTIPLAYER pages as pictures: the room with its four places, joining with a code, typing a
 * name, waiting for a connection, and what an online match says while it runs. Plain data in,
 * drawing out, as in tk_front_pages.h; tk_online_render.cpp fills them.
 */
#ifndef TK_ONLINE_PAGES_H
#define TK_ONLINE_PAGES_H
#include <array>
#include <string>
#include <vector>

#include "tk_front_pages.h"

namespace tkpages {
struct Seat {
    enum State { Open, Coming, Choosing, Ready, Playing } state = Open;
    std::string name, note;                      /* note: "Host", "You", or what is wrong */
    int ping = -1;                               /* milliseconds, -1 unknown */
};
/* A room before its match: a skull for every place, dark while it is open, on fire when ready. code: what the friends type; "" while it is being made. */
struct Room {
    std::string title, code, about; bool match = false;                      /* match: it runs already; `code` is a word then */
    bool hidden = false;                     /* hidden: the code is not to be read off a stream */
    std::array<Seat, 4> seats; std::vector<Row> rows; int sel = -1;
    std::string status; bool good = false;                                   /* one line under the places; good: everybody is ready */
    std::vector<tkkit::Hint> hints;
};
void room(tkkit::Kit &k, Motion &m, const Room &p, float dt);

/* A code or a name, typed with a pad or a keyboard, and beside it the games that were found by themselves. */
struct Found { std::string name, what; int players = 0, seats = 4, ping = -1; bool open = true; };
struct Typing {
    std::string title, head, text, about; int length = 6, group = 3;         /* cells; a gap after every `group` of them */
    std::vector<std::string> keys; int columns = 8, key = 0;                 /* the board, row by row; words are wide keys */
    bool board = true;                                                       /* the cursor is on the board, else in the list */
    bool list = false, searching = false; std::string list_head, none; std::vector<Found> found; int sel = -1;
    std::string wrong;                                                       /* why the last one did not work */
    std::vector<tkkit::Hint> hints;
};
void typing(tkkit::Kit &k, Motion &m, const Typing &p, float dt);

/* While a match runs. bad: 0 fine .. 1 lost. */
struct Link { std::string text, sub; float bad = 0; bool busy = false; };
void link(tkkit::Kit &k, const Link &p, float in);
struct Meter { int ping = -1, back = 0, delay = 0; float loss = 0; };        /* for those who want to see it: ms, frames rolled back, frames of delay */
void meter(tkkit::Kit &k, const Meter &p, float right, float top);

/* Four bars and the milliseconds. Returns its width. */
float ping(tkkit::Kit &k, float x, float cy, int ms, float high = 44, bool words = true, tkkit::Side side = tkkit::kLeft, float alpha = 1);
/* The letters of a code on iron tiles, `cx` in the middle. at: the tile that is typed next, -1 none. Returns its width. */
float tiles(tkkit::Kit &k, float cx, float cy, const std::string &text, int length, int group, float size, int at = -1, float alpha = 1);
} // namespace tkpages
#endif
