#include "tk_online_menu.h"

#include <algorithm>
#include <cstring>

#include "tk_input_router.h"

namespace tkonline {
namespace {
constexpr double kFirst = .38, kNext = .085;     /* a held direction: until it repeats, and between repeats */
const char *const kNameBoard = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-.!'";
std::vector<std::string> make(const char *singles, std::initializer_list<const char *> wide) { std::vector<std::string> o; for (; *singles; ++singles) o.emplace_back(1, *singles); for (const char *w : wide) o.emplace_back(w); return o; }
char upper(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }
}

const std::vector<std::string> &board(Page p) {
    static const std::vector<std::string> name = make(kNameBoard, {"Space", "Erase", "Done"}), code = make(kAlphabet, {"Paste", "Erase", "Join"}), none;
    static const std::vector<std::string> reply = make(kAlphabet, {"Paste", "Erase", "Connect"});
    return p == Page::Name ? name : p == Page::Join ? code : p == Page::Reply ? reply : none;
}
int columns(Page p) { return p == Page::Name ? 10 : 8; }
int cells(const std::string &code) { return code.size() <= kCodeLetters ? kCodeLetters : code[0] == 'A' ? kFullCode : kLongCode; }
Row match_row(const Room &r, int sel) { return sel == 0 ? kGoOn : sel == 1 && r.host ? kToRoom : kLeaveGame; }

static std::string tidy_code_cap(const std::string &s, size_t limit) {
    std::string o;
    for (char c : s) { c = upper(c); if (c == '0') c = 'O'; if (c == 'O') c = 'Q'; if (c == 'I') c = 'J'; if (c == '1') c = 'L'; if (c && std::strchr(kAlphabet, c) && o.size() < limit) o += c; }
    return o;
}
std::string tidy_code(const std::string &s) { return tidy_code_cap(s, (size_t)kFullCode); }
std::string tidy_name(const std::string &s) {
    std::string o; for (const char c : s) if (o.size() < (size_t)kNameLetters && c && (c == ' ' ? !o.empty() && o.back() != ' ' : std::strchr(kNameBoard, upper(c)) != nullptr)) o += c;
    while (!o.empty() && o.back() == ' ') o.pop_back(); return o;
}

void Menu::go(Page p, double now, int sel) {
    if (v_.page == Page::Join && p != Page::Join) net_.look(false);
    if (p == Page::Join) net_.look(true);
    if (typing_page(p)) v_.board = true;
    if (p == Page::Reply || v_.page == Page::Reply) { v_.code.clear(); v_.wrong.clear(); }
    v_.page = p; v_.page_since = now; v_.sel = sel;
}
void Menu::open(double now) {
    if (v_.open) return; v_.open = true; v_.since = now; v_.wrong.clear(); fresh_ = true; again_ = 1e18; v_.room = net_.room();
    v_.found.clear();
    const Phase is = v_.room.phase; go(is == Phase::Playing ? Page::Match : is == Phase::Room ? Page::Room : is == Phase::Lost ? Page::Notice : is != Phase::Idle ? Page::Busy : Page::Hub, now, is == Phase::Room && v_.room.host ? (int)kStart : 0); say(Sound::Accept);
}
void Menu::close(double now) { if (!v_.open) return; go(Page::Hub, now); v_.open = false; v_.since = now; }

int Menu::rows() const {
    if (v_.page == Page::Room) {
        if (!v_.room.host) return kGuestRows;
        if (v_.room.phase != Phase::Room) return kReach;
        return has_reply(v_.room) ? kHostRows : v_.room.open_to == Reach::Server ? kReach : kReply;
    }
    return v_.page == Page::Hub ? (int)kHubRows : v_.page == Page::Match ? v_.room.host ? 3 : 2 : v_.page == Page::Leave ? 2 : v_.page == Page::Notice ? 1 : 0;
}

void Menu::pads(const uint16_t words[4], double now) {
    uint16_t all = 0xFFFF; for (int s = 0; s < 4; ++s) all = (uint16_t)(all & words[s]);
    const uint16_t fresh = fresh_ ? 0 : (uint16_t)(was_ & ~all); was_ = all; if (all == 0xFFFF) fresh_ = false;          /* what is still held from before counts after it was let go */
    if (!v_.open) return;
    static const struct { uint16_t bit; Key key; } way[] = {{TK_PS1_BIT_UP, Key::Up}, {TK_PS1_BIT_DOWN, Key::Down}, {TK_PS1_BIT_LEFT, Key::Left}, {TK_PS1_BIT_RIGHT, Key::Right}};
    bool held = false; for (const auto &w : way) { if (fresh & w.bit) { held_ = w.key; again_ = now + kFirst; key(w.key, now); return; } held |= !(all & w.bit) && held_ == w.key; }
    if (!held) again_ = 1e18; else if (now >= again_) { again_ = now + kNext; key(held_, now); }
    if (fresh & TK_PS1_BIT_CROSS) key(Key::Accept, now); else if (fresh & TK_PS1_BIT_START) { if (typing_page(v_.page)) key(Key::Done, now); else if (v_.page == Page::Room && v_.room.host) { v_.sel = kStart; key(Key::Accept, now); } else key(Key::Accept, now); }
    else if (fresh & TK_PS1_BIT_CIRCLE) key(Key::Back, now); else if (fresh & TK_PS1_BIT_SQUARE) key(typing_page(v_.page) ? Key::Erase : Key::Copy, now);
}
void Menu::key(Key k, double now) {
    if (!v_.open) return;
    switch (k) {
    case Key::Up: move(0, -1, now); break; case Key::Down: move(0, 1, now); break; case Key::Left: move(-1, 0, now); break; case Key::Right: move(1, 0, now); break;
    case Key::Accept: v_.pressed_at = now; accept(now); break; case Key::Back: back(now); break; case Key::Erase: erase(now); break;
    case Key::Done: if (typing_page(v_.page) && v_.board) v_.sel = (int)board(v_.page).size() - 1; key(Key::Accept, now); break;
    case Key::Copy: {
        const auto &code = v_.page == Page::Busy ? v_.room.reply : v_.room.code;
        if ((v_.page == Page::Room || v_.page == Page::Busy) && !code.empty()) { copy_ = code; v_.copied_at = now; say(Sound::Change); }
        break;
    }
    }
}

void Menu::move(int dx, int dy, double now) {
    const Page p = v_.page;
    if (typing_page(p)) {
        const int n = (int)board(p).size(), single = n - kWide, c = columns(p), last = (single - 1) / c;
        if (p == Page::Join && !v_.board) {
            const int f = (int)v_.found.size(); if (dx < 0 || !f) { v_.board = true; v_.sel = c - 1; } else if (dy) v_.sel = (v_.sel + dy + f) % f; else return; say(Sound::Move); return;
        }
        int s = v_.sel;
        if (s >= single) { const int w = s - single; if (dx) { if (dx > 0 && w == kWide - 1 && p == Page::Join && !v_.found.empty()) { v_.board = false; v_.sel = 0; say(Sound::Move); return; } s = single + (w + dx + kWide) % kWide; } else { const int at = std::min((w * 2 + 1) * c / (kWide * 2), c - 1); s = dy < 0 ? std::min(last * c + at, single - 1) : at; } }
        else {
            const int x = s % c, y = s / c, here = std::min(c, single - y * c);
            if (dx) { if (dx > 0 && x == here - 1 && p == Page::Join && !v_.found.empty()) { v_.board = false; v_.sel = 0; say(Sound::Move); return; } s = y * c + (x + dx + here) % here; }
            else { const int to = y + dy; s = to < 0 || to > last || to * c + x >= single ? single + std::min(x * kWide / c, kWide - 1) : to * c + x; }
        }
        v_.sel = s; say(Sound::Move); return;
    }
    if (p == Page::Leave && dx) { v_.sel ^= 1; say(Sound::Move); return; }
    if (dx) {
        if (p == Page::Room && v_.room.host && v_.sel == kMode && !v_.room.modes.empty()) { const int n = (int)v_.room.modes.size(), to = std::clamp(v_.room.mode + dx, 0, n - 1); if (to == v_.room.mode) return; net_.mode(to); v_.push = dx; v_.pushed_at = now; say(Sound::Change); v_.room = net_.room(); }
        if (p == Page::Room && v_.room.host && v_.sel == kReach && (dx > 0) != (v_.room.open_to != Reach::Own)) accept(now);
        return;
    }
    const int n = rows(); if (n < 2) return; v_.sel = (v_.sel + dy + n) % n; say(Sound::Move);
}

void Menu::put(const std::string &letter, double now) {
    std::string &t = v_.page == Page::Name ? v_.name : v_.code;
    const bool full = v_.page == Page::Reply || (!t.empty() && t[0] == 'A');
    const size_t most = v_.page == Page::Name ? kNameLetters : full ? kFullCode : kLongCode;
    if (t.size() + letter.size() > most) { say(Sound::Refuse); return; } if (letter == " " && (t.empty() || t.back() == ' ')) return;
    t += letter; v_.wrong.clear(); say(Sound::Change); if (v_.page == Page::Name) return;
    if (v_.page == Page::Reply) { if (t.size() == most) try_code(now); return; }
    /* Six letters may be a local code or the beginning of an invite. */
    if (t.size() == most || (t.size() == (size_t)kCodeLetters && net_.knows(t))) { v_.sel = (int)board(Page::Join).size() - 1; try_code(now); } else if (t.size() == (size_t)kCodeLetters) v_.sel = (int)board(Page::Join).size() - 1;
}
void Menu::try_code(double now) {
    if (v_.page == Page::Reply) {
        if (v_.code.size() != kFullCode || !net_.connect_back(v_.code)) {
            v_.wrong = "Check the 12 letters and make sure the reply is for this room."; say(Sound::Refuse); return;
        }
        say(Sound::Accept); go(Page::Room, now, kStart); return;
    }
    if (v_.code.size() != (size_t)cells(v_.code)) { v_.wrong = "A room code has 6, 8 or 12 letters."; say(Sound::Refuse); return; }
    net_.join(v_.name, v_.code); v_.room = net_.room(); say(Sound::Accept); go(Page::Busy, now);
}
void Menu::accept(double now) {
    const int s = v_.sel; v_.room = net_.room();
    switch (v_.page) {
    case Page::Hub:
        v_.wrong.clear();
        if (s == kHost) {
            net_.host(v_.name); v_.room = net_.room();
            if (v_.room.phase == Phase::Lost) { away_ = false; say(Sound::Refuse); go(Page::Notice, now); }
            else { say(Sound::Accept); go(Page::Room, now, kStart); }
        } else if (s == kJoin) { say(Sound::Accept); go(Page::Join, now); }
        else { say(Sound::Accept); go(Page::Name, now); }
        break;
    case Page::Name: case Page::Join: case Page::Reply: {
        if (v_.page == Page::Join && !v_.board) {
            if (s < 0 || s >= (int)v_.found.size() || !v_.found[(size_t)s].open) { say(Sound::Refuse); break; }
            net_.enter(v_.name, v_.found[(size_t)s].key); v_.room = net_.room(); say(Sound::Accept); go(Page::Busy, now); break;
        }
        const auto &b = board(v_.page); const int wide = s - ((int)b.size() - kWide);
        if (wide < 0) put(b[(size_t)s], now); else if (wide == 1) erase(now); else if (v_.page != Page::Name) { if (wide == 0) paste_ = true; else try_code(now); } else if (wide == 0) put(" ", now);
        else { v_.name = tidy_name(v_.name); say(Sound::Accept); go(Page::Hub, now, kNameRow); } break;
    }
    case Page::Room: {
        const Room &r = v_.room;
        if (!r.host) { bool on = false; for (const Player &p : r.players) if (p.you) on = p.state == Player::Ready; net_.ready(!on); say(Sound::Change); break; }
        if (s == kMode) { if (!r.modes.empty()) { net_.mode((r.mode + 1) % (int)r.modes.size()); v_.push = 1; v_.pushed_at = now; say(Sound::Change); } break; }
        if (s == kReach) {
            if (r.phase != Phase::Room) { say(Sound::Refuse); break; }
            net_.outside(r.open_to == Reach::Own); say(Sound::Change); break;
        }
        if (s == kReply && has_reply(r)) { go(Page::Reply, now); say(Sound::Accept); break; }
        int here = 0; bool all = r.hold.empty(); for (const Player &p : r.players) if (p.state != Player::None) { ++here; all &= p.state == Player::Ready; }
        if (r.phase != Phase::Room || here < 2 || !all) { say(Sound::Refuse); break; } net_.start(); say(Sound::Accept); break;
    }
    case Page::Busy: break;
    case Page::Match: { const Row what = match_row(v_.room, s); if (what == kGoOn) { say(Sound::Accept); close(now); break; } say(Sound::Back); if (what == kToRoom) { net_.back_to_room(); close(now); } else { net_.leave(); close(now); played_ = false; } break; }
    case Page::Notice: say(Sound::Accept); net_.leave(); go(Page::Hub, now, away_ ? (int)kJoin : (int)kHost); break;
    case Page::Leave: if (s == 0) { net_.leave(); say(Sound::Back); go(Page::Hub, now); } else { say(Sound::Accept); go(Page::Room, now, v_.room.host ? (int)kStart : (int)kReadyRow); } break;
    }
    v_.room = net_.room();
}
void Menu::erase(double now) {
    (void)now; if (!typing_page(v_.page)) return; std::string &t = v_.page == Page::Name ? v_.name : v_.code; v_.wrong.clear();
    if (t.empty()) { say(Sound::Refuse); return; } t.pop_back(); say(Sound::Back);
}
void Menu::back(double now) {
    switch (v_.page) {
    case Page::Hub: say(Sound::Back); close(now); break;
    case Page::Name: v_.name = tidy_name(v_.name); say(Sound::Back); go(Page::Hub, now, kNameRow); break;
    case Page::Join: say(Sound::Back); go(Page::Hub, now, kJoin); break;
    case Page::Reply: say(Sound::Back); go(Page::Room, now, kReply); break;
    case Page::Room: { int others = 0; for (const Player &p : v_.room.players) others += p.state != Player::None && !p.you; say(Sound::Back); if (others) go(Page::Leave, now, 1); else { net_.leave(); go(Page::Hub, now, v_.room.host ? (int)kHost : (int)kJoin); } break; }
    case Page::Busy:
        if (v_.room.phase == Phase::Starting) {
            if (!v_.room.stuck) { say(Sound::Refuse); break; }
            net_.leave(); say(Sound::Back); go(Page::Hub, now); break;
        }
        { const bool was_host = v_.room.host; net_.leave(); say(Sound::Back); go(was_host ? Page::Hub : Page::Join, now); }
        break;
    case Page::Notice: accept(now); break;
    case Page::Match: say(Sound::Back); close(now); break;
    case Page::Leave: say(Sound::Back); go(Page::Room, now, v_.room.host ? (int)kStart : (int)kReadyRow); break;
    }
    v_.room = net_.room();
}
void Menu::type(const std::string &s, double now) {
    if (!v_.open) return;
    if (v_.page == Page::Room && has_reply(v_.room) && tidy_code_cap(s, (size_t)kFullCode + 1u).size() == kFullCode) go(Page::Reply, now);
    if (!typing_page(v_.page)) return;
    if (v_.page == Page::Name) {
        for (const char c : s) if (c == ' ' || (c && std::strchr(kNameBoard, upper(c)))) put(std::string(1, c), now);
        return;
    }
    const std::string c = tidy_code_cap(s, (size_t)kFullCode + 1u); if (c.empty()) return;
    if (!v_.board) { v_.board = true; v_.sel = 0; }
    if (v_.page == Page::Reply) {
        if (c.size() > (size_t)kFullCode) { v_.wrong = "Paste only the 12-letter reply code."; say(Sound::Refuse); return; }
        if (c.size() == kFullCode) { v_.code = c; try_code(now); }
        else for (const char l : c) { if (v_.page != Page::Reply) break; put(std::string(1, l), now); }
        return;
    }
    if (c.size() >= kCodeLetters) {
        if (c.size() > (size_t)cells(c)) { v_.wrong = "Paste only the room code."; say(Sound::Refuse); return; }
        v_.code = c; v_.sel = (int)board(Page::Join).size() - 1; try_code(now); return;
    }
    for (const char l : c) { if (v_.page != Page::Join) break; put(std::string(1, l), now); }
}
void Menu::tick(double now) {
    const Phase before = v_.room.phase; v_.room = net_.room(); const Phase is = v_.room.phase;
    if (is == Phase::Playing) played_ = true;
    if (!v_.open) { if (played_ && is != Phase::Playing) { played_ = false; if (is == Phase::Room || is == Phase::Lost) { away_ = !v_.room.host; open(now); } } return; }        /* after the match everybody is in the room again */
    if (v_.page == Page::Join) {
        const auto &rooms = net_.found();
        if (!v_.board) {
            /* Other rooms can appear or expire above the one being chosen. */
            const std::string &key = v_.found[(size_t)v_.sel].key;
            const auto at = std::find_if(rooms.begin(), rooms.end(), [&](const Found &f) { return f.key == key; });
            if (at != rooms.end()) v_.sel = (int)(at - rooms.begin());
            else if (rooms.empty()) { v_.board = true; v_.sel = 0; }
            else v_.sel = std::min(v_.sel, (int)rooms.size() - 1);
        }
        v_.found = rooms;
    }
    if (is == Phase::Lost) {
        if (v_.page == Page::Busy && before == Phase::Joining && !v_.room.host) { v_.wrong = v_.room.trouble + (v_.room.advice.empty() ? "" : " " + v_.room.advice); net_.leave(); say(Sound::Refuse); go(Page::Join, now, (int)board(Page::Join).size() - 2); }      /* a code that did not work: correct it at once */
        else if (v_.page != Page::Notice) { away_ = !v_.room.host; say(Sound::Refuse); go(Page::Notice, now); }
        return;
    }
    if (is == Phase::Room && (v_.page == Page::Busy || v_.page == Page::Match)) { say(Sound::Accept); go(Page::Room, now, v_.room.host ? (int)kStart : (int)kReadyRow); }
    if (is == Phase::Starting && v_.page != Page::Busy) go(Page::Busy, now);
    if (is == Phase::Playing && v_.page != Page::Match) close(now);
    if (is == Phase::Idle && v_.page == Page::Match) close(now);
    if (is == Phase::Idle && (v_.page == Page::Room || v_.page == Page::Busy)) go(Page::Hub, now);
    if (const int n = rows(); n && v_.sel >= n) v_.sel = n - 1;
}
} // namespace tkonline
