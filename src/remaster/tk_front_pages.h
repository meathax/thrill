/* The pages of the front end as pictures: plain data in, drawing out. No game, no files' names, no
 * decisions: tk_front_render.cpp turns the live state into these and says where they go.
 * Layout: work at W() x 2160 units; everything fits 2880 (4:3) and uses the room when there is more.
 */
#ifndef TK_FRONT_PAGES_H
#define TK_FRONT_PAGES_H
#include <array>
#include <string>
#include <vector>

#include "tk_kit_parts.h"

namespace tkpages {
/* What a page remembers from one frame to the next; a new one for every page that comes up. */
struct Motion {
    tkkit::Pointer pointer, other; int sel = -2; double born = -1, sel_at = -1e9, pressed_at = -1e9, pushed_at = -1e9; float push = 0 /* -1 left, 1 right */, wheel = 0;
    std::array<float, 16> on{}, ease{}; bool fresh = true;
    void pressed(double now) { pressed_at = now; }
    void pushed(double now, float way) { pushed_at = now; push = way; }
};
struct Pic { unsigned tex = 0; float uv[4] = {0, 0, 1, 1}; float seen = 1, wide = 1; };   /* wide: its width for a height of 1 */

struct Row {
    std::string text, value, sub;                /* sub: a line of explanation under it */
    float level = -1; std::string unit;          /* 0..1: a slider; unit: what stands behind the figure */
    int on = -1;                                 /* 0/1: a switch; then value may be empty */
    bool enabled = true, left = true, right = true;
};
struct List { std::string title; std::vector<Row> rows; int sel = -1; bool values = false; std::string note, by; Pic logo; std::vector<tkkit::Hint> hints; };
void list(tkkit::Kit &k, Motion &m, const List &p, float dt);

/* The main menu: the modes on a wheel. */
struct Modes { std::vector<std::string> names; int sel = 0; std::string small; std::vector<tkkit::Hint> hints; Pic logo; float logo_wide = 3.787f; };
void modes(tkkit::Kit &k, Motion &m, const Modes &p, float dt);

/* Character selects: a card for each place. */
struct Card {
    enum State { Empty, Join, Choosing, Ready, Cpu } state = Empty;
    std::string who, name; Pic face; int variation = 0, variations = 0; float flash = 0; tkkit::Hint join; std::string note;     /* note: across the picture, as "Already Chosen" */
};
struct Cards { std::string title; Pic title_art; std::vector<Card> cards; std::vector<tkkit::Hint> hints; };
void cards(tkkit::Kit &k, Motion &m, const Cards &p, float dt);

struct Team { std::string who, name; Pic face; int side = 0 /* -1 team 1, 0 none, 1 team 2 */; bool cpu = false; };
struct Teams { std::string title; std::vector<Team> rows; int sel = -1; bool ready = false; std::vector<tkkit::Hint> hints; };
void teams(tkkit::Kit &k, Motion &m, const Teams &p, float dt);

struct Arena { std::string name; Pic pic; bool locked = false, small = false /* a 4:3 picture instead of 16:9 */; };
struct Arenas { std::string title; std::vector<Arena> rows; int sel = 0; bool taken = false; std::vector<tkkit::Hint> hints; };
void arenas(tkkit::Kit &k, Motion &m, const Arenas &p, float dt);

struct Record { std::string initials, level; Pic face; int kills = 0, continues = 0; bool blank = false; };
struct Records { std::string title; std::vector<Record> rows; int row = -1, column = 0; std::vector<tkkit::Hint> hints; };   /* row, column: initials being entered */
void records(tkkit::Kit &k, Motion &m, const Records &p, float dt);

/* at: where the button sits on the picture of the device, its middle and size in shares of it; w 0: not on it */
struct Bind { int cell = -1; std::string label, action; bool used = true, wanted = false; tkkit::Box at; };
struct Pad {
    std::string title, player, preset; bool active = false; int presets = 0, preset_index = 0; std::vector<Bind> left, right;
    struct Pair { std::string name; int a = -1, b = -1; std::string la, lb; }; std::vector<Pair> pairs;
    std::vector<std::string> choices; int choice = -1;                       /* what can be done with this set: Edit, Load, Save */
    std::string ask;                                                         /* a button is waited for */
    Pic device; bool keys = false;                                           /* what the player holds, from above; keys: a keyboard */
    int shake = -1;                                                          /* vibration off or on, -1 the pad has none */
    std::vector<tkkit::Hint> hints;
};
void pad(tkkit::Kit &k, Motion &m, const Pad &p, float dt);

struct Slot { std::string name, sub; bool used = false; };
struct Dialog { std::string title, text; std::vector<std::string> choices; int sel = -1; std::vector<Slot> slots; int slot = -1; bool busy = false; float progress = -1; std::vector<tkkit::Hint> hints; };
void dialog(tkkit::Kit &k, Motion &m, const Dialog &p, float dt);

/* Something is wrong and the game waits: a red-hot plate over the foot of whatever page is up. */
void alert(tkkit::Kit &k, const std::string &text);
} // namespace tkpages
#endif
