/* tk_pad_layout.cpp - see tk_pad_layout.h; measured in SLUS_007.52, GAME.EXE and PRACTICE.BIN.
 *
 * A layout is six halfwords, each the mask of one button (L2 1, R2 2, L1 4, R1 8, triangle 0x10, circle 0x20,
 * cross 0x40, square 0x80): punch 1, punch 2, kick 1, kick 2, crouch, block. */
#include "tk_pad_layout.h"

#include <cstdio>
#include <cstring>
#include <string>

#include "mod_plugins.h"
#include "tk_match_profile.h"

extern "C" bool tk_runtime_hooks_fight_program_active(void);                     /* tk_runtime_hooks.h */
extern "C" void tk_pc_save_note_pad_layout(uint32_t player, uint32_t kind);      /* tk_pc_save.h */

namespace {
/* the menu program: the layout of each player, the one its page shows, his own set, the presets */
constexpr uint32_t kActive = 0x801CA680, kShown = 0x801CA58C, kOwn = 0x801CA6E4, kPresets = 0x801CA708, kPage = 0x801E6D5C, kDrawAgain = 0x801E6D7C;
constexpr uint32_t kCardPage = 0x801E6DA4, kMayConfirm = 0x801E6D30;
constexpr int kPadPageFirst = 10, kPadPageLast = 13;                /* Controller Config; 12 asks for the buttons of his own set */
/* the fight program: the block both programs hand to each other, what goes back to the menu, and the table it plays by */
constexpr uint32_t kFightBlock = 0x800BE790, kFightBlockOwn = 0x800BE7B6, kFightBack = 0x80093A20, kFightPresets = 0x80093AA8, kFightMap = 0x800A19A8, kFightStands = 0x8009F69C;
/* Practice writes the buttons into its texts once, when it starts (0x800EEF50) */
constexpr uint32_t kPracticeCode = 0x800EEF50, kPracticePlayer = 0x8009F5EC, kPracticeGlyphs = 0x800F21D4;
constexpr uint32_t kMenuCode = 0x801AC678, kFightCode = 0x80020CB4;
constexpr uint32_t kMenuGuard[4] = {0x8F820024, 0x27BDFFD0, 0xAFB40020, 0x0000A021}, kFightGuard[4] = {0x27BDFFA0, 0xAFB40048, 0x0080A021, 0xAFB70054}, kPracticeGuard[4] = {0x3C03800C, 0x3C02800A, 0x8C44F5EC, 0x2463E6E8};

constexpr int kActionOf[6] = {TK_PAD_ACT_PUNCH1, TK_PAD_ACT_PUNCH2, TK_PAD_ACT_KICK1, TK_PAD_ACT_KICK2, TK_PAD_ACT_CROUCH, TK_PAD_ACT_BLOCK};
constexpr uint32_t kPlayedAs[6] = {0x80, 0x10, 0x40, 0x20, 1, 4};    /* the button of Preset 1 a fight takes it for */
constexpr uint32_t kMapPlace[8] = {0x12, 0x16, 0x10, 0x14, 8, 0xE, 0xA, 0xC};          /* L2 R2 L1 R1 triangle circle cross square */

int g_wanted[4] = {-1, -1, -1, -1};
int g_was[4] = {-1, -1, -1, -1};                                     /* the layouts of the last picture of the menu */
int g_told_wait = 0;

uint32_t w(uint32_t a) { return psx_mod_read_word(a); }
uint32_t h(uint32_t a) { return psx_mod_read_byte(a) | (uint32_t)psx_mod_read_byte(a + 1) << 8; }
bool stands(uint32_t at, const uint32_t (&guard)[4]) { for (uint32_t i = 0; i < 4; ++i) if (w(at + 4 * i) != guard[i]) return false; return true; }

enum class Where { Nowhere, Menu, Fight };
/* The menu program is not overwritten whole by the fight: who runs is asked first. */
Where where() {
    if (tk_match_active()) return Where::Nowhere;
    if (tk_runtime_hooks_fight_program_active()) return stands(kFightCode, kFightGuard) && w(kFightStands) == 1 ? Where::Fight : Where::Nowhere;
    /* before its card pages are over the menu still reads the saved game */
    return stands(kMenuCode, kMenuGuard) && (int32_t)w(kCardPage) < 0 ? Where::Menu : Where::Nowhere;
}
uint32_t table(Where at, uint32_t player, int kind) {
    if (at == Where::Menu) return kind ? kPresets + 12 * (uint32_t)kind : kOwn + 12 * player;
    return kind ? kFightPresets + 12 * (uint32_t)kind : kFightBlockOwn + 12 * player;
}
int kind_at(Where at, uint32_t player) { const uint32_t k = w((at == Where::Menu ? kActive : kFightBlock) + 4 * player); return k < TK_PAD_LAYOUTS ? (int)k : -1; }
void read(Where at, uint32_t player, int kind, TkPadLayout *out) {
    *out = {}; out->kind = kind;
    for (uint32_t i = 0; i < 6; ++i) { const uint32_t m = h(table(at, player, kind) + 2 * i); for (uint32_t b = 0; b < 8; ++b) if (m >> b & 1u) out->act[8 + b] = (uint8_t)kActionOf[i]; }
}

void put(Where at, uint32_t player, int kind) {
    if (at == Where::Menu) {
        psx_mod_write_word(kActive + 4 * player, (uint32_t)kind);
        /* its own page is open behind PC SETTINGS: it turns to the same one, as LEFT and RIGHT would */
        const int page = (int32_t)w(kPage);
        if (page == kPadPageFirst || page == kPadPageLast - 2) { psx_mod_write_word(kShown + 4 * player, (uint32_t)kind); psx_mod_write_word(kDrawAgain, 2); }
        g_was[player] = kind;
        return;
    }
    psx_mod_write_word(kFightBlock + 4 * player, (uint32_t)kind); psx_mod_write_word(kFightBack + 4 * player, (uint32_t)kind);
    /* as 0x800379D0 does when a fight begins */
    uint32_t mask[6]; const uint32_t from = table(at, player, kind), map = kFightMap + 28 * player;
    for (uint32_t i = 0; i < 6; ++i) mask[i] = h(from + 2 * i);
    for (uint32_t b = 0; b < 8; ++b) { uint32_t does = 2; for (uint32_t i = 0; i < 6; ++i) if (mask[i] == 1u << b) does = kPlayedAs[i]; psx_mod_write_half(map + kMapPlace[b], (uint16_t)does); }
    if (!stands(kPracticeCode, kPracticeGuard) || w(kPracticePlayer) != player) return;
    static constexpr uint32_t kLetter[5] = {0x800F219A, 0x800F219C, 0x800F2198, 0x800F219E, 0x800F21A0}, kWord[4] = {0x800F218C, 0x800F2190, 0x800F2188, 0x800F2194};
    for (uint32_t i = 0; i < 5; ++i) for (uint32_t b = 0; b < 8; ++b) if (mask[i] >> b & 1u) {
        const uint32_t glyph = w(kPracticeGlyphs + 4 * b);
        psx_mod_write_half(kLetter[i], (uint16_t)glyph); if (i < 4) psx_mod_write_word(kWord[i], glyph << 8 | 0x65);
        break;
    }
}

const char *button_name(uint32_t bit) { static const char *const n[8] = {"L2", "R2", "L1", "R1", "Triangle", "Circle", "Cross", "Square"}; return n[bit & 7]; }
/* What a layout does otherwise than the standard one with the four buttons on the right: "Triangle is Kick 1, Cross is Punch 2". */
std::string difference(const TkPadLayout &l) {
    static constexpr int standard[4] = {TK_PAD_ACT_PUNCH2, TK_PAD_ACT_KICK2, TK_PAD_ACT_KICK1, TK_PAD_ACT_PUNCH1}; std::string s;
    for (uint32_t b = 4; b < 8; ++b) if (l.act[8 + b] != standard[b - 4]) { const char *a = tk_pad_action_name(l.act[8 + b]); s += (s.empty() ? "" : ", ") + std::string(button_name(b)) + " is " + (*a ? a : "not used"); }
    return s;
}
} // namespace

