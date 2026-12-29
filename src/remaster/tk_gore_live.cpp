#include "tk_frame_tag.h"
#include "tk_gore_live.h"
#include "../title/tk_match_profile.h"
#include "tk_gore_events.h"
#include "tk_gore_frame.h"
#include "tk_gore_guest.h"
#include "tk_gore_play.h"
#include "tk_hide.h"
#include "../audio/tk_gore_audio.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <cstring>
#include <memory>
#include <mutex>

/* --- shared with the GL owner, title glue and the debug server ------------ */
namespace {
using namespace tkgore;

struct Shared {
    std::mutex mu;
    tktag::Recent<Frame> frames{true};
    std::vector<std::pair<uint32_t, Event>> fresh;   /* commits waiting for the picture of their frame */
    std::vector<Paint> marks;              /* serials (first, first + size]     */
    uint64_t marks_first = 0;
    uint32_t marks_epoch = 0;
    uint64_t marks_cut = 0;                /* Sim::paint_cut of that copy       */
    RendererReport renderer;
    std::chrono::steady_clock::time_point reported;
    TkImpactLedgerStats ledger{};
    Stats sim{};
    Mass mass;
    std::string data_error;
    uint64_t suppressed = 0, native_kept = 0, frames_sealed = 0, rounds = 0;
    uint64_t notes = 0, notes_again = 0, notes_torn = 0; size_t notes_waiting = 0, notes_most = 0;
    float sim_ms = 0;
    int stage = -1, mode = -1, tick = 0;
    uint32_t charts = 0, tris = 0;
    uint64_t last_event = 0;
    char last_reason[48] = "";
};
Shared &shared() { static Shared s; return s; }
std::atomic<int> g_ultra{0}, g_shown{0}, g_blood{-1}, g_data_ok{0}, g_reset{0}, g_restored{0};
std::atomic<uint32_t> g_round_serial{0};
#ifdef PSX_NO_DEBUG_TOOLS
std::atomic<bool> g_mass_wanted{false};       /* the millilitres of the status: from the first question on */
#else
std::atomic<bool> g_mass_wanted{true};
#endif
} // namespace

namespace tkgore {
bool live_chosen() { return g_ultra.load(std::memory_order_relaxed) && g_shown.load(std::memory_order_relaxed); }
bool live_wanted() { return g_ultra.load() && g_shown.load() && g_blood.load() == 1 && g_data_ok.load(); }
std::shared_ptr<const Frame> live_frame(uint32_t flip) {
    if (!live_wanted()) return nullptr;
    Shared &s = shared();
    std::lock_guard<std::mutex> l(s.mu);
    return s.frames.get(flip);
}
bool live_marks(uint32_t epoch, uint64_t from, uint64_t to, std::vector<Paint> &out) {
    Shared &s = shared();
    std::lock_guard<std::mutex> l(s.mu);
    out.clear();
    if (epoch != s.marks_epoch) return true;       /* a newer frame is already on its way */
    const uint64_t end = std::min<uint64_t>(to, s.marks_first + s.marks.size());
    const bool whole = from < s.marks_first;
    const uint64_t begin = whole ? s.marks_first : from;
    if (end > begin) out.assign(s.marks.begin() + (ptrdiff_t)(begin - s.marks_first), s.marks.begin() + (ptrdiff_t)(end - s.marks_first));
    return !whole;
}
void live_take_events(uint32_t flip, std::vector<Event> &out) {
    Shared &s = shared();
    std::lock_guard<std::mutex> l(s.mu);
    out.clear();
    size_t n = 0;
    for (; n < s.fresh.size() && (int32_t)(s.fresh[n].first - flip) <= 0; ++n)
        if (flip - s.fresh[n].first <= 45u) out.push_back(std::move(s.fresh[n].second));      /* older: nobody looked for a while (the other picture, in an online match), and it is over */
    s.fresh.erase(s.fresh.begin(), s.fresh.begin() + (ptrdiff_t)n);
}
void live_report(const RendererReport &r) {
    Shared &s = shared();
    /* TK_GORE_LOG runs only: one raw GPU sample per line, beside the log. */
    static FILE *raw = [] { const char *e = std::getenv("TK_GORE_LOG"); return e && *e ? std::fopen((std::string(e) + ".gpu").c_str(), "w") : nullptr; }();
    std::lock_guard<std::mutex> l(s.mu);
    if (raw && r.gpu_samples != s.renderer.gpu_samples) { const float *t = r.gpu_stage;
        std::fprintf(raw, "%.4f %d %.4f %.4f %.4f %.4f %.4f %.4f %.4f\n", r.gpu_last, r.gpu_tick, t[0], t[1], t[2], t[3], t[4], t[5], t[6]); std::fflush(raw); }
    s.renderer = r;
    s.reported = std::chrono::steady_clock::now();
}
} // namespace tkgore

