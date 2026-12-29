/* PC SETTINGS as plain data: what tk_menu_provider.cpp (rows, input, settings, saves) hands to
 * whatever draws it. No GL, no ImGui, no SDL.
 *
 *   void draw(const Model &m, int w, int h) {      a tkmenu::Renderer, on the GL thread
 *       ... draw m ...
 *       if (m.mouse.on) tk_menu_view_hit(Hit::Option, row.id, i);   what lies under (mouse.x, mouse.y)
 *   }
 *   auto m = tk_menu_view_model();                 the same model for anybody else, any thread, never null
 *
 * The provider's tick builds a new model when something changed and never touches one that was
 * handed out. All times are seconds of tk_menu_view_now(), so motion runs by time and not by
 * pictures. A picture reads no settings, no files and no devices: it is all in here.
 */
#ifndef TK_MENU_VIEW_H
#define TK_MENU_VIEW_H

#include <memory>
#include <string>
#include <vector>

namespace tkmenu {

/* What a row is, for a picture that wants to treat one its own way. Numbers are stable (debug
 * commands and the remembered focus use them). */
enum RowId : int {
    ROW_NONE = 0,
    /* Video */
    ROW_VID_PRESENTATION = 100, ROW_VID_PRESET, ROW_VID_HD, ROW_VID_HUD, ROW_VID_PATH, ROW_VID_GORE,
    ROW_VID_BRIGHTNESS = 110, ROW_VID_GAMMA, ROW_VID_GRADE, ROW_VID_BLOOM, ROW_VID_SHARPEN, ROW_VID_FILM, ROW_VID_CRT,
    ROW_VID_SCALE = 120, ROW_VID_GEOMETRY, ROW_VID_FILTER, ROW_VID_ANISO, ROW_VID_EDGES, ROW_VID_UPSCALER, ROW_VID_UPQUALITY,
    ROW_VID_LIGHT = 130, ROW_VID_CONTACT, ROW_VID_REFLECT, ROW_VID_FOG,
    ROW_DISP_WINDOW = 150, ROW_DISP_SIZE, ROW_DISP_MONITOR, ROW_DISP_ASPECT, ROW_DISP_HUD_BAND, ROW_DISP_HUD_SIZE,
    ROW_DISP_HUD_INSET, ROW_DISP_SAFE_AREA, ROW_DISP_HDR, ROW_DISP_HDR_PEAK, ROW_DISP_HDR_WHITE,
    ROW_MOT_RATE = 170, ROW_MOT_CAP, ROW_MOT_VSYNC, ROW_MOT_REFLEX,
    ROW_VID_RESET = 190,
    /* Audio */
    ROW_AUD_MASTER = 200, ROW_AUD_MUSIC, ROW_AUD_EFFECTS, ROW_AUD_FILMS, ROW_AUD_MUTE,
    ROW_AUD_DEVICE = 210, ROW_AUD_FOCUS_MUTE, ROW_AUD_LIMITER, ROW_AUD_MENU, ROW_AUD_ENHANCED,
    ROW_AUD_RESET = 290,
    /* Controls */
    ROW_CTL_SEAT = 300, ROW_CTL_KEYBOARD, ROW_CTL_IDENTIFY, ROW_CTL_SWAP,
    ROW_CTL_RUMBLE = 310, ROW_CTL_DEADZONE, ROW_CTL_TRIGGER,
    ROW_CTL_BIND = 320,                          /* + TkPs1Button, 16 rows */
    ROW_CTL_LAYOUT = 336,                        /* which button does what in a fight: the game's own table */
    ROW_CTL_PROMPTS = 340, ROW_CTL_MOUSE,
    ROW_CTL_RESET = 390,
    /* System */
    ROW_SYS_SLOT = 400, ROW_SYS_SAVE, ROW_SYS_LOAD, ROW_SYS_AUTOSAVE, ROW_SYS_DELETE, ROW_SYS_BACK_TO_OPTIONS,
    ROW_SYS_CARD1_RESTORE = 410, ROW_SYS_CARD1_FORMAT, ROW_SYS_CARD2_RESTORE, ROW_SYS_CARD2_FORMAT,
    ROW_SYS_MENU_SIZE = 420, ROW_SYS_TEXT_SIZE, ROW_SYS_CONTRAST, ROW_SYS_CALM,
    ROW_SYS_FPS = 430, ROW_SYS_FAST_LOADING, ROW_SYS_FOCUS_PAUSE, ROW_SYS_SWITCH_KEY,
    ROW_SYS_RESET_PAGE = 490, ROW_SYS_RESET_ALL, ROW_SYS_RESTART, ROW_SYS_RESUME, ROW_SYS_QUIT,
    /* Cheats */
    ROW_CHT_COSTUMES = 500, ROW_CHT_CHARACTERS, ROW_CHT_AI_KILLS,
    ROW_CHT_RESET = 590
};

enum class Phase : unsigned char { Closed, Opening, Open, Closing };
constexpr double kOpenSec = 0.20, kCloseSec = 0.16;

enum class Widget : unsigned char {
    Hero,       /* Original / Remaster: two options, the big switch of the first page */
    Choice,     /* one of `options` */
    Toggle,     /* `on`; its options are Off and On */
    Slider,     /* `fraction` between lo_text and hi_text */
    Action,     /* does something when confirmed */
    Binding     /* a game button: options are its pad button and its key, see Model::bindings */
};
enum class Cost : unsigned char { None, Low, Medium, High };          /* what it takes from the GPU as it is set now */
enum class Tone : unsigned char { Plain, Good, Warn };

enum Flag : unsigned {
    kRestart = 1u << 0,        /* applies with a restart of the game when the menu closes */
    kPreview = 1u << 1,        /* is tried for 15 seconds, then kept or taken back */
    kConfirm = 1u << 2,        /* asks before it does it */
    kChanged = 1u << 3,        /* not at its default */
    kAfterClosing = 1u << 4,   /* the picture behind the menu shows it only once the game goes on */
    kDanger = 1u << 5          /* deletes or ends something */
};

/* A button as the letterings show it: a cell of assets/prompts, or -1 and the words of a blank
 * key cap. -1 and "" is nothing. The same meaning as tk_prompt_layer.h and tkkit::Kit::prompt. */
struct Prompt { int cell = -1; std::string label; };

struct Option { std::string text; bool current = false, standard = false /* the default */, enabled = true; };

struct Row {
    int id = 0, group = 0;
    Widget widget = Widget::Choice;
    std::string label, value;                    /* value: always set, also for sliders and switches */
    bool enabled = true;
    std::string why;                             /* not enabled: the reason, one sentence */
    bool on = false;                             /* Toggle; Hero: Remaster */
    std::vector<Option> options;                 /* Choice, Toggle, Hero, Binding */
    int option = -1, standard = -1;              /* the present and the default one, -1: none of them */
    double number = 0, lo = 0, hi = 0, step = 0, standard_number = 0;      /* Slider, in the row's own unit */
    float fraction = 0, standard_fraction = 0;   /* Slider, 0..1 */
    std::string lo_text, hi_text, unit;          /* Slider: its two ends, and what is counted ("%", "FPS") */
    std::string standard_text;                   /* the default in words, "" for actions */
    unsigned flags = 0;                          /* Flag */
    std::string about;                           /* what it is, two or three sentences */
    std::string effect;                          /* what it does to the picture (or the sound), one line; may be "" */
    Cost cost = Cost::None;
};
struct Group { std::string title, note; int first = 0, count = 0; };    /* rows[first .. first + count) */

struct Ask {                                     /* "really?" before a confirmed action */
    bool on = false; int row = 0; double since = 0;
    std::string title; std::vector<std::string> lines;       /* what will change: "Bloom: 80 % to 40 %" */
    std::string yes, no;
};
struct Trial { bool on = false; std::string what; double until = 0; float total = 15; };    /* the 15 second preview */
struct Capture {                                 /* waiting for the new button or key of a binding */
    bool on = false, pad = true, key = true; int seat = 0, button = -1 /* TkPs1Button; -1: the switch key */;
    std::string what; double until = 0; float total = 8;
};
struct Note { std::string text; Tone tone = Tone::Plain; double since = 0, until = 0; };    /* "" : nothing to say */

struct Seat { std::string name, device; bool shown = false, connected = false, keyboard = false, lost = false; };
struct Binding {
    int button = 0; std::string name;            /* TkPs1Button, "Cross" */
    std::string action;                          /* what it does in a fight as the game is laid out now, "Kick 1"; "" : not known or nothing */
    Prompt game, pad, key;                       /* the game's own button, what the player set for it */
    std::string pad_name, key_name;              /* in words; "" : nothing set */
    bool pad_changed = false, key_changed = false, pad_twice = false, key_twice = false;    /* twice: another button has it too */
    bool held = false;                           /* pressed right now on this seat's controller */
};
struct Slot {
    int number = 1; bool active = false, used = false, damaged = false, autosaved = false, recovered = false;
    std::string title, detail, when;             /* "Slot 1", what is in it, when it was written */
    int unlocked = 0, records = 0;
};
struct PadTest {
    bool on = false, connected = false; std::string device;
    float x = 0, y = 0, lt = 0, rt = 0;          /* the stick (-1..1, y down) and the triggers (0..1) as they are */
    float dead = 0, enter = 0, press = 0;        /* deadzone, where the stick counts as a direction, where a trigger counts */
    unsigned stick = 0;                          /* the directions the stick gives: 1 up, 2 right, 4 down, 8 left */
    unsigned game = 0;                           /* what the game gets: a bit per TkPs1Button, 1 = pressed */
    unsigned raw = 0;                            /* TkPadButton bits held */
};

enum class Act : unsigned char {                 /* what the buttons at the lower edge do */
    Move, Change, Accept, Back, Page, Reset, Undo, Identify, PadTest, Seat, Slot, Group, Switch, Keep, Revert, Yes, No, Cancel
};
struct Hint { Act act = Act::Accept; std::string text; Prompt prompt, prompt2 /* a pair, as LB and RB */; };

struct Mouse {
    bool on = false;                             /* draw the pointer at x, y (pixels of the window, y down) */
    float x = 0, y = 0;
    int grab = 0;                                /* the slider row that is held: keep telling Hit::Slider for it with the
                                                  * fraction at x, wherever the pointer is, until this is 0 again */
};
struct Rate { bool on = false; float fps = 0, ms = 0, worst_ms = 0; };         /* the FPS overlay, also with the menu closed */

struct Model {
    unsigned serial = 0;                         /* another one for every model */
    Phase phase = Phase::Closed; double phase_since = 0;     /* Closing still has all rows: let it go in kCloseSec */
    std::string title;                           /* "PC Settings", or what the panel is called */
    std::string state;                           /* what the game does meanwhile: "Paused", "Online" (it goes on), "Setup" */
    std::vector<std::string> pages; int page = 0; double page_since = 0; int page_dir = 0;   /* +1: went to the right */
    bool saves = false;                          /* only saving and loading, opened from the game's own menu: no pages */

