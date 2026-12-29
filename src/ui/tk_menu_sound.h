/* What PC SETTINGS sounds like: five short metal sounds, made here from noise and resonators
 * (docs/MENU_AUDIO_PROVENANCE.md). They go through an SDL stream of their own that exists only
 * while the menu is open: the game's mixer is paused then, and never hears of them.
 *
 * Main thread only. Without an audio device everything here quietly does nothing. */
#ifndef TK_MENU_SOUND_H
#define TK_MENU_SOUND_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum TkMenuSound {
    TK_MENU_SND_MOVE = 0,       /* a dull metal tick: another row */
    TK_MENU_SND_CHANGE,         /* a ratchet's click: another value, another page */
    TK_MENU_SND_ACCEPT,         /* a heavy clank: confirmed, opened */
    TK_MENU_SND_BACK,           /* a scrape: back, closed */
    TK_MENU_SND_REFUSE,         /* a thud: that cannot be done now */
    TK_MENU_SND_COUNT
} TkMenuSound;

/* The menu opens. device: a playback device's name as the settings keep it; "" or a name that is
 * not there: the system's default. Opening again with the menu open moves to the other device. */
bool tk_menu_sound_open(const char *device);
bool tk_menu_sound_is_open(void);               /* there is a device that plays them */
void tk_menu_sound_gain(float gain);            /* 0..1: master volume, 0 while muted */
void tk_menu_sound_play(TkMenuSound id);
/* The menu closes: what still sounds may die away (tk_menu_sound_tick gives the device back). */
void tk_menu_sound_close(void);
void tk_menu_sound_tick(void);
void tk_menu_sound_shutdown(void);              /* now, before SDL goes */

/* For tests: a finished sound (48 kHz mono), and the mixer without a device. */
#define TK_MENU_SND_RATE 48000
const float *tk_menu_sound_pcm(TkMenuSound id, uint32_t *frames);
uint32_t tk_menu_sound_mix(float *out, uint32_t frames);        /* voices still sounding afterwards */
uint32_t tk_menu_sound_played(TkMenuSound id);  /* how often it was asked for since the start */

#ifdef __cplusplus
}
#endif
#endif
