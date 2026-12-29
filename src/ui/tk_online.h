/* What the MULTIPLAYER pages know of a room, and what they may ask of it. tk_net_room.cpp is the real
 * one; tests/test_online_menu.cpp has one that only pretends. Main thread.
 *
 * Whoever hosts gets a code of six letters. The others type it, or take the room from the list of
 * those found on their own network. The host starts; nobody needs to know an address. A host whom
 * the internet can reach directly has an eight or twelve letter code holding his address and port.
 */
#ifndef TK_ONLINE_H
#define TK_ONLINE_H
#include <array>
#include <string>
#include <vector>

namespace tkonline {
constexpr int kPlaces = 4, kCodeLetters = 6, kLongCode = 8, kFullCode = 12, kNameLetters = 12;
/* No I, O, 0 and 1: nobody has to ask which it is. 32 letters, 30 bits a code. */
constexpr const char *kAlphabet = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";

enum class Phase { Idle, Opening, Joining, Room, Starting, Playing, Lost };
struct Player {
    enum State { None, Coming, Waiting, Ready } state = None;
    std::string name, trouble;                   /* None with a name, in a match: who has the place now ("Computer"). trouble: "Another version of the game" */
    int ping = -1; bool you = false, host = false;
};
/* Way has a router mapping. Direct has a STUN address and may need a
 * reply. Only joining the room demonstrates that the path works. */
enum class Reach { Own, Asking, Way, Server, Direct };
struct Room {
    Phase phase = Phase::Idle; bool host = false;
    std::string code;                            /* "" while it is being made */
    std::string reach;                           /* who can come in, one line; "" : anybody who has the code */
    std::string reply;                           /* guest: share this if the host has not answered */
    std::array<Player, kPlaces> players;
    std::vector<std::string> modes; int mode = 0;            /* what will be played; a guest sees the host's choice */
    Reach open_to = Reach::Own;
    std::string news;                            /* for the moment: "Maxine has left" */
    std::string hold;                            /* host: why it cannot start yet, although everybody is ready */
    bool stuck = false;                          /* Starting: it takes so long that one may give up */
    std::string doing; float progress = -1;      /* Opening, Joining, Starting: what is waited for; -1: nobody knows how long */
    std::string trouble, advice;                 /* Lost: what happened, and what to do about it */
};
struct Found { std::string key, name, what; int players = 0, places = kPlaces, ping = -1; bool open = true; };

/* While Phase::Playing: how the connection does. */
struct Match {
    int ping = -1, delay = 0, back = 0;          /* milliseconds; pictures between the hand and the fight; pictures played again last */
    std::string waiting; double waited = 0;      /* whose buttons do not come ("" : nobody's), and for how many seconds */
    std::string note;                            /* something to be said for the moment: "Maxine has left" */
    bool stands = false;                         /* the game stands still for a player's buttons */
};

struct Net {
    virtual ~Net() = default;
    virtual void tick() {}                       /* every picture, also while the game stands still or waits */
    virtual Match match() { return {}; }
    virtual void host(const std::string &name) = 0;
    virtual void join(const std::string &name, const std::string &code) = 0;
    virtual void enter(const std::string &name, const std::string &key) = 0;         /* one of found() */
    virtual void leave() = 0;                    /* the room, and the match that runs */
    virtual void back_to_room() {}               /* the host, in a match: everybody goes back to the room */
    virtual void outside(bool) {}                /* the host: ask the router for a way in from the internet. Nothing is asked before */
    virtual bool connect_back(const std::string &) { return false; }
    virtual std::string name() { return ""; }    /* the player's, as it was last time */
    virtual void rename(const std::string &) {}
    virtual bool knows(const std::string &) { return false; }                        /* a room with this code was heard on the own network */
    virtual void ready(bool on) = 0;
    virtual void mode(int n) = 0;                /* the host */
    virtual void start() = 0;                    /* the host, once everybody is ready */
    virtual void look(bool on) = 0;              /* for rooms on the own network */
    virtual const Room &room() = 0;
    virtual const std::vector<Found> &found() = 0;
};
/* "kxq-47r " as the room knows it: "KXQ47R". Ignore separators, fix lookalikes. */
std::string tidy_code(const std::string &s);
std::string tidy_name(const std::string &s);     /* what can be written with the board, at most kNameLetters */
} // namespace tkonline
#endif
