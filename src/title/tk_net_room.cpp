/* tk_net_room.cpp - see tk_net_room.h */
#include "tk_net_room.h"

#if defined(PSX_HAS_RECOMP_NET)
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <thread>

#include "../ui/tk_menu_provider.h"
#include "../ui/tk_online_layer.h"
#include "host_executable_identity.h"
#include "mod_plugins.h"
#include "psx_title_match.h"
#include "recomp_net/address.h"
#include "recomp_net/host_ice.h"
#include "recomp_net/host_relay.h"
#include "recomp_net/lan_beacon.h"
#include "recomp_net/lan_room.h"
#include "recomp_net/lobby_client.h"
#include "tk_net_talk.h"
#include "tk_title_glue.h"

namespace tknet {
namespace {
using namespace tkonline;

constexpr const char *kGame = "Thrill Kill";
constexpr int kDelay = 3, kAhead = 8;                                         /* until the match knows the line itself */
constexpr double kServer = 3.5, kSearch = 2.5, kSettle = 8, kNews = 6, kLease = 3600;

double clock() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
uint32_t dice() { static std::random_device d; return (uint32_t)d() ^ (uint32_t)std::chrono::steady_clock::now().time_since_epoch().count(); }
std::string env(const char *name) { const char *e = std::getenv(name); return e ? e : ""; }
bool local() { static const bool on = env("TK_NET_LOCAL") == "1"; return on; }                 /* a test: nothing leaves this computer */
std::string here(int port) { return (local() ? "127.0.0.1:" : "0.0.0.0:") + std::to_string(port); }
template <size_t N> void put(char (&to)[N], const std::string &s) { std::snprintf(to, N, "%s", s.c_str()); }

/* A UDP port of our own: keeps the match's port free until the match takes it, and in a test carries what the beacon would. */
class Udp {
  public:
    ~Udp() { close(); }
    bool open(int port) {
        close();
#ifdef _WIN32
        static const bool ready = [] { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d) == 0; }(); if (!ready) return false;
        s_ = ::socket(AF_INET, SOCK_DGRAM, 0); if (s_ == INVALID_SOCKET) return false; const BOOL alone = TRUE; (void)setsockopt(s_, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&alone, sizeof alone); u_long on = 1; (void)ioctlsocket(s_, FIONBIO, &on);
#else
        s_ = ::socket(AF_INET, SOCK_DGRAM, 0); if (s_ < 0) return false; (void)fcntl(s_, F_SETFL, O_NONBLOCK);
#endif
        sockaddr_in a = to(port); if (!local()) a.sin_addr.s_addr = htonl(INADDR_ANY);
        if (::bind(s_, (const sockaddr *)&a, sizeof a) != 0) { close(); return false; } return true;
    }
    /* The first free one from `first` on, or 0. */
    int open_first(int first, int count) { for (int p = first; p < first + count; ++p) if (open(p)) return p; return 0; }
    void close() {
        if (!is_open()) return;
#ifdef _WIN32
        closesocket(s_); s_ = INVALID_SOCKET;
#else
        ::close(s_); s_ = -1;
#endif
    }
    bool is_open() const {
#ifdef _WIN32
        return s_ != INVALID_SOCKET;
#else
        return s_ >= 0;
#endif
    }
    void send(int port, const std::string &text) { if (is_open()) { const sockaddr_in a = to(port); (void)::sendto(s_, text.data(), (int)text.size(), 0, (const sockaddr *)&a, sizeof a); } }
    bool take(std::string &text) { char b[512]; if (!is_open()) return false; const int n = (int)::recv(s_, b, sizeof b, 0); if (n <= 0) return false; text.assign(b, (size_t)n); return true; }
  private:
    static sockaddr_in to(int port) { sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons((uint16_t)port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); return a; }
#ifdef _WIN32
    SOCKET s_ = INVALID_SOCKET;
#else
    int s_ = -1;
#endif
};

/* Rooms call themselves out on the own network, and are heard. key: "L-CODE" (the host keeps the room) or "O-CODE" (the game server does). */
struct Call { std::string key, endpoint, version, name; int players = 0; bool started = false; };
class Air {
  public:
    void say(const Call &c) { if (!saying_) { saying_ = true; next_ = 0; if (!local()) (void)rnet_lan_beacon_publish_open(&out_, 0); } call_ = c; if (out_) { const RNetLanBeaconRoom r = beacon(c); if (std::memcmp(&r, &told_, sizeof r)) { told_ = r; (void)rnet_lan_beacon_publish_set_room(out_, &r); } } }
    void hush() { saying_ = false; told_ = {}; rnet_lan_beacon_close(&out_); if (!ear_) near_.close(); }
    void listen(bool on) {
        if (on == ear_) return; ear_ = on; heard_.clear();
        if (!on) { rnet_lan_beacon_close(&in_); near_.close(); return; }
        if (!local()) (void)rnet_lan_beacon_listen_open(&in_, 0); else (void)near_.open_first(kNear, kNears);
    }
    void tick(double now) {
        if (out_) (void)rnet_lan_beacon_publish_tick(out_);
        if (saying_ && local() && now >= next_) { next_ = now + .5; if (!near_.is_open()) (void)near_.open_first(kNear + kNears, 32); const Call &c = call_; for (int i = 0; i < kNears; ++i) near_.send(kNear + i, c.key + "\n" + c.endpoint + "\n" + c.version + "\n" + c.name + "\n" + std::to_string(c.players) + "\n" + (c.started ? "1" : "0")); }
        if (!ear_) return;
        if (in_) {
            (void)rnet_lan_beacon_listen_pump(in_); heard_.clear();
            for (int i = 0, n = rnet_lan_beacon_count(in_); i < n; ++i) { RNetLanBeaconRoom r; if (rnet_lan_beacon_get(in_, i, &r) == 1 && std::strcmp(r.game_name, kGame) == 0) heard_.push_back({{r.lobby_id, r.endpoint, r.game_version, r.room_name, r.player_count, r.started != 0}, now}); }
        } else {
            for (std::string s; near_.take(s);) { std::vector<std::string> f(1); for (const char c : s) if (c == '\n') f.emplace_back(); else f.back() += c; if (f.size() != 6) continue; const Call c{f[0], f[1], f[2], f[3], std::atoi(f[4].c_str()), f[5] == "1"}; const auto at = std::find_if(heard_.begin(), heard_.end(), [&](const auto &h) { return h.first.key == c.key; }); if (at == heard_.end()) heard_.push_back({c, now}); else *at = {c, now}; }
            heard_.erase(std::remove_if(heard_.begin(), heard_.end(), [&](const auto &h) { return now - h.second > 3; }), heard_.end());
        }
    }
    const std::vector<std::pair<Call, double>> &heard() const { return heard_; }
    const Call *find(const std::string &key) const { for (const auto &h : heard_) if (h.first.key == key) return &h.first; return nullptr; }
  private:
    static constexpr int kNear = 48780, kNears = 8;
    static RNetLanBeaconRoom beacon(const Call &c) { RNetLanBeaconRoom r{}; put(r.lobby_id, c.key); put(r.endpoint, c.endpoint); put(r.game_name, kGame); put(r.game_version, c.version); put(r.room_name, c.name); r.has_password = 1; r.player_count = c.players; r.max_slots = kPlaces; r.started = c.started; return r; }
    RNetLanBeaconRoom told_{}; RNetLanBeacon *out_ = nullptr, *in_ = nullptr; Udp near_; bool saying_ = false, ear_ = false; Call call_; double next_ = 0; std::vector<std::pair<Call, double>> heard_;
};

/* What is worked out beside the game: reading the whole program for its sum, and waiting for a server's answer. */
struct Work { std::atomic<int> done{0}; std::string text; int result = 0; };

bool usable(uint32_t ip) { return local() ? ip == 0x7f000001 : is_public(ip); }

/* DNS may outlast the menu. Only the lookup runs off-thread. The binding
 * request, join, and match all use the very same UDP socket. */
struct Binding {
    std::shared_ptr<Work> dns;
    double deadline = 0, next = 0;
    uint32_t server = 0;
    int port = 0, tries = 0;
    void begin(double now) {
        *this = {}; deadline = now + 5;
        if (local()) {
            if (!read_endpoint(env("TK_NET_TEST_STUN"), &server, &port) || !usable(server)) server = 0;
            return;
        }
        dns = std::make_shared<Work>();
        std::thread([job = dns] {
            addrinfo hints{}, *addresses = nullptr;
            hints.ai_family = AF_INET; hints.ai_socktype = SOCK_DGRAM;
            if (getaddrinfo(RNET_STUN_DEFAULT_HOST, nullptr, &hints, &addresses) == 0) {
                for (auto a = addresses; a; a = a->ai_next) {
                    const auto ip = ntohl(((sockaddr_in *)a->ai_addr)->sin_addr.s_addr);
                    if (is_public(ip)) { job->text = endpoint(ip, RNET_STUN_DEFAULT_PORT); break; }
                }
                freeaddrinfo(addresses);
            }
            job->done = 1;
        }).detach();
    }
    /* -1 failed, 0 still trying, 1 learned a usable public endpoint. */
    int poll(RNetLanRoomPeer *peer, double now, uint32_t &ip, int &mapped) {
        if (now >= deadline) return -1;
        if (dns) {
            if (!dns->done) return 0;
            (void)read_endpoint(dns->text, &server, &port); dns.reset();
        }
        if (!server) return -1;
        rnet_u16 p = 0; rnet_u32 addr = 0;
        if (tries && rnet_lan_room_mapped(peer, &addr, &p)) {
            ip = addr; mapped = p;
            return usable(ip) && p >= 1024 ? 1 : -1;
        }
        if (now >= next) {
            if (tries >= 4) return -1;
            (void)rnet_lan_room_stun(peer, server, (rnet_u16)port);
            ++tries; next = now + .25 * tries;
        }
        return 0;
    }
};

class Rooms final : public Net {
  public:
    Rooms() {
        tk_match_rules_on_start([] { tkonline::open(); }); std::atexit([] { if (Net *n = tknet::room()) n->leave(); });
    }
    /* ---- asked for by the player */
    void host(const std::string &name) override { if (!begin(name, true)) return; room_.phase = Phase::Opening; room_.doing = "Opening the room"; code_ = room_code(dice()); }
    void join(const std::string &name, const std::string &code) override { if (begin(name, false)) { room_.phase = Phase::Joining; room_.doing = "Looking for the room"; code_ = code; } }
    void enter(const std::string &name, const std::string &key) override {
        const Call *c = air_.find(key); const Call found = c ? *c : Call{}; join(name, key.size() > 2 ? key.substr(2) : "");
        if (room_.phase != Phase::Joining) return;
        if (!c) lost({"This room is gone.", ""}); else if (key[0] == 'L') to_ = found.endpoint; else online_only_ = true;
    }
    void leave() override {
        if (launched_) { psx_title_match_leave(); if (room_.host && peer_) (void)rnet_lan_room_reopen(peer_); }        /* open again, so that closing it tells everybody */
        launched_ = false; rnet_lan_room_leave(&peer_); hold_.close(); clear_route();
        if (line_ == Line::On) { (void)rnet_lobby_leave(); rnet_lobby_disconnect(); } else if (line_ == Line::Greeting) rnet_lobby_disconnect();
        line_ = Line::Off; kind_ = Kind::None; air_.hush();
        room_ = {}; members_.clear(); settling_.clear(); settle_ = {}; to_.clear(); online_only_ = asked_ = started_ = false; port_ = match_port_ = 0; news_until_ = 0;
    }
    void back_to_room() override { if (launched_ && room_.host) psx_title_match_leave(); }
    void ready(bool on) override { want_ready_ = on; next_ready_ = 0; }
    void mode(int n) override {
        if (!room_.host) return; const auto all = deals((int)members_.size(), deal_); if (n < 0 || n >= (int)all.size() || same_kind(all[(size_t)n], fit(deal_, (int)members_.size()))) return;
        deal_ = all[(size_t)n]; tell_deal(); show_deal();
    }
    void start() override {
        if (!room_.host || room_.phase != Phase::Room || members_.size() < 2 || !everybody() || !room_.hold.empty()) return;
        TkMatchRules r; std::string why; char w[256] = ""; if (!make_rules(deal_, members_, &r, &why)) return news(why); if (!psx_title_match_can_start(w, sizeof w)) return news(w);
        if (kind_ == Kind::Lan) { if (rnet_lan_room_start(peer_) != 0) return news("Somebody is not ready yet."); }
        else { RNetLobbyMatchCaps c = caps(); if (rnet_lobby_request_start(&c) != 0) return news("Somebody is not ready yet."); }
        starting_at_ = clock(); room_.phase = Phase::Starting; room_.doing = "Starting the match";
    }
    void look(bool on) override { looking_ = on; if (on) { know_version(); air_.listen(true); } }        /* the list stays while a page changes: tick() closes the ear */
    bool knows(const std::string &code) override { return air_.find("L-" + code) || air_.find("O-" + code); }
    void outside(bool on) override {
        if (!room_.host || kind_ != Kind::Lan || room_.phase != Phase::Room || on == (room_.open_to != Reach::Own)) return;
        if (members_.size() > 1) return news("The room has to be empty for this: its code changes.");
        if (!on) return own_network("");
        /* Retire the old LAN password before trying a public mapping. */
        if (rnet_lan_room_set_password(peer_, (room_code(dice()) + room_code(dice())).c_str())) return;
        air_.hush(); room_.code.clear(); room_.news.clear();
        room_.open_to = Reach::Asking; asking_since_ = clock(); room_.reach = "Checking internet access";
        if (!local()) (void)rnet_host_port_map(&door_, (unsigned short)port_);
    }
    bool connect_back(const std::string &reply) override {
        uint32_t ip; int port;
        if (!room_.host || room_.phase != Phase::Room || !direct() ||
            !read_reply(code_, reply, &ip, &port) || !usable(ip) ||
            rnet_lan_room_punch(peer_, ip, (rnet_u16)port)) return false;
        punch_ip_ = ip; punch_port_ = port; punch_until_ = clock() + 6; next_punch_ = clock() + .4;
        news("Connecting to your friend"); return true;
    }
    std::string name() override {
        if (called_.empty()) { if (const TkSettings *t = tk_menu_provider_settings()) called_ = tidy_name(t->online.player_name); if (called_.empty()) rename("Player " + std::to_string(1000 + dice() % 9000)); }
        return called_;
    }
    /* The settings object is the menu provider's; both live on the main thread, and nobody else writes this field. */
    void rename(const std::string &n) override {
        called_ = n.empty() ? "Player" : n; TkSettings *t = const_cast<TkSettings *>(tk_menu_provider_settings()); if (!t) return;
        put(t->online.player_name, called_); TkTitleGlueStatus s; tk_title_glue_get_status(&s); TkSettingsIoResult r; if (s.settings_path[0]) (void)tk_settings_save_committed(s.settings_path, t, nullptr, &r);
    }
    const Room &room() override { return room_; }
    const std::vector<Found> &found() override {
        found_.clear();
        for (const auto &h : air_.heard()) { const Call &c = h.first; const size_t bar = c.name.find('|'); Deal d = default_deal(); const bool same = c.version == version() && bar != std::string::npos && unpack(std::atoi(c.name.c_str() + bar + 1), &d); Found f; f.key = c.key; f.name = c.name.substr(0, bar); f.players = c.players; f.open = same && !c.started && c.players < kPlaces; f.what = !same ? "Another version of the game" : c.started ? "Playing" : words(fit(d, std::max(c.players, 1)), c.players); found_.push_back(f); }
        return found_;
    }
    Match match() override {
        Match m; PsxTitleMatchInfo i; psx_title_match_info(&i); m.ping = i.ping_ms; m.delay = i.delay; m.back = i.rolled_back; m.stands = i.phase == PSX_TM_WAITING;
        if (m.stands) { m.waiting = names(i.waiting_slots & ~i.gone_slots); if (m.waiting.empty()) m.waiting = names(i.silent_slots & ~i.gone_slots); if (m.waiting.empty()) m.waiting = "the others"; m.waited = i.waited_ms / 1000.0; }
        if (clock() < note_until_) m.note = note_; return m;
    }

