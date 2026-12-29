/* tk_match_rules.cpp - see tk_match_rules.h; the addresses are measured in work/net/map/game.md.
 *
 * A hook asks tk_match_active(), then reads and writes the game's memory and nothing else. What is
 * kept beside it (the rules, the last press of START, the vibration) never decides about the game. */
#include "tk_match_rules.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>

#include "cpu_state.h"
#include "func_override.h"
#include "mod_plugins.h"
#include "psx_title_local_input.h"
#include "tk_match_profile.h"

#ifndef THRILL_KILL_TESTING
#include "psx_netplay.h"
#endif

/* tk_fast_load.h */
extern "C" bool tk_fast_load_pack_complete(void);
extern "C" void tk_fast_load_pin_match_disc_speed(void);

namespace {
/* ---- the menu program (SLUS_007.52) */
constexpr uint32_t kPage = 0x801E6D5C, kForced = 0x801E6D38, kMayConfirm = 0x801E6D30, kBusy = 0x801E6D0C, kLaunch = 0x801E6D68, kWipe = 0x801E6D44, kCardPage = 0x801E6DA4;
constexpr uint32_t kOnlyChosen = 0x801E6CFC, kDrawTeams = 0x801E6D00, kIdle = 0x801E6D20, kPictures = 0x801E6D88, kCursor = 0x801E7024;
constexpr uint32_t kHeld = 0x801EAE88, kPressed = 0x801EB5B0, kPlace = 0x801F83E8, kPads = 0x801E7028, kComputers = 0x801E7038, kArena = 0x801E6F90, kModeWord = 0x801E6DF4;
constexpr uint32_t kCostumesOpen = 0x801E6DFC, kFightersOpen = 0x801E6DFE, kArenasOpen = 0x801E6E00, kRounds = 0x801E6E04, kKills = 0x801E6E06, kBlood = 0x801E6E08, kPower = 0x801E6E0A;
constexpr uint32_t kDifficulty = 0x801E6DEC, kCounters = 0x801E6DF8, kAutosave = 0x801E6E14, kLayout = 0x801CA680, kOwnLayout = 0x801CA6E4, kRandom = 0x801E7048;
constexpr uint32_t kSelectNext = 0x801CBAC0 + 4 * 0x40 + 0x2C, kTeamsNext = 0x801CCFA8 + 10 * 0x40 + 0x2C, kArenaLines = 0x801CC4A8 + 3 * 0x40 + 0x30;      /* where the lines START GAME lead; the arenas behind the lines of page 26 */
constexpr int kTitle = 0, kVersus = 2, kTeam = 3, kTeams = 5, kGo = 6, kDraw = 24, kArenas = 26, kArenaSure = 27;
constexpr int kWaiting = 100000;                                    /* above every value of the game's own idle clock: our start is still waiting */
constexpr uint32_t kCross = 0x40, kBack = 0x810;                    /* START and TRIANGLE */
/* ---- the fight program (GAME.EXE) */
constexpr uint32_t kFighter = 0x800DB3E0 + 0x278, kStride = 0x278, kButtons = 0xC8, kHuman = 0x108, kWho = 0x15C, kSeat = 0x800959FC, kFightPads = 0x8009F9E4, kStands = 0x8009F69C;
constexpr uint32_t kFightLayout = 0x800BE790, kFightOwn = 0x800BE7B6, kWeak = 0x8009F71C, kNoLarge = 0x8009F314, kMayShake = 0x8009F310, kCanShake = 0x8009F984;
constexpr uint32_t kBlock = 0x1F800000, kMagic = 0xDEAFFADE;

struct Hook { uint32_t at; const char *id; FuncOverrideFn fn; uint32_t guard[4]; };

TkMatchRules g_rules{}; bool g_set = false;
void (*g_on_start)(void) = nullptr; bool g_start_held = false;

uint32_t w(uint32_t a) { return psx_mod_read_word(a); }
int32_t  s(uint32_t a) { return (int32_t)psx_mod_read_word(a); }
void put(uint32_t a, uint32_t v) { psx_mod_write_word(a, v); }
void put16(uint32_t a, uint32_t v) { psx_mod_write_half(a, (uint16_t)v); }
uint32_t r16(uint32_t a) { return psx_mod_read_byte(a) | (uint32_t)psx_mod_read_byte(a + 1) << 8; }
void turn_on(uint32_t a, uint32_t bits) { put(a, w(a) | bits); }

/* Without rules (a test) everybody who has a controller plays Versus. */
const TkMatchRules &rules() { static const TkMatchRules plain = [] { TkMatchRules r = tk_match_rules_default(4); return r; }(); return g_set ? g_rules : plain; }
int people(uint32_t seats) { int n = 0; for (int i = 0; i < 4; ++i) n += seats >> i & 1u; return n; }

/* A layout in 27 bits: which of the game's five (0: his own), then for each of the six actions the
 * number of its button among the eight, counted from 1; 0 for none. */
struct Pad { uint32_t kind = 1, own[6] = {}; };
uint32_t pack(const Pad &p) {
    uint32_t v = p.kind;
    for (int i = 0; i < 6; ++i) for (uint32_t b = 0; b < 8; ++b) if (p.own[i] == 1u << b) v |= (b + 1) << (3 + 4 * i);
    return v | 1u << 31;                                             /* 0 stays "nothing said" */
}
bool unpack(uint32_t v, Pad *p) {
    if (!(v >> 31) || (v >> 27 & 15u) || (v & 7u) > 4u) return false;
    Pad q; q.kind = v & 7u;
    for (int i = 0; i < 6; ++i) { const uint32_t b = v >> (3 + 4 * i) & 15u; if (b > 8) return false; q.own[i] = b ? 1u << (b - 1) : 0; }
    *p = q; return true;
}

/* ---- the menu program */

/* What the room has agreed on, into the variables of the options pages. They travel with the game
 * into the fight and back. */
void write_options() {
    const TkMatchRules &r = rules();
    for (const uint32_t a : {kCostumesOpen, kFightersOpen, kArenasOpen}) put16(a, 0x07FF);                 /* nobody has to do without what he has won */
    put16(kRounds, r.rounds); put16(kKills, r.kills); put16(kBlood, r.blood); put16(kPower, r.power); put(kDifficulty, r.difficulty); put(kCounters, 0); put(kAutosave, 0);
    for (uint32_t i = 0; i < 4; ++i) {
        Pad p; const bool own = unpack(r.pad[i], &p); put(kLayout + 4 * i, own ? p.kind : 1u);
        if (own) for (uint32_t k = 0; k < 6; ++k) put16(kOwnLayout + 12 * i + 2 * k, p.own[k]);
    }
}
uint32_t arena_by_lot() {
    const uint32_t n = w(kPictures), v = w(kRandom + (n & 255u) * 4u); return w(kArenaLines + ((v ^ v >> 13) + n) % 10u * 0x80u);
}

/* 0x801AC678, once a picture before the menu reads its controllers. */
int on_menu(CPUState *) {
    if (!tk_match_active()) return 0;
    tk_fast_load_pin_match_disc_speed();
    if (w(kLaunch)) return 0;
    const TkMatchRules &r = rules(); const int page = s(kPage); const uint32_t pads = w(kPads), playing = r.seats & pads;
    const auto alone = [&](int seat) { for (int i = 0; i < 4; ++i) if (i != seat) turn_on(kHeld + 4 * i, 0xFFFF); };      /* "held already": nothing he presses is new */
    if (page == kTitle) {
        alone(-1);
        /* The controllers of the others are found a few pictures after the start. Who has none after
         * a while is left out. The time is kept in the page's own idle clock, which runs down. */
        if (s(kIdle) < kWaiting) put(kIdle, kWaiting + 1800);
        const bool all = playing == r.seats || (s(kIdle) < kWaiting + 1700 && playing);
        if (w(kMayConfirm) == 1 && !w(kForced) && s(kWipe) < -0x9F && s(kCursor) >= 0 && all) { write_options(); put(kIdle, 1800); put(kForced, (uint32_t)(r.mode == TK_MATCH_TEAM ? -kTeam : -kVersus)); }
    } else if (page == kVersus || page == kTeam) {
        int left = 0, here = 0;
        for (uint32_t i = 0; i < 4; ++i) {
            int32_t place = s(kPlace + 4 * i);
            if ((place == 0 || place == 1) && !(playing >> i & 1u)) put(kPlace + 4 * i, (uint32_t)(place = 2));
            if (place != 1) turn_on(kHeld + 4 * i, kBack);          /* who still chooses does not lead the others back to the title */
            left += place == 2 && (r.seats & ~pads) >> i & 1u; here += place == 0 || place == 1;
        }
        /* Team draws its computers anew on every way into the next page, the leavers' places with them. */
        const int wanted = std::min(r.computers + (page == kTeam ? left : 0), 4 - here - (page == kTeam ? 0 : left));
        put(kComputers, (uint32_t)std::max(wanted, 0));
        if (page == kTeam) { if (wanted > 0) put(kDrawTeams, 1); put(kSelectNext, kTeams); }
        else put(kSelectNext, !r.arena_by_lot ? kArenas : wanted > 0 ? kDraw : kGo);
        if (r.arena_by_lot) put(kArena, arena_by_lot());
        if (r.mode == TK_MATCH_TRADITIONAL && s(kCursor) == 4) put(kModeWord, 4);
    } else if (page == kTeams || page == kArenas || page == kArenaSure || page == kDraw) {
        alone(0);
        if (page == kTeams && r.arena_by_lot) { put(kTeamsNext, kGo); put(kArena, arena_by_lot()); }
        if (r.mode == TK_MATCH_TRADITIONAL) put(kModeWord, 4);
    }
    return 0;
}
/* 0x801A429C and 0x801A43D4: Versus and Team are entered, and whoever presses CROSS in this picture has joined. */
int on_join(CPUState *) {
    if (!tk_match_active()) return 0;
    const uint32_t playing = rules().seats & w(kPads);
    for (uint32_t i = 0; i < 4; ++i) { const uint32_t a = kPressed + 4 * i; put(a, playing >> i & 1u ? w(a) | kCross : w(a) & ~kCross); }
    return 0;
}
/* 0x801A28E8: the menu program looks for what the fight has left behind. On a console that has just
 * been switched on there is nothing; with this it goes to its title page without warnings and films. */
int on_block(CPUState *) {
    if (!tk_match_active() || w(kBlock) == kMagic) return 0;
    const TkMatchRules &r = rules(); uint8_t b[0x180] = {};
    const auto at = [&](uint32_t o, uint32_t v, int n = 4) { for (int i = 0; i < n; ++i) b[o + (uint32_t)i] = (uint8_t)(v >> 8 * i); };
    at(0x00, kMagic); at(0x08, 0x12345678); at(0x10, 1); at(0x14, 1); at(0x18, r.difficulty); at(0x1C, 0x7FF, 2); at(0x20, 0x7FF, 2); at(0x22, 0x7FF, 2);
    at(0x38, 5); at(0x40, 1); at(0x44, 115); at(0x48, 160); at(0x4C, 0x1000); at(0x54, 8); at(0x58, 0x1E0);
    for (uint32_t i = 0; i < 4; ++i) {
        at(0x68 + 4 * i, 0xFFFFFFFFu); at(0x78 + 4 * i, i); at(0xA8 + 4 * i, 1);
        static const uint16_t own[6] = {0x10, 0x80, 0x20, 0x40, 1, 4}; for (uint32_t k = 0; k < 6; ++k) at(0xCE + 12 * i + 2 * k, own[k], 2);
    }
    at(0xC0, r.rounds, 2); at(0xC2, r.kills, 2); at(0xC4, r.blood, 2); at(0xCA, r.power, 2);
    const auto word = [&](uint32_t o) { return (uint32_t)b[o] | (uint32_t)b[o + 1] << 8 | (uint32_t)b[o + 2] << 16 | (uint32_t)b[o + 3] << 24; };
    uint32_t sum = 0; for (uint32_t o = 0; o < sizeof b; o += 4) { const uint32_t v = word(o); sum = (sum ^ v) + v; }
    at(4, sum); for (uint32_t o = 0; o < sizeof b; o += 4) put(kBlock + o, word(o));
    return 0;
}

/* ---- the fight program */
void to_computer(uint32_t k) { put(kFighter + k * kStride + kHuman, 0); put(kFighter + k * kStride + kButtons, 0); }

/* 0x80020CB4 (fighter, why): the box of the pause, or "controller unplugged" (why 2). It would stop
 * the fight for everybody. Its four callers do not look at the result. */
int on_pause(CPUState *cpu) {
    if (!tk_match_active()) return 0;
    if (cpu->gpr[5] == 2u && cpu->gpr[4] < 4u) to_computer(cpu->gpr[4]);
    return 1;
}
/* 0x8001E844: "Rematch?" listens to every person's controller, and the last buttons of one that is gone stay. */
int on_question(CPUState *) {
    if (!tk_match_active()) return 0;
    const uint32_t pads = w(kFightPads);
    for (uint32_t k = 0; k < 4; ++k) if (w(kFighter + k * kStride + kHuman) == 1u) { const uint32_t seat = w(kSeat + 4 * k); if (seat < 4 && !(pads >> seat & 1u)) to_computer(k); }
    return 0;
}

/* ---- vibration: the game sends nothing to a controller that calls itself digital, and ours do until
 * somebody asks for the sticks; in a match all do. What it wanted is felt by the players who sit here;
 * the game does not notice. */
struct Shake { int small = 0, large = 0, left = 0; uint32_t felt[8] = {}; int at = 0; } g_shake[4];
uint32_t tick_now() {
#ifndef THRILL_KILL_TESTING
    return psx_netplay_sim_tick();
#else
    return 0;
#endif
}
int local_seat() {
#ifndef THRILL_KILL_TESTING
    return psx_netplay_local_port();
#else
    return 0;
#endif
}
bool again() {
#ifndef THRILL_KILL_TESTING
    return psx_netplay_is_resimulating() != 0;
#else
    return false;
#endif
}
/* 0x80065DC8 (seat, small, large, pictures); below zero: as it was. */
int on_shake(CPUState *cpu) {
    const uint32_t seat = cpu->gpr[4]; if (seat > 3) return 0;
    Shake &g = g_shake[seat];
    if (tk_match_active()) {
        if ((int)seat != local_seat()) return 0;
        /* A tick that is played again has been felt. One that turns out otherwise is felt late. */
        uint32_t t = tick_now() + 1; for (int i = 5; i < 8; ++i) t = (t ^ cpu->gpr[i]) * 16777619u; if (std::find(std::begin(g.felt), std::end(g.felt), t) != std::end(g.felt)) return 0;
        g.felt[g.at++ & 7] = t;
    } else if (!(w(kMayShake) >> seat & 1u) || w(kCanShake) >> seat & 1u) return 0;      /* switched off by the player, or the game does it itself */
    const int small = (int32_t)cpu->gpr[5], large = (int32_t)cpu->gpr[6];
    if (small >= 0) g.small = small & 255;
    if (large >= 0) g.large = s(kWeak) >= 3 && !w(kNoLarge) ? 1 : large & 255;
    g.left = std::clamp((int)(int16_t)cpu->gpr[7], 0, 180) + 1;
    return 0;
}
/* 0x80065E84, once a picture of the fight: the game counts its own vibrations down. */
int on_picture(CPUState *) {
    if (again()) return 0;                                             /* that time has passed already */
    for (uint32_t i = 0; i < 4; ++i) {
        Shake &g = g_shake[i]; if (!g.left) continue;
        if (!--g.left) g.small = g.large = 0;
        (void)psx_mod_set_host_rumble(i, (uint32_t)g.small, (uint32_t)g.large);
    }
    return 0;
}
void on_session() { for (Shake &g : g_shake) g = {}; g_start_held = true; }            /* held through the change: no press */

const Hook kHooks[] = {
    {0x801A28E8, "tk.match.block",    on_block,    {0x27BDFFC8, 0x00003821, 0x3C0A1F80, 0xAFBF0030}},
    {0x801AC678, "tk.match.menu",     on_menu,     {0x8F820024, 0x27BDFFD0, 0xAFB40020, 0x0000A021}},
    {0x801A429C, "tk.match.versus",   on_join,     {0x27BDFFE8, 0x240C0064, 0x240B0004, 0x3C02801D}},
    {0x801A43D4, "tk.match.team",     on_join,     {0x27BDFFE8, 0x240D0064, 0x240C0004, 0x3C02801D}},
    {0x80020CB4, "tk.match.pause",    on_pause,    {0x27BDFFA0, 0xAFB40048, 0x0080A021, 0xAFB70054}},
    {0x8001E844, "tk.match.question", on_question, {0x27BDFFA8, 0xAFB7004C, 0x2417FFFF, 0x02E04021}},
    {0x80065DC8, "tk.match.shake",    on_shake,    {0x8F820B48, 0x00000000, 0x00821007, 0x30420001}},
    {0x80065E84, "tk.match.picture",  on_picture,  {0x27BDFFE0, 0xAFB10014, 0x00008821, 0x3C02800E}},
};
/* Which of the two programs is in memory. */
bool runs(int hook) { for (uint32_t i = 0; i < 4; ++i) if (w(kHooks[hook].at + 4 * i) != kHooks[hook].guard[i]) return false; return true; }
bool menu_runs() { return runs(1); }
bool fight_runs() { return runs(4); }
} // namespace

