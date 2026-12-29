#include "tk_cheats.h"
#include "psx_netplay.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

static atomic_int s_on[TK_CHEAT_COUNT];

static int from_env(TkCheat c) {
    static const char *const name[TK_CHEAT_COUNT] = {"costumes", "characters", "ai"};
    const char *e = getenv("TK_CHEATS");
    return e && *e ? strstr(e, name[c]) != NULL : -1;
}
void tk_cheats_set(int costumes, int characters, int ai_thrill_kills) {
    atomic_store(&s_on[TK_CHEAT_ALL_COSTUMES], costumes != 0);
    atomic_store(&s_on[TK_CHEAT_ALL_CHARACTERS], characters != 0);
    atomic_store(&s_on[TK_CHEAT_AI_THRILL_KILLS], ai_thrill_kills != 0);
}
int tk_cheat_wanted(TkCheat c) {
    static atomic_int env[TK_CHEAT_COUNT];              /* 0 not read yet, else the answer + 2 */
    int e;
    if ((unsigned)c >= TK_CHEAT_COUNT) return 0;
    e = atomic_load(&env[c]);
    if (!e) atomic_store(&env[c], e = from_env(c) + 2);
    return e > 1 ? e - 2 : atomic_load(&s_on[c]);
}
int tk_cheat_active(TkCheat c) {
    return tk_cheat_wanted(c) && !psx_netplay_active();
}
