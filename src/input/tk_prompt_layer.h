/*
 * tk_prompt_layer.h - which button to draw, for everything the program paints itself.
 *
 * The answers follow the present binding of a seat, the device it was last played with, and the
 * chosen style (controls.prompt_set, high contrast). Ask every frame, from any thread: an answer is
 * a table lookup. The title glue feeds the table where it feeds the prompts of the original pages.
 *
 *     char label[TK_PROMPT_LABEL];
 *     int cell = tk_prompt_layer_pad(seat, TK_PS1_BIT_CROSS, label);
 *     hint.cell = cell; hint.label = label;
 *
 * cell 0..107   a cell of assets/prompts/tk_prompts_4x.png (18 across, 6 down)
 * -1 + label    a key without a cell: draw a blank key cap with the label ("F6", "NUM 4", "BKSP")
 * -1 + ""       nothing is bound: draw nothing
 */
#ifndef TK_PROMPT_LAYER_H
#define TK_PROMPT_LAYER_H

#include "tk_prompt_glyphs.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TK_PROMPT_LABEL TK_PROMPT_KEY_NAME

/* The buttons of the program's own menus. PREV/NEXT, LESS/MORE and UP/DOWN are one button each,
 * MOVE and ADJUST one picture for both of a pair. */
typedef enum TkPromptHostButton {
    TK_PROMPT_ACCEPT = 0,       /* A, cross          Enter   */
    TK_PROMPT_BACK,             /* B, circle         Esc     */
    TK_PROMPT_PAGE_PREV,        /* LB, L1            Q       */
    TK_PROMPT_PAGE_NEXT,        /* RB, R1            E       */
    TK_PROMPT_LESS,             /* d-pad left        Left    */
    TK_PROMPT_MORE,             /* d-pad right       Right   */
    TK_PROMPT_UP,
    TK_PROMPT_DOWN,
    TK_PROMPT_MOVE,             /* the d-pad         the arrow keys */
    TK_PROMPT_ADJUST,
    TK_PROMPT_NORTH,            /* Y, triangle: original <-> remaster, test a pad. Keyboard: graphics.quick_switch_key */
    TK_PROMPT_WEST,             /* X, square: identify a seat. No key */
    TK_PROMPT_TRIGGER_PREV,     /* LT, L2: seat or slot. No key */
    TK_PROMPT_TRIGGER_NEXT,     /* RT, R2 */
    TK_PROMPT_OPEN_MENU,        /* LS+RS             F1      */
    TK_PROMPT_OPEN_MENU_2,      /* the second button when the player chose another chord, else nothing */
    TK_PROMPT_HOST_COUNT
} TkPromptHostButton;

/* What seat 0..3 presses now for a button of the PlayStation pad: TK_PS1_BIT_* of tk_input_router.h,
 * the same as TK_PSX_BIT_*. Several bits: the four directions or one pair give the whole d-pad (or the
 * arrow keys, or "WASD"), L3 and R3 the chord; of any other set the first that is bound. -1: whoever
 * sits at this PC, which is player 1 except in an online match. */
int tk_prompt_layer_pad(int seat, unsigned ps1_bit, char label[TK_PROMPT_LABEL]);

/* The same for the program's own menus (TkPromptHostButton), for the device used last in them. */
int tk_prompt_layer_host(int button, char label[TK_PROMPT_LABEL]);

/* Another number whenever an answer may have changed. */
unsigned tk_prompt_layer_serial(void);

/* The pad word as the game keeps it in RAM (L2 1, R2 2, L1 4, R1 8, triangle 0x10, circle 0x20, cross 0x40,
 * square 0x80, select 0x100, start 0x800, up 0x1000, right 0x2000, down 0x4000, left 0x8000) in TK_PS1_BIT_*. */
unsigned tk_prompt_layer_from_game(unsigned pad);

/* The program's menus read keys and pads themselves: they say here what was used last, a TkInputDeviceKind.
 * -1 when they close (the title glue does that): then the answers follow seat 0 again. */
void tk_prompt_layer_host_used(int device);

/* What seat 0 was last played with, a TkInputDeviceKind: a menu that opens starts with it. */
int tk_prompt_layer_device(void);

/* ---- for the title glue */

typedef struct TkPromptLayerSeat {
    TkInputDeviceKind    device;                        /* what the seat was last played with */
    TkInputDeviceKind    pad_kind;                      /* its pad, also while it plays on the keyboard */
    TkPhysicalPadControl pad[TK_PSX_BTN_COUNT];         /* by bit number of TK_PS1_BIT_*; TK_PHYS_PAD_NONE = unbound */
    int                  key[TK_PSX_BTN_COUNT];         /* SDL scancodes; 0 = unbound */
} TkPromptLayerSeat;

typedef struct TkPromptLayerFeed {
    TkPromptLayerSeat    seat[4];
    int                  played_port;                   /* the player of the game whom seat 0 plays: 0, in a match any */
    TkPromptStylePref    style;
    TkPhysicalPadControl menu_pad_a, menu_pad_b;        /* the chord that opens the settings menu */
    char                 switch_key[32];                /* graphics.quick_switch_key, a name as SDL writes it */
} TkPromptLayerFeed;

void tk_prompt_layer_feed_init(TkPromptLayerFeed *f);   /* the default binding, everybody on an Xbox pad */
void tk_prompt_layer_feed(const TkPromptLayerFeed *f);

#ifdef __cplusplus
}
#endif

#endif /* TK_PROMPT_LAYER_H */