extern "C" {
TkMatchRules tk_match_rules_default(int n) {
    TkMatchRules r{}; r.mode = TK_MATCH_VERSUS; r.seats = (uint8_t)((1u << std::clamp(n, 2, 4)) - 1u); r.rounds = 3; r.kills = r.blood = 1; r.power = 2; r.difficulty = 1; return r;
}
const char *tk_match_rules_wrong(const TkMatchRules *r) {
    if (!r) return "There are no rules.";
    const int n = people(r->seats), all = n + r->computers; Pad p;
    if (r->mode > TK_MATCH_TRADITIONAL) return "This version does not know this kind of match.";
    if (r->seats > 15 || !(r->seats & 1) || n < 2) return "A match needs two players or more.";
    if (r->computers > 3 || all > 4) return "There is room for four fighters.";
    if (r->mode == TK_MATCH_TRADITIONAL && all != 2) return "Traditional is for two fighters.";
    if (r->rounds > 9 || !(r->rounds & 1)) return "The number of rounds is not possible.";
    if (r->arena_by_lot > 1 || r->kills > 1 || r->blood > 1 || r->power < 1 || r->power > 3 || r->difficulty > 3) return "One of the settings is not possible.";
    for (const uint32_t v : r->pad) if (v && !unpack(v, &p)) return "A player's controls are not possible.";
    return nullptr;
}
/* version, mode, seats, computers, rounds, bits (lot 1, kill moves 2, blood 4), power, difficulty, 0, 0, four layouts */
static constexpr uint8_t kVersion = 1;
size_t tk_match_rules_write(const TkMatchRules *r, uint8_t out[TK_MATCH_RULES_BYTES]) {
    if (tk_match_rules_wrong(r)) return 0;
    const uint8_t head[10] = {kVersion, r->mode, r->seats, r->computers, r->rounds, (uint8_t)(r->arena_by_lot | r->kills << 1 | r->blood << 2), r->power, r->difficulty, 0, 0};
    std::memcpy(out, head, sizeof head);
    for (int i = 0; i < 16; ++i) out[10 + i] = (uint8_t)(r->pad[i / 4] >> 8 * (i % 4));
    return TK_MATCH_RULES_BYTES;
}
bool tk_match_rules_read(TkMatchRules *r, const void *wire, size_t bytes) {
    const uint8_t *b = static_cast<const uint8_t *>(wire);
    if (!r || !b || bytes != TK_MATCH_RULES_BYTES || b[0] != kVersion || b[5] > 7 || b[8] || b[9]) return false;
    TkMatchRules q{}; q.mode = b[1]; q.seats = b[2]; q.computers = b[3]; q.rounds = b[4]; q.arena_by_lot = b[5] & 1; q.kills = b[5] >> 1 & 1; q.blood = b[5] >> 2 & 1; q.power = b[6]; q.difficulty = b[7];
    for (int i = 0; i < 16; ++i) q.pad[i / 4] |= (uint32_t)b[10 + i] << 8 * (i % 4);
    if (tk_match_rules_wrong(&q)) return false;
    *r = q; return true;
}
bool tk_match_rules_set(const TkMatchRules *r) {
    if (tk_match_active() || tk_match_rules_wrong(r)) return false;
    g_rules = *r; g_set = true; return true;
}

bool tk_match_can_start_here(void) {
    return !tk_match_active() && menu_runs() && s(kPage) == kTitle && w(kMayConfirm) == 1 && !w(kForced) && !w(kBusy) && !w(kLaunch) && s(kWipe) < -0x9F && s(kCardPage) == -1;
}
uint32_t tk_match_pad_here(void) {
    const bool menu = menu_runs(); if (!menu && !(fight_runs() && w(kStands) == 1)) return 0;
    Pad p; p.kind = w(menu ? kLayout : kFightLayout); if (p.kind > 4) return 0;
    for (uint32_t i = 0; i < 6; ++i) p.own[i] = r16((menu ? kOwnLayout : kFightOwn) + 2 * i);
    return pack(p);
}
bool tk_match_loading_ready(char *why, size_t cap) {
    if (why && cap) why[0] = 0;
    if (tk_fast_load_pack_complete()) return true;
    if (why && cap) std::snprintf(why, cap, "The files of the game could not be read from the disc image.");
    return false;
}

void tk_match_rules_on_start(void (*fn)(void)) { g_on_start = fn; }

void tk_match_seats(TkMatchSeats *o) {
    TkMatchSeats q{}; std::fill(std::begin(q.seat), std::end(q.seat), (int8_t)-1);
    if (o && fight_runs() && w(kStands) == 1) {
        q.fight = true; const uint32_t has = tk_match_active() ? rules().seats : 0;
        for (uint32_t k = 0; k < 4; ++k) {
            const uint32_t f = kFighter + k * kStride, seat = w(kSeat + 4 * k); if (r16(f + kWho) > 10 || seat > 3) continue;
            const bool person = w(f + kHuman) == 1; q.seat[k] = person || has >> seat & 1u ? (int8_t)seat : (int8_t)-2;
            if (!person && has >> seat & 1u) q.left[seat] = true;
        }
    }
    if (o) *o = q;
}
} // extern "C"