extern "C" {
bool tk_pad_layout_get(uint32_t player, TkPadLayout *out) {
    if (player > 3 || !out) return false;
    const Where at = where(); if (at == Where::Nowhere) return false;
    const int kind = g_wanted[player] >= 0 ? g_wanted[player] : kind_at(at, player); if (kind < 0) return false;
    read(at, player, kind, out); return true;
}
bool tk_pad_layout_set(uint32_t player, int kind) {
    if (player > 3 || kind < 0 || kind >= TK_PAD_LAYOUTS || tk_match_active()) return false;
    const Where at = where();
    if (at == Where::Nowhere) { g_wanted[player] = kind; return true; }
    g_wanted[player] = -1;
    if (kind_at(at, player) != kind) put(at, player, kind);
    /* a fight is not written to the saved game before it ends; who quits in it keeps the layout all the same */
    if (at == Where::Fight) tk_pc_save_note_pad_layout(player, (uint32_t)kind);
    return true;
}

bool tk_pad_layout_tick(int32_t *seen, char *out, size_t cap) {
    const Where at = where();
    if (at == Where::Nowhere) { if (!tk_runtime_hooks_fight_program_active()) for (int &k : g_was) k = -1; return false; }
    for (uint32_t p = 0; p < 4; ++p) if (g_wanted[p] >= 0) (void)tk_pad_layout_set(p, g_wanted[p]);
    if (at != Where::Menu || !seen || !out || !cap) return false;

    int now[4], page = (int32_t)w(kPage), who = -1; bool chosen = false;
    for (uint32_t p = 0; p < 4; ++p) if ((now[p] = kind_at(at, p)) < 0) return false;
    bool fresh = false; const bool on_page = page >= kPadPageFirst && page <= kPadPageLast;
    for (uint32_t p = 0; p < 4; ++p) { fresh |= g_was[p] < 0; if (g_was[p] >= 0 && on_page && now[p] != g_was[p]) { who = (int)p; chosen = true; } g_was[p] = now[p]; }
    if (fresh) g_told_wait = 0;
    /* a saved game: said once, on a page that stands still, and not again for a layout he has been told about */
    if (who < 0) {
        if (page != 0 || w(kMayConfirm) != 1) { g_told_wait = 0; return false; }
        if (++g_told_wait < 60) return false;
        for (uint32_t p = 0; p < 4 && who < 0; ++p) if (now[p] != TK_PAD_LAYOUT_STANDARD && now[p] != tk_pad_layout_told(*seen, p)) who = (int)p;
        if (who < 0) return false;
    }
    TkPadLayout l; read(at, (uint32_t)who, now[who], &l); const std::string what = difference(l);
    const bool standard = now[who] == TK_PAD_LAYOUT_STANDARD;
    std::snprintf(out, cap, "Player %d fights with %s%s%s%s.%s", who + 1, tk_pad_layout_name(now[who]), standard ? ", the standard" : "", what.empty() ? "" : ": ", what.c_str(),
                  standard ? "" : " Change it in PC Settings, Controls.");
    *seen = tk_pad_layout_tell(*seen, (uint32_t)who, now[who]); g_told_wait = 0;
    return true;
}
#ifdef THRILL_KILL_TESTING
void tk_pad_layout_reset_for_test(void) { for (int i = 0; i < 4; ++i) g_was[i] = g_wanted[i] = -1; g_told_wait = 0; }
#endif
} // extern "C"