    void tick() override {
        if (busy_) return; busy_ = true; if (!pumped_) { pumped_ = true; psx_title_match_set_pump([] { tknet::room()->tick(); }); } const double now = clock();
        follow_match(now); server(now); air_.tick(now);
        if (room_.phase == Phase::Opening) opening(now); else if (room_.phase == Phase::Joining) joining(now);
        if (room_.open_to == Reach::Asking) router(now); else if (kind_ == Kind::Lan) lan(now); else if (kind_ == Kind::Online) online(now);
        if (now > news_until_) room_.news.clear();
        if (!looking_ && room_.phase != Phase::Joining) air_.listen(false);
        busy_ = false;
    }

  private:
    enum class Kind { None, Lan, Online };
    enum class Line { Off, Connecting, Greeting, On };

    /* ---- before a room */
    bool begin(const std::string &name, bool host) {
        leave(); room_.host = host; name_ = name.empty() ? "Player" : name; since_ = clock(); tries_ = 0; want_ready_ = true; played_ = 0; server_wanted_ = server_url(); if (host) deal_ = default_deal(); know_version(); char why[256] = "";
        if (!psx_title_match_can_start(why, sizeof why) || !tk_match_loading_ready(why, sizeof why)) { lost({why, ""}); return false; }
        if (const uint32_t p = tk_match_pad_here()) pad_ = p;                 /* not to be read while the title page starts again after a match */
        return true;
    }
    static std::string server_url() { std::string s = env("TK_NET_SERVER"); if (s.empty()) if (const TkSettings *t = tk_menu_provider_settings()) s = t->online.server; return s.rfind("ws://", 0) == 0 && s.size() > 5 ? s : ""; }
    void know_version() {
        if (sum_) return; sum_ = std::make_shared<Work>(); auto w = sum_;
        std::thread([w] { uint8_t h[32]; char s[40] = "0.1.0.unknown"; if (psx_running_executable_sha256(h)) std::snprintf(s, sizeof s, "0.1.0.%02x%02x%02x%02x", h[0], h[1], h[2], h[3]); w->text = s; w->done = 1; }).detach();
    }
    /* "" while it is being worked out. Players of another build are refused at the door, not in the middle of the start. */
    std::string version() const { return sum_ && sum_->done ? sum_->text : ""; }
    void lost(const Said &s) { const bool host = room_.host; leave(); room_.host = host; room_.phase = Phase::Lost; room_.trouble = s.trouble; room_.advice = s.advice; }
    void news(const std::string &s) { room_.news = s; news_until_ = clock() + kNews; }
    std::string wire() const { return wire_name({0, name_, pad_}); }

