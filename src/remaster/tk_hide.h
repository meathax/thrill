/* Which of the game's own pictures leave none on the screen.
 *
 * The engine takes one table of rectangles in VRAM (gpu_hd_textures_set_hidden); what draws only
 * out of one of them is left out. Fight HUD, words, the menus' fire, stock blood and stock effects
 * each have their own list here and never see the others'. Nobody else sets that table.
 */
#ifndef TK_HIDE_H
#define TK_HIDE_H
namespace tkhide {
/* kGore, kEffects: in a match the game draws these sprites for everybody, because every console has
 * to do the same; so they are hidden here, in the window only. Outside of one the hooks leave them out. */
enum Who { kHud, kWords, kFire, kGore, kEffects, kEverybody };
struct Rect { short x, y, w, h; };             /* VRAM: x and w in words, y and h in rows */
/* Replaces what `who` hides; n == 0: nothing any more. palette (0: any) and behind as in
 * gpu_hd_textures.h. They hold for a whole table, so of lists that differ in them the one that
 * came last counts, and the other is back when it goes. Any thread. */
void set(Who who, const Rect *r, int n, int palette = 0, bool behind = false);
/* Whether everything a draw out of this rectangle could show is hidden now. */
bool hidden(const Rect &r);
} // namespace tkhide
#endif /* TK_HIDE_H */
