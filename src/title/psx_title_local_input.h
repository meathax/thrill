#pragma once

#include <stdint.h>

/* Optional frontend hook. SDL owns the handles and keyboard snapshot. Return
 * false to retain the engine mapping. The output is an active-low PS1 word. */
struct SDL_Gamepad;
bool psx_title_local_buttons(unsigned seat, SDL_Gamepad *const pads[4],
                             const uint8_t *keys, int key_count,
                             uint32_t claimed_p1_buttons, uint16_t *out);
/* The player wants this seat on the keyboard even with no pad. */
bool psx_title_local_keyboard(unsigned seat);
/* The port whose pad this seat holds, and its vibration strength 0..1. */
void psx_title_local_rumble(unsigned seat, unsigned *port, float *strength);
/* All four seats' words (active low) as the game is about to get them, once per sample. Presses
 * that belong to the title's own lines in the game's menus are taken out; bit n: words[n] changed. */
unsigned psx_title_filter_pads(uint16_t words[4]);
/* In a match, after that: the local seat's word (active low) as it is held and what is left of it.
 * The answer is what the other players get. */
uint16_t psx_title_match_pad(uint16_t held, uint16_t rest);
