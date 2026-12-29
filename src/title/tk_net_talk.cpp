/* tk_net_talk.cpp - see tk_net_talk.h */
#include "tk_net_talk.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace tknet {
namespace {
constexpr const char *kLetters = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";         /* tkonline::kAlphabet */
constexpr int kLayout = 1;                                                    /* of pack() */

std::string letters(uint64_t v, int n) { std::string s((size_t)n, 'A'); for (int i = n; i-- > 0; v >>= 5) s[(size_t)i] = kLetters[v & 31]; return s; }
bool number(const std::string &s, uint64_t *v) { uint64_t n = 0; for (const char c : s) { const char *p = c ? std::strchr(kLetters, c) : nullptr; if (!p) return false; n = n << 5 | (uint64_t)(p - kLetters); } *v = n; return true; }
/* One wrong letter, or two that changed places, are found seven times out of eight. */
uint32_t check(uint64_t v) { uint32_t h = 5; for (int i = 0; i < 8; ++i, v >>= 5) h = h * 11 + (uint32_t)(v & 31) * (uint32_t)(2 * i + 3); return (h ^ h >> 3 ^ h >> 7) & 7u; }
}

std::string room_code(uint32_t random) { return letters(random & 0x3FFFFFFFu, 6); }
std::string address_code(uint32_t ip, int port) {
    if (port < kFirstPort || port >= kFirstPort + kPorts) return "";
    const uint64_t v = (uint64_t)ip << 5 | (uint64_t)(port - kFirstPort); return letters(v << 3 | check(v), 8);
}
bool read_address_code(const std::string &code, uint32_t *ip, int *port) {
    uint64_t v = 0; if (code.size() != 8 || !number(code, &v) || check(v >> 3) != (v & 7)) return false;
    *ip = (uint32_t)(v >> 8); *port = kFirstPort + (int)(v >> 3 & 31); return true;
}
/* Check typing mistakes, including sending a reply to the wrong room. */
static uint32_t check_route(uint64_t route, const std::string &invite) {
    uint32_t h = 1;
    for (char c : invite) h = h * 33 + (unsigned char)c;
    for (int i = 0; i < 6; ++i, route >>= 8) h = h * 33 + (unsigned)(route & 255);
    return h ^ (h >> 12) ^ (h >> 24);
}
std::string invite_code(uint32_t ip, int port) {
    if (port < 1024 || port > 65535) return "";
    const auto short_code = address_code(ip, port);
    if (!short_code.empty() && short_code[0] != 'A') return short_code;
    const uint64_t route = (uint64_t)ip << 16 | (unsigned)port;
    return "A" + letters(route << 7 | (check_route(route, "") & 127), 11);
}
bool read_invite(const std::string &code, uint32_t *ip, int *port) {
    if (code.size() == 8) return code[0] != 'A' && read_address_code(code, ip, port);
    uint64_t v;
    if (code.size() != 12 || code[0] != 'A' || !number(code, &v)) return false;
    *ip = (uint32_t)(v >> 23); *port = (int)(v >> 7 & 65535);
    return invite_code(*ip, *port) == code;
}
std::string reply_code(const std::string &invite, uint32_t ip, int port) {
    if (invite.empty() || port < 1024 || port > 65535) return "";
    const uint64_t route = (uint64_t)ip << 16 | (unsigned)port;
    return letters(route << 12 | (check_route(route, invite) & 4095), 12);
}
bool read_reply(const std::string &invite, const std::string &reply, uint32_t *ip, int *port) {
    uint64_t v;
    if (reply.size() != 12 || !number(reply, &v)) return false;
    *ip = (uint32_t)(v >> 28); *port = (int)(v >> 12 & 65535);
    return reply_code(invite, *ip, *port) == reply;
}
bool read_endpoint(const std::string &s, uint32_t *ip, int *port) {
    unsigned a, b, c, d, p; char rest; if (std::sscanf(s.c_str(), "%3u.%3u.%3u.%3u:%5u%c", &a, &b, &c, &d, &p, &rest) != 5 || a > 255 || b > 255 || c > 255 || d > 255 || !p || p > 65535) return false;
    *ip = a << 24 | b << 16 | c << 8 | d; *port = (int)p; return true;
}
std::string endpoint(uint32_t ip, int port) { char s[32]; std::snprintf(s, sizeof s, "%u.%u.%u.%u:%d", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255, port); return s; }
bool is_public(uint32_t ip) {
    static const struct { uint32_t net; int bits; } own[] = {{0x00000000, 8}, {0x0A000000, 8}, {0x64400000, 10}, {0x7F000000, 8}, {0xA9FE0000, 16}, {0xAC100000, 12}, {0xC0000000, 24}, {0xC0A80000, 16}, {0xC6120000, 15}, {0xE0000000, 3}};
    for (const auto &o : own) if ((ip ^ o.net) >> (32 - o.bits) == 0) return false;
    return true;
}
std::string router_trouble(const std::string &how, const std::string &text, int port) {
    uint32_t ip = 0; int p = 0;
    if (how != "upnp" && how != "nat-pmp" && how != "env") return "No automatic port mapping.";
    if (!read_endpoint(text, &ip, &p)) return "Your router gave no address.";
    if (!is_public(ip) && !(how == "env" && ip >> 24 == 127)) return "The router or provider uses a private address.";
    if (p < 1024 || port < kFirstPort || port >= kFirstPort + kPorts) return "The router returned an unusable port.";
    return "";
}

