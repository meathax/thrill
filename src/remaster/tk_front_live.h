/* What the front end shows, read from the widgets of SLUS_007.52 once per display list.
 *
 * Title, menus, selects, options, records and the card pages are arrays of widgets in guest
 * memory; tk_front_render.cpp draws them anew at window resolution from the snapshots made
 * here. The game keeps running its pages either way; nothing in guest memory changes.
 *
 * Places are on the game's 512x480 screen. Fighters count as everywhere (0 Tormentor, 1 Oddball,
 * 2 Dr. Faustus, 3 Belladonna, 4 Marukka, 5 The Imp, 6 Cleetus, 7 Judas, 8 Violet, 9 Mammoth,
 * 10 Cain), arenas by stage number, buttons are pad bits as in tk_prompt_glyphs.h (TK_PSX_BIT_*).
 *
 * TK_FRONT_LOG=<file> (1: the console) writes every snapshot that differs from the last one, one JSON object a line.
 */
#ifndef TK_FRONT_LIVE_H
#define TK_FRONT_LIVE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Emulation thread. Returns the list to submit, with the original carousel's current word. */
uint32_t tk_front_on_list(const uint8_t *ram, uint32_t ram_bytes, uint32_t vblank, uint32_t head);
void tk_front_leave(void);                  /* emulation thread: the front end is not running */
void tk_front_set_wanted(int on);           /* any thread: the player's choice */
int  tk_front_wanted(void);
void tk_front_set_ready(int on);            /* render thread: art and shaders are there */
int  tk_front_forged(void);                 /* wanted and ready: the host draws the pages */
#ifdef __cplusplus
}
#include <memory>
#include <string>
#include <vector>
namespace tkfront {
constexpr int kSprites = 326, kPages = 35;

/* What a sprite says. */
enum class Role : uint8_t {
    None, Backdrop, Fire, Picture,          /* no words */
    Title,                                  /* names a page; in a hub also the row that leads there */
    Entry, Label, Value, Name, Digit, Letter,
    Message, Alert,                         /* a sentence; Alert is red and takes the place of the prompts */
    Prompt                                  /* buttons and what they do */
};
struct Word {
    Role role = Role::None;
    const char *text = "";                  /* UTF-8, the words of the picture; \n a new line, \t the next column, # where a button's picture goes */
    uint16_t pad = 0;                       /* the buttons of a prompt, or the button a sprite shows */
};
const Word &text(int sprite);               /* an empty one for a number without a sprite */

const char *fighter_name(int fighter);      /* "" when there is none */
const char *arena_name(int stage);          /* 4..6, 8..14 */
const char *track_name(int track);          /* 2..12 */
const char *mode_name(int mode);            /* Arcade, Versus, Team, Practice: the big words of the selects */
const char *action_name(int action);        /* 0 not used, Block, Crouch, Punch 1, Punch 2, Kick 1, 6 Kick 2 */

/* One widget the game shows. Within a bucket the later one lies behind; higher buckets lie in front. */
struct Item {
    uint32_t at = 0;                        /* its address: stays the same while the page is up */
    int index = -1, parent = -1;            /* place in its array; the widget of the page whose list it is in, -1 none */
    int sprite = -1, picture = -1;          /* -1: a black panel; the picture in it is another one in the portrait cells, 97..100 and 207..211 */
    int type = 1;                           /* 1 sprite, 2 scaled sprite, 4 panel */
    int x = 0, y = 0, w = 0, h = 0;
    int light = 128;                        /* 0..255; 128: as painted */
    uint32_t flags = 0;                     /* the game's own */
    int param = 0, target = -1, bucket = 0; /* target: the page behind it, -1 none */
    bool selectable = false, selected = false, prompt = false, message = false, additive = false, blinks = false, mirror = false, flip = false;
};
/* What the cursor can stand on, in the order it goes; not all of them need to be visible (title). */
struct Row { int index = -1, sprite = -1, target = -1, param = 0; bool selected = false; };

struct Snapshot {
    uint32_t serial = 0, vblank = 0;        /* counts lists; game time in 1/60 s */
    uint32_t frame = 0;                     /* the front end's own count */
    int sid = -1;                           /* the page, 0..34 */
    int title = -1;                         /* the sprite that names it, -1: title and selects, where the backdrop does */
    int cursor = -1, target = -1;           /* index of the chosen widget and the page behind it, -1 none */
    int mode = 0;                           /* 0 Arcade, 1 Versus as Thrill Kill, 2 Team, 3 Practice, 4 Versus as Traditional */
    bool wipe = false;                      /* the page before burns away: this one shows from row `line` down */
    int line = 0, wipe_mode = 0;            /* 588 .. -156, 12 rows a frame */
    int bank = 0;                           /* backdrop: 1 title, 2 selects, 3 machine room */
    bool launch = false;                    /* a match or a film starts */
    int message = -1;                       /* the sprite that takes the place of the prompts, -1 none */
    std::vector<Item> items;                /* everything shown, in the order of the page */
    std::vector<Item> dark;                 /* blinking, and now in its dark half */
    std::vector<Row> rows;

