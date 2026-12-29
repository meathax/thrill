/* tk_pad_layout_kinds.h - what a button layout of the game is and how it is called; tk_pad_layout.h reads and changes them. */
#ifndef TK_PAD_LAYOUT_KINDS_H
#define TK_PAD_LAYOUT_KINDS_H

#include <stdint.h>

enum { TK_PAD_LAYOUT_CUSTOM = 0, TK_PAD_LAYOUT_STANDARD = 1, TK_PAD_LAYOUTS = 5 };      /* 1..4: the game's presets */

typedef enum TkPadAction {
    TK_PAD_ACT_NONE = 0, TK_PAD_ACT_BLOCK, TK_PAD_ACT_CROUCH, TK_PAD_ACT_PUNCH1, TK_PAD_ACT_PUNCH2, TK_PAD_ACT_KICK1, TK_PAD_ACT_KICK2
} TkPadAction;

typedef struct TkPadLayout {
    int     kind;              /* TK_PAD_LAYOUT_*, 2..4 */
    uint8_t act[16];           /* TkPadAction of every button, numbered as the bits of the pad word (TkPs1Button) */
} TkPadLayout;

/* As the Controller Config page of the game calls them. */
static inline const char *tk_pad_layout_name(int kind) {
    switch (kind) { case 0: return "Custom"; case 1: return "Preset 1"; case 2: return "Preset 2"; case 3: return "Preset 3"; case 4: return "Preset 4"; default: return ""; }
}
static inline const char *tk_pad_action_name(int action) {      /* "": none */
    switch (action) {
    case TK_PAD_ACT_BLOCK: return "Block"; case TK_PAD_ACT_CROUCH: return "Crouch";
    case TK_PAD_ACT_PUNCH1: return "Punch 1"; case TK_PAD_ACT_PUNCH2: return "Punch 2"; case TK_PAD_ACT_KICK1: return "Kick 1"; case TK_PAD_ACT_KICK2: return "Kick 2";
    default: return "";
    }
}
/* Which layout of each player he has been told about, one decimal digit a player: 0 nothing, else kind + 1. */
static inline int tk_pad_layout_told(int32_t told, uint32_t player) { for (; player; --player) told /= 10; return (int)(told % 10) - 1; }
static inline int32_t tk_pad_layout_tell(int32_t told, uint32_t player, int kind) {
    int32_t place = 1; for (uint32_t i = 0; i < player; ++i) place *= 10;
    return told + (kind - tk_pad_layout_told(told, player)) * place;
}

#endif
