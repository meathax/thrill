#include "tk_hud_live.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <mutex>

#include "tk_frame_tag.h"
#include "tk_hide.h"

namespace tkhud {
namespace {
/* GAME.EXE */
constexpr uint32_t kPackets = 0x000C3998, kPacketStride = 88, kSprites = Pool::kSize;      /* POLY_FT4 per sprite, two of them */
constexpr uint32_t kRecords = 0x000E38A8, kRecordStride = 0x34;                 /* hidden +4, frame +0x30 */
constexpr uint32_t kIdBase = 0x0009F768, kPanels = 0x0009F068, kCombos = 0x0009F540, kKill = 0x0009F808, kKillSlot = 0x0009F780, kWins = 0x0009F440;
constexpr uint32_t kKillLight = 0x0009F0B0, kMode = 0x000BE6F8, kPorts = 0x000959FC, kSides = 0x000BE780, kDead = 0x25F;
constexpr uint32_t kComboLight = 0x000DD548, kFighters = 0x000DB658, kFighterStride = 0x278;
constexpr int kMeterPx = 102;

/* Where the art of those sprites lies in VRAM (words): names, meter frame and fill,
 * the red fill, KILL BONUS!, WINS:, HIT and the digits. */
constexpr tkhide::Rect k_art[] = {{768, 256, 49, 48}, {768, 304, 54, 16}, {768, 320, 49, 9}, {768, 176, 128, 5}};

std::atomic<int> g_wanted{0}, g_ready{0};
std::mutex g_mu;
tktag::Recent<Frame> g_frames;
int g_idle = 0;                    /* lists since the HUD was last in one */
bool g_hiding = false;
tkhide::Rect g_rect[24];           /* what is hidden: the fixed art and the digit cells seen */
int g_rects = 0;

uint32_t w32(const uint8_t *r, uint32_t a) { return r[a] | (uint32_t)r[a + 1] << 8 | (uint32_t)r[a + 2] << 16 | (uint32_t)r[a + 3] << 24; }
int s16(const uint8_t *r, uint32_t a) { return (int16_t)(r[a] | r[a + 1] << 8); }

/* TK_HUD_REHEARSE=1: everything the HUD can show, one after the other, without fighting for it.
 * TK_HUD_REHEARSE=2: only the portraits, every fighter in every costume, four at a time. */
void rehearse(Frame &f) {
    static const char mode = [] { const char *e = std::getenv("TK_HUD_REHEARSE"); return e ? *e : '0'; }();
    if (mode == '2') for (int s = 0; s < 4; ++s) { Panel &p = f.panel[s]; p.costume = s; p.name = p.fighter = (int)(f.flip / 120 % 11); }
    if (mode != '1') return;
    for (int s = 0; s < 4; ++s) {
        Panel &p = f.panel[s]; const int t = (int)(f.flip % 100000u) + s * 70, c = t % 45;
        const float w = (float)(t % 300) / 200;
        p.now = std::min(1.f, std::floor(w * 9) / 9); p.late = std::min(1.f, std::max(0.f, w - .07f));
        p.combo = t % 300 > 60 ? 2 + t / 45 % 14 : 0; p.combo_light = std::max(0.f, 1 - c * 3 / 127.f);
        p.kill = t % 300 > 225; p.kill_light = std::min(1.f, (299 - t % 300) / 40.f);
    }
    f.wins[0] = (int)(f.flip / 60 % 5); f.wins[1] = (int)(f.flip / 90 % 4);
}

void hide(bool on) {
    if (on == g_hiding) return;
    g_hiding = on;
    tkhide::set(tkhide::kHud, g_rect, on ? g_rects : 0);
}
/* The cell of a small sprite (digits have their own upload each) joins the hidden ones. */
void hide_cell(const uint8_t *ram, uint32_t packet) {
    short q[4];
    if (!cell(ram, packet, q) || q[2] > 32 || q[3] > 32) return;
    for (int i = 0; i < g_rects; ++i) if (q[0] >= g_rect[i].x && q[1] >= g_rect[i].y && q[0] + q[2] <= g_rect[i].x + g_rect[i].w && q[1] + q[3] <= g_rect[i].y + g_rect[i].h) return;
    if (g_rects == (int)(sizeof g_rect / sizeof g_rect[0])) return;
    g_rect[g_rects++] = {q[0], q[1], q[2], q[3]};
    if (g_hiding) tkhide::set(tkhide::kHud, g_rect, g_rects);
}
} // namespace

Pool::Pool(const uint8_t *r, uint32_t head) : ram(r), base((uint32_t)s16(r, kIdBase) & 0xFFFF) {
    uint32_t at = head & 0x1FFFFC;
    for (int guard = 0; guard < 65536; ++guard) {
        if (at >= kPackets && at < kPackets + kSize * kPacketStride) {
            const uint32_t rel = at - kPackets, sub = rel % kPacketStride;
            if (sub == 0 || sub == 40) drawn[rel / kPacketStride] = at;
        }
        const uint32_t next = w32(r, at) & 0xFFFFFF;
        if (next & 0x800000) break;
        at = next & 0x1FFFFC;
    }
}
uint32_t Pool::record(uint32_t i) { return kRecords + i * kRecordStride; }
uint32_t Pool::shown(uint32_t i) const { const uint32_t p = packet(i); return p && i < kSize && !ram[record(i) + 4] ? p : 0u; }

bool cell(const uint8_t *ram, uint32_t packet, short (&out)[4]) {
    const uint32_t uv0 = w32(ram, packet + 12), uv1 = w32(ram, packet + 20), uv3 = w32(ram, packet + 36);
    const int page_x = (int)(uv1 >> 16 & 15) * 64, page_y = (int)(uv1 >> 20 & 1) * 256, ppw = 4 >> (uv1 >> 23 & 3);
    if (ppw < 1) return false;
    const int u0 = (int)std::min(uv0 & 255, uv3 & 255), u1 = (int)std::max(uv0 & 255, uv3 & 255), v0 = (int)std::min(uv0 >> 8 & 255, uv3 >> 8 & 255), v1 = (int)std::max(uv0 >> 8 & 255, uv3 >> 8 & 255);
    out[0] = (short)(page_x + u0 / ppw); out[1] = (short)(page_y + v0); out[2] = (short)(u1 / ppw - u0 / ppw + 1); out[3] = (short)(v1 - v0 + 1);
    return true;
}

std::shared_ptr<const Frame> frame(uint32_t flip) {
    std::lock_guard<std::mutex> l(g_mu);
    return g_frames.get(flip);
}
} // namespace tkhud