extern "C" int tk_gore_live_active(char *reason, size_t cap) {
    const char *why = "";
    char text[96] = "";
    int ok = 0;
    if (g_ultra.load() && g_shown.load()) {
        Shared &s = shared();
        std::lock_guard<std::mutex> l(s.mu);
        if (!g_data_ok.load() && !s.data_error.empty()) why = "Gore data could not be read. Using original effects.";
        else if (g_blood.load() == 0) why = "Off: the game's BLOOD option is off.";
        else if (s.renderer.frames && !s.renderer.ready) { std::snprintf(text, sizeof text, "%s", s.renderer.reason[0] ? s.renderer.reason : "Renderer not supported. Using original effects."); why = text; }
        else if (g_blood.load() < 0 || !g_data_ok.load()) why = "Starts when a fight begins.";
        else ok = 1;
    }
    if (reason && cap) std::snprintf(reason, cap, "%s", why);
    return ok;
}
extern "C" uint32_t tk_gore_live_round_serial(void) { return g_round_serial.load(); }
extern "C" float tk_gore_live_cost_ms(void) {
    Shared &s = shared();
    std::lock_guard<std::mutex> l(s.mu);
    return live_wanted() ? s.sim_ms + s.renderer.gpu_ms : 0.f;
}
extern "C" int tk_gore_live_status(char *out, int cap) {
    g_mass_wanted.store(true, std::memory_order_relaxed);
    char why[96];
    const int active = tk_gore_live_active(why, sizeof why);
    TkGoreAudioStats a;
    tk_gore_audio_stats(&a);
    Shared &s = shared();
    std::lock_guard<std::mutex> l(s.mu);
    const RendererReport &r = s.renderer;
    return std::snprintf(out, (size_t)std::max(0, cap),
        "{\"gore\":\"%s\",\"remaster\":%d,\"blood\":%d,\"active\":%d,\"reason\":\"%s\",\"data_error\":\"%s\",\"tick\":%d,\"stage\":%d,\"mode\":%d,"
        "\"rounds\":%llu,\"events\":%llu,\"last_event\":\"%016llx\",\"last_reason\":\"%s\",\"committed\":%llu,\"rejected_blocked\":%llu,\"rejected_duplicate\":%llu,"
        "\"pressure_ticks\":%llu,\"denied\":%llu,\"drops\":%u,\"peak_drops\":%u,\"deposits\":%llu,\"transfers\":%llu,\"prints\":%llu,\"sheds\":%llu,\"ledge_drips\":%llu,"
        "\"ml\":{\"emitted\":%.2f,\"air\":%.2f,\"wet\":%.2f,\"dry\":%.2f,\"coat\":%.2f,\"drained\":%.2f,\"mist\":%.2f,\"discarded\":%.2f,\"error\":%.6f},"
        "\"charts\":%u,\"tris\":%u,\"stock_hidden\":%llu,\"stock_kept\":%llu,\"frames\":%llu,\"sim_ms\":%.3f,"
        "\"renderer\":{\"ready\":%d,\"compute\":%d,\"reason\":\"%s\",\"draws\":%llu,\"dispatches\":%llu,\"frames\":%llu,\"drops\":%u,\"fine\":%u,\"stamps\":%u,\"gpu_ms\":%.3f,\"cpu_ms\":%.3f,\"bytes\":%llu,\"models\":%d,\"pieces\":%u,\"ropes\":%u,\"stumps\":%u,\"wounds\":%u},"
        "\"audio\":{\"ready\":%d,\"posted\":%llu,\"started\":%llu,\"duplicate\":%llu,\"stolen\":%llu,\"active\":%u,\"peak\":%u,\"cursor\":%llu},\"notes\":{\"played\":%llu,\"again\":%llu,\"torn\":%llu,\"waiting\":%zu,\"most\":%zu}}",
        g_ultra.load() ? "ultra_gore" : "original", g_shown.load(), g_blood.load(), active, why, s.data_error.c_str(), s.tick, s.stage, s.mode,
        (unsigned long long)s.rounds, (unsigned long long)s.sim.events, (unsigned long long)s.last_event, s.last_reason, (unsigned long long)s.ledger.total_committed,
        (unsigned long long)s.ledger.rejected_blocked, (unsigned long long)s.ledger.rejected_duplicate,
        (unsigned long long)s.sim.pressure_ticks, (unsigned long long)s.sim.pool_denied, s.sim.live_drops, s.sim.peak_drops, (unsigned long long)s.sim.deposits, (unsigned long long)s.sim.transfers, (unsigned long long)s.sim.prints,
        (unsigned long long)s.sim.sheds, (unsigned long long)s.sim.ledge_drips,
        s.mass.emitted, s.mass.airborne, s.mass.wet, s.mass.dry, s.mass.coat, s.mass.drained, s.mass.mist, s.mass.discarded, s.mass.error(),
        s.charts, s.tris, (unsigned long long)s.suppressed, (unsigned long long)s.native_kept, (unsigned long long)s.frames_sealed, s.sim_ms,
        r.ready, r.compute, r.reason, (unsigned long long)r.draws, (unsigned long long)r.dispatches, (unsigned long long)r.frames, r.drops_drawn, r.fine_live, r.stamps,
        r.gpu_ms, r.cpu_ms, (unsigned long long)r.bytes, r.models, r.pieces, r.ropes, r.stumps, r.wounds,
        tk_gore_audio_ready(), (unsigned long long)a.posted, (unsigned long long)a.started, (unsigned long long)a.duplicate, (unsigned long long)a.stolen, a.active, a.peak,
        (unsigned long long)a.cursor, (unsigned long long)s.notes, (unsigned long long)s.notes_again, (unsigned long long)s.notes_torn, s.notes_waiting, s.notes_most);
}
extern "C" void tk_gore_live_set_mode(int ultra, int shown) {
    const int was_ultra = g_ultra.exchange(ultra != 0), was_shown = g_shown.exchange(shown != 0);
    if ((was_ultra && !ultra) || (was_shown && !shown)) tk_gore_audio_flush();
}
extern "C" void tk_gore_live_on_savestate_loaded(void) { g_restored.store(1); tk_gore_audio_flush(); }
extern "C" void tk_gore_live_on_session_reset(void) { g_reset.store(1); tk_gore_audio_flush(); }
#if defined(PSX_HAS_GAME_DISPATCH)
#include "cpu_state.h"
#include "func_override.h"
#include "mod_plugins.h"
#include "psx_cycles.h"
#include "psx_memory.h"
#include "psx_title_rollback.h"
#include "../audio/tk_audio_plugin.h"
#include "../title/tk_timeline.h"
#include "tk_guest_mesh.h"
#include "tk_light_scene.h"
extern "C" {
#include "gpu.h"
}
extern "C" void psx_advance_cycles(uint32_t cycles);
extern "C" uint8_t *memory_get_ram_ptr(void);
extern "C" uint64_t psx_capture_frame_index(void);

