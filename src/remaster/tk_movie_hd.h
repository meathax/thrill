/*
 * tk_movie_hd.h — Thrill Kill Remaster HD FMV Replacement Layer
 *
 * Plays upscaled MP4 replacements (assets/fmv/<STEM>.mp4) in Remaster mode,
 * frame-locked to the guest CD-ROM LBA / MDEC stream so authentic PS1 XA
 * audio, skip windows, fades, and Original <-> Remaster live switching stay
 * bit-exact with zero drift. Falls back cleanly to native MDEC if an MP4 is
 * absent or cannot be decoded.
 */
#ifndef TK_REMASTER_MOVIE_HD_H
#define TK_REMASTER_MOVIE_HD_H

#include "../title/psx_title_screen.h"

extern "C" void tk_movie_hd_set_wanted(int on);     /* any thread: the player's choice, Remaster with HD Textures */

namespace tkmoviehd {

/* Draws the HD picture that belongs to the disc sector `lba` over the window, at its own aspect ratio on black.
 * Leaves the native film as it is when there is none (or not yet). */
void draw(const PsxTitleScreenDraw &d, int lba);

/* One film, VIRGIN, comes in 15 bits and so as an ordinary picture: its disc sector while it plays, else -1. */
int film15();

/* The game shows something else: closes the film's file and forgets its last picture. */
void idle();

/* Release GL resources and stop the background decoder thread. */
void release(bool lost);

} // namespace tkmoviehd

#endif