    /* Pages 1, 2, 3, 7, 24 (selects) and 5 (teams); by place: upper left, upper right, lower left, lower right */
    enum Label { NoPlace, Player, Opponent };
    struct Place {
        int state = -1;                     /* -1 not joined, 0 choosing, 1 chosen, 2 the computer's */
        int fighter = -1, costume = 0;      /* the choice */
        int costumes = 4; bool hidden = false;   /* how many he has; hidden: a secret pick, no variation to choose */
        int shown = -1, light = 160;        /* the portrait shown (fighter + 11 * costume, -1 none); 255 when just chosen .. 160 */
        bool taken = false, unplugged = false;   /* ALREADY CHOSEN; no controller */
        int label = NoPlace;                /* the words under the window: PLAYER <place + 1>, OPPONENT, or no window at all */
        int team = 0;                       /* -1 Team 1, 1 Team 2, 0 undecided */
    } place[4];
    bool joining = false;                   /* 2, 3: PRESS X TO JOIN in the empty windows */
    int team_row = -1; bool team_ready = false;     /* page 5: whose row it is (place); both teams stand */
    unsigned fighters = 0;                  /* bit n: fighter n can be chosen */

    int players = 0, cpus = 0;              /* joined (0 until all of them have chosen); the computer's, as chosen on page 4 (its rows carry their number in param) */
    struct Arena { int chosen = -1; unsigned open = 0; bool locked = false; } arena;  /* 26, 27: stage; bit n: stage n can be chosen (the others are shown all the same); locked: only START GAME is left */
    struct Style { int rounds = 1; bool kills = false; } style;                       /* 31 */
    struct Audio { int music = 0, sfx = 0; bool stereo = false; int track = 2; } audio;          /* 14: 0..255, 0..256, track 2..11 */
    struct Other { int difficulty = 0; bool blood = false; int power = 1; bool counters = false; } other;   /* 32: 0..3, 1..3 */
    struct Movies { int chosen = -1; unsigned open = 0; } movies;                     /* 33: 0..9 (sprites 284 + n), -1 none; bit n */

    struct Controller {                     /* 10..13 */
        int player = 0;
        int shown = 0, active = 0;          /* 0 his own set, 1..4 the presets */
        int action[8] = {};                 /* of L2 R2 L1 R1 triangle circle cross square: action_name() */
        int throws[4] = {}, counters[4] = {};   /* which button, 0..7 as above or -1: Throw 1 = a + b, Throw 2 = c + d */
        int asks = 0;                       /* the action that waits for a button (page 12), 0 none */
        bool can_shake = false, shakes = false;     /* vibration */
    } controller;

    struct Record { std::string initials; int kills = 0, continues = 0, difficulty = 0, fighter = 0, costume = 0; };   /* "": an empty line; a letter stands at its column; the page says E, M, H, V for the difficulty */
    struct Records {                        /* 20 */
        Record row[5];
        int entry = -1, column = 0, player = 0; bool done = false;     /* entry: the line being signed, -1 none */
    } records;

    struct Slot { int sprite = -1; bool chosen = false; };
    struct Card {                           /* 15..19 */
        int request = 0;                    /* 0 auto save setup, 1 load, 2 save, 3 update, 4 load at the start */
        int state = 0;                      /* 1 choose a slot, 2 at work, 4 error, 5 none, 6 format?, 7 unformatted, 8 full, 14 changed, 15 saved, 16 loaded, 17 no data, 18 overwrite?, 20 pulled */
        int message = -1;                   /* its sprite */
        bool asks = false, yes = false;     /* Yes or No */
        bool keep = false, needs = false;   /* "Please DO NOT Remove", "Game Data Requires 1 Block" */
        int autosave = 0;                   /* 1 "Enabled", -1 "Disabled" is said now */
        bool choosing = false;              /* the slots can be chosen; otherwise only the chosen one shows */
        std::vector<Slot> slots;
    } card;
    struct AutoSave { bool on = false; int slot = -1; } autosave;
};

std::shared_ptr<const Snapshot> latest();   /* null: no front end, or its tree could not be read */
std::shared_ptr<const Snapshot> standing(); /* latest(), or the last whole page during a one-frame switch; null outside the front end */
std::shared_ptr<const Snapshot> previous(); /* the last one of the page that burns away; null: none does */
int failures();                             /* lists whose tree was refused */

/* False when the tree is not whole: `s` is worth nothing then. */
bool read(const uint8_t *ram, uint32_t ram_bytes, Snapshot &s);
std::string to_json(const Snapshot &s);
std::shared_ptr<const Snapshot> from_json(const std::string &text);     /* null: not one of ours */
} // namespace tkfront
#endif
#endif /* TK_FRONT_LIVE_H */
