#include "tk_online_layer.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "../input/tk_prompt_layer.h"
#include "../remaster/tk_kit_parts.h"
#include "../remaster/tk_online_pages.h"
#include "../remaster/tk_online_render.h"
#include "../title/tk_match_rules.h"
#include "mod_plugins.h"
#include "psx_capture.h"
#include "tk_front_live.h"
#include "tk_input_router.h"
#include "tk_menu_entry.h"
#include "tk_menu_provider.h"
#include "tk_menu_sound.h"
#include "tk_menu_view.h"
#include "psx_title_match.h"

namespace tkonline {
namespace {
constexpr double kIn = .26, kOut = .18;          /* the menu comes, and goes */
constexpr double kPatience = .35;                /* a wait that is shorter is not worth a word */

Net *g_net = nullptr; std::unique_ptr<Menu> g_menu; bool g_heard = false; double g_sampled = -1e9;       /* main thread */
struct Shown { std::shared_ptr<const View> view = std::make_shared<View>(); Match match; bool playing = false, hint = false; };
std::mutex g_mu; Shown g_shown;                  /* what the pictures are made from */

double clock() { return tk_menu_view_now(); }
Shown shown() { std::lock_guard<std::mutex> l(g_mu); return g_shown; }
float front(const View &v, double now) { const double t = now - v.since; return v.open ? (float)std::clamp(t / kIn, 0.0, 1.0) : v.since > 0 ? (float)std::clamp(1 - t / kOut, 0.0, 1.0) : 0.f; }

void hear(Sound s) {
    static const TkMenuSound id[] = {TK_MENU_SND_MOVE, TK_MENU_SND_MOVE, TK_MENU_SND_CHANGE, TK_MENU_SND_ACCEPT, TK_MENU_SND_BACK, TK_MENU_SND_REFUSE};
    const TkSettings *t = tk_menu_provider_settings(); if (s == Sound::None || !t || !t->audio.menu_sounds) return;
    if (!tk_menu_sound_is_open()) { (void)tk_menu_sound_open(t->audio.output_device_id); g_heard = true; }
    tk_menu_sound_gain(t->audio.mute ? 0.f : (float)t->audio.master_volume / 100.f); tk_menu_sound_play(id[(int)s]);
}
/* The line MULTIPLAYER belongs to this program's own title page. On the game's page (the original look, or no
 * picture for ours) SELECT, pressed alone and let go, opens the menu, and a hint in the corner says so. */
bool bare_title() { return g_menu && !g_menu->started() && !g_menu->is_open() && !tk_menu_provider_is_open() && !tk_front_forged() && !psx_capture_requested() && tk_match_can_start_here(); }
/* After anything that may have changed the menu. */
void settle(double now) {
    if (g_menu->is_open()) { if (g_menu->name().empty() && g_menu->view().page != Page::Name) g_menu->set_name(g_net->name()); else if (g_menu->view().page != Page::Name && g_menu->name() != g_net->name()) g_net->rename(g_menu->name()); }
    if (g_menu->paste()) if (char *s = SDL_GetClipboardText()) { g_menu->type(s, now); SDL_free(s); }
    if (const std::string s = g_menu->copy(); !s.empty()) (void)SDL_SetClipboardText(s.c_str());
    hear(g_menu->sound());
    if (g_heard) { if (!g_menu->is_open() && !tk_menu_provider_is_open()) { tk_menu_sound_close(); g_heard = false; } tk_menu_sound_tick(); }
    Shown s; s.view = std::make_shared<const View>(g_menu->view()); s.playing = g_menu->started(); if (s.playing) s.match = g_net->match();
    s.hint = bare_title();
    std::lock_guard<std::mutex> l(g_mu); g_shown = std::move(s);
}
bool typing() { const Page p = g_menu->view().page; return typing_page(p); }
bool ours(SDL_Scancode c) { switch (c) { case SDL_SCANCODE_UP: case SDL_SCANCODE_DOWN: case SDL_SCANCODE_LEFT: case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE: return true; default: return false; } }
/* The keyboard's own way into the menu is event(); what its keys mean in the game must not count twice. */
bool keyboard_held(bool any) {
    int n = 0; const bool *k = SDL_GetKeyboardState(&n); if (!k) return false;
    for (int i = 0; i < n; ++i) if (k[i] && (any || ours((SDL_Scancode)i))) return true;
    return false;
}

int command(const char *args, char *reply, int cap) {
    const std::string a = args ? args : ""; const double now = clock(); static const struct { const char *name; Key key; } keys[] = {{"up", Key::Up}, {"down", Key::Down}, {"left", Key::Left}, {"right", Key::Right}, {"accept", Key::Accept}, {"back", Key::Back}, {"erase", Key::Erase}, {"copy", Key::Copy}, {"done", Key::Done}};
    if (a == "kit") { const tkkit::Kit::Stand k = tkkit::kit().stand(); return std::snprintf(reply, (size_t)cap, "{\"ok\":true,\"phase\":%d,\"waiting\":%d,\"opened\":%u,\"begun\":%u,\"ended\":%u,\"quads\":%u,\"fbo\":%d,\"w\":%d,\"h\":%d}", k.phase, k.waiting, k.opened, k.begun, k.ended, k.quads, k.fbo, k.w, k.h); }
    if (!g_menu) return std::snprintf(reply, (size_t)cap, "{\"ok\":false,\"error\":\"no multiplayer in this build\"}");
    bool ok = a == "state"; if (a == "open") { open(); ok = true; } else if (a == "close") { g_menu->close(now); ok = true; } else if (a.rfind("type ", 0) == 0) { g_menu->type(a.substr(5), now); ok = true; } else for (const auto &k : keys) if (a == k.name) { g_menu->key(k.key, now); ok = true; }
    if (a != "state") settle(now); const Shown s = shown(); const View &v = *s.view; static const char *const page[] = {"hub", "name", "join", "room", "busy", "notice", "leave", "match", "reply"}, *const phase[] = {"idle", "opening", "joining", "room", "starting", "playing", "lost"}, *const state[] = {"none", "coming", "waiting", "ready"};
    std::string o; char b[256]; std::snprintf(b, sizeof b, "{\"ok\":%s,\"open\":%s,\"page\":\"%s\",\"sel\":%d,\"phase\":\"%s\",\"host\":%s,\"code\":\"%s\",\"typed\":\"%s\",\"mode\":%d,\"found\":%d,\"progress\":%.2f,\"players\":[", ok ? "true" : "false", v.open ? "true" : "false", page[(int)v.page], v.sel, phase[(int)v.room.phase], v.room.host ? "true" : "false", v.room.code.c_str(), v.code.c_str(), v.room.mode, (int)v.found.size(), v.room.progress); o = b;
    const auto clean = [](std::string t) { for (char &c : t) if (c == '"' || c == '\\' || (unsigned char)c < 32) c = '\''; return t; };
    for (size_t i = 0; i < v.room.players.size(); ++i) { const Player &p = v.room.players[i]; std::snprintf(b, sizeof b, "%s{\"state\":\"%s\",\"name\":\"%s\",\"ping\":%d,\"you\":%s,\"host\":%s,\"trouble\":\"%s\"}", i ? "," : "", state[(int)p.state], clean(p.name).c_str(), p.ping, p.you ? "true" : "false", p.host ? "true" : "false", clean(p.trouble).c_str()); o += b; }
    o += "],\"reply\":\"" + v.room.reply + "\",\"wrong\":\"" + clean(v.wrong) + "\",\"doing\":\"" + clean(v.room.doing) + "\",\"trouble\":\"" + clean(v.room.trouble) + "\",\"waiting\":\"" + clean(s.match.waiting) + "\",\"note\":\"" + clean(s.match.note) + "\",\"news\":\"" + clean(v.room.news) + "\",\"hold\":\"" + clean(v.room.hold) + "\",\"reach\":\"" + clean(v.room.reach) + "\",\"name\":\"" + clean(v.name) + "\",\"what\":\"" + clean(v.room.modes.empty() ? "" : v.room.modes[(size_t)std::clamp(v.room.mode, 0, (int)v.room.modes.size() - 1)]) + "\""; std::snprintf(b, sizeof b, ",\"ping\":%d,\"delay\":%d,\"back\":%d}", s.match.ping, s.match.delay, s.match.back); o += b;
    return std::snprintf(reply, (size_t)cap, "%s", o.c_str());
}
} // namespace

void use(Net *net) {
    if (g_menu || !net) return; g_net = net; g_menu = std::make_unique<Menu>(*net); (void)psx_mod_register_command("tk_online", command);
    static const TkMenuBelow below{event, tick, shows, [](void *k, double t) { draw(*static_cast<tkkit::Kit *>(k), t); }}; tk_menu_provider_set_below(&below);
    tkentry::offer(tkentry::Id::Multiplayer, open);
}
void open(int) { if (!g_menu) return; const double now = clock(); g_menu->open(now); settle(now); }
bool is_open() { return g_menu && g_menu->is_open(); }
void moved() { hear(Sound::Move); if (g_heard && !is_open() && !tk_menu_provider_is_open()) { tk_menu_sound_close(); g_heard = false; } }      /* it rings out by itself */

static void by_select(const uint16_t words[4]) {
    static uint16_t was = 0; static bool alone = false; uint16_t down = 0; for (int i = 0; i < 4; ++i) down = (uint16_t)(down | (uint16_t)~words[i]);
    if (!was && down) alone = down == TK_PS1_BIT_SELECT && bare_title(); else if (down & ~TK_PS1_BIT_SELECT) alone = false;
    const bool now = was && !down && alone; was = down; if (now && bare_title()) open(0);
}
bool pads(uint16_t words[4]) {
    g_sampled = clock(); if (!is_open()) by_select(words);
    if (!is_open()) return false;
    const double now = clock(); static const uint16_t none[4] = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF}; const bool covered = tk_menu_provider_is_open();
    g_menu->pads(covered || keyboard_held(typing()) ? none : words, now); settle(now);
    for (int i = 0; i < 4; ++i) words[i] = 0xFFFF;
    if (!psx_title_session_is_match() && std::fmod(now, 5.0) < .15) words[0] = (uint16_t)~TK_PS1_BIT_SELECT;        /* the title's demonstration starts after 1800 pictures without any button */
    return true;
}
/* While the game stands still for a player's buttons it does not ask for ours; the page must open and close all the same. */
void standing(double now) {
    static uint16_t was = 0; if (!g_menu->started() || now - g_sampled < .25) { was = 0xFFFF; return; }
    static const struct { SDL_GamepadButton b; int bit; } map[] = {{SDL_GAMEPAD_BUTTON_DPAD_UP, TK_PS1_BIT_UP}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, TK_PS1_BIT_DOWN}, {SDL_GAMEPAD_BUTTON_SOUTH, TK_PS1_BIT_CROSS}, {SDL_GAMEPAD_BUTTON_EAST, TK_PS1_BIT_CIRCLE}, {SDL_GAMEPAD_BUTTON_START, TK_PS1_BIT_START}};
    uint16_t down = 0; int n = 0; if (SDL_JoystickID *ids = SDL_GetGamepads(&n)) { for (int i = 0; i < n; ++i) if (SDL_Gamepad *g = SDL_GetGamepadFromID(ids[i])) for (const auto &m : map) if (SDL_GetGamepadButton(g, m.b)) down |= (uint16_t)m.bit; SDL_free(ids); }
    const uint16_t fresh = (uint16_t)(down & ~was); was = down; if (tk_menu_provider_is_open()) return;
    if (!is_open()) { if (fresh & TK_PS1_BIT_START) g_menu->open(now); return; }
    uint16_t w[4] = {(uint16_t)~down, 0xFFFF, 0xFFFF, 0xFFFF}; g_menu->pads(w, now);
}