namespace {
using namespace tkguest;
/* --- JSONL trace (TK_GORE_LOG) -------------------------------------------- */
FILE *log_file() {
    static FILE *f = [] { const char *p = std::getenv("TK_GORE_LOG"); return p && *p ? std::fopen(p, "w") : nullptr; }();
    return f;
}

/* --- one session ---------------------------------------------------------- */
/* What the hooks have to remember from one to the next. It goes back with the
 * console (tk_timeline.h), so a replay writes the same notes again. */
struct Hooks {
    struct Open { int a, v, limb, region; } open{-1, -1, -1, -1};
    std::shared_ptr<const Scene> scene;            /* the last one written       */
    bool resolved = false, drew = false;           /* of the picture being built */
    bool overlay = false;                          /* the kill move's own overlay was seen */
    std::shared_ptr<const SetShape> set;           /* as read last               */
    std::shared_ptr<const SkinMesh> skin[kSlots];
    uint64_t skin_key[kSlots] = {};
};
struct Host : PlayHost {
    void made(bool ok, const std::string &err) override;
    void blood(int state) override { g_blood.store(state); }
    void round() override { ++g_round_serial; }
    void begun() override { std::lock_guard<std::mutex> l(shared().mu); ++shared().rounds; }
    void books() override;
    void drop_frames() override { Shared &s = shared(); std::lock_guard<std::mutex> l(s.mu); s.frames.clear(); s.fresh.clear(); }
    void hush() override { tk_gore_audio_flush(); }
    void cue(const TkGoreCue &q, const Cue &c) override;
    void decided(const Decision &d) override {
        Shared &s = shared();
        std::lock_guard<std::mutex> l(s.mu);
        if (d.committed) s.last_event = d.event;
        std::snprintf(s.last_reason, sizeof s.last_reason, "%s", d.committed ? "committed" : d.reason);
    }
    void sealed(const std::shared_ptr<const Flip> &flip, int events) override;
    void unseen(const Flip &f) override;
    bool saying() override { return log_file() != nullptr; }
    void say(const char *ev, int32_t now, const char *text) override { if (FILE *f = log_file()) std::fprintf(f, "{\"ev\":\"%s\",\"tick\":%d%s}\n", ev, now, text); }
};
struct Live {
    Host host;
    Play play{host};
    Tape tape;
    Hooks hooks;
    bool match = false;
    uint32_t session = 0;              /* counts consoles: copies of another one are worth nothing */
    uint64_t frame_serial = 0;
    uint32_t mesh_serial = 1;
    std::vector<std::shared_ptr<Frame>> frames;    /* every picture made, see blank() */
    std::shared_ptr<const Flip> flip, sure;        /* the newest, and the last that was played with a picture to show */
    tkhide::Rect stock[8]; int stocks = 0;         /* the game's own blood in VRAM */
    std::chrono::steady_clock::time_point since;
    float sim_ms = 0;
};
Live &live() { static Live l; return l; }

bool selected() { return g_ultra.load(std::memory_order_relaxed) && g_shown.load(std::memory_order_relaxed); }

/* --- tape ------------------------------------------------------------------ */
struct Copy { uint32_t session; uint64_t next; Hooks hooks; };
Copy keep() { const Live &g = live(); return {g.session, g.tape.next(), g.hooks}; }
void cut() { Live &g = live(); g.tape.cut_after(psx_title_tick()); g.hooks = Hooks{}; }
void back(const Copy &c) { Live &g = live(); if (c.session != g.session) { cut(); return; } g.tape.back_to(c.next); g.hooks = c.hooks; }
const tktime::Add<keep, back> k_timeline("gore", cut);

/* First thing in every hook: which console is this, and who looks. */
Live &here() {
    Live &g = live();
    const bool match = tk_match_active();
    if (match != g.match || (match && (g_reset.load() || g_restored.load()))) {
        /* Everybody's match begins with an empty tape and a new Director. */
        if (match) { g_reset.store(0); g_restored.store(0); }
        g.match = match; ++g.session;
        g.tape.clear(); g.play.restart(); g.hooks = Hooks{}; g.flip.reset(); g.sure.reset();
        if (!match) tkhide::set(tkhide::kGore, nullptr, 0);
        g.host.say(match ? "match" : "local", rs32(TKG_COMBAT_TICK), "");
    }
    g.play.set_mode(g_ultra.load(), g_shown.load(), match);
    return g;
}
void play_up_to(Live &g, uint32_t tick, bool all) {
    while (const Note *n = all ? g.tape.any() : g.tape.due(tick)) { g.play.play(*n); g.tape.done(); }
}
template <class T> void write(Live &g, T what) {
    g.tape.write(psx_title_tick(), rs32(TKG_COMBAT_TICK), std::move(what));
    if (!g.match) play_up_to(g, 0, true);          /* nobody can take it back */
}
void tell(Live &g, const char *ev, const char *fmt, ...) {
    if (!log_file()) return;
    char text[512];
    va_list ap; va_start(ap, fmt); std::vsnprintf(text, sizeof text, fmt, ap); va_end(ap);
    write(g, Say{ev, text});
}

/* --- geometry ------------------------------------------------------------- */
/* The console cannot draw black: a black texel is a hole, and the artists painted
 * shadows with it. Bars and fences have holes too, with hard edges. */
bool bars(const LTri &t) {
    const uint16_t *vram = gpu_get_vram();
    if (!t.textured || !vram) return false;
    const uint32_t px = (t.tpage & 15u) * 64u, py = (t.tpage >> 4 & 1u) * 256u, mode = t.tpage >> 7 & 3u, cx = (t.clut & 63u) * 16u, cy = t.clut >> 6 & 511u;
    const auto word = [&](uint32_t x, uint32_t y) { return vram[(y & 511u) * 1024u + (x & 1023u)]; };
    const auto texel = [&](int u, int v) -> uint16_t {
        const uint32_t a = (uint32_t)u & 255u, b = (uint32_t)v & 255u;
        const uint16_t w = mode == 0 ? word(px + a / 4, py + b) : mode == 1 ? word(px + a / 2, py + b) : word(px + a, py + b);
        return mode == 0 ? word(cx + (w >> (a & 3u) * 4 & 15u), cy) : mode == 1 ? word(cx + (w >> (a & 1u) * 8 & 255u), cy) : w;
    };
    int lo[2], hi[2];
    for (int k = 0; k < 2; ++k) { lo[k] = std::min({t.uv[0][k], t.uv[1][k], t.uv[2][k]}); hi[k] = std::max({t.uv[0][k], t.uv[1][k], t.uv[2][k]}); }
    const auto side = [&](int a, int b, int u, int v) { return ((int)t.uv[b][0] - t.uv[a][0]) * (v - t.uv[a][1]) - ((int)t.uv[b][1] - t.uv[a][1]) * (u - t.uv[a][0]); };
    int all = 0, clear = 0, hard = 0, soft = 0;
    for (int v = lo[1]; v <= hi[1]; v += 2) for (int u = lo[0]; u <= hi[0]; ++u) {
        const int a = side(0, 1, u, v), b = side(1, 2, u, v), c = side(2, 0, u, v);
        if (!((a >= 0 && b >= 0 && c >= 0) || (a <= 0 && b <= 0 && c <= 0))) continue;
        const uint16_t is = texel(u, v), next = texel(u + 1, v);
        ++all; clear += is == 0;
        if ((is == 0) == (next == 0)) continue;
        const uint16_t w = is ? is : next;
        ((w & 31) + (w >> 5 & 31) + (w >> 10 & 31) > 14 ? hard : soft)++;
    }
    return clear * 5 > all && hard > soft && hard > 3;
}
const ProfileSet &materials() { static const ProfileSet p = [] { ProfileSet s; (void)s.load_embedded(nullptr); return s; }(); return p; }

std::shared_ptr<const SetShape> read_set(const std::shared_ptr<const SetShape> &last) {
    const uint32_t model = TKG_MODELS, skel = rd32(model), parts = rd32(model + 0x10);
    const int count = rs32(model + 4), stage = rs32(TKG_STAGE);
    if (!ram(skel, 16) || !ram(parts, 0x44) || count <= 0 || count > 50) return nullptr;
    uint64_t key = ((uint64_t)skel << 32) ^ parts ^ ((uint64_t)(uint32_t)stage << 20) ^ (uint64_t)count;
    for (int p = 0; p < count; ++p) key = key * 1099511628211ull ^ rd32(parts + (uint32_t)p * 0x44 + 0xC) ^ rd32(parts + (uint32_t)p * 0x44 + 0x10);
    if (last && last->key == key) return last;
    auto o = std::make_shared<SetShape>();
    o->key = key; o->stage = stage; o->parts = count;
    double up = 0;
    for (int p = 0; p < count; ++p) {
        Mat m;
        std::vector<LTri> lt;
        if (!coord_world(rd32(skel + (uint32_t)p * 16 + 4), m) || !read_part(parts + (uint32_t)p * 0x44, lt)) continue;
        const Pose q = to_pose(m);
        for (const LTri &t : lt) {
            InTri i{apply(q, t.v[0]), apply(q, t.v[1]), apply(q, t.v[2]), Material::Stone, bars(t), (uint8_t)p};
            const V3 n = cross(i.b - i.a, i.c - i.a);
            const float y = std::max({i.a.y, i.b.y, i.c.y});
            if (y < .25f) up += n.y;                   /* floors vote for the winding */
            o->tris.push_back(i);
        }
    }
    if (o->tris.empty()) return nullptr;
    o->turned = up < 0;
    if (o->turned) for (InTri &t : o->tris) std::swap(t.b, t.c);
    return o;
}

void read_body(Live &g, Scene &sc, int s) {
    Scene::Body &b = sc.body[s];
    const uint32_t f = fighter(s);
    if (g.hooks.scene) std::copy(g.hooks.scene->body[s].pose, g.hooks.scene->body[s].pose + kParts, b.pose);     /* a part that cannot be read stays where it was */
    for (int l = 0; l < kLimbs; ++l) {
        const uint32_t a = TKG_LIMB_POS + (uint32_t)(s * 0xF0 + l * 0x10);
        b.limb[l] = world((float)rs32(a), (float)rs32(a + 4), (float)rs32(a + 8));
        b.limb_part[l] = rs32(TKG_BONE_INDEX + (uint32_t)(s * 20 + l) * 4);
    }
    b.hitstop = rs16(f + TKG_F_HITSTOP); b.grabbed_by = rs16(f + TKG_F_GRABBED_BY);
    b.who = rs16(f + TKG_F_CHAR); b.costume = rs16(f + TKG_F_COSTUME); b.model = rs16(f + TKG_F_MODEL);
    if (b.who < 0 || b.who > 10 || b.model < 1 || b.model > 4) { b.state = Scene::Body::Nobody; g.hooks.skin_key[s] = 0; return; }
    const uint32_t m = TKG_MODELS + (uint32_t)b.model * TKG_MODEL_STRIDE, skel = rd32(m), parts = rd32(m + 0x10);
    const int count = std::min(rs32(m + 4), kParts);
    if (!ram(skel, 16) || !ram(parts, 0x44) || count <= 0) return;
    b.key = (((uint64_t)skel << 32) ^ parts) * 31 + (uint64_t)(b.who * 64 + b.costume * 1024 + count) + 1;
    if (b.key != g.hooks.skin_key[s] || !g.hooks.skin[s]) {
        auto mesh = std::make_shared<SkinMesh>();
        mesh->serial = g.mesh_serial++;
        mesh->parts = count;
        double out = 0;
        std::vector<V3> corners, normals;
        for (int p = 0; p < count; ++p) {
            std::vector<LTri> lt;
            if (!read_part(parts + (uint32_t)p * 0x44, lt)) continue;
            PartShape &q = mesh->shape[p];
            q.valid = !lt.empty();
            q.lo = {1e9f, 1e9f, 1e9f}; q.hi = {-1e9f, -1e9f, -1e9f};
            q.mat = materials().costume_material(b.who, p, count);
            corners.clear();
            for (const LTri &t : lt) for (const V3 &v : t.v) {
                corners.push_back(v);
                q.lo = {std::min(q.lo.x, v.x), std::min(q.lo.y, v.y), std::min(q.lo.z, v.z)};
                q.hi = {std::max(q.hi.x, v.x), std::max(q.hi.y, v.y), std::max(q.hi.z, v.z)};
            }
            /* Use the lighting mesh's crease angle. Blend only within this limb,
             * once in its own coordinates, so crossing limbs never share a highlight. */
            tklight::smooth_normals(corners, .20f, normals);
            size_t corner = 0;
            const V3 mid = (q.lo + q.hi) * .5f;
            const bool wing = b.who == 4 && count == 17 && p >= 15;
            const uint32_t from = rd32(parts + (uint32_t)p * 0x44 + 0xC);
            for (const LTri &t : lt) {
                const V3 n = cross(t.v[1] - t.v[0], t.v[2] - t.v[0]);
                out += dot(n, (t.v[0] + t.v[1] + t.v[2]) * (1.f / 3) - mid);
                for (uint32_t k = 0; k < 3; ++k) {
                    const V3 &v = t.v[k];
                    const V3 &u = normals[corner++];
                    float soft = -1;
                    if (wing) {
                        const uint32_t at = rd32(t.rec + (t.type == 6 ? 0x3Cu : t.type == 0 ? 0x44u : 0x54u) + k * 4), i = (at >= 0x1F800000u && at < 0x1F800400u ? at - 0x1F800000u : at - from) / 8;
                        if (i < 13) soft = (float)((p - 15) * 13 + (int)i);
                    }
                    mesh->verts.push_back({{v.x, v.y, v.z}, {u.x, u.y, u.z}, (float)p, soft});
                }
            }
        }
        if (out < 0) for (size_t i = 0; i + 2 < mesh->verts.size(); i += 3) {
            std::swap(mesh->verts[i + 1], mesh->verts[i + 2]);
            for (int k = 0; k < 3; ++k) for (float &c : mesh->verts[i + (size_t)k].n) c = -c;
        }
        g.hooks.skin[s] = mesh;
        g.hooks.skin_key[s] = b.key;
    }
    b.skin = g.hooks.skin[s];
    for (int p = 0; p < count; ++p) {
        Mat w;
        if (coord_world(rd32(skel + (uint32_t)p * 16 + 4), w)) b.pose[p] = to_pose(w);
    }
    b.bent = b.who == 4 && count == 17;
    for (uint32_t w = 0; w < 2 && b.bent; ++w) {
        const uint32_t part = parts + (15 + w) * 0x44, at = rd32(part + 0xC);
        if (rd32(part + 0x10) != 13 || !ram(at, 13 * 8)) { b.bent = false; break; }
        for (uint32_t i = 0; i < 13; ++i) b.bend[w * 13 + i] = world((float)rs16(at + i * 8), (float)rs16(at + i * 8 + 2), (float)rs16(at + i * 8 + 4));
    }
    b.state = Scene::Body::Here;
}

void verify_overlay(Live &g);
/* Once per drawn frame, after the game's logic and before its first draw. */
void resolve(Live &g) {
    if (g.hooks.resolved) return;
    g.hooks.resolved = true;
    auto sc = std::make_shared<Scene>();
    if (!g.hooks.scene) g.hooks.overlay = false;   /* the Director starts with this one */
    sc->blood = rs16(TKG_BLOOD_GATE); sc->stage = rs32(TKG_STAGE); sc->mode = rs32(TKG_GAME_MODE);
    sc->cycles = psx_cycle_count;
    if (!g.match) { sc->reset = g_reset.exchange(0) != 0; sc->restored = g_restored.exchange(0) != 0; }
    if (sc->blood == 1 && g.play.on()) {
        if (auto set = read_set(sc->reset ? nullptr : g.hooks.set)) sc->set = g.hooks.set = std::move(set);
        for (int s = 0; s < kSlots; ++s) read_body(g, *sc, s);
        sc->fin = rs32(TKG_FIN_ACTIVE) != 0; sc->killer = rs32(TKG_FIN_KILLER); sc->victim = rs32(TKG_FIN_VICTIM); sc->fin_move = rs32(TKG_FIN_MOVE);
        sc->brief = rs32(TKG_FIN_BRIEF) != 0; sc->begun = (rs32(TKG_FIN_BEGUN) & 255) != 0; sc->kind = rs32(TKG_FIN_BRIEF_KIND) & 3; sc->fin_tick = rs32(TKG_FIN_TICK);
        sc->attacking = psx_mod_read_byte(TKG_FIN_KILLS) != 0;
        if (sc->killer >= 0 && sc->killer < kSlots) { sc->move = rs32(fighter(sc->killer) + TKG_F_MOVE); sc->frame = rs32(fighter(sc->killer) + TKG_F_ANIM_FRAME); }
        if (sc->victim >= 0 && sc->victim < kSlots) { sc->victim_move = rs32(fighter(sc->victim) + TKG_F_MOVE); sc->victim_frame = rs32(fighter(sc->victim) + TKG_F_ANIM_FRAME); }
    }
    g.hooks.scene = sc;
    write(g, g.hooks.scene);
    if (sc->fin) verify_overlay(g);       /* a state restored inside a kill: its setup call will not come again */
}

std::shared_ptr<const Flip> read_flip(Live &g) {
    auto f = std::make_shared<Flip>();
    f->scene = g.hooks.scene; f->drew = g.hooks.drew;
    f->number = tk_frame_now();
    f->page = rs32(TKG_DB_INDEX) & 1;
    Mat v;
    if ((f->camera = read_matrix(TKG_CAMERA_VIEW, v))) {
        static const float turn[3] = {1, -1, -1};
        for (int r = 0; r < 3; ++r) { for (int c = 0; c < 3; ++c) f->view[r * 3 + c] = (float)v.m[r * 3 + c] * turn[c]; f->view_t[r] = (float)v.t[r] / kUnitsPerMetre; }
    }
    const int h = rs32(TKG_PROJ_H);
    f->h = h > 50 && h < 4000 ? (float)h : 450.f;
    for (uint32_t p = 0; p < 50; ++p) f->arena_hidden |= (uint64_t)(psx_mod_read_byte(TKG_SET_HIDDEN + p) != 0) << p;
    const int killer = rs32(TKG_FIN_KILLER);
    f->finisher = rs32(TKG_FIN_ACTIVE) && psx_mod_read_byte(TKG_FIN_KILLS) ? rs32(TKG_FIN_VICTIM) : -1;
    if (killer >= 0 && killer < kSlots) f->killer_who = rs16(fighter(killer) + TKG_F_CHAR);
    for (int s = 0; s < kSlots; ++s) {
        Flip::Body &b = f->body[s];
        const int model = rs16(fighter(s) + TKG_F_MODEL);
        b.hitstop = rs16(fighter(s) + TKG_F_HITSTOP);
        b.drawn = drawn(fighter(s)); b.who = rs16(fighter(s) + TKG_F_CHAR);
        if (model >= 1 && model <= 4) b.hidden = rd32(TKG_MODELS + (uint32_t)model * TKG_MODEL_STRIDE + 0x2B8);
    }
    return f;
}

/* --- out to the renderer, the ear and the log ------------------------------- */
void Host::made(bool ok, const std::string &err) {
    g_data_ok.store(ok);
    { std::lock_guard<std::mutex> l(shared().mu); shared().data_error = err; }
    /* The sound of a replayed tick was heard before and is thrown away: the voices wait. */
    if (tk_gore_audio_init()) tk_audio_plugin_set_extra([]() -> int { return !psx_title_replaying() && tk_gore_audio_busy(); }, tk_gore_audio_mix);
}
void Host::books() {
    Shared &s = shared();
    const Director *d = live().play.dir();
    const Stats stats = d->sim().stats();
    const Mass mass = d->sim().mass();
    std::lock_guard<std::mutex> l(s.mu);
    s.sim = stats; s.mass = mass;
}
void Host::cue(const TkGoreCue &q, const Cue &c) {
    const int ok = selected() ? tk_gore_audio_post(&q) : 0;
    if (!saying()) return;
    TkGoreAudioStats st;
    tk_gore_audio_stats(&st);
    char text[256];
    std::snprintf(text, sizeof text, ",\"id\":\"%016llx\",\"type\":%d,\"sound\":%d,\"occ\":%u,\"mat\":%d,\"pan\":%.2f,\"gain\":%.3f,\"queued\":%d,\"delay\":%u,\"cursor\":%llu", (unsigned long long)c.event, (int)c.type, q.sound,
                  c.occurrence, (int)c.mat, q.pan, q.gain, ok, q.delay, (unsigned long long)st.cursor);
    say("cue", live().play.now(), text);
}

/* The pictures go round: one that nobody holds any more is filled anew, in the room its lists already have. A busy one takes
 * a megabyte, and fresh pages from the system for each of them cost more than what is written into them. */
std::shared_ptr<Frame> blank(Live &g) {
    for (const auto &f : g.frames) if (f.use_count() == 1) {
        std::atomic_thread_fence(std::memory_order_acquire);         /* whoever let go of it last has done reading */
        Frame was = std::move(*f);
        *f = Frame{};
        f->drops = std::move(was.drops); f->links = std::move(was.links); f->puffs = std::move(was.puffs); f->film = std::move(was.film);
        return f;
    }
    auto f = std::make_shared<Frame>();
    if (g.frames.size() < tktag::kRecent + 16) g.frames.push_back(f);
    return f;
}
/* The picture of flip `v`: its bodies and camera, and the liquid as far as it is played. */
void publish(Live &g, const Flip &v, const Flip &sure, int events) {
    const Director &dir = *g.play.dir();
    const Sim &sim = dir.sim();
    auto f = blank(g);
    f->serial = ++g.frame_serial;
    f->tick = g.play.tick();
    f->page = v.page; f->flip = v.number;
    std::copy(v.view, v.view + 9, f->view); std::copy(v.view_t, v.view_t + 3, f->view_t);
    f->h = v.h;
    f->epoch = g.play.epoch(); f->round = g.play.rounds();
    f->paint_serial = sim.paint_serial();
    f->arena = g.play.arena();
    f->arena_hidden = v.arena_hidden;
    f->events = events;
    f->finisher = sure.scene && sure.scene->finisher_contact() && sure.finisher == sure.scene->victim ? sure.finisher : -1;
    sim.seal(*f);
    for (int s = 0; s < kSlots; ++s) {
        FighterView &w = f->fighter[s];
        const Scene::Body &b = v.scene->body[s];
        if (b.state != Scene::Body::Here) continue;
        w.live = v.body[s].drawn;
        w.generation = dir.actor_generation(s);
        w.who = v.body[s].who;
        w.mesh = b.skin;
        w.hidden = v.body[s].hidden; w.unsure = v.body[s].hidden ^ sure.body[s].hidden;
        for (int p = 0; p < kParts; ++p) { w.pose[p] = b.pose[p]; w.coat[p] = sim.coat_ml(s, p); }
        w.burn = g.play.burn(s);
        w.bent = b.bent; if (b.bent) std::copy(b.bend, b.bend + 26, w.bend);
        w.bath = 1.f - std::exp(-sim.bath_ml(s) / 210.f); w.bath_wet = 1.f - .75f * std::max(0.f, std::min(1.f, ((float)(f->tick - sim.bath_tick(s)) * kTickSec - 20.f) / 70.f));
    }
    const Stats st = sim.stats();
    Shared &s = shared();
    std::lock_guard<std::mutex> l(s.mu);
    s.frames.put(f->flip, f);
    ++s.frames_sealed;
    s.stage = v.scene->stage; s.mode = v.scene->mode; s.tick = f->tick; s.charts = st.charts; s.tris = st.tris;
}
/* Marks and events of what was played, whether this player looks at them or not. */
Mass hand_over(Live &g, uint32_t flip) {
    Director &dir = *g.play.dir();
    const Sim &sim = dir.sim();
    // Scan the simulation on its owning thread before locking out the renderer.
    const Stats stats = sim.stats();
    const bool weigh = g_mass_wanted.load(std::memory_order_relaxed) || log_file();      /* it walks every wet cell of the arena, for the status and the log only */
    const Mass mass = weigh ? sim.mass() : Mass{};
    auto fresh = dir.take_fresh();
    Shared &s = shared();
    std::lock_guard<std::mutex> l(s.mu);
    const auto &log = sim.paint_log();
    const uint64_t end = sim.paint_serial(), have = s.marks_first + s.marks.size();
    s.marks.reserve(sim.capacity().paint_log + sim.capacity().paint_log / 4 + 4096);      /* once: growing would copy megabytes in the middle of a fight, with the drawing thread at the lock */
    if (s.marks_epoch != g.play.epoch() || s.marks_cut != sim.paint_cut() || end < have || end - have > log.size()) { s.marks = log; s.marks_epoch = g.play.epoch(); s.marks_cut = sim.paint_cut(); s.marks_first = end - log.size(); }
    else {
        s.marks.insert(s.marks.end(), log.end() - (ptrdiff_t)(end - have), log.end());
        if (s.marks.size() > sim.capacity().paint_log + sim.capacity().paint_log / 4) { s.marks = log; s.marks_first = end - log.size(); }      /* the simulation thins its own */
    }
    for (Event &e : fresh) { if (s.fresh.size() >= 96) s.fresh.erase(s.fresh.begin()); s.fresh.push_back({flip, e}); }
    tk_impact_ledger_get_stats(dir.ledger(), &s.ledger);
    s.sim = stats; s.mass = mass;
    return mass;
}
float so_far(const Live &g) { return std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - g.since).count(); }
void Host::sealed(const std::shared_ptr<const Flip> &flip, int events) {
    Live &g = live();
    const Flip &f = *flip;
    Mass m;
    if (!g.match) { m = hand_over(g, f.number); publish(g, f, f, events); }      /* marks first: the frame counts on them */
    else g.sure = flip;
    if (!saying()) return;
    const Sim &sim = g.play.dir()->sim();
    if (g.match) m = sim.mass();
    const Stats st = sim.stats();
    char text[640];
    std::snprintf(text, sizeof text, ",\"page\":%d,\"epoch\":%llu,\"events\":%d,\"drops\":%u,\"marks\":%llu,\"digest\":\"%016llx\",\"wet\":%.3f,\"dry\":%.3f,\"coat\":%.3f,\"err\":%.6f,\"ms\":%.3f,\"scorch\":%.3f,\"stop\":[%d,%d,%d,%d],\"cap\":%llu", f.page,
                  (unsigned long long)g.play.dir()->round_epoch(), events, st.live_drops, (unsigned long long)sim.paint_serial(), (unsigned long long)sim.digest(), m.wet, m.dry, m.coat, m.error(), so_far(g),
                  std::max({g.play.burn(0), g.play.burn(1), g.play.burn(2), g.play.burn(3)}),
                  f.body[0].hitstop, f.body[1].hitstop, f.body[2].hitstop, f.body[3].hitstop, (unsigned long long)psx_capture_frame_index());
    say("frame", g.play.now(), text);
}
/* Menus and loading screens keep the marks but show none of them. */
void Host::unseen(const Flip &f) {
    Live &g = live();
    if (g.match) { g.sure.reset(); return; }
    Shared &s = shared();
    std::lock_guard<std::mutex> l(s.mu);
    s.frames.put(f.number, nullptr);
}

