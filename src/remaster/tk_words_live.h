/* What a fight says in words, read from the game's own state once per picture: Round 1, Begin,
 * WIN, the demo label; Continue, Game Over, Rematch; the pause and every page of practice; what
 * practice shows of moves, buttons and damage; the loading picture.
 *
 * tk_words_render.cpp draws them at window resolution. The game goes on drawing its own, which
 * leaves no picture while both switches below are on. What frame() hands out is always exactly
 * what is missing on the page: words that were drawn before the switch are not in it.
 * Guest memory is only read.
 *
 *   TK_WORDS_REHEARSE=1        every state one after the other, whatever the game does (loading,
 *                              too, for any number of a picture);
 *                    =pause    those with that in their name;  =a.json  =folder  saved ones
 *   TK_WORDS_READY=1           as if the renderer were ready: hides, draws nothing
 *   TK_WORDS_LOG=file          every state that differs from the last, one JSON object a line
 *   debug command mod_cmd      name=tk_words args=state | "ready 0" | "wanted 1" ...
 */
#ifndef TK_WORDS_LIVE_H
#define TK_WORDS_LIVE_H
#include <stdint.h>

#include "tk_hud_live.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Emulation thread, all with the 2 MiB of guest memory. Two of them belong to functions whose
 * address tk_widescreen_plugin.c holds: an address takes one handler, a second one is refused. */
