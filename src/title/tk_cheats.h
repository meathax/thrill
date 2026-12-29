/* tk_cheats.h — the Cheats page of the PC settings, as the game side sees it.
 *
 * The page only stores three switches ([cheats] in settings.toml). What a switch does to the game lives in
 * tk_cheats_unlock.c (costumes, characters) and tk_cheats_ai.c (AI Thrill Kills), both on the guest thread.
 *
 * tk_cheat_active() is the one question they ask. It is 0 in an online match, whatever the switch says: every PC there
 * has to run the same game. */
#ifndef TK_CHEATS_H
#define TK_CHEATS_H
#ifdef __cplusplus
extern "C" {
#endif

typedef enum TkCheat {
    TK_CHEAT_ALL_COSTUMES = 0,
    TK_CHEAT_ALL_CHARACTERS,
    TK_CHEAT_AI_THRILL_KILLS,
    TK_CHEAT_COUNT
} TkCheat;

/* Any thread. The switch as the player set it, and whether it may act now.
 * TK_CHEATS=costumes,characters,ai (any of them) in the environment stands in for the switches in tests. */
int  tk_cheat_wanted(TkCheat cheat);
int  tk_cheat_active(TkCheat cheat);
void tk_cheats_set(int costumes, int characters, int ai_thrill_kills);     /* from the settings, whenever they are applied */

#ifdef __cplusplus
}
#endif
#endif