bool renderer_ready() {
    Shared &s = shared();
    std::lock_guard<std::mutex> l(s.mu);
    return s.renderer.ready && std::chrono::steady_clock::now() - s.reported < std::chrono::milliseconds(500);
}

/* A match: the settled part of the tape is played, then the picture of now gets that blood. A
 * replay builds pictures too, the last of them is the next one on the screen. */
void match_flip(Live &g) {
    if (!psx_title_replaying()) play_up_to(g, psx_title_settled_tick(), false);
    if (g.play.dir()) hand_over(g, g.flip->number);
    /* A new round that is not settled yet has no use for the old one's stains. */
    const Flip &f = *g.flip;
    const auto set = [](const Flip &q) { return q.scene && q.scene->set ? q.scene->set->key : 0; };
    const bool show = live_wanted() && g.sure && g.play.dir() && g.play.arena() && f.drew && f.camera && set(f) && set(f) == set(*g.sure) && !g.tape.waiting<Round>();
    if (show) publish(g, f, *g.sure, 0);
    else { Shared &s = shared(); std::lock_guard<std::mutex> l(s.mu); s.frames.put(f.number, nullptr); }
    /* Every console draws the game's own blood; only this window leaves it out. */
    tkhide::set(tkhide::kGore, g.stock, live_wanted() && renderer_ready() ? g.stocks : 0);
}