    void opening(double now) {
        if (version().empty()) return;
        if (!server_wanted_.empty() && !(now - since_ > kServer || tries_ >= 3)) {
            room_.doing = "Asking the game server"; if (line_ != Line::On) return;
            const RNetLobbyJoinInfo *j = rnet_lobby_join_info();
            if (rnet_lobby_in_lobby()) { kind_ = Kind::Online; room_.phase = Phase::Room; room_.code = code_; room_.open_to = Reach::Server; room_.reach.clear(); return; }
            if (asked_ && std::strcmp(j->last_error, "code_taken") == 0) { asked_ = false; code_ = room_code(dice()); }
            if (!asked_) { asked_ = true; const RNetLobbyMatchCaps c = caps(); (void)rnet_lobby_create(wire().c_str(), kGame, version().c_str(), code_.c_str(), "0.0.0.0:0", &c, kPlaces); }
            return;
        }
        const bool silent = !server_wanted_.empty(); drop_line(); room_.phase = Phase::Room; open_lan(); if (silent && room_.phase == Phase::Room) room_.reach = "Server unavailable. Choose Friends from Outside for a direct invite.";
    }
    void joining(double now) {
        if (version().empty()) return;
        if (peer_) return;                                                        /* lan() follows it */
        const double waited = now - since_; const bool by_address = direct(); air_.listen(true);
        if (to_.empty() && !online_only_) if (const Call *c = air_.find("L-" + code_)) to_ = c->endpoint;
        if (to_.empty() && by_address && waited > 1) {
            uint32_t ip; int port;
            if (!read_invite(code_, &ip, &port) || !usable(ip)) return lost(lan_refusal(-3));
            to_ = endpoint(ip, port); reply_at_ = now + 1.5;
        }
        if (!to_.empty()) { drop_line(); kind_ = Kind::Lan; if (rnet_lan_room_guest_open(&peer_, here(0).c_str(), to_.c_str(), kGame, version().c_str(), code_.c_str(), wire().c_str(), kPlaces) != 0) lost(lan_refusal(-7)); else room_.doing = "Knocking at the door"; return; }
        if (by_address) return;
        if (server_wanted_.empty()) { if (waited > kSearch) lost({"No local room found.", "Ask for a Friends from Outside code or use the same game server."}); return; }
        if (line_ != Line::On) { if (waited > kServer || (tries_ >= 3 && waited > kSearch)) lost(server_refusal("no_server")); return; }
        if (rnet_lobby_in_lobby()) { kind_ = Kind::Online; room_.phase = Phase::Room; room_.code = code_; room_.open_to = Reach::Server; air_.listen(looking_); return; }
        const std::string no = rnet_lobby_join_info()->last_error;
        if (!asked_) { asked_ = true; (void)rnet_lobby_join(code_.c_str(), code_.c_str(), "0.0.0.0:0"); asked_at_ = now; return; }
        if (!no.empty()) { if (no == "gone" && waited < kSearch) return; return lost(server_refusal(no)); }
        if (now - asked_at_ > 8) lost(server_refusal("no_server"));
    }

