#include "tk_menu_live.h"
#include "tk_words_live.h"
#include "../title/tk_match_profile.h"
#include "../title/tk_timeline.h"
#include "tk_frame_tag.h"
#include "tk_hide.h"

#include <atomic>
#include <mutex>

namespace {
/* The flames: pages 12..15, eight bits a pixel, three and a half rows of 44, with
 * the palette at (768, 480). */
constexpr tkhide::Rect k_art = {768, 0, 256, 176};
constexpr int k_palette = 480 << 6 | 768 >> 4;

std::atomic<int> g_wanted{0}, g_ready{0}, g_plate{0}, g_hiding{0};
std::mutex g_mu;
tkmenu::State g_state;
struct Box { uint32_t flip = 0; int y = 0, h = 0; } g_box;        /* the pause's, in rows of 240 from the middle */

void hide(bool on) {
    if (on == (g_hiding.load() != 0)) return;
    g_hiding.store(on);
    tkhide::set(tkhide::kFire, &k_art, on, k_palette, true);
}

struct Stand { tkmenu::State state; Box box; bool hiding; };
Stand keep() { std::lock_guard<std::mutex> l(g_mu); return {g_state, g_box, g_hiding.load() != 0}; }
void back(const Stand &s) {
    hide(s.hiding && g_wanted.load() && g_ready.load());
    std::lock_guard<std::mutex> l(g_mu);
    const auto serial = g_state.serial; g_state = s.state; g_state.serial = serial + 1; g_box = s.box;        /* a serial names one state for the renderer */
}
const tktime::Add<keep, back> g_kept("menu fire", tk_menu_leave);
} // namespace

tkmenu::State tkmenu::state() { std::lock_guard<std::mutex> l(g_mu); return g_state; }
bool tkmenu::pause(uint32_t flip, float &top, float &bottom) {
    std::lock_guard<std::mutex> l(g_mu);
    if (!flip || flip != g_box.flip) return false;
    top = 2.f * (float)g_box.y; bottom = 2.f * (float)(g_box.y + g_box.h);
    return true;
}

extern "C" void tk_menu_on_list(const TkMenuFire *f) {
    tk_frame_forget();                                           /* the pages hold no fight any more */
    hide(g_wanted.load() && g_ready.load());
    std::lock_guard<std::mutex> l(g_mu);
    g_state.on = true; g_state.fire = *f; ++g_state.serial;
}
extern "C" void tk_menu_on_vblank(uint32_t count) { std::lock_guard<std::mutex> l(g_mu); g_state.vblank = count; }
extern "C" void tk_menu_leave(void) {
    hide(false);
    std::lock_guard<std::mutex> l(g_mu);
    if (g_state.on) { g_state.on = false; g_state.fire = {}; ++g_state.serial; }
}
extern "C" void tk_menu_set_wanted(int on) { g_wanted.store(on != 0); }
extern "C" int  tk_menu_wanted(void) { return g_wanted.load(); }
extern "C" void tk_menu_set_ready(int on) { g_ready.store(on != 0); }
extern "C" void tk_menu_set_plate(int on) { g_plate.store(on != 0); }
extern "C" int  tk_menu_forged(void) { return g_hiding.load(); }

#if defined(PSX_HAS_GAME_DISPATCH)
#include "cpu_state.h"
#include "func_override.h"
#include "mod_plugins.h"

/* 0x80020A84 (x, y, w, h from the middle of the screen): one flat quad, subtracted from
 * the picture. Same quad, same time, but opaque and black - or, when the words over it are
 * drawn forged and bring their own ground, one that takes nothing away. */
static int ov_pause_box(CPUState *cpu) {
    if (!g_wanted.load() || !g_plate.load()) return 0;
    const int y = (int16_t)cpu->gpr[5], h = (int16_t)cpu->gpr[7];
    if (h < 8 || h > 240 || y < -120 || y + h > 120) return 0;
    if (tk_match_active()) {                       /* the quad stays as it is: ours covers it */
        std::lock_guard<std::mutex> l(g_mu);
        g_box.flip = tk_frame_over(); g_box.y = y; g_box.h = h;
        return 0;
    }
    func_override_call_original(cpu);
    constexpr uint32_t quad = 0x800DB3C8u;
    if ((psx_mod_read_byte(quad + 7) & 0xFDu) != 0x28u) return 1;
    const bool bare = tk_words_forged() && (psx_mod_read_byte(quad + 7) & 2u);
    if (!bare) psx_mod_write_byte(quad + 7, 0x28);
    for (uint32_t i = 4; i < 7; ++i) psx_mod_write_byte(quad + i, 0);
    std::lock_guard<std::mutex> l(g_mu);
    g_box.flip = tk_frame_over(); g_box.y = y; g_box.h = h;
    return 1;
}
PSX_MOD_CONSTRUCTOR(tk_register_menu_pause) {
    static const uint32_t guard[4] = {0x27BDFFC8u, 0xAFB30024u, 0x00809821u, 0xAFB1001Cu};
    (void)func_override_add_guarded("tk.menu.pausebox", 0x80020A84u, ov_pause_box, guard, 4, FO_CREDIT_SELF);
    func_override_install();
}
#endif