using namespace tkhud;

extern "C" {
void tk_hud_set_wanted(int on) { g_wanted.store(on != 0); }
int  tk_hud_wanted(void) { return g_wanted.load(); }
void tk_hud_set_ready(int on) { g_ready.store(on != 0); }
void tk_hud_leave(void) {
    std::lock_guard<std::mutex> l(g_mu);
    g_frames.clear(); g_idle = 0; hide(false);
}

int tk_hud_on_list(const uint8_t *ram, uint32_t head, const TkHudView *view) {
    if (!g_rects) for (const auto &q : k_art) g_rect[g_rects++] = q;
    if (!ram || !view || !g_wanted.load() || !g_ready.load()) { if (g_hiding || g_idle) tk_hud_leave(); return 0; }
    const Pool pool(ram, head);
    const auto shown = [&](uint32_t i) { return pool.shown(i); };
    const auto digit = [&](uint32_t i) { return (int)std::min(9u, w32(ram, kRecords + i * kRecordStride + 0x30)); };
    const uint32_t panels = w32(ram, kPanels), combos = w32(ram, kCombos), kill = w32(ram, kKill), wins = w32(ram, kWins);
    auto f = std::make_shared<Frame>();
    f->flip = tk_frame_now(); f->ox = view->ox; f->kx = view->kx; f->oy = view->oy; f->ky = view->ky;
    int count = 0;
    if (panels < kSprites) for (uint32_t s = 0; s < 4; ++s) {
        const uint32_t name = shown(panels + s), bar = shown(panels + 12 + s);
        if (!name && !bar) continue;
        Panel &p = f->panel[s];
        const uint32_t rec = kRecords + (panels + (name ? 0 : 12) + s) * kRecordStride, who = kFighters + s * kFighterStride;
        p.on = true; ++count;
        p.x = (float)(s16(ram, rec + 0x1A) + 256 + view->shift[s] - (name ? 0 : 10)); p.y = (float)(s16(ram, rec + 0x1C) + 120 - (name ? 0 : 12));
        p.fighter = std::clamp(s16(ram, who + 0x15C), 0, 10); p.costume = s16(ram, who + 0x15E) & 3;           /* 4: the secret one, first picture */
        p.name = p.fighter;
        if (w32(ram, kMode) == 2) {                            /* Team: the panel is its first living member's */
            const auto side = [&](uint32_t i) { const uint32_t port = w32(ram, kPorts + i * 4); const int32_t v = port < 8 ? (int32_t)w32(ram, kSides + port * 4) : 0; return (v > 0) - (v < 0); };
            if (name) p.name = std::clamp((int)w32(ram, rec + 0x30), 0, 12);
            int n = 0;
            for (uint32_t i = 0; i < 4 && n < 2; ++i) {
                const uint32_t him = kFighters + i * kFighterStride; const int c = s16(ram, him + 0x15C);
                if (i != s && c >= 0 && c <= 10 && side(i) && side(i) == side(s)) p.mate[n++] = {c, s16(ram, him + 0x15E) & 3, ram[him + kDead] != 0};
            }
        }
        const auto fill = [&](uint32_t i) { const uint32_t q = shown(i); return q ? std::clamp((float)(s16(ram, q + 16) - s16(ram, q + 8)) / (float)kMeterPx, 0.f, 1.f) : 0.f; };
        p.late = fill(panels + 4 + s); p.now = fill(panels + 8 + s);
        if (combos && combos < kSprites && shown(combos + 4 + s)) {
            p.combo = digit(combos + 4 + s) + (shown(combos + s) ? 10 * digit(combos + s) : 0);
            p.combo_light = std::clamp((float)(int32_t)w32(ram, kComboLight + s * 4) / 127.f, 0.f, 1.f);
            for (const uint32_t i : {combos + s, combos + 4 + s, combos + 8 + s}) if (const uint32_t q = shown(i)) hide_cell(ram, q);
        }
        p.kill = kill && kill < kSprites && shown(kill) && w32(ram, kKillSlot) == s;
        if (p.kill) p.kill_light = std::clamp((float)(int32_t)w32(ram, kKillLight) / 128.f, 0.f, 1.f);
    }
    if (count && wins && wins < kSprites) for (int k = 0; k < 2; ++k) if (const uint32_t q = shown(wins + 2 * (uint32_t)k + 1)) {
        f->wins[k] = digit(wins + 2 * (uint32_t)k + 1); hide_cell(ram, q);
        if (const uint32_t l = shown(wins + 2 * (uint32_t)k)) hide_cell(ram, l);
    }
    if (count) rehearse(*f);
    std::lock_guard<std::mutex> l(g_mu);
    g_frames.put(f->flip, count ? f : nullptr);
    if (count) { g_idle = 0; hide(true); }
    else if (g_hiding && ++g_idle > 8) { g_idle = 0; hide(false); }     /* the pictures still on their way showed it */
    return count > 0;
}
}