/* --- hooks: observe, never change ----------------------------------------- */
bool idle(const Live &g) { return !g.match && !selected() && !log_file(); }

int ov_contact(CPUState *c) {
    Live &g = here();
    if (idle(g)) return 0;
    const uint32_t a = c->gpr[4], v = c->gpr[6];
    g.hooks.open = {(int)a, (int)v, (int)c->gpr[5], (int)c->gpr[7]};
    tell(g, "contact", ",\"a\":%u,\"limb\":%u,\"v\":%u,\"region\":%u,\"move\":%d,\"vstate\":%d", a, c->gpr[5], v, c->gpr[7], a < 4 ? rs32(fighter((int)a) + TKG_F_MOVE) : -1, v < 4 ? rs16(fighter((int)v) + TKG_F_STATE) : -1);
    return 0;
}
int ov_damage(CPUState *c) {
    Live &g = here();
    if (idle(g)) return 0;
    const int a = (int)c->gpr[4], dmg = (int)(c->gpr[5] & 0xFF), v = (int)c->gpr[6];
    const uint32_t ra = c->gpr[31];
    tell(g, "damage", ",\"a\":%d,\"dmg\":%d,\"v\":%d,\"ra\":\"%08X\"", a, (int)c->gpr[5], v, ra);
    const Hooks::Open &open = g.hooks.open;
    Hit q;
    q.c.tick = rs32(TKG_COMBAT_TICK);
    q.c.attacker = a; q.c.victim = v; q.c.damage = dmg;
    q.region = open.region;
    q.c.pos = world(rs16(TKG_CONTACT_POINT), rs16(TKG_CONTACT_POINT + 2), rs16(TKG_CONTACT_POINT + 4));
    /* Calls from inside FUN_80018270 are the confirmed hit itself; the throw
     * animation event is the observed slam. Everything else is not proven. */
    if (ra > TKG_FN_CONTACT && ra < 0x80019000u && a == open.a && v == open.v) {
        q.c.kind = ContactKind::Hurt; q.c.limb = open.limb;
        if (a >= 0 && a < kSlots) {
            q.c.move = q.c.limb == (int)TKG_LIMB_PROJECTILE ? rs32(fighter(a) + TKG_F_WEAPON_MOVE) : rs32(fighter(a) + TKG_F_MOVE);
            const uint32_t rec = q.c.move >= 0 && q.c.move < 1024 ? rd32(TKG_MOVE_TABLE + (uint32_t)q.c.move * 4) : 0;
            if (ram(rec, 100)) { for (uint32_t i = 0; i < kMoveRecordStable; ++i) q.c.record[i] = psx_host_read_byte(rec + i); q.c.has_record = true; }
        }
    } else if (ra == 0x800362A0u) { q.c.kind = ContactKind::Throw; if (a >= 0 && a < kSlots) q.c.move = rs32(fighter(a) + TKG_F_MOVE); }
    else if (ra > 0x8001A21Cu && ra < 0x8001A654u) q.c.kind = ContactKind::Blocked;
    write(g, q);
    return 0;
}
int ov_guard(CPUState *c) { Live &g = here(); tell(g, "guard", ",\"a\":%u,\"v\":%u,\"ra\":\"%08X\"", c->gpr[4], c->gpr[5], c->gpr[31]); return 0; }
int ov_reaction(CPUState *c) { Live &g = here(); tell(g, "reaction", ",\"a\":%u,\"v\":%u,\"r\":%u", c->gpr[4], c->gpr[5], c->gpr[6]); return 0; }
int ov_round(CPUState *c) {
    Live &g = here();
    tell(g, "round_reset", ",\"mode\":%d,\"stage\":%d,\"ra\":\"%08X\"", rs32(TKG_GAME_MODE), rs32(TKG_STAGE), c->gpr[31]);
    g.hooks.overlay = false;
    for (uint64_t &k : g.hooks.skin_key) k = 0;    /* read anew */
    write(g, Round{rs32(TKG_GAME_MODE), rs32(TKG_STAGE), psx_cycle_count, c->gpr[31] == TKG_RA_NEXT_ROUND});
    return 0;
}
int ov_finend(CPUState *) { Live &g = here(); tell(g, "finisher_end", "%s", ""); g.hooks.overlay = false; write(g, Finisher{Finisher::End}); return 0; }
int ov_finstart(CPUState *) {
    Live &g = here();
    write(g, Finisher{Finisher::Start});
    tell(g, "fin_start", ",\"move\":%d,\"k\":%d,\"v\":%d", rs32(TKG_FIN_MOVE), rs32(TKG_FIN_KILLER), rs32(TKG_FIN_VICTIM));
    return 0;
}
/* The overlay writes to its own data once it runs, so its hash only matches
 * between the end of the load and its setup call. Look there, and on each climax
 * tick until it matches, only for the overlay this killer owns: the last one
 * stays in memory. */