    /* ---- the game server's line */
    void server(double now) {
        if (work_ && work_->done && line_ != Line::Connecting) { if (work_->result == 0) rnet_lobby_disconnect(); work_.reset(); }        /* nobody waits for it any more */
        if (line_ == Line::Connecting && work_->done) { const int r = work_->result; work_.reset(); line_ = r == 0 ? Line::Greeting : Line::Off; line_at_ = now; if (r) { ++tries_; next_try_ = now + .5; } }
        if (line_ == Line::Greeting || line_ == Line::On) {
            rnet_lobby_pump();
            if (line_ == Line::Greeting && rnet_lobby_connected() && rnet_lobby_player_id()[0]) line_ = Line::On;
            else if (line_ == Line::Greeting && now - line_at_ > 3) { rnet_lobby_disconnect(); line_ = Line::Off; ++tries_; next_try_ = now + .5; }
        }
        const bool wanted = !server_wanted_.empty() && kind_ == Kind::None && !peer_ && to_.empty() && code_.size() == (size_t)kCodeLetters && (room_.phase == Phase::Opening || room_.phase == Phase::Joining);
        if (!wanted || line_ != Line::Off || work_ || tries_ >= 3 || now < next_try_ || version().empty()) return;
        static const bool once = [] { RNetLobbyConfig c{}; c.platform = "psx"; c.max_players = kPlaces; rnet_lobby_configure(&c); rnet_lobby_set_relay_host_pref(1); rnet_lobby_set_relay_via_ice(1); return true; }(); (void)once;
        rnet_lobby_set_launch_blocked(1); blocked_ = true; rnet_lobby_set_display_name(wire().c_str()); rnet_lobby_set_game_identity(kGame, version().c_str());
        work_ = std::make_shared<Work>(); work_->text = server_wanted_; line_ = Line::Connecting; asked_ = false; auto w = work_;
        std::thread([w] { w->result = rnet_lobby_connect(w->text.c_str()); w->done = 1; }).detach();
    }
    void drop_line() { if (line_ == Line::On || line_ == Line::Greeting) rnet_lobby_disconnect(); line_ = Line::Off; tries_ = 3; }        /* a connecting thread is left to itself; server() clears up behind it */