bool event(const void *raw) {
    if (!g_menu || !raw || tk_menu_provider_is_open()) return false;
    const SDL_Event &e = *static_cast<const SDL_Event *>(raw); if (e.type != SDL_EVENT_KEY_DOWN) return false;
    if (!is_open()) { if (!g_menu->started() || clock() - g_sampled < .25 || e.key.repeat || (e.key.scancode != SDL_SCANCODE_RETURN && e.key.scancode != SDL_SCANCODE_ESCAPE)) return false; open(); return true; }
    const double now = clock(); const SDL_Keymod mod = e.key.mod; const bool ctrl = mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI), alt = mod & SDL_KMOD_ALT; if (alt) return false;
    const auto key = [&](Key k) { if (!e.key.repeat || k == Key::Up || k == Key::Down || k == Key::Left || k == Key::Right || k == Key::Erase) g_menu->key(k, now); settle(now); return true; };
    switch (e.key.scancode) {
    case SDL_SCANCODE_UP: return key(Key::Up); case SDL_SCANCODE_DOWN: return key(Key::Down); case SDL_SCANCODE_LEFT: return key(Key::Left); case SDL_SCANCODE_RIGHT: return key(Key::Right);
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return key(Key::Done); case SDL_SCANCODE_ESCAPE: return key(Key::Back); case SDL_SCANCODE_BACKSPACE: return key(typing() ? Key::Erase : Key::Back); default: break;
    }
    if (ctrl) { if (e.key.key == SDLK_C) return key(Key::Copy); if (e.key.key == SDLK_V) { if (char *s = SDL_GetClipboardText()) { g_menu->type(s, now); SDL_free(s); } settle(now); return true; } return false; }
    if (!typing()) return false;
    const SDL_Keycode c = SDL_GetKeyFromScancode(e.key.scancode, mod, false); if (c < 32 || c > 126) return false;
    g_menu->type(std::string(1, (char)c), now); settle(now); return true;
}
void tick() { if (!g_menu) return; g_net->tick(); const double now = clock(); standing(now); g_menu->tick(now); settle(now); }