void tk_words_on_list(const uint8_t *ram, uint32_t head, const TkHudView *view);   /* before the list at `head` goes out */
void tk_words_on_pause(const uint8_t *ram, int page, int seat);                    /* entry of 0x80020718 */
void tk_words_on_loading(const uint8_t *ram, int parts, int picture, int boot);    /* entry of 0x80063820; boot: of 0x801ADB08 in the first program */
void tk_words_on_practice(const uint8_t *ram, int part);     /* 0 before its presses are drawn, 1 before the move, 2 after the numbers */
void tk_words_on_vblank(const uint8_t *ram, uint32_t count); /* 1/60 s */
void tk_words_leave(void);                   /* a page of the front end, or a loaded state */
void tk_words_set_wanted(int on);            /* any thread: the player's choice */
int  tk_words_wanted(void);
void tk_words_set_ready(int on);             /* any thread: the renderer has all it needs */
int  tk_words_forged(void);                  /* both: the game's own words leave no picture */
#ifdef __cplusplus
}
#include <memory>
#include <string>
#include <string_view>
#include <vector>
namespace tkwords {
/* A word of the announcer. Its place is its middle on the game's 512x240 screen. */
struct Word {
    bool on = false;
    float x = 256, y = 120, scale = 1, light = 1;            /* light 1: as painted. All four only while it is there and `gone` */
    int timer = 0;                           /* the game's own count, one a tick */
    float age = 0, left = 0;                 /* seconds since it came, and until it goes by itself; a pause does not count */
    float gone = -1;                         /* seconds since it went, for one second; then it is forgotten. < 0: not gone */
};
struct Round : Word { int number = 0; };     /* timer 52 .. 110 */
struct Begin : Word {};                      /* timer 44 .. 1; the game lets it grow from nothing in 11 ticks */
struct Win : Word {                          /* timer 65 .. 31, in slow motion; the winner may cut it short */
    int seat = 0, fighter = 0, costume = 0;
    int rounds = 0; bool match = false;      /* won so far, this one included; match: it was the last */
};
struct Demo : Word { bool running = false; };                /* on: its label is lit, 16 ticks of 32 */

/* Buttons are TK_PS1_BIT_* (tk_prompt_layer_pad), and always those the player has to press: the
 * game's own letters for its five actions are read, and they follow his controller setup. */
enum Sign : int { kNoSign, kQuarter, kHalf, kSpin, kRightQuarter };      /* turns; the last: right, then a quarter */
struct Step {
    uint16_t held = 0, press = 0;            /* press these while holding those (the game shows them dimmer, with a +) */
    Sign sign = kNoSign;                     /* or a turn of the stick */
    bool keep = false;                       /* keep `press` down (underlined in green) */
};
struct Row {
    std::string text;
    int id = 0;                              /* its place in the game's list, which may have entries that do not show */
    bool chosen = false, learned = false;    /* learned: a move done at least once (check mark) */
    std::vector<Step> steps;                 /* lists of moves: how it goes. The game says that only in the fight, of the move taken */
};
enum Page : int {                            /* the game's own numbers */
    kPaused, kQuit, kUnplugged, kNoController,
    kOptions, kPlayer, kOpponent, kMoves, kAction, kOpponentMoves, kDisplay, kPages
};
struct Pause {
    bool on = false;
    int page = 0;
    int seat = -1, port = -1;                /* who paused, and his pad, 0..3; -1 everybody */
    std::string title, who;                  /* GAME PAUSED; PLAYER 1, ALL PLAYERS or nothing */
    std::vector<Row> rows;                   /* what the page shows of its list */
    int cursor = -1;                         /* index into rows; -1: the chosen one is not in view */
    int first = 0, count = 0;                /* rows[0] is entry `first` of `count`: more above, more below */
    float top = 0, bottom = 0;               /* the game's box, rows of 240 from the middle */
};
struct Continue {                            /* GAME OVER and a question */
    bool on = false, rematch = false;        /* rematch: "Rematch", which waits for ever. Else "Continue" */
    bool yes = true;
    int seconds = -1;                        /* the digit, 9 .. 0; -1 none */
    float left = 0;                          /* the same as time, at `vblank` */
    int port = 0;                            /* the pad of the first who may answer */
};
struct Practice {
    bool on = false;
    int display = 0;                         /* 1 partial: only the numbers. 2 full */
    int port = 0;                            /* the pad of the one who practises */
    std::string name; bool learned = false;  /* the chosen move */
    std::vector<Step> steps;
    int done = 0, of = 0;                    /* parts of it the game has recognised (not always one per step) */
    std::vector<uint16_t> inputs;            /* what he pressed lately, oldest first */
    int mark = -1; bool dark = false;        /* the one that broke it off; the game blinks it, and now it is dark */
    int hits = 0, damage = 0, total = 0;
};
struct Loading { bool on = false, next = false; float done = 0; };       /* next: the picture says Next Match. 0..1 */

struct Frame {
    uint32_t flip = 0;                       /* tk_frame_tag.h; 0 while loading */
    uint32_t vblank = 0;                     /* game time of all the seconds in here, 1/60 s; now is tkmenu::state().vblank */
    float ox = 0, kx = 1.f / 512, oy = 0, ky = 1.f / 240;    /* where the 512x240 screen is in the picture, as in TkHudView */
    float side = 0;                          /* the wide layout: practice text goes so far left, its numbers right */
    int mode = 0;                            /* 0 Arcade, 1 Versus, 2 Team, 3 Practice, 4 Traditional */
    Round round; Begin begin; Win win; Demo demo;
    Practice practice;
    Pause pause; Continue cont;              /* over the standing picture; the words of its scene stay in here */
    Loading loading;
};
/* What the picture of that number says, 0 being the loading picture. Any thread; null: nothing. */
std::shared_ptr<const Frame> frame(uint32_t flip);
/* The current pause in either HUD, or null while the game runs. Any thread. */
std::shared_ptr<const Pause> standing();
/* Live CONFIRM QUIT cursor (0: NO, 1: YES) from guest RAM, or `fallback` without live RAM. Emulation thread. */
int quit_cursor(int fallback = 0);

std::string name(const Frame &f);            /* "round", "pause.moves", "practice.full" ... for people */
std::string to_json(const Frame &f);         /* what has its usual value is left out */
bool from_json(std::string_view s, Frame &f);                /* false: not one */
std::string plain(uint16_t pads);            /* "right+cross" */
} // namespace tkwords
#endif
#endif /* TK_WORDS_LIVE_H */
