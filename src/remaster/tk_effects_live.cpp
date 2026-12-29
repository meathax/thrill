#include "tk_effects_live.h"
#include "../title/tk_match_profile.h"
#include "../title/tk_timeline.h"
#include "tk_frame_tag.h"
#include "tk_hide.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>

namespace {
struct Shared { std::mutex mu; tktag::Recent<tkfx::Frame> frames{true}; };
Shared &shared() { static Shared s; return s; }
} // namespace
namespace tkfx {
static std::atomic<uint32_t> g_drawn{0};
void set_drawn(uint32_t flip) { g_drawn.store(flip ? flip : 1u); }
/* The light renderer has put them on a picture lately; otherwise the game's own are needed. */
bool drawn() { const uint32_t at = g_drawn.load(std::memory_order_relaxed); return at && tk_frame_newest() - at < 24u; }      /* a match that goes back in time shows no other picture meanwhile */
std::shared_ptr<const Frame> frame(uint32_t flip) {
    Shared &s = shared();
    std::lock_guard<std::mutex> l(s.mu);
    return s.frames.get(flip);
}
int hidden_cells(const std::vector<Sprite> &sprites, const Cell *cells, int pictures, Cell *out, int most) {
    static constexpr int16_t ours[] = {0, 1, 2, 7, 36, 37, 38, 65, 67, 70, 71, 72, 74, 75, 76};
    int n = 0;
    for (const int16_t k : ours) {
        if (k >= pictures || cells[k].w <= 0 || cells[k].h <= 0) continue;
        const Cell &c = cells[k]; bool used = false;
        for (const Sprite &s : sprites) if (is(s) == Is::None && s.kind >= 0 && s.kind < pictures) {
            const Cell &o = cells[s.kind];
            used = used || (o.x < c.x + c.w && c.x < o.x + o.w && o.y < c.y + c.h && c.y < o.y + o.h);
        }
        for (int i = 0; i < n; ++i) used = used || (out[i].x == c.x && out[i].y == c.y && out[i].w == c.w && out[i].h == c.h);
        if (!used && n < most) out[n++] = c;
    }
    return n;
}
} // namespace tkfx

#if defined(PSX_HAS_GAME_DISPATCH)
#include "tk_guest_mesh.h"
#include "cpu_state.h"
#include "func_override.h"
#include "mod_plugins.h"
#include "../title/psx_title_lighting.h"

extern "C" void psx_advance_cycles(uint32_t cycles);

namespace {
using namespace tkguest;
constexpr uint32_t kBand = 0x80068C60u;                             /* ($a0 = 4 corners, $a1 = 4 colours, words) */
constexpr uint32_t kFacing = 0x8006EE8Cu, kFlat = 0x8006F004u;   /* ($a0 = sprite record) */
constexpr uint32_t kPictures = 0x800C0178u, kPicture = 0x40u, kFirstPicture = 0x8009F344u;
struct Live { std::shared_ptr<tkfx::Frame> now; };
Live &live() { static Live l; return l; }
/* The sprites of the scene that is being built. */
tkfx::Frame keep() { return live().now ? *live().now : tkfx::Frame{}; }
void back(const tkfx::Frame &f) { live().now = f.sprites.empty() && f.bands.empty() ? nullptr : std::make_shared<tkfx::Frame>(f); }
const tktime::Add<keep, back> g_kept("effects", [] { live().now.reset(); });

/* 1: ours to draw, the game leaves it out */
int watch(uint32_t rec, bool flat) {
    const int kind = rs16(rec + 2) - rs32(kFirstPicture);
    if (!ram(rec & ~3u, 0x34) || kind < 0 || kind >= 0x78) return 0;
    const uint32_t p = kPictures + (uint32_t)kind * kPicture;
    Live &g = live();
    if (!g.now) g.now = std::make_shared<tkfx::Frame>();
    if (g.now->sprites.size() >= 512) return 0;
    tkfx::Sprite s;
    s.rec = rec; s.kind = (int16_t)kind; s.anim = (int16_t)rs32(rec + 0x30); s.flat = flat; s.blend = (uint8_t)(psx_mod_read_byte(p + 1) >> 4 & 7);
    s.plain = rs16(rec + 0x14) == rs16(rec + 0x16) || (s.kind == 65 && rs16(rec + 0x16) == 2 * rs16(rec + 0x14));
    s.at = world(rs16(rec + 8), rs16(rec + 10), rs16(rec + 12));
    const float half = (float)rs32(p + 0x30) * .5f / tkgore::kUnitsPerMetre;
    s.half[0] = half * (float)rs16(rec + 0x14) / 4096.f; s.half[1] = half * (float)rs16(rec + 0x16) / 4096.f;
    for (int i = 0; i < 3; ++i) { s.turn[i] = (float)rs16(rec + 0xE + (uint32_t)i * 2) * 6.2831853f / 4096.f; s.rgb[i] = (float)rs16(rec + 0x26 + (uint32_t)i * 2) / 128.f; }
    g.now->sprites.push_back(s);
    return tkfx::is(s) != tkfx::Is::None && tkfx::drawn() && psx_title_light_wanted();
}
int take(CPUState *c, bool flat) {
    if (!watch(c->gpr[4], flat) || tk_match_active()) return 0;
    psx_advance_cycles(300);      /* instruction count of the skipped sprite path */
    return 1;
}
/* Only read, never taken over: 48 bands a list, the game leaves the rest out. */
int ov_band(CPUState *c) {
    const uint32_t at = c->gpr[4], rgb = c->gpr[5];
    if (!ram(at, 48) || !ram(rgb, 48)) return 0;
    Live &g = live();
    if (!g.now) g.now = std::make_shared<tkfx::Frame>();
    if (g.now->bands.size() >= 48) return 0;
    tkfx::Band b; int light = 0;
    for (uint32_t i = 0; i < 4; ++i) {
        b.at[i] = world(rs16(at + i * 12), rs16(at + i * 12 + 4), rs16(at + i * 12 + 8));      /* it keeps the low half too */
        for (uint32_t k = 0; k < 3; ++k) light |= b.rgb[i][k] = psx_mod_read_byte(rgb + i * 12 + k * 4);
    }
    if (light) g.now->bands.push_back(b);
    return 0;
}
int ov_facing(CPUState *c) { return take(c, false); }
int ov_flat(CPUState *c) { return take(c, true); }
} // namespace