    RNetLobbyMatchCaps caps() const { RNetLobbyMatchCaps c{}; c.valid = 1; c.input_delay = kDelay; c.input_prediction = kAhead; c.rollback = 1; c.relay_host = c.relay_via_ice = 1; c.session_variant = pack(deal_); return c; }
    void tell_deal() { if (kind_ == Kind::Lan) (void)rnet_lan_room_set_caps(peer_, kDelay, 1, kAhead, pack(deal_), ""); else if (kind_ == Kind::Online) { const RNetLobbyMatchCaps c = caps(); (void)rnet_lobby_set_match_caps(&c); } }

    /* ---- the room on the own network, or behind the address in the code */
    std::string address() const { if (local()) return "127.0.0.1"; RNetIpv4Address a[8]; const int n = std::min(8, rnet_ipv4_enumerate(a, 8));
        for (int i = 0; i < n; ++i) { unsigned p = 0, q = 0; if (std::sscanf(a[i].address, "%u.%u.", &p, &q) == 2 && (p == 10 || (p == 172 && q >= 16 && q <= 31) || (p == 192 && q == 168))) return a[i].address; }        /* a VPN's may come first; rooms are called out on home networks only */
        return n > 0 ? a[0].address : "127.0.0.1"; }
    bool direct() const { return code_.size() == kLongCode || code_.size() == kFullCode; }
    void open_lan() {
        const std::string ip = address(); RNetLanRoom r{}; put(r.name, name_); put(r.game, kGame); put(r.game_version, version()); r.max_slots = kPlaces; r.input_delay = kDelay; r.rollback = 1; r.input_prediction = kAhead; r.session_variant = pack(deal_); put(r.member[0].name, wire());
        Udp probe; port_ = probe.open_first(kFirstPort, kPorts); match_port_ = hold_.open_first(kFirstPort, kPorts);
        probe.close(); put(r.endpoint, ip + ":" + std::to_string(match_port_));
        if (!port_ || !match_port_ || rnet_lan_room_host_open(&peer_, here(port_).c_str(), &r, code_.c_str()) != 0) return lost({"The room could not be opened.", "Another program may be using the ports 7777 to 7808."});
        kind_ = Kind::Lan; room_.code = code_; room_.open_to = Reach::Own; room_.reach = "Local room. Choose Friends from Outside to play online."; endpoint_ = ip + ":" + std::to_string(port_);
    }
    void lan(double now) {
        if (!peer_) return;
        const int s = rnet_lan_room_pump(peer_);
        if (s < 0) {
            if (launched_) return;
            if (s == RNET_LAN_ROOM_TIMEOUT && reply_at_ && room_.phase == Phase::Joining)
                return lost({"Direct connection timed out.", "Try switching hosts or use the same game server."});
            return lost(lan_refusal(s));
        }
        if (s == RNET_LAN_ROOM_PENDING) {
            if (reply_at_ && now >= reply_at_ && room_.reply.empty()) {
                if (!binding_.deadline) binding_.begin(now);
                uint32_t ip; int port; const int result = binding_.poll(peer_, now, ip, port);
                if (result > 0) room_.reply = reply_code(code_, ip, port);
            }
            return;
        }
        const RNetLanRoom &r = *rnet_lan_room_state(peer_); std::vector<Member> ms; const int me = rnet_lan_room_local_slot(peer_);
        for (int i = 0; i < r.max_slots; ++i) if (r.member[i].id) ms.push_back(read_name(i, r.member[i].name));
        if (room_.phase == Phase::Joining) { room_.phase = Phase::Room; room_.reply.clear(); binding_ = {}; room_.code = code_; air_.listen(looking_); }
        if (!room_.host) { Deal d; if (!unpack(r.session_variant, &d)) return lost(lan_refusal(-4)); deal_ = d; }
        if (room_.host && direct() && ms.size() > members_.size()) {
            punch_until_ = 0; news("Player connected");
        }
        roster(ms, me); const bool over = !launched_ && r.starting && r.session_id == played_;                  /* the match that this player has left already */
        for (size_t i = 0; i < members_.size(); ++i) { Player &p = seat(i); const int slot = members_[i].slot; p.state = over && slot != me ? Player::Coming : r.ready_mask >> slot & 1u ? Player::Ready : Player::Waiting; p.ping = p.you ? -1 : rnet_lan_room_member_rtt(peer_, slot); }
        if (launched_ && !started_ && !room_.host && !r.starting) psx_title_match_leave();        /* somebody never came: the room is open again, and this match will not begin */
        if (launched_) in_the_match(); if (room_.host) hold_back(now);
        if (!launched_ && !r.starting && now >= next_ready_ && (r.ready_mask >> me & 1u) != (unsigned)(room_.host || want_ready_)) { next_ready_ = now + .3; (void)rnet_lan_room_set_ready(peer_, room_.host || want_ready_); }
        if (!launched_) {
            if (r.starting && !over) { if (room_.phase != Phase::Starting) starting_at_ = now; room_.phase = Phase::Starting; room_.doing = "Starting the match"; }
            else if (room_.phase == Phase::Starting && now - starting_at_ > 3) room_.phase = Phase::Room;
            if (!over && rnet_lan_room_launch_ready(peer_) == 1) {
                if (!std::strchr(r.endpoint, ':')) return lost(lan_refusal(-7));
                PsxTitleMatchRequest q{}; hold_.close(); played_ = r.session_id;
                if (direct()) {
                    if (rnet_lan_room_match_bind(peer_, q.cfg.bind_hostport, sizeof q.cfg.bind_hostport)) return lost(lan_refusal(-7));
                    if (!room_.host) put(q.cfg.peer_hostport, to_);
                } else if (room_.host) put(q.cfg.bind_hostport, here(match_port_)); else { put(q.cfg.bind_hostport, here(0)); const std::string to = to_, at = r.endpoint; put(q.cfg.peer_hostport, to.substr(0, to.rfind(':')) + at.substr(at.rfind(':'))); }
                launch(q, r.session_id, me);
            }
        }
        if (!direct()) call("L-" + code_, r.starting != 0);
    }
    void call(const std::string &key, bool started) { if (room_.host) air_.say({key, endpoint_, version(), name_ + "|" + std::to_string(pack(deal_)), (int)members_.size(), started}); }