/* ---- what is played */
Deal default_deal() { Deal d; d.rules = tk_match_rules_default(2); d.rules.seats = 0; return d; }
bool same_kind(const Deal &a, const Deal &b) { return a.rules.mode == b.rules.mode && a.fill == b.fill; }
std::vector<Deal> deals(int people, const Deal &like) {
    const int n = std::clamp(people, 2, kPlaces); std::vector<Deal> o;
    const auto add = [&](int mode, bool fill) { Deal d = like; d.rules.mode = (uint8_t)mode; d.fill = fill; o.push_back(d); };
    add(TK_MATCH_VERSUS, false); if (n < 4) add(TK_MATCH_VERSUS, true); add(TK_MATCH_TEAM, n < 4); if (n == 2) add(TK_MATCH_TRADITIONAL, false);
    return o;
}
Deal fit(const Deal &d, int people) {
    const auto all = deals(people, d); for (const Deal &o : all) if (same_kind(o, d)) return o;
    for (const Deal &o : all) if (o.rules.mode == d.rules.mode) return o;          /* Team keeps being Team when the last computer's place is taken */
    return all.front();
}
std::string words(const Deal &d, int people) {
    const std::string mode = d.rules.mode == TK_MATCH_TEAM ? "Team" : d.rules.mode == TK_MATCH_TRADITIONAL ? "Traditional" : "Versus"; const int n = kPlaces - people;
    if (!d.fill || n <= 0) return mode;
    return mode + (people < 2 ? " + Computers" : n == 1 ? " + 1 Computer" : " + " + std::to_string(n) + " Computers");
}
/* bits 0-1 mode, 2 fill, 3-5 rounds, 6 lot, 7 kill moves, 8 blood, 9-10 power, 11-12 difficulty, 27-30 this layout; all others 0 */
int pack(const Deal &d) {
    const TkMatchRules &r = d.rules;
    return r.mode | (int)d.fill << 2 | (r.rounds / 2) << 3 | r.arena_by_lot << 6 | r.kills << 7 | r.blood << 8 | r.power << 9 | r.difficulty << 11 | kLayout << 27;
}
bool unpack(int v, Deal *out) {
    if (v < 0 || v >> 27 != kLayout || (v >> 13 & 0x3FFF)) return false;
    Deal d; TkMatchRules &r = d.rules; r.mode = (uint8_t)(v & 3); d.fill = v >> 2 & 1; r.rounds = (uint8_t)((v >> 3 & 7) * 2 + 1); r.arena_by_lot = v >> 6 & 1; r.kills = v >> 7 & 1; r.blood = v >> 8 & 1; r.power = v >> 9 & 3; r.difficulty = v >> 11 & 3;
    if (r.mode > TK_MATCH_TRADITIONAL || r.rounds > 9 || !r.power) return false;
    *out = d; return true;
}