float front() { const Shown s = shown(); return front(*s.view, clock()); }
bool shows() { const Shown s = shown(); return front(*s.view, clock()) > 0 || s.playing || s.hint; }

void draw(tkkit::Kit &k, double now) {
    static double last = 0; static float said = 0; const float dt = (float)std::clamp(now - last, 0.0, .1); last = now;
    const Shown s = shown(); const float in = front(*s.view, now);
    if (s.playing) {
        const Match &m = s.match; const bool slow = !m.waiting.empty() && m.waited > kPatience; static tkpages::Link l;
        if (slow) { l.text = "Waiting for " + m.waiting; l.sub = m.waited > 4 ? "Nothing has come for a while. The match ends if the connection is lost." : "The connection is slow. The match goes on by itself."; l.busy = true; l.bad = (float)std::clamp(m.waited / 8, .15, 1.0); }
        else if (!m.note.empty()) { l.text = m.note; l.sub.clear(); l.busy = false; l.bad = 0; }
        said += ((slow || !m.note.empty() ? 1.f : 0.f) - said) * (1 - std::exp(-dt * 12)); if (said > .01f) tkpages::link(k, l, said);
        const TkSettings *t = tk_menu_provider_settings(); if (t && t->system.show_fps_overlay) { tkpages::Meter r; r.ping = m.ping; r.back = m.back; r.delay = m.delay; tkpages::meter(k, r, 400, k.H() - 150); }      /* the fighters' plates hang along the top */
    } else said = 0;
    static float told = 0; told += ((s.hint ? 1.f : 0.f) - told) * (1 - std::exp(-dt * 8));
    if (told > .01f) {
        char l[TK_PROMPT_LABEL] = ""; tkkit::Hint h; h.cell = tk_prompt_layer_pad(-1, TK_PS1_BIT_SELECT, l); h.label = l; h.what = "Multiplayer";
        char o[TK_PROMPT_LABEL] = ""; tkkit::Hint pc; pc.cell = tk_prompt_layer_host(TK_PROMPT_OPEN_MENU, o); pc.label = o; pc.what = "PC Settings";
        tkkit::hints(k, k.W() - 60, k.H() - 90, {pc, h}, 64, tkkit::kRight, told);
    }
    paint(k, *s.view, dt, in);
}
} // namespace tkonline
