/* What stands over a fight, as pictures: pause, practice, the announcer's words, Continue, loading.
 * Plain data in, drawing out, as in tk_front_pages.h; tk_words_render.cpp feeds it from the live game.
 */
#ifndef TK_WORDS_PAGES_H
#define TK_WORDS_PAGES_H
#include "tk_front_pages.h"

namespace tkpages {
struct Token { int cell = -1; std::string label, word; int step = -1; bool bad = false; };   /* a button (cell or key cap) or a small word between two; step: which part of a move it belongs to; bad: it broke the move off */
float tokens_width(const std::vector<Token> &t, float size);
/* done: that many steps of the move are already done; returns the width */
float tokens(tkkit::Kit &k, float x, float cy, const std::vector<Token> &t, float size, int done = -1, float alpha = 1);

/* The fight sinks behind smoke. in: 0..1 */
void veil(tkkit::Kit &k, float in, float keep = .42f);

struct Move { std::string name; std::vector<Token> keys; bool learned = false; };
struct Pause {
    std::string title, who; std::vector<Row> rows; int sel = 0;
    bool list = false; std::vector<Move> moves; int first = 0, total = 0;     /* the move list: moves[] is what is in view, sel counts from its first */
    int above = 0, below = 0;                                                /* rows of a longer list that do not show */
    std::string text;                                                        /* a message instead of rows */
    std::vector<tkkit::Hint> hints;
};
void pause(tkkit::Kit &k, Motion &m, const Pause &p, float dt, float in = 1);

/* Practice: what to press, what was pressed, what it did. left/right: where the picture's safe band begins and ends, units. */
struct Drill { bool keys = false, stats = false; std::string move; bool learned = false; std::vector<Token> want, had; int done = -1; float flash = 0; int hits = 0, damage = 0, total = 0; float left = 90, right = 0; };
void drill(tkkit::Kit &k, Motion &m, const Drill &p, float dt);

/* An announcer's word. t: seconds since it came, gone: seconds since it was taken away (< 0: still there). */
struct Shout { std::string word, sub; Pic art, art2; bool hot = false, gold = false; float t = 0, gone = -1, cap = 250; };      /* sub: a line under it; art/art2: sharp chrome word & optional digit */
void shout(tkkit::Kit &k, const Shout &p);

struct End { std::string head, ask; Pic head_art, ask_art, digit_art, yes_art, no_art; int sel = 0 /* 0 yes, 1 no */; float seconds = -1; std::vector<tkkit::Hint> hints; };
void end(tkkit::Kit &k, Motion &m, const End &p, float dt, float in = 1);

struct Wait { std::string head; float progress = 0; Pic art; float art_wide = 4 / 3.f, bar[4] = {.2344f, .6396f, .7656f, .6667f} /* the trough in the art, painted full: x0 y0 x1 y1 */; };
void wait(tkkit::Kit &k, Motion &m, const Wait &p, float dt);

} // namespace tkpages
#endif
