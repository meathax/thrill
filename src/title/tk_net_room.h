/* The room behind the MULTIPLAYER pages (ui/tk_online.h), and the way from it into a match and back.
 *
 * Two kinds of room. On the own network the host keeps it himself (rnet_lan_room) and calls it out
 * once a second (rnet_lan_beacon). Over the internet a game server brings the players together
 * (rnet_lobby_*, settings: [online] server) and they connect to the host directly. Without a server,
 * or when it does not answer, "Host" makes a room on the own network at once.
 * Friends from Outside upgrades an empty local room. It tries one router mapping,
 * then discovers the room socket's public endpoint with STUN. A guest whose
 * join is blocked can give the host a reply code for a simultaneous UDP open.
 * The match itself is the runtime's: psx_title_match.h.
 *
 *   TK_NET_SERVER=ws://...   instead of the one in the settings; "none": no server
 *   TK_NET_LOCAL=1           tests: nothing leaves 127.0.0.1, rooms are found there too, and instead of
 *                            the router RNET_HOST_RELAY_ENDPOINT answers
 *   TK_NET_TEST_STUN         optional numeric 127.0.0.1:port in local tests only
 *
 * Without PSX_HAS_RECOMP_NET (netplay off) nothing is offered, and the title page has no line for it.
 */
#ifndef TK_NET_ROOM_H
#define TK_NET_ROOM_H
namespace tkonline { struct Net; }
namespace tknet {
tkonline::Net *room();                           /* null: this build plays alone */
}
#endif