/* ---- the players */
std::string wire_name(const Member &m) {
    std::string n; for (const char c : m.name) if (c >= 32 && c < 127 && c != '|' && c != '"' && c != '\\' && n.size() < 12) n += c;
    if (n.empty()) n = "Player";
    return n + "|" + letters(m.pad, 7);
}
Member read_name(int slot, const std::string &wire) {
    Member m; m.slot = slot; const size_t a = wire.find('|'); uint64_t v = 0;
    for (const char c : wire.substr(0, a)) if (c >= 32 && c < 127 && m.name.size() < 12) m.name += c;
    if (m.name.empty()) m.name = "Player";
    if (a == std::string::npos) return m;
    if (const std::string p = wire.substr(a + 1); p.size() == 7 && number(p, &v) && v <= 0xFFFFFFFFu) m.pad = (uint32_t)v;
    return m;
}
std::vector<int> places(const std::vector<Member> &ms) {
    std::vector<int> place; for (const Member &m : ms) place.push_back((int)std::count_if(ms.begin(), ms.end(), [&](const Member &o) { return o.slot < m.slot; }));
    return place;
}
bool make_rules(const Deal &d, const std::vector<Member> &ms, TkMatchRules *out, std::string *why) {
    const int n = (int)ms.size(); const Deal f = fit(d, n); TkMatchRules r = f.rules; const auto p = places(ms); r.seats = 0; std::memset(r.pad, 0, sizeof r.pad);
    for (size_t i = 0; i < ms.size(); ++i) if (p[i] >= 0) { r.seats |= (uint8_t)(1u << p[i]); r.pad[p[i]] = ms[i].pad; }
    r.computers = f.fill ? (uint8_t)std::max(kPlaces - n, 0) : 0;
    /* Controls that cannot be are one player's own fault, not everybody's: he gets the game's. Everybody comes to the same. */
    TkMatchRules bare = r; std::memset(bare.pad, 0, sizeof bare.pad); const char *wrong = tk_match_rules_wrong(&bare);
    for (int i = 0; !wrong && i < kPlaces; ++i) { TkMatchRules one = bare; one.pad[i] = r.pad[i]; if (tk_match_rules_wrong(&one)) r.pad[i] = 0; }
    if (wrong && why) *why = wrong;
    *out = r; return !wrong;
}

/* ---- refusals */
Said lan_refusal(int code) {
    switch (code) {
    case -2:  return {"This room is full.", "Ask your friend whether somebody can leave."};
    case -3:  return {"There is no room with this code.", "Check the letters with your friend."};
    case -4:  return {"This room plays another version of the game.", "Everybody needs the same version."};
    case -5:  return {"They are playing already.", "Try again after the match."};
    case -6:  return {"The host does not answer.", "Ask your friend whether the room is still open."};
    case -10: return {"The host has removed you from the room.", ""};
    case -11: return {"The host has closed the room.", ""};
    default:  return {"The connection could not be made.", "Try again."};
    }
}
Said server_refusal(const std::string &w) {
    if (w == "full") return lan_refusal(-2);
    if (w == "gone" || w == "bad_password" || w == "need_password") return lan_refusal(-3);
    if (w == "version_mismatch" || w == "game_mismatch" || w == "disc_mismatch") return lan_refusal(-4);
    if (w == "started" || w == "in_progress") return lan_refusal(-5);
    if (w == "kicked") return lan_refusal(-10);
    if (w == "lobby_closed") return lan_refusal(-11);
    if (w == "no_server") return {"The game server does not answer.", "Try again in a moment."};
    if (w == "ice_not_connected") return {"The connection to another player broke.", "Try again."};
    return lan_refusal(-7);
}
} // namespace tknet
