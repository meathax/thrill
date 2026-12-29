/* What the players' programs say to each other before a match, and what the room says to the player:
 * codes, the agreed rules as one number, what travels behind a name, who sits where, and a sentence
 * for every refusal. No sockets, no clock, no game: tests/test_net_room.cpp.
 */
#ifndef TK_NET_TALK_H
#define TK_NET_TALK_H
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "tk_match_rules.h"

namespace tknet {
constexpr int kPlaces = 4, kFirstPort = 7777, kPorts = 32;           /* rooms and matches take the first free of these */

/* ---- codes, in the letters of tkonline::kAlphabet */
std::string room_code(uint32_t random);                              /* six letters; the upper two bits do not count */
/* Eight letters: address 32 bits, port 5, check 3. "" for a port that cannot be said. */
std::string address_code(uint32_t ipv4, int port);
bool read_address_code(const std::string &code, uint32_t *ipv4, int *port);
/* A leading A signals a longer invitation with a full UDP port. Replies
 * are always twelve letters and their check includes the invitation. */
std::string invite_code(uint32_t ip, int port);
bool read_invite(const std::string &code, uint32_t *ip, int *port);
std::string reply_code(const std::string &invite, uint32_t ip, int port);
bool read_reply(const std::string &invite, const std::string &reply, uint32_t *ip, int *port);
bool read_endpoint(const std::string &text, uint32_t *ipv4, int *port);                   /* "1.2.3.4:7777" */
std::string endpoint(uint32_t ipv4, int port);
/* An address that the whole internet can reach. A provider's own network (100.64/10) and a second
 * router behind the first look like success to the router, and are none. */
bool is_public(uint32_t ipv4);
/* What the router has answered, for the port that was asked: "" when it is of use, else why not. */
std::string router_trouble(const std::string &how, const std::string &endpoint, int port);

/* ---- what is played */
struct Deal { TkMatchRules rules{}; bool fill = false; };            /* fill: computers take the empty places. seats, computers, pad are not used */
Deal default_deal();
std::vector<Deal> deals(int people, const Deal &like);               /* what so many can play; alone: what two could */
Deal fit(const Deal &d, int people);                                 /* the nearest to it that so many can play */
std::string words(const Deal &d, int people);                        /* "Versus + 2 Computers" */
bool same_kind(const Deal &a, const Deal &b);
int  pack(const Deal &d);                                            /* session_variant: 0 .. 2^31-1 */
bool unpack(int variant, Deal *d);                                   /* false: made by another version, or damaged */

/* ---- the players */
struct Member { int slot = 0; std::string name; uint32_t pad = 0; };                   /* slot: the seat in the room's own list, 0 is the host */
std::string wire_name(const Member &m);                              /* "Maxine|ABCDEFG", at most 20 letters */
Member read_name(int slot, const std::string &wire);                 /* takes anything; what is not right is left out */
/* The place (0..3) of every member: the host first, the others by their seats without a gap. It is the
 * player's number in the game and his slot in the match, and the same on every computer. */
std::vector<int> places(const std::vector<Member> &members);
/* What everybody plays by. False with a sentence. */
bool make_rules(const Deal &d, const std::vector<Member> &members, TkMatchRules *out, std::string *why);

/* ---- refusals */
struct Said { std::string trouble, advice; };
Said lan_refusal(int code);                                          /* RNET_LAN_ROOM_* */
Said server_refusal(const std::string &word);                        /* last_error of the lobby client */
} // namespace tknet
#endif