extern "C" void tk_effects_live_on_flip(void) {
    Live &g = live();
    const uint32_t now = tk_frame_now();
    if (g.now) g.now->flip = now;
    if (static const char *const on = std::getenv("TK_FX_LOG"), *const dir = std::getenv("TK_DATA_DIR"); on && *on && dir && g.now) {      /* test runs only: fx.txt in the data folder */
        static FILE *f = std::fopen((std::string(dir) + "/fx.txt").c_str(), "w");
        static bool defs = false;
        if (f && !defs) {
            defs = true;
            for (uint32_t i = 0; i < 0x78; ++i) { const uint32_t p = kPictures + i * kPicture; std::fprintf(f, "def %u", i); for (uint32_t k = 0; k < kPicture; k += 4) std::fprintf(f, " %08x", rd32(p + k)); std::fputc('\n', f); }
        }
        if (f) {
            for (const tkfx::Sprite &s : g.now->sprites)
                std::fprintf(f, "%u %d %08x k%d a%d f%d b%d at %.3f %.3f %.3f half %.3f %.3f turn %.2f %.2f %.2f rgb %.2f %.2f %.2f\n", now, rs32(TKG_FIN_TICK), s.rec, s.kind, s.anim, s.flat, s.blend, s.at.x, s.at.y, s.at.z, s.half[0], s.half[1], s.turn[0], s.turn[1], s.turn[2], s.rgb[0], s.rgb[1], s.rgb[2]);
            for (const tkfx::Band &q : g.now->bands) {
                std::fprintf(f, "%u %d band", now, rs32(TKG_FIN_TICK));
                for (int i = 0; i < 4; ++i) std::fprintf(f, " %.3f %.3f %.3f %02x%02x%02x", q.at[i].x, q.at[i].y, q.at[i].z, q.rgb[i][0], q.rgb[i][1], q.rgb[i][2]);
                std::fputc('\n', f);
            }
            std::fflush(f);
        }
    }
    Shared &s = shared();
    std::lock_guard<std::mutex> l(s.mu);
    s.frames.put(now, std::move(g.now));
    g.now.reset();
}
/* By what the list has alone: so it is right again after a match went back, without being kept. */
extern "C" void tk_effects_live_on_kick(void) {
    static bool hiding = false;
    const bool on = tk_match_active() && tkfx::drawn() && psx_title_light_wanted();
    if (!on) { if (hiding) tkhide::set(tkhide::kEffects, nullptr, 0); hiding = false; return; }
    tkfx::Cell cell[0x78], out[16];
    for (uint32_t i = 0; i < 0x78; ++i) {
        const uint32_t p = kPictures + i * kPicture; const int x = rs32(p + 0x10), y = rs32(p + 0x14), w = rs32(p + 0x18), h = rs32(p + 0x1C);
        if (rd32(p + 4) && x >= 0 && y >= 0 && w > 0 && h > 0 && w <= 128 && h <= 256 && x + w <= 1024 && y + h <= 512) cell[i] = {(short)x, (short)y, (short)w, (short)h};
    }
    static const std::vector<tkfx::Sprite> none;
    const auto f = tkfx::frame(tk_frame_now());
    const int n = tkfx::hidden_cells(f ? f->sprites : none, cell, 0x78, out, 16);
    tkhide::Rect r[16];
    for (int i = 0; i < n; ++i) r[i] = {out[i].x, out[i].y, (short)(out[i].w + 1), (short)(out[i].h + 1)};      /* a sprite's last corner is one past its cell */
    tkhide::set(tkhide::kEffects, r, n); hiding = n > 0;
}
PSX_MOD_CONSTRUCTOR(tk_register_effects_live) {
    static const uint32_t a[4] = {0x27BDFFD0u, 0xAFB20028u, 0x00809021u, 0xAFBF002Cu}, b[4] = {0x27BDFFE0u, 0xAFB20018u, 0x00809021u, 0xAFBF001Cu}, d[4] = {0x27BDFF90u, 0xAFB10064u, 0x00808821u, 0x8F840714u};
    (void)func_override_add_guarded("tk.fx.facing", kFacing, ov_facing, a, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.fx.flat", kFlat, ov_flat, b, 4, FO_CREDIT_SELF);
    (void)func_override_add_guarded("tk.fx.band", kBand, ov_band, d, 4, FO_CREDIT_SELF);
    func_override_install();
}
#else
extern "C" void tk_effects_live_on_flip(void) {}
extern "C" void tk_effects_live_on_kick(void) {}
#endif