    std::vector<Group> groups;
    std::vector<Row> rows;
    int selected = -1; double selected_since = 0;            /* index into rows */
    int moved_row = 0, moved_dir = 0; double moved_since = 0; /* the row id whose value was changed last, and which way */
    int refused_row = 0; double refused_since = 0;           /* a press that could not do anything */
    bool follow = true;                          /* keep the chosen row in sight; false while the wheel has scrolled away */
    float wheel = 0;                             /* rows to scroll down, all together since the menu was opened */

    Ask ask; Trial trial; Capture capture;
    Note status, toast;
    std::string pending;                         /* what waits for a restart, "" : nothing */
    std::string lighting;                        /* which light is at work now, and why not the wanted one */

    int seat = 0; std::vector<Seat> seats;       /* four */
    std::vector<Binding> bindings;               /* sixteen, of the shown seat */
    std::vector<Slot> slots;                     /* three; kept in memory, no file is read for them */
    PadTest pad;
    std::vector<Hint> hints;
    Mouse mouse;
    Rate rate;

    float size = 1, text_size = 1;               /* the player's menu size and text size */
    float safe_area = 0;                         /* share of the window's edges to keep free, 0..0.1 */
    bool contrast = false, calm = false;         /* high contrast; no flashes, no flicker */
    bool remaster = false;
};

enum class Hit : unsigned char {
    None,                                        /* on nothing; say it too */
    Row,                                         /* a row, outside of what follows */
    Less, More,                                  /* its arrows */
    Option,                                      /* option: index into Row::options */
    Slider,                                      /* fraction: where on its track, 0..1 */
    Page,                                        /* option: page */
    Hint,                                        /* option: (int)Act */
    Yes, No,                                     /* the two answers of ask, trial or capture */
    Seat, Slot                                   /* option: 0..3, 0..2 */
};

/* Whoever draws the menu instead of the built-in drawing. All three run on the thread that owns
 * the GL context, with it current; w, h are the frame buffer's pixels. The window's frame buffer is
 * bound when draw() is called, and it is NOT 0 while the engine presents from a thread of its own
 * (the game's default): ask GL_DRAW_FRAMEBUFFER_BINDING for it, bind that again after passes of
 * your own, and leave the GL state as it was. open() comes with the first
 * picture after the start, long before the menu; false: the built-in one draws. draw() is called for
 * every picture while there is something to show (menu, toast, FPS). None of the three may wait for the
 * main thread: it waits for them. */
struct Renderer {
    bool (*open)(void *sdl_window, void *gl_context);
    void (*draw)(const Model &m, int w, int h);
    void (*close)(void);
};

} // namespace tkmenu

std::shared_ptr<const tkmenu::Model> tk_menu_view_model();
/* What the mouse is on in the picture just drawn: once per picture while mouse.on. row: Row::id.
 * Hovering, clicks and drags are worked out by the next tick. Any thread. */
void tk_menu_view_hit(tkmenu::Hit kind, int row = 0, int option = 0, float fraction = 0);
double tk_menu_view_now();
/* Draws the menu that lies below PC SETTINGS (MULTIPLAYER), if it shows; kit: a tkkit::Kit between begin() and end(). */
void tk_menu_view_below(void *kit, double now);
/* A static initialiser of the drawing's own file may call it; nullptr: back to the built-in one. */
void tk_menu_view_set_renderer(const tkmenu::Renderer *r);

#endif