void verify_overlay(Live &g) {
    static const TkOverlayKind own_overlay[] = {TK_OVL_KTOR, TK_OVL_KJES, TK_OVL_KDOC, TK_OVL_KDOM, TK_OVL_KDMN, TK_OVL_KIMP, TK_OVL_KCAN, TK_OVL_KHAF, TK_OVL_KCNT, TK_OVL_KAPE, TK_OVL_KFIR};
    const int k = rs32(TKG_FIN_KILLER);
    if ((g.match ? g.hooks.overlay : g.play.overlay_ok() || !g.play.dir() || !selected()) || k < 0 || k >= kSlots) return;
    const uint32_t who = rs16(fighter(k) + TKG_F_CHAR);
    const uint8_t *base = memory_get_ram_ptr();
    const uint32_t at = TK_OCT98_OVERLAY_BASE_VA & 0x1FFFFFu;
    const TkOverlaySpec *sp = who < sizeof own_overlay / sizeof *own_overlay ? tk_overlay_spec_get(own_overlay[who]) : nullptr;
    if (!sp || !base || sp->byte_size > 0x200000u - at) return;
    uint8_t digest[TK_IMPACT_SHA256_BYTES];
    tk_impact_sha256(base + at, sp->byte_size, digest);
    if (tk_overlay_spec_find_by_sha256(digest) != sp) return;
    g.hooks.overlay = true;
    write(g, Overlay{own_overlay[who], rs32(TKG_FIN_TICK), std::make_shared<const std::vector<uint8_t>>(base + at, base + at + sp->byte_size)});
}
int ov_finsetup(CPUState *) { Live &g = here(); g.hooks.overlay = false; write(g, Finisher{Finisher::Setup}); verify_overlay(g); return 0; }
int ov_fintick(CPUState *) {
    Live &g = here();
    verify_overlay(g);
    tell(g, "fin_tick", ",\"ft\":%d,\"move\":%d,\"k\":%d,\"v\":%d,\"type\":%d", rs32(TKG_FIN_TICK), rs32(TKG_FIN_MOVE), rs32(TKG_FIN_KILLER), rs32(TKG_FIN_VICTIM), rs32(0x8009FA2Cu));
    return 0;
}
void queue_release(Live &g, CPUState *c, uint32_t site) {
    FinisherRelease r;
    r.tick = rs32(TKG_COMBAT_TICK);
    r.killer = rs32(TKG_FIN_KILLER); r.victim = rs32(TKG_FIN_VICTIM);
    r.finisher_active = rs32(TKG_FIN_ACTIVE) != 0;
    r.variant = rs32(TKG_FIN_MOVE);
    if (r.killer >= 0 && r.killer < kSlots) { r.move = rs32(fighter(r.killer) + TKG_F_MOVE); r.frame = rs32(fighter(r.killer) + TKG_F_ANIM_FRAME); }
    r.site = site;
    r.pos = world((int16_t)c->gpr[4], (int16_t)c->gpr[5], (int16_t)c->gpr[6]);
    write(g, Release{r});
}
int ov_burst(CPUState *c) {
    Live &g = here();
    if (idle(g)) return 0;
    const int k = rs32(TKG_FIN_KILLER);
    tell(g, "stock_burst", ",\"site\":\"%08X\",\"p\":[%d,%d,%d],\"fin\":%d,\"k\":%d,\"move\":%d,\"af\":%d", c->gpr[31] - 8, (int16_t)c->gpr[4], (int16_t)c->gpr[5], (int16_t)c->gpr[6], rs32(TKG_FIN_ACTIVE), k,
         k >= 0 && k < 4 ? rs32(fighter(k) + TKG_F_MOVE) : -1, k >= 0 && k < 4 ? rs32(fighter(k) + TKG_F_ANIM_FRAME) : -1);
    queue_release(g, c, c->gpr[31] - 8);
    return 0;
}
int ov_drop(CPUState *c) {
    Live &g = here();
    if (!g.match && !selected()) g.play.disown(rs32(TKG_DROP_FIRST + 4) - rs32(TKG_DROP_FIRST));      /* the slot is stock again */
    if (idle(g) || rs16(TKG_BLOOD_GATE) == 0) return 0;
    const uint32_t site = c->gpr[31] - 8;
    const int first = rs32(TKG_DROP_FIRST), at = rs32(TKG_DROP_FIRST + 4);
    tell(g, "stock_drop", ",\"site\":\"%08X\",\"p\":[%d,%d,%d]", site, (int16_t)c->gpr[4], (int16_t)c->gpr[5], (int16_t)c->gpr[6]);
    /* Overlay code also places single drops; the first of a pose is a trigger. */
    if (site >= TK_OCT98_OVERLAY_BASE_VA || (site >= 0x80054A7Cu && site < 0x80058D00u)) queue_release(g, c, site);
    write(g, Stock{at - first, -1, world((int16_t)c->gpr[4], (int16_t)c->gpr[5], (int16_t)c->gpr[6])});
    return 0;
}
int ov_pool(CPUState *c) {
    Live &g = here();
    if (!g.match && !selected()) g.play.disown(kStockDrops + rs32(TKG_POOL_FIRST + 4) - rs32(TKG_POOL_FIRST));
    if (idle(g) || rs16(TKG_BLOOD_GATE) == 0) return 0;
    const int first = rs32(TKG_DROP_FIRST), pool = rs32(TKG_POOL_FIRST), at = rs32(TKG_POOL_FIRST + 4);
    int from = -1;
    for (int i = 0; i < (int)TKG_DROP_COUNT && from < 0; ++i) {   /* a landing passes the drop's own position */
        const uint32_t rec = TKG_SPRITE_BASE + (uint32_t)(first + i) * TKG_SPRITE_STRIDE;
        if (rs16(rec + 8) == (int16_t)c->gpr[4] && rs16(rec + 10) == (int16_t)c->gpr[5] && rs16(rec + 12) == (int16_t)c->gpr[6]) from = i;
    }
    tell(g, "stock_pool", ",\"site\":\"%08X\",\"p\":[%d,%d,%d],\"from\":%d", c->gpr[31] - 8, (int16_t)c->gpr[4], (int16_t)c->gpr[5], (int16_t)c->gpr[6], from);
    write(g, Stock{kStockDrops + at - pool, from, world((int16_t)c->gpr[4], (int16_t)c->gpr[5], (int16_t)c->gpr[6])});
    return 0;
}
/* Where the picture of a stock sprite lies in VRAM. */
void learn_stock(Live &g, uint32_t rec) {
    const int kind = rs16(rec + 2) - rs32(TKG_PICTURE_FIRST);
    if (kind < 0 || kind >= (int)TKG_PICTURE_COUNT || g.stocks == (int)(sizeof g.stock / sizeof *g.stock)) return;
    const uint32_t p = TKG_PICTURES + (uint32_t)kind * TKG_PICTURE_STRIDE;
    const tkhide::Rect q{(short)rs32(p + 0x10), (short)rs32(p + 0x14), (short)rs32(p + 0x18), (short)rs32(p + 0x1C)};
    if (q.w <= 0 || q.h <= 0) return;
    for (int i = 0; i < g.stocks; ++i) if (g.stock[i].x == q.x && g.stock[i].y == q.y && g.stock[i].w == q.w && g.stock[i].h == q.h) return;
    g.stock[g.stocks++] = q;
}
/* In the local game an owned stock sprite is not drawn while the replacement for
 * it can be. Its record, timers and landing stay native. In a match the console
 * draws them all, and only the window leaves them out (match_flip). */