    /* The lobby and the fight share the proven UDP route for internet invites.
     * An observed address alone does not prove that unsolicited joins get in. */
    void clear_route() {
        if (door_ && lease_) rnet_host_port_release(&door_);
        else if (door_) rnet_host_port_unmap_release(&door_);
        if (lease_) rnet_host_port_unmap_release(&lease_);
        binding_ = {}; reply_at_ = next_check_ = punch_until_ = 0;
    }
    void own_network(const std::string &why) {
        clear_route(); air_.hush(); room_.news.clear();
        code_ = room_code(dice());
        if (rnet_lan_room_set_password(peer_, code_.c_str())) return lost(lan_refusal(-7));
        room_.code = code_; room_.open_to = Reach::Own;
        room_.reach = why.empty() ? "Local room. Choose Friends from Outside to play online." : why;
        if (!hold_.is_open() && !hold_.open(match_port_)) {
            /* A different program took the old LAN match port while we
             * were online. Advertise a fresh pair before accepting joins. */
            rnet_lan_room_close(&peer_); open_lan();
        }
    }
    void publish(uint32_t ip, int port, Reach reach, double now) {
        const std::string invite = invite_code(ip, port);
        if (invite.empty() || !usable(ip) || rnet_lan_room_set_password(peer_, invite.c_str())) return lost(lan_refusal(-7));
        code_ = room_.code = invite; room_.open_to = reach; binding_.tries = 0;
        room_.reach = "Share this code. If a friend sends a reply code, enter it below.";
        next_check_ = now + (reach == Reach::Direct ? 15 : kLease);
        hold_.close();
    }
    void router(double now) {
        if (!binding_.deadline) {
            RNetHostPortStatus s{};
            if (local()) {
                if (now - asking_since_ < .2) return;
                put(s.endpoint, env("RNET_HOST_RELAY_ENDPOINT")); put(s.how, "env"); s.local_port = (unsigned short)port_; s.done = 1;
            } else if (door_) {
                rnet_host_port_pump(door_); rnet_host_port_status(door_, &s);
                if (!s.done && now - asking_since_ < 8) return;
            }
            uint32_t ip; int port;
            if (s.done && router_trouble(s.how, s.endpoint, s.local_port).empty() &&
                read_endpoint(s.endpoint, &ip, &port) && usable(ip)) {
                lease_ = door_; door_ = nullptr;
                return publish(ip, port, Reach::Way, now);
            }
            if (door_) rnet_host_port_unmap_release(&door_);
            room_.reach = "Finding a direct connection";
            binding_.begin(now);
        }
        if (rnet_lan_room_pump(peer_) < 0) return lost(lan_refusal(-7));
        uint32_t ip; int port;
        const int result = binding_.poll(peer_, now, ip, port);
        if (result > 0) return publish(ip, port, Reach::Direct, now);
        if (result < 0) own_network("No internet address found. Retry, switch hosts or use a game server.");
    }
    void maintain_route(double now) {
        if (now < punch_until_ && now >= next_punch_) {
            (void)rnet_lan_room_punch(peer_, punch_ip_, (rnet_u16)punch_port_); next_punch_ = now + .4;
        }
        if (now < next_check_) return;
        uint32_t ip = 0; int port = 0;
        if (room_.open_to == Reach::Direct) {
            if (!binding_.tries) {
                binding_.deadline = now + 3; binding_.next = now;
            }
            const int result = binding_.poll(peer_, now, ip, port);
            if (!result) return;
            binding_.tries = 0; next_check_ = now + 15;
            if (result < 0) {
                binding_ = {};
                room_.reach = "Internet address check failed. Retrying automatically.";
                return;
            }
        } else {
            if (local()) return;
            if (!door_ && rnet_host_port_map(&door_, (unsigned short)port_)) { next_check_ = now + 30; return; }
            RNetHostPortStatus s{}; rnet_host_port_pump(door_); rnet_host_port_status(door_, &s);
            if (!s.done) return;
            if (!router_trouble(s.how, s.endpoint, s.local_port).empty() || !read_endpoint(s.endpoint, &ip, &port) || !usable(ip)) {
                /* Release the failed renewal handle without unmapping the active lease_ port! */
                rnet_host_port_release(&door_); next_check_ = now + 60;
                room_.reach = "Port renewal failed. Retrying automatically."; return;
            }
            rnet_host_port_release(&lease_); lease_ = door_; door_ = nullptr;
            next_check_ = now + kLease;
        }
        if (invite_code(ip, port) == code_) room_.reach = "Share this code. If a friend sends a reply code, enter it below.";
        else if (members_.size() == 1) {
            publish(ip, port, room_.open_to, now);
            news("Your internet address changed. Share the new code.");
        } else room_.reach = "Address changed. Reopen the room before inviting more players.";
    }
    void hold_back(double now) {
        std::string why; if (room_.phase == Phase::Room && !tk_match_can_start_here()) why = "One moment: the title page is not there yet";
        if (kind_ == Kind::Lan && direct() && room_.phase == Phase::Room && !launched_) maintain_route(now);
        if (kind_ == Kind::Online && why.empty()) for (const auto &w : settling_) if (w.second) why = "Connecting the players";
        room_.hold = why;
    }