/* The local player's controller in a match, 0 = pressed: as it is held, and what our own pages have left of it. */
uint16_t psx_title_match_pad(uint16_t held, uint16_t rest) {
    constexpr uint16_t start = 1u << 3; const bool now = !(held & start), fresh = now && !g_start_held; g_start_held = now;
    if (fresh && !(rest & start) && g_on_start) g_on_start();
    return rest | start;
}

#ifdef THRILL_KILL_TESTING
extern "C" void tk_match_rules_reset_for_test(void) { g_rules = {}; g_set = false; for (Shake &g : g_shake) g = {}; g_start_held = false; g_on_start = nullptr; }
extern "C" int tk_match_rules_hook_for_test(uint32_t a, CPUState *cpu) { for (const Hook &h : kHooks) if (h.at == a) return h.fn(cpu); on_session(); return -1; }
#else
/* mod_cmd name=tk_rules args="state | set HEX | mode N people N [computers N] [rounds N] [lot] | start here?" for tests */
static int command(const char *arg, char *reply, int cap) {
    const char *a = arg ? arg : ""; const char *said = ""; int m = 0, n = 2, c = 0, rounds = 3, lot = 0;
    if (std::sscanf(a, "set %d %d %d %d %d", &m, &n, &c, &rounds, &lot) >= 2) {
        TkMatchRules r = tk_match_rules_default(n); r.mode = (uint8_t)m; r.computers = (uint8_t)c; r.rounds = (uint8_t)rounds; r.arena_by_lot = (uint8_t)lot;
        uint8_t wire[TK_MATCH_RULES_BYTES]; if (const char *e = tk_match_rules_wrong(&r)) said = e; else if (!tk_match_rules_write(&r, wire) || !tk_match_rules_read(&r, wire, sizeof wire) || !tk_match_rules_set(&r)) said = "refused";
    }
    char why[96] = ""; const bool ready = std::strcmp(a, "ready") == 0 ? tk_match_loading_ready(why, sizeof why) : false;
    TkMatchSeats q; tk_match_seats(&q); const TkMatchRules &r = rules();
    return std::snprintf(reply, (size_t)std::max(cap, 0), "{\"set\":%d,\"said\":\"%s%s\",\"mode\":%d,\"seats\":%d,\"computers\":%d,\"rounds\":%d,\"lot\":%d,\"here\":%d,\"ready\":%d,\"pad\":\"%08x\",\"fight\":%d,\"seat\":[%d,%d,%d,%d],\"left\":[%d,%d,%d,%d]}",
        g_set, said, why, r.mode, r.seats, r.computers, r.rounds, r.arena_by_lot, tk_match_can_start_here(), ready, (unsigned)tk_match_pad_here(), q.fight, q.seat[0], q.seat[1], q.seat[2], q.seat[3], q.left[0], q.left[1], q.left[2], q.left[3]);
}
PSX_MOD_CONSTRUCTOR(tk_register_match_rules) {
    for (const Hook &h : kHooks) (void)func_override_add_guarded(h.id, h.at, h.fn, h.guard, 4, h.fn == on_pause ? 0 : FO_CREDIT_SELF);
    func_override_install();
    (void)psx_mod_register_session_reset_plugin("thrillkill.match-rules", on_session);
    (void)psx_mod_register_command("tk_rules", command);
}
#endif