int ov_sprite(CPUState *c) {
    Live &g = here();
    if (!g.match && (!selected() || !g.play.dir() || g_blood.load(std::memory_order_relaxed) != 1)) return 0;
    const uint32_t rec = c->gpr[4] - TKG_SPRITE_BASE;
    if (rec % TKG_SPRITE_STRIDE) return 0;
    const int i = (int)(rec / TKG_SPRITE_STRIDE), d = i - rs32(TKG_DROP_FIRST), p = i - rs32(TKG_POOL_FIRST);
    const int at = d >= 0 && d < (int)TKG_DROP_COUNT ? d : p >= 0 && p < (int)TKG_POOL_COUNT ? kStockDrops + p : -1;
    if (at < 0) return 0;
    resolve(g);
    const uint32_t a = c->gpr[4];
    if ((g.match || !g.play.owned(at)) && !rs16(a + 4))
        write(g, StockDrawn{at, world(rs16(a + 8), rs16(a + 10), rs16(a + 12)), 0x5354415445ull ^ ((uint64_t)(uint16_t)rs16(a + 8) << 20) ^ ((uint64_t)(uint16_t)rs16(a + 12) << 40) ^ (uint64_t)at});
    if (g.match) { learn_stock(g, a); return 0; }
    const bool hide = g.play.owned(at) && renderer_ready();
    { std::lock_guard<std::mutex> l(shared().mu); ++(hide ? shared().suppressed : shared().native_kept); }
    if (!hide) return 0;
    psx_advance_cycles(420);      /* instruction count of the skipped sprite path */
    return 1;
}

