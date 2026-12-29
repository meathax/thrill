#include "tk_online_render.h"

#include <algorithm>

#include "../input/tk_input_router.h"
#include "../input/tk_prompt_layer.h"
#include "tk_online_pages.h"

namespace tkonline {
namespace {
using namespace tkkit;
namespace pg = tkpages;

struct State { pg::Motion m; int page = -1; double pressed = -1e9, pushed = -1e9; } g_s;

Hint button(unsigned bits, std::string what) { char l[TK_PROMPT_LABEL] = ""; Hint h; h.cell = tk_prompt_layer_pad(-1, bits, l); h.label = l; h.what = std::move(what); return h; }
Hint choose() { return button(TK_PS1_BIT_UP | TK_PS1_BIT_DOWN, "Choose"); }
Hint cross(std::string what) { return button(TK_PS1_BIT_CROSS, std::move(what)); }
Hint back(std::string what = "Back") { return button(TK_PS1_BIT_CIRCLE, std::move(what)); }
Hint square(std::string what) { return button(TK_PS1_BIT_SQUARE, std::move(what)); }
/* Where letters are typed the game's keys are letters too: a keyboard has Enter, Backspace and Esc there. */
Hint host(int b, std::string what) { char l[TK_PROMPT_LABEL] = ""; Hint h; h.cell = tk_prompt_layer_host(b, l); h.label = l; h.what = std::move(what); return h; }
bool on_keys() { char enter[TK_PROMPT_LABEL] = "", key[TK_PROMPT_KEY_NAME] = ""; const int c = tk_prompt_layer_host(TK_PROMPT_ACCEPT, enter); return c >= 0 ? c == (int)tk_prompt_glyph_for_scancode(40) : std::string(enter) == tk_prompt_key_name(40, key); }
Hint cap(const char *key, std::string what) { Hint h; h.label = key; h.what = std::move(what); return h; }

void hub(Kit &k, const View &v, float dt) {
    pg::List p; p.title = "Multiplayer"; p.sel = v.sel; p.hints = {choose(), cross("Confirm"), back()};
    pg::Row host, join, name; host.text = "Host a Game"; host.sub = "Open a room for two to four players"; join.text = "Join a Game"; join.sub = "With a friend's code, or on your own network"; name.text = "Your Name"; name.sub = v.name.empty() ? "Tell the others who you are" : v.name;
    p.rows = {host, join, name}; pg::list(k, g_s.m, p, dt);
}
void typing(Kit &k, const View &v, float dt) {
    const bool name = v.page == Page::Name; pg::Typing p; p.keys = board(v.page); p.columns = columns(v.page); p.board = v.board; p.key = v.board ? v.sel : 0; p.sel = v.board ? -1 : v.sel; p.hints = {choose(), cross(v.board ? "Type" : "Join"), square("Erase"), back()};
    if (on_keys()) p.hints = {choose(), host(TK_PROMPT_ACCEPT, name ? "Done" : v.page == Page::Reply ? "Connect" : "Join"), cap("BKSP", "Erase"), host(TK_PROMPT_BACK, "Back")};
    if (name) { p.title = "Your Name"; p.head = "Who Are You?"; p.about = "The others see this name"; p.text = v.name; p.length = kNameLetters; p.group = 0; }
    else if (v.page == Page::Reply) {
        p.title = "Connect to Friend"; p.head = "Reply Code"; p.text = v.code; p.length = kFullCode; p.group = 4; p.wrong = v.wrong;
        p.about = "Enter the reply your friend sees while joining, or paste it here.";
    }
    else {
        p.title = "Join a Game"; p.head = "Room Code"; p.about = v.code.size() == (size_t)kCodeLetters ? "Press Join for a local or server room, or keep typing." : "Enter or paste the code. Internet invites may use Google STUN."; p.text = v.code; p.length = cells(v.code); p.group = p.length == kFullCode ? 4 : p.length / 2; p.wrong = v.wrong; p.list = true; p.searching = true; p.list_head = "On Your Network"; p.none = "No games found on your network yet.";
        for (const Found &f : v.found) p.found.push_back({f.name, f.what, f.players, f.places, f.ping, f.open});
    }
    pg::typing(k, g_s.m, p, dt);
}
std::string status(const Room &r, bool &good) {
    int here = 0, waiting = 0; std::string coming; good = false; if (!r.news.empty()) return r.news; for (const Player &p : r.players) { if (p.state == Player::None) continue; ++here; waiting += p.state == Player::Waiting; if (p.state == Player::Coming) coming = p.name.empty() ? "Somebody" : p.name; if (!p.trouble.empty()) return (p.name.empty() ? std::string("A player") : p.name) + ": " + p.trouble; }
    if (!coming.empty()) return coming + " is joining";
    if (here < 2) return "Waiting for others to join";
    if (waiting) return "Waiting for everybody to be ready";
    if (!r.hold.empty()) return r.hold;
    good = true; return r.host ? "Everybody is ready" : "The host starts the fight";
}
/* Everybody is there and ready, and nothing else is in the way. */
bool startable(const Room &r) { int here = 0; for (const Player &p : r.players) { if (p.state != Player::None) ++here; if (p.state == Player::Coming || p.state == Player::Waiting) return false; } return here >= 2 && r.hold.empty(); }
void room(Kit &k, const View &v, float dt) {
    const Room &r = v.room; pg::Room p; p.title = "Multiplayer"; p.code = r.code; p.about = !r.code.empty() && k.now() - v.copied_at < 2 ? "Code copied" :
        !r.reach.empty() ? r.reach : r.code.empty() ? "Opening a room" : "Friends choose Join a Game and type this code";
    for (size_t i = 0; i < p.seats.size(); ++i) {
        const Player &q = r.players[i]; pg::Seat &s = p.seats[i]; s.name = q.state == Player::None ? "" : q.name; s.note = q.you ? "You" : q.host ? "Host" : ""; s.ping = q.you ? -1 : q.ping;
        s.state = q.state == Player::None ? pg::Seat::Open : q.state == Player::Coming ? pg::Seat::Coming : q.state == Player::Ready ? pg::Seat::Ready : pg::Seat::Choosing;
    }
    p.sel = v.sel; p.status = status(r, p.good); bool ready = false; for (const Player &q : r.players) if (q.you) ready = q.state == Player::Ready;
    if (r.host) {
        pg::Row mode, start; mode.text = "Game Mode"; mode.value = r.modes.empty() ? "" : r.modes[(size_t)std::clamp(r.mode, 0, (int)r.modes.size() - 1)]; mode.left = r.mode > 0; mode.right = r.mode + 1 < (int)r.modes.size(); start.text = "Start the Fight"; start.enabled = startable(r); p.rows = {mode, start};
        if (r.phase == Phase::Room && r.open_to != Reach::Server) {
            pg::Row out; out.text = "Friends from Outside";
            out.value = r.open_to == Reach::Asking ? "Connecting..." : r.open_to == Reach::Way ? "Port Mapped" : r.open_to == Reach::Direct ? "Direct Invite" : "Off";
            out.left = r.open_to != Reach::Own; out.right = r.open_to == Reach::Own; p.rows.push_back(out);
            if (v.sel == kReach && r.open_to == Reach::Own && r.reach.rfind("Local room", 0) == 0 && k.now() - v.copied_at >= 2)
                p.about = "Create an internet code. Uses Google STUN if needed.";
            if (has_reply(r)) { pg::Row reply; reply.text = "Enter Reply Code"; p.rows.push_back(reply); }
        }
        p.hints = {choose(), cross("Confirm"), square("Copy Code"), back("Close Room")};
    } else {
        pg::Row mode, q; mode.text = "Game Mode"; mode.value = r.modes.empty() ? "" : r.modes[(size_t)std::clamp(r.mode, 0, (int)r.modes.size() - 1)]; mode.enabled = mode.left = mode.right = false; q.text = ready ? "Ready" : "Not Ready"; p.rows = {mode, q}; p.sel = 1;
        if (r.code.empty() || k.now() - v.copied_at >= 2) p.about = "The host chooses what is played";
        p.hints = {cross(ready ? "Wait for Me" : "I Am Ready")};
        if (!r.code.empty()) p.hints.push_back(square("Copy Code"));
        p.hints.push_back(back("Leave"));
    }
    pg::room(k, g_s.m, p, dt);
}
void match(Kit &k, const View &v, float dt) {
    const Room &r = v.room; pg::Room p; p.title = "Multiplayer"; p.match = true; p.code = "The Match Goes On"; p.about = "Nobody can stop the others. Your fighter stands still while you are here";
    for (size_t i = 0; i < p.seats.size(); ++i) { const Player &q = r.players[i]; pg::Seat &s = p.seats[i]; s.name = q.name; s.note = q.you ? "You" : q.host ? "Host" : q.trouble; s.ping = q.you ? -1 : q.ping; s.state = q.state == Player::None ? pg::Seat::Open : pg::Seat::Playing; if (q.state == Player::None && s.name.empty()) s.name = "Nobody"; }
    pg::Row on, room, out; on.text = "Keep Playing"; room.text = "Everybody Back to the Room"; out.text = "Leave Online Game"; p.rows = {on}; if (r.host) p.rows.push_back(room); p.rows.push_back(out);
    p.sel = v.sel; p.hints = {choose(), cross("Confirm"), back("Keep Playing")}; pg::room(k, g_s.m, p, dt);
}
void question(Kit &k, const View &v, float dt) {
    const Room &r = v.room; pg::Dialog p; p.title = "Multiplayer";
    if (v.page == Page::Busy && r.reply.size() == kFullCode) {
        const auto &code = r.reply;
        p.title = k.now() - v.copied_at < 2 ? "Reply Code Copied" : "Send This Code to the Host";
        p.text = code.substr(0, 4) + " - " + code.substr(4, 4) + " - " + code.substr(8);
        p.busy = true; p.hints = {square("Copy Reply"), back("Cancel")};
    } else if (v.page == Page::Busy) { p.text = r.doing.empty() ? "One moment" : r.doing; p.busy = r.progress < 0; p.progress = r.progress; if (r.phase != Phase::Starting || r.stuck) p.hints = {back(r.stuck ? "Give Up" : "Cancel")}; }
    else if (v.page == Page::Notice) { p.text = r.trouble + (r.advice.empty() ? "" : " " + r.advice); p.choices = {"Continue"}; p.sel = 0; p.hints = {cross("Confirm")}; }
    else { p.text = r.host ? "Close the room? The others have to leave with you." : "Leave the room?"; p.choices = {r.host ? "Close It" : "Leave", "Stay"}; p.sel = v.sel; p.hints = {choose(), cross("Confirm"), back()}; }
    pg::dialog(k, g_s.m, p, dt);
}
} // namespace

void paint_forget() { g_s = {}; }
void paint(Kit &k, const View &v, float dt, float in, bool backdrop) {
    if (in <= .003f) { g_s.page = -1; return; }
    if (backdrop) { Glass g; g.blur = 3; g.keep = .34f; g.tint = hex(0x0A0808); g.rim = 0; g.alpha = in; k.glass({-40, -40, k.W() + 80, Kit::H() + 80}, g); }
    if ((int)v.page != g_s.page) { g_s.m = {}; g_s.page = (int)v.page; g_s.pressed = v.pressed_at; g_s.pushed = v.pushed_at; }
    if (v.pressed_at != g_s.pressed) { g_s.pressed = v.pressed_at; g_s.m.pressed(k.now()); } if (v.pushed_at != g_s.pushed) { g_s.pushed = v.pushed_at; g_s.m.pushed(k.now(), (float)v.push); }
    k.push(0, (1 - ease(in)) * -60, 1, 0, 0, std::min(1.f, in * 1.4f));
    switch (v.page) { case Page::Hub: hub(k, v, dt); break; case Page::Name: case Page::Join: case Page::Reply: typing(k, v, dt); break; case Page::Room: room(k, v, dt); break; case Page::Match: match(k, v, dt); break; default: question(k, v, dt); }
    k.pop();
}
} // namespace tkonline