    /* ---- the room at the game server */
    void online(double now) {
        if (line_ != Line::On || !rnet_lobby_connected()) { if (launched_) return; return lost({"The connection to the game server broke.", "Try again."}); }
        const RNetLobbyJoinInfo j = *rnet_lobby_join_info();
        if (!rnet_lobby_in_lobby()) { if (launched_) return; return lost(server_refusal(j.last_error[0] ? j.last_error : "lobby_closed")); }
        std::vector<Member> ms; std::vector<RNetLobbyMember> rows; const std::string id = rnet_lobby_player_id(); int me = -1;
        for (int i = 0, n = rnet_lobby_member_count(); i < n; ++i) { RNetLobbyMember m; if (!rnet_lobby_member_get(i, &m) || m.is_spectator || !m.player_id[0]) continue; ms.push_back(read_name(m.slot, m.display_name)); rows.push_back(m); if (id == m.player_id) me = m.slot; }
        if (me < 0) return;
        if (!room_.host) { const RNetLobbyMatchCaps *c = rnet_lobby_match_caps(); Deal d; if (!c || !unpack(c->session_variant, &d)) { if (c && c->valid) return lost(lan_refusal(-4)); } else deal_ = d; }
        roster(ms, me); settling_.resize(members_.size());
        for (size_t i = 0; i < members_.size(); ++i) {
            const RNetLobbyMember &m = rows[i]; Player &p = seat(i); const bool guest = m.slot != 0, direct = std::strcmp(m.path, "direct") == 0 && m.path_fresh, fail = std::strcmp(m.path, "fail") == 0; auto &w = settling_[i];
            if (w.first != m.player_id) w = {m.player_id, true}, settle_[i] = now; w.second = guest && !direct && !fail && now - settle_[i] < kSettle;
            p.state = w.second ? Player::Coming : m.ready ? Player::Ready : Player::Waiting; p.ping = p.you ? -1 : rnet_lobby_member_latency_ms(m.slot);
        }
        if (launched_) in_the_match(); if (room_.host) hold_back(now);
        const std::string error = j.last_error;
        if (!error.empty() && !launched_) {
            rnet_lobby_clear_last_error();
            news(server_refusal(error).trouble);
            if (room_.phase == Phase::Starting) room_.phase = Phase::Room;
        }
        if (!launched_ && rnet_lobby_launch_pending()) {
            rnet_lobby_set_launch_blocked(1); blocked_ = true; PsxTitleMatchRequest q{}; put(q.cfg.bind_hostport, std::string(local() ? "127.0.0.1:0" : "0.0.0.0:0"));
            if (j.transport_ice_hub) {
                if (room_.host) { RNetLobbyIceSeat a[PSX_TITLE_MATCH_MAX_AGENTS]; const int n = rnet_lobby_ice_take_hub(a, PSX_TITLE_MATCH_MAX_AGENTS); for (int i = 0; i < n; ++i) { int at = -1; for (size_t m = 0; m < members_.size(); ++m) if (members_[m].slot == a[i].lobby_slot) at = places(members_)[m]; q.agent[q.agent_count++] = {at, a[i].agent}; } }
                else if (RNetIceAgent *a = rnet_lobby_ice_take_guest_agent()) { q.agent_count = 1; q.agent[0] = {0, a}; }
                if (!q.agent_count) { rnet_lobby_clear_launch_pending(); return news(server_refusal("ice_not_connected").trouble); }
            } else { put(q.cfg.peer_hostport, j.peer_hostport); q.cfg.force_input_relay = 1; }
            launch(q, j.session_id, me); return;
        }
        if (!launched_) {
            if (room_.phase == Phase::Starting && now - starting_at_ > 5) room_.phase = Phase::Room;
            const bool on = (room_.host || want_ready_) && room_.phase == Phase::Room; bool mine = false; for (const auto &m : rows) if (m.slot == me) mine = m.ready;
            if (room_.phase != Phase::Starting && now >= next_ready_ && (blocked_ == on || mine != on)) { next_ready_ = now + .5; if (blocked_ == on) { rnet_lobby_set_launch_blocked(!on); blocked_ = !on; } else (void)rnet_lobby_set_ready(on); }
        }
        endpoint_ = address() + ":" + std::to_string(kFirstPort); call("O-" + code_, launched_);
    }

    /* ---- who is there */
    Player &seat(size_t member) { return room_.players[(size_t)std::clamp(places(members_)[member], 0, kPlaces - 1)]; }
    void roster(std::vector<Member> ms, int me) {
        if (ms.size() > (size_t)kPlaces) ms.resize((size_t)kPlaces);
        for (const Member &o : members_) if (std::none_of(ms.begin(), ms.end(), [&](const Member &m) { return m.slot == o.slot && m.name == o.name; })) news(o.name + " has left");
        members_ = std::move(ms); room_.players = {};
        for (size_t i = 0; i < members_.size(); ++i) { Player &p = seat(i); p.name = members_[i].name; p.host = members_[i].slot == 0; p.you = members_[i].slot == me; }
        show_deal();
    }
    /* Who fights: the computer has the places of those who have left, and the empty ones if the mode says so. */
    void in_the_match() { const int n = (int)members_.size(); const bool fill = fit(deal_, n).fill; for (int i = 0; i < kPlaces; ++i) if (i >= n || (gone_ >> i & 1u)) { Player &p = room_.players[(size_t)i]; p = {}; if (i < n || fill) p.name = "Computer"; } }
    void show_deal() { const int n = (int)members_.size(); const Deal now = fit(deal_, n); room_.modes.clear(); room_.mode = 0; for (const Deal &d : deals(n, deal_)) { if (same_kind(d, now)) room_.mode = (int)room_.modes.size(); room_.modes.push_back(words(d, n)); } }
    bool everybody() const { for (const Player &p : room_.players) if (p.state != Player::None && p.state != Player::Ready) return false; return true; }
    std::string names(unsigned slots) const { std::vector<std::string> n; for (size_t i = 0; i < cast_.size(); ++i) if (slots >> i & 1u) n.push_back(cast_[i]); std::string s; for (size_t i = 0; i < n.size(); ++i) s += (i ? i + 1 == n.size() ? " and " : ", " : "") + n[i]; return s; }