struct Site { const char *id; uint32_t addr; FuncOverrideFn fn; uint32_t guard[4]; };
const Site k_sites[] = {
    {"tk.gore.contact", TKG_FN_CONTACT, ov_contact, {0x27BDFFC0u, 0xAFB70034u, 0x0080B821u, 0xAFB5002Cu}},
    {"tk.gore.damage", TKG_FN_COMMIT_DAMAGE, ov_damage, {0x27BDFFD8u, 0xAFB3001Cu, 0x00809821u, 0x8F820094u}},
    {"tk.gore.reaction", TKG_FN_REACTION, ov_reaction, {0x27BDFFD0u, 0xAFB60028u, 0x0080B021u, 0xAFB40020u}},
    {"tk.gore.guard", TKG_FN_GUARD, ov_guard, {0x27BDFFC0u, 0xAFB30024u, 0x00809821u, 0xAFB20020u}},
    {"tk.gore.round", TKG_FN_ROUND_RESET, ov_round, {0x8F8208F0u, 0x8F8907F8u, 0x27BDFFC0u, 0xAFB00018u}},
    {"tk.gore.finend", TKG_FN_FINISHER_END, ov_finend, {0x27BDFFE8u, 0xAFBF0014u, 0x0C00CDD8u, 0xAFB00010u}},
    {"tk.gore.drop", TKG_FN_STOCK_DROP, ov_drop, {0x3C02800Cu, 0x8442E7ACu, 0x27BDFFD8u, 0xAFB10014u}},
    {"tk.gore.poolr", TKG_FN_STOCK_POOL_ROT, ov_pool, {0x3C02800Cu, 0x8442E7ACu, 0x27BDFFD8u, 0xAFB10014u}},
    {"tk.gore.pool", TKG_FN_STOCK_POOL, ov_pool, {0x3C02800Cu, 0x8442E7ACu, 0x27BDFFD8u, 0xAFB10014u}},
    {"tk.gore.burst", TKG_FN_BURST, ov_burst, {0x3C02800Cu, 0x8442E7ACu, 0x27BDFFE0u, 0x10400003u}},
    {"tk.gore.fintick", TKG_FN_FINISHER_TICK, ov_fintick, {0x27BDFFA0u, 0x8F830804u, 0x3C02800Eu, 0xAFB00050u}},
    {"tk.gore.finstart", TKG_FN_FINISHER_START, ov_finstart, {0x27BDFFE0u, 0x3C03800Au, 0x8C63F8C4u, 0x2402000Du}},
    {"tk.gore.finsetup", TKG_FN_FINISHER_SETUP, ov_finsetup, {0x27BDFFE8u, 0xAFBF0010u, 0x0C00DC62u, 0x00000000u}},
    {"tk.gore.sprite", TKG_FN_DRAW_SPRITE, ov_sprite, {0x27BDFFE8u, 0xAFBF0010u, 0x84820002u, 0x8F830508u}},
};
int cmd_status(const char *arg, char *reply, int cap) {
    if (arg && !std::strcmp(arg, "frame")) return std::snprintf(reply, (size_t)std::max(0, cap), "%llu", (unsigned long long)psx_capture_frame_index());
    return tk_gore_live_status(reply, cap);
}
} // namespace

extern "C" void tk_gore_live_on_mesh_master(CPUState *, uint32_t model) {
    Live &g = here();
    if (!g.match && !selected() && !g.play.lately()) return;
    if (model == 0) g.hooks.drew = true;
    resolve(g);
}
extern "C" void tk_gore_live_on_flip(CPUState *) {
    Live &g = here();
    if (!g.match && !selected() && !g.play.lately()) return;
    resolve(g);
    g.since = std::chrono::steady_clock::now();
    g.flip = read_flip(g);
    write(g, g.flip);
    if (g.match) match_flip(g);
    g.hooks.resolved = g.hooks.drew = false;
    if (FILE *f = log_file()) std::fflush(f);
    g.sim_ms += (so_far(g) - g.sim_ms) * .1f;
    Shared &s = shared();
    std::lock_guard<std::mutex> l(s.mu);
    s.sim_ms = g.sim_ms;
    s.notes = g.tape.played(); s.notes_again = g.tape.again(); s.notes_torn = g.tape.torn(); s.notes_waiting = g.tape.size(); s.notes_most = std::max(s.notes_most, s.notes_waiting);
}

PSX_MOD_CONSTRUCTOR(tk_register_gore_live) {
    for (const Site &s : k_sites) (void)func_override_add_guarded(s.id, s.addr, s.fn, s.guard, 4, FO_CREDIT_SELF);
    func_override_install();
    (void)psx_mod_register_command("tk_gore", cmd_status);
}
#else
extern "C" void tk_gore_live_on_mesh_master(struct CPUState *, uint32_t) {}
extern "C" void tk_gore_live_on_flip(struct CPUState *) {}
#endif
