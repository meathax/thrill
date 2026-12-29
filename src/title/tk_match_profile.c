/* tk_match_profile.c - see tk_match_profile.h */
#include "tk_match_profile.h"

#ifdef THRILL_KILL_TESTING
static bool s_match;
bool tk_match_active(void) { return s_match; }
void tk_match_set_for_test(bool on) { s_match = on; }
static int s_port = -1;
int tk_match_local_port(void) { return s_port; }
void tk_match_set_port_for_test(int port) { s_port = port; }
void tk_match_profile_apply(void) {}
void tk_match_on_menu_list(void) {}
#else
#include "gpu.h"
#include "mod_plugins.h"
#include "netplay_state_digest.h"
#include "psx_netplay.h"
#include "psx_title_match.h"

/* The menu program's own variables. */
#define SAVE_SCREEN   0x801E6DA4u   /* 0..58: its page after boot and after a fight; -1: over */
#define SAVE_DONE     0x801E6D30u
#define SAVE_LEFT     0x801E6DCCu   /* negative while no card is being used */

/* The program reads one palette row of its fighters back out of VRAM, and nothing else. */
#define READ_BACK_ROW  508u
#define READ_BACK_ROWS 4u

bool tk_match_active(void) { return psx_title_session_is_match() != 0; }
int tk_match_local_port(void) { return psx_netplay_local_port(); }

void tk_match_profile_apply(void) {
    static bool pinned;
    const bool on = tk_match_active();
    if (on == pinned) return;
    pinned = on;
    /* What stands beside a 4:3 picture is kept in the game's lists for everybody; a narrower
     * screen cuts it off. The game asks only whether this is above zero. */
    gpu_ws_set_margin_override(on ? 1 : -1);
    /* Screen shape, art and shadows change the pictures in VRAM, which the game never sees. */
    netplay_av_digest_set_rows(on ? READ_BACK_ROW : 0u, on ? READ_BACK_ROWS : 512u);
}

void tk_match_on_menu_list(void) {
    int32_t page;
    if (!tk_match_active()) return;
    page = (int32_t)psx_mod_read_word(SAVE_SCREEN);
    if (page < 0 || page > 58 || (int32_t)psx_mod_read_word(SAVE_LEFT) >= 0) return;
    psx_mod_write_word(SAVE_SCREEN, 0xFFFFFFFFu);
    psx_mod_write_word(SAVE_DONE, 1u);
}
#endif