    /* ---- the match */
    void launch(PsxTitleMatchRequest &q, uint32_t session, int me) {
        const int n = (int)members_.size(); const auto p = places(members_); PsxNetplayConfig c; psx_title_match_defaults(&c); std::string why; TkMatchRules r;
        std::memcpy(c.bind_hostport, q.cfg.bind_hostport, sizeof c.bind_hostport); std::memcpy(c.peer_hostport, q.cfg.peer_hostport, sizeof c.peer_hostport); c.force_input_relay = q.cfg.force_input_relay;
        c.slot_count = c.player_count = n; c.occupied_mask = (1u << n) - 1; c.port_map_valid = 1; c.input_player = -1; c.guest_memcard = 0; c.session_id = session; c.local_slot = 0; cast_.assign((size_t)n, "");
        for (int i = 0; i < n; ++i) { c.port_of_slot[i] = i; cast_[(size_t)p[(size_t)i]] = members_[(size_t)i].name; if (members_[(size_t)i].slot == me) c.local_slot = p[(size_t)i]; }
        q.cfg = c; q.from_here = 1; char w[256] = ""; bool ok = n >= 2 && make_rules(deal_, members_, &r, &why); if (ok && !tk_match_rules_set(&r)) { ok = false; why = "The rules of this match are not possible."; }
        if (ok && !psx_title_match_request(&q, w, sizeof w)) { ok = false; why = w; }
        if (!ok) { for (int i = 0; i < q.agent_count; ++i) rnet_host_ice_destroy_agent(q.agent[i].agent); back(why.empty() ? "The match could not be started." : why); return; }
        launched_ = true; started_ = false; gone_ = 0; note_until_ = 0; starting_at_ = clock(); room_.phase = Phase::Starting; room_.doing = "Starting the match";
    }
    void follow_match(double now) {
        PsxTitleMatchInfo i; psx_title_match_info(&i);
        if (i.phase == PSX_TM_ENDED) { psx_title_match_forget(); if (launched_) { launched_ = false; back(std::strcmp(i.origin, "netplay_host_left") ? i.text : "The host has ended the match"); } return; }
        if (!launched_) return; if (i.phase == PSX_TM_OFF) { launched_ = false; back(""); return; }
        room_.stuck = room_.phase == Phase::Starting && now - starting_at_ > 10;
        if (i.phase == PSX_TM_LINKING) room_.doing = "Waiting for the others"; else if (i.phase == PSX_TM_SHARING) room_.doing = "Everybody is here"; else if (i.phase == PSX_TM_PLAYING || i.phase == PSX_TM_WAITING) { room_.phase = Phase::Playing; started_ = true; }
        if (const unsigned fresh = i.gone_slots & ~gone_) { gone_ = i.gone_slots; note_ = names(fresh) + (fresh & (fresh - 1) ? " have left. The computer plays on for them" : " has left. The computer plays on"); note_until_ = now + 5; }
    }
    /* From the match into the room again, with the same players. */
    void back(const std::string &text) {
        room_.phase = Phase::Room; room_.stuck = false; want_ready_ = room_.host; next_ready_ = 0; settling_.clear();
        if (kind_ == Kind::Lan) { if (room_.host) { (void)rnet_lan_room_reopen(peer_); if (!direct()) (void)hold_.open(match_port_); } }
        else if (kind_ == Kind::Online) rnet_lobby_clear_launch_pending();
        if (!text.empty()) news(text);
    }

    Room room_; std::vector<Found> found_; Air air_; std::string called_, name_, code_, to_, endpoint_, server_wanted_; uint32_t pad_ = 0; Deal deal_ = default_deal(); std::vector<Member> members_;
    std::shared_ptr<Work> sum_, work_; Kind kind_ = Kind::None; Line line_ = Line::Off; RNetLanRoomPeer *peer_ = nullptr; RNetHostPort *door_ = nullptr; Udp hold_;
    Binding binding_; RNetHostPort *lease_ = nullptr;
    double next_check_ = 0, reply_at_ = 0, punch_until_ = 0, next_punch_ = 0;
    uint32_t punch_ip_ = 0; int punch_port_ = 0;
    int port_ = 0, match_port_ = 0, tries_ = 0; uint32_t played_ = 0; unsigned gone_ = 0;
    bool busy_ = false, pumped_ = false, looking_ = false, want_ready_ = true, launched_ = false, started_ = false, asked_ = false, online_only_ = false, blocked_ = true;
    double since_ = 0, next_ready_ = 0, starting_at_ = 0, news_until_ = 0, note_until_ = 0, asking_since_ = 0, line_at_ = 0, next_try_ = 0, asked_at_ = 0; std::string note_;
    std::vector<std::pair<std::string, bool>> settling_; std::array<double, kPlaces> settle_{}; std::vector<std::string> cast_;
};
} // namespace

Net *room() { static Net *const n = psx_title_match_available() ? new Rooms : nullptr; return n; }

namespace {
PSX_MOD_CONSTRUCTOR(tk_register_net_room) { use(room()); }
}
} // namespace tknet
#else
namespace tknet { tkonline::Net *room() { return nullptr; } }
#endif
