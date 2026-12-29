/* What the fight's HUD says, read from the game's own sprite records once per list.
 *
 * With the remastered HUD on, its elements are drawn at window resolution by
 * tk_hud_render.cpp and the original sprites leave no picture. The game keeps
 * running its HUD either way; nothing in guest memory changes.
 */
#ifndef TK_HUD_LIVE_H
#define TK_HUD_LIVE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Where the picture has the game's 512x240 screen: x in parts of the picture's
 * width = ox + kx * x, y likewise. shift: how far the wide layout moves panel n;
 * side: what stands at the left edge goes so far left, what stands at the right one right. */
typedef struct TkHudView { float ox, kx, oy, ky; int32_t shift[4]; int32_t side; } TkHudView;
/* emulation thread, before the list at `head` goes out. 1: the remastered HUD has it. */
int  tk_hud_on_list(const uint8_t *ram, uint32_t head, const TkHudView *view);
void tk_hud_leave(void);           /* emulation thread: no fight HUD any more, or a loaded state */
void tk_hud_set_wanted(int on);    /* any thread: the player's choice */
int  tk_hud_wanted(void);
void tk_hud_set_ready(int on);     /* render thread: art and shaders are there */
#ifdef __cplusplus
}
#include <array>
#include <memory>
namespace tkhud {
/* The game's sprites as one of its lists draws them. */
struct Pool {
    static constexpr uint32_t kSize = 530;
    Pool(const uint8_t *ram, uint32_t head);
    uint32_t packet(uint32_t i) const { return i + base < kSize ? drawn[i + base] : 0; }     /* its POLY_FT4; 0: not in the list */
    uint32_t shown(uint32_t i) const;                      /* the same, 0 also where the game keeps it invisible */
    static uint32_t record(uint32_t i);                    /* hidden +4, scale +0x14/16, x y +0x1A/1C, light +0x26, frame +0x30 */
private:
    const uint8_t *ram; uint32_t base;
    std::array<uint32_t, kSize> drawn{};
};
/* The words and rows of VRAM that packet draws from: x, y, width, height; false for true colour. */
bool cell(const uint8_t *ram, uint32_t packet, short (&out)[4]);
struct Mate { int fighter = -1, costume = 0; bool dead = false; };     /* -1: nobody */
struct Panel {
    bool on = false;
    float x = 0, y = 0;            /* the name's corner on the 512x240 screen, moved for the wide layout */
    int fighter = 0, costume = 0;  /* 0..10, 0..3 */
    int name = 0;                  /* the fighter's, or 11 and 12: Team 1, Team 2 */
    Mate mate[2];                  /* team mode: who else fights on this side */
    float now = 0, late = 0;       /* the kill meter 0..1: at once, and the part that follows */
    int combo = 0;                 /* hits in a row, 0 none */
    float combo_light = 0;         /* 1 when it was struck, down to 0 */
    bool kill = false;             /* KILL BONUS! */
    float kill_light = 0;          /* 1 when it is awarded, down to 0 */
};
struct Frame {
    uint32_t flip = 0;
    float ox = 0, kx = 0, oy = 0, ky = 0;
    Panel panel[4];
    int wins[2] = {-1, -1};        /* rounds won, left and right; -1 not shown */
};
std::shared_ptr<const Frame> frame(uint32_t flip);     /* null: that frame shows no fight HUD */
} // namespace tkhud
#endif
#endif /* TK_HUD_LIVE_H */
